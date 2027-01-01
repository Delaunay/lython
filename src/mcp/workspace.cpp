// The analysis cache of the MCP server: the files of `--root`, read, parsed and analysed on the
// first use and again whenever they change on the disk.

#include "mcp/workspace.h"

#include "logging/logging.h"
#include "os/files.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "tooling/query.h"
#include "utilities/recursion.h"
#include "utilities/strings.h"

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <utility>

namespace lython {
namespace mcp {

namespace {

namespace fs = std::filesystem;

// the files the tools read: the extensions of `lython format --extension` (".ly") and of python
constexpr char const* const source_extensions[] = {".py", ".ly"};

bool has_source_extension(fs::path const& path) {
    std::string extension = path.extension().string();
    for (char const* const candidate: source_extensions) {
        if (extension == candidate) {
            return true;
        }
    }
    return false;
}

// the errno of a failed operation as a message of the analysis ("No such file or directory (2)")
std::string errno_message(int err) {
    return files::strerror(err) + " (" + std::to_string(err) + ")";
}

// the path as the tools address it: relative to the root, '/' between its parts
std::string relative_of(fs::path const& path, fs::path const& root) {
    // lexically_relative, not fs::relative: the latter canonicalises, so it resolves symbolic
    // links and would report a link under its target (a link out of the root as "../out/o.py",
    // a link inside it as the file it aliases, listed and merged twice)
    fs::path relative = path.lexically_relative(root);
    std::string text  = relative.generic_string();
    return text.empty() ? "." : text;
}

}  // namespace

// --------------------------------------------------------------------------------------------
// The workspace

Workspace::Workspace(std::string root): root_dir(std::move(root)) {
    // the files of the root import each other: the root is one of the import paths. `root_dir` is
    // read here, not the parameter: the parameter was moved into it above
    ImportLib::instance()->add_to_path(String(root_dir.c_str()));
    // the modules of the register VM have no source sema can read: an import of one binds it as a
    // module of unknown content (as `lython lint --path`, src/cli/commands/linter.cpp)
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
}

void Workspace::add_import_path(std::string const& path) {
    if (path.empty()) {
        return;
    }
    // the analysis cache looks its imports up through the process wide library, the source indexes
    // through their own (see `import_search`): both are given the path
    ImportLib::instance()->add_to_path(String(path.c_str()));
    import_paths.push_back(path);
}

std::vector<std::string> Workspace::python_files() const {
    std::vector<std::string> out;
    fs::path                 base(root_dir);
    std::error_code          error;
    if (!fs::is_directory(base, error)) {
        return out;
    }
    fs::recursive_directory_iterator walk(base, fs::directory_options::skip_permission_denied, error);
    for (; !error && walk != fs::recursive_directory_iterator(); walk.increment(error)) {
        fs::path const& file = walk->path();
        if (error) {
            break;
        }
        if (fs::is_regular_file(*walk) && has_source_extension(file)) {
            out.push_back(relative_of(file, base));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

// --------------------------------------------------------------------------------------------
// The analysis of one file

// frees an entry: the analyser first (its exceptions hold nodes of the module), then the lexer
// (the records point into its source lines) and the module last (ImportLib::~ImportLib does the
// same, src/sema/importlib.cpp)
static void free_analysis(FileAnalysis& analysis) {
    analysis.indexed = false;
    delete analysis.sema;
    analysis.sema = nullptr;
    delete analysis.lex;
    analysis.lex = nullptr;
    delete analysis.reader;
    analysis.reader = nullptr;
    delete analysis.mod;
    analysis.mod = nullptr;
    analysis.diagnostics = Array<Diagnostic>();
    analysis.parsed      = false;
    analysis.source.clear();
}

void Workspace::read_and_analyse(Entry& entry, std::string const& confined) {
    FileAnalysis& analysis = entry.analysis;
    free_analysis(analysis);
    // the index of the analysis that was freed goes with it: the workspace never holds the index
    // of a module that is gone
    indexes.erase(&analysis);
    analysis.error.clear();

    // the cache key: the file as it is now
    files::Stat st;
    if (int err = files::stat(confined, st)) {
        analysis.error = "cannot stat " + analysis.path + ": " + errno_message(err);
        entry.cached   = false;
        return;
    }
    analysis.mtime_ns = st.mtime_ns;
    analysis.size     = st.size;

    std::string source;
    if (int err = files::read_file(confined, source)) {
        analysis.error = "cannot read " + analysis.path + ": " + errno_message(err);
        entry.cached   = false;
        return;
    }
    analysis.source = std::move(source);

    // the source is read whole: the lexer reads it from the string, so `source_line()` (the
    // printers, the text output) has the lines of the file and the records carry its name
    //
    // the buffer and the lexer are owned by the entry: `Lexer` keeps `AbstractBuffer&`, so a
    // buffer of this function would dangle as soon as it returns, and `source_line()` of the
    // kept lexer would read freed memory
    analysis.reader = new StringBuffer(String(analysis.source.c_str(), analysis.source.size()),
                                       String(analysis.path.c_str()));
    analysis.lex    = new Lexer(*analysis.reader);
    Parser          parser(*analysis.lex);

    Module* mod = nullptr;
    try {
        mod = parser.parse_module();
    } catch (RecursionDepthError const& err) {
        // the entry owns the buffer and the lexer: nothing of them is handed over
        delete analysis.lex;
        analysis.lex = nullptr;
        delete analysis.reader;
        analysis.reader = nullptr;
        analysis.error = std::string("RecursionError: ") + err.what();
        // not cached: the error of this analysis is the answer of every later call, and analyse()
        // clears `error` before the cache check, so a cached failure would answer "0 error(s)"
        entry.cached   = false;
        return;
    } catch (std::exception const& err) {
        delete analysis.lex;
        analysis.lex = nullptr;
        delete analysis.reader;
        analysis.reader = nullptr;
        analysis.error = std::string("parse error: ") + err.what();
        entry.cached   = false;
        return;
    }

    analysis.mod = mod;

    // the records of the parser and of sema are one list: the parser's first
    analysis.diagnostics = parser.diagnostics();

    // sema assumes a syntactically correct AST (src/wasm/api.cpp, `lython format`): a module that
    // did not parse is not analysed
    if (parser.has_errors()) {
        entry.cached = true;
        return;
    }

    SemanticAnalyser* sema = new SemanticAnalyser();
    try {
        sema->exec(mod, 0);
    } catch (RecursionDepthError const& err) {
        delete sema;
        analysis.error = std::string("RecursionError: ") + err.what();
        entry.cached   = false; // as above: a failed analysis is never served from the cache
        return;
    } catch (std::exception const& err) {
        delete sema;
        analysis.error = std::string("semantic error: ") + err.what();
        entry.cached   = false;
        return;
    }

    for (Diagnostic const& diagnostic: sema->diagnostics(analysis.lex)) {
        analysis.diagnostics.push_back(diagnostic);
    }
    analysis.sema   = sema;
    analysis.parsed = true;
    entry.cached    = true;

    // The files of the root are analysed here, never through ImportLib::importfile: that cache
    // keeps one SemanticAnalyser per imported module for the life of the process (it frees them
    // only in ~ImportLib), so a long lived server would leak one analyser per import per file.
    // The modules the root's files import do go through it (a bounded cost: one analyser per
    // imported module), the root's own files stay in this cache, freed here and re-analysed when
    // they change.
}

FileAnalysis const& Workspace::file(std::string const& path) {
    std::string confined;
    return analyse(path, confined);
}

FileAnalysis const& Workspace::analyse(std::string const& path, std::string& confined) {
    fs::path base(root_dir);
    std::error_code error;
    fs::path base_canonical = fs::weakly_canonical(base, error);
    if (error) {
        base_canonical = base;
    }

    // the path as the caller addressed it: the cache is keyed on it, the confined path on the disk
    //
    // Every answer is the entry of that path (never a temporary the caller would read through a
    // dangling reference), so a refusal is kept as the entry too: the second call answers it from
    // the cache without resolving the path again
    Entry& entry = entries[path];
    entry.analysis.path = path;
    // the entry may hold the refusal of an earlier call (a symbolic link that was re-pointed out
    // of the root): the error of the analysis is the one of *this* call
    entry.analysis.error.clear();

    fs::path asked(path);
    if (asked.empty()) {
        entry.analysis.error = "empty path";
        return entry.analysis;
    }
    if (asked.is_absolute()) {
        entry.analysis.error = "path is outside the workspace: " + path;
        return entry.analysis;
    }

    fs::path joined = base_canonical / asked;
    fs::path target = fs::weakly_canonical(joined, error);
    if (error) {
        target = joined;
    }

    // confined to the root: the canonical target is the root or sits under it
    std::string target_text = target.generic_string();
    std::string root_text   = base_canonical.generic_string();
    if (target_text != root_text && target_text.compare(0, root_text.size() + 1, root_text + "/") != 0) {
        entry.analysis.error = "path is outside the workspace: " + path;
        return entry.analysis;
    }

    confined = target.generic_string();

    // the cache: the same file (mtime and size) is not read again
    if (entry.cached) {
        files::Stat st;
        if (files::stat(confined, st) == 0 && st.mtime_ns == entry.analysis.mtime_ns &&
            st.size == entry.analysis.size) {
            return entry.analysis;
        }
    }

    read_and_analyse(entry, confined);
    return entry.analysis;
}

// the canonical path of a directory, empty when it cannot be resolved
fs::path canonical_dir(std::string const& path) {
    std::error_code error;
    fs::path        canonical = fs::weakly_canonical(fs::path(path), error);
    return error ? fs::path() : canonical;
}

// the index of `path`: built on the first use, kept beside the analysis it was built from and
// rebuilt whenever that analysis is redone
SymbolIndex const& Workspace::symbol_index(std::string const& path) {
    FileAnalysis const& analysis = file(path);
    if (analysis.indexed) {
        auto found = indexes.find(&analysis);
        if (found != indexes.end()) {
            return *found->second;
        }
    }

    auto built      = std::make_unique<SymbolIndex>(analysis);
    SymbolIndex* index = built.get();
    indexes[&analysis] = std::move(built);

    // the analysis is const: `indexed` is the one flag of it the cache turns on (the analysis was
    // not changed, only marked as indexed)
    const_cast<FileAnalysis&>(analysis).indexed = true;
    return *index;
}

// the symbol of `name` over the files of the workspace.
//
// The qualified names of the index are the ones `outline` reports (`pkg/mod.py` gives `pkg.mod.C`
// and `pkg.mod.C.m`), so a symbol is asked for under the name it was reported under. A name is
// also matched on its trailing segments, so the bare `C.m` and the module qualified `mod.C.m` find
// the same symbol. The files are walked in the order `python_files` gives them (sorted), so a name
// two files hold resolves to the first one, and the answer says which file it came from
SymbolEntry const* Workspace::resolve_symbol(std::string const& name,
                                            FileAnalysis const*& analysis) {
    std::vector<std::string> paths = python_files();
    for (std::string const& path: paths) {
        // the analysis of the path: the name of the parameter `file` (the file the answer comes
        // from) is written out, it shadows the analysis of the workspace
        FileAnalysis const& found = this->file(path);
        if (!found.ok()) {
            continue;
        }
        SymbolIndex const& built = symbol_index(path);
        if (SymbolEntry const* entry = built.find(name)) {
            // the analysis the symbol was found in: the caller reads the source out of it, the
            // workspace is not asked for the file again
            analysis = &found;
            return entry;
        }
    }
    return nullptr;
}

std::unique_ptr<tooling::SourceIndex> Workspace::index(std::string const& path) {
    // the confinement of the path is the one of `file`: the same rule, the same message. The
    // analysis of the file is asked for first -- it is the cache that refuses a path outside the
    // root and a file that cannot be read, and the index must not read either
    FileAnalysis const& analysis = file(path);
    if (!analysis.ok()) {
        throw std::runtime_error(analysis.error);
    }
    if (analysis.mod == nullptr) {
        // no module at all (a read error, an input nested too deeply): there is nothing to index.
        // A file that *parsed with errors* is indexed: sema never ran on it, so its symbol table
        // holds the names its statements bind and the answer says so ("error": true)
        throw std::runtime_error(analysis.error);
    }

    // the path the index reads: the confined one, so the imports of the file are looked up next to
    // it (the directory of the entry file is the first import path of the index)
    std::string confined;
    analyse(path, confined);

    std::unique_ptr<tooling::SourceIndex> index = std::make_unique<tooling::SourceIndex>();

    // the hooks of the import library of the index, the ones `lython lint` sets: the modules the
    // runtime provides are bound with unknown content, and the modules of the host are read from
    // its own source. The index has its own import library (it owns the modules it parses), so the
    // hooks are set on it and the process wide `ImportLib::instance()` is not touched
    ImportLib& hooks = index->imports();
    hooks.runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    hooks.read_source = [](String const& name) {
        ImportLib::ModuleSource source;
        std::string             code;
        std::string             file;
        if (rvm::module_source(std::string(name.c_str()), code, file)) {
            source.code = String(code.c_str());
            source.file = String(file.c_str());
        }
        return source;
    };

    // the imports of the index are looked up in the root and in the extra import paths of the
    // server (`lython mcp --path`), as `Workspace::file` looks them up for the analysis cache: a
    // file of a subdirectory of the root imports its own package whatever directory the server was
    // started in. The PYTHONPATH of the process stays an import path too (the operator configured
    // it), see docs/mcp.rst
    for (std::string const& search: import_search()) {
        index->add_import_path(String(search.c_str()));
    }

    // the modules the index reads are confined to the root, as the paths it is asked for are: a
    // symbolic link inside it that points out of it (`import evil` of `root/evil.py -> ../out.py`)
    // is not read, and the module is recorded as not found rather than answered from outside
    fs::path base = canonical_dir(root_dir);
    index->set_guard([base](std::string const& file) {
        if (base.empty()) {
            return true;
        }
        std::error_code error;
        fs::path        target = fs::weakly_canonical(fs::path(file), error);
        if (error) {
            target = fs::path(file);
        }
        std::string const text     = target.generic_string();
        std::string const root     = base.generic_string();
        return text == root || text.compare(0, root.size() + 1, root + "/") == 0;
    });

    if (index->load(String(confined.c_str())) == nullptr) {
        throw std::runtime_error("cannot read " + path);
    }
    index->load_imports();
    index->build();
    index->collect();
    // the index owns its modules, so it is moved out: one per request, freed by its caller
    return index;
}

// the directories the index of a file looks its imports up in: the root and the extra import paths
// of the server
std::vector<std::string> Workspace::import_search() const {
    std::vector<std::string> search;
    for (std::string const& path: import_paths) {
        if (!path.empty()) {
            search.push_back(path);
        }
    }
    // the root itself, canonically: the index resolves a symbolic link before it reads the file,
    // so an uncanonical root would miss a module of a root that is reached through a link
    fs::path canonical = canonical_dir(root_dir);
    std::string root = canonical.empty() ? root_dir : canonical.generic_string();
    if (std::find(search.begin(), search.end(), root) == search.end()) {
        search.push_back(root);
    }
    return search;
}

Workspace::~Workspace() {
    // every entry is freed the way `read_and_analyse` frees it: the analyser first (it refers to
    // the nodes of the module), then the lexer, then the buffer it reads, then the module
    for (auto& item: entries) {
        indexes.erase(&item.second.analysis);
        free_analysis(item.second.analysis);
    }
}

}  // namespace mcp
}  // namespace lython