//
// _time: the clocks, sleep and the calendar conversions of the C library, the native part of
// the time module (lib/time.py)
//

#include "rvm/loop.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include <chrono>
#include <cmath>
#include <ctime>
#include <mutex>
#include <thread>

namespace lython {
namespace rvm {

namespace {

// the calls of libc that read / set its time zone (tzset, timezone / tzname, localtime_r, mktime,
// strftime): the VMs of several threads import time and convert at once (glibc locks inside
// tzset, but timezone / tzname are read outside its lock, and ThreadSanitizer does not see it)
std::mutex& tz_mutex() {
    static std::mutex mutex;
    return mutex;
}

double seconds_arg(VM& vm, CallArgs const& args, const char* name) {
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, std::string(name) + "() takes exactly one argument (" +
                                     std::to_string(args.npos) + " given)");
    }
    TValue v = vm.plain(args[0]);
    if (v.is_float()) {
        return v.f;
    }
    if (v.is_integral()) {
        return double(v.as_int());
    }
    vm.raise(vm.b.TypeError, "'" + vm.type_name(v) + "' object cannot be interpreted as an integer");
}

template <typename Clock>
int64_t nanoseconds() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

int64_t process_ns() {
    timespec ts{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

TValue time_time(VM&, TValue, CallArgs const&) {
    return TValue::number(double(nanoseconds<std::chrono::system_clock>()) * 1e-9);
}
TValue time_time_ns(VM&, TValue, CallArgs const&) {
    return TValue::integer(nanoseconds<std::chrono::system_clock>());
}
TValue time_monotonic(VM&, TValue, CallArgs const&) {
    return TValue::number(double(nanoseconds<std::chrono::steady_clock>()) * 1e-9);
}
TValue time_monotonic_ns(VM&, TValue, CallArgs const&) {
    return TValue::integer(nanoseconds<std::chrono::steady_clock>());
}
TValue time_process_time(VM&, TValue, CallArgs const&) { return TValue::number(double(process_ns()) * 1e-9); }
TValue time_process_time_ns(VM&, TValue, CallArgs const&) { return TValue::integer(process_ns()); }

TValue time_sleep(VM& vm, TValue, CallArgs const& args) {
    double secs = seconds_arg(vm, args, "sleep");
    if (std::isnan(secs)) {
        vm.raise(vm.b.ValueError, "Invalid value NaN (not a number)");
    }
    if (secs < 0) {
        vm.raise(vm.b.ValueError, "sleep length must be non-negative");
    }
    // the host's wait when there is one (the JSPI bundle of wasm returns to the JS event loop)
    loop_sleep(vm, secs);
    return TValue::none();
}

// _time.tm(secs, local): (year, month, mday, hour, min, sec, wday, yday, isdst, zone, gmtoff)
// with python's conventions (Monday is 0, yday starts at 1)
TValue time_tm(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "tm() takes 2 arguments");
    }
    TValue v = vm.plain(args[0]);
    double secs = v.is_float() ? v.f : double(v.as_int());
    if (!std::isfinite(secs) || std::fabs(secs) > 1e17) {
        vm.raise(vm.b.OverflowError, "timestamp out of range for platform time_t");
    }
    std::time_t t = std::time_t(std::floor(secs));
    std::tm     tm{};
    bool        local = vm.truthy(args[1]);
    bool        ok;
    {
        std::lock_guard<std::mutex> lock(tz_mutex());
        ok = local ? localtime_r(&t, &tm) != nullptr : gmtime_r(&t, &tm) != nullptr;
    }
    if (!ok) {
        vm.raise(vm.b.OverflowError, "timestamp out of range for platform time_t");
    }
    std::vector<TValue> items = {
        TValue::integer(tm.tm_year + 1900), TValue::integer(tm.tm_mon + 1), TValue::integer(tm.tm_mday),
        TValue::integer(tm.tm_hour),        TValue::integer(tm.tm_min),     TValue::integer(tm.tm_sec),
        TValue::integer((tm.tm_wday + 6) % 7), TValue::integer(tm.tm_yday + 1), TValue::integer(tm.tm_isdst),
    };
    Pin pin(vm, {});
    items.push_back(vm.str(tm.tm_zone != nullptr ? tm.tm_zone : "UTC"));
    pin.add(items.back());
    items.push_back(TValue::integer(tm.tm_gmtoff));
    return TValue::object(vm.new_tuple(std::move(items)));
}

std::tm tm_from(VM& vm, TValue value) {
    if (!value.is<Tuple>() || value.as<Tuple>()->items.size() < 9) {
        vm.raise(vm.b.TypeError, "Tuple or struct_time argument required");
    }
    std::vector<TValue> const& items = value.as<Tuple>()->items;
    int64_t                    f[9];
    for (int i = 0; i < 9; i++) {
        TValue v = vm.plain(items[i]);
        if (!v.is_integral()) {
            vm.raise(vm.b.TypeError, "'" + vm.type_name(v) + "' object cannot be interpreted as an integer");
        }
        f[i] = v.as_int();
    }
    std::tm tm{};
    tm.tm_year  = int(f[0] - 1900);
    tm.tm_mon   = int(f[1] - 1);
    tm.tm_mday  = int(f[2]);
    tm.tm_hour  = int(f[3]);
    tm.tm_min   = int(f[4]);
    tm.tm_sec   = int(f[5]);
    tm.tm_wday  = int((f[6] + 1) % 7);
    tm.tm_yday  = int(f[7] - 1);
    tm.tm_isdst = int(f[8]);
    return tm;
}

// _time.mktime(tuple): the local time to seconds since the epoch
TValue time_mktime(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, "mktime() takes exactly one argument");
    }
    std::tm     tm = tm_from(vm, args[0]);
    std::time_t t;
    {
        std::lock_guard<std::mutex> lock(tz_mutex());
        t = std::mktime(&tm);
    }
    if (t == std::time_t(-1) && tm.tm_wday == -1) {
        vm.raise(vm.b.OverflowError, "mktime argument out of range");
    }
    return TValue::number(double(t));
}

