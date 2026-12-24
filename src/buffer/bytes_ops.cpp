#include "buffer/bytes_ops.h"

#include <algorithm>
#include <cstring>

namespace lython {
namespace buffer {
namespace ops {

namespace {

bool is_lower(char c) { return c >= 'a' && c <= 'z'; }
bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }
bool is_alpha(char c) { return is_lower(c) || is_upper(c); }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
char to_upper(char c) { return is_lower(c) ? char(c - 'a' + 'A') : c; }
char to_lower(char c) { return is_upper(c) ? char(c - 'A' + 'a') : c; }

// the position of sub in s[start:end] (adjusted), -1 when not found
int64_t find_in(Bytes s, Bytes sub, int64_t start, int64_t end, bool reverse) {
    adjust_indices(int64_t(s.size()), start, end);
    if (end - start < int64_t(sub.size())) {
        return -1;
    }
    Bytes       window = s.substr(std::size_t(start), std::size_t(end - start));
    std::size_t pos    = reverse ? window.rfind(sub) : window.find(sub);
    return pos == Bytes::npos ? -1 : start + int64_t(pos);
}

template <typename Pred>
bool all_of(Bytes s, Pred pred) {
    if (s.empty()) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), pred);
}

std::string pad(Bytes s, int64_t left, int64_t right, char fill) {
    std::string out;
    out.reserve(s.size() + std::size_t(std::max<int64_t>(left, 0) + std::max<int64_t>(right, 0)));
    out.append(std::size_t(std::max<int64_t>(left, 0)), fill);
    out.append(s);
    out.append(std::size_t(std::max<int64_t>(right, 0)), fill);
    return out;
}

void check_separator(Bytes sep) {
    if (sep.empty()) {
        raise(ErrorKind::ValueError, "empty separator");
    }
}

}  // namespace

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\x0b' || c == '\x0c';
}

// Search
// ------

int64_t find(Bytes s, Bytes sub, int64_t start, int64_t end) { return find_in(s, sub, start, end, false); }

int64_t rfind(Bytes s, Bytes sub, int64_t start, int64_t end) { return find_in(s, sub, start, end, true); }

int64_t count(Bytes s, Bytes sub, int64_t start, int64_t end) {
    adjust_indices(int64_t(s.size()), start, end);
    if (end - start < 0) {
        return 0;
    }
    if (sub.empty()) {
        return end - start + 1;
    }
    Bytes   window = s.substr(std::size_t(start), std::size_t(end - start));
    int64_t n      = 0;
    for (std::size_t pos = window.find(sub); pos != Bytes::npos; pos = window.find(sub, pos + sub.size())) {
        n += 1;
    }
    return n;
}

static bool tailmatch(Bytes s, Bytes sub, int64_t start, int64_t end, bool suffix) {
    int64_t len  = int64_t(s.size());
    int64_t slen = int64_t(sub.size());
    adjust_indices(len, start, end);
    if (!suffix) {
        if (start > len - slen) {
            return false;
        }
    } else {
        if (end - start < slen || start > len) {
            return false;
        }
        if (end - slen > start) {
            start = end - slen;
        }
    }
    if (end - start < slen) {
        return false;
    }
    return s.compare(std::size_t(start), std::size_t(slen), sub) == 0;
}

bool startswith(Bytes s, Bytes prefix, int64_t start, int64_t end) { return tailmatch(s, prefix, start, end, false); }

bool endswith(Bytes s, Bytes suffix, int64_t start, int64_t end) { return tailmatch(s, suffix, start, end, true); }

// Split / join
// ------------

std::vector<Bytes> split(Bytes s, Bytes const* sep, int64_t maxsplit) {
    std::vector<Bytes> out;
    int64_t            maxcount = maxsplit < 0 ? INT64_MAX : maxsplit;
    std::size_t        n        = s.size();
    std::size_t        i        = 0;
    if (sep == nullptr) {
        while (maxcount-- > 0) {
            while (i < n && is_space(s[i])) {
                i++;
            }
            if (i == n) {
                break;
            }
            std::size_t j = i;
            i++;
            while (i < n && !is_space(s[i])) {
                i++;
            }
            out.push_back(s.substr(j, i - j));
        }
        if (i < n) {
            while (i < n && is_space(s[i])) {
                i++;
            }
            if (i != n) {
                out.push_back(s.substr(i));
            }
        }
        return out;
    }
    check_separator(*sep);
    while (maxcount-- > 0) {
        std::size_t pos = s.find(*sep, i);
        if (pos == Bytes::npos) {
            break;
        }
        out.push_back(s.substr(i, pos - i));
        i = pos + sep->size();
    }
    out.push_back(s.substr(i));
    return out;
}

