#if __linux__
#    define __STDC_WANT_LIB_EXT1__   1
#    define __STDC_WANT_SECURE_LIB__ 1
#endif

#include <cstdio>
#include <cstdlib>

#include <filesystem>
#include "os/files.h"
#include "utilities/printing.h"

#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "utilities/recursion.h"
#include "utilities/strings.h"
#include "dependencies/formatter.h"
#include "sema/importlib.h"


namespace lython {


ImportLib* ImportLib::instance() {
    static ImportLib self;
    return &self;
}

ImportLib::~ImportLib() {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    // the analysers first: they refer to the nodes of every module
    for (auto& item: imported) {
        item.second.sema.reset();
    }
    // the modules the cache parsed are freed here, with their analyser: a module a caller gave
    // (add_module) or made (newmodule) stays owned by its caller (the `modules` array frees the
    // ones this cache made), the cache only drops it
    for (auto& item: imported) {
        if (item.second.owns_mod) {
            delete item.second.mod;
        }
        item.second.mod = nullptr;
    }
}

String internal_getenv(String const& name) {
    const char* envname = name.c_str();

#if (defined __STDC_LIB_EXT1__) || BUILD_WINDOWS
    size_t size = 0;

    getenv_s(&size, nullptr, 0, envname);

    // an error happened
    if (size == 0) {
        return {};
    }

    String path(size, ' ');
    int    err = getenv_s(&size, path.data(), path.size(), envname);

    if (err != 0) {
        return String();
    }
#else
    const char* value = getenv(envname);

    if (value == nullptr) {
        return String();
    }

    auto path = String(value);
#endif

    return path;
}

// the paths sema looks the modules up in: the PYTHONPATH of the process and the paths given to
// add_to_path. They are read once, when the cache is made (a thread that adds a path while
// another one imports does not change what the running lookups see)
ImportLib::ImportLib(): syspaths(python_paths()) {}

Array<String> python_paths() {
    String path = internal_getenv("PYTHONPATH");

    return split(':', path);
}

String is_module(Array<String> const& module_frags, String path, bool& is_mod) {
    kwdebug(outlog(), "looking in `{}`", path);

    namespace fs = std::filesystem;
    is_mod = false;

    auto stat = fs::status(path);
    if (!fs::is_directory(stat)) {
        kwdebug(outlog(), "Not a directory {}", path);
        return path;
    }

    Array<String> fspath_frags = {path};
    fspath_frags.reserve(module_frags.size());

    // <path>/<module_frags>
    std::copy(
        std::begin(module_frags),           //
        std::end(module_frags),             //
        std::back_inserter(fspath_frags)    //
    );

    auto fspath = join("/", fspath_frags);
    stat        = fs::status(fspath);

    // TODO: check for so files
    //
    if (fs::is_directory(stat)) {
        // Load a folder module
        // import my.module => my/module/__init__.py
        fspath += "/__init__.py";
    } else {
        // Load a file module
        // import my.module => my/module.py
        fspath += ".py";
    }

    stat = fs::status(fspath);
    if (!fs::exists(stat)) {
        kwdebug(outlog(), "not a file {}", fspath);
        return path;
    }

    kwdebug(outlog(), "Found file {}", fspath);
    is_mod = true;
    return fspath;
}


String ImportLib::lookup_module(StringRef const& module_path, Array<String> const& paths) {
    // First lookup for builtin module names
    // Then list of directories inside th sys.path
    //      sys.path contain 
    //          1. the directory of the input script or the current working directory
    //          2. PYTHONPATH
    //          3. Instalation Dependent default site-packages (this is handled by the site module)

    // Look for the module in the path
    // env/3.9.7/lib/python39.zip
    // env/3.9.7/lib/python3.9
    // env/3.9.7/lib/python3.9/lib-dynload
    // env/3.9.7/lib/python3.9/site-packages
    // handle PTH files
    // add the module to the context

    // Check current directory for the module
    // Check the path from first to last

    namespace fs = std::filesystem;

    kwdebug(outlog(), "paths: {}", str(paths));
    auto module_frags = split('.', str(module_path));

     bool is_mod = false;

    std::string cwd;
    files::getcwd(cwd);
    String path = String(cwd.c_str());

    auto path_mod = is_module(
        module_frags,                           //
        path,     //
        is_mod                                  //
    );

    if (is_mod) {
        return path_mod;
    }

    for (auto const& path: paths) {
        auto path_mod = is_module(module_frags, path, is_mod);
        if (is_mod) {
            return path_mod;
        }
    }

    return "";
}

bool ImportLib::is_namespace_package(StringRef const& modulepath) const {
    namespace fs = std::filesystem;
    String relative = join("/", split('.', str(modulepath)));

    Array<String> paths;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        paths = syspaths;
    }
    {
        std::string cwd;
        files::getcwd(cwd);
        paths.push_back(String(cwd.c_str()));
    }
    for (String const& path: paths) {
        if (path.empty()) {
            continue;
        }
        std::error_code err;
        if (fs::is_directory(fs::path((path + "/" + relative).c_str()), err)) {
            return true;
        }
    }
    return false;
}

Array<String> ImportLib::paths() const {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    return syspaths;
}

bool ImportLib::is_imported(StringRef const& modulepath) const {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    return published_import(modulepath) != nullptr;
}

// the mutex must be held
ImportLib::ImportedLib* ImportLib::published_import(StringRef const& modulepath) const {
    auto found = imported.find(modulepath);
    return found != imported.end() && found->second.analysed
               ? const_cast<ImportedLib*>(&found->second)
               : nullptr;
}

