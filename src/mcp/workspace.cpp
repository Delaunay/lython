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
    // read here, not the parameter: the parameter was moved into it above. The cache of the process
    // is a singleton and outlives this workspace, so the path it was given by the workspace before
    // this one is dropped first: a module of a directory a later workspace was never given would
    // otherwise be answered for the files of this one (the extra import paths of `add_import_path`
    // are dropped the same way, below)
    ImportLib::instance()->remove_path(String(root_dir.c_str()));
    ImportLib::instance()->add_to_path(String(root_dir.c_str()));
    // the server confines its reads to the root, so it confines its imports to it too: the working
    // directory of the process is not an import path here, and no import of a file of the root is
    // answered by a file the root does not hold -- not by one of the directory the process runs in,
    // and not by the file a symbolic link of the root points to outside it
    ImportLib::instance()->search_cwd = false;
    // the cache of the process is a singleton: the confined directories of the workspaces before
    // this one are dropped, or this one would be confined to directories it was never given
    ImportLib::instance()->confined_to.clear();
    ImportLib::instance()->confined_to.push_back(canonical_root());
    // the paths of the process (PYTHONPATH and the ones the workspaces before this one were given)
    // are kept: they are the import paths of the analysis. What is dropped is what the workspace
    // before this one was *confined to* -- `add_to_path` confined it to every path it was given
    // (`ImportLib::add_to_path`), and the confinement of this cache is the root of this workspace
    for (std::string const& dir: import_dirs) {
        ImportLib::instance()->remove_path(String(dir.c_str()));
    }
    // the modules of the register VM have no source sema can read: an import of one binds it as a
    // module of unknown content (as `lython lint --path`, src/cli/commands/linter.cpp)
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
}

// the canonical root: the root as the disk sees it, so a root reached through a link is looked up
// under its target and the paths of the modules the index reads are the ones of the root
std::string Workspace::canonical_root() const {
    std::error_code error;
    fs::path        canonical = fs::weakly_canonical(fs::path(root_dir), error);
    return error ? fs::path(root_dir).generic_string() : canonical.generic_string();
}

void Workspace::add_import_path(std::string const& path) {
    if (!path.empty()) {
        import_paths.push_back(path);
        ImportLib::instance()->add_to_path(String(path.c_str()));
        import_dirs.push_back(path);
    }
}

// the extra import paths as the disk sees it: the links of the directories they sit in resolved,
// so a `--path` given through a link is the directory the modules are looked up in and the one the
// imports are confined to (as `canonical_root` does for the root). The path as it was given is
// answered when it cannot be resolved
std::string canonical_dir(std::string const& path) {
    std::error_code error;
    fs::path        canonical = fs::weakly_canonical(fs::path(path), error);
    return error ? fs::path(path).generic_string() : canonical.generic_string();
}

