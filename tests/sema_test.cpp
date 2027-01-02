// 
#include <catch2/catch_all.hpp>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <iostream>
#include <map>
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

TEST_CASE("SEMA_Match_Details") {
    run_testcase("sema", "Match", get_test_cases("cases", "Match"));
}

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
    sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
    sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
        sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
    sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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

// the dial (docs/mode.rst): a module with a name redeclared by an annotation and a call with the
// wrong arity. Lython reports both, python neither, gradual the arity only
TEST_CASE("SEMA_Mode_Python_Drops_Lython_Rules") {
    String  code(String("def f(a, b):\n    return a\n\n"
                        "f(1)\n\n"
                        "x: int = 1\n"
                        "x: str = \"s\"\n"));
    namespace fs = std::filesystem;
    fs::path directory = fs::temp_directory_path() / "lython_sema_mode_test";
    fs::create_directories(directory);
    fs::path file_path = directory / "snippet.py";
    {
        std::ofstream out(file_path.c_str(), std::ios::binary);
        out.write(code.data(), std::streamsize(code.size()));
    }
    String file = file_path.generic_string().c_str();

    auto analyse = [&](Mode mode) {
        String  source(code);
        StringBuffer reader(source, String(file));
        Lexer    lex(reader);
        Parser   parser(lex);
        Module*  mod = parser.parse_module();
        REQUIRE(!parser.has_errors());

        SemanticAnalyser sema;
        sema.options.mode = mode;
        sema.exec(mod, 0);

        Array<Diagnostic> diagnostics = sema.diagnostics(&lex);
        Array<String>     codes;
        for (Diagnostic const& diagnostic: diagnostics) {
            codes.push_back(diagnostic.code);
        }
        delete mod;
        return codes;
    };

    // lython: the arity of the call and the "one name, one type" rule
    Array<String> lython = analyse(Mode::Lython);
    for (String const& kept: lython) { INFO(kept); }
    REQUIRE(lython.size() == 2);
    REQUIRE(lython[0] == "E-type-arity");
    REQUIRE(lython[1] == "E-lython-redeclared");

    // gradual: the type diagnostics, not the lython rules
    Array<String> gradual = analyse(Mode::Gradual);
    REQUIRE(gradual.size() == 1);
    REQUIRE(gradual[0] == "E-type-arity");

    // python: neither
    REQUIRE(analyse(Mode::Python).empty());

    // a code the command line dropped stays in the analysis and is dropped by the consumer: the
    // records of the analyser keep it, the filter of the consumers does not (docs/mode.rst)
    {
        String  source(code);
        StringBuffer reader(source, String(file));
        Lexer    lex(reader);
        Parser   parser(lex);
        Module*  mod = parser.parse_module();

        SemanticAnalyser sema;
        sema.options.mode           = Mode::Lython;
        sema.options.disabled_codes = Array<String>{"E-lython-redeclared"};
        sema.exec(mod, 0);

        // the analysis of the mode keeps the record: only the mode is dropped at the source
        REQUIRE(sema.errors.size() == 2);
        REQUIRE(sema.all_errors.size() == 2);
        REQUIRE(sema.dropped_errors.empty());
        // the consumer boundary drops it
        Array<Diagnostic> shown = filter_diagnostics(sema.diagnostics(&lex), sema.options);
        REQUIRE(shown.size() == 1);
        REQUIRE(shown[0].code == "E-type-arity");
        delete mod;
    }

    // `all_errors` is every error the analysis raised, the refused ones included, and each of them
    // carries its code and its location: an in process consumer (the LSP quickfix of a code the
    // mode refuses) reads it there (docs/mode.rst)
    {
        String  source(code);
        StringBuffer reader(source, String(file));
        Lexer    lex(reader);
        Parser   parser(lex);
        Module*  mod = parser.parse_module();

        SemanticAnalyser sema;
        sema.options.mode = Mode::Python;
        sema.exec(mod, 0);

        REQUIRE(sema.errors.empty());
        REQUIRE(sema.all_errors.size() == 2);
        REQUIRE(sema.dropped_errors.size() == 2);

        // the arity of the call, line 4
        Diagnostic arity = sema.all_errors[0]->diagnostic();
        REQUIRE(arity.code == "E-type-arity");
        REQUIRE(arity.anchor != nullptr);
        REQUIRE(arity.range.lineno == 4);

        // the "one name, one type" rule, line 7
        Diagnostic redeclared = sema.all_errors[1]->diagnostic();
        REQUIRE(redeclared.code == "E-lython-redeclared");
        REQUIRE(redeclared.anchor != nullptr);
        REQUIRE(redeclared.range.lineno == 7);

        delete mod;
    }
}

// the same module in lython mode gives the records it gives today: the default of the analyser is
// the behaviour of a `.ly` file, nothing is dropped by it
TEST_CASE("SEMA_Mode_Lython_Unchanged") {
    String  code(String("x = 1\nprint(undefined_name)\ny: int = \"text\"\n"));
    StringBuffer reader(code, String("snippet.ly"));
    Lexer    lex(reader);
    Parser   parser(lex);
    Module*  mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    // no option is set: the default of the analyser is lython's, the behaviour of a `.ly` file
    sema.exec(mod, 0);

    Array<Diagnostic> diagnostics = sema.diagnostics(&lex);
    REQUIRE(diagnostics.size() == 2);
    REQUIRE(diagnostics[0].code == "E-name-undefined");
    REQUIRE(diagnostics[1].code == "E-type-incompatible");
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
    sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
    call_sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
    sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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

// The types sema builds for a module belong to that module: every node sema made for the
// analysis is owned by the module (GCObject::new_object parents them to GCObject::shared_owner).
// A node owned by another tree (the AST of an imported module, the declarations of builtins.pyi)
// is a type that points into an AST that can be freed: deleting that module would leave the
// types of this module dangling.
static void report_foreign(Array<String> const& foreign) {
    std::stringstream shown;
    for (std::size_t i = 0; i < foreign.size() && i < 20; i++) {
        shown << "  " << foreign[i] << "\n";
    }
    INFO(foreign.size() << " nodes sema built are owned by another AST\n" << shown.str());
}

// the module sema analyses: the one the audit of the ownership starts from
static Module* analyse_module(String const& code, SemanticAnalyser*& sema,
                              ImportLib* importsys = nullptr) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    sema = new SemanticAnalyser(importsys != nullptr ? importsys : ImportLib::instance());
    sema->exec(mod, 0);
    for (auto& err: sema->errors) {
        UNSCOPED_INFO(err->what());
    }
    REQUIRE(sema->errors.empty());
    return mod;
}

static Module* analyse_module(String const& code) {
    SemanticAnalyser* sema = nullptr;
    Module*           mod  = analyse_module(code, sema);
    delete sema;
    return mod;
}

// the audit of the ownership of the types sema made for the analysis of `mod`: the analyser is
// kept, it refers to the nodes of the module (the bindings, the attributes)
static Array<String> audit(SemanticAnalyser& sema, Module* mod) {
    Array<String> foreign;
    sema.audit_ownership(mod, foreign);
    return foreign;
}