std::vector<Bytes> rsplit(Bytes s, Bytes const* sep, int64_t maxsplit) {
    std::vector<Bytes> out;
    int64_t            maxcount = maxsplit < 0 ? INT64_MAX : maxsplit;
    if (sep == nullptr) {
        int64_t i = int64_t(s.size()) - 1;
        while (maxcount-- > 0) {
            while (i >= 0 && is_space(s[std::size_t(i)])) {
                i--;
            }
            if (i < 0) {
                break;
            }
            int64_t j = i;
            i--;
            while (i >= 0 && !is_space(s[std::size_t(i)])) {
                i--;
            }
            out.push_back(s.substr(std::size_t(i + 1), std::size_t(j - i)));
        }
        if (i >= 0) {
            while (i >= 0 && is_space(s[std::size_t(i)])) {
                i--;
            }
            if (i >= 0) {
                out.push_back(s.substr(0, std::size_t(i + 1)));
            }
        }
        std::reverse(out.begin(), out.end());
        return out;
    }
    check_separator(*sep);
    std::size_t j = s.size();
    while (maxcount-- > 0) {
        if (j < sep->size()) {
            break;
        }
        std::size_t pos = s.substr(0, j).rfind(*sep);
        if (pos == Bytes::npos) {
            break;
        }
        out.push_back(s.substr(pos + sep->size(), j - pos - sep->size()));
        j = pos;
    }
    out.push_back(s.substr(0, j));
    std::reverse(out.begin(), out.end());
    return out;
}

std::vector<Bytes> splitlines(Bytes s, bool keepends) {
    std::vector<Bytes> out;
    std::size_t        n = s.size();
    std::size_t        i = 0;
    while (i < n) {
        std::size_t j = i;
        while (i < n && s[i] != '\n' && s[i] != '\r') {
            i++;
        }
        std::size_t eol = i;
        if (i < n) {
            if (s[i] == '\r' && i + 1 < n && s[i + 1] == '\n') {
                i += 2;
            } else {
                i += 1;
            }
            if (keepends) {
                eol = i;
            }
        }
        out.push_back(s.substr(j, eol - j));
    }
    return out;
}

std::array<Bytes, 3> partition(Bytes s, Bytes sep, bool& found) {
    check_separator(sep);
    std::size_t pos = s.find(sep);
    found           = pos != Bytes::npos;
    if (!found) {
        return {s, Bytes(), Bytes()};
    }
    return {s.substr(0, pos), s.substr(pos, sep.size()), s.substr(pos + sep.size())};
}

std::array<Bytes, 3> rpartition(Bytes s, Bytes sep, bool& found) {
    check_separator(sep);
    std::size_t pos = s.rfind(sep);
    found           = pos != Bytes::npos;
    if (!found) {
        return {Bytes(), Bytes(), s};
    }
    return {s.substr(0, pos), s.substr(pos, sep.size()), s.substr(pos + sep.size())};
}

std::string join(Bytes sep, std::vector<Bytes> const& parts) {
    std::size_t size = parts.empty() ? 0 : sep.size() * (parts.size() - 1);
    for (Bytes p: parts) {
        size += p.size();
    }
    std::string out;
    out.reserve(size);
    for (std::size_t k = 0; k < parts.size(); k++) {
        if (k > 0) {
            out.append(sep);
        }
        out.append(parts[k]);
    }
    return out;
}

// Transformations
// ---------------

std::string replace(Bytes s, Bytes old, Bytes rep, int64_t count) {
    if (count < 0) {
        count = INT64_MAX;
    }
    std::string out;
    if (old.empty()) {
        // the replacement goes before each byte and at the end, `count` times
        for (std::size_t i = 0; i <= s.size(); i++) {
            if (count > 0) {
                out.append(rep);
                count -= 1;
            }
            if (i < s.size()) {
                out += s[i];
            }
        }
        return out;
    }
    std::size_t start = 0;
    while (count > 0) {
        std::size_t pos = s.find(old, start);
        if (pos == Bytes::npos) {
            break;
        }
        out.append(s.substr(start, pos - start));
        out.append(rep);
        start = pos + old.size();
        count -= 1;
    }
    out.append(s.substr(start));
    return out;
}

