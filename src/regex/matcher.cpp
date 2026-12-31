//
// The matcher: a backtracking interpreter of the programs with an explicit stack
//
// The stack holds the choice points (where to resume when what follows fails) and the undo
// records of the state (the group slots, lastindex, the counters of the repeats): failing pops
// to the last choice point, undoing the changes made since. A lookaround or an atomic group runs
// its sub program in a nested run(); on success its choice points are dropped (its undo records
// stay: the changes are undone when the enclosing match backtracks past them).
//

#include "regex/internal.h"

#include <algorithm>

namespace lython {
namespace regex {

namespace detail {

namespace {

bool ascii_word(uint32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
uint32_t ascii_lower(uint32_t c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
uint32_t ascii_upper(uint32_t c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

struct Entry {
    enum Type : int32_t
    {
        Choice,      // resume at pc, pos = a
        RepeatMax,   // the greedy REPEAT_ONE at pc: start = a, count = b
        RepeatMin,   // the lazy one
        UndoSlot,    // slots[pc] = a
        UndoLast,    // lastindex = a
        UndoCount,   // counts[pc] = a
        UndoLastPos  // lastpos[pc] = a
    };
    Type    type;
    int32_t pc;
    int64_t a;
    int64_t b;
};

template <typename CharT>
struct Matcher {
    int32_t const*  code;
    CharT const*    text;
    int64_t         end;
    Unicode const&  unicode;
    bool            fullmatch    = false;
    bool            must_advance = false;
    int64_t         search_start = 0;

    std::vector<int64_t> slots;
    int64_t              lastindex = -1;
    std::vector<int64_t> counts;
    std::vector<int64_t> lastpos;
    std::vector<Entry>   stack;
    // the work of the match (regex::Budget): the steps the host lets this match take. The
    // backtracking has no safe point of its own, so the counter is read every 64 instructions
    // (a match of a pattern that is not catastrophic never comes near it). The matcher spends the
    // budget itself (rvm/re.cpp does not charge it again)
    Budget* budget = nullptr;
    int64_t steps  = 0;
    Matcher(int32_t const* code, CharT const* text, int64_t end, Unicode const& unicode):
        code(code), text(text), end(end), unicode(unicode) {}

    // one instruction: false when the work of the match is over (Budget::exhausted)
    bool tick() {
        if (budget == nullptr) {
            return true;
        }
        if (++steps >= 64) {
            steps = 0;
            if (budget->deadline.time_since_epoch().count() != 0 &&
                std::chrono::steady_clock::now() >= budget->deadline) {
                // the wall time of the run is over: the match stops here and the run stops with
                // its wall time limit at its next safe point (rvm/re.cpp)
                budget->timed_out = true;
                budget->exhausted = true;
                return false;
            }
            if (budget->steps <= 0) {
                // the work of the match is over: a match that spent the budget of the run stops it
                // at its next safe point, a match that spent the bound of a VM without budget does
                // not match (rvm/re.cpp)
                budget->exhausted = true;
                return false;
            }
            // the matcher spends the budget of the host itself: the run is not charged again
            // (rvm/re.cpp). The work of a tick is the 64 instructions of the run() loop it counts,
            // charged to the budget of the run when the match is over (rvm/re.cpp, VM::work)
            budget->steps -= 1;
            budget->work += 64;
        } else if (budget->exhausted) {
            // the work of the match is over: no other start is tried (a search of a long subject
            // tries one attempt per position)
            return false;
        }
        return true;
    }

    uint32_t lower(uint32_t c, bool uni) const { return c < 0x80 ? ascii_lower(c) : uni ? unicode.lower(c) : c; }
    uint32_t upper(uint32_t c, bool uni) const { return c < 0x80 ? ascii_upper(c) : uni ? unicode.upper(c) : c; }

    bool equal_icase(uint32_t ch, uint32_t c, bool uni) const {
        if (ch == c) {
            return true;
        }
        return lower(ch, uni) == lower(c, uni) || upper(ch, uni) == upper(c, uni);
    }

    bool is_word(uint32_t c, bool uni) const { return c < 0x80 ? ascii_word(c) : uni && unicode.is_word(c); }

    bool category(int32_t cat, uint32_t c, bool uni) const {
        switch (cat) {
        case CAT_DIGIT: return c < 0x80 ? (c >= '0' && c <= '9') : uni && unicode.is_digit(c);
        case CAT_NOT_DIGIT: return !category(CAT_DIGIT, c, uni);
        case CAT_SPACE:
            if (c < 0x80) {
                return c == ' ' || (c >= '\t' && c <= '\r') || (uni && c >= 0x1C && c <= 0x1F);
            }
            return uni && unicode.is_space(c);
        case CAT_NOT_SPACE: return !category(CAT_SPACE, c, uni);
        case CAT_WORD: return is_word(c, uni);
        case CAT_NOT_WORD: return !is_word(c, uni);
        default: return false;
        }
    }

    bool in_items(int32_t const* items, int32_t n, uint32_t c, bool uni) const {
        for (int32_t i = 0; i < n; i++) {
            int32_t const* item = items + 3 * i;
            switch (item[0]) {
            case SetItem::Literal:
                if (c == uint32_t(item[1])) {
                    return true;
                }
                break;
            case SetItem::Range:
                if (c >= uint32_t(item[1]) && c <= uint32_t(item[2])) {
                    return true;
                }
                break;
            default:
                if (category(item[1], c, uni)) {
                    return true;
                }
            }
        }
        return false;
    }

    bool in_set(int32_t const* op, uint32_t c) const {
        int32_t mode = op[1];
        int32_t n    = op[2];
        bool    uni  = (mode & SET_UNICODE) != 0;
        bool    r    = in_items(op + 3, n, c, uni);
        if (!r && (mode & SET_ICASE)) {
            uint32_t l = lower(c, uni);
            r          = l != c && in_items(op + 3, n, l, uni);
            if (!r) {
                uint32_t up = upper(c, uni);
                r           = up != c && in_items(op + 3, n, up, uni);
            }
        }
        return (mode & SET_NEGATE) ? !r : r;
    }

    // the single character matcher at pc
    bool single(int32_t pc, uint32_t c) const {
        int32_t const* op = code + pc;
        switch (op[0]) {
        case OP_CHAR: return c == uint32_t(op[1]);
        case OP_NOT_CHAR: return c != uint32_t(op[1]);
        case OP_CHAR_I: return equal_icase(c, uint32_t(op[1]), op[2] != 0);
        case OP_NOT_CHAR_I: return !equal_icase(c, uint32_t(op[1]), op[2] != 0);
        case OP_ANY: return c != '\n';
        case OP_ANY_ALL: return true;
        case OP_SET: return in_set(op, c);
        default: return false;
        }
    }

    bool at(int32_t kind, bool uni, int64_t pos) const {
        switch (kind) {
        case AT_BEGINNING:
        case AT_BEGINNING_STRING: return pos == 0;
        case AT_BEGINNING_LINE: return pos == 0 || text[pos - 1] == '\n';
        case AT_END: return pos == end || (pos + 1 == end && text[pos] == '\n');
        case AT_END_LINE: return pos == end || text[pos] == '\n';
        case AT_END_STRING: return pos == end;
        case AT_BOUNDARY:
        case AT_NON_BOUNDARY: {
            if (end == 0) {
                return false;
            }
            bool before = pos > 0 && is_word(uint32_t(text[pos - 1]), uni);
            bool after  = pos < end && is_word(uint32_t(text[pos]), uni);
            return kind == AT_BOUNDARY ? before != after : before == after;
        }
        default: return false;
        }
    }

    void set_slot(int32_t slot, int64_t pos) {
        stack.push_back(Entry{Entry::UndoSlot, slot, slots[std::size_t(slot)], 0});
        slots[std::size_t(slot)] = pos;
        if (slot & 1) {
            stack.push_back(Entry{Entry::UndoLast, 0, lastindex, 0});
            lastindex = slot / 2;
        }
    }
    void set_count(int32_t r, int64_t value) {
        stack.push_back(Entry{Entry::UndoCount, r, counts[std::size_t(r)], 0});
        counts[std::size_t(r)] = value;
    }
    void set_lastpos(int32_t r, int64_t value) {
        stack.push_back(Entry{Entry::UndoLastPos, r, lastpos[std::size_t(r)], 0});
        lastpos[std::size_t(r)] = value;
    }

    // drops the choice points above base (keeps the undo records)
    void cut(std::size_t base) {
        std::size_t out = base;
        for (std::size_t i = base; i < stack.size(); i++) {
            Entry::Type t = stack[i].type;
            if (t != Entry::Choice && t != Entry::RepeatMax && t != Entry::RepeatMin) {
                stack[out++] = stack[i];
            }
        }
        stack.resize(out);
    }

    // undoes everything above base
    void unwind(std::size_t base) {
        while (stack.size() > base) {
            Entry e = stack.back();
            stack.pop_back();
            undo(e);
        }
    }

    bool undo(Entry const& e) {
        switch (e.type) {
        case Entry::UndoSlot: slots[std::size_t(e.pc)] = e.a; return true;
        case Entry::UndoLast: lastindex = e.a; return true;
        case Entry::UndoCount: counts[std::size_t(e.pc)] = e.a; return true;
        case Entry::UndoLastPos: lastpos[std::size_t(e.pc)] = e.a; return true;
        default: return false;
        }
    }

    // the literal the code at pc starts with (a fast check of the greedy repeats), -1: none
    int64_t literal_at(int32_t pc) const { return code[pc] == OP_CHAR ? int64_t(uint32_t(code[pc + 1])) : -1; }

    // runs the code from pc at pos: true when it reaches OP_MATCH / OP_SUCCEED (`out`: the end)
    bool run(int32_t pc, int64_t pos, int64_t& out) {
        std::size_t const base = stack.size();
        for (;;) {
            if (!tick()) {
                return false;
            }
            int32_t const* op = code + pc;
            switch (op[0]) {
            case OP_MATCH:
                if ((fullmatch && pos != end) || (must_advance && pos == search_start)) {
                    goto fail;
                }
                out = pos;
                return true;
            case OP_SUCCEED: out = pos; return true;
            case OP_CHAR:
                if (pos < end && uint32_t(text[pos]) == uint32_t(op[1])) {
                    pos += 1;
                    pc += 2;
                    continue;
                }
                goto fail;
            case OP_NOT_CHAR:
                if (pos < end && uint32_t(text[pos]) != uint32_t(op[1])) {
                    pos += 1;
                    pc += 2;
                    continue;
                }
                goto fail;
            case OP_CHAR_I:
            case OP_NOT_CHAR_I:
                if (pos < end && single(pc, uint32_t(text[pos]))) {
                    pos += 1;
                    pc += 3;
                    continue;
                }
                goto fail;
            case OP_ANY:
                if (pos < end && text[pos] != '\n') {
                    pos += 1;
                    pc += 1;
                    continue;
                }
                goto fail;
            case OP_ANY_ALL:
                if (pos < end) {
                    pos += 1;
                    pc += 1;
                    continue;
                }
                goto fail;
            case OP_SET:
                if (pos < end && in_set(op, uint32_t(text[pos]))) {
                    pos += 1;
                    pc += 3 + 3 * op[2];
                    continue;
                }
                goto fail;
            case OP_AT:
                if (at(op[1], op[2] != 0, pos)) {
                    pc += 3;
                    continue;
                }
                goto fail;
            case OP_JMP: pc = op[1]; continue;
            case OP_SPLIT:
                stack.push_back(Entry{Entry::Choice, op[1], pos, 0});
                pc += 2;
                continue;
            case OP_SAVE:
                set_slot(op[1], pos);
                pc += 2;
                continue;
            case OP_GROUPREF: {
                int64_t s = slots[std::size_t(2 * op[1])];
                int64_t e = slots[std::size_t(2 * op[1] + 1)];
                if (s < 0 || e < 0) {
                    goto fail;
                }
                int64_t n = e - s;
                if (pos + n > end) {
                    goto fail;
                }
                for (int64_t i = 0; i < n; i++) {
                    uint32_t a = uint32_t(text[s + i]);
                    uint32_t b = uint32_t(text[pos + i]);
                    if (op[2] == 0 ? a != b : !equal_icase(b, a, op[2] == 2)) {
                        goto fail;
                    }
                }
                pos += n;
                pc += 3;
                continue;
            }
            case OP_GROUPREF_EXISTS:
                if (slots[std::size_t(2 * op[1])] >= 0 && slots[std::size_t(2 * op[1] + 1)] >= 0) {
                    pc += 3;
                } else {
                    pc = op[2];
                }
                continue;
            case OP_REPEAT_ONE: {
                int32_t  kind  = op[1];
                uint32_t min   = uint32_t(op[2]);
                uint32_t max   = uint32_t(op[3]);
                int32_t  next  = op[4];
                int32_t  item  = pc + 5;
                int64_t  avail = end - pos;
                int64_t  limit = max == MAXREPEAT ? avail : std::min<int64_t>(avail, max);
                if (kind == LAZY) {
                    int64_t count = 0;
                    while (count < int64_t(min)) {
                        if (count >= avail || !single(item, uint32_t(text[pos + count]))) {
                            goto fail;
                        }
                        // the work of a long repeat is charged too: `(a+)*` of a long subject
                        if ((count & 1023) == 1023 && !tick()) {
                            return false;
                        }
                        count += 1;
                    }
                    if (count < limit) {
                        stack.push_back(Entry{Entry::RepeatMin, pc, pos, count});
                    }
                    pos += count;
                    pc = next;
                    continue;
                }
                int64_t count = 0;
                while (count < limit && single(item, uint32_t(text[pos + count]))) {
                    // the work of a long repeat is charged too: `(a+)*` of a long subject
                    if ((count & 1023) == 1023 && !tick()) {
                        return false;
                    }
                    count += 1;
                }
                if (!tick()) {
                    return false;
                }
                if (count < int64_t(min)) {
                    goto fail;
                }
                if (kind == GREEDY && count > int64_t(min)) {
                    int64_t lit = literal_at(next);
                    if (lit >= 0) {
                        // the next literal must follow: skip the counts where it does not
                        while (count >= int64_t(min) && (pos + count >= end || uint32_t(text[pos + count]) != uint64_t(lit))) {
                            count -= 1;
                        }
                        if (count < int64_t(min)) {
                            goto fail;
                        }
                    }
                    if (count > int64_t(min)) {
                        stack.push_back(Entry{Entry::RepeatMax, pc, pos, count});
                    }
                }
                pos += count;
                pc = next;
                continue;
            }
            case OP_REPEAT_INIT:
                set_count(op[1], 0);
                set_lastpos(op[1], -1);
                pc += 2;
                continue;
            case OP_REPEAT_TEST: {
                int32_t  r     = op[1];
                int64_t  c     = counts[std::size_t(r)];
                uint32_t min   = uint32_t(op[2]);
                uint32_t max   = uint32_t(op[3]);
                int32_t  exit  = op[5];
                int32_t  body  = pc + 6;
                if (!tick()) {
                    return false;
                }
                if (c < int64_t(min)) {
                    pc = body;
                } else if (lastpos[std::size_t(r)] == pos || (max != MAXREPEAT && c >= int64_t(max))) {
                    // the last iteration matched the empty string, or the maximum is reached
                    pc = exit;
                } else if (op[4] == GREEDY) {
                    stack.push_back(Entry{Entry::Choice, exit, pos, 0});
                    pc = body;
                } else {
                    stack.push_back(Entry{Entry::Choice, body, pos, 0});
                    pc = exit;
                }
                continue;
            }
            case OP_REPEAT_BODY:
                set_lastpos(op[1], pos);
                pc += 2;
                continue;
            case OP_REPEAT_END:
                set_count(op[1], counts[std::size_t(op[1])] + 1);
                pc = op[2];
                continue;
            case OP_ASSERT: {
                bool    behind = op[1] != 0;
                bool    negate = op[2] != 0;
                int64_t width  = int64_t(uint32_t(op[3]));
                int32_t next   = op[4];
                bool    ok     = false;
                std::size_t mark = stack.size();
                if (!behind || pos >= width) {
                    int64_t sub_end = 0;
                    ok              = run(pc + 5, behind ? pos - width : pos, sub_end);
                }
                if (ok == negate) {
                    if (ok) {
                        unwind(mark);
                    }
                    goto fail;
                }
                if (ok) {
                    cut(mark);
                }
                pc = next;
                continue;
            }
            case OP_ATOMIC: {
                std::size_t mark    = stack.size();
                int64_t     sub_end = 0;
                if (!run(pc + 2, pos, sub_end)) {
                    goto fail;
                }
                cut(mark);
                pos = sub_end;
                pc  = op[1];
                continue;
            }
            default: return false;
            }

        fail:
            for (;;) {
                if (stack.size() <= base) {
                    return false;
                }
                Entry e = stack.back();
                stack.pop_back();
                if (undo(e)) {
                    continue;
                }
                if (e.type == Entry::Choice) {
                    pc  = e.pc;
                    pos = e.a;
                    break;
                }
                int32_t const* rop  = code + e.pc;
                uint32_t       min  = uint32_t(rop[2]);
                uint32_t       max  = uint32_t(rop[3]);
                int32_t        next = rop[4];
                int64_t        start = e.a;
                int64_t        count = e.b;
                if (e.type == Entry::RepeatMax) {
                    count -= 1;
                    int64_t lit = literal_at(next);
                    if (lit >= 0) {
                        while (count >= int64_t(min) && (start + count >= end || uint32_t(text[start + count]) != uint64_t(lit))) {
                            count -= 1;
                        }
                    }
                    if (count < int64_t(min)) {
                        continue;
                    }
                    if (count > int64_t(min)) {
                        stack.push_back(Entry{Entry::RepeatMax, e.pc, start, count});
                    }
                } else {
                    // lazy: one more item
                    if (start + count >= end || !single(e.pc + 5, uint32_t(text[start + count]))) {
                        continue;
                    }
                    count += 1;
                    if (max == MAXREPEAT || count < int64_t(max)) {
                        stack.push_back(Entry{Entry::RepeatMin, e.pc, start, count});
                    }
                }
                pos = start + count;
                pc  = next;
                break;
            }
        }
    }

    bool attempt(int64_t start, Captures& out) {
        std::fill(slots.begin(), slots.end(), -1);
        lastindex = -1;
        stack.clear();
        int64_t stop = 0;
        if (!run(HEADER_SIZE, start, stop)) {
            return false;
        }
        out.spans.assign(slots.size(), -1);
        out.spans[0] = start;
        out.spans[1] = stop;
        for (std::size_t i = 2; i < slots.size(); i += 2) {
            if (slots[i] >= 0 && slots[i + 1] >= 0) {
                out.spans[i]     = slots[i];
                out.spans[i + 1] = slots[i + 1];
            }
        }
        out.lastindex = int(lastindex);
        return true;
    }
};

template <typename CharT>
bool match_text(ProgramView program, CharT const* text, std::size_t end, std::size_t pos, Mode mode, bool must_advance,
                Captures& out, Unicode const& unicode, Budget* budget) {
    if (pos > end) {
        return false;
    }
    Matcher<CharT> m(program.words, text, int64_t(end), unicode);
    m.budget       = budget;
    m.fullmatch    = mode == Mode::FullMatch;
    m.must_advance = must_advance;
    m.search_start = int64_t(pos);
    m.slots.assign(std::size_t(2 * (program.groups() + 1)), -1);
    m.counts.assign(std::size_t(program.words[H_REPEATS]), 0);
    m.lastpos.assign(std::size_t(program.words[H_REPEATS]), -1);
    if (mode != Mode::Search) {
        return m.attempt(int64_t(pos), out);
    }
    int32_t const* first = program.words + HEADER_SIZE;
    // anchored at the start of the string: one attempt
    if (first[0] == OP_AT && (first[1] == AT_BEGINNING || first[1] == AT_BEGINNING_STRING)) {
        return m.attempt(int64_t(pos), out);
    }
    for (std::size_t start = pos; start <= end; start++) {
        // the work of the match is over: no other start is tried (regex::Budget)
        if (budget != nullptr && budget->exhausted) {
            return false;
        }
        if (first[0] == OP_CHAR) {
            // the first character is a literal: jump to its next occurrence
            uint32_t c = uint32_t(first[1]);
            while (start < end && uint32_t(text[start]) != c) {
                start++;
            }
            if (start >= end) {
                return false;
            }
        }
        if (m.attempt(int64_t(start), out)) {
            return true;
        }
    }
    return false;
}

}  // namespace

}  // namespace detail

bool match(ProgramView program, uint8_t const* text, std::size_t end, std::size_t pos, Mode mode, bool must_advance,
           Captures& out, Unicode const& unicode) {
    return detail::match_text(program, text, end, pos, mode, must_advance, out, unicode, nullptr);
}

bool match(ProgramView program, char32_t const* text, std::size_t end, std::size_t pos, Mode mode, bool must_advance,
           Captures& out, Unicode const& unicode) {
    return detail::match_text(program, text, end, pos, mode, must_advance, out, unicode, nullptr);
}

bool match(ProgramView program, uint8_t const* text, std::size_t end, std::size_t pos, Mode mode, bool must_advance,
           Captures& out, Unicode const& unicode, Budget& budget) {
    return detail::match_text(program, text, end, pos, mode, must_advance, out, unicode, &budget);
}

bool match(ProgramView program, char32_t const* text, std::size_t end, std::size_t pos, Mode mode, bool must_advance,
           Captures& out, Unicode const& unicode, Budget& budget) {
    return detail::match_text(program, text, end, pos, mode, must_advance, out, unicode, &budget);
}

}  // namespace regex
}  // namespace lython