TEST_CASE("SEMA_Ownership") {
    // a module the program imports: sema reads its classes and functions to type the calls. The
    // cache is a singleton, its modules are published once: the file is written under a name of
    // this process (the sections of a Catch2 test case run the test case again)
    static String name = fmtstr("sema_ownership_helper_{}", (void*)&builtin_stub());
    {
        // the modules of the cache are read from the file: the module of this test is written
        // under the build directory (the tests run there), under a name of this process
        std::filesystem::path folder = std::filesystem::current_path() / "sema-ownership";
        std::filesystem::create_directories(folder);
        std::ofstream file(folder / (str(name) + ".py"));
        file << "class Helper:\n"
             << "    def __init__(self, n: int):\n"
             << "        self.n = n\n"
             << "    def get(self) -> int:\n"
             << "        return self.n\n"
             << "def twice(x: int) -> int:\n"
             << "    return x * 2\n";
    }
    ImportLib& imported = *ImportLib::instance();
    imported.add_to_path(String(std::filesystem::current_path().string() + "/sema-ownership"));

    // the audit walks the references of the analysis, not its ownership: a type the walk does not
    // reach is a type it does not check, so the walk of the annotations of the program is pinned
    // here (a subscript - list[int], dict[str, int], Iterable[T] - holds its parameter, a type of
    // the analysis)
    SECTION("the audit walks the annotations of the program") {
        SemanticAnalyser* sema = nullptr;
        Module*           mod  = analyse_module(String("xs: list[int] = [1, 2]\n"
                                            "ys: dict[str, int] = {'a': 1}\n"
                                            "zs: list[list[int]] = [[1]]\n"
                                            "ws: tuple[int, ...] = (1,)\n"
                                            "def f(a: list[int]) -> dict[str, int]:\n"
                                            "    return {}\n"),
                        sema);
        Array<String> walked;
        Audit         probe(mod, walked);
        probe.object(mod);
        // the types of the annotations were walked: the walk did not stop at the subscript
        // (list[int], dict[str, int], tuple[int, ...]: the parameter of the container is a type
        // of this module, the audit checks it like the others)
        for (NodeKind kind: {NodeKind::Subscript, NodeKind::Name, NodeKind::ArrayType,
                             NodeKind::DictType, NodeKind::TupleType}) {
            bool seen = false;
            for (auto const& entry: probe.seen) {
                if (Node const* node = dynamic_cast<Node const*>(entry.first);
                    node != nullptr && node->kind == kind) {
                    seen = true;
                }
            }
            INFO(str(kind));
            CHECK(seen);
        }
        delete sema;
        delete mod;
    }

    SECTION("the classes and functions of the program") {
        SemanticAnalyser* sema = nullptr;
        Module*           mod  = analyse_module(String("class Point:\n"
                                            "    def __init__(self, x: int, y: int = 0):\n"
                                            "        self.x = x\n"
                                            "        self.y = y\n"
                                            "    def get(self) -> int:\n"
                                            "        return self.x\n"
                                            "p = Point(1, 2)\n"
                                            "q = p.get()\n"
                                            "r = len([1, 2])\n"
                                            "s = 'a'.upper()\n"
                                            "t = range(3)\n"
                                            "xs: list[int] = [1, 2]\n"
                                            "def f(a: int) -> int:\n"
                                            "    return a\n"
                                            "u = f(1)\n"),
                        sema);
        Array<String> foreign = audit(*sema, mod);
        report_foreign(foreign);
        CHECK(foreign.empty());
        delete sema;
        delete mod;
    }

    SECTION("the names an import binds") {
        // `from <the module> import Helper, twice` binds the class and the function of the
        // imported module: their types (the arrow of the function, the constructor of the class)
        // are read from that AST, the ones sema makes from them belong to the module that reads
        SemanticAnalyser* sema = nullptr;
        Module*           mod  = analyse_module(String("from " + str(name) + " import Helper, twice\n"
                                            "h = Helper(1)\n"
                                            "v = h.get()\n"
                                            "w = twice(2)\n"
                                            "xs: list[int] = [1, 2]\n"
                                            "ys: dict[str, int] = {'a': 1}\n"),
                        sema);
        Array<String> foreign = audit(*sema, mod);
        for (std::size_t i = 0; i < foreign.size(); i++) {
            UNSCOPED_INFO(foreign[i]);
        }
        CHECK(foreign.empty());
        delete sema;
        delete mod;
    }

    SECTION("the module of the cache is dropped from it, the types of the program stay") {
        // the module the program read is dropped from the cache (ImportLib::remove_module) and
        // its analysis is freed: the types of the program are nodes of its own tree, none of
        // them points into the AST of the module that is gone (under ASan a type that does would
        // be a heap-use-after-free when the program reads it)
        static String gone = fmtstr("sema_ownership_gone_{}", (void*)&builtin_stub());
        std::filesystem::path folder = std::filesystem::current_path() / "sema-ownership";
        std::filesystem::create_directories(folder);
        {
            std::ofstream file(folder / (str(gone) + ".py"));
            file << "class Point:\n"
                 << "    def __init__(self, x: int, y: int = 0):\n"
                 << "        self.x = x\n"
                 << "        self.y = y\n"
                 << "    def get(self) -> int:\n"
                 << "        return self.x\n"
                 << "def twice(x: int) -> int:\n"
                 << "    return x * 2\n"
                 << "counted: int = 0\n";
        }
        ImportLib& imported = *ImportLib::instance();
        imported.add_to_path(String(std::filesystem::current_path().string() + "/sema-ownership"));

        SemanticAnalyser* sema = nullptr;
        Module*           mod  = analyse_module(String("from " + str(gone) + " import Point, twice, counted\n"
                                              "p = Point(1, 2)\n"
                                              "v = p.get()\n"
                                              "w = twice(2)\n"
                                              "c: int = counted\n"
                                              "xs: list[int] = [1, 2]\n"),
                                       sema);
        Array<String> foreign = audit(*sema, mod);
        for (std::size_t i = 0; i < foreign.size(); i++) {
            UNSCOPED_INFO(foreign[i]);
        }
        CHECK(foreign.empty());

        // the module is gone: the cache frees its analysis and its tree
        REQUIRE(imported.remove_module(String(gone)));

        // the types of the program are read here, after the module they were made from is gone
        for (StringRef bound: {StringRef("p"), StringRef("v"), StringRef("w"), StringRef("c"),
                               StringRef("xs")}) {
            BindingEntry const* entry = sema->bindings.find(bound);
            REQUIRE(entry != nullptr);
            REQUIRE(entry->type != nullptr);
            INFO(bound << ": " << meta::type_name(entry->type->class_id));
            String shown = str(entry->type);
            UNSCOPED_INFO(bound << ": " << shown);
            CHECK(GCObject::tree_root(entry->type) == mod);
        }
        delete sema;
        delete mod;
    }

    SECTION("the type of a class of builtins.pyi is not cached on it") {
        SemanticAnalyser* sema = nullptr;
        Module*           mod  = analyse_module(String("r = len([1, 2])\n"
                                                       "t = range(3)\n"
                                                       "s = 'a'.upper()\n"),
                        sema);
        // the annotations of the stub are subscripts (list[int], dict[str, int], Iterable[T]):
        // the types sema substitutes for them are made under this module, none of them is owned
        // by the AST of the stub
        Array<String> foreign = audit(*sema, mod);
        report_foreign(foreign);
        CHECK(foreign.empty());

        // the declarations of the stub are shared by every analysis of the process: the type of
        // their constructor is not cached on them (it would belong to the module that read them
        // last, see SemanticAnalyser::build_constructor_type)
        for (auto const& entry: builtin_stub().class_defs) {
            ClassDef const* cls = entry.first;
            INFO(str(entry.second));
            CHECK(cls->shared);
            CHECK(cls->ctor_t == nullptr);
        }

        delete sema;
        delete mod;
    }
}

TEST_CASE("SEMA_Ownership_Star_Import") {
    // `from m import *` binds the public names of the module the cache read with their types:
    // the type of a name of that module is a node of its AST, the binding of the analysis that
    // reads it must not point into it (the module is dropped from the cache, its analysis is
    // freed). The types are read of the analysis, like the names of `from m import x`
    static String name = fmtstr("sema_ownership_star_{}", (void*)&builtin_stub());
    std::filesystem::path folder = std::filesystem::current_path() / "sema-ownership";
    std::filesystem::create_directories(folder);
    {
        std::ofstream file(folder / (str(name) + ".py"));
        file << "class Helper:\n"
             << "    def __init__(self, n: int):\n"
             << "        self.n = n\n"
             << "    def get(self) -> int:\n"
             << "        return self.n\n"
             << "def twice(x: int) -> int:\n"
             << "    return x * 2\n"
             << "counted: int = 0\n"
             << "_private = 'hidden'\n";
    }
    ImportLib& imported = *ImportLib::instance();
    imported.add_to_path(String(std::filesystem::current_path().string() + "/sema-ownership"));

    SemanticAnalyser* sema = nullptr;
    Module*           mod  = analyse_module(String("from " + str(name) + " import *\n"
                                                   "h = Helper(1)\n"
                                                   "v = h.get()\n"
                                                   "w = twice(2)\n"
                                                   "c: int = counted\n"
                                                   "xs: list[int] = [1, 2]\n"),
                                            sema);
    Array<String> foreign = audit(*sema, mod);
    for (std::size_t i = 0; i < foreign.size(); i++) {
        UNSCOPED_INFO(foreign[i]);
    }
    CHECK(foreign.empty());

    // the types of the names the star import bound are read of this analysis: the type of a
    // function and of a variable is a node sema made for the analysis of the module read (an
    // arrow, the target of the assignment), it is a node of the tree of this analysis, not a node
    // of the AST of the module (SemanticAnalyser::read_type: its AST can be freed under the
    // binding, the module is dropped from the cache)
    for (StringRef bound: {StringRef("twice"), StringRef("counted")}) {
        BindingEntry const* entry = sema->bindings.find(bound);
        REQUIRE(entry != nullptr);
        REQUIRE(entry->type != nullptr);
        INFO(bound << ": " << meta::type_name(entry->type->class_id));
        CHECK(GCObject::tree_root(entry->type) == mod);
    }

    // the star import bound the names of the module (the public ones, not the private ones)
    CHECK(sema->bindings.find(StringRef("Helper")) != nullptr);
    CHECK(sema->bindings.find(StringRef("twice")) != nullptr);
    CHECK(sema->bindings.find(StringRef("counted")) != nullptr);
    CHECK(sema->bindings.find(StringRef("_private")) == nullptr);

    delete sema;
    delete mod;
}