std::vector<std::string> Workspace::import_search() const {
    std::vector<std::string> out;
    // the root first: the files of the root import each other, and a module the root holds is the
    // one an import of the root names. The canonical path is the one the index is given, so the
    // lookup and the confinement of the tools agree (a root reached through a link is looked up
    // under its target)
    out.push_back(canonical_root());
    for (std::string const& path: import_dirs) {
        out.push_back(canonical_dir(path));
    }
    return out;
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
    // the dial of the workspace (docs/mode.rst): the parser carries it and reads the `# lython:`
    // pragma of the file into it
    parser.options = options;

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
    analysis.diagnostics = parser.filtered_diagnostics();

    // sema assumes a syntactically correct AST (src/wasm/api.cpp, `lython format`): a module that
    // did not parse is not analysed
    if (parser.has_errors()) {
        entry.cached = true;
        return;
    }

    SemanticAnalyser* sema = new SemanticAnalyser();
    // the dial is set before the analysis: `sema_error` drops an error whose code it refuses
    sema->options = options;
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
    // the consumer boundary (docs/mode.rst): the codes the command line dropped are dropped here,
    // over the records of the parser and of sema alike
    analysis.diagnostics = filter_diagnostics(analysis.diagnostics, options);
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
    std::string const root_text = canonical_root();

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

    std::error_code error;
    fs::path        joined = fs::path(root_text.c_str()) / asked;
    fs::path        target = fs::weakly_canonical(joined, error);
    if (error) {
        target = joined;
    }

    // confined to the root: the canonical target is the root or sits under it
    std::string target_text = target.generic_string();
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

// the index of the usage tracing tools: one per request, never cached.
//
// The file goes through the same confinement as `Workspace::file` (an absolute path and a `..`
// escaping the root are refused with the same message), and the index parses and analyses it with
// its own `ImportLib`: the modules it reads belong to it and are freed with it, the process wide
// cache is not touched. Its imports are looked up in the canonical root and in the `--path` values
// of the server, never in the working directory of the process.
std::unique_ptr<tooling::SourceIndex> Workspace::index(std::string const& path) {
    // the path goes through the same confinement as `Workspace::file`: the analysis of a path the
    // workspace refuses is the entry of that path, and its error is the answer of the call
    std::string confined;
    std::string refused;
    {
        FileAnalysis const& analysis = file(path);
        if (!analysis.ok()) {
            refused = analysis.error;
        } else if (analysis.mod == nullptr) {
            // the parser could not build a module at all (a read error, an input nested too deeply):
            // there is nothing for the index to read, and no analysis to answer for
            refused = analysis.error.empty() ? "cannot index " + analysis.path : analysis.error;
        } else {
            // the confined path: the same one the analysis read, canonical, so the index and the
            // cache agree on the file and on the names of its modules
            std::error_code error;
            fs::path        joined = fs::path(canonical_root().c_str()) / path;
            fs::path        target = fs::weakly_canonical(joined, error);
            confined = error ? analysis.path : target.generic_string();
        }
    }
    if (!refused.empty()) {
        throw std::runtime_error(refused);
    }

    auto built = std::make_unique<tooling::SourceIndex>();
    // the modules the register VM provides without a source are bound as modules of unknown
    // content, as the analysis cache does (src/cli/commands/linter.cpp)
    built->imports().runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    // the imports of the index are looked up in the root and in the `--path` values and nowhere
    // else, and the index reads only what sits under those directories: this is the import library
    // of the index, a different one from the cache the constructor of the workspace confined, so it
    // is given the same rule here. The root is confined first and the paths go in after it:
    // `add_to_path` confines a cache that is already confined to every path it is given
    // (`ImportLib::add_to_path`), so the two libraries end up confined to the same set
    built->imports().search_cwd = false;
    built->imports().confined_to.push_back(canonical_root());
    // the index reads the files of the directory its entry module sits in first: a file of a
    // subdirectory of the root imports the module that sits beside it, and the lookup of the index
    // (`resolve_module`) walks the directory of the entry file before the import paths. Without
    // this the module beside a file of a subdirectory is not found, and its import is a
    // ModuleNotFoundError of the analysis and a definition without a file in the index
    std::error_code dir_error;
    fs::path        entry_dir = fs::path(confined).parent_path();
    if (!entry_dir.empty() && fs::is_directory(entry_dir, dir_error) && !dir_error) {
        built->imports().add_to_path(String(entry_dir.generic_string().c_str()));
    }
    for (std::string const& dir: import_search()) {
        built->imports().add_to_path(String(dir.c_str()));
    }
    // the process wide cache of the analyses (the one `Workspace::file` reads through) holds the
    // same paths: the confinement of the imports is the confinement of the server, whatever the
    // analysis reads them through. Its `search_cwd` and its root were set by the constructor of the
    // workspace, once
    for (std::string const& dir: import_search()) {
        ImportLib::instance()->add_to_path(String(dir.c_str()));
    }

    tooling::ModuleSource* entry = built->load(String(confined.c_str()));
    if (entry == nullptr) {
        throw std::runtime_error("cannot read " + path);
    }
    built->load_imports();
    built->build();
    built->collect();
    return built;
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