//
// collections.abc: python code compiled when the module is first imported (frozen.h),
// the ABCs of _collections_abc
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

char const* const frozen_collections_abc = R"PY(from _collections_abc import *
from _collections_abc import __all__
from _collections_abc import _CallableGenericAlias
)PY";

}  // namespace rvm
}  // namespace lython
