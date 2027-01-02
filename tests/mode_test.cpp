// the dial of the analysis (docs/mode.rst): the table of the codes and their level, the filter,
// the `# lython:` pragma, pyproject.toml and the default of the extension
#include <catch2/catch_all.hpp>

#include "dtypes.h"
#include "diagnostic_codes.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "diagnostics.h"
#include "lython_features.h"
#include "mode.h"
#include "pyproject.h"

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <set>

namespace {

using namespace lython;

// a diagnostic of a code, at a location of its own
Diagnostic diagnostic_of(String const& code) {
    Diagnostic diagnostic;
    diagnostic.code    = code;
    diagnostic.severity = Severity::Error;
    diagnostic.message  = code + ": a message";
    return diagnostic;
}

// the codes of a mode, through the filter
Array<String> kept_codes(Mode mode, Array<String> const& codes) {
    AnalysisOptions options;
    options.mode = mode;
    Array<Diagnostic> diagnostics;
    for (String const& code: codes) {
        diagnostics.push_back(diagnostic_of(code));
    }
    Array<String> kept;
    for (Diagnostic const& diagnostic: filter_diagnostics(diagnostics, options)) {
        kept.push_back(diagnostic.code);
    }
    return kept;
}

// a directory of the build tree, removed when the test ends
struct TempDirectory {
    std::filesystem::path path;

    TempDirectory() {
        path = std::filesystem::temp_directory_path() /
               ("lython_mode_test_" + std::to_string(::getpid()) + "_" +
                std::to_string(counter++));
        std::filesystem::create_directories(path);
    }
    ~TempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
    static inline int counter = 0;

    // write a file of the directory, its parents created
    void write(String const& name, String const& text) {
        std::filesystem::path file = path / name.c_str();
        std::filesystem::create_directories(file.parent_path());
        std::ofstream out(file.c_str(), std::ios::binary);
        out.write(text.data(), std::streamsize(text.size()));
    }
};

// the source of a module, parsed (the pragma of the file is read by the parser). The file is
// written once: a pyproject.toml of the build tree would otherwise decide the mode of the test
Mode pragma_mode_of(String const& source) {
    // one directory for the whole run: a pyproject.toml of the build tree would otherwise decide
    // the mode of the test (the nearest one wins)
    static TempDirectory directory;
    static String const  file =
        (directory.path / "mode_pragma_test.py").generic_string().c_str();
    directory.write("mode_pragma_test.py", source);

    String  text(source);
    StringBuffer reader(text, file);
    Lexer    lex(reader);
    Parser   parser(lex);
    Module*  module = parser.parse_module();
    Mode     mode   = parser.options.mode;
    delete module;
    return mode;
}

}  // namespace

// the table is total: every code of it has a level, no code is listed twice, and the level of a
// code the table does not know is core (a new diagnostic is reported rather than dropped)
TEST_CASE("MODE_Code_Table_Is_Total") {
    Array<DiagnosticCodeEntry> table = diagnostic_code_table();
    REQUIRE(!table.empty());

    std::set<std::string> seen;
    for (DiagnosticCodeEntry const& entry: table) {
        String key(entry.code.data(), entry.code.size());
        INFO("duplicate code " << key);
        REQUIRE(seen.find(std::string(key.data(), key.size())) == seen.end());
        seen.insert(std::string(key.data(), key.size()));

        INFO("level of " << key);
        REQUIRE(diagnostic_level(entry.code) == entry.level);
        // the level is one of the three, and its name is the one the docs spell
        String const name(level_name(entry.level));
        REQUIRE((name == "core" || name == "type" || name == "lython-only"));
    }

    // the codes the ticket names, and their level
    REQUIRE(diagnostic_level("E-name-undefined") == Level::Core);
    REQUIRE(diagnostic_level("E-attr-undefined") == Level::Core);
    REQUIRE(diagnostic_level("E-import-module-not-found") == Level::Core);
    REQUIRE(diagnostic_level("E-import-name-not-found") == Level::Core);
    REQUIRE(diagnostic_level("E-syntax") == Level::Core);
    REQUIRE(diagnostic_level("E-indentation") == Level::Core);
    REQUIRE(diagnostic_level("E-tab") == Level::Core);
    REQUIRE(diagnostic_level("E-recursion") == Level::Core);
    REQUIRE(diagnostic_level("E-type-incompatible") == Level::Type);
    REQUIRE(diagnostic_level("E-type-not-callable") == Level::Type);
    REQUIRE(diagnostic_level("E-type-arity") == Level::Type);
    REQUIRE(diagnostic_level("E-type-unsupported-operand") == Level::Type);
    REQUIRE(diagnostic_level("E-type-redeclared") == Level::Type);
    REQUIRE(diagnostic_level("E-index-out-of-range") == Level::Type);
    REQUIRE(diagnostic_level("E-value-unpack") == Level::Type);
    REQUIRE(diagnostic_level("E-definition-recursive") == Level::Type);
    REQUIRE(diagnostic_level("E-lython-redeclared") == Level::LythonOnly);
    REQUIRE(diagnostic_level("E-lython-generator-arrow") == Level::LythonOnly);
    REQUIRE(diagnostic_level("E-lython-fixed-width") == Level::LythonOnly);

    // an unknown code is core
    REQUIRE(diagnostic_level("E-brand-new") == Level::Core);
}

