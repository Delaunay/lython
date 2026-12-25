//
// bytes, bytearray and memoryview: the python types on the buffer classes of src/buffer
//
// buffer::ByteArray / buffer::MemoryView hold the bytes, the views and the algorithms; this file
// converts the python arguments, translates buffer::Error into python exceptions and makes the
// results (a method of a bytearray returns a bytearray where python does).
//

#include "buffer/bytes_ops.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include <algorithm>
#include <cstring>

namespace lython {
namespace rvm {

namespace ops = buffer::ops;

namespace {

TValue obj(GCObject* o) { return TValue::object(o); }

[[noreturn]] void raise_error(VM& vm, buffer::Error const& err) {
    Class* cls = vm.b.ValueError;
    switch (err.kind) {
    case buffer::ErrorKind::BufferError: cls = vm.b.BufferError; break;
    case buffer::ErrorKind::ValueError: cls = vm.b.ValueError; break;
    case buffer::ErrorKind::IndexError: cls = vm.b.IndexError; break;
    case buffer::ErrorKind::TypeError: cls = vm.b.TypeError; break;
    case buffer::ErrorKind::OverflowError: cls = vm.b.OverflowError; break;
    case buffer::ErrorKind::NotImplementedError: cls = vm.b.NotImplementedError; break;
    }
    vm.raise(cls, err.message);
}

// runs fn, the buffer errors become python exceptions
template <typename F>
auto guard(VM& vm, F&& fn) -> decltype(fn()) {
    try {
        return fn();
    } catch (buffer::Error const& err) {
        raise_error(vm, err);
    }
}

// Arguments of a method, handles unbound calls: bytes.upper(b)
struct Params {
    Params(VM& vm, TValue bound, CallArgs const& args, const char* name): vm(vm), raw(args), name(name) {
        if (bound.is_undef()) {
            if (args.npos == 0) {
                vm.raise(vm.b.TypeError, std::string(name) + "() needs an argument");
            }
            self = args.pos[0];
            pos  = args.pos + 1;
            n    = args.npos - 1;
        } else {
            self = bound;
            pos  = args.pos;
            n    = args.npos;
        }
    }

    TValue operator[](int i) const { return pos[i]; }
    int    size() const { return n; }

    TValue arg(int i, const char* key, TValue def = TValue::undef()) const {
        if (i < n) {
            return pos[i].is_undef() ? def : pos[i];  // undef: skipped by keywords (VM::check_keywords)
        }
        if (TValue const* v = raw.keyword(key)) {
            return *v;
        }
        return def;
    }

    void count(int min, int max) const {
        if (n >= min && n <= max) {
            return;
        }
        if (min == max) {
            vm.raise(vm.b.TypeError, std::string(name) + "() takes exactly " + std::to_string(min) + " argument" +
                                         (min == 1 ? "" : "s") + " (" + std::to_string(n) + " given)");
        }
        if (n < min) {
            vm.raise(vm.b.TypeError, std::string(name) + "() takes at least " + std::to_string(min) + " argument" +
                                         (min == 1 ? "" : "s") + " (" + std::to_string(n) + " given)");
        }
        vm.raise(vm.b.TypeError, std::string(name) + "() takes at most " + std::to_string(max) + " argument" +
                                     (max == 1 ? "" : "s") + " (" + std::to_string(n) + " given)");
    }

