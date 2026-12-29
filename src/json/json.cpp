#include "json/json.h"
#include "json/parser.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__EMSCRIPTEN__)
#    include <emscripten/stack.h>
#elif defined(__linux__)
#    include <pthread.h>
#endif

namespace lython {
namespace json {

// what is kept for the frames of the parser and of the error handling
static constexpr std::size_t stack_margin = 256 * 1024;

bool stack_exhausted() {
    // the lowest usable address of the thread's stack (it grows down), 0 when unknown
    static thread_local std::uintptr_t low = []() -> std::uintptr_t {
#if defined(__EMSCRIPTEN__)
        return reinterpret_cast<std::uintptr_t>(emscripten_stack_get_end());
#elif defined(__linux__)
        std::uintptr_t result = 0;
        pthread_attr_t attr;
        if (pthread_getattr_np(pthread_self(), &attr) == 0) {
            void*       addr = nullptr;
            std::size_t size = 0;
            if (pthread_attr_getstack(&attr, &addr, &size) == 0) {
                result = reinterpret_cast<std::uintptr_t>(addr);
            }
            pthread_attr_destroy(&attr);
        }
        return result;
#else
        return 0;
#endif
    }();
    if (low == 0) {
        return false;
    }
    // the frame address is on the real stack (under ASan the locals may live on a fake stack)
#if defined(__EMSCRIPTEN__)
    std::uintptr_t here = static_cast<std::uintptr_t>(emscripten_stack_get_current());
#elif defined(__GNUC__) || defined(__clang__)
    std::uintptr_t here = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
#else
    char           marker = 0;
    std::uintptr_t here   = reinterpret_cast<std::uintptr_t>(&marker);
#endif
    return here < low + stack_margin;
}

namespace {

const char hex_digits[] = "0123456789abcdef";

void append_u(std::string& out, uint32_t unit) {
    char buf[6] = {'\\', 'u', hex_digits[(unit >> 12) & 0xF], hex_digits[(unit >> 8) & 0xF],
                   hex_digits[(unit >> 4) & 0xF], hex_digits[unit & 0xF]};
    out.append(buf, 6);
}

void append_utf8(std::string& out, uint32_t cp) {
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
}

// the code point at text[i] (UTF-8, surrogates allowed), `size` its bytes
uint32_t decode_utf8(std::string_view text, std::size_t i, std::size_t& size) {
    unsigned char c = (unsigned char)text[i];
    int           n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
    if (i + n > text.size()) {
        n = 1;
    }
    size = std::size_t(n);
    if (n == 1) {
        return c;
    }
    uint32_t cp = c & (0x7F >> n);
    for (int k = 1; k < n; k++) {
        cp = (cp << 6) | ((unsigned char)text[i + k] & 0x3F);
    }
    return cp;
}

const char* short_escape(unsigned char c) {
    switch (c) {
    case '"': return "\\\"";
    case '\\': return "\\\\";
    case '\n': return "\\n";
    case '\r': return "\\r";
    case '\t': return "\\t";
    case '\b': return "\\b";
    case '\f': return "\\f";
    default: return nullptr;
    }
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

}  // namespace

ParseError::ParseError(Error err): std::runtime_error(err.message), error(std::move(err)) {}

// Strings
// -------

void encode_string(std::string& out, std::string_view text, bool ensure_ascii) {
    out += '"';
    std::size_t i = 0;
    while (i < text.size()) {
        // the run of characters written as they are
        std::size_t start = i;
        while (i < text.size()) {
            unsigned char c = (unsigned char)text[i];
            if (c < 0x20 || c == '"' || c == '\\' || (ensure_ascii && c >= 0x7F)) {
                break;
            }
            i += 1;
        }
        out.append(text.data() + start, i - start);
        if (i >= text.size()) {
            break;
        }
        unsigned char c = (unsigned char)text[i];
        if (const char* esc = short_escape(c)) {
            out += esc;
            i += 1;
        } else if (c < 0x80) {
            append_u(out, c);  // a control character or DEL (ensure_ascii)
            i += 1;
        } else {
            std::size_t size = 0;
            uint32_t    cp   = decode_utf8(text, i, size);
            i += size;
            if (cp >= 0x10000) {
                cp -= 0x10000;
                append_u(out, 0xD800 | ((cp >> 10) & 0x3FF));
                append_u(out, 0xDC00 | (cp & 0x3FF));
            } else {
                append_u(out, cp);
            }
        }
    }
    out += '"';
}

std::string encode_string(std::string_view text, bool ensure_ascii) {
    std::string out;
    out.reserve(text.size() + 2);
    encode_string(out, text, ensure_ascii);
    return out;
}

bool scan_string(std::string_view doc, std::size_t begin, bool strict, std::string& out, std::size_t& end,
                 Error& err) {
    auto fail = [&](const char* message, std::size_t pos) {
        err.message   = message;
        err.pos       = pos;
        err.recursion = false;
        return false;
    };
    // a \uXXXX escape at pos (the 'u'): 4 hex digits and one more character
    auto unicode_escape = [&](std::size_t pos, uint32_t& unit) {
        if (pos + 5 >= doc.size()) {
            return false;
        }
        unit = 0;
        for (std::size_t k = 1; k <= 4; k++) {
            int v = hex_value(doc[pos + k]);
            if (v < 0) {
                return false;
            }
            unit = (unit << 4) | uint32_t(v);
        }
        return true;
    };

    std::size_t i = begin;
    for (;;) {
        std::size_t start = i;
        while (i < doc.size()) {
            unsigned char c = (unsigned char)doc[i];
            if (c == '"' || c == '\\' || (c < 0x20 && strict)) {
                break;
            }
            i += 1;
        }
        out.append(doc.data() + start, i - start);
        if (i >= doc.size()) {
            return fail("Unterminated string starting at", begin - 1);
        }
        char c = doc[i];
        if (c == '"') {
            end = i + 1;
            return true;
        }
        if (c != '\\') {
            return fail("Invalid control character at", i);
        }
        // an escape
        if (i + 1 >= doc.size()) {
            return fail("Unterminated string starting at", begin - 1);
        }
        char e = doc[i + 1];
        if (e != 'u') {
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            default: return fail("Invalid \\escape", i);
            }
            i += 2;
            continue;
        }
        uint32_t unit = 0;
        if (!unicode_escape(i + 1, unit)) {
            return fail("Invalid \\uXXXX escape", i + 1);
        }
        i += 6;
        // a surrogate pair
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 1 < doc.size() && doc[i] == '\\' && doc[i + 1] == 'u') {
            uint32_t low = 0;
            if (!unicode_escape(i + 1, low)) {
                return fail("Invalid \\uXXXX escape", i + 1);
            }
            if (low >= 0xDC00 && low <= 0xDFFF) {
                unit = 0x10000 + (((unit - 0xD800) << 10) | (low - 0xDC00));
                i += 6;
            }
        }
        append_utf8(out, unit);
    }
}

std::size_t skip_whitespace(std::string_view doc, std::size_t pos) {
    while (pos < doc.size()) {
        char c = doc[pos];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        pos += 1;
    }
    return pos;
}

// Numbers
// -------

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
    // the shortest digits that round trip: [-]d.dddde[+-]xx
    char        buf[64];
    auto        result = std::to_chars(buf, buf + sizeof(buf), d, std::chars_format::scientific);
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
    if (exponent >= -4 && exponent < 16) {
        int n = int(digits.size());
        if (exponent >= 0) {
            std::string ipart = digits.substr(0, std::min(n, exponent + 1));
            while (int(ipart.size()) < exponent + 1) {
                ipart += '0';
            }
            out = ipart + "." + (n > exponent + 1 ? digits.substr(exponent + 1) : "0");
        } else {
            out = "0." + std::string(-exponent - 1, '0') + digits;
        }
    } else {
        out = digits.substr(0, 1);
        if (digits.size() > 1) {
            out += "." + digits.substr(1);
        }
        char ebuf[16];
        std::snprintf(ebuf, sizeof(ebuf), "e%c%02d", exponent < 0 ? '-' : '+', std::abs(exponent));
        out += ebuf;
    }
    return negative ? "-" + out : out;
}

