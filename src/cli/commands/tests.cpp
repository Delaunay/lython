#include "cli/commands/tests.h"

#include "ast/nodes.h"
#include "ast/ops.h"
#include "cli/coverage_options.h"
#include "cli/mode_options.h"
#include "diagnostics.h"
#include "diagnostics_json.h"
#include "json/json.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "rvm/coverage.h"
#include "rvm/compiler.h"
#include "rvm/library.h"
#include "rvm/vm.h"
#include "sema/errors.h"
#include "sema/importlib.h"
#include "sema/sema.h"
#include "utilities/object.h"
#include "utilities/strings.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace lython {

namespace fs = std::filesystem;

// =============================================================================
// Options
// =============================================================================

struct TestOptions {
    std::vector<std::string> paths;     // the paths given on the command line (default: ".")
    std::vector<std::string> keywords;  // -k: a test runs when one of them is in its id
    bool verbose  = false;              // -v: one line per test
    bool failfast = false;              // -x: stop at the first failure
    bool strict   = false;              // --strict: the sema errors stop a file
    bool no_stdlib = false;             // --no-stdlib: the VM core only
    // --json <file>: the report as a JSON document, written to the file
    std::string json_path;
    // --coverage (cli/coverage_options.h): the lines and the branches of the run, reported once
    // every test file ran. Every file runs in its own VM and they share one Coverage
    bool                     coverage_measure = false;
    std::string              coverage_format  = "text";
    std::vector<std::string> coverage_include;
    std::vector<std::string> coverage_omit;
    // the dial of the analysis (docs/mode.rst): the mode, the features and the code overrides of
    // the files of the run. The corpus runner of the python mode epic drives it
    AnalysisOptions analysis;
};

// the exit statuses of the runner (like pytest)
enum ExitStatus
{
    Passed  = 0,  // every test passed
    Failed  = 1,  // a test failed or errored
    Usage   = 2,  // a path could not be read, or a file could not be collected
    NoTests = 5,  // no test was found
};

// =============================================================================
// Discovery
// =============================================================================

