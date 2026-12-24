//
// The default unicode table and the Regex class (UTF-8 strings)
//

#include "regex/internal.h"

namespace lython {
namespace regex {

namespace {

// decimal digits (Nd) of the common scripts
bool default_digit(uint32_t c) {
    static const uint32_t zeros[] = {0x660,  0x6F0,  0x7C0,  0x966,  0x9E6,  0xA66,  0xAE6,  0xB66,
                                     0xBE6,  0xC66,  0xCE6,  0xD66,  0xDE6,  0xE50,  0xED0,  0xF20,
                                     0x1040, 0x1090, 0x17E0, 0x1810, 0xFF10, 0x1D7CE};
    for (uint32_t zero: zeros) {
        if (c >= zero && c < zero + 10) {
            return true;
        }
    }
    return false;
}

// letters of latin-1 and of the common alphabets and scripts
bool default_word(uint32_t c) {
    if (c < 0x100) {
        return c == 0xAA || c == 0xB5 || c == 0xBA || c == 0xB2 || c == 0xB3 || c == 0xB9 || c == 0xBC ||
               c == 0xBD || c == 0xBE || (c >= 0xC0 && c != 0xD7 && c != 0xF7);
    }
    return default_digit(c) || (c >= 0x100 && c <= 0x2AF) || (c >= 0x370 && c <= 0x3FF && c != 0x37E && c != 0x387) ||
           (c >= 0x400 && c <= 0x52F) || (c >= 0x531 && c <= 0x587) || (c >= 0x5D0 && c <= 0x5EA) ||
           (c >= 0x620 && c <= 0x64A) || (c >= 0x904 && c <= 0x939) || (c >= 0x1E00 && c <= 0x1FFF) ||
           (c >= 0x3041 && c <= 0x30FF && c != 0x30A0 && c != 0x30FB) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFF21 && c <= 0xFF3A) || (c >= 0xFF41 && c <= 0xFF5A) || (c >= 0x20000 && c <= 0x2FA1F);
}

bool default_space(uint32_t c) {
    return c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 ||
           c == 0x202F || c == 0x205F || c == 0x3000;
}

uint32_t default_upper(uint32_t c) {
    if ((c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) || (c >= 0x430 && c <= 0x44F)) {
        return c - 0x20;
    }
    if (c == 0xFF) {
        return 0x178;
    }
    if (c == 0xB5) {
        return 0x39C;
    }
    if (c == 0x3C2) {
        return 0x3A3;
    }
    if (c >= 0x450 && c <= 0x45F) {
        return c - 0x50;
    }
    if (c >= 0x100 && c <= 0x17F && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17F) {
        bool odd_pairs = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
        if (odd_pairs ? (c % 2 == 0) : (c % 2 == 1)) {
            return c - 1;
        }
    }
    if (c == 0x131) {
        return 'I';
    }
    if (c == 0x17F) {
        return 'S';
    }
    return c;
}

uint32_t default_lower(uint32_t c) {
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) || (c >= 0x410 && c <= 0x42F)) {
        return c + 0x20;
    }
    if (c >= 0x400 && c <= 0x40F) {
        return c + 0x50;
    }
    if (c == 0x178) {
        return 0xFF;
    }
    if (c == 0x130) {
        return 'i';
    }
    if (c == 0x212A) {
        return 'k';
    }
    if (c >= 0x100 && c <= 0x17F && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17F) {
        bool odd_pairs = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
        if (odd_pairs ? (c % 2 == 1) : (c % 2 == 0)) {
            return c + 1;
        }
    }
    return c;
}

Unicode const default_table = {default_word, default_digit, default_space, default_lower, default_upper};

}  // namespace

Unicode const& default_unicode() { return default_table; }

// Regex
// -----

Regex::Regex(std::string_view pattern, uint32_t flags, Unicode const& unicode):
    compiled_(compile(utf8_decode(pattern), flags, true, unicode)), unicode_(&unicode) {}

