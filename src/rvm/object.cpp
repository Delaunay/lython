//
// Object protocol: python semantics for the builtin types and user classes
//

#include "os/intrinsics.h"
#include "rvm/object.h"
#include "rvm/vm.h"
#include "utilities/recursion.h"
#include "buffer/bytes_ops.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace lython {
namespace rvm {

// =============================================================================
// utf-8 helpers
// =============================================================================

int utf8_char_size(unsigned char c) {
    if (c < 0x80) {
        return 1;
    }
    if ((c >> 5) == 0x6) {
        return 2;
    }
    if ((c >> 4) == 0xE) {
        return 3;
    }
    if ((c >> 3) == 0x1E) {
        return 4;
    }
    return 1;
}

std::vector<std::string_view> utf8_chars(std::string_view text) {
    std::vector<std::string_view> chars;
    chars.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        std::size_t n = std::min<std::size_t>(utf8_char_size(text[i]), text.size() - i);
        chars.push_back(text.substr(i, n));
        i += n;
    }
    return chars;
}

uint32_t utf8_decode(std::string_view c) {
    unsigned char b0 = c[0];
    switch (c.size()) {
    case 1: return b0;
    case 2: return ((b0 & 0x1F) << 6) | (c[1] & 0x3F);
    case 3: return ((b0 & 0x0F) << 12) | ((c[1] & 0x3F) << 6) | (c[2] & 0x3F);
    default: return ((b0 & 0x07) << 18) | ((c[1] & 0x3F) << 12) | ((c[2] & 0x3F) << 6) | (c[3] & 0x3F);
    }
}

std::string utf8_encode(uint32_t cp) {
    std::string out;
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
    return out;
}

// =============================================================================
// Number formatting
// =============================================================================

std::string float_repr(double d) {
    if (std::isnan(d)) {
        return "nan";
    }
    if (std::isinf(d)) {
        return d > 0 ? "inf" : "-inf";
    }
    if (d == 0) {
        return std::signbit(d) ? "-0.0" : "0.0";
    }

    // shortest representation that round trips (and the closest to d among the
    // shortest ones, like python's repr): to_chars gives [-]d.ddddde[+-]xx
    char buf[64];
    auto result = std::to_chars(buf, buf + sizeof(buf), d, std::chars_format::scientific);
    std::string text(buf, result.ptr);
    bool        negative = text[0] == '-';
    if (negative) {
        text = text.substr(1);
    }

    std::size_t epos     = text.find('e');
    int         exponent = std::atoi(text.c_str() + epos + 1);
    std::string digits;
    for (std::size_t i = 0; i < epos; i++) {
        if (text[i] != '.') {
            digits += text[i];
        }
    }
    while (digits.size() > 1 && digits.back() == '0') {
        digits.pop_back();
    }

    std::string out;
    // python: fixed notation when -4 <= exponent < 16 (repr(1e-05) == "1e-05")
    if (exponent >= -4 && exponent < 16) {
        int n = int(digits.size());
        if (exponent >= 0) {
            std::string ipart = digits.substr(0, std::min(n, exponent + 1));
            while (int(ipart.size()) < exponent + 1) {
                ipart += '0';
            }
            std::string fpart = n > exponent + 1 ? digits.substr(exponent + 1) : "0";
            out               = ipart + "." + fpart;
        } else {
            out = "0." + std::string(-exponent - 1, '0') + digits;
        }
    } else {
        out = digits.substr(0, 1);
        if (digits.size() > 1) {
            out += "." + digits.substr(1);
        }
        char ebuf[16];
        snprintf(ebuf, sizeof(ebuf), "e%c%02d", exponent < 0 ? '-' : '+', std::abs(exponent));
        out += ebuf;
    }
    return negative ? "-" + out : out;
}

std::string ascii_escape(std::string_view text) {
    std::string out;
    for (std::string_view c: utf8_chars(text)) {
        uint32_t cp = utf8_decode(c);
        if (cp < 0x80) {
            out += char(cp);
        } else {
            char buf[16];
            snprintf(buf, sizeof(buf), cp < 0x100 ? "\\x%02x" : cp < 0x10000 ? "\\u%04x" : "\\U%08x", cp);
            out += buf;
        }
    }
    return out;
}

std::string string_repr(std::string_view s) {
    bool has_single = s.find('\'') != std::string_view::npos;
    bool has_double = s.find('"') != std::string_view::npos;
    char quote      = (has_single && !has_double) ? '"' : '\'';

    std::string out;
    out += quote;
    for (std::size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if ((unsigned char)(c) >= 0x80) {
            // the characters python does not print (str.isprintable): C1 controls, the
            // separators other than ' ', the format characters, surrogates and private use ones
            int      size = std::min<int>(utf8_char_size((unsigned char)(c)), int(s.size() - i));
            uint32_t cp   = utf8_decode(s.substr(i, std::size_t(size)));
            bool     hidden =
                cp < 0xA1 || cp == 0xAD || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200F) ||
                (cp >= 0x2028 && cp <= 0x202F) || (cp >= 0x205F && cp <= 0x2064) || cp == 0x3000 ||
                (cp >= 0xD800 && cp <= 0xF8FF) || cp == 0xFEFF || (cp >= 0xFFF9 && cp <= 0xFFFB) ||
                cp >= 0xF0000;
            if (hidden) {
                char buf[16];
                snprintf(buf, sizeof(buf), cp < 0x100 ? "\\x%02x" : cp < 0x10000 ? "\\u%04x" : "\\U%08x", cp);
                out += buf;
            } else {
                out.append(s.data() + i, std::size_t(size));
            }
            i += std::size_t(size) - 1;
            continue;
        }
        switch (c) {
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\\': out += "\\\\"; break;
        default:
            if (c == quote) {
                out += '\\';
                out += c;
            } else if ((unsigned char)(c) < 0x20 || c == 0x7F) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\x%02x", (unsigned char)(c));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    out += quote;
    return out;
}

std::string bytes_repr(std::string_view s) { return buffer::ops::repr(s); }

// component of a complex repr: repr of the float without the `.0` suffix
static std::string complex_part(double d) {
    std::string text = float_repr(d);
    if (text.size() > 2 && text.compare(text.size() - 2, 2, ".0") == 0) {
        text.resize(text.size() - 2);
    }
    return text;
}

std::string complex_repr(double real, double imag) {
    std::string im = complex_part(imag);
    // the real part is omitted when it is +0.0
    if (real == 0 && !std::signbit(real)) {
        return im + "j";
    }
    std::string sign = (std::signbit(imag) || std::isnan(imag)) && im[0] == '-' ? "" : "+";
    return "(" + complex_part(real) + sign + im + "j)";
}

static std::string address(void const* ptr) {
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%012llx", (unsigned long long)(uintptr_t)(ptr));
    return buf;
}

// =============================================================================
// Types
// =============================================================================

Class* VM::class_of(TValue v) {
    if (v.type == VType::Obj && v.o->subclass != nullptr) {
        return v.o->subclass;
    }
    switch (v.type) {
    case VType::Undef:
    case VType::None: return b.none;
    case VType::Bool: return b.boolean;
    case VType::Int: return b.integer;
    case VType::Float: return b.floating;
    case VType::Obj: break;
    }

    switch (v.o->kind) {
    case ObjType::String: return b.str;
    case ObjType::List: return b.list;
    case ObjType::Tuple: return b.tuple;
    case ObjType::Dict: return b.dict;
    case ObjType::Set: return v.as<Set>()->frozen ? b.frozenset : b.set;
    case ObjType::Proto: return b.code;
    case ObjType::Closure: return b.function;
    case ObjType::UpVal: return b.cell;
    case ObjType::Native: {
        Native* n = v.as<Native>();
        if (n->kind == Native::Kind::Slot) {
            return n->self.is_undef() ? b.wrapper_descriptor : b.method_wrapper;
        }
        return n->kind == Native::Kind::Method && n->self.is_undef() ? b.method_descriptor : b.native;
    }
    // a builtin classmethod bound to its class (int.from_bytes) is a builtin method
    case ObjType::BoundMethod: return v.as<BoundMethod>()->func.is<Native>() ? b.native : b.method;
    case ObjType::Class: return b.type;
    case ObjType::Instance: return v.as<Instance>()->cls;
    case ObjType::Generator:
        switch (v.as<Generator>()->gen_kind) {
        case GenKind::Coroutine: return b.coroutine;
        case GenKind::AsyncGenerator: return b.async_generator;
        default: return b.generator;
        }
    case ObjType::Iterator: return iterator_class(v.as<Iterator>());
    case ObjType::Slice: return b.slice;
    case ObjType::Range: return b.range;
    case ObjType::DictView: {
        int mode = v.as<DictView>()->mode;
        return mode == 0 ? b.dict_keys : (mode == 1 ? b.dict_values : b.dict_items);
    }
    case ObjType::MappingProxy: return b.mappingproxy;
    case ObjType::Module: return b.module;
    case ObjType::Property: return b.property;
    case ObjType::Traceback: return b.traceback;
    case ObjType::StaticMethod: return b.staticmethod;
    case ObjType::ClassMethod: return b.classmethod;
    case ObjType::Super: return b.super;
    case ObjType::Complex: return b.complex;
    case ObjType::Bytes: return b.bytes;
    case ObjType::ByteArray: return b.bytearray;
    case ObjType::MemoryView: return b.memoryview;
    case ObjType::WeakRef: return b.weakref;
    case ObjType::Long: return b.integer;
    case ObjType::BoxedFloat: return b.floating;
    case ObjType::Ellipsis: return b.ellipsis;
    case ObjType::Member: return b.member_descriptor;
    }
    return b.object;
}

std::string VM::type_name(TValue v) { return class_of(v)->name; }

// the classes of the builtin iterators are the ones of CPython
Class* VM::iterator_class(Iterator* it) {
    TValue src = it->source;
    switch (it->iter_kind) {
    case IterKind::Seq:
        if (src.is<List>()) {
            return b.list_iterator;
        }
        if (src.is<Tuple>()) {
            return b.tuple_iterator;
        }
        if (src.is<String>()) {
            return src.as<String>()->ascii ? b.str_ascii_iterator : b.str_iterator;
        }
        if (src.is<Bytes>()) {
            return b.bytes_iterator;
        }
        if (src.is<ByteArray>()) {
            return b.bytearray_iterator;
        }
        if (src.is<MemoryView>()) {
            return b.memory_iterator;
        }
        return b.iterator;  // the sequence protocol of an instance (__getitem__)
    case IterKind::Range: return b.range_iterator;
    case IterKind::LongRange: return b.longrange_iterator;
    case IterKind::Table:
        if (src.is<Set>()) {
            return b.set_iterator;
        }
        return it->step == 0 ? b.dict_keyiterator : it->step == 1 ? b.dict_valueiterator : b.dict_itemiterator;
    case IterKind::TableReversed:
        return it->step == 0   ? b.dict_reversekeyiterator
               : it->step == 1 ? b.dict_reversevalueiterator
                               : b.dict_reverseitemiterator;
    case IterKind::Enumerate: return b.enumerate;
    case IterKind::Zip: return b.zip;
    case IterKind::Map: return b.map;
    case IterKind::Filter: return b.filter;
    case IterKind::Reversed: return src.is<List>() ? b.list_reverseiterator : b.reversed;
    case IterKind::Callable: return b.callable_iterator;
    case IterKind::CoroWrapper: return b.coroutine_wrapper;
    case IterKind::ASend: return b.async_generator_asend;
    case IterKind::AThrow: return b.async_generator_athrow;
    case IterKind::ANext: return b.anext_awaitable;
    }
    return b.iterator;
}

bool VM::issubclass(Class* cls, Class* base) {
    if (cls == base) {
        return true;
    }
    for (Class* c: cls->mro) {
        if (c == base) {
            return true;
        }
    }
    return false;
}

bool VM::isinstance(TValue v, Class* cls) { return issubclass(class_of(v), cls); }

// the classes of a tuple or a union are checked in order: isinstance(1, int | list[int]) is
// True, isinstance(1, list[int] | int) an error
bool VM::isinstance_any(TValue v, TValue classinfo) {
    if (classinfo.is<Class>()) {
        Class* cls = classinfo.as<Class>();
        // the __instancecheck__ of a user metaclass (an exact match does not ask it)
        if (cls->subclass != nullptr && class_of(v) != cls) {
            if (TValue* hook = meta_lookup(cls->subclass, names.__instancecheck__)) {
                return truthy(call(bind(*hook, classinfo, cls->subclass), {v}));
            }
        }
        return isinstance(v, cls);
    }
    if (classinfo.is<Tuple>() || (classinfo.is<Instance>() && classinfo.as<Instance>()->cls == b.uniontype)) {
        TValue items = classinfo;
        if (!classinfo.is<Tuple>()) {
            items = *classinfo.as<Instance>()->attrs().find_str(intern("__args__"));
        }
        for (TValue const& item: items.as<Tuple>()->items) {
            if (isinstance_any(v, item)) {
                return true;
            }
        }
        return false;
    }
    if (classinfo.is<Instance>()) {
        Class* cls = classinfo.as<Instance>()->cls;
        if (cls == b.genericalias) {
            raise(b.TypeError, "isinstance() argument 2 cannot be a parameterized generic");
        }
        // the __instancecheck__ of the class of classinfo (the typing objects: typing.List,
        // typing.Union[int, str], ...)
        TValue hook;
        if (special(classinfo, names.__instancecheck__, hook)) {
            Pin pin(*this, {hook});
            return truthy(call(hook, {v}));
        }
    }
    raise(b.TypeError, "isinstance() arg 2 must be a type, a tuple of types, or a union");
}

bool VM::issubclass_any(Class* cls, TValue classinfo) {
    if (classinfo.is<Class>()) {
        Class* base = classinfo.as<Class>();
        // the __subclasscheck__ of a user metaclass
        if (base->subclass != nullptr) {
            if (TValue* hook = meta_lookup(base->subclass, names.__subclasscheck__)) {
                return truthy(call(bind(*hook, classinfo, base->subclass), {TValue::object(cls)}));
            }
        }
        return issubclass(cls, base);
    }
    bool is_union = classinfo.is<Instance>() && classinfo.as<Instance>()->cls == b.uniontype;
    if (classinfo.is<Tuple>() || is_union) {
        TValue items = classinfo;
        if (is_union) {
            items = *classinfo.as<Instance>()->attrs().find_str(intern("__args__"));
        }
        for (TValue const& item: items.as<Tuple>()->items) {
            if (issubclass_any(cls, item)) {
                return true;
            }
        }
        return false;
    }
    if (classinfo.is<Instance>() && classinfo.as<Instance>()->cls == b.genericalias) {
        raise(b.TypeError, "issubclass() argument 2 cannot be a parameterized generic");
    }
    TValue hook;
    if (special(classinfo, names.__subclasscheck__, hook)) {
        Pin pin(*this, {hook});
        return truthy(call(hook, {TValue::object(cls)}));
    }
    raise(b.TypeError, "issubclass() arg 2 must be a class, a tuple of classes, or a union");
}

TValue* VM::lookup(Class* cls, String* name) {
    for (Class* c: cls->mro) {
        if (TValue* v = c->dict.find_str(name)) {
            return v;
        }
    }
    return nullptr;
}

// look a special method up on the type (instances only, builtin types are handled natively);
// the methods of object and BaseException (__repr__, __eq__, __str__, ...) are the default
// behaviour of the callers, they are not returned
bool VM::special(TValue v, String* name, TValue& method) {
    if (!v.is<Instance>()) {
        return false;
    }
    Class* cls = v.as<Instance>()->cls;
    for (Class* c: cls->mro) {
        if (c == b.object || c == b.BaseException) {
            return false;
        }
        if (TValue* attr = c->dict.find_str(name)) {
            method = bind(*attr, v, cls);
            return true;
        }
    }
    return false;
}

// =============================================================================
// Numbers: complex and arbitrary precision ints
// =============================================================================

using lython::BigInt;

static bool is_int_like(TValue v) { return v.is_integral() || v.is<Long>(); }

// int, bool, float, Long, complex
static bool is_numeric(TValue v) { return v.is_number() || v.is<Long>() || v.is<Complex>(); }

static BigInt to_big(TValue v) { return v.is<Long>() ? v.as<Long>()->value : BigInt(v.as_int()); }

// =============================================================================
// range
// =============================================================================

// (a - 1) // b + 1 for a, b > 0
static BigInt ceil_div_positive(BigInt const& a, BigInt const& b) {
    BigInt q, r;
    BigInt::divmod(a - BigInt(1), b, q, r);
    return q + BigInt(1);
}

static BigInt range_length(BigInt const& start, BigInt const& stop, BigInt const& step) {
    if (step.sign() > 0 && start < stop) {
        return ceil_div_positive(stop - start, step);
    }
    if (step.sign() < 0 && stop < start) {
        return ceil_div_positive(start - stop, -step);
    }
    return BigInt(0);
}

Range* VM::new_range(BigInt const& start, BigInt const& stop, BigInt const& step) {
    Range* r     = alloc<Range>();
    auto   small = [](BigInt const& v) {
        return v.fits_int64() && v.to_int64() < Range::fast_limit && v.to_int64() > -Range::fast_limit;
    };
    if (small(start) && small(stop) && small(step)) {
        r->start = start.to_int64();
        r->stop  = stop.to_int64();
        r->step  = step.to_int64();
        if (max_object_size != 0 && std::size_t(r->length()) > max_object_size) {
            size_exceeded();
        }
        return r;
    }
    r->big = std::make_unique<BigRange>(BigRange{start, stop, step, range_length(start, stop, step)});
    if (max_object_size != 0 && (!r->big->length.fits_int64() || r->big->length.to_int64() > int64_t(max_object_size))) {
        size_exceeded();
    }
    return r;
}

BigRange VM::range_values(Range* r) {
    if (r->big) {
        return *r->big;
    }
    return {BigInt(r->start), BigInt(r->stop), BigInt(r->step), BigInt(r->length())};
}

int VM::range_find(Range* r, TValue item, BigInt& index) {
    item = plain(item);
    BigInt x;
    if (item.is_integral() && !r->big) {
        int64_t v = item.as_int();
        if (r->step > 0 ? (v < r->start || v >= r->stop) : (v > r->start || v <= r->stop)) {
            return 0;
        }
        if ((v - r->start) % r->step != 0) {
            return 0;
        }
        index = BigInt((v - r->start) / r->step);
        return 1;
    }
    if (item.is_integral() || item.is<Long>()) {
        x = to_big(item);
    } else {
        return -1;
    }
    BigRange v = range_values(r);
    if (v.step.sign() > 0 ? (x < v.start || !(x < v.stop)) : (v.start < x || !(v.stop < x))) {
        return 0;
    }
    BigInt q, rem;
    BigInt::divmod(x - v.start, v.step, q, rem);
    if (!rem.is_zero()) {
        return 0;
    }
    index = q;
    return 1;
}

static double long_to_double(VM& vm, BigInt const& v) {
    double d = v.to_double();
    if (std::isinf(d)) {
        vm.raise(vm.b.OverflowError, "int too large to convert to float");
    }
    return d;
}

// float value of an int, bool, float or Long
double real_value(VM& vm, TValue v) {
    if (v.is<BoxedFloat>()) {
        return v.as<BoxedFloat>()->value;
    }
    if (v.is<Long>()) {
        return long_to_double(vm, v.as<Long>()->value);
    }
    return v.as_float();
}

// exact comparison of an int with a finite or infinite float (not nan): -1, 0, 1
static int compare_big_float(BigInt const& a, double f) {
    if (std::isinf(f)) {
        return f > 0 ? -1 : 1;
    }
    double t = std::trunc(f);
    int    c = a.compare(BigInt::from_double_exact(t));
    if (c != 0) {
        return c;
    }
    double frac = f - t;
    return frac > 0 ? -1 : (frac < 0 ? 1 : 0);
}

struct Cx {
    double re = 0;
    double im = 0;
};

static bool to_complex(VM& vm, TValue v, Cx& out) {
    if (v.is<Complex>()) {
        out.re = v.as<Complex>()->real;
        out.im = v.as<Complex>()->imag;
        return true;
    }
    if (v.is_number() || v.is<Long>() || v.is<BoxedFloat>()) {
        out.re = real_value(vm, v);
        out.im = 0;
        return true;
    }
    return false;
}

// CPython's _Py_c_quot
static Cx c_quot(VM& vm, Cx a, Cx b) {
    Cx     r;
    double abs_breal = std::fabs(b.re);
    double abs_bimag = std::fabs(b.im);
    if (abs_breal >= abs_bimag) {
        if (abs_breal == 0.0) {
            vm.raise(vm.b.ZeroDivisionError, "complex division by zero");
        }
        double ratio = b.im / b.re;
        double denom = b.re + b.im * ratio;
        r.re         = (a.re + a.im * ratio) / denom;
        r.im         = (a.im - a.re * ratio) / denom;
    } else if (abs_bimag >= abs_breal) {
        double ratio = b.re / b.im;
        double denom = b.re * ratio + b.im;
        r.re         = (a.re * ratio + a.im) / denom;
        r.im         = (a.im * ratio - a.re) / denom;
    } else {
        r.re = r.im = NAN;
    }
    return r;
}

static Cx c_mul(Cx a, Cx b) { return Cx{a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }

static Cx c_pow(VM& vm, Cx a, Cx b) {
    if (b.re == 0 && b.im == 0) {
        return Cx{1, 0};
    }
    if (a.re == 0 && a.im == 0) {
        if (b.im != 0 || b.re < 0) {
            vm.raise(vm.b.ZeroDivisionError, "0.0 to a negative or complex power");
        }
        return Cx{0, 0};
    }
    double vabs  = std::hypot(a.re, a.im);
    double len   = std::pow(vabs, b.re);
    double at    = std::atan2(a.im, a.re);
    double phase = at * b.re;
    if (b.im != 0.0) {
        len /= std::exp(at * b.im);
        phase += b.im * std::log(vabs);
    }
    return Cx{len * std::cos(phase), len * std::sin(phase)};
}

static Cx c_powu(Cx x, long n) {
    Cx   r{1, 0};
    Cx   p    = x;
    long mask = 1;
    while (mask > 0 && n >= mask) {
        if (n & mask) {
            r = c_mul(r, p);
        }
        mask <<= 1;
        p = c_mul(p, p);
    }
    return r;
}

static Cx c_powi(VM& vm, Cx x, long n) {
    if (n > 0) {
        return c_powu(x, n);
    }
    return c_quot(vm, Cx{1, 0}, c_powu(x, -n));
}

// float ** float like CPython's float_pow: the special values, a negative base with a
// fractional exponent gives a complex, an overflow raises OverflowError(34, ...) (ERANGE)
static TValue float_pow(VM& vm, double iv, double iw) {
    auto odd_integer = [](double y) { return std::fmod(std::fabs(y), 2.0) == 1.0; };
    if (iw == 0) {
        return TValue::number(1.0);
    }
    if (std::isnan(iv)) {
        return TValue::number(iv);
    }
    if (std::isnan(iw)) {
        return TValue::number(iv == 1.0 ? 1.0 : iw);
    }
    if (std::isinf(iw)) {
        iv = std::fabs(iv);
        if (iv == 1.0) {
            return TValue::number(1.0);
        }
        return TValue::number((iw > 0) == (iv > 1) ? std::fabs(iw) : 0.0);
    }
    if (std::isinf(iv)) {
        bool odd = odd_integer(iw);
        if (iw > 0) {
            return TValue::number(odd ? iv : std::fabs(iv));
        }
        return TValue::number(odd ? std::copysign(0.0, iv) : 0.0);
    }
    if (iv == 0.0) {
        if (iw < 0) {
            vm.raise(vm.b.ZeroDivisionError, "0.0 cannot be raised to a negative power");
        }
        return TValue::number(odd_integer(iw) ? iv : 0.0);
    }
    bool negate = false;
    if (iv < 0.0) {
        if (iw != std::floor(iw)) {
            // (-8) ** (1/3) is complex
            Cx r = c_pow(vm, Cx{iv, 0}, Cx{iw, 0});
            if (std::isinf(r.re) || std::isinf(r.im)) {
                vm.raise(vm.b.OverflowError, "complex exponentiation");
            }
            return vm.new_complex(r.re, r.im);
        }
        iv     = -iv;
        negate = odd_integer(iw);
    }
    if (iv == 1.0) {
        return TValue::number(negate ? -1.0 : 1.0);
    }
    double ix = std::pow(iv, iw);
    if (std::isinf(ix)) {
        // PyErr_SetFromErrno(OverflowError): the args are (errno, strerror(errno))
        vm.raise_value(vm.call(TValue::object(vm.b.OverflowError),
                               {TValue::integer(34), vm.str("Numerical result out of range")}));
    }
    return TValue::number(negate ? -ix : ix);
}

static TValue complex_arith(VM& vm, OpCode op, Cx a, Cx b) {
    Cx r;
    switch (op) {
    case OpCode::ADD: r = Cx{a.re + b.re, a.im + b.im}; break;
    case OpCode::SUB: r = Cx{a.re - b.re, a.im - b.im}; break;
    case OpCode::MUL: r = c_mul(a, b); break;
    case OpCode::DIV: r = c_quot(vm, a, b); break;
    case OpCode::POW:
        if (b.im == 0 && b.re == std::floor(b.re) && std::fabs(b.re) <= 100.0) {
            if (b.re < 0 && a.re == 0 && a.im == 0) {
                vm.raise(vm.b.ZeroDivisionError, "0.0 to a negative or complex power");
            }
            r = c_powi(vm, a, long(b.re));
        } else {
            r = c_pow(vm, a, b);
        }
        if (std::isinf(r.re) || std::isinf(r.im)) {
            vm.raise(vm.b.OverflowError, "complex exponentiation");
        }
        break;
    default: return TValue::undef();
    }
    return vm.new_complex(r.re, r.im);
}

static bool numeric_equal(VM& vm, TValue a, TValue b) {
    // complex and int: the real part is compared exactly with the int (no rounding)
    if ((a.is<Complex>() && is_int_like(b)) || (is_int_like(a) && b.is<Complex>())) {
        Complex* c = a.is<Complex>() ? a.as<Complex>() : b.as<Complex>();
        TValue   i = a.is<Complex>() ? b : a;
        return c->imag == 0 && !std::isnan(c->real) && !std::isinf(c->real) &&
               compare_big_float(to_big(i), c->real) == 0;
    }
    if (a.is<Complex>() || b.is<Complex>()) {
        Cx x, y;
        auto as_cx = [&](TValue v, Cx& out) {
            if (v.is<Long>()) {
                out.re = v.as<Long>()->value.to_double();  // inf never equals a finite value
                out.im = 0;
                return;
            }
            to_complex(vm, v, out);
        };
        as_cx(a, x);
        as_cx(b, y);
        return x.re == y.re && x.im == y.im;
    }
    if (is_int_like(a) && is_int_like(b)) {
        return to_big(a) == to_big(b);
    }
    // Long and float
    double f   = a.is_float() ? a.f : b.f;
    TValue big = a.is_float() ? b : a;
    if (std::isnan(f)) {
        return false;
    }
    return compare_big_float(to_big(big), f) == 0;
}

// Long arithmetic, both operands are int like
static TValue long_arith(VM& vm, OpCode op, BigInt const& x, BigInt const& y) {
    switch (op) {
    case OpCode::ADD: return vm.make_int(x + y);
    case OpCode::SUB: return vm.make_int(x - y);
    case OpCode::MUL: return vm.make_int(x * y);
    case OpCode::DIV: {
        if (y.is_zero()) {
            vm.raise(vm.b.ZeroDivisionError, "division by zero");
        }
        // correctly rounded like CPython: both exact in a double, a single division
        BigInt   a     = x.abs();
        BigInt   b     = y.abs();
        bool     neg   = x.negative() != y.negative();
        uint64_t abits = a.bit_length();
        uint64_t bbits = b.bit_length();
        if (abits <= 53 && bbits <= 53) {
            double r = a.to_double() / b.to_double();
            return TValue::number(neg ? -r : r);
        }

        // q = a * 2^-e / b with 55 or 56 bits, the remainder is folded in a sticky bit,
        // q is converted with a single rounding then scaled back by 2^e
        int64_t e = int64_t(abits) - int64_t(bbits) - 55;
        if (e > 1100) {
            vm.raise(vm.b.OverflowError, "integer division result too large for a float");
        }
        if (e < -1200) {
            return TValue::number(neg ? -0.0 : 0.0);
        }
        BigInt num = e < 0 ? a.shl(uint64_t(-e)) : a;
        BigInt den = e > 0 ? b.shl(uint64_t(e)) : b;
        BigInt q, r;
        BigInt::divmod(num, den, q, r);
        uint64_t mantissa = uint64_t(q.to_int64());
        if (!r.is_zero()) {
            mantissa |= 1;
        }
        double result = std::ldexp(double(mantissa), int(e));
        if (std::isinf(result)) {
            vm.raise(vm.b.OverflowError, "integer division result too large for a float");
        }
        return TValue::number(neg ? -result : result);
    }
    case OpCode::IDIV:
    case OpCode::MOD: {
        BigInt q, r;
        if (!BigInt::divmod(x, y, q, r)) {
            vm.raise(vm.b.ZeroDivisionError,
                     op == OpCode::IDIV ? "integer division or modulo by zero" : "integer modulo by zero");
        }
        return vm.make_int(op == OpCode::IDIV ? q : r);
    }
    case OpCode::POW: {
        if (y.negative()) {
            if (x.is_zero()) {
                vm.raise(vm.b.ZeroDivisionError, "0.0 cannot be raised to a negative power");
            }
            return float_pow(vm, long_to_double(vm, x), y.to_double());
        }
        if (!y.fits_int64()) {
            // only 0, 1 and -1 can be raised to a huge power
            if (x.is_zero() || x == BigInt(1)) {
                return vm.make_int(x);
            }
            if (x == BigInt(-1)) {
                return TValue::integer((y & BigInt(1)).is_zero() ? 1 : -1);
            }
            vm.raise(vm.b.OverflowError, "exponent too large");
        }
        if (vm.max_object_size != 0 && x.bit_length() > 1) {
            // the size of the result before computing it
            uint64_t bits = 0;
            if (LY_MUL_OVERFLOW(uint64_t(x.bit_length() - 1), uint64_t(y.to_int64()), &bits) ||
                bits / 8 > vm.max_object_size) {
                vm.size_exceeded();
            }
        }
        // one step of the budget per 512 bits of the result (2 ** 100000 has no safe point)
        if (x.bit_length() > 1 && y.fits_int64()) {
            uint64_t bits = 0;
            if (!LY_MUL_OVERFLOW(uint64_t(x.bit_length()), uint64_t(y.to_int64()), &bits)) {
                vm.work(std::max<int64_t>(1, int64_t(bits / 512)));
            }
        }
        return vm.make_int(x.pow(uint64_t(y.to_int64())));
    }
    case OpCode::SHL:
    case OpCode::SHR: {
        if (y.negative()) {
            vm.raise(vm.b.ValueError, "negative shift count");
        }
        if (!y.fits_int64() || y.to_int64() > (int64_t(1) << 40)) {
            if (op == OpCode::SHR || x.is_zero()) {
                return TValue::integer(x.negative() ? -1 : 0);
            }
            vm.raise(vm.b.OverflowError, "too many digits in integer");
        }
        uint64_t n = uint64_t(y.to_int64());
        if (op == OpCode::SHL) {
            vm.check_size(std::size_t(n / 8));
            // the work of the shift: n bits, one step of the budget per 512 of them
            vm.work(std::max<int64_t>(1, int64_t(n) / 512));
        }
        return vm.make_int(op == OpCode::SHL ? x.shl(n) : x.shr(n));
    }
    case OpCode::BAND: return vm.make_int(x & y);
    case OpCode::BOR: return vm.make_int(x | y);
    case OpCode::BXOR: return vm.make_int(x ^ y);
    default: break;
    }
    return TValue::undef();
}

static bool is_exception(VM& vm, TValue v) { return v.is<Instance>() && vm.isinstance(v, vm.b.BaseException); }

// =============================================================================
// Truth, repr, str
// =============================================================================

bool VM::truthy(TValue v) {
    switch (v.type) {
    case VType::Undef:
    case VType::None: return false;
    case VType::Bool: return v.b;
    case VType::Int: return v.i != 0;
    case VType::Float: return v.f != 0;
    case VType::Obj: break;
    }

    if (is_not_implemented(v)) {
        warn(b.DeprecationWarning, "NotImplemented should not be used in a boolean context");
        return true;
    }
    if (v.o->subclass != nullptr) {
        TValue method;
        if (user_special(v, names.__bool__, method) || user_special(v, names.__len__, method)) {
            return truthy(call(method, {}));
        }
        TValue p = plain(v);
        if (!p.same(v)) {
            return truthy(p);
        }
    }

    switch (v.o->kind) {
    case ObjType::String: return !v.as<String>()->data.empty();
    case ObjType::BoxedFloat: return v.as<BoxedFloat>()->value != 0;
    case ObjType::List: return !v.as<List>()->items.empty();
    case ObjType::Tuple: return !v.as<Tuple>()->items.empty();
    case ObjType::Dict: return v.as<Dict>()->table.size() > 0;
    case ObjType::Set: return v.as<Set>()->table.size() > 0;
    case ObjType::Range: return v.as<Range>()->big ? !v.as<Range>()->big->length.is_zero() : v.as<Range>()->length() > 0;
    case ObjType::DictView: return v.as<DictView>()->dict->table.size() > 0;
    case ObjType::MappingProxy: return v.as<MappingProxy>()->table().size() > 0;
    case ObjType::Complex: return v.as<Complex>()->real != 0 || v.as<Complex>()->imag != 0;
    case ObjType::Bytes: return !v.as<Bytes>()->data.empty();
    case ObjType::ByteArray: return !v.as<ByteArray>()->data.empty();
    case ObjType::MemoryView: return buffer_len(*this, v) > 0;
    case ObjType::Instance: {
        TValue method;
        if (special(v, names.__bool__, method)) {
            return truthy(call(method, {}));
        }
        if (special(v, names.__len__, method)) {
            return truthy(call(method, {}));
        }
        return true;
    }
    default: return true;
    }
}

NativeRecursion::NativeRecursion(VM& vm, char const* where): vm(vm) {
    if (vm.native_depth >= max_native_depth || stack_exhausted()) {
        vm.raise(vm.b.RecursionError, std::string("maximum recursion depth exceeded") + where);
    }
    vm.native_depth += 1;
}

namespace {
// guard against infinite recursion when printing recursive containers (VM::repr_stack)
struct ReprGuard {
    ReprGuard(VM& vm, GCObject* obj): vm(vm), obj(obj) {
        for (GCObject* o: vm.repr_stack) {
            if (o == obj) {
                recursive = true;
                return;
            }
        }
        vm.repr_stack.push_back(obj);
    }
    ~ReprGuard() {
        if (!recursive) {
            vm.repr_stack.pop_back();
        }
    }

    VM&       vm;
    GCObject* obj;
    bool      recursive = false;
};
}  // namespace

static std::string join_repr(VM& vm, std::vector<TValue> const& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); i++) {
        if (i > 0) {
            out += ", ";
        }
        out += vm.repr(items[i]);
    }
    return out;
}

