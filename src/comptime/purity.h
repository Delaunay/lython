#pragma once

// What the compile time evaluation may compute (see docs/comptime.rst)
//
// An expression is pure when evaluating it has no effect but its value (or its exception) and
// its value only depends on the program text. The folding (fold.h) evaluates the pure
// expressions whose leaves are constants:
//
//  * the operators on the builtin values (the operands are values of builtin types: no user
//    __dunder__ method can run)
//  * the pure builtins (is_pure_builtin), when the module does not rebind their name
//  * the attributes and methods of the builtin values (is_pure_attribute)
//  * the module level `X: Final = <constant>` (ModuleNames::final_name)
//  * the calls of the pure user functions (FunctionPurity)

#include "ast/nodes.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace lython {
namespace comptime {

std::string to_std(StringRef const& ref);

// the names are compared by their StringRef (the strings are interned)
using NameId = std::size_t;
inline NameId name_id(StringRef const& ref) { return ref.__id__(); }
NameId        name_id(std::string const& name);
std::unordered_set<NameId> name_set(std::initializer_list<const char*> names);

// The bindings of a module, every scope included
struct ModuleNames {
    // how many times a name is bound in the module, in any scope: assignments, deletions, for
    // targets, defs, classes, imports, parameters, except ... as, match captures, := ... A
    // global / nonlocal declaration counts twice (the name can be rebound from anywhere)
    std::unordered_map<NameId, int> bindings;
    // names whose attributes are assigned or deleted somewhere (f.__defaults__ = ...)
    std::unordered_set<NameId> mutated;
    // the module can change its globals or the builtins in a way the analysis does not see:
    // globals(), vars(), locals(), exec, eval, __builtins__, __import__, import builtins,
    // from m import *. Then no name is resolved at compile time
    bool dynamic = false;

    void analyse(Module* mod);

    int count(NameId name) const {
        auto it = bindings.find(name);
        return it == bindings.end() ? 0 : it->second;
    }
    // `name` is the builtin wherever the module uses it
    bool is_builtin(NameId name) const { return !dynamic && count(name) == 0; }
    // `name` is bound once and its attributes are never set
    bool bound_once(NameId name) const { return !dynamic && count(name) == 1 && mutated.count(name) == 0; }

    int  count(std::string const& name) const { return count(name_id(name)); }
    bool is_builtin(std::string const& name) const { return is_builtin(name_id(name)); }
    bool bound_once(std::string const& name) const { return bound_once(name_id(name)); }
};

// the builtins whose calls (and values) are pure when their arguments are builtin values
// (len, abs, min, max, int, str, tuple, sorted, isinstance, ...)
bool is_pure_builtin(NameId name);
bool is_pure_builtin(std::string const& name);

// the attributes the folding reads on builtin values: the methods and the data attributes of
// the builtin types (str.upper, int.bit_length, complex.real, ...), never a `_` name
bool is_pure_attribute(StringRef const& name);

// `annotation` is typing.Final (Final, Final[T], typing.Final, typing.Final[T])
bool is_final_annotation(ExprNode const* annotation);

// A user function the folding may call: a module level `def` without decorators, not async,
// not a generator, bound once (ModuleNames::bound_once), with constant default values, whose
// body only computes: assignments of its local variables (and of the items of the values they
// hold), if / while / for / break / continue / return / assert / raise, the pure operations;
// the names it reads are its locals, the pure builtins, and the globals `global_ok` accepts
// (the Final constants and the pure functions defined before it, itself). No try / with (an
// exception of the evaluation limits must not be caught), no nested function, class, lambda,
// global, nonlocal, import, del, yield, await.
struct FunctionPurity {
    // why the function is not pure (empty when it is)
    static std::string
    check(FunctionDef* def, ModuleNames const& names, std::function<bool(NameId)> const& global_ok);
};

// A compile time factory (docs/comptime.rst, "Compile time factories"): a module level `def`
// whose calls make functions and classes. Its own body (what runs when it is called) follows the
// rules of FunctionPurity, plus: it defines nested functions, lambdas and classes, sets the
// attributes and items of any value, uses try / except, reads the attributes starting with `_`,
// calls the builtins of is_factory_builtin (setattr, getattr, staticmethod, property, ...).
// The nested functions run when they are called (at compile time when the factory or the code
// folded calls them, else when the program runs): they may read anything but the names of
// is_denied_name. Nowhere a global / nonlocal statement (the values captured by the functions
// made must not change after the call), never async nor a generator.
//
// What the evaluation does to the values the compile time VM shares between evaluations (the
// pure functions given as arguments) is checked after it (fold.cpp, Snapshot): the analysis
// only keeps out the code whose result would depend on more than the program text.
struct FactoryPurity {
    static std::string
    check(FunctionDef* def, ModuleNames const& names, std::function<bool(NameId)> const& global_ok);
};

// A module level def / class whose decorators run at compile time: its code (the body of a class,
// the functions of the definition when the decorators call them) may read anything but the names
// of is_denied_name, it has no global / nonlocal statement
struct DefinitionPurity {
    static std::string check(StmtNode* def, ModuleNames const& names);
};

// the builtins a factory calls besides the pure ones: setattr, getattr, hasattr, delattr,
// staticmethod, classmethod, property, super
bool is_factory_builtin(NameId name);

// the names whose value depends on more than the program text, or that reach the namespaces of
// the compile time VM: id, hash, globals, vars, locals, exec, eval, compile, __import__, input,
// open, breakpoint. A factory never uses them, even in the functions it makes
bool is_denied_name(NameId name);

// the attributes reaching the namespaces or the frames of the compile time VM, or naming its
// module (__globals__, __code__, __module__, f_locals, ...): a factory never reads them
bool is_denied_attribute(NameId name);

}  // namespace comptime
}  // namespace lython