bool starts_with(std::string const& text, std::string const& prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

// a test file: `test_*.py` or `*_test.py`, not a hidden one
bool is_test_file(std::string const& path) {
    fs::path p(path);
    if (p.extension() != ".py") {
        return false;
    }
    std::string name = p.stem().string();
    if (name.empty() || name[0] == '.') {
        return false;
    }
    return starts_with(name, "test_") || (name.size() > 5 && name.compare(name.size() - 5, 5, "_test") == 0);
}

// a directory the discovery does not walk into: a hidden one, a build directory, a cache
bool is_skipped_dir(std::string const& name) {
    return name.empty() || name[0] == '.' || name == "__pycache__" || name == "build" || name == "node_modules";
}

// the test files under a path (a file given on the command line is taken as it is), `bad_path`
// is set when the path could not be read
void collect_files(fs::path const& path, std::vector<std::string>& out, bool& bad_path) {
    std::error_code error;
    if (fs::is_regular_file(path, error)) {
        if (is_test_file(path.string())) {
            out.push_back(path.string());
        }
        return;
    }
    if (!fs::is_directory(path, error)) {
        bad_path = true;
        return;
    }

    std::vector<std::string> names;
    for (fs::directory_iterator it(path, error), end; it != end; it.increment(error)) {
        names.push_back(it->path().filename().string());
    }
    if (error) {
        bad_path = true;
        return;
    }
    std::sort(names.begin(), names.end());
    for (std::string const& name: names) {
        if (is_skipped_dir(name)) {
            continue;
        }
        collect_files(path / name, out, bad_path);
    }
}

std::vector<std::string> discover(TestOptions const& options, bool& bad_path) {
    std::vector<std::string> files;
    bad_path = false;
    std::vector<std::string> paths =
        options.paths.empty() ? std::vector<std::string>{"."} : options.paths;
    for (std::string const& path: paths) {
        collect_files(fs::path(path), files, bad_path);
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
}

// =============================================================================
// The tests of a file (found on the AST, after sema)
// =============================================================================

struct FoundTest {
    std::string id;    // `file::Class::test` (`file::test` for a function)
    std::string klass;  // the class of a method (empty: a function of the module)
    std::string name;   // the name of the function
    std::string text;   // the source text of its asserts
};

// the name of a node
std::string node_name(Identifier name) { return std::string(name); }

// the source text of an expression, as python's ast.unparse() writes it
std::string expression_text(ExprNode const* expr) {
    if (expr == nullptr) {
        return "";
    }
    std::stringstream ss;
    try {
        unparse(expr, ss);
    } catch (RecursionDepthError const&) {
        return "";
    }
    return ss.str();
}

// the asserts of a body, one per line: `assert a == b`
std::string body_text(Array<StmtNode*> const& body) {
    std::string text;
    for (StmtNode* stmt: body) {
        Assert* assertion = stmt != nullptr ? cast<Assert>(stmt) : nullptr;
        if (assertion == nullptr) {
            continue;
        }
        if (!text.empty()) {
            text += "\n";
        }
        text += "assert " + expression_text(assertion->test);
        // `assert a == b, "why"`: the message of the assertion is part of what it tests
        if (assertion->msg.has_value()) {
            text += ", " + expression_text(assertion->msg.value());
        }
    }
    return text;
}

// a class `Test*` with no `__init__`: the runner makes its instances
bool is_test_class(ClassDef* cls) {
    if (!starts_with(node_name(cls->name), "Test")) {
        return false;
    }
    for (StmtNode* member: cls->body) {
        FunctionDef* def = member != nullptr ? cast<FunctionDef>(member) : nullptr;
        if (def != nullptr && node_name(def->name) == "__init__") {
            return false;
        }
    }
    return true;
}

// the tests of a body: the functions `test_*` of the module, the methods `test_*` of the
// `Test*` classes (`klass` is the class being looked at, empty: the module level)
void collect_tests(Array<StmtNode*> const& body, std::vector<FoundTest>& out, std::string const& klass) {
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        if (FunctionDef* def = cast<FunctionDef>(stmt)) {
            std::string name = node_name(def->name);
            if (starts_with(name, "test_")) {
                FoundTest test;
                test.name = name;
                test.text = body_text(def->body);
                out.push_back(test);
            }
            continue;
        }
        if (ClassDef* cls = cast<ClassDef>(stmt)) {
            if (!is_test_class(cls)) {
                continue;
            }
            std::string name = node_name(cls->name);
            collect_tests(cls->body, out, name);
        }
    }
}

// =============================================================================
// One test file
// =============================================================================

struct TestFile {
    std::string path;
    std::string module;  // the name of the module in the VM (the stem of the file)
    std::vector<FoundTest> tests;
    // the diagnostics of the file as JSON records (the report ships them; made while the module
    // the records point into is still there)
    json::Array diagnostic_json;
    bool has_setup_module    = false;
    bool has_teardown_module = false;
    // the classes that have a setup / teardown method
    std::vector<std::string> setup_classes;
    std::vector<std::string> teardown_classes;
    // the file could not be collected: `error` is what to report against it
    bool        broken = false;
    std::string error;
};

std::string module_name(std::string const& path) {
    std::string stem = fs::path(path).stem().string();
    std::string name;
    for (char c: stem) {
        name.push_back(std::isalnum((unsigned char)c) || c == '_' ? c : '_');
    }
    if (name.empty() || std::isdigit((unsigned char)name[0])) {
        name = "test_" + name;
    }
    return name;
}

// read, parse and analyse one test file, fill its tests and its setup / teardown
void analyse_file(TestFile& file, TestOptions const& options) {
    file.module = module_name(file.path);

    std::ifstream input(file.path, std::ios::binary);
    if (!input) {
        file.broken = true;
        file.error  = "cannot open " + file.path;
        return;
    }
    std::stringstream buffer;
    buffer << input.rdbuf();
    std::string code = buffer.str();

    StringBuffer reader(code, String(file.path.c_str()));
    Lexer      lex(reader);
    Parser     parser(lex);
    // the dial of the run (docs/mode.rst): the parser carries it and reads the `# lython:` pragma
    // of the file into it
    parser.options = options.analysis;
    std::unique_ptr<Module> mod(parser.parse_module());
    if (parser.has_errors()) {
        std::stringstream ss;
        parser.show_diagnostics(ss);
        file.broken = true;
        file.error  = ss.str();
        return;
    }
    // the tests are found on the AST after sema: the expressions are then complete (the
    // annotations, the reordered arguments) and print back as python writes them
    // the modules of the register VM have no source sema can read (as `lython lint` does)
    ImportLib* lib = ImportLib::instance();
    lib->runtime_module = [](String const& name) { return rvm::provides_module(std::string(name.c_str())); };

    // what sema makes from the shared builtin types belongs to this module (as analyse_code does)
    GCObject* previous_owner = GCObject::shared_owner();
    GCObject::shared_owner() = mod.get();

    SemanticAnalyser sema(lib);
    sema.rewrite_calls = false;
    // the dial is set before the analysis: `sema_error` drops an error whose code it refuses
    sema.options = parser.options;
    try {
        sema.exec(mod.get(), 0);
    } catch (RecursionDepthError const&) {
        GCObject::shared_owner() = previous_owner;
        file.broken = true;
        file.error  = "RecursionError: maximum recursion depth exceeded during compilation";
        mod.reset();
        return;
    }

    // the diagnostics of the errors of the module, printed like `lython lint` prints them
    Array<Diagnostic> diagnostics = sema.diagnostics(&lex);
    std::size_t       blocking    = count_blocking(diagnostics);
    if (options.strict && blocking > 0) {
        std::stringstream ss;
        for (Diagnostic const& diagnostic: diagnostics) {
            if (!is_blocking(diagnostic.severity)) {
                continue;
            }
            SemaErrorPrinter(ss, &lex).print(diagnostic);
            ss << "\n";
        }
        ss << blocking << " error(s) (--strict)";
        GCObject::shared_owner() = previous_owner;
        file.broken = true;
        file.error  = ss.str();
        mod.reset();
        return;
    }

    // the diagnostics of the file, kept for the JSON report (they point into the module, which
    // is freed at the end of the function: the records of the report are made here, not after)
    file.diagnostic_json = diagnostics_array(diagnostics);

    // the tests of the module and the methods of its Test* classes, in the order of the file
    for (StmtNode* stmt: mod->body) {
        if (FunctionDef* def = stmt != nullptr ? cast<FunctionDef>(stmt) : nullptr) {
            std::string name = node_name(def->name);
            if (!starts_with(name, "test_")) {
                continue;
            }
            FoundTest test;
            test.name = name;
            test.text = body_text(def->body);
            test.id   = file.path + "::" + name;
            file.tests.push_back(test);
            continue;
        }
        ClassDef* cls = cast<ClassDef>(stmt);
        if (cls == nullptr || !is_test_class(cls)) {
            continue;
        }
        std::string name = node_name(cls->name);
        std::vector<FoundTest> methods;
        collect_tests(cls->body, methods, name);
        for (FoundTest& method: methods) {
            method.klass = name;
            method.id    = file.path + "::" + name + "::" + method.name;
            file.tests.push_back(method);
        }
    }

    for (StmtNode* stmt: mod->body) {
        if (FunctionDef* def = stmt != nullptr ? cast<FunctionDef>(stmt) : nullptr) {
            std::string name = node_name(def->name);
            file.has_setup_module    = file.has_setup_module || name == "setup_module";
            file.has_teardown_module = file.has_teardown_module || name == "teardown_module";
            continue;
        }
        ClassDef* cls = cast<ClassDef>(stmt);
        if (cls == nullptr || !is_test_class(cls)) {
            continue;
        }
        bool setup = false, teardown = false;
        for (StmtNode* member: cls->body) {
            FunctionDef* def = member != nullptr ? cast<FunctionDef>(member) : nullptr;
            if (def == nullptr) {
                continue;
            }
            std::string name = node_name(def->name);
            setup    = setup || name == "setup";
            teardown = teardown || name == "teardown";
        }
        if (setup) {
            file.setup_classes.push_back(node_name(cls->name));
        }
        if (teardown) {
            file.teardown_classes.push_back(node_name(cls->name));
        }
    }

    GCObject::shared_owner() = previous_owner;
    mod.reset();
}


// =============================================================================
// Running the tests: one VM per file
// =============================================================================

// the outcome of a test
enum class Outcome
{
    Passed,
    Failed,   // an AssertionError
    Errored,  // any other exception
};

const char* outcome_name(Outcome outcome) {
    switch (outcome) {
    case Outcome::Passed: return "PASSED";
    case Outcome::Failed: return "FAILED";
    case Outcome::Errored: return "ERROR";
    }
    return "?";
}

struct TestResult {
    std::string id;
    Outcome     outcome = Outcome::Passed;
    // the message of the failure (the assertion, the exception of an error)
    std::string message;
    // the traceback of the failure, one entry per line ("  File \"f.py\", line 3, in test_x")
    std::string traceback;
    // the text of the report: made when the test did not pass, the VM of the file is gone by
    // the time the reports are printed
    std::string report;
    // what the test printed (stdout and stderr), the report of a test that did not pass
    std::string output;
    double seconds = 0;
};

// the file the tests of a file run in: its own VM, so the state of one file can not leak into
// another
struct FileRun {
    std::unique_ptr<rvm::VM> vm;
    rvm::Proto*              proto  = nullptr;
    rvm::Module*             module = nullptr;
    // the prototypes the run of the file made: the coverage of the runner snapshots them once
    // the file is over (rvm/coverage.h), the VM of the file is gone by then
    std::vector<rvm::Proto*> protos;
    // the output of the program (print, sys.stdout, sys.stderr): shown for a test that did not
    // pass (the runner captures it, like pytest does)
    std::stringstream out;
    std::stringstream err;
    // the file could not be compiled: `error` is the diagnostic
    bool        broken = false;
    std::string error;
};

// the globals of a module the VM runs (the ones VM::run_source makes for __main__)
rvm::Module* new_test_module(rvm::VM& vm, std::string const& name, std::string const& path) {
    rvm::Module* module = vm.new_module(name);
    vm.pins.push_back(rvm::TValue::object(module));
    rvm::Dict* g = module->globals;
    g->table.set(vm.str("__name__"), vm.str(name));
    g->table.set(vm.str("__file__"), vm.str(path));
    g->table.set(vm.str("__loader__"), rvm::TValue::none());
    g->table.set(vm.str("__spec__"), rvm::TValue::none());
    g->table.set(vm.str("__builtins__"), rvm::TValue::object(vm.builtins_module));
    g->table.set(vm.str("__annotations__"), rvm::TValue::object(vm.new_dict()));
    g->table.set(vm.str("__cached__"), rvm::TValue::none());
    return module;
}

// compile the file of a test (sema ran during the discovery: the VM compiles without it)
void compile_file(FileRun& run, TestFile const& file, TestOptions const& options) {
    run.vm = std::make_unique<rvm::VM>();
    // the output of the program goes to its own buffers
    run.vm->out = &run.out;
    run.vm->err = &run.err;
    if (options.no_stdlib) {
        run.vm->set_library("");
    }

    std::ifstream input(file.path, std::ios::binary);
    std::stringstream buffer;
    buffer << input.rdbuf();
    std::string code = buffer.str();

    rvm::CompileOptions compile;
    compile.filename = file.path;
    // the constants of the tests are not folded: `assert 1 == 2` folded to `assert False` has no
    // operands left for the message the runner reports (ANF::assertstmt). Only the folding is
    // off: the comptime pass still runs, the splices of a test file are expanded into its code
    // (compile_code, vm.cpp "SEMA -> FOLD -> LOWERING")
    run.vm->fold_constants = false;
    rvm::SyntaxErrorInfo info;
    run.proto = rvm::compile_code(*run.vm, code, compile, info);
    if (run.proto == nullptr) {
        run.broken = true;
        run.error  = info.formatted;
        return;
    }
    run.vm->sources[file.path] = code;
    run.module                 = new_test_module(*run.vm, file.module, file.path);
    run.vm->prepare_sys();
}

// the message of an AssertionError that carries none: `assert <the source line of the assert>`.
// The lowering keeps the operands of a comparison (`__builtin_assert_fail` makes the message); an
// assertion of any other shape -- `assert f(1)`, a chained comparison, one with a message --
// raises an AssertionError python's own way, and the line of the source says what was asserted.
// The last entry of the traceback is the frame that raised, the assert itself.
std::string plain_assert_message(rvm::VM& vm) {
    rvm::TValue tb = vm.traceback;
    while (tb.is<rvm::Traceback>() && tb.as<rvm::Traceback>()->next.is<rvm::Traceback>()) {
        tb = tb.as<rvm::Traceback>()->next;
    }
    if (!tb.is<rvm::Traceback>()) {
        return "";
    }
    rvm::Traceback* last = tb.as<rvm::Traceback>();
    std::string     line;
    if (last->lineno <= 0 || !vm.source_line(last->proto->source, last->lineno, line)) {
        return "";
    }
    // the indentation and the trailing spaces of the line are python's own, not the assertion's
    std::size_t start = line.find_first_not_of(" \t\f");
    if (start == std::string::npos) {
        return "";
    }
    line = line.substr(start);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
        line.pop_back();
    }
    // the line of an assertion is already `assert <what was asserted>`: prefixing it again would
    // read `assert assert f(1)`. Only a line that is not an assertion gets the prefix.
    // the line of an `assert` statement already carries the keyword: strip it and put it back
    // once, so the message never reads `assert assert <what was asserted>`.
    if (starts_with(line, "assert ")) {
        line = line.substr(7);
        std::size_t rest = line.find_first_not_of(" \t\f");
        if (rest != std::string::npos) {
            line = line.substr(rest);
        }
    }
    return "assert " + line;
}

