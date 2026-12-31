#include "utilities/recursion.h"

#include "os/stack.h"

#include <cstddef>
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

bool stack_exhausted() { return stack_remaining() < stack_margin; }

// the AST depth the VM of this thread allows (0: the default, rvm/vm.h VM::max_ast_depth). The
// VM sets it through a hook (VM::sandbox), so the utilities do not depend on the VM
int (*ast_depth_limit_hook)() = nullptr;

int ast_depth_limit() { return ast_depth_limit_hook != nullptr ? ast_depth_limit_hook() : 0; }

// the depth allowed by the AST passes: the limit of the VM when it set one
int ast_depth_allowed() {
    int limit = ast_depth_limit();
    return limit > 0 ? limit : max_ast_depth;
}

void check_recursion(int depth) {
    if (depth > ast_depth_allowed() || stack_exhausted()) {
        throw RecursionDepthError();
    }
}

static thread_local int recursion_nesting = 0;

RecursionScope::RecursionScope() {
    recursion_nesting += 1;
    if (recursion_nesting > ast_depth_allowed() || stack_exhausted()) {
        recursion_nesting -= 1;
        throw RecursionDepthError();
    }
}

RecursionScope::~RecursionScope() { recursion_nesting -= 1; }

}  // namespace lython
