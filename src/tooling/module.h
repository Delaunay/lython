#ifndef LYTHON_TOOLING_MODULE_HEADER
#define LYTHON_TOOLING_MODULE_HEADER

//
// The code query library: the modules of a program, their symbol table and their call graph
//
//  * `SourceIndex::load` parses and analyses one file (a `FileBuffer` + a `Lexer` + a `Parser`
//    + a `SemanticAnalyser`, exactly what `ImportLib` does for an imported module);
//  * `SourceIndex::load_imports` walks the `import` / `from ... import` statements and loads the
//    modules they name, the index owns what it parsed (it never takes the modules of the
//    process wide `ImportLib` cache);
//  * `SourceIndex::build` makes the symbol table out of `SemanticAnalyser::bindings`;
//  * `SourceIndex::collect` walks the expressions once and records the uses of the names and
//    the call sites (the edges of the call graph).
//
// The diagnostics of the parser and of sema are collected and **not** reported: a tool answers
// on a file with errors too (`ModuleSource::error` says the index is partial).
//
// The index owns every `Module`, `Lexer`, `FileBuffer` and `SemanticAnalyser` it made and frees
// them in that order (the analysers first: they refer to the nodes). One index per request, never
// a static: `ImportLib::instance()` is a process wide cache with no reset.
//
// See docs/tooling.rst.
//

#include "dtypes.h"
#include "sema/sema.h"

namespace lython {
namespace tooling {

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

    // the enclosing definition of a node ("", "<module>", "C.m", "f"), see `enclosing`
    Dict<Node const*, String> enclosing;
    // the text of the source lines that were read (line number - 1), empty when it could not be
    // read (`line` of a Use)
    Array<String> lines;
};

// how deep load_imports follows the imports (python's own limit is 100)
constexpr int MAX_IMPORT_DEPTH = 100;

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
    // modules they name (a visited set and a depth limit, python's own import depth). A module
    // that cannot be found, that is provided by the runtime (a native module) or that is a
    // relative import is recorded as unresolved, not loaded. True when every import was loaded
    bool load_imports();

    // the symbol table: one Definition per module level binding of every module
    void build();

    // the uses of the names and the call sites, in every module
    void collect();

    // why a name could not be resolved, one note per module ("file: reason")
    Array<String> unresolved_notes() const;

    // the symbol table (build), keyed by "module.name" ("C.m" for a method, "" for the entry
    // module: "f"); the definitions of the builtins are not in it
    Dict<String, Definition> const& symbols() const { return definitions; }
    // the uses, in the order they were found (collect)
    Array<Use> const& uses() const { return uses_; }
    // the edges of the call graph, in the order they were found (collect)
    Array<CallSite> const& calls() const { return calls_; }

    // the modules loaded, in the order they were loaded (the entry file first)
    Array<ModuleSource*> const& modules() const { return modules_; }
    ModuleSource*              entry() const { return modules_.empty() ? nullptr : modules_[0]; }

    // the module of `file` (the path the index loaded it from), nullptr when it was not loaded
    ModuleSource* module_of(String const& file) const;
    // the module the index loaded under the name `name` (the name an import gives), nullptr when
    // it was not loaded
    ModuleSource* module_of_name(String const& name) const;
    // the module a name is bound to: the module of an `import` that resolved, nullptr otherwise
    ModuleSource* module_bound_to(String const& name) const;

    // the diagnostics of the parser and of sema of every module (not reported, see above)
    Array<Diagnostic> const& diagnostics() const { return diagnostics_; }

    // the definitions of `name` (the symbol table and the modules it is bound to by an import),
    // in the order they were found
    Array<Definition> find(String const& name) const;

private:
    // the walk of one module (src/tooling/module.cpp), it records into the index
    friend struct Indexer;
    // the definition `name` has in the module sema bound `receiver` to (an imported module);
    // a free function of the implementation, it reads the table of the index
    friend Definition module_attribute(SourceIndex const& index, StringRef const& receiver,
                                       String const& name);

    // the functions of the class bodies of a module, "C.m" in the symbol table
    void collect_methods(ModuleSource* source, String const& prefix);
    // the class bodies already walked (a class is walked once)
    Dict<ClassDef*, bool> visited;

    // the definition `name` has in the symbol table of `source` (empty when it is not there)
    Definition symbol_of(ModuleSource const* source, String const& name) const;
    // the definitions of a module (the symbol table filtered by `file`)
    Array<Definition> find_in(String const& file) const;

    Array<ModuleSource*> modules_;
    Array<Diagnostic>    diagnostics_;
    Dict<String, Definition> definitions;
    Array<Use>           uses_;
    Array<CallSite>      calls_;
    Array<String>        notes;
};

}  // namespace tooling
}  // namespace lython

#endif