// the report of a test that did not pass, made while its VM is still there
std::string report_text(TestResult& result) {
    std::string text = result.outcome == Outcome::Failed ? "F   " : "E   ";
    text += result.id + "\n";
    if (!result.message.empty()) {
        text += "      " + result.message + "\n";
    }
    if (!result.output.empty()) {
        text += "      --- stdout ---\n" + result.output;
    }
    result.report = text;
    return text;
}

// the names the runner looks up in the globals of a module: the tests and their classes, and
// the methods of setup and teardown. They are pinned for the whole run, the collector frees
// the strings the string table does not hold any more and a name looked up later would find
// nothing.
struct PinnedNames {
    PinnedNames(rvm::VM& vm, TestFile const& file): pin(vm, {}) {
        for (FoundTest const& test: file.tests) {
            pin.add(vm.str(test.name));
            if (!test.klass.empty()) {
                pin.add(vm.str(test.klass));
            }
        }
        pin.add(vm.str("setup"));
        pin.add(vm.str("teardown"));
    }
    rvm::Pin pin;
};

// the VM the natives run on is the one that is current (VM::call makes it so): the runner
// calls the tests itself, it makes its VM current for them
struct CurrentVM {
    CurrentVM(rvm::VM& vm): previous(rvm::current_vm()) { rvm::current_vm() = &vm; }
    ~CurrentVM() { rvm::current_vm() = previous; }

