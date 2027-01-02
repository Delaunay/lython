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

namespace {

// a `String` as a `std::string` (the two are different string types here)
std::string std_string(String const& text) {
    return std::string(text.data(), text.size());
}

}  // namespace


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
ImportLib::ImportLib(): syspaths(python_paths()) { being_imported.in_progress = true; }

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


// the file `path` as the disk sees it: the links of the file and of every directory it sits in
// resolved, so a symbolic link inside a directory of the imports is read under the file it points
// to. Empty when the path could not be resolved
static std::string canonical_file(String const& path) {
    namespace fs = std::filesystem;
    std::error_code err;
    fs::path        target = fs::weakly_canonical(fs::path(str(path).c_str()), err);
    return err ? std::string() : target.generic_string();
}

// whether the cache is allowed to read the module the lookup found. With no confinement (the
// python rule) every file of the import paths may be read; with one (an embedding that confines
// its reads to a root, `confined_to`) the canonical path of the file must be that root or sit
// under it, so a symbolic link inside the root that points out of it is not read -- the module is
// then a module the cache did not find, and sema reports it as one
bool ImportLib::allows_file(String const& path) const {
    if (confined_to.empty()) {
        return true;
    }
    std::string const found = canonical_file(path);
    if (found.empty()) {
        return false;
    }
    for (std::string const& directory: confined_to) {
        std::string const root = canonical_file(String(directory.c_str()));
        if (root.empty()) {
            continue;
        }
        if (found == root || found.compare(0, root.size() + 1, root + "/") == 0) {
            return true;
        }
    }
    return false;
}

