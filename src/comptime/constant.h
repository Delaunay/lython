#pragma once

// Conversion between the values of the register VM and the constants of the AST
// (see docs/comptime.rst)
//
// The compile time evaluation (fold.h) computes a value in a VM, the value goes back into the
// tree as an expression that makes it again when the program runs:
//
//      None, bool, int (big ints too), float, complex, str, bytes, Ellipsis   Constant
//      tuple                                                                  TupleExpr of them
//      frozenset                                                              frozenset((...))
//
// Only the immutable builtin values convert (never an instance of a user subclass): a mutable
// value made at compile time would be shared by every evaluation of the expression.

#include "ast/nodes.h"
#include "rvm/coverage.h"
#include "rvm/value.h"

namespace lython {

namespace rvm {
struct VM;
}

namespace comptime {

// The largest constants put in the tree (python's ast optimizer has the same kind of limits):
// a larger result is not folded, its expression is evaluated when the program runs
struct ConstantLimits {
    std::size_t max_string   = 4096;  // str (bytes of utf-8), bytes
    std::size_t max_int_bits = 4096;
    std::size_t max_items    = 256;   // the elements of a tuple / frozenset, nested ones included
};

// The value `v` as an expression made of constants owned by `owner`, nullptr when it has no
// constant form (a mutable or user value, a value above the limits). A frozenset is the call
// `frozenset((...))`: only when `frozenset` is the builtin (frozenset_builtin)
ExprNode* to_ast(rvm::VM&              vm,
                 rvm::TValue           v,
                 Node*                 owner,
                 ConstantLimits const& limits            = ConstantLimits(),
                 bool                  frozenset_builtin = true);

// the value of a constant expression (is_constant), false when `node` is not one
bool to_value(rvm::VM& vm, ExprNode const* node, rvm::TValue& out);

// the literal printed for a float constant made by a pass (Constant::source): its repr, an
// expression for inf and nan
String float_source(double value);

// a copy of the constant expression `node` (is_constant) owned by `owner`
ExprNode* copy_constant(ExprNode const* node, Node* owner);

// a Constant, a TupleExpr of constant expressions or frozenset((...)) of constant expressions
bool is_constant(ExprNode const* node);

// the value can not be told from a copy of it by `is` in the register VM (None, bool, int of 64
// bits, float, str: strings are interned, Ellipsis): a variable holding it can be replaced by the
// constant without changing the identity of what it names
bool is_identity_free(ExprNode const* node);

// python's truth value of a constant expression: 1 true, 0 false, -1 not a constant
int truthiness(ExprNode const* node);

}  // namespace comptime
}  // namespace lython
