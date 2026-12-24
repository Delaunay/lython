//
// The compiler: the parse tree to the words of a Program (CPython's re/_compiler.py applies the
// flags the same way: the flags of a group combine with the enclosing ones)
//

#include "regex/internal.h"

#include <random>

namespace lython {
namespace regex {

namespace detail {

namespace {

// the key of the checksums: programs are only accepted from this process
uint64_t process_key() {
    static uint64_t const key = []() {
        std::random_device rd;
        return (uint64_t(rd()) << 32) ^ uint64_t(rd()) ^ 0x9E3779B97F4A7C15ull;
    }();
    return key;
}

constexpr uint32_t TYPE_FLAGS = ASCII | LOCALE | UNICODE;

uint32_t combine_flags(uint32_t flags, uint32_t add_flags, uint32_t del_flags) {
    if (add_flags & TYPE_FLAGS) {
        flags &= ~TYPE_FLAGS;
    }
    return (flags | add_flags) & ~del_flags;
}

bool unicode_mode(uint32_t flags) { return (flags & UNICODE) && !(flags & LOCALE); }

struct Compiler {
    std::vector<int32_t> code;
    std::vector<Width>   group_widths;
    int                  repeats = 0;

    std::size_t emit(int32_t word) {
        code.push_back(word);
        return code.size() - 1;
    }
    void patch(std::size_t at, std::size_t target) { code[at] = int32_t(target); }

    static bool is_single(Seq const& seq) {
        if (seq.items.size() != 1) {
            return false;
        }
        Op op = seq.items[0].op;
        return op == Op::Literal || op == Op::NotLiteral || op == Op::Any || op == Op::In;
    }

    // a matcher of one character
    void single(Node const& node, uint32_t flags) {
        bool icase = (flags & IGNORECASE) != 0;
        bool uni   = unicode_mode(flags);
        switch (node.op) {
        case Op::Literal:
        case Op::NotLiteral: {
            bool lit = node.op == Op::Literal;
            if (icase) {
                emit(lit ? OP_CHAR_I : OP_NOT_CHAR_I);
                emit(int32_t(node.value));
                emit(uni ? 1 : 0);
            } else {
                emit(lit ? OP_CHAR : OP_NOT_CHAR);
                emit(int32_t(node.value));
            }
            return;
        }
        case Op::Any: emit((flags & DOTALL) ? OP_ANY_ALL : OP_ANY); return;
        case Op::In: {
            emit(OP_SET);
            emit((node.negate ? SET_NEGATE : 0) | (icase ? SET_ICASE : 0) | (uni ? SET_UNICODE : 0));
            emit(int32_t(node.set.size()));
            for (SetItem const& item: node.set) {
                emit(int32_t(item.kind));
                emit(int32_t(item.lo));
                emit(int32_t(item.hi));
            }
            return;
        }
        default: break;
        }
    }

    void seq(Seq const& s, uint32_t flags) {
        for (Node const& node: s.items) {
            this->node(node, flags);
        }
    }

    void repeat(Node const& node, uint32_t flags) {
        Seq const& item = node.subs[0];
        if (node.max == 0) {
            return;
        }
        int32_t kind = node.op == Op::MaxRepeat ? GREEDY : node.op == Op::MinRepeat ? LAZY : POSSESSIVE;
        if (is_single(item)) {
            emit(OP_REPEAT_ONE);
            emit(kind);
            emit(int32_t(node.min));
            emit(int32_t(node.max));
            std::size_t next = emit(0);
            single(item.items[0], flags);
            patch(next, code.size());
            return;
        }
        std::size_t atomic = 0;
        if (kind == POSSESSIVE) {
            emit(OP_ATOMIC);
            atomic = emit(0);
            kind   = GREEDY;
        }
        int32_t r = repeats++;
        emit(OP_REPEAT_INIT);
        emit(r);
        std::size_t test = emit(OP_REPEAT_TEST);
        emit(r);
        emit(int32_t(node.min));
        emit(int32_t(node.max));
        emit(kind);
        std::size_t exit = emit(0);
        emit(OP_REPEAT_BODY);
        emit(r);
        seq(item, flags);
        emit(OP_REPEAT_END);
        emit(r);
        emit(int32_t(test));
        patch(exit, code.size());
        if (atomic != 0) {
            emit(OP_SUCCEED);
            patch(atomic, code.size());
        }
    }

