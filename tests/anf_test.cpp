#include <catch2/catch_all.hpp>
#include <memory>
#include <sstream>

// Kiwi
#include "lexer/buffer.h"
#include "logging/logging.h"
#include "lowering/anf.h"
#include "parser/parser.h"
#include "revision_data.h"
#include "sema/sema.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

// Test
#include "libtest.h"

using namespace lython;

// Plain copy of the tree, used to check TreeWalk copies every field
struct CopyWalk: public TreeWalk<CopyWalk, false, ANFVisitorTrait> {};

// sema finds a SyntaxError of python's compiler in the module (imports are not followed)
static bool has_syntax_errors(Module* mod) {
    ImportLib imports;
    imports.read_files     = false;
    imports.read_host_source = false;
    imports.runtime_module = [](String const&) { return true; };

    SemanticAnalyser sema(&imports);
    // the cases are the cases of a `.ly` file: lython mode
    // (docs/mode.rst)
    sema.options.mode = Mode::Lython;
    sema.rewrite_calls = false;
    try {
        sema.exec(mod, 0);
    } catch (RecursionDepthError const&) {
        return true;
    }
    for (auto& err: sema.errors) {
        if (dynamic_cast<SemaSyntaxError const*>(err.get()) != nullptr ||
            dynamic_cast<RecursionError const*>(err.get()) != nullptr) {
            return true;
        }
    }
    return false;
}

Module* parse_case(String const& code, bool& ok) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);

    Module* mod = parser.parse_module();
    ok          = !parser.has_errors() && mod->body.size() > 0;
    return mod;
}

// TreeWalk copy must print exactly like the original
void copy_it(TestCase const& testcase) {
    bool                    ok = false;
    std::unique_ptr<Module> owner(parse_case(testcase.get_code(), ok));
    Module*                 mod = owner.get();

    // invalid code is tested by the parser tests
    if (!ok) {
        return;
    }

    CopyWalk                copier;
    std::unique_ptr<Module> copy(cast<Module>(copier.module(mod, 0)));

    REQUIRE(str(mod) == str(copy.get()));
}

// Lowered code must match the `ANF` section
void lower_it(TestCase const& testcase) {
    bool    ok  = false;
    std::unique_ptr<Module> mod(parse_case(testcase.get_code(), ok));
    REQUIRE(ok);

    ANormalForm             anf;
    std::unique_ptr<Module> lowered(cast<Module>(anf.module(mod.get(), 0)));

    String expected = testcase.get_one("ANF");
    String got      = str(lowered.get());

    if (expected != got) {
        std::cout << "\n" << testcase.get_code() << "\n==== expected\n" << expected << "\n==== got\n" << got << "\n";
    }
    REQUIRE(expected == got);
}

void run_testcase(String const& name) {
    // Copy round trip on every test case
    Array<TestCase> cases = get_test_cases("cases", name);
    for (int i = 0; i < cases.size(); i++) {
        SECTION(("copy_" + name + "_" + str(i)).c_str()) { copy_it(cases[i]); }
    }

    // Lowering, tests/cases/ANF/<name>.py
    Array<TestCase> lowering = get_test_cases("ANF", name);
    for (int i = 0; i < lowering.size(); i++) {
        if (!lowering[i].has("ANF")) {
            continue;
        }
        SECTION(("lower_" + name + "_" + str(i)).c_str()) { lower_it(lowering[i]); }
    }
}

#define GENTEST(name)                                         \
    TEMPLATE_TEST_CASE("ANF_" #name, #name, name) {           \
        run_testcase(str(lython::nodekind<TestType>()));      \
    }

#define X(name, _)
#define SSECTION(name)
#define EXPR(name, _) GENTEST(name)
#define STMT(name, _) GENTEST(name)
#define MOD(name, _)
#define MATCH(name, _)
#define VM(n, m)

NODEKIND_ENUM(X, SSECTION, EXPR, STMT, MOD, MATCH, VM)

#undef X
#undef SSECTION
#undef EXPR
#undef STMT
#undef MOD
#undef MATCH
#undef VM

#undef GENTEST

// Test pyramid: lowering runs every input of the later stages (rvm programs included).
// The lowered module must print as code that parses again.
TEST_CASE("ANF_Pipeline_Inputs") {
    for (PipelineInput const& input: pipeline_inputs()) {
        INFO(input.name << "\n" << input.code);

        bool                    ok = false;
        std::unique_ptr<Module> mod(parse_case(input.code, ok));

        // parse failures are reported by Parser_Pipeline_Inputs
        if (!ok) {
            continue;
        }

        // SEMA -> LOWERING: the lowering assumes the code has no SyntaxError (sema reports them)
        if (has_syntax_errors(mod.get())) {
            continue;
        }

        ANormalForm             anf;
        std::unique_ptr<Module> lowered(cast<Module>(anf.module(mod.get(), 0)));
        String                  code = str(lowered.get());
        INFO("lowered:\n" << code);

        bool reparsed = false;
        delete parse_case(code, reparsed);
        CHECK(reparsed);
    }
}
