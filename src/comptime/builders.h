#pragma once

// The `comptime` module: builders of code for the compile time evaluation (docs/comptime.rst,
// "Code builders")
//
//      import comptime as ct
//
//      def getter(field):
//          return ct.FunctionDef("get_" + field, ["self"],
//                                [ct.Return(ct.Attribute(ct.Name("self"), field))])
//
//      class Point:
//          ct.splice([getter("x"), getter("y")])
//
// The node classes (Name, Call, BinOp, FunctionDef, ClassDef, ...) make plain objects holding
// their fields; `splice(code)` is replaced by the code when the module is compiled: in a body
// (an expression statement) by the statements, elsewhere by the expression. Its argument is
// computed by the compile time VM, splice() itself never runs (it raises a RuntimeError when it
// is called).

#include "ast/nodes.h"
#include "rvm/coverage.h"
#include "rvm/value.h"

#include <string>

namespace lython {

namespace rvm {
struct VM;
}

namespace comptime {

struct Reifier;

// the native module (registered as __native_module_comptime)
rvm::TValue module_comptime(rvm::VM& vm, rvm::TValue self, rvm::CallArgs const& args);

// the builder object `value` as code. The values that are not builders are constants (or the
// definitions of their values made by `reifier`, a function made at compile time for example)
struct FromBuilder {
    rvm::VM&    vm;
    Reifier&    reifier;
    std::string reason;  // why the conversion failed
    int         depth = 0;

    FromBuilder(rvm::VM& vm, Reifier& reifier): vm(vm), reifier(reifier) {}

    // an expression, nullptr when `value` is not one
    ExprNode* expr(rvm::TValue value);
    // the statements of `value` (a statement, an expression, a list of them) appended to `out`
    bool stmts(rvm::TValue value, Array<StmtNode*>& out);

    private:
    bool         fail(std::string const& why);
    rvm::TValue  field(rvm::TValue node, const char* name);
    std::string  kind(rvm::TValue value);
    bool         identifier(rvm::TValue value, std::string const& what, StringRef& out);
    bool         body(rvm::TValue value, Array<StmtNode*>& out);
    bool         arguments(rvm::TValue names, rvm::TValue defaults, Arguments& out);
    StmtNode*    stmt(rvm::TValue value);
    ExprNode*    target(rvm::TValue value);
};

// the kind of the builder `value` (Name, Call, ...), empty when it is not one
std::string builder_kind(rvm::VM& vm, rvm::TValue value);

}  // namespace comptime
}  // namespace lython
