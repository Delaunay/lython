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
    auto found = imported.find(str(modulepath));
    return found != imported.end() && found->second.analysed
               ? const_cast<ImportedLib*>(&found->second)
               : nullptr;
}

ImportLib::ImportedLib* ImportLib::importfile(StringRef const& modulepath) {
    if (!read_files && !read_host_source) {
        return nullptr;
    }

    // the module already analysed: the cache owns it, no parsing and no sema. The check is before
    // the source of the host is read: a module that imports itself (directly or through a cycle)
    // is read once
    {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        auto found = imported.find(str(modulepath));
        if (found != imported.end() && found->second.analysed) {
            return &found->second;
        }
    }

    // the modules the host provides (the standard library of the register VM): its source is read
    // when the embedding gave it, the module is otherwise one of unknown content
    if (is_runtime_module(modulepath)) {
        if (read_source && read_host_source) {
            ModuleSource source = read_source(str(modulepath));
            if (!source.code.empty()) {
                return import_source(modulepath, source.file, source.code);
            }
        }
        return nullptr;
    }

    // the files of the import paths are not read
    if (!read_files) {
        return nullptr;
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

    // the module is being imported: an import of it, from inside its own source or from a cycle
    // (lib/ has cycles), binds its names as unknown (python's partially initialised module) and
    // reads it again once it is published. The entry is reserved here, under the lock, so two
    // threads importing it at once do not both parse it
    {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        if (imported.count(str(modulepath)) == 0) {
            imported[str(modulepath)].in_progress = true;
        }
    }

    Module* mod = internal_importfile(modulepath, paths);
    if (mod == nullptr) {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        imported.erase(str(modulepath));
        kwwarn(outlog(), "Could not load file {}", modulepath);
        return nullptr;
    }

    // Run sema on this module
    std::unique_ptr<SemanticAnalyser> sema(new SemanticAnalyser(this));
    // the errors of the module are its own: the module importing it is not blamed for them
    sema->rewrite_calls = false;
    sema->exec(mod, 0);

    if (sema->has_errors()) {
        sema->errors.clear();
    }

    // from now on other analyses read this module: the objects they make from its nodes belong to
    // their own module (GCObject::new_object / GCObject::shared_owner) and sema never writes into
    // them (attribute_assign, ctor_t), see GCObject::shared
    mod->share_recursively();

    // publish it: the thread that gets there first owns the module, the other one frees its own
    // (the loser of the race is rare: it means two threads imported the same module at once)
    std::lock_guard<std::recursive_mutex> lock(mutex);
    ImportedLib& importedlib = imported[str(modulepath)];
    if (importedlib.analysed) {
        // the analyser first: it refers to the nodes of the module
        sema.reset();
        delete mod;
        return &importedlib;
    }

    importedlib.mod         = mod;
    importedlib.sema        = std::move(sema);
    importedlib.owns_mod    = true;
    importedlib.analysed    = true;
    importedlib.in_progress = false;
    return &importedlib;
}

ImportLib::ImportedLib* ImportLib::import_source(StringRef const& name, String const& file,
                                                 String const& code) {
    // the module already analysed: the cache owns it, no parsing and no sema
    {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        auto found = imported.find(str(name));
        if (found != imported.end() && found->second.analysed) {
            return &found->second;
        }
    }

    // the source is read under the name of the host, the file names it for the diagnostics
    String name_str = str(name);
    StringBuffer reader(code, file.empty() ? name_str : String(file.c_str()));
    Lexer        lexer(reader);
    Parser       parser(lexer);
    Module*      mod = parser.parse_module();

    // the name of the module is the name it is imported as: the file of the host names it for
    // the diagnostics, not for the imports (`from .base import x` inside `json` reads json.base)
    mod->name    = name_str;
    mod->package = name_str;
    std::size_t  dot = mod->package.find_last_of('.');
    mod->package    = dot != String::npos ? mod->package.substr(0, dot) : String();

    // the module is being imported: an import of it, from inside its own source or from a cycle
    // (lib/ has cycles), binds its names as unknown (python's partially initialised module) and
    // reads it again once it is published. The entry is reserved here, under the lock, so two
    // threads importing it at once do not both parse it
    {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        if (imported.count(str(name)) == 0) {
            imported[str(name)].in_progress = true;
        }
    }

    // Run sema on this module
    std::unique_ptr<SemanticAnalyser> sema(new SemanticAnalyser(this));
    // the errors of the module are its own: the module importing it is not blamed for them
    sema->rewrite_calls = false;
    sema->exec(mod, 0);
    if (sema->has_errors()) {
        sema->errors.clear();
    }

    // the objects the other analyses make from the nodes of this module belong to their own module
    mod->share_recursively();

    std::lock_guard<std::recursive_mutex> lock(mutex);
    ImportedLib& importedlib = imported[str(name)];
    if (importedlib.analysed) {
        // the analyser first: it refers to the nodes of the module
        sema.reset();
        delete mod;
        return &importedlib;
    }

    importedlib.mod         = mod;
    importedlib.sema        = std::move(sema);
    importedlib.owns_mod    = true;
    importedlib.analysed    = true;
    importedlib.in_progress = false;
    return &importedlib;
}

ImportLib::ImportedLib* ImportLib::import(StringRef const& name, StringRef const& package) {
    if (!read_files && !read_host_source) {
        return nullptr;
    }
    ImportedLib* imported = importfile(name);
    if (imported != nullptr) {
        return imported;
    }

    // a relative import (`from .base import x` inside a package): the module is `package.name`
    String package_str = str(package);
    String name_str    = str(name);
    if (package_str.empty() || name_str.empty()) {
        return nullptr;
    }

    String full = package_str + "." + name_str;
    if (is_runtime_module(StringRef(full)) && read_source && read_host_source) {
        ModuleSource source = read_source(full);
        if (!source.code.empty()) {
            return import_source(StringRef(full), source.file, source.code);
        }
    }
    return importfile(StringRef(full));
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
    // the module is named by its importer, not by the directory it was read from (the paths of
    // the imports are the directories of the modules of the program): `pkg/sub/mod.py` read as
    // `pkg.sub.mod` is `pkg.sub.mod`, its relative imports resolve against the package `pkg.sub`
    mod->name    = str(modulepath);
    mod->package = str(modulepath);
    std::size_t  dot = mod->package.find_last_of('.');
    mod->package    = dot != String::npos ? mod->package.substr(0, dot) : String();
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

bool ImportLib::is_import_path(String const& path) const {
    for (String const& dir: syspaths) {
        if (!dir.empty() && path.compare(0, dir.size() + 1, dir + "/") == 0) {
            return true;
        }
    }
    return false;
}


bool ImportLib::add_module(String const& name, Module* module) 
{
    // the module is analysed here (the caller gives the module): the analyser belongs to the
    // cache, it is freed with it
    std::unique_ptr<SemanticAnalyser> sema(new SemanticAnalyser(this));
    sema->exec(module, 0);

    std::lock_guard<std::recursive_mutex> lock(mutex);
    if (imported.count(str(name)) != 0) {
        // the cache holds another module under this name: the one given is dropped
        return false;
    }

    ImportedLib& importedlib = imported[str(name)];
    importedlib.mod          = module;
    importedlib.sema         = std::move(sema);
    importedlib.owns_mod     = false;
    importedlib.analysed     = true;
    return true;
}


Module* ImportLib::newmodule(String const& name) {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    modules.emplace_back(std::make_unique<Module>());
    return modules.back().get();
}

}