#include "lexer/literals.h"
#include "dependencies/fmt.h"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>

namespace lython {

std::ostream& operator<<(std::ostream& out, _Ellipsis const& v) { return out << "..."; }

std::ostream& operator<<(std::ostream& out, Imaginary const& v) {
    // repr(2j) == '2j', repr(1.5j) == '1.5j', repr(1+2j) == '(1+2j)'
    auto number = [](float64 x) {
        String num = float_repr(x);
        if (num.size() > 2 && num.substr(num.size() - 2) == ".0") {
            num = num.substr(0, num.size() - 2);
        }
        return num;
    };
    if (v.real == 0 && !std::signbit(v.real)) {
        return out << number(v.imag) << "j";
    }
    String imag = number(v.imag);
    String sign = (imag[0] == '-' || imag[0] == '+') ? "" : "+";
    return out << "(" << number(v.real) << sign << imag << "j)";
}

std::ostream& operator<<(std::ostream& out, Bytes const& v) { return out << bytes_repr(v.data); }

Value make_bytes(String const& data) {
    register_value<Bytes>();
    Bytes value;
    value.data = data;
    return make_value<Bytes>(value);
}

Value make_bigint(BigInt const& value) {
    register_value<BigInt>();
    return make_value<BigInt>(value);
}

Value make_ellipsis() {
    register_value<_Ellipsis>();
    return make_value<_Ellipsis>();
}

Value make_complex(float64 real, float64 imag) {
    register_value<Imaginary>();
    Imaginary value;
    value.imag = imag;
    value.real = real;
    return make_value<Imaginary>(value);
}

Value make_imaginary(float64 imag) {
    register_value<Imaginary>();
    Imaginary value;
    value.imag = imag;
    return make_value<Imaginary>(value);
}

// Strings
// -------

static void push_utf8(String& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(char(cp));
    } else if (cp < 0x800) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(char(0xF0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    }
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool unescape_string(String const& raw, String& out, String& error) {
    out.clear();
    out.reserve(raw.size());

    std::size_t n = raw.size();
    for (std::size_t i = 0; i < n; i++) {
        char c = raw[i];
        if (c != '\\' || i + 1 >= n) {
            out.push_back(c);
            continue;
        }

        i += 1;
        char e = raw[i];
        switch (e) {
        case '\n': break;  // line continuation
        case '\\': out.push_back('\\'); break;
        case '\'': out.push_back('\''); break;
        case '"': out.push_back('"'); break;
        case 'a': out.push_back('\a'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'v': out.push_back('\v'); break;

        case 'x':
        case 'u':
        case 'U': {
            int      size = e == 'x' ? 2 : (e == 'u' ? 4 : 8);
            uint32_t cp   = 0;
            for (int k = 0; k < size; k++) {
                int d = i + 1 + k < n ? hex_digit(raw[i + 1 + k]) : -1;
                if (d < 0) {
                    error = fmtstr("truncated \\{}{} escape", e, String(size, 'X'));
                    return false;
                }
                cp = cp * 16 + uint32_t(d);
            }
            if (cp > 0x10FFFF) {
                error = "illegal Unicode character";
                return false;
            }
            i += size;
            push_utf8(out, cp);
            break;
        }

        case 'N': error = "\\N{...} escapes are not supported"; return false;

        default:
            // octal \ooo
            if (e >= '0' && e <= '7') {
                uint32_t cp = 0;
                int      k  = 0;
                while (k < 3 && i < n && raw[i] >= '0' && raw[i] <= '7') {
                    cp = cp * 8 + uint32_t(raw[i] - '0');
                    i += 1;
                    k += 1;
                }
                i -= 1;
                push_utf8(out, cp);
                break;
            }

            // unknown escapes are kept as is
            out.push_back('\\');
            out.push_back(e);
        }
    }
    return true;
}

bool unescape_bytes(String const& raw, String& out, String& error) {
    out.clear();
    out.reserve(raw.size());

    std::size_t n = raw.size();
    for (std::size_t i = 0; i < n; i++) {
        char c = raw[i];
        if ((unsigned char)(c) >= 0x80) {
            error = "bytes can only contain ASCII literal characters";
            return false;
        }
        if (c != '\\' || i + 1 >= n) {
            out.push_back(c);
            continue;
        }

        i += 1;
        char e = raw[i];
        switch (e) {
        case '\n': break;  // line continuation
        case '\\': out.push_back('\\'); break;
        case '\'': out.push_back('\''); break;
        case '"': out.push_back('"'); break;
        case 'a': out.push_back('\a'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'v': out.push_back('\v'); break;

        case 'x': {
            int hi = i + 1 < n ? hex_digit(raw[i + 1]) : -1;
            int lo = i + 2 < n ? hex_digit(raw[i + 2]) : -1;
            if (hi < 0 || lo < 0) {
                error = "truncated \\xXX escape";
                return false;
            }
            i += 2;
            out.push_back(char(hi * 16 + lo));
            break;
        }

        default:
            // octal \ooo, values above 0o377 wrap (python warns)
            if (e >= '0' && e <= '7') {
                uint32_t value = 0;
                int      k     = 0;
                while (k < 3 && i < n && raw[i] >= '0' && raw[i] <= '7') {
                    value = value * 8 + uint32_t(raw[i] - '0');
                    i += 1;
                    k += 1;
                }
                i -= 1;
                out.push_back(char(value & 0xFF));
                break;
            }

            // unknown escapes (including \u \U \N) are kept as is
            out.push_back('\\');
            out.push_back(e);
        }
    }
    return true;
}

String bytes_repr(String const& data) {
    static const char* hex = "0123456789abcdef";

    // like python: single quotes unless the data has a single quote and no double quote
    bool has_single = data.find('\'') != String::npos;
    bool has_double = data.find('"') != String::npos;
    char quote      = (has_single && !has_double) ? '"' : '\'';

    String out = "b";
    out.push_back(quote);
    for (char c: data) {
        unsigned char u = (unsigned char)(c);
        switch (c) {
        case '\\': out += "\\\\"; continue;
        case '\n': out += "\\n"; continue;
        case '\r': out += "\\r"; continue;
        case '\t': out += "\\t"; continue;
        default: break;
        }
        if (c == quote) {
            out.push_back('\\');
            out.push_back(c);
            continue;
        }
        if (u < 0x20 || u >= 0x7f) {
            out += "\\x";
            out.push_back(hex[u >> 4]);
            out.push_back(hex[u & 0xF]);
            continue;
        }
        out.push_back(c);
    }
    out.push_back(quote);
    return out;
}

String escape_string(String const& value, char quote, bool fstring) {
    static const char* hex = "0123456789abcdef";

    String out;
    out.reserve(value.size() + 2);

    for (char c: value) {
        unsigned char u = (unsigned char)(c);

        switch (c) {
        case '\\': out += "\\\\"; continue;
        case '\n': out += "\\n"; continue;
        case '\r': out += "\\r"; continue;
        case '\t': out += "\\t"; continue;
        default: break;
        }

        if (c == quote) {
            out.push_back('\\');
            out.push_back(c);
            continue;
        }

        if (fstring && (c == '{' || c == '}')) {
            out.push_back(c);
            out.push_back(c);
            continue;
        }

        // control characters, non ascii (utf-8) bytes are kept
        if (u < 0x20 || u == 0x7f) {
            out += "\\x";
            out.push_back(hex[u >> 4]);
            out.push_back(hex[u & 0xF]);
            continue;
        }

        out.push_back(c);
    }
    return out;
}

String quote_string(String const& value) {
    bool has_double = value.find('"') != String::npos;
    bool has_single = value.find('\'') != String::npos;

    char quote = (has_double && !has_single) ? '\'' : '"';

    String out;
    out.push_back(quote);
    out += escape_string(value, quote);
    out.push_back(quote);
    return out;
}

// Numbers
// -------

String strip_number_separators(String const& text) {
    String out;
    out.reserve(text.size());
    for (char c: text) {
        if (c != '_') {
            out.push_back(c);
        }
    }
    return out;
}

bool parse_int_literal(String const& text, Value& out, String& error) {
    String digits = strip_number_separators(text);
    int    base   = 10;

    if (digits.size() > 1 && digits[0] == '0') {
        char p = digits[1];
        if (p == 'x' || p == 'X') {
            base = 16;
        } else if (p == 'o' || p == 'O') {
            base = 8;
        } else if (p == 'b' || p == 'B') {
            base = 2;
        }

        if (base != 10) {
            digits = digits.substr(2);
        } else {
            // python does not allow leading zeros in decimal literals (except 0, 00, ...)
            for (char c: digits) {
                if (c != '0') {
                    error = "leading zeros in decimal integer literals are not permitted; use an 0o "
                            "prefix for octal integers";
                    return false;
                }
            }
        }
    }

    if (digits.empty()) {
        error = fmtstr("invalid integer literal `{}`", text);
        return false;
    }

    errno           = 0;
    char*  end      = nullptr;
    uint64 value    = std::strtoull(digits.c_str(), &end, base);
    bool   overflow = errno == ERANGE;

    if (end == nullptr || *end != '\0') {
        error = fmtstr("invalid integer literal `{}`", text);
        return false;
    }

    if (overflow) {
        // arbitrary precision
        BigInt big;
        if (!BigInt::parse(std::string_view(digits.data(), digits.size()), base, big)) {
            error = fmtstr("invalid integer literal `{}`", text);
            return false;
        }
        out = make_bigint(big);
        return true;
    }

    if (value <= uint64(std::numeric_limits<int32>::max())) {
        out = make_value<int32>(int32(value));
    } else if (value <= uint64(std::numeric_limits<int64>::max())) {
        out = make_value<int64>(int64(value));
    } else {
        out = make_value<uint64>(value);
    }
    return true;
}

bool parse_float_literal(String const& text, float64& out, String& error) {
    String digits = strip_number_separators(text);

    errno     = 0;
    char* end = nullptr;
    out       = std::strtod(digits.c_str(), &end);

    if (end == nullptr || *end != '\0' || digits.empty()) {
        error = fmtstr("invalid float literal `{}`", text);
        return false;
    }
    // overflow gives inf like python, underflow gives 0
    return true;
}

String float_repr(float64 value) {
    if (std::isnan(value)) {
        return "nan";
    }
    if (std::isinf(value)) {
        return value > 0 ? "inf" : "-inf";
    }

    // shortest round trip digits, in scientific notation: d.ddde[+-]xx
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::scientific);
    std::string sci(buffer, result.ptr);

    String sign;
    if (!sci.empty() && sci[0] == '-') {
        sign = "-";
        sci  = sci.substr(1);
    }

    auto        epos     = sci.find('e');
    std::string mantissa = sci.substr(0, epos);
    int         exponent = std::atoi(sci.c_str() + epos + 1);

    std::string digits;
    for (char c: mantissa) {
        if (c != '.') {
            digits.push_back(c);
        }
    }

    // python switches to the exponent notation when decpt <= -4 or decpt > 16
    int decpt = exponent + 1;

    std::string out;
    if (decpt <= -4 || decpt > 16) {
        out = digits.substr(0, 1);
        if (digits.size() > 1) {
            out += "." + digits.substr(1);
        }
        int aexp = exponent < 0 ? -exponent : exponent;
        out += exponent < 0 ? "e-" : "e+";
        if (aexp < 10) {
            out += "0";
        }
        out += std::to_string(aexp);
    } else if (decpt <= 0) {
        out = "0." + std::string(std::size_t(-decpt), '0') + digits;
    } else if (decpt >= int(digits.size())) {
        out = digits + std::string(std::size_t(decpt - int(digits.size())), '0') + ".0";
    } else {
        out = digits.substr(0, std::size_t(decpt)) + "." + digits.substr(std::size_t(decpt));
    }

    return sign + String(out.c_str());
}

}  // namespace lython
