#include "libtest_fuzzer.h"

namespace lython {
namespace grammar {

// A python file
Branch* module() {
    return Builder::make("module", [](Builder& self) {
        self.one_or_more(6).statement().end();
    });
}

Branch* mod() {
    //
    //  Python Module
    //
    return Builder::make("mod", [](Builder& self) {
        self.either()
            // Module
            .expect(module())
            // Interactive
            .group("interactive")
                .statement()
            .end()
            // Expression
            .group("expression")
                .expr().newline()
            .end()
            // FunctionType: (int, str) -> bool
            .group("function_type")
                .atom("(")
                .join(", ").multiple(3).expr().end().end()
                .atom(")")
                .keyword("->")
                .expr()
                .newline()
            .end()
        .end();
    });
}

}  // namespace grammar
}  // namespace lython
