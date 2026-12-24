//
// time: python code compiled when the module is first imported (frozen.h),
// struct_time and the conversions on the clocks and the C library calls of the native _time module
// (time.cpp)
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

char const* const frozen_time = R"PY("""time: time access and conversions (the clocks of the native _time module)."""

import _time

time = _time.time
time_ns = _time.time_ns
monotonic = _time.monotonic
monotonic_ns = _time.monotonic_ns
perf_counter = _time.perf_counter
perf_counter_ns = _time.perf_counter_ns
process_time = _time.process_time
process_time_ns = _time.process_time_ns
sleep = _time.sleep
timezone = _time.timezone
altzone = timezone - 3600 if _time.daylight else timezone
daylight = _time.daylight
tzname = _time.tzname

_FIELDS = ('tm_year', 'tm_mon', 'tm_mday', 'tm_hour', 'tm_min', 'tm_sec', 'tm_wday', 'tm_yday',
           'tm_isdst')


class struct_time(tuple):
    """The time value as returned by gmtime(), localtime(), and strptime()"""

    n_sequence_fields = 9
    n_fields = 11
    n_unnamed_fields = 0

    def __new__(cls, seq, dict=None):
        seq = tuple(seq)
        if not 9 <= len(seq) <= 11:
            if len(seq) < 9:
                raise TypeError(f'time.struct_time() takes an at least 9-sequence ({len(seq)}-sequence given)')
            raise TypeError(f'time.struct_time() takes an at most 11-sequence ({len(seq)}-sequence given)')
        self = tuple.__new__(cls, seq[:9])
        self._zone = seq[9] if len(seq) > 9 else None
        self._gmtoff = seq[10] if len(seq) > 10 else None
        return self

    tm_year = property(lambda self: self[0])
    tm_mon = property(lambda self: self[1])
    tm_mday = property(lambda self: self[2])
    tm_hour = property(lambda self: self[3])
    tm_min = property(lambda self: self[4])
    tm_sec = property(lambda self: self[5])
    tm_wday = property(lambda self: self[6])
    tm_yday = property(lambda self: self[7])
    tm_isdst = property(lambda self: self[8])
    tm_zone = property(lambda self: self._zone)
    tm_gmtoff = property(lambda self: self._gmtoff)

    def __repr__(self):
        fields = ', '.join(f'{name}={value!r}' for name, value in zip(_FIELDS, self))
        return f'time.struct_time({fields})'

    def __reduce__(self):
        return (struct_time, (tuple(self) + (self._zone, self._gmtoff),))


def _seconds(secs):
    return time() if secs is None else secs


def gmtime(secs=None, /):
    """Convert seconds since the Epoch to a time tuple expressing UTC."""
    return struct_time(_time.tm(_seconds(secs), False))


def localtime(secs=None, /):
    """Convert seconds since the Epoch to a time tuple expressing local time."""
    return struct_time(_time.tm(_seconds(secs), True))


def mktime(t, /):
    """Convert a time tuple in local time to seconds since the Epoch."""
    return _time.mktime(tuple(t))


def strftime(format, t=None, /):
    """Convert a time tuple to a string according to a format specification."""
    if t is None:
        t = localtime()
    return _time.strftime(format, tuple(t))


_DAYS = ('Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat', 'Sun')
_MONTHS = ('Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec')


def asctime(t=None, /):
    """Convert a time tuple to a string, e.g. 'Sat Jun 06 16:26:11 1998'."""
    if t is None:
        t = localtime()
    t = tuple(t)
    return (f'{_DAYS[t[6]]} {_MONTHS[t[1] - 1]} {t[2]:2d} {t[3]:02d}:{t[4]:02d}:{t[5]:02d} {t[0]}')


def ctime(secs=None, /):
    """Convert a time in seconds since the Epoch to a string in local time."""
    return asctime(localtime(secs))


def get_clock_info(name):
    from types import SimpleNamespace
    clocks = {
        'time': ('clock_gettime(CLOCK_REALTIME)', False, True),
        'monotonic': ('clock_gettime(CLOCK_MONOTONIC)', True, False),
        'perf_counter': ('clock_gettime(CLOCK_MONOTONIC)', True, False),
        'process_time': ('clock_gettime(CLOCK_PROCESS_CPUTIME_ID)', True, False),
    }
    if name not in clocks:
        raise ValueError('unknown clock')
    implementation, monotonic, adjustable = clocks[name]
    return SimpleNamespace(implementation=implementation, monotonic=monotonic,
                           adjustable=adjustable, resolution=1e-09)
)PY";

}  // namespace rvm
}  // namespace lython