static std::string function_qualname(Closure* fn) {
    return fn->qualname.is<String>() ? fn->qualname.as<String>()->data : fn->proto->qualname;
}

static std::string class_qualname(Class* cls) { return cls->qualname.empty() ? cls->name : cls->qualname; }

// module.qualname as shown by the repr of classes and instances (builtins have no module)
static std::string class_path(VM& vm, Class* cls) {
    TValue* mod = cls->dict.find_str(vm.intern("__module__"));
    if (mod != nullptr && mod->is<String>() && mod->as<String>()->data != "builtins") {
        return mod->as<String>()->data + "." + class_qualname(cls);
    }
    return class_qualname(cls);
}

std::string VM::repr(TValue v) {
    if (is_not_implemented(v)) {
        return "NotImplemented";
    }
    if (v.is_obj() && v.o->subclass != nullptr) {
        TValue user;
        if (user_special(v, names.__repr__, user)) {
            TValue r = call(user, {});
            if (!r.is<String>()) {
                raise(b.TypeError, "__repr__ returned non-string (type " + type_name(r) + ")");
            }
            return r.as<String>()->data;
        }
        v = plain(v);
    }
    switch (v.type) {
    case VType::Undef: return "<unbound>";
    case VType::None: return "None";
    case VType::Bool: return v.b ? "True" : "False";
    case VType::Int: return std::to_string(v.i);
    case VType::Float: return float_repr(v.f);
    case VType::Obj: break;
    }

    if (v.o->kind == ObjType::String) {
        return string_repr(v.as<String>()->data);
    }
    NativeRecursion depth(*this, " while getting the repr of an object");
    switch (v.o->kind) {
    case ObjType::List: {
        ReprGuard guard(*this, v.o);
        if (guard.recursive) {
            return "[...]";
        }
        return "[" + join_repr(*this, v.as<List>()->items) + "]";
    }
    case ObjType::Tuple: {
        auto& items = v.as<Tuple>()->items;
        if (items.size() == 1) {
            return "(" + repr(items[0]) + ",)";
        }
        return "(" + join_repr(*this, items) + ")";
    }
    case ObjType::Dict: {
        ReprGuard guard(*this, v.o);
        if (guard.recursive) {
            return "{...}";
        }
        std::string out = "{";
        bool        first = true;
        for (auto& e: v.as<Dict>()->table.entries) {
            if (!e.alive) {
                continue;
            }
            if (!first) {
                out += ", ";
            }
            first = false;
            out += repr(e.key) + ": " + repr(e.value);
        }
        return out + "}";
    }
    case ObjType::Set: {
        Set* s = v.as<Set>();
        if (v.o->subclass != nullptr) {
            // class S(set): S({1}), printed like a set inside (restored even if an element raises)
            Class* cls = v.o->subclass;
            if (s->table.size() == 0) {
                return cls->name + "()";
            }
            struct Restore {
                Set*   s;
                Class* cls;
                bool   frozen;
                ~Restore() {
                    s->subclass = cls;
                    s->frozen   = frozen;
                }
            } restore{s, cls, s->frozen};
            s->subclass = nullptr;
            s->frozen   = false;
            return cls->name + "(" + repr(v) + ")";
        }
        if (s->frozen) {
            if (s->table.size() == 0) {
                return "frozenset()";
            }
            // printed like a set inside frozenset(...), the flag is restored even if an
            // element __repr__ raises
            struct Thaw {
                Set* s;
                ~Thaw() { s->frozen = true; }
            } thaw{s};
            s->frozen = false;
            return "frozenset(" + repr(v) + ")";
        }
        if (s->table.size() == 0) {
            return "set()";
        }
        std::string out = "{";
        bool        first = true;
        for (auto& e: s->table.entries) {
            if (!e.alive) {
                continue;
            }
            if (!first) {
                out += ", ";
            }
            first = false;
            out += repr(e.key);
        }
        return out + "}";
    }
    case ObjType::Proto: {
        Proto* code = v.as<Proto>();
        return "<code object " + code->name + " at " + address(v.o) + ", file \"" + code->source + "\", line " +
               std::to_string(code->firstlineno) + ">";
    }
    case ObjType::Closure: return "<function " + function_qualname(v.as<Closure>()) + " at " + address(v.o) + ">";
    case ObjType::UpVal: return "<cell>";
    case ObjType::Native: {
        Native* n = v.as<Native>();
        if (!n->self.is_undef()) {
            std::string at = n->self.is_obj() ? address(n->self.o) : address((void const*)(uintptr_t)hash(n->self));
            std::string of = " of " + type_name(n->self) + " object at " + at + ">";
            if (n->kind == Native::Kind::Slot) {
                return "<method-wrapper '" + n->name + "'" + of;
            }
            return "<built-in method " + n->name + of;
        }
        switch (n->kind) {
        case Native::Kind::Slot: return "<slot wrapper '" + n->name + "' of '" + n->owner + "' objects>";
        case Native::Kind::Method: return "<method '" + n->name + "' of '" + n->owner + "' objects>";
        default: return "<built-in function " + n->name + ">";
        }
    }
    case ObjType::BoundMethod: {
        BoundMethod* m    = v.as<BoundMethod>();
        if (m->func.is<Native>()) {
            std::string at = m->self.is_obj() ? address(m->self.o) : address((void const*)(uintptr_t)hash(m->self));
            return "<built-in method " + m->func.as<Native>()->name + " of " + type_name(m->self) + " object at " +
                   at + ">";
        }
        std::string  name = m->func.is<Closure>() ? function_qualname(m->func.as<Closure>()) : repr(m->func);
        return "<bound method " + name + " of " + repr(m->self) + ">";
    }
    case ObjType::Class: return "<class '" + class_path(*this, v.as<Class>()) + "'>";
    case ObjType::Instance: {
        TValue method;
        if (special(v, names.__repr__, method)) {
            TValue r = call(method, {});
            if (!r.is<String>()) {
                raise(b.TypeError, "__repr__ returned non-string (type " + type_name(r) + ")");
            }
            return r.as<String>()->data;
        }
        return is_exception(*this, v) ? exception_repr(v) : default_repr(v);
    }
    case ObjType::Generator: {
        Generator*  g    = v.as<Generator>();
        std::string name = g->qualname.is<String>() ? g->qualname.as<String>()->data : "?";
        return "<" + type_name(v) + " object " + name + " at " + address(v.o) + ">";
    }
    case ObjType::Iterator: return default_repr(v);  // <__main__.Z object at 0x...> for a subclass
    case ObjType::Slice: {
        Slice* s = v.as<Slice>();
        return "slice(" + repr(s->start) + ", " + repr(s->stop) + ", " + repr(s->step) + ")";
    }
    case ObjType::Range: {
        BigRange r = range_values(v.as<Range>());
        if (r.step == BigInt(1)) {
            return "range(" + r.start.to_string() + ", " + r.stop.to_string() + ")";
        }
        return "range(" + r.start.to_string() + ", " + r.stop.to_string() + ", " + r.step.to_string() + ")";
    }
    case ObjType::DictView: {
        static const char* names[] = {"dict_keys", "dict_values", "dict_items"};
        std::vector<TValue> items = to_vector(v);
        return std::string(names[v.as<DictView>()->mode]) + "(" + repr(TValue::object(new_list(std::move(items)))) + ")";
    }
    case ObjType::MappingProxy: {
        Dict* copy = new_dict();
        copy->table = v.as<MappingProxy>()->table();
        return "mappingproxy(" + repr(TValue::object(copy)) + ")";
    }
    case ObjType::Module: {
        // <module 'm' from 'm.py'>, <module 'sys' (built-in)>
        Module* mod = v.as<Module>();
        TValue* file = mod->globals->table.find(str("__file__"));
        if (file != nullptr && file->is<String>()) {
            return "<module '" + mod->name + "' from '" + file->as<String>()->data + "'>";
        }
        // python's builtin modules (types and importlib are python files there)
        if (file == nullptr && (mod->name == "sys" || mod->name == "builtins" || mod->name == "math")) {
            return "<module '" + mod->name + "' (built-in)>";
        }
        return "<module '" + mod->name + "'>";
    }
    case ObjType::Property: return "<property object at " + address(v.o) + ">";
    case ObjType::Traceback: return "<traceback object at " + address(v.o) + ">";
    case ObjType::StaticMethod: return "<staticmethod(" + repr(v.as<StaticMethod>()->fn) + ")>";
    case ObjType::ClassMethod: return "<classmethod(" + repr(v.as<ClassMethod>()->fn) + ")>";
    case ObjType::Super: return "<super: <class '" + v.as<Super>()->start->name + "'>>";
    case ObjType::Complex: return complex_repr(v.as<Complex>()->real, v.as<Complex>()->imag);
    case ObjType::Bytes: return bytes_repr(v.as<Bytes>()->data);
    case ObjType::ByteArray: return bytearray_repr(*this, v);
    case ObjType::MemoryView:
        return std::string(v.as<MemoryView>()->view.released() ? "<released memory at " : "<memory at ") +
               address(v.o) + ">";
    case ObjType::Long: {
        // the decimal digits of a big int: the conversion divides the value again and again, so
        // charge it from the size of the value, before it runs (VM::tick_big_int)
        tick_big_int(v.as<Long>()->value);
        return v.as<Long>()->value.to_string();
    }
    case ObjType::BoxedFloat: return float_repr(v.as<BoxedFloat>()->value);
    case ObjType::Ellipsis: return "Ellipsis";
    case ObjType::Member:
        return "<member '" + v.as<Member>()->name->data + "' of '" + v.as<Member>()->owner->name + "' objects>";
    case ObjType::WeakRef: {
        // <weakref at 0x...; to 'C' at 0x... (name)>, <weakref at 0x...; dead>
        WeakRef*    ref  = v.as<WeakRef>();
        std::string text = "<weakref at " + address(v.o) + "; ";
        if (ref->referent == nullptr) {
            return text + "dead>";
        }
        TValue target = TValue::object(ref->referent);
        text += "to '" + class_of(target)->name + "' at " + address(ref->referent);
        TValue name;
        if (try_getattr(target, names.__name__, name) && name.is<String>()) {
            text += " (" + name.as<String>()->data + ")";
        }
        return text + ">";
    }
    }
    return "<object>";
}

std::string VM::to_str(TValue v) {
    if (v.is<String>() && v.o->subclass == nullptr) {
        return v.as<String>()->data;
    }
    if (v.is_obj() && v.o->subclass != nullptr) {
        // the user __str__, else str.__str__ / bytes.__str__, else the user __repr__
        TValue user;
        bool   own_str = v.is<String>() || v.is<Bytes>();
        if (user_special(v, names.__str__, user) || (!own_str && user_special(v, names.__repr__, user))) {
            TValue r = call(user, {});
            if (!r.is<String>()) {
                raise(b.TypeError, "__str__ returned non-string (type " + type_name(r) + ")");
            }
            return r.as<String>()->data;
        }
        if (v.is<String>()) {
            return v.as<String>()->data;
        }
        v = plain(v);
    }
    if (v.is<MappingProxy>()) {
        // str() of a mappingproxy is the str() of its mapping (repr adds `mappingproxy(...)`)
        MappingProxy* proxy = v.as<MappingProxy>();
        if (proxy->dict != nullptr) {
            return to_str(TValue::object(proxy->dict));
        }
        Dict* copy  = new_dict();
        copy->table = proxy->table();
        return repr(TValue::object(copy));
    }
    if (v.is<Instance>()) {
        TValue method;
        if (special(v, names.__str__, method)) {
            TValue r = call(method, {});
            if (!r.is<String>()) {
                raise(b.TypeError, "__str__ returned non-string (type " + type_name(r) + ")");
            }
            return r.as<String>()->data;
        }
        if (is_exception(*this, v)) {
            return exception_str(v);
        }
    }
    return repr(v);
}

// BaseException.__repr__: E('message')
std::string VM::exception_repr(TValue v) {
    std::string inner = join_repr(*this, exc_args(v).as<Tuple>()->items);
    return v.as<Instance>()->cls->name + "(" + inner + ")";
}

// object.__repr__: <__main__.C object at 0x...>
std::string VM::default_repr(TValue v, bool as_instance) {
    if (v.is<Class>() && !as_instance) {
        return "<class '" + class_path(*this, v.as<Class>()) + "'>";
    }
    std::string at = v.is_obj() ? address(v.o) : address((void const*)(uintptr_t)hash(v));
    return "<" + class_path(*this, class_of(v)) + " object at " + at + ">";
}

// BaseException.__str__: the argument, or the arguments
std::string VM::exception_str(TValue v) {
    // UnicodeEncodeError / UnicodeDecodeError: 'utf-8' codec can't decode byte 0xff in position 0: ...
    bool decode = isinstance(v, b.UnicodeDecodeError);
    if (decode || isinstance(v, b.UnicodeEncodeError)) {
        HashTable& attrs    = v.as<Instance>()->attrs();
        TValue*    encoding = attrs.find(TValue::object(intern("encoding")));
        TValue*    object   = attrs.find(TValue::object(intern("object")));
        TValue*    start    = attrs.find(TValue::object(intern("start")));
        TValue*    end      = attrs.find(TValue::object(intern("end")));
        TValue*    reason   = attrs.find(TValue::object(intern("reason")));
        if (encoding != nullptr && object != nullptr && start != nullptr && end != nullptr && reason != nullptr &&
            start->is_integral() && end->is_integral()) {
            int64_t     from = start->as_int();
            int64_t     to   = end->as_int();
            std::string head = "'" + to_str(*encoding) + "' codec can't " + (decode ? "decode" : "encode");
            char        buf[64];
            if (decode && object->is<Bytes>() && to == from + 1 && from >= 0 &&
                from < int64_t(object->as<Bytes>()->data.size())) {
                snprintf(buf, sizeof(buf), " byte 0x%02x in position %lld: ",
                         (unsigned char)(object->as<Bytes>()->data[std::size_t(from)]), (long long)from);
                return head + buf + to_str(*reason);
            }
            if (!decode && object->is<String>() && to == from + 1 && from >= 0) {
                TValue ch = getitem(*object, TValue::integer(from));
                if (ch.is<String>()) {
                    uint32_t cp = utf8_decode(ch.as<String>()->data);
                    snprintf(buf, sizeof(buf), cp < 0x100 ? "'\\x%02x'" : cp < 0x10000 ? "'\\u%04x'" : "'\\U%08x'", cp);
                    return head + " character " + buf + " in position " + std::to_string(from) + ": " + to_str(*reason);
                }
            }
            snprintf(buf, sizeof(buf), " in position %lld-%lld: ", (long long)from, (long long)(to - 1));
            return head + (decode ? " bytes" : " characters") + buf + to_str(*reason);
        }
    }
    // OSError: [Errno 2] No such file or directory: 'name'
    if (isinstance(v, b.OSError)) {
        HashTable& attrs     = v.as<Instance>()->attrs();
        TValue*    err       = attrs.find(TValue::object(intern("errno")));
        TValue*    message   = attrs.find(TValue::object(intern("strerror")));
        TValue*    filename  = attrs.find(TValue::object(intern("filename")));
        TValue*    filename2 = attrs.find(TValue::object(intern("filename2")));
        if (err != nullptr && message != nullptr) {
            std::string head = "[Errno " + to_str(*err) + "] " + to_str(*message);
            if (filename != nullptr && !filename->is_none()) {
                if (filename2 != nullptr && !filename2->is_none()) {
                    return head + ": " + repr(*filename) + " -> " + repr(*filename2);
                }
                return head + ": " + repr(*filename);
            }
            if (!err->is_none() && !message->is_none()) {
                return head;
            }
        }
    }
    // ImportError shows its msg attribute when it is a str
    if (isinstance(v, b.ImportError)) {
        TValue* msg = v.as<Instance>()->attrs().find(TValue::object(intern("msg")));
        if (msg != nullptr && msg->is<String>()) {
            return msg->as<String>()->data;
        }
    }
    TValue args  = exc_args(v);
    auto&  items = args.as<Tuple>()->items;
    if (items.empty()) {
        return "";
    }
    if (items.size() == 1) {
        // KeyError shows the repr of the missing key
        if (isinstance(v, b.KeyError)) {
            return repr(items[0]);
        }
        return to_str(items[0]);
    }
    return repr(args);
}

// =============================================================================
// Hash & equality
// =============================================================================

