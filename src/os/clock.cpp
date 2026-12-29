#include "os/clock.h"

// The part of the clock layer that is the same on every system (see clock.h)

namespace lython {
namespace os {

namespace {

// the days from 1970-01-01 to a date of the proleptic gregorian calendar (H. Hinnant's
// days_from_civil)
int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {
    y -= m <= 2;
    int64_t const era = (y >= 0 ? y : y - 399) / 400;
    int64_t const yoe = y - era * 400;
    int64_t const doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t const doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

}  // namespace

// the local time read as UTC, minus the instant: what tm_gmtoff holds where it exists
int64_t utc_offset(std::tm const& local, std::time_t t) {
    int64_t days = days_from_civil(int64_t(local.tm_year) + 1900, int64_t(local.tm_mon) + 1, local.tm_mday);
    int64_t secs = days * 86400 + int64_t(local.tm_hour) * 3600 + int64_t(local.tm_min) * 60 + local.tm_sec;
    return secs - int64_t(t);
}

}  // namespace os
}  // namespace lython
