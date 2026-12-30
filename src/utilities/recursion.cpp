#include "utilities/recursion.h"

#include <cstdint>

#if defined(__EMSCRIPTEN__)
#    include <emscripten/stack.h>
#elif defined(__linux__)
#    include <pthread.h>
#endif

namespace lython {

// what is kept for the frames of the function that detects the overflow and for the error
// handling (formatting the error, unwinding); a debug build has large frames
static constexpr std::size_t stack_margin = 512 * 1024;

namespace {
// An address in the current frame of the real stack. Not the address of a local: under ASan with
// detect_stack_use_after_return the locals live in a "fake stack" on the heap, far from the
// bounds of the thread's stack
inline std::uintptr_t current_stack_address() {
#if defined(__EMSCRIPTEN__)
    return static_cast<std::uintptr_t>(emscripten_stack_get_current());
#elif defined(__GNUC__) || defined(__clang__)
    return reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
#else
    char           marker = 0;
    std::uintptr_t here   = reinterpret_cast<std::uintptr_t>(&marker);
#endif
}

struct StackBounds {
    std::uintptr_t low   = 0;  // lowest usable address (the stack grows down)
    bool           known = false;

    StackBounds() {
#if defined(__EMSCRIPTEN__)
        // the stack of the wasm program (-sSTACK_SIZE) is in the linear memory, it grows down
        // to emscripten_stack_get_end()
        std::uintptr_t end = reinterpret_cast<std::uintptr_t>(emscripten_stack_get_end());
        if (end != 0) {
            low  = end;
            // the wasm frames live on the JS engine's stack, not on this one: only the depth
            // limits can protect them (see recursion.h)
            known = false;
        }
#elif defined(__linux__)
        pthread_attr_t attr;
        if (pthread_getattr_np(pthread_self(), &attr) == 0) {
            void*       addr = nullptr;
            std::size_t size = 0;
            if (pthread_attr_getstack(&attr, &addr, &size) == 0 && addr != nullptr) {
                std::uintptr_t start = reinterpret_cast<std::uintptr_t>(addr);
                low                 = start;
                // a stack of zero size says nothing about where the program is in it
                known = size > 0;
            }
            pthread_attr_destroy(&attr);
        }
#endif
    }
};

// The bounds of the current thread's stack, measured once. A thread that does not run on the
// thread that measured them (a test binary calling the stack functions from a worker) has its
// own bounds: the stack it was given is the one it must be measured against. A frame above the
// stack (a program that runs on the stack of another thread, or a stack that was replaced) is
// outside the bounds, the measurement of that thread is what applies.
StackBounds const& bounds() {
    static thread_local StackBounds measured;
    std::uintptr_t here = current_stack_address();
    if (measured.known && here < measured.low) {
        // the frame is outside the stack measured above: this thread has its own, measure it
        measured = StackBounds();
    }
    return measured;
}
}  // namespace

std::size_t stack_remaining() {
    StackBounds const& b = bounds();
    if (!b.known) {
        return std::size_t(-1);
    }
    std::uintptr_t here = current_stack_address();
    return here > b.low ? std::size_t(here - b.low) : 0;
}

bool stack_exhausted() {
    StackBounds const& b = bounds();
    if (!b.known) {
        return false;
    }
    // a frame below the lowest address of the stack: the stack has run out (the margin above is
    // what is kept for the error handling)
    std::uintptr_t here = current_stack_address();
    return here < b.low + stack_margin;
}

void check_recursion(int depth) {
    if (depth > max_ast_depth || stack_exhausted()) {
        throw RecursionDepthError();
    }
}

static thread_local int recursion_nesting = 0;

RecursionScope::RecursionScope() {
    recursion_nesting += 1;
    if (recursion_nesting > max_ast_depth || stack_exhausted()) {
        recursion_nesting -= 1;
        throw RecursionDepthError();
    }
}

RecursionScope::~RecursionScope() { recursion_nesting -= 1; }

}  // namespace lython