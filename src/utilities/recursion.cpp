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
struct StackBounds {
    std::uintptr_t low   = 0;  // lowest usable address (the stack grows down)
    bool           known = false;

    StackBounds() {
#if defined(__EMSCRIPTEN__)
        // the stack of the wasm program (-sSTACK_SIZE) is in the linear memory, it grows down
        // to emscripten_stack_get_end()
        low   = reinterpret_cast<std::uintptr_t>(emscripten_stack_get_end());
        known = low != 0;
#elif defined(__linux__)
        pthread_attr_t attr;
        if (pthread_getattr_np(pthread_self(), &attr) == 0) {
            void*       addr = nullptr;
            std::size_t size = 0;
            if (pthread_attr_getstack(&attr, &addr, &size) == 0 && addr != nullptr) {
                low   = reinterpret_cast<std::uintptr_t>(addr);
                known = true;
            }
            pthread_attr_destroy(&attr);
        }
#endif
    }
};
}  // namespace

std::size_t stack_remaining() {
    static thread_local StackBounds bounds;
    if (!bounds.known) {
        return std::size_t(-1);
    }
    char           marker = 0;
    std::uintptr_t here   = reinterpret_cast<std::uintptr_t>(&marker);
    return here > bounds.low ? std::size_t(here - bounds.low) : 0;
}

bool stack_exhausted() { return stack_remaining() < stack_margin; }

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
