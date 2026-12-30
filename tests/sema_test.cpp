// 
#include <catch2/catch_all.hpp>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

// Kiwi
#include "diagnostics.h"
#include "diagnostics_json.h"
#include "json/parser.h"
#include "utilities/printing.h"
#include "lexer/buffer.h"
#include "parser/parser.h"
#include "revision_data.h"
#include "sema/sema.h"
#include "utilities/strings.h"
#include "logging/logging.h"
#include "cli/commands/linter.h"
#include "lowering/anf.h"
#include "comptime/fold.h"
#include "rvm/library.h"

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

// builtins.pyi parses and its declarations are types sema knows
TEST_CASE("SEMA_Builtin_Stub") {
    BuiltinStub const& stub = builtin_stub();

    std::stringstream errors;
    for (String const& err: stub.errors) {
        errors << err << "\n";
    }
    INFO(errors.str());
    REQUIRE(stub.errors.empty());

    REQUIRE(stub.object != nullptr);
    REQUIRE(stub.find_method("list", "append") != nullptr);
    REQUIRE(stub.find_method("bool", "bit_length") != nullptr);  // inherited from int
    REQUIRE(stub.find_method("str", "nope") == nullptr);
    REQUIRE(stub.functions.count("print") == 1);
    REQUIRE(stub.functions.at("range").size() == 2);  // @overload

    // the exceptions are classes of the programs, the protocols and builtin types are not
    SemanticAnalyser sema;
    REQUIRE(cast<ClassDef>(sema.bindings.find(StringRef("ValueError"))->value) != nullptr);
    REQUIRE(sema.bindings.find(StringRef("Iterable")) == nullptr);
    REQUIRE(sema.bindings.find(StringRef("list")) == nullptr);

    // the object types of the stub (range, generator[T], dict_keys[T], ...) are not bound as
    // names: they type the values, their name is a type in the annotations (range is the
    // function of the stub, its values are typed `range`)
    for (const char* name: {"generator", "coroutine", "dict_keys", "dict_values", "dict_items"}) {
        REQUIRE(is_object_type(name));
        REQUIRE(sema.bindings.find(StringRef(name)) == nullptr);
    }
    REQUIRE(is_object_type("range"));
    REQUIRE(cast<FunctionDef>(sema.bindings.find(StringRef("range"))->value) != nullptr);

    // the classes sema does not model are regular classes of the stub, their attributes are
    // unknown (sema answers every attribute of them, builtins.pyi declares __getattr__ -> Any)
    for (const char* name: {"type", "super", "property", "staticmethod", "classmethod", "bytearray",
                            "memoryview", "slice"}) {
        REQUIRE(is_open_class(name));
        StubClass const* cls = stub.find_class(name);
        REQUIRE(cls != nullptr);
        REQUIRE(stub.regular_class(cls->def) != nullptr);
    }
}

// from __future__ import annotations: python never evaluates the annotations, sema does not
// report the ones it cannot use; int op float uses the reflected operators of float
TEST_CASE("SEMA_Future_Annotations") {
    StringBuffer reader(String("from __future__ import annotations\n"
                               "def f(a: Undefined, b: \"it's\", c: 1.5) -> f(*a):\n"
                               "    return a\n"
                               "def g(x: int) -> float:\n"
                               "    return 2 ** 0.5 + x ** 2.0 + 1 / x\n"));
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    sema.exec(mod, 0);
    for (auto& err: sema.errors) {
        INFO(err->what());
    }
    REQUIRE(sema.errors.empty());
    delete mod;
}

// the report goes to the given stream, with the line of the expression it shows
TEST_CASE("SEMA_Show_Diagnostic") {
    StringBuffer reader(String("x = 1\nprint(undefined)\n"));
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    StringStream ss;
    {
        SemanticAnalyser sema;
        sema.exec(mod, 0);
        REQUIRE(sema.errors.size() == 1);
        sema.show_diagnostic(ss, &lex);
    }
    String report = ss.str();
    INFO(report);
    REQUIRE(report.find("line 2, in <module>") != String::npos);
    REQUIRE(report.find("NameError: name 'undefined' is not defined") != String::npos);
    delete mod;
}

//
// The diagnostics: one record (a code, a severity, a message, a range, a file) the parser and
// sema both emit, the text printers print them, `src/json` serializes them
//

