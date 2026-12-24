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
constexpr int max_ast_depth = 100000;

// Thrown by the recursive passes when the input is nested too deeply, the entry points turn
// it into python's `RecursionError: maximum recursion depth exceeded during compilation`
struct RecursionDepthError: public std::exception {
    const char* what() const noexcept override {
        return "maximum recursion depth exceeded during compilation";
    }
};

// throws RecursionDepthError when the stack is exhausted or depth is beyond max_ast_depth
void check_recursion(int depth = 0);

}  // namespace lython

#endif
