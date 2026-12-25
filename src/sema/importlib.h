#pragma once


#include <functional>

#include "dtypes.h"
#include "ast/nodes.h"
#include "utilities/names.h"

namespace lython {

Array<String> python_paths();

StmtNode* find(Array<StmtNode*> const& body, StringRef const& name);

// Unique instance managing all the imported module
// Currently it only lookup modules and cache the parsing
//
// This is a singleton for convenience but SEMA should be able to take any instance
// maybe this should become the owner of all the modules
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

    // false: the imports are not read from the disk (the modules are bound with unknown
    // content). The register VM analyses each module when it compiles it
    bool read_files = true;

private:

    String lookup_module(StringRef const& module_path, Array<String> const& paths);

    Module* internal_importfile(StringRef const& modulepath, Array<String> const& paths);

    Dict<StringRef, ImportedLib> imported;

    Array<String> syspaths = python_paths();

    Array<UniquePtr<Module>> modules;
};

}