    rvm::VM* previous;
};

// the globals of the module: the tests are looked up there (the module object itself is not
// one of python's: the runner is not an importer)
rvm::Dict* globals_of(rvm::Module* module) { return module->globals; }

// the function `name` of the module (undef when the module does not bind it)
rvm::TValue module_function(rvm::VM& vm, rvm::Module* module, std::string const& name) {
    rvm::TValue* found = globals_of(module)->table.find(vm.str(name));
    if (found == nullptr) {
        return rvm::TValue::undef();
    }
    return *found;
}

// call the function `name` of the module (its exceptions reach the caller)
rvm::TValue call_name(rvm::VM& vm, rvm::Module* module, std::string const& name) {
    return vm.call(module_function(vm, module, name), {});
}

// the traceback of the current exception, as the report writes it: the entries of
// `vm.format_traceback` (the file, the line, the source line and the carets), one entry per
// line, without the header `format_uncaught` prints before them
std::string joined_traceback(rvm::VM& vm) {
    std::vector<std::string> entries = vm.format_traceback(vm.traceback);
    std::string              text;
    for (std::string const& line: entries) {
        if (!text.empty()) {
            text += "\n";
        }
        text += line;
    }
    return text;
}

// the result of a test that did not pass: the exception, the traceback and what the program
// printed. The exception is pinned: the report is printed after the run, the collector must not
// have freed it.
rvm::TValue record_failure(rvm::VM& vm, TestResult& result, rvm::ScriptError& err,
                           std::stringstream& out, std::stringstream& errout) {
    result.outcome   = vm.isinstance(err.exception, vm.b.AssertionError) ? Outcome::Failed
                                                                        : Outcome::Errored;
    // the text of the report: the assertion (or the exception) and its traceback, made here,
    // the VM of the file is gone by the time the reports are printed
    std::string message = vm.format_exception(err.exception);
    // an assertion with no message of its own: the source line of the assert is the message
    if (result.outcome == Outcome::Failed && message == "AssertionError") {
        std::string plain = plain_assert_message(vm);
        if (!plain.empty()) {
            message = "AssertionError: " + plain;
        }
    }
    result.message      = message;
    std::string text    = message;
    for (std::string const& line: vm.format_traceback(vm.traceback)) {
        text += "\n" + line;
    }
    result.traceback = joined_traceback(vm);
    result.report = text;
    vm.traceback       = rvm::TValue::none();
    vm.traceback_frame = nullptr;
    vm.last_exception  = rvm::TValue::undef();
    result.output      = out.str() + errout.str();
    out.str("");
    errout.str("");
    return err.exception;
}

