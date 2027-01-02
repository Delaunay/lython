#pragma once

//
// Regular expressions: python's `re` engine without an interpreter
//
//  * compile(): python's re syntax (sre_parse: groups, named groups, lookarounds, backrefs,
//    conditionals, atomic groups, lazy / possessive quantifiers, classes, inline flags) with its
//    error messages and positions, to a `Program`: flat 32 bit words (it can be stored as
//    bytes and run without being decoded again)
//  * match(): a backtracking matcher with an explicit stack (no recursion on the text: only the
//    lookarounds and atomic groups nest, as deep as the pattern), python's semantics for the
//    empty matches, lastindex, fullmatch, pos / endpos
//  * parse_template(): the replacement templates of sub() (\1, \g<name>, escapes)
//  * `Regex`: compile + match + sub on UTF-8 strings, for C++ code
//
// The text is a sequence of code units: the code points of a str (uint32_t, or uint8_t when
// they are all ASCII) or the bytes of a bytes object. The positions are indexes of code units
// (python's character indexes). The character classes and case mapping beyond ASCII come from a
// `Unicode` table of functions (the VM gives its own, the default one knows latin-1, greek and
// cyrillic).
//
// There is no global state: a Program is immutable, a match uses its own stack.
//

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lython {
namespace regex {

// python's re flags
enum Flag : uint32_t
{
    TEMPLATE   = 1,
    IGNORECASE = 2,
    LOCALE     = 4,
    MULTILINE  = 8,
    DOTALL     = 16,
    UNICODE    = 32,
    VERBOSE    = 64,
    DEBUG      = 128,
    ASCII      = 256,
};

constexpr uint32_t MAXREPEAT = 0xFFFFFFFFu;  // _sre.MAXREPEAT: no upper bound
constexpr uint32_t MAXGROUPS = 0x3FFFFFFFu;  // _sre.MAXGROUPS

// The python exception of an error
enum class ErrorKind
{
    Pattern,   // re.error(message, pattern, pos)
    Overflow,  // OverflowError: the repetition number is too large
    Value,     // ValueError: incompatible flags
    Index,     // IndexError: unknown group name of a template
    Recursion, // RecursionError: the groups nest too deeply (python's parser recursion)
};

struct Error: public std::exception {
    Error(ErrorKind kind, std::string message, int64_t pos = -1): kind(kind), message(std::move(message)), pos(pos) {}

    const char* what() const noexcept override { return message.c_str(); }

    ErrorKind   kind;
    std::string message;  // UTF-8
    int64_t     pos;      // the index in the pattern (or template), -1: none (python's None)
};

// The unicode character classes and case mapping of the non ASCII characters (the ASCII ones
// are built in)
struct Unicode {
    bool (*is_word)(uint32_t c);   // str.isalnum()
    bool (*is_digit)(uint32_t c);  // str.isdecimal()
    bool (*is_space)(uint32_t c);  // str.isspace()
    uint32_t (*lower)(uint32_t c);
    uint32_t (*upper)(uint32_t c);
};

Unicode const& default_unicode();

// A compiled pattern: a header (flags, groups, ...) and the code
struct ProgramView {
    int32_t const* words = nullptr;
    std::size_t    size  = 0;

    uint32_t flags() const;
    int      groups() const;  // the capturing groups (python's Pattern.groups)
};

struct Program {
    std::vector<int32_t> words;

    ProgramView view() const { return ProgramView{words.data(), words.size()}; }

    // words received from elsewhere (bytes stored by the VM) are a program made by compile()
    // in this process: false for anything else (they are never run)
    static bool check(int32_t const* words, std::size_t size);
};

struct Compiled {
    Program  program;
    uint32_t flags  = 0;  // python's Pattern.flags (the inline flags and UNICODE of str)
    int      groups = 0;
    // the named groups in the order of their definition (python's groupindex)
    std::vector<std::pair<std::u32string, int>> names;
};

// python's re.compile: `pattern` is the code points of a str (is_text) or the bytes of a bytes
// pattern. Throws Error
Compiled compile(std::u32string_view pattern, uint32_t flags, bool is_text,
                 Unicode const& unicode = default_unicode());

enum class Mode
{
    Match,      // at pos
    Search,     // at pos or after
    FullMatch,  // at pos, up to end
};

struct Captures {
    // start, end of the match then of each group (-1: the group did not match)
    std::vector<int64_t> spans;
    int                  lastindex = -1;  // python's Match.lastindex, -1: None
};

// The work of a match, in steps of the budget of the host that runs it (rvm/vm.h, VM::step):
// a backtracking matcher has no safe point of its own, a catastrophic pattern (`re.match("(a+)+b",
// "a" * 40)`) explores more paths than there are atoms in the universe. `budget` is the number of
// steps the match may take, 0 when the host set none: past it the match stops and reports
// `exhausted` (the run of the host stops at its next safe point, VM::check_limits).
struct Budget {
    int64_t steps = 0;
    bool    exhausted = false;
    // the instructions the match ran (the matcher counts them): what the host charges to the
    // budget of the run when the match is over
    int64_t work = 0;
    // the wall time the match may take (the deadline of the run of the host, rvm/vm.h
    // VM::wait_deadline): the epoch when the host has none. The matcher reads the clock every
    // 64 instructions like it reads the steps, so a catastrophic pattern of a run with a wall
    // time limit stops at its deadline and not at the bound of the steps above
    std::chrono::steady_clock::time_point deadline;
    // the match ran past its deadline (Budget::deadline): the run of the host stops with its
    // wall time limit at its next safe point
    bool timed_out = false;
};

// A match of the program in text[0, end) from pos (python's pattern.match / search / fullmatch
// (string, pos, endpos)). must_advance: an empty match at pos is not a match (the iteration of
// findall / sub / split after an empty match)
bool match(ProgramView program, uint8_t const* text, std::size_t end, std::size_t pos, Mode mode,
           bool must_advance, Captures& out, Unicode const& unicode = default_unicode());
bool match(ProgramView program, char32_t const* text, std::size_t end, std::size_t pos, Mode mode,
           bool must_advance, Captures& out, Unicode const& unicode = default_unicode());

// the same, under a work budget (Budget::steps: 0 keeps no bound)
bool match(ProgramView program, uint8_t const* text, std::size_t end, std::size_t pos, Mode mode,
           bool must_advance, Captures& out, Unicode const& unicode, Budget& budget);
bool match(ProgramView program, char32_t const* text, std::size_t end, std::size_t pos, Mode mode,
           bool must_advance, Captures& out, Unicode const& unicode, Budget& budget);

// The replacement template of sub(): literal text and group references
struct TemplateItem {
    int            group = -1;  // a group reference, -1: the literal
    std::u32string literal;
};
// python's re._parser.parse_template (`names`: the named groups of the pattern). Throws Error
std::vector<TemplateItem> parse_template(std::u32string_view repl, bool is_text, int groups,
                                         std::vector<std::pair<std::u32string, int>> const& names,
                                         Unicode const& unicode = default_unicode());

// UTF-8 <-> code points
std::u32string utf8_decode(std::string_view text);
std::string    utf8_encode(std::u32string_view text);

// A regular expression on UTF-8 strings (the positions are code point indexes)
class Regex {
  public:
    struct Match {
        std::vector<int64_t>     spans;   // as Captures::spans
        std::vector<std::string> groups;  // the text of the match then of each group ("" when unset)
        int                      lastindex = -1;

        int64_t            start(int group = 0) const { return spans[2 * group]; }
        int64_t            end(int group = 0) const { return spans[2 * group + 1]; }
        bool               matched(int group) const { return spans[2 * group] >= 0; }
        std::string const& operator[](int group) const { return groups[group]; }
    };

    explicit Regex(std::string_view pattern, uint32_t flags = 0, Unicode const& unicode = default_unicode());

    uint32_t flags() const { return compiled_.flags; }
    int      groups() const { return compiled_.groups; }
    // the number of a named group, -1 when there is none
    int group_index(std::string_view name) const;

    bool match(std::string_view text, Match& out, std::size_t pos = 0) const;
    bool search(std::string_view text, Match& out, std::size_t pos = 0) const;
    bool fullmatch(std::string_view text, Match& out, std::size_t pos = 0) const;
    // every non overlapping match (python's finditer)
    std::vector<Match> find_all(std::string_view text) const;
    // python's sub: `repl` is a template (\1, \g<name>), count 0: every match
    std::string sub(std::string_view repl, std::string_view text, std::size_t count = 0) const;
    std::vector<std::string> split(std::string_view text, std::size_t maxsplit = 0) const;

  private:
    bool run(std::u32string const& text, std::size_t pos, Mode mode, bool must_advance, Match& out) const;

    Compiled       compiled_;
    Unicode const* unicode_;
};

}  // namespace regex
}  // namespace lython
