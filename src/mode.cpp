// the registry of the feature names (src/lython_features.h)
#include "lython_features.h"

#include "mode.h"
#include "utilities/strings.h"

#include <algorithm>

namespace lython {

char const* mode_name(Mode mode) {
    switch (mode) {
    case Mode::Python: return "python";
    case Mode::Gradual: return "gradual";
    case Mode::Lython: return "lython";
    }
    return "lython";
}

bool mode_by_name(String const& name, Mode& mode) {
    if (name == "python") {
        mode = Mode::Python;
        return true;
    }
    if (name == "gradual") {
        mode = Mode::Gradual;
        return true;
    }
    if (name == "lython") {
        mode = Mode::Lython;
        return true;
    }
    return false;
}

Mode mode_of_path(String const& path) {
    // the extension of the file: the last dot of the last component of the path. A path without
    // one (the code of a REPL, of a string, `<stdin>`) is lython's own
    std::size_t slash = path.find_last_of("/\\");
    std::size_t start = slash != String::npos ? slash + 1 : 0;
    std::size_t dot   = path.find_last_of('.');
    if (dot == String::npos || dot < start) {
        return Mode::Lython;
    }
    String const extension = path.substr(dot);
    if (extension == ".py" || extension == ".pyi") {
        return Mode::Python;
    }
    return Mode::Lython;
}

bool FeatureSet::has(int feature) const {
    return feature >= 0 && (bits & (uint32_t(1) << feature)) != 0;
}

void FeatureSet::enable(int feature) {
    if (feature >= 0) {
        bits |= uint32_t(1) << feature;
    }
}

void FeatureSet::enable(String const& name) { enable(feature_index(name)); }

FeatureSet FeatureSet::of(Mode mode) {
    FeatureSet features;
#define FEATURE_OF(name, text, feature_mode)   \
    if (feature_mode == mode) {                \
        features.enable(feature_index(#name)); \
    }
    LYTHON_FEATURES(FEATURE_OF)
#undef FEATURE_OF
    return features;
}

}  // namespace lython