//
// The registry of the stdlib modules written in python (frozen.h)
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

// immutable data: shared by every VM
static FrozenModule const frozen_modules[] = {
    {"functools", frozen_functools, false},
    {"copy", frozen_copy, false},
    {"operator", frozen_operator, false},
    {"itertools", frozen_itertools, false},
};

FrozenModule const* find_frozen(std::string const& name) {
    for (FrozenModule const& mod: frozen_modules) {
        if (name == mod.name) {
            return &mod;
        }
    }
    return nullptr;
}

}  // namespace rvm
}  // namespace lython