static uint64_t hash_combine(uint64_t seed, uint64_t value) {
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

// CPython's hash of bytes and str: siphash13 with the key of PYTHONHASHSEED=0 (zero), the hash
// of the empty string is 0 (Python/pyhash.c)
static uint64_t siphash13(const uint8_t* in, std::size_t size) {
    auto rotate = [](uint64_t x, int b) { return (x << b) | (x >> (64 - b)); };
    uint64_t b  = uint64_t(size) << 56;
    uint64_t v0 = 0x736f6d6570736575ULL;
    uint64_t v1 = 0x646f72616e646f6dULL;
    uint64_t v2 = 0x6c7967656e657261ULL;
    uint64_t v3 = 0x7465646279746573ULL;
    auto     round = [&]() {
        v0 += v1;
        v2 += v3;
        v1 = rotate(v1, 13) ^ v0;
        v3 = rotate(v3, 16) ^ v2;
        v0 = rotate(v0, 32);
        v2 += v1;
        v0 += v3;
        v1 = rotate(v1, 17) ^ v2;
        v3 = rotate(v3, 21) ^ v0;
        v2 = rotate(v2, 32);
    };
    auto load = [](const uint8_t* p, std::size_t n) {
        uint64_t t = 0;
        for (std::size_t i = 0; i < n; i++) {
            t |= uint64_t(p[i]) << (8 * i);  // little endian
        }
        return t;
    };
    while (size >= 8) {
        uint64_t mi = load(in, 8);
        in += 8;
        size -= 8;
        v3 ^= mi;
        round();
        v0 ^= mi;
    }
    b |= load(in, size);
    v3 ^= b;
    round();
    v0 ^= b;
    v2 ^= 0xff;
    round();
    round();
    round();
    return (v0 ^ v1) ^ (v2 ^ v3);
}

uint64_t bytes_hash(std::string_view data) {
    if (data.empty()) {
        return 0;
    }
    uint64_t h = siphash13(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    return int64_t(h) == -1 ? uint64_t(-2) : h;
}

// python hashes the code points in the narrowest of latin-1, UCS-2 and UCS-4 (PEP 393)
uint64_t str_hash(std::string_view utf8, bool ascii) {
    if (ascii) {
        return bytes_hash(utf8);
    }
    std::vector<uint32_t> points;
    uint32_t              top = 0;
    for (std::string_view c: utf8_chars(utf8)) {
        points.push_back(utf8_decode(c));
        top = std::max(top, points.back());
    }
    std::size_t          width = top < 0x100 ? 1 : (top < 0x10000 ? 2 : 4);
    std::vector<uint8_t> units;
    units.reserve(points.size() * width);
    for (uint32_t cp: points) {
        for (std::size_t i = 0; i < width; i++) {
            units.push_back(uint8_t(cp >> (8 * i)));
        }
    }
    uint64_t h = siphash13(units.data(), units.size());
    return int64_t(h) == -1 ? uint64_t(-2) : h;
}

// the result of a python __hash__ method
uint64_t VM::user_hash(TValue method) {
    TValue r = call_dunder(method, {});
    if (!is_int_like(r)) {
        raise(b.TypeError, "__hash__ method should return an integer");
    }
    if (r.is<Long>()) {
        return r.as<Long>()->value.hash();
    }
    int64_t h = plain(r).as_int();
    return uint64_t(h == -1 ? -2 : h);
}

// python's numeric hashes (CPython's Python/pyhash.c): the value modulo 2^61 - 1, the same
// for equal ints, floats and complex numbers, -1 is -2
static constexpr uint64_t hash_modulus = (uint64_t(1) << 61) - 1;

static uint64_t hash_int(int64_t v) {
    uint64_t magnitude = v < 0 ? uint64_t(0) - uint64_t(v) : uint64_t(v);
    int64_t  h         = int64_t(magnitude % hash_modulus);
    h                  = v < 0 ? -h : h;
    return uint64_t(h == -1 ? -2 : h);
}

static uint64_t hash_double(double v) {
    if (!std::isfinite(v)) {
        return std::isinf(v) ? uint64_t(v > 0 ? 314159 : -314159) : 0;
    }
    int      e    = 0;
    double   m    = std::frexp(v, &e);
    int      sign = 1;
    if (m < 0) {
        sign = -1;
        m    = -m;
    }
    uint64_t x = 0;
    while (m != 0.0) {
        x = ((x << 28) & hash_modulus) | x >> (61 - 28);
        m *= 268435456.0;
        e -= 28;
        uint64_t y = uint64_t(m);
        m -= double(y);
        x += y;
        if (x >= hash_modulus) {
            x -= hash_modulus;
        }
    }
    e = e >= 0 ? e % 61 : 61 - 1 - ((-1 - e) % 61);
    x = ((x << e) & hash_modulus) | x >> (61 - e);
    int64_t h = int64_t(x) * sign;
    return uint64_t(h == -1 ? -2 : h);
}

uint64_t VM::hash(TValue v) {
    switch (v.type) {
    case VType::Undef:
    case VType::None: return 0xFCA86420;  // python 3.12's constant hash of None
    case VType::Bool:
    case VType::Int: return hash_int(v.as_int());
    case VType::Float: return hash_double(v.f);
    case VType::Obj: break;
    }

    if (v.o->subclass != nullptr) {
        // the user __hash__ (None when a class defines __eq__ without __hash__)
        for (Class* c: v.o->subclass->mro) {
            if (c->is_builtin) {
                break;
            }
            TValue* method = c->dict.find_str(names.__hash__);
            if (method != nullptr && method->is_none()) {
                raise(b.TypeError, "unhashable type: '" + type_name(v) + "'");
            }
            if (method != nullptr) {
                return user_hash(bind(*method, v, v.o->subclass));
            }
        }
        if (!v.is<String>()) {
            TValue p = plain(v);
            if (!p.same(v)) {
                return hash(p);
            }
        }
    }

    switch (v.o->kind) {
    case ObjType::String: return v.as<String>()->hash;
    case ObjType::Tuple: {
        // CPython's xxHash based tuple hash (Objects/tupleobject.c); the nested tuples are
        // hashed with a stack of their own (python does not limit their depth)
        struct Level {
            Tuple*      tuple;
            std::size_t next;
            uint64_t    acc;
        };
        constexpr uint64_t prime1 = 11400714785074694791ULL;
        constexpr uint64_t prime2 = 14029467366897019727ULL;
        constexpr uint64_t prime5 = 2870177450012600261ULL;
        std::vector<Level> stack{{v.as<Tuple>(), 0, prime5}};
        while (true) {
            Level& top = stack.back();
            if (top.next == top.tuple->items.size()) {
                uint64_t acc = top.acc + (top.tuple->items.size() ^ (prime5 ^ 3527539UL));
                acc          = int64_t(acc) == -1 ? 1546275796 : acc;
                stack.pop_back();
                if (stack.empty()) {
                    return acc;
                }
                Level& parent = stack.back();
                parent.acc += acc * prime2;
                parent.acc = ((parent.acc << 31) | (parent.acc >> 33)) * prime1;
                parent.next += 1;
                continue;
            }
            TValue item = top.tuple->items[top.next];
            if (item.is<Tuple>() && item.o->subclass == nullptr) {
                stack.push_back({item.as<Tuple>(), 0, prime5});
                continue;
            }
            uint64_t lane = hash(item);
            Level&   cur  = stack.back();  // hash() does not touch the stack
            cur.acc += lane * prime2;
            cur.acc = ((cur.acc << 31) | (cur.acc >> 33)) * prime1;
            cur.next += 1;
        }
    }
    case ObjType::Set: {
        if (!v.as<Set>()->frozen) {
            raise(b.TypeError, "unhashable type: '" + type_name(v) + "'");
        }
        // python's frozenset hash (independent of the order of the keys) from the hashes
        // kept in the slots, computed once
        Set* set = v.as<Set>();
        if (!set->hashed) {
            HashTable const& t    = set->table;
            uint64_t         h    = 0;
            auto             bits = [](uint64_t x) { return ((x ^ 89869747ULL) ^ (x << 16)) * 3644798167ULL; };
            for (std::size_t j = 0; j < t.entries.size(); j++) {
                if (t.entries[j].alive) {
                    h ^= bits(uint64_t(t.hashes[j]));
                }
            }
            h ^= (uint64_t(t.size()) + 1) * 1927868237ULL;
            h ^= (h >> 11) ^ (h >> 25);
            h = h * 69069U + 907133923ULL;
            if (int64_t(h) == -1) {
                h = 590923713ULL;
            }
            set->hash   = h;
            set->hashed = true;
        }
        return set->hash;
    }
    case ObjType::List:
    case ObjType::Dict: raise(b.TypeError, "unhashable type: '" + type_name(v) + "'");
    case ObjType::Instance: {
        Class*  cls    = v.as<Instance>()->cls;
        TValue* method = lookup(cls, names.__hash__);
        if (method != nullptr && method->is_none()) {
            raise(b.TypeError, "unhashable type: '" + type_name(v) + "'");
        }
        if (method != nullptr && method != b.object->dict.find_str(names.__hash__)) {
            return user_hash(bind(*method, v, cls));
        }
        return std::hash<void*>()(v.o);
    }
    case ObjType::Range: {
        // like CPython: hash((len, start, step)), start and step are None when they do not
        // matter (empty range, one item), equal ranges have the same hash
        BigRange    r = range_values(v.as<Range>());
        uint64_t h = r.length.hash();
        if (!r.length.is_zero()) {
            h = hash_combine(h, r.start.hash());
            if (r.length != BigInt(1)) {
                h = hash_combine(h, r.step.hash());
            }
        }
        return h;
    }
    case ObjType::Long: return v.as<Long>()->value.hash();
    case ObjType::Bytes: return bytes_hash(v.as<Bytes>()->data);
    case ObjType::ByteArray: raise(b.TypeError, "unhashable type: '" + type_name(v) + "'");
    case ObjType::MemoryView: return memoryview_hash(*this, v);
    case ObjType::WeakRef: {
        // the hash of the referent, kept once computed (a dead reference never hashed: TypeError)
        WeakRef* ref = v.as<WeakRef>();
        if (!ref->hashed) {
            if (ref->referent == nullptr) {
                raise(b.TypeError, "weak object has gone away");
            }
            ref->hash   = int64_t(hash(TValue::object(ref->referent)));
            ref->hashed = true;
        }
        return uint64_t(ref->hash);
    }
    case ObjType::Complex: {
        Complex* c = v.as<Complex>();
        uint64_t h = uint64_t(hash_double(c->real)) + 1000003 * uint64_t(hash_double(c->imag));
        return uint64_t(int64_t(h) == -1 ? -2 : int64_t(h));
    }
    // the methods are equal when bound to the same object (by identity): the same hash
    case ObjType::BoundMethod: {
        BoundMethod* m    = v.as<BoundMethod>();
        auto         self = m->self.is_obj() ? std::hash<void*>()(m->self.o) : hash(m->self);
        return self ^ (m->func.is_obj() ? std::hash<void*>()(m->func.o) : hash(m->func));
    }
    case ObjType::Native: {
        Native* n = v.as<Native>();
        if (n->self.is_undef()) {
            return std::hash<void*>()(v.o);
        }
        auto self = n->self.is_obj() ? std::hash<void*>()(n->self.o) : hash(n->self);
        return self ^ std::hash<std::string>()(n->name);
    }
    // python 3.12: slices hash like the tuples (start, stop, step)
    case ObjType::Slice: {
        Slice*   sl = v.as<Slice>();
        uint64_t h  = 0x345678;
        for (TValue part: {sl->start, sl->stop, sl->step}) {
            h = (h ^ hash(part)) * 1000003;
        }
        return h;
    }
    default: return std::hash<void*>()(v.o);
    }
}

static bool sequence_equal(VM& vm, std::vector<TValue> const& a, std::vector<TValue> const& b) {
    if (a.size() != b.size()) {
        return false;
    }
    NativeRecursion depth(vm, " in comparison");
    for (std::size_t i = 0; i < a.size(); i++) {
        if (!a[i].same(b[i]) && !vm.equal(a[i], b[i])) {
            return false;
        }
    }
    return true;
}

static bool table_keys_subset(VM& vm, HashTable& a, HashTable& b) {
    for (auto& e: a.entries) {
        if (e.alive && b.find(e.key) == nullptr) {
            return false;
        }
    }
    return true;
}

bool VM::equal(TValue a, TValue b_) {
    if ((a.is_obj() && a.o->subclass != nullptr) || (b_.is_obj() && b_.o->subclass != nullptr)) {
        TValue r;
        if (user_compare(OpCode::EQ, a, b_, r)) {
            return truthy(r);
        }
    }
    return builtin_equal(a, b_);
}

bool VM::builtin_equal(TValue a, TValue b_) {
    if (a.is<BoxedFloat>()) {
        a = TValue::number(a.as<BoxedFloat>()->value);
    }
    if (b_.is<BoxedFloat>()) {
        b_ = TValue::number(b_.as<BoxedFloat>()->value);
    }
    if ((a.is_obj() || b_.is_obj()) && is_numeric(a) && is_numeric(b_)) {
        return numeric_equal(*this, a, b_);
    }
    if (a.is_number() && b_.is_number()) {
        if (a.is_integral() && b_.is_integral()) {
            return a.as_int() == b_.as_int();
        }
        if (a.is_float() && b_.is_float()) {
            return a.f == b_.f;
        }
        // int and float: exact comparison
        double  f = a.is_float() ? a.f : b_.f;
        int64_t i = a.is_float() ? b_.as_int() : a.as_int();
        if (i > -(int64_t(1) << 53) && i < (int64_t(1) << 53)) {
            return double(i) == f;
        }
        return !std::isnan(f) && compare_big_float(BigInt(i), f) == 0;
    }
    if (a.is_none() || b_.is_none()) {
        return a.type == b_.type;
    }

    if (a.is<Instance>() || b_.is<Instance>()) {
        // a.__eq__(b), then b.__eq__(a) when it returns NotImplemented, then identity
        TValue method;
        if (special(a, names.__eq__, method)) {
            TValue r = call_dunder(method, {b_});
            if (!is_not_implemented(r)) {
                return truthy(r);
            }
        }
        if (special(b_, names.__eq__, method)) {
            TValue r = call_dunder(method, {a});
            if (!is_not_implemented(r)) {
                return truthy(r);
            }
        }
        return a.same(b_);
    }

    if (!a.is_obj() || !b_.is_obj()) {
        return false;
    }
    if (a.o == b_.o) {
        return true;
    }

    // two live weak references compare their referents, else they are compared by identity
    if (a.is<WeakRef>() || b_.is<WeakRef>()) {
        if (a.is<WeakRef>() && b_.is<WeakRef>() && a.as<WeakRef>()->referent != nullptr &&
            b_.as<WeakRef>()->referent != nullptr) {
            Pin pin(*this, {TValue::object(a.as<WeakRef>()->referent), TValue::object(b_.as<WeakRef>()->referent)});
            return equal(pin[0], pin[1]);
        }
        return false;
    }

    // keys and items views compare like sets (with sets and other views)
    auto set_like = [](TValue const& v) {
        return v.is<Set>() || (v.is<DictView>() && v.as<DictView>()->mode != 1);
    };
    if ((a.is<DictView>() || b_.is<DictView>()) && set_like(a) && set_like(b_)) {
        // the user __hash__ / __eq__ calls may collect (DunderGC)
        Pin pin(*this, {TValue::object(to_set(a))});
        pin.add(TValue::object(to_set(b_)));
        return equal(pin[0], pin[1]);
    }

    // a mappingproxy compares like the namespace dict (with dicts and other proxies)
    if (a.is<MappingProxy>() || b_.is<MappingProxy>()) {
        auto as_dict = [this](TValue v) {
            if (v.is<MappingProxy>()) {
                Dict* copy  = new_dict();
                copy->table = v.as<MappingProxy>()->table();
                return TValue::object(copy);
            }
            return v;
        };
        Pin pin(*this, {as_dict(a), as_dict(b_)});
        return pin[0].is<Dict>() && pin[1].is<Dict>() && equal(pin[0], pin[1]);
    }

    if (a.is<ByteArray>() || b_.is<ByteArray>() || a.is<MemoryView>() || b_.is<MemoryView>()) {
        int r = bytes_compare(*this, OpCode::EQ, a, b_);
        if (r >= 0) {
            return r == 1;
        }
    }

    if (a.o->kind != b_.o->kind) {
        return false;
    }

    switch (a.o->kind) {
    // strings are interned (but not the instances of the subclasses of str)
    case ObjType::String:
        return (a.o->subclass != nullptr || b_.o->subclass != nullptr) &&
               a.as<String>()->data == b_.as<String>()->data;
    case ObjType::Bytes: return a.as<Bytes>()->data == b_.as<Bytes>()->data;
    case ObjType::List: return sequence_equal(*this, a.as<List>()->items, b_.as<List>()->items);
    case ObjType::Tuple: return sequence_equal(*this, a.as<Tuple>()->items, b_.as<Tuple>()->items);
    case ObjType::Dict: {
        HashTable& ta = a.as<Dict>()->table;
        HashTable& tb = b_.as<Dict>()->table;
        if (ta.size() != tb.size()) {
            return false;
        }
        NativeRecursion depth(*this, " in comparison");
        for (auto& e: ta.entries) {
            if (!e.alive) {
                continue;
            }
            TValue* other = tb.find(e.key);
            if (other == nullptr || !equal(e.value, *other)) {
                return false;
            }
        }
        return true;
    }
    case ObjType::Set: {
        HashTable& ta = a.as<Set>()->table;
        HashTable& tb = b_.as<Set>()->table;
        return ta.size() == tb.size() && table_keys_subset(*this, ta, tb);
    }
    case ObjType::Range: {
        // ranges are equal when they are the same sequence (range(0) == range(2, 2))
        BigRange ra = range_values(a.as<Range>());
        BigRange rb = range_values(b_.as<Range>());
        if (ra.length != rb.length) {
            return false;
        }
        if (ra.length.is_zero()) {
            return true;
        }
        if (ra.start != rb.start) {
            return false;
        }
        return ra.length == BigInt(1) || ra.step == rb.step;
    }
    // slices compare like the tuples (start, stop, step)
    case ObjType::Slice: {
        Slice* sa = a.as<Slice>();
        Slice* sb = b_.as<Slice>();
        return equal(sa->start, sb->start) && equal(sa->stop, sb->stop) && equal(sa->step, sb->step);
    }
    // the builtin methods bound to the same object ([].append == [].append is False)
    case ObjType::Native: {
        Native* na = a.as<Native>();
        Native* nb = b_.as<Native>();
        return na->fn == nb->fn && na->name == nb->name && !na->self.is_undef() && na->self.same(nb->self);
    }
    case ObjType::BoundMethod: {
        BoundMethod* ma = a.as<BoundMethod>();
        BoundMethod* mb = b_.as<BoundMethod>();
        return ma->self.same(mb->self) && ma->func.same(mb->func);
    }
    default: return false;
    }
}

// =============================================================================
// Hash table
// =============================================================================

namespace {
constexpr int dict_perturb_shift = 5;

// the python hash of a key: interned strings and ints without the VM
inline uint64_t table_hash(TValue const& key) {
    if (key.type == VType::Obj && key.o->kind == ObjType::String && key.o->subclass == nullptr) {
        return static_cast<String*>(key.o)->hash;
    }
    if (key.type == VType::Int) {
        return hash_int(key.i);
    }
    return current_vm()->hash(key);
}

// two keys that are not the same value and can not be equal: strings are interned (equal plain
// strings are the same object), ints are compared by value
inline bool never_equal(TValue const& a, TValue const& b) {
    if (a.type == VType::Obj && b.type == VType::Obj) {
        return a.o->kind == ObjType::String && b.o->kind == ObjType::String && a.o->subclass == nullptr &&
               b.o->subclass == nullptr;
    }
    return a.type == VType::Int && b.type == VType::Int;
}
}  // namespace

void class_changed(Class* cls) {
    // a subclass of a class without a tag has none (VM::class_tag tags the whole mro)
    if (cls->version_tag == 0) {
        return;
    }
    cls->version_tag = 0;
    for (Class* sub: cls->subclasses) {
        class_changed(sub);
    }
}

uint64_t VM::class_tag(Class* cls) {
    if (cls->version_tag == 0) {
        for (Class* c: cls->mro) {
            if (c->version_tag == 0) {
                c->version_tag = next_class_tag++;
            }
        }
        if (cls->version_tag == 0) {
            cls->version_tag = next_class_tag++;
        }
    }
    return cls->version_tag;
}

long HashTable::dict_lookup(TValue const& key, uint64_t hash, std::size_t& slot) {
restart:
    if (index.empty()) {
        return -1;
    }
    std::size_t mask    = index.size() - 1;
    std::size_t i       = std::size_t(hash) & mask;
    uint64_t    perturb = hash;
    while (true) {
        uint32_t ix = index[i];
        if (ix == empty_slot) {
            return -1;
        }
        if (ix != dummy_slot) {
            TValue const& start = entries[ix].key;
            if (start.same(key)) {
                slot = i;
                return long(ix);
            }
            if (uint64_t(hashes[ix]) == hash && !never_equal(start, key)) {
                uint32_t before = mutations.value;
                bool     eq     = current_vm()->equal(TValue(start), key);
                // the __eq__ changed the keys: python starts again
                if (mutations != before) {
                    goto restart;
                }
                if (eq) {
                    slot = i;
                    return long(ix);
                }
            }
        }
        perturb >>= dict_perturb_shift;
        i = (i * 5 + 1 + std::size_t(perturb)) & mask;
    }
}

void HashTable::dict_reindex(std::size_t extra) {
    std::size_t size = 8;
    while (size < (live + extra) * 3) {
        size <<= 1;
    }
    index.assign(size, empty_slot);
    std::size_t mask = size - 1;
    for (std::size_t j = 0; j < entries.size(); j++) {
        if (!entries[j].alive) {
            continue;
        }
        uint64_t    perturb = uint64_t(hashes[j]);
        std::size_t i       = std::size_t(perturb) & mask;
        while (index[i] != empty_slot) {
            perturb >>= dict_perturb_shift;
            i = (i * 5 + 1 + std::size_t(perturb)) & mask;
        }
        index[i] = uint32_t(j);
    }
    index_fill = live;
    mutations += 1;
}

void HashTable::dict_insert(TValue const& key, uint64_t hash, TValue const& value) {
    if ((index_fill + 1) * 3 > index.size() * 2) {
        dict_reindex(1);
    }
    std::size_t mask    = index.size() - 1;
    std::size_t i       = std::size_t(hash) & mask;
    uint64_t    perturb = hash;
    // the key is absent: the first dummy of its probe sequence can be reused
    while (index[i] != empty_slot && index[i] != dummy_slot) {
        perturb >>= dict_perturb_shift;
        i = (i * 5 + 1 + std::size_t(perturb)) & mask;
    }
    if (index[i] == empty_slot) {
        index_fill += 1;
    }
    index[i] = uint32_t(entries.size());
    if (entries.capacity() == 0) {
        // most dicts and instances have a few keys: one allocation for them
        entries.reserve(4);
        hashes.reserve(4);
    }
    entries.push_back({key, value, true});
    hashes.push_back(int64_t(hash));
    live += 1;
    mutations += 1;
}

TValue* HashTable::find(TValue const& key) {
    if (python_set) {
        long slot = set_lookup(key, int64_t(current_vm()->hash(key)));
        return slot < 0 ? nullptr : &entries[std::size_t(slot)].value;
    }
    if (live == 0) {
        return nullptr;
    }
    std::size_t slot;
    long        ix = dict_lookup(key, table_hash(key), slot);
    return ix < 0 ? nullptr : &entries[std::size_t(ix)].value;
}

long HashTable::index_of(TValue const& key) {
    if (python_set || live == 0) {
        return -1;
    }
    std::size_t slot;
    return dict_lookup(key, table_hash(key), slot);
}

void HashTable::set(TValue const& key, TValue const& value) {
    if (python_set) {
        set_add(key, int64_t(current_vm()->hash(key)), value);
        return;
    }
    uint64_t    hash = table_hash(key);
    std::size_t slot;
    long        ix = live == 0 ? -1 : dict_lookup(key, hash, slot);
    if (owner.cls != nullptr) {
        class_changed(owner.cls);
    }
    if (ix >= 0) {
        entries[std::size_t(ix)].value = value;
        return;
    }
    dict_insert(key, hash, value);
}

bool HashTable::erase(TValue const& key) {
    if (python_set) {
        return set_discard(key, int64_t(current_vm()->hash(key)));
    }
    if (live == 0) {
        return false;
    }
    std::size_t slot;
    long        ix = dict_lookup(key, table_hash(key), slot);
    if (ix < 0) {
        return false;
    }
    if (owner.cls != nullptr) {
        class_changed(owner.cls);
    }
    index[slot] = dummy_slot;
    Entry& e    = entries[std::size_t(ix)];
    e.alive     = false;
    e.key       = TValue();
    e.value     = TValue();
    live -= 1;
    mutations += 1;

    if (entries.size() > 16 && live < entries.size() / 2) {
        compact();
    }
    return true;
}

void HashTable::clear() {
    if (owner.cls != nullptr) {
        class_changed(owner.cls);
    }
    entries.clear();
    index.clear();
    hashes.clear();
    live       = 0;
    fill       = 0;
    index_fill = 0;
    mutations += 1;
}

void HashTable::compact() {
    std::vector<Entry>   alive;
    std::vector<int64_t> alive_hashes;
    alive.reserve(live);
    alive_hashes.reserve(live);
    for (std::size_t j = 0; j < entries.size(); j++) {
        if (entries[j].alive) {
            alive.push_back(entries[j]);
            alive_hashes.push_back(hashes[j]);
        }
    }
    entries = std::move(alive);
    hashes  = std::move(alive_hashes);
    dict_reindex(0);
}

// =============================================================================
// Python's set table (Objects/setobject.c): the slots of a set are its entries
// =============================================================================

namespace {
constexpr std::size_t set_min_size     = 8;
constexpr std::size_t set_linear_probes = 9;
constexpr int         set_perturb_shift = 5;
}  // namespace

void HashTable::set_alloc(std::size_t size) {
    entries.assign(size, Entry{TValue(), TValue(), false});
    hashes.assign(size, 0);
}

// the slot of the key, -1 when absent (set_lookkey)
long HashTable::set_lookup(TValue const& key, int64_t hash) {
restart:
    if (entries.empty()) {
        return -1;
    }
    std::size_t mask    = entries.size() - 1;
    std::size_t i       = std::size_t(hash) & mask;
    uint64_t    perturb = uint64_t(hash);
    while (true) {
        std::size_t probes = i + set_linear_probes <= mask ? set_linear_probes : 0;
        std::size_t j      = i;
        do {
            Entry& e = entries[j];
            if (!e.alive && hashes[j] == 0) {
                return -1;
            }
            if (e.alive && hashes[j] == hash) {
                TValue start = e.key;
                if (start.same(key)) {
                    return long(j);
                }
                std::size_t size = entries.size();
                bool        eq   = current_vm()->equal(start, key);
                // the __eq__ changed the set: python starts again
                if (entries.size() != size || !entries[j].alive || !entries[j].key.same(start)) {
                    goto restart;
                }
                if (eq) {
                    return long(j);
                }
            }
            j++;
        } while (probes-- > 0);
        perturb >>= set_perturb_shift;
        i = (i * 5 + 1 + perturb) & mask;
    }
}

// a key known to be absent, in a table without dummies (set_insert_clean)
void HashTable::set_insert_clean(TValue const& key, int64_t hash, TValue const& value) {
    std::size_t mask    = entries.size() - 1;
    std::size_t i       = std::size_t(hash) & mask;
    uint64_t    perturb = uint64_t(hash);
    while (true) {
        if (!entries[i].alive) {
            break;
        }
        bool found = false;
        if (i + set_linear_probes <= mask) {
            for (std::size_t j = 0; j < set_linear_probes; j++) {
                if (!entries[i + j + 1].alive) {
                    i     = i + j + 1;
                    found = true;
                    break;
                }
            }
        }
        if (found) {
            break;
        }
        perturb >>= set_perturb_shift;
        i = (i * 5 + 1 + perturb) & mask;
    }
    entries[i] = Entry{key, value, true};
    hashes[i]  = hash;
}

// set_table_resize: the smallest power of 2 above minused, the dummies are dropped
void HashTable::set_resize(std::size_t minused) {
    std::size_t size = set_min_size;
    while (size <= minused) {
        size <<= 1;
    }
    if (size == set_min_size && set_slots() == set_min_size && fill == live) {
        return;  // no dummies to purge
    }
    std::vector<Entry>   old        = std::move(entries);
    std::vector<int64_t> old_hashes = std::move(hashes);
    set_alloc(size);
    for (std::size_t j = 0; j < old.size(); j++) {
        if (old[j].alive) {
            set_insert_clean(old[j].key, old_hashes[j], old[j].value);
        }
    }
    fill = live;
}

// set_add_entry: true when the key is new (an existing key keeps its key, its value is set)
bool HashTable::set_add(TValue const& key, int64_t hash, TValue const& value) {
restart:
    if (entries.empty()) {
        set_alloc(set_min_size);
    }
    std::size_t mask     = entries.size() - 1;
    std::size_t i        = std::size_t(hash) & mask;
    uint64_t    perturb  = uint64_t(hash);
    long        freeslot = -1;
    std::size_t j        = 0;
    while (true) {
        std::size_t probes = i + set_linear_probes <= mask ? set_linear_probes : 0;
        j                  = i;
        do {
            Entry& e = entries[j];
            if (!e.alive && hashes[j] == 0) {
                goto unused_or_dummy;
            }
            if (e.alive && hashes[j] == hash) {
                TValue start = e.key;
                bool   eq    = start.same(key);
                if (!eq) {
                    std::size_t size = entries.size();
                    eq               = current_vm()->equal(start, key);
                    if (entries.size() != size || !entries[j].alive || !entries[j].key.same(start)) {
                        goto restart;
                    }
                }
                if (eq) {
                    entries[j].value = value;
                    return false;
                }
            } else if (!e.alive && hashes[j] == -1) {
                freeslot = long(j);
            }
            j++;
        } while (probes-- > 0);
        perturb >>= set_perturb_shift;
        i = (i * 5 + 1 + perturb) & mask;
    }
unused_or_dummy:
    live += 1;
    if (freeslot >= 0) {
        entries[std::size_t(freeslot)] = Entry{key, value, true};
        hashes[std::size_t(freeslot)]  = hash;
        return true;
    }
    fill += 1;
    entries[j] = Entry{key, value, true};
    hashes[j]  = hash;
    if (fill * 5 >= mask * 3) {
        set_resize(live > 50000 ? live * 2 : live * 4);
    }
    return true;
}

// set_discard_entry: the slot becomes a dummy
bool HashTable::set_discard(TValue const& key, int64_t hash) {
    long j = set_lookup(key, hash);
    if (j < 0) {
        return false;
    }
    entries[std::size_t(j)] = Entry{TValue(), TValue(), false};
    hashes[std::size_t(j)]  = -1;
    live -= 1;
    return true;
}

// set_pop: from the finger, the slot after the last one popped
bool HashTable::set_pop(TValue& out) {
    if (live == 0) {
        return false;
    }
    std::size_t mask = entries.size() - 1;
    std::size_t j    = finger & mask;
    while (!entries[j].alive) {
        j = j + 1 > mask ? 0 : j + 1;
    }
    out        = entries[j].key;
    entries[j] = Entry{TValue(), TValue(), false};
    hashes[j]  = -1;
    live -= 1;
    finger = j + 1;
    return true;
}

// one resize before adding about `count` keys (set_merge, set_update_internal of a dict)
void HashTable::set_reserve(std::size_t count) {
    if ((fill + count) * 5 >= (set_slots() - 1) * 3) {
        set_resize((live + count) * 2);
    }
}

// set_merge: the keys of another set (its slot order), copied as they are into an empty
// table of the same size
void HashTable::set_merge(HashTable const& other) {
    if (&other == this || other.live == 0) {
        return;
    }
    set_reserve(other.live);
    if (fill == 0 && set_slots() == other.set_slots() && other.fill == other.live) {
        entries = other.entries;
        hashes  = other.hashes;
        fill    = other.fill;
        live    = other.live;
        return;
    }
    if (fill == 0) {
        if (entries.empty()) {
            set_alloc(set_min_size);
        }
        for (std::size_t j = 0; j < other.entries.size(); j++) {
            if (other.entries[j].alive) {
                set_insert_clean(other.entries[j].key, other.hashes[j], other.entries[j].value);
            }
        }
        fill = live = other.live;
        return;
    }
    // the other set may change (a user __eq__): its keys are copied (and pinned)
    std::vector<TValue>  keys;
    std::vector<int64_t> key_hashes;
    for (std::size_t j = 0; j < other.entries.size(); j++) {
        if (other.entries[j].alive) {
            keys.push_back(other.entries[j].key);
            key_hashes.push_back(other.hashes[j]);
        }
    }
    PinVector pin(*current_vm(), keys);
    for (std::size_t j = 0; j < keys.size(); j++) {
        set_add(keys[j], key_hashes[j], TValue::none());
    }
}

TValue const* CallArgs::keyword(const char* name) const {
    if (kwnames == nullptr) {
        return nullptr;
    }
    for (int i = 0; i < nkw; i++) {
        if (kwnames[i].as<String>()->data == name) {
            return &kw[i];
        }
    }
    return nullptr;
}

// =============================================================================
// Comparisons
// =============================================================================

static const char* compare_symbol(OpCode op) {
    switch (op) {
    case OpCode::LT: return "<";
    case OpCode::LE: return "<=";
    case OpCode::GT: return ">";
    case OpCode::GE: return ">=";
    case OpCode::EQ: return "==";
    case OpCode::NE: return "!=";
    default: return "?";
    }
}

static OpCode swapped(OpCode op) {
    switch (op) {
    case OpCode::LT: return OpCode::GT;
    case OpCode::LE: return OpCode::GE;
    case OpCode::GT: return OpCode::LT;
    case OpCode::GE: return OpCode::LE;
    default: return op;
    }
}

static String* compare_dunder(VM& vm, OpCode op) {
    switch (op) {
    case OpCode::LT: return vm.names.__lt__;
    case OpCode::LE: return vm.names.__le__;
    case OpCode::GT: return vm.names.__gt__;
    case OpCode::GE: return vm.names.__ge__;
    case OpCode::EQ: return vm.names.__eq__;
    case OpCode::NE: return vm.names.__ne__;
    default: return nullptr;
    }
}

template <typename T>
static bool ordered(OpCode op, T const& a, T const& b) {
    switch (op) {
    case OpCode::LT: return a < b;
    case OpCode::LE: return a <= b;
    case OpCode::GT: return a > b;
    case OpCode::GE: return a >= b;
    default: return false;
    }
}

static bool sequence_compare(VM& vm, OpCode op, std::vector<TValue> const& a, std::vector<TValue> const& b) {
    NativeRecursion depth(vm, " in comparison");
    std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; i++) {
        if (!vm.equal(a[i], b[i])) {
            return vm.truthy(vm.compare(op, a[i], b[i]));
        }
    }
    return ordered(op, a.size(), b.size());
}

TValue VM::compare(OpCode op, TValue a, TValue b_) {
    // comparisons redefined by a user subclass of a builtin type
    if (((a.is_obj() && a.o->subclass != nullptr) || (b_.is_obj() && b_.o->subclass != nullptr)) &&
        (op == OpCode::EQ || op == OpCode::NE || op == OpCode::LT || op == OpCode::LE || op == OpCode::GT ||
         op == OpCode::GE)) {
        TValue r;
        if (user_compare(op, a, b_, r)) {
            return r;
        }
        // str.__ne__ (...) does not use the user __eq__
        if (op == OpCode::EQ || op == OpCode::NE) {
            return TValue::boolean(builtin_equal(a, b_) == (op == OpCode::EQ));
        }
    }
    return builtin_compare(op, a, b_);
}

// compare() without the comparisons of the user subclasses of a and b (list.__lt__(a, b))
TValue VM::builtin_compare(OpCode op, TValue a, TValue b_) {
    a  = plain(a);
    b_ = plain(b_);
    switch (op) {
    case OpCode::EQ:
        if (!a.is<Instance>() && !b_.is<Instance>()) {
            return TValue::boolean(equal(a, b_));
        }
        break;
    case OpCode::NE:
        if (!a.is<Instance>() && !b_.is<Instance>()) {
            return TValue::boolean(!equal(a, b_));
        }
        break;
    case OpCode::IS: return TValue::boolean(a.same(b_));
    case OpCode::ISNOT: return TValue::boolean(!a.same(b_));
    case OpCode::IN: return TValue::boolean(contains(b_, a));
    case OpCode::NOTIN: return TValue::boolean(!contains(b_, a));
    default: break;
    }

    if (a.is_number() && b_.is_number()) {
        if (a.is_integral() && b_.is_integral()) {
            return TValue::boolean(ordered(op, a.as_int(), b_.as_int()));
        }
        if (a.is_float() && b_.is_float()) {
            return TValue::boolean(ordered(op, a.f, b_.f));
        }
        // int and float: exact comparison (python does not round the int)
        int64_t i = a.is_float() ? b_.as_int() : a.as_int();
        double  f = a.is_float() ? a.f : b_.f;
        if (std::isnan(f)) {
            return TValue::boolean(false);
        }
        if (i > -(int64_t(1) << 53) && i < (int64_t(1) << 53)) {
            return TValue::boolean(ordered(op, a.as_float(), b_.as_float()));
        }
        int c = compare_big_float(BigInt(i), f);
        return TValue::boolean(ordered(op, a.is_float() ? -c : c, 0));
    }
    if ((a.is<Long>() || b_.is<Long>()) && (is_int_like(a) || a.is_float()) && (is_int_like(b_) || b_.is_float())) {
        int c = 0;
        if (a.is_float() || b_.is_float()) {
            double f = a.is_float() ? a.f : b_.f;
            if (std::isnan(f)) {
                return TValue::boolean(false);
            }
            c = compare_big_float(to_big(a.is_float() ? b_ : a), f);
            if (a.is_float()) {
                c = -c;
            }
        } else {
            c = to_big(a).compare(to_big(b_));
        }
        return TValue::boolean(ordered(op, c, 0));
    }

    // user defined comparisons
    if (a.is<Instance>() || b_.is<Instance>()) {
        TValue method;
        if (special(a, compare_dunder(*this, op), method)) {
            TValue r = call_dunder(method, {b_});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
        if (special(b_, compare_dunder(*this, swapped(op)), method)) {
            TValue r = call_dunder(method, {a});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
        if (op == OpCode::EQ) {
            return TValue::boolean(equal(a, b_));
        }
        if (op == OpCode::NE) {
            return TValue::boolean(!equal(a, b_));
        }
    }

    if (a.is<String>() && b_.is<String>()) {
        return TValue::boolean(ordered(op, a.as<String>()->data, b_.as<String>()->data));
    }
    if (a.is<Bytes>() && b_.is<Bytes>()) {
        return TValue::boolean(ordered(op, a.as<Bytes>()->data, b_.as<Bytes>()->data));
    }
    if (a.is<ByteArray>() || b_.is<ByteArray>()) {
        int r = bytes_compare(*this, op, a, b_);
        if (r >= 0) {
            return TValue::boolean(r == 1);
        }
    }
    if (a.is<List>() && b_.is<List>()) {
        return TValue::boolean(sequence_compare(*this, op, a.as<List>()->items, b_.as<List>()->items));
    }
    if (a.is<Tuple>() && b_.is<Tuple>()) {
        return TValue::boolean(sequence_compare(*this, op, a.as<Tuple>()->items, b_.as<Tuple>()->items));
    }
    // the keys and items views order like sets (with sets and other views)
    auto set_like = [](TValue const& v) {
        return v.is<Set>() || (v.is<DictView>() && v.as<DictView>()->mode != 1);
    };
    if ((a.is<DictView>() || b_.is<DictView>()) && set_like(a) && set_like(b_)) {
        Pin pin(*this, {TValue::object(a.is<Set>() ? a.as<Set>() : to_set(a))});
        pin.add(TValue::object(b_.is<Set>() ? b_.as<Set>() : to_set(b_)));
        return builtin_compare(op, pin[0], pin[1]);
    }
    if (a.is<Set>() && b_.is<Set>()) {
        HashTable& ta = a.as<Set>()->table;
        HashTable& tb = b_.as<Set>()->table;
        switch (op) {
        case OpCode::LE: return TValue::boolean(table_keys_subset(*this, ta, tb));
        case OpCode::LT: return TValue::boolean(ta.size() < tb.size() && table_keys_subset(*this, ta, tb));
        case OpCode::GE: return TValue::boolean(table_keys_subset(*this, tb, ta));
        case OpCode::GT: return TValue::boolean(ta.size() > tb.size() && table_keys_subset(*this, tb, ta));
        default: break;
        }
    }

    raise(b.TypeError,
          std::string("'") + compare_symbol(op) + "' not supported between instances of '" + type_name(a) +
              "' and '" + type_name(b_) + "'");
}

bool VM::less(TValue a, TValue b_) { return truthy(compare(OpCode::LT, a, b_)); }

bool VM::contains(TValue container, TValue item) {
    TValue user;
    if (user_special(container, names.__contains__, user)) {
        return truthy(call(user, {item}));
    }
    if (container.is_obj()) {
        switch (container.o->kind) {
        case ObjType::String: {
            if (!item.is<String>()) {
                raise(b.TypeError, "'in <string>' requires string as left operand, not " + type_name(item));
            }
            return container.as<String>()->data.find(item.as<String>()->data) != std::string::npos;
        }
        case ObjType::ByteArray: return bytes_contains(*this, container, item);
        case ObjType::Bytes: {
            std::string const& data = container.as<Bytes>()->data;
            if (item.is<Bytes>() || item.is<ByteArray>() || item.is<MemoryView>()) {
                return bytes_contains(*this, container, item);
            }
            if (item.is<Bytes>()) {
                return data.find(item.as<Bytes>()->data) != std::string::npos;
            }
            if (!is_int_like(item)) {
                raise(b.TypeError, "a bytes-like object is required, not '" + type_name(item) + "'");
            }
            if (!item.is_integral() || item.as_int() < 0 || item.as_int() > 255) {
                raise(b.ValueError, "byte must be in range(0, 256)");
            }
            return data.find(char(item.as_int())) != std::string::npos;
        }
        case ObjType::List:
            for (TValue const& v: container.as<List>()->items) {
                if (v.same(item) || equal(v, item)) {
                    return true;
                }
            }
            return false;
        case ObjType::Tuple:
            for (TValue const& v: container.as<Tuple>()->items) {
                if (v.same(item) || equal(v, item)) {
                    return true;
                }
            }
            return false;
        case ObjType::Dict: return container.as<Dict>()->table.find(item) != nullptr;
        case ObjType::MappingProxy: return container.as<MappingProxy>()->table().find(item) != nullptr;
        case ObjType::Set: return container.as<Set>()->table.find(item) != nullptr;
        case ObjType::DictView: {
            DictView* view = container.as<DictView>();
            if (view->mode == 0) {
                return view->dict->table.find(item) != nullptr;
            }
            if (view->mode == 2) {
                // (key, value) in items
                if (!item.is<Tuple>() || item.as<Tuple>()->items.size() != 2) {
                    return false;
                }
                TValue* value = view->dict->table.find(item.as<Tuple>()->items[0]);
                return value != nullptr && equal(*value, item.as<Tuple>()->items[1]);
            }
            for (auto& e: view->dict->table.entries) {
                if (e.alive && (e.value.same(item) || equal(e.value, item))) {
                    return true;
                }
            }
            return false;
        }
        case ObjType::Range: {
            Range* r = container.as<Range>();
            BigInt index;
            int    found = range_find(r, item, index);
            if (found >= 0) {
                return found == 1;
            }
            TValue p = plain(item);
            if (!p.is_float()) {
                return false;
            }
            // an integral float is equal to the int
            if (!std::isfinite(p.f) || std::floor(p.f) != p.f) {
                return false;
            }
            return range_find(r, make_int(BigInt::from_double_exact(p.f)), index) == 1;
        }
        case ObjType::Instance: {
            TValue method;
            if (special(container, names.__contains__, method)) {
                return truthy(call(method, {item}));
            }
            break;
        }
        default: break;
        }
    }

    // fallback: iterate (next() may collect, iter() may make the iterator)
    Pin    pin(*this, {iter(container)});
    TValue it = pin[0];
    TValue v;
    while (next(it, v)) {
        if (v.same(item) || equal(v, item)) {
            return true;
        }
    }
    return false;
}

// =============================================================================
// Arithmetic
// =============================================================================

struct BinOpInfo {
    OpCode      op;
    const char* symbol;
    const char* dunder;
    const char* rdunder;
    const char* idunder;
};

static const BinOpInfo binop_table[] = {
    {OpCode::ADD, "+", "__add__", "__radd__", "__iadd__"},
    {OpCode::SUB, "-", "__sub__", "__rsub__", "__isub__"},
    {OpCode::MUL, "*", "__mul__", "__rmul__", "__imul__"},
    {OpCode::DIV, "/", "__truediv__", "__rtruediv__", "__itruediv__"},
    {OpCode::IDIV, "//", "__floordiv__", "__rfloordiv__", "__ifloordiv__"},
    {OpCode::MOD, "%", "__mod__", "__rmod__", "__imod__"},
    {OpCode::POW, "**", "__pow__", "__rpow__", "__ipow__"},
    {OpCode::MATMUL, "@", "__matmul__", "__rmatmul__", "__imatmul__"},
    {OpCode::SHL, "<<", "__lshift__", "__rlshift__", "__ilshift__"},
    {OpCode::SHR, ">>", "__rshift__", "__rrshift__", "__irshift__"},
    {OpCode::BAND, "&", "__and__", "__rand__", "__iand__"},
    {OpCode::BOR, "|", "__or__", "__ror__", "__ior__"},
    {OpCode::BXOR, "^", "__xor__", "__rxor__", "__ixor__"},
};

static BinOpInfo const& binop_info(OpCode op) {
    for (BinOpInfo const& info: binop_table) {
        if (info.op == op) {
            return info;
        }
    }
    return binop_table[0];
}

static int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) {
        q -= 1;
    }
    return q;
}

static int64_t floor_mod(int64_t a, int64_t b) {
    int64_t m = a % b;
    if (m != 0 && ((m < 0) != (b < 0))) {
        m += b;
    }
    return m;
}

static double float_mod(double a, double b) {
    double m = std::fmod(a, b);
    if (m != 0 && ((m < 0) != (b < 0))) {
        m += b;
    }
    return m;
}

static TValue int_arith(VM& vm, OpCode op, int64_t x, int64_t y, bool both_bool) {
    // int64 overflow promotes to an arbitrary precision int
    auto big = [&]() { return long_arith(vm, op, BigInt(x), BigInt(y)); };
    int64_t r = 0;

    switch (op) {
    case OpCode::ADD: return LY_ADD_OVERFLOW(x, y, &r) ? big() : TValue::integer(r);
    case OpCode::SUB: return LY_SUB_OVERFLOW(x, y, &r) ? big() : TValue::integer(r);
    case OpCode::MUL: return LY_MUL_OVERFLOW(x, y, &r) ? big() : TValue::integer(r);
    case OpCode::DIV: {
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "division by zero");
        }
        // exact in a double: a single rounding; larger values go through the
        // correctly rounded division of long_arith
        const int64_t exact = int64_t(1) << 53;
        if (x > -exact && x < exact && y > -exact && y < exact) {
            return TValue::number(double(x) / double(y));
        }
        return big();
    }
    case OpCode::IDIV:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "integer division or modulo by zero");
        }
        if (y == -1) {
            return LY_SUB_OVERFLOW(int64_t(0), x, &r) ? big() : TValue::integer(r);
        }
        return TValue::integer(floor_div(x, y));
    case OpCode::MOD:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "integer modulo by zero");
        }
        if (y == -1) {
            return TValue::integer(0);
        }
        return TValue::integer(floor_mod(x, y));
    case OpCode::POW: {
        if (y < 0) {
            if (x == 0) {
                vm.raise(vm.b.ZeroDivisionError, "0.0 cannot be raised to a negative power");
            }
            return float_pow(vm, double(x), double(y));
        }
        int64_t result = 1;
        int64_t base   = x;
        int64_t e      = y;
        while (e > 0) {
            if ((e & 1) && LY_MUL_OVERFLOW(result, base, &result)) {
                return big();
            }
            e >>= 1;
            if (e > 0 && LY_MUL_OVERFLOW(base, base, &base)) {
                return big();
            }
        }
        return TValue::integer(result);
    }
    case OpCode::SHL:
        if (y < 0) {
            vm.raise(vm.b.ValueError, "negative shift count");
        }
        if (x == 0) {
            return TValue::integer(0);
        }
        if (y < 63 && !LY_MUL_OVERFLOW(x, int64_t(1) << y, &r)) {
            return TValue::integer(r);
        }
        return big();
    case OpCode::SHR:
        if (y < 0) {
            vm.raise(vm.b.ValueError, "negative shift count");
        }
        return TValue::integer(y >= 64 ? (x < 0 ? -1 : 0) : (x >> y));
    case OpCode::BAND: return both_bool ? TValue::boolean(x & y) : TValue::integer(x & y);
    case OpCode::BOR: return both_bool ? TValue::boolean(x | y) : TValue::integer(x | y);
    case OpCode::BXOR: return both_bool ? TValue::boolean(x ^ y) : TValue::integer(x ^ y);
    default: break;
    }
    return TValue::undef();
}