    VM&             vm;
    CallArgs const& raw;
    const char*     name;
    TValue          self;
    TValue const*   pos = nullptr;
    int             n   = 0;
};

#define METHOD(name) TValue name(VM& vm, TValue bound, CallArgs const& args)

bool is_int_like(VM& vm, TValue v) {
    TValue method;
    v = vm.plain(v);
    return v.is_integral() || v.is<Long>() || (v.is<Instance>() && vm.special(v, vm.names.__index__, method));
}

// an int argument (__index__): OverflowError when it does not fit
int64_t index_arg(VM& vm, TValue v) {
    v = vm.plain(v);
    if (v.is_integral()) {
        return v.as_int();
    }
    if (v.is<Long>()) {
        vm.raise(vm.b.OverflowError, "Python int too large to convert to C ssize_t");
    }
    TValue method;
    if (vm.special(v, vm.names.__index__, method)) {
        TValue r = vm.call(method, {});
        if (r.is_integral()) {
            return r.as_int();
        }
        vm.raise(vm.b.OverflowError, "Python int too large to convert to C ssize_t");
    }
    vm.raise(vm.b.TypeError, "'" + vm.type_name(v) + "' object cannot be interpreted as an integer");
}

// a start / end argument of find, count...: None, an int (clamped) or __index__
int64_t slice_arg(VM& vm, TValue v, int64_t def) {
    if (v.is_undef() || v.is_none()) {
        return def;
    }
    v = vm.plain(v);
    if (v.is_integral()) {
        return v.as_int();
    }
    if (v.is<Long>()) {
        return v.as<Long>()->value.negative() ? INT64_MIN : INT64_MAX;
    }
    TValue method;
    if (vm.special(v, vm.names.__index__, method)) {
        TValue r = vm.call(method, {});
        if (r.is<Long>()) {
            return r.as<Long>()->value.negative() ? INT64_MIN : INT64_MAX;
        }
        return r.as_int();
    }
    vm.raise(vm.b.TypeError, "slice indices must be integers or None or have an __index__ method");
}

// the start, stop and step of a slice, unadjusted (python's PySlice_Unpack: None is a bound
// beyond the sequence), for buffer::adjust_slice
void unpack_slice(VM& vm, Slice* s, int64_t& start, int64_t& stop, int64_t& step) {
    step = slice_arg(vm, s->step, 1);
    if (step == 0) {
        vm.raise(vm.b.ValueError, "slice step cannot be zero");
    }
    if (step < -INT64_MAX) {
        step = -INT64_MAX;
    }
    start = slice_arg(vm, s->start, step < 0 ? INT64_MAX : 0);
    stop  = slice_arg(vm, s->stop, step < 0 ? INT64_MIN : INT64_MAX);
}

// a byte value (bytearray items): an int in range(256)
uint8_t byte_value(VM& vm, TValue v) {
    v = vm.plain(v);
    if (v.is<Long>()) {
        vm.raise(vm.b.ValueError, "byte must be in range(0, 256)");
    }
    if (!is_int_like(vm, v)) {
        vm.raise(vm.b.TypeError, "'" + vm.type_name(v) + "' object cannot be interpreted as an integer");
    }
    int64_t i = index_arg(vm, v);
    return guard(vm, [&] { return buffer::ByteArray::check_byte(i); });
}

// The bytes of a bytes-like argument (bytes, bytearray, a contiguous memoryview...); a non
// contiguous view is copied. `hold` keeps the export while the native runs.
struct BytesArg {
    std::string_view   data;
    std::string        copy;
    buffer::MemoryView hold;
};

bool bytes_like(VM& vm, TValue v, BytesArg& out) {
    if (v.is<Bytes>()) {
        out.data = v.as<Bytes>()->data;
        return true;
    }
    if (v.is<ByteArray>()) {
        out.data = v.as<ByteArray>()->data.view();
        return true;
    }
    buffer::MemoryView view;
    if (!vm.get_buffer(v, view)) {
        return false;
    }
    guard(vm, [&] {
        buffer::View const& b = view.view();
        if (b.c_contiguous()) {
            out.data = std::string_view(reinterpret_cast<char const*>(b.buf), b.len);
        } else {
            out.copy = b.tobytes();
            out.data = out.copy;
        }
    });
    out.hold = std::move(view);
    return true;
}

// a bytes-like argument (TypeError "a bytes-like object is required, not 'str'")
std::string_view bytes_arg(VM& vm, TValue v, BytesArg& out) {
    if (!bytes_like(vm, v, out)) {
        vm.raise(vm.b.TypeError, "a bytes-like object is required, not '" + vm.type_name(v) + "'");
    }
    return out.data;
}

// the argument of find, count, index...: a bytes-like object or an int in range(256)
std::string_view sub_arg(VM& vm, TValue v, BytesArg& out) {
    if (is_int_like(vm, v)) {
        int64_t i = vm.plain(v).is<Long>() ? 256 : index_arg(vm, v);
        if (i < 0 || i > 255) {
            vm.raise(vm.b.ValueError, "byte must be in range(0, 256)");
        }
        out.copy = std::string(1, char(i));
        out.data = out.copy;
        return out.data;
    }
    if (!bytes_like(vm, v, out)) {
        vm.raise(vm.b.TypeError,
                 "argument should be integer or bytes-like object, not '" + vm.type_name(v) + "'");
    }
    return out.data;
}

bool is_bytearray(TValue v) { return v.is<ByteArray>(); }

// the bytes of self: a bytes or a bytearray (the type of the method otherwise)
std::string_view self_bytes(VM& vm, TValue self, const char* name, bool want_bytearray) {
    if (self.is<Bytes>() && !want_bytearray) {
        return self.as<Bytes>()->data;
    }
    if (self.is<ByteArray>() && want_bytearray) {
        return self.as<ByteArray>()->data.view();
    }
    const char* owner = want_bytearray ? "bytearray" : "bytes";
    vm.raise(vm.b.TypeError, std::string("descriptor '") + name + "' for '" + owner +
                                 "' objects doesn't apply to a '" + vm.type_name(self) + "' object");
}

// a new bytes or bytearray, like self
TValue like(VM& vm, TValue self, std::string data) {
    if (self.is<ByteArray>()) {
        return vm.new_bytearray(buffer::ByteArray(std::string_view(data)));
    }
    return vm.new_bytes(std::move(data));
}

TValue like(VM& vm, TValue self, std::string_view data) { return like(vm, self, std::string(data)); }

TValue list_of(VM& vm, TValue self, std::vector<std::string_view> const& parts) {
    std::vector<TValue> items;
    items.reserve(parts.size());
    for (std::string_view p: parts) {
        items.push_back(like(vm, self, p));
    }
    return obj(vm.new_list(std::move(items)));
}

// the bytes of an iterable of ints (bytes([1, 2]), bytearray.extend(range(3)))
// (bytes(): "bytes must be in range(0, 256)", python's message for bytes)
std::string bytes_of_iterable(VM& vm, TValue iterable, bool bytes = false) {
    std::string out;
    for (TValue const& item: vm.to_vector(iterable)) {
        if (bytes) {
            TValue v = vm.plain(item);
            if (v.is<Long>() || (v.is_integral() && (v.as_int() < 0 || v.as_int() > 255))) {
                vm.raise(vm.b.ValueError, "bytes must be in range(0, 256)");
            }
        }
        out += char(byte_value(vm, item));
    }
    return out;
}

// the bytes of the value assigned to a bytearray slice
std::string assigned_bytes(VM& vm, TValue value) {
    BytesArg arg;
    if (bytes_like(vm, value, arg)) {
        return std::string(arg.data);
    }
    if (value.is<String>() || is_int_like(vm, value) || value.is_number() || value.is<Complex>()) {
        vm.raise(vm.b.TypeError, "can assign only bytes, buffers, or iterables of ints in range(0, 256)");
    }
    return bytes_of_iterable(vm, value);
}

std::string text_arg(VM& vm, TValue v, const char* fn, const char* name) {
    v = vm.plain(v);
    if (!v.is<String>()) {
        vm.raise(vm.b.TypeError,
                 std::string(fn) + "() argument '" + name + "' must be str, not " + vm.type_name(v));
    }
    return v.as<String>()->data;
}

// sep and bytes_per_sep of hex(): sep a str or bytes of one ASCII character
void hex_args(VM& vm, Params const& p, std::string& sep, int64_t& per) {
    TValue s = p.arg(0, "sep");
    TValue n = p.arg(1, "bytes_per_sep");
    per      = n.is_undef() ? 1 : index_arg(vm, n);
    if (s.is_undef()) {
        return;
    }
    s = vm.plain(s);
    if (s.is<String>()) {
        sep = s.as<String>()->data;
        if (String* str = s.as<String>(); str->length != 1) {
            vm.raise(vm.b.ValueError, "sep must be length 1.");
        }
    } else {
        BytesArg arg;
        if (!bytes_like(vm, s, arg)) {
            vm.len(s);  // python: object of type 'int' has no len()
            vm.raise(vm.b.TypeError, "sep must be str or bytes.");
        }
        sep = std::string(arg.data);
        if (sep.size() != 1) {
            vm.raise(vm.b.ValueError, "sep must be length 1.");
        }
    }
    if ((unsigned char)(sep[0]) >= 0x80) {
        vm.raise(vm.b.ValueError, "sep must be ASCII.");
    }
}

// the fill byte of center / ljust / rjust: a bytes or bytearray of length 1
char fill_arg(VM& vm, Params const& p, const char* name) {
    TValue fill = p.arg(1, "fillchar");
    if (fill.is_undef()) {
        return ' ';
    }
    std::string_view f;
    if (fill.is<Bytes>()) {
        f = fill.as<Bytes>()->data;
    } else if (fill.is<ByteArray>()) {
        f = fill.as<ByteArray>()->data.view();
    } else {
        vm.raise(vm.b.TypeError, std::string(name) + "() argument 2 must be a byte string of length 1, not " +
                                     vm.type_name(fill));
    }
    if (f.size() != 1) {
        vm.raise(vm.b.TypeError, std::string(name) + "() argument 2 must be a byte string of length 1, not " +
                                     vm.type_name(fill));
    }
    return f[0];
}

}  // namespace

// =============================================================================
// The buffer protocol
// =============================================================================

TValue VM::new_bytearray(buffer::ByteArray data) {
    ByteArray* ba = alloc<ByteArray>();
    ba->data      = std::move(data);
    return TValue::object(ba);
}

TValue VM::new_memoryview(buffer::MemoryView view, TValue source) {
    MemoryView* mv = alloc<MemoryView>();
    mv->view       = std::move(view);
    mv->obj        = source;
    return TValue::object(mv);
}

bool VM::get_buffer(TValue v, buffer::MemoryView& out) {
    if (!v.is_obj()) {
        return false;
    }
    if (v.is<Bytes>()) {
        std::string& data = v.as<Bytes>()->data;
        out = buffer::MemoryView::of_memory(reinterpret_cast<uint8_t*>(data.data()), data.size(), true);
        return true;
    }
    if (v.is<MemoryView>()) {
        MemoryView* mv = v.as<MemoryView>();
        guard(*this, [&] { mv->view.view(); });  // released: ValueError
        out = mv->view;
        return true;
    }
    if (buffer::Exporter* exporter = v.o->buffer_exporter()) {
        out = guard(*this, [&] { return buffer::MemoryView(*exporter); });
        return true;
    }
    return false;
}

// the object a new view of v views (memoryview(m).obj is m.obj)
static TValue view_source(TValue v) { return v.is<MemoryView>() ? v.as<MemoryView>()->obj : v; }

// =============================================================================
// Constructors
// =============================================================================

std::string encode_text(VM& vm, std::string const& text, std::string encoding, std::string const& errors);

TValue ctor_bytes(VM& vm, TValue cls, CallArgs const& args) {
    if (args.npos > 3) {
        vm.raise(vm.b.TypeError, "bytes() takes at most 3 arguments (" + std::to_string(args.npos) + " given)");
    }
    auto get = [&](int i, const char* key) {
        if (i < args.npos) {
            return args.pos[i];
        }
        TValue const* v = args.keyword(key);
        return v != nullptr ? *v : TValue::undef();
    };
    TValue source = get(0, "source");
    TValue enc    = get(1, "encoding");
    TValue errors = get(2, "errors");
    if (source.is_undef()) {
        if (!enc.is_undef() || !errors.is_undef()) {
            vm.raise(vm.b.TypeError, !enc.is_undef() ? "encoding without a string argument"
                                                     : "errors without a string argument");
        }
        return vm.new_bytes("");
    }
    if (source.is<String>()) {
        if (enc.is_undef()) {
            vm.raise(vm.b.TypeError, "string argument without an encoding");
        }
        return vm.new_bytes(encode_text(vm, source.as<String>()->data, text_arg(vm, enc, "bytes", "encoding"),
                                        errors.is_undef() ? "strict" : text_arg(vm, errors, "bytes", "errors")));
    }
    if (!enc.is_undef()) {
        vm.raise(vm.b.TypeError, "encoding without a string argument");
    }
    if (!errors.is_undef()) {
        vm.raise(vm.b.TypeError, "errors without a string argument");
    }
    if (source.is<Bytes>() && source.o->subclass == nullptr) {
        return source;
    }
    TValue method;
    if (vm.special(source, vm.intern("__bytes__"), method)) {
        TValue r = vm.call(method, {});
        if (!r.is<Bytes>()) {
            vm.raise(vm.b.TypeError, "__bytes__ returned non-bytes (type " + vm.type_name(r) + ")");
        }
        return r;
    }
    BytesArg arg;
    if (bytes_like(vm, source, arg)) {
        return vm.new_bytes(std::string(arg.data));
    }
    if (is_int_like(vm, source)) {
        int64_t n = index_arg(vm, source);
        if (n < 0) {
            vm.raise(vm.b.ValueError, "negative count");
        }
        vm.check_size(std::size_t(n));
        return vm.new_bytes(std::string(std::size_t(n), '\0'));
    }
    TValue iter_method;
    if (source.is_number() || source.is<Complex>() ||
        (source.is<Instance>() && !vm.special(source, vm.names.__iter__, iter_method) &&
         !vm.special(source, vm.names.__getitem__, iter_method))) {
        vm.raise(vm.b.TypeError, "cannot convert '" + vm.type_name(source) + "' object to bytes");
    }
    return vm.new_bytes(bytes_of_iterable(vm, source, true));
}

// the content of bytearray(source, encoding, errors)
static std::string bytearray_content(VM& vm, CallArgs const& args, TValue const* pos, int npos) {
    if (npos > 3) {
        vm.raise(vm.b.TypeError,
                 "bytearray() takes at most 3 arguments (" + std::to_string(npos) + " given)");
    }
    auto get = [&](int i, const char* key) {
        if (i < npos) {
            return pos[i];
        }
        TValue const* v = args.keyword(key);
        return v != nullptr ? *v : TValue::undef();
    };
    TValue source = get(0, "source");
    TValue enc    = get(1, "encoding");
    TValue errors = get(2, "errors");
    if (source.is_undef()) {
        if (!enc.is_undef() || !errors.is_undef()) {
            vm.raise(vm.b.TypeError, !enc.is_undef() ? "encoding without a string argument"
                                                     : "errors without a string argument");
        }
        return std::string();
    }
    if (source.is<String>()) {
        if (enc.is_undef()) {
            vm.raise(vm.b.TypeError, "string argument without an encoding");
        }
        return encode_text(vm, source.as<String>()->data, text_arg(vm, enc, "bytearray", "encoding"),
                           errors.is_undef() ? "strict" : text_arg(vm, errors, "bytearray", "errors"));
    }
    if (!enc.is_undef()) {
        vm.raise(vm.b.TypeError, "encoding without a string argument");
    }
    if (!errors.is_undef()) {
        vm.raise(vm.b.TypeError, "errors without a string argument");
    }
    if (is_int_like(vm, source)) {
        int64_t n = index_arg(vm, source);
        if (n < 0) {
            vm.raise(vm.b.ValueError, "negative count");
        }
        vm.check_size(std::size_t(n));
        return std::string(std::size_t(n), '\0');
    }
    BytesArg arg;
    if (bytes_like(vm, source, arg)) {
        return std::string(arg.data);
    }
    TValue iter_method;
    if (source.is_number() || source.is<Complex>() ||
        (source.is<Instance>() && !vm.special(source, vm.names.__iter__, iter_method) &&
         !vm.special(source, vm.names.__getitem__, iter_method))) {
        vm.raise(vm.b.TypeError, "cannot convert '" + vm.type_name(source) + "' object to bytearray");
    }
    return bytes_of_iterable(vm, source);
}

TValue ctor_bytearray(VM& vm, TValue cls, CallArgs const& args) {
    std::string content = bytearray_content(vm, args, args.pos, args.npos);
    return vm.new_bytearray(buffer::ByteArray(std::string_view(content)));
}

// bytearray.__init__(self, source, encoding, errors): replaces the content (subclasses)
static METHOD(bytearray_init) {
    Params p(vm, bound, args, "__init__");
    if (!p.self.is<ByteArray>()) {
        vm.raise(vm.b.TypeError, "descriptor '__init__' requires a 'bytearray' object");
    }
    std::string content = bytearray_content(vm, args, p.pos, p.n);
    guard(vm, [&] { p.self.as<ByteArray>()->data.assign(content); });
    return TValue::none();
}

TValue ctor_memoryview(VM& vm, TValue cls, CallArgs const& args) {
    TValue source = args.npos > 0 ? args.pos[0] : TValue::undef();
    if (source.is_undef()) {
        if (TValue const* v = args.keyword("object")) {
            source = *v;
        }
    }
    if (args.npos > 1 || source.is_undef()) {
        vm.raise(vm.b.TypeError, args.npos > 1 ? "memoryview() takes exactly one argument (" +
                                                     std::to_string(args.npos) + " given)"
                                               : "memoryview() missing required argument 'object' (pos 1)");
    }
    buffer::MemoryView view;
    if (!vm.get_buffer(source, view)) {
        vm.raise(vm.b.TypeError, "memoryview: a bytes-like object is required, not '" + vm.type_name(source) + "'");
    }
    return vm.new_memoryview(std::move(view), view_source(source));
}

// =============================================================================
// bytes and bytearray methods
// =============================================================================

namespace {

constexpr char name_upper[] = "upper";
constexpr char name_lower[] = "lower";
constexpr char name_swapcase[] = "swapcase";
constexpr char name_capitalize[] = "capitalize";
constexpr char name_title[] = "title";
constexpr char name_isalnum[] = "isalnum";
constexpr char name_isalpha[] = "isalpha";
constexpr char name_isascii[] = "isascii";
constexpr char name_isdigit[] = "isdigit";
constexpr char name_islower[] = "islower";
constexpr char name_isupper[] = "isupper";
constexpr char name_isspace[] = "isspace";
constexpr char name_istitle[] = "istitle";

// the methods of both types: `B` is true for the bytearray version
template <bool B>
struct Common {
    // find / rfind / index / rindex / count: sub, start, end
    static void search_args(VM& vm, Params const& p, BytesArg& sub, int64_t& start, int64_t& end) {
        if (p.size() < 1 || p.size() > 3) {
            p.count(1, 3);
        }
        start = p.size() > 1 ? slice_arg(vm, p[1], 0) : 0;
        end   = p.size() > 2 ? slice_arg(vm, p[2], INT64_MAX) : INT64_MAX;
        sub_arg(vm, p[0], sub);
    }

