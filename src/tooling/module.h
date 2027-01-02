#ifndef LYTHON_TOOLING_MODULE_HEADER
#define LYTHON_TOOLING_MODULE_HEADER

//
// The code query library: the modules of a program, their symbol table and their call graph
//
//  * `SourceIndex::load` parses and analyses one file (a `FileBuffer` + a `Lexer` + a `Parser`
//    + a `SemanticAnalyser`, exactly what `ImportLib` does for an imported module);
//  * `SourceIndex::load_imports` walks the `import` / `from ... import` statements and loads the
//    modules they name;
//  * `SourceIndex::build` makes the symbol table out of `SemanticAnalyser::bindings`;
//  * `SourceIndex::collect` walks the expressions once and records the uses of the names and
//    the call sites (the edges of the call graph).
//
// The diagnostics of the parser and of sema are collected and **not** reported: a tool answers
// on a file with errors too (`ModuleSource::error` says the index is partial).
//
// The index owns every `Module`, `Lexer`, `FileBuffer`, `SemanticAnalyser` and `ModuleSource` it
// made and frees them in that order (the analysers first: they refer to the nodes). One index per
// request, never a static: `ImportLib::instance()` is a process wide cache with no reset, and the
// index does not touch it at all -- it has its own import library (one `ImportLib` per index, the
// same way the LSP keeps one), so a module the index loads is never parsed twice and never
// deleted by the cache.
//
// A `Use` or a `Definition` copied out of the index (its `node`, its `bound`, the `ModuleSource*`
// of the module it belongs to) points into the index: it dangles once the index is destroyed.
//
// See docs/tooling.rst.
//

#include <memory>

#include "dtypes.h"
#include "sema/sema.h"

namespace lython {
namespace tooling {

struct SourceIndex;

// how a name is used (`find_references`)
enum class UseKind {
    Read,    // the value is read
    Write,   // the name is bound (an assignment target, a `for` target, a walrus)
    Call,    // the name is the `func` of a call
    Import,  // the alias of an import
};

// what a name is bound to
enum class TargetKind {
    Function,
    Class,
    Method,
    Variable,
    Import,
    Builtin,
    NativeModule,
    Unknown,
};

// the shape of `DiagnosticRange`, without the anchor: the four location attributes of a node
struct Location {
    int lineno         = -1;
    int col_offset     = -1;
    int end_lineno     = -1;
    int end_col_offset = -1;

    // the range of the node (nullptr: an unknown range), the rule of `DiagnosticRange::of`
    static Location of(CommonAttributes const* node);
    static Location of(Node const* node);
};

// one definition site of a name
struct Definition {
    TargetKind kind   = TargetKind::Unknown;
    String     name;    // the name bound
    String     file;    // the file that defines it (the path the lexer was given)
    String     module;  // the module it is defined in ("mymod", "" for the entry file)
    Location   range;   // the range of the definition node
    String     signature;  // "def f(a, b=1)" (the header only), empty for the other kinds
    Node const* node = nullptr;  // the FunctionDef / ClassDef / Name / Module (not owned)
    Module*     bound = nullptr;  // an `import`: the module sema bound the name to (not owned)
    bool        builtin = false;  // declared by builtins.pyi
    bool        native  = false;  // a module of rvm::native_module_names()

    // the definition points at a definition site (a node sema resolved): a name that resolves to
    // nothing keeps its name and its kind, but it points at nothing
    bool resolved() const { return node != nullptr; }

    bool operator==(Definition const& other) const {
        return kind == other.kind && name == other.name && file == other.file && range.lineno == other.range.lineno;
    }
};

// one reference of a name
struct Use {
    UseKind     kind = UseKind::Read;
    String      file;
    String      module;   // the module the use was found in
    Location    range;
    String      enclosing;  // "<module>", "C.m", "f"
    String      line;       // the source line, empty when it could not be read
    Node const* node = nullptr;  // the Name / Attribute / Call node (not owned)
    Definition  target;          // what it resolves to
    bool        resolved = false;
};

// one edge of the call graph
struct CallSite {
    Use        site;         // the Call node as a Use (range, enclosing, line)
    Definition callee;       // resolved, or TargetKind::Unknown
    String     arguments;    // the arguments as written
    bool       variadic = false;  // f(*xs) / f(**kw): the arguments are not all known
    // the name the call was written with when the callee resolves to nothing: `getattr(m, "f")`,
    // a call of a parameter, an attribute the index cannot read. The queries that read the call
    // graph report it (`unresolved`), it is never dropped silently
    String     callee_text;
};

// one parsed and analysed module: the index owns all of it
struct ModuleSource {
    Module*             mod  = nullptr;
    FileBuffer*         buf  = nullptr;
    Lexer*              lex  = nullptr;
    SemanticAnalyser*   sema = nullptr;
    String              file;  // the path the lexer was given
    String              name;  // the module name ("mymod", "" for the entry file)
    bool                error = false;  // parsed with syntax errors: the index is partial
    // the module writes names or attributes sema cannot see (`exec`, `globals`, `vars`,
    // `setattr`, `builtins.x = v`, `from m import *`, ...): sema clears those flags when it leaves
    // the module, so the index keeps the copy the analyser made (`SemanticAnalyser::module_flags`),
    // `unused` reads them (the module of the index is analysed once)
    bool                dynamic_names      = false;
    bool                dynamic_attributes = false;
    // the names the analysis of the module could not resolve (the attributes of an AttributeError,
    // "E-attr-undefined"): `obj.method()` is a call the index cannot resolve, and the queries that
    // read the call graph report it instead of dropping it silently
    Set<String>         unresolved;
    // the analysis of the module left a name it could not resolve: the module binds names the
    // index cannot account for
    bool                unresolved_names = false;
    // the flags sema kept for the module (`SemanticAnalyser::module_flags`): the module writes a
    // name or an attribute the analysis cannot see, so nothing of it is reported as unused
    bool                dynamic_imports = false;