int Regex::group_index(std::string_view name) const {
    std::u32string key = utf8_decode(name);
    for (auto const& entry: compiled_.names) {
        if (entry.first == key) {
            return entry.second;
        }
    }
    return -1;
}

bool Regex::run(std::u32string const& text, std::size_t pos, Mode mode, bool must_advance, Match& out) const {
    Captures captures;
    if (!regex::match(compiled_.program.view(), text.data(), text.size(), pos, mode,
                      must_advance, captures, *unicode_)) {
        return false;
    }
    out.spans     = captures.spans;
    out.lastindex = captures.lastindex;
    out.groups.clear();
    for (std::size_t i = 0; i < out.spans.size(); i += 2) {
        if (out.spans[i] < 0) {
            out.groups.emplace_back();
        } else {
            out.groups.push_back(utf8_encode(std::u32string_view(text).substr(
                std::size_t(out.spans[i]), std::size_t(out.spans[i + 1] - out.spans[i]))));
        }
    }
    return true;
}

bool Regex::match(std::string_view text, Match& out, std::size_t pos) const {
    return run(utf8_decode(text), pos, Mode::Match, false, out);
}

bool Regex::search(std::string_view text, Match& out, std::size_t pos) const {
    return run(utf8_decode(text), pos, Mode::Search, false, out);
}

bool Regex::fullmatch(std::string_view text, Match& out, std::size_t pos) const {
    return run(utf8_decode(text), pos, Mode::FullMatch, false, out);
}

std::vector<Regex::Match> Regex::find_all(std::string_view text) const {
    std::u32string     t = utf8_decode(text);
    std::vector<Match> out;
    std::size_t        pos          = 0;
    bool               must_advance = false;
    Match              m;
    while (pos <= t.size() && run(t, pos, Mode::Search, must_advance, m)) {
        must_advance = m.end() == m.start();
        pos          = std::size_t(m.end());
        out.push_back(m);
    }
    return out;
}

std::string Regex::sub(std::string_view repl, std::string_view text, std::size_t count) const {
    std::vector<TemplateItem> items = parse_template(utf8_decode(repl), true, compiled_.groups, compiled_.names, *unicode_);
    std::u32string            t     = utf8_decode(text);
    std::u32string            out;
    std::size_t               pos = 0, last = 0, n = 0;
    bool                      must_advance = false;
    Match                     m;
    while ((count == 0 || n < count) && pos <= t.size() && run(t, pos, Mode::Search, must_advance, m)) {
        out += t.substr(last, std::size_t(m.start()) - last);
        for (TemplateItem const& item: items) {
            if (item.group < 0) {
                out += item.literal;
            } else if (m.matched(item.group)) {
                out += t.substr(std::size_t(m.start(item.group)), std::size_t(m.end(item.group) - m.start(item.group)));
            }
        }
        last         = std::size_t(m.end());
        must_advance = m.end() == m.start();
        pos          = last;
        n += 1;
    }
    out += t.substr(last);
    return utf8_encode(out);
}

std::vector<std::string> Regex::split(std::string_view text, std::size_t maxsplit) const {
    std::u32string           t = utf8_decode(text);
    std::vector<std::string> out;
    std::size_t              pos = 0, last = 0, n = 0;
    bool                     must_advance = false;
    Match                    m;
    while ((maxsplit == 0 || n < maxsplit) && pos <= t.size() && run(t, pos, Mode::Search, must_advance, m)) {
        out.push_back(utf8_encode(t.substr(last, std::size_t(m.start()) - last)));
        for (std::size_t g = 1; g < m.groups.size(); g++) {
            out.push_back(m.groups[g]);
        }
        last         = std::size_t(m.end());
        must_advance = m.end() == m.start();
        pos          = last;
        n += 1;
    }
    out.push_back(utf8_encode(t.substr(last)));
    return out;
}

}  // namespace regex
}  // namespace lython