    template <bool Reverse, bool Raise>
    static METHOD(find) {
        const char* name = Reverse ? (Raise ? "rindex" : "rfind") : (Raise ? "index" : "find");
        Params      p(vm, bound, args, name);
        BytesArg    sub;
        int64_t     start, end;
        search_args(vm, p, sub, start, end);
        std::string_view s   = self_bytes(vm, p.self, name, B);
        int64_t          pos = Reverse ? ops::rfind(s, sub.data, start, end) : ops::find(s, sub.data, start, end);
        if (Raise && pos < 0) {
            vm.raise(vm.b.ValueError, "subsection not found");
        }
        return TValue::integer(pos);
    }

    static METHOD(count) {
        Params   p(vm, bound, args, "count");
        BytesArg sub;
        int64_t  start, end;
        search_args(vm, p, sub, start, end);
        return TValue::integer(ops::count(self_bytes(vm, p.self, "count", B), sub.data, start, end));
    }

    template <bool Suffix>
    static METHOD(affix) {
        const char* name = Suffix ? "endswith" : "startswith";
        Params      p(vm, bound, args, name);
        p.count(1, 3);
        int64_t             start = p.size() > 1 ? slice_arg(vm, p[1], 0) : 0;
        int64_t             end   = p.size() > 2 ? slice_arg(vm, p[2], INT64_MAX) : INT64_MAX;
        std::vector<TValue> options;
        if (p[0].is<Tuple>()) {
            options = p[0].as<Tuple>()->items;
        } else {
            options.push_back(p[0]);
        }
        std::vector<BytesArg> affixes(options.size());
        for (std::size_t k = 0; k < options.size(); k++) {
            if (!bytes_like(vm, options[k], affixes[k])) {
                if (p[0].is<Tuple>()) {
                    vm.raise(vm.b.TypeError, std::string("a bytes-like object is required, not '") +
                                                 vm.type_name(options[k]) + "'");
                }
                vm.raise(vm.b.TypeError, std::string(name) + " first arg must be bytes or a tuple of bytes, not " +
                                             vm.type_name(options[k]));
            }
        }
        std::string_view s = self_bytes(vm, p.self, name, B);
        for (BytesArg const& a: affixes) {
            if (Suffix ? ops::endswith(s, a.data, start, end) : ops::startswith(s, a.data, start, end)) {
                return TValue::boolean(true);
            }
        }
        return TValue::boolean(false);
    }