// the filter keeps and drops per mode and per code override
TEST_CASE("MODE_Filter_By_Mode") {
    Array<String> const codes{"E-name-undefined", "E-type-arity", "E-lython-redeclared"};

    // python: only the core codes
    Array<String> python = kept_codes(Mode::Python, codes);
    REQUIRE(python.size() == 1);
    REQUIRE(python[0] == "E-name-undefined");

    // gradual: the core and the type codes
    Array<String> gradual = kept_codes(Mode::Gradual, codes);
    REQUIRE(gradual.size() == 2);
    REQUIRE(gradual[0] == "E-name-undefined");
    REQUIRE(gradual[1] == "E-type-arity");

    // lython: every code
    REQUIRE(kept_codes(Mode::Lython, codes).size() == 3);

    // a dropped code is dropped whatever the mode is, at the consumer boundary: the filter of the
    // consumers (filter_diagnostics) drops it, the filter of the analyser (filter_for_mode) does not
    AnalysisOptions off;
    off.mode           = Mode::Lython;
    off.disabled_codes = Array<String>{"E-lython-redeclared"};
    Array<Diagnostic> diagnostics;
    for (String const& code: codes) {
        diagnostics.push_back(diagnostic_of(code));
    }
    Array<Diagnostic> kept = filter_diagnostics(diagnostics, off);
    REQUIRE(kept.size() == 2);
    // the analyser keeps the record of a dropped code: `--disable-code` is a display choice
    REQUIRE(filter_for_mode(diagnostics, off).size() == 3);
    REQUIRE(!diagnostic_shown(diagnostic_of("E-lython-redeclared"), off));
    REQUIRE(diagnostic_allowed(diagnostic_of("E-lython-redeclared"), off));

    // an enabled code is reported whatever the mode is
    AnalysisOptions on;
    on.mode          = Mode::Python;
    on.enabled_codes = Array<String>{"E-type-arity"};
    kept             = filter_diagnostics(diagnostics, on);
    REQUIRE(kept.size() == 2);
    REQUIRE(kept[1].code == "E-type-arity");

    // a code both dropped and enabled is dropped: the display choice wins
    on.disabled_codes = Array<String>{"E-type-arity"};
    REQUIRE(filter_diagnostics(diagnostics, on).size() == 1);

    // diagnostic_allowed is the same rule for one record
    AnalysisOptions gradual_options;
    gradual_options.mode = Mode::Gradual;
    REQUIRE(diagnostic_allowed(diagnostic_of("E-type-arity"), gradual_options));
    REQUIRE(!diagnostic_allowed(diagnostic_of("E-lython-redeclared"), gradual_options));
}

// the modes have their names, and a file gets its mode by its extension
TEST_CASE("MODE_Names_And_Extension") {
    Mode mode = Mode::Lython;
    REQUIRE(mode_by_name("python", mode));
    REQUIRE(mode == Mode::Python);
    REQUIRE(mode_by_name("gradual", mode));
    REQUIRE(mode == Mode::Gradual);
    REQUIRE(mode_by_name("lython", mode));
    REQUIRE(mode == Mode::Lython);
    REQUIRE(!mode_by_name("Python", mode));
    REQUIRE(!mode_by_name("", mode));

    REQUIRE(String(mode_name(Mode::Python)) == "python");
    REQUIRE(String(mode_name(Mode::Gradual)) == "gradual");
    REQUIRE(String(mode_name(Mode::Lython)) == "lython");

    REQUIRE(mode_of_path("a/b.py") == Mode::Python);
    REQUIRE(mode_of_path("a/b.ly") == Mode::Lython);
    // anything else (the code of a REPL, of a string) is lython's
    REQUIRE(mode_of_path("<stdin>") == Mode::Lython);
    REQUIRE(mode_of_path("") == Mode::Lython);

    // the default of the options is lython's: a consumer that resolves no options at all (the
    // language server, the wasm bundle, a bare rvm::CompileOptions) analyses as `.ly` always was
    AnalysisOptions options;
    REQUIRE(options.mode == Mode::Lython);
    REQUIRE(!options.mode_from_command_line);
}