static Bytes strip_impl(Bytes s, Bytes const* chars, bool left, bool right) {
    auto stripped = [&](char c) {
        return chars == nullptr ? is_space(c) : chars->find(c) != Bytes::npos;
    };
    std::size_t start = 0;
    std::size_t end   = s.size();
    if (left) {
        while (start < end && stripped(s[start])) {
            start++;
        }
    }
    if (right) {
        while (end > start && stripped(s[end - 1])) {
            end--;
        }
    }
    return s.substr(start, end - start);
}

Bytes strip(Bytes s, Bytes const* chars) { return strip_impl(s, chars, true, true); }
Bytes lstrip(Bytes s, Bytes const* chars) { return strip_impl(s, chars, true, false); }
Bytes rstrip(Bytes s, Bytes const* chars) { return strip_impl(s, chars, false, true); }

Bytes removeprefix(Bytes s, Bytes prefix) {
    if (s.substr(0, prefix.size()) == prefix) {
        s.remove_prefix(prefix.size());
    }
    return s;
}

Bytes removesuffix(Bytes s, Bytes suffix) {
    if (!suffix.empty() && s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix) {
        s.remove_suffix(suffix.size());
    }
    return s;
}

std::string upper(Bytes s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), to_upper);
    return out;
}

std::string lower(Bytes s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), to_lower);
    return out;
}

std::string swapcase(Bytes s) {
    std::string out(s);
    for (char& c: out) {
        c = is_upper(c) ? to_lower(c) : to_upper(c);
    }
    return out;
}

std::string capitalize(Bytes s) {
    std::string out(s);
    for (std::size_t i = 0; i < out.size(); i++) {
        out[i] = i == 0 ? to_upper(out[i]) : to_lower(out[i]);
    }
    return out;
}

std::string title(Bytes s) {
    std::string out(s);
    bool        previous_is_cased = false;
    for (char& c: out) {
        if (is_lower(c)) {
            if (!previous_is_cased) {
                c = to_upper(c);
            }
            previous_is_cased = true;
        } else if (is_upper(c)) {
            if (previous_is_cased) {
                c = to_lower(c);
            }
            previous_is_cased = true;
        } else {
            previous_is_cased = false;
        }
    }
    return out;
}

std::string center(Bytes s, int64_t width, char fill) {
    int64_t marg = width - int64_t(s.size());
    if (marg <= 0) {
        return std::string(s);
    }
    int64_t left = marg / 2 + (marg & width & 1);
    return pad(s, left, marg - left, fill);
}

std::string ljust(Bytes s, int64_t width, char fill) { return pad(s, 0, width - int64_t(s.size()), fill); }

std::string rjust(Bytes s, int64_t width, char fill) { return pad(s, width - int64_t(s.size()), 0, fill); }

std::string zfill(Bytes s, int64_t width) {
    int64_t fill = width - int64_t(s.size());
    if (fill <= 0) {
        return std::string(s);
    }
    std::string out = pad(s, fill, 0, '0');
    char        c   = out[std::size_t(fill)];
    if (c == '+' || c == '-') {
        out[0]                 = c;
        out[std::size_t(fill)] = '0';
    }
    return out;
}

std::string expandtabs(Bytes s, int64_t tabsize) {
    std::string out;
    int64_t     column = 0;
    for (char c: s) {
        if (c == '\t') {
            if (tabsize > 0) {
                int64_t incr = tabsize - (column % tabsize);
                column += incr;
                out.append(std::size_t(incr), ' ');
            }
        } else {
            column += 1;
            out += c;
            if (c == '\n' || c == '\r') {
                column = 0;
            }
        }
    }
    return out;
}

std::string repeat(Bytes s, int64_t n) {
    if (n <= 0 || s.empty()) {
        return std::string();
    }
    if (uint64_t(n) > uint64_t(INT64_MAX) / s.size()) {
        raise(ErrorKind::OverflowError, "repeated bytes are too long");
    }
    std::string out;
    out.reserve(s.size() * std::size_t(n));
    for (int64_t k = 0; k < n; k++) {
        out.append(s);
    }
    return out;
}

