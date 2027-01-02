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

// Where the imports of a module are read: it looks them up, parses them and caches the result.
//
// One instance per analysis is enough (the register VM makes one for every module it compiles,
// it never reads files); ImportLib::instance() is a process wide cache shared by the analyses
// that do not bring their own (lython lint, the wasm API, the tree evaluator). The cache is
// guarded by a mutex: two threads analysing at the same time do not share a module.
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
        // the file the module was read from, empty for a module the host provides without a file
        // and for one that was added by add_module. Recorded when the module is read, so that the
        // file is not looked up again: the paths may have changed since (the language server
        // answers the definition of an imported name from that file, ImportLib::module_file)
        std::string file;
        // the module is being imported right now: an import of it, from inside its own source or
        // from a cycle (lib/ has cycles), binds its names as unknown instead of reading it again
        bool in_progress = false;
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

    // the module `modulepath`, read from the source of the host or the import paths and analysed.
    // A module being imported (a cycle) gives an entry without a module: its names are unknown
    ImportedLib* importfile(StringRef const& modulepath);

    static ImportLib* instance();

    void add_to_path(String const& path);

    // the path is not looked up in any more. The modules already read from it stay in the cache
    // (a module that was imported is not read again), so an embedding that gives the cache an
    // extra import path for one analysis and drops it after (`lython mcp --path` of a server that
    // serves several roots) does not leave the path of the analysis before it in the paths of the
    // one after it
    void remove_path(String const& path);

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

    // true: the cache holds an analysed module for this path (importfile parses it otherwise)
    bool is_imported(StringRef const& modulepath) const;

    // the paths the modules are looked up in (the PYTHONPATH of the process and add_to_path)
    Array<String> paths() const;

    // the directories the imports are confined to (see `confined_to`): the root an embedding gives
    // the cache and the extra import paths it adds beside it. `add_to_path` adds one, so an
    // embedding that confines its reads (the MCP server) is confined to every path it gives the
    // cache and no further
    Array<std::string> const& confined_roots() const { return confined_to; }

    // false: the working directory of the process is not searched (lookup_module looks the module
    // up in `paths` and nowhere else). An embedding that confines its reads to a directory sets it
    // on its own cache: a module looked up in the directory the process happens to run in would
    // answer a file its caller was never allowed to read. True by default, the python rule
    bool search_cwd = true;

    // the directories the imports are confined to. Empty (the python rule): every file the import
    // paths hold may be read. Set by an embedding that confines its reads to a root (the MCP
    // server): a module the lookup found is read only when its canonical path -- the links of the
    // file and of every directory it sits in resolved -- sits under one of these directories, so a
    // symbolic link inside the root that points out of it answers nothing outside the root. The
    // directories are compared after `weakly_canonical` too, so a root reached through a link is
    // the one the modules are looked up in.
    //
    // A module is read when it sits under ANY of them, not under all: the extra import paths of the
    // embedding are directories outside the root it confines its reads to (`lython mcp --path`),
    // and a module the embedding gave as an import path is one it may be read
    Array<std::string> confined_to;

    // the file `modulepath` was read from, empty when the cache did not read it from a file (a
    // module of the runtime, a module that was not found, a module that was added). The file is
    // the one recorded when the module was read (ImportedLib::file), so the paths of the cache do
    // not have to hold it any more. The AST of a module the cache parsed is owned by the cache, so
    // its ranges are about that file and not about the source of the client that imported it (the
    // language server answers the definition of an imported name from that file)
    std::string module_file(StringRef const& modulepath);

    // the file `modulepath` was read from when the cache read it from a file, empty otherwise:
    // the recorded path only, the import paths are not searched again (module_file answers the
    // recorded file too, so the two agree; the recorded one is the one the paths held when the
    // module was read, and the paths grow with every analysis that adds one)
    std::string recorded_file(StringRef const& modulepath) const;

    // false: the imports are not read from the disk (the modules are bound with unknown
    // content). The register VM analyses each module when it compiles it
    bool read_files = true;

    // the source of the modules the host provides (read_source): the modules of the standard
    // library of the register VM, its frozen modules. Read with read_files: the source of a
    // module the host gives is not a file of the import paths, it is what the VM runs
    bool read_host_source = true;

private:

    // whether the cache may read the module the lookup found (see `confined_to`)
    bool allows_file(String const& path) const;
    // whether the cache may answer the directory as a namespace package (the same rule)
    bool allows_directory(String const& path) const;

    String lookup_module(StringRef const& module_path, Array<String> const& paths);

    // the module is parsed here and `filepath` (the file it was read from, the result of
    // lookup_module) is recorded with it: internal_importfile and importfile
    Module* internal_importfile(StringRef const& modulepath, Array<String> const& paths,
                                String& filepath);

    // the mutex must be held: the entry of a module that was parsed and analysed (nullptr)
    ImportedLib* published_import(StringRef const& modulepath) const;

    // guards the cache and the paths (the parsing and the sema run without it)
    mutable std::recursive_mutex mutex;

    // keyed by the name of the module: the names of the modules of the standard library come from
    // the source the host gives (rvm::module_source) and from the paths, and the same module read
    // under two names is one module (python: sys.modules is keyed by the name of the import)
    Dict<String, ImportedLib> imported;

    // what importfile gives for a module being imported (in_progress, no module)
    ImportedLib being_imported;

    // the directories of the imports (sys.path)
    Array<String> syspaths;

    Array<UniquePtr<Module>> modules;
};

}