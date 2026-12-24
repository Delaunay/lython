#include "utilities/unicode.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace lython {

namespace {

struct CodeRange {
    uint32_t lo;
    uint32_t hi;
};

struct CombiningRange {
    uint32_t lo;
    uint32_t hi;
    uint8_t  ccc;
};

struct Decomposition {
    uint32_t cp;
    uint16_t offset;
    uint8_t  size;
};

struct Composition {
    uint32_t first;
    uint32_t second;
    uint32_t composite;
};

#include "utilities/unicode_tables.inc"

template <typename T, std::size_t N>
T const* find_range(T const (&table)[N], uint32_t cp) {
    T const* end = table + N;
    T const* it  = std::upper_bound(
        table, end, cp, [](uint32_t value, T const& range) { return value < range.lo; });
    if (it == table) {
        return nullptr;
    }
    --it;
    return cp <= it->hi ? it : nullptr;
}

// Hangul syllables are composed / decomposed algorithmically
constexpr uint32_t SBase  = 0xAC00;
constexpr uint32_t LBase  = 0x1100;
constexpr uint32_t VBase  = 0x1161;
constexpr uint32_t TBase  = 0x11A7;
constexpr uint32_t LCount = 19;
constexpr uint32_t VCount = 21;
constexpr uint32_t TCount = 28;
constexpr uint32_t NCount = VCount * TCount;
constexpr uint32_t SCount = LCount * NCount;

uint8_t combining_class(uint32_t cp) {
    if (cp < 0x300) {
        return 0;
    }
    CombiningRange const* range = find_range(combining_ranges, cp);
    return range != nullptr ? range->ccc : 0;
}

void decompose(uint32_t cp, std::vector<uint32_t>& out) {
    if (cp >= SBase && cp < SBase + SCount) {
        uint32_t s = cp - SBase;
        out.push_back(LBase + s / NCount);
        out.push_back(VBase + (s % NCount) / TCount);
        if (s % TCount != 0) {
            out.push_back(TBase + s % TCount);
        }
        return;
    }
    if (cp >= 0x80) {
        Decomposition const* end = decompositions + sizeof(decompositions) / sizeof(decompositions[0]);
        Decomposition const* it  = std::lower_bound(
            decompositions, end, cp, [](Decomposition const& d, uint32_t value) { return d.cp < value; });
        if (it != end && it->cp == cp) {
            out.insert(out.end(), decomposition_data + it->offset, decomposition_data + it->offset + it->size);
            return;
        }
    }
    out.push_back(cp);
}

// primary composite of the pair or 0
uint32_t compose(uint32_t a, uint32_t b) {
    if (a >= LBase && a < LBase + LCount && b >= VBase && b < VBase + VCount) {
        return SBase + ((a - LBase) * VCount + (b - VBase)) * TCount;
    }
    if (a >= SBase && a < SBase + SCount && (a - SBase) % TCount == 0 && b > TBase &&
        b < TBase + TCount) {
        return a + (b - TBase);
    }
    Composition const* end = compositions + sizeof(compositions) / sizeof(compositions[0]);
    Composition const* it  = std::lower_bound(
        compositions, end, Composition{a, b, 0}, [](Composition const& x, Composition const& y) {
            return x.first < y.first || (x.first == y.first && x.second < y.second);
        });
    if (it != end && it->first == a && it->second == b) {
        return it->composite;
    }
    return 0;
}

}  // namespace

bool is_xid_start(uint32_t cp) {
    if (cp < 0x80) {
        return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
    }
    return find_range(xid_start_ranges, cp) != nullptr;
}

bool is_xid_continue(uint32_t cp) {
    if (cp < 0x80) {
        return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') ||
               cp == '_';
    }
    return find_range(xid_continue_ranges, cp) != nullptr;
}

bool is_printable(uint32_t cp) {
    if (cp < 0x80) {
        return cp >= 0x20 && cp < 0x7F;
    }
    return find_range(nonprintable_ranges, cp) == nullptr;
}

