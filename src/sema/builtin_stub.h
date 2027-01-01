#ifndef LYTHON_SEMA_BUILTIN_STUB_HEADER
#define LYTHON_SEMA_BUILTIN_STUB_HEADER

#include "ast/nodes.h"
#include "sema/bindings.h"

namespace lython {

// The builtins declared by src/sema/builtins.pyi: the builtin functions, the methods of the
// builtin types (list, str, int, ...), the exception classes.
//
// The stub is embedded in the binary and analysed once per process, by the first
// SemanticAnalyser of the process, lazily. It costs what analysing an 850 line module costs:
// about 5 ms in an optimized build, 35 ms in an unoptimized -O0 debug build (two thirds
// parsing); every command that runs sema pays it, the register VM included (`lython rvm`
// analyses its modules). Generating C++ from the stub at build time would need an AST
// serializer and a second loader to keep in sync with the parser: speeding up the parser and
// sema helps every module.

// A parameter of a declaration, `type` is nullptr when it is not checked (Any, no annotation)
struct StubParam {
    StringRef    name;
    ArgumentKind kind     = ArgumentKind::Regular;
    TypeExpr*    type     = nullptr;  // *args: T, **kwargs: T: the type of one value
    bool         optional = false;    // has a default
};

// A declaration that can be called: a builtin function, a method, or a user function
struct Signature {
    String           name;  // for the messages: len, list.append, Point.__init__
    Array<StubParam> params;
    TypeExpr*        returns = nullptr;
    Array<StringRef> type_params;  // def f[T], and class C[T] for the methods
    bool             method  = false;  // the first parameter (self, cls) is not passed
    bool             builtin = false;  // builtin style messages ("len expected at most 1 argument")
    // the declaration the signature was made from (a FunctionDef of builtins.pyi, a function of
    // the program): the hover reads its docstring through it, the soundness rules of the module
    // (`f.__defaults__ = ()`) are keyed on it
    FunctionDef* decl = nullptr;
};

using Overloads = Array<Signature>;

// A class of the stub: a builtin type (list, str, int, ...), a protocol, or a regular class
// (object, the exceptions, ...)
struct StubClass {
    String                  name;
    ClassDef*               def = nullptr;
    Array<StringRef>        type_params;  // class list[T]
    Array<String>           bases;
    bool                    protocol = false;
    Dict<String, Overloads> methods;
    Dict<String, TypeExpr*> attributes;
};

// Type parameters and the type they are bound to (nullptr: not bound yet / unknown)
using TypeParams = Array<std::pair<StringRef, TypeExpr*>>;

struct BuiltinStub {
    Module*                  module = nullptr;
    struct SemanticAnalyser* sema   = nullptr;

    // the names the programs see: functions, regular classes and constants
    Array<BindingEntry> exported;

    Dict<String, Overloads>           functions;
    Dict<FunctionDef const*, String>  function_defs;  // the declarations of the functions
    Dict<String, StubClass>           classes;
    Dict<ClassDef const*, String>     class_defs;     // the regular classes
    Dict<FunctionDef const*, Overloads const*> method_defs;  // the methods of the classes
    ClassDef*                         object = nullptr;

    // parse and sema errors of the stub (none expected, see SEMA_Builtin_Stub)
    Array<String> errors;

    StubClass const* find_class(String const& name) const;

    // the overloads of `name` in the class or its bases, nullptr when there is none
    Overloads const* find_method(String const& cls, String const& name) const;
    // the attribute is declared (`type` is nullptr when it is unknown)
    bool find_attribute(String const& cls, String const& name, TypeExpr*& type) const;

    Overloads const* function(Node const* def) const;
    StubClass const* regular_class(Node const* def) const;
};

BuiltinStub const& builtin_stub();

// the content of builtins.pyi (generated: builtins_stub.cpp)
extern char const builtin_stub_source[];

// Replace the type parameters by their binding in `type` (`Any` and unbound parameters
// become unknown: nullptr), `parent` owns the new nodes. Returns `type` when nothing changes
TypeExpr* substitute(TypeExpr* type, TypeParams const& params, Node* parent);

// `int | None`: unions are BinOp(BitOr) of types
bool      is_union(TypeExpr* type);
void      union_members(TypeExpr* type, Array<TypeExpr*>& out);
TypeExpr* make_union(Array<TypeExpr*> const& types, Node* parent);

// Iterable[T], Iterator[T], Sized: the name of the protocol a type refers to, or of the object
// type (range, generator[T], coroutine[T], dict_keys[T], ...); empty otherwise
String protocol_name(TypeExpr* type);
// the classes of the stub whose instances are values sema types by the name of the class
// (range, generator[T], coroutine[T], dict_keys[T], dict_values[T], dict_items[T], ellipsis):
// they are not bound as names, the programs see the values, not the classes
bool is_object_type(String const& name);

// the protocols of the stub (`Iterable`, `Iterator`, `Sized`, `Hashable`)
bool is_protocol_type(String const& name);
// the names of the classes sema does not model (type, super, property, staticmethod,
// classmethod, bytearray, memoryview, slice): they answer every attribute (`__getattr__`)
bool is_open_class(String const& name);
// generator[param], coroutine[param]: a value of an object type of builtins.pyi
TypeExpr* make_object_type(const char* name, TypeExpr* param, Node* parent);
// `Any`: the marker of builtins.pyi, the parameter of an object type whose element is unknown
// (a generator lambda yields values of an unknown type)
TypeExpr* make_any(Node* parent);
// the parameter of Iterable[T] / Iterator[T]
TypeExpr* protocol_param(TypeExpr* type);

// the arrow of a method bound to a receiver whose type binds the class parameters
Arrow* bound_method_arrow(Signature const& sig, TypeParams const& receiver, Node* parent);

// `Iterator[elt]`: the type of the iterators (generators, iter(), map(), ...)
TypeExpr* make_iterator(TypeExpr* elt, Node* parent);

}  // namespace lython

#endif
