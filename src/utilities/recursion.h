#ifndef LYTHON_UTILITIES_RECURSION_HEADER
#define LYTHON_UTILITIES_RECURSION_HEADER

#include <cstddef>
#include <exception>

namespace lython {

// The recursive passes over the AST (parser, sema, lowering, printer, compilers) check the
// C stack left before going deeper: a deeply nested input (a sum of thousands of terms is
// as many nested BinOp) must give an error, not overflow the stack.

// bytes of C stack left to the current thread (a large value when it cannot be known)
std::size_t stack_remaining();

// true when the C stack of the current thread is about to run out
bool stack_exhausted();

// The nesting limit of the AST visitors when the stack allows more
#if defined(__EMSCRIPTEN__)
// WebAssembly: the wasm frames live on the stack of the JS engine (about 1MB, separate from the
// stack of the linear memory that stack_remaining() sees) which cannot be measured, overflowing
// it is a JS RangeError that C++ cannot catch: the nesting is limited instead. With node's
// default stack (984KB, about the browsers') a sum of ~2100 terms or a chain of ~2100 calls
// overflows (~470 bytes of JS stack per level of the deepest pass), the limit keeps a margin
#    ifndef LY_WASM_MAX_AST_DEPTH
#        define LY_WASM_MAX_AST_DEPTH 1000
#    endif
constexpr int max_ast_depth = LY_WASM_MAX_AST_DEPTH;
#else
constexpr int max_ast_depth = 100000;
#endif

// Thrown by the recursive passes when the input is nested too deeply, the entry points turn
// it into python's `RecursionError: maximum recursion depth exceeded during compilation`
struct RecursionDepthError: public std::exception {
    const char* what() const noexcept override {
        return "maximum recursion depth exceeded during compilation";
    }
};

// The AST depth a VM limits its program to (rvm/vm.h, VM::max_ast_depth): 0 keeps
// max_ast_depth. The recursive passes read it through here, so the VM does not have to be
// linked in (the passes run on the thread of the VM that set it): `ast_depth_limit_hook` is the
// accessor the VM installs (a thread_local of rvm/vm.cpp), null by default
extern int (*ast_depth_limit_hook)();
int ast_depth_limit();

// throws RecursionDepthError when the stack is exhausted or depth is beyond ast_depth_allowed()
void check_recursion(int depth = 0);

// The nesting limit of the AST visitors when the stack allows more: the limit of the VM of this
// thread when it set one (ast_depth_limit()), else the constant above
int ast_depth_allowed();

// The recursive functions without a depth argument (the compiler, the lowering) hold one for
// their duration: it counts the nesting of all of them on the current thread and calls
// check_recursion with it (the stack check alone cannot see the JS stack in WebAssembly)
struct RecursionScope {
    RecursionScope();
    ~RecursionScope();

    RecursionScope(RecursionScope const&)            = delete;
    RecursionScope& operator=(RecursionScope const&) = delete;
};

}  // namespace lython

#endif
