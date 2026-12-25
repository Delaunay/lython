#pragma once

// Constant folding: the compile time evaluation of the pure expressions (docs/comptime.rst)
//
//      SEMA -> FOLD -> LOWERING -> VM
//
// The pass runs on the tree sema checked. An expression whose value only depends on constants
// (purity.h) is evaluated by a register VM made for it (Capabilities::comptime(): no I/O, no
// clock, no randomness, a budget of steps and a size limit) and replaced by the constant of its
// value (constant.h). The program is observably the same:
//
//  * an evaluation that raises (1 / 0), writes something (a warning) or goes over the limits is
//    not folded: the expression raises or runs when the program runs, where it is
//  * only the values without identity of their own are folded into the uses of a variable
//    (a Final name), a tuple / big int / bytes still has the identity of the variable
//  * the folded expressions have no side effect, the evaluation order of the others is kept
//  * the location of a folded expression is the location of the constant
//
// The folded tree is valid input for sema, the lowering and the compiler.

#include "ast/nodes.h"
#include "comptime/constant.h"

#include <cstdint>
#include <string>
#include <vector>

namespace lython {

namespace rvm {
struct VM;
}

namespace comptime {

struct FoldOptions {
    // fold the constant expressions (`lython rvm --no-fold` turns it off: the splices of the
    // comptime module are still expanded, they are not an optimization)
    bool constants = true;
    // run the calls of the factories (and the decorators) of the module level bindings at compile
    // time, their values become definitions (reify.h). An optimization: off with `constants`
    bool factories = true;
    // replace comptime.splice(code) by its code (builders.h)
    bool splices = true;
    // the splices expanded in a module at most (a splice making splices)
    int max_expansions = 1000;
    // the nodes of the definitions made for a module level binding at most (a larger value is
    // left to the program: a list of a million items is better computed when it runs)
    std::size_t max_definition_nodes = 20000;
    // resolve the names: the builtins, the Final constants, the pure user functions. Off for
    // the code that runs with globals (and builtins) given when it runs: exec, eval, compile()
    bool names = true;
    // fold the calls of the pure user functions with constant arguments
    bool user_functions = true;
    // fold the uses of the module level `X: Final = <constant>`
    bool final_names = true;

    // the safe points (calls, backward jumps) one evaluation may pass
    int64_t steps = 100000;
    // the safe points of all the evaluations of a module
    int64_t total_steps = 2000000;
    // the largest str / bytes / int / tuple / range the evaluation may make (bytes or items)
    std::size_t max_object_size = 1 << 20;
    // the depth of the python calls of an evaluation
    int max_depth = 200;
    // the largest constants put in the tree. No int above 64 bits: sema types a big int
    // constant as `bigint`, its operators do not accept it yet (the result of 2 ** 100 is left
    // to the program)
    ConstantLimits limits = {4096, 63, 256};
};

struct FoldStats {
    int    folded      = 0;  // expressions replaced by a constant
    int    evaluations = 0;  // evaluations in the VM
    int    failures    = 0;  // evaluations that raised, wrote, exceeded a limit or made a value
                             // without a constant form
    int    functions   = 0;  // pure user functions found
    int    finals      = 0;  // Final constants found
    int    factories   = 0;  // factories found
    int    definitions = 0;  // module level bindings computed at compile time (factories, decorators)
    int    splices     = 0;  // splices expanded
    bool   vm          = false;  // a VM was made
    double seconds     = 0;

    // the splices that could not be expanded (the module does not compile): the message and
    // the node of the splice
    struct Error {
        std::string             message;
        CommonAttributes const* where = nullptr;
    };
    std::vector<Error> errors;

    // code was made by the compile time evaluation: sema checks the module again
    bool generated() const { return definitions > 0 || splices > 0; }
};

// Fold the constant expressions of `mod`. The evaluations run in the comptime VM of `host`
// (VM::comptime_vm, made when first needed and kept for the next modules the host compiles), or
// in a VM of their own without a host
FoldStats fold_module(Module* mod, FoldOptions const& options = FoldOptions(), rvm::VM* host = nullptr);

}  // namespace comptime
}  // namespace lython
