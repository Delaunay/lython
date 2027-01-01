#pragma once

//
// The `[tool.lython]` table of a pyproject.toml (docs/mode.rst): the settings of the project the
// files of the directory belong to.
//
// A tiny reader of the flat table only -- the keys of `[tool.lython]`, their value as a string,
// a list of strings or a boolean. No dependency is added for it (the project has its own json
// parser, src/json, and a TOML parser for one table is far less than that):
//
//     [tool.lython]
//     mode = "gradual"
//     features = ["xml"]
//     disable = ["E-type-arity"]
//     enable = ["E-lython-redeclared"]
//     python-path = ["src", "vendor"]
//
// The nearest pyproject.toml wins: `read_pyproject` walks up from a file (or a directory) to the
// root of the filesystem and stops at the first one that has a `[tool.lython]` table.
//

#include "dtypes.h"
#include "mode.h"

namespace lython {

struct PyProjectOptions {
    // the file the options were read from (empty when there is no `[tool.lython]` table)
    String path;
    // a `[tool.lython]` table was found
    bool   found = false;
    // `mode`: the mode of the project (an unknown name leaves the mode of the file alone)
    Mode mode = Mode::Lython;
    bool has_mode = false;
    // `features`: the features the project enables
    Array<String> features;
    // `enable` / `disable`: the codes the project enables and drops
    Array<String> enable;
    Array<String> disable;
    // `python-path`: the source roots the imports are looked up in
    Array<String> python_path;
};

// the `[tool.lython]` table of `text`, `path` naming it for the report
PyProjectOptions parse_pyproject(String const& path, String const& text);

// the `[tool.lython]` table of the file `path`, or of the directory it is in: the nearest one
// walking up from it, `found` false when there is none. A file that cannot be read is not an
// error: the options of the file alone are used
PyProjectOptions read_pyproject(String const& path);

// the options of the nearest pyproject.toml of `path`, merged into `options`: the mode, the
// features, the code overrides and the import paths the project sets. The values already in
// `options` (the ones given on the command line) are not overwritten: a project sets what the
// command line did not
void apply_pyproject(PyProjectOptions const& project, AnalysisOptions& options);

// the options of a file, in the order the dial resolves them (docs/mode.rst): the pyproject.toml
// of the nearest directory (`found` false when there is none, `--no-pyproject` skips it), the
// `# lython:` pragma of the file, then the extension of the file. The command line is applied by
// the caller on top of what this returns
AnalysisOptions resolve_analysis_options(String const& path, bool use_pyproject = true);

}  // namespace lython