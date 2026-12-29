#pragma once

// The values made at compile time turned back into code (docs/comptime.rst, "Compile time
// factories")
//
// A factory runs in the compile time VM and returns a function or a class. The value becomes the
// definition that makes it again when the program runs:
//
//      a function      its `def` (the source of the def / lambda that made it, found by the
//                      qualname and the first line of its code), the values it captured
//                      substituted for the free variables, its defaults and annotations as
//                      expressions of their values
//      a class         a `class` statement: its bases, the entries of its namespace in their
//                      order (the functions as nested defs, staticmethod / classmethod as
//                      decorators, the other values as assignments), its annotations, its doc
//      list, dict, set displays of their items
//      a constant      its constant (constant.h)
//      a builtin       its name (len, int, ...), when the module does not rebind it
//      a pure function its name (the module level def it is)
//
// The definitions a value needs (a function captured by another, a list captured by a method)
// are module level statements with hidden names (_ct_<name>) put before it, each made once: two
// references to the same object are the same name (identity is kept). The names python shows
// (__name__, __qualname__ of the functions and classes, __doc__, __module__, the function
// attributes) are assigned after the definition when they differ from what it makes.

#include "ast/nodes.h"
#include "comptime/constant.h"
#include "comptime/purity.h"
#include "rvm/coverage.h"
#include "rvm/value.h"

#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace lython {

namespace rvm {
struct VM;
}

namespace comptime {

// The functions and lambdas of a module by (qualname, first line): the code the compiler makes
// for them carries the same pair (Proto::qualname, Proto::firstlineno). The classes by qualname
struct SourceIndex {
    struct Entry {
        Node* node = nullptr;  // FunctionDef or Lambda, nullptr: two of them have the same key
        // nested in a function: its annotations may read the locals of the function (their source
        // does not make the same value at module level)
        bool in_function = false;
    };
    std::map<std::pair<std::string, int>, Entry> defs;
    struct ClassEntry {
        ClassDef* node        = nullptr;  // nullptr: two classes have the same qualname
        bool      in_function = false;
    };
    std::map<std::string, ClassEntry> classes;

    // index the definitions of a module body
    void add(Array<StmtNode*>& body);

    Entry const*      find(std::string const& qualname, int line) const;
    ClassEntry const* find_class(std::string const& qualname) const;
};

struct Reifier {
    rvm::VM&                    vm;
    Node*                       owner;    // owns the nodes made
    ModuleNames const&          names;    // the builtins not rebound
    SourceIndex const&          sources;
    rvm::Dict*                  globals;  // the namespace of the compile time evaluations
    // the names of `globals` that are the same value in the program (the pure functions)
    std::function<bool(NameId)> module_name;
    // the names used by the module and the hidden names made: a hidden name is none of them
    std::unordered_set<NameId>& taken;
    CommonAttributes const*     where;    // the location of the nodes made
    ConstantLimits              limits;

    // the module level statements the definitions need, in order (before the definition)
    Array<StmtNode*>* prelude = nullptr;
    // why the last conversion failed
    std::string       reason;

    Reifier(rvm::VM&                    vm,
            Node*                       owner,
            ModuleNames const&          names,
            SourceIndex const&          sources,
            rvm::Dict*                  globals,
            std::function<bool(NameId)> module_name,
            std::unordered_set<NameId>& taken,
            CommonAttributes const*     where);

    // The statements binding `name` to `value` (appended to `body`, after the definitions they
    // need in the prelude). `stable`: the name keeps the value for good (bound once by the
    // module), the code made may refer to the value by it
    bool define(StringRef const& name, rvm::TValue value, Array<StmtNode*>& body, bool stable);

    // An expression making `value` (or the name of its definition, made in the prelude).
    // `deferred`: the expression is evaluated after the definitions being made are done (in the
    // body of a function), it may refer to them
    // `hint`: the name of the hidden definition when one is made (a free variable)
    ExprNode* expression(rvm::TValue value, bool deferred, std::string const& hint = std::string());

    // a hidden module level name (_ct_<base>) used nowhere else
    StringRef fresh_name(std::string const& base);

    // the nodes made by the conversion
    // the nodes made so far
    std::size_t made_nodes = 0;
    // a conversion making more nodes is dropped as soon as it does
    std::size_t max_nodes = std::size_t(-1);

    template <typename T>
    T* make() {
        T* node = owner->new_object<T>();
        locate(node);
        made_nodes += 1;
        return node;
    }
    Name*     name_load(StringRef const& id);
    Name*     name_store(StringRef const& id);
    Constant* str_constant(std::string const& value);
    Assign*   assign(ExprNode* target, ExprNode* value);
    void      locate(CommonAttributes* node);

    private:
    struct Made {
        StringRef name;
        bool      done = false;
    };
    std::unordered_map<rvm::GCObject*, Made> made;
    std::unordered_map<std::string, int>     suffixes;  // fresh_name: the last one used of a base

    bool through_func = false;  // fixups of a static or class method go through __func__

    bool fail(std::string const& why);
    bool function_def(rvm::Closure* fn, StringRef const& name, rvm::Class* in_class, StringRef const& class_name,
                      Array<StmtNode*>& body, Array<Decorator> decorators = {});
    bool class_def(rvm::Class* cls, StringRef const& name, Array<StmtNode*>& body);
    ExprNode* builtin_name(rvm::TValue value);
    ExprNode* module_value_name(rvm::TValue value);
    bool      fixup(StringRef const& owner_name, const char* attr, ExprNode* value, Array<StmtNode*>& body);
};

}  // namespace comptime
}  // namespace lython
