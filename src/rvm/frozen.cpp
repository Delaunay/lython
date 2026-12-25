//
// The standard library compiled into the binary (frozen.h)
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

FrozenModule const* find_frozen(std::string const& name) {
    for (std::size_t i = 0; i < frozen_module_count; i++) {
        if (name == frozen_modules[i].name) {
            return &frozen_modules[i];
        }
    }
    return nullptr;
}

}  // namespace rvm
}  // namespace lython
