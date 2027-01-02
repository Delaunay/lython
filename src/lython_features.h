#pragma once

//
// The features of lython: the single list of the extensions a file may use, the one the
// command line (`--feature`), the pragma (`# lython: features=xml`) and pyproject.toml
// (`features = [...]`) all name. A new feature adds one line to `LYTHON_FEATURES` and nothing
// else.
//
// The bits are carried by `AnalysisOptions::features` (`FeatureSet`, src/mode.h); what reads
// them (the parser for the literals, sema for the rules) lands with the follow up tickets of
// the epic.
//
// The file is named `lython_features.h`, not `features.h`: the project puts `-I src/.` on every
// command line (src/CMakeLists.txt), so a header of src/ named `features.h` shadows the C
// library's `<features.h>` and breaks every translation unit that includes it (glibc's own
// headers do). The same goes for `src/mode.h`: it does not include this one, its translation
// units do (src/mode.cpp, src/lython_features.cpp, src/pyproject.cpp, src/cli/mode_options.cpp).
//

#include "dtypes.h"

namespace lython {

// X-macro: one line per feature, `X(name, "the name on the command line", the mode that has it)`.
// `lython` is the whole set: it names every feature and the lython sema rules
#define LYTHON_FEATURES(X)                             \
    X(python, "python", Mode::Python)                  \
    X(annotations, "annotations", Mode::Lython)        \
    X(xml, "xml", Mode::Lython)                   \
    X(ifexp, "ifexp", Mode::Lython)               \
    X(lython, "lython", Mode::Lython)

// the index of a feature of its name (`xml`), -1 when the name is not a feature
int feature_index(String const& name);

// the number of features (the bits of the set)
constexpr int feature_count() {
    int count = 0;
#define FEATURE_COUNT(name, text, mode) count += 1;
    LYTHON_FEATURES(FEATURE_COUNT)
#undef FEATURE_COUNT
    return count;
}

// the names of the features (the order of LYTHON_FEATURES)
Array<String> feature_names();

}  // namespace lython