// the features: the registry is total, a mode has the features of its own
TEST_CASE("MODE_Features") {
    REQUIRE(feature_count() > 0);
    Array<String> const names = feature_names();
    REQUIRE(static_cast<int>(names.size()) == feature_count());

    for (String const& name: names) {
        INFO("feature " << name);
        REQUIRE(feature_index(name) >= 0);
        REQUIRE(feature_index(name) < feature_count());
    }
    REQUIRE(feature_index("no-such-feature") == -1);

    // every mode has the features of its own: a feature of lython is not in python's set
    FeatureSet lython = FeatureSet::of(Mode::Lython);
    FeatureSet python = FeatureSet::of(Mode::Python);
    for (String const& name: names) {
        INFO("feature " << name);
        int const index = feature_index(name);
        REQUIRE(index >= 0);
        if (name == "python") {
            REQUIRE(python.has(index));
            REQUIRE(!lython.has(index));
        } else {
            REQUIRE(lython.has(index));
            REQUIRE(!python.has(index));
        }
    }
    FeatureSet empty;
    REQUIRE(!empty.has(feature_index("xml")));
    empty.enable("xml");
    REQUIRE(empty.has(feature_index("xml")));
    empty.enable(feature_index("ifexp"));
    REQUIRE(empty.has(feature_index("ifexp")));
}

// the `# lython:` pragma of a file: at the top, after the docstring, or absent
TEST_CASE("MODE_Pragma") {
    String const gradual_source(String("# lython: mode=gradual\nx = 1\n"));
    ::lython::Mode direct;
    INFO("pragma_mode of the source: " << Parser::pragma_mode(gradual_source, direct));
    INFO("direct mode " << mode_name(direct));
    INFO("parsed mode " << mode_name(pragma_mode_of(gradual_source)));
    REQUIRE(Parser::pragma_mode(gradual_source, direct));
    REQUIRE(direct == Mode::Gradual);
    REQUIRE(pragma_mode_of("# lython: mode=gradual\nx = 1\n") == Mode::Gradual);
    REQUIRE(pragma_mode_of("# lython: mode=python\nx = 1\n") == Mode::Python);
    REQUIRE(pragma_mode_of("# lython: mode = lython\nx = 1\n") == Mode::Lython);
    // absent: the default of the options (lython, the behaviour of a `.ly` file)
    REQUIRE(pragma_mode_of("x = 1\n") == Mode::Lython);
    // a comment that is not a pragma
    REQUIRE(pragma_mode_of("# a comment\nx = 1\n") == Mode::Lython);
    REQUIRE(pragma_mode_of("# lython: features=xml\nx = 1\n") == Mode::Lython);
    // an unknown mode is not a mode: the default stays
    REQUIRE(pragma_mode_of("# lython: mode=bogus\nx = 1\n") == Mode::Lython);
    // inside the docstring of the module: the docstring is a statement of its own, the pragma of
    // the file is the one of its leading comments
    REQUIRE(pragma_mode_of("\"\"\"# lython: mode=gradual\n\"\"\"\nx = 1\n") == Mode::Lython);
    REQUIRE(pragma_mode_of("# lython: mode=gradual\n\"\"\"# lython: mode=python\n\"\"\"\nx = 1\n") ==
            Mode::Gradual);
    // the pragma of the file is the one of the leading comments: a pragma after the first
    // statement is not one (the comments of the body are read again after the parse, the ones of
    // the head of the body are not)
    REQUIRE(pragma_mode_of("x = 1\n# lython: mode=gradual\ny = 2\n") == Mode::Lython);
}

