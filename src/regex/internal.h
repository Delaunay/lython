#pragma once

// The parse tree (python's sre_parse SubPattern) and the instructions of the programs

#include "regex/regex.h"

#include <memory>

namespace lython {
namespace regex {
namespace detail {

// Parse tree
// ----------

// the categories of \d \s \w (the class escapes)
enum Category : int32_t
{
    CAT_DIGIT,
    CAT_NOT_DIGIT,
    CAT_SPACE,
    CAT_NOT_SPACE,
    CAT_WORD,
    CAT_NOT_WORD,
};

// an item of a character set
struct SetItem {
    enum Kind : int32_t
    {
        Literal,
        Range,
        Cat,
    };
    Kind     kind;
    uint32_t lo;  // the literal, the start of the range or the category
    uint32_t hi;

    bool operator==(SetItem const& o) const { return kind == o.kind && lo == o.lo && hi == o.hi; }
};

// the positions of `AT` (^ $ \A \Z \b \B)
enum At : int32_t
{
    AT_BEGINNING,
    AT_BEGINNING_LINE,
    AT_BEGINNING_STRING,
    AT_END,
    AT_END_LINE,
    AT_END_STRING,
    AT_BOUNDARY,
    AT_NON_BOUNDARY,
};

enum class Op
{
    Literal,
    NotLiteral,
    Any,
    In,  // a set
    At,
    Branch,
    Subpattern,  // a group (or flags), subs[0]
    MaxRepeat,   // greedy
    MinRepeat,   // lazy
    PossessiveRepeat,
    GroupRef,
    GroupRefExists,  // subs[0]: yes, subs[1]: no (when has_no)
    Assert,          // dir, subs[0]
    AssertNot,
    Atomic,
};

struct Seq;

struct Node {
    Op       op;
    uint32_t value = 0;  // the literal, the AT position, the group of a reference
    // In
    std::vector<SetItem> set;
    bool                 negate = false;
    // repeats
    uint32_t min = 0;
    uint32_t max = 0;
    // Subpattern: the group (-1: none) and the flags turned on / off
    int      group     = -1;
    uint32_t add_flags = 0;
    uint32_t del_flags = 0;
    // Assert: 1 lookahead, -1 lookbehind
    int  dir    = 1;
    bool has_no = false;
    // the sub patterns (the alternatives of a Branch)
    std::vector<Seq> subs;

    Node(Op op): op(op) {}
};

constexpr uint64_t MAXWIDTH = uint64_t(1) << 62;

struct Seq {
    std::vector<Node> items;
};

struct Width {
    uint64_t lo = 0;
    uint64_t hi = 0;
};

// the result of the parser
struct Parsed {
    Seq                                         seq;
    uint32_t                                    flags = 0;
    int                                         groups = 1;  // with group 0
    std::vector<Width>                          group_widths;
    std::vector<std::pair<std::u32string, int>> names;
};

Parsed parse(std::u32string_view pattern, uint32_t flags, bool is_text, Unicode const& unicode);
Width  width(Seq const& seq, std::vector<Width> const& group_widths);

// Program
// -------
//
// header: magic, flags, groups, repeats, is_text, checksum (2 words), code size; the code
// follows. A jump target is an index of the code.

enum Header : int32_t
{
    H_MAGIC,
    H_FLAGS,
    H_GROUPS,
    H_REPEATS,
    H_TEXT,
    H_CHECK_LO,
    H_CHECK_HI,
    H_SIZE,
    HEADER_SIZE,
};

constexpr int32_t MAGIC = 0x4C595245;  // "LYRE"

enum OpCode : int32_t
{
    OP_MATCH,    // the end of the pattern
    OP_SUCCEED,  // the end of a lookaround or atomic group
    OP_CHAR,     // c
    OP_CHAR_I,   // c (ignoring case)
    OP_NOT_CHAR,
    OP_NOT_CHAR_I,
    OP_ANY,      // but \n
    OP_ANY_ALL,  // DOTALL
    OP_SET,      // mode n items[3 * n]   (mode: SET_NEGATE | SET_ICASE | SET_UNICODE)
    OP_AT,       // at unicode
    OP_JMP,      // target
    OP_SPLIT,    // alternative: continue after, the alternative when it fails
    OP_SAVE,     // slot
    OP_GROUPREF,          // group icase
    OP_GROUPREF_EXISTS,   // group no
    OP_REPEAT_ONE,        // kind min max next, then the single character matcher
    OP_REPEAT_INIT,       // r
    OP_REPEAT_TEST,       // r min max kind exit, then OP_REPEAT_BODY
    OP_REPEAT_BODY,       // r
    OP_REPEAT_END,        // r test
    OP_ASSERT,            // behind negate width next, then the sub pattern up to OP_SUCCEED
    OP_ATOMIC,            // next, then the sub pattern up to OP_SUCCEED
};

enum SetMode : int32_t
{
    SET_NEGATE  = 1,
    SET_ICASE   = 2,
    SET_UNICODE = 4,
};

enum RepeatKind : int32_t
{
    GREEDY,
    LAZY,
    POSSESSIVE,
};

uint64_t checksum(int32_t const* words, std::size_t size);

}  // namespace detail
}  // namespace regex
}  // namespace lython