static TValue float_arith(VM& vm, OpCode op, double x, double y) {
    switch (op) {
    case OpCode::ADD: return TValue::number(x + y);
    case OpCode::SUB: return TValue::number(x - y);
    case OpCode::MUL: return TValue::number(x * y);
    case OpCode::DIV:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "float division by zero");
        }
        return TValue::number(x / y);
    case OpCode::IDIV:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "float floor division by zero");
        }
        return TValue::number(std::floor(x / y));
    case OpCode::MOD:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "float modulo");
        }
        return TValue::number(float_mod(x, y));
    case OpCode::POW: return float_pow(vm, x, y);
    default: break;
    }
    return TValue::undef();
}

// The largest block a repetition allocates (1 TiB on 64 bit): larger ones are a MemoryError without
// asking the allocator (AddressSanitizer's operator new aborts on a size above 1 TiB instead
// of throwing std::bad_alloc)
static constexpr std::size_t max_repeat_bytes =
    sizeof(std::size_t) >= 8 ? std::size_t(std::uint64_t(1) << 40) : std::size_t(-1);  // wasm32

// Size of `unit` elements repeated `n` times, MemoryError when it cannot be allocated
static std::size_t repeat_size(VM& vm, std::size_t unit, int64_t n, std::size_t max) {
    if (n <= 0 || unit == 0) {
        return 0;
    }
    std::size_t total = 0;
    if (LY_MUL_OVERFLOW(unit, std::size_t(n), &total) || total > max) {
        vm.raise(vm.b.MemoryError, "");
    }
    vm.check_size(total);
    return total;
}

static std::string repeat(VM& vm, std::string const& s, int64_t n) {
    std::string out;
    std::size_t total = repeat_size(vm, s.size(), n, std::min(out.max_size(), max_repeat_bytes));
    if (total == 0) {
        return out;
    }
    out.reserve(total);  // fails right away instead of growing until it does
    // one step of the budget per copy of the unit: `"x" * 10 ** 9` does not return to a safe
    // point (VM::step), and the size of the result is already charged by repeat_size
    vm.work(std::max<int64_t>(1, n / 4096));
    for (int64_t i = 0; i < n; i++) {
        out += s;
    }
    return out;
}

