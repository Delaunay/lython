#pragma once

// Helpers shared by the object protocol and the builtins

#include "rvm/opcodes.h"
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

// bytes, bytearray and memoryview (bytes.cpp)
TValue      ctor_bytes(VM& vm, TValue cls, CallArgs const& args);
TValue      ctor_bytearray(VM& vm, TValue cls, CallArgs const& args);
TValue      ctor_memoryview(VM& vm, TValue cls, CallArgs const& args);
std::string bytearray_repr(VM& vm, TValue v);
// a + b, a * n, a % args of a bytes / bytearray a (undef: not handled)
TValue      bytes_binop(VM& vm, OpCode op, TValue a, TValue b);
// bytearray += b, *= n in place (undef: not handled)
TValue      bytearray_inplace(VM& vm, OpCode op, TValue a, TValue b);
// the comparison of bytes-like objects: 1 / 0, -1 when not handled
int         bytes_compare(VM& vm, OpCode op, TValue a, TValue b);
bool        bytes_contains(VM& vm, TValue container, TValue item);
// the item protocol of bytearray and memoryview
TValue      buffer_getitem(VM& vm, TValue obj, TValue key);
void        buffer_setitem(VM& vm, TValue obj, TValue key, TValue value);
void        buffer_delitem(VM& vm, TValue obj, TValue key);
int64_t     buffer_len(VM& vm, TValue obj);
uint64_t    memoryview_hash(VM& vm, TValue obj);
// python's hashes of bytes and str (PYTHONHASHSEED=0)
uint64_t    bytes_hash(std::string_view data);
uint64_t    str_hash(std::string_view utf8, bool ascii);
bool        buffer_next(VM& vm, Iterator* it, TValue& out);
// the codecs (builtins.cpp): utf-8 text to bytes, bytes to utf-8 text (errors: the handler)
std::string encode_text(VM& vm, std::string const& text, std::string encoding);
std::string encode_text(VM& vm, std::string const& text, std::string encoding, std::string const& errors);
std::string decode_bytes(VM& vm, std::string const& data, std::string encoding);
std::string decode_bytes(VM& vm, std::string const& data, std::string encoding, std::string const& errors);
std::string bytes_percent_format(VM& vm, std::string const& fmt, TValue args);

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

TValue module_loop(VM& vm, TValue, CallArgs const& args);  // loop.cpp

// _random (random.cpp): the Mersenne Twister of the random module
TValue module_random_native(VM& vm, TValue, CallArgs const& args);
// _time (time.cpp): the clocks and calendar functions of the time module
TValue module_time_native(VM& vm, TValue, CallArgs const& args);
TValue module_os_native(VM& vm, TValue, CallArgs const& args);
TValue module_errno(VM& vm, TValue, CallArgs const& args);
// _json (json.cpp): the scanner and encoder of the json module
TValue module_json_native(VM& vm, TValue, CallArgs const& args);
// _regex (re.cpp): the regular expressions of the re module
TValue module_regex_native(VM& vm, TValue, CallArgs const& args);
// the unicode character classes and simple case mapping of str (builtins.cpp)
bool     unicode_isalnum(uint32_t c);
bool     unicode_isdecimal(uint32_t c);
bool     unicode_isspace(uint32_t c);
uint32_t unicode_lower(uint32_t c);
uint32_t unicode_upper(uint32_t c);
// threads (threads.cpp): VMs on other threads, channels, shared memory and atomics
TValue module_threads(VM& vm, TValue, CallArgs const& args);

}  // namespace rvm
}  // namespace lython
