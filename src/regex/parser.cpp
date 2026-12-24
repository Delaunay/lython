//
// The parser of the patterns and templates: CPython's re/_parser.py (3.12), with its error
// messages and positions
//

#include "regex/internal.h"

#include <algorithm>
#include <cstdio>
#include <map>

namespace lython {
namespace regex {

std::u32string utf8_decode(std::string_view text) {
    std::u32string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        unsigned char c = (unsigned char)text[i];
        int n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        if (i + n > text.size()) {
            n = 1;
        }
        uint32_t cp = n == 1 ? c : c & (0x7F >> n);
        for (int k = 1; k < n; k++) {
            cp = (cp << 6) | ((unsigned char)text[i + k] & 0x3F);
        }
        out += char32_t(cp);
        i += std::size_t(n);
    }
    return out;
}

std::string utf8_encode(std::u32string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char32_t ch: text) {
        uint32_t cp = uint32_t(ch);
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
    return out;
}

namespace detail {

namespace {

using U32 = std::u32string;

bool is_digit(uint32_t c) { return c >= '0' && c <= '9'; }
bool is_octdigit(uint32_t c) { return c >= '0' && c <= '7'; }
bool is_hexdigit(uint32_t c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool is_ascii_letter(uint32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

U32 u(const char* text) {
    U32 out;
    for (const char* p = text; *p != 0; p++) {
        out += char32_t((unsigned char)*p);
    }
    return out;
}

uint64_t parse_int(U32 const& digits, int base) {
    uint64_t v = 0;
    for (char32_t c: digits) {
        int d = c <= '9' ? int(c - '0') : c >= 'a' ? int(c - 'a' + 10) : int(c - 'A' + 10);
        v     = v * uint64_t(base) + uint64_t(d);
        if (v > (uint64_t(1) << 40)) {
            v = uint64_t(1) << 40;  // saturates (above MAXREPEAT and MAXGROUPS)
        }
    }
    return v;
}

// python's str.isprintable of the non ASCII characters (approximation, see the VM's repr)
bool hidden(uint32_t cp) {
    return cp < 0xA1 || cp == 0xAD || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200F) || (cp >= 0x2028 && cp <= 0x202F) ||
           (cp >= 0x205F && cp <= 0x2064) || cp == 0x3000 || (cp >= 0xD800 && cp <= 0xF8FF) || cp == 0xFEFF ||
           (cp >= 0xFFF9 && cp <= 0xFFFB) || cp >= 0xF0000;
}

// python's repr (%r) or ascii (%a) of a str
U32 py_repr(U32 const& s, bool ascii_only) {
    bool has_single = s.find(U'\'') != U32::npos;
    bool has_double = s.find(U'"') != U32::npos;
    char32_t quote  = (has_single && !has_double) ? U'"' : U'\'';
    U32      out(1, quote);
    for (char32_t ch: s) {
        uint32_t c = uint32_t(ch);
        char     buf[16];
        if (c == '\\' || c == quote) {
            out += U'\\';
            out += ch;
        } else if (c == '\n') {
            out += u("\\n");
        } else if (c == '\r') {
            out += u("\\r");
        } else if (c == '\t') {
            out += u("\\t");
        } else if (c < 0x20 || c == 0x7F || (c >= 0x80 && (ascii_only || hidden(c)))) {
            std::snprintf(buf, sizeof(buf), c < 0x100 ? "\\x%02x" : c < 0x10000 ? "\\u%04x" : "\\U%08x", c);
            out += u(buf);
        } else {
            out += ch;
        }
    }
    out += quote;
    return out;
}

U32 number(uint64_t n) { return u(std::to_string(n).c_str()); }

// a token of the tokenizer: a character or an escape (\ and a character), none at the end
struct Token {
    char32_t c[2] = {0, 0};
    int      len  = 0;

    bool none() const { return len == 0; }
    bool is(char ch) const { return len == 1 && c[0] == char32_t(ch); }
    bool escape() const { return len == 2; }
    U32  text() const { return U32(c, std::size_t(len)); }
    // python's `this in "..."` for a one character token
    bool in(const char* chars) const {
        if (len != 1) {
            return false;
        }
        for (const char* p = chars; *p != 0; p++) {
            if (c[0] == char32_t(*p)) {
                return true;
            }
        }
        return false;
    }
};

struct Tokenizer {
    Tokenizer(std::u32string_view s, bool istext, Unicode const& unicode): s(s), istext(istext), unicode(unicode) {
        advance();
    }

    void advance() {
        std::size_t i = index;
        if (i >= s.size()) {
            next = Token();
            return;
        }
        Token t;
        t.c[0] = s[i];
        t.len  = 1;
        if (s[i] == U'\\') {
            i += 1;
            if (i >= s.size()) {
                throw Error(ErrorKind::Pattern, "bad escape (end of pattern)", int64_t(s.size()) - 1);
            }
            t.c[1] = s[i];
            t.len  = 2;
        }
        index = i + 1;
        next  = t;
    }
    bool match(char ch) {
        if (next.is(ch)) {
            advance();
            return true;
        }
        return false;
    }
    Token get() {
        Token t = next;
        advance();
        return t;
    }
    template <typename Pred>
    U32 getwhile(int n, Pred pred) {
        U32 result;
        for (int i = 0; i < n; i++) {
            if (next.len != 1 || !pred(uint32_t(next.c[0]))) {
                break;
            }
            result += next.c[0];
            advance();
        }
        return result;
    }
    U32 getuntil(char terminator, const char* name) {
        U32 result;
        for (;;) {
            Token c = next;
            advance();
            if (c.none()) {
                if (result.empty()) {
                    throw error(u("missing ") + u(name));
                }
                throw error(u("missing ") + U32(1, char32_t(terminator)) + u(", unterminated name"), int64_t(result.size()));
            }
            if (c.is(terminator)) {
                if (result.empty()) {
                    throw error(u("missing ") + u(name), 1);
                }
                break;
            }
            result += c.text();
        }
        return result;
    }
    int64_t tell() const { return int64_t(index) - next.len; }
    void    seek(std::size_t i) {
        index = i;
        advance();
    }

    // python's Tokenizer.error: the bytes patterns have an ASCII message (backslashreplace)
    Error error(U32 const& msg, int64_t offset = 0) const { return error_at(msg, tell() - offset); }
    Error error_at(U32 const& msg, int64_t pos) const {
        std::string text;
        if (istext) {
            text = utf8_encode(msg);
        } else {
            for (char32_t ch: msg) {
                if (ch < 0x80) {
                    text += char(ch);
                } else {
                    char buf[16];
                    std::snprintf(buf, sizeof(buf), "\\x%02x", unsigned(ch));
                    text += buf;
                }
            }
        }
        return Error(ErrorKind::Pattern, text, pos);
    }

    bool isidentifier(U32 const& name) const {
        if (name.empty()) {
            return false;
        }
        for (std::size_t i = 0; i < name.size(); i++) {
            uint32_t c    = uint32_t(name[i]);
            bool     word = c < 0x80 ? (is_ascii_letter(c) || c == '_' || is_digit(c)) : unicode.is_word(c);
            bool     dig  = c < 0x80 ? is_digit(c) : unicode.is_digit(c);
            if (!word || (i == 0 && dig)) {
                return false;
            }
        }
        return true;
    }
    void checkgroupname(U32 const& name, int64_t offset) const {
        bool ascii = std::all_of(name.begin(), name.end(), [](char32_t c) { return c < 0x80; });
        if (!(istext || ascii)) {
            throw error(u("bad character in group name ") + py_repr(name, true), int64_t(name.size()) + offset);
        }
        if (!isidentifier(name)) {
            throw error(u("bad character in group name ") + py_repr(name, false), int64_t(name.size()) + offset);
        }
    }

    std::u32string_view s;
    bool                istext;
    Unicode const&      unicode;
    std::size_t         index = 0;
    Token               next;
};

struct State {
    uint32_t                                    flags = 0;
    std::vector<std::pair<std::u32string, int>> names;
    std::vector<Width>                          group_widths{Width()};  // group 0
    std::vector<bool>                           closed{true};
    int                                         lookbehindgroups = -1;  // -1: None
    std::map<int, int64_t>                      grouprefpos;

    int groups() const { return int(group_widths.size()); }

    int find(U32 const& name) const {
        for (auto const& entry: names) {
            if (entry.first == name) {
                return entry.second;
            }
        }
        return -1;
    }
    bool checkgroup(int gid) const { return gid < groups() && closed[std::size_t(gid)]; }
    void checklookbehindgroup(int gid, Tokenizer const& source) const {
        if (lookbehindgroups >= 0) {
            if (!checkgroup(gid)) {
                throw source.error(u("cannot refer to an open group"));
            }
            if (gid >= lookbehindgroups) {
                throw source.error(u("cannot refer to group defined in the same lookbehind subpattern"));
            }
        }
    }
};

Node literal(uint32_t c) {
    Node n(Op::Literal);
    n.value = c;
    return n;
}

Node at(At kind) {
    Node n(Op::At);
    n.value = uint32_t(kind);
    return n;
}

Node category(Category cat) {
    Node n(Op::In);
    n.set.push_back(SetItem{SetItem::Cat, uint32_t(cat), 0});
    return n;
}

// CATEGORIES of _parser.py: true when `escape` is one
bool category_escape(char32_t c, Node& out) {
    switch (c) {
    case 'A': out = at(AT_BEGINNING_STRING); return true;
    case 'b': out = at(AT_BOUNDARY); return true;
    case 'B': out = at(AT_NON_BOUNDARY); return true;
    case 'd': out = category(CAT_DIGIT); return true;
    case 'D': out = category(CAT_NOT_DIGIT); return true;
    case 's': out = category(CAT_SPACE); return true;
    case 'S': out = category(CAT_NOT_SPACE); return true;
    case 'w': out = category(CAT_WORD); return true;
    case 'W': out = category(CAT_NOT_WORD); return true;
    case 'Z': out = at(AT_END_STRING); return true;
    default: return false;
    }
}

// ESCAPES of _parser.py
bool simple_escape(char32_t c, uint32_t& out) {
    switch (c) {
    case 'a': out = 7; return true;
    case 'b': out = 8; return true;
    case 'f': out = 12; return true;
    case 'n': out = 10; return true;
    case 'r': out = 13; return true;
    case 't': out = 9; return true;
    case 'v': out = 11; return true;
    case '\\': out = '\\'; return true;
    default: return false;
    }
}

// \x \u \U \N escapes (shared by the classes and the expressions): true when handled
bool hex_escape(Tokenizer& source, U32& escape, uint32_t& out) {
    char32_t c = escape[1];
    if (c == 'x') {
        escape += source.getwhile(2, is_hexdigit);
        if (escape.size() != 4) {
            throw source.error(u("incomplete escape ") + escape, int64_t(escape.size()));
        }
        out = uint32_t(parse_int(escape.substr(2), 16));
        return true;
    }
    if (c == 'u' && source.istext) {
        escape += source.getwhile(4, is_hexdigit);
        if (escape.size() != 6) {
            throw source.error(u("incomplete escape ") + escape, int64_t(escape.size()));
        }
        out = uint32_t(parse_int(escape.substr(2), 16));
        return true;
    }
    if (c == 'U' && source.istext) {
        escape += source.getwhile(8, is_hexdigit);
        if (escape.size() != 10) {
            throw source.error(u("incomplete escape ") + escape, int64_t(escape.size()));
        }
        uint64_t v = parse_int(escape.substr(2), 16);
        if (v > 0x10FFFF) {
            throw source.error(u("bad escape ") + escape, int64_t(escape.size()));
        }
        out = uint32_t(v);
        return true;
    }
    if (c == 'N' && source.istext) {
        // no unicodedata: no character name is known
        if (!source.match('{')) {
            throw source.error(u("missing {"));
        }
        U32 charname = source.getuntil('}', "character name");
        throw source.error(u("undefined character name ") + py_repr(charname, false), int64_t(charname.size()) + 4);
    }
    return false;
}

Node class_escape(Tokenizer& source, Token const& token) {
    U32      escape = token.text();
    uint32_t value  = 0;
    if (simple_escape(escape[1], value)) {
        return literal(value);
    }
    Node cat(Op::Any);
    if (category_escape(escape[1], cat) && cat.op == Op::In) {
        return cat;
    }
    if (hex_escape(source, escape, value)) {
        return literal(value);
    }
    char32_t c = escape[1];
    if (is_octdigit(c)) {
        escape += source.getwhile(2, is_octdigit);
        uint64_t v = parse_int(escape.substr(1), 8);
        if (v > 0377) {
            throw source.error(u("octal escape value ") + escape + u(" outside of range 0-0o377"), int64_t(escape.size()));
        }
        return literal(uint32_t(v));
    }
    if (!is_digit(c) && escape.size() == 2) {
        if (is_ascii_letter(c)) {
            throw source.error(u("bad escape ") + escape, int64_t(escape.size()));
        }
        return literal(uint32_t(c));
    }
    throw source.error(u("bad escape ") + escape, int64_t(escape.size()));
}

Node escape_node(Tokenizer& source, Token const& token, State& state) {
    U32      escape = token.text();
    uint32_t value  = 0;
    Node     cat(Op::Any);
    if (category_escape(escape[1], cat)) {
        return cat;
    }
    if (simple_escape(escape[1], value)) {
        return literal(value);
    }
    if (hex_escape(source, escape, value)) {
        return literal(value);
    }
    char32_t c = escape[1];
    if (c == '0') {
        escape += source.getwhile(2, is_octdigit);
        return literal(uint32_t(parse_int(escape.substr(1), 8)));
    }
    if (is_digit(c)) {
        // octal escape or group reference
        if (source.next.len == 1 && is_digit(uint32_t(source.next.c[0]))) {
            escape += source.get().text();
            if (is_octdigit(escape[1]) && is_octdigit(escape[2]) && source.next.len == 1 &&
                is_octdigit(uint32_t(source.next.c[0]))) {
                escape += source.get().text();
                uint64_t v = parse_int(escape.substr(1), 8);
                if (v > 0377) {
                    throw source.error(u("octal escape value ") + escape + u(" outside of range 0-0o377"),
                                       int64_t(escape.size()));
                }
                return literal(uint32_t(v));
            }
        }
        int group = int(parse_int(escape.substr(1), 10));
        if (group < state.groups()) {
            if (!state.checkgroup(group)) {
                throw source.error(u("cannot refer to an open group"), int64_t(escape.size()));
            }
            state.checklookbehindgroup(group, source);
            Node ref(Op::GroupRef);
            ref.value = uint32_t(group);
            return ref;
        }
        throw source.error(u("invalid group reference ") + number(uint64_t(group)), int64_t(escape.size()) - 1);
    }
    if (escape.size() == 2) {
        if (is_ascii_letter(c)) {
            throw source.error(u("bad escape ") + escape, int64_t(escape.size()));
        }
        return literal(uint32_t(c));
    }
    throw source.error(u("bad escape ") + escape, int64_t(escape.size()));
}

uint32_t flag_of(char32_t c) {
    switch (c) {
    case 'i': return IGNORECASE;
    case 'L': return LOCALE;
    case 'm': return MULTILINE;
    case 's': return DOTALL;
    case 'x': return VERBOSE;
    case 'a': return ASCII;
    case 't': return TEMPLATE;
    case 'u': return UNICODE;
    default: return 0;
    }
}

constexpr uint32_t TYPE_FLAGS   = ASCII | LOCALE | UNICODE;
constexpr uint32_t GLOBAL_FLAGS = DEBUG | TEMPLATE;

bool is_alpha_token(Token const& t, Unicode const& unicode) {
    if (t.len != 1) {
        return false;
    }
    uint32_t c = uint32_t(t.c[0]);
    return c < 0x80 ? is_ascii_letter(c) : (unicode.is_word(c) && !unicode.is_digit(c));
}

// _parse_flags: false for global flags ((?i) alone), else the flags of a (?flags:...) group
bool parse_flags(Tokenizer& source, State& state, Token ch, uint32_t& add_flags, uint32_t& del_flags) {
    add_flags = 0;
    del_flags = 0;
    if (!ch.is('-')) {
        for (;;) {
            uint32_t flag = flag_of(ch.c[0]);
            if (source.istext) {
                if (ch.is('L')) {
                    throw source.error(u("bad inline flags: cannot use 'L' flag with a str pattern"));
                }
            } else if (ch.is('u')) {
                throw source.error(u("bad inline flags: cannot use 'u' flag with a bytes pattern"));
            }
            add_flags |= flag;
            if ((flag & TYPE_FLAGS) && (add_flags & TYPE_FLAGS) != flag) {
                throw source.error(u("bad inline flags: flags 'a', 'u' and 'L' are incompatible"));
            }
            ch = source.get();
            if (ch.none()) {
                throw source.error(u("missing -, : or )"));
            }
            if (ch.in(")-:")) {
                break;
            }
            if (ch.len != 1 || flag_of(ch.c[0]) == 0) {
                throw source.error(u(is_alpha_token(ch, source.unicode) ? "unknown flag" : "missing -, : or )"), ch.len);
            }
        }
    }
    if (ch.is(')')) {
        state.flags |= add_flags;
        return false;
    }
    if (add_flags & GLOBAL_FLAGS) {
        throw source.error(u("bad inline flags: cannot turn on global flag"), 1);
    }
    if (ch.is('-')) {
        ch = source.get();
        if (ch.none()) {
            throw source.error(u("missing flag"));
        }
        if (ch.len != 1 || flag_of(ch.c[0]) == 0) {
            throw source.error(u(is_alpha_token(ch, source.unicode) ? "unknown flag" : "missing flag"), ch.len);
        }
        for (;;) {
            uint32_t flag = flag_of(ch.c[0]);
            if (flag & TYPE_FLAGS) {
                throw source.error(u("bad inline flags: cannot turn off flags 'a', 'u' and 'L'"));
            }
            del_flags |= flag;
            ch = source.get();
            if (ch.none()) {
                throw source.error(u("missing :"));
            }
            if (ch.is(':')) {
                break;
            }
            if (ch.len != 1 || flag_of(ch.c[0]) == 0) {
                throw source.error(u(is_alpha_token(ch, source.unicode) ? "unknown flag" : "missing :"), ch.len);
            }
        }
    }
    if (del_flags & GLOBAL_FLAGS) {
        throw source.error(u("bad inline flags: cannot turn off global flag"), 1);
    }
    if (add_flags & del_flags) {
        throw source.error(u("bad inline flags: flag turned on and off"), 1);
    }
    return true;
}

bool is_repeat(Op op) { return op == Op::MaxRepeat || op == Op::MinRepeat || op == Op::PossessiveRepeat; }

Seq parse_sub(Tokenizer& source, State& state, bool verbose, int nested);

Seq parse_seq(Tokenizer& source, State& state, bool verbose, int nested, bool first) {
    Seq                subpattern;
    std::vector<Node>& items = subpattern.items;
    if (nested > 900) {
        // python's recursive parser fails at about 450 nested groups
        throw Error(ErrorKind::Recursion, "maximum recursion depth exceeded");
    }

    for (;;) {
        Token token = source.next;
        if (token.none() || token.in("|)")) {
            break;
        }
        source.get();

        if (verbose) {
            if (token.in(" \t\n\r\v\f")) {
                continue;
            }
            if (token.is('#')) {
                for (;;) {
                    token = source.get();
                    if (token.none() || token.is('\n')) {
                        break;
                    }
                }
                continue;
            }
        }

        if (token.escape()) {
            items.push_back(escape_node(source, token, state));
        } else if (!token.in(".\\[{()*+?^$|")) {
            items.push_back(literal(uint32_t(token.c[0])));
        } else if (token.is('[')) {
            int64_t              here = source.tell() - 1;
            std::vector<SetItem> set;
            bool                 negate = source.match('^');
            auto                 add    = [&](SetItem item) {
                if (std::find(set.begin(), set.end(), item) == set.end()) {
                    set.push_back(item);
                }
            };
            auto item_of = [](Node const& code) {
                return code.op == Op::Literal ? SetItem{SetItem::Literal, code.value, 0} : code.set[0];
            };
            bool any = false;  // python's `set` is not empty (duplicates included)
            for (;;) {
                Token t = source.get();
                if (t.none()) {
                    throw source.error(u("unterminated character set"), source.tell() - here);
                }
                if (t.is(']') && any) {
                    break;
                }
                Node code1 = t.escape() ? class_escape(source, t) : literal(uint32_t(t.c[0]));
                if (source.match('-')) {
                    Token that = source.get();
                    if (that.none()) {
                        throw source.error(u("unterminated character set"), source.tell() - here);
                    }
                    if (that.is(']')) {
                        add(item_of(code1));
                        add(SetItem{SetItem::Literal, '-', 0});
                        break;
                    }
                    Node code2 = that.escape() ? class_escape(source, that) : literal(uint32_t(that.c[0]));
                    if (code1.op != Op::Literal || code2.op != Op::Literal || code2.value < code1.value) {
                        throw source.error(u("bad character range ") + t.text() + u("-") + that.text(),
                                           int64_t(t.len + 1 + that.len));
                    }
                    add(SetItem{SetItem::Range, code1.value, code2.value});
                } else {
                    add(item_of(code1));
                }
                any = true;
            }
            if (set.size() == 1 && set[0].kind == SetItem::Literal) {
                Node n(negate ? Op::NotLiteral : Op::Literal);
                n.value = set[0].lo;
                items.push_back(n);
            } else {
                Node n(Op::In);
                n.set    = std::move(set);
                n.negate = negate;
                items.push_back(std::move(n));
            }
        } else if (token.in("*+?{")) {
            int64_t  here = source.tell();
            uint32_t min = 0, max = MAXREPEAT;
            if (token.is('?')) {
                max = 1;
            } else if (token.is('+')) {
                min = 1;
            } else if (token.is('{')) {
                if (source.next.is('}')) {
                    items.push_back(literal('{'));
                    continue;
                }
                U32  lo, hi;
                auto digit = [](uint32_t c) { return is_digit(c); };
                lo         = source.getwhile(1 << 30, digit);
                if (source.match(',')) {
                    hi = source.getwhile(1 << 30, digit);
                } else {
                    hi = lo;
                }
                if (!source.match('}')) {
                    items.push_back(literal('{'));
                    source.seek(std::size_t(here));
                    continue;
                }
                if (!lo.empty()) {
                    uint64_t v = parse_int(lo, 10);
                    if (v >= MAXREPEAT) {
                        throw Error(ErrorKind::Overflow, "the repetition number is too large");
                    }
                    min = uint32_t(v);
                }
                if (!hi.empty()) {
                    uint64_t v = parse_int(hi, 10);
                    if (v >= MAXREPEAT) {
                        throw Error(ErrorKind::Overflow, "the repetition number is too large");
                    }
                    max = uint32_t(v);
                    if (max < min) {
                        throw source.error(u("min repeat greater than max repeat"), source.tell() - here);
                    }
                }
            }
            if (items.empty() || items.back().op == Op::At) {
                throw source.error(u("nothing to repeat"), source.tell() - here + token.len);
            }
            if (is_repeat(items.back().op)) {
                throw source.error(u("multiple repeat"), source.tell() - here + token.len);
            }
            Node last = std::move(items.back());
            items.pop_back();
            Seq item;
            if (last.op == Op::Subpattern && last.group < 0 && last.add_flags == 0 && last.del_flags == 0) {
                item = std::move(last.subs[0]);
            } else {
                item.items.push_back(std::move(last));
            }
            Op op = Op::MaxRepeat;
            if (source.match('?')) {
                op = Op::MinRepeat;
            } else if (source.match('+')) {
                op = Op::PossessiveRepeat;
            }
            Node rep(op);
            rep.min = min;
            rep.max = max;
            rep.subs.push_back(std::move(item));
            items.push_back(std::move(rep));
        } else if (token.is('.')) {
            items.push_back(Node(Op::Any));
        } else if (token.is('(')) {
            int64_t  start     = source.tell() - 1;
            bool     capture   = true;
            bool     atomic    = false;
            bool     has_name  = false;
            U32      name;
            uint32_t add_flags = 0;
            uint32_t del_flags = 0;
            if (source.match('?')) {
                Token ch = source.get();
                if (ch.none()) {
                    throw source.error(u("unexpected end of pattern"));
                }
                if (ch.is('P')) {
                    if (source.match('<')) {
                        name = source.getuntil('>', "group name");
                        source.checkgroupname(name, 1);
                        has_name = true;
                    } else if (source.match('=')) {
                        name = source.getuntil(')', "group name");
                        source.checkgroupname(name, 1);
                        int gid = state.find(name);
                        if (gid < 0) {
                            throw source.error(u("unknown group name ") + py_repr(name, false), int64_t(name.size()) + 1);
                        }
                        if (!state.checkgroup(gid)) {
                            throw source.error(u("cannot refer to an open group"), int64_t(name.size()) + 1);
                        }
                        state.checklookbehindgroup(gid, source);
                        Node ref(Op::GroupRef);
                        ref.value = uint32_t(gid);
                        items.push_back(ref);
                        continue;
                    } else {
                        Token c = source.get();
                        if (c.none()) {
                            throw source.error(u("unexpected end of pattern"));
                        }
                        throw source.error(u("unknown extension ?P") + c.text(), c.len + 2);
                    }
                } else if (ch.is(':')) {
                    capture = false;
                } else if (ch.is('#')) {
                    for (;;) {
                        if (source.next.none()) {
                            throw source.error(u("missing ), unterminated comment"), source.tell() - start);
                        }
                        if (source.get().is(')')) {
                            break;
                        }
                    }
                    continue;
                } else if (ch.in("=!<")) {
                    int  dir              = 1;
                    int  lookbehindgroups = -2;  // not a lookbehind
                    if (ch.is('<')) {
                        ch = source.get();
                        if (ch.none()) {
                            throw source.error(u("unexpected end of pattern"));
                        }
                        if (!ch.in("=!")) {
                            throw source.error(u("unknown extension ?<") + ch.text(), ch.len + 2);
                        }
                        dir              = -1;
                        lookbehindgroups = state.lookbehindgroups;
                        if (lookbehindgroups < 0) {
                            state.lookbehindgroups = state.groups();
                        }
                    }
                    Seq p = parse_sub(source, state, verbose, nested + 1);
                    if (dir < 0 && lookbehindgroups < 0) {
                        state.lookbehindgroups = -1;
                    }
                    if (!source.match(')')) {
                        throw source.error(u("missing ), unterminated subpattern"), source.tell() - start);
                    }
                    Node n(ch.is('=') ? Op::Assert : Op::AssertNot);
                    n.dir = dir;
                    n.subs.push_back(std::move(p));
                    items.push_back(std::move(n));
                    continue;
                } else if (ch.is('(')) {
                    U32  condname  = source.getuntil(')', "group name");
                    int  condgroup = 0;
                    bool decimal   = std::all_of(condname.begin(), condname.end(), [](char32_t c) { return is_digit(c); });
                    if (!decimal) {
                        source.checkgroupname(condname, 1);
                        condgroup = state.find(condname);
                        if (condgroup < 0) {
                            throw source.error(u("unknown group name ") + py_repr(condname, false),
                                               int64_t(condname.size()) + 1);
                        }
                    } else {
                        uint64_t g = parse_int(condname, 10);
                        if (g == 0) {
                            throw source.error(u("bad group number"), int64_t(condname.size()) + 1);
                        }
                        if (g >= MAXGROUPS) {
                            throw source.error(u("invalid group reference ") + number(g), int64_t(condname.size()) + 1);
                        }
                        condgroup = int(g);
                        if (state.grouprefpos.find(condgroup) == state.grouprefpos.end()) {
                            state.grouprefpos[condgroup] = source.tell() - int64_t(condname.size()) - 1;
                        }
                    }
                    state.checklookbehindgroup(condgroup, source);
                    Seq  item_yes = parse_seq(source, state, verbose, nested + 1, false);
                    Node n(Op::GroupRefExists);
                    n.value = uint32_t(condgroup);
                    n.subs.push_back(std::move(item_yes));
                    if (source.match('|')) {
                        n.subs.push_back(parse_seq(source, state, verbose, nested + 1, false));
                        n.has_no = true;
                        if (source.next.is('|')) {
                            throw source.error(u("conditional backref with more than two branches"));
                        }
                    }
                    if (!source.match(')')) {
                        throw source.error(u("missing ), unterminated subpattern"), source.tell() - start);
                    }
                    items.push_back(std::move(n));
                    continue;
                } else if (ch.is('>')) {
                    capture = false;
                    atomic  = true;
                } else if ((ch.len == 1 && flag_of(ch.c[0]) != 0) || ch.is('-')) {
                    if (!parse_flags(source, state, ch, add_flags, del_flags)) {
                        // global flags
                        if (!first || !items.empty()) {
                            throw source.error(u("global flags not at the start of the expression"),
                                               source.tell() - start);
                        }
                        verbose = (state.flags & VERBOSE) != 0;
                        continue;
                    }
                    capture = false;
                } else {
                    throw source.error(u("unknown extension ?") + ch.text(), ch.len + 1);
                }
            }

            // the group
            int group = -1;
            if (capture) {
                group = state.groups();
                if (uint64_t(group) + 1 > MAXGROUPS) {
                    throw source.error(u("too many groups"), int64_t(name.size()) + 1);
                }
                if (has_name) {
                    int ogid = state.find(name);
                    if (ogid >= 0) {
                        throw source.error(u("redefinition of group name ") + py_repr(name, false) + u(" as group ") +
                                               number(uint64_t(group)) + u("; was group ") + number(uint64_t(ogid)),
                                           int64_t(name.size()) + 1);
                    }
                    state.names.emplace_back(name, group);
                }
                state.group_widths.push_back(Width());
                state.closed.push_back(false);
            }
            bool sub_verbose = (verbose || (add_flags & VERBOSE)) && !(del_flags & VERBOSE);
            Seq  p           = parse_sub(source, state, sub_verbose, nested + 1);
            if (!source.match(')')) {
                throw source.error(u("missing ), unterminated subpattern"), source.tell() - start);
            }
            if (group >= 0) {
                state.group_widths[std::size_t(group)] = width(p, state.group_widths);
                state.closed[std::size_t(group)]       = true;
            }
            if (atomic) {
                Node n(Op::Atomic);
                n.subs.push_back(std::move(p));
                items.push_back(std::move(n));
            } else {
                Node n(Op::Subpattern);
                n.group     = group;
                n.add_flags = add_flags;
                n.del_flags = del_flags;
                n.subs.push_back(std::move(p));
                items.push_back(std::move(n));
            }
        } else if (token.is('^')) {
            items.push_back(at(AT_BEGINNING));
        } else if (token.is('$')) {
            items.push_back(at(AT_END));
        }
    }
    return subpattern;
}

Seq parse_sub(Tokenizer& source, State& state, bool verbose, int nested) {
    std::vector<Seq> alternatives;
    for (;;) {
        alternatives.push_back(parse_seq(source, state, verbose, nested + 1, nested == 0 && alternatives.empty()));
        if (!source.match('|')) {
            break;
        }
        if (nested == 0) {
            verbose = (state.flags & VERBOSE) != 0;
        }
    }
    if (alternatives.size() == 1) {
        return std::move(alternatives[0]);
    }
    Seq  seq;
    Node branch(Op::Branch);
    branch.subs = std::move(alternatives);
    seq.items.push_back(std::move(branch));
    return seq;
}

uint64_t add_width(uint64_t a, uint64_t b) { return std::min(a + b, MAXWIDTH); }
uint64_t mul_width(uint64_t a, uint64_t n) {
    if (a == 0 || n == 0) {
        return 0;
    }
    return a > MAXWIDTH / n ? MAXWIDTH : std::min(a * n, MAXWIDTH);
}

}  // namespace

Width width(Seq const& seq, std::vector<Width> const& group_widths) {
    Width w;
    for (Node const& node: seq.items) {
        switch (node.op) {
        case Op::Branch: {
            uint64_t lo = MAXWIDTH, hi = 0;
            for (Seq const& alt: node.subs) {
                Width a = width(alt, group_widths);
                lo      = std::min(lo, a.lo);
                hi      = std::max(hi, a.hi);
            }
            w.lo = add_width(w.lo, lo);
            w.hi = add_width(w.hi, hi);
            break;
        }
        case Op::Atomic:
        case Op::Subpattern: {
            Width a = width(node.subs[0], group_widths);
            w.lo    = add_width(w.lo, a.lo);
            w.hi    = add_width(w.hi, a.hi);
            break;
        }
        case Op::MaxRepeat:
        case Op::MinRepeat:
        case Op::PossessiveRepeat: {
            Width a = width(node.subs[0], group_widths);
            w.lo    = add_width(w.lo, mul_width(a.lo, node.min));
            if (node.max == MAXREPEAT && a.hi != 0) {
                w.hi = MAXWIDTH;
            } else {
                w.hi = add_width(w.hi, mul_width(a.hi, node.max));
            }
            break;
        }
        case Op::Literal:
        case Op::NotLiteral:
        case Op::Any:
        case Op::In:
            w.lo = add_width(w.lo, 1);
            w.hi = add_width(w.hi, 1);
            break;
        case Op::GroupRef: {
            Width a = group_widths[node.value];
            w.lo    = add_width(w.lo, a.lo);
            w.hi    = add_width(w.hi, a.hi);
            break;
        }
        case Op::GroupRefExists: {
            Width a = width(node.subs[0], group_widths);
            if (node.has_no) {
                Width b = width(node.subs[1], group_widths);
                a.lo    = std::min(a.lo, b.lo);
                a.hi    = std::max(a.hi, b.hi);
            } else {
                a.lo = 0;
            }
            w.lo = add_width(w.lo, a.lo);
            w.hi = add_width(w.hi, a.hi);
            break;
        }
        case Op::At:
        case Op::Assert:
        case Op::AssertNot: break;
        }
    }
    return w;
}

Parsed parse(std::u32string_view pattern, uint32_t flags, bool is_text, Unicode const& unicode) {
    Tokenizer source(pattern, is_text, unicode);
    State     state;
    state.flags = flags;
    Seq seq     = parse_sub(source, state, (flags & VERBOSE) != 0, 0);

    // fix_flags
    uint32_t f = state.flags;
    if (is_text) {
        if (f & LOCALE) {
            throw Error(ErrorKind::Value, "cannot use LOCALE flag with a str pattern");
        }
        if (!(f & ASCII)) {
            f |= UNICODE;
        } else if (f & UNICODE) {
            throw Error(ErrorKind::Value, "ASCII and UNICODE flags are incompatible");
        }
    } else {
        if (f & UNICODE) {
            throw Error(ErrorKind::Value, "cannot use UNICODE flag with a bytes pattern");
        }
        if ((f & LOCALE) && (f & ASCII)) {
            throw Error(ErrorKind::Value, "ASCII and LOCALE flags are incompatible");
        }
    }

    if (!source.next.none()) {
        throw source.error(u("unbalanced parenthesis"));
    }
    for (auto const& [g, pos]: state.grouprefpos) {
        if (g >= state.groups()) {
            throw source.error_at(u("invalid group reference ") + number(uint64_t(g)), pos);
        }
    }

    Parsed out;
    out.seq          = std::move(seq);
    out.flags        = f;
    out.groups       = state.groups();
    out.group_widths = std::move(state.group_widths);
    out.names        = std::move(state.names);
    return out;
}

}  // namespace detail

std::vector<TemplateItem> parse_template(std::u32string_view repl, bool is_text, int groups,
                                         std::vector<std::pair<std::u32string, int>> const& names,
                                         Unicode const& unicode) {
    using namespace detail;
    Tokenizer                 s(repl, is_text, unicode);
    std::vector<TemplateItem> result;
    U32                       literal_text;
    auto                      addgroup = [&](uint64_t index, int64_t pos) {
        if (index > uint64_t(groups)) {
            throw s.error(u("invalid group reference ") + number(index), pos);
        }
        if (!literal_text.empty()) {
            result.push_back(TemplateItem{-1, literal_text});
            literal_text.clear();
        }
        result.push_back(TemplateItem{int(index), U32()});
    };
    for (;;) {
        Token token = s.get();
        if (token.none()) {
            break;
        }
        if (!token.escape()) {
            literal_text += token.c[0];
            continue;
        }
        char32_t c = token.c[1];
        if (c == 'g') {
            if (!s.match('<')) {
                throw s.error(u("missing <"));
            }
            U32      name    = s.getuntil('>', "group name");
            uint64_t index   = 0;
            bool     decimal = std::all_of(name.begin(), name.end(), [](char32_t ch) { return is_digit(ch); });
            if (!decimal) {
                s.checkgroupname(name, 1);
                int found = -1;
                for (auto const& entry: names) {
                    if (entry.first == name) {
                        found = entry.second;
                    }
                }
                if (found < 0) {
                    throw Error(ErrorKind::Index, utf8_encode(u("unknown group name ") + py_repr(name, false)));
                }
                index = uint64_t(found);
            } else {
                index = parse_int(name, 10);
                if (index >= MAXGROUPS) {
                    throw s.error(u("invalid group reference ") + number(index), int64_t(name.size()) + 1);
                }
            }
            addgroup(index, int64_t(name.size()) + 1);
        } else if (c == '0') {
            U32 text = token.text();
            if (s.next.len == 1 && is_octdigit(uint32_t(s.next.c[0]))) {
                text += s.get().text();
                if (s.next.len == 1 && is_octdigit(uint32_t(s.next.c[0]))) {
                    text += s.get().text();
                }
            }
            literal_text += char32_t(parse_int(text.substr(1), 8) & 0xFF);
        } else if (is_digit(c)) {
            U32  text    = token.text();
            bool isoctal = false;
            if (s.next.len == 1 && is_digit(uint32_t(s.next.c[0]))) {
                text += s.get().text();
                if (is_octdigit(c) && is_octdigit(text[2]) && s.next.len == 1 && is_octdigit(uint32_t(s.next.c[0]))) {
                    text += s.get().text();
                    isoctal    = true;
                    uint64_t v = parse_int(text.substr(1), 8);
                    if (v > 0377) {
                        throw s.error(u("octal escape value ") + text + u(" outside of range 0-0o377"),
                                      int64_t(text.size()));
                    }
                    literal_text += char32_t(v);
                }
            }
            if (!isoctal) {
                addgroup(parse_int(text.substr(1), 10), int64_t(text.size()) - 1);
            }
        } else {
            uint32_t value = 0;
            if (simple_escape(c, value)) {
                literal_text += char32_t(value);
            } else {
                if (is_ascii_letter(c)) {
                    throw s.error(u("bad escape ") + token.text(), token.len);
                }
                literal_text += token.text();
            }
        }
    }
    if (!literal_text.empty()) {
        result.push_back(TemplateItem{-1, literal_text});
    }
    return result;
}

}  // namespace regex
}  // namespace lython