static std::vector<TValue> repeat(VM& vm, std::vector<TValue> const& items, int64_t n) {
    std::vector<TValue> out;
    if (n <= 0) {
        return out;
    }
    out.reserve(repeat_size(vm, items.size(), n, std::min(out.max_size(), max_repeat_bytes / sizeof(TValue))));
    for (int64_t i = 0; i < n; i++) {
        out.insert(out.end(), items.begin(), items.end());
        vm.step();  // [0] * 10 ** 10 does not return to a safe point (VM::step)
    }
    return out;
}


static bool is_repeatable(TValue const& v) {
    return v.is<String>() || v.is<List>() || v.is<Tuple>() || v.is<Bytes>() || v.is<ByteArray>();
}

// the count of sequence * count (python's PyNumber_AsSsize_t on the __index__ result)
static int64_t repeat_count(VM& vm, TValue count) {
    TValue n = vm.plain(count);  // class I(int)
    if (!n.is_integral() && !n.is<Long>()) {
        TValue method;
        if (!vm.special(n, vm.names.__index__, method)) {
            vm.raise(vm.b.TypeError, "can't multiply sequence by non-int of type '" + vm.type_name(count) + "'");
        }
        TValue r = vm.call(method, {});
        n        = vm.plain(r);
        if (!n.is_integral() && !n.is<Long>()) {
            vm.raise(vm.b.TypeError, "__index__ returned non-int (type " + vm.type_name(r) + ")");
        }
    }
    if (n.is<Long>()) {
        vm.raise(vm.b.OverflowError, "cannot fit '" + vm.type_name(count) + "' into an index-sized integer");
    }
    return n.as_int();
}

