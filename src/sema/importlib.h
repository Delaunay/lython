#pragma once


#include <functional>

#include "dtypes.h"
#include "ast/nodes.h"
#include "utilities/names.h"

namespace lython {

Array<String> python_paths();

StmtNode* find(Array<StmtNode*> const& body, StringRef const& name);

// Where the imports of a module are read.
//
// This is a singleton for convenience but SEMA should be able to take any instance (the register
// VM analyses each module when it compiles it, with its own instance).
//
// A module is looked up in this order:
//
//   1. the modules the embedding added (add_module: the native modules of the VM, a test module)
//   2. the modules already imported under this name
//   3. the source of the host (`read_source`: the modules of the standard library of the register
//      VM, its frozen modules), the file name it gives names the module
//   4. the directories of the import paths (sys.path): `a/b.py`, `a/b/__init__.py`
//
// What none of them finds is a module sema does not read: the embedding says whether it exists
// (runtime_module) and, when it does, the names it binds are unknown.
//
// it will also be the sync point if modules are parser + sema in parallel
class ImportLib 
{
public:
    struct ImportedLib {
        Module* mod = nullptr;
        struct SemanticAnalyser* sema = nullptr;
        // the module was parsed by importfile (add_module's module belongs to its caller)
        bool owns_mod = false;
    };

    ImportLib() = default;
    ImportLib(ImportLib const&) = delete;
    ImportLib& operator=(ImportLib const&) = delete;

    // frees the analysers and the modules it parsed
    ~ImportLib();

    // the module `modulepath`, read from the import paths and analysed
    ImportedLib* importfile(StringRef const& modulepath);

    // the module of `name` inside the package `package`: a relative import (`from .base import x`
    // in pkg.sub reads pkg.base). Null when the module is not found
    ImportedLib* import(StringRef const& name, StringRef const& package);

    static ImportLib* instance();

    void add_to_path(String const& path);

    // true: `path` is a directory of the imports (sys.path). The parser names a module read from
    // one of them after the name the importer gives it, not after its path
    bool is_import_path(String const& path) const;

    // Note: native module still go through SEMA
    // although it is quite a simple pass because native modules
    // should only have Builtin Nodes
    bool add_module(String const& name, Module* module);

    Module* newmodule(String const& name);

    // the source of a module the host provides (the standard library of the register VM: lib/,
    // its frozen modules), an empty code: none. Set by the embedding, after runtime_module
    struct ModuleSource {
        String code;
        String file;  // the name the diagnostics of the module show (its path, `<frozen json>`)
    };
    std::function<ModuleSource(String const&)> read_source;

    // Modules provided by the runtime (the native and frozen modules of the register VM, the
    // modules of its standard library): an import is not a ModuleNotFoundError, the names they
    // bind are unknown to sema unless read_source reads their source.
    // Set by the embedding (sema does not depend on a backend), unset: none
    std::function<bool(String const&)> runtime_module;

    bool is_runtime_module(StringRef const& name) const;

    // a directory of the import paths without __init__.py: a namespace package (PEP 420), its
    // content (the modules of every directory of the same name) is not read
    bool is_namespace_package(StringRef const& name) const;

    // false: the imports are not read from the disk (the modules are bound with unknown
    // content). The register VM analyses each module when it compiles it
    bool read_files = true;

private:

    String lookup_module(StringRef const& module_path, Array<String> const& paths);

    Module* internal_importfile(StringRef const& modulepath, Array<String> const& paths);

    // the module `name`, read from the source read_source gives and analysed under `name`
    ImportedLib* import_source(StringRef const& name, String const& file, String const& code);

    Dict<StringRef, ImportedLib> imported;

    // the directories of the imports (sys.path)
    Array<String> syspaths = python_paths();

    Array<UniquePtr<Module>> modules;
};

}