// an undefined name and a type error: the code, the severity and the exact range of each
TEST_CASE("SEMA_Diagnostic_Records") {
    String  code(String("x = 1\nprint(undefined_name)\ny: int = \"text\"\n"));
    StringBuffer reader(code, String("snippet.ly"));
    Lexer    lex(reader);
    Parser   parser(lex);
    Module* mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    sema.exec(mod, 0);

    Array<Diagnostic> diagnostics = sema.diagnostics(&lex);
    for (Diagnostic const& diagnostic: diagnostics) {
        INFO(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(diagnostics.size() == 2);

    // the undefined name: the range of the name itself (python's 0 based columns)
    Diagnostic const& name = diagnostics[0];
    REQUIRE(name.code == "E-name-undefined");
    REQUIRE(name.severity == Severity::Error);
    REQUIRE(is_blocking(name.severity));
    REQUIRE(name.message == "NameError: name 'undefined_name' is not defined");
    REQUIRE(name.file == "snippet.ly");
    REQUIRE(name.range.lineno == 2);
    REQUIRE(name.range.col_offset == 6);
    REQUIRE(name.range.end_lineno == 2);
    REQUIRE(name.range.end_col_offset == 20);
    REQUIRE(name.anchor != nullptr);
    REQUIRE(DiagnosticRange::of(name.anchor).lineno == 2);

    // the type error: the range of the annotated target
    Diagnostic const& type = diagnostics[1];
    REQUIRE(type.severity == Severity::Error);
    REQUIRE(type.code == "E-type-incompatible");
    REQUIRE(type.message.rfind("TypeError: ", 0) == 0);
    REQUIRE(type.file == "snippet.ly");
    REQUIRE(type.range.lineno == 3);
    REQUIRE(type.range.col_offset == 0);
    REQUIRE(type.range.end_lineno == 3);
    REQUIRE(type.range.end_col_offset == 1);

    REQUIRE(has_blocking(diagnostics));
    REQUIRE(count_blocking(diagnostics) == 2);
    delete mod;
}

// the records of a module are the JSON document the language server, the MCP server and the wasm
// bundle ship: every member is written, an unknown location is null
TEST_CASE("SEMA_Diagnostic_Json") {
    String  code(String("print(undefined_name)\n"));
    StringBuffer reader(code, String("snippet.ly"));
    Lexer    lex(reader);
    Parser   parser(lex);
    Module* mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    sema.exec(mod, 0);

    std::string text = diagnostics_to_json(sema.diagnostics(&lex), json::Format::indented("  "));
    INFO(text);

    json::Value document = json::parse(text);
    REQUIRE(document.is_array());
    REQUIRE(document.as_array().size() == 1);

    json::Value const& diagnostic = document.as_array()[0];
    REQUIRE(diagnostic.is_object());
    REQUIRE(diagnostic.find("code")->as_string() == "E-name-undefined");
    REQUIRE(diagnostic.find("severity")->as_string() == "error");
    REQUIRE(diagnostic.find("message")->as_string() == "NameError: name 'undefined_name' is not defined");
    REQUIRE(diagnostic.find("file")->as_string() == "snippet.ly");
    REQUIRE(diagnostic.find("related")->is_array());

    json::Value const& range = *diagnostic.find("range");
    REQUIRE(range.find("lineno")->as_int() == 1);
    REQUIRE(range.find("col_offset")->as_int() == 6);
    REQUIRE(range.find("end_lineno")->as_int() == 1);
    REQUIRE(range.find("end_col_offset")->as_int() == 20);
    delete mod;
}

// the severities: only an error is blocking (`lython lint`, `lython rvm --strict` decide what
// fails), a diagnostic without a node has no range and its members are written as null
TEST_CASE("SEMA_Diagnostic_Severity") {
    REQUIRE(severity_name(Severity::Error) == StringView("error"));
    REQUIRE(severity_name(Severity::Warning) == StringView("warning"));
    REQUIRE(severity_name(Severity::Info) == StringView("info"));
    REQUIRE(severity_name(Severity::Hint) == StringView("hint"));

    REQUIRE(is_blocking(Severity::Error));
    REQUIRE_FALSE(is_blocking(Severity::Warning));
    REQUIRE_FALSE(is_blocking(Severity::Info));
    REQUIRE_FALSE(is_blocking(Severity::Hint));

    Diagnostic warning;
    warning.code     = "E-example";
    warning.severity = Severity::Warning;
    warning.message  = "an example";

    Array<Diagnostic> diagnostics{warning};
    REQUIRE_FALSE(has_blocking(diagnostics));
    REQUIRE(count_blocking(diagnostics) == 0);

    std::string text = diagnostics_to_json(diagnostics);
    INFO(text);
    json::Value document = json::parse(text);
    REQUIRE(document.as_array().size() == 1);
    REQUIRE(document.as_array()[0].find("severity")->as_string() == "warning");

    json::Value const& range = *document.as_array()[0].find("range");
    REQUIRE(range.find("lineno")->is_null());
    REQUIRE(range.find("col_offset")->is_null());
    REQUIRE(range.find("end_lineno")->is_null());
    REQUIRE(range.find("end_col_offset")->is_null());

    // the codes of the type errors of the calls: what is wrong, not the class of the error
    // (the arity of the call, the value that cannot be called)
    String  call(String("def f(a: int, b: int) -> int:\n    return a + b\nf(1)\nf(1, 2, 3)\nx = 1\nx(2)\n"));
    StringBuffer calls(call, String("snippet.ly"));
    Lexer        call_lex(calls);
    Parser       call_parser(call_lex);
    Module*      call_mod = call_parser.parse_module();
    REQUIRE(!call_parser.has_errors());

    SemanticAnalyser call_sema;
    call_sema.exec(call_mod, 0);
    Array<String> codes;
    for (Diagnostic const& diagnostic: call_sema.diagnostics(&call_lex)) {
        INFO(diagnostic.message);
        codes.push_back(diagnostic.code);
    }
    REQUIRE(std::find(codes.begin(), codes.end(), String("E-type-arity")) != codes.end());
    REQUIRE(std::find(codes.begin(), codes.end(), String("E-type-not-callable")) != codes.end());
    delete call_mod;
}

// the parser emits the same records: the code of its error kind, the range of the token it
// received, the text of the record is the one the printer prints
TEST_CASE("SEMA_Diagnostic_Parser") {
    String  code(String("x = = 2\n"));
    StringBuffer reader(code, String("snippet.ly"));
    Lexer    lex(reader);
    Parser   parser(lex);
    Module* mod = parser.parse_module();

    REQUIRE(parser.has_errors());
    Array<Diagnostic> diagnostics = parser.diagnostics();
    REQUIRE(diagnostics.size() == 1);

    Diagnostic const& diagnostic = diagnostics[0];
    REQUIRE(diagnostic.code == "E-syntax");
    REQUIRE(diagnostic.severity == Severity::Error);
    REQUIRE(diagnostic.message == "SyntaxError: Expected an expression");
    REQUIRE(diagnostic.file == "snippet.ly");
    // the `=` that was received, on line 1 (the columns are byte offsets)
    REQUIRE(diagnostic.range.lineno == 1);
    REQUIRE(diagnostic.range.col_offset == 4);
    REQUIRE(diagnostic.range.end_col_offset == 5);
    REQUIRE(has_blocking(diagnostics));

    // the text of the record: the printer of the parser has the tokens of the line, it prints
    // them (the source line and the location of the compiler, not the text of the half built node)
    std::stringstream out;
    ParsingErrorPrinter printer(out, &lex);
    printer.with_compiler_code_loc = true;
    printer.indent                 = 1;
    printer.print(parser.get_errors()[0]);
    String report = String(out.str().c_str());
    INFO(report);
    REQUIRE(report.find("File \"snippet.ly\", line 1, in <module>") != String::npos);
    REQUIRE(report.find("|x = = 2") != String::npos);
    REQUIRE(report.find("SyntaxError: Expected an expression") != String::npos);

    // the records are the JSON document too
    std::string text = diagnostics_to_json(diagnostics);
    json::Value document = json::parse(text);
    REQUIRE(document.as_array().size() == 1);
    REQUIRE(document.as_array()[0].find("code")->as_string() == "E-syntax");

    delete mod;
}

// the one parsing error of `code`: its line, its column and its message (the module is deleted,
// so only the values of the record are returned)
struct ParserRecordLine {
    int    lineno;
    int    col;
    String message;
};

ParserRecordLine parse_record_line(String const& code) {
    String  text(code);
    StringBuffer reader(text, String("snippet.ly"));
    Lexer    lex(reader);
    Parser   parser(lex);
    Module* mod = parser.parse_module();
    Array<Diagnostic> diagnostics = parser.diagnostics();
    REQUIRE(diagnostics.size() == 1);
    Diagnostic const& diagnostic = diagnostics[0];
    ParserRecordLine record{diagnostic.range.lineno, diagnostic.range.col_offset, diagnostic.message};
    delete mod;
    return record;
}

// the line of a parsing error: the token that was received is counted on the line after the
// statement it ends (one line up), except an end of file that is not at the beginning of its line
// (print_tok's rule) -- the record and the caret of the printer must be on the same line
TEST_CASE("SEMA_Diagnostic_Parser_Line") {
    // the statement ends on line 2 with an end of file in the middle of it: the error is on line 2
    ParserRecordLine record = parse_record_line(String("x = 1\ny = (1 +"));
    INFO(record.message);
    REQUIRE(record.lineno == 2);
    REQUIRE(record.col == 8);

    // the same with a trailing newline: the end of file is at the beginning of line 3, the error
    // is the statement it ends, on line 2
    ParserRecordLine with_newline = parse_record_line(String("x = 1\ny = (1 +\n"));
    INFO(with_newline.message);
    REQUIRE(with_newline.lineno == 2);
    REQUIRE(with_newline.col == 8);

    // on line 1 the line never goes below 1 (no fallback to the anchor)
    ParserRecordLine first = parse_record_line(String("x = (1 +"));
    INFO(first.message);
    REQUIRE(first.lineno == 1);
    REQUIRE(first.col == 8);
}

// the text printer of the records: an error that points at a statement alone (`import nope`) has
// no `^`, an error about an expression is underlined under its range
TEST_CASE("SEMA_Diagnostic_Printer") {
    String  code(String("import nope\nprint(undefined_name)\n"));
    StringBuffer reader(code, String("snippet.ly"));
    Lexer    lex(reader);
    Parser   parser(lex);
    Module* mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    sema.exec(mod, 0);
    Array<Diagnostic> diagnostics = sema.diagnostics(&lex);
    REQUIRE(diagnostics.size() == 2);
    REQUIRE(diagnostics[0].code == "E-import-module-not-found");
    REQUIRE(diagnostics[1].code == "E-name-undefined");

    StringStream ss;
    {
        SemaErrorPrinter printer(ss, &lex);
        printer.print(diagnostics[0]);
        printer.print(diagnostics[1]);
    }
    std::string report(ss.str());
    INFO(report);
    // the statement alone: its text, no caret
    REQUIRE(report.find("|import nope\nModuleNotFoundError") != std::string::npos);
    // the expression: the source line, the caret under its range
    REQUIRE(report.find("|print(undefined_name)") != std::string::npos);
    REQUIRE(report.find("      ^^^^^^^^^^^^^^") != std::string::npos);
    REQUIRE(report.find("NameError: name 'undefined_name' is not defined") != std::string::npos);
    delete mod;
}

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

// The sema errors of a lowered module (SEMA -> LOWERING -> SEMA)
static Array<String> lowered_sema_errors(Module* lowered) {
    SemanticAnalyser sema;
    sema.rewrite_calls = false;
    sema.exec(lowered, 0);
    Array<String> errors;
    for (auto& err: sema.errors) {
        errors.push_back(err->what());
    }
    return errors;
}

// The sema errors of a module printed and parsed again (SEMA -> FOLD -> SEMA)
static Array<String> printed_sema_errors(Module* mod) {
    String        text = str(mod);
    StringBuffer  reader(text);
    Lexer         lex(reader);
    Parser        parser(lex);
    Module*       printed = parser.parse_module();
    Array<String> errors;
    if (parser.has_errors()) {
        errors.push_back("the printed program does not parse");
    } else {
        SemanticAnalyser sema;
        sema.rewrite_calls = false;
        sema.exec(printed, 0);
        for (auto& err: sema.errors) {
            errors.push_back(err->what());
        }
    }
    delete printed;
    return errors;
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
        // `result` is the value of the call for the VM tests
        String expected = case_one(c, "type", c.version != 2 ? c.expected_type : String());

        // Cases that are executed by the VM have a call that must be valid.
        // Other cases can carry a placeholder call (`fun()` for a function with arguments)
        // which is not meant to typecheck
        bool check_call_type = !call.empty() && !expected.empty();
        bool vm_case = !call.empty() && case_section(c, "result").size() > 0;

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

            // the bodies of the module level functions and methods are analysed at the end of
            // the module: their errors come after the errors of the module level statements
            // (in source order among themselves)
            REQUIRE(errors == expected_errors);

            // SEMA -> LOWERING: the lowering assumes the code has no SyntaxError
            bool syntax_error = false;
            for (String const& error: errors) {
                syntax_error = syntax_error || error.rfind("SyntaxError", 0) == 0;
            }
            ANormalForm anf;
            Module*     anf_mod = syntax_error ? nullptr : cast<Module>(anf.module(mod, 0));

            // SEMA -> LOWERING -> SEMA: the lowering of a valid program is valid
            if (errors.empty()) {
                Array<String> lowered_errors = lowered_sema_errors(anf_mod);
                INFO("the lowered code has sema errors: " << join("\n", lowered_errors));
                CHECK(lowered_errors.empty());
            }

            if (expected != "" && !check_call_type) {
                REQUIRE(expected == str(deduced_type));
            }
            delete anf_mod;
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

// Sema over the register VM programs (tests/rvm/*.py): they are valid python that CPython and
// the VM run, sema should accept them. The programs sema still reports errors for are listed in
// tests/sema/rvm_failures.txt (the metric of the progress of sema): a program that is not listed
// must have no error, a listed one that has none now must be removed from the list.
// Every program is a ctest of its own (sema.<name>, see tests/CMakeLists.txt)
static std::set<std::string> sema_rvm_failures() {
    std::filesystem::path path =
        std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "sema" / "rvm_failures.txt";
    std::ifstream         file(path);
    std::set<std::string> names;
    std::string           line;
    while (std::getline(file, line)) {
        std::size_t comment = line.find('#');
        if (comment != std::string::npos) {
            line = line.substr(0, comment);
        }
        std::istringstream words(line);
        std::string        name;
        if (words >> name) {
            names.insert(name);
        }
    }
    return names;
}

// The declarations of builtins.pyi are shared by every analysis of the process (and the
// threads of the VM): sema reads them, never writes into them. The bytes of their nodes (and of
// the attribute tables of their classes) are compared before and after the analysis of a program
static std::size_t node_size(NodeKind kind) {
    switch (kind) {
#define X(name, _)
#define NODE_SECTION(name)
#define NODE(name, _) \
    case NodeKind::name: return sizeof(name);
        NODEKIND_ENUM(X, NODE_SECTION, NODE, NODE, NODE, NODE, NODE)
#undef X
#undef NODE_SECTION
#undef NODE
    default: return 0;
    }
}

static std::vector<std::string> stub_snapshot() {
    std::vector<std::string>     snapshot;
    std::vector<GCObject const*> stack{builtin_stub().module};
    while (!stack.empty()) {
        GCObject const* obj = stack.back();
        stack.pop_back();
        for (GCObject const* child: obj->get_children()) {
            stack.push_back(child);
        }
        Node const* node = dynamic_cast<Node const*>(obj);
        if (node == nullptr) {
            continue;
        }
        std::string bytes(reinterpret_cast<char const*>(node), node_size(node->kind));
        if (ClassDef const* cls = cast<ClassDef>(const_cast<Node*>(node))) {
            for (ClassDef::Attr const& attr: cls->attributes) {
                bytes.append(reinterpret_cast<char const*>(&attr), sizeof(attr));
            }
        }
        snapshot.push_back(str(node->kind).c_str() + std::string(": ") + bytes);
    }
    return snapshot;
}

// the modules of the register VM: sema reads the source of the ones it has (the standard library
// of lib/, the frozen modules), the native modules (C++ code) are bound with unknown content
static void rvm_read_source() {
    ImportLib::instance()->read_source = [](String const& name) {
        ImportLib::ModuleSource source;
        std::string             code;
        std::string             file;
        if (rvm::module_source(std::string(name.c_str()), code, file)) {
            source.code = String(code.c_str());
            source.file = String(file.c_str());
        }
        return source;
    };
}

// the modules of the register VM are analysed by sema (its standard library, lib/): the names
// they bind are known, the relative imports inside them resolve, the native modules (C++ code)
// stay unknown
TEST_CASE("SEMA_RVM_Library_Modules") {
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    rvm_read_source();

    // the packages of the tests (importpkg, nspkg) are modules of the import paths
    ImportLib::instance()->add_to_path(
        String((std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm").string().c_str()));

    // the errors of the module `code`, read as the file `file` (a relative import resolves
    // against it)
    auto analyse = [](String const& code, String const& file) {
        StringBuffer    reader(String(code.c_str()), file);
        Lexer           lex(reader);
        Parser          parser(lex);
        Module*         mod = parser.parse_module();
        REQUIRE(!parser.has_errors());
        SemanticAnalyser sema;
        sema.rewrite_calls = false;
        sema.exec(mod, 0);
        std::vector<std::string> errors;
        for (auto& err: sema.errors) {
            errors.push_back(err->what());
        }
        delete mod;
        return errors;
    };
    auto here = [&analyse](String const& code) { return analyse(code, String("<test>")); };

    SECTION("the standard library of the VM is analysed") {
        // json, collections, pathlib and typing are the modules of lib/ (python code)
        CHECK(here("import json\nfrom collections import OrderedDict\n"
                   "from pathlib import Path\n"
                   "from typing import Optional\n"
                   "print(json.dumps({\"a\": 1}), Path(\".\"), OrderedDict(), Optional[int])\n")
                  .empty());
        // a name the module does not bind is unknown (python: ImportError, sema: unknown)
        CHECK(here("from json import no_such_name_at_all\nprint(no_such_name_at_all)\n").empty());
        // a module of lib/ that imports the standard library of the VM itself: its own names are
        // known (the members of an Enum are the values the class binds)
        CHECK(here("from enum import Enum, auto\n"
                   "class Colour(Enum):\n"
                   "    RED = auto()\n"
                   "    BLUE = 2\n"
                   "print(Colour.RED, Colour.BLUE)\n")
                  .empty());
    }

    SECTION("the native modules are unknown") {
        // math is C++ code: every name it binds is unknown, but there is no error
        CHECK(here("import math\nprint(math.sqrt(4), math.nope())\n").empty());
    }

    SECTION("the relative imports of the package of the tests resolve") {
        // tests/rvm/importpkg: `from .base import VALUE`, `from . import helpers`,
        // `from .sub import deep` and, inside sub, `from ..base import public`
        CHECK(here("import importpkg.relative_user\n"
                   "print(importpkg.relative_user.VALUE, importpkg.relative_user.helpers.double(2))\n"
                   "print(importpkg.relative_user.sub.deep.DEEP)\n")
                  .empty());
        // a submodule is a module: the names it binds are not the names of the package
        CHECK(here("from importpkg.sub import deep\nprint(deep.DEEP)\n").empty());
    }

    SECTION("a relative import outside a package") {
        CHECK(here("from .base import VALUE\n") ==
              std::vector<std::string>{
                  "ImportError: attempted relative import with no known parent package"});
    }
}

// the logs of the compiler (the tokens the parser traces, the imports sema reads, the modules of
// lib/ it analyses) go to stdout, where `lython lint` prints its diagnostics: they are not mixed
// unless --verbose (`lython rvm` does the same: outlog().disable_all()). `lython lint` is the only
// place that turns them off, so the logs of an analysis stay on (the tests and the VM read them).
// --no-logs keeps them off even with --verbose (a lint of a program importing the standard library
// logs far more than it reports)
TEST_CASE("SEMA_Lint_Logs") {
    SECTION("the logs are off unless --verbose") {
        outlog().enable_all();
        REQUIRE(outlog().is_enabled(LogLevel::Trace));

        std::string file = (std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm" /
                            "builtin_value_dunders.py").string();
        std::vector<std::string> argv{"lint", "--verbose", file.c_str()};
        LinterCmd lint;
        lint.parser();
        lint.args->parse_args(argv);
        CHECK(lint.args->get<bool>("--verbose"));
        lint.main(*lint.args);
        CHECK(outlog().is_enabled(LogLevel::Trace));

        // without it the logs are off
        LinterCmd quietcmd;
        quietcmd.parser();
        std::vector<std::string> quiet{"lint", file.c_str()};
        quietcmd.args->parse_args(quiet);
        CHECK_FALSE(quietcmd.args->get<bool>("--verbose"));
        quietcmd.main(*quietcmd.args);
        CHECK_FALSE(outlog().is_enabled(LogLevel::Trace));

        // --no-logs keeps them off with --verbose as well
        LinterCmd silentcmd;
        silentcmd.parser();
        std::vector<std::string> silent{"lint", "--verbose", "--no-logs", file.c_str()};
        silentcmd.args->parse_args(silent);
        CHECK(silentcmd.args->get<bool>("--no-logs"));
        silentcmd.main(*silentcmd.args);
        CHECK_FALSE(outlog().is_enabled(LogLevel::Trace));

        // the logs of the other analyses stay on: `lython lint` is the only place that turns them
        // off (the tests, the VM and the wasm API read them)
        outlog().enable_all();
        REQUIRE(outlog().is_enabled(LogLevel::Trace));
    }
}

// the imports of `lython lint` are its own: it does not read the hooks another embedding set on the
// process wide cache of ImportLib (the wasm API, the tests), and the modules it reads are not kept
// for a later analysis. A module the VM provides is analysed (its names are known, a relative
// import inside it resolves), a native module (C++ code) stays unknown
TEST_CASE("SEMA_Lint_Import_Lib") {
    ImportLib* shared        = ImportLib::instance();
    auto       previous_hook = shared->runtime_module;

    // a hook of another embedding: every module of the process is one of unknown content, and no
    // source is read for them
    shared->runtime_module = [](String const&) { return true; };
    shared->read_source    = nullptr;

    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";
    std::string           file   = (folder / "json_module.py").string();

    // the modules of the process wide cache: the ones another analysis imported before this one
    // (SEMA_Import_Shared, SEMA_rvm_programs) are still there
    std::vector<String> before;
    for (String const& name: {String("typing"), String("json")}) {
        if (shared->is_imported(name)) {
            before.push_back(name);
        }
    }

    SECTION("the modules of the VM are analysed, not taken for unknown modules") {
        // the command sets the hooks of the embedding it is, not the ones the process wide cache
        // holds: the lint of a program importing the standard library of the register VM reports no
        // diagnostic (the hook of the cache would bind every module with unknown content, and the
        // program would not even be checked)
        {
            std::vector<std::string> argv{"lint", file.c_str()};
            LinterCmd                cmd;
            cmd.parser();
            cmd.args->parse_args(argv);
            CHECK(cmd.main(*cmd.args) == 0);
        }
    }

    SECTION("the modules it reads are not left in the process wide cache") {
        // the hooks of the embedding are set again by the command, the modules it reads are its own
        {
            std::vector<std::string> argv{"lint", file.c_str()};
            LinterCmd                cmd;
            cmd.parser();
            cmd.args->parse_args(argv);
            CHECK(cmd.main(*cmd.args) == 0);
        }
        // the cache of the process holds the modules it held before: the ones `lython lint`
        // analysed are its own, they are freed with it
        for (String const& name: before) {
            CHECK(shared->is_imported(name));
        }
    }

    // the hooks of the other embedding are left as they were
    shared->runtime_module = previous_hook;
}

// a module read from one of the import paths is named by the importer, not by the directory it was
// read from: `tests/rvm/importpkg/sub/deep.py` is `importpkg.sub.deep`, so the relative imports of
// the modules of the packages resolve against their package (`from ..base import x` in
// importpkg.sub reads importpkg.base) and a module of the program is not named after the path the
// importer happened to find it at
TEST_CASE("SEMA_Import_Named_By_Its_Importer") {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";
    ImportLib*            imports = ImportLib::instance();
    imports->add_to_path(String(folder.string().c_str()));

    // the module of the package: its name is the name it was imported as, its package the one the
    // relative imports of its own relative imports resolve against
    ImportLib::ImportedLib* deep = imports->importfile(StringRef("importpkg.sub.deep"));
    REQUIRE(deep != nullptr);
    REQUIRE(deep->mod != nullptr);
    CHECK(str(deep->mod->name) == "importpkg.sub.deep");
    CHECK(str(deep->mod->package) == "importpkg.sub");

    // a module the importer reads itself (the modules of the VM, `read_source`) is named the same
    // way: the file the embedding gives names it for the diagnostics, not for the imports
    ImportLib local;
    local.runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    local.read_source = [](String const& name) {
        ImportLib::ModuleSource source;
        std::string             code;
        std::string             file;
        if (rvm::module_source(std::string(name.c_str()), code, file)) {
            source.code = String(code.c_str());
            source.file = String(file.c_str());
        }
        return source;
    };
    ImportLib::ImportedLib* json = local.importfile(StringRef("json"));
    REQUIRE(json != nullptr);
    REQUIRE(json->mod != nullptr);
    CHECK(str(json->mod->name) == "json");
    CHECK(str(json->mod->package).empty());

    // a module given to the compiler by hand (`<stdin>`, `<test>`: the file names of the analyses)
    // is not named: it is no package, a relative import in it is an ImportError
    // (SEMA_RVM_Library_Modules)
    for (String const& file: {String("<stdin>"), String("<test>")}) {
        String       code("from .base import VALUE\n");
        StringBuffer reader(code, file);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module*      mod = parser.parse_module();
        CHECK(str(mod->name).empty());
        CHECK(str(mod->package).empty());
        delete mod;
    }
}

static std::string stub_changes(std::vector<std::string> const& before,
                                std::vector<std::string> const& after) {
    if (before.size() != after.size()) {
        return "the number of nodes changed";
    }
    std::string changed;
    for (std::size_t i = 0; i < before.size(); i++) {
        if (before[i] != after[i]) {
            changed += before[i].substr(0, before[i].find(':')) + " ";
        }
    }
    return changed;
}

TEST_CASE("SEMA_rvm_programs") {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";

    // the programs import their sibling modules and the modules of the VM
    ImportLib::instance()->add_to_path(String(folder.string().c_str()));
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    rvm_read_source();

    std::vector<std::filesystem::path> programs;
    for (auto const& entry: std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());
    REQUIRE(!programs.empty());

    std::set<std::string> failures = sema_rvm_failures();

    for (auto const& program: programs) {
        std::string name = program.stem().string();
        SECTION(name) {
            std::ifstream     file(program);
            std::stringstream code;
            code << file.rdbuf();

            StringBuffer reader(String(code.str().c_str()));
            Lexer        lex(reader);
            Parser       parser(lex);
            Module*      mod = parser.parse_module();
            REQUIRE(!parser.has_errors());
            // the program is the module `name`: its relative imports and `__name__` resolve
            mod->name    = name;
            mod->package = String();

            // as the register VM runs it (rvm::compile_code): the calls are not rewritten
            std::vector<std::string> stub_before = stub_snapshot();
            REQUIRE(stub_before.size() > 1000);  // the nodes of the stub are its children
            SemanticAnalyser sema;
            sema.rewrite_calls = false;
            sema.exec(mod, 0);

            {
                std::string changes = stub_changes(stub_before, stub_snapshot());
                INFO(name << ": sema wrote into the nodes of builtins.pyi: " << changes);
                CHECK(changes.empty());
            }

            std::stringstream errors;
            for (std::size_t i = 0; i < sema.errors.size() && i < 20; i++) {
                errors << "  " << sema.errors[i]->what() << "\n";
            }
            INFO(name << ": " << sema.errors.size() << " sema errors\n" << errors.str());

            // a program importing comptime is complete once its splices are expanded: sema
            // judges the program the folding makes (SEMA -> FOLD -> SEMA)
            bool generated = code.str().find("import comptime") != std::string::npos ||
                             code.str().find("from comptime import") != std::string::npos;
            if (failures.count(name)) {
                INFO("sema accepts the program now: remove it from tests/sema/rvm_failures.txt");
                CHECK(!sema.errors.empty());
            } else if (!generated) {
                CHECK(sema.errors.empty());
            }

            if (generated) {
                comptime::FoldStats folding = comptime::fold_module(mod);
                REQUIRE(folding.errors.empty());
                Array<String>     folded_errors = printed_sema_errors(mod);
                std::stringstream folded_shown;
                for (std::size_t i = 0; i < folded_errors.size() && i < 20; i++) {
                    folded_shown << "  " << folded_errors[i] << "\n";
                }
                INFO(name << ": the folded program has sema errors\n" << folded_shown.str());
                CHECK(folded_errors.empty());

                ANormalForm   folded_anf;
                Module*       folded_lowered        = cast<Module>(folded_anf.module(mod, 0));
                Array<String> folded_lowered_errors = lowered_sema_errors(folded_lowered);
                INFO(name << ": the lowered folded program has " << folded_lowered_errors.size() << " sema errors");
                CHECK(folded_lowered_errors.empty());
                delete folded_lowered;
            }

            // SEMA -> LOWERING -> SEMA: the lowering of a valid program is valid
            if (sema.errors.empty() && !generated) {
                ANormalForm anf;
                Module*     lowered = cast<Module>(anf.module(mod, 0));

                Array<String>     lowered_errors = lowered_sema_errors(lowered);
                std::stringstream shown;
                for (std::size_t i = 0; i < lowered_errors.size() && i < 20; i++) {
                    shown << "  " << lowered_errors[i] << "\n";
                }
                INFO(name << ": the lowered program has sema errors\n" << shown.str());
                CHECK(lowered_errors.empty());
                delete lowered;

                std::string changes = stub_changes(stub_before, stub_snapshot());
                INFO(name << ": the sema of the lowered program wrote into builtins.pyi: " << changes);
                CHECK(changes.empty());

                // SEMA -> FOLD -> SEMA: the folded program is valid, printed and parsed again
                // (when the printer prints the program before the folding back as valid code)
                bool printable = printed_sema_errors(mod).empty();
                comptime::fold_module(mod);
                if (printable) {
                    Array<String>     folded_errors = printed_sema_errors(mod);
                    std::stringstream folded_shown;
                    for (std::size_t i = 0; i < folded_errors.size() && i < 20; i++) {
                        folded_shown << "  " << folded_errors[i] << "\n";
                    }
                    INFO(name << ": the folded program has sema errors\n" << folded_shown.str());
                    CHECK(folded_errors.empty());
                }

                // SEMA -> FOLD -> LOWERING -> SEMA
                ANormalForm   folded_anf;
                Module*       folded_lowered = cast<Module>(folded_anf.module(mod, 0));
                Array<String> folded_lowered_errors = lowered_sema_errors(folded_lowered);
                std::stringstream folded_lowered_shown;
                for (std::size_t i = 0; i < folded_lowered_errors.size() && i < 20; i++) {
                    folded_lowered_shown << "  " << folded_lowered_errors[i] << "\n";
                }
                INFO(name << ": the lowered folded program has sema errors\n" << folded_lowered_shown.str());
                CHECK(folded_lowered_errors.empty());
                delete folded_lowered;

                std::string folded_changes = stub_changes(stub_before, stub_snapshot());
                INFO(name << ": the sema of the folded program wrote into builtins.pyi: " << folded_changes);
                CHECK(folded_changes.empty());
            }
            delete mod;
        }
    }
}

// Sema is sound for what it reports: valid python gets no diagnostic (python would not raise
// it either), what sema cannot know is unknown. Each case is the reduced program of a tests/rvm
// program sema used to reject, with the errors sema must report (none for valid code); a valid
// program also goes SEMA -> LOWERING -> SEMA
struct SoundnessCase {
    const char*              name;
    const char*              code;
    std::vector<std::string> errors;
};

static std::vector<std::string> sema_errors_of(const char* code, bool& lowered_ok) {
    // ImportLib reads the modules of this directory (it searches the source directory first):
    // `from cascade_bad import f` of the cases below
    ImportLib::instance()->add_to_path(String(_SOURCE_DIRECTORY) + "/tests/sema/modules");
    StringBuffer reader{String(code)};
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    sema.rewrite_calls = false;
    sema.exec(mod, 0);

    std::vector<std::string> errors;
    for (auto& err: sema.errors) {
        errors.push_back(err->what());
    }

    lowered_ok = true;
    if (errors.empty()) {
        ANormalForm   anf;
        Module*       lowered        = cast<Module>(anf.module(mod, 0));
        Array<String> lowered_errors = lowered_sema_errors(lowered);
        for (String const& err: lowered_errors) {
            UNSCOPED_INFO("lowered: " << err);
        }
        lowered_ok = lowered_errors.empty();
        delete lowered;
    }
    delete mod;
    return errors;
}

// several threads analyse modules that import the same modules: the cache of the process wide
// ImportLib and the nodes it shares are read only
TEST_CASE("SEMA_Import_Shared") {
    // the modules of the process wide cache (ImportLib::instance()) are shared by every analysis
    // that imports them, and the threads of the VM analyse at the same time: an analysis must
    // never write into a module (or into the declarations of builtins.pyi) it did not parse
    static char const* const programs[] = {
        "import importpkg\nimportpkg.PKG = 'other'\n",
        "import importpkg.helpers as h\nh.double(4)\nh.triple(2)\n",
        "from importpkg.sub.deep import Deep\nDeep.nope = 2\n",
        "from importpkg.sub.deep import Deep\nDeep.Nested.value = 1\nDeep.Nested.value + 1\n",
    };

    std::size_t nthreads = 4;
    std::size_t rounds   = 20;

    // the modules are looked up in the directory of the tests (the working directory of a ctest
    // is the build directory)
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";
    ImportLib::instance()->add_to_path(String(folder.string().c_str()));
    for (String const& name: {String("importpkg"), String("importpkg.helpers"), String("importpkg.sub.deep")}) {
        INFO("module " << name << " not found in " << join(": ", ImportLib::instance()->paths()));
        REQUIRE(ImportLib::instance()->importfile(name) != nullptr);
    }

    std::vector<std::string> before = stub_snapshot();
    REQUIRE(before.size() > 1000);

    // the parse errors are collected per thread and checked on the main thread: the assertions
    // of Catch2 are not thread safe
    std::vector<std::vector<std::string>> errors(nthreads);
    std::vector<std::vector<std::string>> parse_errors(nthreads);
    std::vector<std::vector<Module*>>     modules(nthreads);
    std::vector<std::thread>              threads;
    std::atomic<int>                      ready{0};

    for (std::size_t t = 0; t < nthreads; t++) {
        threads.emplace_back([&, t]() {
            // start together: the threads import the same modules at the same time
            ready += 1;
            while (ready.load() < int(nthreads)) {
                std::this_thread::yield();
            }
            for (std::size_t i = 0; i < rounds; i++) {
                String       code(programs[(i + t) % (sizeof(programs) / sizeof(programs[0]))]);
                StringBuffer reader(code);
                Lexer        lex(reader);
                Parser       parser(lex);
                Module*      mod = parser.parse_module();
                for (auto const& err: parser.get_errors()) {
                    parse_errors[t].push_back(std::string(err.error_kind.c_str()) + ": " +
                                              std::string(err.message.c_str()));
                }

                SemanticAnalyser sema;
                sema.exec(mod, 0);
                for (auto& err: sema.errors) {
                    errors[t].push_back(err->what());
                }
                // the modules are freed once every thread is done: the modules of the cache
                // (the ones two threads share) are still alive
                modules[t].push_back(mod);
            }
        });
    }
    for (std::thread& th: threads) {
        th.join();
    }

    // every thread sees the same modules and reports the same (empty) diagnostics
    for (std::size_t t = 0; t < nthreads; t++) {
        INFO("thread " << t << ": " << modules[t].size() << " analyses, " << errors[t].size()
                       << " diagnostics");
        INFO("thread " << t << ": " << parse_errors[t].size() << " parse errors");
        CHECK(parse_errors[t].empty());
        REQUIRE(modules[t].size() == rounds);
        CHECK(errors[t].empty());
        for (Module* mod: modules[t]) {
            delete mod;
        }
    }

    std::string changes = stub_changes(before, stub_snapshot());
    INFO("sema wrote into the nodes of builtins.pyi: " << changes);
    REQUIRE(changes.empty());

    // the classes of an imported module keep the attributes they were declared with: the type of
    // a store made from another analysis is not recorded on them (the module is shared). The
    // module is looked up in the directory of the tests (code/import_test.py)
    ImportLib::instance()->add_to_path(test_modules_path());
    auto store_and_read = [](String const& code) {
        String       source(code);
        StringBuffer reader(source);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module*      mod = parser.parse_module();
        REQUIRE(!parser.has_errors());

        SemanticAnalyser sema;
        sema.exec(mod, 0);
        Array<String> errors;
        for (auto& err: sema.errors) {
            errors.push_back(err->what());
        }
        delete mod;
        return errors;
    };

    // the attribute the class declares keeps its type, the type of a store is not recorded on it
    CHECK(store_and_read("from import_test import holder\nholder.declared = 1\nholder.declared + 1\n") ==
          Array<String>{});
    // an attribute the class does not declare: the store is accepted (python creates it) but the
    // class keeps the attributes it was declared with, the type of the store is not recorded
    // (the module is shared: another analysis reads the same class)
    CHECK(store_and_read("from import_test import holder\nholder.other = 1\nholder.other + 1\n") ==
          Array<String>{});
    // an instance of an imported class: the store goes through the same class, the module is
    // shared (SEMA_Import_Race checks it on the cached class)
    CHECK(store_and_read("from import_test import holder\nh = holder()\nh.fresh = 1\nh.fresh + 1\n") ==
          Array<String>{});
}

// several threads import the same modules through one empty cache: the modules are published
// once, the ones that lose the race are freed, and the classes of the published module keep the
// attributes they were declared with (an instance store from another analysis does not write into
// them)
TEST_CASE("SEMA_Import_Race") {
    static char const* const programs[] = {
        "from importpkg.sub.deep import Deep\nd = Deep()\nd.nope = 2\nd.nope + 1\n",
        "import importpkg.helpers as h\nh.double(4)\n",
    };

    std::size_t nthreads = 4;
    std::size_t rounds   = 20;

    // the modules of the register VM: the programs import the standard library of the VM, whose
    // modules sema reads (the same hook the other tests give the cache)
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    rvm_read_source();

    // a cache of its own, empty: the threads race to import and publish the same modules
    ImportLib lib;
    lib.runtime_module = ImportLib::instance()->runtime_module;
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";
    lib.add_to_path(String(folder.string().c_str()));

    // the parse errors are collected per thread and checked on the main thread: the assertions
    // of Catch2 are not thread safe
    std::vector<std::vector<std::string>> errors(nthreads);
    std::vector<std::vector<std::string>> parse_errors(nthreads);
    std::vector<std::vector<Module*>>     modules(nthreads);
    std::vector<std::thread>              threads;
    std::atomic<int>                      ready{0};

    for (std::size_t t = 0; t < nthreads; t++) {
        threads.emplace_back([&, t]() {
            ready += 1;
            while (ready.load() < int(nthreads)) {
                std::this_thread::yield();
            }
            for (std::size_t i = 0; i < rounds; i++) {
                String       code(programs[(i + t) % (sizeof(programs) / sizeof(programs[0]))]);
                StringBuffer reader(code);
                Lexer        lex(reader);
                Parser       parser(lex);
                Module*      mod = parser.parse_module();
                for (auto const& err: parser.get_errors()) {
                    parse_errors[t].push_back(std::string(err.error_kind.c_str()) + ": " +
                                              std::string(err.message.c_str()));
                }

                SemanticAnalyser sema(&lib);
                sema.exec(mod, 0);
                for (auto& err: sema.errors) {
                    // the thread with the message: the diagnostics of two threads are printed
                    // together otherwise, and the report of a failure names the thread
                    errors[t].push_back("thread " + std::to_string(t) + ": " + err->what());
                }
                modules[t].push_back(mod);
            }
        });
    }
    for (std::thread& th: threads) {
        th.join();
    }

    for (std::size_t t = 0; t < nthreads; t++) {
        INFO("thread " << t << ": " << parse_errors[t].size() << " parse errors");
        CHECK(parse_errors[t].empty());
        INFO("thread " << t << ": " << errors[t].size() << " diagnostics");
        CHECK(errors[t].empty());
        for (Module* mod: modules[t]) {
            delete mod;
        }
    }

    // the class of the cached module is shared and the instance stores did not change it
    ImportLib::ImportedLib* deep = lib.importfile(StringRef("importpkg.sub.deep"));
    REQUIRE(deep != nullptr);
    ClassDef* cls = cast<ClassDef>(lython::find(deep->mod->body, StringRef("Deep")));
    REQUIRE(cls != nullptr);
    CHECK(cls->shared);
    CHECK(cls->get_attribute(StringRef("nope")) == -1);
}

TEST_CASE("SEMA_Soundness") {
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    rvm_read_source();

    // the modules of the VM's standard library are read by sema (ImportLib::read_source,
    // rvm::module_source): a module that imports one gets the names it binds. `from enum import
    // Enum, auto` is checked twice: `enum` is published by the `inspect` analysis (lib/inspect.py
    // imports it) and the cache is keyed by the name of the module, so the second analysis reads
    // the module the first one published (SEMA_rvm_programs checks the same on every program)
    for (int round = 0; round < 2; round++) {
        String       source("from enum import Enum, auto\n");
        StringBuffer reader(source);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module*      mod = parser.parse_module();
        SemanticAnalyser sema;
        sema.exec(mod, 0);
        Array<String> errors;
        for (auto& err: sema.errors) {
            errors.push_back(err->what());
        }
        INFO("round " << round);
        CHECK(errors.empty());
        REQUIRE(sema.bindings.find(StringRef("Enum")) != nullptr);
        // `auto` is the class lib/enum.py binds: it is read from the source the host gave
        REQUIRE(sema.bindings.find(StringRef("auto")) != nullptr);
        delete mod;
    }
    // the same for a module of lib/ that imports the standard library of the VM itself: `contextlib`
    // is read from the source the host gave, and the names it imports (`ExitStack`, ...) are its own
    {
        String       source("import contextlib\n"
                            "with contextlib.ExitStack() as stack:\n"
                            "    stack.callback(print, 'x')\n");
        StringBuffer reader(source);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module*      mod = parser.parse_module();
        SemanticAnalyser sema;
        sema.exec(mod, 0);
        Array<String> errors;
        for (auto& err: sema.errors) {
            errors.push_back(err->what());
        }
        CHECK(errors.empty());
        REQUIRE(sema.bindings.find(StringRef("contextlib")) != nullptr);
        delete mod;
    }
    // the modules the host does not have the source of stay unknown: their names are not reported
    // and their attributes are unknown
    {
        String       source("import sys\nsys.argv\nsys.nope.nope\n");
        StringBuffer reader(source);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module*      mod = parser.parse_module();
        SemanticAnalyser sema;
        sema.exec(mod, 0);
        Array<String> errors;
        for (auto& err: sema.errors) {
            errors.push_back(err->what());
        }
        CHECK(errors.empty());
        delete mod;
    }

    static const SoundnessCase cases[] = {
        // an operand of unknown type gives an unknown result (`path / "a"` is not a str)
        {"unknown_operand",
         "from pathlib import Path\n"
         "root = Path('x')\n"
         "p = root / 'a' / 'b'\n"
         "p.mkdir()\n",
         {}},
        // bytearray += / *=, memoryview(object=...)
        {"bytearray_inplace",
         "x = bytearray(b'a')\n"
         "x += b'c'\n"
         "x *= 2\n"
         "y = 2 * x + x\n"
         "m = memoryview(object=b'kw')\n",
         {}},
        // python creates the attributes on assignment, anywhere: an attribute stored on any
        // object of the module (later, from outside the class, by setattr) may exist
        {"stored_attributes",
         "class Item:\n"
         "    def __del__(self):\n"
         "        print(self.name, self.size)\n"
         "it = Item()\n"
         "it.name = 'a'\n"
         "setattr(it, 'size', 1)\n"
         "print(it.missing)\n",
         {"AttributeError: 'Item' has no attribute 'missing'"}},
        // setattr with a computed name, __dict__: the attributes are not checked
        {"dynamic_attributes",
         "class P:\n"
         "    pass\n"
         "p = P()\n"
         "p.__dict__.update({'x': 1})\n"
         "print(p.x)\n",
         {}},
        // __new__ receives the class; a constructor assigned in the class body
        {"new_receives_class",
         "class P:\n"
         "    def __new__(cls, v):\n"
         "        print(cls.__name__)\n"
         "        return object.__new__(cls)\n"
         "def init(self, a):\n"
         "    pass\n"
         "class DC:\n"
         "    __init__ = init\n"
         "print(P(1), DC(1).a)\n",
         {}},
        // a walrus in a comprehension binds the name in the enclosing scope (PEP 572)
        {"comprehension_walrus",
         "xs = [1, 2, 3]\n"
         "ys = [y := x * 2 for x in xs]\n"
         "print(ys, y + 1)\n"
         "def g():\n"
         "    pairs = [[(last := a * b) for b in xs] for a in xs if (w := a) > 1]\n"
         "    return last, w, pairs\n"
         "print({k: (v := k * 3) for k in xs}, v, sum(s := x for x in xs), s)\n",
         {}},
        // string annotations are forward references (unknown types), the annotations of the
        // local variables are never evaluated, @no_type_check functions are not typed
        {"annotations",
         "from typing import no_type_check\n"
         "class A:\n"
         "    x: int = 0\n"
         "    me: 'Self'\n"
         "    def f(self, b: 'list[int]' = None) -> 'Dict[str, int]':\n"
         "        n: undefined_name = 1\n"
         "        return {}\n"
         "class B(A):\n"
         "    pass\n"
         "print(B().__annotations__)\n"
         "@no_type_check\n"
         "def untyped(x: int) -> str:\n"
         "    return x\n",
         {}},
        // the imports of `if TYPE_CHECKING:` never run; @dataclass adds __match_args__
        {"type_checking_imports",
         "from typing import TYPE_CHECKING\n"
         "from dataclasses import dataclass\n"
         "if TYPE_CHECKING:\n"
         "    import does_not_exist\n"
         "    from nowhere import thing\n"
         "@dataclass\n"
         "class Point:\n"
         "    x: int\n"
         "    y: int\n"
         "match Point(1, 2):\n"
         "    case Point(a, b):\n"
         "        print(a, b)\n",
         {}},
        // range, generators, coroutines and the dict views are objects of their own types
        {"object_types",
         "r = range(1, 11, 2)\n"
         "print(r.start, r.stop, r.step, r.__bool__(), len(r), r.index(3), 'a' in r, r[0])\n"
         "for i in r:\n"
         "    print(i + 1)\n"
         "gen = (x * x for x in r)\n"
         "print(next(gen), list(gen), gen.__name__, gen.gi_running, sum(x for x in r))\n"
         "def squares(n: int) -> int:\n"
         "    for i in range(n):\n"
         "        yield i * i\n"
         "it = squares(3)\n"
         "print(next(it), it.send(None), it.__qualname__)\n"
         "d = {'a': 1, 'b': 2}\n"
         "k = d.keys()\n"
         "print(len(k), sorted(k & {'a'}), sorted(k | ['z']), k - {'a'}, k ^ {'q'}, d.items() & {('a', 1)})\n"
         "for key, value in d.items():\n"
         "    print(key + '', value + 1)\n"
         "print(d.get(1), 2 in d.values())\n",
         {}},
        {"object_type_errors",
         "r = range(3)\n"
         "print(r.nope)\n"
         "print(len(x for x in r))\n",
         {"AttributeError: 'range' object has no attribute 'nope'",
          "TypeError: object of type 'generator[int]' has no len()"}},
        // async functions return coroutines, await gives what they return
        {"coroutines",
         "async def inner() -> str:\n"
         "    return 'inner'\n"
         "async def outer():\n"
         "    s = await inner()\n"
         "    return s.upper()\n"
         "o = outer()\n"
         "print(o.send(None), o.cr_await, o.cr_running, o.cr_suspended)\n"
         "o.close()\n",
         {}},
        // async with uses __aenter__ / __aexit__; super() has the attributes of the bases
        {"async_with_super",
         "class Resource:\n"
         "    async def __aenter__(self):\n"
         "        return 1\n"
         "    async def __aexit__(self, et, exc, tb):\n"
         "        return False\n"
         "class Registry(dict):\n"
         "    def __init__(self, **kw):\n"
         "        super().__init__(a=1, **kw)\n"
         "async def main():\n"
         "    async with Resource() as r:\n"
         "        print(r)\n"
         "print(Registry(b=2))\n",
         {}},
        {"async_with_protocol",
         "class Plain:\n"
         "    pass\n"
         "async def main():\n"
         "    async with Plain():\n"
         "        pass\n",
         {"TypeError: 'Plain' object does not support the asynchronous context manager protocol"}},
        // names bound by code sema does not see: exec, globals(), builtins, metaclass namespaces
        {"dynamic_names",
         "exec('exec_global = 3')\n"
         "print(exec_global)\n"
         "g = globals()\n"
         "g['y'] = 5\n"
         "print(y)\n",
         {}},
        {"exec_namespace",
         "ns = {'__name__': 'generated'}\n"
         "exec('def bump(n=1):\\n    return n', ns)\n"
         "print(ns['bump'](), ns['bump'].__module__)\n",
         {}},
        {"metaclass_namespace",
         "class Meta(type):\n"
         "    @classmethod\n"
         "    def __prepare__(mcs, name, bases):\n"
         "        return {'injected': 1}\n"
         "    def __init__(cls, name, bases, ns):\n"
         "        super().__init__(name, bases, ns)\n"
         "class C(metaclass=Meta):\n"
         "    print(injected)\n",
         {}},
        // values of different types: the type parameter accepts both, or is unknown
        {"type_param_join",
         "class S(str):\n"
         "    pass\n"
         "class F(float):\n"
         "    pass\n"
         "print(max(S('b'), 'a'), max(F(1.0), 2), {3: 'x'}[F(3.0)], {'abc': 1}[S('abc')])\n",
         {}},
        // operator methods called directly return NotImplemented, builtins have object's methods
        {"operator_methods",
         "d = {'a': 1}\n"
         "s = {1}\n"
         "print((1).__lt__('a'), d.__or__(1), d.__ror__({'z': 0}), s.__rand__({1}), [1].__format__(''))\n"
         "d |= [('b', 2)]\n"
         "s |= {3}\n",
         {}},
        // subclasses of the builtins, __index__, unannotated variables grow
        {"builtin_subclasses",
         "class Registry(dict):\n"
         "    pass\n"
         "r = Registry()\n"
         "r['b'] = 2\n"
         "class I(int):\n"
         "    pass\n"
         "i = I(1)\n"
         "i += 1\n"
         "class Idx:\n"
         "    def __index__(self):\n"
         "        return 3\n"
         "print(range(Idx()), ['a'].index(1))\n"
         "total = 0\n"
         "total += 9223372036854775807\n"
         "total += 10 ** 30\n",
         {}},
        // the bindings of a class body are attributes; del unbinds a name; private parameters
        // are mangled; the attributes of the builtin exceptions are not checked
        {"class_body_names",
         "import math as __m\n"
         "class Box:\n"
         "    type Content = bytes\n"
         "    import math as __alias\n"
         "    for k in range(2):\n"
         "        pass\n"
         "    a, b = 1, 2\n"
         "    def get(self):\n"
         "        return self.Content, self.k, self.a, self.__alias\n"
         "    def __f(self, __a, *, __k=0):\n"
         "        return __a\n"
         "    def call(self):\n"
         "        return self.__f(_Box__a=1, _Box__k=2)\n"
         "type = 3\n"
         "del type\n"
         "print(type(None), list[1, 'a'], list[[int, str]])\n"
         "try:\n"
         "    exit(2)\n"
         "except BaseException as e:\n"
         "    print(e.code)\n"
         "q = Box()\n"
         "q.__class__ = Box\n",
         {}},
        // namespace packages, importers changed at runtime
        {"dynamic_imports",
         "import sys\n"
         "sys.modules['fake'] = sys\n"
         "import fake\n"
         "from fake import answer\n",
         {}},
        {"missing_module", "import missing_xyz\n", {"ModuleNotFoundError: No module named 'missing_xyz'"}},
        {"module_annotation_evaluated", "x: undefined_name = 1\n", {"NameError: name 'undefined_name' is not defined"}},
        // __getattribute__ gives any attribute
        {"getattribute_class",
         "class S:\n"
         "    def __getattribute__(self, name):\n"
         "        return name\n"
         "print(S().anything)\n",
         {}},
        // the value of a type alias is evaluated lazily (also once lowered to a function)
        {"lazy_type_alias", "type Missing = undefined_name\ntype Pair[T] = tuple[T, undefined_name]\n", {}},
        // the lowering writes attributes as __builtin_getattr / __builtin_setattr calls
        // the generics are erased: a type parameter is any type
        {"type_params_erased",
         "def f[T](x: T) -> T:\n    return x\n"
         "print(f(1), f('s'))\n"
         "class Box[T]:\n    def __init__(self, item: T):\n        self.item = item\n"
         "b = Box(1)\n",
         {}},
        // f.__defaults__ = (...): a missing argument might have a default at runtime
        {"reassigned_defaults", "def f(x):\n    return x\nf.__defaults__ = (5,)\nprint(f())\n", {}},
        // builtins.__import__ = hook: an import binds whatever the hook returns
        {"import_hook", "import builtins\nbuiltins.__import__ = lambda *a: 42\nimport anything\n", {}},
        {"lowered_builtins_store", "import builtins\nbuiltins.injected = 1\nprint(injected)\n", {}},
        // a function or a method can use a class or a function of the module defined after it
        // (a nested function using a local of the enclosing function bound after it is a NameError)
        {"forward_references",
         "def make() -> Point:\n"
         "    return Point(1, 2)\n"
         "def make_any():\n"
         "    return Point(3, 4)\n"
         "class Point:\n"
         "    def __init__(self, x: int, y: int):\n"
         "        self.x = x\n"
         "        self.y = y\n"
         "class A:\n"
         "    def other(self) -> B:\n"
         "        return B()\n"
         "class B:\n"
         "    pass\n"
         "def outer():\n"
         "    def inner():\n"
         "        return later\n"
         "    later = 1\n"
         "    return inner\n"
         "print(make().x + make_any().y, A().other().__class__.__name__)\n"
         "try:\n"
         "    outer()()\n"
         "except NameError:\n"
         "    pass\n",
         {"NameError: name 'later' is not defined"}},
        // the names a function or a class binds in its body (a nested function, a method) are not
        // names of the module: another function of the module cannot use them
        {"forward_references_not_module_names",
         "def f():\n"
         "    def helper():\n"
         "        return 1\n"
         "    return helper()\n"
         "def g():\n"
         "    return helper()\n"
         "class C:\n"
         "    def meth(self):\n"
         "        return 1\n"
         "def h():\n"
         "    return meth()\n",
         {"NameError: name 'helper' is not defined",
          "NameError: name 'meth' is not defined"}},
        // a call through a Callable[..., R] gives its return type; a call through a function
        // value binds the keyword arguments by name (**kwargs takes any name, the keyword
        // only arguments without a default are required)
        {"callable_values",
         "def apply(f: Callable[..., int], x: int) -> int:\n"
         "    return f(x, 1, 2)\n"
         "def three(a: int, b: int, c: int) -> int:\n"
         "    return a\n"
         "def counter(x: int, *, step: int = 1) -> int:\n"
         "    return x + step\n"
         "def kws(x: int, **kw: int) -> int:\n"
         "    return x\n"
         "def both(x: int, *a: int, **kw: int) -> int:\n"
         "    return x\n"
         "def kwo(x: int, *, k: str = 'a') -> int:\n"
         "    return 1\n"
         "def required(x: int, *, step: int) -> int:\n"
         "    return x + step\n"
         "v = counter\n"
         "q = kws\n"
         "b = both\n"
         "o = kwo\n"
         "lst = [1]\n"
         "w = required\n"
         "print(apply(three, 1), apply(lambda a, b, c: 5, 1))\n"
         "print(w(1, step=2))\n"
         "print(v(1, step=2), v(1), q(1, z=2), q(x=1, z=2), b(1, 2, 3, z=4), b(*lst, z=1))\n"
         "print(o(1), o(1, k='s'), o(x=1, k='s'))\n"
         "kw = {'step': 3}\n"
         "print(v(1, **kw))\n",
         {}},
        // the errors do not cascade: the uses of a value of unknown type are not reported again
        // (an unresolved name, a module sema cannot read); a wrong type is reported where it is
        // used
        {"unresolved_name_does_not_cascade",
         "undefined_name.foo\n"
         "undefined_name[0]\n"
         "undefined_name(1)\n"
         "undefined_name.f(1)\n",
         {"NameError: name 'undefined_name' is not defined",
          "NameError: name 'undefined_name' is not defined",
          "NameError: name 'undefined_name' is not defined",
          "NameError: name 'undefined_name' is not defined"}},
        {"unresolved_name_argument",
         "def f(a: i32) -> None:\n"
         "    pass\n"
         "f(undefined_name)\n",
         {"NameError: name 'undefined_name' is not defined"}},
        // the annotation of an unresolved name is not used: the variable is unknown afterwards
        {"unresolved_annotation_does_not_cascade",
         "x: undefined_name = 1\n"
         "y = x[0]\n",
         {"NameError: name 'undefined_name' is not defined"}},
        // a module sema cannot read binds its name as unknown: `missing_xyz(1)` is not reported
        // again ('module' object is not callable), `x: int = missing_xyz` is not reported again
        // (a wrong type) and `f(ma)` is not reported again (an argument of a wrong type)
        {"unresolved_module_does_not_cascade",
         "import missing_xyz\n"
         "missing_xyz(1)\n"
         "x: int = missing_xyz\n"
         "def f(a: int) -> int:\n"
         "    return a\n"
         "import missing_abc as ma\n"
         "f(ma)\n"
         "from missing_xyz import thing\n"
         "thing.a\n",
         {"ModuleNotFoundError: No module named 'missing_xyz'",
          "ModuleNotFoundError: No module named 'missing_abc'",
          "ModuleNotFoundError: No module named 'missing_xyz'"}},
        // a module the runtime provides is still a module: calling it is an error
        {"runtime_module_is_not_callable", "import os\nos()\n", {"TypeError: 'module' object is not callable"}},
        // a union of an unresolved name and a known type is unknown: it is not reported again
        // where it is used, but a call whose arguments are of a wrong type still is: `f(r, "x")`
        // (one argument of a wrong type) is reported, `f3(r, r, 1)` (only unresolved arguments) is
        // not
        {"unresolved_union_does_not_cascade",
         "def f(a: int, b: int) -> int:\n"
         "    return a + b\n"
         "def f3(a: int, b: int, c: int) -> int:\n"
         "    return a + b + c\n"
         "def g(r: undefined_name | None) -> None:\n"
         "    f(r, 1)\n"
         "    len(r)\n"
         "    f(r, \"x\")\n"
         "    f3(r, r, 1)\n"
         "f(1, \"x\")\n"
         "f(undefined_name, \"x\")\n",
         {"NameError: name 'undefined_name' is not defined",
          "TypeError: expression `f(r, \"x\")` of type `(undefined_name | None, str) -> int` is not compatible with expression `f` of type `(int, int) -> int`",
          "TypeError: expression `f(1, \"x\")` of type `(i32, str) -> int` is not compatible with expression `f` of type `(int, int) -> int`",
          "NameError: name 'undefined_name' is not defined",
          "TypeError: expression `f(undefined_name, \"x\")` of type `(None, str) -> int` is not compatible with expression `f` of type `(int, int) -> int`"}},
        // a module sema read but whose analysis reported errors keeps its names: the importer is
        // checked with them (only a module sema could not read binds unknown names)
        {"imported_module_errors_are_checked",
         "from cascade_bad import f, K\n"
         "f(\"wrong\")\n"
         "K().nope\n"
         "y: str = f(1)\n",
         {"TypeError: expression `f(\"wrong\")` of type `(str) -> int` is not compatible with expression `f` of type `(int) -> int`",
          "AttributeError: 'K' has no attribute 'nope'",
          "TypeError: expression `y` of type `str` is not compatible with expression `f(1)` of type `int`"}},
        // a wrong type is reported where it is used: x: i32 = "a" keeps i32
        {"wrong_type_cascades",
         "x: i32 = \"a\"\n"
         "y: str = x + 1\n"
         "class P:\n"
         "    pass\n"
         "p: i32 = P()\n"
         "p.x\n"
         "xs: list[i32] = [1, 2]\n"
         "xs[0] = \"a\"\n",
         {"TypeError: expression `x` of type `i32` is not compatible with expression `\"a\"` of type `str`",
          "TypeError: expression `y` of type `str` is not compatible with expression `x + 1` of type `i32`",
          "TypeError: expression `p` of type `i32` is not compatible with expression `P()` of type `P`",
          "AttributeError: 'int' object has no attribute 'x'",
          "TypeError: expression `xs[0]` of type `i32` is not compatible with expression `\"a\"` of type `str`"}},
    };

    for (SoundnessCase const& c: cases) {
        SECTION(c.name) {
            bool                     lowered_ok = true;
            std::vector<std::string> errors     = sema_errors_of(c.code, lowered_ok);
            std::stringstream        shown;
            for (std::string const& err: errors) {
                shown << "  " << err << "\n";
            }
            INFO(c.name << "\n" << c.code << "errors:\n" << shown.str());
            CHECK(errors == c.errors);
            CHECK(lowered_ok);
        }
    }
}
