#include "cli/commands/tests.h"

#include "ast/nodes.h"
#include "ast/ops.h"
#include "diagnostics.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "rvm/compiler.h"
#include "rvm/library.h"
#include "rvm/vm.h"
#include "sema/importlib.h"
#include "sema/sema.h"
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
            if (klass.empty() && starts_with(name, "test_")) {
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
    ImportLib imports;
    imports.read_files     = false;
    imports.runtime_module = [](String const& name) { return rvm::provides_module(std::string(name.c_str())); };

    SemanticAnalyser sema(&imports);
    sema.rewrite_calls = false;
    try {
        sema.exec(mod.get(), 0);
    } catch (RecursionDepthError const&) {
        file.broken = true;
        file.error  = "RecursionError: maximum recursion depth exceeded during compilation";
        return;
    }

    if (options.strict) {
        Array<Diagnostic> diagnostics = sema.diagnostics(&lex);
        std::size_t       blocking    = count_blocking(diagnostics);
        if (blocking > 0) {
            std::stringstream ss;
            for (Diagnostic const& diagnostic: diagnostics) {
                if (!is_blocking(diagnostic.severity)) {
                    continue;
                }
                ss << file.path;
                if (diagnostic.range.lineno > 0) {
                    ss << ":" << diagnostic.range.lineno;
                }
                ss << ": " << diagnostic.message << "\n";
            }
            ss << blocking << " error(s) (--strict)";
            file.broken = true;
            file.error  = ss.str();
            return;
        }
    }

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
    // what the test tested: the text of its asserts
    std::string text;
    // the traceback of the exception, the outermost entry first
    std::vector<std::string> traceback;
    double seconds = 0;
};