    template <bool Reverse>
    static METHOD(split) {
        const char* name = Reverse ? "rsplit" : "split";
        Params      p(vm, bound, args, name);
        p.count(0, 2);
        TValue   sep      = p.arg(0, "sep", TValue::none());
        TValue   maxsplit = p.arg(1, "maxsplit");
        int64_t  limit    = maxsplit.is_undef() ? -1 : index_arg(vm, maxsplit);
        BytesArg arg;
        if (!sep.is_none()) {
            bytes_arg(vm, sep, arg);
        }
        std::string_view s = self_bytes(vm, p.self, name, B);
        return guard(vm, [&] {
            std::string_view const* d     = sep.is_none() ? nullptr : &arg.data;
            auto                    parts = Reverse ? ops::rsplit(s, d, limit) : ops::split(s, d, limit);
            return list_of(vm, p.self, parts);
        });
    }

    static METHOD(splitlines) {
        Params p(vm, bound, args, "splitlines");
        p.count(0, 1);
        TValue keep = p.arg(0, "keepends");
        bool   ends = !keep.is_undef() && vm.truthy(keep);
        return list_of(vm, p.self, ops::splitlines(self_bytes(vm, p.self, "splitlines", B), ends));
    }

    template <bool Reverse>
    static METHOD(partition) {
        const char* name = Reverse ? "rpartition" : "partition";
        Params      p(vm, bound, args, name);
        p.count(1, 1);
        BytesArg         sep;
        std::string_view d = bytes_arg(vm, p[0], sep);
        std::string_view s = self_bytes(vm, p.self, name, B);
        bool             found = false;
        auto parts = guard(vm, [&] { return Reverse ? ops::rpartition(s, d, found) : ops::partition(s, d, found); });
        std::vector<TValue> items;
        for (int k = 0; k < 3; k++) {
            // bytes: the part that is the whole string is self
            bool whole = !found && !B && p.self.o->subclass == nullptr && k == (Reverse ? 2 : 0);
            items.push_back(whole ? p.self : like(vm, p.self, parts[std::size_t(k)]));
        }
        return obj(vm.new_tuple(std::move(items)));
    }

    static METHOD(join) {
        Params p(vm, bound, args, "join");
        p.count(1, 1);
        std::vector<TValue> items = vm.to_vector(p[0]);
        PinVector           pin(vm, items);
        std::vector<BytesArg> parts(items.size());
        for (std::size_t k = 0; k < items.size(); k++) {
            if (!bytes_like(vm, items[k], parts[k])) {
                vm.raise(vm.b.TypeError, "sequence item " + std::to_string(k) + ": expected a bytes-like object, " +
                                             vm.type_name(items[k]) + " found");
            }
        }
        std::vector<std::string_view> views;
        for (BytesArg const& a: parts) {
            views.push_back(a.data);
        }
        return like(vm, p.self, ops::join(self_bytes(vm, p.self, "join", B), views));
    }

    static METHOD(replace) {
        Params p(vm, bound, args, "replace");
        p.count(2, 3);
        int64_t          count = p.size() > 2 ? index_arg(vm, p[2]) : -1;
        BytesArg         old, rep;
        std::string_view o = bytes_arg(vm, p[0], old);
        std::string_view r = bytes_arg(vm, p[1], rep);
        return like(vm, p.self, ops::replace(self_bytes(vm, p.self, "replace", B), o, r, count));
    }

    template <int Side>  // 0 both, 1 left, 2 right
    static METHOD(strip) {
        const char* name = Side == 0 ? "strip" : Side == 1 ? "lstrip" : "rstrip";
        Params      p(vm, bound, args, name);
        p.count(0, 1);
        TValue   chars = p.arg(0, "bytes", TValue::none());
        BytesArg arg;
        if (!chars.is_none()) {
            bytes_arg(vm, chars, arg);
        }
        std::string_view const* c = chars.is_none() ? nullptr : &arg.data;
        std::string_view        s = self_bytes(vm, p.self, name, B);
        return like(vm, p.self, Side == 0 ? ops::strip(s, c) : Side == 1 ? ops::lstrip(s, c) : ops::rstrip(s, c));
    }

    template <bool Suffix>
    static METHOD(remove_affix) {
        const char* name = Suffix ? "removesuffix" : "removeprefix";
        Params      p(vm, bound, args, name);
        p.count(1, 1);
        BytesArg         arg;
        std::string_view a = bytes_arg(vm, p[0], arg);
        std::string_view s = self_bytes(vm, p.self, name, B);
        std::string_view r = Suffix ? ops::removesuffix(s, a) : ops::removeprefix(s, a);
        if (!B && r.size() == s.size() && p.self.o->subclass == nullptr) {
            return p.self;
        }
        return like(vm, p.self, r);
    }

    template <std::string (*Fn)(std::string_view), const char* Name>
    static METHOD(transform) {
        Params p(vm, bound, args, Name);
        p.count(0, 0);
        return like(vm, p.self, Fn(self_bytes(vm, p.self, Name, B)));
    }

    template <bool (*Fn)(std::string_view), const char* Name>
    static METHOD(predicate) {
        Params p(vm, bound, args, Name);
        p.count(0, 0);
        return TValue::boolean(Fn(self_bytes(vm, p.self, Name, B)));
    }

    template <int Align>  // 0 center, 1 ljust, 2 rjust
    static METHOD(justify) {
        const char* name = Align == 0 ? "center" : Align == 1 ? "ljust" : "rjust";
        Params      p(vm, bound, args, name);
        p.count(1, 2);
        int64_t          width = index_arg(vm, p[0]);
        char             fill  = fill_arg(vm, p, name);
        std::string_view s     = self_bytes(vm, p.self, name, B);
        return like(vm, p.self, Align == 0   ? ops::center(s, width, fill)
                                : Align == 1 ? ops::ljust(s, width, fill)
                                             : ops::rjust(s, width, fill));
    }

    static METHOD(zfill) {
        Params p(vm, bound, args, "zfill");
        p.count(1, 1);
        int64_t width = index_arg(vm, p[0]);
        return like(vm, p.self, ops::zfill(self_bytes(vm, p.self, "zfill", B), width));
    }

    static METHOD(expandtabs) {
        Params p(vm, bound, args, "expandtabs");
        p.count(0, 1);
        TValue  size    = p.arg(0, "tabsize");
        int64_t tabsize = size.is_undef() ? 8 : index_arg(vm, size);
        return like(vm, p.self, ops::expandtabs(self_bytes(vm, p.self, "expandtabs", B), tabsize));
    }

    static METHOD(translate) {
        Params p(vm, bound, args, "translate");
        p.count(1, 2);
        TValue   table  = p[0];
        TValue   delete_ = p.arg(1, "delete");
        BytesArg t, d;
        if (!table.is_none()) {
            bytes_arg(vm, table, t);
        }
        if (!delete_.is_undef()) {
            bytes_arg(vm, delete_, d);
        }
        std::string_view s = self_bytes(vm, p.self, "translate", B);
        return guard(vm, [&] {
            return like(vm, p.self, ops::translate(s, table.is_none() ? nullptr : &t.data, d.data));
        });
    }

    static METHOD(hex) {
        Params p(vm, bound, args, "hex");
        p.count(0, 2);
        std::string sep;
        int64_t     per = 1;
        hex_args(vm, p, sep, per);
        return vm.str(ops::hex(self_bytes(vm, p.self, "hex", B), sep, per));
    }

