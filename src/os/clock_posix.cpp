#include "os/clock.h"

#include <time.h>

namespace lython {
namespace os {

int64_t process_cpu_ns() {
    timespec ts{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

bool localtime(std::time_t t, std::tm& out) { return localtime_r(&t, &out) != nullptr; }
bool gmtime(std::time_t t, std::tm& out) { return gmtime_r(&t, &out) != nullptr; }

std::string zone_name(std::tm const& local) { return local.tm_zone != nullptr ? local.tm_zone : ""; }

TimeZone time_zone() {
    TimeZone zone;
    tzset();
    zone.offset       = int64_t(::timezone);
    zone.has_daylight = int64_t(::daylight);
    zone.names[0] = tzname[0];
    zone.names[1] = tzname[1];
    return zone;
}

}  // namespace os
}  // namespace lython
