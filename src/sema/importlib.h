#pragma once


#include <memory>
#include <mutex>

#include <functional>

#include "dtypes.h"
#include "ast/nodes.h"
#include "utilities/names.h"

namespace lython {

Array<String> python_paths();

StmtNode* find(Array<StmtNode*> const& body, StringRef const& name);

// Manages the imported modules: it looks them up, parses them and caches the result.
//
// One instance per analysis is enough (the register VM makes one for every module it compiles,
// it never reads files); ImportLib::instance() is a process wide cache shared by the analyses
// that do not bring their own (lython lint, the wasm API, the tree evaluator). The cache is
// guarded by a mutex: two threads analysing at the same time do not share a module.
//
// The builtin types and the declarations of builtins.pyi are shared by every analysis (they are
// read only, see GCObject::shared): every module this cache publishes is shared too, so the types
// an analysis makes from its nodes belong to that analysis, never to the AST of the module read.
class ImportLib 
{
public:
    struct ImportedLib {
        Module* mod = nullptr;
        std::unique_ptr<struct SemanticAnalyser> sema;
        // the module was parsed by importfile (the cache owns its AST and frees it, see
        // ~ImportLib); a module of add_module or newmodule belongs to its caller
        bool owns_mod = false;
        // sema ran on mod and the cache holds its analyser (a module the cache did not analyse
        // has no analyser: its names are unknown)
        bool analysed = false;
    };

    ImportLib();
    ImportLib(ImportLib const&) = delete;
    ImportLib& operator=(ImportLib const&) = delete;
    ImportLib(ImportLib&&) = delete;
    ImportLib& operator=(ImportLib&&) = delete;

    // frees the analysers and the modules it parsed (the modules of add_module / newmodule stay
    // owned by their caller)
    ~ImportLib();

    // drops a published module: the analyser of the cache is freed with it, and so is the AST
    // when the cache parsed it (owns_mod, the cache owns it: ~ImportLib frees those). A module a
    // caller published - a native module of the VM, the module of a test - is not freed here, it
    // stays owned by its builder. The modules that read it keep their types: the module was shared
    // when it was published, so the objects sema made for them from its nodes are owned by them
    // (GCObject::new_object), not by the AST that goes away here
    bool remove_module(StringRef const& name);

    ImportedLib* importfile(StringRef const& modulepath);

    static ImportLib* instance();

    void add_to_path(String const& path);

    // Note: native module still go through SEMA
    // although it is quite a simple pass because native modules
    // should only have Builtin Nodes
    bool add_module(String const& name, Module* module);

    Module* newmodule(String const& name);

    // Modules provided by the runtime without a source sema can read (the native and frozen
    // modules of the register VM): an import binds them as modules of unknown content.
    // Set by the embedding (sema does not depend on a backend), unset: none
    std::function<bool(String const&)> runtime_module;

    bool is_runtime_module(StringRef const& name) const;

    // a directory of the import paths without __init__.py: a namespace package (PEP 420), its
    // content (the modules of every directory of the same name) is not read
    bool is_namespace_package(StringRef const& name) const;

    // true: the cache holds an analysed module for this path (importfile parses it otherwise)
    bool is_imported(StringRef const& modulepath) const;

    // the paths the modules are looked up in (the PYTHONPATH of the process and add_to_path)
    Array<String> paths() const;

    // false: the imports are not read from the disk (the modules are bound with unknown
    // content). The register VM analyses each module when it compiles it
    bool read_files = true;

private:

    String lookup_module(StringRef const& module_path, Array<String> const& paths);

    Module* internal_importfile(StringRef const& modulepath, Array<String> const& paths);

    // the mutex must be held: the entry of a module that was parsed and analysed (nullptr)
    ImportedLib* published_import(StringRef const& modulepath) const;

    // guards the cache and the paths (the parsing and the sema run without it)
    mutable std::recursive_mutex mutex;

    Dict<StringRef, ImportedLib> imported;

    Array<String> syspaths;

    Array<UniquePtr<Module>> modules;
};

}