bool utf8_next(String const& text, std::size_t& i, uint32_t& cp) {
    unsigned char c = (unsigned char)text[i];
    int           n = 0;
    uint32_t      min = 0;
    if (c < 0x80) {
        cp = c;
        i += 1;
        return true;
    } else if ((c & 0xE0) == 0xC0) {
        n = 1, cp = c & 0x1F, min = 0x80;
    } else if ((c & 0xF0) == 0xE0) {
        n = 2, cp = c & 0x0F, min = 0x800;
    } else if ((c & 0xF8) == 0xF0) {
        n = 3, cp = c & 0x07, min = 0x10000;
    } else {
        cp = c;
        i += 1;
        return false;
    }
    if (i + n >= text.size()) {
        cp = c;
        i += 1;
        return false;
    }
    for (int k = 1; k <= n; k++) {
        unsigned char next = (unsigned char)text[i + k];
        if ((next & 0xC0) != 0x80) {
            cp = c;
            i += 1;
            return false;
        }
        cp = (cp << 6) | (next & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        cp = c;
        i += 1;
        return false;
    }
    i += n + 1;
    return true;
}

void utf8_push(String& out, uint32_t cp) {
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

String nfkc_identifier(String const& text) {
    bool ascii = std::all_of(text.begin(), text.end(), [](char c) { return (unsigned char)c < 0x80; });
    if (ascii) {
        return text;
    }

    // full compatibility decomposition
    std::vector<uint32_t> chars;
    for (std::size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        utf8_next(text, i, cp);
        decompose(cp, chars);
    }

    // canonical ordering: sort the runs of non starters by combining class (stable)
    for (std::size_t i = 1; i < chars.size(); i++) {
        uint8_t ccc = combining_class(chars[i]);
        if (ccc == 0) {
            continue;
        }
        std::size_t j = i;
        while (j > 0) {
            uint8_t prev = combining_class(chars[j - 1]);
            if (prev == 0 || prev <= ccc) {
                break;
            }
            std::swap(chars[j - 1], chars[j]);
            j--;
        }
    }

    // canonical composition
    if (!chars.empty()) {
        std::size_t starter    = 0;
        int         last_class = combining_class(chars[0]) == 0 ? 0 : 256;
        std::size_t size       = 1;
        for (std::size_t i = 1; i < chars.size(); i++) {
            uint32_t ch       = chars[i];
            int      ch_class = combining_class(ch);
            uint32_t composite = compose(chars[starter], ch);
            if (composite != 0 && (last_class < ch_class || last_class == 0)) {
                chars[starter] = composite;
                continue;
            }
            if (ch_class == 0) {
                starter = size;
            }
            last_class    = ch_class;
            chars[size++] = ch;
        }
        chars.resize(size);
    }

    String out;
    out.reserve(text.size());
    for (uint32_t cp: chars) {
        utf8_push(out, cp);
    }
    return out;
}

static String invalid_byte(uint32_t byte) {
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "invalid utf-8 byte 0x%02X", byte);
    return String(buffer);
}

String utf8_error(String const& text) {
    for (std::size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        if (!utf8_next(text, i, cp)) {
            return invalid_byte(cp);
        }
    }
    return String();
}

String identifier_error(String const& text) {
    bool first = true;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t start = i;
        uint32_t    cp    = 0;
        if (!utf8_next(text, i, cp)) {
            return invalid_byte(cp);
        }
        bool valid = first ? (cp == '_' || is_xid_start(cp)) : is_xid_continue(cp);
        first      = false;
        if (valid) {
            continue;
        }
        char buffer[64];
        if (is_printable(cp)) {
            snprintf(buffer, sizeof(buffer), "' (U+%04X)", cp);
            return String("invalid character '") + text.substr(start, i - start) + String(buffer);
        }
        snprintf(buffer, sizeof(buffer), "invalid non-printable character U+%04X", cp);
        return String(buffer);
    }
    return String();
}

}  // namespace lython