// the types of the bindings of a program, read after the module it imported was freed: each one
// is a node of the tree of the program (`mod`), or a static builtin type of src/sema/builtin.cpp
// (the type of a class is `Type`: no owner, it lives as long as the process). A type that points
// into the freed AST is a heap-use-after-free under ASan in str(), and its tree_root is neither
// without ASan
static void read_types_after_free(SemanticAnalyser& sema, Module* mod,
                                  std::initializer_list<StringRef> names) {
    for (StringRef bound: names) {
        BindingEntry const* entry = sema.bindings.find(bound);
        REQUIRE(entry != nullptr);
        REQUIRE(entry->type != nullptr);
        String shown = str(entry->type);
        UNSCOPED_INFO(bound << ": " << shown);
        CHECK(!shown.empty());
        bool static_builtin = entry->type->shared && entry->type->get_gc_parent() == nullptr &&
                              entry->type->kind == NodeKind::BuiltinType;
        CHECK((GCObject::tree_root(entry->type) == mod || static_builtin));
    }
}

TEST_CASE("SEMA_Ownership_Deleted_Module") {
    // a module the program imports that the cache did not parse (ImportLib::add_module: a native
    // module of the VM, the module of a test). The cache shares it when it publishes it but does
    // not take it over: the caller owns its AST, the cache frees only its analyser
    static String name = fmtstr("sema_ownership_deleted_{}", (void*)&builtin_stub());

    // the module the program reads: its own analysis, the cache publishes it (add_module)
    StringBuffer readertwo(String("class Point:\n"
                                  "    def __init__(self, x: int, y: int = 0):\n"
                                  "        self.x = x\n"
                                  "        self.y = y\n"
                                  "    def get(self) -> int:\n"
                                  "        return self.x\n"
                                  "def twice(x: int) -> int:\n"
                                  "    return x * 2\n"));
    Lexer        lexertwo(readertwo);
    Parser       parsertwo(lexertwo);
    Module*      given = parsertwo.parse_module();
    REQUIRE(!parsertwo.has_errors());

    // the program that reads it: the module is published by add_module, the import binds the
    // nodes of `given` (the cache reads the files: the module is written under the build
    // directory, under a name of this process)
    ImportLib  lib;
    REQUIRE(lib.add_module(name, given));
    lib.add_to_path(String(std::filesystem::current_path().string() + "/sema-ownership"));
    {
        std::filesystem::path folder = std::filesystem::current_path() / "sema-ownership";
        std::filesystem::create_directories(folder);
        std::ofstream file(folder / (str(name) + ".py"));
        file << "class Point:\n"
             << "    def __init__(self, x: int, y: int = 0):\n"
             << "        self.x = x\n"
             << "        self.y = y\n"
             << "    def get(self) -> int:\n"
             << "        return self.x\n"
             << "def twice(x: int) -> int:\n"
             << "    return x * 2\n";
    }

    SemanticAnalyser* sema = nullptr;
    Module*           mod  = analyse_module(String("from " + str(name) + " import Point, twice\n"
                                                   "p = Point(1, 2)\n"
                                                   "v = p.get()\n"
                                                   "w = twice(2)\n"
                                                   "xs: list[int] = [1, 2]\n"),
                                        sema,
                                        &lib);

    Array<String> foreign = audit(*sema, mod);
    for (std::size_t i = 0; i < foreign.size(); i++) {
        UNSCOPED_INFO(foreign[i]);
    }
    CHECK(foreign.empty());

    // the types of the bindings are read here, while the module the program read is still there:
    // the ones the import bound are the types sema made for this analysis (a copy of the type of
    // the module it read, SemanticAnalyser::own_type), none of them is a node of the AST of the
    // module (a type that points into it is a heap-use-after-free under ASan once it is gone)
    for (StringRef bound: {StringRef("p"), StringRef("v"), StringRef("w"), StringRef("xs"),
                           StringRef("twice"), StringRef("Point")}) {
        BindingEntry const* entry = sema->bindings.find(bound);
        REQUIRE(entry != nullptr);
        String shown = entry->type != nullptr ? str(entry->type) : String("<none>");
        UNSCOPED_INFO(bound << ": " << shown);
        if (entry->type != nullptr) {
            CHECK(!GCObject::owned_by(entry->type, given));
        }
    }

    // the module the program read is dropped from the cache (the cache frees its analyser, the
    // AST stays owned by the caller above) and the caller frees its AST: the types of the program
    // are read afterwards, while the program and its analysis are still there (a type that points
    // into the freed AST is a heap-use-after-free under ASan here)
    REQUIRE(lib.remove_module(StringRef(name)));
    delete given;
    given = nullptr;
    read_types_after_free(*sema, mod, {StringRef("p"), StringRef("v"), StringRef("w"),
                                       StringRef("xs"), StringRef("twice"), StringRef("Point")});
    delete mod;
    delete sema;
}

// the types of a program that imports a module the cache parsed: none of them may point into the
// AST of the module read. The module is dropped from the cache (its analysis is freed) and the
// types of the program are read: under ASan a type that points into the freed AST is reported
// where it is read (a `str()` of the type, a diagnostic of the program)
TEST_CASE("SEMA_Ownership_Cache_Module") {
    static String name = fmtstr("sema_ownership_cache_{}", (void*)&builtin_stub());
    std::filesystem::path folder = std::filesystem::current_path() / "sema-ownership";
    std::filesystem::create_directories(folder);
    {
        std::ofstream file(folder / (str(name) + ".py"));
        file << "class Point:\n"
             << "    def __init__(self, x: int, y: int = 0):\n"
             << "        self.x = x\n"
             << "        self.y = y\n"
             << "    def get(self) -> int:\n"
             << "        return self.x\n"
             << "    def both(self, a: int, b: int) -> int:\n"
             << "        return a + b\n"
             << "def twice(x: int) -> int:\n"
             << "    return x * 2\n"
             << "counted: int = 0\n";
    }
    ImportLib& imported = *ImportLib::instance();
    imported.add_to_path(String(std::filesystem::current_path().string() + "/sema-ownership"));

    SemanticAnalyser* sema = nullptr;
    Module*           mod  = analyse_module(String("from " + str(name) + " import Point, twice, counted\n"
                                                   "p = Point(1, 2)\n"
                                                   "v = p.get()\n"
                                                   "w = twice(2)\n"
                                                   "c: int = counted\n"
                                                   "xs: list[int] = [1, 2]\n"
                                                   "def add(a: int, b: int) -> int:\n"
                                                   "    return a + b\n"
                                                   "t = p.both(1, 2)\n"),
                                            sema);

    // the audit of the ownership: every type of the program is a node of its own tree, none of
    // them is a node of the AST of the module the program read
    Array<String> foreign = audit(*sema, mod);
    for (std::size_t i = 0; i < foreign.size(); i++) {
        UNSCOPED_INFO(foreign[i]);
    }
    CHECK(foreign.empty());

    // the types of the bindings are read here, before the module goes away: the type of a name
    // the import bound is a node sema made for this analysis (SemanticAnalyser::read_type), the
    // type of a class is the class itself (a node sema made for the analysis of the module that
    // declared it, shared when the cache published that module: it is not copied)
    for (StringRef bound: {StringRef("p"), StringRef("v"), StringRef("w"), StringRef("c"),
                           StringRef("xs"), StringRef("t"), StringRef("twice")}) {
        BindingEntry const* entry = sema->bindings.find(bound);
        REQUIRE(entry != nullptr);
        String shown = entry->type != nullptr ? str(entry->type) : String("<none>");
        UNSCOPED_INFO(bound << ": " << shown);
        if (entry->type != nullptr) {
            CHECK(GCObject::tree_root(entry->type) == mod);
        }
    }
    // the class an import bound: its type is the class of the module read (a shared node)
    {
        BindingEntry const* entry = sema->bindings.find(StringRef("Point"));
        REQUIRE(entry != nullptr);
        REQUIRE(entry->type != nullptr);
        UNSCOPED_INFO("Point: " << str(entry->type));
        CHECK(entry->type->shared);
    }

    // the module is dropped from the cache: its analysis is freed, its AST is freed with it
    REQUIRE(imported.remove_module(StringRef(name)));

    // the types of the program are read now, after the module they were made from is gone
    for (StringRef bound: {StringRef("p"), StringRef("v"), StringRef("w"), StringRef("c"),
                           StringRef("xs"), StringRef("t"), StringRef("twice")}) {
        BindingEntry const* entry = sema->bindings.find(bound);
        REQUIRE(entry != nullptr);
        String shown = entry->type != nullptr ? str(entry->type) : String("<none>");
        UNSCOPED_INFO(bound << ": " << shown);
        if (entry->type != nullptr) {
            CHECK(GCObject::tree_root(entry->type) == mod);
        }
    }

    // the diagnostics of the program are printed after the module is gone: the printer reads the
    // nodes of the module, a diagnostic that points into the AST of the module read is a
    // heap-use-after-free here
    {
        StringBuffer source("from " + str(name) + " import Point, twice\n"
                            "p = Point(1, 2)\n"
                            "v = p.get()\n"
                            "w = twice(2)\n"
                            "p.nope\n");
        Lexer        lex(source);
        Parser       parser(lex);
        Module*      bad = parser.parse_module();
        REQUIRE(!parser.has_errors());

        SemanticAnalyser bad_sema;
        bad_sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
        bad_sema.exec(bad, 0);
        Array<Diagnostic> diagnostics = bad_sema.diagnostics(&lex);
        CHECK(!diagnostics.empty());
        bad_sema.show_diagnostic(std::cout, &lex);
        delete bad;
    }

    delete sema;
    delete mod;
}