// the tests of one file, run in order; `reports` holds the text of the tests that did not pass.
// `coverage` is the Coverage the runner shares with every other file (null: no measurement)
void run_file(TestFile const& file, TestOptions const& options, std::vector<TestResult>& results,
              std::vector<std::string>& reports, bool& stop, std::shared_ptr<rvm::Coverage> coverage = nullptr) {
    FileRun run;
    compile_file(run, file, options);
    run.vm->coverage = coverage;
    if (run.broken) {
        // the file could not be compiled: every test of it errors, the other files still run
        for (FoundTest const& test: file.tests) {
            TestResult result;
            result.id      = test.id;
            result.outcome = Outcome::Errored;
            result.message = "the file could not be compiled";
            results.push_back(result);
            reports.push_back(report_text(result));
        }
        return;
    }

    rvm::VM& vm = *run.vm;
    // the module body runs first (it binds the tests), then the tests are called
    rvm::RunResult body = vm.run_module(run.proto, run.module);
    if (!body.ok) {
        TestResult result;
        result.id      = file.path;
        result.outcome = Outcome::Errored;
        // the exception the module body raised (SystemExit: `sys.exit` of the module)
        result.message = body.exited ? vm.format_exception(body.exception) : body.error;
        result.output  = run.out.str() + run.err.str();
        results.push_back(result);
        reports.push_back(report_text(result));
        return;
    }
    CurrentVM current(vm);
    PinnedNames names(vm, file);
    // the values the runner holds across the calls (a class, an instance): pinned for the whole
    // run of the file, the collector must not free them
    rvm::Pin held(vm, {});

    // a setup / teardown that raised: reported once, against the file
    auto teardown_error = [&](std::string const& what, rvm::ScriptError& err) {
        TestResult result;
        result.id      = file.path + "::" + what;
        result.outcome = Outcome::Errored;
        result.message = vm.format_exception(err.exception);
        std::string text = result.message;
        for (std::string const& line: vm.format_traceback(vm.traceback)) {
            text += "\n" + line;
        }
        result.traceback = joined_traceback(vm);
        result.report = text;
        vm.traceback       = rvm::TValue::none();
        vm.traceback_frame = nullptr;
        vm.last_exception  = rvm::TValue::undef();
        results.push_back(result);
        reports.push_back(report_text(result));
    };

    // the report of a test that did not pass: its text was made while its VM was still there
    auto finish = [&](TestResult& result) {
        report_text(result);
        results.push_back(result);
        reports.push_back(result.report);
    };

    // setup_module runs once for the file, before its tests
    if (file.has_setup_module) {
        try {
            call_name(vm, run.module, "setup_module");
        } catch (rvm::ScriptError& err) {
            teardown_error("setup_module", err);
            return;
        }
    }

    for (FoundTest const& test: file.tests) {
        TestResult result;
        result.id = test.id;

        auto started = std::chrono::steady_clock::now();
        try {
            if (!test.klass.empty()) {
                bool has_setup = std::find(file.setup_classes.begin(), file.setup_classes.end(), test.klass) !=
                                 file.setup_classes.end();
                bool has_teardown =
                    std::find(file.teardown_classes.begin(), file.teardown_classes.end(), test.klass) !=
                    file.teardown_classes.end();
                rvm::TValue cls  = module_function(vm, run.module, test.klass);
                rvm::TValue self = vm.call(cls, {});
                held.add(cls);
                held.add(self);
                if (has_setup) {
                    vm.call(vm.getattr(self, vm.intern("setup")), {});
                }
                try {
                    vm.call(vm.getattr(self, vm.intern(test.name.c_str())), {});
                } catch (rvm::ScriptError& err) {
                    record_failure(vm, result, err, run.out, run.err);
                    // the teardown runs even when the test did not pass
                    if (has_teardown) {
                        try {
                            vm.call(vm.getattr(self, vm.intern("teardown")), {});
                        } catch (rvm::ScriptError& teardown_err) {
                            teardown_error(test.klass + "::teardown", teardown_err);
                        }
                    }
                    finish(result);
                    result.seconds = std::chrono::duration<double>(
                                            std::chrono::steady_clock::now() - started)
                                            .count();
                    if (options.verbose) {
                        std::cout << test.id << " " << outcome_name(result.outcome) << "\n";
                    }
                    if (options.failfast) {
                        stop = true;
                        return;
                    }
                    continue;
                }
                if (has_teardown) {
                    vm.call(vm.getattr(self, vm.intern("teardown")), {});
                }
            } else {
                call_name(vm, run.module, test.name);
            }
            // the output of the test goes with the report of the tests that did not pass: it
            // is dropped once the test passed
            run.out.str("");
            run.err.str("");
            result.outcome = Outcome::Passed;
        } catch (rvm::ScriptError& err) {
            record_failure(vm, result, err, run.out, run.err);
        }
        result.seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        if (result.outcome != Outcome::Passed) {
            finish(result);
        } else {
            results.push_back(result);
        }

        if (options.verbose) {
            std::cout << test.id << " " << outcome_name(result.outcome) << "\n";
        }
        if (result.outcome != Outcome::Passed) {
            if (options.failfast) {
                stop = true;
                return;
            }
        }
    }

    // teardown_module runs once for the file, after its tests
    if (file.has_teardown_module) {
        try {
            call_name(vm, run.module, "teardown_module");
        } catch (rvm::ScriptError& err) {
            teardown_error("teardown_module", err);
        }
    }
    // the coverage of the runner (rvm/coverage.h): every prototype the file made -- the module
    // body and the tests the runner called -- is snapshotted into the shared coverage here, the
    // VM of the file is gone at the end of this function
    if (vm.coverage != nullptr) {
        run.protos = body.protos;
        for (rvm::Proto* proto: vm.protos) {
            if (proto != nullptr && proto->source.find(file.path) != std::string::npos) {
                run.protos.push_back(proto);
            }
        }
        vm.snapshot_coverage(file.path, run.protos);
    }
    vm.shutdown();
}

