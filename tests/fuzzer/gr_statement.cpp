#include "libtest_fuzzer.h"

namespace lython {
namespace grammar {

Branch* simple_stmt() {
    return Builder::make("simple_stmt", [](Builder& self) {
        self.either()
            .expect(expression()).weight(4)
            .expect(assign()).weight(4)
            .expect(aug_assign())
            .expect(ann_assign())
            .expect(return_())
            .expect(del())
            .expect(raise())
            .expect(assert_())
            .expect(import())
            .expect(import_from())
            .expect(global())
            .expect(nonlocal())
            .expect(pass())
            .expect(break_())
            .expect(continue_())
            .expect(typealias())
        .end();
    });
}

Branch* compound_stmt() {
    return Builder::make("compound_stmt", [](Builder& self) {
        self.either()
            .expect(functiondef())
            .expect(classdef())
            .expect(if_())
            .expect(for_())
            .expect(while_())
            .expect(with())
            .expect(match())
            .expect(try_())
            .expect(try_star())
        .end();
    });
}

Branch* statement() {
    return Builder::make("statement", [](Builder& self) {
        self.either()
            // a = 1; b = 2
            .group("simple_stmts")
                .join("; ")
                    .one_or_more(2).expect(simple_stmt()).end()
                .end()
                .newline()
            .end()
            .weight(3)
            .expect(compound_stmt())
        .end();
    });
}

Branch* body() {
    return Builder::make("body", [](Builder& self) {
        self.one_or_more(3).statement().end();
    });
}

// : NEWLINE INDENT statement+
Branch* block() {
    return Builder::make("block", [](Builder& self) {
        self.atom(":").newline()
            .indent().body().end();
    });
}

// Same as block but can start with a docstring
Branch* doc_block() {
    return Builder::make("doc_block", [](Builder& self) {
        self.atom(":").newline()
            .indent()
                .option().docstring().end()
                .body()
            .end();
    });
}

// Assignable expressions
Branch* target() {
    return Builder::make("target", [](Builder& self) {
        self.either()
            .expect(name()).weight(4)
            .expect(attribute())
            .expect(subscript())
        .end();
    });
}

// a, b.c, d[0]
Branch* targets() {
    return Builder::make("targets", [](Builder& self) {
        self.join(", ").one_or_more(3).target().end().end();
    });
}

Branch* decorators() {
    return Builder::make("decorators", [](Builder& self) {
        self.multiple(2)
            .atom("@").expr().newline()
        .end();
    });
}

// [T, U: int, *Ts, **P]
Branch* type_params() {
    return Builder::make("type_params", [](Builder& self) {
        self.atom("[")
            .join(", ")
                .one_or_more(3)
                    .either()
                        .identifier().weight(3)
                        .group().identifier().atom(": ").operand().end()
                        .group().atom("*").identifier().end()
                        .group().atom("**").identifier().end()
                    .end()
                .end()
            .end()
            .atom("]");
    });
}

Branch* param() {
    return Builder::make("param", [](Builder& self) {
        self.identifier().option().atom(": ").expr().end();
    });
}

Branch* param_default() {
    return Builder::make("param_default", [](Builder& self) {
        self.expect(param()).atom(" = ").expr();
    });
}

Branch* args() {
    return Builder::make("args", [](Builder& self) {
        // a, /, b, c=1, *args, d, e=2, **kwargs
        self.join(", ")
            // positional only
            .option()
                .join(", ")
                    .one_or_more(2).expect(param()).end()
                    .atom("/")
                .end()
            .end()
            .multiple(2).expect(param()).end()
            .multiple(2).expect(param_default()).end()
            .option()
                .either()
                    .join(", ")
                        .group().atom("*").expect(param()).end()
                        .multiple(2)
                            .either().expect(param()).expect(param_default()).end()
                        .end()
                    .end()
                    // bare star requires at least one keyword only argument
                    .join(", ")
                        .atom("*")
                        .one_or_more(2)
                            .either().expect(param()).expect(param_default()).end()
                        .end()
                    .end()
                .end()
            .end()
            .option().atom("**").expect(param()).end()
        .end();
    });
}

Branch* functiondef() {
    return Builder::make("functiondef", [](Builder& self) {
        self.expect(decorators())
            .option().keyword("async").end()
            .keyword("def").identifier()
            .option().expect(type_params()).end()
            .atom("(").expect(args()).atom(")")
            .option().keyword("->").expr().end()
            .expect(doc_block());
    });
}

Branch* classdef() {
    return Builder::make("classdef", [](Builder& self) {
        self.expect(decorators())
            .keyword("class").identifier()
            .option().expect(type_params()).end()
            .option().atom("(").expect(callargs()).atom(")").end()
            .expect(doc_block());
    });
}

Branch* return_() {
    return Builder::make("return", [](Builder& self) {
        self.keyword("return").option().expr().end();
    });
}

Branch* del() {
    return Builder::make("del", [](Builder& self) {
        self.keyword("del").expect(targets());
    });
}

Branch* assign() {
    return Builder::make("assign", [](Builder& self) {
        // a = b, c = expr
        self.one_or_more(2).expect(targets()).atom(" = ").end().expr();
    });
}

Branch* typealias() {
    // type Alias[T] = list[T]
    return Builder::make("typealias", [](Builder& self) {
        self.keyword("type").identifier()
            .option().expect(type_params()).end()
            .atom(" = ").expr();
    });
}

Branch* aug_assign() {
    return Builder::make("aug_assign", [](Builder& self) {
        self.target().expect(augop()).expr();
    });
}

Branch* ann_assign() {
    return Builder::make("ann_assign", [](Builder& self) {
        // CPython rejects annotated targets starting with '(' like `(a).b: int`
        self.either()
                .identifier().weight(3)
                .group().identifier().one_or_more(2).atom(".").identifier().end().end()
                .group().identifier().atom("[").expr().atom("]").end()
            .end()
            .atom(": ").expr().option().atom(" = ").expr().end();
    });
}

Branch* orelse() {
    return Builder::make("orelse", [](Builder& self) {
        self.option().keyword("else").block().end();
    });
}

Branch* for_() {
    return Builder::make("for", [](Builder& self) {
        self.option().keyword("async").end()
            .keyword("for").expect(targets()).keyword("in").expr()
            .block()
            .expect(orelse());
    });
}

Branch* while_() {
    return Builder::make("while", [](Builder& self) {
        self.keyword("while").expr().block().expect(orelse());
    });
}

Branch* if_() {
    return Builder::make("if", [](Builder& self) {
        self.keyword("if").expr().block()
            .multiple(2).keyword("elif").expr().block().end()
            .expect(orelse());
    });
}

Branch* with() {
    return Builder::make("with", [](Builder& self) {
        self.option().keyword("async").end()
            .keyword("with")
            .join(", ")
                .one_or_more(3)
                    .expr().option().keyword("as").target().end()
                .end()
            .end()
            .block();
    });
}

Branch* match() {
    return Builder::make("match", [](Builder& self) {
        self.keyword("match")
            .either()
                .operand().weight(3)
                .join(", ").multiple(2, 3).operand().end().end()
            .end()
            .atom(":").newline()
            .indent()
                .one_or_more(3)
                    .group("case")
                        .keyword("case")
                        .either()
                            .pattern().weight(4)
                            // open sequence: case a, *b:
                            .expect(Builder::make("open_sequence", [](Builder& self) {
                                self.join(", ")
                                    .multiple(2, 3)
                                        .either().pattern().weight(3).expect(match_star()).end()
                                    .end()
                                .end();
                            }))
                        .end()
                        .option().keyword("if").operand().end()
                        .block()
                    .end()
                .end()
            .end();
    });
}

Branch* raise() {
    return Builder::make("raise", [](Builder& self) {
        self.keyword("raise")
            .option()
                .expr().option().keyword("from").expr().end()
            .end();
    });
}

Branch* except_handler() {
    return Builder::make("except_handler", [](Builder& self) {
        self.keyword("except").expr().option().keyword("as").identifier().end().block();
    });
}

Branch* finally_() {
    return Builder::make("finally", [](Builder& self) {
        self.keyword("finally").block();
    });
}

Branch* try_() {
    return Builder::make("try", [](Builder& self) {
        self.keyword("try").block()
            .either()
                .group()
                    .either()
                        // except E: ... except: ...
                        .group()
                            .one_or_more(2).expect(except_handler()).end()
                            .option().keyword("except").block().end()
                        .end()
                        .group().keyword("except").block().end()
                    .end()
                    .expect(orelse())
                    .option().expect(finally_()).end()
                .end()
                .weight(3)
                .expect(finally_())
            .end();
    });
}

Branch* try_star() {
    return Builder::make("try_star", [](Builder& self) {
        self.keyword("try").block()
            .one_or_more(2)
                .keyword("except*").expr().option().keyword("as").identifier().end().block()
            .end()
            .expect(orelse())
            .option().expect(finally_()).end();
    });
}

Branch* assert_() {
    return Builder::make("assert", [](Builder& self) {
        self.keyword("assert").expr().option().atom(", ").expr().end();
    });
}

Branch* dotted_name() {
    return Builder::make("dotted_name", [](Builder& self) {
        self.identifier().multiple(2).atom(".").identifier().end();
    });
}

Branch* import() {
    return Builder::make("import", [](Builder& self) {
        // import a.b as c, d
        self.keyword("import")
            .join(", ")
                .one_or_more(3)
                    .expect(dotted_name())
                    .option().keyword("as").identifier().end()
                .end()
            .end();
    });
}

Branch* import_from() {
    return Builder::make("import_from", [](Builder& self) {
        // from ..a.b import (c as d, e)
        auto aliases = []() {
            return Builder::make("import_aliases", [](Builder& self) {
                self.join(", ")
                    .one_or_more(3)
                        .identifier().option().keyword("as").identifier().end()
                    .end()
                .end();
            });
        };

        self.keyword("from")
            .either()
                .expect(dotted_name()).weight(3)
                .group()
                    .one_or_more(3).atom(".").end()
                    .option().expect(dotted_name()).end()
                .end()
            .end()
            .keyword("import")
            .either()
                .expect(aliases()).weight(3)
                .group().atom("(").expect(aliases()).atom(")").end()
                .atom("*")
            .end();
    });
}

Branch* global() {
    return Builder::make("global", [](Builder& self) {
        self.keyword("global")
            .join(", ").one_or_more(3).identifier().end().end();
    });
}

Branch* nonlocal() {
    return Builder::make("nonlocal", [](Builder& self) {
        self.keyword("nonlocal")
            .join(", ").one_or_more(3).identifier().end().end();
    });
}

Branch* expression() {
    return Builder::make("expression_stmt", [](Builder& self) {
        self.expr();
    });
}

Branch* pass() {
    return Builder::make("pass", [](Builder& self) {
        self.keyword("pass");
    });
}

Branch* break_() {
    return Builder::make("break", [](Builder& self) {
        self.keyword("break");
    });
}

Branch* continue_() {
    return Builder::make("continue", [](Builder& self) {
        self.keyword("continue");
    });
}

}  // namespace grammar
}  // namespace lython
