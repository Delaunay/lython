#pragma once

// The stack of the calling thread: its bounds, and where the calling code is in it. Used to stop a
// deep recursion before it overflows (utilities/recursion, json) and by the collector, which scans
// the stack for roots
//
//   stack_posix.cpp    pthread_getattr_np (linux), emscripten_stack_* (webassembly)
//   stack_windows.cpp  GetCurrentThreadStackLimits

#include <cstdint>

namespace lython {
namespace os {

// The stack grows down from high to low. Both are 0 when the system does not say (macOS)
struct StackBounds {
    std::uintptr_t low  = 0;
    std::uintptr_t high = 0;

    bool known() const { return low != 0; }
};

// Bounds of the stack of the calling thread (the system call is not cheap: cache it per thread)
StackBounds thread_stack();

// An address on the real stack, at most a frame below the caller's. Not the address of a local:
// under ASan with detect_stack_use_after_return the locals live in a "fake stack" on the heap, far
// from the bounds of the thread's stack
std::uintptr_t stack_address();

}  // namespace os
}  // namespace lython
