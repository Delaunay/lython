#include "os/clock.h"

#include <time.h>
#include <windows.h>

namespace lython {
namespace os {

// the user + kernel time of the process: FILETIMEs count 100 ns
int64_t process_cpu_ns() {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        return 0;
    }
    auto ticks = [](FILETIME const& f) { return (int64_t(f.dwHighDateTime) << 32) | int64_t(f.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) * 100;
}

bool localtime(std::time_t t, std::tm& out) { return localtime_s(&out, &t) == 0; }
bool gmtime(std::time_t t, std::tm& out) { return gmtime_s(&out, &t) == 0; }

namespace {

std::string tz_name(int index) {
    char        buffer[64];
    std::size_t size = 0;
    if (_get_tzname(&size, buffer, sizeof(buffer), index) != 0) {
        return std::string();
    }
    return std::string(buffer);
}

}  // namespace

// the CRT has no tm_zone: the name of the standard or the daylight time of the zone
std::string zone_name(std::tm const& local) { return tz_name(local.tm_isdst > 0 ? 1 : 0); }

TimeZone time_zone() {
    TimeZone zone;
    _tzset();
    long seconds  = 0;
    int  dst     = 0;
    _get_timezone(&seconds);
    _get_daylight(&dst);
    zone.offset       = int64_t(seconds);
    zone.has_daylight = int64_t(dst);
    zone.names[0] = tz_name(0);
    zone.names[1] = tz_name(1);
    return zone;
}

}  // namespace os
}  // namespace lython
