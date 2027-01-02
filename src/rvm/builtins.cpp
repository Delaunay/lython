//
// Builtin types, functions and modules
//

#include "utilities/unicode.h"
#include "os/intrinsics.h"
#include "comptime/builders.h"
#include "rvm/compiler.h"
#include "rvm/loop.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include <locale>  // std::ctype_base masks
#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <numeric>
#include <optional>

namespace lython {
namespace rvm {

namespace {

// Arguments of a native method, handles unbound calls: str.join(sep, items)
struct Params {
    Params(VM& vm, TValue bound, CallArgs const& args, const char* name): vm(vm), raw(args), name(name) {
        if (bound.is_undef()) {
            if (args.npos == 0) {
                vm.raise(vm.b.TypeError, std::string(name) + "() needs an argument");
            }
            self = vm.plain(args.pos[0]);  // str.upper(S("a")) works on the str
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

    // a hole (undef): an optional parameter skipped by keywords (VM::check_keywords)
    TValue get(int i, TValue def = TValue::none()) const { return i < n && !pos[i].is_undef() ? pos[i] : def; }

    TValue const* kw(const char* key) const { return raw.keyword(key); }

    // positional or keyword
    TValue arg(int i, const char* key, TValue def = TValue::none()) const {
        if (i < n) {
            return pos[i].is_undef() ? def : pos[i];
        }
        if (TValue const* v = kw(key)) {
            return *v;
        }
        return def;
    }

    void count(int min, int max) const {
        if (n < min || n > max) {
            if (min == max) {
                vm.raise(vm.b.TypeError,
                         std::string(name) + "() takes exactly " + std::to_string(min) + " argument" +
                             (min == 1 ? "" : "s") + " (" + std::to_string(n) + " given)");
            }
            vm.raise(vm.b.TypeError,
                     std::string(name) + "() takes from " + std::to_string(min) + " to " + std::to_string(max) +
                         " arguments (" + std::to_string(n) + " given)");
        }
    }

    VM&             vm;
    CallArgs const& raw;
    const char*     name;
    TValue          self;
    TValue const*   pos = nullptr;
    int             n   = 0;
};

// Arguments of a builtin function (no self)
struct Fn {
    Fn(VM& vm, CallArgs const& args, const char* name): vm(vm), raw(args), name(name) {}

    TValue operator[](int i) const { return raw.pos[i]; }
    int    size() const { return raw.npos; }
    TValue get(int i, TValue def = TValue::none()) const {
        return i < raw.npos && !raw.pos[i].is_undef() ? raw.pos[i] : def;
    }

    TValue const* kw(const char* key) const { return raw.keyword(key); }

    TValue arg(int i, const char* key, TValue def = TValue::none()) const {
        if (i < raw.npos) {
            return raw.pos[i].is_undef() ? def : raw.pos[i];
        }
        if (TValue const* v = kw(key)) {
            return *v;
        }
        return def;
    }

    void count(int min, int max) const {
        int n = raw.npos;
        if (n < min || n > max) {
            if (min == max) {
                vm.raise(vm.b.TypeError,
                         std::string(name) + "() takes exactly " + std::to_string(min) + " argument" +
                             (min == 1 ? "" : "s") + " (" + std::to_string(n) + " given)");
            }
            if (n < min) {
                vm.raise(vm.b.TypeError,
                         std::string(name) + "() expected at least " + std::to_string(min) + " argument" +
                             (min == 1 ? "" : "s") + ", got " + std::to_string(n));
            }
            vm.raise(vm.b.TypeError,
                     std::string(name) + "() expected at most " + std::to_string(max) + " argument" +
                         (max == 1 ? "" : "s") + ", got " + std::to_string(n));
        }
    }

    VM&             vm;
    CallArgs const& raw;
    const char*     name;
};

TValue obj(GCObject* o) { return TValue::object(o); }

int64_t int_arg(VM& vm, TValue v, const char* what) {
    v = vm.plain(v);  // class I(int)
    if (v.is_integral()) {
        return v.as_int();
    }
    if (v.is<Long>()) {
        vm.raise(vm.b.OverflowError, "cannot fit 'int' into an index-sized integer");
    }
    TValue method;
    if (vm.special(v, vm.names.__index__, method)) {
        return vm.call(method, {}).as_int();
    }
    vm.raise(vm.b.TypeError, std::string(what) + ": '" + vm.type_name(v) + "' object cannot be interpreted as an integer");
}

double float_arg(VM& vm, TValue v, const char* what) {
    if (v.is_number() || v.is<Long>() || v.is<BoxedFloat>()) {
        return real_value(vm, v);
    }
    TValue method;
    if (vm.special(v, vm.names.__float__, method)) {
        return vm.call(method, {}).as_float();
    }
    vm.raise(vm.b.TypeError, std::string(what) + "() argument must be a real number, not '" + vm.type_name(v) + "'");
}

String* str_arg(VM& vm, TValue v, const char* what) {
    if (!v.is<String>()) {
        vm.raise(vm.b.TypeError, std::string(what) + "() argument must be str, not " + vm.type_name(v));
    }
    return v.as<String>();
}

TValue key_error(VM& vm, TValue key) {
    TValue exc = vm.make_exception(vm.b.KeyError, "");
    vm.set_exc_args(exc, {key});
    return exc;
}

std::string trim(std::string const& s, std::string const& chars, bool left, bool right) {
    std::size_t start = 0;
    std::size_t end   = s.size();
    if (left) {
        while (start < end && chars.find(s[start]) != std::string::npos) {
            start++;
        }
    }
    if (right) {
        while (end > start && chars.find(s[end - 1]) != std::string::npos) {
            end--;
        }
    }
    return s.substr(start, end - start);
}

const std::string whitespace = " \t\n\r\x0b\x0c";

}  // namespace

// =============================================================================
// Formatting
// =============================================================================

struct FormatSpec {
    char        fill      = ' ';
    char        align     = 0;  // < > ^ =
    char        sign      = '-';
    bool        alternate = false;
    bool        zero      = false;
    int         width     = -1;
    char        grouping  = 0;
    int         precision = -1;
    char        type      = 0;
};

static FormatSpec parse_spec(VM& vm, std::string const& spec) {
    FormatSpec  s;
    std::size_t i = 0;
    auto        is_align = [](char c) { return c == '<' || c == '>' || c == '^' || c == '='; };

    if (spec.size() >= 2 && is_align(spec[1])) {
        s.fill  = spec[0];
        s.align = spec[1];
        i       = 2;
    } else if (!spec.empty() && is_align(spec[0])) {
        s.align = spec[0];
        i       = 1;
    }
    if (i < spec.size() && (spec[i] == '+' || spec[i] == '-' || spec[i] == ' ')) {
        s.sign = spec[i++];
    }
    if (i < spec.size() && spec[i] == '#') {
        s.alternate = true;
        i++;
    }
    if (i < spec.size() && spec[i] == '0') {
        s.zero = true;
        i++;
    }
    if (i < spec.size() && std::isdigit((unsigned char)spec[i])) {
        s.width = 0;
        while (i < spec.size() && std::isdigit((unsigned char)spec[i])) {
            s.width = s.width * 10 + (spec[i++] - '0');
        }
    }
    if (i < spec.size() && (spec[i] == ',' || spec[i] == '_')) {
        s.grouping = spec[i++];
    }
    if (i < spec.size() && spec[i] == '.') {
        i++;
        s.precision = 0;
        if (i >= spec.size() || !std::isdigit((unsigned char)spec[i])) {
            vm.raise(vm.b.ValueError, "Format specifier missing precision");
        }
        while (i < spec.size() && std::isdigit((unsigned char)spec[i])) {
            s.precision = s.precision * 10 + (spec[i++] - '0');
        }
    }
    if (i < spec.size()) {
        s.type = spec[i++];
    }
    if (i != spec.size()) {
        vm.raise(vm.b.ValueError, "Invalid format specifier '" + spec + "'");
    }
    vm.check_size(std::size_t(std::max(0, int(s.width))) + std::size_t(std::max(0, int(s.precision))));
    return s;
}

static std::string group_digits(std::string const& digits, char sep, int every) {
    std::string out;
    int         count = 0;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        if (count > 0 && count % every == 0) {
            out += sep;
        }
        out += *it;
        count++;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

static std::string pad(FormatSpec const& s, std::string const& sign, std::string const& body, char default_align) {
    int64_t length = 0;
    for (unsigned char c: sign + body) {
        length += (c & 0xC0) != 0x80;
    }

    char fill  = s.fill;
    char align = s.align ? s.align : default_align;
    if (s.zero && !s.align) {
        fill  = '0';
        align = '=';
    }

    if (s.width < 0 || length >= s.width) {
        return sign + body;
    }

    std::size_t missing = std::size_t(s.width - length);
    switch (align) {
    case '<': return sign + body + std::string(missing, fill);
    case '^': return std::string(missing / 2, fill) + sign + body + std::string(missing - missing / 2, fill);
    case '=': return sign + std::string(missing, fill) + body;
    default: return std::string(missing, fill) + sign + body;
    }
}

static std::string format_int(VM& vm, int64_t value, FormatSpec const& s) {
    bool     negative = value < 0;
    uint64_t magnitude = negative ? uint64_t(0) - uint64_t(value) : uint64_t(value);

    std::string digits;
    std::string prefix;
    int         base = 10;
    switch (s.type) {
    case 'b': base = 2; prefix = "0b"; break;
    case 'o': base = 8; prefix = "0o"; break;
    case 'x': base = 16; prefix = "0x"; break;
    case 'X': base = 16; prefix = "0X"; break;
    case 'c': return pad(s, "", utf8_encode(uint32_t(value)), '<');
    default: break;
    }

    const char* chars = s.type == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    if (magnitude == 0) {
        digits = "0";
    }
    while (magnitude > 0) {
        vm.tick_native();
        digits += chars[magnitude % uint64_t(base)];
        magnitude /= uint64_t(base);
    }
    std::reverse(digits.begin(), digits.end());

    if (s.grouping) {
        digits = group_digits(digits, s.grouping, base == 10 ? 3 : 4);
    }

    std::string sign = negative ? "-" : s.sign == '+' ? "+" : s.sign == ' ' ? " " : "";
    if (s.alternate) {
        sign += prefix;
    }
    return pad(s, sign, digits, '>');
}

// arbitrary precision int
static std::string format_big(VM& vm, lython::BigInt const& value, FormatSpec const& s) {
    std::string prefix;
    int         base = 10;
    switch (s.type) {
    case 'b': base = 2; prefix = "0b"; break;
    case 'o': base = 8; prefix = "0o"; break;
    case 'x': base = 16; prefix = "0x"; break;
    case 'X': base = 16; prefix = "0X"; break;
    case 'c': vm.raise(vm.b.OverflowError, "%c arg not in range(0x110000)");
    default: break;
    }

    // the digits of a big int: the conversion divides the value again and again, so charge it
    // from the size of the value, before it runs (VM::tick_big_int)
    vm.tick_big_int(value, base);
    std::string digits = value.abs().to_string(base);
    if (s.type == 'X') {
        std::transform(digits.begin(), digits.end(), digits.begin(), ::toupper);
    }
    if (s.grouping) {
        digits = group_digits(digits, s.grouping, base == 10 ? 3 : 4);
    }

    std::string sign = value.negative() ? "-" : s.sign == '+' ? "+" : s.sign == ' ' ? " " : "";
    if (s.alternate) {
        sign += prefix;
    }
    return pad(s, sign, digits, '>');
}

static std::string format_float(VM& vm, double value, FormatSpec const& s) {
    bool negative = std::signbit(value) && !std::isnan(value);
    double magnitude = std::fabs(value);

    std::string body;
    char        type      = s.type;
    int         precision = s.precision;

    if (std::isinf(magnitude) || std::isnan(magnitude)) {
        body = std::isnan(magnitude) ? "nan" : "inf";
        if (type == 'F' || type == 'E' || type == 'G') {
            std::transform(body.begin(), body.end(), body.begin(), ::toupper);
        }
        if (type == '%') {
            body += "%";
        }
    } else {
        char buf[512];
        switch (type) {
        case 'f':
        case 'F': snprintf(buf, sizeof(buf), "%.*f", precision < 0 ? 6 : precision, magnitude); body = buf; break;
        case 'e':
        case 'E':
            snprintf(buf, sizeof(buf), type == 'e' ? "%.*e" : "%.*E", precision < 0 ? 6 : precision, magnitude);
            body = buf;
            break;
        case 'g':
        case 'G':
        case 'n':
            snprintf(buf, sizeof(buf), s.alternate ? (type == 'G' ? "%#.*G" : "%#.*g") : (type == 'G' ? "%.*G" : "%.*g"),
                     precision < 0 ? 6 : (precision == 0 ? 1 : precision), magnitude);
            body = buf;
            break;
        case '%':
            snprintf(buf, sizeof(buf), "%.*f", precision < 0 ? 6 : precision, magnitude * 100);
            body = std::string(buf) + "%";
            break;
        case 0:
            if (precision < 0) {
                body = float_repr(magnitude);
            } else {
                snprintf(buf, sizeof(buf), "%.*g", precision == 0 ? 1 : precision, magnitude);
                body = buf;
                if (body.find_first_of(".e") == std::string::npos) {
                    body += ".0";
                }
            }
            break;
        default:
            vm.raise(vm.b.ValueError,
                     std::string("Unknown format code '") + type + "' for object of type 'float'");
        }

        if (s.grouping) {
            std::size_t end = body.find_first_of(".eE%");
            if (end == std::string::npos) {
                end = body.size();
            }
            body = group_digits(body.substr(0, end), s.grouping, 3) + body.substr(end);
        }
    }

    std::string sign = negative ? "-" : s.sign == '+' ? "+" : s.sign == ' ' ? " " : "";
    return pad(s, sign, body, '>');
}

// format(complex, spec): both parts formatted with the float rules, the imaginary part
// always has a sign; without a type it looks like str() (parentheses unless the real part
// is a positive zero)
static std::string format_complex(VM& vm, TValue v, FormatSpec const& s) {
    Complex* c = v.as<Complex>();
    if (s.type == '%' || (s.type != 0 && std::strchr("eEfFgGn", s.type) == nullptr)) {
        vm.raise(vm.b.ValueError, std::string("Unknown format code '") + s.type + "' for object of type 'complex'");
    }
    if (s.align == '=') {
        vm.raise(vm.b.ValueError, "'=' alignment flag is not allowed in complex format specifier");
    }
    if (s.zero) {
        vm.raise(vm.b.ValueError, "Zero padding is not allowed in complex format specifier");
    }

    std::string body;
    if (s.type == 0 && s.precision < 0) {
        body = vm.to_str(v);
    } else {
        bool       skip_re = s.type == 0 && c->real == 0.0 && !std::signbit(c->real);
        bool       parens  = s.type == 0 && !skip_re;
        FormatSpec part    = s;
        part.width         = -1;
        part.align         = 0;
        part.type          = s.type == 0 || s.type == 'n' ? 'g' : s.type;

        std::string re = skip_re ? "" : format_float(vm, c->real, part);
        part.sign      = '+';
        std::string im = format_float(vm, c->imag, part);
        body           = (parens ? "(" : "") + re + im + "j" + (parens ? ")" : "");
    }
    return pad(s, "", body, '>');
}

std::string VM::format(TValue v, std::string const& spec) {
    TValue method;
    if ((v.is<Instance>() && special(v, names.__format__, method)) || user_special(v, names.__format__, method)) {
        TValue r = call(method, {str(spec)});
        return to_str(r);
    }
    if (spec.empty()) {
        return to_str(v);
    }
    // object.__format__: only the numbers and str have a format specification
    std::string type = type_name(v);
    v                = plain(v);
    if (!v.is_number() && !v.is<Long>() && !v.is<Complex>() && !v.is<String>()) {
        raise(b.TypeError, "unsupported format string passed to " + type + ".__format__");
    }

    FormatSpec s = parse_spec(*this, spec);

    if (v.is<Complex>()) {
        return format_complex(*this, v, s);
    }

    if (v.is<Long>()) {
        if (s.type == 0 || std::strchr("bdoxXn", s.type) != nullptr) {
            return format_big(*this, v.as<Long>()->value, s);
        }
        return format_float(*this, real_value(*this, v), s);
    }

    if (v.is_number()) {
        bool integral_type = s.type == 0 || std::strchr("bcdoxXn", s.type) != nullptr;
        if (v.is_integral() && integral_type) {
            if (s.type == 0 && v.is_bool()) {
                return pad(s, "", v.b ? "True" : "False", '<');
            }
            return format_int(*this, v.as_int(), s);
        }
        if (v.is_float() && s.type != 0 && std::strchr("bcdoxX", s.type) != nullptr) {
            raise(b.ValueError, std::string("Unknown format code '") + s.type + "' for object of type 'float'");
        }
        return format_float(*this, v.as_float(), s);
    }

    if (s.type != 0 && s.type != 's') {
        raise(b.ValueError,
              std::string("Unknown format code '") + s.type + "' for object of type '" + type_name(v) + "'");
    }

    std::string text = to_str(v);
    if (s.precision >= 0) {
        auto chars = utf8_chars(text);
        if (int(chars.size()) > s.precision) {
            std::string cut;
            for (int i = 0; i < s.precision; i++) {
                cut += chars[std::size_t(i)];
            }
            text = cut;
        }
    }
    return pad(s, "", text, '<');
}

std::string percent_format(VM& vm, std::string const& fmt, TValue args, PercentHooks const* hooks) {
    std::vector<TValue> values;
    Dict*               mapping = nullptr;
    if (args.is<Tuple>()) {
        values = args.as<Tuple>()->items;
    } else if (args.is<Dict>()) {
        mapping = args.as<Dict>();
        values.push_back(args);
    } else {
        values.push_back(args);
    }

    std::string out;
    bool        used_mapping = false;
    std::size_t next         = 0;
    // with a mapping, a conversion without key takes the mapping itself, once and before
    // the first key
    auto take = [&]() {
        if (next >= values.size() || used_mapping) {
            vm.raise(vm.b.TypeError, "not enough arguments for format string");
        }
        return values[next++];
    };
    auto take_int = [&]() {  // the `*` width / precision
        TValue v = take();
        if (!v.is_integral()) {
            vm.raise(vm.b.TypeError, "* wants int");
        }
        return int(v.as_int());
    };
    for (std::size_t i = 0; i < fmt.size(); i++) {
        vm.tick_native();
        char c = fmt[i];
        if (c != '%') {
            out += c;
            continue;
        }
        i++;
        if (i >= fmt.size()) {
            vm.raise(vm.b.ValueError, "incomplete format");
        }
        if (fmt[i] == '%') {
            out += '%';
            continue;
        }

        TValue value;
        bool   has_value = false;
        if (fmt[i] == '(') {
            if (mapping == nullptr) {
                vm.raise(vm.b.TypeError, "format requires a mapping");
            }
            // the key ends at the matching parenthesis: "%(a(b)s)s" is the key "a(b)s"
            std::size_t close = i + 1;
            for (int depth = 1; close < fmt.size(); close++) {
                depth += fmt[close] == '(' ? 1 : fmt[close] == ')' ? -1 : 0;
                if (depth == 0) {
                    break;
                }
            }
            if (close >= fmt.size()) {
                vm.raise(vm.b.ValueError, "incomplete format key");
            }
            std::string key = fmt.substr(i + 1, close - i - 1);
            if (hooks != nullptr) {
                value = hooks->lookup(key);
            } else {
                TValue* v = mapping->table.find(vm.str(key));
                if (v == nullptr) {
                    vm.raise_value(key_error(vm, vm.str(key)));
                }
                value = *v;
            }
            has_value    = true;
            used_mapping = true;
            i            = close + 1;
        }

        FormatSpec spec;
        bool       left = false;
        for (; i < fmt.size() && std::strchr("-+ #0", fmt[i]); i++) {
            switch (fmt[i]) {
            case '-': left = true; break;
            case '+': spec.sign = '+'; break;
            case ' ': spec.sign = ' '; break;
            case '#': spec.alternate = true; break;
            case '0': spec.zero = true; break;
            }
        }
        if (i < fmt.size() && fmt[i] == '*') {
            spec.width = take_int();
            if (spec.width < 0) {  // a negative width aligns to the left
                left       = true;
                spec.width = -spec.width;
            }
            i++;
        } else if (i < fmt.size() && std::isdigit((unsigned char)fmt[i])) {
            spec.width = 0;
            while (i < fmt.size() && std::isdigit((unsigned char)fmt[i])) {
                spec.width = spec.width * 10 + (fmt[i++] - '0');
            }
        }
        if (i < fmt.size() && fmt[i] == '.') {
            i++;
            spec.precision = 0;
            if (i < fmt.size() && fmt[i] == '*') {
                spec.precision = std::max(take_int(), 0);
                i++;
            } else {
                while (i < fmt.size() && std::isdigit((unsigned char)fmt[i])) {
                    spec.precision = spec.precision * 10 + (fmt[i++] - '0');
                }
            }
        }
        while (i < fmt.size() && std::strchr("hlL", fmt[i])) {
            i++;
        }
        vm.check_size(std::size_t(std::max(0, int(spec.width))) + std::size_t(std::max(0, int(spec.precision))));
        if (i >= fmt.size()) {
            vm.raise(vm.b.ValueError, "incomplete format");
        }

        char type = fmt[i];
        if (!has_value) {
            value = take();
        }
        if (hooks != nullptr) {
            value = hooks->convert(value, type);
        }
        if (left) {
            spec.align = '<';
            spec.zero  = false;
        }

        switch (type) {
        case 's':
        case 'r':
        case 'a': {
            std::string text = type == 's' ? vm.to_str(value) : type == 'r' ? vm.repr(value) : ascii_escape(vm.repr(value));
            if (spec.precision >= 0 && int(text.size()) > spec.precision) {
                text = text.substr(0, std::size_t(spec.precision));
            }
            spec.zero = false;
            out += pad(spec, "", text, '>');
            break;
        }
        case 'd':
        case 'i':
        case 'u': {
            if (!value.is_number() && !value.is<Long>() && !value.is<BoxedFloat>()) {
                vm.raise(vm.b.TypeError, "%d format: a real number is required, not " + vm.type_name(value));
            }
            value = vm.plain(value);
            spec.type = 'd';
            if (value.is<Long>()) {
                out += format_big(vm, value.as<Long>()->value, spec);
                break;
            }
            out += format_int(vm, value.is_float() ? int64_t(value.f) : value.as_int(), spec);
            break;
        }
        case 'x':
        case 'X':
        case 'o': {
            spec.type = type;
            if (value.is<Long>()) {
                out += format_big(vm, value.as<Long>()->value, spec);
                break;
            }
            out += format_int(vm, int_arg(vm, value, "%x format"), spec);
            break;
        }
        case 'c': {
            if (value.is<String>()) {
                out += pad(spec, "", value.as<String>()->data, '>');
            } else {
                out += pad(spec, "", utf8_encode(uint32_t(int_arg(vm, value, "%c"))), '>');
            }
            break;
        }
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G': {
            spec.type = type;
            out += format_float(vm, float_arg(vm, value, "%f format"), spec);
            break;
        }
        default:
            vm.raise(vm.b.ValueError, std::string("unsupported format character '") + type + "'");
        }
    }

    if (!used_mapping && mapping == nullptr && next < values.size()) {
        vm.raise(vm.b.TypeError, "not all arguments converted during string formatting");
    }
    return out;
}

std::string str_format(VM& vm, std::string const& fmt, CallArgs const& args, int first, TValue mapping) {
    std::string out;
    int         auto_index = 0;

    for (std::size_t i = 0; i < fmt.size(); i++) {
        vm.tick_native();
        char c = fmt[i];
        if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                out += '}';
                i++;
                continue;
            }
            vm.raise(vm.b.ValueError, "Single '}' encountered in format string");
        }
        if (c != '{') {
            out += c;
            continue;
        }
        if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
            out += '{';
            i++;
            continue;
        }

        // find the matching brace (format specs can nest one level)
        std::size_t depth = 1;
        std::size_t j     = i + 1;
        for (; j < fmt.size() && depth > 0; j++) {
            if (fmt[j] == '{') {
                depth++;
            } else if (fmt[j] == '}') {
                depth--;
            }
        }
        if (depth != 0) {
            vm.raise(vm.b.ValueError, "expected '}' before end of string");
        }
        std::string field = fmt.substr(i + 1, j - i - 2);
        i                 = j - 1;

        std::string spec;
        char        conversion = 0;
        std::size_t colon      = field.find(':');
        if (colon != std::string::npos) {
            spec  = field.substr(colon + 1);
            field = field.substr(0, colon);
        }
        std::size_t bang = field.find('!');
        if (bang != std::string::npos) {
            conversion = bang + 1 < field.size() ? field[bang + 1] : 0;
            field      = field.substr(0, bang);
        }

        // field name: arg_name ("." attribute | "[" index "]")*
        std::size_t end = field.find_first_of(".[");
        std::string arg_name = field.substr(0, end);

        TValue value;
        if (arg_name.empty() || std::isdigit((unsigned char)arg_name[0])) {
            int index = arg_name.empty() ? auto_index++ : std::atoi(arg_name.c_str());
            if (first + index >= args.npos) {
                vm.raise(vm.b.IndexError, "Replacement index " + std::to_string(index) + " out of range for positional args tuple");
            }
            value = args.pos[first + index];
        } else if (!mapping.is_undef()) {
            value = vm.getitem(mapping, vm.str(arg_name));
        } else {
            TValue const* v = args.keyword(arg_name.c_str());
            if (v == nullptr) {
                vm.raise_value(key_error(vm, vm.str(arg_name)));
            }
            value = *v;
        }

        while (end != std::string::npos && end < field.size()) {
            if (field[end] == '.') {
                std::size_t next = field.find_first_of(".[", end + 1);
                value = vm.getattr(value, vm.intern(field.substr(end + 1, next - end - 1)));
                end   = next;
            } else {
                std::size_t close = field.find(']', end);
                std::string key   = field.substr(end + 1, close - end - 1);
                TValue      k     = !key.empty() && std::all_of(key.begin(), key.end(), ::isdigit)
                                        ? TValue::integer(std::atoll(key.c_str()))
                                        : vm.str(key);
                value = vm.getitem(value, k);
                end   = close + 1 < field.size() ? close + 1 : std::string::npos;
            }
        }

        if (conversion == 'r') {
            value = vm.str(vm.repr(value));
        } else if (conversion == 'a') {
            value = vm.str(ascii_escape(vm.repr(value)));
        } else if (conversion == 's') {
            value = vm.str(vm.to_str(value));
        }

        if (spec.find('{') != std::string::npos) {
            spec = str_format(vm, spec, args, first, mapping);
        }
        out += vm.format(value, spec);
    }
    return out;
}

// =============================================================================
// Constructors
// =============================================================================

static TValue parse_int(VM& vm, std::string const& text, int base) {
    std::string s = trim(text, whitespace, true, true);
    std::string original = s;
    bool        negative = false;
    if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
        negative = s[0] == '-';
        s        = s.substr(1);
    }
    if (s.size() > 2 && s[0] == '0') {
        char p = char(std::tolower(s[1]));
        if ((p == 'x' && (base == 16 || base == 0)) || (p == 'o' && (base == 8 || base == 0)) ||
            (p == 'b' && (base == 2 || base == 0))) {
            base = p == 'x' ? 16 : p == 'o' ? 8 : 2;
            s    = s.substr(2);
        }
    }
    if (base == 0) {
        base = 10;
    }

    std::string digits;
    bool        valid = !s.empty() && s.front() != '_' && s.back() != '_';
    for (std::size_t i = 0; i < s.size() && valid; i++) {
        vm.tick_native();
        char c = s[i];
        if (c == '_') {
            valid = s[i + 1] != '_';
            continue;
        }
        int digit = std::isdigit((unsigned char)c) ? c - '0' : std::isalpha((unsigned char)c) ? std::tolower(c) - 'a' + 10 : 99;
        valid     = digit < base;
        digits += c;
    }
    lython::BigInt value;
    if (!valid || !lython::BigInt::parse(digits, base, value)) {
        vm.raise(vm.b.ValueError,
                 "invalid literal for int() with base " + std::to_string(base) + ": " + string_repr(text));
    }
    return vm.make_int(negative ? -value : value);
}

static TValue ctor_int(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "int");
    a.count(0, 2);
    if (a.size() == 0) {
        return TValue::integer(0);
    }
    TValue v = a[0];
    if (v.is_undef()) {
        vm.raise(vm.b.TypeError, "int() missing string argument");  // int(base=2)
    }
    if (a.size() == 2 || a.kw("base")) {
        int base = int(a.arg(1, "base", TValue::integer(10)).as_int());
        return parse_int(vm, str_arg(vm, v, "int")->data, base);
    }
    TValue method;
    if (vm.user_special(v, vm.names.__int__, method) || vm.user_special(v, vm.names.__index__, method)) {
        return vm.call(method, {});
    }
    v = vm.plain(v);
    if (v.is_integral()) {
        return TValue::integer(v.as_int());
    }
    if (v.is<Long>()) {
        return v;
    }
    if (v.is_float()) {
        if (std::isnan(v.f)) {
            vm.raise(vm.b.ValueError, "cannot convert float NaN to integer");
        }
        if (std::isinf(v.f)) {
            vm.raise(vm.b.OverflowError, "cannot convert float infinity to integer");
        }
        if (std::fabs(v.f) < 9.2e18) {
            return TValue::integer(int64_t(v.f));
        }
        return vm.make_int(lython::BigInt::from_double_exact(v.f));
    }
    if (v.is<String>()) {
        return parse_int(vm, v.as<String>()->data, 10);
    }
    if (vm.special(v, vm.names.__int__, method) || vm.special(v, vm.names.__index__, method)) {
        return vm.call(method, {});
    }
    vm.raise(vm.b.TypeError,
             "int() argument must be a string, a bytes-like object or a real number, not '" + vm.type_name(v) + "'");
}

static TValue ctor_float(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "float");
    a.count(0, 1);
    if (a.size() == 0) {
        return TValue::number(0);
    }
    TValue v = a[0];
    TValue method;
    if (vm.user_special(v, vm.names.__float__, method)) {
        return vm.call(method, {});
    }
    v = vm.plain(v);
    if (v.is_number() || v.is<Long>()) {
        return TValue::number(real_value(vm, v));
    }
    if (v.is<Complex>()) {
        vm.raise(vm.b.TypeError, "float() argument must be a string or a real number, not 'complex'");
    }
    if (v.is<String>()) {
        std::string s = trim(v.as<String>()->data, whitespace, true, true);
        std::string lower = s;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (lower == "inf" || lower == "+inf" || lower == "infinity") {
            return TValue::number(INFINITY);
        }
        if (lower == "-inf" || lower == "-infinity") {
            return TValue::number(-INFINITY);
        }
        if (lower == "nan" || lower == "+nan" || lower == "-nan") {
            return TValue::number(NAN);
        }
        std::string clean;
        for (char c: s) {
            if (c != '_') {
                clean += c;
            }
        }
        char*  end   = nullptr;
        double value = std::strtod(clean.c_str(), &end);
        if (clean.empty() || end != clean.c_str() + clean.size()) {
            vm.raise(vm.b.ValueError, "could not convert string to float: " + string_repr(v.as<String>()->data));
        }
        return TValue::number(value);
    }
    return TValue::number(float_arg(vm, v, "float"));
}


// complex("1+2j"), returns false if the text is not a complex number
static bool parse_complex(std::string text, double& real, double& imag) {
    text = trim(text, whitespace, true, true);
    if (text.size() >= 2 && text.front() == '(' && text.back() == ')') {
        text = trim(text.substr(1, text.size() - 2), whitespace, true, true);
    }
    if (text.empty()) {
        return false;
    }

    auto number = [](std::string const& t, double& out) {
        if (t.empty()) {
            return false;
        }
        std::string lower = t;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        std::string body = (lower[0] == '+' || lower[0] == '-') ? lower.substr(1) : lower;
        if (body == "inf" || body == "infinity" || body == "nan") {
            out = body == "nan" ? NAN : INFINITY;
            out = lower[0] == '-' ? -out : out;
            return true;
        }
        if (body.empty() || !(std::isdigit((unsigned char)body[0]) || body[0] == '.')) {
            return false;
        }
        char* end = nullptr;
        out       = std::strtod(t.c_str(), &end);
        return end == t.c_str() + t.size();
    };

    real = imag = 0;
    char last   = char(std::tolower(text.back()));
    if (last != 'j') {
        return number(text, real);
    }
    std::string body = text.substr(0, text.size() - 1);

    // split at the sign that starts the imaginary part (not an exponent sign)
    std::size_t split = std::string::npos;
    for (std::size_t i = body.size(); i > 1; i--) {
        char c = body[i - 1];
        if ((c == '+' || c == '-') && std::tolower(body[i - 2]) != 'e') {
            split = i - 1;
            break;
        }
    }
    std::string re = split == std::string::npos ? "" : body.substr(0, split);
    std::string im = split == std::string::npos ? body : body.substr(split);
    if (!re.empty() && !number(re, real)) {
        return false;
    }
    if (im.empty() || im == "+" || im == "-") {
        imag = im == "-" ? -1 : 1;
        return true;
    }
    return number(im, imag);
}

static TValue ctor_complex(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "complex");
    a.count(0, 2);
    TValue re = vm.plain(a.arg(0, "real", TValue::undef()));
    TValue im = vm.plain(a.arg(1, "imag", TValue::undef()));
    if (re.is_undef() && im.is_undef()) {
        return vm.new_complex(0, 0);
    }
    if (re.is<String>()) {
        if (!im.is_undef()) {
            vm.raise(vm.b.TypeError, "complex() can't take second arg if first is a string");
        }
        double real = 0, imag = 0;
        if (!parse_complex(re.as<String>()->data, real, imag)) {
            vm.raise(vm.b.ValueError, "complex() arg is a malformed string");
        }
        return vm.new_complex(real, imag);
    }

    // complex(a, b) == a + b * 1j
    auto parts = [&](TValue v, const char* which, double& r, double& i) {
        if (v.is<Complex>()) {
            r = v.as<Complex>()->real;
            i = v.as<Complex>()->imag;
            return;
        }
        if (v.is_number() || v.is<Long>()) {
            r = real_value(vm, v);
            i = 0;
            return;
        }
        vm.raise(vm.b.TypeError, std::string("complex() ") + which + " must be a number, not '" +
                                     vm.type_name(v) + "'");
    };
    double rr = 0, ri = 0, ir = 0, ii = 0;
    if (!re.is_undef()) {
        parts(re, "first argument", rr, ri);
    }
    if (!im.is_undef()) {
        if (im.is<String>()) {
            vm.raise(vm.b.TypeError, "complex() second arg can't be a string");
        }
        parts(im, "second argument", ir, ii);
    }
    // like CPython: keep the sign of zeros, only add the parts that exist
    if (im.is<Complex>()) {
        rr -= ii;
    }
    if (re.is<Complex>() && !im.is_undef()) {
        ir += ri;
    }
    if (im.is_undef()) {
        ir = ri;
    }
    return vm.new_complex(rr, ir);
}


// str(object='', encoding='utf-8', errors='strict'): the encoding or errors decode a bytes object
static TValue ctor_str(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "str");
    if (a.size() > 3) {
        vm.raise(vm.b.TypeError, "str() takes at most 3 arguments (" + std::to_string(a.size()) + " given)");
    }
    const char* names[] = {"object", "encoding", "errors"};
    for (int k = 0; k < a.size(); k++) {
        if (a.kw(names[k]) != nullptr) {
            vm.raise(vm.b.TypeError, std::string("argument for str() given by name ('") + names[k] +
                                         "') and position (" + std::to_string(k + 1) + ")");
        }
    }
    TValue value    = a.arg(0, "object", TValue::undef());
    TValue encoding = a.arg(1, "encoding", TValue::undef());
    TValue errors   = a.arg(2, "errors", TValue::undef());
    if (encoding.is_undef() && errors.is_undef()) {
        return value.is_undef() ? vm.str("") : vm.str(vm.to_str(value));
    }
    auto text_arg = [&](TValue v, const char* name, const char* def) -> std::string {
        if (v.is_undef()) {
            return def;
        }
        v = vm.plain(v);
        if (!v.is<String>()) {
            vm.raise(vm.b.TypeError, std::string("str() argument '") + name + "' must be str, not " + vm.type_name(v));
        }
        return v.as<String>()->data;
    };
    std::string enc = text_arg(encoding, "encoding", "utf-8");
    std::string err = text_arg(errors, "errors", "strict");
    if (value.is_undef()) {
        return vm.str("");
    }
    value = vm.plain(value);
    if (value.is<String>()) {
        vm.raise(vm.b.TypeError, "decoding str is not supported");
    }
    buffer::MemoryView view;
    if (!vm.get_buffer(value, view)) {
        vm.raise(vm.b.TypeError, "decoding to str: need a bytes-like object, " + vm.type_name(value) + " found");
    }
    return vm.str(decode_bytes(vm, view.tobytes(), enc, err));
}

static TValue ctor_bool(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "bool");
    a.count(0, 1);
    return TValue::boolean(a.size() > 0 && vm.truthy(a[0]));
}

// GC safe (see GCSafe): to_vector roots what it holds
static TValue ctor_list(VM& vm, TValue cls, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "list");
    a.count(0, 1);
    if (a.size() == 0) {
        return obj(vm.new_list());
    }
    return obj(vm.new_list(vm.to_vector(a[0])));
}

static TValue ctor_tuple(VM& vm, TValue cls, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "tuple");
    a.count(0, 1);
    if (a.size() == 0) {
        return obj(vm.new_tuple());
    }
    if (a[0].is<Tuple>()) {
        if (a[0].as<Tuple>()->subclass == nullptr) {
            return a[0];
        }
        return obj(vm.new_tuple(a[0].as<Tuple>()->items));
    }
    return obj(vm.new_tuple(vm.to_vector(a[0])));
}

static void dict_update(VM& vm, Dict* dict, TValue src) {
    if (src.is<Dict>() || src.is<MappingProxy>()) {
        HashTable& table = src.is<Dict>() ? src.as<Dict>()->table : src.as<MappingProxy>()->table();
        for (auto& e: table.entries) {
            vm.step();
            if (e.alive) {
                dict->table.set(e.key, e.value);
            }
        }
        return;
    }
    // GC safe: the caller pins dict, to_vector may collect
    if (src.is<Instance>() && vm.hasattr(src, vm.intern("keys"))) {
        Pin                 keys(vm, {vm.call(vm.getattr(src, vm.intern("keys")), {})});
        std::vector<TValue> items = vm.to_vector(keys[0]);
        PinVector           pin(vm, items);
        for (TValue const& k: items) {
            vm.step();
            Pin    held(vm, {vm.getitem(src, k)});
            TValue value = held[0];
            dict->table.set(k, value);
        }
        return;
    }
    // the items are consumed one by one (a generator of pairs is not collected in a vector)
    Pin     it(vm, {vm.iter(src), TValue::none()});
    TValue  item;
    int64_t index = 0;
    while (vm.next(it[0], item)) {
        vm.step();
        it[1]                    = item;
        std::vector<TValue> pair = vm.to_vector(item);
        PinVector           pin_pair(vm, pair);  // a user __hash__ may collect (DunderGC)
        if (pair.size() != 2) {
            vm.raise(vm.b.ValueError, "dictionary update sequence element #" + std::to_string(index) +
                                          " has length " + std::to_string(pair.size()) + "; 2 is required");
        }
        dict->table.set(pair[0], pair[1]);
        index += 1;
    }
}

static TValue ctor_dict(VM& vm, TValue cls, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "dict");
    a.count(0, 1);
    Dict*    dict = vm.new_dict();
    Pin      pin(vm, {obj(dict)});
    DunderGC dunder_gc(vm);  // dict_update pins what it holds
    if (a.size() == 1) {
        dict_update(vm, dict, a[0]);
    }
    for (int i = 0; i < args.nkw; i++) {
        dict->table.set(args.kwnames[std::size_t(i)], args.kw[i]);
    }
    return obj(dict);
}

static TValue ctor_set(VM& vm, TValue cls, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "set");
    a.count(0, 1);
    Set*     set = vm.new_set();
    Pin      pin(vm, {obj(set)});
    DunderGC dunder_gc(vm);  // the user __hash__ / __eq__ calls collect
    if (a.size() == 1) {
        vm.update_set(set, a[0]);
    }
    return obj(set);
}

static TValue ctor_frozenset(VM& vm, TValue cls, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "frozenset");
    a.count(0, 1);
    if (a.size() == 1 && a[0].is<Set>() && a[0].as<Set>()->frozen && a[0].as<Set>()->subclass == nullptr) {
        return a[0];
    }
    Set*     set = vm.new_set();
    Pin      pin(vm, {obj(set)});
    DunderGC dunder_gc(vm);
    set->frozen = true;
    if (a.size() == 1) {
        vm.update_set(set, a[0]);
    }
    return obj(set);
}

static TValue ctor_type(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "type");
    if (a.size() == 1) {
        if (args.nkw > 0) {
            vm.raise(vm.b.TypeError, "type() takes no keyword arguments");
        }
        return obj(vm.class_of(a[0]));
    }
    if (a.size() != 3) {
        vm.raise(vm.b.TypeError, "type() takes 1 or 3 arguments");
    }
    // type(name, bases, ns, **kwargs): type.__new__ (the class may be made by the metaclass of
    // a base), then the __init__ of its metaclass
    TValue result = vm.type_new(vm.b.type, args);
    if (result.is<Class>() && result.as<Class>()->subclass != nullptr) {
        Class*  meta = result.as<Class>()->subclass;
        TValue* init = vm.meta_lookup(meta, vm.names.__init__);
        if (init != nullptr) {
            Pin pin(vm, {result});
            std::vector<TValue> values = {result};
            values.insert(values.end(), args.pos, args.pos + args.npos);
            CallArgs ia = args;
            ia.pos      = values.data();
            ia.npos     = int(values.size());
            vm.call(*init, ia);
        }
    }
    return result;
}

static lython::BigInt math_index(VM& vm, TValue v);

// the bounds are arbitrary precision ints (range(10 ** 30))
static TValue ctor_range(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "range");
    a.count(1, 3);
    lython::BigInt start(0), stop(0), step(1);
    if (a.size() == 1) {
        stop = math_index(vm, a[0]);
    } else {
        start = math_index(vm, a[0]);
        stop  = math_index(vm, a[1]);
        if (a.size() == 3) {
            step = math_index(vm, a[2]);
        }
    }
    if (step.is_zero()) {
        vm.raise(vm.b.ValueError, "range() arg 3 must not be zero");
    }
    return obj(vm.new_range(start, stop, step));
}

// range.index(x) / range.count(x): computed for ints, searched by == for the other values
static TValue range_search(VM& vm, TValue bound, CallArgs const& args, bool count) {
    Params p(vm, bound, args, count ? "count" : "index");
    p.count(1, 1);
    Range*         r = p.self.as<Range>();
    lython::BigInt index;
    int            found = vm.range_find(r, p[0], index);
    if (found >= 0) {
        if (count) {
            return TValue::integer(found);
        }
        if (found == 0) {
            vm.raise(vm.b.ValueError, vm.repr(p[0]) + " is not in range");
        }
        return vm.make_int(index);
    }
    Pin     it(vm, {vm.iter(p.self)});
    TValue  v;
    int64_t i = 0, n = 0;
    while (vm.next(it[0], v)) {
        if (vm.equal(v, p[0])) {
            if (!count) {
                return TValue::integer(i);
            }
            n += 1;
        }
        i += 1;
    }
    if (!count) {
        vm.raise(vm.b.ValueError, "sequence.index(x): x not in sequence");
    }
    return TValue::integer(n);
}

static TValue ctor_slice(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "slice");
    a.count(1, 3);
    Slice* s = vm.alloc<Slice>();
    if (a.size() == 1) {
        s->stop = a[0];
    } else {
        s->start = a[0];
        s->stop  = a[1];
        s->step  = a.get(2);
    }
    return obj(s);
}

static TValue ctor_property(VM& vm, TValue cls, CallArgs const& args) {
    Fn        a(vm, args, "property");
    Property* p = vm.alloc<Property>();
    p->fget     = a.arg(0, "fget");
    p->fset     = a.arg(1, "fset");
    p->fdel     = a.arg(2, "fdel");
    p->doc      = a.arg(3, "doc");
    return obj(p);
}

// types.MappingProxyType(mapping): a read only view of a dict
static TValue ctor_mappingproxy(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "mappingproxy");
    a.count(1, 1);
    if (a[0].is<MappingProxy>()) {
        return a[0];
    }
    if (!a[0].is<Dict>()) {
        vm.raise(vm.b.TypeError, "mappingproxy() argument must be a mapping, not " + vm.type_name(a[0]));
    }
    MappingProxy* proxy = vm.alloc<MappingProxy>();
    proxy->dict         = a[0].as<Dict>();
    return obj(proxy);
}

static TValue ctor_staticmethod(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "staticmethod");
    a.count(1, 1);
    StaticMethod* m = vm.alloc<StaticMethod>();
    m->fn           = a[0];
    return obj(m);
}

static TValue ctor_classmethod(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "classmethod");
    a.count(1, 1);
    ClassMethod* m = vm.alloc<ClassMethod>();
    m->fn          = a[0];
    return obj(m);
}

static TValue ctor_super(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, "super");
    if (a.size() == 0) {
        vm.raise(vm.b.RuntimeError, "super(): no arguments");
    }
    a.count(2, 2);
    if (!a[0].is<Class>()) {
        vm.raise(vm.b.TypeError, "super() argument 1 must be a type");
    }
    Super* s = vm.alloc<Super>();
    s->start = a[0].as<Class>();
    s->self  = a[1];
    return obj(s);
}

// =============================================================================
// Builtin functions
// =============================================================================

// open(file, mode='r', ...): io.open (the io module of the standard library, imported on first
// use; without the library a ModuleNotFoundError)
static TValue fn_open(VM& vm, TValue, CallArgs const& args) {
    TValue io = vm.import_library("io", "open()");
    Pin    pin(vm, {io});
    TValue open = vm.getattr(io, vm.intern("open"));
    pin.add(open);
    return vm.call(open, args);
}

// input(prompt=''): the prompt on sys.stdout, a line of the standard input (the Input
// capability, or the stream the host gives: VM::in) without its newline
static TValue fn_input(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "input");
    if (a.size() > 1) {
        vm.raise(vm.b.TypeError, "input expected at most 1 argument, got " + std::to_string(a.size()));
    }
    if (a.size() == 1) {
        TValue file = vm.sys_attr("stdout");
        if (file.same(vm.sys_stdout)) {
            std::string text = vm.to_str(a[0]);
            // the output limit is checked before the write (VM::may_write)
            vm.may_write(text.size());
            *vm.out << text;
            vm.count_output(text.size());
            vm.out->flush();
        } else if (!file.is_none() && !file.is_undef()) {
            vm.write_to(file, vm.to_str(a[0]));
        }
    }
    // a replaced sys.stdin: its readline()
    TValue stdin_file = vm.sys_attr("stdin");
    if (stdin_file.is_undef() || stdin_file.is_none()) {
        vm.raise(vm.b.RuntimeError, "input(): lost sys.stdin");
    }
    if (!stdin_file.same(vm.sys_stdin)) {
        TValue readline = vm.getattr(stdin_file, vm.intern("readline"));
        Pin    pin(vm, {readline});
        TValue got = vm.call(readline, {});
        if (!got.is<String>()) {
            vm.raise(vm.b.TypeError, "object.readline() returned non-string");
        }
        std::string text = got.as<String>()->data;
        if (text.empty()) {
            vm.raise(vm.b.EOFError, "EOF when reading a line");
        }
        if (text.back() == '\n') {
            text.pop_back();
        }
        return vm.str(text);
    }
    std::string line;
    if (!vm.read_input_line(line)) {
        vm.raise(vm.b.EOFError, "EOF when reading a line");
    }
    return vm.str(line);
}

// print(*objects, sep=' ', end='\n', file=sys.stdout, flush=False)
static TValue fn_print(VM& vm, TValue, CallArgs const& args) {
    Fn          a(vm, args, "print");
    std::string sep  = " ";
    std::string end  = "\n";
    if (TValue const* v = a.kw("sep"); v && !v->is_none()) {
        if (!v->is<String>()) {
            vm.raise(vm.b.TypeError, "sep must be None or a string, not " + vm.type_name(*v));
        }
        sep = v->as<String>()->data;
    }
    if (TValue const* v = a.kw("end"); v && !v->is_none()) {
        if (!v->is<String>()) {
            vm.raise(vm.b.TypeError, "end must be None or a string, not " + vm.type_name(*v));
        }
        end = v->as<String>()->data;
    }
    TValue file = TValue::none();
    if (TValue const* v = a.kw("file")) {
        file = *v;
    }
    if (file.is_none()) {
        file = vm.sys_attr("stdout");
        if (file.is_undef()) {
            vm.raise(vm.b.RuntimeError, "lost sys.stdout");
        }
        if (file.is_none()) {
            return TValue::none();  // python prints nothing
        }
    }
    bool flush = false;
    if (TValue const* v = a.kw("flush"); v && vm.truthy(*v)) {
        flush = true;
    }

    // the standard streams get the whole line, a python file object a write per piece
    if (file.same(vm.sys_stdout) || file.same(vm.sys_stderr)) {
        std::string line;
        for (int i = 0; i < a.size(); i++) {
            if (i > 0) {
                line += sep;
            }
            line += vm.to_str(a[i]);
        }
        line += end;
        std::ostream& stream = file.same(vm.sys_stdout) ? *vm.out : *vm.err;
        // the output limit is checked before the write: a `print("x" * 10 ** 8)` of a sandbox
        // does not write its 100 MB before the limit is reported (VM::may_write)
        vm.may_write(line.size());
        stream << line;
        vm.count_output(line.size());
        if (flush) {
            stream.flush();
        }
        // a host (the JSPI bundle of wasm) shows the output while a long program runs
        loop_yield(vm);
        return TValue::none();
    }
    for (int i = 0; i < a.size(); i++) {
        if (i > 0) {
            vm.write_to(file, sep);
        }
        vm.write_to(file, vm.to_str(a[i]));
    }
    vm.write_to(file, end);
    if (flush) {
        vm.call(vm.getattr(file, vm.intern("flush")), {});
    }
    return TValue::none();
}

static TValue fn_len(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "len");
    a.count(1, 1);
    return TValue::integer(vm.len(a[0]));
}

// The frame of the python function calling a builtin
static Frame* calling_frame(VM& vm) {
    return vm.frames.empty() ? nullptr : vm.frames.back();
}

// globals(): the global namespace of the calling code (the dict itself, writes are visible)
static TValue fn_globals(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "globals");
    a.count(0, 0);
    Frame* frame = calling_frame(vm);
    if (frame == nullptr || frame->globals == nullptr) {
        return TValue::object(vm.new_dict());
    }
    return TValue::object(frame->globals);
}

// python 3.12 inlines the list, set and dict comprehensions: their captures are not cells
static bool is_comprehension(Proto* p) {
    return p->name == "<listcomp>" || p->name == "<setcomp>" || p->name == "<dictcomp>";
}

// the upvalue `index` of `proto` (a comprehension) is captured by a function nested in it
static bool upvalue_captured(Proto* proto, int index) {
    for (Proto* child: proto->protos) {
        for (std::size_t k = 0; k < child->upvals.size(); k++) {
            UpvalDesc const& u = child->upvals[k];
            if (!u.instack && u.index == index &&
                (!is_comprehension(child) || upvalue_captured(child, int(k)))) {
                return true;
            }
        }
    }
    return false;
}

// the registers of `proto` that are python cell variables (captured by a nested function)
static std::vector<bool> cell_registers(Proto* proto) {
    std::vector<bool> cells(proto->regnames.size(), false);
    for (Proto* child: proto->protos) {
        for (std::size_t k = 0; k < child->upvals.size(); k++) {
            UpvalDesc const& u = child->upvals[k];
            if (u.instack && u.index < cells.size() &&
                (!is_comprehension(child) || upvalue_captured(child, int(k)))) {
                cells[u.index] = true;
            }
        }
    }
    return cells;
}

// locals(): the namespace at module and class level. Inside a function, python's f_locals:
// one dict per frame, updated by every call (the unbound variables are removed), in the
// order of co_varnames (the parameters, then the other locals), then the cell variables that
// are not parameters and the free variables (each sorted by name, like the compiler)
static TValue fn_locals(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "locals");
    a.count(0, 0);
    return frame_locals(vm, calling_frame(vm));
}

// locals() of a frame (frame.f_locals)
TValue frame_locals(VM& vm, Frame* frame) {
    if (frame == nullptr) {
        return TValue::object(vm.new_dict());
    }
    // the variables of the inlined comprehensions running at the current instruction (the
    // innermost one for a name), the names of the other ones
    std::vector<CompLocal const*> active;
    std::set<std::string>         inactive;
    if (frame->proto != nullptr) {
        int pc = frame->pc - 1;
        for (CompLocal const& c: frame->proto->comp_locals) {
            if (pc < c.start || pc >= c.end) {
                inactive.insert(c.name);
                continue;
            }
            bool add = true;
            for (CompLocal const*& other: active) {
                if (other->name == c.name) {
                    if (c.start > other->start) {
                        other = &c;
                    }
                    add = false;
                }
            }
            if (add) {
                active.push_back(&c);
            }
        }
    }
    if (!frame->ns_mapping.is_undef() && active.empty()) {
        return frame->ns_mapping;  // the mapping of a __prepare__
    }
    Dict* ns = frame->ns;
    if (ns == nullptr && frame->proto != nullptr && frame->proto->is_module) {
        ns = frame->globals;
    }
    if (ns != nullptr) {
        if (active.empty()) {
            return TValue::object(ns);
        }
        // in a comprehension of a module or class body: a new dict with its variables
        Dict* out  = vm.new_dict();
        out->table = ns->table;
        for (CompLocal const* c: active) {
            TValue value = frame->regs[std::size_t(c->reg)];
            if (!value.is_undef()) {
                out->table.set(vm.str(c->name), value);
            }
        }
        return TValue::object(out);
    }
    if (frame->locals == nullptr) {
        frame->locals = vm.new_dict();
    }
    Dict* out = frame->locals;
    if (frame->proto == nullptr) {
        return TValue::object(out);
    }
    Proto*                          proto = frame->proto;
    std::vector<std::string> const& names = proto->regnames;
    std::vector<bool>               cells = cell_registers(proto);
    int                             nparams = int(proto->params.size()) + (proto->has_vararg ? 1 : 0) +
                      (proto->has_kwarg ? 1 : 0);

    // name, value (undef: unbound)
    std::vector<std::pair<std::string, TValue>> varnames, cellvars, freevars;
    std::set<std::string>                       shadowed;
    for (CompLocal const* c: active) {
        shadowed.insert(c->name);
    }
    std::size_t next_comp = 0;
    std::stable_sort(active.begin(), active.end(), [](CompLocal const* x, CompLocal const* y) {
        return x->slot < y->slot;
    });
    for (std::size_t i = 0; i < names.size() && i < frame->regs.size(); i++) {
        while (next_comp < active.size() && active[next_comp]->slot <= int(i)) {
            CompLocal const* c = active[next_comp++];
            varnames.emplace_back(c->name, frame->regs[std::size_t(c->reg)]);
        }
        if (names[i].empty()) {
            continue;
        }
        inactive.erase(names[i]);
        if (shadowed.count(names[i])) {
            continue;
        }
        bool cell = cells[i] && int(i) >= nparams;
        (cell ? cellvars : varnames).emplace_back(names[i], frame->regs[i]);
    }
    while (next_comp < active.size()) {
        CompLocal const* c = active[next_comp++];
        varnames.emplace_back(c->name, frame->regs[std::size_t(c->reg)]);
    }
    // the variables of the comprehensions that are not running
    for (std::string const& name: inactive) {
        if (!shadowed.count(name)) {
            out->table.erase(vm.str(name));
        }
    }
    if (frame->closure != nullptr) {
        for (std::size_t i = 0; i < proto->upvals.size() && i < frame->closure->upvals.size(); i++) {
            std::string const& name = proto->upvals[i].name;
            if (name.empty() || name.compare(0, 3, "LY_") == 0) {
                continue;  // a temporary of the lowering
            }
            UpVal* uv = frame->closure->upvals[i];
            freevars.emplace_back(name, uv != nullptr && uv->v != nullptr ? *uv->v : TValue::undef());
        }
    }
    auto by_name = [](auto const& x, auto const& y) { return x.first < y.first; };
    std::stable_sort(cellvars.begin(), cellvars.end(), by_name);
    std::stable_sort(freevars.begin(), freevars.end(), by_name);
    for (auto const* group: {&varnames, &cellvars, &freevars}) {
        for (auto const& [name, value]: *group) {
            if (value.is_undef()) {
                out->table.erase(vm.str(name));
            } else {
                out->table.set(vm.str(name), value);
            }
        }
    }
    return TValue::object(out);
}

static TValue fn_repr(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "repr");
    a.count(1, 1);
    return vm.str(vm.repr(a[0]));
}

static TValue fn_ascii(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "ascii");
    a.count(1, 1);
    return vm.str(ascii_escape(vm.repr(a[0])));
}

static TValue fn_isinstance(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "isinstance");
    a.count(2, 2);
    return TValue::boolean(vm.isinstance_any(a[0], a[1]));
}

static TValue fn_issubclass(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "issubclass");
    a.count(2, 2);
    if (!a[0].is<Class>()) {
        vm.raise(vm.b.TypeError, "issubclass() arg 1 must be a class");
    }
    return TValue::boolean(vm.issubclass_any(a[0].as<Class>(), a[1]));
}

static TValue fn_hasattr(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "hasattr");
    a.count(2, 2);
    return TValue::boolean(vm.hasattr(a[0], str_arg(vm, a[1], "hasattr")));
}

static TValue fn_getattr(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "getattr");
    a.count(2, 3);
    String* name = str_arg(vm, a[1], "getattr");
    if (a.size() == 3) {
        TValue out;
        try {
            if (vm.try_getattr(a[0], name, out)) {
                return out;
            }
        } catch (ScriptError& err) {
            if (!vm.isinstance(err.exception, vm.b.AttributeError)) {
                throw;
            }
        }
        return a[2];
    }
    return vm.getattr(a[0], name);
}

static TValue fn_setattr(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "setattr");
    a.count(3, 3);
    vm.setattr(a[0], str_arg(vm, a[1], "setattr"), a[2]);
    return TValue::none();
}

static TValue fn_delattr(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "delattr");
    a.count(2, 2);
    vm.delattr(a[0], str_arg(vm, a[1], "delattr"));
    return TValue::none();
}

static TValue fn_getitem(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "getitem");
    a.count(2, 2);
    return vm.getitem(a[0], a[1]);
}

static TValue fn_setitem(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "setitem");
    a.count(3, 3);
    vm.setitem(a[0], a[1], a[2]);
    return TValue::none();
}

static TValue fn_delitem(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "delitem");
    a.count(2, 2);
    vm.delitem(a[0], a[1]);
    return TValue::none();
}

static TValue fn_iter(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "iter");
    a.count(1, 2);
    if (a.size() == 2) {
        Iterator* it  = vm.alloc<Iterator>();
        it->iter_kind = IterKind::Callable;
        it->fn        = a[0];
        it->source    = a[1];
        return obj(it);
    }
    return vm.iter(a[0]);
}

static TValue fn_next(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "next");
    a.count(1, 2);
    TValue out;
    TValue method;
    if (a[0].is<Instance>() && vm.special(a[0], vm.names.__next__, method)) {
        // the StopIteration of a user __next__ is propagated with its value
        if (a.size() == 1) {
            return vm.call(method, {});
        }
        try {
            return vm.call(method, {});
        } catch (ScriptError& err) {
            if (vm.isinstance(err.exception, vm.b.StopIteration)) {
                return a[1];
            }
            throw;
        }
    }
    if (vm.next(a[0], out)) {
        return out;
    }
    if (a.size() == 2) {
        return a[1];
    }
    TValue exc = vm.make_exception(vm.b.StopIteration, "");
    if (a[0].is<Generator>() && !a[0].as<Generator>()->retval.is_none()) {
        TValue value = a[0].as<Generator>()->retval;
        vm.set_exc_args(exc, {value});
        exc.as<Instance>()->attrs().set(obj(vm.names.value), value);
    } else {
        exc.as<Instance>()->attrs().set(obj(vm.names.value), TValue::none());
    }
    vm.raise_value(exc);
}

static TValue fn_abs(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "abs");
    a.count(1, 1);
    TValue v = a[0];
    TValue method;
    if (vm.user_special(v, vm.names.__abs__, method)) {
        return vm.call(method, {});
    }
    v = vm.plain(v);
    if (v.is_integral()) {
        if (v.as_int() == INT64_MIN) {
            return vm.make_int(lython::BigInt(v.as_int()).abs());
        }
        return TValue::integer(std::llabs(v.as_int()));
    }
    if (v.is_float()) {
        return TValue::number(std::fabs(v.f));
    }
    if (v.is<Long>()) {
        return vm.make_int(v.as<Long>()->value.abs());
    }
    if (v.is<Complex>()) {
        return TValue::number(std::hypot(v.as<Complex>()->real, v.as<Complex>()->imag));
    }
    if (vm.special(v, vm.names.__abs__, method)) {
        return vm.call(method, {});
    }
    vm.raise(vm.b.TypeError, "bad operand type for abs(): '" + vm.type_name(v) + "'");
}

// GC safe: the key calls collect
static TValue minmax(VM& vm, CallArgs const& args, bool is_max, const char* name) {
    GCSafe safe(vm);
    Fn     a(vm, args, name);
    if (a.size() == 0) {
        vm.raise(vm.b.TypeError, std::string(name) + " expected at least 1 argument, got 0");
    }
    std::vector<TValue> items;
    PinVector           pin_items(vm, items);
    if (a.size() == 1) {
        items = vm.to_vector(a[0]);
    } else {
        items.assign(args.pos, args.pos + args.npos);
    }

    TValue const* key = a.kw("key");
    if (items.empty()) {
        if (TValue const* def = a.kw("default")) {
            return *def;
        }
        vm.raise(vm.b.ValueError, std::string(name) + "() iterable argument is empty");
    }

    bool has_key = key && !key->is_none();
    // best_key ([0]) and the key ([1]) are pinned: a key or user __lt__ call may collect
    TValue   best = items[0];
    Pin      keys(vm, {has_key ? vm.call_rooted(*key, {best}) : best, TValue::none()});
    DunderGC dunder_gc(vm);
    for (std::size_t i = 1; i < items.size(); i++) {
        TValue k      = has_key ? vm.call_rooted(*key, {items[i]}) : items[i];
        keys[1]       = k;
        bool   better = is_max ? vm.less(keys[0], k) : vm.less(k, keys[0]);
        if (better) {
            best    = items[i];
            keys[0] = k;
        }
    }
    return best;
}

static TValue fn_min(VM& vm, TValue, CallArgs const& args) { return minmax(vm, args, false, "min"); }
static TValue fn_max(VM& vm, TValue, CallArgs const& args) { return minmax(vm, args, true, "max"); }

// GC safe: next() may collect, the iterator and the total are pinned
static TValue fn_sum(VM& vm, TValue, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "sum");
    a.count(1, 2);
    Pin    held(vm, {vm.iter(a[0]), a.arg(1, "start", TValue::integer(0))});
    TValue it = held[0];
    TValue v;
    while (vm.next(it, v)) {
        TValue& total = held[1];
        int64_t r;
        if (total.is_int() && v.is_int() && !LY_ADD_OVERFLOW(total.i, v.i, &r)) {
            total.i = r;
        } else {
            TValue t = vm.binop(OpCode::ADD, total, v);
            held[1]  = t;
        }
    }
    return held[1];
}

static TValue fn_any(VM& vm, TValue, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "any");
    a.count(1, 1);
    Pin    pin(vm, {vm.iter(a[0])});  // next() may collect
    TValue it = pin[0];
    TValue v;
    while (vm.next(it, v)) {
        if (vm.truthy(v)) {
            return TValue::boolean(true);
        }
    }
    return TValue::boolean(false);
}

static TValue fn_all(VM& vm, TValue, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "all");
    a.count(1, 1);
    Pin    pin(vm, {vm.iter(a[0])});  // next() may collect
    TValue it = pin[0];
    TValue v;
    while (vm.next(it, v)) {
        if (!vm.truthy(v)) {
            return TValue::boolean(false);
        }
    }
    return TValue::boolean(true);
}

// enumerate(iterable, start=0): python's vectorcall checks the keywords by their order
static TValue fn_enumerate(VM& vm, TValue, CallArgs const& args) {
    int  n       = args.npos + args.nkw;
    auto keyword = [&](int k, const char* expected) {
        std::string const& name = args.kwnames[k].as<String>()->data;
        if (name != expected) {
            vm.raise(vm.b.TypeError, "'" + name + "' is an invalid keyword argument for enumerate()");
        }
        return args.kw[k];
    };
    TValue iterable;
    TValue start = TValue::integer(0);
    if (n == 2 && args.nkw == 2) {
        // enumerate(start=1, iterable=x)
        int first = args.kwnames[0].as<String>()->data == "start" ? 1 : 0;
        iterable  = keyword(first, "iterable");
        start     = keyword(1 - first, "start");
    } else if (n == 2) {
        iterable = args.npos > 0 ? args.pos[0] : keyword(0, "iterable");
        start    = args.npos > 1 ? args.pos[1] : keyword(0, "start");
    } else if (n == 1) {
        iterable = args.npos > 0 ? args.pos[0] : keyword(0, "iterable");
    } else if (args.npos == 0) {
        vm.raise(vm.b.TypeError, "enumerate() missing required argument 'iterable'");
    } else {
        vm.raise(vm.b.TypeError, "enumerate() takes at most 2 arguments (" + std::to_string(n) + " given)");
    }
    Iterator* it  = vm.alloc<Iterator>();
    it->iter_kind = IterKind::Enumerate;
    it->subs.push_back(vm.iter(iterable));
    it->index = int_arg(vm, start, "enumerate");
    return obj(it);
}

static TValue fn_zip(VM& vm, TValue, CallArgs const& args) {
    Fn        a(vm, args, "zip");
    Iterator* it  = vm.alloc<Iterator>();
    it->iter_kind = IterKind::Zip;
    for (int i = 0; i < a.size(); i++) {
        it->subs.push_back(vm.iter(a[i]));
    }
    // zip(strict=True): the iterables of different lengths are a ValueError
    if (TValue const* strict = a.kw("strict")) {
        it->stop = vm.truthy(*strict) ? 1 : 0;
    }
    return obj(it);
}

static TValue fn_map(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "map");
    if (a.size() < 2) {
        vm.raise(vm.b.TypeError, "map() must have at least two arguments.");
    }
    Iterator* it  = vm.alloc<Iterator>();
    it->iter_kind = IterKind::Map;
    it->fn        = a[0];
    for (int i = 1; i < a.size(); i++) {
        it->subs.push_back(vm.iter(a[i]));
    }
    return obj(it);
}

static TValue fn_filter(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "filter");
    a.count(2, 2);
    Iterator* it  = vm.alloc<Iterator>();
    it->iter_kind = IterKind::Filter;
    it->fn        = a[0];
    it->subs.push_back(vm.iter(a[1]));
    return obj(it);
}

// GC safe: the caller pins items, the key and user __lt__ calls collect
static void sort_values(VM& vm, std::vector<TValue>& items, TValue key, bool reverse) {
    std::vector<TValue> keys;
    PinVector           pin(vm, keys);
    bool                has_key = !key.is_none() && !key.is_undef();
    if (has_key) {
        keys.reserve(items.size());
        for (TValue const& v: items) {
            vm.step();  // a long sort does not return to a safe point (VM::step)
            TValue k = vm.call_rooted(key, {v});
            keys.push_back(k);
        }
    } else {
        keys = items;
    }

    // the order holds indexes: the user __lt__ calls can collect
    std::vector<std::size_t> order(items.size());
    std::iota(order.begin(), order.end(), 0);
    DunderGC dunder_gc(vm);
    std::stable_sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) {
        vm.step();
        return reverse ? vm.less(keys[y], keys[x]) : vm.less(keys[x], keys[y]);
    });

    std::vector<TValue> sorted;
    sorted.reserve(items.size());
    for (std::size_t i: order) {
        sorted.push_back(items[i]);
    }
    items = std::move(sorted);
}

static TValue fn_sorted(VM& vm, TValue, CallArgs const& args) {
    GCSafe safe(vm);
    Fn     a(vm, args, "sorted");
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, "sorted expected 1 argument, got " + std::to_string(args.npos));
    }
    {
        // python checks the keywords after the iterable, as those of list.sort
        CallArgs            call = args;
        std::vector<TValue> storage;
        vm.check_keywords("sort: key reverse", "", "sorted", call, storage);
    }
    std::vector<TValue> items = vm.to_vector(a[0]);
    PinVector           pin(vm, items);
    TValue const* key     = a.kw("key");
    TValue const* reverse = a.kw("reverse");
    sort_values(vm, items, key ? *key : TValue::none(), reverse && vm.truthy(*reverse));
    return obj(vm.new_list(std::move(items)));
}

static TValue fn_reversed(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "reversed");
    a.count(1, 1);
    TValue v = a[0];
    // an instance, an instance of a subclass of a builtin type or a class whose metaclass
    // defines __reversed__
    TValue method;
    if (vm.special(v, vm.intern("__reversed__"), method) || vm.user_special(v, vm.intern("__reversed__"), method)) {
        return vm.call(method, {});
    }
    // dicts, their views and mappingproxies iterate their table backwards
    if (v.is<Dict>() || v.is<DictView>() || v.is<MappingProxy>()) {
        Iterator* it  = vm.alloc<Iterator>();
        it->iter_kind = IterKind::TableReversed;
        it->step      = 0;  // keys
        HashTable* table = nullptr;
        if (v.is<Dict>()) {
            it->source = v;
            table      = &v.as<Dict>()->table;
        } else if (v.is<DictView>()) {
            it->source = obj(v.as<DictView>()->dict);
            it->step   = v.as<DictView>()->mode;
            table      = &v.as<DictView>()->dict->table;
        } else {
            it->source = v.as<MappingProxy>()->source();
            table      = &v.as<MappingProxy>()->table();
        }
        // the size is checked from the creation of the iterator on
        it->stop  = int64_t(table->size());
        it->index = int64_t(table->entries.size()) - 1;
        return obj(it);
    }
    if (v.is<Set>()) {
        vm.raise(vm.b.TypeError, "'" + vm.type_name(v) + "' object is not reversible");
    }
    // range(start + (len - 1) * step, start - step, -step) without len() (it may not fit)
    if (v.is<Range>()) {
        BigRange r    = vm.range_values(v.as<Range>());
        auto     last = r.start + (r.length - lython::BigInt(1)) * r.step;
        if (r.length.is_zero()) {
            last = r.start;
        }
        return vm.iter(obj(vm.new_range(last, r.length.is_zero() ? r.start : r.start - r.step, -r.step)));
    }
    Iterator* it  = vm.alloc<Iterator>();
    it->iter_kind = IterKind::Reversed;
    it->source    = v;
    it->index     = vm.len(v) - 1;
    return obj(it);
}

static TValue fn_round(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "round");
    a.count(1, 2);
    TValue digits = a.arg(1, "ndigits");
    // the __round__ of a user class (or of a user subclass of int / float)
    {
        TValue  method;
        String* name = vm.intern("__round__");
        if (vm.user_special(a[0], name, method) || vm.special(a[0], name, method)) {
            return a.size() + (a.kw("ndigits") != nullptr ? 1 : 0) > 1 ? vm.call(method, {digits}) : vm.call(method, {});
        }
        if (a[0].is<Instance>()) {
            vm.raise(vm.b.TypeError, "type " + vm.type_name(a[0]) + " doesn't define __round__ method");
        }
    }
    TValue v = vm.plain(a[0]);
    if (v.is<Long>() && (digits.is_none() || int_arg(vm, digits, "round") >= 0)) {
        return v;
    }
    if (v.is_integral()) {
        if (digits.is_none() || digits.as_int() >= 0) {
            return TValue::integer(v.as_int());
        }
        int64_t p = 1;
        for (int64_t i = 0; i < -digits.as_int(); i++) {
            p *= 10;
        }
        double r = std::nearbyint(double(v.as_int()) / double(p));
        return TValue::integer(int64_t(r) * p);
    }
    double x = float_arg(vm, v, "round");
    if (digits.is_none()) {
        // banker's rounding like python
        double r = std::nearbyint(x);
        return TValue::integer(int64_t(r));
    }
    int64_t n = digits.as_int();
    char    buf[512];
    snprintf(buf, sizeof(buf), "%.*f", int(std::max<int64_t>(n, 0)), x);
    if (n >= 0) {
        return TValue::number(std::strtod(buf, nullptr));
    }
    double p = std::pow(10.0, double(-n));
    return TValue::number(std::nearbyint(x / p) * p);
}

static TValue fn_divmod(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "divmod");
    a.count(2, 2);
    // the __divmod__ / __rdivmod__ of the user classes (the right operand first when its class
    // is a subclass of the class of the left one)
    TValue  lhs = a[0], rhs = a[1];
    bool    user_l = lhs.is<Instance>() || (lhs.is_obj() && lhs.o->subclass != nullptr);
    bool    user_r = rhs.is<Instance>() || (rhs.is_obj() && rhs.o->subclass != nullptr);
    if (user_l || user_r) {
        String* name    = vm.intern("__divmod__");
        String* rname   = vm.intern("__rdivmod__");
        Class*  lcls    = vm.class_of(lhs);
        Class*  rcls    = vm.class_of(rhs);
        bool    r_first = user_r && lcls != rcls && vm.issubclass(rcls, lcls);
        TValue  method;
        auto    try_side = [&](TValue self, String* dunder, TValue other, TValue& out) {
            if (vm.user_special(self, dunder, method) || vm.special(self, dunder, method)) {
                out = vm.call(method, {other});
                return !vm.is_not_implemented(out);
            }
            return false;
        };
        TValue out;
        if (r_first && try_side(rhs, rname, lhs, out)) {
            return out;
        }
        if (try_side(lhs, name, rhs, out)) {
            return out;
        }
        if (!r_first && lcls != rcls && try_side(rhs, rname, lhs, out)) {
            return out;
        }
        if (lhs.is<Instance>() || rhs.is<Instance>()) {
            vm.raise(vm.b.TypeError, "unsupported operand type(s) for divmod(): '" + vm.type_name(lhs) + "' and '" +
                                         vm.type_name(rhs) + "'");
        }
    }
    TValue q = vm.binop(OpCode::IDIV, a[0], a[1]);
    TValue r = vm.binop(OpCode::MOD, a[0], a[1]);
    return obj(vm.new_tuple({q, r}));
}

static TValue fn_pow(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "pow");
    a.count(2, 3);
    if (a.size() == 3 && !a[2].is_none()) {
        for (int i = 0; i < 3; i++) {
            if (!a[i].is_integral() && !a[i].is<Long>()) {
                vm.raise(vm.b.TypeError, "pow() 3rd argument not allowed unless all arguments are integers");
            }
        }
        using lython::BigInt;
        auto   big  = [](TValue v) { return v.is<Long>() ? v.as<Long>()->value : BigInt(v.as_int()); };
        BigInt base = big(a[0]), exp = big(a[1]), mod = big(a[2]), q, r;
        if (mod.is_zero()) {
            vm.raise(vm.b.ValueError, "pow() 3rd argument cannot be 0");
        }
        // the result has the sign of the modulus (floor division), like CPython
        bool   negative_mod = mod.negative();
        BigInt m            = mod.abs();
        BigInt::divmod(base, m, q, base);
        if (exp.negative()) {
            // the inverse of base modulo m (extended Euclid), then the positive power
            BigInt old_r = base, cur_r = m, old_s(1), cur_s(0);
            while (!cur_r.is_zero()) {
                BigInt::divmod(old_r, cur_r, q, r);
                old_r = cur_r;
                cur_r = r;
                BigInt s = old_s - q * cur_s;
                old_s    = cur_s;
                cur_s    = s;
            }
            if (old_r != BigInt(1) && m != BigInt(1)) {
                vm.raise(vm.b.ValueError, "base is not invertible for the given modulus");
            }
            BigInt::divmod(old_s, m, q, base);
            exp = -exp;
        }
        BigInt result(1);
        while (!exp.is_zero()) {
            if (!(exp & BigInt(1)).is_zero()) {
                BigInt::divmod(result * base, m, q, result);
            }
            exp = exp.shr(1);
            BigInt::divmod(base * base, m, q, base);
        }
        BigInt::divmod(result, m, q, result);
        if (negative_mod && !result.is_zero()) {
            result = result - m;
        }
        return vm.make_int(result);
    }
    return vm.binop(OpCode::POW, a[0], a[1]);
}

static TValue fn_hash(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "hash");
    a.count(1, 1);
    return TValue::integer(int64_t(vm.hash(a[0])));
}

static TValue fn_id(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "id");
    a.count(1, 1);
    if (a[0].is_obj()) {
        return TValue::integer(int64_t(uintptr_t(a[0].o)));
    }
    return TValue::integer(int64_t(vm.hash(a[0])));
}

static TValue fn_chr(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "chr");
    a.count(1, 1);
    int64_t cp = int_arg(vm, a[0], "chr");
    if (cp < 0 || cp > 0x10FFFF) {
        vm.raise(vm.b.ValueError, "chr() arg not in range(0x110000)");
    }
    return vm.str(utf8_encode(uint32_t(cp)));
}

static TValue fn_ord(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "ord");
    a.count(1, 1);
    String* s = str_arg(vm, a[0], "ord");
    if (s->length != 1) {
        vm.raise(vm.b.TypeError, "ord() expected a character, but string of length " + std::to_string(s->length) + " found");
    }
    return TValue::integer(utf8_decode(s->data));
}

static TValue int_to_base(VM& vm, CallArgs const& args, char type, const char* name) {
    Fn a(vm, args, name);
    a.count(1, 1);
    FormatSpec spec;
    spec.alternate = true;
    spec.type      = type;
    if (a[0].is<Long>()) {
        return vm.str(format_big(vm, a[0].as<Long>()->value, spec));
    }
    return vm.str(format_int(vm, int_arg(vm, a[0], name), spec));
}

static TValue fn_hex(VM& vm, TValue, CallArgs const& args) { return int_to_base(vm, args, 'x', "hex"); }
static TValue fn_oct(VM& vm, TValue, CallArgs const& args) { return int_to_base(vm, args, 'o', "oct"); }
static TValue fn_bin(VM& vm, TValue, CallArgs const& args) { return int_to_base(vm, args, 'b', "bin"); }

static TValue fn_format(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "format");
    a.count(1, 2);
    std::string spec = a.size() == 2 ? str_arg(vm, a[1], "format")->data : "";
    return vm.str(vm.format(a[0], spec));
}

static TValue fn_callable(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "callable");
    a.count(1, 1);
    TValue v = a[0];
    if (!v.is_obj()) {
        return TValue::boolean(false);
    }
    switch (v.o->kind) {
    case ObjType::Closure:
    case ObjType::Native:
    case ObjType::BoundMethod:
    case ObjType::WeakRef:
    case ObjType::Class: return TValue::boolean(true);
    case ObjType::Instance: return TValue::boolean(vm.lookup(v.as<Instance>()->cls, vm.names.__call__) != nullptr);
    default: return TValue::boolean(false);
    }
}

static TValue fn_vars(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "vars");
    a.count(1, 1);
    TValue dict;
    if (!vm.try_getattr(a[0], vm.names.__dict__, dict)) {
        vm.raise(vm.b.TypeError, "vars() argument must have __dict__ attribute");
    }
    return dict;
}

// object.__dir__: the names of the namespace of v, of its class and bases (unsorted)
static std::vector<TValue> default_dir(VM& vm, TValue v) {
    std::vector<TValue> names;
    auto add_keys = [&](HashTable& seen, HashTable const& table) {
        for (auto const& e: table.entries) {
            if (e.alive) {
                seen.set(e.key, TValue::none());
            }
        }
    };
    if (v.is<Module>()) {
        for (auto const& e: v.as<Module>()->globals->table.entries) {
            if (e.alive) {
                names.push_back(e.key);
            }
        }
        return names;
    }
    HashTable seen;
    auto      add_class = [&](Class* cls) {
        for (Class* base: cls->mro) {
            add_keys(seen, base->dict);
        }
    };
    if (v.is<Instance>()) {
        add_keys(seen, v.as<Instance>()->attrs());
    } else if (v.is<Closure>() && v.as<Closure>()->dict != nullptr) {
        add_keys(seen, v.as<Closure>()->dict->table);
    } else if (v.is_obj() && v.o->subclass_attrs != nullptr) {
        add_keys(seen, v.o->subclass_attrs->table);
    }
    if (v.is<Class>()) {
        add_class(v.as<Class>());
    } else {
        seen.set(obj(vm.intern("__class__")), TValue::none());
        add_class(vm.class_of(v));
    }
    for (auto const& e: seen.entries) {
        if (e.alive) {
            names.push_back(e.key);
        }
    }
    return names;
}

// dir(): the sorted names of the calling scope, or the attributes of an object
// (its __dir__, else its own namespace and the one of its class and bases)
static TValue fn_dir(VM& vm, TValue self, CallArgs const& args) {
    Fn a(vm, args, "dir");
    if (a.size() > 1) {
        vm.raise(vm.b.TypeError, "dir expected at most 1 argument, got " + std::to_string(a.size()));
    }
    std::vector<TValue> names;
    auto sorted = [&](std::vector<TValue> items) {
        sort_values(vm, items, TValue::none(), false);
        return obj(vm.new_list(std::move(items)));
    };

    if (args.size() == 0) {
        TValue ns = fn_locals(vm, self, args);
        for (auto const& e: ns.as<Dict>()->table.entries) {
            if (e.alive) {
                names.push_back(e.key);
            }
        }
        return sorted(std::move(names));
    }

    TValue v = a[0];
    TValue method;
    if (v.is<Instance>() && vm.special(v, vm.intern("__dir__"), method)) {
        return sorted(vm.to_vector(vm.call(method, {})));
    }
    if (v.is<Module>()) {
        HashTable& globals = v.as<Module>()->globals->table;
        if (TValue const* fn = globals.find_str(vm.intern("__dir__"))) {
            return sorted(vm.to_vector(vm.call(*fn, {})));
        }
    }
    return sorted(default_dir(vm, v));
}


// Helpers introduced by the lowering pass
// ---------------------------------------

static TValue fn_unpack(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__builtin_unpack");
    a.count(2, 2);
    std::vector<TValue> items = vm.to_vector(a[0]);
    int64_t             n     = a[1].as_int();
    if (int64_t(items.size()) < n) {
        vm.raise(vm.b.ValueError,
                 "not enough values to unpack (expected " + std::to_string(n) + ", got " +
                     std::to_string(items.size()) + ")");
    }
    if (int64_t(items.size()) > n) {
        vm.raise(vm.b.ValueError, "too many values to unpack (expected " + std::to_string(n) + ")");
    }
    if (a[0].is<Tuple>()) {
        return a[0];
    }
    return obj(vm.new_tuple(std::move(items)));
}

static TValue fn_unpack_ex(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__builtin_unpack_ex");
    a.count(3, 3);
    std::vector<TValue> items  = vm.to_vector(a[0]);
    std::size_t         before = std::size_t(a[1].as_int());
    std::size_t         after  = std::size_t(a[2].as_int());
    if (items.size() < before + after) {
        vm.raise(vm.b.ValueError,
                 "not enough values to unpack (expected at least " + std::to_string(before + after) + ", got " +
                     std::to_string(items.size()) + ")");
    }
    std::vector<TValue> out(items.begin(), items.begin() + long(before));
    out.push_back(obj(vm.new_list(std::vector<TValue>(items.begin() + long(before), items.end() - long(after)))));
    out.insert(out.end(), items.end() - long(after), items.end());
    return obj(vm.new_tuple(std::move(out)));
}

static TValue fn_is_sequence(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__builtin_is_sequence");
    a.count(1, 1);
    TValue v = a[0];
    return TValue::boolean(v.is<List>() || v.is<Tuple>() || v.is<Range>());
}

static TValue fn_is_mapping(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__builtin_is_mapping");
    a.count(1, 1);
    return TValue::boolean(a[0].is<Dict>());
}

// __match_args__ of a class pattern with `count` positional sub-patterns
static TValue fn_match_args(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__builtin_match_args");
    a.count(2, 2);
    TValue      cls   = a[0];
    std::size_t count = std::size_t(a[1].as_int());
    std::string name  = cls.is<Class>() ? cls.as<Class>()->name : vm.type_name(cls);

    TValue match_args;
    if (!vm.try_getattr(cls, vm.intern("__match_args__"), match_args)) {
        match_args = obj(vm.new_tuple({}));
    }
    if (!match_args.is<Tuple>()) {
        vm.raise(vm.b.TypeError, name + ".__match_args__ must be a tuple (got " + vm.type_name(match_args) + ")");
    }
    std::size_t accepted = match_args.as<Tuple>()->items.size();
    if (accepted < count) {
        vm.raise(vm.b.TypeError,
                 name + "() accepts " + std::to_string(accepted) + " positional sub-pattern" +
                     (accepted == 1 ? "" : "s") + " (" + std::to_string(count) + " given)");
    }
    return match_args;
}

// the keys of a mapping pattern must be unique
static TValue fn_check_keys(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__builtin_check_keys");
    a.count(1, 1);
    std::vector<TValue> keys = vm.to_vector(a[0]);
    for (std::size_t i = 0; i < keys.size(); i++) {
        for (std::size_t j = 0; j < i; j++) {
            if (vm.truthy(vm.compare(OpCode::EQ, keys[j], keys[i]))) {
                vm.raise(vm.b.ValueError, "mapping pattern checks duplicate key (" + vm.repr(keys[i]) + ")");
            }
        }
    }
    return TValue::none();
}

static TValue fn_mapping_rest(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__builtin_mapping_rest");
    a.count(2, 2);
    Dict* rest = vm.new_dict();
    dict_update(vm, rest, a[0]);
    for (TValue const& key: vm.to_vector(a[1])) {
        rest->table.erase(key);
    }
    return obj(rest);
}

// =============================================================================
// Methods
// =============================================================================

#define METHOD(name) static TValue name(VM& vm, TValue bound, CallArgs const& args)

// object
// object.__init__(self): extra arguments are an error, unless the class defines __new__ and
// not __init__ (python's object_init)
METHOD(object_init) {
    TValue self  = bound.is_undef() ? (args.npos > 0 ? args[0] : TValue::none()) : bound;
    int    extra = args.npos - (bound.is_undef() ? 1 : 0);
    if (extra <= 0 && args.nkw == 0) {
        return TValue::none();
    }
    Class*  cls       = vm.class_of(self);
    TValue* init      = vm.lookup(cls, vm.names.__init__);
    TValue* object_in = vm.b.object->dict.find_str(vm.names.__init__);
    if (init != object_in) {
        vm.raise(vm.b.TypeError, "object.__init__() takes exactly one argument (the instance to initialize)");
    }
    if (vm.lookup(cls, vm.names.__new__) == vm.b.object->dict.find_str(vm.names.__new__)) {
        vm.raise(vm.b.TypeError, cls->name + ".__init__() takes exactly one argument (the instance to initialize)");
    }
    return TValue::none();
}

// object.__hash__(self): the identity hash of the objects
METHOD(object_hash) {
    if (bound.is_undef() && args.npos == 0) {
        vm.raise(vm.b.TypeError, "descriptor '__hash__' of 'object' object needs an argument");
    }
    TValue self  = bound.is_undef() ? args[0] : bound;
    int    extra = args.npos - (bound.is_undef() ? 1 : 0);
    if (extra != 0) {
        vm.raise(vm.b.TypeError, "expected 0 arguments, got " + std::to_string(extra));
    }
    if (self.type == VType::Obj) {
        return TValue::integer(int64_t(std::hash<void*>()(self.o)));
    }
    return TValue::integer(int64_t(vm.hash(self)));
}

// The receiver of a method of object or type: the bound value, else the first argument
// (object.__repr__(x)); `n` the number of arguments after it
static TValue receiver(VM& vm, TValue bound, CallArgs const& args, const char* owner, const char* name, int n,
                       TValue const*& rest) {
    if (bound.is_undef()) {
        if (args.npos == 0) {
            vm.raise(vm.b.TypeError, std::string("descriptor '") + name + "' of '" + owner +
                                         "' object needs an argument");
        }
        bound = args[0];
        rest  = args.pos + 1;
    } else {
        rest = args.pos;
    }
    int given = args.npos - int(rest - args.pos);
    if (given != n) {
        vm.raise(vm.b.TypeError, std::string(owner) + "." + name + "() takes exactly " + std::to_string(n) +
                                     " argument" + (n == 1 ? "" : "s") + " (" + std::to_string(given) +
                                     " given)");
    }
    return bound;
}

static String* attribute_name(VM& vm, TValue name) {
    if (!name.is<String>()) {
        vm.raise(vm.b.TypeError, "attribute name must be string, not '" + vm.type_name(name) + "'");
    }
    return name.as<String>();
}

// a builtin value (int, list, ...): its type defines the comparisons in python
static bool is_builtin_value(TValue v) { return !v.is<Instance>(); }

// object.__repr__: <module.Class object at 0x...>, for every value (the builtin types define their
// own __repr__: object.__repr__([1]) is <list object at 0x...>, object.__repr__(int) <type object>)
METHOD(object_repr) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__repr__", 0, rest);
    return vm.str(vm.default_repr(self, true));
}

// object.__str__: type(self).__repr__(self)
METHOD(object_str) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__str__", 0, rest);
    if (!self.is<Instance>() && self.is_obj() && self.o->subclass == nullptr) {
        return vm.str(vm.to_str(self));  // str.__str__, ...
    }
    return vm.str(vm.repr(self));
}

// object.__eq__: identity, else NotImplemented (the builtin types define their own __eq__:
// object.__eq__([1], [1]) is NotImplemented, list.__eq__([1], [1]) True)
METHOD(object_eq) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__eq__", 1, rest);
    return self.same(rest[0]) ? TValue::boolean(true) : vm.not_implemented;
}

// object.__ne__: the inverse of type(self).__eq__
METHOD(object_ne) {
    TValue const* rest  = nullptr;
    TValue        self  = receiver(vm, bound, args, "object", "__ne__", 1, rest);
    TValue        other = rest[0];
    Class*        cls   = vm.class_of(self);
    TValue*       eq    = vm.lookup(cls, vm.names.__eq__);
    TValue        r;
    if (eq == nullptr || eq->same(*vm.b.object->dict.find_str(vm.names.__eq__))) {
        r = self.same(other) ? TValue::boolean(true) : vm.not_implemented;
    } else {
        r = vm.call(vm.bind(*eq, self, cls), {other});
    }
    return vm.is_not_implemented(r) ? r : TValue::boolean(!vm.truthy(r));
}

// object.__lt__, ...: NotImplemented (the builtin types define their own comparisons)
template <OpCode op>
static TValue object_order(VM& vm, TValue bound, CallArgs const& args) {
    const char* name = op == OpCode::LT ? "__lt__" : op == OpCode::LE ? "__le__" : op == OpCode::GT ? "__gt__" : "__ge__";
    TValue const* rest = nullptr;
    receiver(vm, bound, args, "object", name, 1, rest);
    return vm.not_implemented;
}

METHOD(object_format) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__format__", 1, rest);
    if (!rest[0].is<String>()) {
        vm.raise(vm.b.TypeError, "__format__() argument must be str, not " + vm.type_name(rest[0]));
    }
    std::string const& spec = rest[0].as<String>()->data;
    // int.__format__, str.__format__, ... are their own (builtin_format)
    if (!spec.empty()) {
        vm.raise(vm.b.TypeError, "unsupported format string passed to " + vm.type_name(self) + ".__format__");
    }
    return vm.str(vm.to_str(self));
}

METHOD(object_getattribute) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__getattribute__", 1, rest);
    String*       name = attribute_name(vm, rest[0]);
    TValue        out;
    if (!vm.generic_getattr(self, name, out, false)) {
        vm.raise_no_attribute(self, name);
    }
    return out;
}

METHOD(object_setattr) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__setattr__", 2, rest);
    String*       name = attribute_name(vm, rest[0]);
    if (self.is<Class>()) {
        vm.raise(vm.b.TypeError, "can't apply this __setattr__ to type object");
    }
    vm.generic_setattr(self, name, rest[1]);
    return TValue::none();
}

METHOD(object_delattr) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__delattr__", 1, rest);
    String*       name = attribute_name(vm, rest[0]);
    if (self.is<Class>()) {
        vm.raise(vm.b.TypeError, "can't apply this __delattr__ to type object");
    }
    vm.generic_delattr(self, name);
    return TValue::none();
}

static Class* type_receiver(VM& vm, TValue bound, CallArgs const& args, const char* name, int n,
                            TValue const*& rest) {
    TValue self = receiver(vm, bound, args, "type", name, n, rest);
    if (!self.is<Class>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + name + "' requires a 'type' object but received a '" +
                                     vm.type_name(self) + "'");
    }
    return self.as<Class>();
}

METHOD(type_getattribute) {
    TValue const* rest = nullptr;
    Class*        cls  = type_receiver(vm, bound, args, "__getattribute__", 1, rest);
    String*       name = attribute_name(vm, rest[0]);
    TValue        out;
    if (!vm.generic_getattr(obj(cls), name, out, false)) {
        vm.raise_no_attribute(obj(cls), name);
    }
    return out;
}

METHOD(type_setattr) {
    TValue const* rest = nullptr;
    Class*        cls  = type_receiver(vm, bound, args, "__setattr__", 2, rest);
    vm.generic_setattr(obj(cls), attribute_name(vm, rest[0]), rest[1]);
    return TValue::none();
}

METHOD(type_delattr) {
    TValue const* rest = nullptr;
    Class*        cls  = type_receiver(vm, bound, args, "__delattr__", 1, rest);
    vm.generic_delattr(obj(cls), attribute_name(vm, rest[0]));
    return TValue::none();
}

METHOD(type_repr) {
    TValue const* rest = nullptr;
    return vm.str(vm.default_repr(obj(type_receiver(vm, bound, args, "__repr__", 0, rest))));
}

METHOD(object_dir) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__dir__", 0, rest);
    return obj(vm.new_list(default_dir(vm, self)));
}

// object.__sizeof__: the size of the C struct of python's objects (an estimate)
METHOD(object_sizeof) {
    TValue const* rest = nullptr;
    TValue        self = vm.plain(receiver(vm, bound, args, "object", "__sizeof__", 0, rest));
    int64_t       size = 16;
    if (self.is<List>()) {
        size = 40 + 8 * int64_t(self.as<List>()->items.size());
    } else if (self.is<Tuple>()) {
        size = 24 + 8 * int64_t(self.as<Tuple>()->items.size());
    } else if (self.is<String>()) {
        size = 41 + int64_t(self.as<String>()->data.size());
    } else if (self.is<Bytes>()) {
        size = 33 + int64_t(self.as<Bytes>()->data.size());
    } else if (self.is_integral() || self.is_float()) {
        size = self.is_float() ? 24 : 28;
    }
    return TValue::integer(size);
}

// copyreg.__newobj__(cls, *args): cls.__new__(cls, *args)
static TValue fn_newobj(VM& vm, TValue, CallArgs const& args) {
    if (args.npos == 0 || !args[0].is<Class>()) {
        vm.raise(vm.b.TypeError, "__newobj__() needs a class");
    }
    return vm.call(vm.getattr(args[0], vm.names.__new__), args);
}

// object.__reduce_ex__(protocol) / object.__reduce__(): (copyreg.__newobj__, (cls,), state,
// None, None), the state is the __dict__ (None when empty)
static TValue reduce_instance(VM& vm, TValue self) {
    if (!self.is<Instance>() || self.as<Instance>()->cls->is_builtin) {
        vm.raise(vm.b.TypeError, "cannot pickle '" + vm.type_name(self) + "' object");
    }
    Instance* inst  = self.as<Instance>();
    TValue    state = TValue::none();
    if (inst->attrs().size() > 0) {
        Dict* copy  = vm.new_dict();
        copy->table = inst->attrs();
        state       = obj(copy);
    }
    Pin    pin(vm, {state});
    TValue fn = obj(vm.new_native("__newobj__", fn_newobj));
    pin.add(fn);
    TValue cls = obj(vm.new_tuple({obj(inst->cls)}));
    pin.add(cls);
    return obj(vm.new_tuple({fn, cls, state, TValue::none(), TValue::none()}));
}

// object.__getstate__(): the __dict__ of the instance, None when it is empty
METHOD(object_getstate) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__getstate__", 0, rest);
    TValue        dict;
    if (self.is<Instance>() && self.as<Instance>()->attrs().size() > 0 &&
        vm.generic_getattr(self, vm.names.__dict__, dict, false)) {
        return dict;
    }
    return TValue::none();
}

METHOD(object_reduce) {
    TValue const* rest = nullptr;
    return reduce_instance(vm, receiver(vm, bound, args, "object", "__reduce__", 0, rest));
}

METHOD(object_reduce_ex) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "object", "__reduce_ex__", 1, rest);
    // a class overriding __reduce__ is reduced by it
    Class*  cls    = vm.class_of(self);
    TValue* reduce = vm.lookup(cls, vm.intern("__reduce__"));
    if (reduce != nullptr && !reduce->same(*vm.b.object->dict.find_str(vm.intern("__reduce__")))) {
        return vm.call(vm.bind(*reduce, self, cls), {});
    }
    return reduce_instance(vm, self);
}

// function.__call__(*args, **kwargs) (and the builtin functions and the methods): self(...)
METHOD(callable_call) {
    CallArgs rest = args;
    if (bound.is_undef()) {
        if (args.npos == 0) {
            vm.raise(vm.b.TypeError, "descriptor '__call__' needs an argument");
        }
        bound = args[0];
        rest.pos += 1;
        rest.npos -= 1;
    }
    return vm.call(bound, rest);
}

// the descriptor protocol of property, classmethod, staticmethod and the slots
// (member_descriptor): descr.__get__(instance, owner=None), __set__(instance, value),
// __delete__(instance)
static TValue descriptor_receiver(VM& vm, TValue bound, CallArgs const& args, const char* name, int min, int max,
                                  std::vector<TValue>& rest) {
    int first = 0;
    if (bound.is_undef()) {
        if (args.npos == 0) {
            vm.raise(vm.b.TypeError, std::string("descriptor '") + name + "' needs an argument");
        }
        bound = args[0];
        first = 1;
    }
    rest.assign(args.pos + first, args.pos + args.npos);
    if (int(rest.size()) < min || int(rest.size()) > max) {
        vm.raise(vm.b.TypeError, std::string(name) + " expected " + std::to_string(min) +
                                     (min == max ? "" : " to " + std::to_string(max)) + " arguments, got " +
                                     std::to_string(rest.size()));
    }
    return bound;
}

METHOD(descriptor_get) {
    std::vector<TValue> rest;
    TValue              self  = descriptor_receiver(vm, bound, args, "__get__", 1, 2, rest);
    TValue              inst  = rest[0];
    TValue              owner = rest.size() > 1 ? rest[1] : TValue::none();
    if (self.is<ClassMethod>()) {
        Class* cls = owner.is<Class>() ? owner.as<Class>() : vm.class_of(inst);
        if (owner.is_none() && inst.is<Class>()) {
            cls = vm.class_of(inst);
        }
        return vm.bind(self, TValue::object(cls), cls);
    }
    if (self.is<StaticMethod>()) {
        return self.as<StaticMethod>()->fn;
    }
    if (inst.is_none()) {
        return self;
    }
    return vm.bind(self, inst, vm.class_of(inst));
}

METHOD(descriptor_set) {
    std::vector<TValue> rest;
    TValue              self = descriptor_receiver(vm, bound, args, "__set__", 2, 2, rest);
    if (self.is<Member>()) {
        vm.member_set(self.as<Member>(), rest[0], rest[1]);
        return TValue::none();
    }
    Property* p = self.as<Property>();
    if (p->fset.is_none()) {
        vm.raise(vm.b.AttributeError, "property of '" + vm.type_name(rest[0]) + "' object has no setter");
    }
    vm.call(p->fset, {rest[0], rest[1]});
    return TValue::none();
}

METHOD(descriptor_delete) {
    std::vector<TValue> rest;
    TValue              self = descriptor_receiver(vm, bound, args, "__delete__", 1, 1, rest);
    if (self.is<Member>()) {
        vm.member_set(self.as<Member>(), rest[0], TValue::undef());
        return TValue::none();
    }
    Property* p = self.as<Property>();
    if (p->fdel.is_none()) {
        vm.raise(vm.b.AttributeError, "property of '" + vm.type_name(rest[0]) + "' object has no deleter");
    }
    vm.call(p->fdel, {rest[0]});
    return TValue::none();
}

// function.__get__(instance, owner=None): the function bound to instance (itself for None)
METHOD(function_get) {
    TValue const* rest = nullptr;
    if (bound.is_undef() ? args.npos == 3 : args.npos == 2) {
        TValue self = bound.is_undef() ? args[0] : bound;
        TValue inst = bound.is_undef() ? args[1] : args[0];
        if (inst.is_none()) {
            return self;
        }
        return vm.bind(self, inst, vm.class_of(inst));
    }
    TValue self = receiver(vm, bound, args, "function", "__get__", 1, rest);
    if (rest[0].is_none()) {
        return self;
    }
    return vm.bind(self, rest[0], vm.class_of(rest[0]));
}

// object.__subclasshook__(subclass) (a classmethod): NotImplemented, the normal mechanism
static TValue object_subclasshook(VM& vm, TValue, CallArgs const&) { return vm.not_implemented; }

METHOD(exception_repr_method) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "BaseException", "__repr__", 0, rest);
    if (!(self.is<Instance>() && vm.isinstance(self, vm.b.BaseException))) {
        vm.raise(vm.b.TypeError, "descriptor '__repr__' requires a 'BaseException' object but received a '" +
                                     vm.type_name(self) + "'");
    }
    return vm.str(vm.exception_repr(self));
}

METHOD(exception_str_method) {
    TValue const* rest = nullptr;
    TValue        self = receiver(vm, bound, args, "BaseException", "__str__", 0, rest);
    if (!(self.is<Instance>() && vm.isinstance(self, vm.b.BaseException))) {
        vm.raise(vm.b.TypeError, "descriptor '__str__' requires a 'BaseException' object but received a '" +
                                     vm.type_name(self) + "'");
    }
    return vm.str(vm.exception_str(self));
}

// type.__new__(cls) builds the values of `type` only: object.__new__(int) is not safe, the
// first class of cls without a python __new__ must use type's (python's tp_new_wrapper)
static void check_new_safe(VM& vm, Class* type, Class* cls) {
    Class* base = cls;
    for (Class* c: cls->mro) {
        base = c;
        if (!vm.is_user_new(vm.lookup(c, vm.names.__new__))) {
            break;
        }
    }
    bool same = vm.lookup(base, vm.names.__new__) == type->dict.find_str(vm.names.__new__);
    // bool inherits int.__new__ here, int.__new__(bool) is not safe in python
    if (!same || (base != type && base->ctor != nullptr)) {
        vm.raise(vm.b.TypeError,
                 type->name + ".__new__(" + cls->name + ") is not safe, use " + base->name + ".__new__()");
    }
}

// object.__new__(cls, *args, **kwargs) (a staticmethod): python's object_new; the extra arguments
// are for __init__, they are an error when __new__ is overridden or __init__ is not
METHOD(object_new) {
    if (args.npos == 0) {
        vm.raise(vm.b.TypeError, "object.__new__(): not enough arguments");
    }
    if (!args[0].is<Class>()) {
        vm.raise(vm.b.TypeError, "object.__new__(X): X is not a type object (" + vm.type_name(args[0]) + ")");
    }
    Class* cls = args[0].as<Class>();
    check_new_safe(vm, vm.b.object, cls);
    vm.check_abstract(cls);
    if (args.npos > 1 || args.nkw > 0) {
        if (vm.lookup(cls, vm.names.__new__) != vm.b.object->dict.find_str(vm.names.__new__)) {
            vm.raise(vm.b.TypeError, "object.__new__() takes exactly one argument (the type to instantiate)");
        }
        if (vm.lookup(cls, vm.names.__init__) == vm.b.object->dict.find_str(vm.names.__init__)) {
            vm.raise(vm.b.TypeError, cls->name + "() takes no arguments");
        }
    }
    return vm.new_instance(cls, CallArgs());
}

// <base>.__new__(cls, *args): `base` is the class of the native (int, tuple, list...) or
// BaseException
METHOD(builtin_new) {
    Class*      base = bound.as<Class>();
    std::string name = base->name + ".__new__";
    if (args.npos == 0) {
        vm.raise(vm.b.TypeError, name + "(): not enough arguments");
    }
    if (!args[0].is<Class>()) {
        vm.raise(vm.b.TypeError, name + "(X): X is not a type object (" + vm.type_name(args[0]) + ")");
    }
    Class* cls = args[0].as<Class>();
    if (!vm.issubclass(cls, base)) {
        vm.raise(vm.b.TypeError,
                 name + "(" + cls->name + "): " + cls->name + " is not a subtype of " + base->name);
    }
    check_new_safe(vm, base, cls);
    CallArgs rest = args;
    rest.pos += 1;
    rest.npos -= 1;
    if (base == vm.b.BaseException) {
        return vm.new_instance(cls, rest);
    }
    // list.__new__ ignores its arguments, list.__init__ fills the list
    if (base == vm.b.list || base == vm.b.dict || base == vm.b.set || base == vm.b.bytearray) {
        return vm.new_builtin_subclass(base, cls, CallArgs());
    }
    std::vector<TValue> storage;
    if (cls == base) {
        vm.check_keywords(base->ctor_keywords, "", base->name, rest, storage);
    }
    return vm.new_builtin_subclass(base, cls, rest);
}

// object.__init_subclass__ (a classmethod): the default hook accepts no argument
METHOD(object_init_subclass) {
    std::string name = args.npos > 0 && args[0].is<Class>() ? args[0].as<Class>()->name : "object";
    if (args.nkw > 0) {
        vm.raise(vm.b.TypeError, name + ".__init_subclass__() takes no keyword arguments");
    }
    if (args.npos > 1) {
        vm.raise(vm.b.TypeError,
                 name + ".__init_subclass__() takes no arguments (" + std::to_string(args.npos - 1) + " given)");
    }
    return TValue::none();
}

// type: the methods of the classes, found on a class after its own attributes (C.mro(),
// C.__call__) and in the mro of the metaclasses (super().__new__(mcs, name, bases, ns))
static Class* type_receiver(VM& vm, TValue bound, CallArgs const& args, const char* name, int& first) {
    TValue self = bound;
    first       = 0;
    if (self.is_undef()) {
        if (args.npos == 0) {
            vm.raise(vm.b.TypeError, std::string("descriptor '") + name + "' of 'type' object needs an argument");
        }
        self  = args[0];
        first = 1;
    }
    if (!self.is<Class>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + name + "' for 'type' objects doesn't apply to a '" +
                                     vm.type_name(self) + "' object");
    }
    return self.as<Class>();
}

static CallArgs shifted(CallArgs const& args, int first) {
    CallArgs rest = args;
    rest.pos += first;
    rest.npos -= first;
    return rest;
}

// type.__new__(mcs, name, bases, ns, **kwargs) (a staticmethod)
METHOD(type_new_method) {
    if (args.npos == 0) {
        vm.raise(vm.b.TypeError, "type.__new__(): not enough arguments");
    }
    if (!args[0].is<Class>()) {
        vm.raise(vm.b.TypeError, "type.__new__(X): X is not a type object (" + vm.type_name(args[0]) + ")");
    }
    Class* mcs = args[0].as<Class>();
    if (!vm.issubclass(mcs, vm.b.type)) {
        vm.raise(vm.b.TypeError, "type.__new__(" + mcs->name + "): " + mcs->name + " is not a subtype of type");
    }
    CallArgs rest = shifted(args, 1);
    if (mcs == vm.b.type && rest.npos == 1 && rest.nkw == 0) {
        return obj(vm.class_of(rest[0]));
    }
    return vm.type_new(mcs, rest);
}

// type.__init__(cls, name, bases, ns, **kwargs): the class is complete, it checks its arguments
METHOD(type_init) {
    int first = 0;
    type_receiver(vm, bound, args, "__init__", first);
    int n = args.npos - first;
    if (n == 1 && args.nkw > 0) {
        vm.raise(vm.b.TypeError, "type.__init__() takes no keyword arguments");
    }
    if (n != 1 && n != 3) {
        vm.raise(vm.b.TypeError, "type.__init__() takes 1 or 3 arguments");
    }
    return TValue::none();
}

// type.__call__(cls, *args, **kwargs): __new__ then __init__ (super().__call__() in a metaclass)
METHOD(type_call) {
    int    first = 0;
    Class* cls   = type_receiver(vm, bound, args, "__call__", first);
    return vm.construct(obj(cls), shifted(args, first));
}

// type.__prepare__(name, bases, **kwargs) (a classmethod): the namespace of a class body
METHOD(type_prepare) { return obj(vm.new_dict()); }

METHOD(type_instancecheck) {
    int    first = 0;
    Class* cls   = type_receiver(vm, bound, args, "__instancecheck__", first);
    if (args.npos - first != 1) {
        vm.raise(vm.b.TypeError, "type.__instancecheck__() takes exactly one argument (" +
                                     std::to_string(args.npos - first) + " given)");
    }
    return TValue::boolean(vm.isinstance(args[first], cls));
}

METHOD(type_subclasscheck) {
    int    first = 0;
    Class* cls   = type_receiver(vm, bound, args, "__subclasscheck__", first);
    if (args.npos - first != 1) {
        vm.raise(vm.b.TypeError, "type.__subclasscheck__() takes exactly one argument (" +
                                     std::to_string(args.npos - first) + " given)");
    }
    if (!args[first].is<Class>()) {
        vm.raise(vm.b.TypeError, "issubclass() arg 1 must be a class");
    }
    return TValue::boolean(vm.issubclass(args[first].as<Class>(), cls));
}

// type.mro(cls): the method resolution order as a list
METHOD(type_mro) {
    int    first = 0;
    Class* cls   = type_receiver(vm, bound, args, "mro", first);
    if (args.npos - first != 0) {
        vm.raise(vm.b.TypeError, "type.mro() takes no arguments (" + std::to_string(args.npos - first) + " given)");
    }
    std::vector<TValue> mro;
    for (Class* c: cls->mro) {
        mro.push_back(obj(c));
    }
    return obj(vm.new_list(std::move(mro)));
}

// member_descriptor (the slots of __slots__): C.x.__get__(obj), __set__(obj, v), __delete__(obj)
static Member* member_receiver(VM& vm, TValue bound, CallArgs const& args, const char* name, int count, int& first) {
    TValue self = bound;
    first       = 0;
    if (self.is_undef()) {
        if (args.npos == 0) {
            vm.raise(vm.b.TypeError,
                     std::string("descriptor '") + name + "' of 'member_descriptor' object needs an argument");
        }
        self  = args[0];
        first = 1;
    }
    if (!self.is<Member>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + name +
                                     "' for 'member_descriptor' objects doesn't apply to a '" +
                                     vm.type_name(self) + "' object");
    }
    int n = args.npos - first;
    if (n < count || n > (count == 1 && std::string(name) == "__get__" ? 2 : count)) {
        vm.raise(vm.b.TypeError, std::string(name) + " expected " + std::to_string(count) + " argument" +
                                     (count == 1 ? "" : "s") + ", got " + std::to_string(n));
    }
    return self.as<Member>();
}

METHOD(member_descriptor_get) {
    int     first = 0;
    Member* m     = member_receiver(vm, bound, args, "__get__", 1, first);
    if (args[first].is_none()) {
        return obj(m);  // C.x
    }
    return vm.member_get(m, args[first]);
}

METHOD(member_descriptor_set) {
    int     first = 0;
    Member* m     = member_receiver(vm, bound, args, "__set__", 2, first);
    vm.member_set(m, args[first], args[first + 1]);
    return TValue::none();
}

METHOD(member_descriptor_delete) {
    int     first = 0;
    Member* m     = member_receiver(vm, bound, args, "__delete__", 1, first);
    vm.member_set(m, args[first], TValue::undef());
    return TValue::none();
}

// The attributes of BaseException that are not in the instance __dict__ (python's getset
// descriptors, the values are in ExcState)
static ExcState& exc_self(VM& vm, Params const& p, const char* name) {
    if (!(p.self.is<Instance>() && vm.isinstance(p.self, vm.b.BaseException))) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + name +
                                     "' for 'BaseException' objects doesn't apply to a '" +
                                     vm.type_name(p.self) + "' object");
    }
    return vm.exc_state(p.self.as<Instance>());
}

static TValue exc_value(VM& vm, Params const& p) {
    if (p.n < 1) {
        vm.raise(vm.b.TypeError, std::string(p.name) + " expects a value");
    }
    return p.pos[0];
}

static bool is_exception_instance(VM& vm, TValue v) {
    return v.is<Instance>() && vm.isinstance(v, vm.b.BaseException);
}

METHOD(exc_get_args) {
    Params p(vm, bound, args, "args");
    exc_self(vm, p, "args");
    return vm.exc_args(p.self);
}
METHOD(exc_set_args) {
    Params    p(vm, bound, args, "args");
    ExcState& st    = exc_self(vm, p, "args");
    TValue    value = exc_value(vm, p);
    st.args         = obj(vm.new_tuple(vm.to_vector(value)));
    return TValue::none();
}
METHOD(exc_get_cause) {
    Params p(vm, bound, args, "__cause__");
    return exc_self(vm, p, "__cause__").cause;
}
// python's PyException_SetCause: setting a cause hides the context
METHOD(exc_set_cause) {
    Params    p(vm, bound, args, "__cause__");
    ExcState& st    = exc_self(vm, p, "__cause__");
    TValue    value = exc_value(vm, p);
    if (!value.is_none() && !is_exception_instance(vm, value)) {
        vm.raise(vm.b.TypeError, "exception cause must be None or derive from BaseException");
    }
    st.cause            = value;
    st.suppress_context = true;
    return TValue::none();
}
METHOD(exc_get_context) {
    Params p(vm, bound, args, "__context__");
    return exc_self(vm, p, "__context__").context;
}
METHOD(exc_set_context) {
    Params    p(vm, bound, args, "__context__");
    ExcState& st    = exc_self(vm, p, "__context__");
    TValue    value = exc_value(vm, p);
    if (!value.is_none() && !is_exception_instance(vm, value)) {
        vm.raise(vm.b.TypeError, "exception context must be None or derive from BaseException");
    }
    st.context = value;
    return TValue::none();
}
METHOD(exc_get_traceback) {
    Params p(vm, bound, args, "__traceback__");
    return exc_self(vm, p, "__traceback__").traceback;
}
static void set_traceback(VM& vm, ExcState& st, TValue value) {
    if (!value.is_none() && !value.is<Traceback>()) {
        vm.raise(vm.b.TypeError, "__traceback__ must be a traceback or None");
    }
    st.traceback = value;
}
METHOD(exc_set_traceback) {
    Params    p(vm, bound, args, "__traceback__");
    ExcState& st = exc_self(vm, p, "__traceback__");
    set_traceback(vm, st, exc_value(vm, p));
    return TValue::none();
}
METHOD(exc_get_suppress_context) {
    Params p(vm, bound, args, "__suppress_context__");
    return TValue::boolean(exc_self(vm, p, "__suppress_context__").suppress_context);
}
METHOD(exc_set_suppress_context) {
    Params    p(vm, bound, args, "__suppress_context__");
    ExcState& st    = exc_self(vm, p, "__suppress_context__");
    TValue    value = exc_value(vm, p);
    if (!value.is_bool()) {
        vm.raise(vm.b.TypeError, "attribute value type must be bool");
    }
    st.suppress_context = value.b;
    return TValue::none();
}
// the deleters, bound to the error message
METHOD(exc_no_delete) {
    vm.raise(vm.b.TypeError, args.npos > 0 && bound.is<String>() ? bound.as<String>()->data : "");
    return TValue::none();
}

// e.with_traceback(tb): sets __traceback__, returns e
METHOD(exception_with_traceback) {
    Params    p(vm, bound, args, "with_traceback");
    ExcState& st = exc_self(vm, p, "with_traceback");
    if (p.n != 1) {
        vm.raise(vm.b.TypeError, "BaseException.with_traceback() takes exactly one argument (" +
                                     std::to_string(p.n) + " given)");
    }
    set_traceback(vm, st, p.pos[0]);
    return p.self;
}

// e.add_note(note): appended to e.__notes__ (a list in the instance dict)
METHOD(exception_add_note) {
    Params p(vm, bound, args, "add_note");
    exc_self(vm, p, "add_note");
    if (p.n != 1) {
        vm.raise(vm.b.TypeError, "BaseException.add_note() takes exactly one argument (" +
                                     std::to_string(p.n) + " given)");
    }
    TValue note = p.pos[0];
    if (!note.is<String>()) {
        vm.raise(vm.b.TypeError, "note must be a str, not '" + vm.type_name(note) + "'");
    }
    String* name = vm.intern("__notes__");
    TValue  notes;
    if (!vm.try_getattr(p.self, name, notes)) {
        notes = obj(vm.new_list());
        Pin pin(vm, {notes});
        vm.setattr(p.self, name, notes);
    }
    if (!notes.is<List>()) {
        vm.raise(vm.b.TypeError, "Cannot add note: __notes__ is not a list");
    }
    notes.as<List>()->items.push_back(note);
    return TValue::none();
}

// traceback objects
static Traceback* tb_self(VM& vm, Params const& p) {
    if (!p.self.is<Traceback>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + p.name +
                                     "' for 'traceback' objects doesn't apply to a '" +
                                     vm.type_name(p.self) + "' object");
    }
    return p.self.as<Traceback>();
}
METHOD(tb_next) {
    Params p(vm, bound, args, "tb_next");
    return tb_self(vm, p)->next;
}
METHOD(tb_lineno) {
    Params     p(vm, bound, args, "tb_lineno");
    Traceback* tb = tb_self(vm, p);
    return tb->lineno > 0 ? TValue::integer(tb->lineno) : TValue::none();
}
METHOD(tb_lasti) {
    Params p(vm, bound, args, "tb_lasti");
    return TValue::integer(tb_self(vm, p)->lasti);
}
// a minimal frame object: f_code, f_lineno, f_globals (made when first read)
METHOD(tb_frame) {
    Params     p(vm, bound, args, "tb_frame");
    Traceback* tb = tb_self(vm, p);
    if (tb->frame.is_undef()) {
        Instance* frame = vm.alloc<Instance>();
        frame->cls      = vm.b.frame;
        TValue result   = obj(frame);
        Pin    pin(vm, {result});
        frame->attrs().set(vm.str("f_code"), obj(tb->proto));
        frame->attrs().set(vm.str("f_lineno"),
                           tb->lineno > 0 ? TValue::integer(tb->lineno) : TValue::none());
        frame->attrs().set(vm.str("f_globals"),
                           tb->globals != nullptr ? obj(tb->globals) : TValue::none());
        frame->attrs().set(vm.str("f_lasti"), TValue::integer(tb->lasti));
        tb->frame = result;
    }
    return tb->frame;
}

// code objects
static Proto* code_self(VM& vm, Params const& p) {
    if (!p.self.is<Proto>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + p.name +
                                     "' for 'code' objects doesn't apply to a '" +
                                     vm.type_name(p.self) + "' object");
    }
    return p.self.as<Proto>();
}
METHOD(code_name) {
    Params p(vm, bound, args, "co_name");
    return vm.str(code_self(vm, p)->name);
}
METHOD(code_qualname) {
    Params p(vm, bound, args, "co_qualname");
    Proto* code = code_self(vm, p);
    return vm.str(code->qualname.empty() ? code->name : code->qualname);
}
METHOD(code_filename) {
    Params p(vm, bound, args, "co_filename");
    return vm.str(code_self(vm, p)->source);
}
// the flags of python's code objects lython knows: CO_OPTIMIZED | CO_NEWLOCALS (functions),
// CO_VARARGS, CO_VARKEYWORDS, CO_GENERATOR, CO_COROUTINE, CO_ASYNC_GENERATOR
METHOD(code_flags) {
    Params  p(vm, bound, args, "co_flags");
    Proto*  code  = code_self(vm, p);
    int64_t flags = 0;
    if (!code->is_module && !code->is_class_body) {
        flags |= 0x1 | 0x2;
    }
    if (code->has_vararg) {
        flags |= 0x4;
    }
    if (code->has_kwarg) {
        flags |= 0x8;
    }
    if (code->is_generator) {
        flags |= code->gen_kind == 1 ? 0x80 : code->gen_kind == 2 ? 0x200 : 0x20;
    }
    return TValue::integer(flags);
}
METHOD(code_firstlineno) {
    Params p(vm, bound, args, "co_firstlineno");
    return TValue::integer(code_self(vm, p)->firstlineno);
}
METHOD(code_argcount) {
    Params p(vm, bound, args, "co_argcount");
    return TValue::integer(code_self(vm, p)->nargs);
}
METHOD(code_posonlyargcount) {
    Params p(vm, bound, args, "co_posonlyargcount");
    return TValue::integer(code_self(vm, p)->nposonly);
}
METHOD(code_kwonlyargcount) {
    Params p(vm, bound, args, "co_kwonlyargcount");
    return TValue::integer(code_self(vm, p)->nkwonly);
}
// python's order: the parameters (positional, keyword only, *args, **kwargs), then the other
// named locals (lython: the named registers)
static std::vector<std::string> code_varnames_of(Proto* code) {
    std::vector<std::string> names;
    if (code->is_module || code->is_class_body) {
        return names;
    }
    for (String* param: code->params) {
        names.push_back(param->data);
    }
    auto reg_name = [&](int reg) {
        return reg >= 0 && std::size_t(reg) < code->regnames.size() ? code->regnames[std::size_t(reg)]
                                                                     : std::string();
    };
    if (code->has_vararg) {
        names.push_back(reg_name(code->vararg_reg));
    }
    if (code->has_kwarg) {
        names.push_back(reg_name(code->kwarg_reg));
    }
    for (std::string const& name: code->regnames) {
        if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    }
    return names;
}
METHOD(code_varnames) {
    Params              p(vm, bound, args, "co_varnames");
    std::vector<TValue> items;
    for (std::string const& name: code_varnames_of(code_self(vm, p))) {
        items.push_back(vm.str(name));
    }
    PinVector pinned(vm, items);
    return obj(vm.new_tuple(std::move(items)));
}
METHOD(code_nlocals) {
    Params p(vm, bound, args, "co_nlocals");
    return TValue::integer(int64_t(code_varnames_of(code_self(vm, p)).size()));
}
METHOD(code_freevars) {
    Params              p(vm, bound, args, "co_freevars");
    std::vector<TValue> items;
    for (UpvalDesc const& up: code_self(vm, p)->upvals) {
        items.push_back(vm.str(up.name));
    }
    PinVector pinned(vm, items);
    return obj(vm.new_tuple(std::move(items)));
}

// exceptions
METHOD(exception_init) {
    Params p(vm, bound, args, "__init__");
    if (!p.self.is<Instance>()) {
        return TValue::none();
    }
    std::vector<TValue> values(p.pos, p.pos + p.n);
    vm.set_exc_args(p.self, values);
    if (vm.isinstance(p.self, vm.b.StopIteration)) {
        p.self.as<Instance>()->attrs().set(obj(vm.names.value), values.empty() ? TValue::none() : values[0]);
    }
    // SystemExit.code: None, the argument or the tuple of the arguments
    if (vm.isinstance(p.self, vm.b.SystemExit)) {
        TValue code = values.empty() ? TValue::none() : values.size() == 1 ? values[0] : vm.exc_args(p.self);
        p.self.as<Instance>()->attrs().set(vm.str("code"), code);
    }
    return TValue::none();
}

// errno, strerror, filename and filename2 of 2 to 5 arguments (the args are then (errno,
// strerror) when there is a filename)
METHOD(oserror_init) {
    Params p(vm, bound, args, "__init__");
    exception_init(vm, bound, args);
    if (!p.self.is<Instance>() || p.n < 2 || p.n > 5) {
        return TValue::none();
    }
    HashTable& attrs = p.self.as<Instance>()->attrs();
    attrs.set(vm.str("errno"), p[0]);
    attrs.set(vm.str("strerror"), p[1]);
    if (p.n >= 3) {
        attrs.set(vm.str("filename"), p[2]);
        if (p.n == 5) {
            attrs.set(vm.str("filename2"), p[4]);
        }
        vm.set_exc_args(p.self, {p[0], p[1]});
    }
    return TValue::none();
}

// UnicodeEncodeError / UnicodeDecodeError(encoding, object, start, end, reason): the attributes
// of the message (VM::exception_str)
METHOD(unicode_error_init) {
    Params p(vm, bound, args, "__init__");
    exception_init(vm, bound, args);
    if (!p.self.is<Instance>()) {
        return TValue::none();
    }
    bool decode = vm.isinstance(p.self, vm.b.UnicodeDecodeError);
    if (p.n != 5) {
        vm.raise(vm.b.TypeError, "function takes exactly 5 arguments (" + std::to_string(p.n) + " given)");
    }
    auto expect = [&](int i, bool ok, const char* what) {
        if (!ok) {
            vm.raise(vm.b.TypeError, std::string(decode ? "UnicodeDecodeError" : "UnicodeEncodeError") +
                                         "() argument " + std::to_string(i + 1) + " must be " + what + ", not " +
                                         vm.type_name(p[i]));
        }
    };
    expect(0, vm.plain(p[0]).is<String>(), "str");
    TValue object = p[1];
    if (decode) {
        buffer::MemoryView view;
        expect(1, vm.get_buffer(p[1], view), "bytes-like object");
        object = vm.new_bytes(view.tobytes());
    } else {
        expect(1, vm.plain(p[1]).is<String>(), "str");
    }
    Pin pin(vm, {object});
    expect(2, vm.plain(p[2]).is_integral(), "int");
    expect(3, vm.plain(p[3]).is_integral(), "int");
    expect(4, vm.plain(p[4]).is<String>(), "str");
    HashTable& attrs = p.self.as<Instance>()->attrs();
    attrs.set(vm.str("encoding"), p[0]);
    attrs.set(vm.str("object"), object);
    attrs.set(vm.str("start"), p[2]);
    attrs.set(vm.str("end"), p[3]);
    attrs.set(vm.str("reason"), p[4]);
    return TValue::none();
}

METHOD(import_error_init) {
    Params p(vm, bound, args, "__init__");
    exception_init(vm, bound, args);
    if (!p.self.is<Instance>()) {
        return TValue::none();
    }
    Instance* self = p.self.as<Instance>();
    self->attrs().set(vm.str("msg"), p.n == 1 ? p.pos[0] : TValue::none());
    TValue const* name = args.keyword("name");
    TValue const* path = args.keyword("path");
    self->attrs().set(vm.str("name"), name != nullptr ? *name : TValue::none());
    self->attrs().set(vm.str("path"), path != nullptr ? *path : TValue::none());
    return TValue::none();
}

// str
METHOD(str_join) {
    GCSafe safe(vm);  // to_vector roots what it holds
    Params p(vm, bound, args, "join");
    p.count(1, 1);
    Pin pin(vm, {p.self});  // str.join(S(","), ...): the plain separator is a new string
    std::string const& sep = str_arg(vm, p.self, "join")->data;
    std::string        out;
    bool               first = true;
    std::size_t        index = 0;
    for (TValue const& item: vm.to_vector(p[0])) {
        vm.step();  // "".join(generator): the items are made one by one, no safe point between
        if (!item.is<String>()) {
            vm.raise(vm.b.TypeError, "sequence item " + std::to_string(index) + ": expected str instance, " +
                                         vm.type_name(item) + " found");
        }
        vm.tick_native();
        index += 1;
        if (!first) {
            out += sep;
        }
        first = false;
        out += item.as<String>()->data;
    }
    return vm.str(out);
}

METHOD(str_split) {
    Params             p(vm, bound, args, "split");
    std::string const& s        = str_arg(vm, p.self, "split")->data;
    TValue             sep      = p.arg(0, "sep");
    int64_t            maxsplit = p.arg(1, "maxsplit", TValue::integer(-1)).as_int();

    std::vector<TValue> parts;
    if (sep.is_none()) {
        std::size_t i = 0;
        while (i < s.size()) {
            while (i < s.size() && whitespace.find(s[i]) != std::string::npos) {
                i++;
            }
            if (i >= s.size()) {
                break;
            }
            if (maxsplit >= 0 && int64_t(parts.size()) >= maxsplit) {
                parts.push_back(vm.str(s.substr(i)));  // the rest keeps its trailing whitespace
                break;
            }
            std::size_t j = i;
            while (j < s.size() && whitespace.find(s[j]) == std::string::npos) {
                j++;
            }
            vm.tick_native();
            parts.push_back(vm.str(s.substr(i, j - i)));
            i = j;
        }
        return obj(vm.new_list(std::move(parts)));
    }

    std::string const& d = str_arg(vm, sep, "split")->data;
    if (d.empty()) {
        vm.raise(vm.b.ValueError, "empty separator");
    }
    std::size_t start = 0;
    while (true) {
        if (maxsplit >= 0 && int64_t(parts.size()) >= maxsplit) {
            break;
        }
        std::size_t pos = s.find(d, start);
        if (pos == std::string::npos) {
            break;
        }
        vm.tick_native();
        parts.push_back(vm.str(s.substr(start, pos - start)));
        start = pos + d.size();
    }
    parts.push_back(vm.str(s.substr(start)));
    return obj(vm.new_list(std::move(parts)));
}

METHOD(str_rsplit) {
    Params             p(vm, bound, args, "rsplit");
    std::string const& s        = str_arg(vm, p.self, "rsplit")->data;
    TValue             sep      = p.arg(0, "sep");
    int64_t            maxsplit = p.arg(1, "maxsplit", TValue::integer(-1)).as_int();
    if (maxsplit < 0) {
        return str_split(vm, bound, args);
    }
    std::vector<std::string> parts;
    if (sep.is_none()) {
        // the runs of whitespace from the right
        auto        space = [&](char c) { return whitespace.find(c) != std::string::npos; };
        std::size_t j     = s.size();
        while (true) {
            while (j > 0 && space(s[j - 1])) {
                j--;
            }
            if (j == 0) {
                break;
            }
            if (int64_t(parts.size()) >= maxsplit) {
                parts.push_back(s.substr(0, j));  // the rest keeps its leading whitespace
                break;
            }
            std::size_t i = j;
            while (i > 0 && !space(s[i - 1])) {
                i--;
            }
            vm.tick_native();
            parts.push_back(s.substr(i, j - i));
            j = i;
        }
        std::reverse(parts.begin(), parts.end());
        std::vector<TValue> values;
        for (auto& part: parts) {
            values.push_back(vm.str(part));
        }
        return obj(vm.new_list(std::move(values)));
    }
    std::string const& d = str_arg(vm, sep, "rsplit")->data;
    if (d.empty()) {
        vm.raise(vm.b.ValueError, "empty separator");
    }
    std::size_t              end = s.size();
    while (int64_t(parts.size()) < maxsplit) {
        std::size_t pos = end >= d.size() ? s.rfind(d, end - d.size()) : std::string::npos;
        if (pos == std::string::npos) {
            break;
        }
        vm.tick_native();
        parts.push_back(s.substr(pos + d.size(), end - pos - d.size()));
        end = pos;
    }
    parts.push_back(s.substr(0, end));
    std::reverse(parts.begin(), parts.end());
    std::vector<TValue> values;
    for (auto& part: parts) {
        values.push_back(vm.str(part));
    }
    return obj(vm.new_list(std::move(values)));
}

// the line boundaries of str.splitlines: \n, \r, \r\n, \v, \f, \x1c-\x1e, \x85, \u2028, \u2029
METHOD(str_splitlines) {
    Params              p(vm, bound, args, "splitlines");
    std::string const&  s        = str_arg(vm, p.self, "splitlines")->data;
    bool                keepends = vm.truthy(p.arg(0, "keepends", TValue::boolean(false)));
    std::vector<TValue> lines;
    PinVector           pin(vm, lines);
    std::size_t         start = 0;
    for (std::size_t i = 0; i < s.size(); i++) {
        unsigned char c     = static_cast<unsigned char>(s[i]);
        std::size_t   width = 0;
        if (c == '\n' || c == '\r' || c == '\v' || c == '\f' || (c >= 0x1c && c <= 0x1e)) {
            width = (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ? 2 : 1;
        } else if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0x85) {
            width = 2;
        } else if (c == 0xE2 && i + 2 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 2]) == 0xA8 || static_cast<unsigned char>(s[i + 2]) == 0xA9)) {
            width = 3;
        }
        if (width > 0) {
            vm.tick_native();
            lines.push_back(vm.str(s.substr(start, i - start + (keepends ? width : 0))));
            i += width - 1;
            start = i + 1;
        }
    }
    if (start < s.size()) {
        lines.push_back(vm.str(s.substr(start)));
    }
    return obj(vm.new_list(std::move(lines)));
}

static TValue strip_impl(VM& vm, TValue bound, CallArgs const& args, bool left, bool right, const char* name) {
    Params      p(vm, bound, args, name);
    TValue      chars = p.get(0);
    std::string set   = chars.is_none() ? whitespace : str_arg(vm, chars, name)->data;
    return vm.str(trim(str_arg(vm, p.self, name)->data, set, left, right));
}

METHOD(str_strip) { return strip_impl(vm, bound, args, true, true, "strip"); }
METHOD(str_lstrip) { return strip_impl(vm, bound, args, true, false, "lstrip"); }
METHOD(str_rstrip) { return strip_impl(vm, bound, args, false, true, "rstrip"); }

METHOD(str_replace) {
    Params p(vm, bound, args, "replace");
    p.count(2, 3);
    std::string        s     = str_arg(vm, p.self, "replace")->data;
    std::string const& old   = str_arg(vm, p[0], "replace")->data;
    std::string const& with  = str_arg(vm, p[1], "replace")->data;
    int64_t            count = p.get(2, TValue::integer(-1)).as_int();

    std::string out;
    std::size_t start = 0;
    int64_t     done  = 0;
    if (old.empty()) {
        // insert between every character
        auto chars = utf8_chars(s);
        for (auto c: chars) {
            vm.tick_native();
            if (count < 0 || done < count) {
                out += with;
                done++;
            }
            out += c;
        }
        if (count < 0 || done < count) {
            out += with;
        }
        return vm.str(out);
    }
    while (count < 0 || done < count) {
        std::size_t pos = s.find(old, start);
        if (pos == std::string::npos) {
            break;
        }
        vm.tick_native();
        out += s.substr(start, pos - start) + with;
        start = pos + old.size();
        done++;
    }
    out += s.substr(start);
    return vm.str(out);
}


// byte offset -> code point index
static int64_t char_index(String* s, std::size_t byte) {
    if (byte == std::string::npos) {
        return -1;
    }
    if (s->ascii) {
        return int64_t(byte);
    }
    int64_t index = 0;
    for (std::size_t i = 0; i < byte; i++) {
        index += (static_cast<unsigned char>(s->data[i]) & 0xC0) != 0x80;
    }
    return index;
}

// the byte offset of the code point `index` of s (its size past the end)
static std::size_t byte_offset(String* s, int64_t index) {
    std::size_t size = s->data.size();
    if (s->ascii) {
        return std::size_t(std::min<int64_t>(index, int64_t(size)));
    }
    std::size_t i = 0;
    for (int64_t k = 0; i < size && k < index; k++) {
        i++;
        while (i < size && (static_cast<unsigned char>(s->data[i]) & 0xC0) == 0x80) {
            i++;
        }
    }
    return i;
}

// the [start, end) bytes of s.find(sub, start, end) (python's slice indices, None allowed),
// false when the range is empty past the end
static bool str_range(VM& vm, Params const& p, String* s, int first, std::size_t& lo, std::size_t& hi) {
    int64_t n     = s->length;
    int64_t start = 0;
    int64_t end   = n;
    TValue  a     = p.get(first);
    TValue  b     = p.get(first + 1);
    if (!a.is_none()) {
        start = to_index(vm, a, "slice");
        start = start < 0 ? std::max<int64_t>(start + n, 0) : start;
    }
    if (!b.is_none()) {
        end = to_index(vm, b, "slice");
        end = end < 0 ? std::max<int64_t>(end + n, 0) : std::min(end, n);
    }
    if (start > n) {
        return false;
    }
    lo = byte_offset(s, start);
    hi = std::max(lo, byte_offset(s, end));
    return true;
}

// s.startswith(prefix, start, end) / s.endswith(suffix, start, end), prefix may be a tuple
static TValue affix_impl(VM& vm, TValue bound, CallArgs const& args, bool prefix, const char* name) {
    Params      p(vm, bound, args, name);
    String*     self = str_arg(vm, p.self, name);
    std::size_t lo = 0, hi = 0;
    bool        in_range = str_range(vm, p, self, 1, lo, hi);
    std::string_view s(self->data.data() + lo, in_range ? hi - lo : 0);
    auto        check = [&](TValue v) {
        if (!v.is<String>()) {
            vm.raise(vm.b.TypeError, std::string(name) + " first arg must be str or a tuple of str, not " +
                                         vm.type_name(v));
        }
        std::string const& a = v.as<String>()->data;
        if (!in_range || a.size() > s.size()) {
            return false;
        }
        return prefix ? s.compare(0, a.size(), a) == 0 : s.compare(s.size() - a.size(), a.size(), a) == 0;
    };
    if (p[0].is<Tuple>()) {
        for (TValue const& v: p[0].as<Tuple>()->items) {
            if (check(vm.plain(v))) {
                return TValue::boolean(true);
            }
        }
        return TValue::boolean(false);
    }
    return TValue::boolean(check(vm.plain(p[0])));
}

METHOD(str_startswith) { return affix_impl(vm, bound, args, true, "startswith"); }
METHOD(str_endswith) { return affix_impl(vm, bound, args, false, "endswith"); }

static int64_t str_search(VM& vm, TValue bound, CallArgs const& args, const char* name, bool reverse) {
    Params             p(vm, bound, args, name);
    String*            s   = str_arg(vm, p.self, name);
    std::string const& sub = str_arg(vm, p[0], name)->data;
    std::size_t        lo = 0, hi = 0;
    if (!str_range(vm, p, s, 1, lo, hi) || hi - lo < sub.size()) {
        return -1;
    }
    std::string_view view(s->data.data() + lo, hi - lo);
    // the search itself is C++, no safe point runs during it. Charge the bytes of the input, one
    // step per 256 of them: a scan of a megabyte is microseconds and the size limit already
    // bounds it, the charge only makes it count against the budget
    vm.tick_native(view.size());
    std::size_t pos = reverse ? view.rfind(sub) : view.find(sub);
    return pos == std::string::npos ? -1 : char_index(s, lo + pos);
}

METHOD(str_find) { return TValue::integer(str_search(vm, bound, args, "find", false)); }
METHOD(str_rfind) { return TValue::integer(str_search(vm, bound, args, "rfind", true)); }

METHOD(str_index) {
    int64_t r = str_search(vm, bound, args, "index", false);
    if (r < 0) {
        vm.raise(vm.b.ValueError, "substring not found");
    }
    return TValue::integer(r);
}

METHOD(str_rindex) {
    int64_t r = str_search(vm, bound, args, "rindex", true);
    if (r < 0) {
        vm.raise(vm.b.ValueError, "substring not found");
    }
    return TValue::integer(r);
}

METHOD(str_count) {
    Params             p(vm, bound, args, "count");
    String*            s   = str_arg(vm, p.self, "count");
    std::string const& sub = str_arg(vm, p[0], "count")->data;
    std::size_t        lo = 0, hi = 0;
    if (!str_range(vm, p, s, 1, lo, hi)) {
        return TValue::integer(0);
    }
    std::string_view view(s->data.data() + lo, hi - lo);
    if (sub.empty()) {
        return TValue::integer(char_index(s, hi) - char_index(s, lo) + 1);
    }
    // quadratic on a repeated character (a find per occurrence): charge the bytes scanned and
    // every occurrence found, so a compile time VM / a sandbox stops it
    vm.tick_native(view.size());
    int64_t     n   = 0;
    std::size_t pos = 0;
    while ((pos = view.find(sub, pos)) != std::string::npos) {
        vm.tick_native();
        n++;
        pos += sub.size();
    }
    return TValue::integer(n);
}

// Unicode character classes and case mapping: python's, from the tables of utilities/unicode
// (generated from CPython's unicodedata), the same on every system
static bool char_is(uint32_t c, std::ctype_base::mask mask, int (*ascii)(int)) {
    if (c < 0x80) {
        return ascii(int(c)) != 0;
    }
    uint8_t flags = unicode_class(c);
    switch (mask) {
    case std::ctype_base::alnum: return (flags & UC_Alnum) != 0;
    case std::ctype_base::alpha: return (flags & UC_Alpha) != 0;
    case std::ctype_base::digit: return (flags & UC_Digit) != 0;
    case std::ctype_base::space: return (flags & UC_Space) != 0;
    case std::ctype_base::upper: return (flags & UC_Upper) != 0;
    case std::ctype_base::lower: return (flags & UC_Lower) != 0;
    default: return false;
    }
}

static uint32_t to_upper(uint32_t c) { return c < 0x80 ? uint32_t(std::toupper(int(c))) : simple_upper(c); }
static uint32_t to_lower(uint32_t c) { return c < 0x80 ? uint32_t(std::tolower(int(c))) : simple_lower(c); }

// the character classes of the regular expressions (re.cpp)
bool     unicode_isalnum(uint32_t c) { return char_is(c, std::ctype_base::alnum, ::isalnum); }
bool     unicode_isdecimal(uint32_t c) { return c < 0x80 ? (c >= '0' && c <= '9') : (unicode_class(c) & UC_Decimal) != 0; }
bool     unicode_isspace(uint32_t c) { return char_is(c, std::ctype_base::space, ::isspace); }
uint32_t unicode_lower(uint32_t c) { return to_lower(c); }
uint32_t unicode_upper(uint32_t c) { return to_upper(c); }

static bool is_upper_char(uint32_t c) { return char_is(c, std::ctype_base::upper, ::isupper); }
static bool is_lower_char(uint32_t c) { return char_is(c, std::ctype_base::lower, ::islower); }
static bool is_alpha_char(uint32_t c) { return char_is(c, std::ctype_base::alpha, ::isalpha); }

// python's full case mapping (ß -> SS)
static std::string upper_text(uint32_t c) {
    std::string out;
    upper_utf8(c, out);
    return out;
}
static std::string lower_text(uint32_t c) {
    std::string out;
    lower_utf8(c, out);
    return out;
}
static std::string title_text(uint32_t c) {
    std::string out;
    title_utf8(c, out);
    return out;
}

static TValue map_chars(VM& vm, TValue bound, CallArgs const& args, const char* name, bool upper) {
    Params      p(vm, bound, args, name);
    String*     self = str_arg(vm, p.self, name);
    std::string out;
    out.reserve(self->data.size());
    for (auto c: utf8_chars(self->data)) {
        uint32_t cp = utf8_decode(c);
        out += upper ? upper_text(cp) : lower_text(cp);
    }
    return vm.str(out);
}

METHOD(str_upper) { return map_chars(vm, bound, args, "upper", true); }
METHOD(str_lower) { return map_chars(vm, bound, args, "lower", false); }

METHOD(str_capitalize) {
    Params      p(vm, bound, args, "capitalize");
    std::string out;
    bool        first = true;
    for (auto c: utf8_chars(str_arg(vm, p.self, "capitalize")->data)) {
        uint32_t cp = utf8_decode(c);
        out += first ? title_text(cp) : lower_text(cp);
        first = false;
    }
    return vm.str(out);
}

// the Cased characters of python (A, a, ǅ); the titlecase ones (ǅ) are neither upper nor lower
static bool is_cased_char(uint32_t c) {
    return c < 0x80 ? (std::isalpha(int(c)) != 0) : (unicode_class(c) & UC_Cased) != 0;
}
static bool is_title_char(uint32_t c) { return is_cased_char(c) && !is_upper_char(c) && !is_lower_char(c); }

METHOD(str_title) {
    Params      p(vm, bound, args, "title");
    std::string out;
    bool        previous = false;  // the previous character is cased
    for (auto c: utf8_chars(str_arg(vm, p.self, "title")->data)) {
        uint32_t cp = utf8_decode(c);
        out += previous ? lower_text(cp) : title_text(cp);
        previous = is_cased_char(cp);
    }
    return vm.str(out);
}

static TValue char_class(VM& vm, TValue bound, CallArgs const& args, const char* name,
                         std::ctype_base::mask mask, int (*ascii)(int)) {
    Params             p(vm, bound, args, name);
    std::string const& s = str_arg(vm, p.self, name)->data;
    if (s.empty()) {
        return TValue::boolean(false);
    }
    for (auto c: utf8_chars(s)) {
        if (!char_is(utf8_decode(c), mask, ascii)) {
            return TValue::boolean(false);
        }
    }
    return TValue::boolean(true);
}

// isdecimal / isnumeric: the digits in ASCII, the UnicodeClass flag outside
static TValue char_flag(VM& vm, TValue bound, CallArgs const& args, const char* name, uint8_t flag) {
    Params             p(vm, bound, args, name);
    std::string const& s = str_arg(vm, p.self, name)->data;
    if (s.empty()) {
        return TValue::boolean(false);
    }
    for (auto c: utf8_chars(s)) {
        uint32_t cp = utf8_decode(c);
        if (cp < 0x80 ? !(cp >= '0' && cp <= '9') : (unicode_class(cp) & flag) == 0) {
            return TValue::boolean(false);
        }
    }
    return TValue::boolean(true);
}

METHOD(str_isdecimal) { return char_flag(vm, bound, args, "isdecimal", UC_Decimal); }
METHOD(str_isnumeric) { return char_flag(vm, bound, args, "isnumeric", UC_Numeric | UC_Digit | UC_Decimal); }

METHOD(str_isdigit) { return char_class(vm, bound, args, "isdigit", std::ctype_base::digit, ::isdigit); }
METHOD(str_isalpha) { return char_class(vm, bound, args, "isalpha", std::ctype_base::alpha, ::isalpha); }
METHOD(str_isalnum) { return char_class(vm, bound, args, "isalnum", std::ctype_base::alnum, ::isalnum); }
METHOD(str_isspace) { return char_class(vm, bound, args, "isspace", std::ctype_base::space, ::isspace); }

static TValue cased(VM& vm, TValue bound, CallArgs const& args, const char* name, bool upper) {
    Params p(vm, bound, args, name);
    bool   any = false;
    for (auto c: utf8_chars(str_arg(vm, p.self, name)->data)) {
        uint32_t cp = utf8_decode(c);
        if (upper ? is_lower_char(cp) : is_upper_char(cp)) {
            return TValue::boolean(false);
        }
        any |= upper ? is_upper_char(cp) : is_lower_char(cp);
    }
    return TValue::boolean(any);
}

METHOD(str_isupper) { return cased(vm, bound, args, "isupper", true); }
METHOD(str_islower) { return cased(vm, bound, args, "islower", false); }

METHOD(str_format_method) {
    Params p(vm, bound, args, "format");
    // positional arguments start after self when unbound
    int first = bound.is_undef() ? 1 : 0;
    return vm.str(str_format(vm, str_arg(vm, p.self, "format")->data, args, first));
}

METHOD(str_partition) {
    Params             p(vm, bound, args, "partition");
    std::string const& s   = str_arg(vm, p.self, "partition")->data;
    std::string const& sep = str_arg(vm, p[0], "partition")->data;
    std::size_t        pos = s.find(sep);
    if (pos == std::string::npos) {
        return obj(vm.new_tuple({p.self, vm.str(""), vm.str("")}));
    }
    return obj(vm.new_tuple({vm.str(s.substr(0, pos)), p[0], vm.str(s.substr(pos + sep.size()))}));
}

METHOD(str_rpartition) {
    Params             p(vm, bound, args, "rpartition");
    std::string const& s   = str_arg(vm, p.self, "rpartition")->data;
    std::string const& sep = str_arg(vm, p[0], "rpartition")->data;
    if (sep.empty()) {
        vm.raise(vm.b.ValueError, "empty separator");
    }
    std::size_t pos = s.rfind(sep);
    if (pos == std::string::npos) {
        return obj(vm.new_tuple({vm.str(""), vm.str(""), p.self}));
    }
    return obj(vm.new_tuple({vm.str(s.substr(0, pos)), p[0], vm.str(s.substr(pos + sep.size()))}));
}

METHOD(str_removeprefix) {
    Params             p(vm, bound, args, "removeprefix");
    std::string const& s      = str_arg(vm, p.self, "removeprefix")->data;
    std::string const& prefix = str_arg(vm, p[0], "removeprefix")->data;
    if (!prefix.empty() && s.compare(0, prefix.size(), prefix) == 0) {
        return vm.str(s.substr(prefix.size()));
    }
    return p.self;
}

METHOD(str_removesuffix) {
    Params             p(vm, bound, args, "removesuffix");
    std::string const& s      = str_arg(vm, p.self, "removesuffix")->data;
    std::string const& suffix = str_arg(vm, p[0], "removesuffix")->data;
    if (!suffix.empty() && s.size() >= suffix.size() &&
        s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return vm.str(s.substr(0, s.size() - suffix.size()));
    }
    return p.self;
}

METHOD(str_isascii) {
    Params p(vm, bound, args, "isascii");
    return TValue::boolean(str_arg(vm, p.self, "isascii")->ascii);
}

METHOD(str_isidentifier) {
    Params p(vm, bound, args, "isidentifier");
    bool   first = true;
    for (auto c: utf8_chars(str_arg(vm, p.self, "isidentifier")->data)) {
        uint32_t cp = utf8_decode(c);
        bool     ok = cp == '_' || is_alpha_char(cp) || (!first && char_is(cp, std::ctype_base::alnum, ::isalnum));
        if (!ok) {
            return TValue::boolean(false);
        }
        first = false;
    }
    return TValue::boolean(!first);
}

METHOD(str_isprintable) {
    Params p(vm, bound, args, "isprintable");
    for (auto c: utf8_chars(str_arg(vm, p.self, "isprintable")->data)) {
        uint32_t cp = utf8_decode(c);
        if (!is_printable(cp)) {
            return TValue::boolean(false);
        }
    }
    return TValue::boolean(true);
}

METHOD(str_istitle) {
    Params p(vm, bound, args, "istitle");
    bool   cased    = false;
    bool   previous = false;  // the previous character is cased
    for (auto c: utf8_chars(str_arg(vm, p.self, "istitle")->data)) {
        uint32_t cp = utf8_decode(c);
        if (is_upper_char(cp) || is_title_char(cp)) {
            if (previous) {
                return TValue::boolean(false);
            }
            previous = cased = true;
        } else if (is_lower_char(cp)) {
            if (!previous) {
                return TValue::boolean(false);
            }
            previous = cased = true;
        } else {
            previous = false;
        }
    }
    return TValue::boolean(cased);
}

METHOD(str_swapcase) {
    Params      p(vm, bound, args, "swapcase");
    std::string out;
    for (auto c: utf8_chars(str_arg(vm, p.self, "swapcase")->data)) {
        uint32_t cp = utf8_decode(c);
        out += is_upper_char(cp) ? lower_text(cp) : is_lower_char(cp) ? upper_text(cp) : utf8_encode(cp);
    }
    return vm.str(out);
}

METHOD(str_casefold) {
    Params      p(vm, bound, args, "casefold");
    std::string out;
    for (auto c: utf8_chars(str_arg(vm, p.self, "casefold")->data)) {
        uint32_t cp = utf8_decode(c);
        out += cp == 0xDF ? std::string("ss") : lower_text(cp);
    }
    return vm.str(out);
}

METHOD(str_expandtabs) {
    Params      p(vm, bound, args, "expandtabs");
    TValue      size    = p.arg(0, "tabsize", TValue::integer(8));
    int64_t     tabsize = vm.plain(size).as_int();
    std::string out;
    int64_t     column = 0;
    for (auto c: utf8_chars(str_arg(vm, p.self, "expandtabs")->data)) {
        vm.tick_native();
        if (c == "\t") {
            if (tabsize > 0) {
                int64_t spaces = tabsize - column % tabsize;
                out.append(std::size_t(spaces), ' ');
                column += spaces;
            }
        } else {
            out += c;
            column = (c == "\n" || c == "\r") ? 0 : column + 1;
        }
    }
    return vm.str(out);
}

METHOD(str_format_map) {
    Params p(vm, bound, args, "format_map");
    if (p.size() != 1) {
        vm.raise(vm.b.TypeError, "format_map() takes exactly one argument (" + std::to_string(p.size()) + " given)");
    }
    return vm.str(str_format(vm, str_arg(vm, p.self, "format_map")->data, CallArgs{}, 0, p[0]));
}

// str.translate(table): table[ord(c)] is a str, an int (a code point) or None (deleted), a
// LookupError keeps the character
METHOD(str_translate) {
    Params      p(vm, bound, args, "translate");
    TValue      table = p[0];
    std::string out;
    for (auto c: utf8_chars(str_arg(vm, p.self, "translate")->data)) {
        vm.tick_native();
        TValue key = TValue::integer(int64_t(utf8_decode(c)));
        TValue value;
        if (table.is<Dict>() && table.as<Dict>()->subclass == nullptr) {
            TValue* found = table.as<Dict>()->table.find(key);
            if (found == nullptr) {
                out += c;
                continue;
            }
            value = *found;
        } else {
            try {
                value = vm.getitem(table, key);
            } catch (ScriptError& err) {
                if (!vm.isinstance(err.exception, vm.b.LookupError)) {
                    throw;
                }
                out += c;
                continue;
            }
        }
        value = vm.plain(value);
        if (value.is_none()) {
            continue;
        }
        if (value.is_integral()) {
            int64_t cp = value.as_int();
            if (cp < 0 || cp > 0x10FFFF) {
                vm.raise(vm.b.ValueError, "character mapping must be in range(0x110000)");
            }
            out += utf8_encode(uint32_t(cp));
        } else if (value.is<String>()) {
            out += value.as<String>()->data;
        } else {
            vm.raise(vm.b.TypeError, "character mapping must return integer, None or str");
        }
    }
    return vm.str(out);
}

// str.maketrans(x[, y[, z]]) (a staticmethod): the table of str.translate
static TValue str_maketrans(VM& vm, TValue, CallArgs const& args) {
    if (args.npos < 1 || args.npos > 3) {
        vm.raise(vm.b.TypeError, "maketrans() takes from 1 to 3 positional arguments but " +
                                     std::to_string(args.npos) + " were given");
    }
    GCSafe safe(vm);
    Dict*  result = vm.new_dict();
    Pin    pin(vm, {obj(result)});
    if (args.npos == 1) {
        TValue x = args[0];
        if (!x.is<Dict>()) {
            vm.raise(vm.b.TypeError, "if you give only one argument to maketrans it must be a dict");
        }
        for (auto& e: x.as<Dict>()->table.entries) {
            if (!e.alive) {
                continue;
            }
            TValue key = vm.plain(e.key);
            if (key.is<String>()) {
                if (key.as<String>()->length != 1) {
                    vm.raise(vm.b.ValueError, "string keys in translate table must be of length 1");
                }
                key = TValue::integer(int64_t(utf8_decode(key.as<String>()->data)));
            } else if (!key.is_integral()) {
                vm.raise(vm.b.TypeError, "keys in translate table must be strings or integers");
            }
            result->table.set(key, e.value);
        }
        return obj(result);
    }
    String* x = str_arg(vm, args[0], "maketrans");
    String* y = str_arg(vm, args[1], "maketrans");
    if (x->length != y->length) {
        vm.raise(vm.b.ValueError, "the first two maketrans arguments must have equal length");
    }
    std::vector<std::string_view> xs = utf8_chars(x->data);
    std::vector<std::string_view> ys = utf8_chars(y->data);
    for (std::size_t i = 0; i < xs.size(); i++) {
        result->table.set(TValue::integer(int64_t(utf8_decode(xs[i]))), TValue::integer(int64_t(utf8_decode(ys[i]))));
    }
    if (args.npos == 3) {
        for (auto c: utf8_chars(str_arg(vm, args[2], "maketrans")->data)) {
            result->table.set(TValue::integer(int64_t(utf8_decode(c))), TValue::none());
        }
    }
    return obj(result);
}

static TValue justify(VM& vm, TValue bound, CallArgs const& args, char align, const char* name) {
    Params      p(vm, bound, args, name);
    String*     s = str_arg(vm, p.self, name);
    FormatSpec  spec;
    vm.check_size(std::size_t(std::max<int64_t>(0, p[0].as_int())));
    spec.width = int(p[0].as_int());
    spec.align = align;
    if (p.size() > 1) {
        spec.fill = str_arg(vm, p[1], name)->data[0];
    }
    return vm.str(pad(spec, "", s->data, align));
}

METHOD(str_center) { return justify(vm, bound, args, '^', "center"); }
METHOD(str_ljust) { return justify(vm, bound, args, '<', "ljust"); }
METHOD(str_rjust) { return justify(vm, bound, args, '>', "rjust"); }

METHOD(str_zfill) {
    Params      p(vm, bound, args, "zfill");
    std::string s     = str_arg(vm, p.self, "zfill")->data;
    int64_t     width = p[0].as_int();
    if (int64_t(s.size()) >= width) {
        return p.self;
    }
    vm.check_size(std::size_t(width));
    std::string sign;
    if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
        sign = s.substr(0, 1);
        s    = s.substr(1);
    }
    return vm.str(sign + std::string(std::size_t(width) - s.size() - sign.size(), '0') + s);
}


// bytes % args: formatted like str % args on the latin-1 text, %s / %b take bytes, %(key)
// looks up the bytes key
std::string bytes_percent_format(VM& vm, std::string const& fmt, TValue args) {
    PercentHooks hooks;
    hooks.lookup = [&](std::string const& key) -> TValue {
        TValue  name = vm.new_bytes(encode_text(vm, key, "latin-1"));
        TValue* v    = args.as<Dict>()->table.find(name);
        if (v == nullptr) {
            vm.raise_value(key_error(vm, name));
        }
        return *v;
    };
    hooks.convert = [&](TValue value, char type) -> TValue {
        if (type == 's') {  // %s and %b insert the bytes as they are
            buffer::MemoryView view;
            if (!vm.get_buffer(value, view)) {
                TValue method;
                if (vm.special(value, vm.intern("__bytes__"), method)) {
                    value = vm.call(method, {});
                    vm.get_buffer(value, view);
                }
            }
            if (view.released()) {
                vm.raise(vm.b.TypeError, "%b requires a bytes-like object, or an object that implements "
                                         "__bytes__, not '" + vm.type_name(value) + "'");
            }
            return vm.str(decode_bytes(vm, view.tobytes(), "latin-1"));
        }
        if (type == 'c') {  // an int in range(256) or a single byte
            if (value.is<Bytes>() && value.as<Bytes>()->data.size() == 1) {
                return vm.str(decode_bytes(vm, value.as<Bytes>()->data, "latin-1"));
            }
            if (value.is<ByteArray>() && value.as<ByteArray>()->data.size() == 1) {
                return vm.str(decode_bytes(vm, value.as<ByteArray>()->data.str(), "latin-1"));
            }
            if (!value.is_integral() && !value.is<Long>()) {
                vm.raise(vm.b.TypeError, "%c requires an integer in range(256) or a single byte");
            }
            if (value.is<Long>() || value.as_int() < 0 || value.as_int() > 255) {
                vm.raise(vm.b.OverflowError, "%c arg not in range(256)");
            }
            return vm.str(utf8_encode(uint32_t(value.as_int())));
        }
        return value;
    };

    std::string text = decode_bytes(vm, fmt, "latin-1");
    // %b is %s, %r is %a for bytes
    for (std::size_t i = 0; i < text.size(); i++) {
        if (text[i] != '%') {
            continue;
        }
        std::size_t j = i + 1;
        if (j < text.size() && text[j] == '(') {  // the key, up to the matching parenthesis
            for (int depth = 0; j < text.size(); j++) {
                depth += text[j] == '(' ? 1 : text[j] == ')' ? -1 : 0;
                if (depth == 0) {
                    break;
                }
            }
            j += 1;
        }
        while (j < text.size() && text[j] != '\0' && std::strchr("#0- +123456789.*hlL", text[j]) != nullptr) {
            j++;
        }
        if (j < text.size() && text[j] == 'b') {
            text[j] = 's';
        } else if (j < text.size() && text[j] == 'r') {
            text[j] = 'a';
        }
        i = j;
    }
    return encode_text(vm, percent_format(vm, text, args, &hooks), "latin-1");
}

// UnicodeEncodeError / UnicodeDecodeError(encoding, object, start, end, reason)
[[noreturn]] static void raise_unicode_error(VM& vm, Class* cls, const char* encoding, TValue object, std::size_t start,
                                             std::size_t end, const char* reason) {
    std::vector<TValue> args = {vm.str(encoding), object, TValue::integer(int64_t(start)),
                                TValue::integer(int64_t(end)), vm.str(reason)};
    PinVector           pin(vm, args);
    CallArgs            call;
    call.pos  = args.data();
    call.npos = int(args.size());
    vm.raise_value(vm.call(obj(cls), call));
}

std::string encode_text(VM& vm, std::string const& text, std::string encoding) {
    return encode_text(vm, text, std::move(encoding), "strict");
}

// utf-8 text to bytes in the given encoding; errors is the python error handler (strict,
// ignore, replace, backslashreplace, xmlcharrefreplace), looked up only when a character can
// not be encoded (like python)
std::string encode_text(VM& vm, std::string const& text, std::string encoding, std::string const& errors) {
    std::transform(encoding.begin(), encoding.end(), encoding.begin(), ::tolower);
    std::replace(encoding.begin(), encoding.end(), '_', '-');
    if (encoding == "utf-8" || encoding == "utf8") {
        return text;
    }
    bool ascii = encoding == "ascii" || encoding == "us-ascii";
    if (ascii || encoding == "latin-1" || encoding == "latin1" || encoding == "iso-8859-1") {
        std::string out;
        std::size_t pos   = 0;
        uint32_t    limit = ascii ? 0x80u : 0x100u;
        auto        chars = utf8_chars(text);
        for (auto it = chars.begin(); it != chars.end(); ++it, ++pos) {
            uint32_t cp = utf8_decode(*it);
            if (cp < limit) {
                out += char(cp);
                continue;
            }
            char buf[24];
            if (errors == "ignore") {
            } else if (errors == "replace") {
                out += '?';
            } else if (errors == "backslashreplace") {
                snprintf(buf, sizeof(buf), cp < 0x100 ? "\\x%02x" : (cp < 0x10000 ? "\\u%04x" : "\\U%08x"), cp);
                out += buf;
            } else if (errors == "xmlcharrefreplace") {
                snprintf(buf, sizeof(buf), "&#%u;", cp);
                out += buf;
            } else if (errors == "strict" || errors == "surrogateescape" || errors == "surrogatepass") {
                // the run of characters the codec can not encode
                std::size_t end = pos + 1;
                for (auto next = std::next(it); next != chars.end() && utf8_decode(*next) >= limit; ++next) {
                    end++;
                }
                raise_unicode_error(vm, vm.b.UnicodeEncodeError, ascii ? "ascii" : "latin-1", vm.str(text), pos, end,
                                    ascii ? "ordinal not in range(128)" : "ordinal not in range(256)");
            } else if (errors == "namereplace") {
                vm.raise(vm.b.NotImplementedError, "the 'namereplace' error handler is not supported");
            } else {
                vm.raise(vm.b.LookupError, "unknown error handler name '" + errors + "'");
            }
        }
        return out;
    }
    vm.raise(vm.b.LookupError, "unknown encoding: " + encoding);
}

// bytes -> utf-8 text; errors is the python error handler (strict, ignore, replace, backslashreplace)
std::string decode_bytes(VM& vm, std::string const& data, std::string encoding, std::string const& errors) {
    std::transform(encoding.begin(), encoding.end(), encoding.begin(), ::tolower);
    std::replace(encoding.begin(), encoding.end(), '_', '-');
    if (encoding == "latin-1" || encoding == "latin1" || encoding == "iso-8859-1") {
        std::string out;
        for (char c: data) {
            out += utf8_encode((unsigned char)(c));
        }
        return out;
    }
    std::size_t i = 0;
    if (encoding == "utf-8-sig" || encoding == "utf8-sig") {
        // the BOM is skipped
        encoding = "utf-8";
        if (data.compare(0, 3, "\xef\xbb\xbf") == 0) {
            i = 3;
        }
    }
    bool ascii = encoding == "ascii" || encoding == "us-ascii";
    if (!ascii && encoding != "utf-8" && encoding != "utf8") {
        vm.raise(vm.b.LookupError, "unknown encoding: " + encoding);
    }
    std::string out;
    std::size_t n = data.size();
    while (i < n) {
        unsigned char c = (unsigned char)(data[i]);
        if (c < 0x80) {
            out += char(c);
            i++;
            continue;
        }
        // the invalid bytes: [i, i + len), python's utf-8 decoder reports the maximal valid prefix
        std::size_t len    = 1;
        const char* reason = "ordinal not in range(128)";
        if (!ascii) {
            int           need = c >= 0xC2 && c <= 0xDF ? 1 : (c >= 0xE0 && c <= 0xEF ? 2 : (c >= 0xF0 && c <= 0xF4 ? 3 : 0));
            unsigned char lo   = c == 0xE0 ? 0xA0 : (c == 0xF0 ? 0x90 : 0x80);
            unsigned char hi   = c == 0xED ? 0x9F : (c == 0xF4 ? 0x8F : 0xBF);
            reason             = "invalid start byte";
            if (need > 0) {
                std::size_t k = 1;
                reason        = nullptr;
                for (; k <= std::size_t(need); k++) {
                    if (i + k >= n) {
                        reason = "unexpected end of data";
                        break;
                    }
                    unsigned char d = (unsigned char)(data[i + k]);
                    if (k == 1 ? (d < lo || d > hi) : (d & 0xC0) != 0x80) {
                        reason = "invalid continuation byte";
                        break;
                    }
                }
                if (reason == nullptr) {
                    out.append(data, i, std::size_t(need) + 1);
                    i += std::size_t(need) + 1;
                    continue;
                }
                len = k;
            }
        }
        if (errors == "strict") {
            raise_unicode_error(vm, vm.b.UnicodeDecodeError, ascii ? "ascii" : "utf-8", vm.new_bytes(data), i, i + len,
                                reason);
        } else if (errors == "replace") {
            out += "\xEF\xBF\xBD";  // U+FFFD
        } else if (errors == "backslashreplace") {
            for (std::size_t k = 0; k < len; k++) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\x%02x", (unsigned char)(data[i + k]));
                out += buf;
            }
        } else if (errors == "surrogateescape" || errors == "surrogatepass") {
            vm.raise(vm.b.NotImplementedError, "the '" + errors + "' error handler is not supported");
        } else if (errors != "ignore") {
            vm.raise(vm.b.LookupError, "unknown error handler name '" + errors + "'");
        }
        i += len;
    }
    return out;
}

std::string decode_bytes(VM& vm, std::string const& data, std::string encoding) {
    return decode_bytes(vm, data, std::move(encoding), "strict");
}

METHOD(str_encode) {
    Params p(vm, bound, args, "encode");
    p.count(0, 2);
    TValue enc    = p.get(0, vm.str("utf-8"));
    TValue errors = p.get(1, vm.str("strict"));
    return vm.new_bytes(encode_text(vm, str_arg(vm, p.self, "encode")->data, str_arg(vm, enc, "encode")->data,
                                    str_arg(vm, errors, "encode")->data));
}

// complex
METHOD(complex_conjugate) {
    Params p(vm, bound, args, "conjugate");
    if (!p.self.is<Complex>()) {
        vm.raise(vm.b.TypeError, "descriptor 'conjugate' requires a 'complex' object");
    }
    return vm.new_complex(p.self.as<Complex>()->real, -p.self.as<Complex>()->imag);
}

// list
METHOD(list_append) {
    Params p(vm, bound, args, "append");
    p.count(1, 1);
    List*       list   = p.self.as<List>();
    std::size_t before = VM::obj_size(list);
    list->items.push_back(p[0]);
    // growing a list in place allocates no object (VM::alloc never sees it): the bytes it grew by
    // are charged to the heap of the sandbox (VM::count_grown)
    vm.count_grown(list, before);
    return TValue::none();
}

METHOD(list_extend) {
    Params p(vm, bound, args, "extend");
    p.count(1, 1);
    std::vector<TValue> items = vm.to_vector(p[0]);
    List*               list  = p.self.as<List>();
    auto&               dest  = list->items;
    std::size_t         before = VM::obj_size(list);
    dest.insert(dest.end(), items.begin(), items.end());
    // `l.extend(l)` doubles the heap of the list without allocating an object: the bytes are
    // charged to the heap of the sandbox here (VM::count_grown), so a program that grows a list in
    // place is stopped by the cap of its host
    vm.count_grown(list, before);
    return TValue::none();
}

METHOD(list_pop) {
    Params p(vm, bound, args, "pop");
    p.count(0, 1);
    auto& items = p.self.as<List>()->items;
    if (items.empty()) {
        vm.raise(vm.b.IndexError, "pop from empty list");
    }
    int64_t i = p.size() > 0 ? p[0].as_int() : int64_t(items.size()) - 1;
    if (i < 0) {
        i += int64_t(items.size());
    }
    if (i < 0 || i >= int64_t(items.size())) {
        vm.raise(vm.b.IndexError, "pop index out of range");
    }
    TValue v = items[std::size_t(i)];
    items.erase(items.begin() + i);
    return v;
}

METHOD(list_insert) {
    Params p(vm, bound, args, "insert");
    p.count(2, 2);
    auto&   items = p.self.as<List>()->items;
    int64_t n     = int64_t(items.size());
    int64_t i     = p[0].as_int();
    if (i < 0) {
        i = std::max<int64_t>(0, i + n);
    }
    i = std::min(i, n);
    std::size_t before = VM::obj_size(p.self.as<List>());
    items.insert(items.begin() + i, p[1]);
    vm.count_grown(p.self.as<List>(), before);
    return TValue::none();
}

METHOD(list_remove) {
    Params p(vm, bound, args, "remove");
    p.count(1, 1);
    auto& items = p.self.as<List>()->items;
    for (std::size_t i = 0; i < items.size(); i++) {
        if (vm.equal(items[i], p[0])) {
            items.erase(items.begin() + long(i));
            return TValue::none();
        }
    }
    vm.raise(vm.b.ValueError, "list.remove(x): x not in list");
}

static TValue sequence_index(VM& vm, std::vector<TValue> const& items, TValue v, const char* what) {
    for (std::size_t i = 0; i < items.size(); i++) {
        if (vm.equal(items[i], v)) {
            return TValue::integer(int64_t(i));
        }
    }
    vm.raise(vm.b.ValueError, std::string(what));
}

static TValue sequence_count(VM& vm, std::vector<TValue> const& items, TValue v) {
    int64_t n = 0;
    for (TValue const& item: items) {
        n += vm.equal(item, v);
    }
    return TValue::integer(n);
}

METHOD(list_index) {
    Params p(vm, bound, args, "index");
    return sequence_index(vm, p.self.as<List>()->items, p[0], (vm.repr(p[0]) + " is not in list").c_str());
}

METHOD(list_count) {
    Params p(vm, bound, args, "count");
    return sequence_count(vm, p.self.as<List>()->items, p[0]);
}

METHOD(list_sort) {
    GCSafe        safe(vm);  // see sort_values
    Params        p(vm, bound, args, "sort");
    if (p.size() > 0) {
        vm.raise(vm.b.TypeError, "sort() takes no positional arguments");
    }
    TValue const* key     = p.kw("key");
    TValue const* reverse = p.kw("reverse");
    // sort a copy: the comparison may call script code that observes the list
    std::vector<TValue> items = p.self.as<List>()->items;
    PinVector           pin(vm, items);
    sort_values(vm, items, key ? *key : TValue::none(), reverse && vm.truthy(*reverse));
    p.self.as<List>()->items = std::move(items);
    return TValue::none();
}

METHOD(list_reverse) {
    Params p(vm, bound, args, "reverse");
    auto&  items = p.self.as<List>()->items;
    std::reverse(items.begin(), items.end());
    return TValue::none();
}

METHOD(list_copy) {
    Params p(vm, bound, args, "copy");
    return obj(vm.new_list(p.self.as<List>()->items));
}

METHOD(list_clear) {
    Params p(vm, bound, args, "clear");
    p.self.as<List>()->items.clear();
    return TValue::none();
}

// tuple
METHOD(tuple_index) {
    Params p(vm, bound, args, "index");
    return sequence_index(vm, p.self.as<Tuple>()->items, p[0], "tuple.index(x): x not in tuple");
}

METHOD(tuple_count) {
    Params p(vm, bound, args, "count");
    return sequence_count(vm, p.self.as<Tuple>()->items, p[0]);
}

// dict
static Dict* dict_self(VM& vm, Params& p) {
    if (!p.self.is<Dict>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + p.name + "' requires a 'dict' object");
    }
    return p.self.as<Dict>();
}

METHOD(dict_get) {
    Params p(vm, bound, args, "get");
    p.count(1, 2);
    if (TValue* v = dict_self(vm, p)->table.find(p[0])) {
        return *v;
    }
    return p.get(1);
}

static TValue dict_view(VM& vm, TValue bound, CallArgs const& args, int mode, const char* name) {
    Params    p(vm, bound, args, name);
    DictView* view = vm.alloc<DictView>();
    view->dict     = dict_self(vm, p);
    view->mode     = mode;
    return obj(view);
}

// mappingproxy (C.__dict__): read only methods, the views are over a copy of the namespace
static HashTable& proxy_self(VM& vm, Params& p) {
    if (!p.self.is<MappingProxy>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + p.name + "' requires a 'mappingproxy' object");
    }
    return p.self.as<MappingProxy>()->table();
}

METHOD(proxy_get) {
    Params p(vm, bound, args, "get");
    p.count(1, 2);
    if (TValue* v = proxy_self(vm, p).find(p[0])) {
        return *v;
    }
    return p.get(1);
}

static TValue proxy_view(VM& vm, TValue bound, CallArgs const& args, int mode, const char* name) {
    Params p(vm, bound, args, name);
    p.count(0, 0);
    Dict* copy  = vm.new_dict();
    copy->table = proxy_self(vm, p);
    if (mode < 0) {
        return obj(copy);
    }
    DictView* view = vm.alloc<DictView>();
    // the proxy of a dict (view.mapping) gives live views, the one of a class a copy
    MappingProxy* proxy = p.self.as<MappingProxy>();
    view->dict          = proxy->dict != nullptr ? proxy->dict : copy;
    view->mode     = mode;
    return obj(view);
}

METHOD(proxy_keys) { return proxy_view(vm, bound, args, 0, "keys"); }
METHOD(proxy_values) { return proxy_view(vm, bound, args, 1, "values"); }
METHOD(proxy_items) { return proxy_view(vm, bound, args, 2, "items"); }
METHOD(proxy_copy) { return proxy_view(vm, bound, args, -1, "copy"); }

METHOD(dict_keys) { return dict_view(vm, bound, args, 0, "keys"); }
METHOD(dict_values) { return dict_view(vm, bound, args, 1, "values"); }
METHOD(dict_items) { return dict_view(vm, bound, args, 2, "items"); }

METHOD(dict_pop) {
    Params p(vm, bound, args, "pop");
    p.count(1, 2);
    Dict* d = dict_self(vm, p);
    if (TValue* v = d->table.find(p[0])) {
        TValue value = *v;
        d->table.erase(p[0]);
        return value;
    }
    if (p.size() == 2) {
        return p[1];
    }
    vm.raise_value(key_error(vm, p[0]));
}

METHOD(dict_popitem) {
    Params p(vm, bound, args, "popitem");
    Dict*  d = dict_self(vm, p);
    for (auto it = d->table.entries.rbegin(); it != d->table.entries.rend(); ++it) {
        if (it->alive) {
            TValue key   = it->key;
            TValue value = it->value;
            d->table.erase(key);
            return obj(vm.new_tuple({key, value}));
        }
    }
    vm.raise(vm.b.KeyError, "popitem(): dictionary is empty");
}

METHOD(dict_setdefault) {
    Params p(vm, bound, args, "setdefault");
    p.count(1, 2);
    Dict* d = dict_self(vm, p);
    if (TValue* v = d->table.find(p[0])) {
        return *v;
    }
    d->table.set(p[0], p.get(1));
    return p.get(1);
}

// The dunders of the builtin containers, for the subclasses: super().__getitem__(i)
struct BuiltinDunder {
    VM&       vm;
    GCObject* saved;
    BuiltinDunder(VM& vm, TValue self): vm(vm), saved(vm.builtin_dunder_of) {
        vm.builtin_dunder_of = self.is_obj() ? self.o : nullptr;
    }
    ~BuiltinDunder() { vm.builtin_dunder_of = saved; }
};

METHOD(builtin_getitem) {
    Params        p(vm, bound, args, "__getitem__");
    p.count(1, 1);
    BuiltinDunder _(vm, p.self);
    return vm.getitem(p.self, p[0]);
}
METHOD(builtin_setitem) {
    Params        p(vm, bound, args, "__setitem__");
    p.count(2, 2);
    BuiltinDunder _(vm, p.self);
    vm.setitem(p.self, p[0], p[1]);
    return TValue::none();
}
METHOD(builtin_delitem) {
    Params        p(vm, bound, args, "__delitem__");
    p.count(1, 1);
    BuiltinDunder _(vm, p.self);
    vm.delitem(p.self, p[0]);
    return TValue::none();
}
METHOD(builtin_len) {
    Params        p(vm, bound, args, "__len__");
    BuiltinDunder _(vm, p.self);
    return TValue::integer(vm.len(p.self));
}
METHOD(builtin_contains) {
    Params        p(vm, bound, args, "__contains__");
    p.count(1, 1);
    BuiltinDunder _(vm, p.self);
    return TValue::boolean(vm.contains(p.self, p[0]));
}
METHOD(builtin_iter) {
    Params        p(vm, bound, args, "__iter__");
    BuiltinDunder _(vm, p.self);
    return vm.iter(p.self);
}
METHOD(builtin_repr) {
    Params p(vm, bound, args, "__repr__");
    if (p.self.is<Instance>() && !vm.is_not_implemented(p.self)) {
        return vm.str(vm.default_repr(p.self));  // an instance of a user subclass (of a builtin class)
    }
    BuiltinDunder _(vm, p.self);
    return vm.str(vm.repr(p.self));
}
static TValue fn_reversed(VM& vm, TValue, CallArgs const& args);
METHOD(builtin_reversed) {
    Params        p(vm, bound, args, "__reversed__");
    p.count(0, 0);
    BuiltinDunder _(vm, p.self);
    CallArgs      a;
    a.pos  = &p.self;
    a.npos = 1;
    return fn_reversed(vm, TValue::undef(), a);
}

// The dunders of str, bytes, int, float, complex and of the containers, for the subclasses:
// super().__eq__(other), str.__add__(self, other) work on the builtin value (the methods are
// bound to it) and return NotImplemented for the operands of the other types
static int numeric_rank(TValue v) {
    if (v.is_integral() || v.is<Long>()) {
        return 0;
    }
    if (v.is_float()) {
        return 1;
    }
    return v.is<Complex>() ? 2 : -1;
}

static const char* compare_name(OpCode op) {
    switch (op) {
    case OpCode::EQ: return "__eq__";
    case OpCode::NE: return "__ne__";
    case OpCode::LT: return "__lt__";
    case OpCode::LE: return "__le__";
    case OpCode::GT: return "__gt__";
    default: return "__ge__";
    }
}

template <OpCode op>
static TValue compare_dunder_fn(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, compare_name(op));
    p.count(1, 1);
    TValue self  = vm.plain(p.self);
    TValue other = vm.plain(p[0]);
    if (!vm.builtin_comparable(self, other)) {
        return vm.not_implemented;
    }
    BuiltinDunder _(vm, self);
    if (op == OpCode::EQ || op == OpCode::NE) {
        return TValue::boolean(vm.builtin_equal(self, other) == (op == OpCode::EQ));
    }
    try {
        return vm.builtin_compare(op, self, other);
    } catch (ScriptError& err) {
        if (vm.isinstance(err.exception, vm.b.TypeError)) {
            return vm.not_implemented;
        }
        throw;
    }
}

// == of the dict views (with the sets and views) and of mappingproxy (with the dicts)
template <bool eq>
static TValue view_equal(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, eq ? "__eq__" : "__ne__");
    p.count(1, 1);
    TValue other = p[0];
    // mappingproxy compares its mapping (never NotImplemented)
    bool ok = p.self.is<MappingProxy>() || other.is<Set>() || (other.is<DictView>() && other.as<DictView>()->mode != 1);
    if (!ok) {
        return vm.not_implemented;
    }
    return TValue::boolean(vm.equal(p.self, other) == eq);
}

// int.__format__, float.__format__, complex.__format__, str.__format__
METHOD(builtin_format) {
    Params p(vm, bound, args, "__format__");
    p.count(1, 1);
    if (!p[0].is<String>()) {
        vm.raise(vm.b.TypeError, "__format__() argument must be str, not " + vm.type_name(p[0]));
    }
    return vm.str(vm.format(vm.plain(p.self), p[0].as<String>()->data));
}

// < <= > >= of the keys and items views (with the sets and views)
template <OpCode op>
static TValue view_order(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, compare_name(op));
    p.count(1, 1);
    TValue other = vm.plain(p[0]);
    if (!(other.is<Set>() || (other.is<DictView>() && other.as<DictView>()->mode != 1))) {
        return vm.not_implemented;
    }
    return vm.builtin_compare(op, p.self, other);
}

METHOD(builtin_hash) {
    Params p(vm, bound, args, "__hash__");
    p.count(0, 0);
    return TValue::integer(int64_t(vm.hash(vm.plain(p.self))));
}

METHOD(builtin_str) {
    Params p(vm, bound, args, "__str__");
    p.count(0, 0);
    TValue self = vm.plain(p.self);
    return self.is<String>() ? self : vm.str(vm.to_str(self));
}

// a + b (reflected: b + a)
template <OpCode op, bool reflected>
static TValue builtin_arith(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "operator");
    p.count(1, 1);
    TValue self  = vm.plain(p.self);
    TValue other = vm.plain(p[0]);
    int    rank  = numeric_rank(self);
    if (other.is<Instance>() || (rank >= 0 && (numeric_rank(other) < 0 || numeric_rank(other) > rank))) {
        return vm.not_implemented;
    }
    BuiltinDunder _(vm, self);
    try {
        return reflected ? vm.builtin_binop(op, other, self) : vm.builtin_binop(op, self, other);
    } catch (ScriptError& err) {
        if (vm.isinstance(err.exception, vm.b.TypeError)) {
            return vm.not_implemented;
        }
        throw;
    }
}

// a op= b of the mutable containers (list +=, set |=, dict |=): the set operators return
// NotImplemented for the operands of the other types (list += and dict |= take any iterable)
template <OpCode op>
static TValue builtin_inplace(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "operator");
    p.count(1, 1);
    if (p[0].is<Instance>()) {
        return vm.not_implemented;
    }
    BuiltinDunder _(vm, p.self);
    if (op == OpCode::MUL && p.self.is<List>()) {
        math_index(vm, p[0]);  // list.__imul__("x"): not an int (`*=` tries "x".__rmul__ first)
    }
    try {
        return vm.inplace(op, p.self, vm.plain(p[0]));
    } catch (ScriptError& err) {
        if (p.self.is<Set>() && vm.isinstance(err.exception, vm.b.TypeError)) {
            return vm.not_implemented;
        }
        throw;
    }
}

template <OpCode op>
static TValue builtin_unary(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "operator");
    p.count(0, 0);
    return vm.unary(op, vm.plain(p.self));
}

static TValue call_with(TValue (*fn)(VM&, TValue, CallArgs const&), VM& vm, TValue arg) {
    CallArgs a;
    a.pos  = &arg;
    a.npos = 1;
    return fn(vm, TValue::undef(), a);
}

METHOD(builtin_abs) {
    Params p(vm, bound, args, "__abs__");
    p.count(0, 0);
    return call_with(fn_abs, vm, vm.plain(p.self));
}

METHOD(builtin_bool) {
    Params p(vm, bound, args, "__bool__");
    p.count(0, 0);
    return TValue::boolean(vm.truthy(vm.plain(p.self)));
}

METHOD(builtin_int) {
    Params p(vm, bound, args, "__int__");
    p.count(0, 0);
    return call_with(ctor_int, vm, vm.plain(p.self));
}

METHOD(builtin_float) {
    Params p(vm, bound, args, "__float__");
    p.count(0, 0);
    return call_with(ctor_float, vm, vm.plain(p.self));
}

// __init__ of the mutable containers, for the subclasses: super().__init__(values)
METHOD(dict_init) {
    Params p(vm, bound, args, "__init__");
    Dict*  d = dict_self(vm, p);
    d->table = HashTable();
    if (p.size() > 0) {
        dict_update(vm, d, p[0]);
    }
    for (int i = 0; i < args.nkw; i++) {
        d->table.set(args.kwnames[std::size_t(i)], args.kw[i]);
    }
    return TValue::none();
}

METHOD(list_init) {
    Params p(vm, bound, args, "__init__");
    p.count(0, 1);
    if (!p.self.is<List>()) {
        vm.raise(vm.b.TypeError, "descriptor '__init__' requires a 'list' object");
    }
    p.self.as<List>()->items = p.size() > 0 ? vm.to_vector(p[0]) : std::vector<TValue>();
    return TValue::none();
}

METHOD(set_init) {
    Params p(vm, bound, args, "__init__");
    p.count(0, 1);
    if (!p.self.is<Set>()) {
        vm.raise(vm.b.TypeError, "descriptor '__init__' requires a 'set' object");
    }
    p.self.as<Set>()->table.clear();
    if (p.size() > 0) {
        vm.update_set(p.self.as<Set>(), p[0]);
    }
    return TValue::none();
}

METHOD(dict_update) {
    Params p(vm, bound, args, "update");
    Dict*  d = dict_self(vm, p);
    std::size_t before = VM::obj_size(d);
    if (p.size() > 0) {
        dict_update(vm, d, p[0]);
    }
    for (int i = 0; i < args.nkw; i++) {
        d->table.set(args.kwnames[std::size_t(i)], args.kw[i]);
    }
    // the dict grew in place: its table is charged to the heap (VM::count_grown)
    vm.count_grown(d, before);
    return TValue::none();
}

METHOD(dict_copy) {
    Params p(vm, bound, args, "copy");
    Dict*  d = vm.new_dict();
    dict_update(vm, d, p.self);
    return obj(d);
}

METHOD(dict_clear) {
    Params p(vm, bound, args, "clear");
    dict_self(vm, p)->table.clear();
    return TValue::none();
}

static TValue dict_fromkeys(VM& vm, TValue bound, CallArgs const& args) {
    // called on the class: dict.fromkeys(keys, value)
    Fn    a(vm, args, "fromkeys");
    Dict* d = vm.new_dict();
    for (TValue const& k: vm.to_vector(a[0])) {
        d->table.set(k, a.get(1));
    }
    return obj(d);
}

// set
static Set* set_self(VM& vm, Params& p) {
    if (!p.self.is<Set>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + p.name + "' requires a 'set' object");
    }
    return p.self.as<Set>();
}

METHOD(set_add) {
    Params p(vm, bound, args, "add");
    p.count(1, 1);
    Set*        s      = set_self(vm, p);
    std::size_t before = VM::obj_size(s);
    s->table.set(p[0], TValue::none());
    // a set that grows in place allocates no object: its table is charged to the heap (VM::count_grown)
    vm.count_grown(s, before);
    return TValue::none();
}

METHOD(set_remove) {
    Params p(vm, bound, args, "remove");
    p.count(1, 1);
    if (!set_self(vm, p)->table.erase(p[0])) {
        vm.raise_value(key_error(vm, p[0]));
    }
    return TValue::none();
}

METHOD(set_discard) {
    Params p(vm, bound, args, "discard");
    p.count(1, 1);
    set_self(vm, p)->table.erase(p[0]);
    return TValue::none();
}

METHOD(set_pop) {
    Params p(vm, bound, args, "pop");
    Set*   s = set_self(vm, p);
    TValue key;
    if (!s->table.set_pop(key)) {
        vm.raise(vm.b.KeyError, "pop from an empty set");
    }
    return key;
}

METHOD(set_clear) {
    Params p(vm, bound, args, "clear");
    set_self(vm, p)->table.clear();
    return TValue::none();
}

METHOD(set_copy) {
    Params p(vm, bound, args, "copy");
    Set*   self = set_self(vm, p);
    if (p.size() > 0) {
        vm.raise(vm.b.TypeError, std::string(self->frozen ? "frozenset" : "set") + ".copy() takes no arguments (" +
                                     std::to_string(p.size()) + " given)");
    }
    if (self->frozen && p.self.o->subclass == nullptr) {
        return p.self;  // immutable, the copy is itself
    }
    return obj(vm.copy_set(self));
}

METHOD(set_update) {
    Params p(vm, bound, args, "update");
    Set*   s = set_self(vm, p);
    std::size_t before = VM::obj_size(s);
    for (int i = 0; i < p.size(); i++) {
        vm.update_set(s, p[i]);
    }
    // the set grew in place: its table is charged to the heap (VM::count_grown)
    vm.count_grown(s, before);
    return TValue::none();
}

// set.intersection_update / difference_update (python swaps the bodies of the set and of the
// result) / symmetric_difference_update
METHOD(set_intersection_update) {
    Params p(vm, bound, args, "intersection_update");
    Set*   s      = set_self(vm, p);
    TValue result = obj(s);
    Pin    pin(vm, {result});
    for (int i = 0; i < p.size(); i++) {
        pin[0] = obj(vm.intersect_sets(pin[0].as<Set>(), p[i]));
    }
    if (pin[0].as<Set>() != s) {
        s->table = pin[0].as<Set>()->table;
    }
    return TValue::none();
}

METHOD(set_difference_update) {
    Params p(vm, bound, args, "difference_update");
    Set*   s = set_self(vm, p);
    for (int i = 0; i < p.size(); i++) {
        vm.subtract_from_set(s, p[i]);
    }
    return TValue::none();
}

METHOD(set_symmetric_difference_update) {
    Params p(vm, bound, args, "symmetric_difference_update");
    p.count(1, 1);
    vm.xor_into_set(set_self(vm, p), p[0]);
    return TValue::none();
}

// the methods taking any iterables (python's set_union, set_intersection_multi,
// set_difference_multi, set_symmetric_difference)
static TValue set_binop(VM& vm, TValue bound, CallArgs const& args, OpCode op, const char* name) {
    Params p(vm, bound, args, name);
    Set*   so = set_self(vm, p);
    if (op == OpCode::BXOR) {
        p.count(1, 1);
        return obj(vm.xor_sets(so, p[0]));
    }
    if (p.size() == 0 || op == OpCode::BOR) {
        Set* result = vm.copy_set(so);
        Pin  pin(vm, {obj(result)});
        for (int i = 0; op == OpCode::BOR && i < p.size(); i++) {
            if (!(p[i].is<Set>() && p[i].as<Set>() == so)) {
                vm.update_set(result, p[i]);
            }
        }
        return obj(result);
    }
    Pin pin(vm, {obj(so)});
    for (int i = 0; i < p.size(); i++) {
        Set* current = pin[0].as<Set>();
        if (op == OpCode::BAND) {
            pin[0] = obj(vm.intersect_sets(current, p[i]));
        } else if (i == 0) {
            pin[0] = obj(vm.subtract_sets(current, p[i]));
        } else {
            vm.subtract_from_set(current, p[i]);
        }
    }
    return pin[0];
}

METHOD(set_union) { return set_binop(vm, bound, args, OpCode::BOR, "union"); }
METHOD(set_intersection) { return set_binop(vm, bound, args, OpCode::BAND, "intersection"); }
METHOD(set_difference) { return set_binop(vm, bound, args, OpCode::SUB, "difference"); }
METHOD(set_symmetric_difference) { return set_binop(vm, bound, args, OpCode::BXOR, "symmetric_difference"); }

static TValue to_set(VM& vm, TValue v) {
    if (v.is<Set>()) {
        return v;
    }
    return obj(vm.to_set(v));
}

METHOD(set_issubset) {
    Params p(vm, bound, args, "issubset");
    return vm.compare(OpCode::LE, obj(set_self(vm, p)), to_set(vm, p[0]));
}

METHOD(set_issuperset) {
    Params p(vm, bound, args, "issuperset");
    return vm.compare(OpCode::GE, obj(set_self(vm, p)), to_set(vm, p[0]));
}

METHOD(set_isdisjoint) {
    Params p(vm, bound, args, "isdisjoint");
    Set*   s     = set_self(vm, p);
    TValue other = to_set(vm, p[0]);
    for (auto& e: s->table.entries) {
        if (e.alive && other.as<Set>()->table.find(e.key)) {
            return TValue::boolean(false);
        }
    }
    return TValue::boolean(true);
}

// int / float
METHOD(int_bit_length) {
    Params   p(vm, bound, args, "bit_length");
    if (p.self.is<Long>()) {
        return TValue::integer(int64_t(p.self.as<Long>()->value.bit_length()));
    }
    uint64_t v = uint64_t(std::llabs(p.self.as_int()));
    int64_t  n = 0;
    while (v) {
        n++;
        v >>= 1;
    }
    return TValue::integer(n);
}

METHOD(float_is_integer) {
    Params p(vm, bound, args, "is_integer");
    double v = p.self.as_float();
    return TValue::boolean(std::isfinite(v) && std::floor(v) == v);
}

// a method without parameters: python's METH_NOARGS message
static void no_args(Params const& p, const char* qualname) {
    if (p.size() != 0 || p.raw.nkw > 0) {
        p.vm.raise(p.vm.b.TypeError,
                   std::string(qualname) + "() takes no arguments (" + std::to_string(p.size() + p.raw.nkw) + " given)");
    }
}

// the int value of an int or a bool (True.real is 1)
static TValue int_value(VM& vm, TValue self, const char* name) {
    if (self.is<Long>()) {
        return self;
    }
    if (!self.is_integral()) {
        vm.raise(vm.b.TypeError,
                 std::string("descriptor '") + name + "' for 'int' objects doesn't apply to a '" +
                     vm.type_name(self) + "' object");
    }
    return TValue::integer(self.as_int());
}

static BigInt int_big(TValue v) { return v.is<Long>() ? v.as<Long>()->value : BigInt(v.as_int()); }

// int.real, int.numerator, int.conjugate()
METHOD(int_self) {
    Params p(vm, bound, args, "conjugate");
    no_args(p, "int.conjugate");
    return int_value(vm, p.self, "conjugate");
}

METHOD(int_zero) {
    Params p(vm, bound, args, "imag");
    int_value(vm, p.self, "imag");
    return TValue::integer(0);
}

METHOD(int_one) {
    Params p(vm, bound, args, "denominator");
    int_value(vm, p.self, "denominator");
    return TValue::integer(1);
}

METHOD(int_bit_count) {
    Params p(vm, bound, args, "bit_count");
    no_args(p, "int.bit_count");
    TValue self = int_value(vm, p.self, "bit_count");
    if (self.is<Long>()) {
        std::string bits = self.as<Long>()->value.to_string(2);
        return TValue::integer(int64_t(std::count(bits.begin(), bits.end(), '1')));
    }
    int64_t  v   = self.as_int();
    uint64_t mag = v < 0 ? uint64_t(0) - uint64_t(v) : uint64_t(v);
    return TValue::integer(int64_t(LY_POPCOUNT64(mag)));
}

METHOD(int_as_integer_ratio) {
    Params p(vm, bound, args, "as_integer_ratio");
    no_args(p, "int.as_integer_ratio");
    TValue self = int_value(vm, p.self, "as_integer_ratio");
    return obj(vm.new_tuple({self, TValue::integer(1)}));
}

METHOD(int_is_integer) {
    Params p(vm, bound, args, "is_integer");
    no_args(p, "int.is_integer");
    int_value(vm, p.self, "is_integer");
    return TValue::boolean(true);
}

// the byteorder argument of to_bytes / from_bytes: true for 'little'
static bool little_endian(VM& vm, TValue order) {
    order = vm.plain(order);
    if (!order.is<String>()) {
        vm.raise(vm.b.TypeError, "to_bytes() argument 'byteorder' must be str, not " + vm.type_name(order));
    }
    std::string const& o = order.as<String>()->data;
    if (o != "little" && o != "big") {
        vm.raise(vm.b.ValueError, "byteorder must be either 'little' or 'big'");
    }
    return o == "little";
}

// int.to_bytes(length=1, byteorder='big', *, signed=False)
METHOD(int_to_bytes) {
    Params p(vm, bound, args, "to_bytes");
    p.count(0, 2);
    TValue self   = int_value(vm, p.self, "to_bytes");
    TValue length = vm.plain(p.arg(0, "length", TValue::integer(1)));
    TValue order  = p.arg(1, "byteorder", vm.str("big"));
    bool   sign   = vm.truthy(p.kw("signed") ? *p.kw("signed") : TValue::boolean(false));
    if (!length.is_integral()) {
        vm.raise(vm.b.TypeError, "'" + vm.type_name(length) + "' object cannot be interpreted as an integer");
    }
    if (length.as_int() < 0) {
        vm.raise(vm.b.ValueError, "length argument must be non-negative");
    }
    bool         little = little_endian(vm, order);
    std::size_t  n      = std::size_t(length.as_int());
    BigInt       value  = int_big(self);
    if (value.negative() && !sign) {
        vm.raise(vm.b.OverflowError, "can't convert negative int to unsigned");
    }
    BigInt limit = BigInt(1).shl(uint64_t(8 * n) - (sign && n > 0 ? 1 : 0));
    bool   fits  = n == 0 ? value.is_zero() : (value < limit && !(value < -limit));
    if (!fits) {
        vm.raise(vm.b.OverflowError, "int too big to convert");
    }
    if (value.negative()) {
        value = value + BigInt(1).shl(uint64_t(8 * n));
    }
    std::string out(n, '\0');
    BigInt      mask(0xff);
    for (std::size_t i = 0; i < n; i++) {
        // one shift of a value that shrinks: the i-th iteration moves a value of n - i bytes, so
        // the work of the loop is quadratic in n and the charge grows with it (tick_native rounds
        // the charge down to whole steps, one step per 256 bytes moved)
        vm.tick_native(1 + (n - i));
        char byte = char((value & mask).to_int64());
        out[little ? i : n - 1 - i] = byte;
        value                       = value.shr(8);
    }
    return vm.new_bytes(std::move(out));
}

// int.from_bytes(bytes, byteorder='big', *, signed=False), a classmethod
METHOD(int_from_bytes) {
    Fn a(vm, args, "from_bytes");
    if (a.size() < 1 || !a[0].is<Class>()) {
        vm.raise(vm.b.TypeError, "from_bytes() needs a class");
    }
    Class* cls = a[0].as<Class>();
    if (a.size() > 3) {
        vm.raise(vm.b.TypeError,
                 "from_bytes() takes at most 2 positional arguments (" + std::to_string(a.size() - 1) + " given)");
    }
    TValue data = a.size() > 1 ? a[1] : (a.kw("bytes") ? *a.kw("bytes") : TValue::undef());
    if (data.is_undef()) {
        vm.raise(vm.b.TypeError, "from_bytes() missing required argument 'bytes' (pos 1)");
    }
    TValue order = a.size() > 2 ? a[2] : (a.kw("byteorder") ? *a.kw("byteorder") : vm.str("big"));
    bool   sign  = vm.truthy(a.kw("signed") ? *a.kw("signed") : TValue::boolean(false));
    data         = vm.plain(data);
    if (!data.is<Bytes>()) {
        if (data.is<String>()) {
            vm.raise(vm.b.TypeError, "cannot convert 'str' object to bytes");
        }
        data = vm.call(obj(vm.b.bytes), {data});
    }
    bool               little = little_endian(vm, order);
    std::string const& bytes  = data.as<Bytes>()->data;
    std::size_t        n      = bytes.size();
    BigInt             value(0);
    for (std::size_t i = 0; i < n; i++) {
        // one shift of a value that grows: the i-th iteration moves a value of i bytes, so the
        // work of the loop is quadratic in n and the charge grows with it (tick_native rounds the
        // charge down to whole steps, one step per 256 bytes moved)
        vm.tick_native(1 + i);
        unsigned char byte = (unsigned char)(bytes[little ? n - 1 - i : i]);
        value              = value.shl(8) + BigInt(int64_t(byte));
    }
    if (sign && n > 0 && (unsigned char)(bytes[little ? n - 1 : 0]) & 0x80) {
        value = value - BigInt(1).shl(uint64_t(8 * n));
    }
    TValue result = vm.make_int(value);
    if (cls != vm.b.integer) {
        return vm.call(obj(cls), {result});
    }
    return result;
}

static double float_value(VM& vm, TValue self, const char* name) {
    if (!self.is_float()) {
        vm.raise(vm.b.TypeError,
                 std::string("descriptor '") + name + "' for 'float' objects doesn't apply to a '" +
                     vm.type_name(self) + "' object");
    }
    return self.as_float();
}

// float.real, float.conjugate()
METHOD(float_self) {
    Params p(vm, bound, args, "conjugate");
    no_args(p, "float.conjugate");
    return TValue::number(float_value(vm, p.self, "conjugate"));
}

METHOD(float_zero) {
    Params p(vm, bound, args, "imag");
    float_value(vm, p.self, "imag");
    return TValue::number(0.0);
}

METHOD(float_as_integer_ratio) {
    Params p(vm, bound, args, "as_integer_ratio");
    no_args(p, "float.as_integer_ratio");
    double v = float_value(vm, p.self, "as_integer_ratio");
    if (std::isinf(v)) {
        vm.raise(vm.b.OverflowError, "cannot convert Infinity to integer ratio");
    }
    if (std::isnan(v)) {
        vm.raise(vm.b.ValueError, "cannot convert NaN to integer ratio");
    }
    int    exp  = 0;
    double mant = std::frexp(v, &exp);
    // mant * 2**53 is an integer
    BigInt num = BigInt::from_double_exact(std::ldexp(mant, 53));
    exp -= 53;
    while (exp < 0 && !num.is_zero() && (num & BigInt(1)).is_zero()) {
        num = num.shr(1);
        exp++;
    }
    BigInt den(1);
    if (exp > 0) {
        num = num.shl(uint64_t(exp));
    } else if (exp < 0 && !num.is_zero()) {
        den = den.shl(uint64_t(-exp));
    }
    return obj(vm.new_tuple({vm.make_int(num), vm.make_int(den)}));
}

// float.hex(): python's float_hex
METHOD(float_hex) {
    Params p(vm, bound, args, "hex");
    no_args(p, "float.hex");
    double v = float_value(vm, p.self, "hex");
    if (std::isnan(v)) {
        return vm.str("nan");
    }
    if (std::isinf(v)) {
        return vm.str(v < 0 ? "-inf" : "inf");
    }
    std::string sign = std::signbit(v) ? "-" : "";
    if (v == 0) {
        return vm.str(sign + "0x0.0p+0");
    }
    int    exp   = 0;
    double m     = std::frexp(std::fabs(v), &exp);
    int    shift = 1 - std::max(DBL_MIN_EXP - exp, 0);
    m            = std::ldexp(m, shift);
    exp -= shift;
    static const char* hex = "0123456789abcdef";
    std::string        out = sign + "0x";
    int                d   = int(m);
    out += hex[d];
    m -= d;
    out += '.';
    for (int i = 0; i < (DBL_MANT_DIG - 2) / 4 + 1; i++) {
        m *= 16.0;
        d = int(m);
        out += hex[d];
        m -= d;
    }
    out += 'p';
    out += exp < 0 ? "-" : "+";
    out += std::to_string(std::abs(exp));
    return vm.str(out);
}

// float.fromhex(string), a classmethod
METHOD(float_fromhex) {
    Fn a(vm, args, "fromhex");
    if (a.size() < 1 || !a[0].is<Class>()) {
        vm.raise(vm.b.TypeError, "fromhex() needs a class");
    }
    if (a.size() != 2) {
        vm.raise(vm.b.TypeError,
                 "float.fromhex() takes exactly one argument (" + std::to_string(a.size() - 1) + " given)");
    }
    Class* cls  = a[0].as<Class>();
    TValue text = vm.plain(a[1]);
    if (!text.is<String>()) {
        vm.raise(vm.b.TypeError, "bad argument type for built-in operation");
    }
    std::string const& s   = text.as<String>()->data;
    std::size_t        i   = 0;
    std::size_t        end = s.size();
    while (i < end && std::isspace((unsigned char)(s[i]))) {
        i++;
    }
    while (end > i && std::isspace((unsigned char)(s[end - 1]))) {
        end--;
    }
    std::string body = s.substr(i, end - i);
    std::string sign;
    if (!body.empty() && (body[0] == '+' || body[0] == '-')) {
        sign = body.substr(0, 1);
        body = body.substr(1);
    }
    std::string lower = body;
    for (char& c: lower) {
        c = char(std::tolower((unsigned char)(c)));
    }
    double value = 0;
    if (lower == "inf" || lower == "infinity") {
        value = HUGE_VAL;
    } else if (lower == "nan") {
        value = std::nan("");
    } else {
        std::size_t k = 0;
        if (lower.size() >= 2 && lower[0] == '0' && lower[1] == 'x') {
            k = 2;
        }
        std::size_t digits = 0;
        while (k < lower.size() && std::isxdigit((unsigned char)(lower[k]))) {
            k++;
            digits++;
        }
        if (k < lower.size() && lower[k] == '.') {
            k++;
            while (k < lower.size() && std::isxdigit((unsigned char)(lower[k]))) {
                k++;
                digits++;
            }
        }
        bool ok = digits > 0;
        if (ok && k < lower.size() && lower[k] == 'p') {
            k++;
            if (k < lower.size() && (lower[k] == '+' || lower[k] == '-')) {
                k++;
            }
            std::size_t exp_digits = 0;
            while (k < lower.size() && std::isdigit((unsigned char)(lower[k]))) {
                k++;
                exp_digits++;
            }
            ok = exp_digits > 0;
        }
        if (!ok || k != lower.size()) {
            vm.raise(vm.b.ValueError, "invalid hexadecimal floating-point string");
        }
        std::string literal = lower.compare(0, 2, "0x") == 0 ? lower : "0x" + lower;
        value               = std::strtod(literal.c_str(), nullptr);
        if (std::isinf(value)) {
            vm.raise(vm.b.OverflowError, "hexadecimal value too large to represent as a float");
        }
    }
    TValue result = TValue::number(sign == "-" ? -value : value);
    if (cls != vm.b.floating) {
        return vm.call(obj(cls), {result});
    }
    return result;
}

// generator
//
// PEP 380: while a generator is suspended in `yield from it`, gen->yieldfrom is `it`:
// send() / next() resume the generator, whose __builtin_yield_from steps `it`, throw() and
// close() are forwarded to `it` first (gen_throw / gen_close, like CPython's genobject.c)

// StopIteration carrying the return value of a finished generator
[[noreturn]] static void stop_iteration(VM& vm, Generator* gen) {
    TValue exc = vm.make_exception(vm.b.StopIteration, "");
    exc.as<Instance>()->attrs().set(obj(vm.names.value), gen->retval);
    vm.raise_value(exc);
}

static void check_not_running(VM& vm, Generator* gen) {
    if (gen->running) {
        vm.raise(vm.b.ValueError, "generator already executing");
    }
}


// close() the sub iterator of `yield from` (its close method if it has one), the generator is
// executing meanwhile; returns the exception it raised (undef if none)
static TValue close_sub_iterator(VM& vm, Generator* gen, TValue sub) {
    gen->running = true;
    try {
        if (sub.is<Generator>()) {
            gen_close(vm, sub.as<Generator>());
        } else {
            TValue method;
            if (vm.try_getattr(sub, vm.intern("close"), method)) {
                vm.call(method, {});
            }
        }
    } catch (ScriptError& err) {
        gen->running = false;
        return err.exception;
    }
    gen->running = false;
    return TValue::undef();
}

// gen.throw(): `exc` is the exception instance, `raw` the arguments given to throw() (forwarded
// to the throw method of a sub iterator that is not a generator); returns false when the
// generator finished (gen->retval)
bool gen_throw(VM& vm, Generator* gen, TValue exc, std::vector<TValue> const& raw, TValue& out) {
    check_not_running(vm, gen);
    TValue sub = gen->yieldfrom;
    if (gen->finished || sub.is_undef()) {
        if (gen->finished) {
            vm.raise_value(exc);
        }
        return vm.resume(gen, TValue::none(), out, exc);
    }

    if (vm.isinstance(exc, vm.b.GeneratorExit)) {
        gen->yieldfrom = TValue::undef();
        TValue err     = close_sub_iterator(vm, gen, sub);
        return vm.resume(gen, TValue::none(), out, err.is_undef() ? exc : err);
    }

    // the sub iterator handles the exception: it yields, returns or raises
    enum { Yielded, Returned, Raised, NoThrow } outcome = Yielded;
    TValue value;
    gen->running = true;
    try {
        if (sub.is<Generator>()) {
            Generator* subgen = sub.as<Generator>();
            if (gen_throw(vm, subgen, exc, raw, value)) {
                outcome = Yielded;
            } else {
                outcome = Returned;
                value   = subgen->retval;
            }
        } else {
            TValue method;
            if (vm.try_getattr(sub, vm.intern("throw"), method)) {
                CallArgs args;
                args.pos  = raw.data();
                args.npos = int(raw.size());
                value     = vm.call(method, args);
            } else {
                outcome = NoThrow;
            }
        }
    } catch (ScriptError& err) {
        if (vm.isinstance(err.exception, vm.b.StopIteration)) {
            outcome = Returned;
            value   = vm.getattr(err.exception, vm.names.value);
        } else {
            outcome = Raised;
            value   = err.exception;
        }
    }
    gen->running = false;

    switch (outcome) {
    case Yielded: out = value; return true;
    case Returned:
        // the generator resumes with the return value as the result of `yield from`
        gen->yieldfrom          = TValue::undef();
        gen->yieldfrom_returned = true;
        return vm.resume(gen, value, out);
    case Raised: gen->yieldfrom = TValue::undef(); return vm.resume(gen, TValue::none(), out, value);
    case NoThrow: gen->yieldfrom = TValue::undef(); return vm.resume(gen, TValue::none(), out, exc);
    }
    return false;
}

// gen.close(): GeneratorExit is raised in the generator so its finally blocks run
void gen_close(VM& vm, Generator* gen) {
    if (!gen->started || gen->finished) {
        gen->finished = true;
        return;
    }
    check_not_running(vm, gen);
    TValue err;
    if (!gen->yieldfrom.is_undef()) {
        TValue sub     = gen->yieldfrom;
        gen->yieldfrom = TValue::undef();
        err            = close_sub_iterator(vm, gen, sub);
    } else {
        err = TValue::undef();
    }
    bool yielded = false;
    try {
        TValue out;
        TValue exc = err.is_undef() ? vm.make_exception(vm.b.GeneratorExit, "") : err;
        yielded    = vm.resume(gen, TValue::none(), out, exc);
    } catch (ScriptError& e) {
        if (vm.isinstance(e.exception, vm.b.GeneratorExit) || vm.isinstance(e.exception, vm.b.StopIteration)) {
            return;
        }
        throw;
    }
    if (yielded) {
        vm.raise(vm.b.RuntimeError, "generator ignored GeneratorExit");
    }
}

METHOD(generator_send) {
    Params p(vm, bound, args, "send");
    p.count(1, 1);
    Generator* gen = p.self.as<Generator>();
    TValue     out;
    if (!vm.resume(gen, p[0], out)) {
        stop_iteration(vm, gen);
    }
    return out;
}

METHOD(generator_next) {
    Params        p(vm, bound, args, "__next__");
    TValue        out;
    // super().__next__() in the __next__ of a user subclass of enumerate, zip, ...
    std::optional<BuiltinDunder> guard;
    if (p.self.is_obj() && p.self.o->subclass != nullptr) {
        guard.emplace(vm, p.self);
    }
    if (!vm.next(p.self, out)) {
        if (p.self.is<Generator>()) {
            stop_iteration(vm, p.self.as<Generator>());
        }
        vm.raise(vm.b.StopIteration, "");
    }
    return out;
}

// gen.throw(exc) / gen.throw(cls[, value]): raise in the generator where it is suspended
METHOD(generator_throw) {
    Params p(vm, bound, args, "throw");
    p.count(1, 3);
    Generator*          gen = p.self.as<Generator>();
    std::vector<TValue> raw;
    for (int i = 0; i < p.size(); i++) {
        raw.push_back(p[i]);
    }
    TValue exc = p[0];
    if (exc.is<Class>()) {
        exc = p.size() > 1 && !p[1].is_none() ? vm.call(exc, {p[1]}) : vm.call(exc, {});
    }
    TValue out;
    if (!gen_throw(vm, gen, exc, raw, out)) {
        stop_iteration(vm, gen);
    }
    return out;
}

METHOD(generator_close) {
    Params p(vm, bound, args, "close");
    gen_close(vm, p.self.as<Generator>());
    return TValue::none();
}

// =============================================================================
// Coroutines and async generators (PEP 492, PEP 525)
// =============================================================================
//
// A coroutine (async def) and an async generator (async def with yield) are Generators
// (Generator::gen_kind): `await x` steps the iterator of x (VM::awaitable_iter) like
// `yield from` does (SEND), its yields go up to whoever drives the outermost coroutine (the
// event loop). An async generator also yields its own values (YIELD with C = 1,
// Generator::async_yield): the awaitables of asend() / athrow() (Iterator ASend, AThrow) turn
// them into the StopIteration that completes the await, like CPython's genobject.c.
// The machinery does not depend on any event loop.

bool is_awaitable_kind(Iterator* it) {
    switch (it->iter_kind) {
    case IterKind::CoroWrapper:
    case IterKind::ASend:
    case IterKind::AThrow:
    case IterKind::ANext: return true;
    default: return false;
    }
}

// StopIteration(value): the awaitable completed with value
[[noreturn]] static void stop_with(VM& vm, TValue value) {
    TValue exc;
    if (value.is_none()) {
        exc = vm.make_exception(vm.b.StopIteration, "");
        exc.as<Instance>()->attrs().set(obj(vm.names.value), value);
    } else {
        exc = vm.call(obj(vm.b.StopIteration), {value});
    }
    vm.raise_value(exc);
}

// the exception of throw(exc) / throw(cls[, value])
static TValue thrown_exception(VM& vm, std::vector<TValue> const& raw) {
    TValue exc = raw[0];
    if (exc.is<Class>()) {
        exc = raw.size() > 1 && !raw[1].is_none() ? vm.call(exc, {raw[1]}) : vm.call(exc, {});
    }
    return exc;
}

// throw `exc` into the iterator `it` an awaitable delegates to; true when it yields
static bool iter_throw(VM& vm, TValue it, TValue exc, std::vector<TValue> const& raw, TValue& out) {
    if (it.is<Generator>()) {
        Generator* gen = it.as<Generator>();
        if (gen_throw(vm, gen, exc, raw, out)) {
            return true;
        }
        out = gen->retval;
        return false;
    }
    if (it.is<Iterator>() && is_awaitable_kind(it.as<Iterator>())) {
        return awaitable_send(vm, it.as<Iterator>(), TValue::none(), exc, &raw, out);
    }
    TValue method;
    if (!vm.try_getattr(it, vm.intern("throw"), method)) {
        vm.raise_value(exc);
    }
    try {
        CallArgs args;
        args.pos  = raw.data();
        args.npos = int(raw.size());
        out       = vm.call(method, args);
        return true;
    } catch (ScriptError& err) {
        if (vm.isinstance(err.exception, vm.b.StopIteration)) {
            out = vm.getattr(err.exception, vm.names.value);
            return false;
        }
        throw;
    }
}

// the outcome of a step of an async generator (CPython's async_gen_unwrap_value): true when it
// awaits (out goes up to the event loop), false when it yielded the value `out`; its end is
// StopAsyncIteration
template <typename Step>
static bool agen_unwrap(VM& vm, Generator* gen, Step&& step, TValue& out) {
    bool yielded = false;
    try {
        yielded = step(out);
    } catch (ScriptError& err) {
        if (vm.isinstance(err.exception, vm.b.StopAsyncIteration) || vm.isinstance(err.exception, vm.b.GeneratorExit)) {
            gen->ag_closed = true;
        }
        gen->ag_running_async = false;
        throw;
    }
    if (!yielded) {
        gen->ag_closed        = true;
        gen->ag_running_async = false;
        vm.raise(vm.b.StopAsyncIteration, "");
    }
    if (gen->async_yield) {
        gen->ag_running_async = false;
        return false;
    }
    return true;
}

enum AwaitableState { AwaitInit = 0, AwaitIter = 1, AwaitClosed = 2 };

bool awaitable_send(VM& vm, Iterator* it, TValue sent, TValue thrown, std::vector<TValue> const* raw, TValue& out) {
    std::vector<TValue> own;
    if (!thrown.is_undef() && raw == nullptr) {
        own.push_back(thrown);
        raw = &own;
    }

    switch (it->iter_kind) {
    case IterKind::CoroWrapper: {
        Generator* coro = it->source.as<Generator>();
        if (!thrown.is_undef()) {
            if (gen_throw(vm, coro, thrown, *raw, out)) {
                return true;
            }
        } else if (vm.resume(coro, sent, out)) {
            return true;
        }
        out = coro->retval;
        return false;
    }

    case IterKind::ASend: {
        Generator* gen = it->source.as<Generator>();
        if (it->index == AwaitClosed) {
            vm.raise(vm.b.RuntimeError, "cannot reuse already awaited __anext__()/asend()");
        }
        bool yielded = false;
        try {
            if (thrown.is_undef()) {
                if (it->index == AwaitInit) {
                    if (gen->ag_running_async) {
                        it->index = AwaitClosed;
                        vm.raise(vm.b.RuntimeError, "anext(): asynchronous generator is already running");
                    }
                    if (sent.is_none()) {
                        sent = it->fn;
                    }
                    it->index = AwaitIter;
                }
                gen->ag_running_async = true;
                yielded = agen_unwrap(vm, gen, [&](TValue& o) { return vm.resume(gen, sent, o); }, out);
            } else {
                yielded = agen_unwrap(vm, gen, [&](TValue& o) { return gen_throw(vm, gen, thrown, *raw, o); }, out);
            }
        } catch (...) {
            it->index = AwaitClosed;
            throw;
        }
        if (!yielded) {
            it->index = AwaitClosed;
        }
        return yielded;
    }

    case IterKind::AThrow: {
        Generator* gen    = it->source.as<Generator>();
        bool       aclose = it->fn.is_undef();
        if (it->index == AwaitClosed) {
            vm.raise(vm.b.RuntimeError, "cannot reuse already awaited aclose()/athrow()");
        }
        bool yielded = false;
        try {
            auto step = [&](TValue& o) -> bool {
                if (!thrown.is_undef()) {
                    return gen_throw(vm, gen, thrown, *raw, o);
                }
                if (it->index == AwaitInit) {
                    if (gen->ag_running_async) {
                        it->index = AwaitClosed;
                        vm.raise(vm.b.RuntimeError, aclose ? "aclose(): asynchronous generator is already running"
                                                           : "athrow(): asynchronous generator is already running");
                    }
                    if (gen->ag_closed) {
                        it->index = AwaitClosed;
                        vm.raise(vm.b.StopAsyncIteration, "");
                    }
                    if (!sent.is_none()) {
                        vm.raise(vm.b.RuntimeError, "can't send non-None value to a just-started coroutine");
                    }
                    it->index             = AwaitIter;
                    gen->ag_running_async = true;
                    if (aclose) {
                        gen->ag_closed = true;
                        TValue exit    = vm.make_exception(vm.b.GeneratorExit, "");
                        return gen_throw(vm, gen, exit, {exit}, o);
                    }
                    std::vector<TValue> const& args = it->subs;
                    return gen_throw(vm, gen, args[0].is<Class>() ? thrown_exception(vm, args) : args[0], args, o);
                }
                return vm.resume(gen, sent, o);
            };

            if (thrown.is_undef() && gen->finished) {
                it->index = AwaitClosed;
                out       = TValue::none();
                return false;
            }
            if (!aclose) {
                yielded = agen_unwrap(vm, gen, step, out);
            } else {
                // aclose(): the generator must not yield a value
                try {
                    yielded = step(out);
                } catch (ScriptError& err) {
                    gen->ag_running_async = false;
                    if (vm.isinstance(err.exception, vm.b.StopAsyncIteration) ||
                        vm.isinstance(err.exception, vm.b.GeneratorExit)) {
                        it->index = AwaitClosed;
                        out       = TValue::none();
                        return false;
                    }
                    throw;
                }
                if (yielded && gen->async_yield) {
                    gen->ag_running_async = false;
                    vm.raise(vm.b.RuntimeError, "async generator ignored GeneratorExit");
                }
                if (!yielded) {
                    gen->ag_running_async = false;
                    out                   = TValue::none();
                }
            }
        } catch (...) {
            it->index = AwaitClosed;
            throw;
        }
        if (!yielded) {
            it->index = AwaitClosed;
        }
        return yielded;
    }

    case IterKind::ANext: {
        if (it->subs.empty()) {
            TValue inner = vm.awaitable_iter(it->source);
            it->subs.push_back(inner);
        }
        TValue inner = it->subs[0];
        try {
            if (thrown.is_undef()) {
                return vm.delegate(nullptr, inner, sent, out);
            }
            return iter_throw(vm, inner, thrown, *raw, out);
        } catch (ScriptError& err) {
            if (vm.isinstance(err.exception, vm.b.StopAsyncIteration)) {
                out = it->fn;
                return false;
            }
            throw;
        }
    }

    default: break;
    }
    vm.raise(vm.b.TypeError, "'" + vm.type_name(obj(it)) + "' object is not awaitable");
}

static Iterator* new_awaitable(VM& vm, IterKind kind, TValue source, TValue fn) {
    Iterator* it  = vm.alloc<Iterator>();
    it->iter_kind = kind;
    it->source    = source;
    it->fn        = fn;
    it->index     = AwaitInit;
    return it;
}

bool VM::type_method(TValue v, String* name, TValue& method) {
    Class*  cls  = class_of(v);
    TValue* attr = lookup(cls, name);
    if (attr == nullptr) {
        return false;
    }
    method = bind(*attr, v, cls);
    return true;
}

static bool is_iterator(VM& vm, TValue v) {
    if (v.is<Generator>()) {
        return v.as<Generator>()->gen_kind == GenKind::Generator;
    }
    if (v.is<Iterator>()) {
        return true;
    }
    TValue method;
    return vm.type_method(v, vm.names.__next__, method);
}

TValue VM::awaitable_iter(TValue v) {
    if (v.is<Generator>() && v.as<Generator>()->gen_kind == GenKind::Coroutine) {
        Generator* coro = v.as<Generator>();
        if (!coro->yieldfrom.is_undef()) {
            raise(b.RuntimeError, "coroutine is being awaited already");
        }
        return v;
    }
    if (v.is<Iterator>() && is_awaitable_kind(v.as<Iterator>())) {
        return v;
    }
    TValue method;
    if (!type_method(v, intern("__await__"), method)) {
        raise(b.TypeError, "object " + type_name(v) + " can't be used in 'await' expression");
    }
    TValue res = call(method, {});
    if (res.is<Generator>() && res.as<Generator>()->gen_kind == GenKind::Coroutine) {
        raise(b.TypeError, "__await__() returned a coroutine");
    }
    if (!is_iterator(*this, res)) {
        raise(b.TypeError, "__await__() returned non-iterator of type '" + type_name(res) + "'");
    }
    return res;
}

TValue VM::async_iter(TValue v) {
    TValue method;
    if (!type_method(v, intern("__aiter__"), method)) {
        raise(b.TypeError, "'async for' requires an object with __aiter__ method, got " + type_name(v));
    }
    TValue ait = call(method, {});
    TValue anext;
    if (!type_method(ait, intern("__anext__"), anext)) {
        raise(b.TypeError,
              "'async for' received an object from __aiter__ that does not implement __anext__: " + type_name(ait));
    }
    return ait;
}

TValue VM::async_next(TValue ait) {
    if (ait.is<Generator>() && ait.as<Generator>()->gen_kind == GenKind::AsyncGenerator) {
        return obj(new_awaitable(*this, IterKind::ASend, ait, TValue::none()));
    }
    TValue method;
    if (!type_method(ait, intern("__anext__"), method)) {
        raise(b.TypeError, "'async for' requires an iterator with __anext__ method, got " + type_name(ait));
    }
    TValue awaitable = call(method, {});
    Pin    pin(*this, {awaitable});
    try {
        return awaitable_iter(awaitable);
    } catch (ScriptError& err) {
        if (isinstance(err.exception, b.TypeError)) {
            raise(b.TypeError, "'async for' received an invalid object from __anext__: " + type_name(awaitable));
        }
        throw;
    }
}

static Generator* generator_of(VM& vm, TValue self, GenKind kind, const char* method) {
    if (!self.is<Generator>() || self.as<Generator>()->gen_kind != kind) {
        const char* owner = kind == GenKind::Coroutine ? "coroutine" : "async_generator";
        vm.raise(vm.b.TypeError, std::string("descriptor '") + method + "' requires a '" + owner + "' object but received a '" +
                                     vm.type_name(self) + "'");
    }
    return self.as<Generator>();
}

// coroutine.__await__(): the coroutine_wrapper iterator
METHOD(coroutine_await) {
    Params p(vm, bound, args, "__await__");
    p.count(0, 0);
    generator_of(vm, p.self, GenKind::Coroutine, "__await__");
    return obj(new_awaitable(vm, IterKind::CoroWrapper, p.self, TValue::none()));
}

METHOD(agen_anext) {
    Params p(vm, bound, args, "__anext__");
    p.count(0, 0);
    generator_of(vm, p.self, GenKind::AsyncGenerator, "__anext__");
    return obj(new_awaitable(vm, IterKind::ASend, p.self, TValue::none()));
}

METHOD(agen_asend) {
    Params p(vm, bound, args, "asend");
    p.count(1, 1);
    generator_of(vm, p.self, GenKind::AsyncGenerator, "asend");
    return obj(new_awaitable(vm, IterKind::ASend, p.self, p[0]));
}

METHOD(agen_athrow) {
    Params p(vm, bound, args, "athrow");
    p.count(1, 3);
    generator_of(vm, p.self, GenKind::AsyncGenerator, "athrow");
    Iterator* it = new_awaitable(vm, IterKind::AThrow, p.self, TValue::none());
    for (int i = 0; i < p.size(); i++) {
        it->subs.push_back(p[i]);
    }
    return obj(it);
}

METHOD(agen_aclose) {
    Params p(vm, bound, args, "aclose");
    p.count(0, 0);
    generator_of(vm, p.self, GenKind::AsyncGenerator, "aclose");
    return obj(new_awaitable(vm, IterKind::AThrow, p.self, TValue::undef()));
}

static Iterator* awaitable_self(VM& vm, TValue self, const char* method) {
    if (!self.is<Iterator>() || !is_awaitable_kind(self.as<Iterator>())) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + method + "' requires an awaitable iterator");
    }
    return self.as<Iterator>();
}

METHOD(awaitable_next) {
    Params    p(vm, bound, args, "__next__");
    Iterator* it = awaitable_self(vm, p.self, "__next__");
    TValue    out;
    if (!awaitable_send(vm, it, TValue::none(), TValue::undef(), nullptr, out)) {
        stop_with(vm, out);
    }
    return out;
}

METHOD(awaitable_send_method) {
    Params p(vm, bound, args, "send");
    p.count(1, 1);
    Iterator* it = awaitable_self(vm, p.self, "send");
    TValue    out;
    if (!awaitable_send(vm, it, p[0], TValue::undef(), nullptr, out)) {
        stop_with(vm, out);
    }
    return out;
}

METHOD(awaitable_throw) {
    Params p(vm, bound, args, "throw");
    p.count(1, 3);
    Iterator*           it = awaitable_self(vm, p.self, "throw");
    std::vector<TValue> raw;
    for (int i = 0; i < p.size(); i++) {
        raw.push_back(p[i]);
    }
    TValue exc = thrown_exception(vm, raw);
    TValue out;
    if (!awaitable_send(vm, it, TValue::none(), exc, &raw, out)) {
        stop_with(vm, out);
    }
    return out;
}

METHOD(awaitable_close) {
    Params    p(vm, bound, args, "close");
    Iterator* it = awaitable_self(vm, p.self, "close");
    switch (it->iter_kind) {
    case IterKind::CoroWrapper: gen_close(vm, it->source.as<Generator>()); break;
    case IterKind::ANext:
        if (!it->subs.empty()) {
            TValue method;
            if (it->subs[0].is<Generator>()) {
                gen_close(vm, it->subs[0].as<Generator>());
            } else if (vm.try_getattr(it->subs[0], vm.intern("close"), method)) {
                vm.call(method, {});
            }
        }
        break;
    default: it->index = AwaitClosed; break;
    }
    return TValue::none();
}

// aiter(async_iterable)
static TValue fn_aiter(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "aiter");
    a.count(1, 1);
    TValue method;
    if (!vm.type_method(a[0], vm.intern("__aiter__"), method)) {
        vm.raise(vm.b.TypeError, "'" + vm.type_name(a[0]) + "' object is not an async iterable");
    }
    TValue ait = vm.call(method, {});
    TValue anext;
    if (!vm.type_method(ait, vm.intern("__anext__"), anext)) {
        vm.raise(vm.b.TypeError, "aiter() returned not an async iterator of type '" + vm.type_name(ait) + "'");
    }
    return ait;
}

// anext(async_iterator[, default])
static TValue fn_anext(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "anext");
    a.count(1, 2);
    TValue method;
    if (!vm.type_method(a[0], vm.intern("__anext__"), method)) {
        vm.raise(vm.b.TypeError, "'" + vm.type_name(a[0]) + "' object is not an async iterator");
    }
    TValue awaitable = vm.call(method, {});
    if (a.size() == 1) {
        return awaitable;
    }
    return obj(new_awaitable(vm, IterKind::ANext, awaitable, a[1]));
}

// One step of `yield from it` (`it` is the sub iterator): sends `sent` (next() for None)
bool VM::delegate(Generator* self, TValue it, TValue sent, TValue& out) {
    auto done = [&](TValue value) {
        if (self != nullptr) {
            self->yieldfrom = TValue::undef();
        }
        out = value;
        return false;
    };

    if (self != nullptr) {
        if (self->yieldfrom_returned) {
            // throw() made the sub iterator return `sent`
            self->yieldfrom_returned = false;
            return done(sent);
        }
        self->yieldfrom = it;  // gi_yieldfrom while the sub iterator runs
    }

    try {
        if (it.is<Generator>()) {
            Generator* gen = it.as<Generator>();
            if (resume(gen, sent, out)) {
                return true;
            }
            return done(gen->retval);
        }
        if (it.is<Iterator>() && is_awaitable_kind(it.as<Iterator>())) {
            TValue value;
            if (awaitable_send(*this, it.as<Iterator>(), sent, TValue::undef(), nullptr, value)) {
                out = value;
                return true;
            }
            return done(value);
        }
        TValue method;
        if (sent.is_none() && !(it.is<Instance>() && special(it, names.__next__, method))) {
            // builtin iterators have no return value
            if (next(it, out)) {
                return true;
            }
            return done(TValue::none());
        }
        if (!sent.is_none()) {
            method = getattr(it, intern("send"));
            out    = call(method, {sent});
        } else {
            out = call(method, {});
        }
        return true;
    } catch (ScriptError& err) {
        if (self != nullptr) {
            self->yieldfrom = TValue::undef();
        }
        if (!it.is<Generator>() && isinstance(err.exception, b.StopIteration)) {
            return done(getattr(err.exception, names.value));
        }
        throw;
    }
}

// __builtin_yield_from(it, sent): one step of `yield from it`, returns (done, value), value is
// the yielded value or the return value of the sub iterator (StopIteration.value)
static TValue fn_yield_from(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__builtin_yield_from");
    a.count(2, 2);
    Generator* self = vm.frames.empty() ? nullptr : vm.frames.back()->generator;
    TValue     out;
    bool       yielded = vm.delegate(self, a[0], a[1], out);
    return obj(vm.new_tuple({TValue::boolean(!yielded), out}));
}

METHOD(iter_self) {
    Params p(vm, bound, args, "__iter__");
    return p.self;
}

// the number of items left in a builtin iterator (operator.length_hint)
METHOD(iterator_length_hint) {
    Params p(vm, bound, args, "__length_hint__");
    p.count(0, 0);
    if (!p.self.is<Iterator>()) {
        vm.raise(vm.b.TypeError, "descriptor '__length_hint__' requires an iterator");
    }
    Iterator* it  = p.self.as<Iterator>();
    TValue    src = it->source;
    auto      int_ = [](int64_t n) { return TValue::integer(std::max<int64_t>(n, 0)); };
    switch (it->iter_kind) {
    case IterKind::Seq:
        if (it->step == 0) {
            return int_(0);
        }
        if (src.is<List>()) {
            return int_(int64_t(src.as<List>()->items.size()) - it->index);
        }
        if (src.is<Tuple>()) {
            return int_(int64_t(src.as<Tuple>()->items.size()) - it->index);
        }
        if (src.is<Bytes>()) {
            return int_(int64_t(src.as<Bytes>()->data.size()) - it->index);
        }
        if (src.is<ByteArray>()) {
            return int_(std::max<int64_t>(int64_t(src.as<ByteArray>()->data.size()) - it->index, 0));
        }
        if (src.is<String>()) {
            // index is a byte offset
            std::string const& text = src.as<String>()->data;
            int64_t            n    = 0;
            for (std::size_t i = std::size_t(it->index); i < text.size(); n++) {
                i += std::size_t(utf8_char_size(text[i]));
            }
            return int_(n);
        }
        // the sequence protocol: NotImplemented without __len__
        {
            TValue method;
            if (!vm.special(src, vm.names.__len__, method)) {
                return vm.not_implemented;
            }
            return int_(vm.len(src) - it->index);
        }
    case IterKind::Range:
        if (it->step > 0) {
            return int_(it->index < it->stop ? (it->stop - it->index + it->step - 1) / it->step : 0);
        }
        return int_(it->index > it->stop ? (it->index - it->stop - it->step - 1) / (-it->step) : 0);
    case IterKind::LongRange: return it->subs[2];
    case IterKind::Table:
    case IterKind::TableReversed: {
        HashTable& table = src.is<Dict>() ? src.as<Dict>()->table
                         : src.is<Class>() ? src.as<Class>()->dict
                                           : src.as<Set>()->table;
        if (it->stop != int64_t(table.size())) {
            return int_(0);  // changed size
        }
        int64_t n = 0;
        if (it->iter_kind == IterKind::Table) {
            for (std::size_t i = std::size_t(it->index); i < table.entries.size(); i++) {
                n += table.entries[i].alive ? 1 : 0;
            }
        } else {
            for (int64_t i = std::min(it->index, int64_t(table.entries.size()) - 1); i >= 0; i--) {
                n += table.entries[std::size_t(i)].alive ? 1 : 0;
            }
        }
        return int_(n);
    }
    case IterKind::Reversed: {
        if (it->index < 0) {
            return int_(0);
        }
        int64_t size = vm.len(src);
        return int_(size < it->index + 1 ? 0 : it->index + 1);
    }
    default: break;
    }
    vm.raise(vm.b.AttributeError, "'" + vm.type_name(p.self) + "' object has no attribute '__length_hint__'");
}

// the classes of the builtin iterators can not be called: list_iterator()
static TValue ctor_no_instances(VM& vm, TValue cls, CallArgs const&) {
    vm.raise(vm.b.TypeError, "cannot create '" + cls.as<Class>()->name + "' instances");
}

// property
static TValue property_with(VM& vm, TValue bound, CallArgs const& args, int which, const char* name) {
    Params    p(vm, bound, args, name);
    Property* src  = p.self.as<Property>();
    Property* copy = vm.alloc<Property>();
    copy->fget     = which == 0 ? p[0] : src->fget;
    copy->fset     = which == 1 ? p[0] : src->fset;
    copy->fdel     = which == 2 ? p[0] : src->fdel;
    copy->doc      = src->doc;
    return obj(copy);
}

METHOD(property_getter) { return property_with(vm, bound, args, 0, "getter"); }
METHOD(property_setter) { return property_with(vm, bound, args, 1, "setter"); }
METHOD(property_deleter) { return property_with(vm, bound, args, 2, "deleter"); }

#undef METHOD

// =============================================================================
// math module
// =============================================================================

// The functions follow CPython's mathmodule.c: math_1 / math_2 turn a nan result from non nan
// arguments into ValueError: math domain error and an infinite result from finite arguments
// into OverflowError: math range error (or into a domain error for a singularity: atanh(1)).
// The math natives are not GC safe (nothing is collected while they run, see GCSafe).

[[noreturn]] static void math_domain(VM& vm) { vm.raise(vm.b.ValueError, "math domain error"); }
[[noreturn]] static void math_range(VM& vm) { vm.raise(vm.b.OverflowError, "math range error"); }

// the argument count errors of CPython: METH_O functions, then the argument clinic ones
static void math_one(VM& vm, CallArgs const& args, const char* name) {
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, std::string("math.") + name + "() takes exactly one argument (" +
                                     std::to_string(args.npos) + " given)");
    }
}

static void math_count(VM& vm, CallArgs const& args, const char* name, int min, int max) {
    int n = args.npos;
    if (n >= min && n <= max) {
        return;
    }
    auto plural = [](int k) { return std::to_string(k) + (k == 1 ? " argument" : " arguments"); };
    if (min == max) {
        vm.raise(vm.b.TypeError, std::string(name) + " expected " + plural(min) + ", got " + std::to_string(n));
    }
    if (n < min) {
        vm.raise(vm.b.TypeError,
                 std::string(name) + " expected at least " + plural(min) + ", got " + std::to_string(n));
    }
    vm.raise(vm.b.TypeError, std::string(name) + " expected at most " + plural(max) + ", got " + std::to_string(n));
}

static void math_positional(VM& vm, CallArgs const& args, const char* name, int count) {
    if (args.npos != count) {
        vm.raise(vm.b.TypeError, std::string(name) + "() takes exactly " + std::to_string(count) +
                                     (count == 1 ? " positional argument (" : " positional arguments (") +
                                     std::to_string(args.npos) + " given)");
    }
}

// PyFloat_AsDouble: float, int, __float__, __index__
static double math_float(VM& vm, TValue v) {
    if (v.is_number() || v.is<Long>() || v.is<BoxedFloat>()) {
        return real_value(vm, v);
    }
    TValue method;
    if (!v.is<Complex>() && vm.special(v, vm.names.__float__, method)) {
        TValue r = vm.call(method, {});
        if (!r.is_float() && !r.is<BoxedFloat>()) {
            vm.raise(vm.b.TypeError, vm.type_name(v) + ".__float__ returned non-float (type " + vm.type_name(r) + ")");
        }
        return real_value(vm, r);
    }
    if (!v.is<Complex>() && vm.special(v, vm.names.__index__, method)) {
        TValue r = vm.call(method, {});
        if (!r.is_integral() && !r.is<Long>()) {
            vm.raise(vm.b.TypeError, "__index__ returned non-int (type " + vm.type_name(r) + ")");
        }
        return real_value(vm, r);
    }
    vm.raise(vm.b.TypeError, "must be real number, not " + vm.type_name(v));
}

// PyNumber_Index
static lython::BigInt math_index(VM& vm, TValue v) {
    TValue p = vm.plain(v);
    if (p.is_integral()) {
        return lython::BigInt(p.as_int());
    }
    if (p.is<Long>()) {
        return p.as<Long>()->value;
    }
    TValue method;
    if (!p.is_number() && !p.is<Complex>() && vm.special(p, vm.names.__index__, method)) {
        TValue r = vm.plain(vm.call(method, {}));
        if (r.is_integral()) {
            return lython::BigInt(r.as_int());
        }
        if (r.is<Long>()) {
            return r.as<Long>()->value;
        }
        vm.raise(vm.b.TypeError, "__index__ returned non-int (type " + vm.type_name(r) + ")");
    }
    vm.raise(vm.b.TypeError, "'" + vm.type_name(v) + "' object cannot be interpreted as an integer");
}

static TValue math_tuple(VM& vm, TValue a, TValue b) { return obj(vm.new_tuple({a, b})); }

static TValue math_1(VM& vm, CallArgs const& args, const char* name, double (*fn)(double), bool can_overflow) {
    math_one(vm, args, name);
    double x = math_float(vm, args.pos[0]);
    double r = fn(x);
    if (std::isnan(r) && !std::isnan(x)) {
        math_domain(vm);
    }
    if (std::isinf(r) && std::isfinite(x)) {
        if (can_overflow) {
            math_range(vm);
        }
        math_domain(vm);  // singularity
    }
    return TValue::number(r);
}

static TValue math_2(VM& vm, CallArgs const& args, const char* name, double (*fn)(double, double)) {
    math_count(vm, args, name, 2, 2);
    double x = math_float(vm, args.pos[0]);
    double y = math_float(vm, args.pos[1]);
    double r = fn(x, y);
    if (std::isnan(r) && !std::isnan(x) && !std::isnan(y)) {
        math_domain(vm);
    }
    if (std::isinf(r) && std::isfinite(x) && std::isfinite(y)) {
        math_range(vm);
    }
    return TValue::number(r);
}

#define MATH1(name, can_overflow)                                                                        \
    static TValue math_##name(VM& vm, TValue, CallArgs const& args) {                                    \
        return math_1(vm, args, #name, [](double x) -> double { return std::name(x); }, can_overflow); \
    }

MATH1(acos, false)
MATH1(acosh, false)
MATH1(asin, false)
MATH1(asinh, false)
MATH1(atan, false)
MATH1(atanh, false)
MATH1(cbrt, false)
MATH1(cos, false)
MATH1(cosh, true)
MATH1(exp, true)
MATH1(exp2, true)
MATH1(expm1, true)
MATH1(fabs, false)
MATH1(log1p, false)
MATH1(sin, false)
MATH1(sinh, true)
MATH1(sqrt, false)
MATH1(tan, false)
MATH1(tanh, false)
MATH1(erf, false)
MATH1(erfc, false)
#undef MATH1

#define MATH2(name, fn)                                                                    \
    static TValue math_##name(VM& vm, TValue, CallArgs const& args) {                      \
        return math_2(vm, args, #name, [](double x, double y) -> double { return fn(x, y); }); \
    }

MATH2(atan2, std::atan2)
MATH2(copysign, std::copysign)
MATH2(remainder, std::remainder)
#undef MATH2

#define MATH_PREDICATE(name)                                              \
    static TValue math_##name(VM& vm, TValue, CallArgs const& args) {     \
        math_one(vm, args, #name);                                        \
        return TValue::boolean(std::name(math_float(vm, args.pos[0])));   \
    }

MATH_PREDICATE(isnan)
MATH_PREDICATE(isinf)
MATH_PREDICATE(isfinite)
#undef MATH_PREDICATE

static TValue math_degrees(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "degrees");
    return TValue::number(math_float(vm, args.pos[0]) * (180.0 / M_PI));
}

static TValue math_radians(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "radians");
    return TValue::number(math_float(vm, args.pos[0]) * (M_PI / 180.0));
}

static TValue math_fmod(VM& vm, TValue, CallArgs const& args) {
    math_count(vm, args, "fmod", 2, 2);
    double x = math_float(vm, args.pos[0]);
    double y = math_float(vm, args.pos[1]);
    if (std::isinf(y) && std::isfinite(x)) {
        return TValue::number(x);
    }
    double r = std::fmod(x, y);
    if (std::isnan(r) && !std::isnan(x) && !std::isnan(y)) {
        math_domain(vm);
    }
    return TValue::number(r);
}

// CPython's own gamma and lgamma (m_tgamma, m_lgamma, not the libm ones: the results are the
// same to the last digit): Lanczos' approximation with N = 13 and g = 6.024680040776729583740234375
static double const lanczos_g = 6.024680040776729583740234375;
static double const lanczos_g_minus_half = 5.524680040776729583740234375;
static double const lanczos_num_coeffs[13] = {
    23531376880.410759688572007674451636754734846804940, 42919803642.649098768957899047001988850926355848959,
    35711959237.355668049440185451547166705960488635843, 17921034426.037209699919755754458931112671403265390,
    6039542586.3520280050642916443072979210699388420708, 1439720407.3117216736632230727949123939715485786772,
    248874557.86205415651146038641322942321632125127801, 31426415.585400194380614231628318205362874684987640,
    2876370.6289353724412254090516208496135991145378768, 186056.26539522349504029498971604569928220784236328,
    8071.6720023658162106380029022722506138218516325024, 210.82427775157934587250973392071336271166969580291,
    2.5066282746310002701649081771338373386264310793408};
// the coefficients of x (x + 1) ... (x + 11)
static double const lanczos_den_coeffs[13] = {0.0,        39916800.0, 120543840.0, 150917976.0, 105258076.0,
                                              45995730.0, 13339535.0, 2637558.0,   357423.0,    32670.0,
                                              1925.0,     66.0,       1.0};
static double const gamma_integral[23] = {
    1.0, 1.0, 2.0, 6.0, 24.0, 120.0, 720.0, 5040.0, 40320.0, 362880.0, 3628800.0, 39916800.0,
    479001600.0, 6227020800.0, 87178291200.0, 1307674368000.0, 20922789888000.0,
    355687428096000.0, 6402373705728000.0, 121645100408832000.0, 2432902008176640000.0,
    51090942171709440000.0, 1124000727777607680000.0};

static double lanczos_sum(double x) {
    double num = 0.0;
    double den = 0.0;
    if (x < 5.0) {
        for (int i = 13; --i >= 0;) {
            num = num * x + lanczos_num_coeffs[i];
            den = den * x + lanczos_den_coeffs[i];
        }
    } else {
        for (int i = 0; i < 13; i++) {
            num = num / x + lanczos_num_coeffs[i];
            den = den / x + lanczos_den_coeffs[i];
        }
    }
    return num / den;
}

// sin(pi * x) for a finite x
static double m_sinpi(double x) {
    double y = std::fmod(std::fabs(x), 2.0);
    double r = 0;
    switch (int(std::round(2.0 * y))) {
    case 0: r = std::sin(M_PI * y); break;
    case 1: r = std::cos(M_PI * (y - 0.5)); break;
    case 2: r = std::sin(M_PI * (1.0 - y)); break;
    case 3: r = -std::cos(M_PI * (y - 1.5)); break;
    default: r = std::sin(M_PI * (y - 2.0)); break;
    }
    return std::copysign(1.0, x) * r;
}

static TValue math_gamma(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "gamma");
    double x = math_float(vm, args.pos[0]);
    if (!std::isfinite(x)) {
        if (std::isnan(x) || x > 0.0) {
            return TValue::number(x);
        }
        math_domain(vm);
    }
    if (x == 0.0) {
        math_domain(vm);
    }
    if (x == std::floor(x)) {
        if (x < 0.0) {
            math_domain(vm);
        }
        if (x <= 23) {
            return TValue::number(gamma_integral[int(x) - 1]);
        }
    }
    double absx = std::fabs(x);
    double r    = 0;
    if (absx < 1e-20) {
        r = 1.0 / x;
    } else if (absx > 200.0) {
        if (x > 0.0) {
            math_range(vm);
        }
        r = 0.0 / m_sinpi(x);
    } else {
        double y = absx + lanczos_g_minus_half;
        double z = 0;
        if (absx > lanczos_g_minus_half) {
            double q = y - absx;
            z        = q - lanczos_g_minus_half;
        } else {
            double q = y - lanczos_g_minus_half;
            z        = q - absx;
        }
        z = z * lanczos_g / y;
        if (x < 0.0) {
            r = -M_PI / m_sinpi(absx) / absx * std::exp(y) / lanczos_sum(absx);
            r -= z * r;
            if (absx < 140.0) {
                r /= std::pow(y, absx - 0.5);
            } else {
                double sqrtpow = std::pow(y, absx / 2.0 - 0.25);
                r /= sqrtpow;
                r /= sqrtpow;
            }
        } else {
            r = lanczos_sum(absx) / std::exp(y);
            r += z * r;
            if (absx < 140.0) {
                r *= std::pow(y, absx - 0.5);
            } else {
                double sqrtpow = std::pow(y, absx / 2.0 - 0.25);
                r *= sqrtpow;
                r *= sqrtpow;
            }
        }
    }
    if (std::isinf(r)) {
        math_range(vm);
    }
    return TValue::number(r);
}

static TValue math_lgamma(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "lgamma");
    double x = math_float(vm, args.pos[0]);
    if (!std::isfinite(x)) {
        return TValue::number(std::isnan(x) ? x : INFINITY);
    }
    if (x == std::floor(x) && x <= 2.0) {
        if (x <= 0.0) {
            math_domain(vm);  // poles
        }
        return TValue::number(0.0);  // lgamma(1) = lgamma(2) = 0
    }
    double absx = std::fabs(x);
    if (absx < 1e-20) {
        return TValue::number(-std::log(absx));
    }
    double r = std::log(lanczos_sum(absx)) - lanczos_g;
    r += (absx - 0.5) * (std::log(absx + lanczos_g - 0.5) - 1);
    if (x < 0.0) {
        // reflection formula
        r = 1.144729885849400174143427351353058711647 - std::log(std::fabs(m_sinpi(absx))) - std::log(absx) - r;
    }
    if (std::isinf(r)) {
        math_range(vm);
    }
    return TValue::number(r);
}

// loghelper: an int is handled without a conversion to float (log(2 ** 2000))
static double math_log_of(VM& vm, TValue v, double (*fn)(double)) {
    if (v.is_integral()) {
        if (v.as_int() <= 0) {
            math_domain(vm);
        }
        return fn(double(v.as_int()));
    }
    if (v.is<Long>()) {
        lython::BigInt const& n = v.as<Long>()->value;
        if (n.sign() <= 0) {
            math_domain(vm);
        }
        double d = n.to_double();
        if (std::isfinite(d)) {
            return fn(d);
        }
        // n ~= x * 2 ** e with x in [0.5, 1): the top bits of n with a sticky bit, correctly rounded
        int64_t        shift = int64_t(n.bit_length()) - 1000;
        lython::BigInt top   = n.shr(uint64_t(shift));
        if (top.shl(uint64_t(shift)) != n) {
            top = top | lython::BigInt(1);
        }
        int    e = 0;
        double x = std::frexp(top.to_double(), &e);
        return fn(x) + fn(2.0) * double(e + shift);
    }
    double x = math_float(vm, v);
    double r = fn(x);
    if ((std::isnan(r) && !std::isnan(x)) || (std::isinf(r) && std::isfinite(x))) {
        math_domain(vm);
    }
    return r;
}

static double math_ln(double x) { return std::log(x); }

static TValue math_log(VM& vm, TValue, CallArgs const& args) {
    math_count(vm, args, "log", 1, 2);
    double num = math_log_of(vm, args.pos[0], math_ln);
    if (args.npos == 1) {
        return TValue::number(num);
    }
    double den = math_log_of(vm, args.pos[1], math_ln);
    if (den == 0) {
        vm.raise(vm.b.ZeroDivisionError, "float division by zero");
    }
    return TValue::number(num / den);
}

static TValue math_log2(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "log2");
    return TValue::number(math_log_of(vm, args.pos[0], [](double x) -> double { return std::log2(x); }));
}

static TValue math_log10(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "log10");
    return TValue::number(math_log_of(vm, args.pos[0], [](double x) -> double { return std::log10(x); }));
}

// PyLong_FromDouble
static TValue math_float_to_int(VM& vm, double x) {
    if (std::isnan(x)) {
        vm.raise(vm.b.ValueError, "cannot convert float NaN to integer");
    }
    if (std::isinf(x)) {
        vm.raise(vm.b.OverflowError, "cannot convert float infinity to integer");
    }
    if (std::fabs(x) < 9.2e18) {
        return TValue::integer(int64_t(x));
    }
    return vm.make_int(lython::BigInt::from_double_exact(x));
}

// floor / ceil / trunc: a float, else the __floor__ / __ceil__ / __trunc__ of the value (ints
// have them), floor and ceil then convert the value to float
static TValue math_rounding(VM& vm, CallArgs const& args, const char* name, const char* dunder, double (*fn)(double)) {
    math_one(vm, args, name);
    TValue v = args.pos[0];
    if (v.is_float()) {
        return math_float_to_int(vm, fn(v.f));
    }
    String* method_name = vm.intern(dunder);
    TValue  method;
    if (vm.user_special(v, method_name, method)) {
        return vm.call(method, {});
    }
    TValue p = vm.plain(v);
    if (p.is_integral()) {
        return TValue::integer(p.as_int());
    }
    if (p.is<Long>()) {
        return p;
    }
    if (p.is_float()) {
        return math_float_to_int(vm, fn(p.f));
    }
    if (!p.is<Complex>() && vm.special(p, method_name, method)) {
        return vm.call(method, {});
    }
    if (std::strcmp(name, "trunc") == 0) {
        vm.raise(vm.b.TypeError, "type " + vm.type_name(v) + " doesn't define __trunc__ method");
    }
    return math_float_to_int(vm, fn(math_float(vm, p)));
}

static TValue math_floor(VM& vm, TValue, CallArgs const& args) {
    return math_rounding(vm, args, "floor", "__floor__", [](double x) -> double { return std::floor(x); });
}

static TValue math_ceil(VM& vm, TValue, CallArgs const& args) {
    return math_rounding(vm, args, "ceil", "__ceil__", [](double x) -> double { return std::ceil(x); });
}

static TValue math_trunc(VM& vm, TValue, CallArgs const& args) {
    return math_rounding(vm, args, "trunc", "__trunc__", [](double x) -> double { return std::trunc(x); });
}

static TValue math_frexp(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "frexp");
    double x = math_float(vm, args.pos[0]);
    int    e = 0;
    if (!std::isnan(x) && !std::isinf(x) && x != 0) {
        x = std::frexp(x, &e);
    }
    return math_tuple(vm, TValue::number(x), TValue::integer(e));
}

static TValue math_modf(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "modf");
    double x = math_float(vm, args.pos[0]);
    if (std::isinf(x)) {
        return math_tuple(vm, TValue::number(std::copysign(0., x)), TValue::number(x));
    }
    if (std::isnan(x)) {
        return math_tuple(vm, TValue::number(x), TValue::number(x));
    }
    double ip = 0;
    double fp = std::modf(x, &ip);
    return math_tuple(vm, TValue::number(fp), TValue::number(ip));
}

static TValue math_ldexp(VM& vm, TValue, CallArgs const& args) {
    math_count(vm, args, "ldexp", 2, 2);
    double  x = math_float(vm, args.pos[0]);
    TValue  i = args.pos[1];
    int64_t e = 0;
    if (i.is_integral()) {
        e = i.as_int();
    } else if (i.is<Long>()) {
        lython::BigInt const& n = i.as<Long>()->value;
        e = n.fits_int64() ? n.to_int64() : (n.negative() ? INT64_MIN : INT64_MAX);
    } else {
        vm.raise(vm.b.TypeError, "Expected an int as second argument to ldexp.");
    }
    if (x == 0 || !std::isfinite(x)) {
        return TValue::number(x);
    }
    if (e > INT_MAX) {
        math_range(vm);
    }
    if (e < INT_MIN) {
        return TValue::number(std::copysign(0., x));
    }
    double r = std::ldexp(x, int(e));
    if (std::isinf(r)) {
        math_range(vm);
    }
    return TValue::number(r);
}

static TValue math_pow(VM& vm, TValue, CallArgs const& args) {
    math_count(vm, args, "pow", 2, 2);
    double x = math_float(vm, args.pos[0]);
    double y = math_float(vm, args.pos[1]);
    // CPython's math_pow: the special values, then libm with the errors of its result
    auto odd = [](double v) { return std::isfinite(v) && std::fmod(std::fabs(v), 2.0) == 1.0; };
    if (!std::isfinite(x) || !std::isfinite(y)) {
        if (std::isnan(x)) {
            return TValue::number(y == 0.0 ? 1.0 : x);
        }
        if (std::isnan(y)) {
            return TValue::number(x == 1.0 ? 1.0 : y);
        }
        if (std::isinf(x)) {
            if (y > 0.) {
                return TValue::number(odd(y) ? x : std::fabs(x));
            }
            if (y == 0.) {
                return TValue::number(1.0);
            }
            return TValue::number(odd(y) ? std::copysign(0., x) : 0.);
        }
        // y is infinite
        if (std::fabs(x) == 1.0) {
            return TValue::number(1.0);
        }
        if (y > 0. && std::fabs(x) > 1.0) {
            return TValue::number(y);
        }
        if (y < 0. && std::fabs(x) < 1.0) {
            return TValue::number(-y);
        }
        return TValue::number(0.0);
    }
    double r = std::pow(x, y);
    if (std::isnan(r) || (std::isinf(r) && x == 0.)) {
        math_domain(vm);  // (-8) ** (1/3), 0 ** -1
    }
    if (std::isinf(r)) {
        math_range(vm);
    }
    return TValue::number(r);
}

// Error free transformations of CPython (hypot, dist, sumprod)
struct DoubleLength {
    double hi;
    double lo;
};

static DoubleLength dl_fast_sum(double a, double b) {
    double x = a + b;
    return {x, (a - x) + b};
}

static DoubleLength dl_sum(double a, double b) {
    double x = a + b;
    double z = x - a;
    return {x, (a - (x - z)) + (b - z)};
}

static DoubleLength dl_mul(double x, double y) {
    double z = x * y;
    return {z, std::fma(x, y, -z)};
}

struct TripleLength {
    double hi   = 0;
    double lo   = 0;
    double tiny = 0;
};

static TripleLength tl_fma(double x, double y, TripleLength total) {
    DoubleLength pr = dl_mul(x, y);
    DoubleLength sm = dl_sum(total.hi, pr.hi);
    DoubleLength r1 = dl_sum(total.lo, pr.lo);
    DoubleLength r2 = dl_sum(r1.hi, sm.lo);
    return {sm.hi, r2.hi, total.tiny + r1.lo + r2.lo};
}

static double tl_to_d(TripleLength total) {
    DoubleLength last = dl_sum(total.lo, total.hi);
    return total.tiny + last.lo + last.hi;
}

// CPython's vector_norm: the euclidean norm of the non negative values of vec, max is the
// largest one, accurate and without intermediate overflow
static double vector_norm(double* vec, std::size_t n, double max, bool found_nan) {
    if (std::isinf(max)) {
        return max;
    }
    if (found_nan) {
        return NAN;
    }
    if (max == 0.0 || n <= 1) {
        return max;
    }
    int max_e = 0;
    std::frexp(max, &max_e);
    if (max_e < -1023) {
        for (std::size_t i = 0; i < n; i++) {
            vec[i] /= DBL_MIN;  // the subnormals become normal
        }
        return DBL_MIN * vector_norm(vec, n, max / DBL_MIN, found_nan);
    }
    double scale = std::ldexp(1.0, -max_e);
    double csum  = 1.0;
    double frac1 = 0.0;
    double frac2 = 0.0;
    for (std::size_t i = 0; i < n; i++) {
        double       x  = vec[i] * scale;  // lossless scaling
        DoubleLength pr = dl_mul(x, x);    // lossless squaring
        DoubleLength sm = dl_fast_sum(csum, pr.hi);
        csum            = sm.hi;
        frac1 += pr.lo;
        frac2 += sm.lo;
    }
    double       h  = std::sqrt(csum - 1.0 + (frac1 + frac2));
    DoubleLength pr = dl_mul(-h, h);
    DoubleLength sm = dl_fast_sum(csum, pr.hi);
    csum            = sm.hi;
    frac1 += pr.lo;
    frac2 += sm.lo;
    double x = csum - 1.0 + (frac1 + frac2);
    h += x / (2.0 * h);  // differential correction
    return h / scale;
}

static TValue math_hypot(VM& vm, TValue, CallArgs const& args) {
    std::vector<double> coordinates(std::size_t(args.npos));
    double              max       = 0;
    bool                found_nan = false;
    for (int i = 0; i < args.npos; i++) {
        double x       = std::fabs(math_float(vm, args.pos[i]));
        coordinates[i] = x;
        found_nan |= std::isnan(x);
        max = x > max ? x : max;
    }
    return TValue::number(vector_norm(coordinates.data(), coordinates.size(), max, found_nan));
}

static std::vector<TValue> math_items(VM& vm, TValue v) {
    if (v.is<Tuple>()) {
        return v.as<Tuple>()->items;
    }
    std::vector<TValue> items;
    TValue              it = vm.iter(v);
    TValue              item;
    while (vm.next(it, item)) {
        items.push_back(item);
    }
    return items;
}

static TValue math_dist(VM& vm, TValue, CallArgs const& args) {
    math_count(vm, args, "dist", 2, 2);
    std::vector<TValue> p = math_items(vm, args.pos[0]);
    std::vector<TValue> q = math_items(vm, args.pos[1]);
    if (p.size() != q.size()) {
        vm.raise(vm.b.ValueError, "both points must have the same number of dimensions");
    }
    std::vector<double> diffs(p.size());
    double              max       = 0;
    bool                found_nan = false;
    for (std::size_t i = 0; i < p.size(); i++) {
        double px = math_float(vm, p[i]);
        double qx = math_float(vm, q[i]);
        double x  = std::fabs(px - qx);
        diffs[i]  = x;
        found_nan |= std::isnan(x);
        max = x > max ? x : max;
    }
    return TValue::number(vector_norm(diffs.data(), diffs.size(), max, found_nan));
}

// Shewchuk's exact summation (CPython's msum): the partials hold the exact sum
static TValue math_fsum(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "fsum");
    TValue              it = vm.iter(args.pos[0]);
    TValue              item;
    std::vector<double> p;
    double              special_sum = 0.0;
    double              inf_sum     = 0.0;
    while (vm.next(it, item)) {
        double x     = math_float(vm, item);
        double xsave = x;
        std::size_t i = 0;
        for (std::size_t j = 0; j < p.size(); j++) {
            double y = p[j];
            if (std::fabs(x) < std::fabs(y)) {
                std::swap(x, y);
            }
            double hi = x + y;
            double yr = hi - x;
            double lo = y - yr;
            if (lo != 0.0) {
                p[i++] = lo;
            }
            x = hi;
        }
        p.resize(i);
        if (x != 0.0) {
            if (!std::isfinite(x)) {
                // an inf or nan summand, or an intermediate overflow
                if (std::isfinite(xsave)) {
                    vm.raise(vm.b.OverflowError, "intermediate overflow in fsum");
                }
                if (std::isinf(xsave)) {
                    inf_sum += xsave;
                }
                special_sum += xsave;
                p.clear();
            } else {
                p.push_back(x);
            }
        }
    }
    if (special_sum != 0.0) {
        if (std::isnan(inf_sum)) {
            vm.raise(vm.b.ValueError, "-inf + inf in fsum");
        }
        return TValue::number(special_sum);
    }
    double      hi = 0.0;
    double      lo = 0.0;
    std::size_t n  = p.size();
    if (n > 0) {
        hi = p[--n];
        // sum_exact(ps, hi) from the top, stop when the sum becomes inexact
        while (n > 0) {
            double x  = hi;
            double y  = p[--n];
            hi        = x + y;
            double yr = hi - x;
            lo        = y - yr;
            if (lo != 0.0) {
                break;
            }
        }
        // half even rounding across the partials
        if (n > 0 && ((lo < 0.0 && p[n - 1] < 0.0) || (lo > 0.0 && p[n - 1] > 0.0))) {
            double y  = lo * 2.0;
            double x  = hi + y;
            double yr = x - hi;
            if (y == yr) {
                hi = x;
            }
        }
    }
    return TValue::number(hi);
}

static lython::BigInt big_gcd(lython::BigInt a, lython::BigInt b) {
    a = a.abs();
    b = b.abs();
    while (!b.is_zero()) {
        if (a.fits_int64() && b.fits_int64()) {
            return lython::BigInt(std::gcd(a.to_int64(), b.to_int64()));
        }
        lython::BigInt q;
        lython::BigInt r;
        lython::BigInt::divmod(a, b, q, r);
        a = b;
        b = r;
    }
    return a;
}

static lython::BigInt big_div(lython::BigInt const& a, lython::BigInt const& b) {
    lython::BigInt q;
    lython::BigInt r;
    lython::BigInt::divmod(a, b, q, r);
    return q;
}

static TValue math_gcd(VM& vm, TValue, CallArgs const& args) {
    lython::BigInt g(0);
    for (int i = 0; i < args.npos; i++) {
        g = big_gcd(g, math_index(vm, args.pos[i]));
    }
    return vm.make_int(g);
}

static TValue math_lcm(VM& vm, TValue, CallArgs const& args) {
    if (args.npos == 0) {
        return TValue::integer(1);
    }
    lython::BigInt r = math_index(vm, args.pos[0]).abs();
    for (int i = 1; i < args.npos; i++) {
        lython::BigInt x = math_index(vm, args.pos[i]);
        if (r.is_zero() || x.is_zero()) {
            r = lython::BigInt(0);
            continue;
        }
        r = (big_div(r, big_gcd(r, x)) * x).abs();
    }
    return vm.make_int(r);
}

static TValue math_isqrt(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "isqrt");
    lython::BigInt n = math_index(vm, args.pos[0]);
    if (n.negative()) {
        vm.raise(vm.b.ValueError, "isqrt() argument must be nonnegative");
    }
    if (n.is_zero()) {
        return TValue::integer(0);
    }
    // Newton's iteration from above
    lython::BigInt x = lython::BigInt(1).shl((n.bit_length() + 1) / 2);
    while (true) {
        lython::BigInt y = (x + big_div(n, x)).shr(1);
        if (!(y < x)) {
            return vm.make_int(x);
        }
        x = y;
    }
}

// lo * (lo + 1) * ... * hi
static lython::BigInt big_range_product(int64_t lo, int64_t hi) {
    if (lo > hi) {
        return lython::BigInt(1);
    }
    if (hi - lo < 16) {
        lython::BigInt r(lo);
        for (int64_t i = lo + 1; i <= hi; i++) {
            r = r * lython::BigInt(i);
        }
        return r;
    }
    int64_t mid = lo + (hi - lo) / 2;
    return big_range_product(lo, mid) * big_range_product(mid + 1, hi);
}

static TValue math_factorial_of(VM& vm, TValue arg) {
    lython::BigInt n = math_index(vm, arg);
    if (!n.fits_int64() && !n.negative()) {
        vm.raise(vm.b.OverflowError, "factorial() argument should not exceed 9223372036854775807");
    }
    if (n.negative()) {
        vm.raise(vm.b.ValueError, "factorial() not defined for negative values");
    }
    return vm.make_int(big_range_product(2, n.to_int64()));
}

static TValue math_factorial(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "factorial");
    return math_factorial_of(vm, args.pos[0]);
}

static void math_comb_args(VM& vm, CallArgs const& args, lython::BigInt& n, lython::BigInt& k) {
    n = math_index(vm, args.pos[0]);
    k = math_index(vm, args.pos[1]);
    if (n.negative()) {
        vm.raise(vm.b.ValueError, "n must be a non-negative integer");
    }
    if (k.negative()) {
        vm.raise(vm.b.ValueError, "k must be a non-negative integer");
    }
}

static TValue math_comb(VM& vm, TValue, CallArgs const& args) {
    math_count(vm, args, "comb", 2, 2);
    lython::BigInt n;
    lython::BigInt k;
    math_comb_args(vm, args, n, k);
    if (n < k) {
        return TValue::integer(0);
    }
    lython::BigInt rest = n - k;
    if (rest < k) {
        k = rest;
    }
    if (!k.fits_int64()) {
        vm.raise(vm.b.OverflowError, "min(n - k, k) must not exceed 9223372036854775807");
    }
    lython::BigInt r(1);
    int64_t        count = k.to_int64();
    for (int64_t i = 0; i < count; i++) {
        r = big_div(r * (n - lython::BigInt(i)), lython::BigInt(i + 1));
    }
    return vm.make_int(r);
}

static TValue math_perm(VM& vm, TValue, CallArgs const& args) {
    math_count(vm, args, "perm", 1, 2);
    if (args.npos == 1 || args.pos[1].is_none()) {
        return math_factorial_of(vm, args.pos[0]);
    }
    lython::BigInt n;
    lython::BigInt k;
    math_comb_args(vm, args, n, k);
    if (n < k) {
        return TValue::integer(0);
    }
    if (!k.fits_int64()) {
        vm.raise(vm.b.OverflowError, "k must not exceed 9223372036854775807");
    }
    if (n.fits_int64()) {
        return vm.make_int(big_range_product(n.to_int64() - k.to_int64() + 1, n.to_int64()));
    }
    lython::BigInt r(1);
    int64_t        count = k.to_int64();
    for (int64_t i = 0; i < count; i++) {
        r = r * (n - lython::BigInt(i));
    }
    return vm.make_int(r);
}

static TValue math_prod(VM& vm, TValue, CallArgs const& args) {
    math_positional(vm, args, "prod", 1);
    TValue const* start = args.keyword("start");
    TValue        total = start != nullptr ? *start : TValue::integer(1);
    TValue        it    = vm.iter(args.pos[0]);
    TValue        v;
    while (vm.next(it, v)) {
        int64_t r;
        if (total.is_int() && v.is_int() && !LY_MUL_OVERFLOW(total.i, v.i, &r)) {
            total.i = r;
        } else {
            total = vm.binop(OpCode::MUL, total, v);
        }
    }
    return total;
}

// CPython's sumprod: exact int products while they fit in an int64, then the products of
// floats (and of a float with an int) accumulated with an extended precision, then the generic
// p * q and +; a path once left is not taken again
static TValue math_sumprod(VM& vm, TValue, CallArgs const& args) {
    math_count(vm, args, "sumprod", 2, 2);
    TValue       p_it      = vm.iter(args.pos[0]);
    TValue       q_it      = vm.iter(args.pos[1]);
    TValue       total     = TValue::integer(0);
    bool         int_path  = true;
    bool         flt_path  = true;
    int64_t      int_total = 0;
    bool         int_used  = false;
    TripleLength flt_total;
    bool         flt_used = false;
    auto exact_int  = [](TValue v) { return v.is_int() || (v.is<Long>() && v.o->subclass == nullptr); };
    while (true) {
        TValue p;
        TValue q;
        bool   p_stopped = !vm.next(p_it, p);
        bool   q_stopped = !vm.next(q_it, q);
        if (p_stopped != q_stopped) {
            vm.raise(vm.b.ValueError, "Inputs are not the same length");
        }
        bool finished = p_stopped;
        if (int_path) {
            if (!finished && p.is_int() && q.is_int()) {
                int64_t prod;
                int64_t sum;
                if (!LY_MUL_OVERFLOW(p.i, q.i, &prod) && !LY_ADD_OVERFLOW(int_total, prod, &sum)) {
                    int_total = sum;
                    int_used  = true;
                    continue;
                }
            }
            int_path = false;
            if (int_used) {
                total    = vm.binop(OpCode::ADD, total, TValue::integer(int_total));
                int_used = false;
            }
        }
        if (flt_path) {
            bool ok = false;
            if (!finished) {
                double fp = 0;
                double fq = 0;
                if (p.is_float() && q.is_float()) {
                    fp = p.f, fq = q.f, ok = true;
                } else if (p.is_float() && (exact_int(q) || q.is_bool())) {
                    fp = p.f, fq = q.is<Long>() ? q.as<Long>()->value.to_double() : double(q.as_int());
                    ok = std::isfinite(fq);
                } else if (q.is_float() && (exact_int(p) || p.is_bool())) {
                    fq = q.f, fp = p.is<Long>() ? p.as<Long>()->value.to_double() : double(p.as_int());
                    ok = std::isfinite(fp);
                }
                if (ok) {
                    TripleLength next = tl_fma(fp, fq, flt_total);
                    if (std::isfinite(next.hi)) {
                        flt_total = next;
                        flt_used  = true;
                        continue;
                    }
                }
            }
            flt_path = false;
            if (flt_used) {
                total    = vm.binop(OpCode::ADD, total, TValue::number(tl_to_d(flt_total)));
                flt_used = false;
            }
        }
        if (finished) {
            return total;
        }
        total = vm.binop(OpCode::ADD, total, vm.binop(OpCode::MUL, p, q));
    }
}

static TValue math_nextafter(VM& vm, TValue, CallArgs const& args) {
    math_positional(vm, args, "nextafter", 2);
    double        x     = math_float(vm, args.pos[0]);
    double        y     = math_float(vm, args.pos[1]);
    TValue const* steps = args.keyword("steps");
    if (steps == nullptr || steps->is_none()) {
        return TValue::number(std::nextafter(x, y));
    }
    lython::BigInt n = math_index(vm, *steps);
    if (n.negative()) {
        vm.raise(vm.b.ValueError, "steps must be a non-negative integer");
    }
    uint64_t usteps = UINT64_MAX;
    if (n.bit_length() <= 64) {
        usteps = (uint64_t(n.shr(32).to_int64()) << 32) | uint64_t((n & lython::BigInt(0xFFFFFFFF)).to_int64());
    }
    if (usteps == 0 || std::isnan(x)) {
        return TValue::number(x);
    }
    if (std::isnan(y)) {
        return TValue::number(y);
    }
    uint64_t ux;
    uint64_t uy;
    std::memcpy(&ux, &x, 8);
    std::memcpy(&uy, &y, 8);
    if (ux == uy) {
        return TValue::number(x);
    }
    auto as_double = [](uint64_t bits) {
        double d;
        std::memcpy(&d, &bits, 8);
        return TValue::number(d);
    };
    uint64_t const sign_bit = 1ULL << 63;
    uint64_t       ax       = ux & ~sign_bit;
    uint64_t       ay       = uy & ~sign_bit;
    if ((ux ^ uy) & sign_bit) {  // opposite signs
        if (ax + ay <= usteps) {
            return TValue::number(y);
        }
        if (ax < usteps) {
            return as_double((uy & sign_bit) | (usteps - ax));
        }
        return as_double(ux - usteps);
    }
    if (ax > ay) {
        return ax - ay >= usteps ? as_double(ux - usteps) : TValue::number(y);
    }
    return ay - ax >= usteps ? as_double(ux + usteps) : TValue::number(y);
}

static TValue math_ulp(VM& vm, TValue, CallArgs const& args) {
    math_one(vm, args, "ulp");
    double x = math_float(vm, args.pos[0]);
    if (std::isnan(x)) {
        return TValue::number(x);
    }
    x = std::fabs(x);
    if (std::isinf(x)) {
        return TValue::number(x);
    }
    double x2 = std::nextafter(x, INFINITY);
    if (std::isinf(x2)) {
        return TValue::number(x - std::nextafter(x, -INFINITY));  // the largest float
    }
    return TValue::number(x2 - x);
}

static TValue math_isclose(VM& vm, TValue, CallArgs const& args) {
    if (args.npos < 2) {
        vm.raise(vm.b.TypeError, args.npos == 0 ? "isclose() missing required argument 'a' (pos 1)"
                                                : "isclose() missing required argument 'b' (pos 2)");
    }
    math_positional(vm, args, "isclose", 2);
    double        a       = math_float(vm, args.pos[0]);
    double        b       = math_float(vm, args.pos[1]);
    TValue const* rel     = args.keyword("rel_tol");
    TValue const* abs     = args.keyword("abs_tol");
    double        rel_tol = rel != nullptr ? math_float(vm, *rel) : 1e-9;
    double        abs_tol = abs != nullptr ? math_float(vm, *abs) : 0.0;
    if (rel_tol < 0.0 || abs_tol < 0.0) {
        vm.raise(vm.b.ValueError, "tolerances must be non-negative");
    }
    if (a == b) {
        return TValue::boolean(true);
    }
    if (std::isinf(a) || std::isinf(b)) {
        return TValue::boolean(false);
    }
    double diff = std::fabs(b - a);
    return TValue::boolean(diff <= std::fabs(rel_tol * b) || diff <= std::fabs(rel_tol * a) || diff <= abs_tol);
}

static TValue module_math(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("math");
    Dict*   g   = mod->globals;
    vm.def(g, "acos", math_acos);
    vm.def(g, "acosh", math_acosh);
    vm.def(g, "asin", math_asin);
    vm.def(g, "asinh", math_asinh);
    vm.def(g, "atan", math_atan);
    vm.def(g, "atan2", math_atan2);
    vm.def(g, "atanh", math_atanh);
    vm.def(g, "cbrt", math_cbrt);
    vm.def(g, "ceil", math_ceil);
    vm.def(g, "comb", math_comb);
    vm.def(g, "copysign", math_copysign);
    vm.def(g, "cos", math_cos);
    vm.def(g, "cosh", math_cosh);
    vm.def(g, "degrees", math_degrees);
    vm.def(g, "dist", math_dist);
    vm.def(g, "erf", math_erf);
    vm.def(g, "erfc", math_erfc);
    vm.def(g, "exp", math_exp);
    vm.def(g, "exp2", math_exp2);
    vm.def(g, "expm1", math_expm1);
    vm.def(g, "fabs", math_fabs);
    vm.def(g, "factorial", math_factorial);
    vm.def(g, "floor", math_floor);
    vm.def(g, "fmod", math_fmod);
    vm.def(g, "frexp", math_frexp);
    vm.def(g, "fsum", math_fsum);
    vm.def(g, "gamma", math_gamma);
    vm.def(g, "gcd", math_gcd);
    vm.def(g, "hypot", math_hypot);
    vm.def(g, "isclose", math_isclose, "rel_tol abs_tol");
    vm.def(g, "isfinite", math_isfinite);
    vm.def(g, "isinf", math_isinf);
    vm.def(g, "isnan", math_isnan);
    vm.def(g, "isqrt", math_isqrt);
    vm.def(g, "lcm", math_lcm);
    vm.def(g, "ldexp", math_ldexp);
    vm.def(g, "lgamma", math_lgamma);
    vm.def(g, "log", math_log);
    vm.def(g, "log10", math_log10);
    vm.def(g, "log1p", math_log1p);
    vm.def(g, "log2", math_log2);
    vm.def(g, "modf", math_modf);
    vm.def(g, "nextafter", math_nextafter, "steps");
    vm.def(g, "perm", math_perm);
    vm.def(g, "pow", math_pow);
    vm.def(g, "prod", math_prod, "start");
    vm.def(g, "radians", math_radians);
    vm.def(g, "remainder", math_remainder);
    vm.def(g, "sin", math_sin);
    vm.def(g, "sinh", math_sinh);
    vm.def(g, "sqrt", math_sqrt);
    vm.def(g, "sumprod", math_sumprod);
    vm.def(g, "tan", math_tan);
    vm.def(g, "tanh", math_tanh);
    vm.def(g, "trunc", math_trunc);
    vm.def(g, "ulp", math_ulp);
    g->table.set(vm.str("pi"), TValue::number(M_PI));
    g->table.set(vm.str("e"), TValue::number(M_E));
    g->table.set(vm.str("tau"), TValue::number(2 * M_PI));
    g->table.set(vm.str("inf"), TValue::number(INFINITY));
    g->table.set(vm.str("nan"), TValue::number(NAN));
    return obj(mod);
}

// Type aliases (PEP 695)
// ----------------------
// type X[T] = value is lowered to X = __builtin_typealias("X", fn, T) (see ANormalForm::typealias)
// where fn() returns the value: X.__value__ calls it on first use.
// The attributes live in the instance, behind read only properties (but __module__: the
// class has its own, `typing`).

static Instance* typealias_self(Params const& p, Class* cls, const char* name) {
    if (!p.self.is<Instance>() || p.self.as<Instance>()->cls != cls) {
        p.vm.raise(p.vm.b.TypeError, std::string("descriptor '") + name + "' for '" + cls->name +
                                         "' objects doesn't apply to a '" + p.vm.type_name(p.self) + "' object");
    }
    return p.self.as<Instance>();
}

static TValue typealias_attr(Params const& p, Class* cls, const char* name) {
    no_args(p, name);
    TValue* value = typealias_self(p, cls, name)->attrs().find_str(p.vm.intern(name));
    return value != nullptr ? *value : TValue::none();
}

static TValue fn_typealias(VM& vm, TValue bound, CallArgs const& args) {
    Fn a(vm, args, "__builtin_typealias");
    a.count(2, 255);
    Instance* alias = vm.alloc<Instance>();
    alias->cls      = vm.b.typealias;
    TValue result   = obj(alias);

    // the type parameters, made by __builtin_typeparam
    std::vector<TValue> params(args.pos + 2, args.pos + args.npos);

    TValue module = vm.str("__main__");
    if (args[1].is<Closure>() && args[1].as<Closure>()->globals != nullptr) {
        TValue* name = args[1].as<Closure>()->globals->table.find_str(vm.names.__name__);
        if (name != nullptr) {
            module = *name;
        }
    }

    HashTable& attrs = alias->attrs();
    attrs.set(vm.str("__name__"), args[0]);
    attrs.set(vm.str("__module__"), module);
    attrs.set(vm.str("__type_params__"), obj(vm.new_tuple(std::move(params))));
    attrs.set(vm.str("evaluate_value"), args[1]);
    return result;
}

// __builtin_typeparam("T" | "*Ts" | "**P", bound, constraints): a TypeVar, TypeVarTuple or
// ParamSpec; bound is a function returning the bound (T: int), or the constraints when
// `constraints` is true (T: (int, str)), evaluated on first use of __bound__ / __constraints__
static TValue fn_typeparam(VM& vm, TValue bound, CallArgs const& args) {
    Fn a(vm, args, "__builtin_typeparam");
    a.count(1, 3);
    std::string name = a[0].as<String>()->data;
    Class*      kind = vm.b.typevar;
    if (name.rfind("**", 0) == 0) {
        kind = vm.b.paramspec;
        name = name.substr(2);
    } else if (name.rfind("*", 0) == 0) {
        kind = vm.b.typevartuple;
        name = name.substr(1);
    }
    Instance* param = vm.alloc<Instance>();
    param->cls      = kind;
    TValue result   = obj(param);
    Pin    pin(vm, {result});
    param->attrs().set(vm.str("__name__"), vm.str(name));
    param->attrs().set(vm.str("__infer_variance__"), TValue::boolean(true));
    if (a.size() > 1 && !a[1].is_none()) {
        bool constraints = a.size() > 2 && vm.truthy(a[2]);
        param->attrs().set(vm.str(constraints ? "evaluate_constraints" : "evaluate_bound"), a[1]);
    }
    return result;
}

// T.__bound__ / T.__constraints__: evaluated on first use, then cached (`empty` without)
static TValue typevar_lazy(VM& vm, TValue bound, CallArgs const& args, const char* name, const char* evaluate,
                           TValue empty) {
    Params p(vm, bound, args, name);
    no_args(p, name);
    if (!p.self.is<Instance>()) {
        typealias_self(p, vm.b.typevar, name);
    }
    HashTable& attrs = p.self.as<Instance>()->attrs();
    if (TValue* cached = attrs.find_str(vm.intern(name))) {
        return *cached;
    }
    TValue* fn = attrs.find_str(vm.intern(evaluate));
    if (fn == nullptr) {
        return empty;
    }
    CallArgs none;
    TValue   value = vm.call(*fn, none);
    if (std::string(name) == "__constraints__" && !value.is<Tuple>()) {
        value = obj(vm.new_tuple({value}));
    }
    p.self.as<Instance>()->attrs().set(vm.str(name), value);
    return value;
}

static TValue typevar_bound(VM& vm, TValue bound, CallArgs const& args) {
    return typevar_lazy(vm, bound, args, "__bound__", "evaluate_bound", TValue::none());
}
static TValue typevar_constraints(VM& vm, TValue bound, CallArgs const& args) {
    return typevar_lazy(vm, bound, args, "__constraints__", "evaluate_constraints", obj(vm.new_tuple({})));
}
// the variance: given to typing.TypeVar(), inferred for the type parameters of PEP 695
static TValue typevar_flag(VM& vm, TValue bound, CallArgs const& args, const char* name) {
    Params p(vm, bound, args, name);
    no_args(p, name);
    if (!p.self.is<Instance>()) {
        typealias_self(p, vm.b.typevar, name);
    }
    TValue* value = p.self.as<Instance>()->attrs().find_str(vm.intern(name));
    return TValue::boolean(value != nullptr && vm.truthy(*value));
}
static TValue typevar_covariant(VM& vm, TValue bound, CallArgs const& args) {
    return typevar_flag(vm, bound, args, "__covariant__");
}
static TValue typevar_contravariant(VM& vm, TValue bound, CallArgs const& args) {
    return typevar_flag(vm, bound, args, "__contravariant__");
}
static TValue typevar_infer_variance(VM& vm, TValue bound, CallArgs const& args) {
    return typevar_flag(vm, bound, args, "__infer_variance__");
}

static TValue typealias_name(VM& vm, TValue bound, CallArgs const& args) { return typealias_attr(Params(vm, bound, args, "__name__"), vm.b.typealias, "__name__"); }
static TValue typealias_params(VM& vm, TValue bound, CallArgs const& args) {
    return typealias_attr(Params(vm, bound, args, "__type_params__"), vm.b.typealias, "__type_params__");
}

// evaluated on first use: type X = Y; class Y: ...
static TValue typealias_value(VM& vm, TValue bound, CallArgs const& args) {
    Params     p(vm, bound, args, "__value__");
    Instance*  alias  = typealias_self(p, vm.b.typealias, "__value__");
    HashTable& attrs  = alias->attrs();
    TValue*    cached = attrs.find_str(vm.intern("__value__"));
    if (cached != nullptr) {
        return *cached;
    }
    TValue   fn = *attrs.find_str(vm.intern("evaluate_value"));
    CallArgs none;
    TValue   value = vm.call(fn, none);
    attrs.set(vm.str("__value__"), value);
    return value;
}

static TValue typealias_repr(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__repr__");
    return typealias_attr(p, vm.b.typealias, "__name__");
}

// T, *Ts, **P
static TValue typevar_name(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__name__");
    Class* cls = p.self.is<Instance>() ? p.self.as<Instance>()->cls : vm.b.typevar;
    return typealias_attr(p, cls, "__name__");
}

// the setter and deleter of the read only attributes, bound to the error message
static TValue readonly_attribute(VM& vm, TValue bound, CallArgs const& args) {
    vm.raise(vm.b.AttributeError, bound.as<String>()->data);
    return TValue::none();
}

// ~T, +T_co, -T_contra, ~P, Ts: the variance of the type parameters of PEP 695 is inferred (no prefix)
static TValue typevar_repr(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__repr__");
    Class* cls = p.self.is<Instance>() ? p.self.as<Instance>()->cls : vm.b.typevar;
    TValue name = typealias_attr(p, cls, "__name__");
    if (cls == vm.b.typevartuple) {
        return name;
    }
    HashTable& attrs = p.self.as<Instance>()->attrs();
    auto flag = [&](const char* key) {
        TValue* value = attrs.find_str(vm.intern(key));
        return value != nullptr && vm.truthy(*value);
    };
    if (flag("__infer_variance__")) {
        return name;
    }
    const char* prefix = flag("__covariant__") ? "+" : flag("__contravariant__") ? "-" : "~";
    return vm.str(prefix + name.as<String>()->data);
}

// Generic aliases and unions
// --------------------------
// list[int] is a types.GenericAlias: __origin__, __args__ and __parameters__ (the type
// parameters of the args) live in the instance, behind read only properties; the other
// attributes are the ones of the origin (VM::try_getattr). int | None is a types.UnionType
// (__args__, __parameters__).
//
// The rest is python code, the typing module of the standard library (lib/typing.py, CPython's typing.py),
// which the natives call like CPython's typevarobject.c does (typing_call): C[int] of a generic
// class (Generic.__class_getitem__: typing._generic_class_getitem, a typing._GenericAlias), the
// type parameters of a generic class (Generic.__init_subclass__), T | None (typing._make_union:
// a typing.Union) and the substitution of the type parameters (T.__typing_subst__).

static bool is_a(TValue v, Class* cls) { return v.is<Instance>() && v.as<Instance>()->cls == cls; }

static bool is_type_param(VM& vm, TValue v) {
    return is_a(v, vm.b.typevar) || is_a(v, vm.b.typevartuple) || is_a(v, vm.b.paramspec);
}

static bool is_generic_alias(VM& vm, TValue v) { return is_a(v, vm.b.genericalias); }

static TValue own_attr(VM& vm, TValue v, const char* name) {
    TValue* found = v.as<Instance>()->attrs().find_str(vm.intern(name));
    return found != nullptr ? *found : TValue::none();
}

static std::vector<TValue> const& own_items(VM& vm, TValue v, const char* name) {
    return own_attr(vm, v, name).as<Tuple>()->items;
}

// getattr(v, name) when it exists: false on an AttributeError
static bool optional_attr(VM& vm, TValue v, const char* name, TValue& out) {
    try {
        return vm.try_getattr(v, vm.intern(name), out);
    } catch (ScriptError& err) {
        if (!vm.isinstance(err.exception, vm.b.AttributeError)) {
            throw;
        }
        return false;
    }
}

// typing.<name>(args...): the typing module is imported on first use
static TValue typing_call(VM& vm, const char* name, CallArgs const& args) {
    TValue mod = vm.import_library("typing", "type parameters");
    Pin    pin(vm, {mod});
    TValue fn = vm.getattr(mod, vm.intern(name));
    pin.add(fn);
    return vm.call(fn, args);
}

static TValue typing_call(VM& vm, const char* name, std::vector<TValue> const& args) {
    CallArgs call;
    call.pos  = args.data();
    call.npos = int(args.size());
    return typing_call(vm, name, call);
}

// arg.__typing_subst__ exists: a type parameter (or an object substituting itself like one)
static bool has_typing_subst(VM& vm, TValue arg) {
    if (is_type_param(vm, arg)) {
        return true;
    }
    TValue ignored;
    return arg.is<Instance>() && !is_generic_alias(vm, arg) && !is_a(arg, vm.b.uniontype) &&
           optional_attr(vm, arg, "__typing_subst__", ignored);
}

// the type parameters of the args in order of appearance (python's _Py_make_parameters): the
// args substituting themselves (TypeVar, ParamSpec, TypeVarTuple), the __parameters__ of the
// others but the classes: list[T], dict[K, list[V]], tuple[T, *Ts] (typing.Unpack[Ts])
static void add_parameters(VM& vm, TValue arg, std::vector<TValue>& params) {
    auto add = [&](TValue p) {
        for (TValue const& q: params) {
            if (q.same(p)) {
                return;
            }
        }
        params.push_back(p);
    };
    if (arg.is<Class>() || !arg.is<Instance>()) {
        return;
    }
    if (has_typing_subst(vm, arg)) {
        add(arg);
        return;
    }
    TValue sub;
    if (is_generic_alias(vm, arg) || is_a(arg, vm.b.uniontype)) {
        sub = own_attr(vm, arg, "__parameters__");
    } else if (!optional_attr(vm, arg, "__parameters__", sub)) {
        return;
    }
    if (sub.is<Tuple>()) {
        for (TValue const& p: sub.as<Tuple>()->items) {
            add(p);
        }
    }
}

static TValue collect_parameters(VM& vm, std::vector<TValue> const& args) {
    std::vector<TValue> params;
    for (TValue const& arg: args) {
        add_parameters(vm, arg, params);
    }
    return obj(vm.new_tuple(std::move(params)));
}

TValue VM::new_generic_alias(TValue origin, TValue args, bool starred) {
    std::vector<TValue> items = args.is<Tuple>() ? args.as<Tuple>()->items : std::vector<TValue>{args};
    Instance* alias = alloc<Instance>();
    alias->cls      = b.genericalias;
    TValue result   = obj(alias);
    Pin    pin(*this, {result, origin, args});
    HashTable& attrs = alias->attrs();
    attrs.set(str("__origin__"), origin);
    attrs.set(str("__args__"), args.is<Tuple>() ? args : obj(new_tuple(items)));
    // *tuple[int]: an unpacked alias (PEP 646)
    attrs.set(str("__unpacked__"), TValue::boolean(starred));
    TValue params = collect_parameters(*this, items);
    alias->attrs().set(str("__parameters__"), params);
    return result;
}

static bool is_starred(VM& vm, TValue alias) {
    TValue flag = own_attr(vm, alias, "__unpacked__");
    return flag.is_bool() && flag.b;
}

// an arg in the repr of a generic alias or a union: the classes and functions by their
// qualified name (without the builtins module), ... for Ellipsis, the repr of the rest
static std::string alias_repr_item(VM& vm, TValue v, bool none_name) {
    if (none_name && v.is<Class>() && v.as<Class>() == vm.b.none) {
        return "None";
    }
    if (v.is<Ellipsis>()) {
        return "...";
    }
    if (v.is<List>()) {  // Callable[[int, str], int]
        std::string out = "[";
        for (std::size_t i = 0; i < v.as<List>()->items.size(); i++) {
            out += (i > 0 ? ", " : "") + alias_repr_item(vm, v.as<List>()->items[i], none_name);
        }
        return out + "]";
    }
    if (v.is<Native>() && v.as<Native>()->self.is_undef() && v.as<Native>()->kind == Native::Kind::Function) {
        return v.as<Native>()->name;  // len (builtins)
    }
    if (v.is<Class>() || v.is<Closure>()) {
        TValue qualname, module;
        if (vm.try_getattr(v, vm.intern("__qualname__"), qualname) && qualname.is<String>() &&
            vm.try_getattr(v, vm.intern("__module__"), module) && module.is<String>()) {
            if (module.as<String>()->data == "builtins") {
                return qualname.as<String>()->data;
            }
            return module.as<String>()->data + "." + qualname.as<String>()->data;
        }
    }
    return vm.repr(v);
}

// the operands of a union: None is NoneType, unions are flattened
static void union_flatten(VM& vm, TValue v, std::vector<TValue>& out) {
    if (v.is_none()) {
        out.push_back(obj(vm.b.none));
    } else if (is_a(v, vm.b.uniontype)) {
        for (TValue const& arg: own_items(vm, v, "__args__")) {
            out.push_back(arg);
        }
    } else {
        out.push_back(v);
    }
}

static TValue new_union(VM& vm, Class* cls, std::vector<TValue> args) {
    if (args.size() == 1) {
        return args[0];
    }
    Instance* u = vm.alloc<Instance>();
    u->cls      = cls;
    TValue result = obj(u);
    Pin    pin(vm, {result});
    TValue params = collect_parameters(vm, args);
    u->attrs().set(vm.str("__parameters__"), params);
    u->attrs().set(vm.str("__args__"), obj(vm.new_tuple(std::move(args))));
    return result;
}

// the operands of types.UnionType: None, the classes, generic aliases, unions and type aliases
static bool unionable(VM& vm, TValue v) {
    return v.is_none() || v.is<Class>() || is_a(v, vm.b.genericalias) || is_a(v, vm.b.uniontype) ||
           is_a(v, vm.b.typealias);
}

TValue VM::type_or(TValue a, TValue b_) {
    if (!unionable(*this, a) || !unionable(*this, b_)) {
        return TValue::undef();
    }
    std::vector<TValue> operands, args;
    union_flatten(*this, a, operands);
    union_flatten(*this, b_, operands);
    // the duplicates go: the same object, or equal generic aliases
    for (TValue const& item: operands) {
        bool duplicate = false;
        for (TValue const& seen: args) {
            bool aliases = is_a(item, b.genericalias) && is_a(seen, b.genericalias);
            duplicate    = aliases ? equal(item, seen) : item.same(seen);
            if (duplicate) {
                break;
            }
        }
        if (!duplicate) {
            args.push_back(item);
        }
    }
    return new_union(*this, b.uniontype, std::move(args));
}

static Instance* alias_self(Params const& p, Class* cls, const char* name) {
    if (!is_a(p.self, cls)) {
        p.vm.raise(p.vm.b.TypeError, std::string("descriptor '") + name + "' for 'types." + cls->name +
                                         "' objects doesn't apply to a '" + p.vm.type_name(p.self) + "' object");
    }
    return p.self.as<Instance>();
}

static TValue alias_getter(VM& vm, TValue bound, CallArgs const& args, Class* cls, const char* name) {
    Params p(vm, bound, args, name);
    no_args(p, name);
    return own_attr(vm, obj(alias_self(p, cls, name)), name);
}

#define ALIAS_GETTER(fn, cls, name) \
    static TValue fn(VM& vm, TValue bound, CallArgs const& args) { return alias_getter(vm, bound, args, vm.b.cls, name); }
ALIAS_GETTER(genericalias_origin, genericalias, "__origin__")
ALIAS_GETTER(genericalias_args, genericalias, "__args__")
ALIAS_GETTER(genericalias_parameters, genericalias, "__parameters__")
ALIAS_GETTER(genericalias_unpacked, genericalias, "__unpacked__")
ALIAS_GETTER(uniontype_args, uniontype, "__args__")
ALIAS_GETTER(uniontype_parameters, uniontype, "__parameters__")
#undef ALIAS_GETTER

static std::string genericalias_text(VM& vm, TValue alias) {
    std::string out = is_starred(vm, alias) ? "*" : "";
    out += alias_repr_item(vm, own_attr(vm, alias, "__origin__"), false) + "[";
    std::vector<TValue> const& args = own_items(vm, alias, "__args__");
    if (args.empty()) {
        out += "()";
    }
    for (std::size_t i = 0; i < args.size(); i++) {
        out += (i > 0 ? ", " : "") + alias_repr_item(vm, args[i], false);
    }
    return out + "]";
}

static std::string union_text(VM& vm, TValue u) {
    std::vector<TValue> const& args = own_items(vm, u, "__args__");
    std::string                out;
    for (std::size_t i = 0; i < args.size(); i++) {
        out += (i > 0 ? " | " : "") + alias_repr_item(vm, args[i], true);
    }
    return out;
}

static TValue genericalias_repr(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__repr__");
    return vm.str(genericalias_text(vm, obj(alias_self(p, vm.b.genericalias, "__repr__"))));
}

static TValue union_repr(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__repr__");
    return vm.str(union_text(vm, obj(alias_self(p, vm.b.uniontype, "__repr__"))));
}

static TValue genericalias_eq(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__eq__");
    p.count(1, 1);
    alias_self(p, vm.b.genericalias, "__eq__");
    if (!is_generic_alias(vm, p[0])) {
        return vm.not_implemented;
    }
    return TValue::boolean(is_starred(vm, p.self) == is_starred(vm, p[0]) &&
                           vm.equal(own_attr(vm, p.self, "__origin__"), own_attr(vm, p[0], "__origin__")) &&
                           vm.equal(own_attr(vm, p.self, "__args__"), own_attr(vm, p[0], "__args__")));
}

static TValue genericalias_hash(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__hash__");
    alias_self(p, vm.b.genericalias, "__hash__");
    uint64_t h = vm.hash(own_attr(vm, p.self, "__origin__")) ^ vm.hash(own_attr(vm, p.self, "__args__"));
    return TValue::integer(int64_t(h));
}

// unions compare like the sets of their args (int | str == str | int)
static TValue union_eq(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__eq__");
    p.count(1, 1);
    alias_self(p, vm.b.uniontype, "__eq__");
    if (!is_a(p[0], vm.b.uniontype)) {
        return vm.not_implemented;
    }
    auto subset = [&](std::vector<TValue> const& a, std::vector<TValue> const& b) {
        for (TValue const& x: a) {
            bool found = false;
            for (TValue const& y: b) {
                if (vm.equal(x, y)) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                return false;
            }
        }
        return true;
    };
    std::vector<TValue> const& a = own_items(vm, p.self, "__args__");
    std::vector<TValue> const& b = own_items(vm, p[0], "__args__");
    return TValue::boolean(subset(a, b) && subset(b, a));
}

// hash(frozenset(args))
static TValue union_hash(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__hash__");
    alias_self(p, vm.b.uniontype, "__hash__");
    Set* set    = vm.new_set();
    set->frozen = true;
    Pin pin(vm, {obj(set)});
    for (TValue const& arg: own_items(vm, p.self, "__args__")) {
        set->table.set(arg, TValue());
    }
    return TValue::integer(int64_t(vm.hash(obj(set))));
}

// list[int](...) is list(...), the instance learns its __orig_class__ when it can
static TValue genericalias_call(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__call__");
    alias_self(p, vm.b.genericalias, "__call__");
    TValue result = vm.call(own_attr(vm, p.self, "__origin__"), args);
    if (result.is<Instance>()) {
        Pin pin(vm, {result});
        try {
            vm.setattr(result, vm.intern("__orig_class__"), p.self);
        } catch (ScriptError& err) {
            if (!vm.isinstance(err.exception, vm.b.AttributeError) && !vm.isinstance(err.exception, vm.b.TypeError)) {
                throw;
            }
        }
    }
    return result;
}

static TValue genericalias_mro_entries(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__mro_entries__");
    p.count(1, 1);
    alias_self(p, vm.b.genericalias, "__mro_entries__");
    return obj(vm.new_tuple({own_attr(vm, p.self, "__origin__")}));
}

// the args of an unpacked tuple (*tuple[int, str]: (int, str)), false when `arg` is not one
// (python's _unpacked_tuple_args)
static bool unpacked_tuple_args(VM& vm, TValue arg, TValue& out) {
    if (is_generic_alias(vm, arg)) {
        if (!is_starred(vm, arg) || !own_attr(vm, arg, "__origin__").same(obj(vm.b.tuple))) {
            return false;
        }
        out = own_attr(vm, arg, "__args__");
        return true;
    }
    if (!arg.is<Instance>() || !optional_attr(vm, arg, "__typing_unpacked_tuple_args__", out)) {
        return false;
    }
    return !out.is_none();
}

// *Ts (typing.Unpack[Ts]): it substitutes a tuple of args
static bool is_unpacked_typevartuple(VM& vm, TValue arg) {
    TValue flag;
    return arg.is<Instance>() && !is_generic_alias(vm, arg) &&
           optional_attr(vm, arg, "__typing_is_unpacked_typevartuple__", flag) && vm.truthy(flag);
}

static int param_index(std::vector<TValue> const& params, TValue arg) {
    for (std::size_t i = 0; i < params.size(); i++) {
        if (params[i].same(arg)) {
            return int(i);
        }
    }
    return -1;
}

// obj[the args of its parameters] (python's subs_tvars): list[dict[K, V]][int, str] makes
// dict[int, str]; the args of a TypeVarTuple (a tuple) are spread
static TValue subs_tvars(VM& vm, TValue arg, std::vector<TValue> const& params, std::vector<TValue> const& items) {
    TValue sub;
    if (is_generic_alias(vm, arg) || is_a(arg, vm.b.uniontype)) {
        sub = own_attr(vm, arg, "__parameters__");
    } else if (arg.is<Class>() || !arg.is_obj() || !optional_attr(vm, arg, "__parameters__", sub)) {
        return arg;
    }
    if (!sub.is<Tuple>() || sub.as<Tuple>()->items.empty()) {
        return arg;
    }
    Pin                 pin(vm, {sub});
    std::vector<TValue> subargs;
    PinVector           pins(vm, subargs);
    for (TValue const& p: sub.as<Tuple>()->items) {
        int i = param_index(params, p);
        if (i >= 0) {
            TValue value = items[std::size_t(i)];
            if (is_a(params[std::size_t(i)], vm.b.typevartuple) && value.is<Tuple>()) {
                for (TValue const& v: value.as<Tuple>()->items) {
                    subargs.push_back(v);
                }
                continue;
            }
            subargs.push_back(value);
            continue;
        }
        subargs.push_back(p);
    }
    TValue key = obj(vm.new_tuple(subargs));
    pin.add(key);
    return vm.getitem(arg, key);
}

// the args of `alias` once its type parameters are replaced by the values of `key` (python's
// _Py_subs_parameters): list[T][int] is list[int], list[T][None] is list[NoneType]
// (T.__typing_subst__), tuple[T, *Ts][int, str, bytes] is tuple[int, str, bytes]
// (Ts.__typing_prepare_subst__ groups the args of Ts in a tuple), the unpacked tuples in the
// key are spread (list[T][*tuple[int]] is list[int])
static std::vector<TValue> substitute(VM& vm, TValue alias, TValue key) {
    std::vector<TValue> const& params = own_items(vm, alias, "__parameters__");
    if (params.empty()) {
        vm.raise(vm.b.TypeError, vm.repr(alias) + " is not a generic class");
    }
    // the key: the unpacked tuples are spread (but tuple[int, ...])
    std::vector<TValue> items;
    PinVector           pins(vm, items);
    std::vector<TValue> keys = key.is<Tuple>() ? key.as<Tuple>()->items : std::vector<TValue>{key};
    PinVector           key_pins(vm, keys);
    for (TValue const& item: keys) {
        TValue sub;
        if (!item.is<Class>() && unpacked_tuple_args(vm, item, sub) && sub.is<Tuple>()) {
            std::vector<TValue> const& subitems = sub.as<Tuple>()->items;
            if (subitems.empty() || !subitems.back().is<Ellipsis>()) {
                items.insert(items.end(), subitems.begin(), subitems.end());
                continue;
            }
        }
        items.push_back(item);
    }
    Pin pin(vm, {obj(vm.new_tuple(items))});
    for (TValue const& param: params) {
        TValue prepare;
        if (!param.is<Instance>() || !optional_attr(vm, param, "__typing_prepare_subst__", prepare) ||
            prepare.is_none()) {
            continue;
        }
        pin.add(prepare);
        pin[0] = vm.call(prepare, {alias, pin[0]});
        if (!pin[0].is<Tuple>()) {
            vm.raise(vm.b.TypeError, "__typing_prepare_subst__ must return a tuple");
        }
    }
    items = pin[0].as<Tuple>()->items;
    if (items.size() != params.size()) {
        vm.raise(vm.b.TypeError, std::string(items.size() > params.size() ? "Too many" : "Too few") +
                                     " arguments for " + vm.repr(alias) + "; actual " + std::to_string(items.size()) +
                                     ", expected " + std::to_string(params.size()));
    }
    std::vector<TValue> out;
    PinVector           out_pins(vm, out);
    for (TValue const& arg: own_items(vm, alias, "__args__")) {
        if (arg.is<Class>()) {
            out.push_back(arg);
            continue;
        }
        bool   unpack = is_unpacked_typevartuple(vm, arg);
        TValue value;
        TValue subst;
        if (is_type_param(vm, arg) || (arg.is<Instance>() && has_typing_subst(vm, arg))) {
            int i = param_index(params, arg);
            if (i < 0 || !optional_attr(vm, arg, "__typing_subst__", subst)) {
                out.push_back(arg);
                continue;
            }
            Pin sp(vm, {subst});
            value = vm.call(subst, {items[std::size_t(i)]});
        } else {
            value = subs_tvars(vm, arg, params, items);
        }
        if (unpack && value.is<Tuple>()) {
            for (TValue const& v: value.as<Tuple>()->items) {
                out.push_back(v);
            }
            continue;
        }
        out.push_back(value);
    }
    return out;
}

static TValue genericalias_getitem(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__getitem__");
    p.count(1, 1);
    alias_self(p, vm.b.genericalias, "__getitem__");
    std::vector<TValue> out = substitute(vm, p.self, p[0]);
    PinVector           pins(vm, out);
    TValue              key = obj(vm.new_tuple(out));
    Pin                 pin(vm, {key});
    return vm.new_generic_alias(own_attr(vm, p.self, "__origin__"), key, is_starred(vm, p.self));
}

// *tuple[int]: iter(tuple[int]) gives its unpacked copy
static TValue genericalias_iter(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__iter__");
    alias_self(p, vm.b.genericalias, "__iter__");
    TValue starred = vm.new_generic_alias(own_attr(vm, p.self, "__origin__"), own_attr(vm, p.self, "__args__"), true);
    Pin    pin(vm, {starred});
    TValue items = obj(vm.new_tuple({starred}));
    pin.add(items);
    return vm.iter(items);
}

// the args of *tuple[...], None for the other aliases
static TValue genericalias_unpacked_tuple_args(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__typing_unpacked_tuple_args__");
    alias_self(p, vm.b.genericalias, "__typing_unpacked_tuple_args__");
    if (is_starred(vm, p.self) && own_attr(vm, p.self, "__origin__").same(obj(vm.b.tuple))) {
        return own_attr(vm, p.self, "__args__");
    }
    return TValue::none();
}

// pickle: GenericAlias(origin, args), next(iter(GenericAlias(origin, args))) when unpacked
static TValue genericalias_reduce(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__reduce__");
    alias_self(p, vm.b.genericalias, "__reduce__");
    TValue origin = own_attr(vm, p.self, "__origin__");
    TValue items  = own_attr(vm, p.self, "__args__");
    TValue state  = obj(vm.new_tuple({origin, items}));
    Pin    pin(vm, {state});
    if (!is_starred(vm, p.self)) {
        return obj(vm.new_tuple({obj(vm.b.genericalias), state}));
    }
    TValue plain = vm.new_generic_alias(origin, items);
    pin.add(plain);
    TValue it = vm.iter(plain);
    pin.add(it);
    TValue next = *vm.builtins->table.find_str(vm.intern("next"));
    TValue call = obj(vm.new_tuple({it}));
    pin.add(call);
    return obj(vm.new_tuple({next, call}));
}

// (list[T] | int)[str] is list[str] | int
static TValue union_getitem(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__getitem__");
    p.count(1, 1);
    alias_self(p, vm.b.uniontype, "__getitem__");
    std::vector<TValue> out = substitute(vm, p.self, p[0]);
    PinVector           pins(vm, out);
    Pin                 pin(vm, {out[0]});
    for (std::size_t i = 1; i < out.size(); i++) {
        pin[0] = vm.binop(OpCode::BOR, pin[0], out[i]);
    }
    return pin[0];
}

// __or__ / __ror__ of the generic aliases, unions and type aliases (types.UnionType), of the
// type parameters (typing.Union: typing._make_union)
static TValue alias_or(VM& vm, TValue bound, CallArgs const& args, bool reflected) {
    Params p(vm, bound, args, reflected ? "__ror__" : "__or__");
    p.count(1, 1);
    TValue a = reflected ? p[0] : p.self;
    TValue b = reflected ? p.self : p[0];
    if (is_type_param(vm, p.self)) {
        return typing_call(vm, "_make_union", std::vector<TValue>{a, b});
    }
    TValue r = vm.type_or(a, b);
    return r.is_undef() ? vm.not_implemented : r;
}

static TValue alias_or_left(VM& vm, TValue bound, CallArgs const& args) { return alias_or(vm, bound, args, false); }
static TValue alias_or_right(VM& vm, TValue bound, CallArgs const& args) { return alias_or(vm, bound, args, true); }

// list.__class_getitem__(int) (a classmethod)
static TValue class_getitem(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__class_getitem__");
    a.count(2, 2);
    return vm.new_generic_alias(a[0], a[1]);
}

// types.GenericAlias(origin, args)
static TValue ctor_genericalias(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "GenericAlias");
    a.count(2, 2);
    return vm.new_generic_alias(a[0], a[1]);
}

// X[int] of a generic type alias (type X[T] = ...)
static TValue typealias_getitem(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__getitem__");
    p.count(1, 1);
    Instance* alias = typealias_self(p, vm.b.typealias, "__getitem__");
    if (own_items(vm, obj(alias), "__type_params__").empty()) {
        vm.raise(vm.b.TypeError, "Only generic type aliases are subscriptable");
    }
    return vm.new_generic_alias(p.self, p[0]);
}

// Generic classes (typing.Generic)
// --------------------------------
// class C[T] is lowered to class C(..., __builtin_generic(T)) (see ANormalForm::generic_definition):
// typing.Generic[T], a typing._GenericAlias whose __mro_entries__ makes typing.Generic a base.
// Like CPython, Generic is a builtin class whose methods are the python functions of typing.

// __builtin_generic(T, *Ts, ...): typing.Generic[T, *Ts] (the TypeVarTuples are unpacked)
static TValue fn_generic(VM& vm, TValue, CallArgs const& args) {
    std::vector<TValue> params(args.pos, args.pos + args.npos);
    PinVector           pins(vm, params);
    for (TValue& param: params) {
        if (is_a(param, vm.b.typevartuple)) {
            TValue unpack = vm.getattr(vm.import_library("typing", "TypeVarTuple"), vm.intern("Unpack"));
            Pin    pin(vm, {unpack});
            param = vm.getitem(unpack, param);
        }
    }
    TValue key = obj(vm.new_tuple(params));
    Pin    pin(vm, {key});
    return typing_call(vm, "_generic_class_getitem", std::vector<TValue>{obj(vm.b.generic), key});
}

// Generic[T], C[int] (a classmethod): typing._generic_class_getitem(cls, params)
static TValue generic_class_getitem(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "__class_getitem__");
    a.count(2, 2);
    return typing_call(vm, "_generic_class_getitem", std::vector<TValue>{a[0], a[1]});
}

// Generic.__init_subclass__ (a classmethod): typing._generic_init_subclass(cls, ...) gives the
// class its __parameters__
static TValue generic_init_subclass(VM& vm, TValue, CallArgs const& args) {
    return typing_call(vm, "_generic_init_subclass", args);
}

// Type parameters
// ---------------
// typing.TypeVar(name, *constraints, bound=None, covariant=False, contravariant=False,
// infer_variance=False), ParamSpec, TypeVarTuple: the same classes as the type parameters of
// PEP 695 (__builtin_typeparam), whose variance is inferred

static Instance* new_type_param(VM& vm, Class* cls, TValue name) {
    if (!name.is<String>()) {
        vm.raise(vm.b.TypeError, cls->name + "() argument 'name' must be str, not " + vm.type_name(name));
    }
    Instance* param = vm.alloc<Instance>();
    param->cls      = cls;
    Pin pin(vm, {obj(param)});
    param->attrs().set(vm.str("__name__"), name);
    // the module of the caller (pickle finds the type parameters by name)
    if (!vm.frames.empty() && vm.frames.back()->globals != nullptr) {
        if (TValue* module = vm.frames.back()->globals->table.find_str(vm.names.__name__)) {
            param->attrs().set(vm.str("__module__"), *module);
        }
    }
    return param;
}

static void set_variance(VM& vm, Instance* param, CallArgs const& args) {
    bool covariant      = false;
    bool contravariant  = false;
    bool infer_variance = false;
    if (TValue const* v = args.keyword("covariant")) {
        covariant = vm.truthy(*v);
    }
    if (TValue const* v = args.keyword("contravariant")) {
        contravariant = vm.truthy(*v);
    }
    if (TValue const* v = args.keyword("infer_variance")) {
        infer_variance = vm.truthy(*v);
    }
    if (covariant && contravariant) {
        vm.raise(vm.b.ValueError, "Bivariant types are not supported.");
    }
    if (infer_variance && (covariant || contravariant)) {
        vm.raise(vm.b.ValueError, "Variance cannot be specified with infer_variance.");
    }
    param->attrs().set(vm.str("__covariant__"), TValue::boolean(covariant));
    param->attrs().set(vm.str("__contravariant__"), TValue::boolean(contravariant));
    param->attrs().set(vm.str("__infer_variance__"), TValue::boolean(infer_variance));
}

// the bound of a TypeVar or ParamSpec: typing._type_check(bound, "Bound must be a type.")
static void set_bound(VM& vm, Instance* param, CallArgs const& args) {
    TValue const* bound = args.keyword("bound");
    TValue        value = TValue::none();
    if (bound != nullptr && !bound->is_none()) {
        value = typing_call(vm, "_type_check", std::vector<TValue>{*bound, vm.str("Bound must be a type.")});
    }
    param->attrs().set(vm.str("__bound__"), value);
}

static TValue ctor_typevar(VM& vm, TValue, CallArgs const& args) {
    if (args.npos < 1) {
        vm.raise(vm.b.TypeError, "TypeVar() missing required argument 'name' (pos 1)");
    }
    Instance* param = new_type_param(vm, vm.b.typevar, args.pos[0]);
    Pin       pin(vm, {obj(param)});
    set_variance(vm, param, args);
    set_bound(vm, param, args);
    std::vector<TValue> constraints(args.pos + 1, args.pos + args.npos);
    if (constraints.size() == 1) {
        vm.raise(vm.b.TypeError, "A single constraint is not allowed");
    }
    if (!constraints.empty() && !param->attrs().find_str(vm.intern("__bound__"))->is_none()) {
        vm.raise(vm.b.TypeError, "Constraints cannot be combined with bound=...");
    }
    PinVector keep(vm, constraints);
    for (TValue& constraint: constraints) {
        constraint = typing_call(vm, "_type_check", std::vector<TValue>{constraint, vm.str("TypeVar(name, constraint, ...): constraints must be types.")});
    }
    param->attrs().set(vm.str("__constraints__"), obj(vm.new_tuple(constraints)));
    return obj(param);
}

static TValue ctor_paramspec(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, args.npos < 1 ? "ParamSpec() missing required argument 'name' (pos 1)"
                                               : "ParamSpec() takes at most 1 positional argument");
    }
    Instance* param = new_type_param(vm, vm.b.paramspec, args.pos[0]);
    Pin       pin(vm, {obj(param)});
    set_variance(vm, param, args);
    set_bound(vm, param, args);
    return obj(param);
}

static TValue ctor_typevartuple(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, args.npos < 1 ? "TypeVarTuple() missing required argument 'name' (pos 1)"
                                               : "TypeVarTuple() takes at most 1 positional argument");
    }
    return obj(new_type_param(vm, vm.b.typevartuple, args.pos[0]));
}

// T.__typing_subst__(arg), P.__typing_prepare_subst__(alias, args), ...: typing's functions
static TValue typevar_subst(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__typing_subst__");
    p.count(1, 1);
    return typing_call(vm, "_typevar_subst", std::vector<TValue>{p.self, p[0]});
}
static TValue paramspec_subst(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__typing_subst__");
    p.count(1, 1);
    return typing_call(vm, "_paramspec_subst", std::vector<TValue>{p.self, p[0]});
}
static TValue paramspec_prepare_subst(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__typing_prepare_subst__");
    p.count(2, 2);
    return typing_call(vm, "_paramspec_prepare_subst", std::vector<TValue>{p.self, p[0], p[1]});
}
static TValue typevartuple_prepare_subst(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__typing_prepare_subst__");
    p.count(2, 2);
    return typing_call(vm, "_typevartuple_prepare_subst", std::vector<TValue>{p.self, p[0], p[1]});
}
static TValue typevartuple_subst(VM& vm, TValue bound, CallArgs const& args) {
    vm.raise(vm.b.TypeError, "Substitution of bare TypeVarTuple is not supported");
}

// *Ts is typing.Unpack[Ts]
static TValue typevartuple_iter(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__iter__");
    TValue unpack = vm.getattr(vm.import_library("typing", "TypeVarTuple"), vm.intern("Unpack"));
    Pin    pin(vm, {unpack});
    TValue item = vm.getitem(unpack, p.self);
    pin.add(item);
    TValue items = obj(vm.new_tuple({item}));
    pin.add(items);
    return vm.iter(items);
}

static TValue typevar_mro_entries(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__mro_entries__");
    vm.raise(vm.b.TypeError, "Cannot subclass an instance of " + vm.type_name(p.self));
}

// P.args, P.kwargs: typing.ParamSpecArgs / ParamSpecKwargs, __origin__ is P
static TValue new_paramspec_part(VM& vm, Class* cls, TValue origin) {
    Instance* part = vm.alloc<Instance>();
    part->cls      = cls;
    Pin pin(vm, {obj(part)});
    part->attrs().set(vm.str("__origin__"), origin);
    return obj(part);
}

static TValue ctor_paramspecargs(VM& vm, TValue cls, CallArgs const& args) {
    Fn a(vm, args, cls.as<Class>()->name.c_str());
    a.count(1, 1);
    return new_paramspec_part(vm, cls.as<Class>(), a[0]);
}

static TValue paramspec_args(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "args");
    return new_paramspec_part(vm, vm.b.paramspecargs, p.self);
}

static TValue paramspec_kwargs(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "kwargs");
    return new_paramspec_part(vm, vm.b.paramspeckwargs, p.self);
}

static TValue paramspecpart_repr(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__repr__");
    TValue origin = own_attr(vm, p.self, "__origin__");
    TValue name;
    std::string text = optional_attr(vm, origin, "__name__", name) && name.is<String>() ? name.as<String>()->data
                                                                                        : vm.repr(origin);
    return vm.str(text + (is_a(p.self, vm.b.paramspecargs) ? ".args" : ".kwargs"));
}

static TValue paramspecpart_eq(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__eq__");
    p.count(1, 1);
    if (!p[0].is<Instance>() || p[0].as<Instance>()->cls != p.self.as<Instance>()->cls) {
        return vm.not_implemented;
    }
    return TValue::boolean(own_attr(vm, p.self, "__origin__").same(own_attr(vm, p[0], "__origin__")));
}

static TValue paramspecpart_hash(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__hash__");
    return TValue::integer(int64_t(vm.hash(own_attr(vm, p.self, "__origin__")) * 31 +
                                   (is_a(p.self, vm.b.paramspecargs) ? 1 : 2)));
}

static TValue paramspecpart_origin(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__origin__");
    return own_attr(vm, p.self, "__origin__");
}

// _typing: the builtin part of the typing module
static TValue fn_idfunc(VM& vm, TValue, CallArgs const& args) {
    Fn a(vm, args, "_idfunc");
    a.count(1, 1);
    return a[0];
}

static TValue module_typing_native(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("_typing");
    Pin     pin(vm, {obj(mod)});
    Dict*   g = mod->globals;
    vm.def(g, "_idfunc", fn_idfunc);
    std::pair<const char*, Class*> const classes[] = {
        {"TypeVar", vm.b.typevar},
        {"ParamSpec", vm.b.paramspec},
        {"TypeVarTuple", vm.b.typevartuple},
        {"ParamSpecArgs", vm.b.paramspecargs},
        {"ParamSpecKwargs", vm.b.paramspeckwargs},
        {"TypeAliasType", vm.b.typealias},
        {"Generic", vm.b.generic},
    };
    for (auto const& [name, cls]: classes) {
        g->table.set(vm.str(name), obj(cls));
    }
    return obj(mod);
}

// a minimal types module
static TValue module_types(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("types");
    Dict*   g   = mod->globals;
    g->table.set(vm.str("GenericAlias"), obj(vm.b.genericalias));
    g->table.set(vm.str("UnionType"), obj(vm.b.uniontype));
    g->table.set(vm.str("NoneType"), obj(vm.b.none));
    g->table.set(vm.str("SimpleNamespace"), obj(vm.b.simplenamespace));
    std::pair<const char*, Class*> const classes[] = {
        {"FunctionType", vm.b.function},
        {"LambdaType", vm.b.function},
        {"BuiltinFunctionType", vm.b.native},
        {"BuiltinMethodType", vm.b.native},
        {"MethodType", vm.b.method},
        {"MethodDescriptorType", vm.b.method_descriptor},
        {"ClassMethodDescriptorType", vm.b.method_descriptor},
        {"WrapperDescriptorType", vm.b.wrapper_descriptor},
        {"MethodWrapperType", vm.b.method_wrapper},
        {"GeneratorType", vm.b.generator},
        {"CoroutineType", vm.b.coroutine},
        {"AsyncGeneratorType", vm.b.async_generator},
        {"ModuleType", vm.b.module},
        {"MappingProxyType", vm.b.mappingproxy},
        {"MemberDescriptorType", vm.b.member_descriptor},
        {"GetSetDescriptorType", vm.b.member_descriptor},
        {"CodeType", vm.b.code},
        {"CellType", vm.b.cell},
        {"TracebackType", vm.b.traceback},
        {"FrameType", vm.b.frame},
        {"EllipsisType", vm.b.ellipsis},
        {"NotImplementedType", vm.b.notimplemented_type},
    };
    for (auto const& [name, cls]: classes) {
        if (cls != nullptr) {
            g->table.set(vm.str(name), obj(cls));
        }
    }
    return obj(mod);
}

// =============================================================================
// The rounding / divmod dunders of int and float, complex.__complex__
// =============================================================================

// int.__round__ / float.__round__: round(self, ndigits)
static TValue number_round(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__round__");
    p.count(0, 1);
    TValue   pos[2] = {vm.plain(p.self), p.get(0)};
    CallArgs a;
    a.pos  = pos;
    a.npos = p.size() + 1;
    return fn_round(vm, TValue::undef(), a);
}

// __trunc__ / __floor__ / __ceil__: an int is itself, a float is rounded by fn
template <int mode>
static TValue number_rounding(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, mode == 0 ? "__trunc__" : mode == 1 ? "__floor__" : "__ceil__");
    p.count(0, 0);
    TValue self = vm.plain(p.self);
    if (self.is_float()) {
        double x = self.f;
        return math_float_to_int(vm, mode == 0 ? std::trunc(x) : mode == 1 ? std::floor(x) : std::ceil(x));
    }
    return call_with(ctor_int, vm, self);  // True.__floor__() is 1
}

// __divmod__ / __rdivmod__: (self // other, self % other), NotImplemented for the other types
template <bool reflected>
static TValue number_divmod(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, reflected ? "__rdivmod__" : "__divmod__");
    p.count(1, 1);
    TValue self  = vm.plain(p.self);
    TValue other = vm.plain(p[0]);
    int    rank  = numeric_rank(other);
    if (other.is<Instance>() || rank < 0 || rank > numeric_rank(self)) {
        return vm.not_implemented;
    }
    TValue a = reflected ? other : self;
    TValue b = reflected ? self : other;
    Pin    pin(vm, {vm.builtin_binop(OpCode::IDIV, a, b)});
    pin.add(vm.builtin_binop(OpCode::MOD, a, b));
    return obj(vm.new_tuple({pin[0], pin[1]}));
}

// int.__getnewargs__ / float.__getnewargs__ / ...: (the builtin value,)
static TValue builtin_getnewargs(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__getnewargs__");
    p.count(0, 0);
    TValue self = vm.plain(p.self);
    if (self.is<Complex>()) {
        return obj(vm.new_tuple({TValue::number(self.as<Complex>()->real), TValue::number(self.as<Complex>()->imag)}));
    }
    return obj(vm.new_tuple({self}));
}

static TValue complex_complex(VM& vm, TValue bound, CallArgs const& args) {
    Params p(vm, bound, args, "__complex__");
    p.count(0, 0);
    return vm.plain(p.self);
}

// =============================================================================
// Registration
// =============================================================================

void VM::init_builtins() {
    auto type = [&](const char* name, NativeFn ctor, std::vector<Class*> bases = {}) {
        Class* cls      = new_class(name, std::move(bases));
        cls->ctor       = ctor;
        cls->is_builtin = true;
        builtins->table.set(str(name), obj(cls));
        return cls;
    };

    b.object = type("object", nullptr);
    b.object->mro = {b.object};
    def(b.object, "__init__", object_init, "*");
    // __new__ is a staticmethod: object.__new__(cls)
    auto def_new = [&](Class* cls, NativeFn fn) {
        Native* native   = new_native("__new__", fn, cls == b.object ? TValue::undef() : obj(cls));
        native->keywords = "*";
        native->owner    = cls->name;
        StaticMethod* method = alloc<StaticMethod>();
        method->fn           = obj(native);
        cls->dict.set(str("__new__"), obj(method));
    };
    def_new(b.object, object_new);
    def(b.object, "__hash__", object_hash);
    // the methods bound to the value itself (not to the builtin value of a str subclass...)
    auto def_raw = [&](Class* cls, const char* name, NativeFn fn) {
        def(cls, name, fn);
        cls->dict.find_str(intern(name))->as<Native>()->raw_self = true;
    };
    def_raw(b.object, "__repr__", object_repr);
    def_raw(b.object, "__str__", object_str);
    def_raw(b.object, "__eq__", object_eq);
    def_raw(b.object, "__ne__", object_ne);
    def_raw(b.object, "__lt__", object_order<OpCode::LT>);
    def_raw(b.object, "__le__", object_order<OpCode::LE>);
    def_raw(b.object, "__gt__", object_order<OpCode::GT>);
    def_raw(b.object, "__ge__", object_order<OpCode::GE>);
    def_raw(b.object, "__format__", object_format);
    def_raw(b.object, "__getattribute__", object_getattribute);
    def_raw(b.object, "__setattr__", object_setattr);
    def_raw(b.object, "__delattr__", object_delattr);
    def_raw(b.object, "__dir__", object_dir);
    def_raw(b.object, "__sizeof__", object_sizeof);
    def_raw(b.object, "__reduce__", object_reduce);
    def_raw(b.object, "__getstate__", object_getstate);
    def_raw(b.object, "__reduce_ex__", object_reduce_ex);
    {
        ClassMethod* hook = alloc<ClassMethod>();
        b.object->dict.set(str("__subclasshook__"), obj(hook));
        Native* native = new_native("__subclasshook__", object_subclasshook);
        native->keywords = nullptr;
        native->owner    = "object";
        hook->fn         = obj(native);
    }
    {
        ClassMethod* init_subclass = alloc<ClassMethod>();
        b.object->dict.set(str("__init_subclass__"), obj(init_subclass));
        Native* native   = new_native("__init_subclass__", object_init_subclass);
        native->keywords = "*";  // the default hook raises its own error
        init_subclass->fn = obj(native);
    }

    b.type         = type("type", ctor_type);
    def_new(b.type, type_new_method);
    b.type->dict.find_str(names.__new__)->as<StaticMethod>()->fn.as<Native>()->self = TValue::undef();
    def(b.type, "__init__", type_init, "*");
    def(b.type, "__call__", type_call, "*");
    def(b.type, "__instancecheck__", type_instancecheck);
    def(b.type, "__subclasscheck__", type_subclasscheck);
    def(b.type, "mro", type_mro);
    def_raw(b.type, "__repr__", type_repr);
    def_raw(b.type, "__getattribute__", type_getattribute);
    def_raw(b.type, "__setattr__", type_setattr);
    def_raw(b.type, "__delattr__", type_delattr);
    {
        ClassMethod* prepare = alloc<ClassMethod>();
        Native*      native  = new_native("__prepare__", type_prepare);
        native->keywords     = "*";
        native->owner        = "type";
        prepare->fn          = obj(native);
        b.type->dict.set(str("__prepare__"), obj(prepare));
    }
    b.integer      = type("int", ctor_int);
    b.boolean      = type("bool", ctor_bool, {b.integer});
    b.floating     = type("float", ctor_float);
    b.str          = type("str", ctor_str);
    b.list         = type("list", ctor_list);
    b.tuple        = type("tuple", ctor_tuple);
    b.dict         = type("dict", ctor_dict);
    b.set          = type("set", ctor_set);
    b.range        = type("range", ctor_range);
    b.slice        = type("slice", ctor_slice);
    b.property     = type("property", ctor_property);
    b.staticmethod = type("staticmethod", ctor_staticmethod);
    b.classmethod  = type("classmethod", ctor_classmethod);
    b.super        = type("super", ctor_super);
    b.complex      = type("complex", ctor_complex);
    b.bytes        = type("bytes", ctor_bytes);
    b.bytearray    = type("bytearray", ctor_bytearray);
    b.memoryview   = type("memoryview", ctor_memoryview);
    b.frozenset    = type("frozenset", ctor_frozenset);
    b.enumerate    = type("enumerate", fn_enumerate);
    b.zip          = type("zip", fn_zip);
    b.zip->ctor_keywords = "strict";
    b.map          = type("map", fn_map);
    b.filter       = type("filter", fn_filter);
    b.reversed     = type("reversed", fn_reversed);

    // the keyword arguments of the constructors (none by default)
    b.type->ctor_keywords     = "*";  // type(name, bases, ns, **kwargs) for __init_subclass__
    b.integer->ctor_keywords  = "x= / base=|";
    b.str->ctor_keywords      = "object= encoding= errors=|";
    b.dict->ctor_keywords     = "*";
    b.property->ctor_keywords = "fget fset fdel doc";
    b.complex->ctor_keywords  = "real= imag=|";
    b.bytes->ctor_keywords    = "source= encoding= errors=|";
    b.bytearray->ctor_keywords = "source= encoding= errors=|";
    b.memoryview->ctor_keywords = "object";
    b.enumerate->ctor_keywords = "*";  // checked by fn_enumerate

    auto internal = [&](const char* name) {
        Class* cls      = new_class(name, {});
        cls->is_builtin = true;
        return cls;
    };
    b.none      = internal("NoneType");
    b.function  = internal("function");
    b.native    = internal("builtin_function_or_method");
    b.method_descriptor  = internal("method_descriptor");
    b.wrapper_descriptor = internal("wrapper_descriptor");
    b.method_wrapper     = internal("method-wrapper");
    b.method    = internal("method");
    b.generator = internal("generator");
    b.coroutine              = internal("coroutine");
    b.coroutine_wrapper      = internal("coroutine_wrapper");
    b.async_generator        = internal("async_generator");
    b.async_generator_asend  = internal("async_generator_asend");
    b.async_generator_athrow = internal("async_generator_athrow");
    b.anext_awaitable        = internal("anext_awaitable");
    b.iterator  = internal("iterator");
    // the builtin iterators (zip, map, filter, enumerate, reversed are in the builtins)
    for (auto [field, name]: std::initializer_list<std::pair<Class**, const char*>>{
             {&b.list_iterator, "list_iterator"},
             {&b.tuple_iterator, "tuple_iterator"},
             {&b.str_iterator, "str_iterator"},
             {&b.str_ascii_iterator, "str_ascii_iterator"},
             {&b.bytes_iterator, "bytes_iterator"},
             {&b.bytearray_iterator, "bytearray_iterator"},
             {&b.memory_iterator, "memory_iterator"},
             {&b.dict_keyiterator, "dict_keyiterator"},
             {&b.dict_valueiterator, "dict_valueiterator"},
             {&b.dict_itemiterator, "dict_itemiterator"},
             {&b.dict_reversekeyiterator, "dict_reversekeyiterator"},
             {&b.dict_reversevalueiterator, "dict_reversevalueiterator"},
             {&b.dict_reverseitemiterator, "dict_reverseitemiterator"},
             {&b.set_iterator, "set_iterator"},
             {&b.range_iterator, "range_iterator"},
             {&b.longrange_iterator, "longrange_iterator"},
             {&b.list_reverseiterator, "list_reverseiterator"},
             {&b.callable_iterator, "callable_iterator"},
         }) {
        *field = internal(name);
    }
    b.module    = internal("module");
    b.code      = internal("code");
    b.cell      = internal("cell");
    b.traceback = internal("traceback");
    b.frame     = internal("frame");
    b.ellipsis  = internal("ellipsis");
    b.dict_keys   = internal("dict_keys");
    b.dict_values = internal("dict_values");
    b.dict_items  = internal("dict_items");
    b.mappingproxy = internal("mappingproxy");
    b.mappingproxy->ctor = ctor_mappingproxy;
    // types.MethodType(function, instance)
    b.method->ctor = [](VM& vm, TValue, CallArgs const& args) -> TValue {
        if (args.nkw > 0) {
            vm.raise(vm.b.TypeError, "method() takes no keyword arguments");
        }
        if (args.npos != 2) {
            vm.raise(vm.b.TypeError,
                     "method expected 2 arguments, got " + std::to_string(args.npos));
        }
        CallArgs first;
        first.pos  = args.pos;
        first.npos = 1;
        if (!fn_callable(vm, TValue::none(), first).b) {
            vm.raise(vm.b.TypeError, "first argument must be callable");
        }
        if (args.pos[1].is_none()) {
            vm.raise(vm.b.TypeError, "instance must not be None");
        }
        BoundMethod* m = vm.alloc<BoundMethod>();
        m->self        = args.pos[1];
        m->func        = args.pos[0];
        return TValue::object(m);
    };
    b.member_descriptor = internal("member_descriptor");
    def(b.member_descriptor, "__get__", member_descriptor_get);
    def(b.member_descriptor, "__set__", member_descriptor_set);
    def(b.member_descriptor, "__delete__", member_descriptor_delete);
    // typing.TypeAliasType, typing.TypeVar, ... (type X[T] = ...)
    for (Class** cls: {&b.typealias, &b.typevar, &b.typevartuple, &b.paramspec}) {
        const char* name = cls == &b.typealias ? "TypeAliasType" : cls == &b.typevar ? "TypeVar"
                         : cls == &b.typevartuple ? "TypeVarTuple" : "ParamSpec";
        *cls = internal(name);
        (*cls)->dict.set(str("__module__"), str("typing"));
    }
    // types.GenericAlias (list[int]), types.UnionType (int | None), typing.Union (T | None)
    b.genericalias = internal("GenericAlias");
    b.genericalias->dict.set(str("__module__"), str("types"));
    b.genericalias->ctor = ctor_genericalias;
    b.uniontype = internal("UnionType");
    b.uniontype->dict.set(str("__module__"), str("types"));
    b.uniontype->ctor = [](VM& vm, TValue, CallArgs const&) -> TValue {
        vm.raise(vm.b.TypeError, "cannot create 'types.UnionType' instances");
    };
    // typing.ParamSpecArgs / ParamSpecKwargs (P.args, P.kwargs), typing.Generic (the base of
    // the generic classes)
    b.paramspecargs = internal("ParamSpecArgs");
    b.paramspecargs->dict.set(str("__module__"), str("typing"));
    b.paramspeckwargs = internal("ParamSpecKwargs");
    b.paramspeckwargs->dict.set(str("__module__"), str("typing"));
    b.generic = internal("Generic");
    b.generic->dict.set(str("__module__"), str("typing"));

    // python: type 'bool' is not an acceptable base type
    for (Class* cls: {b.boolean, b.none, b.function, b.native, b.method_descriptor, b.wrapper_descriptor,
                      b.method_wrapper, b.method, b.generator, b.coroutine, b.coroutine_wrapper,
                      b.async_generator, b.async_generator_asend, b.async_generator_athrow,
                      b.anext_awaitable, b.iterator, b.list_iterator, b.tuple_iterator,
                      b.str_iterator, b.str_ascii_iterator, b.bytes_iterator, b.bytearray_iterator,
                      b.memory_iterator, b.memoryview, b.dict_keyiterator,
                      b.dict_valueiterator, b.dict_itemiterator, b.dict_reversekeyiterator,
                      b.dict_reversevalueiterator, b.dict_reverseitemiterator, b.set_iterator, b.range_iterator,
                      b.longrange_iterator, b.list_reverseiterator, b.callable_iterator, b.range, b.slice,
                      b.code, b.cell, b.traceback, b.frame, b.ellipsis, b.dict_keys, b.dict_values, b.dict_items,
                      b.mappingproxy, b.member_descriptor, b.typealias, b.typevar, b.typevartuple, b.paramspec,
                      b.paramspecargs, b.paramspeckwargs, b.uniontype}) {
        cls->is_final = true;
    }

    ellipsis = obj(alloc_permanent<Ellipsis>());
    builtins->table.set(str("Ellipsis"), ellipsis);
    builtins->table.set(str("__debug__"), TValue::boolean(optimize == 0));  // VM::set_optimize

    // returned by the binary / comparison dunders that do not handle the other operand
    Instance* not_impl    = alloc_permanent<Instance>();
    b.notimplemented_type = internal("NotImplementedType");
    b.notimplemented_type->is_final = true;
    not_impl->cls         = b.notimplemented_type;
    not_implemented    = obj(not_impl);
    builtins->table.set(str("NotImplemented"), not_implemented);

    // Exceptions
    auto exception = [&](const char* name, Class* base) {
        Class* cls = new_class(name, base ? std::vector<Class*>{base} : std::vector<Class*>{});
        cls->is_builtin = true;
        builtins->table.set(str(name), obj(cls));
        return cls;
    };
    b.BaseException = exception("BaseException", nullptr);
    def(b.BaseException, "__init__", exception_init);
    def_new(b.BaseException, builtin_new);
    def(b.BaseException, "with_traceback", exception_with_traceback);
    def(b.BaseException, "add_note", exception_add_note);
    def_raw(b.BaseException, "__repr__", exception_repr_method);
    def_raw(b.BaseException, "__str__", exception_str_method);

    b.Exception           = exception("Exception", b.BaseException);
    b.GeneratorExit       = exception("GeneratorExit", b.BaseException);
    exception("KeyboardInterrupt", b.BaseException);
    b.SystemExit          = exception("SystemExit", b.BaseException);
    b.ArithmeticError     = exception("ArithmeticError", b.Exception);
    b.ZeroDivisionError   = exception("ZeroDivisionError", b.ArithmeticError);
    b.OverflowError       = exception("OverflowError", b.ArithmeticError);
    b.MemoryError         = exception("MemoryError", b.Exception);
    b.EOFError            = exception("EOFError", b.Exception);
    b.AssertionError      = exception("AssertionError", b.Exception);
    b.AttributeError      = exception("AttributeError", b.Exception);
    b.ImportError         = exception("ImportError", b.Exception);
    b.ModuleNotFoundError = exception("ModuleNotFoundError", b.ImportError);
    // ImportError(*args, name=None, path=None): name, path and msg (the only argument)
    def(b.ImportError, "__init__", import_error_init, "name path");
    for (const char* attr: {"msg", "name", "path"}) {
        b.ImportError->dict.set(str(attr), TValue::none());
    }
    b.LookupError         = exception("LookupError", b.Exception);
    b.IndexError          = exception("IndexError", b.LookupError);
    b.KeyError            = exception("KeyError", b.LookupError);
    b.NameError           = exception("NameError", b.Exception);
    b.UnboundLocalError   = exception("UnboundLocalError", b.NameError);
    b.RuntimeError        = exception("RuntimeError", b.Exception);
    b.NotImplementedError = exception("NotImplementedError", b.RuntimeError);
    b.RecursionError      = exception("RecursionError", b.RuntimeError);
    b.StopIteration       = exception("StopIteration", b.Exception);
    b.StopAsyncIteration  = exception("StopAsyncIteration", b.Exception);
    b.TypeError           = exception("TypeError", b.Exception);
    b.ValueError          = exception("ValueError", b.Exception);
    b.OSError         = exception("OSError", b.Exception);
    builtins->table.set(str("EnvironmentError"), obj(b.OSError));
    builtins->table.set(str("IOError"), obj(b.OSError));
    // OSError(errno, strerror[, filename[, winerror[, filename2]]]) is the subclass of errno
    // (VM::prepare_call)
    def(b.OSError, "__init__", oserror_init);
    for (const char* attr: {"errno", "strerror", "filename", "filename2"}) {
        b.OSError->dict.set(str(attr), TValue::none());
    }
    b.PermissionError        = exception("PermissionError", b.OSError);
    b.FileNotFoundError      = exception("FileNotFoundError", b.OSError);
    b.FileExistsError        = exception("FileExistsError", b.OSError);
    b.IsADirectoryError      = exception("IsADirectoryError", b.OSError);
    b.NotADirectoryError     = exception("NotADirectoryError", b.OSError);
    b.InterruptedError       = exception("InterruptedError", b.OSError);
    b.BlockingIOError        = exception("BlockingIOError", b.OSError);
    b.ChildProcessError      = exception("ChildProcessError", b.OSError);
    b.ConnectionError        = exception("ConnectionError", b.OSError);
    b.BrokenPipeError        = exception("BrokenPipeError", b.ConnectionError);
    b.ConnectionAbortedError = exception("ConnectionAbortedError", b.ConnectionError);
    b.ConnectionRefusedError = exception("ConnectionRefusedError", b.ConnectionError);
    b.ConnectionResetError   = exception("ConnectionResetError", b.ConnectionError);
    b.ProcessLookupError     = exception("ProcessLookupError", b.OSError);
    b.BufferError     = exception("BufferError", b.Exception);
    b.ReferenceError  = exception("ReferenceError", b.Exception);
    b.SyntaxError      = exception("SyntaxError", b.Exception);
    b.IndentationError = exception("IndentationError", b.SyntaxError);
    b.TabError         = exception("TabError", b.IndentationError);
    b.TimeoutError = exception("TimeoutError", b.OSError);
    // the warning categories (the VM warns with VM::warn: the warnings module of the standard library, stderr without it)
    Class* warning = exception("Warning", b.Exception);
    b.Warning      = warning;
    for (const char* name: {"UserWarning", "DeprecationWarning", "PendingDeprecationWarning", "SyntaxWarning",
                            "RuntimeWarning", "FutureWarning", "ImportWarning", "UnicodeWarning", "BytesWarning",
                            "ResourceWarning", "EncodingWarning"}) {
        Class* cls = exception(name, warning);
        if (std::strcmp(name, "DeprecationWarning") == 0) {
            b.DeprecationWarning = cls;
        } else if (std::strcmp(name, "RuntimeWarning") == 0) {
            b.RuntimeWarning = cls;
        } else if (std::strcmp(name, "SyntaxWarning") == 0) {
            b.SyntaxWarning = cls;
        }
    }
    Class* unicode_error  = exception("UnicodeError", b.ValueError);
    b.UnicodeEncodeError  = exception("UnicodeEncodeError", unicode_error);
    b.UnicodeDecodeError  = exception("UnicodeDecodeError", unicode_error);
    def(b.UnicodeEncodeError, "__init__", unicode_error_init);
    def(b.UnicodeDecodeError, "__init__", unicode_error_init);
    init_exception_groups();

    // Functions
    def("print", fn_print, "sep end file flush");
    def("open", fn_open, "*");
    def("input", fn_input);
    def("len", fn_len);
    def("globals", fn_globals);
    def("locals", fn_locals);
    def("repr", fn_repr);
    def("ascii", fn_ascii);
    def("isinstance", fn_isinstance);
    def("issubclass", fn_issubclass);
    def("hasattr", fn_hasattr);
    def("getattr", fn_getattr);
    def("setattr", fn_setattr);
    def("delattr", fn_delattr);
    def("getitem", fn_getitem);
    def("setitem", fn_setitem);
    def("delitem", fn_delitem);
    def("iter", fn_iter);
    def("next", fn_next);
    def("abs", fn_abs);
    def("min", fn_min, "key default");
    def("max", fn_max, "key default");
    def("sum", fn_sum, "iterable / start=|");
    def("any", fn_any);
    def("all", fn_all);
    def("sorted", fn_sorted, "*");  // checked by fn_sorted
    def("round", fn_round, "number ndigits=|");
    def("divmod", fn_divmod);
    def("pow", fn_pow, "base exp mod=|");
    def("hash", fn_hash);
    def("id", fn_id);
    def("chr", fn_chr);
    def("ord", fn_ord);
    def("hex", fn_hex);
    def("oct", fn_oct);
    def("bin", fn_bin);
    def("format", fn_format);
    def("callable", fn_callable);
    def("vars", fn_vars);
    def("dir", fn_dir);

    def("__builtin_unpack", fn_unpack, "*");
    def("__builtin_yield_from", fn_yield_from, "*");
    def("aiter", fn_aiter);
    def("anext", fn_anext);
    def("__builtin_unpack_ex", fn_unpack_ex, "*");
    def("__builtin_is_sequence", fn_is_sequence, "*");
    def("__builtin_is_mapping", fn_is_mapping, "*");
    def("__builtin_mapping_rest", fn_mapping_rest, "*");
    def("__builtin_typealias", fn_typealias, "*");
    def("__builtin_typeparam", fn_typeparam, "*");
    def("__builtin_generic", fn_generic, "*");
    def("__builtin_match_args", fn_match_args, "*");
    def("__builtin_check_keys", fn_check_keys, "*");

    // the native modules of the VM core: rvm/library.cpp is the single list of their names
    // (is_native_module / provides_module, what sema binds without reading a file); abc,
    // asyncio, typing... are modules of the standard library (lib/) on top of them. The names
    // registered here are checked against that list by tests/rvm_library_test.cpp
    def("__native_module_math", module_math);
    def("__native_module_types", module_types);
    def("__native_module__loop", module_loop);
    def("__native_module__random", module_random_native);
    def("__native_module__time", module_time_native);
    def("__native_module__os", module_os_native);
    def("__native_module_errno", module_errno);
    def("__native_module__json", module_json_native);
    def("__native_module__typing", module_typing_native);
    def("__native_module__regex", module_regex_native);
    def("__native_module_threads", module_threads);
    def("__native_module_comptime", comptime::module_comptime);
    def("__native_module_importlib", module_importlib);
    def("__native_module_sys", module_sys);
    def("__native_module_builtins", module_builtins);
    def("__import__", fn_import, "name globals= locals= fromlist= level=|");
    import_native = *builtins->table.find(str("__import__"));
    permanent.push_back(import_native.o);

    builtins->table.set(str("__name__"), str("builtins"));

    // Methods
    def(b.str, "join", str_join);
    def(b.str, "split", str_split, "sep= maxsplit=|");
    def(b.str, "rsplit", str_rsplit, "sep= maxsplit=|");
    def(b.str, "splitlines", str_splitlines, "keepends=|");
    def(b.str, "strip", str_strip);
    def(b.str, "lstrip", str_lstrip);
    def(b.str, "rstrip", str_rstrip);
    def(b.str, "replace", str_replace);
    def(b.str, "startswith", str_startswith);
    def(b.str, "endswith", str_endswith);
    def(b.str, "find", str_find);
    def(b.str, "rfind", str_rfind);
    def(b.str, "index", str_index);
    def(b.str, "count", str_count);
    def(b.str, "upper", str_upper);
    def(b.str, "lower", str_lower);
    def(b.str, "capitalize", str_capitalize);
    def(b.str, "title", str_title);
    def(b.str, "isdigit", str_isdigit);
    def(b.str, "isnumeric", str_isnumeric);
    def(b.str, "isdecimal", str_isdecimal);
    def(b.str, "isalpha", str_isalpha);
    def(b.str, "isalnum", str_isalnum);
    def(b.str, "isspace", str_isspace);
    def(b.str, "isupper", str_isupper);
    def(b.str, "islower", str_islower);
    def(b.str, "format", str_format_method, "*");
    def(b.str, "partition", str_partition);
    def(b.str, "rpartition", str_rpartition);
    def(b.str, "rindex", str_rindex);
    def(b.str, "removeprefix", str_removeprefix);
    def(b.str, "removesuffix", str_removesuffix);
    def(b.str, "isascii", str_isascii);
    def(b.str, "isidentifier", str_isidentifier);
    def(b.str, "isprintable", str_isprintable);
    def(b.str, "istitle", str_istitle);
    def(b.str, "swapcase", str_swapcase);
    def(b.str, "casefold", str_casefold);
    def(b.str, "expandtabs", str_expandtabs, "tabsize=|");
    def(b.str, "format_map", str_format_map);
    def(b.str, "translate", str_translate);
    {
        Native* native = new_native("maketrans", str_maketrans);
        native->owner  = "str";
        StaticMethod* method = alloc<StaticMethod>();
        method->fn           = obj(native);
        b.str->dict.set(str("maketrans"), obj(method));
    }
    def(b.str, "center", str_center);
    def(b.str, "ljust", str_ljust);
    def(b.str, "rjust", str_rjust);
    def(b.str, "zfill", str_zfill);
    def(b.str, "encode", str_encode, "encoding= errors=|");

    def(b.list, "append", list_append);
    def(b.list, "extend", list_extend);
    def(b.list, "pop", list_pop);
    def(b.list, "insert", list_insert);
    def(b.list, "remove", list_remove);
    def(b.list, "index", list_index);
    def(b.list, "count", list_count);
    def(b.list, "sort", list_sort, "key reverse");
    def(b.list, "reverse", list_reverse);
    def(b.list, "copy", list_copy);
    def(b.list, "clear", list_clear);

    for (Class* cls: {b.function, b.native, b.method}) {
        def_raw(cls, "__call__", callable_call);
        cls->dict.find_str(intern("__call__"))->as<Native>()->keywords = "*";
    }
    def_raw(b.function, "__get__", function_get);
    for (Class* cls: {b.property, b.classmethod, b.staticmethod, b.member_descriptor}) {
        def_raw(cls, "__get__", descriptor_get);
    }
    for (Class* cls: {b.property, b.member_descriptor}) {
        def_raw(cls, "__set__", descriptor_set);
        def_raw(cls, "__delete__", descriptor_delete);
    }
    def(b.tuple, "index", tuple_index);
    def(b.tuple, "count", tuple_count);

    def(b.dict, "get", dict_get);

    def(b.mappingproxy, "get", proxy_get);
    def(b.mappingproxy, "keys", proxy_keys);
    def(b.mappingproxy, "values", proxy_values);
    def(b.mappingproxy, "items", proxy_items);
    def(b.mappingproxy, "copy", proxy_copy);
    def(b.dict, "keys", dict_keys);
    def(b.dict, "values", dict_values);
    def(b.dict, "items", dict_items);
    def(b.dict, "pop", dict_pop);
    def(b.dict, "popitem", dict_popitem);
    def(b.dict, "setdefault", dict_setdefault);
    def(b.dict, "update", dict_update, "*");
    def(b.dict, "__init__", dict_init, "*");
    for (Class* container: {b.list, b.dict, b.set, b.frozenset, b.tuple}) {
        def(container, "__len__", builtin_len);
        def(container, "__contains__", builtin_contains);
        def(container, "__iter__", builtin_iter);
        def(container, "__repr__", builtin_repr);
        if (container != b.set && container != b.frozenset) {
            def(container, "__getitem__", builtin_getitem);
        }
        if (container == b.list || container == b.dict) {
            def(container, "__setitem__", builtin_setitem);
            def(container, "__delitem__", builtin_delitem);
        }
    }
    def(b.list, "__init__", list_init);
    // range, the dict views and mappingproxy are read only sequences / collections
    for (Class* cls: {b.range, b.dict_keys, b.dict_values, b.dict_items, b.mappingproxy}) {
        def(cls, "__len__", builtin_len);
        def(cls, "__iter__", builtin_iter);
        def(cls, "__repr__", builtin_repr);
        def(cls, "__reversed__", builtin_reversed);
        if (cls != b.dict_values) {
            def(cls, "__contains__", builtin_contains);
        }
        if (cls == b.range || cls == b.mappingproxy) {
            def(cls, "__getitem__", builtin_getitem);
        }
    }
    def(b.range, "__bool__", builtin_bool);
    def(b.range, "__hash__", builtin_hash);
    for (Class* cls: {b.list, b.dict}) {
        def(cls, "__reversed__", builtin_reversed);
    }
    def(b.list, "__iadd__", builtin_inplace<OpCode::ADD>);
    def(b.list, "__imul__", builtin_inplace<OpCode::MUL>);
    // the set operators (the dict views are set like), dict | dict
    for (Class* cls: {b.set, b.frozenset, b.dict_keys, b.dict_items}) {
        def(cls, "__and__", builtin_arith<OpCode::BAND, false>);
        def(cls, "__rand__", builtin_arith<OpCode::BAND, true>);
        def(cls, "__or__", builtin_arith<OpCode::BOR, false>);
        def(cls, "__ror__", builtin_arith<OpCode::BOR, true>);
        def(cls, "__sub__", builtin_arith<OpCode::SUB, false>);
        def(cls, "__rsub__", builtin_arith<OpCode::SUB, true>);
        def(cls, "__xor__", builtin_arith<OpCode::BXOR, false>);
        def(cls, "__rxor__", builtin_arith<OpCode::BXOR, true>);
    }
    def(b.set, "__iand__", builtin_inplace<OpCode::BAND>);
    def(b.set, "__ior__", builtin_inplace<OpCode::BOR>);
    def(b.set, "__isub__", builtin_inplace<OpCode::SUB>);
    def(b.set, "__ixor__", builtin_inplace<OpCode::BXOR>);
    def(b.mappingproxy, "__or__", builtin_arith<OpCode::BOR, false>);
    def(b.mappingproxy, "__ror__", builtin_arith<OpCode::BOR, true>);
    def(b.mappingproxy, "__ior__", builtin_inplace<OpCode::BOR>);
    def(b.dict, "__or__", builtin_arith<OpCode::BOR, false>);
    def(b.dict, "__ror__", builtin_arith<OpCode::BOR, true>);
    for (Class* cls: {b.dict_keys, b.dict_items, b.mappingproxy}) {
        def(cls, "__eq__", view_equal<true>);
        def(cls, "__ne__", view_equal<false>);
    }
    for (Class* cls: {b.dict_keys, b.dict_items}) {
        def(cls, "__lt__", view_order<OpCode::LT>);
        def(cls, "__le__", view_order<OpCode::LE>);
        def(cls, "__gt__", view_order<OpCode::GT>);
        def(cls, "__ge__", view_order<OpCode::GE>);
    }
    def(b.dict, "__ior__", builtin_inplace<OpCode::BOR>);
    // weakref.ref (weakref.cpp)
    init_weakref();
    for (Class* cls: {b.list, b.dict, b.set, b.frozenset, b.tuple, b.integer, b.str, b.bytes, b.floating,
                      b.complex, b.bytearray, b.weakref, b.enumerate, b.zip, b.map, b.filter, b.reversed}) {
        def_new(cls, builtin_new);
    }
    // bytearray and memoryview (their methods: bytes.cpp)
    for (Class* cls: {b.bytearray, b.memoryview}) {
        def(cls, "__len__", builtin_len);
        def(cls, "__iter__", builtin_iter);
        def(cls, "__repr__", builtin_repr);
        def(cls, "__getitem__", builtin_getitem);
        def(cls, "__setitem__", builtin_setitem);
        def(cls, "__delitem__", builtin_delitem);
        def(cls, "__eq__", compare_dunder_fn<OpCode::EQ>);
        def(cls, "__ne__", compare_dunder_fn<OpCode::NE>);
    }
    def(b.memoryview, "__hash__", builtin_hash);
    b.bytearray->dict.set(str("__hash__"), TValue::none());
    def(b.bytearray, "__contains__", builtin_contains);
    def(b.bytearray, "__str__", builtin_str);
    def(b.bytearray, "__mod__", builtin_arith<OpCode::MOD, false>);
    def(b.bytearray, "__add__", builtin_arith<OpCode::ADD, false>);
    def(b.bytearray, "__mul__", builtin_arith<OpCode::MUL, false>);
    def(b.bytearray, "__rmul__", builtin_arith<OpCode::MUL, true>);
    def(b.bytearray, "__iadd__", builtin_inplace<OpCode::ADD>);
    def(b.bytearray, "__imul__", builtin_inplace<OpCode::MUL>);
    def(b.bytearray, "__lt__", compare_dunder_fn<OpCode::LT>);
    def(b.bytearray, "__le__", compare_dunder_fn<OpCode::LE>);
    def(b.bytearray, "__gt__", compare_dunder_fn<OpCode::GT>);
    def(b.bytearray, "__ge__", compare_dunder_fn<OpCode::GE>);
    // the dunders of the builtin values, for the subclasses: super().__eq__(other)
    for (Class* cls: {b.str, b.bytes}) {
        def(cls, "__len__", builtin_len);
        def(cls, "__contains__", builtin_contains);
        def(cls, "__iter__", builtin_iter);
        def(cls, "__repr__", builtin_repr);
        def(cls, "__str__", builtin_str);
        def(cls, "__getitem__", builtin_getitem);
        def(cls, "__mod__", builtin_arith<OpCode::MOD, false>);
    }
    for (Class* cls: {b.str, b.bytes, b.list, b.tuple}) {
        def(cls, "__add__", builtin_arith<OpCode::ADD, false>);
        def(cls, "__mul__", builtin_arith<OpCode::MUL, false>);
        def(cls, "__rmul__", builtin_arith<OpCode::MUL, true>);
    }
    for (Class* cls:
         {b.str, b.bytes, b.integer, b.floating, b.complex, b.list, b.tuple, b.dict, b.set, b.frozenset,
          b.range}) {
        def(cls, "__eq__", compare_dunder_fn<OpCode::EQ>);
        def(cls, "__ne__", compare_dunder_fn<OpCode::NE>);
        def(cls, "__lt__", compare_dunder_fn<OpCode::LT>);
        def(cls, "__le__", compare_dunder_fn<OpCode::LE>);
        def(cls, "__gt__", compare_dunder_fn<OpCode::GT>);
        def(cls, "__ge__", compare_dunder_fn<OpCode::GE>);
    }
    for (Class* cls: {b.str, b.bytes, b.integer, b.floating, b.complex, b.tuple, b.frozenset}) {
        def(cls, "__hash__", builtin_hash);
    }
    for (Class* cls: {b.list, b.dict, b.set}) {
        cls->dict.set(str("__hash__"), TValue::none());
    }
    for (Class* cls: {b.integer, b.floating, b.complex}) {
        def(cls, "__repr__", builtin_repr);
        def(cls, "__add__", builtin_arith<OpCode::ADD, false>);
        def(cls, "__radd__", builtin_arith<OpCode::ADD, true>);
        def(cls, "__sub__", builtin_arith<OpCode::SUB, false>);
        def(cls, "__rsub__", builtin_arith<OpCode::SUB, true>);
        def(cls, "__mul__", builtin_arith<OpCode::MUL, false>);
        def(cls, "__rmul__", builtin_arith<OpCode::MUL, true>);
        def(cls, "__truediv__", builtin_arith<OpCode::DIV, false>);
        def(cls, "__rtruediv__", builtin_arith<OpCode::DIV, true>);
        def(cls, "__pow__", builtin_arith<OpCode::POW, false>);
        def(cls, "__rpow__", builtin_arith<OpCode::POW, true>);
        def(cls, "__neg__", builtin_unary<OpCode::UNM>);
        def(cls, "__pos__", builtin_unary<OpCode::UPLUS>);
        def(cls, "__abs__", builtin_abs);
        def(cls, "__bool__", builtin_bool);
        if (cls != b.complex) {
            def(cls, "__floordiv__", builtin_arith<OpCode::IDIV, false>);
            def(cls, "__rfloordiv__", builtin_arith<OpCode::IDIV, true>);
            def(cls, "__mod__", builtin_arith<OpCode::MOD, false>);
            def(cls, "__rmod__", builtin_arith<OpCode::MOD, true>);
            def(cls, "__int__", builtin_int);
            def(cls, "__float__", builtin_float);
        }
    }
    def(b.integer, "__index__", builtin_int);
    for (Class* cls: {b.integer, b.floating}) {
        def(cls, "__round__", number_round);
        def(cls, "__trunc__", number_rounding<0>);
        def(cls, "__floor__", number_rounding<1>);
        def(cls, "__ceil__", number_rounding<2>);
        def(cls, "__divmod__", number_divmod<false>);
        def(cls, "__rdivmod__", number_divmod<true>);
    }
    for (Class* cls: {b.integer, b.floating, b.complex, b.str, b.bytes, b.tuple}) {
        def(cls, "__getnewargs__", builtin_getnewargs);
    }
    def(b.complex, "__complex__", complex_complex);
    for (Class* cls: {b.integer, b.floating, b.complex, b.str}) {
        def(cls, "__format__", builtin_format);
    }
    // the types whose values are equal by value (object.__eq__ is the identity)
    for (Class* cls: {b.method, b.native, b.slice}) {
        if (cls->dict.find_str(names.__eq__) == nullptr) {
            def(cls, "__eq__", compare_dunder_fn<OpCode::EQ>);
            def(cls, "__ne__", compare_dunder_fn<OpCode::NE>);
        }
    }
    // the types with a repr of their own (object.__repr__ is <... object at 0x...>)
    for (Class* cls: {b.none, b.function, b.native, b.method, b.method_descriptor, b.wrapper_descriptor,
                      b.method_wrapper, b.generator, b.coroutine, b.async_generator, b.slice, b.module,
                      b.staticmethod, b.classmethod, b.super, b.code, b.cell, b.frame, b.ellipsis,
                      b.notimplemented_type, b.member_descriptor, b.typevar, b.typevartuple, b.paramspec}) {
        if (cls != nullptr && cls->dict.find_str(names.__repr__) == nullptr) {
            def(cls, "__repr__", builtin_repr);
        }
    }
    for (Class* cls: {b.str, b.bytes}) {
        def(cls, "__rmod__", builtin_arith<OpCode::MOD, true>);
    }
    def(b.integer, "__invert__", builtin_unary<OpCode::INVERT>);
    def(b.integer, "__lshift__", builtin_arith<OpCode::SHL, false>);
    def(b.integer, "__rlshift__", builtin_arith<OpCode::SHL, true>);
    def(b.integer, "__rshift__", builtin_arith<OpCode::SHR, false>);
    def(b.integer, "__rrshift__", builtin_arith<OpCode::SHR, true>);
    def(b.integer, "__and__", builtin_arith<OpCode::BAND, false>);
    def(b.integer, "__rand__", builtin_arith<OpCode::BAND, true>);
    def(b.integer, "__or__", builtin_arith<OpCode::BOR, false>);
    def(b.integer, "__ror__", builtin_arith<OpCode::BOR, true>);
    def(b.integer, "__xor__", builtin_arith<OpCode::BXOR, false>);
    def(b.integer, "__rxor__", builtin_arith<OpCode::BXOR, true>);
    def(b.set, "__init__", set_init);
    def(b.dict, "copy", dict_copy);
    def(b.dict, "clear", dict_clear);
    {
        StaticMethod* fromkeys = alloc<StaticMethod>();
        Native* native         = new_native("fromkeys", dict_fromkeys);
        native->owner          = "dict";
        fromkeys->fn           = obj(native);
        b.dict->dict.set(str("fromkeys"), obj(fromkeys));
    }

    def(b.set, "add", set_add);
    def(b.set, "remove", set_remove);
    def(b.set, "discard", set_discard);
    def(b.set, "pop", set_pop);
    def(b.set, "clear", set_clear);
    def(b.set, "copy", set_copy);
    def(b.set, "update", set_update);
    def(b.set, "intersection_update", set_intersection_update);
    def(b.set, "difference_update", set_difference_update);
    def(b.set, "symmetric_difference_update", set_symmetric_difference_update);
    def(b.set, "union", set_union);
    def(b.set, "intersection", set_intersection);
    def(b.set, "difference", set_difference);
    def(b.set, "symmetric_difference", set_symmetric_difference);
    def(b.set, "issubset", set_issubset);
    def(b.set, "issuperset", set_issuperset);
    def(b.set, "isdisjoint", set_isdisjoint);
    // frozenset: the methods that do not change the set
    for (const char* name: {"copy", "union", "intersection", "difference", "symmetric_difference",
                            "issubset", "issuperset", "isdisjoint"}) {
        if (TValue* found = b.set->dict.find(str(name))) {
            // a native of its own: named frozenset.copy in the errors and the reprs
            Native* method = found->as<Native>();
            def(b.frozenset, name, method->fn, method->keywords);
        }
    }

    def(b.integer, "bit_length", int_bit_length);
    def(b.integer, "bit_count", int_bit_count);
    def(b.integer, "conjugate", int_self);
    def(b.integer, "as_integer_ratio", int_as_integer_ratio);
    def(b.integer, "is_integer", int_is_integer);
    def(b.integer, "to_bytes", int_to_bytes, "length= byteorder=| signed");
    def(b.floating, "conjugate", float_self);
    def(b.floating, "as_integer_ratio", float_as_integer_ratio);
    def(b.floating, "hex", float_hex);
    // the read only attributes of the numbers: int.real, float.imag
    auto def_getter = [&](Class* cls, const char* name, NativeFn fn) {
        Native* native = new_native(name, fn);
        native->owner  = cls->name;
        Property* prop = alloc<Property>();
        prop->fget     = obj(native);
        prop->fset     = TValue::none();
        prop->fdel     = TValue::none();
        cls->dict.set(str(name), obj(prop));
    };
    def_getter(b.integer, "real", int_self);
    def_getter(b.integer, "numerator", int_self);
    def_getter(b.integer, "imag", int_zero);
    def_getter(b.integer, "denominator", int_one);
    def_getter(b.floating, "real", float_self);
    def_getter(b.floating, "imag", float_zero);
    // the attributes of the exceptions, not in their __dict__ (python's getset descriptors)
    auto def_getset = [&](Class* cls, const char* name, NativeFn get, NativeFn set, std::string const& no_delete) {
        def_getter(cls, name, get);
        Property* prop = cls->dict.find_str(intern(name))->as<Property>();
        prop->fset     = obj(new_native(name, set));
        prop->fdel     = obj(new_native(name, exc_no_delete, str(no_delete)));
    };
    def_getset(b.BaseException, "args", exc_get_args, exc_set_args, "args may not be deleted");
    def_getset(b.BaseException, "__traceback__", exc_get_traceback, exc_set_traceback,
               "__traceback__ may not be deleted");
    def_getset(b.BaseException, "__context__", exc_get_context, exc_set_context,
               "__context__ may not be deleted");
    def_getset(b.BaseException, "__cause__", exc_get_cause, exc_set_cause, "__cause__ may not be deleted");
    def_getset(b.BaseException, "__suppress_context__", exc_get_suppress_context,
               exc_set_suppress_context, "can't delete numeric/char attribute");
    def_getter(b.traceback, "tb_next", tb_next);
    def_getter(b.traceback, "tb_frame", tb_frame);
    def_getter(b.traceback, "tb_lineno", tb_lineno);
    def_getter(b.traceback, "tb_lasti", tb_lasti);
    def_getter(b.code, "co_name", code_name);
    def_getter(b.code, "co_qualname", code_qualname);
    def_getter(b.code, "co_filename", code_filename);
    def_getter(b.code, "co_firstlineno", code_firstlineno);
    def_getter(b.code, "co_flags", code_flags);
    def_getter(b.code, "co_argcount", code_argcount);
    def_getter(b.code, "co_posonlyargcount", code_posonlyargcount);
    def_getter(b.code, "co_kwonlyargcount", code_kwonlyargcount);
    def_getter(b.code, "co_varnames", code_varnames);
    def_getter(b.code, "co_nlocals", code_nlocals);
    def_getter(b.code, "co_freevars", code_freevars);
    auto def_readonly = [&](Class* cls, const char* name, NativeFn fn) {
        def_getter(cls, name, fn);
        std::string message = std::string(name) == "__name__"
                                  ? "readonly attribute"
                                  : "attribute '" + std::string(name) + "' of 'typing." + cls->name +
                                        "' objects is not writable";
        Property* prop = cls->dict.find_str(intern(name))->as<Property>();
        prop->fset     = obj(new_native(name, readonly_attribute, str(message)));
        prop->fdel     = prop->fset;
    };
    def_readonly(b.typealias, "__name__", typealias_name);
    def_readonly(b.typealias, "__type_params__", typealias_params);
    def_readonly(b.typealias, "__value__", typealias_value);
    def(b.typealias, "__repr__", typealias_repr);
    for (Class* cls: {b.typevar, b.typevartuple, b.paramspec}) {
        def_readonly(cls, "__name__", typevar_name);
        def(cls, "__repr__", typevar_repr);
    }
    for (Class* cls: {b.typevar, b.paramspec}) {
        def_readonly(cls, "__bound__", typevar_bound);
        def_readonly(cls, "__covariant__", typevar_covariant);
        def_readonly(cls, "__contravariant__", typevar_contravariant);
        def_readonly(cls, "__infer_variance__", typevar_infer_variance);
    }
    def_readonly(b.typevar, "__constraints__", typevar_constraints);
    b.typevar->ctor               = ctor_typevar;
    b.typevar->ctor_keywords      = "TypeVar: bound covariant contravariant infer_variance";
    b.paramspec->ctor             = ctor_paramspec;
    b.paramspec->ctor_keywords    = "ParamSpec: bound covariant contravariant infer_variance";
    b.typevartuple->ctor          = ctor_typevartuple;
    b.typevartuple->ctor_keywords = nullptr;
    def(b.typevar, "__typing_subst__", typevar_subst);
    def(b.paramspec, "__typing_subst__", paramspec_subst);
    def(b.paramspec, "__typing_prepare_subst__", paramspec_prepare_subst);
    def(b.typevartuple, "__typing_subst__", typevartuple_subst);
    def(b.typevartuple, "__typing_prepare_subst__", typevartuple_prepare_subst);
    def(b.typevartuple, "__iter__", typevartuple_iter);
    for (Class* cls: {b.typevar, b.typevartuple, b.paramspec}) {
        def(cls, "__mro_entries__", typevar_mro_entries);
    }
    def_getter(b.paramspec, "args", paramspec_args);
    def_getter(b.paramspec, "kwargs", paramspec_kwargs);
    for (Class* cls: {b.paramspecargs, b.paramspeckwargs}) {
        cls->ctor = ctor_paramspecargs;
        def_getter(cls, "__origin__", paramspecpart_origin);
        def(cls, "__repr__", paramspecpart_repr);
        def(cls, "__eq__", paramspecpart_eq);
        def(cls, "__hash__", paramspecpart_hash);
    }
    // generic aliases and unions
    auto def_alias_attr = [&](Class* cls, const char* name, NativeFn fn) {
        def_getter(cls, name, fn);
        Property* prop = cls->dict.find_str(intern(name))->as<Property>();
        prop->fset     = obj(new_native(name, readonly_attribute, str("readonly attribute")));
        prop->fdel     = prop->fset;
    };
    def_alias_attr(b.genericalias, "__origin__", genericalias_origin);
    def_alias_attr(b.genericalias, "__args__", genericalias_args);
    def_alias_attr(b.genericalias, "__parameters__", genericalias_parameters);
    def(b.genericalias, "__repr__", genericalias_repr);
    def(b.genericalias, "__eq__", genericalias_eq);
    def(b.genericalias, "__hash__", genericalias_hash);
    def(b.genericalias, "__call__", genericalias_call, "*");
    def(b.genericalias, "__getitem__", genericalias_getitem);
    def(b.genericalias, "__mro_entries__", genericalias_mro_entries);
    def(b.genericalias, "__iter__", genericalias_iter);
    def(b.genericalias, "__reduce__", genericalias_reduce);
    def_alias_attr(b.genericalias, "__unpacked__", genericalias_unpacked);
    def_alias_attr(b.genericalias, "__typing_unpacked_tuple_args__", genericalias_unpacked_tuple_args);
    def_alias_attr(b.uniontype, "__args__", uniontype_args);
    def_alias_attr(b.uniontype, "__parameters__", uniontype_parameters);
    def(b.uniontype, "__repr__", union_repr);
    def(b.uniontype, "__eq__", union_eq);
    def(b.uniontype, "__hash__", union_hash);
    def(b.uniontype, "__getitem__", union_getitem);
    for (Class* cls: {b.genericalias, b.uniontype, b.typealias, b.typevar, b.paramspec, b.typevartuple}) {
        def(cls, "__or__", alias_or_left);
        def(cls, "__ror__", alias_or_right);
    }
    def(b.typealias, "__getitem__", typealias_getitem);
    auto def_classmethod = [&](Class* cls, const char* name, NativeFn fn, const char* keywords) {
        Native* native   = new_native(name, fn);
        native->owner    = cls->name;
        native->keywords    = keywords;
        native->class_first = true;
        ClassMethod* method = alloc<ClassMethod>();
        method->fn          = obj(native);
        cls->dict.set(str(name), obj(method));
    };
    def_classmethod(b.integer, "from_bytes", int_from_bytes, "bytes byteorder=| signed");
    def_classmethod(b.floating, "fromhex", float_fromhex, nullptr);
    for (Class* cls: {b.list, b.dict, b.tuple, b.set, b.frozenset, b.enumerate}) {
        def_classmethod(cls, "__class_getitem__", class_getitem, nullptr);
    }
    def_classmethod(b.generic, "__class_getitem__", generic_class_getitem, nullptr);
    def_classmethod(b.generic, "__init_subclass__", generic_init_subclass, "*");

    def(b.complex, "conjugate", complex_conjugate);

    // the methods of bytes, bytearray and memoryview (bytes.cpp)
    init_bytes();
    def(b.floating, "is_integer", float_is_integer);

    def(b.range, "index", [](VM& vm, TValue bound, CallArgs const& args) { return range_search(vm, bound, args, false); });
    def(b.range, "count", [](VM& vm, TValue bound, CallArgs const& args) { return range_search(vm, bound, args, true); });

    def(b.generator, "send", generator_send);
    def(b.generator, "close", generator_close);
    def(b.generator, "throw", generator_throw);
    def(b.generator, "__next__", generator_next);
    def(b.generator, "__iter__", iter_self);

    def(b.coroutine, "send", generator_send);
    def(b.coroutine, "throw", generator_throw);
    def(b.coroutine, "close", generator_close);
    def(b.coroutine, "__await__", coroutine_await);
    def(b.async_generator, "__aiter__", iter_self);
    def(b.async_generator, "__anext__", agen_anext);
    def(b.async_generator, "asend", agen_asend);
    def(b.async_generator, "athrow", agen_athrow);
    def(b.async_generator, "aclose", agen_aclose);
    for (Class* cls: {b.coroutine_wrapper, b.async_generator_asend, b.async_generator_athrow, b.anext_awaitable}) {
        def(cls, "__await__", iter_self);
        def(cls, "__iter__", iter_self);
        def(cls, "__next__", awaitable_next);
        def(cls, "send", awaitable_send_method);
        def(cls, "throw", awaitable_throw);
        def(cls, "close", awaitable_close);
    }
    for (Class* cls: {b.coroutine, b.coroutine_wrapper, b.async_generator, b.async_generator_asend,
                      b.async_generator_athrow, b.anext_awaitable}) {
        cls->ctor = ctor_no_instances;
    }
    // the builtin iterators: __length_hint__ when the count is known (not zip, map, filter,
    // enumerate, iter(f, sentinel))
    for (Class* cls: {b.iterator, b.list_iterator, b.tuple_iterator, b.str_iterator, b.str_ascii_iterator,
                      b.bytes_iterator, b.bytearray_iterator, b.memory_iterator, b.dict_keyiterator,
                      b.dict_valueiterator, b.dict_itemiterator,
                      b.dict_reversekeyiterator, b.dict_reversevalueiterator, b.dict_reverseitemiterator,
                      b.set_iterator, b.range_iterator, b.longrange_iterator, b.list_reverseiterator,
                      b.callable_iterator, b.reversed, b.enumerate, b.zip, b.map, b.filter}) {
        def(cls, "__iter__", iter_self);
        def(cls, "__next__", generator_next);
        if (cls->ctor == nullptr) {
            cls->ctor = ctor_no_instances;
        }
        bool hint = cls != b.callable_iterator && cls != b.enumerate && cls != b.zip && cls != b.map &&
                    cls != b.filter && cls != b.memory_iterator;
        if (hint) {
            def(cls, "__length_hint__", iterator_length_hint);
        }
    }

    def(b.property, "getter", property_getter);
    def(b.property, "setter", property_setter);
    def(b.property, "deleter", property_deleter);

    // the builtin types have no docstring here: their __doc__ is None (python: their docstring),
    // for the class and its instances
#define X(name)                                                                                    \
    if (b.name != nullptr && b.name->dict.find_str(intern("__doc__")) == nullptr) {                 \
        b.name->dict.set(str("__doc__"), TValue::none());                                          \
    }
    RVM_BUILTIN_TYPES(X)
#undef X

    // the builtins the lowering calls (ANF::builtin_call): __builtin_len is len, whatever the
    // program names len
    for (const char* name: {"getattr", "setattr", "delattr", "getitem", "setitem", "delitem", "slice", "iter", "aiter", "len",
                            "list", "set", "hasattr", "isinstance", "AssertionError"}) {
        TValue* value = builtins->table.find(str(name));
        if (value != nullptr) {
            builtins->table.set(str(std::string("__builtin_") + name), *value);
        }
    }
}

}  // namespace rvm
}  // namespace lython
