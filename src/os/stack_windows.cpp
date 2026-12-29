#include "os/stack.h"

#include <intrin.h>
#include <windows.h>

namespace lython {
namespace os {

StackBounds thread_stack() {
    ULONG_PTR low  = 0;
    ULONG_PTR high = 0;
    GetCurrentThreadStackLimits(&low, &high);

    StackBounds bounds;
    bounds.low  = static_cast<std::uintptr_t>(low);
    bounds.high = static_cast<std::uintptr_t>(high);
    return bounds;
}

std::uintptr_t stack_address() {
    // the slot of the return address of this call: on the real stack
    return reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
}

}  // namespace os
}  // namespace lython