std::string translate(Bytes s, Bytes const* table, Bytes deletechars) {
    if (table != nullptr && table->size() != 256) {
        raise(ErrorKind::ValueError, "translation table must be 256 characters long");
    }
    bool deleted[256] = {};
    for (char c: deletechars) {
        deleted[uint8_t(c)] = true;
    }
    std::string out;
    out.reserve(s.size());
    for (char c: s) {
        if (deleted[uint8_t(c)]) {
            continue;
        }
        out += table != nullptr ? (*table)[uint8_t(c)] : c;
    }
    return out;
}

std::string maketrans(Bytes from, Bytes to) {
    if (from.size() != to.size()) {
        raise(ErrorKind::ValueError, "maketrans arguments must have same length");
    }
    std::string table(256, '\0');
    for (int k = 0; k < 256; k++) {
        table[std::size_t(k)] = char(k);
    }
    for (std::size_t k = 0; k < from.size(); k++) {
        table[uint8_t(from[k])] = to[k];
    }
    return table;
}

// Classification
// --------------

bool isalnum(Bytes s) { return all_of(s, [](char c) { return is_alpha(c) || is_digit(c); }); }
bool isalpha(Bytes s) { return all_of(s, is_alpha); }
bool isdigit(Bytes s) { return all_of(s, is_digit); }
bool isspace(Bytes s) { return all_of(s, is_space); }
bool isascii(Bytes s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return uint8_t(c) < 0x80; });
}

bool islower(Bytes s) {
    bool cased = false;
    for (char c: s) {
        if (is_upper(c)) {
            return false;
        }
        cased = cased || is_lower(c);
    }
    return cased;
}

bool isupper(Bytes s) {
    bool cased = false;
    for (char c: s) {
        if (is_lower(c)) {
            return false;
        }
        cased = cased || is_upper(c);
    }
    return cased;
}

bool istitle(Bytes s) {
    bool cased             = false;
    bool previous_is_cased = false;
    for (char c: s) {
        if (is_upper(c)) {
            if (previous_is_cased) {
                return false;
            }
            previous_is_cased = true;
            cased             = true;
        } else if (is_lower(c)) {
            if (!previous_is_cased) {
                return false;
            }
            previous_is_cased = true;
            cased             = true;
        } else {
            previous_is_cased = false;
        }
    }
    return cased;
}

// Text
// ----

std::string hex(Bytes s, std::string_view sep, int64_t bytes_per_sep) {
    static char const* digits = "0123456789abcdef";
    std::string        out;
    out.reserve(s.size() * 3);
    int64_t n     = int64_t(s.size());
    int64_t group = bytes_per_sep < 0 ? -bytes_per_sep : bytes_per_sep;
    for (int64_t i = 0; i < n; i++) {
        if (!sep.empty() && group > 0 && i > 0) {
            bool boundary = bytes_per_sep > 0 ? (n - i) % group == 0 : i % group == 0;
            if (boundary) {
                out.append(sep);
            }
        }
        uint8_t c = uint8_t(s[std::size_t(i)]);
        out += digits[c >> 4];
        out += digits[c & 0xF];
    }
    return out;
}

std::string fromhex(std::string_view text) {
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size();) {
        if (is_space(text[i])) {
            i += 1;
            continue;
        }
        int hi = digit(text[i]);
        int lo = i + 1 < text.size() ? digit(text[i + 1]) : -1;
        if (hi < 0 || lo < 0) {
            std::size_t pos = hi < 0 ? i : i + 1;
            raise(ErrorKind::ValueError,
                  "non-hexadecimal number found in fromhex() arg at position " + std::to_string(pos));
        }
        out += char(hi * 16 + lo);
        i += 2;
    }
    return out;
}

std::string repr(Bytes s, bool bytearray) {
    char quote = '\'';
    if (s.find('\'') != Bytes::npos && s.find('"') == Bytes::npos) {
        quote = '"';
    }
    std::string out = "b";
    out += quote;
    for (char ch: s) {
        uint8_t c = uint8_t(ch);
        if (c == uint8_t(quote) || c == '\\' || (bytearray && c == '\'')) {
            out += '\\';
            out += ch;
        } else if (c == '\t') {
            out += "\\t";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c < 0x20 || c >= 0x7f) {
            static char const* digits = "0123456789abcdef";
            out += "\\x";
            out += digits[c >> 4];
            out += digits[c & 0xF];
        } else {
            out += ch;
        }
    }
    out += quote;
    return out;
}

}  // namespace ops
}  // namespace buffer
}  // namespace lython