    static METHOD(decode) {
        Params p(vm, bound, args, "decode");
        p.count(0, 2);
        TValue enc    = p.arg(0, "encoding");
        TValue errors = p.arg(1, "errors");
        std::string e = enc.is_undef() ? "utf-8" : text_arg(vm, enc, "decode", "encoding");
        std::string r = errors.is_undef() ? "strict" : text_arg(vm, errors, "decode", "errors");
        return vm.str(decode_bytes(vm, std::string(self_bytes(vm, p.self, "decode", B)), e, r));
    }
};

// bytes.fromhex / bytearray.fromhex (class methods: a subclass calls cls(result))
METHOD(bytes_fromhex) {
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "fromhex() takes exactly one argument (" + std::to_string(args.npos - 1) + " given)");
    }
    TValue cls = args[0];
    TValue arg = vm.plain(args[1]);
    if (!arg.is<String>()) {
        vm.raise(vm.b.TypeError, "fromhex() argument must be str, not " + vm.type_name(arg));
    }
    std::string bytes = guard(vm, [&] { return ops::fromhex(arg.as<String>()->data); });
    bool        array = cls.is<Class>() && vm.issubclass(cls.as<Class>(), vm.b.bytearray);
    TValue      value = array ? vm.new_bytearray(buffer::ByteArray(std::string_view(bytes))) : vm.new_bytes(bytes);
    if (cls.is<Class>() && cls.as<Class>() != vm.b.bytes && cls.as<Class>() != vm.b.bytearray) {
        return vm.call(cls, {value});
    }
    return value;
}

// bytes.maketrans(from, to) (static)
METHOD(bytes_maketrans) {
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "maketrans expected 2 arguments, got " + std::to_string(args.npos));
    }
    BytesArg from, to;
    bytes_arg(vm, args[0], from);
    bytes_arg(vm, args[1], to);
    return vm.new_bytes(guard(vm, [&] { return ops::maketrans(from.data, to.data); }));
}

// =============================================================================
// bytearray methods
// =============================================================================

buffer::ByteArray& self_array(VM& vm, TValue self, const char* name) {
    if (!self.is<ByteArray>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + name +
                                     "' for 'bytearray' objects doesn't apply to a '" + vm.type_name(self) +
                                     "' object");
    }
    return self.as<ByteArray>()->data;
}

// a resize refused while views are held: the unreachable views are released, then it is retried
template <typename F>
void mutate(VM& vm, TValue self, F&& fn) {
    try {
        fn();
        return;
    } catch (buffer::Error const& err) {
        if (err.kind != buffer::ErrorKind::BufferError || self.as<ByteArray>()->data.exports() == 0) {
            raise_error(vm, err);
        }
    }
    vm.release_unreachable_views(self.o);
    guard(vm, fn);
}

METHOD(bytearray_append) {
    Params p(vm, bound, args, "append");
    p.count(1, 1);
    buffer::ByteArray& ba   = self_array(vm, p.self, "append");
    uint8_t            byte = byte_value(vm, p[0]);
    mutate(vm, p.self, [&] { ba.append(byte); });
    return TValue::none();
}

METHOD(bytearray_extend) {
    Params p(vm, bound, args, "extend");
    p.count(1, 1);
    buffer::ByteArray& ba = self_array(vm, p.self, "extend");
    BytesArg           arg;
    std::string        bytes;
    if (bytes_like(vm, p[0], arg)) {
        bytes = std::string(arg.data);
    } else {
        if (p[0].is_number() || p[0].is<Long>() || p[0].is<Complex>()) {
            vm.raise(vm.b.TypeError, "can't extend bytearray with " + vm.type_name(p[0]));
        }
        bytes = bytes_of_iterable(vm, p[0]);
    }
    arg.hold.release();
    mutate(vm, p.self, [&] { ba.extend(bytes); });
    return TValue::none();
}

METHOD(bytearray_insert) {
    Params p(vm, bound, args, "insert");
    p.count(2, 2);
    buffer::ByteArray& ba    = self_array(vm, p.self, "insert");
    int64_t            index = index_arg(vm, p[0]);
    uint8_t            byte  = byte_value(vm, p[1]);
    mutate(vm, p.self, [&] { ba.insert(index, byte); });
    return TValue::none();
}

METHOD(bytearray_pop) {
    Params p(vm, bound, args, "pop");
    p.count(0, 1);
    buffer::ByteArray& ba    = self_array(vm, p.self, "pop");
    int64_t            index = p.size() > 0 ? index_arg(vm, p[0]) : -1;
    uint8_t            byte  = 0;
    mutate(vm, p.self, [&] { byte = ba.pop(index); });
    return TValue::integer(byte);
}

METHOD(bytearray_remove) {
    Params p(vm, bound, args, "remove");
    p.count(1, 1);
    buffer::ByteArray& ba   = self_array(vm, p.self, "remove");
    uint8_t            byte = byte_value(vm, p[0]);
    mutate(vm, p.self, [&] { ba.remove(byte); });
    return TValue::none();
}

METHOD(bytearray_clear) {
    Params p(vm, bound, args, "clear");
    p.count(0, 0);
    buffer::ByteArray& ba = self_array(vm, p.self, "clear");
    mutate(vm, p.self, [&] { ba.clear(); });
    return TValue::none();
}

METHOD(bytearray_reverse) {
    Params p(vm, bound, args, "reverse");
    p.count(0, 0);
    buffer::ByteArray& ba = self_array(vm, p.self, "reverse");
    guard(vm, [&] { ba.reverse(); });
    return TValue::none();
}

METHOD(bytearray_copy) {
    Params p(vm, bound, args, "copy");
    p.count(0, 0);
    return vm.new_bytearray(buffer::ByteArray(self_array(vm, p.self, "copy").view()));
}

METHOD(bytearray_alloc) {
    Params p(vm, bound, args, "__alloc__");
    p.count(0, 0);
    buffer::ByteArray& ba = self_array(vm, p.self, "__alloc__");
    return TValue::integer(ba.capacity() == 0 ? 0 : int64_t(std::max(ba.capacity(), ba.size())) + 1);
}

// the methods of bytes and bytearray
template <bool B>
void def_common(VM& vm, Class* cls) {
    using C = Common<B>;
    vm.def(cls, "find", C::template find<false, false>);
    vm.def(cls, "rfind", C::template find<true, false>);
    vm.def(cls, "index", C::template find<false, true>);
    vm.def(cls, "rindex", C::template find<true, true>);
    vm.def(cls, "count", C::count);
    vm.def(cls, "startswith", C::template affix<false>);
    vm.def(cls, "endswith", C::template affix<true>);
    vm.def(cls, "split", C::template split<false>, "sep= maxsplit=|");
    vm.def(cls, "rsplit", C::template split<true>, "sep= maxsplit=|");
    vm.def(cls, "splitlines", C::splitlines, "keepends=|");
    vm.def(cls, "partition", C::template partition<false>);
    vm.def(cls, "rpartition", C::template partition<true>);
    vm.def(cls, "join", C::join);
    vm.def(cls, "replace", C::replace);
    vm.def(cls, "strip", C::template strip<0>);
    vm.def(cls, "lstrip", C::template strip<1>);
    vm.def(cls, "rstrip", C::template strip<2>);
    vm.def(cls, "removeprefix", C::template remove_affix<false>);
    vm.def(cls, "removesuffix", C::template remove_affix<true>);
    vm.def(cls, "upper", C::template transform<ops::upper, name_upper>);
    vm.def(cls, "lower", C::template transform<ops::lower, name_lower>);
    vm.def(cls, "swapcase", C::template transform<ops::swapcase, name_swapcase>);
    vm.def(cls, "capitalize", C::template transform<ops::capitalize, name_capitalize>);
    vm.def(cls, "title", C::template transform<ops::title, name_title>);
    vm.def(cls, "isalnum", C::template predicate<ops::isalnum, name_isalnum>);
    vm.def(cls, "isalpha", C::template predicate<ops::isalpha, name_isalpha>);
    vm.def(cls, "isascii", C::template predicate<ops::isascii, name_isascii>);
    vm.def(cls, "isdigit", C::template predicate<ops::isdigit, name_isdigit>);
    vm.def(cls, "islower", C::template predicate<ops::islower, name_islower>);
    vm.def(cls, "isupper", C::template predicate<ops::isupper, name_isupper>);
    vm.def(cls, "isspace", C::template predicate<ops::isspace, name_isspace>);
    vm.def(cls, "istitle", C::template predicate<ops::istitle, name_istitle>);
    vm.def(cls, "center", C::template justify<0>);
    vm.def(cls, "ljust", C::template justify<1>);
    vm.def(cls, "rjust", C::template justify<2>);
    vm.def(cls, "zfill", C::zfill);
    vm.def(cls, "expandtabs", C::expandtabs, "tabsize=|");
    vm.def(cls, "translate", C::translate, "table / delete=|");
    vm.def(cls, "hex", C::hex, "sep= bytes_per_sep=|");
    vm.def(cls, "decode", C::decode, "encoding= errors=|");

    ClassMethod* fromhex = vm.alloc<ClassMethod>();
    Native*      native  = vm.new_native("fromhex", bytes_fromhex);
    native->owner        = cls->name;
    fromhex->fn          = obj(native);
    cls->dict.set(vm.str("fromhex"), obj(fromhex));

    StaticMethod* maketrans = vm.alloc<StaticMethod>();
    Native*       mk        = vm.new_native("maketrans", bytes_maketrans);
    mk->owner               = cls->name;
    maketrans->fn           = obj(mk);
    cls->dict.set(vm.str("maketrans"), obj(maketrans));
}

}  // namespace