// =============================================================================
// The JSON report (--json <file>)
// =============================================================================

// the outcome of a test as the report writes it
const char* outcome_json(Outcome outcome) {
    switch (outcome) {
    case Outcome::Passed: return "passed";
    case Outcome::Failed: return "failed";
    case Outcome::Errored: return "error";
    }
    return "?";
}

// the id of a test as its members: `file::Class::test` (a function has no class)
void split_id(std::string const& id, std::string& file, std::string& klass, std::string& name) {
    std::vector<std::string> parts;
    std::size_t              start = 0;
    while (true) {
        std::size_t found = id.find("::", start);
        if (found == std::string::npos) {
            parts.push_back(id.substr(start));
            break;
        }
        parts.push_back(id.substr(start, found - start));
        start = found + 2;
    }
    name  = parts.empty() ? "" : parts.back();
    file  = parts.size() > 0 ? parts[0] : "";
    klass = parts.size() == 3 ? parts[1] : "";
}

// the report as a JSON document. Every member is always written (null when it is not known),
// like the diagnostics of `lython lint --json`: a consumer can rely on the keys.
//
//  {"exit_code": 1, "collected": 2, "passed": 1, "failed": 1, "errors": 0,
//   "tests": [{"id": "f.py::test_x", "file": "f.py", "class": null, "name": "test_x",
//              "kind": "test", "outcome": "failed", "duration": 0.001,
//              "message": "AssertionError: assert 1 == 2", "traceback": "...",
//              "diagnostics": []}]}
//
// `tests` holds one record per test that ran, in the order the runner ran them; a file that could
// not be collected has no record of its own, the diagnostics of the files that ran are in the
// `diagnostics` of their tests.
json::Object report_json(int exit_code, std::size_t collected, std::size_t passed, std::size_t failed,
                         std::size_t errors, std::vector<TestResult> const& results,
                         std::vector<TestFile> const& files) {
    json::Array tests;
    for (TestResult const& result: results) {
        std::string file, klass, name;
        split_id(result.id, file, klass, name);
        // the diagnostics of the file the test comes from: what sema said of it
        json::Array diagnostics;
        for (TestFile const& collected_file: files) {
            if (collected_file.path == file) {
                diagnostics = collected_file.diagnostic_json;
                break;
            }
        }
        json::Object test;
        test.emplace_back("id", json::Value(result.id));
        test.emplace_back("file", json::Value(file));
        test.emplace_back("class", klass.empty() ? json::Value() : json::Value(klass));
        test.emplace_back("name", json::Value(name));
        test.emplace_back("kind", json::Value("test"));
        test.emplace_back("outcome", json::Value(outcome_json(result.outcome)));
        test.emplace_back("duration", json::Value(result.seconds));
        test.emplace_back("message", result.message.empty() ? json::Value() : json::Value(result.message));
        test.emplace_back("traceback",
                          result.traceback.empty() ? json::Value() : json::Value(result.traceback));
        test.emplace_back("diagnostics", json::Value(diagnostics));
        tests.push_back(json::Value(test));
    }

    json::Object report;
    report.emplace_back("exit_code", json::Value(exit_code));
    report.emplace_back("collected", json::Value(int64_t(collected)));
    report.emplace_back("passed", json::Value(int64_t(passed)));
    report.emplace_back("failed", json::Value(int64_t(failed)));
    report.emplace_back("errors", json::Value(int64_t(errors)));
    report.emplace_back("tests", json::Value(tests));
    return report;
}