ImportLib::ImportedLib* ImportLib::importfile(StringRef const& modulepath) {
    if (!read_files) {
        return nullptr;
    }

    // the module already analysed: the cache owns it, no parsing and no sema
    {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        auto found = imported.find(modulepath);
        if (found != imported.end() && found->second.analysed) {
            return &found->second;
        }
    }

    // the module is not in the cache: it is parsed and analysed here, without the lock (another
    // thread doing the same imports it again and uses its own module, python's import lock does
    // the same: sharing one AST between two analyses is not an option). The paths are read under
    // the lock, the sema of this module can add one (add_to_path).
    Array<String> paths;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        paths = syspaths;
    }

    Module* mod = internal_importfile(modulepath, paths);
    if (mod == nullptr) {
        kwwarn(outlog(), "Could not load file {}", modulepath);
        return nullptr;
    }

    // Run sema on this module
    std::unique_ptr<SemanticAnalyser> sema(new SemanticAnalyser(this));
    try {
        sema->exec(mod, 0);
    } catch (RecursionDepthError const&) {
        // the analysis of the module did not finish: the module is not published, it is dropped
        // with its analyser (a module a reader holds is a module whose types can dangle)
        sema.reset();
        delete mod;
        kwwarn(outlog(), "Could not analyse {}", modulepath);
        return nullptr;
    }

    if (sema->has_errors()) {
        // FIXME
    }

    // from now on other analyses read this module: the objects they make from its nodes belong to
    // their own module (GCObject::new_object / GCObject::shared_owner) and sema never writes into
    // them (attribute_assign, ctor_t), see GCObject::shared
    mod->share_recursively();

    // publish it: the thread that gets there first owns the module, the other one frees its own
    // (the loser of the race is rare: it means two threads imported the same module at once)
    std::lock_guard<std::recursive_mutex> lock(mutex);
    if (ImportedLib* published = published_import(modulepath)) {
        // the analyser first: it refers to the nodes of the module
        sema.reset();
        delete mod;
        return published;
    }

    ImportedLib& importedlib = imported[modulepath];
    importedlib.mod          = mod;
    importedlib.sema         = std::move(sema);
    // the cache parsed this module: it owns its AST and frees it with itself (~ImportLib)
    importedlib.owns_mod     = true;
    importedlib.analysed     = true;
    return &importedlib;
}

Module* ImportLib::internal_importfile(StringRef const& modulepath, Array<String> const& paths) {
    String filepath = lookup_module(modulepath, paths);
    if (filepath.empty()) {
        return nullptr;
    }

    FileBuffer buffer(filepath);
    Lexer      lexer(buffer);
    Parser     parser(lexer);
    Module*    mod = parser.parse_module();
    return mod;
}


bool ImportLib::is_runtime_module(StringRef const& name) const {
    return runtime_module && runtime_module(str(name));
}

void ImportLib::add_to_path(String const& path) {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    for (auto& other: syspaths) {
        if (path == other) {
            return;
        }
    }
    syspaths.push_back(path);
}


bool ImportLib::add_module(String const& name, Module* module) 
{
    // the module is analysed here (the caller gives the module): the analyser belongs to the
    // cache, it is freed with it (remove_module, ~ImportLib)
    std::unique_ptr<SemanticAnalyser> sema(new SemanticAnalyser(this));
    try {
        sema->exec(module, 0);
    } catch (RecursionDepthError const&) {
        // the analysis of the module did not finish: the module is not published, its analyser is
        // dropped with it (a module a reader holds is a module whose types can dangle)
        sema.reset();
        return false;
    }

    std::lock_guard<std::recursive_mutex> lock(mutex);
    if (imported.count(name) != 0) {
        // the cache holds another module under this name: the one given is dropped
        return false;
    }

    // from now on every analysis of the process reads the module, from any thread: the objects
    // they make from its nodes belong to their own module (GCObject::new_object /
    // GCObject::shared_owner), never to this AST. The module itself stays owned by whoever made
    // it (ImportLib::newmodule for a native module, the analysis for one it parsed): the cache
    // publishes it, it does not take it over
    module->share_recursively();

    ImportedLib& importedlib = imported[name];
    importedlib.mod          = module;
    importedlib.sema         = std::move(sema);
    // the module is the AST of its caller (it is not freed here, see ~ImportLib)
    importedlib.owns_mod     = false;
    importedlib.analysed     = true;
    return true;
}


// drops a published module: the analyser of the cache is freed with it, and so is the AST when
// the cache parsed it (owns_mod: the cache owns it, see ~ImportLib). A module a caller published
// (add_module) or made (newmodule) is not freed here, it stays owned by its caller. The modules
// that read it keep their types: the module was shared when it was published, so the objects sema
// made for them from its nodes are owned by them (GCObject::new_object), not by the AST that goes
// away here
bool ImportLib::remove_module(StringRef const& name) {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    auto                                  found = imported.find(name);
    if (found == imported.end() || !found->second.analysed) {
        return false;
    }

    ImportedLib lib = std::move(found->second);
    imported.erase(found);

    // the analyser first: it refers to the nodes of the module
    lib.sema.reset();
    if (lib.owns_mod) {
        // the module the cache parsed: the cache owned its AST (it is not a module of an
        // analysis, nobody else frees it)
        delete lib.mod;
    }
    lib.mod = nullptr;
    return true;
}


Module* ImportLib::newmodule(String const& name) {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    // the ImportLib holds the module it makes (the `modules` array frees it with it): a native
    // module is published with add_module, which shares it (the objects the analyses make from
    // its nodes are owned by those analyses, not by this AST) and drops it with remove_module
    modules.emplace_back(std::make_unique<Module>());
    return modules.back().get();
}

}