// =============================================================================
// The object protocol of bytearray and memoryview (called by object.cpp)
// =============================================================================

std::string bytearray_repr(VM& vm, TValue v) {
    std::string name = v.o->subclass != nullptr ? v.o->subclass->name : "bytearray";
    return name + "(" + ops::repr(v.as<ByteArray>()->data.view(), true) + ")";
}

// a + b, a * n, a % args for bytes and bytearray (a), undef when not handled
TValue bytes_binop(VM& vm, OpCode op, TValue a, TValue b) {
    std::string_view s = a.is<Bytes>() ? std::string_view(a.as<Bytes>()->data) : a.as<ByteArray>()->data.view();
    if (op == OpCode::ADD) {
        BytesArg arg;
        if (bytes_like(vm, b, arg)) {
            std::string out(s);
            out.append(arg.data);
            return like(vm, a, std::move(out));
        }
        if (!b.is<Instance>()) {
            vm.raise(vm.b.TypeError, "can't concat " + vm.type_name(b) + " to " + vm.type_name(a));
        }
        return TValue::undef();
    }
    if (op == OpCode::MOD) {
        return like(vm, a, bytes_percent_format(vm, std::string(s), b));
    }
    if (op == OpCode::MUL && b.is_integral()) {
        if (b.as_int() > 0) {
            vm.check_size(s.size() * std::size_t(std::min<int64_t>(b.as_int(), int64_t(1) << 40)));
        }
        return like(vm, a, guard(vm, [&] { return ops::repeat(s, b.as_int()); }));
    }
    return TValue::undef();
}

// bytearray += b, *= n (in place), undef when not handled
TValue bytearray_inplace(VM& vm, OpCode op, TValue a, TValue b) {
    buffer::ByteArray& ba = a.as<ByteArray>()->data;
    if (op == OpCode::ADD) {
        BytesArg arg;
        if (!bytes_like(vm, b, arg)) {
            if (b.is<Instance>()) {
                return TValue::undef();
            }
            vm.raise(vm.b.TypeError, "can't concat " + vm.type_name(b) + " to " + vm.type_name(a));
        }
        std::string bytes(arg.data);
        arg.hold.release();
        if (b.same(a) && !bytes.empty()) {
            // python holds the buffer of the operand while it resizes
            vm.raise(vm.b.BufferError, "Existing exports of data: object cannot be re-sized");
        }
        mutate(vm, a, [&] { ba.extend(bytes); });
        return a;
    }
    if (op == OpCode::MUL && (b.is_integral() || (b.is<Instance>() && is_int_like(vm, b)))) {
        int64_t n = index_arg(vm, b);
        mutate(vm, a, [&] { ba.repeat(n); });
        return a;
    }
    return TValue::undef();
}

// 1 / 0: the comparison of bytes-like a and b; -1: not handled. Ordering compares the bytes of
// a bytes / bytearray with a bytearray / buffer; == of a memoryview compares the items
int bytes_compare(VM& vm, OpCode op, TValue a, TValue b) {
    bool eq = op == OpCode::EQ || op == OpCode::NE;
    if (eq && (a.is<MemoryView>() || b.is<MemoryView>()) && !(a.is<ByteArray>() && b.is<MemoryView>())) {
        TValue mv    = a.is<MemoryView>() ? a : b;
        TValue other = a.is<MemoryView>() ? b : a;
        if (mv.as<MemoryView>()->view.released() || (other.is<MemoryView>() && other.as<MemoryView>()->view.released())) {
            return (a.same(b)) == (op == OpCode::EQ);
        }
        buffer::MemoryView view;
        if (!vm.get_buffer(other, view)) {
            return op == OpCode::NE;
        }
        bool equal = guard(vm, [&] { return buffer::MemoryView::equal(mv.as<MemoryView>()->view.view(), view.view()); });
        return equal == (op == OpCode::EQ);
    }
    if (!(a.is<ByteArray>() || b.is<ByteArray>()) && !(a.is<Bytes>() && b.is<Bytes>())) {
        return -1;
    }
    BytesArg x, y;
    if (!bytes_like(vm, a, x) || !bytes_like(vm, b, y)) {
        if (eq && !a.is<Instance>() && !b.is<Instance>()) {
            return op == OpCode::NE;
        }
        return -1;
    }
    int c = x.data.compare(y.data);
    switch (op) {
    case OpCode::EQ: return c == 0;
    case OpCode::NE: return c != 0;
    case OpCode::LT: return c < 0;
    case OpCode::LE: return c <= 0;
    case OpCode::GT: return c > 0;
    case OpCode::GE: return c >= 0;
    default: return -1;
    }
}

// item in bytes / bytearray (an int or a bytes-like object)
bool bytes_contains(VM& vm, TValue container, TValue item) {
    std::string_view data = container.is<Bytes>() ? std::string_view(container.as<Bytes>()->data)
                                                  : container.as<ByteArray>()->data.view();
    BytesArg arg;
    if (bytes_like(vm, item, arg)) {
        return data.find(arg.data) != std::string_view::npos;
    }
    if (!is_int_like(vm, item)) {
        vm.raise(vm.b.TypeError, "a bytes-like object is required, not '" + vm.type_name(item) + "'");
    }
    int64_t i = vm.plain(item).is<Long>() ? 256 : index_arg(vm, item);
    if (i < 0 || i > 255) {
        vm.raise(vm.b.ValueError, "byte must be in range(0, 256)");
    }
    return data.find(char(i)) != std::string_view::npos;
}

// the value of an item of a memoryview
static TValue scalar_value(VM& vm, buffer::Scalar const& s) {
    switch (s.kind) {
    case buffer::Scalar::Kind::Int: return TValue::integer(s.i);
    case buffer::Scalar::Kind::UInt: return vm.make_int(BigInt::from_uint64(s.u));
    case buffer::Scalar::Kind::Float: return TValue::number(s.f);
    case buffer::Scalar::Kind::Bool: return TValue::boolean(s.b);
    case buffer::Scalar::Kind::Char: return vm.new_bytes(std::string(1, char(s.c)));
    }
    return TValue::none();
}

// a value written to an item of the given format
static buffer::Scalar scalar_of(VM& vm, buffer::Format const& format, TValue v) {
    std::string invalid_type = std::string("memoryview: invalid type for format '") + format.code + "'";
    std::string invalid_value = std::string("memoryview: invalid value for format '") + format.code + "'";
    v = vm.plain(v);
    switch (format.kind) {
    case buffer::Format::Kind::Bool: return buffer::Scalar::boolean(vm.truthy(v));
    case buffer::Format::Kind::Char:
        if (!v.is<Bytes>()) {
            vm.raise(vm.b.TypeError, invalid_type);
        }
        if (v.as<Bytes>()->data.size() != 1) {
            vm.raise(vm.b.ValueError, invalid_value);
        }
        return buffer::Scalar::character(uint8_t(v.as<Bytes>()->data[0]));
    case buffer::Format::Kind::Float:
        if (v.is_float()) {
            return buffer::Scalar::number(v.f);
        }
        if (v.is_integral() || v.is<Long>()) {
            return buffer::Scalar::number(real_value(vm, v));
        }
        {
            TValue method;
            if (v.is<Instance>() && vm.special(v, vm.names.__float__, method)) {
                return buffer::Scalar::number(vm.call(method, {}).as_float());
            }
        }
        vm.raise(vm.b.TypeError, invalid_type);
    case buffer::Format::Kind::Signed:
    case buffer::Format::Kind::Unsigned:
        if (v.is_integral()) {
            return buffer::Scalar::integer(v.as_int());
        }
        if (v.is<Long>()) {
            BigInt const& big = v.as<Long>()->value;
            if (!big.negative() && !(BigInt::from_uint64(UINT64_MAX) < big)) {
                return buffer::Scalar::unsigned_integer(std::stoull(big.to_string()));
            }
            vm.raise(vm.b.ValueError, invalid_value);
        }
        if (v.is<Instance>() && is_int_like(vm, v)) {
            return buffer::Scalar::integer(index_arg(vm, v));
        }
        vm.raise(vm.b.TypeError, invalid_type);
    }
    vm.raise(vm.b.TypeError, invalid_type);
}

