#pragma once

//
// The dial: how strictly lython analyses a file (docs/mode.rst).
//
// One setting, `AnalysisOptions`, is threaded from the command line (or the pyproject.toml of the
// project, or the `# lython:` pragma of the file, or the extension of the file it is read from)
// to the parser and to sema. It carries
//
//  * a `Mode` -- how much of the analysis runs: `python` keeps the diagnostics python also
//    reports, `gradual` adds the type diagnostics of the "one name, one type" rule, `lython`
//    (the default of a `.ly` file) is the analysis of today, every diagnostic
//  * a `FeatureSet` -- the lython extensions the file uses (the fixed width types, the XML
//    literals, ...), read by the parser and by sema (the features themselves land with the
//    follow up tickets, the struct is here so the setting is carried everywhere at once)
//  * the per code overrides (`--enable-code`, `--disable-code`): a code named there is reported
//    whatever the mode is, a code named in `disabled_codes` is dropped whatever it is
//
// The mode is a filter over the codes of the diagnostics (src/diagnostic_codes.h): no
// `if (mode == ...)` in sema, the analyser drops what `diagnostic_allowed` refuses.
//

#include "dtypes.h"

namespace lython {

// how much of the analysis runs (see above); `Lython` is the behaviour of a `.ly` file
enum class Mode : uint32_t {
    Python,
    Gradual,
    Lython,
};

// the name of a mode as the command line and the pragma spell it ("python", "gradual", "lython")
char const* mode_name(Mode mode);

// the mode of a name; an unknown name is not a mode (the caller reports it)
bool mode_by_name(String const& name, Mode& mode);

// the mode a file gets by its extension: `.py` is python's own, `.ly` (and anything else, the
// code of a REPL or of a string) is lython's
Mode mode_of_path(String const& path);

// the set of features a file uses (`AnalysisOptions::features`): the bits of the features the
// file names, the ones of its mode to begin with (src/lython_features.h holds the registry)
struct FeatureSet {
    uint32_t bits = 0;

    bool  has(int feature) const;
    void  enable(int feature);
    void  enable(String const& name);
    // every feature of a mode
    static FeatureSet of(Mode mode);
};

struct AnalysisOptions {
    // the mode of the analysis. The default is `Lython`: a consumer that resolves no options at
    // all (the language server, the wasm bundle, the modules ImportLib analyses, a bare
    // rvm::CompileOptions) analyses as lython always did. The mode of a file is resolved from its
    // extension, the pyproject.toml of its project, its `# lython:` pragma and the command line
    // (src/cli/mode_options.h, docs/mode.rst), and only then is it set here
    Mode mode = Mode::Lython;
    // the mode was set by the command line: the `# lython:` pragma of the file does not override
    // it (docs/mode.rst, the order of the dial). The parser reads it in Parser::parse_module
    bool mode_from_command_line = false;
    // the features the file uses (`--feature`, the `features` key of pyproject.toml, the
    // `features=` of the pragma): the registry of the names is src/lython_features.h
    FeatureSet features;
    // the codes the command line enabled (`--enable-code`) and dropped (`--disable-code`), and
    // the ones the pyproject.toml of the project enables and drops: a code named in `disabled`
    // is dropped whatever the mode is, a code named in `enabled` is reported whatever it is
    Array<String> enabled_codes;
    Array<String> disabled_codes;
    // the source roots the imports are looked up in (`--python`, the `python-path` key of
    // pyproject.toml)
    Array<String> import_paths;
    // python's own types (int, float, str) rather than the fixed width ones of lython
    bool python_types = true;
};

}  // namespace lython

// The registry of the feature names lives in src/lython_features.h. It is *not* included here: the
// project puts `-I src/.` on every command line, so a header of src/ shadows the C library's
// `<features.h>`, and including it from here -- which `<cstdint>` pulls in, transitively, from
// glibc's own headers -- would shadow that one too. The .cpp files that name a feature include
// it themselves (src/features.cpp, src/cli/mode_options.cpp, src/pyproject.cpp).