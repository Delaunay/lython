#include "lython_features.h"

namespace lython {

int feature_index(String const& name) {
    int index = 0;
#define FEATURE_INDEX(feature, feature_name, mode) \
    if (name == feature_name) {                    \
        return index;                              \
    }                                              \
    index += 1;
    LYTHON_FEATURES(FEATURE_INDEX)
#undef FEATURE_INDEX
    return -1;
}

Array<String> feature_names() {
    Array<String> names;
#define FEATURE_NAME(feature, feature_name, mode) names.push_back(String(feature_name));
    LYTHON_FEATURES(FEATURE_NAME)
#undef FEATURE_NAME
    return names;
}

}  // namespace lython