static MemoryView* self_view(VM& vm, TValue self, const char* name) {
    if (!self.is<MemoryView>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + name +
                                     "' for 'memoryview' objects doesn't apply to a '" + vm.type_name(self) +
                                     "' object");
    }
    return self.as<MemoryView>();
}

// the indices of a tuple key of a memoryview: false when it holds a slice
static bool tuple_indices(VM& vm, Tuple* key, std::vector<int64_t>& out) {
    bool slices = false;
    for (TValue const& k: key->items) {
        if (k.is<Slice>()) {
            slices = true;
        } else if (!is_int_like(vm, k)) {
            vm.raise(vm.b.TypeError, "memoryview: invalid slice key");
        }
    }
    if (slices) {
        return false;
    }
    for (TValue const& k: key->items) {
        out.push_back(index_arg(vm, k));
    }
    return true;
}

TValue buffer_getitem(VM& vm, TValue o, TValue key) {
    if (o.is<ByteArray>()) {
        buffer::ByteArray& ba = o.as<ByteArray>()->data;
        if (key.is<Slice>()) {
            int64_t start, stop, step;
            unpack_slice(vm, key.as<Slice>(), start, stop, step);
            int64_t          n = buffer::adjust_slice(int64_t(ba.size()), start, stop, step);
            std::string      out;
            std::string_view v = ba.view();
            for (int64_t k = 0; k < n; k++) {
                out += v[std::size_t(start + k * step)];
            }
            return vm.new_bytearray(buffer::ByteArray(std::string_view(out)));
        }
        if (!is_int_like(vm, key)) {
            vm.raise(vm.b.TypeError, "bytearray indices must be integers or slices, not " + vm.type_name(key));
        }
        int64_t i = vm.plain(key).is<Long>() ? INT64_MAX : index_arg(vm, key);
        return TValue::integer(guard(vm, [&] { return ba.get(i); }));
    }
    MemoryView* mv   = o.as<MemoryView>();
    auto&       view = mv->view;
    guard(vm, [&] { view.view(); });
    std::size_t ndim = view.ndim();
    if (key.is<Slice>()) {
        int64_t start, stop, step;
        unpack_slice(vm, key.as<Slice>(), start, stop, step);
        return vm.new_memoryview(guard(vm, [&] { return view.slice(start, stop, step); }), mv->obj);
    }
    if (ndim == 0 && (key.same(vm.ellipsis) || (key.is<Tuple>() && key.as<Tuple>()->items.empty()))) {
        if (key.same(vm.ellipsis)) {
            return o;
        }
        return scalar_value(vm, guard(vm, [&] { return view.get(std::vector<int64_t>{}); }));
    }
    if (key.is<Tuple>()) {
        std::vector<int64_t> indices;
        if (!tuple_indices(vm, key.as<Tuple>(), indices)) {
            vm.raise(vm.b.NotImplementedError, "multi-dimensional slicing is not implemented");
        }
        return scalar_value(vm, guard(vm, [&] { return view.get(indices); }));
    }
    if (!is_int_like(vm, key)) {
        vm.raise(vm.b.TypeError, "memoryview: invalid slice key");
    }
    int64_t i = index_arg(vm, key);
    return scalar_value(vm, guard(vm, [&] { return view.get(i); }));
}

void buffer_setitem(VM& vm, TValue o, TValue key, TValue value) {
    if (o.is<ByteArray>()) {
        buffer::ByteArray& ba = o.as<ByteArray>()->data;
        if (key.is<Slice>()) {
            int64_t start, stop, step;
            unpack_slice(vm, key.as<Slice>(), start, stop, step);
            std::string bytes = assigned_bytes(vm, value);
            mutate(vm, o, [&] { ba.assign_slice(start, stop, step, bytes); });
            return;
        }
        if (!is_int_like(vm, key)) {
            vm.raise(vm.b.TypeError, "bytearray indices must be integers or slices, not " + vm.type_name(key));
        }
        int64_t i    = vm.plain(key).is<Long>() ? INT64_MAX : index_arg(vm, key);
        uint8_t byte = byte_value(vm, value);
        guard(vm, [&] { ba.set(i, byte); });
        return;
    }
    MemoryView* mv   = o.as<MemoryView>();
    auto&       view = mv->view;
    guard(vm, [&] {
        if (view.readonly()) {
            buffer::raise(buffer::ErrorKind::TypeError, "cannot modify read-only memory");
        }
    });
    buffer::Format format = guard(vm, [&] { return view.view().parsed_format(); });
    if (key.is<Slice>()) {
        int64_t start, stop, step;
        unpack_slice(vm, key.as<Slice>(), start, stop, step);
        if (view.ndim() != 1) {
            vm.raise(vm.b.NotImplementedError, "memoryview slice assignments are currently restricted to ndim = 1");
        }
        buffer::MemoryView src;
        if (!vm.get_buffer(value, src)) {
            vm.raise(vm.b.TypeError, "a bytes-like object is required, not '" + vm.type_name(value) + "'");
        }
        guard(vm, [&] { view.assign(start, stop, step, src.view()); });
        return;
    }
    if (view.ndim() == 0 && (key.same(vm.ellipsis) || (key.is<Tuple>() && key.as<Tuple>()->items.empty()))) {
        buffer::Scalar s = scalar_of(vm, format, value);
        guard(vm, [&] { view.set(std::vector<int64_t>{}, s); });
        return;
    }
    if (key.is<Tuple>()) {
        std::vector<int64_t> indices;
        if (!tuple_indices(vm, key.as<Tuple>(), indices)) {
            vm.raise(vm.b.NotImplementedError, "memoryview slice assignments are currently restricted to ndim = 1");
        }
        buffer::Scalar s = scalar_of(vm, format, value);
        guard(vm, [&] { view.set(indices, s); });
        return;
    }
    if (!is_int_like(vm, key)) {
        vm.raise(vm.b.TypeError, "memoryview: invalid slice key");
    }
    int64_t i = index_arg(vm, key);
    if (view.ndim() == 0) {
        vm.raise(vm.b.TypeError, "invalid indexing of 0-dim memory");
    }
    if (view.ndim() > 1) {
        vm.raise(vm.b.NotImplementedError, "sub-views are not implemented");
    }
    buffer::Scalar s = scalar_of(vm, format, value);
    guard(vm, [&] { view.set(i, s); });
}

void buffer_delitem(VM& vm, TValue o, TValue key) {
    if (o.is<MemoryView>()) {
        bool readonly = guard(vm, [&] { return o.as<MemoryView>()->view.readonly(); });
        vm.raise(vm.b.TypeError, readonly ? "cannot modify read-only memory" : "cannot delete memory");
    }
    buffer::ByteArray& ba = o.as<ByteArray>()->data;
    if (key.is<Slice>()) {
        int64_t start, stop, step;
        unpack_slice(vm, key.as<Slice>(), start, stop, step);
        mutate(vm, o, [&] { ba.delete_slice(start, stop, step); });
        return;
    }
    if (!is_int_like(vm, key)) {
        vm.raise(vm.b.TypeError, "bytearray indices must be integers or slices, not " + vm.type_name(key));
    }
    int64_t i = vm.plain(key).is<Long>() ? INT64_MAX : index_arg(vm, key);
    int64_t n = int64_t(ba.size());
    if (i < 0) {
        i += n;
    }
    if (i < 0 || i >= n) {
        vm.raise(vm.b.IndexError, "bytearray index out of range");
    }
    mutate(vm, o, [&] { ba.delete_slice(i, i + 1, 1); });
}

int64_t buffer_len(VM& vm, TValue o) {
    if (o.is<ByteArray>()) {
        return int64_t(o.as<ByteArray>()->data.size());
    }
    return guard(vm, [&] { return o.as<MemoryView>()->view.length(); });
}

uint64_t memoryview_hash(VM& vm, TValue o) {
    std::string bytes = guard(vm, [&] { return o.as<MemoryView>()->view.hash_bytes(); });
    return vm.hash(vm.new_bytes(std::move(bytes)));
}