// the types of a program that imports a module of another ImportLib (a module the cache of the
// process did not parse: the register VM analyses every module it compiles with a cache of its
// own). The module is published by add_module (the cache shares it, it does not take it over),
// the program reads it and the module is dropped: its types are read afterwards
TEST_CASE("SEMA_Ownership_Published_Module") {
    static String name = fmtstr("sema_ownership_published_{}", (void*)&builtin_stub());

    // the module the program reads: the cache publishes it (add_module), its caller owns its AST
    // (the module is written under the build directory, under a name of this process: the sections
    // of a Catch2 test case run the test case again)
    {
        std::filesystem::path folder = std::filesystem::current_path() / "sema-ownership";
        std::filesystem::create_directories(folder);
        std::ofstream file(folder / (str(name) + ".py"));
        file << "class Point:\n"
             << "    def __init__(self, x: int, y: int = 0):\n"
             << "        self.x = x\n"
             << "        self.y = y\n"
             << "    def get(self) -> int:\n"
             << "        return self.x\n"
             << "def twice(x: int) -> int:\n"
             << "    return x * 2\n";
    }

    StringBuffer given_source(String("class Point:\n"
                                     "    def __init__(self, x: int, y: int = 0):\n"
                                     "        self.x = x\n"
                                     "        self.y = y\n"
                                     "    def get(self) -> int:\n"
                                     "        return self.x\n"
                                     "def twice(x: int) -> int:\n"
                                     "    return x * 2\n"));
    Lexer        given_lex(given_source);
    Parser       given_par(given_lex);
    Module*      given = given_par.parse_module();
    REQUIRE(!given_par.has_errors());

    ImportLib lib;
    REQUIRE(lib.add_module(name, given));
    lib.add_to_path(String(std::filesystem::current_path().string() + "/sema-ownership"));

    SemanticAnalyser* sema = nullptr;
    Module*           mod  = analyse_module(String("from " + str(name) + " import Point, twice\n"
                                                   "p = Point(1, 2)\n"
                                                   "v = p.get()\n"
                                                   "w = twice(2)\n"
                                                   "xs: list[int] = [1, 2]\n"),
                                            sema,
                                            &lib);
    Array<String> foreign = audit(*sema, mod);
    for (std::size_t i = 0; i < foreign.size(); i++) {
        UNSCOPED_INFO(foreign[i]);
    }
    CHECK(foreign.empty());

    // the module is dropped from the cache (its analyser is freed here, its AST stays owned by
    // the caller above) and the caller frees its AST: the types of the program are read
    // afterwards, while the program and its analysis are still there
    REQUIRE(lib.remove_module(StringRef(name)));
    delete given;
    given = nullptr;
    read_types_after_free(*sema, mod, {StringRef("p"), StringRef("v"), StringRef("w"),
                                       StringRef("xs"), StringRef("twice"), StringRef("Point")});
    delete mod;
    delete sema;
}

