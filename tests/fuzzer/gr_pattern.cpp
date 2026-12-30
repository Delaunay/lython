#include "libtest_fuzzer.h"

//
// Match statement patterns
//
namespace lython {
namespace grammar {

Branch* number();
Branch* float_();
Branch* imaginary();

// -1, 1.5, 1 + 2j, "str"
Branch* literal_pattern() {
    return Builder::make("literal_pattern", [](Builder& self) {
        self.either()
            .group()
                .option().atom("-").end()
                .either().expect(number()).expect(float_()).end()
                .option()
                    .either().atom(" + ").atom(" - ").end()
                    .expect(imaginary())
                .end()
            .end()
            .weight(2)
            .string()
        .end();
    });
}

// a.b.c (a bare name would be a capture pattern)
Branch* value_pattern() {
    return Builder::make("value_pattern", [](Builder& self) {
        self.identifier().one_or_more(2).atom(".").identifier().end();
    });
}

Branch* closed_pattern() {
    return Builder::make("closed_pattern", [](Builder& self) {
        self.either()
            .expect(match_value()).weight(3)
            .expect(match_singleton())
            // capture
            .identifier().weight(3)
            // wildcard
            .atom("_")
            // group
            .group().atom("(").pattern().atom(")").end()
            .expect(match_sequence())
            .expect(match_mapping())
            .expect(match_class())
        .end();
    });
}

Branch* pattern() {
    return Builder::make("pattern", [](Builder& self) {
        self.either()
            .expect(closed_pattern()).weight(4)
            .expect(match_as())
            .expect(match_or())
        .end();
    });
}

Branch* match_value() {
    return Builder::make("match_value", [](Builder& self) {
        self.either()
            .expect(literal_pattern())
            .expect(value_pattern())
        .end();
    });
}

Branch* match_singleton() {
    return Builder::make("match_singleton", [](Builder& self) {
        self.either().atom("None").atom("True").atom("False").end();
    });
}

Branch* match_sequence() {
    return Builder::make("match_sequence", [](Builder& self) {
        self.either()
            // [a, *b, c]
            .group()
                .atom("[")
                .join(", ")
                    .multiple(2).pattern().end()
                    .option().expect(match_star()).end()
                    .multiple(2).pattern().end()
                .end()
                .atom("]")
            .end()
            // (a,)
            .group().atom("(").pattern().atom(",)").end()
            // (a, b)
            .group()
                .atom("(")
                .join(", ").multiple(2, 3).pattern().end().end()
                .atom(")")
            .end()
        .end();
    });
}

Branch* match_mapping() {
    return Builder::make("match_mapping", [](Builder& self) {
        // {"key": pattern, a.b: pattern, **rest}
        self.atom("{")
            .join(", ")
                .multiple(3)
                    .either()
                        .expect(literal_pattern())
                        .expect(value_pattern())
                        .expect(match_singleton())
                    .end()
                    .atom(": ")
                    .pattern()
                .end()
                .option().atom("**").identifier().end()
            .end()
            .atom("}");
    });
}

Branch* match_class() {
    return Builder::make("match_class", [](Builder& self) {
        // Point(a, b, x=c)
        self.either()
            .identifier().weight(2)
            .expect(value_pattern())
        .end()
        .atom("(")
        .join(", ")
            .multiple(3).pattern().end()
            .multiple(2).identifier().atom("=").pattern().end()
        .end()
        .atom(")");
    });
}

Branch* match_star() {
    return Builder::make("match_star", [](Builder& self) {
        self.atom("*").either().identifier().atom("_").end();
    });
}

Branch* match_as() {
    return Builder::make("match_as", [](Builder& self) {
        self.either()
            .expect(closed_pattern())
            .expect(match_or())
        .end()
        .keyword("as").identifier();
    });
}

Branch* match_or() {
    return Builder::make("match_or", [](Builder& self) {
        self.expect(closed_pattern())
            .one_or_more(3).atom(" | ").expect(closed_pattern()).end();
    });
}

}  // namespace grammar
}  // namespace lython