// the file the tests of a file run in: its own VM, so the state of one file can not leak into
// another
struct FileRun {
    std::unique_ptr<rvm::VM> vm;
    rvm::Proto*              proto  = nullptr;
    rvm::Module*             module = nullptr;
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

// the text reported for a test that did not pass: its id, the assertion or the exception, the
// traceback and what the program printed
std::string reported_text(TestResult const& result, std::stringstream const& out,
                          std::stringstream const& err) {
    std::string text = result.outcome == Outcome::Failed ? "F   " : "E   ";
    text += result.id + "\n";
    if (!result.text.empty()) {
        text += "      " + result.text + "\n";
    }
    if (!result.message.empty()) {
        text += "      " + result.message + "\n";
    }
    for (std::string const& line: result.traceback) {
        text += "      " + line + "\n";
    }
    if (!out.str().empty()) {
        text += "      --- stdout ---\n" + out.str();
    }
    if (!err.str().empty()) {
        text += "      --- stderr ---\n" + err.str();
    }
    return text;
}

// the text of an assertion that failed, as python's unittest writes it: the assertion, then the
// message of the exception
std::string assertion_text(rvm::VM& vm, rvm::TValue const& exception, std::string const& text) {
    std::string message = vm.exception_str(exception);
    if (message.empty()) {
        return text;
    }
    return text + "\n      " + message;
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

// the tests of one file, run in order; `reports` holds the text of the tests that did not pass
void run_file(TestFile const& file, TestOptions const& options, std::vector<TestResult>& results,
              std::vector<std::string>& reports, bool& stop) {
    FileRun run;
    compile_file(run, file, options);
    if (run.broken) {
        // the file could not be compiled: every test of it errors, the other files still run
        for (FoundTest const& test: file.tests) {
            TestResult result;
            result.id      = test.id;
            result.outcome = Outcome::Errored;
            result.text    = test.text;
            result.message = "the file could not be compiled";
            results.push_back(result);
            reports.push_back(reported_text(result, run.out, run.err));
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
        result.message = body.error;
        results.push_back(result);
        reports.push_back(reported_text(result, run.out, run.err));
        return;
    }
    CurrentVM current(vm);
    PinnedNames names(vm, file);
    for (FoundTest const& test: file.tests) {
        TestResult result;
        result.id   = test.id;
        result.text = test.text;

        auto started = std::chrono::steady_clock::now();
        try {
            bool module_setup = false;
            if (file.has_setup_module) {
                call_name(vm, run.module, "setup_module");
                module_setup = true;
            }
            if (!test.klass.empty()) {
                bool has_setup = std::find(file.setup_classes.begin(), file.setup_classes.end(), test.klass) !=
                                 file.setup_classes.end();
                bool has_teardown =
                    std::find(file.teardown_classes.begin(), file.teardown_classes.end(), test.klass) !=
                    file.teardown_classes.end();
                rvm::TValue cls  = module_function(vm, run.module, test.klass);
                rvm::TValue self = vm.call(cls, {});
                if (has_setup) {
                    vm.call(vm.getattr(self, vm.intern("setup")), {});
                }
                vm.call(vm.getattr(self, vm.intern(test.name.c_str())), {});
                if (has_teardown) {
                    vm.call(vm.getattr(self, vm.intern("teardown")), {});
                }
            } else {
                call_name(vm, run.module, test.name);
            }
            if (module_setup && file.has_teardown_module) {
                call_name(vm, run.module, "teardown_module");
            }
            // the output of the test goes with the report of the tests that did not pass: it
            // is dropped once the test passed
            run.out.str("");
            run.err.str("");
            result.outcome = Outcome::Passed;
        } catch (rvm::ScriptError& err) {
            result.outcome = vm.isinstance(err.exception, vm.b.AssertionError) ? Outcome::Failed
                                                                              : Outcome::Errored;
            result.message = vm.exception_str(err.exception);
            if (result.outcome == Outcome::Failed) {
                result.text = assertion_text(vm, err.exception, test.text);
            }
            for (std::string const& line: vm.format_traceback(vm.traceback)) {
                result.traceback.push_back(line);
            }
            vm.traceback       = rvm::TValue::none();
            vm.traceback_frame = nullptr;
            vm.last_exception  = rvm::TValue::undef();
        }
        result.seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        results.push_back(result);

        if (options.verbose) {
            std::cout << test.id << " " << outcome_name(result.outcome) << "\n";
        }
        if (result.outcome != Outcome::Passed) {
            reports.push_back(reported_text(result, run.out, run.err));
            if (options.failfast) {
                stop = true;
                return;
            }
        }
    }
}

// =============================================================================
// The command
// =============================================================================

argparse::ArgumentParser* TestsCmd::parser() {
    argparse::ArgumentParser* p = new_parser();
    p->add_description("Run the tests of lython programs (test_*.py, *_test.py) on the register VM");

    p->add_argument("paths").help("the files and directories to look for tests in (default: .)").remaining();
    p->add_argument("-k")
        .help("only run the tests whose id contains this substring")
        .default_value(std::vector<std::string>{});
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

int TestsCmd::main(int argc, char const* const* argv) {
    TestOptions options;
    // the options are read from the command line: argparse's `remaining` takes the options
    // that follow the positional as its values (`lython tests x.py -v` gives ["x.py", "-v"]),
    // so the parser of this command does not see them
    std::vector<std::string> given;
    // argv[0] is this subcommand's own name (`tests`), the options and paths follow it
    for (int i = 2; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "-k") {
            if (i + 1 < argc) {
                options.keywords.push_back(argv[++i]);
            }
            continue;
        }
        if (arg == "-v" || arg == "--verbose") {
            options.verbose = true;
            continue;
        }
        if (arg == "-x" || arg == "--failfast") {
            options.failfast = true;
            continue;
        }
        if (arg == "--strict") {
            options.strict = true;
            continue;
        }
        if (arg == "--no-stdlib") {
            options.no_stdlib = true;
            continue;
        }
        if (!arg.empty() && arg[0] == '-') {
            continue;
        }
        given.push_back(arg);
    }
    options.paths = given;

    // the parser and sema log what they do (the traces of the C++ tests turn them on): the
    // runner is quiet, its output is the report of the tests
    lython::outlog().disable_all();

    bool bad_path = false;
    std::vector<std::string> files = discover(options, bad_path);
    if (bad_path) {
        std::cerr << "lython tests: no such file or directory\n";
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
            std::cerr << "lython tests: " << file.path << "\n" << file.error << "\n";
        }
    }

    std::vector<TestResult> results;
    std::vector<std::string> reports;
    bool                     stop = false;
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
        run_file(file, options, results, reports, stop);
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

    for (std::string const& report: reports) {
        std::cout << report;
    }
    if (results.empty()) {
        std::cout << "no tests found\n";
        return broken > 0 ? ExitStatus::Usage : ExitStatus::NoTests;
    }

    std::cout << (failed == 0 ? "all tests passed" : std::to_string(failed) + " of " +
                                          std::to_string(results.size()) + " test(s) did not pass")
              << " (" << results.size() << " run)\n";
    if (failed > 0) {
        return ExitStatus::Failed;
    }
    return broken > 0 ? ExitStatus::Usage : ExitStatus::Passed;
}

}  // namespace lython
