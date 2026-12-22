// 
#include <catch2/catch_all.hpp>
#include <sstream>

// Kiwi
#include "utilities/printing.h"
#include "lexer/buffer.h"
#include "parser/parser.h"
#include "revision_data.h"
#include "sema/sema.h"
#include "utilities/strings.h"
#include "logging/logging.h"
#include "lowering/SSA.h"

// Test
#include "libtest.h"
//#include "cases.h"

// Path to repository on current system

using namespace lython;

String test_modules_path() { 
    return String(_SOURCE_DIRECTORY) + "/code"; 
}

void run_testcase(String const& folder, String const& name, Array<TestCase> cases);

TEST_CASE("SEMA_FunctionDef_Typing") {
    run_testcase("sema", "FunctionDef", get_test_cases("cases", "FunctionDef_2"));
}

TEST_CASE("SEMA_Match_Details") {}

TEST_CASE("SEMA_ClassDef_Attribute") {
    run_testcase("sema", "ClassDef_3", get_test_cases("cases", "ClassDef_03"));
}

TEST_CASE("SEMA_IfStmt") {
    run_testcase("sema", "Conditional_Assign", get_test_cases("cases", "Conditional_Assign"));
}

TEST_CASE("SEMA_Unpacking") {
    run_testcase("sema", "Unpacking", get_test_cases("cases", "Unpacking"));
}

TEST_CASE("SEMA_ClassDef_Static_Attribute") {
    run_testcase("sema", "ClassDef_1", get_test_cases("cases", "ClassDef_01"));
}

TEST_CASE("SEMA_ClassDef_Magic_BoolOperator") {
    run_testcase("sema", "ClassDef_0", get_test_cases("cases", "ClassDef_00"));
}


FILE* get_fuzz_file() {
    static FILE* file = fopen("fizz.ly", "w");
    return file;
}

void write_fuzz_file(String const& name, String const& code) {
    String path = String("in/") + name + String(".ly");

    FILE* file = fopen(path.c_str(), "w");

    if (file) {
        fprintf(file, "%s\n", code.c_str());
        fclose(file);
    }
}

inline Tuple<TypeExpr*, Array<String>> sema_it(String code, String call, Module*& mod) {

    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);

    kwinfo(outlog(), "{}", "Parse");
    mod = parser.parse_module();
    lyassert(mod->body.size() > 0, "Should parse more than one expression");

    // the call is analysed in the same module so it can see the definitions
    if (!call.empty()) {
        StringBuffer call_reader(call);
        Lexer        call_lex(call_reader);
        Parser       call_parser(call_lex);
        call_parser.parse_to_module(mod);
    }

    kwinfo(outlog(), "{}", "Sema");

    ImportLib::instance()->add_to_path(test_modules_path());

    SemanticAnalyser sema;
    sema.exec(mod, 0);

    // Without a call: type of the last binding
    TypeExpr* type = sema.bindings.bindings.back().type;

    Array<String> errors;
    for (auto& err: sema.errors) {
        errors.push_back(err->what());
    }

    // With a call: type of the call expression,
    // module level bindings are still alive so we can re-analyse it
    if (!call.empty() && mod->body.size() > 0) {
        if (Expr* expr = cast<Expr>(mod->body[int(mod->body.size()) - 1])) {
            type = sema.exec(expr->value, 0);
        }
    }

    return std::make_tuple(type, errors);
}

// Case files are in the v2 format: the data lives in `values`, the legacy
// `code`/`call`/`errors`/`expected_type` fields are only set by v1 cases
static Array<String> case_section(TestCase const& c, String const& name) {
    for (Section const& section: c.values) {
        if (section.name == name) {
            return section.content;
        }
    }
    return Array<String>();
}

static String case_one(TestCase const& c, String const& name, String const& legacy) {
    Array<String> content = case_section(c, name);
    if (content.size() > 0) {
        return content[0];
    }
    return legacy;
}

void run_testcase(String const& folder, String const& name, Array<TestCase> cases) {
    kwinfo(outlog(), "Testing {}", name);

    Array<String> errors;
    TypeExpr*     deduced_type = nullptr;

    // cases = get_test_cases(folder, name, cases);

    int i = 0;
    for (auto& c: cases) {
        String code = case_one(c, "code", c.code);
        String call = case_one(c, "call", c.call);

        // `type` is the type of the call if there is one,
        // else the deduced type of the last binding.
        // `expected` is shared with the VM tests: when the case has a call it holds
        // the result of the call, otherwise it is the deduced type
        String expected = case_one(c, "type", "");
        if (expected.empty() && call.empty()) {
            expected = case_one(c, "expected", c.expected_type);
        }

        // Cases that are executed by the VM have a call that must be valid.
        // Other cases can carry a placeholder call (`fun()` for a function with arguments)
        // which is not meant to typecheck
        bool check_call_type = !call.empty() && !expected.empty();
        bool vm_case = !call.empty() &&
                       (case_section(c, "result").size() > 0 ||
                        case_section(c, "expected").size() > 0);

        Array<String> expected_errors = case_section(c, "error");
        if (c.version != 2) {
            expected_errors = c.errors;
        }

        StringStream ss;
        ss << name << "_" << i;
        String filename = ss.str();
        write_fuzz_file(ss.str(), code);

        SECTION(filename.c_str()) {
            Module* mod;

            std::tie(deduced_type, errors) = sema_it(code, "", mod);

            StaticSingleAssignment ssa;
            Module* ssa_mod = cast<Module>(ssa.module(mod, 0));

            REQUIRE(errors == expected_errors);

            if (expected != "" && !check_call_type) {
                REQUIRE(expected == str(deduced_type));
            }
            delete mod;

            if (vm_case || check_call_type) {
                Module*       call_mod = nullptr;
                TypeExpr*     call_type = nullptr;
                Array<String> call_errors;
                std::tie(call_type, call_errors) = sema_it(code, call, call_mod);

                // the call should not introduce new errors
                if (vm_case) {
                    REQUIRE(call_errors == expected_errors);
                }
                if (check_call_type) {
                    REQUIRE(expected == str(call_type));
                }
                delete call_mod;
            }

            kwinfo(outlog(), "<<<<<<<<<<<<<<<<<<<<<<<< DONE");

        }
        i += 1;
    }
}

/*
TEST_CASE("Class_Attribute_Lookup") {
    // Futures tests cases
    run_testcase("sema", "ClassDef_New", sema_cases());
}*/



#if 1
#define GENTEST(name)                                               \
    TEMPLATE_TEST_CASE("SEMA_" #name, #name, name) {                \
        auto cases = get_test_cases("cases", #name);\
        run_testcase("sema", str(nodekind<TestType>()), cases); \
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
#endif