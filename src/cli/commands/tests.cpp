#include "cli/commands/tests.h"

#include "ast/nodes.h"
#include "ast/ops.h"
#include "cli/coverage_options.h"
#include "cli/mode_options.h"
#include "diagnostics.h"
#include "doctest/runner.h"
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

// a file that holds doctests: a source file (the `>>>` examples of its docstrings) or a
// .rst / .md document (its `>>>` blocks)
bool is_doctest_file(std::string const& path) {
    std::string const ext = fs::path(path).extension().string();
    return ext == ".py" || ext == ".ly" || ext == ".rst" || ext == ".md";
}

// the files under a path that `keep` takes (a file given on the command line is taken as it
// is), `bad_path` is set when the path could not be read
void collect_files(fs::path const& path, std::vector<std::string>& out, bool& bad_path,
                   bool (*keep)(std::string const&)) {
    std::error_code error;
    if (fs::is_regular_file(path, error)) {
        if (keep(path.string())) {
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
        collect_files(path / name, out, bad_path, keep);
    }
}

// the test files under a path (the files whose `test_*` functions are the tests)
void collect_test_files(fs::path const& path, std::vector<std::string>& out, bool& bad_path) {
    collect_files(path, out, bad_path, is_test_file);
}

// the blocks of `path`, empty when it holds none (the standard library is never doctested:
// `doctests_in_file` skips a module the VM provides and anything under the library directory)
DoctestList<DoctestBlock> doctest_blocks(std::string const& path) {
    if (!is_doctest_file(path)) {
        return {};
    }
    return doctests_in_file(path);
}

// the files under a path that hold doctests: the same walk, the same skipped directories, and
// the standard library is never doctested (doctest_blocks)
void collect_doctest_files(fs::path const& path, std::vector<std::string>& out, bool& bad_path) {
    collect_files(path, out, bad_path, [](std::string const& file) {
        return !doctest_blocks(file).empty();
    });
}

// the files the runner runs: the test files (the `test_*` functions of each) and the files that
// hold doctests (the `>>>` examples of their docstrings and of their `>>>` blocks)
struct Discovery {
    std::vector<std::string> files;  // the test files, sorted
    std::vector<std::string> doctest_files;  // the files with doctests, sorted
};

// sorted and deduplicated
std::vector<std::string> sorted_unique(std::vector<std::string> files) {
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
}

Discovery discover(TestOptions const& options, bool& bad_path) {
    Discovery found;
    bad_path = false;
    std::vector<std::string> paths =
        options.paths.empty() ? std::vector<std::string>{"."} : options.paths;
    for (std::string const& path: paths) {
        collect_test_files(fs::path(path), found.files, bad_path);
        collect_doctest_files(fs::path(path), found.doctest_files, bad_path);
    }
    found.files          = sorted_unique(std::move(found.files));
    found.doctest_files  = sorted_unique(std::move(found.doctest_files));
    return found;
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

// the dotted module name of a path: the file name without its extension, with the name of every
// package it is inside of in front of it (`pkgt/pkg/sub/mod.py`, `__init__.py` in `pkg/` and in
// `pkg/sub/` -> `pkg.sub.mod`). The walk stops at the first directory that is not a package: the
// name is the one python imports the file under, not the one of the tree it was found in.
// Only the doctest ids carry it (doctest_id): the VM binds a file to its own name (vm_module_name).
std::string module_name(std::string const& path) {
    fs::path    p(path);
    std::string stem = p.stem().string();
    fs::path    dir  = p.parent_path();
    while (!dir.empty() && fs::exists(dir / "__init__.py")) {
        std::string const parent = dir.parent_path().string();
        stem = dir.filename().string() + "." + stem;
        if (parent.empty() || parent == dir.string()) {
            break;
        }
        dir = dir.parent_path();
    }
    return stem;
}

// the id of a doctest: "pkg/mod.py::pkg.mod.Class.method[doctest]" for a docstring -- the dotted
// module name of the file, the package path of a file inside a package (`pkg/sub/mod.py` ->
// `pkg.sub.mod`), then the qualname of what the block documents -- "pkg/mod.py::pkg.mod[doctest]"
// for the docstring of the module itself and "docs/x.rst[doctest:42]" for a block of a document
// (42 is the file line of its first `>>>`).
std::string doctest_id(std::string const& path, DoctestBlock const& block) {
    std::string const qualname = std::string(block.qualname.data(), block.qualname.size());
    if (qualname.empty()) {
        return path + "[doctest:" + std::to_string(block.offset) + "]";
    }
    std::string const module = module_name(path);
    if (qualname == "<module>") {
        return path + "::" + module + "[doctest]";
    }
    return path + "::" + module + "." + qualname + "[doctest]";
}

// the doctests of a file, one item per docstring / text block, in the order of the file
std::vector<std::string> doctest_ids(std::string const& path,
                                     DoctestList<DoctestBlock> const& blocks) {
    std::vector<std::string> ids;
    for (DoctestBlock const& block: blocks) {
        ids.push_back(doctest_id(path, block));
    }
    return ids;
}

// the id of a doctest as the members of its file: `file`, the dotted module name of the file and
// the qualname of what the block documents ("mod.Class.method"); a block of a document has no
// qualname, its line is the number the id carries
struct DoctestIdParts {
    std::string file;
    std::string module;
    std::string qualname;
    int         line = 0;  // a block of a document: the file line of its first `>>>`
};

// the parts of the id `doctest_id` made, for the file `path` the id was made of (the report of
// the JSON splits an id the same way). The module name is the one of the file, not the first
// dotted part of the id: a package module (`pkg.sub.mod`) carries the dots of the package.
DoctestIdParts doctest_id_parts(std::string const& path, std::string const& id) {
    DoctestIdParts parts;
    std::size_t const marker = id.find("[doctest");
    std::size_t const sep    = marker != std::string::npos ? id.rfind("::", marker) : std::string::npos;
    parts.file = sep == std::string::npos ? id : id.substr(0, sep);
    if (sep == std::string::npos) {
        return parts;
    }
    std::string const rest = id.substr(sep + 2, marker - sep - 2);
    std::string const module = module_name(path);
    // the id is `module` (the docstring of the module) or `module.qualname` (the one of what it
    // documents): the module is cut off by its own length, so a package keeps its dots
    if (rest == module) {
        parts.module = module;
    } else if (starts_with(rest, module + ".")) {
        parts.module   = module;
        parts.qualname = rest.substr(module.size() + 1);
    } else {
        parts.module = rest;
    }
    std::size_t const colon = id.find(':', marker);
    if (colon != std::string::npos && colon < id.find(']', marker)) {
        parts.line = std::atoi(id.substr(colon + 1, id.find(']', marker) - colon - 1).c_str());
    }
    return parts;
}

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
    // a document (.rst / .md): it has no module, its doctests run in a VM of their own and it
    // is not parsed nor analysed
    bool document = false;
    // the diagnostics of the file as records (the report ships them as JSON; made while the
    // module the records point into is still there)
    Array<Diagnostic> diagnostics;
    // the diagnostics of the examples of its docstrings (check_examples: at the line of their
    // `>>>`), kept as records: --strict prints them like the ones of the module are, and the JSON
    // report ships them with the diagnostics of the module
    Array<Diagnostic> examples;
    // the source of the file: the records of its examples name its lines and the printer prints
    // them
    std::string text;
    bool has_setup_module    = false;
    bool has_teardown_module = false;
    // the classes that have a setup / teardown method
    std::vector<std::string> setup_classes;
    std::vector<std::string> teardown_classes;
    // the file could not be collected: `error` is what to report against it
    bool        broken = false;
    std::string error;
};

// the doctests of a file: one test item per docstring / text block, run in the VM of the file
// (run_file). The blocks are read at the discovery, so a file whose examples are all
// `# doctest: +SKIP` is known to hold nothing to run before its VM is made
struct DoctestRun {
    std::string path;
    std::vector<std::string> ids;      // the id of every block of the file, in its order
    DoctestList<DoctestBlock> blocks;  // every block of the file (the -k selection is per block)
    // every example is `# doctest: +SKIP`: the file has no doctest to run
    bool all_skipped = false;
    // a document (.rst / .md) is not a module: its examples run in an empty namespace, the ones
    // of a source file in the globals of the module the file binds
    bool document = false;
};

// the blocks of a file the -k substrings selected: the ones of `wanted`, in the order of the
// file (run_file runs them and reports them; a block that is not in `wanted` is not run)
DoctestRun select_blocks(DoctestRun const& run, std::vector<std::size_t> const& wanted) {
    DoctestRun selected;
    selected.path     = run.path;
    selected.document = run.document;
    for (std::size_t k: wanted) {
        selected.blocks.push_back(run.blocks[k]);
        selected.ids.push_back(run.ids[k]);
    }
    return selected;
}

// the name the VM binds a file to: the file name without its extension, with the characters that
// are not part of an identifier replaced and a leading digit prefixed (a name can not start with
// one). It is the name of the file alone: a file inside a package keeps its own `__name__`, the
// dotted name of the package is only in the id of its doctests (module_name).
std::string vm_module_name(std::string const& path) {
    std::string const name = fs::path(path).stem().string();
    std::string       out;
    for (char c: name) {
        out.push_back(std::isalnum((unsigned char)c) || c == '_' ? c : '_');
    }
    if (out.empty() || std::isdigit((unsigned char)out[0])) {
        out = "test_" + out;
    }
    return out;
}

// the diagnostics of the examples of a file, checked by sema against the bindings of the module
// it analysed it with (check_doctest_block). `module` is the module sema analysed it with and
// `text` is its source: the records name its lines and the printer prints them.
Array<Diagnostic> check_examples(TestFile const& file, Module const& module, String const& text);

// the text `lython tests --strict` prints for the examples of `file` that sema rejects: every
// record like the ones of the module are (at the line of its `>>>`, not at the line of the
// snippet the example was analysed from), and how many there are
std::string example_errors(TestFile const& file) {
    StringBuffer reader(file.text, String(file.path.c_str()));
    Lexer        lex(reader);
    std::stringstream ss;
    std::size_t       blocking = 0;
    for (Diagnostic const& diagnostic: file.examples) {
        if (!is_blocking(diagnostic.severity)) {
            continue;
        }
        blocking += 1;
        SemaErrorPrinter(ss, &lex).print(diagnostic);
        ss << "\n";
    }
    ss << blocking << " error(s) in the examples (--strict)";
    return ss.str();
}

// read, parse and analyse one test file, fill its tests and its setup / teardown
void analyse_file(TestFile& file, TestOptions const& options) {
    file.module = vm_module_name(file.path);

    std::ifstream input(file.path, std::ios::binary);
    if (!input) {
        file.broken = true;
        file.error  = "cannot open " + file.path;
        return;
    }
    std::stringstream buffer;
    buffer << input.rdbuf();
    std::string code = buffer.str();
    file.text        = code;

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
    // the source of the module and the bindings the examples of its docstrings are checked
    // against (check_examples): the analyser is gone at the end of this function and the records
    // hold text, not nodes
    mod->source = String(code.begin(), code.end());
    // the bindings the examples of its docstrings are checked against (check_examples): the
    // analyser is gone at the end of this function, its bindings are kept here and they point
    // into the module, which lives until the end of it
    std::unique_ptr<Bindings> kept = std::make_unique<Bindings>();
    mod->bindings                  = kept.get();
    try {
        sema.exec(mod.get(), 0);
    } catch (RecursionDepthError const&) {
        GCObject::shared_owner() = previous_owner;
        file.broken = true;
        file.error  = "RecursionError: maximum recursion depth exceeded during compilation";
        mod.reset();
        return;
    }
    // the bindings the analyser made as it walked the module are the ones the examples are
    // checked against: they are copied before check_examples runs, the analyser is gone when it
    // does
    *kept = sema.bindings;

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
    file.diagnostics = diagnostics;

    // the diagnostics of the examples of its docstrings, checked by sema against the bindings of
    // the module it was analysed with (check_examples): every example is analysed in its own
    // analyser seeded from those bindings, so a name keeps the type the module gave it in every
    // example of the docstring and an example that rebinds a name does not poison the next one.
    // Each record is reported at the file of the module and at the line of the example it came
    // from (`Diagnostic::line_file` / `line` / `line_text`), never at the line of the snippet the
    // node was analysed from. `--strict` is where a bad example is a diagnostic of the run; the
    // records are in the report of every run
    file.examples = check_examples(file, *mod, mod->source);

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


Array<Diagnostic> check_examples(TestFile const& file, Module const& module, String const& text) {
    Array<Diagnostic> diagnostics;
    // a document (.rst / .md) has no module to check its examples against. A source file whose
    // module binds no name has nothing to check them against either, and its examples are still
    // collected and run, so it is not skipped here
    if (file.document) {
        return diagnostics;
    }
    StringBuffer reader(text, String(file.path.c_str()));
    Lexer        lex(reader);
    for (DoctestBlock const& block: doctest_blocks(file.path)) {
        for (Diagnostic const& diagnostic: check_doctest_block(block, module, &lex)) {
            diagnostics.push_back(diagnostic);
        }
    }
    return diagnostics;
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
    Skipped,  // a doctest whose examples are all `# doctest: +SKIP`
};

const char* outcome_name(Outcome outcome) {
    switch (outcome) {
    case Outcome::Passed: return "PASSED";
    case Outcome::Failed: return "FAILED";
    case Outcome::Errored: return "ERROR";
    case Outcome::Skipped: return "SKIPPED";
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
    std::string text = result.outcome == Outcome::Failed   ? "F   "
                       : result.outcome == Outcome::Skipped ? "S   "
                                                            : "E   ";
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

// the lines of `text`, the last empty one a trailing newline left out
std::vector<std::string> split_lines(std::string const& text) {
    std::vector<std::string> lines;
    std::string              current;
    for (char c: text) {
        if (c == '\n') {
            lines.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
    return lines;
}

// the report of a doctest that did not pass: the file and the line of the example, its source,
// then the unified diff of the expected output and the actual one -- where a failed assert
// prints the values it compared. An example that raised, or that does not compile, has no diff:
// what happened instead is reported.
std::string doctest_report(std::string const& id, std::string const& path,
                           DoctestFailure const& failure) {
    std::string text = "F   " + id + "\n";
    text += "      File \"" + path + "\", line " + std::to_string(failure.example_line) + "\n";
    for (std::string const& line: split_lines(failure.source)) {
        text += "      " + line + "\n";
    }
    if (!failure.diff.empty()) {
        for (std::string const& line: split_lines(failure.diff)) {
            text += "      " + line + "\n";
        }
        return text;
    }
    text += "      Expected:\n      " + failure.want + "\n";
    text += "      Got:\n      " + failure.got + "\n";
    if (!failure.exception.empty()) {
        text += "      " + failure.exception + "\n";
    }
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

// the doctests of a document (.rst / .md): a VM of its own, no module body (a document is not a
// module), the examples of every block in an empty namespace
void run_doctest_document(DoctestRun const& run, TestOptions const& options,
                          std::vector<TestResult>& results, std::vector<std::string>& reports,
                          bool& stop) {
    FileRun run_vm;
    run_vm.vm = std::make_unique<rvm::VM>();
    // the output of the examples goes to the buffers of the run (run_doctest_block swaps
    // vm.out for its own buffer and puts it back)
    run_vm.vm->out = &run_vm.out;
    run_vm.vm->err = &run_vm.err;
    run_vm.vm->prepare_sys();
    CurrentVM current(*run_vm.vm);

    for (std::size_t k = 0; k < run.blocks.size(); k++) {
        TestResult result;
        result.id = run.ids[k];

        auto started = std::chrono::steady_clock::now();
        DoctestResult ran = run_doctest_block(*run_vm.vm, run.blocks[k], nullptr, {});

        if (ran.attempted == 0) {
            result.outcome = Outcome::Skipped;
            result.message = "skipped";
        } else if (ran.failed() == 0) {
            result.outcome = Outcome::Passed;
        } else {
            result.outcome = Outcome::Failed;
            result.report  = doctest_report(result.id, run.path, ran.failures[0]);
        }
        result.seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        results.push_back(result);
        if (!result.report.empty()) {
            reports.push_back(result.report);
        }
        if (options.verbose) {
            std::cout << result.id << " " << outcome_name(result.outcome) << "\n";
        }
        if (!result.report.empty() && options.failfast) {
            stop = true;
            break;
        }
    }
    run_vm.vm->shutdown();
}

// the tests of one file, run in order; `reports` holds the text of the tests that did not pass.
// `coverage` is the Coverage the runner shares with every other file (null: no measurement)
void run_file(TestFile const& file, TestOptions const& options, std::vector<TestResult>& results,
              std::vector<std::string>& reports, bool& stop,
              std::shared_ptr<rvm::Coverage> coverage = nullptr,
              DoctestRun const& doctests = DoctestRun{}) {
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
        // the doctests of the file need its module: they error with it
        for (std::string const& id: doctests.ids) {
            TestResult result;
            result.id      = id;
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
    // the doctests of the file run in its own VM, in a copy of the globals the module bound
    // (run_doctest_block copies them: an example that binds a name does not change the module)
    for (std::size_t k = 0; k < doctests.blocks.size(); k++) {
        TestResult result;
        result.id = doctests.ids[k];

        auto started = std::chrono::steady_clock::now();
        DoctestResult ran =
            run_doctest_block(vm, doctests.blocks[k], globals_of(run.module), {});

        if (ran.attempted == 0) {
            // every example of the block is `# doctest: +SKIP`: nothing ran
            result.outcome = Outcome::Skipped;
            result.message = "skipped";
        } else if (ran.failed() == 0) {
            result.outcome = Outcome::Passed;
        } else {
            result.outcome = Outcome::Failed;
            DoctestFailure const& failure = ran.failures[0];
            result.output  = run.out.str() + run.err.str();
            result.report  = doctest_report(result.id, doctests.path, failure);
        }
        // the output the examples wrote went to the buffers of the runner (run_doctest_block
        // swaps vm.out for its own), it is dropped with the outcome of the block
        run.out.str("");
        run.err.str("");
        result.seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        results.push_back(result);
        if (!result.report.empty()) {
            reports.push_back(result.report);
        }
        if (options.verbose) {
            std::cout << result.id << " " << outcome_name(result.outcome) << "\n";
        }
        if (!result.report.empty() && options.failfast) {
            stop = true;
            break;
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
    case Outcome::Skipped: return "skipped";
    }
    return "?";
}

// the id of a test as its members: `file::Class::test` (a function has no class),
// `file::mod.Class.method[doctest]` for a doctest of a docstring (the module name of the file is
// the first member, the qualname of what the block documents the rest) and `file[doctest:42]` for
// a block of a document (the `[doctest]` part is not a member of the id: it is dropped)
void split_id(std::string const& id, std::string& file, std::string& klass, std::string& name) {
    std::string text = id;
    std::size_t const marker = text.find("[doctest");
    if (marker != std::string::npos) {
        // the module name of the file is the first member, the qualname of the block the last
        // one; a block of a document has no qualname, its id carries the line of its first `>>>`
        DoctestIdParts const parts = doctest_id_parts(text.substr(0, marker), id);
        name                       = parts.line > 0 ? "[doctest:" + std::to_string(parts.line) + "]"
                                                    : parts.qualname;
        text = text.substr(0, marker);
        std::size_t const sep = text.rfind("::");
        if (sep != std::string::npos) {
            name  = text.substr(sep + 2);
            text  = text.substr(0, sep);
            klass = "";
        }
    }

    std::vector<std::string> parts;
    std::size_t              start = 0;
    while (true) {
        std::size_t found = text.find("::", start);
        if (found == std::string::npos) {
            parts.push_back(text.substr(start));
            break;
        }
        parts.push_back(text.substr(start, found - start));
        start = found + 2;
    }
    file  = parts.size() > 0 ? parts[0] : "";
    klass = parts.size() == 3 ? parts[1] : "";
    if (marker == std::string::npos) {
        name = parts.empty() ? "" : parts.back();
    }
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
        // the diagnostics of the file the test comes from: what sema said of it, and what it said
        // of the examples of its docstrings (the records of the examples carry the file and the
        // line of their `>>>`: Diagnostic::line_file / line). Made once per file, not once per
        // test: the records hold text, so they are copied into the document of each test that
        // reads them
        json::Array diagnostics;
        for (TestFile const& collected_file: files) {
            if (collected_file.path == file) {
                // the records of the module and the ones of the examples of its docstrings, in
                // the order the analysis made them
                diagnostics = diagnostics_array(collected_file.diagnostics);
                for (Diagnostic const& example: collected_file.examples) {
                    diagnostics.push_back(diagnostic_json(example));
                }
                break;
            }
        }
        json::Object test;
        test.emplace_back("id", json::Value(result.id));
        test.emplace_back("file", json::Value(file));
        test.emplace_back("class", klass.empty() ? json::Value() : json::Value(klass));
        test.emplace_back("name", json::Value(name));
        // a doctest is a test of the same run: its id is the file, the qualname of the docstring
        // (or the line of the block of a document) and `[doctest]`
        test.emplace_back("kind", json::Value(result.id.find("[doctest") != std::string::npos
                                                  ? "doctest"
                                                  : "test"));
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
    p->add_description("Run the tests of lython programs (test_*.py, *_test.py) and their "
                       "doctests (the >>> examples of the docstrings and of the .rst / .md "
                       "documents) on the register VM");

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

// a test is selected when one of the -k substrings is in its id. `not <substring>` selects the
// tests whose id holds none of them: `-k doctest` runs the examples and none of the test
// functions, `-k "not doctest"` runs the test functions and none of the examples
bool selected(std::string const& id, TestOptions const& options) {
    if (options.keywords.empty()) {
        return true;
    }
    // a keyword `not <substring>` selects the ids that hold none of it; the keywords that are not
    // negated are the ones an id has to hold to be selected
    std::vector<std::string> negated;
    for (std::string const& keyword: options.keywords) {
        if (starts_with(keyword, "not ")) {
            negated.push_back(keyword.substr(4));
            continue;
        }
        if (id.find(keyword) != std::string::npos) {
            return true;
        }
    }
    for (std::string const& keyword: negated) {
        if (id.find(keyword) != std::string::npos) {
            return false;
        }
    }
    // `-k "not doctest"` alone: every id that holds none of them is selected, the test functions
    // included. With a keyword that is not negated too, an id that holds none of the keywords is
    // not selected
    bool only_negated = true;
    for (std::string const& keyword: options.keywords) {
        only_negated = only_negated && starts_with(keyword, "not ");
    }
    return only_negated;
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
    // a copy: the tokens the options take are erased from it, the command's own argv keeps them
    // (cli.cpp)
    try {
        mode = read_command_mode(argv, args);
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
    Discovery found = discover(options, bad_path);
    if (bad_path) {
        std::cerr << "lython " << name << ": no such file or directory\n";
        return ExitStatus::Usage;
    }

    // the files the runner analyses and runs: the test files, and the files that hold doctests
    // only (a .rst / .md document has no module, its examples run in a VM of their own)
    std::vector<std::string> run_files = found.files;
    for (std::string const& path: found.doctest_files) {
        bool is_document = true;
        for (std::string const& file: found.files) {
            is_document = is_document && file != path;
        }
        if (is_document && fs::path(path).extension().string() != ".py" &&
            fs::path(path).extension().string() != ".ly") {
            run_files.push_back(path);
        }
    }
    run_files = sorted_unique(std::move(run_files));

    std::vector<TestFile> collected;
    for (std::string const& path: run_files) {
        TestFile file;
        file.path = path;
        // a document is not a module: it is not parsed, not analysed and not run as a module,
        // its doctests run in a VM of their own
        std::string const ext = fs::path(path).extension().string();
        file.document = ext == ".rst" || ext == ".md";
        if (file.document) {
            collected.push_back(file);
            continue;
        }
        analyse_file(file, options);
        collected.push_back(file);
    }

    // the files that could not be collected are reported, they are not run
    std::size_t broken = 0;
    for (TestFile const& file: collected) {
        if (file.broken) {
            broken += 1;
            std::cerr << "lython " << name << ": " << file.path << "\n" << file.error << "\n";
        } else if (options.strict && !file.examples.empty()) {
            // the examples of its docstrings that sema rejects: reported like the errors of the
            // module are, and the file is not run (--strict)
            broken += 1;
            std::cerr << "lython " << name << ": " << file.path << "\n" << example_errors(file)
                      << "\n";
        }
    }

    // the doctests of every file that holds them, one item per docstring / text block. A file
    // that is also a test file runs them in the VM of its tests, the others in a VM of their own
    std::vector<DoctestRun> doctests;
    for (std::string const& path: found.doctest_files) {
        DoctestRun run;
        run.path   = path;
        run.blocks = doctest_blocks(path);
        run.ids    = doctest_ids(path, run.blocks);
        // a document (.rst / .md) is not a module: its examples run in an empty namespace, the
        // ones of a source file in the globals of the module the file binds
        run.document = fs::path(path).extension().string() != ".py" &&
                       fs::path(path).extension().string() != ".ly";
        bool       runs = false;
        for (DoctestBlock const& block: run.blocks) {
            bool runnable = false;
            for (DoctestExample const& example: block.examples) {
                DoctestDirective directive = example.directive;
                directive.merge(block.module_default);
                runnable = runnable || !directive.skip;
            }
            runs = runs || runnable;
        }
        run.all_skipped = !runs;
        doctests.push_back(std::move(run));
    }

    std::vector<TestResult> results;
    std::vector<std::string> reports;
    bool                     stop = false;
    // a file whose every example is `# doctest: +SKIP` and that holds no test of its own: it is
    // reported SKIPPED and its module body is not run
    std::vector<std::string> skip_only;
    // the coverage of the run (rvm/coverage.h): one Coverage shared by the VM of every test file,
    // so the report holds the files of all of them merged by line and by branch
    auto measured = options.coverage_measure ? std::make_shared<rvm::Coverage>() : nullptr;
    for (TestFile& file: collected) {
        if (file.broken || (options.strict && !file.examples.empty())) {
            continue;
        }
        std::vector<FoundTest> tests;
        for (FoundTest const& test: file.tests) {
            if (selected(test.id, options)) {
                tests.push_back(test);
            }
        }
        // the doctests of the file, selected like the tests: `-k doctest` runs the examples and
        // none of the tests, `-k TestStuff` none of the examples. The selection is per block: a
        // block the -k substrings do not select is not run and is not reported
        std::vector<std::size_t> wanted;
        bool                     has_doctest = false;
        for (DoctestRun const& run: doctests) {
            if (run.path != file.path) {
                continue;
            }
            has_doctest = true;
            for (std::size_t k = 0; k < run.blocks.size(); k++) {
                if (selected(run.ids[k], options)) {
                    wanted.push_back(k);
                }
            }
        }
        if (tests.empty() && wanted.empty()) {
            continue;
        }
        file.tests = tests;
        // a document is not a module: its examples run in a VM of their own, its file has no
        // test to run
        for (DoctestRun const& run: doctests) {
            if (run.path != file.path) {
                continue;
            }
            if (run.document) {
                run_doctest_document(select_blocks(run, wanted), options, results, reports, stop);
            } else if (tests.empty() && run.all_skipped) {
                // every example of the file is `# doctest: +SKIP`: the block is skipped and the
                // module is not run at all, nothing of it would be tested
                skip_only.push_back(file.path);
            } else {
                run_file(file, options, results, reports, stop, measured, select_blocks(run, wanted));
            }
        }
        // a file whose tests were selected but that holds no doctest still runs its tests
        if (!has_doctest && !tests.empty()) {
            run_file(file, options, results, reports, stop, measured, DoctestRun{});
        }
        if (stop) {
            break;
        }
    }

    // the files that hold doctests only: a VM of their own, the module body runs first (the
    // examples read the names it binds), then the examples of every block
    for (DoctestRun& run: doctests) {
        if (stop) {
            break;
        }
        bool is_test_file = false;
        for (TestFile const& file: collected) {
            is_test_file = is_test_file || file.path == run.path;
        }
        if (is_test_file) {
            continue;
        }
        // a document ran with the files above, in a VM of its own
        if (run.document) {
            continue;
        }
        // the selection is made here too: a file the -k substrings do not select is not run
        std::vector<std::size_t> wanted;
        for (std::size_t k = 0; k < run.blocks.size(); k++) {
            if (selected(run.ids[k], options)) {
                wanted.push_back(k);
            }
        }
        // a file whose examples are all `# doctest: +SKIP` holds no test to run: it is reported
        // SKIPPED, its module is not run, and it is not "no tests" either when another file gave
        // one
        if (wanted.empty()) {
            continue;
        }
        if (run.all_skipped) {
            skip_only.push_back(run.path);
            continue;
        }
        TestFile file;
        file.path   = run.path;
        file.module = vm_module_name(run.path);
        // a file that holds doctests only is a module like any other: it is read, parsed and
        // analysed, so --strict reports a file sema rejects instead of running its examples
        // against names that are not there
        analyse_file(file, options);
        if (file.broken) {
            broken += 1;
            std::cerr << "lython " << name << ": " << file.path << "\n" << file.error << "\n";
            continue;
        }
        if (options.strict && !file.examples.empty()) {
            broken += 1;
            std::cerr << "lython " << name << ": " << file.path << "\n" << example_errors(file)
                      << "\n";
            continue;
        }
        run_file(file, options, results, reports, stop, measured, select_blocks(run, wanted));
    }

    // a skipped doctest is neither a pass nor a failure: it is reported, and it does not fail
    // the run
    std::size_t skipped = skip_only.size();
    for (TestResult const& result: results) {
        if (result.outcome == Outcome::Skipped) {
            skipped += 1;
        }
    }
    std::size_t failed = 0;
    for (TestResult const& result: results) {
        if (result.outcome != Outcome::Passed && result.outcome != Outcome::Skipped) {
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
        // a run whose only items are skipped doctests found tests: it is not "no tests", the
        // status stays 0
        if (skipped > 0) {
            std::cout << "all tests passed (" << skipped << " skipped)\n";
            return ExitStatus::Passed;
        }
        std::cout << "no tests found\n";
        return status;
    }

    std::cout << (failed == 0 ? "all tests passed" : std::to_string(failed) + " of " +
                                          std::to_string(results.size()) + " test(s) did not pass")
              << " (" << results.size() << " run)\n";
    // a doctest whose examples are all `# doctest: +SKIP` is skipped: it is neither a pass nor a
    // failure, the summary says so (the run still passes)
    if (skipped > 0) {
        std::cout << skipped << " doctest(s) skipped\n";
    }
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