// whether the directory `path` may be answered as a namespace package of the imports: the same
// rule as `allows_file`, a directory a symbolic link of the root points out of is not one of the
// root (the module is then one the cache did not find, as a file that is not there)
bool ImportLib::allows_directory(String const& path) const {
    return allows_file(path);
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

    // the working directory first (python's own rule), unless the cache was told not to search it
    if (search_cwd) {
        std::string cwd;
        files::getcwd(cwd);
        String path = String(cwd.c_str());

        auto path_mod = is_module(
            module_frags,                           //
            path,     //
            is_mod                                  //
        );

        if (is_mod && allows_file(path_mod)) {
            return path_mod;
        }
    }

    for (auto const& path: paths) {
        auto path_mod = is_module(module_frags, path, is_mod);
        if (is_mod && allows_file(path_mod)) {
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
    // the working directory is a directory of the imports only when the cache searches it (the
    // same rule as lookup_module): a confined cache does not answer a directory the process runs
    // beside as a namespace package of the root
    if (search_cwd) {
        std::string cwd;
        files::getcwd(cwd);
        paths.push_back(String(cwd.c_str()));
    }
    for (String const& path: paths) {
        if (path.empty()) {
            continue;
        }
        std::error_code err;
        if (fs::is_directory(fs::path((path + "/" + relative).c_str()), err) &&
            allows_directory(path + "/" + relative)) {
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

std::string ImportLib::module_file(StringRef const& modulepath) {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    // the module of the host (lib/, the frozen modules of the register VM): the file its
    // diagnostics show is the one the host gave it (ModuleSource::file)
    if (is_runtime_module(modulepath)) {
        if (read_source && read_host_source) {
            ModuleSource source = read_source(str(modulepath));
            return std_string(source.file);
        }
        return std::string();
    }
    // a module of the cache: the file it was read from, recorded when it was read
    // (internal_importfile, importfile). A module the cache did not read from a file (one that was
    // added by add_module, one that was not found) has none
    return recorded_file(modulepath);
}

// the file a module of the cache was read from: the one recorded when it was read, not looked up
// again. A module the cache did not read from a file has none
std::string ImportLib::recorded_file(StringRef const& modulepath) const {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    if (auto found = imported.find(str(modulepath)); found != imported.end()) {
        return found->second.file;
    }
    return std::string();
}

// the mutex must be held
ImportLib::ImportedLib* ImportLib::published_import(StringRef const& modulepath) const {
    auto found = imported.find(str(modulepath));
    return found != imported.end() && found->second.analysed
               ? const_cast<ImportedLib*>(&found->second)
               : nullptr;
}

// the modules of the host (lib/) are python, not lython: the types sema inferred for their
// functions (a parameter has the type of its default, `iterable=()`, a sentinel; a function the
// type of its first return) are rules of the program analysed, not of the modules it imports. A
// program reads their annotations only (the arity of the calls is still checked)
static void forget_inferred_types(Array<StmtNode*>& body, bool methods = false) {
    for (StmtNode* stmt: body) {
        if (ClassDef* cls = cast<ClassDef>(stmt)) {
            forget_inferred_types(cls->body, true);
            continue;
        }
        FunctionDef* def = cast<FunctionDef>(stmt);
        if (def == nullptr || def->type == nullptr) {
            continue;
        }
        Arrow* arrow = def->type;
        int    k     = 0;
        def->args.visit([&](ArgumentIter<false> const& iter) {
            if (in(iter.kind, ArgumentKind::VarArg, ArgumentKind::KwArg)) {
                return;
            }
            // self keeps its class: the methods are found through it
            bool self = k == 0 && methods;
            if (!self && !iter.arg.annotation.has_value() && k < arrow->arg_count()) {
                arrow->args[k] = nullptr;
            }
            k += 1;
        });
        if (!def->returns.has_value()) {
            arrow->returns = nullptr;
        }
    }
}

ImportLib::ImportedLib* ImportLib::importfile(StringRef const& modulepath) {
    if (!read_files && !read_host_source) {
        return nullptr;
    }
    String name = str(modulepath);

    // the module already imported: the cache owns it, no parsing and no sema. A module being
    // imported (it imports itself, directly or through a cycle: lib/ has cycles) is returned as
    // it is, without its module: its names are unknown (python's partially initialised module).
    // Otherwise the entry is reserved under the lock, before the module is read
    {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        auto found = imported.find(name);
        if (found != imported.end()) {
            // the entry of a module being imported is not returned: it is erased when the module
            // fails, it is written when the module is published (another thread)
            return found->second.in_progress ? &being_imported : &found->second;
        }
        imported[name].in_progress = true;
    }

    // the reservation is dropped when the module is not published (not found, not analysed)
    struct Release {
        ImportLib& self;
        String     name;
        bool       published = false;
        ~Release() {
            if (!published) {
                std::lock_guard<std::recursive_mutex> lock(self.mutex);
                self.imported.erase(name);
            }
        }
    } release{*this, name};

    Module* mod         = nullptr;
    bool    host_source = is_runtime_module(modulepath);
    // the file the module is read from, recorded with it when it is published
    std::string file;
    if (host_source) {
        // the modules the host provides (the standard library of the register VM): its source is
        // read when the embedding gave it, the module is otherwise one of unknown content
        if (!read_source || !read_host_source) {
            return nullptr;
        }
        ModuleSource source = read_source(name);
        if (source.code.empty()) {
            return nullptr;
        }
        StringBuffer reader(source.code, source.file.empty() ? name : source.file);
        Lexer        lexer(reader);
        Parser       parser(lexer);
        mod = parser.parse_module();

        // the module is named after the name it is imported as, not after the file of the host
        // (`from .base import x` inside `json` reads json.base)
        std::size_t dot = name.find_last_of('.');
        mod->name       = name;
        mod->package    = dot != String::npos ? name.substr(0, dot) : String();
        // the file the host gave the module is the one its diagnostics show
        file = std_string(source.file);
    } else if (read_files) {
        // the module is parsed and analysed without the lock (sharing one AST between two
        // analyses is not an option). The paths are read under the lock, the sema of this module
        // can add one (add_to_path).
        Array<String> paths;
        {
            std::lock_guard<std::recursive_mutex> lock(mutex);
            paths = syspaths;
        }
        String filepath;
        mod = internal_importfile(modulepath, paths, filepath);
        if (mod == nullptr) {
            kwwarn(outlog(), "Could not load file {}", modulepath);
            return nullptr;
        }
        // the file the module was read from is recorded with it: the paths may have changed since,
        // and the ranges of its AST are about that file (module_file)
        file = std_string(filepath);
    } else {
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
        // the errors of the module are its own: the module importing it is not blamed for them
        sema->errors.clear();
        sema->dropped_errors.clear();
        sema->all_errors.clear();
    }

    if (host_source) {
        forget_inferred_types(mod->body);
    }

    // from now on other analyses read this module: the objects they make from its nodes belong to
    // their own module (GCObject::new_object / GCObject::shared_owner) and sema never writes into
    // them (attribute_assign, ctor_t), see GCObject::shared
    mod->share_recursively();

    std::lock_guard<std::recursive_mutex> lock(mutex);
    ImportedLib& importedlib = imported[name];
    importedlib.mod          = mod;
    importedlib.sema         = std::move(sema);
    // the cache parsed this module: it owns its AST and frees it with itself (~ImportLib)
    importedlib.owns_mod     = true;
    importedlib.analysed     = true;
    importedlib.in_progress  = false;
    importedlib.file         = std::move(file);
    release.published        = true;
    return &importedlib;
}

Module* ImportLib::internal_importfile(StringRef const& modulepath, Array<String> const& paths,
                                       String& filepath) {
    filepath = lookup_module(modulepath, paths);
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
    // an embedding that confined its reads (the MCP server, `confined_to`) is given the extra
    // import paths of its tools through here: a path it gives is a directory it may read, so it is
    // confined to it too. Without this the modules of a `lython mcp --path` directory outside the
    // root are refused by `allows_file`, and every import of one is a ModuleNotFoundError
    if (!path.empty() && !confined_to.empty()) {
        std::string const directory = canonical_file(path);
        if (!directory.empty()) {
            for (std::string const& other: confined_to) {
                if (other == directory) {
                    return;
                }
            }
            confined_to.push_back(directory);
        }
    }
    for (auto& other: syspaths) {
        if (path == other) {
            return;
        }
    }
    syspaths.push_back(path);
}

void ImportLib::remove_path(String const& path) {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    for (std::size_t index = 0; index < syspaths.size(); ++index) {
        if (syspaths[index] == path) {
            syspaths.erase(syspaths.begin() + static_cast<std::ptrdiff_t>(index));
            return;
        }
    }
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
    if (imported.count(str(name)) != 0) {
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
    auto                                  found = imported.find(str(name));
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