    // the text of the source lines that were read (line number - 1), empty when it could not be
    // read (`line` of a Use)
    Array<String> lines;
    // the whole source, universal newlines applied (the way the lexer reads it): the arguments of
    // a call as written are its source text (see `CallSite::arguments`)
    String text;
};

// how deep load_imports follows the imports (python's own limit is 100)
constexpr int MAX_IMPORT_DEPTH = 100;

// the `Name`s of a module that are not the module level binding of their name (python's LEGB
// rule: a local, a parameter, a comprehension variable, a name of a class body; a `global` name is
// module level), see `Scopes::module_level`
Set<Node const*> local_names(Module* mod);

// the scope the name a `Name` node is bound in, python's LEGB rule: the `Module` itself when the
// name is a module level name (a name no scope of its own binds, and a `global` name), otherwise
// the nearest enclosing function, lambda, comprehension or class body that binds that word (a
// class body is its own scope: it is not seen from the methods of the class it is the body of; a
// scope that declares the name `nonlocal` does not bind it, the function around that does).
// nullptr when the pass read no binding for the name: it is the module level binding of its name.
// This is the scope the highlights of a word follow (`documentHighlight`, src/lsp/symbols.cpp)
Node const* name_scope(Module* mod, Name const* name);

// the scope the name of a `def` / `class` statement is bound in: the `Module`, or the function or
// class body the statement is written in. nullptr when the statement is not a definition of `mod`
Node const* definition_scope(Module* mod, Node const* definition);

// the scope the name `name` of a `global` / `nonlocal` statement is bound in: the `Module` for a
// `global`, the nearest function around the one that declares it that binds the name for a
// `nonlocal`. nullptr when no scope binds it
Node const* declaration_scope(Module* mod, Node const* declaration, StringRef const& name);

// whether the `Name` is the module level binding of its name (python's LEGB rule: a name a scope
// of its own binds -- a local, a parameter, a comprehension variable, a name of a class body -- is
// not it, and a `global` name is), see `Scopes::module_level`
bool is_module_level_name(Module* mod, Name const* name);

// the modules of a program, the symbol table built from them, the uses and the call sites
struct SourceIndex {
    SourceIndex();
    SourceIndex(SourceIndex const&) = delete;
    SourceIndex& operator=(SourceIndex const&) = delete;
    ~SourceIndex();

    // parse and analyse `file`, the module is named `name` ("" for the entry file). The file must
    // exist (a FileError is thrown otherwise); the diagnostics of the parser and of sema are
    // collected, not reported. Returns nullptr when the module could not be parsed
    ModuleSource* load(String file, String name = "");

    // walk the `import` / `from ... import` statements of every module loaded so far and load the
    // modules they name, the way ImportLib looks them up (the directory of the entry file first,
    // then the import paths). A module that cannot be found, that is provided by the runtime (a
    // native module) or that is a relative import is recorded as unresolved, not loaded. True
    // when every import was loaded. The notes are the same however many times it is called: the
    // modules already loaded are not walked again
    bool load_imports();

    // the symbol table: one Definition per module level binding of every module. The table is
    // keyed by "module.name" ("C.m" for a method, "f" for the entry module), so two modules that
    // define the same name keep both definitions. Calling it twice rebuilds the same table
    void build();

    // the uses of the names and the call sites, in every module
    void collect();

    // why a name could not be resolved, one note per module ("file: reason")
    Array<String> unresolved_notes() const;

