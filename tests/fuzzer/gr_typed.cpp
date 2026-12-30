#include "libtest_fuzzer.h"

//
// Typed mode: a small subset of python whose programs parse, pass sema --strict, run, and
// print exactly one line, the same one as CPython.
//
//  * the names are fixed and bound by the prologue: `i0..i2: int`, `s0..s1: str`,
//    `f0, f1: (int) -> int`
//  * an expression only combines operands of one type; no `**`, `/` or shifts
//  * `//`, `%` and `*` take a literal 1..9 on the right (no ZeroDivisionError, no squaring)
//    and `str` only concatenates a literal, so values grow linearly with the iterations
//  * loops run at most 3 times and their bodies are simple statements (no nested loops)
//  * the only `print` is the last statement
//
namespace lython {
namespace grammar {

namespace {

Branch* int_expr();
Branch* stmt();

// one of the literals lo..hi
void literal(Builder& self, int lo, int hi) {
    self.either();
    for (int i = lo; i <= hi; i++) {
        self.atom(std::to_string(i));
    }
    self.end();
}

Branch* nonzero() {
    return Builder::make("typed_nonzero", [](Builder& self) { literal(self, 1, 9); });
}

Branch* small() {
    return Builder::make("typed_small", [](Builder& self) { literal(self, 1, 3); });
}

Branch* int_atom() {
    return Builder::make("typed_int_atom", [](Builder& self) {
        self.either()
            .group().expect(nonzero()).end()
            .group().expect(nonzero()).expect(Builder::make("typed_digit", [](Builder& self) {
                literal(self, 0, 9);
            })).end()
            .atom("0")
            .atom("i0").atom("i1").atom("i2")
        .end();
    });
}

Branch* int_operand() {
    return Builder::make("typed_int_operand", [](Builder& self) {
        self.either()
            .expect(int_atom()).weight(4)
            .group().atom("(").expect(int_expr()).atom(")").end()
        .end();
    });
}

Branch* cmp_op() {
    return Builder::make("typed_compop", [](Builder& self) {
        self.either()
            .keyword("==").keyword("!=").keyword("<").keyword("<=").keyword(">").keyword(">=")
        .end();
    });
}

Branch* int_expr() {
    return Builder::make("typed_int_expr", [](Builder& self) {
        self.either()
            .expect(int_atom()).weight(4)
            .group().expect(int_operand()).either().keyword("+").keyword("-").end()
                .expect(int_operand()).end().weight(3)
            .group().expect(int_operand()).either().keyword("*").keyword("//").keyword("%").end()
                .expect(nonzero()).end().weight(2)
            .group().atom("-").expect(int_operand()).end()
            .group().either().atom("f0").atom("f1").end()
                .atom("(").expect(int_expr()).atom(")").end()
        .end();
    });
}

Branch* str_lit() {
    return Builder::make("typed_str_lit", [](Builder& self) {
        self.either().atom("\"\"").atom("\"a\"").atom("\"bc\"").atom("\"x y\"").end();
    });
}

Branch* str_operand() {
    return Builder::make("typed_str_operand", [](Builder& self) {
        self.either().expect(str_lit()).atom("s0").atom("s1").end();
    });
}

Branch* str_expr() {
    return Builder::make("typed_str_expr", [](Builder& self) {
        self.either()
            .expect(str_operand()).weight(3)
            .group().expect(str_operand()).keyword("+").expect(str_lit()).end()
            .group().expect(str_lit()).keyword("*").expect(small()).end()
        .end();
    });
}

Branch* bool_expr() {
    return Builder::make("typed_bool_expr", [](Builder& self) {
        self.either()
            .group().expect(int_operand()).expect(cmp_op()).expect(int_operand()).end().weight(4)
            .group().expect(str_operand()).expect(cmp_op()).expect(str_operand()).end()
            .group().expect(bool_expr()).either().keyword("and").keyword("or").end()
                .expect(bool_expr()).end()
            .group().keyword("not").expect(bool_expr()).end()
        .end();
    });
}

// i0: int = <int>, i0 = <int>, i0 += <int>, the same for str, pass
Branch* simple() {
    return Builder::make("typed_simple", [](Builder& self) {
        self.either()
            .group().either().atom("i0").atom("i1").atom("i2").end()
                .either().atom(": int = ").atom(" = ").keyword("+=").keyword("-=").end()
                .expect(int_expr()).end().weight(4)
            .group().either().atom("s0").atom("s1").end()
                .either().atom(": str = ").atom(" = ").keyword("+=").end()
                .expect(str_lit()).end()
            .group().either().atom("s0").atom("s1").end()
                .either().atom(": str = ").atom(" = ").end()
                .expect(str_expr()).end()
            .keyword("pass")
        .end()
        .newline();
    });
}

// : NEWLINE INDENT simple+
Branch* loop_body() {
    return Builder::make("typed_loop_body", [](Builder& self) {
        self.atom(":").newline().indent().one_or_more(3).expect(simple()).end().end();
    });
}

// : NEWLINE INDENT statement+
Branch* stmt_block() {
    return Builder::make("typed_block", [](Builder& self) {
        self.atom(":").newline().indent().one_or_more(3).expect(stmt()).end().end();
    });
}

Branch* stmt() {
    return Builder::make("typed_stmt", [](Builder& self) {
        self.either()
            .expect(simple()).weight(4)
            // if / elif / else
            .group().keyword("if").expect(bool_expr()).expect(stmt_block())
                .multiple(2).keyword("elif").expect(bool_expr()).expect(stmt_block()).end()
                .option().keyword("else").expect(stmt_block()).end()
            .end()
            // the counter goes down first: the loop always ends
            .group().atom("w: int = ").expect(small()).newline()
                .keyword("while").atom("w > 0").atom(":").newline()
                .indent().atom("w -= 1").newline().none_or_more(2).expect(simple()).end().end()
            .end()
            .group().keyword("for").atom("k").keyword("in").atom("range(").expect(small())
                .atom(")").expect(loop_body()).end()
        .end();
    });
}

// def f0(a: int) -> int: return a <op> <atom>
Branch* def(char const* name) {
    return Builder::make(Str("typed_def_") + name, [name](Builder& self) {
        self.keyword("def").atom(name).atom("(a: int) -> int:").newline()
            .indent().keyword("return").atom("a")
                .either().keyword("+").keyword("-").end().expect(int_atom()).newline()
            .end();
    });
}

}  // namespace

Branch* typed_atom() { return int_atom(); }

Branch* typed_expr() { return int_expr(); }

Branch* typed_statement() { return stmt(); }

Branch* typed_program() {
    return Builder::make("typed_program", [](Builder& self) {
        self.atom("i0: int = 0").newline()
            .atom("i1: int = 1").newline()
            .atom("i2: int = 2").newline()
            .atom("s0: str = \"a\"").newline()
            .atom("s1: str = \"b\"").newline()
            .expect(def("f0"))
            .expect(def("f1"))
            .none_or_more(4).expect(stmt()).end()
            .atom("print(")
            .either().expect(int_expr()).weight(3).expect(str_expr()).end()
            .atom(")").newline();
    });
}

}  // namespace grammar
}  // namespace lython