TValue VM::binop(OpCode op, TValue a, TValue b_, bool inplace) {
    // operators redefined by a user subclass of a builtin type
    if ((a.is_obj() && a.o->subclass != nullptr) || (b_.is_obj() && b_.o->subclass != nullptr)) {
        BinOpInfo const& info = binop_info(op);
        TValue           method;
        // b first when its class is a subclass of the class of a: 1 + I(2) is I.__radd__
        bool reflected_first = b_.is_obj() && b_.o->subclass != nullptr && class_of(a) != class_of(b_) &&
                               issubclass(class_of(b_), class_of(a));
        if (reflected_first && user_special(b_, intern(info.rdunder), method)) {
            TValue r = call(method, {a});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
        bool user = user_special(a, intern(info.dunder), method);
        if (user) {
            TValue r = call(method, {b_});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
        if (!reflected_first && user_special(b_, intern(info.rdunder), method)) {
            // the builtin operation of a comes first: 1.0 + I(2) is float.__add__
            if (!user) {
                try {
                    return builtin_binop(op, a, b_, inplace);
                } catch (ScriptError& err) {
                    if (!isinstance(err.exception, b.TypeError)) {
                        throw;
                    }
                }
            }
            TValue r = call(method, {a});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
    }
    return builtin_binop(op, a, b_, inplace);
}

// binop() without the operators of the user subclasses of a and b (int.__add__(a, b))
TValue VM::builtin_binop(OpCode op, TValue a, TValue b_, bool inplace) {
    // the types with python sequence slots, these never repeat the right operand
    // in a *= b (x = {}; x *= 'a' is unsupported, x = 1j; x *= 'a' a repeat error)
    bool sequence_slots = a.is_obj() && (a.o->subclass != nullptr || a.is<Instance>() || a.is<Dict>() ||
                                         a.is<Set>() || a.is<Range>() || a.is<DictView>() || a.is<MappingProxy>());
    TValue left = a, right = b_;  // the error messages name the user subclasses
    if (a.is_obj() && a.o->subclass != nullptr) {
        a = plain(a);
    }
    // "%s" % S("x") formats the subclass instance (its __str__)
    if (b_.is_obj() && b_.o->subclass != nullptr && !(op == OpCode::MOD && (a.is<String>() || a.is<Bytes>()))) {
        b_ = plain(b_);
    }

    // numbers
    if (a.is_number() && b_.is_number()) {
        if (a.is_integral() && b_.is_integral()) {
            TValue r = int_arith(*this, op, a.as_int(), b_.as_int(), a.is_bool() && b_.is_bool());
            if (!r.is_undef()) {
                return r;
            }
        } else {
            TValue r = float_arith(*this, op, a.as_float(), b_.as_float());
            if (!r.is_undef()) {
                return r;
            }
        }
    } else if (is_numeric(a) && is_numeric(b_)) {
        TValue r = TValue::undef();
        if (a.is<Complex>() || b_.is<Complex>()) {
            Cx x, y;
            to_complex(*this, a, x);
            to_complex(*this, b_, y);
            r = complex_arith(*this, op, x, y);
        } else if (a.is_float() || b_.is_float()) {
            r = float_arith(*this, op, real_value(*this, a), real_value(*this, b_));
        } else {
            r = long_arith(*this, op, to_big(a), to_big(b_));
        }
        if (!r.is_undef()) {
            return r;
        }
    }

    // keys / items views: set operators with any iterable, the result is a set
    if (op == OpCode::BAND || op == OpCode::BOR || op == OpCode::SUB || op == OpCode::BXOR) {
        auto set_view = [](TValue const& v) { return v.is<DictView>() && v.as<DictView>()->mode != 1; };
        // to_set may collect (b_ a generator): the first set is pinned
        if (set_view(a) || (set_view(b_) && a.is<Set>())) {
            Pin pin(*this, {TValue::object(to_set(a))});
            TValue sb = b_.is<Set>() ? b_ : TValue::object(to_set(b_));
            return binop(op, pin[0], sb);
        }
        if (set_view(b_)) {
            Pin pin(*this, {a.is<Set>() ? a : TValue::object(to_set(a))});
            TValue sb = TValue::object(to_set(b_));
            return binop(op, pin[0], sb);
        }
    }

    // user defined operators
    if (a.is<Instance>() || b_.is<Instance>()) {
        BinOpInfo const& info = binop_info(op);
        TValue           method;
        if (special(a, intern(info.dunder), method)) {
            TValue r = call(method, {b_});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
        if (special(b_, intern(info.rdunder), method)) {
            TValue r = call(method, {a});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
    }

    // int | None (type.__or__ and type.__ror__, the other operands of a union define their own)
    if (op == OpCode::BOR && (a.is<Class>() || b_.is<Class>())) {
        TValue r = type_or(a, b_);
        if (!r.is_undef()) {
            return r;
        }
    }

    if (a.is_obj()) {
        switch (a.o->kind) {
        case ObjType::String: {
            std::string const& s = a.as<String>()->data;
            if (op == OpCode::ADD && b_.is<String>()) {
                return str(s + b_.as<String>()->data);
            }
            if (op == OpCode::MUL && b_.is_integral()) {
                std::string out = repeat(*this, s, b_.as_int());
                return str(out);
            }
            if (op == OpCode::MOD) {
                return str(percent_format(*this, s, b_));
            }
            if (op == OpCode::ADD && !b_.is<Instance>()) {
                raise(b.TypeError, "can only concatenate str (not \"" + type_name(b_) + "\") to str");
            }
            break;
        }
        case ObjType::Bytes:
        case ObjType::ByteArray: {
            TValue r = bytes_binop(*this, op, a, b_);
            if (!r.is_undef()) {
                return r;
            }
            break;
        }
        case ObjType::List: {
            auto& items = a.as<List>()->items;
            if (op == OpCode::ADD && b_.is<List>()) {
                std::vector<TValue> out = items;
                auto&               rhs = b_.as<List>()->items;
                out.insert(out.end(), rhs.begin(), rhs.end());
                return TValue::object(new_list(std::move(out)));
            }
            if (op == OpCode::MUL && b_.is_integral()) {
                return TValue::object(new_list(repeat(*this, items, b_.as_int())));
            }
            if (op == OpCode::ADD && !b_.is<Instance>()) {
                raise(b.TypeError, "can only concatenate list (not \"" + type_name(b_) + "\") to list");
            }
            break;
        }
        case ObjType::Tuple: {
            auto& items = a.as<Tuple>()->items;
            if (op == OpCode::ADD && b_.is<Tuple>()) {
                std::vector<TValue> out = items;
                auto&               rhs = b_.as<Tuple>()->items;
                out.insert(out.end(), rhs.begin(), rhs.end());
                return TValue::object(new_tuple(std::move(out)));
            }
            if (op == OpCode::MUL && b_.is_integral()) {
                return TValue::object(new_tuple(repeat(*this, items, b_.as_int())));
            }
            if (op == OpCode::ADD && !b_.is<Instance>()) {
                raise(b.TypeError, "can only concatenate tuple (not \"" + type_name(b_) + "\") to tuple");
            }
            break;
        }
        case ObjType::Set: {
            if (!b_.is<Set>()) {
                break;
            }
            // python's algorithms, the result is of the type of the left operand
            Set* sa = a.as<Set>();
            switch (op) {
            case OpCode::BOR: {
                Set* out = copy_set(sa);
                Pin  pin(*this, {TValue::object(out)});
                if (b_.as<Set>() != sa) {
                    update_set(out, b_);
                }
                return TValue::object(out);
            }
            case OpCode::BAND: return TValue::object(intersect_sets(sa, b_));
            case OpCode::SUB: return TValue::object(subtract_sets(sa, b_));
            case OpCode::BXOR: return TValue::object(xor_sets(sa, b_));
            default: break;
            }
            break;
        }
        case ObjType::Dict: {
            if (op == OpCode::BOR && b_.is<Dict>()) {
                Dict* out = new_dict();
                for (auto& e: a.as<Dict>()->table.entries) {
                    if (e.alive) {
                        out->table.set(e.key, e.value);
                    }
                }
                for (auto& e: b_.as<Dict>()->table.entries) {
                    if (e.alive) {
                        out->table.set(e.key, e.value);
                    }
                }
                return TValue::object(out);
            }
            break;
        }
        default: break;
        }
    }

    // mappingproxy | mapping, mapping | mappingproxy: a new dict (the proxied mapping updated)
    if (op == OpCode::BOR && (a.is<MappingProxy>() || b_.is<MappingProxy>()) && (a.is<Dict>() || a.is<MappingProxy>()) &&
        (b_.is<Dict>() || b_.is<MappingProxy>())) {
        Dict* out = new_dict();
        for (TValue side: {a, b_}) {
            HashTable const& table = side.is<Dict>() ? side.as<Dict>()->table : side.as<MappingProxy>()->table();
            for (auto& e: table.entries) {
                if (e.alive) {
                    out->table.set(e.key, e.value);
                }
            }
        }
        return TValue::object(out);
    }
    if (op == OpCode::BOR && a.is<MappingProxy>() && !inplace) {
        // mappingproxy.__or__ is mapping.copy() | other
        raise(b.TypeError, "unsupported operand type(s) for |: 'dict' and '" + type_name(right) + "'");
    }

    // sequence * count, count * sequence (the left sequence first, like python's
    // sq_repeat): the count is an int or has __index__
    if (op == OpCode::MUL && (is_repeatable(a) || (is_repeatable(b_) && !(inplace && sequence_slots)))) {
        // __index__ may collect: the count first, then the (plain) copy of the sequence
        bool    seq_left = is_repeatable(a);
        int64_t n        = repeat_count(*this, seq_left ? right : left);
        return builtin_binop(op, seq_left ? left : right, TValue::integer(n));
    }

    raise(b.TypeError,
          std::string("unsupported operand type(s) for ") + binop_info(op).symbol +
              (inplace ? "=" : op == OpCode::POW ? " or pow()" : "") + ": '" + type_name(left) + "' and '" +
              type_name(right) + "'");
}

TValue VM::inplace(OpCode op, TValue a, TValue b_) {
    if (a.is<Instance>()) {
        TValue method;
        if (special(a, intern(binop_info(op).idunder), method)) {
            TValue r = call(method, {b_});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
        return binop(op, a, b_, true);
    }
    if (a.is_obj() && a.o->subclass != nullptr) {
        TValue method;
        if (user_special(a, intern(binop_info(op).idunder), method)) {
            TValue r = call(method, {b_});
            if (!is_not_implemented(r)) {
                return r;
            }
        }
    }

    // mutable containers are updated in place
    if (a.is<List>()) {
        if (op == OpCode::ADD) {
            std::vector<TValue> items = to_vector(b_);
            auto&               dest  = a.as<List>()->items;
            dest.insert(dest.end(), items.begin(), items.end());
            return a;
        }
        // b.__rmul__ comes before the repeat: x *= R() is R.__rmul__(x)
        TValue rmul;
        bool   reflected = (b_.is<Instance>() && special(b_, intern(binop_info(op).rdunder), rmul)) ||
                         (b_.is_obj() && b_.o->subclass != nullptr &&
                          user_special(b_, intern(binop_info(op).rdunder), rmul));
        if (op == OpCode::MUL && !reflected) {
            int64_t n           = repeat_count(*this, b_);
            a.as<List>()->items = repeat(*this, a.as<List>()->items, n);
            return a;
        }
    }
    if (a.is<ByteArray>()) {
        TValue r = bytearray_inplace(*this, op, a, b_);
        if (!r.is_undef()) {
            return r;
        }
    }
    if (a.is<Set>() && b_.is<Set>() && !a.as<Set>()->frozen &&
        (op == OpCode::BOR || op == OpCode::BAND || op == OpCode::SUB || op == OpCode::BXOR)) {
        Set* sa = a.as<Set>();
        switch (op) {
        case OpCode::BOR: update_set(sa, b_); break;
        case OpCode::SUB: subtract_from_set(sa, b_); break;
        case OpCode::BXOR: xor_into_set(sa, b_); break;
        default: {
            // python swaps the bodies of the set and of the intersection
            Set* result = intersect_sets(sa, b_);
            sa->table   = std::move(result->table);
            result->table.clear();
            break;
        }
        }
        return a;
    }
    if (a.is<MappingProxy>() && op == OpCode::BOR) {
        raise(b.TypeError, "'|=' is not supported by mappingproxy; use '|' instead");
    }
    if (a.is<Dict>() && op == OpCode::BOR) {
        HashTable& dest = a.as<Dict>()->table;
        if (b_.is<Dict>()) {
            for (auto& e: b_.as<Dict>()->table.entries) {
                if (e.alive) {
                    dest.set(e.key, e.value);
                }
            }
            return a;
        }
        // dict |= any argument of dict.update (an iterable of pairs)
        call(getattr(a, intern("update")), {b_});
        return a;
    }
    return binop(op, a, b_, true);
}

TValue VM::unary(OpCode op, TValue a) {
    if (a.is_obj() && a.o->subclass != nullptr && op != OpCode::NOT) {
        String* dunder = op == OpCode::UNM ? names.__neg__ : op == OpCode::UPLUS ? names.__pos__ : names.__invert__;
        TValue  method;
        if (user_special(a, dunder, method)) {
            return call(method, {});
        }
        a = plain(a);
    }
    switch (op) {
    case OpCode::NOT: return TValue::boolean(!truthy(a));
    case OpCode::UNM:
        if (a.is_integral()) {
            int64_t r;
            if (LY_SUB_OVERFLOW(int64_t(0), a.as_int(), &r)) {
                return make_int(-BigInt(a.as_int()));
            }
            return TValue::integer(r);
        }
        if (a.is_float()) {
            return TValue::number(-a.f);
        }
        if (a.is<Long>()) {
            return make_int(-a.as<Long>()->value);
        }
        if (a.is<Complex>()) {
            return new_complex(-a.as<Complex>()->real, -a.as<Complex>()->imag);
        }
        break;
    case OpCode::UPLUS:
        if (a.is_integral()) {
            return TValue::integer(a.as_int());
        }
        if (a.is_float() || a.is<Long>()) {
            return a;
        }
        if (a.is<Complex>()) {
            return new_complex(a.as<Complex>()->real, a.as<Complex>()->imag);
        }
        break;
    case OpCode::INVERT:
        if (a.is_integral()) {
            return TValue::integer(~a.as_int());
        }
        if (a.is<Long>()) {
            return make_int(~a.as<Long>()->value);
        }
        break;
    default: break;
    }

    String* dunder = op == OpCode::UNM ? names.__neg__ : op == OpCode::UPLUS ? names.__pos__ : names.__invert__;
    TValue  method;
    if (special(a, dunder, method)) {
        return call(method, {});
    }

    const char* symbol = op == OpCode::UNM ? "-" : op == OpCode::UPLUS ? "+" : "~";
    raise(b.TypeError, std::string("bad operand type for unary ") + symbol + ": '" + type_name(a) + "'");
}

// =============================================================================
// Attributes
// =============================================================================

static void member_check(VM& vm, Member* m, TValue obj) {
    if (!vm.isinstance(obj, m->owner)) {
        vm.raise(vm.b.TypeError, "descriptor '" + m->name->data + "' for '" + m->owner->name +
                                     "' objects doesn't apply to a '" + vm.type_name(obj) + "' object");
    }
}

TValue VM::member_get(Member* m, TValue obj) {
    member_check(*this, m, obj);
    if (obj.is<Instance>()) {
        Instance* inst = obj.as<Instance>();
        if (uint32_t(m->index) < inst->nslots && !inst->slots[m->index].is_undef()) {
            return inst->slots[m->index];
        }
    } else if (Dict* attrs = obj.o->subclass_attrs) {
        // the instances of a user subclass of a builtin type keep their slots in subclass_attrs,
        // the key is the member
        if (TValue* v = attrs->table.find(TValue::object(m))) {
            return *v;
        }
    }
    raise(b.AttributeError, "'" + type_name(obj) + "' object has no attribute '" + m->name->data + "'");
}

void VM::member_set(Member* m, TValue obj, TValue value) {
    member_check(*this, m, obj);
    bool deleted = true;
    if (obj.is<Instance>()) {
        Instance* inst  = obj.as<Instance>();
        uint32_t  index = uint32_t(m->index);
        if (value.is_undef()) {
            deleted = index < inst->nslots && !inst->slots[index].is_undef();
            if (deleted) {
                inst->slots[index] = value;
            }
        } else {
            if (index >= inst->nslots) {
                uint32_t size  = uint32_t(std::max(m->owner->nslots, m->index + 1));
                TValue*  grown = new TValue[size];
                for (uint32_t k = 0; k < size; k++) {
                    grown[k] = k < inst->nslots ? inst->slots[k] : TValue::undef();
                }
                delete[] inst->slots;
                inst->slots  = grown;
                inst->nslots = size;
            }
            inst->slots[index] = value;
        }
    } else if (value.is_undef()) {
        deleted = obj.o->subclass_attrs != nullptr && obj.o->subclass_attrs->table.erase(TValue::object(m));
    } else {
        if (obj.o->subclass_attrs == nullptr) {
            obj.o->subclass_attrs = new_dict();
        }
        obj.o->subclass_attrs->table.set(TValue::object(m), value);
    }
    if (!deleted) {
        raise(b.AttributeError, m->name->data);
    }
}

TValue VM::bind(TValue attr, TValue self, Class* cls) {
    if (!attr.is_obj()) {
        return attr;
    }
    switch (attr.o->kind) {
    case ObjType::Closure: {
        BoundMethod* m = alloc<BoundMethod>();
        m->self        = self;
        m->func        = attr;
        return TValue::object(m);
    }
    case ObjType::Native: {
        Native* n = attr.as<Native>();
        if (!n->self.is_undef()) {
            return attr;
        }
        // the methods of str, int... work on the builtin value: S("a").upper() is a str
        Native* bound   = new_native(n->name, n->fn, n->raw_self ? self : plain(self));
        bound->keywords = n->keywords;
        bound->owner    = n->owner;
        bound->kind     = n->kind;
        bound->raw_self = n->raw_self;
        return TValue::object(bound);
    }
    case ObjType::StaticMethod: return attr.as<StaticMethod>()->fn;
    case ObjType::ClassMethod: {
        BoundMethod* m = alloc<BoundMethod>();
        m->self        = TValue::object(cls);
        m->func        = attr.as<ClassMethod>()->fn;
        return TValue::object(m);
    }
    case ObjType::Property: {
        TValue getter = attr.as<Property>()->fget;
        if (getter.is_none()) {
            raise(b.AttributeError, "property has no getter");
        }
        return call(getter, {self});
    }
    case ObjType::Member: return member_get(attr.as<Member>(), self);
    default: return attr;
    }
}

// Descriptors: class attributes that are instances of a class defining __get__;
// __set__ or __delete__ make them data descriptors (they win over the instance dict)
static bool descriptor_method(VM& vm, TValue const& attr, String* method, TValue& out) {
    if (!attr.is<Instance>()) {
        return false;
    }
    TValue* found = vm.lookup(attr.as<Instance>()->cls, method);
    if (found == nullptr) {
        return false;
    }
    out = vm.bind(*found, attr, attr.as<Instance>()->cls);
    return true;
}

static bool is_data_descriptor(VM& vm, TValue const& attr) {
    TValue ignored;
    return descriptor_method(vm, attr, vm.names.__set__, ignored) ||
           descriptor_method(vm, attr, vm.names.__delete__, ignored);
}

// The class whose attribute hooks (__getattribute__, __setattr__, __delattr__) apply to obj:
// the class of an instance, the user metaclass of a class or the user class of an instance of
// a builtin subclass, null when there is none
static Class* hook_class(TValue const& obj) {
    if (!obj.is_obj()) {
        return nullptr;
    }
    switch (obj.o->kind) {
    case ObjType::Instance: return obj.as<Instance>()->cls;
    case ObjType::Class: return obj.as<Class>()->subclass;
    default: return obj.o->subclass;
    }
}

void VM::update_hooks(Class* cls) {
    static const std::pair<const char*, uint8_t> hooks[] = {
        {"__getattribute__", Class::HookGetattribute},
        {"__setattr__", Class::HookSetattr},
        {"__delattr__", Class::HookDelattr},
    };
    cls->hooks = 0;
    for (auto [name, bit]: hooks) {
        String* key = intern(name);
        for (Class* c: cls->mro) {
            if (c->is_builtin) {
                continue;
            }
            if (TValue* v = c->dict.find_str(key)) {
                // __setattr__ = object.__setattr__ is the generic attribute access
                bool generic = v->is<Native>() && (b.object->dict.find_str(key)->same(*v) ||
                                                   (b.type->dict.find_str(key) != nullptr &&
                                                    b.type->dict.find_str(key)->same(*v)));
                if (!generic) {
                    cls->hooks |= bit;
                }
                break;
            }
        }
    }
}

// cls.__bases__ = (A, B): the mro of the class and of its subclasses is computed again
void VM::set_bases(Class* cls, TValue value) {
    std::string const& name = cls->name;
    if (!value.is<Tuple>()) {
        raise(b.TypeError, "can only assign tuple to " + name + ".__bases__, not " + type_name(value));
    }
    std::vector<TValue> const& items = value.as<Tuple>()->items;
    if (items.empty()) {
        raise(b.TypeError, "can only assign non-empty tuple to " + name + ".__bases__, not ()");
    }
    std::vector<Class*> bases;
    for (TValue const& item: items) {
        if (!item.is<Class>()) {
            raise(b.TypeError, name + ".__bases__ must be tuple of classes, not '" + type_name(item) + "'");
        }
        Class* base = item.as<Class>();
        if (base == cls || issubclass(base, cls)) {
            raise(b.TypeError, "a __bases__ item causes an inheritance cycle");
        }
        bases.push_back(base);
    }
    std::vector<Class*> saved_bases = cls->bases;
    std::vector<Class*> saved_mro   = cls->mro;
    unlink_subclass(cls);
    cls->bases = bases;
    try {
        build_mro(cls);
    } catch (ScriptError&) {
        cls->bases = saved_bases;
        cls->mro   = saved_mro;
        link_subclass(cls);
        throw;
    }
    link_subclass(cls);
    del_epoch += 1;  // the inherited __del__ may change
    // the subclasses, the shallower first (their mro holds the classes before them)
    std::vector<Class*> affected;
    for (GCObject* o = gc_objects; o != nullptr; o = o->gcnext) {
        if (o->kind != ObjType::Class || static_cast<Class*>(o) == cls) {
            continue;
        }
        Class* sub = static_cast<Class*>(o);
        if (std::find(sub->mro.begin(), sub->mro.end(), cls) != sub->mro.end()) {
            affected.push_back(sub);
        }
    }
    std::stable_sort(affected.begin(), affected.end(),
                     [](Class* a, Class* b) { return a->mro.size() < b->mro.size(); });
    for (Class* sub: affected) {
        build_mro(sub);
    }
    update_hooks(cls);
    for (Class* sub: affected) {
        update_hooks(sub);
    }
}

void VM::class_hook_assigned(String* name) {
    std::string const& n = name->data;
    if (n == "__del__") {
        del_epoch += 1;  // the classes recompute Class::has_del
        return;
    }
    if (n != "__getattribute__" && n != "__setattr__" && n != "__delattr__") {
        return;
    }
    // the subclasses inherit the hook: every user class is updated
    for (GCObject* o = gc_objects; o != nullptr; o = o->gcnext) {
        if (o->kind == ObjType::Class && !static_cast<Class*>(o)->is_builtin) {
            update_hooks(static_cast<Class*>(o));
        }
    }
}

void VM::raise_no_attribute(TValue obj, String* name) {
    if (obj.is<Module>()) {
        raise(b.AttributeError,
              "module '" + obj.as<Module>()->name + "' has no attribute '" + name->data + "'");
    }
    if (obj.is<Class>()) {
        raise(b.AttributeError,
              "type object '" + obj.as<Class>()->name + "' has no attribute '" + name->data + "'");
    }
    // the builtin classes of a module are named with it (typing.TypeVar)
    Class* cls = class_of(obj);
    raise(b.AttributeError, "'" + (cls->is_builtin ? class_path(*this, cls) : cls->name) +
                                "' object has no attribute '" + name->data + "'");
}

bool VM::try_getattr(TValue obj, String* name, TValue& out) {
    Class* hc = hook_class(obj);
    if (hc != nullptr && (hc->hooks & Class::HookGetattribute) != 0) {
        // a user __getattribute__, then __getattr__ when it raises an AttributeError
        TValue* getattribute = lookup(hc, intern("__getattribute__"));
        TValue* getattr_     = lookup(hc, names.__getattr__);
        TValue  fallback     = getattr_ != nullptr ? *getattr_ : TValue::undef();
        Pin     pin(*this, {obj, fallback});
        try {
            out = call(bind(*getattribute, obj, hc), {TValue::object(name)});
            return true;
        } catch (ScriptError& err) {
            if (fallback.is_undef() || !isinstance(err.exception, b.AttributeError)) {
                throw;
            }
        }
        out = call(bind(fallback, obj, hc), {TValue::object(name)});
        return true;
    }
    return generic_getattr(obj, name, out, true);
}

bool VM::method_lookup(TValue obj, String* name, TValue& fn, AttrCache* cache) {
    if (name == names.__class__) {
        return false;
    }
    Class* cls = nullptr;
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::Instance: {
            // generic_getattr: a function of the class is a non data descriptor, an attribute
            // of the instance wins over it
            Instance* inst = obj.as<Instance>();
            cls            = inst->cls;
            if ((cls->hooks & Class::HookGetattribute) != 0 || cls == b.genericalias) {
                return false;
            }
            TValue* attr = lookup(cls, name);
            if (attr == nullptr || !attr->is<Closure>()) {
                return false;
            }
            if (cache != nullptr) {
                cache->cls  = cls;
                cache->tag  = class_tag(cls);
                cache->attr = *attr;
                cache->kind = AttrCache::Method;
            }
            if (inst->attrs().find_str(name) != nullptr) {
                return false;
            }
            fn = *attr;
            return true;
        }
        default:
            if (!is_plain_builtin(obj)) {
                return false;
            }
            break;
        }
    } else if (obj.is_undef()) {
        return false;
    }
    cls          = class_of(obj);
    TValue* attr = lookup(cls, name);
    if (attr == nullptr || !attr->is<Native>() || !attr->as<Native>()->self.is_undef()) {
        return false;
    }
    if (cache != nullptr) {
        cache->cls  = cls;
        cache->tag  = class_tag(cls);
        cache->attr = *attr;
        cache->kind = AttrCache::Native;
    }
    fn = *attr;
    return true;
}

void VM::fill_getattr_cache(Instance* inst, String* name, AttrCache& cache) {
    // generic_getattr of an instance, without __getattribute__
    Class* cls = inst->cls;
    cache.kind = AttrCache::Empty;
    if ((cls->hooks & Class::HookGetattribute) != 0 || cls == b.genericalias || name == names.__class__ ||
        name == names.__dict__) {
        return;
    }
    TValue*         attr = lookup(cls, name);
    AttrCache::Kind kind = AttrCache::ClassValue;
    if (attr == nullptr) {
        kind = AttrCache::Absent;
    } else if (attr->is_obj()) {
        switch (attr->o->kind) {
        case ObjType::Closure: kind = AttrCache::Method; break;
        case ObjType::Property:
        case ObjType::Member: kind = AttrCache::Descriptor; break;
        // bound or descriptors (__get__)
        case ObjType::Native:
        case ObjType::StaticMethod:
        case ObjType::ClassMethod:
        case ObjType::Instance: return;
        default: break;
        }
    }
    cache.cls  = cls;
    cache.tag  = class_tag(cls);
    cache.attr = attr != nullptr ? *attr : TValue::undef();
    cache.kind = kind;
}

void VM::fill_setattr_cache(Instance* inst, String* name, AttrCache& cache) {
    // generic_setattr of an instance, without __setattr__
    Class* cls = inst->cls;
    cache.kind = AttrCache::Empty;
    if ((cls->hooks & Class::HookSetattr) != 0 || name == names.__class__ || name == names.__dict__ ||
        cls == b.genericalias || cls == b.uniontype || cls == b.typealias) {
        return;
    }
    TValue*         attr = lookup(cls, name);
    AttrCache::Kind kind = AttrCache::ClassValue;
    if (attr == nullptr) {
        kind = AttrCache::Absent;
    } else if (attr->is<Member>()) {
        kind = AttrCache::Descriptor;
    } else if (attr->is<Property>() || attr->is<Instance>()) {
        return;
    }
    if (kind != AttrCache::Descriptor && !cls->has_dict) {
        return;
    }
    cache.cls  = cls;
    cache.tag  = class_tag(cls);
    cache.attr = attr != nullptr ? *attr : TValue::undef();
    cache.kind = kind;
}

bool VM::generic_getattr(TValue obj, String* name, TValue& out, bool fallback) {
    if (name == names.__class__) {
        out = TValue::object(class_of(obj));
        return true;
    }

    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::Instance: {
            Instance* inst = obj.as<Instance>();
            // list[int].x is list.x (but for the attributes of the alias)
            if (inst->cls == b.genericalias) {
                static const char* const own[] = {"__origin__", "__args__", "__parameters__", "__unpacked__",
                                                  "__typing_unpacked_tuple_args__", "__mro_entries__",
                                                  "__reduce_ex__", "__reduce__", "__copy__", "__deepcopy__"};
                bool forward = true;
                for (const char* n: own) {
                    forward = forward && name->data != n;
                }
                if (forward) {
                    // the error names the origin (type object 'list' has no attribute 'x')
                    TValue origin = *inst->attrs().find_str(intern("__origin__"));
                    if (!try_getattr(origin, name, out)) {
                        out = getattr(origin, name);
                    }
                    return true;
                }
            }
            TValue* attr = lookup(inst->cls, name);

            // data descriptors have priority
            if (attr != nullptr && attr->type == VType::Obj &&
                (attr->o->kind == ObjType::Property || attr->o->kind == ObjType::Member)) {
                out = bind(*attr, obj, inst->cls);
                return true;
            }
            TValue get;
            bool   has_get = attr != nullptr && descriptor_method(*this, *attr, names.__get__, get);
            if (has_get && is_data_descriptor(*this, *attr)) {
                out = call(get, {obj, TValue::object(inst->cls)});
                return true;
            }
            if (name == names.__dict__ && attr == nullptr && inst->cls->has_dict) {
                // a live dict: the attributes move into it
                if (inst->dict == nullptr) {
                    inst->dict        = new_dict();
                    inst->dict->table = std::move(inst->attrs_);
                    inst->attrs_      = HashTable();
                }
                out = TValue::object(inst->dict);
                return true;
            }
            if (TValue* v = inst->attrs().find_str(name)) {
                out = *v;
                return true;
            }
            if (has_get) {
                out = call(get, {obj, TValue::object(inst->cls)});
                return true;
            }
            if (attr != nullptr) {
                out = bind(*attr, obj, inst->cls);
                return true;
            }
            if (!fallback) {
                return false;
            }
            if (TValue* getattr_ = lookup(inst->cls, names.__getattr__)) {
                out = call(bind(*getattr_, obj, inst->cls), {TValue::object(name)});
                return true;
            }
            return false;
        }

        case ObjType::Class: {
            Class* cls = obj.as<Class>();
            if (name == names.__dict__) {
                MappingProxy* proxy = alloc<MappingProxy>();
                proxy->cls          = cls;
                out                 = TValue::object(proxy);
                return true;
            }
            // the data descriptors of a user metaclass win over the class namespace
            if (cls->subclass != nullptr) {
                if (TValue* meta_attr = meta_lookup(cls->subclass, name)) {
                    if (meta_attr->is<Property>()) {
                        out = bind(*meta_attr, obj, cls->subclass);
                        return true;
                    }
                    TValue get;
                    if (is_data_descriptor(*this, *meta_attr) &&
                        descriptor_method(*this, *meta_attr, names.__get__, get)) {
                        out = call(get, {obj, TValue::object(cls->subclass)});
                        return true;
                    }
                }
            }
            // not inherited: a user class without annotations gets an empty dict in its namespace
            if (name->data == "__annotations__" && !cls->is_builtin) {
                if (TValue* own = cls->dict.find_str(name)) {
                    out = *own;
                    return true;
                }
                out = TValue::object(new_dict());
                cls->dict.set(TValue::object(name), out);
                return true;
            }
            // data descriptors of `type`: they win over the namespace (class C: __name__ = "x")
            if (name == names.__name__) {
                out = str(cls->name);
                return true;
            }
            if (name->data == "__mro__") {
                std::vector<TValue> mro;
                for (Class* c: cls->mro) {
                    mro.push_back(TValue::object(c));
                }
                out = TValue::object(new_tuple(std::move(mro)));
                return true;
            }
            if (name->data == "__bases__") {
                std::vector<TValue> bases;
                for (Class* c: cls->bases) {
                    bases.push_back(TValue::object(c));
                }
                out = TValue::object(new_tuple(std::move(bases)));
                return true;
            }
            if (name->data == "__qualname__") {
                out = str(class_qualname(cls));
                return true;
            }
            // not inherited: the abstract methods of an abc (python: AttributeError when a class
            // has none)
            if (name->data == "__abstractmethods__" && !cls->is_builtin) {
                TValue* own = cls->dict.find_str(name);
                if (own == nullptr) {
                    return false;
                }
                out = *own;
                return true;
            }
            // not inherited: the type parameters of class C[T] are in its namespace
            if (name->data == "__type_params__") {
                TValue* own = cls->dict.find_str(name);
                out         = own != nullptr ? *own : TValue::object(new_tuple({}));
                return true;
            }
            if (TValue* attr = lookup(cls, name)) {
                TValue get;
                if (descriptor_method(*this, *attr, names.__get__, get)) {
                    out = call(get, {TValue::none(), obj});  // Class.descriptor
                    return true;
                }
                if (attr->is<StaticMethod>()) {
                    out = attr->as<StaticMethod>()->fn;
                } else if (attr->is<ClassMethod>()) {
                    out = bind(*attr, obj, cls);
                } else if (attr->is<Native>() && cls->is_builtin) {
                    out = *attr;  // unbound builtin method, ex: str.join
                } else {
                    out = *attr;
                }
                return true;
            }
            // the attributes of the metaclass: the methods of a user metaclass and of type are
            // bound to the class (C.describe(), C.mro())
            Class* meta = metaclass_of(cls);
            if (TValue* attr = lookup(meta, name)) {
                TValue get;
                if (descriptor_method(*this, *attr, names.__get__, get)) {
                    out = call(get, {obj, TValue::object(meta)});
                } else {
                    out = bind(*attr, obj, meta);
                }
                return true;
            }
            std::string n = name->data;
            // classes made by a class statement or type() have __module__ in their namespace
            if (n == "__module__") {
                out = str("builtins");
                return true;
            }
            // builtin classes have no docstring (user classes have __doc__ in their namespace)
            if (name == names.__doc__) {
                out = TValue::none();
                return true;
            }
            if (cls->subclass != nullptr && fallback) {
                if (TValue* getattr_ = meta_lookup(cls->subclass, names.__getattr__)) {
                    out = call(bind(*getattr_, obj, cls->subclass), {TValue::object(name)});
                    return true;
                }
            }
            return false;
        }

        case ObjType::Module: {
            Module* mod = obj.as<Module>();
            if (TValue* v = mod->globals->table.find_str(name)) {
                out = *v;
                return true;
            }
            if (name == names.__name__) {
                out = str(mod->name);
                return true;
            }
            if (name == names.__dict__) {
                out = TValue::object(mod->globals);
                return true;
            }
            return false;
        }

        case ObjType::Super: {
            Super* sup = obj.as<Super>();
            Class* cls = class_of(sup->self);
            // super() in a classmethod (or __new__): the mro of the class itself, else the mro
            // of the class of self (a class in the methods of its metaclass)
            bool on_class = sup->self.is<Class>() && issubclass(sup->self.as<Class>(), sup->start);
            if (on_class) {
                cls = sup->self.as<Class>();
            }
            bool found = false;
            for (Class* c: cls->mro) {
                if (!found) {
                    found = c == sup->start;
                    continue;
                }
                if (TValue* attr = c->dict.find_str(name)) {
                    if (attr->is<StaticMethod>()) {
                        out = attr->as<StaticMethod>()->fn;  // super().__new__(cls)
                    } else if (on_class) {
                        // super() in a classmethod
                        out = attr->is<ClassMethod>() ? bind(*attr, sup->self, cls) : *attr;
                    } else {
                        out = bind(*attr, sup->self, cls);
                    }
                    return true;
                }
            }
            return false;
        }

        case ObjType::Closure: {
            Closure* fn = obj.as<Closure>();
            if (name == names.__name__) {
                out = fn->name.is_undef() ? str(fn->proto->name) : fn->name;
                return true;
            }
            if (name->data == "__qualname__") {
                out = fn->qualname.is_undef() ? str(fn->proto->qualname) : fn->qualname;
                return true;
            }
            if (name == names.__doc__) {
                if (!fn->doc.is_undef()) {
                    out = fn->doc;
                } else {
                    out = fn->proto->doc >= 0 ? fn->proto->k[std::size_t(fn->proto->doc)] : TValue::none();
                }
                return true;
            }
            if (name->data == "__module__") {
                if (!fn->module.is_undef()) {
                    out = fn->module;
                } else {
                    TValue* mod = fn->globals != nullptr ? fn->globals->table.find_str(names.__name__) : nullptr;
                    out         = mod != nullptr ? *mod : TValue::none();
                }
                return true;
            }
            if (name == names.__dict__) {
                if (fn->dict == nullptr) {
                    fn->dict = new_dict();
                }
                out = TValue::object(fn->dict);
                return true;
            }
            if (name->data == "__defaults__") {
                out = fn->defaults.empty() ? TValue::none() : TValue::object(new_tuple(fn->defaults));
                return true;
            }
            if (name->data == "__kwdefaults__") {
                out = fn->kwdefaults == nullptr ? TValue::none() : TValue::object(fn->kwdefaults);
                return true;
            }
            if (name->data == "__type_params__") {
                out = fn->type_params.is_undef() ? TValue::object(new_tuple({})) : fn->type_params;
                return true;
            }
            if (name->data == "__globals__") {
                out = fn->globals != nullptr ? TValue::object(fn->globals) : TValue::object(new_dict());
                return true;
            }
            if (name->data == "__code__") {
                out = TValue::object(fn->proto);
                return true;
            }
            if (name->data == "__annotations__") {
                if (fn->annotations == nullptr) {
                    fn->annotations = new_dict();
                }
                out = TValue::object(fn->annotations);
                return true;
            }
            if (fn->dict != nullptr) {
                if (TValue* v = fn->dict->table.find_str(name)) {
                    out = *v;
                    return true;
                }
            }
            break;
        }

        case ObjType::Native: {
            Native* n = obj.as<Native>();
            if (name == names.__name__) {
                out = str(n->name);
                return true;
            }
            if (name->data == "__qualname__") {
                bool method = n->kind != Native::Kind::Function && !n->owner.empty();
                out         = str(method ? n->owner + "." + n->name : n->name);
                return true;
            }
            if (name->data == "__self__" && !n->self.is_undef()) {
                out = n->self;
                return true;
            }
            if (name->data == "__objclass__" && n->self.is_undef() && n->kind != Native::Kind::Function) {
                if (TValue* cls = builtins->table.find(str(n->owner)); cls != nullptr && cls->is<Class>()) {
                    out = *cls;
                    return true;
                }
            }
            break;
        }

        case ObjType::BoundMethod: {
            BoundMethod* m = obj.as<BoundMethod>();
            if (name->data == "__self__") {
                out = m->self;
                return true;
            }
            if (name->data == "__func__") {
                out = m->func;
                return true;
            }
            // the methods of the method type (__call__) before the attributes of the function
            Class* cls = class_of(obj);
            if (TValue* own = cls->dict.find_str(name); own != nullptr && own->is<Native>()) {
                out = bind(*own, obj, cls);
                return true;
            }
            return try_getattr(m->func, name, out);
        }

        case ObjType::Slice: {
            Slice* s = obj.as<Slice>();
            if (name->data == "start") {
                out = s->start;
                return true;
            }
            if (name->data == "stop") {
                out = s->stop;
                return true;
            }
            if (name->data == "step") {
                out = s->step;
                return true;
            }
            break;
        }

        case ObjType::Complex: {
            Complex* c = obj.as<Complex>();
            if (name->data == "real") {
                out = TValue::number(c->real);
                return true;
            }
            if (name->data == "imag") {
                out = TValue::number(c->imag);
                return true;
            }
            break;
        }

        case ObjType::Generator: {
            Generator* g = obj.as<Generator>();
            if (name == names.__name__) {
                out = g->name;
                return true;
            }
            if (name->data == "__qualname__") {
                out = g->qualname;
                return true;
            }
            // gi_ (generator), cr_ (coroutine), ag_ (async generator)
            const char* prefix = g->gen_kind == GenKind::Coroutine        ? "cr_"
                                 : g->gen_kind == GenKind::AsyncGenerator ? "ag_"
                                                                          : "gi_";
            std::string const& attr = name->data;
            if (attr.size() > 3 && attr.compare(0, 3, prefix) == 0) {
                std::string field = attr.substr(3);
                if (field == "running") {
                    out = TValue::boolean(g->gen_kind == GenKind::AsyncGenerator ? g->ag_running_async : g->running);
                    return true;
                }
                if (field == "suspended" && g->gen_kind != GenKind::AsyncGenerator) {
                    out = TValue::boolean(g->started && !g->running && !g->finished);
                    return true;
                }
                if (field == "code" && g->frame) {
                    out = TValue::object(g->frame->proto);
                    return true;
                }
                if (field == "frame") {
                    // a snapshot of the suspended frame (python: the live frame object), None
                    // once the generator finished
                    if (g->finished || !g->frame) {
                        out = TValue::none();
                        return true;
                    }
                    if (g->running && !g->frame->object.is_undef()) {
                        out = g->frame->object;
                        return true;
                    }
                    Frame*    f      = g->frame.get();
                    Instance* object = alloc<Instance>();
                    object->cls      = b.frame;
                    out              = TValue::object(object);
                    Pin pin(*this, {out});
                    int lasti = std::max(f->pc - 1, 0);
                    int line  = lasti < int(f->proto->lines.size()) ? f->proto->lines[std::size_t(lasti)] : -1;
                    object->attrs().set(str("f_code"), TValue::object(f->proto));
                    object->attrs().set(str("f_globals"), f->globals != nullptr ? TValue::object(f->globals) : TValue::none());
                    object->attrs().set(str("f_builtins"), TValue::object(builtins));
                    object->attrs().set(str("f_lineno"), line > 0 ? TValue::integer(line) : TValue::none());
                    object->attrs().set(str("f_lasti"), TValue::integer(lasti));
                    object->attrs().set(str("f_back"), TValue::none());
                    object->attrs().set(str("f_locals"), frame_locals(*this, f));
                    return true;
                }
                if (field == (g->gen_kind == GenKind::Generator ? "yieldfrom" : "await")) {
                    out = g->yieldfrom.is_undef() || g->running ? TValue::none() : g->yieldfrom;
                    return true;
                }
            }
            break;
        }

        case ObjType::DictView: {
            if (name->data == "mapping") {
                MappingProxy* proxy = alloc<MappingProxy>();
                proxy->dict         = obj.as<DictView>()->dict;
                out                 = TValue::object(proxy);
                return true;
            }
            break;
        }

        case ObjType::Range: {
            Range* r = obj.as<Range>();
            if (name->data == "start") {
                out = r->big ? make_int(r->big->start) : TValue::integer(r->start);
                return true;
            }
            if (name->data == "stop") {
                out = r->big ? make_int(r->big->stop) : TValue::integer(r->stop);
                return true;
            }
            if (name->data == "step") {
                out = r->big ? make_int(r->big->step) : TValue::integer(r->step);
                return true;
            }
            break;
        }

        case ObjType::Member: {
            Member* m = obj.as<Member>();
            if (name == names.__name__ || name == names.__qualname__) {
                out = name == names.__name__ ? TValue::object(m->name) : str(m->owner->name + "." + m->name->data);
                return true;
            }
            if (name->data == "__objclass__") {
                out = TValue::object(m->owner);
                return true;
            }
            if (name == names.__doc__) {
                out = TValue::none();
                return true;
            }
            break;
        }

        case ObjType::StaticMethod:
        case ObjType::ClassMethod:
            if (name->data == "__isabstractmethod__") {
                TValue fn = obj.is<StaticMethod>() ? obj.as<StaticMethod>()->fn : obj.as<ClassMethod>()->fn;
                TValue v;
                out = TValue::boolean(try_getattr(fn, name, v) && truthy(v));
                return true;
            }
            {
                TValue fn = obj.is<StaticMethod>() ? obj.as<StaticMethod>()->fn : obj.as<ClassMethod>()->fn;
                if (name->data == "__func__" || name->data == "__wrapped__") {
                    out = fn;
                    return true;
                }
                // like python 3.10, the attributes of the function
                if (name->data == "__name__" || name->data == "__qualname__" || name == names.__doc__ ||
                    name->data == "__module__" || name->data == "__annotations__") {
                    return try_getattr(fn, name, out);
                }
            }
            break;

        case ObjType::Property: {
            Property* p = obj.as<Property>();
            if (name->data == "__isabstractmethod__") {
                bool abstract = false;
                for (TValue fn: {p->fget, p->fset, p->fdel}) {
                    TValue v;
                    abstract = abstract || (!fn.is_none() && try_getattr(fn, name, v) && truthy(v));
                }
                out = TValue::boolean(abstract);
                return true;
            }
            if (name->data == "fget") {
                out = p->fget;
                return true;
            }
            if (name->data == "fset") {
                out = p->fset;
                return true;
            }
            if (name->data == "fdel") {
                out = p->fdel;
                return true;
            }
            if (name == names.__doc__) {
                if (!p->doc.is_none() || p->fget.is_none()) {
                    out = p->doc;
                    return true;
                }
                if (!try_getattr(p->fget, name, out)) {
                    out = TValue::none();
                }
                return true;
            }
            break;
        }

        default: break;
        }
    }

    // user subclass of a builtin type: the data descriptors of the class, its attributes, then
    // the class (user methods first)
    if (obj.is_obj() && obj.o->subclass != nullptr) {
        Class*  user    = obj.o->subclass;
        TValue* attr    = lookup(user, name);
        TValue  get;
        bool    has_get = attr != nullptr && descriptor_method(*this, *attr, names.__get__, get);
        if (has_get && is_data_descriptor(*this, *attr)) {
            out = call(get, {obj, TValue::object(user)});
            return true;
        }
        if (Dict* attrs = obj.o->subclass_attrs) {
            if (TValue* v = attrs->table.find_str(name)) {
                out = *v;
                return true;
            }
        }
        if (name == names.__dict__ && obj.o->subclass->has_dict) {
            if (obj.o->subclass_attrs == nullptr) {
                obj.o->subclass_attrs = new_dict();
            }
            out = TValue::object(obj.o->subclass_attrs);
            return true;
        }
        if (has_get) {
            out = call(get, {obj, TValue::object(user)});
            return true;
        }
    }

    // builtin types: methods are natives defined on the class
    Class* cls = class_of(obj);
    if (TValue* attr = lookup(cls, name)) {
        out = bind(*attr, obj, cls);
        return true;
    }
    return false;
}

// A special method defined by the user classes of a builtin subclass instance
// (the builtin implementation is used otherwise)
bool VM::user_special(TValue v, String* name, TValue& method) {
    if (!v.is_obj() || v.o->subclass == nullptr || v.o == builtin_dunder_of) {
        return false;
    }
    // the builtin classes of the mro handle the methods they list (class F(int, Flag): F's
    // __contains__ is Flag's, int has none)
    for (Class* c: v.o->subclass->mro) {
        if (c->is_builtin) {
            TValue* found = c->dict.find_str(name);
            if (found != nullptr && c == v.o->subclass && c != b.object) {
                // a builtin subclass of a builtin type (sys.version_info, sys.flags): its own
                // methods
                method = bind(*found, v, v.o->subclass);
                return true;
            }
            if (c == b.object || found != nullptr) {
                return false;
            }
            continue;
        }
        if (TValue* found = c->dict.find_str(name)) {
            method = bind(*found, v, v.o->subclass);
            return true;
        }
    }
    return false;
}

// The builtin value of an instance of a user subclass of str, bytes, int, float or complex
// (the containers are returned as is): the builtin operations work on it
TValue VM::plain(TValue v) {
    if (!v.is_obj() || v.o->subclass == nullptr) {
        return v;
    }
    switch (v.o->kind) {
    case ObjType::String: return TValue::object(intern(v.as<String>()->data));
    case ObjType::Bytes: return new_bytes(v.as<Bytes>()->data);
    case ObjType::Complex: return new_complex(v.as<Complex>()->real, v.as<Complex>()->imag);
    case ObjType::Long: return make_int(v.as<Long>()->value);
    case ObjType::BoxedFloat: return TValue::number(v.as<BoxedFloat>()->value);
    default: return v;
    }
}

static int numeric_rank(TValue v) {
    if (v.is_integral() || v.is<Long>()) {
        return 0;
    }
    if (v.is_float() || v.is<BoxedFloat>()) {
        return 1;
    }
    return v.is<Complex>() ? 2 : -1;
}

// the builtin comparison of the type of self supports other (else it is NotImplemented):
// float.__eq__ accepts ints, int.__eq__ does not accept floats
bool VM::builtin_comparable(TValue self, TValue other) {
    int rank = numeric_rank(self);
    if (rank >= 0) {
        int orank = numeric_rank(other);
        return orank >= 0 && orank <= rank;
    }
    return self.is_obj() && other.is_obj() && self.o->kind == other.o->kind;
}

// The comparison dunder of the user classes of a or b (b first when its class is a subclass
// of the class of a): false when neither defines it or both return NotImplemented
bool VM::user_compare(OpCode op, TValue a, TValue b_, TValue& result) {
    String* dunder  = compare_dunder(*this, op);
    String* rdunder = compare_dunder(*this, swapped(op));
    TValue  method;
    bool    reflected_first = b_.is_obj() && b_.o->subclass != nullptr && class_of(a) != class_of(b_) &&
                           issubclass(class_of(b_), class_of(a));
    if (reflected_first && user_special(b_, rdunder, method)) {
        TValue r = call_dunder(method, {a});
        if (!is_not_implemented(r)) {
            result = r;
            return true;
        }
    }
    if (user_special(a, dunder, method)) {
        TValue r = call_dunder(method, {b_});
        if (!is_not_implemented(r)) {
            result = r;
            return true;
        }
    }
    if (!reflected_first && user_special(b_, rdunder, method)) {
        // the builtin comparison of a comes first: {1} > FS() is set.__gt__
        if (!a.is<Instance>() && !(a.is_obj() && a.o->subclass != nullptr && user_special(a, dunder, result)) &&
            builtin_comparable(a, b_)) {
            if (op == OpCode::EQ || op == OpCode::NE) {
                result = TValue::boolean(builtin_equal(a, b_) == (op == OpCode::EQ));
                return true;
            }
            try {
                result = builtin_compare(op, a, b_);
                return true;
            } catch (ScriptError& err) {
                if (!isinstance(err.exception, b.TypeError)) {
                    throw;
                }
            }
        }
        TValue r = call_dunder(method, {a});
        if (!is_not_implemented(r)) {
            result = r;
            return true;
        }
    }
    return false;
}

TValue VM::getattr(TValue obj, String* name) {
    TValue out;
    if (try_getattr(obj, name, out)) {
        return out;
    }
    raise_no_attribute(obj, name);
}

bool VM::hasattr(TValue obj, String* name) {
    TValue out;
    try {
        return try_getattr(obj, name, out);
    } catch (ScriptError& err) {
        if (isinstance(err.exception, b.AttributeError)) {
            return false;
        }
        throw;
    }
}

// gen.__name__ / gen.__qualname__ = value (undef: del, a TypeError like a non string)
void VM::set_generator_name(Generator* gen, String* name, TValue value) {
    if (!value.is<String>()) {
        raise(b.TypeError, name->data + " must be set to a string object");
    }
    (name == names.__name__ ? gen->name : gen->qualname) = value;
}

// f.name = value (or del f.name when `del`), false if a deleted attribute does not exist
bool VM::set_function_attr(Closure* fn, String* name, TValue value, bool del) {
    std::string const& n = name->data;
    if (name == names.__name__ || n == "__qualname__") {
        if (del || !value.is<String>()) {
            raise(b.TypeError, n + " must be set to a string object");
        }
        (name == names.__name__ ? fn->name : fn->qualname) = value;
        return true;
    }
    if (name == names.__doc__) {
        fn->doc = del ? TValue::none() : value;
        return true;
    }
    if (n == "__module__") {
        fn->module = del ? TValue::none() : value;
        return true;
    }
    if (n == "__globals__") {
        raise(b.AttributeError, "readonly attribute");
    }
    if (n == "__code__") {
        if (del || !value.is<Proto>()) {
            raise(b.TypeError, "__code__ must be set to a code object");
        }
        Proto* code = value.as<Proto>();
        if (code->upvals.size() != fn->proto->upvals.size()) {
            raise(b.ValueError, function_qualname(fn) + "() requires a code object with " +
                                    std::to_string(fn->proto->upvals.size()) + " free vars, not " +
                                    std::to_string(code->upvals.size()));
        }
        fn->proto = code;
        return true;
    }
    if (name == names.__dict__) {
        if (del) {
            raise(b.TypeError, "cannot delete __dict__");
        }
        if (!value.is<Dict>()) {
            raise(b.TypeError, "__dict__ must be set to a dictionary, not a '" + type_name(value) + "'");
        }
        fn->dict = value.as<Dict>();
        return true;
    }
    if (n == "__defaults__") {
        if (del || value.is_none()) {
            fn->defaults.clear();
        } else if (value.is<Tuple>()) {
            fn->defaults = value.as<Tuple>()->items;
        } else {
            raise(b.TypeError, "__defaults__ must be set to a tuple object");
        }
        return true;
    }
    if (n == "__kwdefaults__") {
        if (del || value.is_none()) {
            fn->kwdefaults = nullptr;
        } else if (value.is<Dict>()) {
            fn->kwdefaults = value.as<Dict>();
        } else {
            raise(b.TypeError, "__kwdefaults__ must be set to a dict object");
        }
        return true;
    }
    if (n == "__type_params__") {
        if (del || !value.is<Tuple>()) {
            raise(b.TypeError, "__type_params__ must be set to a tuple");
        }
        fn->type_params = value;
        return true;
    }
    if (n == "__annotations__") {
        if (del || value.is_none()) {
            fn->annotations = nullptr;
        } else if (value.is<Dict>()) {
            fn->annotations = value.as<Dict>();
        } else {
            raise(b.TypeError, "__annotations__ must be set to a dict object");
        }
        return true;
    }
    if (del) {
        return fn->dict != nullptr && fn->dict->table.erase(TValue::object(name));
    }
    if (fn->dict == nullptr) {
        fn->dict = new_dict();
    }
    fn->dict->table.set(TValue::object(name), value);
    return true;
}

void VM::setattr(TValue obj, String* name, TValue value) {
    Class* hc = hook_class(obj);
    if (hc != nullptr && (hc->hooks & Class::HookSetattr) != 0) {
        call(bind(*lookup(hc, intern("__setattr__")), obj, hc), {TValue::object(name), value});
        return;
    }
    generic_setattr(obj, name, value);
}

void VM::delattr(TValue obj, String* name) {
    Class* hc = hook_class(obj);
    if (hc != nullptr && (hc->hooks & Class::HookDelattr) != 0) {
        call(bind(*lookup(hc, intern("__delattr__")), obj, hc), {TValue::object(name)});
        return;
    }
    generic_delattr(obj, name);
}

// obj.__class__ = value (python's object_set_class): between user classes of the same layout
void VM::set_instance_class(TValue obj, TValue value) {
    if (!value.is<Class>()) {
        raise(b.TypeError, "__class__ must be set to a class, not '" + type_name(value) + "' object");
    }
    Class* cls = value.as<Class>();
    if (!obj.is<Instance>() || obj.as<Instance>()->cls->is_builtin || cls->is_builtin) {
        raise(b.TypeError, "__class__ assignment only supported for mutable types or ModuleType subclasses");
    }
    Instance* inst = obj.as<Instance>();
    Class*    old  = inst->cls;
    // the same builtin base (object, an exception class) and the same slots
    auto builtin_base = [](Class* c) {
        for (Class* m: c->mro) {
            if (m->is_builtin) {
                return m;
            }
        }
        return c;
    };
    if (builtin_base(old) != builtin_base(cls) || old->has_dict != cls->has_dict ||
        old->slot_base != cls->slot_base) {
        raise(b.TypeError, "__class__ assignment: '" + cls->name + "' object layout differs from '" + old->name + "'");
    }
    inst->cls = cls;
}

void VM::generic_setattr(TValue obj, String* name, TValue value) {
    if (name == names.__class__) {
        set_instance_class(obj, value);
        return;
    }
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::Instance: {
            Instance* inst = obj.as<Instance>();
            if (TValue* attr = lookup(inst->cls, name)) {
                TValue set;
                if (descriptor_method(*this, *attr, names.__set__, set)) {
                    call(set, {obj, value});
                    return;
                }
                if (attr->is<Property>()) {
                    TValue setter = attr->as<Property>()->fset;
                    if (setter.is_none()) {
                        raise(b.AttributeError,
                              "property '" + name->data + "' of '" + inst->cls->name +
                                  "' object has no setter");
                    }
                    call(setter, {obj, value});
                    return;
                }
                if (attr->is<Member>()) {
                    member_set(attr->as<Member>(), obj, value);
                    return;
                }
            }
            if (!inst->cls->has_dict) {
                // __slots__ without __dict__
                raise(b.AttributeError, "'" + inst->cls->name + "' object has no attribute '" + name->data + "'");
            }
            if (name == names.__dict__) {
                if (!value.is<Dict>()) {
                    raise(b.TypeError, "__dict__ must be set to a dictionary, not a '" + type_name(value) + "'");
                }
                inst->dict   = value.as<Dict>();
                inst->attrs_ = HashTable();
                return;
            }
            // the typing objects have no instance dict
            Class* cls = inst->cls;
            if (cls == b.genericalias || cls == b.uniontype || cls == b.typealias) {
                raise(b.AttributeError, "'" + class_path(*this, cls) + "' object has no attribute '" + name->data + "'");
            }
            inst->attrs().set(TValue::object(name), value);
            return;
        }
        case ObjType::Class:
            if (name == names.__dict__) {
                raise(b.AttributeError, "attribute '__dict__' of 'type' objects is not writable");
            }
            if (obj.as<Class>()->is_builtin) {
                raise(b.TypeError, "cannot set '" + name->data + "' attribute of immutable type '" +
                                       obj.as<Class>()->name + "'");
            }
            if (Class* meta = obj.as<Class>()->subclass) {
                // the data descriptors of a user metaclass
                if (TValue* attr = meta_lookup(meta, name)) {
                    TValue set;
                    if (descriptor_method(*this, *attr, names.__set__, set)) {
                        call(set, {obj, value});
                        return;
                    }
                    if (attr->is<Property>()) {
                        TValue setter = attr->as<Property>()->fset;
                        if (setter.is_none()) {
                            raise(b.AttributeError,
                                  "property '" + name->data + "' of '" + meta->name + "' object has no setter");
                        }
                        call(setter, {obj, value});
                        return;
                    }
                }
            }
            if (name->data == "__abstractmethods__") {
                obj.as<Class>()->is_abstract = truthy(value);
            }
            if (name->data == "__bases__") {
                set_bases(obj.as<Class>(), value);
                return;
            }
            if (name == names.__name__ || name->data == "__qualname__") {
                Class* cls = obj.as<Class>();
                if (!value.is<String>()) {
                    raise(b.TypeError, "can only assign string to " + cls->name + "." + name->data + ", not '" +
                                           type_name(value) + "'");
                }
                if (cls->qualname.empty()) {
                    cls->qualname = cls->name;
                }
                (name == names.__name__ ? cls->name : cls->qualname) = value.as<String>()->data;
                return;
            }
            obj.as<Class>()->dict.set(TValue::object(name), value);
            class_hook_assigned(name);
            return;
        case ObjType::Module: obj.as<Module>()->globals->table.set(TValue::object(name), value); return;
        case ObjType::Closure: set_function_attr(obj.as<Closure>(), name, value, false); return;
        case ObjType::Generator:
            if (name == names.__name__ || name->data == "__qualname__") {
                set_generator_name(obj.as<Generator>(), name, value);
                return;
            }
            break;
        case ObjType::DictView:
            if (name->data == "mapping") {
                raise(b.AttributeError, "attribute 'mapping' of '" + type_name(obj) + "' objects is not writable");
            }
            break;
        case ObjType::Traceback:
            if (name->data == "tb_next") {
                if (!value.is_none() && !value.is<Traceback>()) {
                    raise(b.TypeError, "expected traceback object, got '" + type_name(value) + "'");
                }
                for (TValue t = value; t.is<Traceback>(); t = t.as<Traceback>()->next) {
                    if (t.as<Traceback>() == obj.as<Traceback>()) {
                        raise(b.ValueError, "traceback loop detected");
                    }
                }
                obj.as<Traceback>()->next = value;
                return;
            }
            if (name->data == "tb_frame") {
                raise(b.AttributeError, "readonly attribute");
            }
            if (name->data == "tb_lineno" || name->data == "tb_lasti") {
                raise(b.AttributeError, "attribute '" + name->data + "' of 'traceback' objects is not writable");
            }
            break;
        default: break;
        }
        // self.x = ... on an instance of a user subclass of a builtin type
        if (obj.o->subclass != nullptr) {
            if (TValue* attr = lookup(obj.o->subclass, name); attr != nullptr && attr->is<Member>()) {
                member_set(attr->as<Member>(), obj, value);
                return;
            }
            if (TValue* attr = lookup(obj.o->subclass, name); attr != nullptr && attr->is<Property>()) {
                TValue setter = attr->as<Property>()->fset;
                if (setter.is_none()) {
                    if (obj.o->subclass->is_builtin) {
                        raise(b.AttributeError, "readonly attribute");
                    }
                    raise(b.AttributeError, "property '" + name->data + "' of '" +
                                                obj.o->subclass->name + "' object has no setter");
                }
                call(setter, {obj, value});
                return;
            }
            if (obj.o->subclass->is_builtin) {
                // sys.version_info, sys.flags...: no instance dict
                raise(b.AttributeError, "'" + class_path(*this, obj.o->subclass) +
                                            "' object has no attribute '" + name->data + "'");
            }
            if (!obj.o->subclass->has_dict) {
                raise(b.AttributeError,
                      "'" + obj.o->subclass->name + "' object has no attribute '" + name->data + "'");
            }
            if (obj.o->subclass_attrs == nullptr) {
                obj.o->subclass_attrs = new_dict();
            }
            obj.o->subclass_attrs->table.set(TValue::object(name), value);
            return;
        }
    }
    raise(b.AttributeError,
          "'" + type_name(obj) + "' object has no attribute '" + name->data + "'");
}