// the next item of an iterator over a bytearray or a memoryview
bool buffer_next(VM& vm, Iterator* it, TValue& out) {
    TValue src = it->source;
    if (src.is<ByteArray>()) {
        buffer::ByteArray& ba = src.as<ByteArray>()->data;
        if (it->index >= int64_t(ba.size())) {
            it->step = 0;
            return false;
        }
        out = TValue::integer(ba.data()[it->index++]);
        return true;
    }
    auto& view = src.as<MemoryView>()->view;
    guard(vm, [&] {
        if (view.ndim() == 0) {
            buffer::raise(buffer::ErrorKind::TypeError, "invalid indexing of 0-dim memory");
        }
        if (view.ndim() > 1) {
            buffer::raise(buffer::ErrorKind::NotImplementedError, "multi-dimensional sub-views are not implemented");
        }
    });
    if (it->index >= guard(vm, [&] { return view.length(); })) {
        it->step = 0;
        return false;
    }
    out = scalar_value(vm, guard(vm, [&] { return view.get(it->index++); }));
    return true;
}

// =============================================================================
// memoryview methods
// =============================================================================

namespace {

// the nested lists of the items of a view (tolist)
TValue nested(VM& vm, std::vector<buffer::Scalar> const& items, std::vector<int64_t> const& shape, std::size_t dim,
              std::size_t& pos) {
    std::vector<TValue> out;
    for (int64_t k = 0; k < shape[dim]; k++) {
        if (dim + 1 == shape.size()) {
            out.push_back(scalar_value(vm, items[pos++]));
        } else {
            out.push_back(nested(vm, items, shape, dim + 1, pos));
        }
    }
    return obj(vm.new_list(std::move(out)));
}

METHOD(memoryview_tolist) {
    Params p(vm, bound, args, "tolist");
    p.count(0, 0);
    auto& view  = self_view(vm, p.self, "tolist")->view;
    auto  items = guard(vm, [&] { return view.items(); });
    if (view.ndim() == 0) {
        return scalar_value(vm, items[0]);
    }
    std::size_t pos = 0;
    return nested(vm, items, view.shape(), 0, pos);
}

METHOD(memoryview_tobytes) {
    Params p(vm, bound, args, "tobytes");
    p.count(0, 1);
    auto&  view  = self_view(vm, p.self, "tobytes")->view;
    TValue order = p.arg(0, "order", TValue::none());
    if (!order.is_none()) {
        std::string o = text_arg(vm, order, "tobytes", "order");
        if (o != "C" && o != "F" && o != "A") {
            vm.raise(vm.b.ValueError, "order must be 'C', 'F' or 'A'");
        }
    }
    return vm.new_bytes(guard(vm, [&] { return view.tobytes(); }));
}

METHOD(memoryview_hex) {
    Params p(vm, bound, args, "hex");
    p.count(0, 2);
    auto&       view = self_view(vm, p.self, "hex")->view;
    std::string sep;
    int64_t     per = 1;
    hex_args(vm, p, sep, per);
    return vm.str(guard(vm, [&] { return view.hex(sep, per); }));
}

METHOD(memoryview_release) {
    Params p(vm, bound, args, "release");
    p.count(0, 0);
    auto& view = self_view(vm, p.self, "release")->view;
    guard(vm, [&] { view.release(); });
    return TValue::none();
}

METHOD(memoryview_cast) {
    Params p(vm, bound, args, "cast");
    p.count(1, 2);
    MemoryView* mv     = self_view(vm, p.self, "cast");
    TValue      format = vm.plain(p.arg(0, "format"));
    TValue      shape  = p.arg(1, "shape");
    if (!format.is<String>()) {
        vm.raise(vm.b.TypeError, "cast() argument 'format' must be str, not " + vm.type_name(format));
    }
    std::vector<int64_t> dims;
    if (!shape.is_undef()) {
        if (!shape.is<List>() && !shape.is<Tuple>()) {
            vm.raise(vm.b.TypeError, "shape must be a list or a tuple");
        }
        for (TValue const& d: shape.is<List>() ? shape.as<List>()->items : shape.as<Tuple>()->items) {
            if (!is_int_like(vm, d)) {
                vm.raise(vm.b.TypeError, "memoryview.cast(): elements of shape must be integers");
            }
            dims.push_back(index_arg(vm, d));
        }
    }
    std::string const& f = format.as<String>()->data;
    return vm.new_memoryview(guard(vm, [&] { return mv->view.cast(f, shape.is_undef() ? nullptr : &dims); }),
                             mv->obj);
}

METHOD(memoryview_toreadonly) {
    Params p(vm, bound, args, "toreadonly");
    p.count(0, 0);
    MemoryView* mv = self_view(vm, p.self, "toreadonly");
    return vm.new_memoryview(guard(vm, [&] { return mv->view.toreadonly(); }), mv->obj);
}

METHOD(memoryview_enter) {
    Params p(vm, bound, args, "__enter__");
    p.count(0, 0);
    auto& view = self_view(vm, p.self, "__enter__")->view;
    guard(vm, [&] { view.view(); });
    return p.self;
}

METHOD(memoryview_exit) {
    Params p(vm, bound, args, "__exit__");
    auto&  view = self_view(vm, p.self, "__exit__")->view;
    guard(vm, [&] { view.release(); });
    return TValue::none();
}

// the attributes (read only properties)
TValue int_tuple(VM& vm, std::vector<int64_t> const& values) {
    std::vector<TValue> items;
    for (int64_t v: values) {
        items.push_back(TValue::integer(v));
    }
    return obj(vm.new_tuple(std::move(items)));
}

template <int Attr>
METHOD(memoryview_attr) {
    Params p(vm, bound, args, "attribute");
    auto&  view = self_view(vm, p.self, "attribute")->view;
    return guard(vm, [&]() -> TValue {
        buffer::View const& v = view.view();
        switch (Attr) {
        case 0: return p.self.as<MemoryView>()->obj;
        case 1: return TValue::integer(int64_t(v.len));
        case 2: return TValue::boolean(v.readonly);
        case 3: return TValue::integer(int64_t(v.itemsize));
        case 4: return vm.str(v.format);
        case 5: return TValue::integer(int64_t(v.ndim()));
        case 6: return int_tuple(vm, v.shape);
        case 7: return int_tuple(vm, v.strides);
        case 8: return obj(vm.new_tuple());
        case 9: return TValue::boolean(v.c_contiguous());
        case 10: return TValue::boolean(v.f_contiguous());
        default: return TValue::boolean(v.contiguous());
        }
    });
}

}  // namespace

void VM::init_bytes() {
    def_common<false>(*this, b.bytes);
    def_common<true>(*this, b.bytearray);

    def(b.bytearray, "__init__", bytearray_init, "source= encoding= errors=|");
    def(b.bytearray, "append", bytearray_append);
    def(b.bytearray, "extend", bytearray_extend);
    def(b.bytearray, "insert", bytearray_insert);
    def(b.bytearray, "pop", bytearray_pop);
    def(b.bytearray, "remove", bytearray_remove);
    def(b.bytearray, "clear", bytearray_clear);
    def(b.bytearray, "reverse", bytearray_reverse);
    def(b.bytearray, "copy", bytearray_copy);
    def(b.bytearray, "__alloc__", bytearray_alloc);

    def(b.memoryview, "tolist", memoryview_tolist);
    def(b.memoryview, "tobytes", memoryview_tobytes, "order=|");
    def(b.memoryview, "hex", memoryview_hex, "sep= bytes_per_sep=|");
    def(b.memoryview, "release", memoryview_release);
    def(b.memoryview, "cast", memoryview_cast, "format shape=|");
    def(b.memoryview, "toreadonly", memoryview_toreadonly);
    def(b.memoryview, "__enter__", memoryview_enter);
    def(b.memoryview, "__exit__", memoryview_exit);

    auto getter = [&](const char* name, NativeFn fn) {
        Native* native = new_native(name, fn);
        native->owner  = "memoryview";
        Property* prop = alloc<Property>();
        prop->fget     = obj(native);
        prop->fset     = TValue::none();
        prop->fdel     = TValue::none();
        b.memoryview->dict.set(str(name), obj(prop));
    };
    getter("obj", memoryview_attr<0>);
    getter("nbytes", memoryview_attr<1>);
    getter("readonly", memoryview_attr<2>);
    getter("itemsize", memoryview_attr<3>);
    getter("format", memoryview_attr<4>);
    getter("ndim", memoryview_attr<5>);
    getter("shape", memoryview_attr<6>);
    getter("strides", memoryview_attr<7>);
    getter("suboffsets", memoryview_attr<8>);
    getter("c_contiguous", memoryview_attr<9>);
    getter("f_contiguous", memoryview_attr<10>);
    getter("contiguous", memoryview_attr<11>);
}

}  // namespace rvm
}  // namespace lython
