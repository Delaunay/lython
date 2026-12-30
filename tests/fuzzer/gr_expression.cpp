#include "libtest_fuzzer.h"

//
// Python expressions
//
// To always produce valid code regardless of precedence, operands of
// operators are restricted to `operand()`: atoms or a parenthesized expression.
//
namespace lython {
namespace grammar {

Branch* expr() {
    return Builder::make("expr", [](Builder& self) {
        self.either()
            .expect(atom_expr()).weight(12)
            .expect(bool_())
            .expect(namedexpr())
            .expect(binary()).weight(2)
            .expect(unary())
            .expect(compare())
            .expect(lambda())
            .expect(ifexp())
            .expect(await())
            .expect(yield())
            .expect(yield_from())
        .end();
    });
}

// Expressions that do not need parenthesis to be used as an operand
Branch* atom_expr() {
    return Builder::make("atom_expr", [](Builder& self) {
        self.either()
            .expect(name()).weight(6)
            .expect(constant()).weight(4)
            .expect(call())
            .expect(attribute())
            .expect(subscript())
            .expect(list())
            .expect(tuple())
            .expect(dict())
            .expect(set())
            .expect(listcomp())
            .expect(setcomp())
            .expect(dictcomp())
            .expect(generatorexp())
            .expect(joined_str())
        .end();
    });
}

Branch* paren_expr() {
    return Builder::make("paren_expr", [](Builder& self) {
        self.atom("(").expr().atom(")");
    });
}

Branch* operand() {
    return Builder::make("operand", [](Builder& self) {
        self.either()
            .expect(atom_expr()).weight(5)
            .expect(paren_expr())
        .end();
    });
}

// Expressions that can be followed by `.attr`, `[idx]` or `(args)`
Branch* primary() {
    return Builder::make("primary", [](Builder& self) {
        self.either()
            .expect(name()).weight(10)
            .expect(call())
            .expect(attribute())
            .expect(subscript())
            .expect(list())
            .expect(tuple())
            .expect(dict())
            .expect(set())
            .string()
            .expect(joined_str())
            .expect(paren_expr())
        .end();
    });
}

Branch* bool_() {
    return Builder::make("bool_", [](Builder& self) {
        self.operand()
            .one_or_more(3)
                .expect(boolop()).operand()
            .end();
    });
}

Branch* namedexpr() {
    return Builder::make("namedexpr", [](Builder& self) {
        self.atom("(").identifier().atom(" := ").expr().atom(")");
    });
}

Branch* binary() {
    return Builder::make("binary", [](Builder& self) {
        self.operand().expect(binop()).operand();
    });
}

Branch* unary() {
    return Builder::make("unary", [](Builder& self) {
        self.expect(unaryop()).operand();
    });
}

Branch* compare() {
    return Builder::make("compare", [](Builder& self) {
        // <expr> (<op> <expr>)+
        self.operand()
            .one_or_more(3)
                .expect(compop()).operand()
            .end();
    });
}

Branch* lambda_param() {
    return Builder::make("lambda_param", [](Builder& self) {
        self.identifier();
    });
}

Branch* lambda_param_default() {
    return Builder::make("lambda_param_default", [](Builder& self) {
        self.identifier().atom("=").operand();
    });
}

Branch* lambda_params() {
    return Builder::make("lambda_params", [](Builder& self) {
        // a, b, /, c, d=1, *args, e, f=2, **kwargs
        self.join(", ")
            .option()
                .join(", ")
                    .one_or_more(2).expect(lambda_param()).end()
                    .atom("/")
                .end()
            .end()
            .multiple(2).expect(lambda_param()).end()
            .multiple(2).expect(lambda_param_default()).end()
            .option()
                .either()
                    .join(", ")
                        .group().atom("*").identifier().end()
                        .multiple(2)
                            .either()
                                .expect(lambda_param())
                                .expect(lambda_param_default())
                            .end()
                        .end()
                    .end()
                    // bare star requires at least one keyword only argument
                    .join(", ")
                        .atom("*")
                        .one_or_more(2)
                            .either()
                                .expect(lambda_param())
                                .expect(lambda_param_default())
                            .end()
                        .end()
                    .end()
                .end()
            .end()
            .option().atom("**").identifier().end()
        .end();
    });
}

Branch* lambda() {
    return Builder::make("lambda", [](Builder& self) {
        // lambda args: expr
        self.keyword("lambda")
            .expect(lambda_params())
            .atom(": ")
            .expr();
    });
}

Branch* ifexp() {
    return Builder::make("ifexp", [](Builder& self) {
        self.operand().keyword("if").operand().keyword("else").expr();
    });
}

Branch* await() {
    return Builder::make("await", [](Builder& self) {
        self.keyword("await").primary();
    });
}

Branch* yield() {
    return Builder::make("yield", [](Builder& self) {
        self.atom("(").keyword("yield").option().expr().end().atom(")");
    });
}

Branch* yield_from() {
    return Builder::make("yield_from", [](Builder& self) {
        self.atom("(").keyword("yield from").expr().atom(")");
    });
}

Branch* callargs() {
    return Builder::make("callargs", [](Builder& self) {
        //  call(1, 2, 3, *args, key=4, key2=5, **kwargs)
        self.join(", ")
            .multiple(3).expr().end()
            .option().atom("*").operand().end()
            .multiple(2).identifier().atom("=").expr().end()
            .option().atom("**").operand().end()
        .end();
    });
}

Branch* call() {
    return Builder::make("call", [](Builder& self) {
        self.primary()
            .atom("(")
            .expect(callargs())
            .atom(")");
    });
}

Branch* formatted_value() {
    return Builder::make("formatted_value", [](Builder& self) {
        // {(expr)!r:>10}
        self.atom("{")
            .expect(paren_expr())
            .option()
                .either().atom("!r").atom("!s").atom("!a").end()
            .end()
            .option()
                .either().atom(":>10").atom(":<5").atom(":^8").atom(":.2f").atom(":x").end()
            .end()
            .atom("}");
    });
}

Branch* joined_str() {
    return Builder::make("joined_str", [](Builder& self) {
        self.fstring()
            .multiple(4)
                .either()
                    .fstring_text()
                    .formatted_value()
                .end()
            .end()
        .end();
    });
}

Branch* digit() {
    return Builder::make("digit", [](Builder& self) {
        self.either()
            .atom("0").atom("1").atom("2").atom("3").atom("4")
            .atom("5").atom("6").atom("7").atom("8").atom("9")
        .end();
    });
}

Branch* number() {
    // Number with no leading 0, we do not want to generate 0000123
    return Builder::make("number", [](Builder& self) {
        self.either()
            .atom("0")
            .group("non_zero")
                .either()
                    .atom("1").atom("2").atom("3").atom("4")
                    .atom("5").atom("6").atom("7").atom("8").atom("9")
                .end()
                .multiple(4).expect(digit()).end()
            .end()
            .weight(4)
        .end();
    });
}

Branch* octal() {
    return Builder::make("octal", [](Builder& self) {
        self.atom("0o")
            .one_or_more(11)
                .either()
                    .atom("0").atom("1").atom("2").atom("3")
                    .atom("4").atom("5").atom("6").atom("7")
                .end()
            .end();
    });
}

Branch* hex() {
    return Builder::make("hex", [](Builder& self) {
        self.atom("0x")
            .one_or_more(8)
                .either()
                    .expect(digit())
                    .atom("a").atom("b").atom("c").atom("d").atom("e").atom("f")
                .end()
            .end();
    });
}

Branch* binary_num() {
    return Builder::make("binary_num", [](Builder& self) {
        self.atom("0b")
            .one_or_more(32)
                .either().atom("0").atom("1").end()
            .end();
    });
}

Branch* float_() {
    return Builder::make("float_", [](Builder& self) {
        self.either()
            .group().expect(number()).atom(".").one_or_more(3).expect(digit()).end().end()
            .group().atom(".").one_or_more(3).expect(digit()).end().end()
        .end();
    });
}

Branch* scientific() {
    return Builder::make("scientific", [](Builder& self) {
        self.either()
            .expect(float_())
            .expect(number())
        .end()
        .atom("e")
        .option().either().atom("+").atom("-").end().end()
        .expect(number());
    });
}

Branch* imaginary() {
    return Builder::make("imaginary", [](Builder& self) {
        self.either()
            .expect(float_())
            .expect(number())
        .end()
        .atom("j");
    });
}

Branch* constant() {
    return Builder::make("constant", [](Builder& self) {
        self.either()
            .expect(number()).weight(4)
            .expect(octal())
            .expect(hex())
            .expect(binary_num())
            .string().weight(3)
            .expect(float_())
            .expect(scientific())
            .expect(imaginary())
            .atom("True")
            .atom("False")
            .atom("None")
            .atom("...")
        .end();
    });
}

Branch* attribute() {
    return Builder::make("attribute", [](Builder& self) {
        self.primary().atom(".").identifier();
    });
}

Branch* subscript() {
    return Builder::make("subscript", [](Builder& self) {
        self.primary()
            .atom("[")
            .either()
                .expr().weight(3)
                .slice()
                .join(", ")
                    .multiple(2, 3)
                        .either().expr().slice().end()
                    .end()
                .end()
            .end()
            .atom("]");
    });
}

Branch* starred() {
    return Builder::make("starred", [](Builder& self) {
        self.atom("*").operand();
    });
}

Branch* name() {
    return Builder::make("name", [](Builder& self) {
        self.identifier();
    });
}

// element of a list/tuple/set display
Branch* element() {
    return Builder::make("element", [](Builder& self) {
        self.either()
            .expr().weight(5)
            .expect(starred())
        .end();
    });
}

Branch* list() {
    return Builder::make("list", [](Builder& self) {
        self.atom("[")
                .join(", ")
                    .multiple(3).expect(element()).end()
                .end()
            .atom("]");
    });
}

Branch* slice() {
    return Builder::make("slice", [](Builder& self) {
        // lower:upper:step
        self.option().operand().end()
            .atom(":")
            .option().operand().end()
            .option().atom(":").option().operand().end().end();
    });
}

Branch* tuple() {
    return Builder::make("tuple", [](Builder& self) {
        self.atom("(")
            .either()
                // ()
                .group().end()
                // (a,)
                .group().expect(element()).atom(",").end()
                // (a, b, c)
                .join(", ").multiple(2, 4).expect(element()).end().end()
            .end()
            .atom(")");
    });
}

Branch* dict() {
    return Builder::make("dict", [](Builder& self) {
        self.atom("{")
                .join(", ")
                    .multiple(3)
                        .either()
                            .group().expr().atom(": ").expr().end().weight(4)
                            .group().atom("**").operand().end()
                        .end()
                    .end()
                .end()
            .atom("}");
    });
}

Branch* set() {
    return Builder::make("set", [](Builder& self) {
        self.atom("{")
                .join(", ")
                    .one_or_more(3).expect(element()).end()
                .end()
            .atom("}");
    });
}

// for x in y if z
Branch* comprehension() {
    return Builder::make("comprehension", [](Builder& self) {
        self.one_or_more(2)
            .option().keyword("async").end()
            .keyword("for")
            .either()
                .identifier().weight(3)
                .join(", ").multiple(2, 3).identifier().end().end()
            .end()
            .keyword("in")
            .operand()
            .multiple(2)
                .keyword("if").operand()
            .end()
        .end();
    });
}

Branch* listcomp() {
    return Builder::make("listcomp", [](Builder& self) {
        self.atom("[").expr().expect(comprehension()).atom("]");
    });
}

Branch* setcomp() {
    return Builder::make("setcomp", [](Builder& self) {
        self.atom("{").expr().expect(comprehension()).atom("}");
    });
}

Branch* dictcomp() {
    return Builder::make("dictcomp", [](Builder& self) {
        self.atom("{").expr().atom(": ").expr().expect(comprehension()).atom("}");
    });
}

Branch* generatorexp() {
    return Builder::make("generatorexp", [](Builder& self) {
        self.atom("(").expr().expect(comprehension()).atom(")");
    });
}

//
// Operators
//
Branch* boolop() {
    return Builder::make("boolop", [](Builder& self) {
        self.either()
            .keyword("and")
            .keyword("or")
        .end();
    });
}

Branch* binop() {
    return Builder::make("operator", [](Builder& self) {
        self.either()
            .keyword("+").keyword("-").keyword("*").keyword("@").keyword("/")
            .keyword("%").keyword("**").keyword("<<").keyword(">>").keyword("|")
            .keyword("^").keyword("&").keyword("//")
        .end();
    });
}

Branch* augop() {
    return Builder::make("augop", [](Builder& self) {
        self.either()
            .keyword("+=").keyword("-=").keyword("*=").keyword("@=").keyword("/=")
            .keyword("%=").keyword("**=").keyword("<<=").keyword(">>=").keyword("|=")
            .keyword("^=").keyword("&=").keyword("//=")
        .end();
    });
}

Branch* unaryop() {
    return Builder::make("unaryop", [](Builder& self) {
        self.either()
            .atom(" ~")
            .keyword("not")
            .atom(" +")
            .atom(" -")
        .end();
    });
}

Branch* compop() {
    return Builder::make("compop", [](Builder& self) {
        self.either()
            .keyword("==").keyword("!=").keyword("<").keyword("<=").keyword(">")
            .keyword(">=").keyword("is").keyword("is not").keyword("in").keyword("not in")
        .end();
    });
}

}  // namespace grammar
}  // namespace lython