void VM::generic_delattr(TValue obj, String* name) {
    bool removed = false;
    if (obj.is<Instance>()) {
        Instance* inst = obj.as<Instance>();
        if (TValue* attr = lookup(inst->cls, name)) {
            TValue del;
            if (descriptor_method(*this, *attr, names.__delete__, del)) {
                call(del, {obj});
                return;
            }
            if (attr->is<Property>() && !attr->as<Property>()->fdel.is_none()) {
                call(attr->as<Property>()->fdel, {obj});
                return;
            }
            if (attr->is<Member>()) {
                member_set(attr->as<Member>(), obj, TValue::undef());
                return;
            }
        }
        removed = inst->attrs().erase(TValue::object(name));
    } else if (obj.is<Class>()) {
        Class*             cls = obj.as<Class>();
        std::string const& n   = name->data;
        if (cls->subclass != nullptr) {
            // the data descriptors of a user metaclass
            if (TValue* attr = meta_lookup(cls->subclass, name)) {
                TValue del;
                if (descriptor_method(*this, *attr, names.__delete__, del)) {
                    call(del, {obj});
                    return;
                }
                if (attr->is<Property>()) {
                    if (attr->as<Property>()->fdel.is_none()) {
                        raise(b.AttributeError, "property '" + n + "' of '" + cls->subclass->name +
                                                    "' object has no deleter");
                    }
                    call(attr->as<Property>()->fdel, {obj});
                    return;
                }
            }
        }
        if (name == names.__dict__ || n == "__mro__") {
            raise(b.AttributeError, "attribute '" + n + "' of 'type' objects is not writable");
        }
        if (cls->is_builtin) {
            raise(b.TypeError, "cannot set '" + n + "' attribute of immutable type '" + cls->name + "'");
        }
        // the special attributes of a class cannot be deleted (python: type's getset descriptors)
        if (name == names.__name__ || name == names.__doc__ || n == "__qualname__" || n == "__module__" ||
            n == "__bases__") {
            raise(b.TypeError, "cannot delete '" + n + "' attribute of immutable type '" + cls->name + "'");
        }
        removed = cls->dict.erase(TValue::object(name));
        if (removed && n == "__abstractmethods__") {
            cls->is_abstract = false;
        }
        if (removed) {
            class_hook_assigned(name);
        }
    } else if (obj.is<Module>()) {
        removed = obj.as<Module>()->globals->table.erase(TValue::object(name));
    } else if (obj.is<Closure>()) {
        removed = set_function_attr(obj.as<Closure>(), name, TValue::undef(), true);
    } else if (obj.is<Generator>() && (name == names.__name__ || name->data == "__qualname__")) {
        set_generator_name(obj.as<Generator>(), name, TValue::undef());
    } else if (obj.is_obj() && obj.o->subclass != nullptr) {
        // an instance of a user subclass of a builtin type
        if (TValue* attr = lookup(obj.o->subclass, name); attr != nullptr && attr->is<Member>()) {
            member_set(attr->as<Member>(), obj, TValue::undef());
            return;
        }
        removed = obj.o->subclass_attrs != nullptr && obj.o->subclass_attrs->table.erase(TValue::object(name));
    }
    if (!removed) {
        raise(b.AttributeError, "'" + type_name(obj) + "' object has no attribute '" + name->data + "'");
    }
}

// =============================================================================
// Items
// =============================================================================

int64_t to_index(VM& vm, TValue key, const char* what) {
    key = vm.plain(key);  // class I(int)
    if (key.is_integral()) {
        return key.as_int();
    }
    if (key.is<Long>()) {
        vm.raise(vm.b.IndexError, "cannot fit 'int' into an index-sized integer");
    }
    TValue method;
    if (vm.special(key, vm.names.__index__, method)) {
        return vm.call(method, {}).as_int();
    }
    vm.raise(vm.b.TypeError,
             std::string(what) + " indices must be integers or slices, not " + vm.type_name(key));
}

static int64_t normalize_index(VM& vm, int64_t index, int64_t size, const char* what) {
    if (index < 0) {
        index += size;
    }
    if (index < 0 || index >= size) {
        vm.raise(vm.b.IndexError, std::string(what) + " index out of range");
    }
    return index;
}

// python's PySlice_AdjustIndices
void slice_indices(VM& vm, Slice* s, int64_t length, int64_t& start, int64_t& stop, int64_t& step) {
    step = s->step.is_none() ? 1 : to_index(vm, s->step, "slice");
    if (step == 0) {
        vm.raise(vm.b.ValueError, "slice step cannot be zero");
    }

    int64_t lower = step < 0 ? -1 : 0;
    int64_t upper = step < 0 ? length - 1 : length;

    auto adjust = [&](TValue v, int64_t def) {
        if (v.is_none()) {
            return def;
        }
        int64_t x = to_index(vm, v, "slice");
        if (x < 0) {
            x += length;
            if (x < lower) {
                x = lower;
            }
        } else if (x > upper) {
            x = upper;
        }
        return x;
    };

    start = adjust(s->start, step < 0 ? upper : lower);
    stop  = adjust(s->stop, step < 0 ? lower : upper);
}

static std::vector<int64_t> slice_positions(VM& vm, Slice* s, int64_t length) {
    int64_t start, stop, step;
    slice_indices(vm, s, length, start, stop, step);

    std::vector<int64_t> out;
    if (step > 0) {
        for (int64_t i = start; i < stop; i += step) {
            out.push_back(i);
        }
    } else {
        for (int64_t i = start; i > stop; i += step) {
            out.push_back(i);
        }
    }
    return out;
}

static std::vector<TValue> slice_items(VM& vm, std::vector<TValue> const& items, Slice* s) {
    std::vector<TValue> out;
    for (int64_t i: slice_positions(vm, s, int64_t(items.size()))) {
        out.push_back(items[std::size_t(i)]);
    }
    return out;
}

// PyNumber_Index as an arbitrary precision int, `error` + type name is the TypeError
static BigInt big_index(VM& vm, TValue key, std::string const& error) {
    key = vm.plain(key);
    if (key.is_integral() || key.is<Long>()) {
        return to_big(key);
    }
    TValue method;
    if (!key.is_number() && vm.special(key, vm.names.__index__, method)) {
        TValue r = vm.plain(vm.call(method, {}));
        if (r.is_integral() || r.is<Long>()) {
            return to_big(r);
        }
        vm.raise(vm.b.TypeError, "__index__ returned non-int (type " + vm.type_name(r) + ")");
    }
    vm.raise(vm.b.TypeError, error + vm.type_name(key));
}

// slice_indices for a length that may not fit int64 (_PySlice_GetLongIndices)
static void big_slice_indices(VM& vm, Slice* s, BigInt const& length, BigInt& start, BigInt& stop, BigInt& step) {
    const char* error = "slice indices must be integers or None or have an __index__ method";
    auto        index = [&](TValue v) {
        v = vm.plain(v);
        if (v.is_integral() || v.is<Long>()) {
            return to_big(v);
        }
        TValue method;
        if (!v.is_number() && vm.special(v, vm.names.__index__, method)) {
            return big_index(vm, v, error);
        }
        vm.raise(vm.b.TypeError, error);
    };
    step = s->step.is_none() ? BigInt(1) : index(s->step);
    if (step.is_zero()) {
        vm.raise(vm.b.ValueError, "slice step cannot be zero");
    }
    bool   back  = step.negative();
    BigInt lower = back ? BigInt(-1) : BigInt(0);
    BigInt upper = back ? length - BigInt(1) : length;

    auto adjust = [&](TValue v, BigInt const& def) {
        if (v.is_none()) {
            return def;
        }
        BigInt x = index(v);
        if (x.negative()) {
            x = x + length;
            if (x < lower) {
                x = lower;
            }
        } else if (upper < x) {
            x = upper;
        }
        return x;
    };
    start = adjust(s->start, back ? upper : lower);
    stop  = adjust(s->stop, back ? lower : upper);
}

TValue VM::getitem(TValue obj, TValue key) {
    TValue user;
    if (user_special(obj, names.__getitem__, user)) {
        return call(user, {key});
    }
    // dict subclasses: __missing__(key) for the missing keys
    if (obj.is<Dict>() && obj.o->subclass != nullptr && obj.as<Dict>()->table.find(key) == nullptr &&
        user_special(obj, intern("__missing__"), user)) {
        return call(user, {key});
    }
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::List: {
            auto& items = obj.as<List>()->items;
            if (key.is<Slice>()) {
                return TValue::object(new_list(slice_items(*this, items, key.as<Slice>())));
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "list"), int64_t(items.size()), "list");
            return items[std::size_t(i)];
        }
        case ObjType::Tuple: {
            auto& items = obj.as<Tuple>()->items;
            if (key.is<Slice>()) {
                return TValue::object(new_tuple(slice_items(*this, items, key.as<Slice>())));
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "tuple"), int64_t(items.size()), "tuple");
            return items[std::size_t(i)];
        }
        case ObjType::String: {
            String* s = obj.as<String>();
            if (key.is<Slice>()) {
                if (s->ascii) {
                    std::string out;
                    for (int64_t i: slice_positions(*this, key.as<Slice>(), s->length)) {
                        out += s->data[std::size_t(i)];
                    }
                    return str(out);
                }
                auto        chars = utf8_chars(s->data);
                std::string out;
                for (int64_t i: slice_positions(*this, key.as<Slice>(), int64_t(chars.size()))) {
                    out += chars[std::size_t(i)];
                }
                return str(out);
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "string"), s->length, "string");
            if (s->ascii) {
                return str(std::string_view(s->data).substr(std::size_t(i), 1));
            }
            return str(utf8_chars(s->data)[std::size_t(i)]);
        }
        case ObjType::ByteArray:
        case ObjType::MemoryView: return buffer_getitem(*this, obj, key);
        case ObjType::Bytes: {
            std::string const& data = obj.as<Bytes>()->data;
            if (key.is<Slice>()) {
                std::string out;
                for (int64_t i: slice_positions(*this, key.as<Slice>(), int64_t(data.size()))) {
                    out += data[std::size_t(i)];
                }
                return new_bytes(std::move(out));
            }
            int64_t i = to_index(*this, key, "byte");
            if (i < 0) {
                i += int64_t(data.size());
            }
            if (i < 0 || i >= int64_t(data.size())) {
                raise(b.IndexError, "index out of range");
            }
            return TValue::integer((unsigned char)(data[std::size_t(i)]));
        }
        case ObjType::MappingProxy:
        case ObjType::Dict: {
            HashTable& table = obj.is<Dict>() ? obj.as<Dict>()->table : obj.as<MappingProxy>()->table();
            if (TValue* v = table.find(key)) {
                return *v;
            }
            TValue exc = make_exception(b.KeyError, "");
            set_exc_args(exc, {key});
            raise_value(exc);
        }
        case ObjType::Range: {
            Range* r = obj.as<Range>();
            if (key.is<Slice>()) {
                BigRange v = range_values(r);
                BigInt   start, stop, step;
                big_slice_indices(*this, key.as<Slice>(), v.length, start, stop, step);
                return TValue::object(new_range(v.start + start * v.step, v.start + stop * v.step, v.step * step));
            }
            TValue plain_key = plain(key);
            if (!r->big && plain_key.is_integral()) {
                int64_t i = normalize_index(*this, plain_key.as_int(), r->length(), "range object");
                return TValue::integer(r->start + i * r->step);
            }
            BigInt   i = big_index(*this, key, "range indices must be integers or slices, not ");
            BigRange v = range_values(r);
            if (i.negative()) {
                i = i + v.length;
            }
            if (i.negative() || !(i < v.length)) {
                raise(b.IndexError, "range object index out of range");
            }
            return make_int(v.start + i * v.step);
        }
        case ObjType::Instance: {
            TValue method;
            if (special(obj, names.__getitem__, method)) {
                return call(method, {key});
            }
            break;
        }
        // list[int], C[int]: __class_getitem__ (an implicit classmethod), type[int]
        case ObjType::Class: {
            Class* cls = obj.as<Class>();
            if (cls == b.type) {
                return new_generic_alias(obj, key);
            }
            String* name = intern("__class_getitem__");
            TValue  method;
            if (lookup(cls, name) != nullptr && try_getattr(obj, name, method)) {
                return call(method, {key});
            }
            raise(b.TypeError, "type '" + cls->name + "' is not subscriptable");
        }
        default: break;
        }
    }
    raise(b.TypeError, "'" + type_name(obj) + "' object is not subscriptable");
}

