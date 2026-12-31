#ifndef LYTHON_SEMA_BUILTIN_STUB_HEADER
#define LYTHON_SEMA_BUILTIN_STUB_HEADER

#include "ast/nodes.h"
#include "sema/bindings.h"

#include <atomic>
#include <deque>
#include <mutex>

namespace lython {

// The builtins declared by src/sema/builtins.pyi: the builtin functions, the methods of the
// builtin types (list, str, int, ...), the exception classes.
//
// The stub is embedded in the binary and loaded once per process, by the first SemanticAnalyser of
// the process. Loading parses the whole stub (its module, its top level functions, its constants
// and the declaration table of its classes) and analyses `object` (every class of every program
// inherits its attributes); the other classes are analysed by the first lookup of them (`ensure`,
// `find_class`, `find_method`, ...), so a program that only prints 1 never analyses `dict` or
// `complex`. A class is analysed at most once per process, whatever thread asks for it first
// (`mutex`); after that its declarations are read only.
//
// Parsing the stub is the part that stays in every process; generating C++ from the stub at build
// time would need an AST serializer and a second loader to keep in sync with the parser: speeding
// up the parser and sema helps every module.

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
    // the declaration the signature was made from (a FunctionDef of builtins.pyi): the hover
    // reads its docstring through it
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
    // the declarations below are analysed (BuiltinStub::ensure): false until the first lookup of
    // the class, true from then on (they are read only after that)
    // `ready` is read without the lock of the stub (find_class, ensure) and written under it:
    // published with a release, read with an acquire, so a thread that sees it true also sees the
    // declarations that were made before it was (the analyser of the stub is shared by every
    // analysis of the process)
    std::atomic<bool>       ready{false};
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
    // every class of the stub, by name. The entries are made when the stub is parsed and their
    // declarations (`methods`, `attributes`, the type of the methods) when they are first looked
    // up (`ready`): a program that only prints 1 never analyses `dict`. The entries are never
    // moved and never deleted, so the pointers handed out stay valid while another class is
    // analysed.
    Dict<String, StubClass*>          classes;
    Dict<ClassDef const*, String>     class_defs;     // the regular classes
    // the declarations of the classes of the stub: they never move, so the pointers `classes`
    // and `method_defs` hand out stay valid while another class is analysed (a std::vector would
    // move them, a std::deque never does). The stub lives as long as the process and frees them
    // when it goes (the entries are not GC objects, the sanitizers would report them as leaks)
    std::deque<std::unique_ptr<StubClass>> storage;
    // the overloads of the methods of the classes: the keys are made when the stub is parsed, the
    // values when the class is analysed (BuiltinStub::ensure). A reader without the lock sees
    // either the key or the value, never a table being rehashed (overloads_of)
    Dict<FunctionDef const*, Overloads const*> method_defs;
    ClassDef*                         object = nullptr;

    // parse and sema errors of the stub (none expected, see SEMA_Builtin_Stub)
    Array<String> errors;

    // the analyser the declarations are made with: it lives as long as the stub, the analysers of
    // the programs are freed with their module
    SemanticAnalyser* stub_sema = nullptr;

    // the module the declarations of the classes are made under: a class is analysed by the first
    // lookup of it (ensure), which can run while a module of a program is being analysed, and the
    // nodes of the class then belong to the stub, not to that module (they are read by every
    // analysis of the process, and the module is freed with its analysis)
    Module* stub_owner = nullptr;

    // the classes analysed so far: a counter for the tests (SEMA_Builtin_Stub), the lock is held
    // around it
    mutable std::atomic<int> analysed = 0;

    // the classes analysed so far, by name: the errors of their declarations are collected here
    // (they are made by the first lookup of the class, after the stub reported its own)
    Dict<String, bool> analysed_names;

    // the declarations of a class are analysed by the first lookup of it, by any thread: the
    // analyser of the stub is shared by every analysis of the process
    mutable std::recursive_mutex mutex;

    StubClass const* find_class(String const& name) const;

    // the overloads of `name` in the class or its bases, nullptr when there is none
    Overloads const* find_method(String const& cls, String const& name) const;
    // the attribute is declared (`type` is nullptr when it is unknown)
    bool find_attribute(String const& cls, String const& name, TypeExpr*& type) const;

    Overloads const* function(Node const* def) const;
    StubClass const* regular_class(Node const* def) const;

    // the class `name` is analysed (once, by the first lookup of it) and its entry returned: the
    // sema-built state of a class of the stub (its attributes, the type of its methods) is only
    // there once the class was analysed. The entries of `classes` are made at parse time, so the
    // pointer handed out before and after a call is the same.
    StubClass const* ensure(String const& name) const;
    StubClass const* ensure(ClassDef const* def) const;
    StubClass const* ensure(StubClass const* entry) const;
    // the overloads of the method `def` declares (a method of a class of the stub), nullptr when
    // `def` is not a declaration of the stub
    Overloads const* overloads_of(FunctionDef const* def) const;
    // the same, the class of the stub `def` declares is analysed when it is not yet
    Overloads const* overloads_of(FunctionDef const* def);
};

BuiltinStub const& builtin_stub();
// the errors of the declarations of the classes analysed so far (the declarations of a class are
// made by the first lookup of it, by the analyser of the stub): none expected, see SEMA_Builtin_Stub
Array<String> stub_errors();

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
// the parameter of Iterable[T] / Iterator[T]
TypeExpr* protocol_param(TypeExpr* type);

// the arrow of a method bound to a receiver whose type binds the class parameters
Arrow* bound_method_arrow(Signature const& sig, TypeParams const& receiver, Node* parent);

// `Iterator[elt]`: the type of the iterators (generators, iter(), map(), ...)
TypeExpr* make_iterator(TypeExpr* elt, Node* parent);

}  // namespace lython

#endif