// the audit reports what it must: the ownership tests above only check that nothing is reported,
// an audit that reports nothing would pass them. Foreign nodes (nodes of the module the program
// read) are planted into the analysis one at a time, each must be reported, then restored
TEST_CASE("SEMA_Ownership_Audit_Reports") {
    static String name = fmtstr("sema_ownership_reports_{}", (void*)&builtin_stub());

    {
        std::filesystem::path folder = std::filesystem::current_path() / "sema-ownership";
        std::filesystem::create_directories(folder);
        std::ofstream file(folder / (str(name) + ".py"));
        file << "class Point:\n"
             << "    def __init__(self, x: int):\n"
             << "        self.x = x\n"
             << "def twice(x: int) -> int:\n"
             << "    return x * 2\n";
    }

    StringBuffer given_source(String("class Point:\n"
                                     "    def __init__(self, x: int):\n"
                                     "        self.x = x\n"
                                     "def twice(x: int) -> int:\n"
                                     "    return x * 2\n"));
    Lexer        given_lex(given_source);
    Parser       given_par(given_lex);
    Module*      given = given_par.parse_module();
    REQUIRE(!given_par.has_errors());

    ImportLib lib;
    REQUIRE(lib.add_module(name, given));
    lib.add_to_path(String(std::filesystem::current_path().string() + "/sema-ownership"));

    SemanticAnalyser* sema = nullptr;
    Module*           mod  = analyse_module(String("from " + str(name) + " import Point, twice\n"
                                                   "p = Point(1)\n"
                                                   "w = twice(2)\n"),
                                            sema,
                                            &lib);
    CHECK(audit(*sema, mod).empty());

    BindingEntry* point_entry = sema->bindings.find(StringRef("Point"));
    BindingEntry* twice_entry = sema->bindings.find(StringRef("twice"));
    BindingEntry* p_entry     = sema->bindings.find(StringRef("p"));
    BindingEntry* w_entry     = sema->bindings.find(StringRef("w"));
    REQUIRE(point_entry != nullptr);
    REQUIRE(twice_entry != nullptr);
    REQUIRE(p_entry != nullptr);
    REQUIRE(w_entry != nullptr);

    // the values of the imported names are the declarations of the module read (not reported)
    CHECK(point_entry->imported);
    CHECK(twice_entry->imported);
    CHECK_FALSE(p_entry->imported);
    ClassDef*    foreign_class = cast<ClassDef>(point_entry->value);
    FunctionDef* foreign_def   = cast<FunctionDef>(twice_entry->value);
    REQUIRE(foreign_class != nullptr);
    REQUIRE(foreign_def != nullptr);
    REQUIRE(GCObject::tree_root(foreign_def) != mod);
    REQUIRE(foreign_def->returns.has_value());
    REQUIRE(foreign_def->type != nullptr);
    ExprNode* foreign_name  = foreign_def->returns.value();  // `int` of `-> int`, a Name of the module read
    Arrow*    foreign_arrow = foreign_def->type;
    REQUIRE(foreign_name->kind == NodeKind::Name);

    // a binding type that is a foreign Name
    TypeExpr* w_type = w_entry->type;
    w_entry->type    = foreign_name;
    CHECK_FALSE(audit(*sema, mod).empty());
    w_entry->type = w_type;

    // a binding type that is a foreign Arrow
    TypeExpr* twice_type = twice_entry->type;
    twice_entry->type    = foreign_arrow;
    CHECK_FALSE(audit(*sema, mod).empty());
    twice_entry->type = twice_type;

    // an Arrow of the analysis whose `returns` is a foreign Name
    Arrow* own_arrow = cast<Arrow>(twice_type);
    REQUIRE(own_arrow != nullptr);
    REQUIRE(GCObject::tree_root(own_arrow) == mod);
    ExprNode* own_returns = own_arrow->returns;
    own_arrow->returns    = foreign_name;
    CHECK_FALSE(audit(*sema, mod).empty());
    own_arrow->returns = own_returns;

    // a ClassType of the analysis whose `def` is the class of the module read: it dangles once
    // that module is freed (Printer::classtype reads def->name)
    ClassType* own_class_type = mod->new_object<ClassType>();
    own_class_type->def       = foreign_class;
    TypeExpr* p_type          = p_entry->type;
    p_entry->type             = own_class_type;
    CHECK_FALSE(audit(*sema, mod).empty());
    p_entry->type = p_type;

    // the value of a binding no import made (`p = Point(1)`) is walked, a foreign one is reported
    Node* p_value  = p_entry->value;
    p_entry->value = foreign_name;
    CHECK_FALSE(audit(*sema, mod).empty());
    p_entry->value = p_value;

    // restored: nothing is reported again
    CHECK(audit(*sema, mod).empty());

    delete mod;
    delete sema;
    REQUIRE(lib.remove_module(StringRef(name)));
    delete given;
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
static Array<String> lowered_sema_errors(Module* lowered, Array<StringRef> const* open_names = nullptr) {
    SemanticAnalyser sema;
    sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
    sema.rewrite_calls = false;
    // the names of the lowering pass (its temporaries) are open: the "one name, one type" rule
    // does not hold on the lowered tree
    if (open_names != nullptr) {
        sema.open_names = *open_names;
    }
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
        sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
    // the cases of the corpus are the cases of a `.ly` file: they are analysed in lython mode,
    // the mode that reports every diagnostic (docs/mode.rst). The dial is a setting of the
    // analysis, not a change of what the corpus expects
    sema.options.mode = Mode::Lython;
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
                Array<String> lowered_errors = lowered_sema_errors(anf_mod, &anf.temps);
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
        sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
        // the names of lib/ have their types: a misuse is reported (an unknown name accepts it)
        CHECK(here("from textwrap import dedent\ndedent(1, 2, 3)\n") ==
              std::vector<std::string>{
                  "TypeError: dedent() takes 1 positional argument but 3 were given"});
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

// an import cycle (lib/ has them): a module being imported binds its names as unknown, each module
// is read once. A module that cannot be read is not left reserved: it is looked up again
TEST_CASE("SEMA_Import_Cycle") {
    std::map<std::string, int> reads;
    ImportLib                  lib;
    lib.read_files     = false;
    lib.runtime_module = [](String const& name) { return name.rfind("cyc_", 0) == 0; };
    lib.read_source    = [&reads](String const& name) {
        reads[name.c_str()] += 1;
        ImportLib::ModuleSource source;
        if (name == "cyc_a") {
            source.code = "import cyc_b\nA = 1\n";
        } else if (name == "cyc_b") {
            source.code = "from cyc_a import A\nB = A\n";
        }
        return source;
    };

    String           code("import cyc_a\nfrom cyc_b import B\n");
    StringBuffer     reader(code);
    Lexer            lex(reader);
    Parser           parser(lex);
    Module*          mod = parser.parse_module();
    SemanticAnalyser sema(&lib);
    sema.exec(mod, 0);
    CHECK(sema.errors.empty());
    CHECK(reads["cyc_a"] == 1);
    CHECK(reads["cyc_b"] == 1);
    delete mod;

    CHECK(lib.importfile(StringRef("cyc_missing")) == nullptr);
    CHECK(lib.importfile(StringRef("cyc_missing")) == nullptr);
    CHECK(reads["cyc_missing"] == 2);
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

    SECTION("--path: the modules of the program are looked up there") {
        std::filesystem::path dir = std::filesystem::temp_directory_path() / "lython_lint_path";
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "lint_path_helper.py") << "def h(a):\n    return a\n";
        std::ofstream(dir / "lint_path_main.py") << "from lint_path_helper import h\nh(1, 2)\n";
        std::string main = (dir / "lint_path_main.py").string();
        std::string path = dir.string();

        // found: the call is checked against the helper (one error: h takes 1 argument). The
        // file is a `.py` one and the arity of a call is a type diagnostic (docs/mode.rst), so
        // the lint runs in lython mode: the case is about the import path, not about the dial
        std::vector<std::string> argv{"lint", "--quiet", "--mode", "lython", "--path", path,
                                      main};
        LinterCmd                cmd;
        cmd.parser();
        cmd.args->parse_args(argv);
        std::ostringstream captured;
        std::streambuf*    previous = std::cout.rdbuf(captured.rdbuf());
        int                code     = cmd.main(*cmd.args);
        std::cout.rdbuf(previous);
        std::string out = captured.str();
        CHECK(code == 1);
        CHECK(out.find("ModuleNotFoundError") == std::string::npos);
        CHECK(out.find("h() takes 1 positional argument but 2 were given") != std::string::npos);
        std::filesystem::remove_all(dir);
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
            require_section(name);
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
            sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
                Array<String> folded_lowered_errors = lowered_sema_errors(folded_lowered, &folded_anf.temps);
                INFO(name << ": the lowered folded program has " << folded_lowered_errors.size() << " sema errors");
                CHECK(folded_lowered_errors.empty());
                delete folded_lowered;
            }

            // SEMA -> LOWERING -> SEMA: the lowering of a valid program is valid
            if (sema.errors.empty() && !generated) {
                ANormalForm anf;
                Module*     lowered = cast<Module>(anf.module(mod, 0));

                Array<String>     lowered_errors = lowered_sema_errors(lowered, &anf.temps);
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
                Array<String> folded_lowered_errors = lowered_sema_errors(folded_lowered, &folded_anf.temps);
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
    require_a_section_ran();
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
    // the cases are the cases of a `.ly` file: lython mode, the one that reports every
    // diagnostic (docs/mode.rst)
    sema.options.mode = Mode::Lython;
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
        Array<String> lowered_errors = lowered_sema_errors(lowered, &anf.temps);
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
                sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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
        sema.options.mode = Mode::Lython;  // the cases are `.ly` cases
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

    // a cache of its own, empty: the threads race to import and publish the same modules
    ImportLib lib;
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
                    errors[t].push_back(err->what());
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
         "it: Any = squares(3)\n"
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
        // a generator: `-> T` is what it yields, a call is generator[T]
        {"generators",
         "def gen(n: int) -> int:\n"
         "    for i in range(n):\n"
         "        yield i * i\n"
         "g = gen(3)\n"
         "print(next(g), list(g), g.gi_running)\n"
         "f = lambda: (yield 1)\n"
         "print(list(f()), type(f()).__name__)\n",
         {}},
        // the value of a `return` in a generator is the value of the StopIteration: the
        // annotation says nothing about it, whatever the body does (a `return` before the first
        // `yield` is one too)
        {"generator_return_value",
         "def gen() -> int:\n"
         "    yield 1\n"
         "    return 's'\n"
         "def early(flag: bool) -> int:\n"
         "    if flag:\n"
         "        return 's'\n"
         "    yield 1\n"
         "def main():\n"
         "    r = yield from gen()\n"
         "    yield r\n"
         "    yield from early(False)\n"
         "print(list(main()))\n",
         {}},
        // a directly called lambda is a function value: its arguments are checked, and the call
        // gives the type of its body (a generator lambda gives generator[Any])
        {"lambda_call",
         "f = lambda: (yield 1)\n"
         "print(list(f()))\n"
         "y = (lambda x: x + 1)(1, 2)\n"
         "z: str = (lambda: 1)()\n"
         "a = (lambda: (yield 1))(5)\n",
         {"TypeError: lambda x: x + 1() takes 1 positional argument but 2 were given",
          "TypeError: expression `z` of type `str` is not compatible with expression `(lambda: 1)()` of type `i32`",
          "TypeError: lambda: (yield 1)() takes 0 positional arguments but 1 was given"}},
        // a generator lambda called through a name is a generator function too: the call gives
        // generator[Any], not the type of its body
        {"generator_lambda_name",
         "f = lambda: (yield 7)\n"
         "print(list(f()))\n"
         "q: int = f()\n"
         "def use() -> int:\n"
         "    r: int = f()\n"
         "    return 0\n"
         "print(use())\n",
         {"TypeError: expression `q` of type `int` is not compatible with expression `f()` of type `generator[Any]`",
          "TypeError: expression `r` of type `int` is not compatible with expression `f()` of type `generator[Any]`"}},
        // the call of a generator function is generator[T] (`T` what it yields), the call of a
        // generator lambda generator[Any]
        {"generator_annotation",
         "f = lambda: (yield 1)\n"
         "print(list(f()))\n"
         "def gen() -> int:\n"
         "    yield 1\n"
         "g: str = gen()\n"
         "print(list(gen()))\n",
         {"TypeError: expression `g` of type `str` is not compatible with expression `gen()` of type `generator[int]`"}},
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
        // the names a `with` or an unpacking binds in a class body are attributes of the type
        // their binding carries: the uses of them in the body are typed, and the "one name, one
        // type" rule holds for them (see class_body_retype)
        {"class_body_bindings",
         "import math\n"
         "from math import sqrt\n"
         "class Ctx:\n"
         "    def __enter__(self):\n"
         "        return 5\n"
         "    def __exit__(self, *args):\n"
         "        return False\n"
         "class D:\n"
         "    with Ctx() as cm:\n"
         "        got = cm\n"
         "    import math\n"
         "    from math import sqrt\n"
         "    a, b = 1, 's'\n"
         "    use = cm + 1\n"
         "    pi = math.pi\n"
         "    root = sqrt(16)\n"
         "    both = a, b\n"
         "print(D.got, D.use, D.pi, D.root, D.both)\n",
         {}},
        // the target of a `for` does not fix the type of its attribute, at any depth of the
        // class body: the name is bound again with another type without an error. `del` unbinds
        // the attribute of the name, the next binding of it is its first one sema knows, and the
        // name of an `except E as e` is not an attribute of the class (python deletes it)
        {"class_body_open_bindings",
         "class D:\n"
         "    for i in range(2):\n"
         "        i = 's'\n"
         "    if True:\n"
         "        for j in range(2):\n"
         "            pass\n"
         "    j = 's'\n"
         "    while False:\n"
         "        for k in range(2):\n"
         "            pass\n"
         "    k = 's'\n"
         "    try:\n"
         "        for m in range(2):\n"
         "            pass\n"
         "    except ValueError:\n"
         "        pass\n"
         "    m = 's'\n"
         "    try:\n"
         "        raise ValueError('v')\n"
         "    except ValueError as e:\n"
         "        pass\n"
         "    e = 1\n"
         "    import math\n"
         "    import os as math\n"
         "    a, b = 1, 2\n"
         "    del a\n"
         "    a = 's'\n"
         "print(D.i, D.j, D.k, D.m, D.e, D.a)\n",
         {}},
        // the "one name, one type" rule of the class body: the names a `with` or an unpacking
        // binds fix the type of their attribute like the assignments do, the target of a `for`
        // does not (the loop binds it again at every step), at any depth of the body
        {"class_body_retype",
         "class Ctx:\n"
         "    def __enter__(self):\n"
         "        return 5\n"
         "    def __exit__(self, *args):\n"
         "        return False\n"
         "class D:\n"
         "    with Ctx() as cm:\n"
         "        pass\n"
         "    cm = 's'\n"
         "    a, b = 1, 2\n"
         "    b = 's'\n"
         "    import math\n"
         "    math = 1\n"
         "    for i in range(2):\n"
         "        i = 's'\n"
         "    if True:\n"
         "        for j in range(2):\n"
         "            pass\n"
         "    j = 's'\n"
         "print(D.cm, D.a, D.b, D.math, D.i, D.j)\n",
         {"TypeError: 'cm' is i32, it cannot be a str; annotate it Any to allow both",
          "TypeError: 'b' is i32, it cannot be a str; annotate it Any to allow both",
          "TypeError: 'math' is Module, it cannot be a i32; annotate it Any to allow both"}},
        // the rule holds for the names an assignment binds first and a `with` or an `import`
        // binds after it: the type of the attribute is the one of its first binding, the binding
        // of another type is the error (the reversed order of class_body_retype above)
        {"class_body_retype_reversed",
         "class Ctx:\n"
         "    def __enter__(self):\n"
         "        return 5\n"
         "    def __exit__(self, *args):\n"
         "        return False\n"
         "class Ctx2:\n"
         "    def __enter__(self):\n"
         "        return 's'\n"
         "    def __exit__(self, *args):\n"
         "        return False\n"
         "class D:\n"
         "    cm = 1\n"
         "    with Ctx() as cm:\n"
         "        pass\n"
         "    with Ctx2() as cm:\n"
         "        pass\n"
         "print(D.cm)\n",
         {"TypeError: 'cm' is i32, it cannot be a str; annotate it Any to allow both"}},
        // a `def` or a `class` of a block of the class body is a member of the class (the
        // conditional method definition), and a `del` of a block unbinds the attribute of the
        // name at any depth: the next binding of it is its first one sema knows
        {"class_body_nested_defs",
         "class D:\n"
         "    if True:\n"
         "        def f(self) -> int:\n"
         "            return 1\n"
         "        class C:\n"
         "            v = 2\n"
         "    else:\n"
         "        def f(self) -> int:\n"
         "            return 2\n"
         "    try:\n"
         "        def g(self) -> int:\n"
         "            return 5\n"
         "    except Exception:\n"
         "        pass\n"
         "    with open(__file__) as fh:\n"
         "        def h(self) -> int:\n"
         "            return 6\n"
         "    c, d = 1, 2\n"
         "    if True:\n"
         "        del c\n"
         "    c = 's'\n"
         "    try:\n"
         "        del d\n"
         "    except Exception:\n"
         "        pass\n"
         "    d = 's'\n"
         "    e, k = 1, 2\n"
         "    del e, k\n"
         "    e = 's'\n"
         "print(D().f(), D.C.v, D().g(), D().h(), D.c, D.d, D.e)\n",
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
        // ... and only for that function: the module does not relax the calls of its other
        // functions
        {"defaults_of_one_function",
         "def g(a, b):\n    return a + b\n"
         "def f(x):\n    return x\n"
         "f.__defaults__ = (5,)\n"
         "print(g(1, 2))\n"
         "print(g(1))\n",
         {"TypeError: g() missing 1 required positional argument: 'b'"}},
        // the defaults stored through a value sema cannot name (an alias, a parameter of another
        // function, an attribute of a class) keep the module wide relaxation: python runs them
        {"defaults_of_an_alias",
         "def f(x):\n    return x\n"
         "g = f\n"
         "g.__defaults__ = (5,)\n"
         "print(f())\n",
         {}},
        {"defaults_of_a_parameter",
         "def setd(fn):\n    fn.__defaults__ = (5,)\n    return fn\n"
         "def f(x):\n    return x\n"
         "setd(f)\n"
         "print(f())\n",
         {}},
        {"defaults_of_a_method",
         "class C:\n"
         "    def m(self, a):\n"
         "        return a\n"
         "C.m.__defaults__ = (5,)\n"
         "print(C().m())\n",
         {}},
        // the store belongs to the class it is written on: an attribute stored on C exists on C
        // and on its subclasses, not on the other classes of the module
        {"stored_on_one_class",
         "class A:\n"
         "    pass\n"
         "class B:\n"
         "    pass\n"
         "A.x = 1\n"
         "print(B().x)\n",
         {"AttributeError: 'B' has no attribute 'x'"}},
        // ... a `self.x = 1` keeps the module wide rule: `self` is a parameter, its class is not
        // known before the analysis
        {"stored_on_one_class_self",
         "class A:\n"
         "    def get(self):\n"
         "        self.x = 1\n"
         "        return self.x\n"
         "class B:\n"
         "    pass\n"
         "print(A().get(), B().x)\n",
         {}},
        // ... on its bases too, however deep the inheritance is
        {"stored_on_a_base",
         "class A:\n"
         "    pass\n"
         "class B(A):\n"
         "    pass\n"
         "class C(B):\n"
         "    pass\n"
         "A.x = 1\n"
         "print(B().x, C().x)\n",
         {}},
        // a store on one base of a class is read on the class that has both of them
        {"stored_on_one_base",
         "class A:\n"
         "    pass\n"
         "class B:\n"
         "    pass\n"
         "class C(A, B):\n"
         "    pass\n"
         "B.y = 1\n"
         "print(C().y)\n",
         {}},
        // ... and on a subclass of the class it is read through: a value typed Base may be a Sub
        {"stored_on_a_subclass_self",
         "class Base:\n"
         "    def get(self):\n"
         "        return self.x\n"
         "class Sub(Base):\n"
         "    pass\n"
         "Sub.x = 1\n"
         "print(Sub().get())\n",
         {}},
        {"stored_on_a_subclass_mixin",
         "class Mixin:\n"
         "    def show(self):\n"
         "        return self.label\n"
         "class A(Mixin):\n"
         "    pass\n"
         "A.label = 'a'\n"
         "print(A().show())\n",
         {}},
        {"stored_on_a_subclass_param",
         "class Base:\n"
         "    pass\n"
         "class Sub(Base):\n"
         "    pass\n"
         "def f(o: Base):\n"
         "    return o.x\n"
         "Sub.x = 1\n"
         "print(f(Sub()))\n",
         {}},
        // ... on the other base of a common subclass
        {"stored_on_a_sibling_base",
         "class A:\n"
         "    def get(self):\n"
         "        return self.y\n"
         "class B:\n"
         "    pass\n"
         "class C(A, B):\n"
         "    pass\n"
         "B.y = 1\n"
         "print(C().get())\n",
         {}},
        // a decorated definition binds what the decorator returns: the module wide rule
        {"stored_on_a_decorated_class",
         "class D:\n"
         "    pass\n"
         "def deco(cls):\n"
         "    return D\n"
         "@deco\n"
         "class C:\n"
         "    pass\n"
         "C.x = 1\n"
         "print(D().x)\n",
         {}},
        {"defaults_of_a_decorated_function",
         "def g(a):\n"
         "    return a\n"
         "def deco(fn):\n"
         "    return g\n"
         "@deco\n"
         "def f():\n"
         "    return 0\n"
         "f.__defaults__ = (5,)\n"
         "print(g())\n",
         {}},
        // `C` of `C.x = 1` inside a function is not the class of the module: the store keeps the
        // module wide rule (python prints 1: inside f the parameter C is D)
        {"class_name_of_a_parameter",
         "class C:\n"
         "    pass\n"
         "class D:\n"
         "    pass\n"
         "def f(C):\n"
         "    C.x = 1\n"
         "f(D)\n"
         "print(D().x)\n",
         {}},
        // ... a local of a function, a `global` rebound inside one, a lambda parameter
        {"class_name_of_a_local",
         "class C:\n"
         "    pass\n"
         "class D:\n"
         "    pass\n"
         "def f():\n"
         "    C = D\n"
         "    C.x = 1\n"
         "f()\n"
         "print(D().x)\n",
         {}},
        {"class_name_global_in_a_function",
         "class C:\n"
         "    pass\n"
         "class D:\n"
         "    pass\n"
         "def f(k):\n"
         "    global C\n"
         "    C = k\n"
         "f(D)\n"
         "C.x = 1\n"
         "print(D().x)\n",
         {}},
        {"class_name_of_a_lambda_parameter",
         "class C:\n"
         "    pass\n"
         "class D:\n"
         "    pass\n"
         "f = lambda C: setattr(C, 'x', 1)\n"
         "f(D)\n"
         "print(D().x)\n",
         {}},
        {"class_name_of_a_walrus",
         "class C:\n"
         "    pass\n"
         "class D:\n"
         "    pass\n"
         "def f():\n"
         "    if (C := D):\n"
         "        C.x = 1\n"
         "f()\n"
         "print(D().x)\n",
         {}},
        {"class_name_of_a_comprehension",
         "class C:\n"
         "    pass\n"
         "class D:\n"
         "    pass\n"
         "def f():\n"
         "    [setattr(C, 'x', 1) for C in [D]]\n"
         "f()\n"
         "print(D().x)\n",
         {}},
        {"class_name_bound_twice",
         "class C:\n"
         "    pass\n"
         "class C:\n"
         "    pass\n"
         "class D:\n"
         "    pass\n"
         "C.x = 1\n"
         "print(D().x)\n",
         {}},
        {"class_name_rebound",
         "class C:\n"
         "    pass\n"
         "class D:\n"
         "    pass\n"
         "cond = True\n"
         "if cond:\n"
         "    C = D\n"
         "C.x = 1\n"
         "print(D().x)\n",
         {}},
        // the same through setattr, and through self in a method of the class
        {"stored_on_one_class_setattr",
         "class A:\n"
         "    pass\n"
         "class B:\n"
         "    pass\n"
         "setattr(A, 'x', 1)\n"
         "print(B().x)\n",
         {"AttributeError: 'B' has no attribute 'x'"}},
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

// one name, one type: the first binding of a name in its scope fixes its type, a later binding
// of another type is an error (`Any` opts out). The report points at the first declaration.
TEST_CASE("SEMA_One_Name_One_Type") {
    auto has = [](std::vector<std::string> const& errors, std::string const& what) {
        for (std::string const& error: errors) {
            if (error.find(what) != std::string::npos) {
                return true;
            }
        }
        return false;
    };

    SECTION("annotated redeclaration") {
        bool lowered = true;
        auto errors  = sema_errors_of("x: i32 = 1\nx: str = \"s\"\n", lowered);
        INFO(join("\n", Array<String>(errors.begin(), errors.end())));
        REQUIRE(errors.size() == 1);
        CHECK(has(errors, "'x' redeclared as str, was i32 at line 1"));
    }
    SECTION("annotated name assigned another type") {
        bool lowered = true;
        // a plain assignment does not redeclare the name: it is a value of another type
        // assigned to it, the message of the inferred names (the line of the first declaration
        // is in the related location of the record)
        auto errors  = sema_errors_of("x: i32 = 1\nx = \"s\"\n", lowered);
        INFO(join("\n", Array<String>(errors.begin(), errors.end())));
        REQUIRE(errors.size() == 1);
        CHECK(has(errors, "'x' is i32, it cannot be a str"));
        // the same for a name annotated with a builtin type of the stubs
        auto builtin = sema_errors_of("x: i32 = 0\nx = \"s\"\n", lowered);
        INFO(join("\n", Array<String>(builtin.begin(), builtin.end())));
        REQUIRE(builtin.size() == 1);
        CHECK(has(builtin, "'x' is i32, it cannot be a str"));
    }
    SECTION("unannotated name assigned another type") {
        bool lowered = true;
        auto errors  = sema_errors_of("x = 1\nx = \"s\"\n", lowered);
        REQUIRE(errors.size() == 1);
        CHECK(has(errors, "'x' is i32, it cannot be a str; annotate it Any to allow both"));
    }
    SECTION("Any opts out") {
        bool lowered = true;
        CHECK(sema_errors_of("x: Any = 1\nx = \"s\"\nx = 1.5\n", lowered).empty());
        // the marker of the rule under its other spellings
        CHECK(sema_errors_of("x: Any | str = 1\nx = \"s\"\n", lowered).empty());
    }
    SECTION("one report per name") {
        bool lowered = true;
        auto errors  = sema_errors_of("t = 0\nt = \"s\"\nt = 1.5\n", lowered);
        REQUIRE(errors.size() == 1);
    }
    SECTION("the scopes are separate") {
        bool lowered = true;
        // the rule is per scope: the same name of two functions is reported once per function
        // (the name of the module is a third one of its own)
        auto errors  = sema_errors_of("def f():\n    x = 1\n    x = \"s\"\n"
                                      "def g():\n    x = 1\n    x = \"s\"\n",
                                      lowered);
        INFO(join("\n", Array<String>(errors.begin(), errors.end())));
        REQUIRE(errors.size() == 2);
        CHECK(has(errors, "'x' is i32, it cannot be a str"));
        // a name reported in one scope does not silence the same name of another one
        auto nested  = sema_errors_of("def f():\n    x = 1\n    x = \"s\"\n"
                                      "def g():\n    def h():\n        x = 1\n        x = \"s\"\n",
                                      lowered);
        INFO(join("\n", Array<String>(nested.begin(), nested.end())));
        REQUIRE(nested.size() == 2);
    }
    SECTION("the branches do not join") {
        bool lowered = true;
        // the branches of an `if` are two bindings of the same name of the same scope and the
        // rule reports the one that does not match the type of the first (there is no implicit
        // join of the branches to a union): a name bound before the `if` and again in one of
        // its branches is reported (the condition is not a constant, the branches are analysed)
        auto errors  = sema_errors_of("c = True\nif c:\n    x = 1\n    x = \"s\"\n", lowered);
        INFO(join("\n", Array<String>(errors.begin(), errors.end())));
        CHECK(has(errors, "is i32, it cannot be a str"));
        // the two branches of an `if` bind the same name with two types: the rule reports it,
        // the branches are not joined to a union
        auto branches = sema_errors_of("c = True\nif c:\n    y = 1\nelse:\n    y = \"s\"\n",
                                       lowered);
        INFO(join("\n", Array<String>(branches.begin(), branches.end())));
        REQUIRE(branches.size() == 1);
        CHECK(has(branches, "'y' is i32, it cannot be a str"));
        // the same inside a function
        auto local = sema_errors_of("def f(c):\n    if c:\n        y = 1\n    else:\n        y = \"s\"\n",
                                    lowered);
        INFO(join("\n", Array<String>(local.begin(), local.end())));
        REQUIRE(local.size() == 1);
        CHECK(has(local, "'y' is i32, it cannot be a str"));
        // the branches of a name declared `Any` hold values of several types
        CHECK(sema_errors_of("c = True\nif c:\n    y: Any = 1\nelse:\n    y = \"s\"\n", lowered)
                  .empty());
    }
    SECTION("a class attribute keeps its first type") {
        bool lowered = true;
        auto errors  = sema_errors_of("class C:\n    x: i32 = 0\n    x = \"s\"\n", lowered);
        REQUIRE(errors.size() == 1);
    }
    SECTION("the same type is not a retype") {
        bool lowered = true;
        CHECK(sema_errors_of("class C:\n    x: i32 = 0\n\n    def __init__(self):\n"
                             "        self.x = 2\n",
                             lowered)
                  .empty());
    }
    SECTION("a value of the type of the name is not a retype") {
        bool lowered = true;
        // a plain assignment of a value the name accepts is not a redeclaration of it, whatever
        // the annotation of the name is (`x: int = 0` then `x = 2`)
        CHECK(sema_errors_of("x: int = 0\nx = 2\ny: i32 = 0\ny = 3\n", lowered).empty());
        // the same for the attributes a method binds on `self`
        CHECK(sema_errors_of("class N:\n    x: int = 0\n\n    def set(self, v: int):\n"
                             "        self.x = v\n",
                             lowered)
                  .empty());
        // the attributes a method binds on `self` keep their first type too: the report of the
        // rule is the only diagnostic of the attribute (its uses are not reported again). The
        // attribute is reported through the typecheck of the binding of it, the name of it is
        // the one the report of the rule carries
        auto self_attr = sema_errors_of("class N:\n\n    def __init__(self):\n"
                                        "        self.x = 1\n\n    def set(self):\n"
                                        "        self.x = \"s\"\n\n    def get(self):\n"
                                        "        return self.x\n",
                                        lowered);
        INFO(join("\n", Array<String>(self_attr.begin(), self_attr.end())));
        REQUIRE(self_attr.size() == 1);
        CHECK(has(self_attr, "`self.x` of type `i32` is not compatible with"));
        // a value of another type is still an error: the name is bound with the type of its
        // first binding, so the report of the rule is the only diagnostic of it (its uses are
        // not reported again, the name keeps the type of the first binding)
        auto errors = sema_errors_of("x: int = 0\nx = \"s\"\nprint(x)\n", lowered);
        INFO(join("\n", Array<String>(errors.begin(), errors.end())));
        REQUIRE(errors.size() == 1);
        CHECK(has(errors, "'x' is int, it cannot be a str"));
        // the same for a name sema infers: the first assignment fixes its type (`i32`), the
        // second one does not match it and the name keeps the type of the first one
        auto inferred = sema_errors_of("x = 1\nx = \"s\"\nprint(x)\n", lowered);
        INFO(join("\n", Array<String>(inferred.begin(), inferred.end())));
        REQUIRE(inferred.size() == 1);
        CHECK(has(inferred, "'x' is i32, it cannot be a str"));
    }
    SECTION("an unannotated parameter does not fix the type of the name") {
        bool lowered = true;
        // the parameter of a function is bound before its body is analysed, but sema does not
        // know the type of its value: the first binding of the body is its first one sema knows
        CHECK(sema_errors_of("def f(a):\n    a = \"s\"\n", lowered).empty());
        // the body binds the name twice: the first body binding (`a = 1`) fixes the type of the
        // name, the second one (`a = "s"`) is a retype of it
        auto errors = sema_errors_of("def f(a):\n    a = 1\n    a = \"s\"\n", lowered);
        INFO(join("\n", Array<String>(errors.begin(), errors.end())));
        REQUIRE(errors.size() == 1);
        CHECK(has(errors, "'a' is i32, it cannot be a str"));
    }
    SECTION("an annotated parameter keeps its annotation") {
        bool lowered = true;
        // the annotation of the parameter fixes its type: a value of another type is an error,
        // a plain assignment does not redeclare the name (the message is the one of an inferred
        // name)
        auto errors  = sema_errors_of("def f(a: i32):\n    a = \"s\"\n", lowered);
        INFO(join("\n", Array<String>(errors.begin(), errors.end())));
        REQUIRE(errors.size() == 1);
        CHECK(has(errors, "'a' is i32, it cannot be a str"));
        // a second annotation of another type redeclares the parameter
        auto again   = sema_errors_of("def f(a: i32):\n    a: str = \"s\"\n", lowered);
        INFO(join("\n", Array<String>(again.begin(), again.end())));
        REQUIRE(again.size() == 1);
        CHECK(has(again, "'a' redeclared as str, was i32"));
        // a value of the type of the annotation is not a retype of it
        CHECK(sema_errors_of("def f(a: i32):\n    a = 2\n", lowered).empty());
    }
    SECTION("the target of a for does not fix the type of the name") {
        bool lowered = true;
        // the loop binds its target again at every step: the binding of the target is not the
        // first binding sema knows of the name
        CHECK(sema_errors_of("def f(xs):\n    for x in xs:\n        pass\n    x = \"s\"\n",
                             lowered)
                  .empty());
        // a name bound before the loop keeps its type: the loop is not a retype of it
        CHECK(sema_errors_of("def f(xs):\n    x = 1\n    for x in xs:\n        pass\n", lowered)
                  .empty());
    }
    SECTION("the code and the related location") {
        String  code(String("x: i32 = 1\nx: str = \"s\"\n"));
        StringBuffer reader(code, String("snippet.ly"));
        Lexer    lex(reader);
        Parser   parser(lex);
        Module* mod = parser.parse_module();
        REQUIRE(!parser.has_errors());

        SemanticAnalyser sema;
        // the rule is lython's own: lython mode reports it (docs/mode.rst)
        sema.options.mode = Mode::Lython;
        sema.exec(mod, 0);
        Array<Diagnostic> diagnostics = sema.diagnostics(&lex);
        INFO(diagnostics.size());
        REQUIRE(diagnostics.size() == 1);
        Diagnostic const& diagnostic = diagnostics[0];
        CHECK(diagnostic.code == "E-lython-redeclared");
        REQUIRE(diagnostic.related.size() == 1);
        CHECK(std::string(diagnostic.related[0].message.data(),
                          diagnostic.related[0].message.size()) == "first declared here");
        CHECK(diagnostic.related[0].range.lineno == 1);
        // the related location is the name `x` of the first declaration (`x: i32 = 1`), not
        // its value `1` (columns 9..10)
        CHECK(diagnostic.related[0].range.col_offset == 0);
        CHECK(diagnostic.related[0].range.end_col_offset == 1);
        // the same for a name sema infers: the first assignment fixes its type, the second one
        // does not match it, and the related location is the name of the first assignment
        String  inferred(String("x = 1\nx = \"s\"\n"));
        StringBuffer reader2(inferred, String("snippet.ly"));
        Lexer    lex2(reader2);
        Parser   parser2(lex2);
        Module* mod2 = parser2.parse_module();
        REQUIRE(!parser2.has_errors());

        SemanticAnalyser sema2;
        sema2.options.mode = Mode::Lython;
        sema2.exec(mod2, 0);
        Array<Diagnostic> diagnostics2 = sema2.diagnostics(&lex2);
        INFO(diagnostics2.size());
        REQUIRE(diagnostics2.size() == 1);
        CHECK(std::string(diagnostics2[0].code) == "E-type-incompatible");
        REQUIRE(diagnostics2[0].related.size() == 1);
        CHECK(diagnostics2[0].related[0].range.lineno == 1);
        // the related location is the name `x` of the first assignment (`x = 1`), not its
        // value `1` (columns 4..5)
        CHECK(diagnostics2[0].related[0].range.col_offset == 0);
        CHECK(diagnostics2[0].related[0].range.end_col_offset == 1);

        // an unannotated parameter does not fix the type: the related location is the `a` of
        // the first body binding (`a = 1`, line 2, column 4), not the parameter; a module name
        // of the same spelling is another name
        String  param(String("a = 0\n\ndef f(a):\n    a = 1\n    a = \"s\"\n"));
        StringBuffer reader3(param, String("snippet.ly"));
        Lexer    lex3(reader3);
        Parser   parser3(lex3);
        Module* mod3 = parser3.parse_module();
        REQUIRE(!parser3.has_errors());

        SemanticAnalyser sema3;
        sema3.options.mode = Mode::Lython;
        sema3.exec(mod3, 0);
        Array<Diagnostic> diagnostics3 = sema3.diagnostics(&lex3);
        INFO(diagnostics3.size());
        REQUIRE(diagnostics3.size() == 1);
        CHECK(std::string(diagnostics3[0].code) == "E-type-incompatible");
        CHECK(diagnostics3[0].range.lineno == 5);
        REQUIRE(diagnostics3[0].related.size() == 1);
        CHECK(diagnostics3[0].related[0].range.lineno == 4);
        CHECK(diagnostics3[0].related[0].range.col_offset == 4);
        CHECK(diagnostics3[0].related[0].range.end_col_offset == 5);
        delete mod;
        delete mod2;
        delete mod3;
    }
}
