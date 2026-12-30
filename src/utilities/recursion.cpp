#include "utilities/recursion.h"

#include "os/stack.h"

#include <cstdint>

namespace lython {

// what is kept for the frames of the function that detects the overflow and for the error
// handling (formatting the error, unwinding); a debug build has large frames
static constexpr std::size_t stack_margin = 512 * 1024;

std::size_t stack_remaining() {
    static thread_local os::StackBounds bounds = os::thread_stack();
    if (!bounds.known()) {
        return std::size_t(-1);
    }
    std::uintptr_t here = os::stack_address();
    return here > bounds.low ? std::size_t(here - bounds.low) : 0;
}

bool stack_exhausted() {
    static thread_local os::StackBounds bounds = os::thread_stack();
    if (!bounds.known()) {
        return false;
    }
    // a frame below the lowest address of the stack: the stack has run out (the margin above is
    // what is kept for the error handling)
    std::uintptr_t here = os::stack_address();
    return here < bounds.low + stack_margin;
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