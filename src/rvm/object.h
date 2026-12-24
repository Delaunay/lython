#pragma once

// Helpers shared by the object protocol and the builtins

#include "rvm/value.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lython {
namespace rvm {

struct VM;

// utf-8
int                           utf8_char_size(unsigned char c);
std::vector<std::string_view> utf8_chars(std::string_view text);
uint32_t                      utf8_decode(std::string_view c);
std::string                   utf8_encode(uint32_t cp);

// python's repr of floats and strings
std::string float_repr(double d);
std::string string_repr(std::string_view s);
std::string bytes_repr(std::string_view s);
// escapes the non ascii characters of a repr like python's ascii(): \xhh, \uhhhh, \Uhhhhhhhh
std::string ascii_escape(std::string_view text);
std::string complex_repr(double real, double imag);

// float value of an int, bool, float or arbitrary precision int (OverflowError if too large)
double real_value(VM& vm, TValue v);

// resolve slice bounds for a sequence of `length` items
void slice_indices(VM& vm, Slice* s, int64_t length, int64_t& start, int64_t& stop, int64_t& step);

// "%d %s" % args
// bytes % args formats the latin-1 text with hooks: `lookup` finds the value of a `%(key)`
// (the key as text) in the mapping, `convert` turns the value of each conversion (`type`:
// s, a, c, d, ...) into the one str % formats
struct PercentHooks {
    std::function<TValue(std::string const& key)>  lookup;
    std::function<TValue(TValue value, char type)> convert;
};
std::string percent_format(VM& vm, std::string const& fmt, TValue args, PercentHooks const* hooks = nullptr);

// "{} {name}".format(*args, **kwargs)
// key.__index__() for an index (what: "list" in the TypeError of a bad index)
int64_t to_index(VM& vm, TValue key, const char* what);
// fmt.format(*args[first:], **kwargs), fmt.format_map(mapping) when mapping is not undef
std::string str_format(VM& vm, std::string const& fmt, CallArgs const& args, int first,
                       TValue mapping = TValue::undef());

// locals() of a frame (frame.f_locals), a new dict when frame is null
TValue frame_locals(VM& vm, Frame* frame);

// sys.cpp: the native modules sys, builtins, importlib and builtins.__import__
TValue module_sys(VM& vm, TValue, CallArgs const& args);
TValue module_builtins(VM& vm, TValue, CallArgs const& args);
TValue module_importlib(VM& vm, TValue, CallArgs const& args);
TValue fn_import(VM& vm, TValue, CallArgs const& args);

// generators and coroutines (builtins.cpp)
// gen.throw(exc) (raw: the arguments of throw()), false when the generator finished
bool gen_throw(VM& vm, Generator* gen, TValue exc, std::vector<TValue> const& raw, TValue& out);
void gen_close(VM& vm, Generator* gen);
// the awaitables of the coroutines and async generators (coroutine_wrapper, asend, athrow,
// anext): one step sending `sent` or throwing `thrown` (raw: the arguments of throw(), may be
// null), true when it yields `out`, false when it completed with the value `out`
bool is_awaitable_kind(Iterator* it);
bool awaitable_send(VM& vm, Iterator* it, TValue sent, TValue thrown, std::vector<TValue> const* raw, TValue& out);

// asyncio (asyncio.cpp): the module, on the libuv event loop of the VM (uvloop.cpp)
TValue module_asyncio(VM& vm, TValue, CallArgs const& args);
TValue module_uv(VM& vm, TValue, CallArgs const& args);
void   destroy_uv(struct UVState* state);

// _random (random.cpp): the Mersenne Twister of the random module
TValue module_random_native(VM& vm, TValue, CallArgs const& args);
// _time (time.cpp): the clocks and calendar functions of the time module
TValue module_time_native(VM& vm, TValue, CallArgs const& args);

}  // namespace rvm
}  // namespace lython