    void node(Node const& node, uint32_t flags) {
        switch (node.op) {
        case Op::Literal:
        case Op::NotLiteral:
        case Op::Any:
        case Op::In: single(node, flags); return;
        case Op::At: {
            int32_t kind = int32_t(node.value);
            if (flags & MULTILINE) {
                if (kind == AT_BEGINNING) {
                    kind = AT_BEGINNING_LINE;
                } else if (kind == AT_END) {
                    kind = AT_END_LINE;
                }
            }
            emit(OP_AT);
            emit(kind);
            emit(unicode_mode(flags) ? 1 : 0);
            return;
        }
        case Op::Branch: {
            std::vector<std::size_t> jumps;
            for (std::size_t i = 0; i < node.subs.size(); i++) {
                if (i + 1 < node.subs.size()) {
                    emit(OP_SPLIT);
                    std::size_t alt = emit(0);
                    seq(node.subs[i], flags);
                    emit(OP_JMP);
                    jumps.push_back(emit(0));
                    patch(alt, code.size());
                } else {
                    seq(node.subs[i], flags);
                }
            }
            for (std::size_t j: jumps) {
                patch(j, code.size());
            }
            return;
        }
        case Op::Subpattern: {
            uint32_t inner = combine_flags(flags, node.add_flags, node.del_flags);
            if (node.group >= 0) {
                emit(OP_SAVE);
                emit(2 * node.group);
            }
            seq(node.subs[0], inner);
            if (node.group >= 0) {
                emit(OP_SAVE);
                emit(2 * node.group + 1);
            }
            return;
        }
        case Op::MaxRepeat:
        case Op::MinRepeat:
        case Op::PossessiveRepeat: repeat(node, flags); return;
        case Op::GroupRef:
            emit(OP_GROUPREF);
            emit(int32_t(node.value));
            emit((flags & IGNORECASE) ? (unicode_mode(flags) ? 2 : 1) : 0);
            return;
        case Op::GroupRefExists: {
            emit(OP_GROUPREF_EXISTS);
            emit(int32_t(node.value));
            std::size_t no = emit(0);
            seq(node.subs[0], flags);
            if (node.has_no) {
                emit(OP_JMP);
                std::size_t end = emit(0);
                patch(no, code.size());
                seq(node.subs[1], flags);
                patch(end, code.size());
            } else {
                patch(no, code.size());
            }
            return;
        }
        case Op::Assert:
        case Op::AssertNot: {
            uint64_t w = 0;
            if (node.dir < 0) {
                Width width = detail::width(node.subs[0], group_widths);
                if (width.lo > 0xFFFFFFFFull) {
                    throw Error(ErrorKind::Pattern, "looks too much behind");
                }
                if (width.lo != width.hi) {
                    throw Error(ErrorKind::Pattern, "look-behind requires fixed-width pattern");
                }
                w = width.lo;
            }
            emit(OP_ASSERT);
            emit(node.dir < 0 ? 1 : 0);
            emit(node.op == Op::AssertNot ? 1 : 0);
            emit(int32_t(w));
            std::size_t next = emit(0);
            seq(node.subs[0], flags);
            emit(OP_SUCCEED);
            patch(next, code.size());
            return;
        }
        case Op::Atomic: {
            emit(OP_ATOMIC);
            std::size_t next = emit(0);
            seq(node.subs[0], flags);
            emit(OP_SUCCEED);
            patch(next, code.size());
            return;
        }
        }
    }
};

}  // namespace

uint64_t checksum(int32_t const* words, std::size_t size) {
    uint64_t h = process_key();
    for (std::size_t i = 0; i < size; i++) {
        if (i == H_CHECK_LO || i == H_CHECK_HI) {
            continue;
        }
        h ^= uint64_t(uint32_t(words[i]));
        h *= 0x100000001B3ull;
        h ^= h >> 29;
    }
    h ^= h >> 31;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 27;
    return h;
}

}  // namespace detail

uint32_t ProgramView::flags() const { return uint32_t(words[detail::H_FLAGS]); }
int      ProgramView::groups() const { return words[detail::H_GROUPS]; }

bool Program::check(int32_t const* words, std::size_t size) {
    using namespace detail;
    if (size < HEADER_SIZE || words[H_MAGIC] != MAGIC || std::size_t(words[H_SIZE]) != size - HEADER_SIZE) {
        return false;
    }
    uint64_t sum = checksum(words, size);
    return uint32_t(words[H_CHECK_LO]) == uint32_t(sum) && uint32_t(words[H_CHECK_HI]) == uint32_t(sum >> 32);
}

Compiled compile(std::u32string_view pattern, uint32_t flags, bool is_text, Unicode const& unicode) {
    using namespace detail;
    Parsed   parsed = parse(pattern, flags, is_text, unicode);
    Compiler compiler;
    compiler.group_widths = parsed.group_widths;
    compiler.code.resize(HEADER_SIZE);
    compiler.seq(parsed.seq, parsed.flags);
    compiler.emit(OP_MATCH);

    std::vector<int32_t>& words = compiler.code;
    words[H_MAGIC]              = MAGIC;
    words[H_FLAGS]              = int32_t(parsed.flags);
    words[H_GROUPS]             = parsed.groups - 1;
    words[H_REPEATS]            = compiler.repeats;
    words[H_TEXT]               = is_text ? 1 : 0;
    words[H_SIZE]               = int32_t(words.size() - HEADER_SIZE);
    uint64_t sum                = checksum(words.data(), words.size());
    words[H_CHECK_LO]           = int32_t(uint32_t(sum));
    words[H_CHECK_HI]           = int32_t(uint32_t(sum >> 32));

    Compiled out;
    out.program.words = std::move(words);
    out.flags         = parsed.flags;
    out.groups        = parsed.groups - 1;
    out.names         = std::move(parsed.names);
    return out;
}

}  // namespace regex
}  // namespace lython