bool float_text(double value, bool allow_nan, std::string& out) {
    if (std::isfinite(value)) {
        out = float_repr(value);
        return true;
    }
    if (!allow_nan) {
        return false;
    }
    out = std::isnan(value) ? "NaN" : value > 0 ? "Infinity" : "-Infinity";
    return true;
}

// Layout
// ------

Format Format::indented(std::string indent) {
    Format f;
    f.pretty         = true;
    f.indent         = std::move(indent);
    f.item_separator = ",";
    return f;
}

Format Format::compact() {
    Format f;
    f.item_separator = ",";
    f.key_separator  = ":";
    return f;
}

void Writer::newline() {
    if (format.pretty) {
        out += '\n';
        for (std::size_t i = 0; i < first_.size(); i++) {
            out += format.indent;
        }
    }
}

void Writer::begin(char open) {
    out += open;
    first_.push_back(true);
    newline();
}

void Writer::end(char close) {
    first_.pop_back();
    newline();
    out += close;
}

void Writer::item() {
    if (first_.back()) {
        first_.back() = false;
        return;
    }
    out += format.item_separator;
    newline();
}

void Writer::key(std::string_view text) {
    item();
    encode_string(out, text, format.ensure_ascii);
    out += format.key_separator;
}

void Writer::key_raw(std::string_view text) {
    item();
    out += text;
    out += format.key_separator;
}

bool Writer::real(double value) {
    std::string text;
    if (!float_text(value, format.allow_nan, text)) {
        return false;
    }
    out += text;
    return true;
}

// Document
// --------