// write the report to a file; false when it could not be written
bool write_report(std::string const& path, json::Object const& report) {
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        return false;
    }
    output << json::dump(json::Value(report), json::Format::indented("    ")) << "\n";
    return output.good();
}

// =============================================================================
// The command
// =============================================================================

argparse::ArgumentParser* TestsCmd::parser() {
    argparse::ArgumentParser* p = new_parser();
    p->add_description("Run the tests of lython programs (test_*.py, *_test.py) on the register VM");

    p->add_argument("paths")
        .help("the files and directories to look for tests in (default: .)")
        .nargs(argparse::nargs_pattern::any);
    p->add_argument("-k")
        .help("only run the tests whose id contains this substring (repeatable)")
        .default_value(std::vector<std::string>{})
        .append();
    p->add_argument("-x", "--failfast")
        .help("stop at the first failure")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("-v", "--verbose")
        .help("list each test")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--strict")
        .help("the sema diagnostics are errors: a file sema rejects is not run")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--no-stdlib")
        .help("run without the standard library: the VM core only")
        .default_value(false)
        .implicit_value(true);
    // -O / -OO are refused: a test suite compiled with them tests nothing (the asserts are gone)
    p->add_argument("-O")
        .help("refused: the runner keeps the asserts (see the note in docs/testing.rst)")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("-OO")
        .help("refused, like -O")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--json")
        .metavar("file")
        .help("write the report as a JSON document to this file (stdout keeps the summary)")
        .default_value(std::string(""));
    // the coverage (rvm/coverage.h, cli/coverage_options.h): the `=` spellings of the ticket are
    // read off the command line of the process, the options below are the ones argparse parses
    p->add_argument("--coverage")
        .help("measure the line and branch coverage of the run and print the report on stdout, "
              "after the summary of the tests")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--coverage-report")
        .help("the format of the report: text (default), lcov, json or annotate")
        .default_value(std::string(""));
    p->add_argument("--cov-include")
        .help("a glob of the files the report shows (repeatable)")
        .default_value(std::vector<std::string>{})
        .append();
    p->add_argument("--cov-omit")
        .help("a glob of the files the report leaves out (repeatable)")
        .default_value(std::vector<std::string>{})
        .append();
    // the dial (docs/mode.rst): the mode, the features and the code overrides of the analysis of
    // the files of the run
    add_mode_arguments(p);
    return p;
}

// a test is selected when one of the -k substrings is in its id
bool selected(FoundTest const& test, TestOptions const& options) {
    if (options.keywords.empty()) {
        return true;
    }
    for (std::string const& keyword: options.keywords) {
        if (test.id.find(keyword) != std::string::npos) {
            return true;
        }
    }
    return false;
}

