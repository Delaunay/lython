#pragma once

// The clocks and the time zone of the host (the time module). The calls that read or set the
// time zone of the C library are not thread safe: the caller serializes them (rvm/time.cpp).
//
//   clock.cpp          utc_offset (the same everywhere)
//   clock_posix.cpp    clock_gettime, localtime_r / gmtime_r, tzset, tzname, tm_zone
//   clock_windows.cpp  GetProcessTimes, localtime_s / gmtime_s, _tzset, _get_tzname

#include <cstdint>
#include <ctime>
#include <string>

namespace lython {
namespace os {

// the CPU time of the process, in nanoseconds
int64_t process_cpu_ns();

// false when t cannot be converted
bool localtime(std::time_t t, std::tm& out);
bool gmtime(std::time_t t, std::tm& out);

// the abbreviation of the time zone of a local time (tm.tm_zone)
std::string zone_name(std::tm const& local);
// the offset of a local time to UTC in seconds, east positive (tm.tm_gmtoff)
int64_t utc_offset(std::tm const& local, std::time_t t);

// (not timezone / daylight / tzname: macros of the CRT of MSVC)
struct TimeZone {
    int64_t     offset       = 0;  // seconds west of UTC, without daylight saving (time.timezone)
    int64_t     has_daylight = 0;  // nonzero when the zone has a daylight saving time (time.daylight)
    std::string names[2];          // standard and daylight abbreviations (time.tzname)
};

// tzset, then the time zone of the C library
TimeZone time_zone();

}  // namespace os
}  // namespace lython