// pyproject.toml: `[tool.lython]`, a missing file, a malformed one, and the nearest one wins
TEST_CASE("MODE_PyProject") {
    namespace fs = std::filesystem;

    SECTION("the keys of [tool.lython]") {
        TempDirectory directory;
        directory.write("pyproject.toml",
                        "[tool.lython]\n"
                        "mode = \"gradual\"\n"
                        "features = [\"xml\"]\n"
                        "enable = [\"E-lython-redeclared\"]\n"
                        "disable = [\"E-type-arity\"]\n"
                        "python-path = [\"src\"]\n");
        PyProjectOptions parsed =
            parse_pyproject("pyproject.toml", String("[tool.lython]\nmode = \"gradual\"\n"));
        INFO("parsed has_mode " << parsed.has_mode << " found " << parsed.found);
        PyProjectOptions project =
            read_pyproject((directory.path / "pyproject.toml").generic_string().c_str());
        INFO("path " << (directory.path / "pyproject.toml").generic_string());
        INFO("found " << project.found << " has_mode " << project.has_mode);
        REQUIRE(parsed.has_mode);
        REQUIRE(project.found);
        REQUIRE(project.has_mode);
        REQUIRE(project.mode == Mode::Gradual);
        REQUIRE(project.features.size() == 1);
        REQUIRE(project.enable.size() == 1);
        REQUIRE(project.disable.size() == 1);
        REQUIRE(project.python_path.size() == 1);

        AnalysisOptions options;
        apply_pyproject(project, options);
        REQUIRE(options.mode == Mode::Gradual);
        REQUIRE(options.features.has(feature_index("xml")));
        REQUIRE(options.enabled_codes.size() == 1);
        REQUIRE(options.disabled_codes.size() == 1);
        REQUIRE(options.import_paths.size() == 1);
    }

    SECTION("a missing file is no project") {
        TempDirectory directory;
        PyProjectOptions project =
            read_pyproject((directory.path / "pyproject.toml").generic_string().c_str());
        REQUIRE(!project.found);
        AnalysisOptions options;
        options.mode = Mode::Lython;
        apply_pyproject(project, options);
        REQUIRE(options.mode == Mode::Lython);
    }

    SECTION("a malformed file is no project") {
        TempDirectory directory;
        directory.write("pyproject.toml", "this is not toml = = =\n[[[\n");
        PyProjectOptions project =
            read_pyproject((directory.path / "pyproject.toml").generic_string().c_str());
        // the file was read: it holds no [tool.lython] table, so it changes nothing
        AnalysisOptions options;
        options.mode = Mode::Lython;
        apply_pyproject(project, options);
        REQUIRE(options.mode == Mode::Lython);
    }

    SECTION("a file with no [tool.lython] table") {
        TempDirectory directory;
        directory.write("pyproject.toml", "[project]\nname = \"a\"\n");
        PyProjectOptions project =
            read_pyproject((directory.path / "pyproject.toml").generic_string().c_str());
        REQUIRE(!project.found);
    }

    SECTION("the nearest one wins") {
        TempDirectory directory;
        directory.write("pyproject.toml", "[tool.lython]\nmode = \"lython\"\n");
        directory.write("pkg/pyproject.toml", "[tool.lython]\nmode = \"python\"\n");
        directory.write("pkg/mod.py", "x = 1\n");

        // the file of the package: the pyproject.toml of the package
        PyProjectOptions nearest =
            read_pyproject((directory.path / "pkg" / "mod.py").generic_string().c_str());
        REQUIRE(nearest.found);
        REQUIRE(nearest.mode == Mode::Python);

        // a file of the root: the pyproject.toml of the root
        directory.write("mod.py", "x = 1\n");
        PyProjectOptions root =
            read_pyproject((directory.path / "mod.py").generic_string().c_str());
        REQUIRE(root.found);
        REQUIRE(root.mode == Mode::Lython);
    }
}

// the order of the dial (docs/mode.rst) is exercised by the CLI expectations of `lython lint`
// (tests/cli/mode_pyproject.py, tests/cli/mode_pragma.py, tests/CMakeLists.txt): resolve_options
// lives in src/cli/mode_options.cpp, which needs argparse and links into the `lython` executable.
// What is checked here is the rung the parser reads: a mode the command line named is not
// overridden by the pragma of the file (Parser::parse_module, Parser::read_pragma)
TEST_CASE("MODE_Pragma_Yields_To_The_Command_Line") {
    String const gradual_source(String("# lython: mode=gradual\nx = 1\n"));

    // the parser reads the pragma into its options unless the command line named a mode
    {
        StringBuffer reader(gradual_source, String("pragma.py"));
        Lexer        lex(reader);
        Parser       parser(lex);
        parser.options.mode_from_command_line = true;
        parser.options.mode                   = Mode::Lython;
        Module* mod = parser.parse_module();
        REQUIRE(parser.options.mode == Mode::Lython);
        delete mod;
    }
    {
        StringBuffer reader(gradual_source, String("pragma.py"));
        Lexer        lex(reader);
        Parser       parser(lex);
        Module*      mod = parser.parse_module();
        REQUIRE(parser.options.mode == Mode::Gradual);
        delete mod;
    }
}