int TestsCmd::main(argparse::ArgumentParser const& args) {
    TestOptions options;
    // `nargs(any)`: argparse stops the positional at an option looking token, so the options
    // that follow a path are read as options (`lython tests a -v`)
    options.paths    = args.get<std::vector<std::string>>("paths");
    options.keywords = args.get<std::vector<std::string>>("-k");
    options.verbose  = args.get<bool>("-v");
    options.failfast = args.get<bool>("-x");
    options.strict   = args.get<bool>("--strict");
    options.no_stdlib = args.get<bool>("--no-stdlib");
    options.json_path = args.get<std::string>("--json");

    // the dial (cli/mode_options.h): the `=` spellings are read off the command line of the
    // process (Command::argv, cli.cpp), the options argparse parsed are merged into them. The
    // options of each file (its extension, the pyproject.toml of its project, its pragma) are
    // resolved in analyse_file, on top of these
    ModeOptions mode;
    // a copy: read_mode_options erases the tokens it takes from it
    std::vector<std::string> mode_argv(argv.begin(), argv.end());
    try {
        mode = read_mode_options(mode_argv);
        merge_mode_args(args, mode);
    } catch (std::invalid_argument const& error) {
        std::cerr << error.what() << std::endl;
        return ExitStatus::Usage;
    }
    // the options of the run: the command line over the project of the current directory. The
    // options of each file are resolved against it in analyse_file
    options.analysis = resolve_options(String(".", 1), mode);

    // the runner compiles its files at the default optimize level: -O would compile the asserts of
    // the tests away and every test would pass (pytest has the same problem). `nargs(any)` lets
    // the parser reach the flags after a path (`lython tests a -O`)
    if (args.get<bool>("-O") || args.get<bool>("-OO")) {
        std::cerr << "lython " << name << ": -O is refused: a test suite compiled with it tests "
                     "nothing, the asserts are left out\n";
        return ExitStatus::Usage;
    }

    // the coverage (cli/coverage_options.h): the `=` spellings of the ticket are read off the
    // command line (cli.cpp took them out of it before the parser saw them), the options argparse
    // parsed are merged into them
    CoverageOptions coverage;
    try {
        // a copy: the options are erased from the copy the parser was not given, the command's own
        // argv keeps them (cli.cpp)
        std::vector<std::string> options_argv(argv.begin(), argv.end());
        coverage = read_coverage_options(options_argv);
        // the tokens of the coverage options on the command line: the command line of the process
        // is the one the parser was given (cli.cpp), so an option on it is an option the command
        // was given. Collected here because `read_coverage_options` takes the `=` spellings out
        // before the parser sees them
        for (std::size_t at = 0; at < argv.size(); at++) {
            std::string const& token = argv[at];
            if (token == "--coverage" || token == "--coverage-report" || token == "--cov-include" ||
                token == "--cov-omit") {
                coverage.measure = true;
            }
        }
        merge_coverage_args(args, coverage);
        // the options argparse parsed count as well: `lython tests --coverage` is the spelling
        // argparse knows, `--coverage=lcov` the one cli.cpp read off the command line
        if (args.is_used("--coverage") || args.is_used("--coverage-report") || args.is_used("--cov-include") ||
            args.is_used("--cov-omit")) {
            coverage.measure = true;
        }
        options.coverage_measure = coverage.measure;
        options.coverage_format  = coverage_format(coverage.format);
        options.coverage_include = coverage.include;
        options.coverage_omit    = coverage.omit;
    } catch (std::invalid_argument const& error) {
        // the same shape as the message the parser gives an option it cannot parse (cli.cpp)
        std::cerr << error.what() << std::endl;
        return ExitStatus::Usage;
    }

    // the parser and sema log what they do (the traces of the C++ tests turn them on): the
    // runner is quiet, its output is the report of the tests
    lython::outlog().disable_all();

    bool bad_path = false;
    std::vector<std::string> files = discover(options, bad_path);
    if (bad_path) {
        std::cerr << "lython " << name << ": no such file or directory\n";
        return ExitStatus::Usage;
    }

    std::vector<TestFile> collected;
    for (std::string const& path: files) {
        TestFile file;
        file.path = path;
        analyse_file(file, options);
        collected.push_back(file);
    }

    // the files that could not be collected are reported, they are not run
    std::size_t broken = 0;
    for (TestFile const& file: collected) {
        if (file.broken) {
            broken += 1;
            std::cerr << "lython " << name << ": " << file.path << "\n" << file.error << "\n";
        }
    }

    std::vector<TestResult> results;
    std::vector<std::string> reports;
    bool                     stop = false;
    // the coverage of the run (rvm/coverage.h): one Coverage shared by the VM of every test file,
    // so the report holds the files of all of them merged by line and by branch
    auto measured = options.coverage_measure ? std::make_shared<rvm::Coverage>() : nullptr;
    for (TestFile& file: collected) {
        if (file.broken) {
            continue;
        }
        std::vector<FoundTest> tests;
        for (FoundTest const& test: file.tests) {
            if (selected(test, options)) {
                tests.push_back(test);
            }
        }
        if (tests.empty()) {
            continue;
        }
        file.tests = tests;
        run_file(file, options, results, reports, stop, measured);
        if (stop) {
            break;
        }
    }

    std::size_t failed = 0;
    for (TestResult const& result: results) {
        if (result.outcome != Outcome::Passed) {
            failed += 1;
        }
    }

    // the exit status of the run: like pytest, 0 every test passed, 1 a test failed or errored,
    // 2 a path could not be read or a file could not be collected, 5 no test was found
    int status;
    if (results.empty()) {
        status = broken > 0 ? ExitStatus::Usage : ExitStatus::NoTests;
    } else if (failed > 0) {
        status = ExitStatus::Failed;
    } else {
        status = broken > 0 ? ExitStatus::Usage : ExitStatus::Passed;
    }

    // the JSON report goes to its file, stdout keeps the summary
    if (!options.json_path.empty()) {
        std::size_t errors = 0;
        for (TestResult const& result: results) {
            errors += result.outcome == Outcome::Errored ? 1 : 0;
        }
        json::Object report =
            report_json(status, results.size(), results.size() - failed, failed, errors, results, collected);
        // a report that cannot be written is a usage error: the exit status says so, and the
        // summary on stdout still tells which tests ran
        if (!write_report(options.json_path, report)) {
            return ExitStatus::Usage;
        }
    }

    for (std::string const& report: reports) {
        std::cout << report;
    }
    if (results.empty()) {
        std::cout << "no tests found\n";
        return status;
    }

    std::cout << (failed == 0 ? "all tests passed" : std::to_string(failed) + " of " +
                                          std::to_string(results.size()) + " test(s) did not pass")
              << " (" << results.size() << " run)\n";
    // the coverage report (rvm/coverage.h): on stdout, after the summary of the tests. The VMs of
    // the files are gone, the records are the snapshots run_file took. The report reads the
    // source of a file through a VM (the loaders of one, coverage.h), so one is made here for the
    // report alone: it reads the files of the run off the disk
    if (measured != nullptr) {
        rvm::VM report_vm;
        rvm::coverage_report(options.coverage_format, *measured, report_vm, std::cout,
                             options.coverage_include, options.coverage_omit);
    }
    return status;
}

}  // namespace lython