void VM::setitem(TValue obj, TValue key, TValue value) {
    TValue user;
    if (user_special(obj, names.__setitem__, user)) {
        call(user, {key, value});
        return;
    }
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::List: {
            auto& items = obj.as<List>()->items;
            if (key.is<Slice>()) {
                std::vector<TValue> values = to_vector(value);
                Slice*              s      = key.as<Slice>();
                int64_t             start, stop, step;
                slice_indices(*this, s, int64_t(items.size()), start, stop, step);

                if (step == 1) {
                    if (stop < start) {
                        stop = start;
                    }
                    items.erase(items.begin() + start, items.begin() + stop);
                    items.insert(items.begin() + start, values.begin(), values.end());
                    return;
                }
                std::vector<int64_t> positions = slice_positions(*this, s, int64_t(items.size()));
                if (positions.size() != values.size()) {
                    raise(b.ValueError,
                          "attempt to assign sequence of size " + std::to_string(values.size()) +
                              " to extended slice of size " + std::to_string(positions.size()));
                }
                for (std::size_t i = 0; i < positions.size(); i++) {
                    items[std::size_t(positions[i])] = values[i];
                }
                return;
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "list"), int64_t(items.size()), "list assignment");
            items[std::size_t(i)] = value;
            return;
        }
        case ObjType::Dict: obj.as<Dict>()->table.set(key, value); return;
        case ObjType::ByteArray:
        case ObjType::MemoryView: buffer_setitem(*this, obj, key, value); return;
        case ObjType::Instance: {
            TValue method;
            if (special(obj, names.__setitem__, method)) {
                call(method, {key, value});
                return;
            }
            break;
        }
        default: break;
        }
    }
    raise(b.TypeError, "'" + type_name(obj) + "' object does not support item assignment");
}

void VM::delitem(TValue obj, TValue key) {
    TValue user;
    if (user_special(obj, names.__delitem__, user)) {
        call(user, {key});
        return;
    }
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::List: {
            auto& items = obj.as<List>()->items;
            if (key.is<Slice>()) {
                std::vector<int64_t> positions = slice_positions(*this, key.as<Slice>(), int64_t(items.size()));
                std::sort(positions.begin(), positions.end());
                for (auto it = positions.rbegin(); it != positions.rend(); ++it) {
                    items.erase(items.begin() + *it);
                }
                return;
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "list"), int64_t(items.size()), "list assignment");
            items.erase(items.begin() + i);
            return;
        }
        case ObjType::ByteArray:
        case ObjType::MemoryView: buffer_delitem(*this, obj, key); return;
        case ObjType::Dict:
            if (!obj.as<Dict>()->table.erase(key)) {
                TValue exc = make_exception(b.KeyError, "");
                set_exc_args(exc, {key});
                raise_value(exc);
            }
            return;
        case ObjType::Instance: {
            TValue method;
            if (special(obj, names.__delitem__, method)) {
                call(method, {key});
                return;
            }
            break;
        }
        default: break;
        }
    }
    raise(b.TypeError, "'" + type_name(obj) + "' object does not support item deletion");
}

int64_t VM::len(TValue v) {
    TValue user;
    if (user_special(v, names.__len__, user)) {
        return call(user, {}).as_int();
    }
    if (v.is_obj()) {
        switch (v.o->kind) {
        case ObjType::String: return v.as<String>()->length;
        case ObjType::Bytes: return int64_t(v.as<Bytes>()->data.size());
        case ObjType::ByteArray:
        case ObjType::MemoryView: return buffer_len(*this, v);
        case ObjType::List: return int64_t(v.as<List>()->items.size());
        case ObjType::Tuple: return int64_t(v.as<Tuple>()->items.size());
        case ObjType::Dict: return int64_t(v.as<Dict>()->table.size());
        case ObjType::Set: return int64_t(v.as<Set>()->table.size());
        case ObjType::DictView: return int64_t(v.as<DictView>()->dict->table.size());
        case ObjType::MappingProxy: return int64_t(v.as<MappingProxy>()->table().size());
        case ObjType::Range: {
            Range* r = v.as<Range>();
            if (!r->big) {
                return r->length();
            }
            if (!r->big->length.fits_int64()) {
                raise(b.OverflowError, "Python int too large to convert to C ssize_t");
            }
            return r->big->length.to_int64();
        }
        case ObjType::Instance: {
            TValue method;
            if (special(v, names.__len__, method)) {
                return call(method, {}).as_int();
            }
            break;
        }
        default: break;
        }
    }
    raise(b.TypeError, "object of type '" + type_name(v) + "' has no len()");
}

// =============================================================================
// Iteration
// =============================================================================

TValue VM::iter(TValue v) {
    TValue user;
    if (user_special(v, names.__iter__, user)) {
        return call(user, {});
    }
    if (v.is_obj()) {
        switch (v.o->kind) {
        case ObjType::MemoryView: {
            buffer::MemoryView const& view = v.as<MemoryView>()->view;
            if (view.released()) {
                raise(b.ValueError, "operation forbidden on released memoryview object");
            }
            if (view.ndim() == 0) {
                raise(b.TypeError, "invalid indexing of 0-dim memory");
            }
            if (view.ndim() > 1) {
                raise(b.NotImplementedError, "multi-dimensional sub-views are not implemented");
            }
            [[fallthrough]];
        }
        case ObjType::List:
        case ObjType::Tuple:
        case ObjType::Bytes:
        case ObjType::ByteArray:
        case ObjType::String: {
            Iterator* it  = alloc<Iterator>();
            it->iter_kind = IterKind::Seq;
            it->source    = v;
            return TValue::object(it);
        }
        case ObjType::Range: {
            Range*    r   = v.as<Range>();
            Iterator* it  = alloc<Iterator>();
            if (r->big) {
                it->iter_kind = IterKind::LongRange;
                it->subs      = {make_int(r->big->start), make_int(r->big->step), make_int(r->big->length)};
                return TValue::object(it);
            }
            it->iter_kind = IterKind::Range;
            it->index     = r->start;
            it->stop      = r->stop;
            it->step      = r->step;
            return TValue::object(it);
        }
        case ObjType::Dict:
        case ObjType::Set: {
            Iterator* it  = alloc<Iterator>();
            it->iter_kind = IterKind::Table;
            it->source    = v;
            it->stop      = int64_t(v.is<Dict>() ? v.as<Dict>()->table.size() : v.as<Set>()->table.size());
            it->step      = 0;  // keys
            return TValue::object(it);
        }
        case ObjType::MappingProxy: {
            Iterator* it  = alloc<Iterator>();
            it->iter_kind = IterKind::Table;
            it->stop      = int64_t(v.as<MappingProxy>()->table().size());
            it->source    = v.as<MappingProxy>()->source();
            it->step      = 0;  // keys
            return TValue::object(it);
        }
        case ObjType::DictView: {
            Iterator* it  = alloc<Iterator>();
            it->iter_kind = IterKind::Table;
            it->stop      = int64_t(v.as<DictView>()->dict->table.size());
            it->source    = TValue::object(v.as<DictView>()->dict);
            it->step      = v.as<DictView>()->mode;
            return TValue::object(it);
        }
        case ObjType::Iterator: return v;
        case ObjType::Generator:
            if (v.as<Generator>()->gen_kind == GenKind::Generator) {
                return v;
            }
            break;
        case ObjType::Instance: {
            TValue method;
            if (special(v, names.__iter__, method)) {
                return call(method, {});
            }
            if (special(v, names.__getitem__, method)) {
                // old style sequence protocol
                Iterator* it  = alloc<Iterator>();
                it->iter_kind = IterKind::Seq;
                it->source    = v;
                return TValue::object(it);
            }
            break;
        }
        default: break;
        }
    }
    raise(b.TypeError, "'" + type_name(v) + "' object is not iterable");
}

bool VM::next(TValue itv, TValue& out) {
    // an instance of a user subclass of enumerate / zip / map / filter / reversed: its __next__
    if (itv.is_obj() && itv.o->subclass != nullptr && itv.is<Iterator>()) {
        TValue method;
        if (user_special(itv, names.__next__, method)) {
            try {
                out = call(method, {});
                return true;
            } catch (ScriptError& err) {
                if (isinstance(err.exception, b.StopIteration)) {
                    return false;
                }
                throw;
            }
        }
    }
    if (itv.is<Iterator>()) {
        Iterator* it = itv.as<Iterator>();
        switch (it->iter_kind) {
        case IterKind::Seq: {
            // exhausted (step 0): it stays exhausted when the sequence grows, like CPython
            TValue src = it->source;
            if (it->step == 0) {
                return false;
            }
            if (src.is<List>()) {
                auto& items = src.as<List>()->items;
                if (it->index >= int64_t(items.size())) {
                    it->step = 0;
                    return false;
                }
                out = items[std::size_t(it->index++)];
                return true;
            }
            if (src.is<Tuple>()) {
                auto& items = src.as<Tuple>()->items;
                if (it->index >= int64_t(items.size())) {
                    it->step = 0;
                    return false;
                }
                out = items[std::size_t(it->index++)];
                return true;
            }
            if (src.is<Bytes>()) {
                std::string const& data = src.as<Bytes>()->data;
                if (it->index >= int64_t(data.size())) {
                    it->step = 0;
                    return false;
                }
                out = TValue::integer((unsigned char)(data[std::size_t(it->index++)]));
                return true;
            }
            if (src.is<ByteArray>() || src.is<MemoryView>()) {
                return buffer_next(*this, it, out);
            }
            if (src.is<String>()) {
                // index is a byte offset
                std::string const& s = src.as<String>()->data;
                if (it->index >= int64_t(s.size())) {
                    it->step = 0;
                    return false;
                }
                std::size_t n = std::min<std::size_t>(utf8_char_size(s[std::size_t(it->index)]),
                                                      s.size() - std::size_t(it->index));
                out           = str(std::string_view(s).substr(std::size_t(it->index), n));
                it->index += int64_t(n);
                return true;
            }
            if (src.is<Instance>()) {
                try {
                    out = getitem(src, TValue::integer(it->index++));
                    return true;
                } catch (ScriptError& err) {
                    if (isinstance(err.exception, b.IndexError) || isinstance(err.exception, b.StopIteration)) {
                        it->step = 0;
                        return false;
                    }
                    throw;
                }
            }
            return false;
        }
        case IterKind::Range: {
            if (it->step > 0 ? it->index >= it->stop : it->index <= it->stop) {
                return false;
            }
            out = TValue::integer(it->index);
            it->index += it->step;
            return true;
        }
        case IterKind::Table:
        case IterKind::TableReversed: {
            HashTable& table = it->source.is<Dict>()    ? it->source.as<Dict>()->table
                               : it->source.is<Class>() ? it->source.as<Class>()->dict
                                                        : it->source.as<Set>()->table;
            bool reversed = it->iter_kind == IterKind::TableReversed;
            // the size when the iterator was created
            if (it->stop != int64_t(table.size())) {
                it->stop = int64_t(table.size());  // raised once, like CPython
                raise(b.RuntimeError, !it->source.is<Set>() ? "dictionary changed size during iteration"
                                                            : "Set changed size during iteration");
            }
            if (reversed) {
                // the entries may have been compacted since (same size, other keys)
                it->index = std::min(it->index, int64_t(table.entries.size()) - 1);
                while (it->index >= 0 && !table.entries[std::size_t(it->index)].alive) {
                    it->index -= 1;
                }
                if (it->index < 0) {
                    return false;
                }
                auto& e = table.entries[std::size_t(it->index--)];
                switch (it->step) {
                case 0: out = e.key; break;
                case 1: out = e.value; break;
                default: out = TValue::object(new_tuple({e.key, e.value}));
                }
                return true;
            }
            while (it->index < int64_t(table.entries.size()) && !table.entries[std::size_t(it->index)].alive) {
                it->index += 1;
            }
            if (it->index >= int64_t(table.entries.size())) {
                return false;
            }
            auto& e = table.entries[std::size_t(it->index++)];
            switch (it->step) {
            case 0: out = e.key; break;
            case 1: out = e.value; break;
            default: out = TValue::object(new_tuple({e.key, e.value}));
            }
            return true;
        }
        case IterKind::Enumerate: {
            TValue v;
            if (!next(it->subs[0], v)) {
                return false;
            }
            out = TValue::object(new_tuple({TValue::integer(it->index++), v}));
            return true;
        }
        case IterKind::Zip: {
            if (it->subs.empty()) {
                return false;
            }
            std::vector<TValue> items;
            PinVector           pin(*this, items);  // the next sub may collect
            items.reserve(it->subs.size());
            for (std::size_t i = 0; i < it->subs.size(); i++) {
                TValue v;
                if (!next(it->subs[i], v)) {
                    if (it->stop == 0) {
                        return false;
                    }
                    // zip(strict=True): python's messages
                    auto plural = [](std::size_t n) {
                        return n == 1 ? std::string("argument 1") : "arguments 1-" + std::to_string(n);
                    };
                    if (i > 0) {
                        raise(b.ValueError, "zip() argument " + std::to_string(i + 1) + " is shorter than " +
                                                plural(i));
                    }
                    for (std::size_t j = 1; j < it->subs.size(); j++) {
                        if (next(it->subs[j], v)) {
                            raise(b.ValueError, "zip() argument " + std::to_string(j + 1) + " is longer than " +
                                                    plural(j));
                        }
                    }
                    return false;
                }
                items.push_back(v);
            }
            out = TValue::object(new_tuple(std::move(items)));
            return true;
        }
        case IterKind::Map: {
            std::vector<TValue> items;
            PinVector           pin(*this, items);  // the next sub and fn may collect
            items.reserve(it->subs.size());
            for (TValue& sub: it->subs) {
                TValue v;
                if (!next(sub, v)) {
                    return false;
                }
                items.push_back(v);
            }
            CallArgs args;
            args.pos  = items.data();
            args.npos = int(items.size());
            out       = call_rooted(it->fn, args);
            return true;
        }
        case IterKind::Filter: {
            TValue v;
            while (next(it->subs[0], v)) {
                bool keep = it->fn.is_none() ? truthy(v) : truthy(call_rooted(it->fn, {v}));
                if (keep) {
                    out = v;
                    return true;
                }
            }
            return false;
        }
        case IterKind::Reversed: {
            if (it->index < 0) {
                return false;
            }
            out = getitem(it->source, TValue::integer(it->index--));
            return true;
        }
        case IterKind::LongRange: {
            // subs: next value, step, remaining count
            BigInt remaining = to_big(it->subs[2]);
            if (remaining.is_zero()) {
                return false;
            }
            out         = it->subs[0];
            it->subs[0] = make_int(to_big(out) + to_big(it->subs[1]));
            it->subs[2] = make_int(remaining - BigInt(1));
            return true;
        }
        case IterKind::CoroWrapper:
        case IterKind::ASend:
        case IterKind::AThrow:
        case IterKind::ANext: return awaitable_send(*this, it, TValue::none(), TValue::undef(), nullptr, out);
        case IterKind::Callable: {
            TValue v = call(it->fn, {});
            if (equal(v, it->source)) {
                return false;
            }
            out = v;
            return true;
        }
        }
        return false;
    }

    if (itv.is<Generator>() && itv.as<Generator>()->gen_kind == GenKind::Generator) {
        return resume(itv.as<Generator>(), TValue::none(), out);
    }

    if (itv.is<Instance>()) {
        TValue method;
        if (special(itv, names.__next__, method)) {
            try {
                out = call(method, {});
                return true;
            } catch (ScriptError& err) {
                if (isinstance(err.exception, b.StopIteration)) {
                    return false;
                }
                throw;
            }
        }
    }
    raise(b.TypeError, "'" + type_name(itv) + "' object is not an iterator");
}

Set* VM::to_set(TValue iterable) {
    Set* out = new_set();
    Pin  pin(*this, {TValue::object(out)});  // a user __hash__ may collect (DunderGC)
    update_set(out, iterable);
    return out;
}

// the live keys of a set and their hashes (a user __eq__ / __hash__ may change the set)
static void set_keys(HashTable const& t, std::vector<TValue>& keys, std::vector<int64_t>& hashes) {
    for (std::size_t j = 0; j < t.entries.size(); j++) {
        if (t.entries[j].alive) {
            keys.push_back(t.entries[j].key);
            hashes.push_back(t.hashes[j]);
        }
    }
}

static bool is_exact_dict(TValue v) { return v.is<Dict>() && v.o->subclass == nullptr; }

Set* VM::copy_set(Set* so) {
    Set* out    = new_set();
    out->frozen = so->frozen;
    out->table.set_merge(so->table);
    return out;
}

void VM::update_set(Set* so, TValue other) {
    if (other.is<Set>()) {
        so->table.set_merge(other.as<Set>()->table);
        return;
    }
    std::vector<TValue> items;
    PinVector           pin(*this, items);
    if (is_exact_dict(other)) {
        HashTable const& d = other.as<Dict>()->table;
        so->table.set_reserve(d.size());
        for (auto const& e: d.entries) {
            if (e.alive) {
                items.push_back(e.key);
            }
        }
    } else {
        items = to_vector(other);
    }
    for (TValue const& v: items) {
        step();  // set.update(generator): no safe point between the items
        so->table.set_add(v, int64_t(hash(v)), TValue::none());
    }
}

Set* VM::intersect_sets(Set* so, TValue other) {
    if (other.is<Set>() && other.as<Set>() == so) {
        return copy_set(so);
    }
    Set* result    = new_set();
    result->frozen = so->frozen;
    Pin pin(*this, {TValue::object(result)});
    std::vector<TValue>  keys;
    std::vector<int64_t> hashes;
    PinVector            pin_keys(*this, keys);
    if (other.is<Set>()) {
        // the keys of the smaller set found in the larger one
        Set* big   = so;
        Set* small = other.as<Set>();
        if (small->table.size() > big->table.size()) {
            std::swap(big, small);
        }
        Pin pin_sets(*this, {TValue::object(big), TValue::object(small)});
        set_keys(small->table, keys, hashes);
        for (std::size_t i = 0; i < keys.size(); i++) {
            if (big->table.set_lookup(keys[i], hashes[i]) >= 0) {
                result->table.set_add(keys[i], hashes[i], TValue::none());
            }
        }
        return result;
    }
    keys = to_vector(other);
    for (TValue const& key: keys) {
        int64_t h = int64_t(hash(key));
        if (so->table.set_lookup(key, h) >= 0) {
            result->table.set_add(key, h, TValue::none());
            if (result->table.size() >= so->table.size()) {
                break;
            }
        }
    }
    return result;
}

void VM::subtract_from_set(Set* so, TValue other) {
    if (other.is<Set>() && other.as<Set>() == so) {
        so->table.clear();
        return;
    }
    std::vector<TValue>  keys;
    std::vector<int64_t> hashes;
    PinVector            pin_keys(*this, keys);
    if (other.is<Set>()) {
        Set* source = other.as<Set>();
        // much larger: its intersection with the set
        if ((source->table.size() >> 3) > so->table.size()) {
            source = intersect_sets(so, other);
        }
        set_keys(source->table, keys, hashes);
        for (std::size_t i = 0; i < keys.size(); i++) {
            so->table.set_discard(keys[i], hashes[i]);
        }
    } else {
        keys = to_vector(other);
        for (TValue const& key: keys) {
            so->table.set_discard(key, int64_t(hash(key)));
        }
    }
    // more than a quarter of dummies: resized away
    HashTable& t = so->table;
    if (t.fill - t.size() > (t.set_slots() - 1) / 4) {
        t.set_resize(t.size() > 50000 ? t.size() * 2 : t.size() * 4);
    }
}

Set* VM::subtract_sets(Set* so, TValue other) {
    std::size_t other_size = 0;
    if (other.is<Set>()) {
        other_size = other.as<Set>()->table.size();
    } else if (is_exact_dict(other)) {
        other_size = other.as<Dict>()->table.size();
    }
    if ((!other.is<Set>() && !is_exact_dict(other)) || (so->table.size() >> 2) > other_size) {
        Set* result = copy_set(so);
        Pin  pin(*this, {TValue::object(result)});
        subtract_from_set(result, other);
        return result;
    }
    Set* result    = new_set();
    result->frozen = so->frozen;
    Pin                  pin(*this, {TValue::object(result)});
    std::vector<TValue>  keys;
    std::vector<int64_t> hashes;
    PinVector            pin_keys(*this, keys);
    set_keys(so->table, keys, hashes);
    for (std::size_t i = 0; i < keys.size(); i++) {
        bool found = other.is<Set>() ? other.as<Set>()->table.set_lookup(keys[i], hashes[i]) >= 0
                                     : other.as<Dict>()->table.find(keys[i]) != nullptr;
        if (!found) {
            result->table.set_add(keys[i], hashes[i], TValue::none());
        }
    }
    return result;
}

void VM::xor_into_set(Set* so, TValue other) {
    if (other.is<Set>() && other.as<Set>() == so) {
        so->table.clear();
        return;
    }
    std::vector<TValue>  keys;
    std::vector<int64_t> hashes;
    PinVector            pin_keys(*this, keys);
    Pin                  pin(*this, {other});
    if (is_exact_dict(other)) {
        for (auto const& e: other.as<Dict>()->table.entries) {
            if (e.alive) {
                keys.push_back(e.key);
                hashes.push_back(int64_t(hash(e.key)));
            }
        }
    } else {
        if (!other.is<Set>()) {
            Set* items    = new_set();
            items->frozen = so->frozen;
            pin.add(TValue::object(items));
            update_set(items, other);
            other = TValue::object(items);
        }
        set_keys(other.as<Set>()->table, keys, hashes);
    }
    for (std::size_t i = 0; i < keys.size(); i++) {
        if (!so->table.set_discard(keys[i], hashes[i])) {
            so->table.set_add(keys[i], hashes[i], TValue::none());
        }
    }
}

Set* VM::xor_sets(Set* so, TValue other) {
    Set* result    = new_set();
    result->frozen = so->frozen;
    Pin pin(*this, {TValue::object(result)});
    update_set(result, other);
    xor_into_set(result, TValue::object(so));
    return result;
}

std::vector<TValue> VM::to_vector(TValue iterable) {
    if (iterable.is<List>()) {
        return iterable.as<List>()->items;
    }
    if (iterable.is<Tuple>()) {
        return iterable.as<Tuple>()->items;
    }
    // next() may collect: the iterator (iter() may make it) and the items are pinned
    std::vector<TValue> out;
    PinVector           pin(*this, out);
    Pin                 pin_it(*this, {iter(iterable)});
    TValue              v;
    while (next(pin_it[0], v)) {
        step();  // the natives that build a container from an iterable do not return to a safe
                 // point (VM::step): a generator of 10 ** 9 items is bounded by the budget
        out.push_back(v);
    }
    return out;
}

// =============================================================================
// Exceptions
// =============================================================================

TValue VM::make_exception(Class* cls, std::string const& message) {
    Instance* exc = alloc<Instance>();
    exc->cls      = cls;
    std::vector<TValue> args;
    if (!message.empty()) {
        args.push_back(str(message));
    }
    exc_state(exc).args = TValue::object(new_tuple(std::move(args)));
    if (b.ImportError != nullptr && issubclass(cls, b.ImportError)) {
        exc->attrs().set(str("msg"), message.empty() ? TValue::none() : exc_state(exc).args.as<Tuple>()->items[0]);
    }
    return TValue::object(exc);
}

ExcState& VM::exc_state(Instance* exc) {
    if (!exc->exc) {
        exc->exc = std::make_unique<ExcState>();
    }
    return *exc->exc;
}

TValue VM::exc_args(TValue exc) {
    if (exc.is<Instance>()) {
        ExcState& st = exc_state(exc.as<Instance>());
        if (st.args.is<Tuple>()) {
            return st.args;
        }
        st.args = TValue::object(new_tuple());
        return st.args;
    }
    return TValue::object(new_tuple());
}

void VM::set_exc_args(TValue exc, std::vector<TValue> args) {
    if (exc.is<Instance>()) {
        exc_state(exc.as<Instance>()).args = TValue::object(new_tuple(std::move(args)));
    }
}

void VM::raise(Class* cls, std::string const& message) { raise_value(make_exception(cls, message)); }

void VM::raise_value(TValue exception) { throw ScriptError{exception}; }

Class* VM::os_error_class(int err) {
    switch (err) {
    case EAGAIN:
#if EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK:
#endif
    case EALREADY:
    case EINPROGRESS: return b.BlockingIOError;
    case ECHILD: return b.ChildProcessError;
    case EPIPE:
#ifdef ESHUTDOWN
    case ESHUTDOWN:
#endif
        return b.BrokenPipeError;
    case ECONNABORTED: return b.ConnectionAbortedError;
    case ECONNREFUSED: return b.ConnectionRefusedError;
    case ECONNRESET: return b.ConnectionResetError;
    case EEXIST: return b.FileExistsError;
    case ENOENT: return b.FileNotFoundError;
    case EISDIR: return b.IsADirectoryError;
    case ENOTDIR: return b.NotADirectoryError;
    case EINTR: return b.InterruptedError;
    case EACCES:
    case EPERM: return b.PermissionError;
    case ESRCH: return b.ProcessLookupError;
    case ETIMEDOUT: return b.TimeoutError;
    default: return b.OSError;
    }
}

void VM::raise_os_error(int err, TValue filename, TValue filename2) {
    std::vector<TValue> args = {TValue::integer(err), str(std::strerror(err))};
    PinVector           pin(*this, args);
    if (!filename.is_undef()) {
        args.push_back(filename);
        if (!filename2.is_undef()) {
            args.push_back(TValue::none());
            args.push_back(filename2);
        }
    }
    CallArgs call;
    call.pos  = args.data();
    call.npos = int(args.size());
    raise_value(this->call(TValue::object(os_error_class(err)), call));
}

std::string VM::format_exception(TValue exc) {
    // like python: module.qualname, unless the class comes from __main__ or builtins
    std::string name = type_name(exc);
    if (exc.is<Instance>()) {
        Class* cls = exc.as<Instance>()->cls;
        name       = class_qualname(cls);
        TValue* mod = cls->dict.find_str(intern("__module__"));
        if (mod != nullptr && mod->is<String>() && mod->as<String>()->data != "__main__" &&
            mod->as<String>()->data != "builtins") {
            name = mod->as<String>()->data + "." + name;
        }
    }
    std::string msg;
    try {
        msg = to_str(exc);
    } catch (ScriptError&) {
        msg = "<exception str() failed>";
    }
    if (msg.empty()) {
        return name;
    }
    return name + ": " + msg;
}

}  // namespace rvm
}  // namespace lython