Value const* Value::find(std::string_view key) const {
    if (!is_object()) {
        return nullptr;
    }
    Object const& members = as_object();
    for (auto it = members.rbegin(); it != members.rend(); ++it) {
        if (it->first == key) {
            return &it->second;
        }
    }
    return nullptr;
}

Array Value::members(std::string_view key) const {
    Array found;
    if (!is_object()) {
        return found;
    }
    for (auto const& member: as_object()) {
        if (member.first == key) {
            found.emplace_back(member.second);
        }
    }
    return found;
}

namespace {

struct DocumentBuilder {
    struct Guard {};

    std::vector<Value>       values;
    std::vector<std::string> keys;

    void null() { values.emplace_back(nullptr); }
    void boolean(bool v) { values.emplace_back(v); }
    void number(std::string_view text, bool is_float) {
        std::string t(text);
        if (!is_float) {
            int64_t v      = 0;
            auto    result = std::from_chars(t.data(), t.data() + t.size(), v);
            if (result.ec == std::errc()) {
                values.emplace_back(v);
                return;
            }
        }
        values.emplace_back(std::strtod(t.c_str(), nullptr));
    }
    void constant(std::string_view name) {
        double inf = HUGE_VAL;
        values.emplace_back(name == "NaN" ? std::nan("") : name == "Infinity" ? inf : -inf);
    }
    void        string(std::string&& text) { values.emplace_back(std::move(text)); }
    void        key(std::string&& text) { keys.push_back(std::move(text)); }
    std::size_t begin_array() { return values.size(); }
    void        end_array(std::size_t mark) {
        Array items(std::make_move_iterator(values.begin() + mark), std::make_move_iterator(values.end()));
        values.resize(mark);
        values.emplace_back(std::move(items));
    }
    std::size_t begin_object() { return values.size(); }
    void        end_object(std::size_t mark) {
        std::size_t n = values.size() - mark;
        Object      members;
        members.reserve(n);
        std::size_t k0 = keys.size() - n;
        for (std::size_t i = 0; i < n; i++) {
            members.emplace_back(std::move(keys[k0 + i]), std::move(values[mark + i]));
        }
        keys.resize(k0);
        values.resize(mark);
        values.emplace_back(std::move(members));
    }
    Guard enter(bool) { return Guard(); }
};

ParseError located(Error err, std::string_view text) {
    std::size_t pos     = std::min(err.pos, text.size());
    std::size_t newline = text.substr(0, pos).rfind('\n');
    ParseError  out(std::move(err));
    out.lineno = 1 + std::size_t(std::count(text.begin(), text.begin() + pos, '\n'));
    out.colno  = newline == std::string_view::npos ? pos + 1 : pos - newline;
    return out;
}

void dump_value(Writer& w, Value const& value) {
    switch (value.data.index()) {
    case 0: w.null(); break;
    case 1: w.boolean(value.as_bool()); break;
    case 2: w.raw(std::to_string(value.as_int())); break;
    case 3: {
        if (!w.real(std::get<double>(value.data))) {
            throw std::invalid_argument("Out of range float values are not JSON compliant: " +
                                        float_repr(std::get<double>(value.data)));
        }
        break;
    }
    case 4: w.string(value.as_string()); break;
    case 5: {
        Array const& items = value.as_array();
        if (items.empty()) {
            w.empty('[');
            break;
        }
        w.begin('[');
        for (Value const& item: items) {
            w.item();
            dump_value(w, item);
        }
        w.end(']');
        break;
    }
    case 6: {
        Object const& members = value.as_object();
        if (members.empty()) {
            w.empty('{');
            break;
        }
        std::vector<std::pair<std::string, Value> const*> order;
        for (auto const& member: members) {
            order.push_back(&member);
        }
        if (w.format.sort_keys) {
            std::stable_sort(order.begin(), order.end(), [](auto a, auto b) { return a->first < b->first; });
        }
        w.begin('{');
        for (auto const* member: order) {
            w.key(member->first);
            dump_value(w, member->second);
        }
        w.end('}');
        break;
    }
    }
}

}  // namespace

Value parse(std::string_view text, bool strict) {
    DocumentBuilder         builder;
    Parser<DocumentBuilder> parser(builder, text, strict, 10000);
    Error                   err;
    std::size_t             pos = skip_whitespace(text, 0);
    std::size_t             end = 0;
    switch (parser.scan(pos, end, err)) {
    case ScanResult::NoValue: err.message = "Expecting value"; throw located(err, text);
    case ScanResult::Failed: throw located(err, text);
    case ScanResult::Ok: break;
    }
    end = skip_whitespace(text, end);
    if (end != text.size()) {
        throw located(Error{"Extra data", end}, text);
    }
    return std::move(builder.values.back());
}

std::string dump(Value const& value, Format const& format) {
    Writer w(format);
    dump_value(w, value);
    return std::move(w.out);
}

}  // namespace json
}  // namespace lython