    // the symbol table (build), keyed by "module.name" ("C.m" for a method, "f" for the entry
    // module); the definitions of the builtins are not in it
    Dict<String, Definition> const& symbols() const { return definitions; }
    // the uses, in the order they were found (collect)
    Array<Use> const& uses() const { return uses_; }
    // the edges of the call graph, in the order they were found (collect)
    Array<CallSite> const& calls() const { return calls_; }
    // the qualified name of the scope `node` is in ("C.m", "f", "<module>"), empty when the walk
    // did not record one. A nested definition has no key of its own in the symbol table: its
    // scope is the one that holds it, so the callers and the callees group on it
    String scope_key_of(Node const* node) const {
        auto entry = scope_of_node.find(node);
        return entry == scope_of_node.end() ? String() : entry->second;
    }
    // the call sites the index could not resolve: the calls of a name that resolves to nothing
    // (`obj.method()`, `getattr(m, "f")()`), the calls of a parameter (`apply(fn, x)`). They are
    // notes of every query that reads the call graph, they are never dropped silently
    Array<CallSite> const& unresolved_calls() const { return unresolved_calls_; }

    // the modules loaded, in the order they were loaded (the entry file first)
    Array<ModuleSource*> const& modules() const { return modules_; }
    ModuleSource*              entry() const { return modules_.empty() ? nullptr : modules_[0]; }

    // the module of `file` (the path the index loaded it from), nullptr when it was not loaded
    ModuleSource* module_of(String const& file) const;
    // the module the index loaded under the name `name` (the name an import gives), nullptr when
    // it was not loaded
    ModuleSource* module_of_name(String const& name) const;
    // the module a name is bound to, looked up in the module of `from` ("" for the entry module):
    // the module of an `import` that resolved, nullptr otherwise
    ModuleSource* module_bound_to(String const& name, String const& from = "") const;

    // the import paths the modules are looked up in: the ones of the index's own import library
    // (the PYTHONPATH of the process and what `add_to_path` added), not the ones of the cache
    Array<String> import_paths() const { return imports_->paths(); }

    // the import library of the index: the modules it reads are the modules of the index, the
    // process wide cache is never touched. An embedding that confines its reads (the MCP server,
    // the LSP) sets its `runtime_module` hook on it and gives it its own paths
    ImportLib& imports() const { return *imports_; }

    // the directories the modules of the index are confined to (`ImportLib::confined_to`, set by
    // the embedding): a module the lookup found outside them is not read, and the import is a
    // ModuleNotFoundError of the analysis of the module that imports it
    Array<std::string> const& confined_roots() const { return imports_->confined_to; }

    // the diagnostics of the parser and of sema of every module (not reported, see above)
    Array<Diagnostic> const& diagnostics() const { return diagnostics_; }

    // the definitions of `name`: the definitions of that name in the symbol table, in the order
    // they were found (the entry module first)
    Array<Definition> find(String const& name) const;

    // the definition of the module level name `name` of the module `source` ("C.m" for a method,
    // the bare name of a module level binding), empty when it is not there: the queries read it
    // (the alias of a call, the names of `__all__`)
    Definition symbol_of(ModuleSource const* source, String const& name) const;
    // the definition `name` has in the module `from` binds the name `receiver` to (`mod.k`): the
    // table of the module the index loaded itself, `node` set only when the name is found
    Definition module_attribute(String const& from, String const& receiver, String const& name) const;

private:
    // the walk of one module (src/tooling/module.cpp), it records into the index
    friend struct Indexer;

    // the key of the symbol table of the definition `node` ("C.m", "f"), empty when the node is
    // not a definition of the table (built in build(), read by the walk of collect())
    String symbol_key_of(Node const* node) const {
        auto entry = key_of_node.find(node);
        return entry == key_of_node.end() ? String() : entry->second;
    }
    // the names an assignment target binds: a Name, every element of a tuple / list, the value of
    // a starred target (the symbol table binds all of them)
    static void bound_names(ExprNode* target, Array<Node const*>& out);
    // the functions of the class bodies of `body`, "C.m" / "Outer.Inner.m" in the symbol table
    void collect_methods(ModuleSource* source, Array<StmtNode*> const& body, String const& prefix);

    Array<ModuleSource*> modules_;
    Array<Diagnostic>    diagnostics_;
    // the symbol table, keyed by "module.name"
    Dict<String, Definition> definitions;
    // the same table the other way round: the definition node -> its key. `build()` makes it,
    // `collect()` reads it (the walk looks a method up by its node, once per method call)
    Dict<Node const*, String> key_of_node;
    // the scope node -> the qualified name of the scope it is in ("C.m", "f", "<module>"): the
    // walk records it (collect()), the queries read it. A nested definition has no key of its own
    // in the symbol table: its scope is the one that holds it, so the callers and the callees
    // group on it
    Dict<Node const*, String> scope_of_node;
    Array<Use>           uses_;
    Array<CallSite>      calls_;
    // the calls the walk could not resolve to a definition (collect)
    Array<CallSite>      unresolved_calls_;
    Array<String>        notes;
    // the notes recorded by load_imports, so a second call does not record them twice
    Array<String> import_notes;

    // the import library of the index: the modules it parsed are the modules of the index, the
    // cache never frees them (the index owns them) and never parses a second copy
    std::unique_ptr<ImportLib> imports_;
};

}  // namespace tooling
}  // namespace lython

#endif