// _time.strftime(format, tuple)
TValue time_strftime(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 2 || !args[0].is<String>()) {
        vm.raise(vm.b.TypeError, "strftime() argument 1 must be str");
    }
    std::tm            tm  = tm_from(vm, args[1]);
    std::string const& fmt = args[0].as<String>()->data;
    if (fmt.empty()) {
        return vm.str("");
    }
    std::vector<char> buffer(256 + fmt.size() * 4);
    for (;;) {
        std::size_t n;
        {
            std::lock_guard<std::mutex> lock(tz_mutex());
            n = std::strftime(buffer.data(), buffer.size(), fmt.c_str(), &tm);
        }
        if (n > 0 || buffer.size() > 65536 * 16) {
            return vm.str(std::string(buffer.data(), n));
        }
        buffer.resize(buffer.size() * 4);
    }
}

}  // namespace

TValue module_time_native(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("_time");
    Pin     pin(vm, {TValue::object(mod)});
    auto    def = [&](const char* name, NativeFn fn) { vm.def(mod->globals, name, fn); };
    def("time", time_time);
    def("time_ns", time_time_ns);
    def("monotonic", time_monotonic);
    def("monotonic_ns", time_monotonic_ns);
    def("perf_counter", time_monotonic);
    def("perf_counter_ns", time_monotonic_ns);
    def("process_time", time_process_time);
    def("process_time_ns", time_process_time_ns);
    def("sleep", time_sleep);
    def("tm", time_tm);
    def("mktime", time_mktime);
    def("strftime", time_strftime);

    int64_t     zone, daylight;
    std::string zone_names[2];
    {
        std::lock_guard<std::mutex> lock(tz_mutex());
        tzset();
        zone          = int64_t(::timezone);
        daylight      = int64_t(::daylight);
        zone_names[0] = tzname[0];
        zone_names[1] = tzname[1];
    }
    mod->globals->table.set(vm.str("timezone"), TValue::integer(zone));
    mod->globals->table.set(vm.str("daylight"), TValue::integer(daylight));
    TValue std_name = vm.str(zone_names[0]);
    pin.add(std_name);
    TValue dst_name = vm.str(zone_names[1]);
    pin.add(dst_name);
    TValue names = TValue::object(vm.new_tuple({std_name, dst_name}));
    pin.add(names);
    mod->globals->table.set(vm.str("tzname"), names);
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
