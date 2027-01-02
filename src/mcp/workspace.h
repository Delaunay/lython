#pragma once

//
// The analysis cache of the MCP server: the files of `--root`, read, parsed and analysed on the
// first use and again whenever they change on the disk.
//
//  * `Workspace::file(path)` is the whole pipeline of `lython lint` (read -> Lexer -> Parser ->
//    SemanticAnalyser) over one file of the root, kept in a cache keyed by the path;
//  * the cache key is the (mtime, size) pair of `files::stat`: a file edited between two calls is
//    parsed and analysed again, an untouched one is not read a second time;
//  * a path is confined to the root: an absolute path and any `..` escaping it are refused (an
//    analysis with `error` set, never a read outside the root);
//  * `Workspace::index(path)` is the source index of the code query library (src/tooling) over one
//    file of the root: the entry module plus the modules it imports, its symbol table, its uses and
//    its call graph. It is the substrate of the usage tracing tools (`find_definition`,
//    `find_references`, `callers`, `callees`, `call_paths`, `unused`), one per request: it is not
//    cached, it owns its modules and frees them when it goes out of scope.
//
// The modules of the root are analysed here, never through `ImportLib` (its `importfile` keeps one
// `SemanticAnalyser` per imported module for the life of the process: a server would leak one
// analyser per import per file). The modules the root's files *import* are read by the source index
// itself, which has its own `ImportLib` and owns the modules it parses: they are freed with the
// index, and the process wide `ImportLib::instance()` is never touched.
//
// The server is single threaded: the cache has no lock.
//

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

#include "diagnostics.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "mcp/tools.h"
#include "sema/importlib.h"
#include "sema/sema.h"
#include "tooling/module.h"

namespace lython {
namespace mcp {

// the analysis of one file of the root: its source, the module the parser made, the analyser sema
// ran on it (nullptr when the module did not parse: sema assumes a syntactically correct AST) and
// the records of both (the parser's first, then sema's)
struct FileAnalysis {
    // the path as it was addressed: relative to the root, '/' between its parts
    std::string path;
    // the cache key: the (mtime, size) pair of the file when it was last read
    int64_t     mtime_ns = 0;
    int64_t     size     = 0;
    // the whole content of the file as it was read
    std::string source;
    // owned: the module the parser made (nullptr when the read failed or the parse threw)
    Module*     mod  = nullptr;
    // owned: the lexer of the source, kept because the printers and `source_line()` read it
    Lexer*      lex  = nullptr;
    // owned: the buffer the lexer reads. `Lexer` keeps `AbstractBuffer&` (src/lexer/lexer.h), so
    // the buffer outlives the analysis: it is freed after the lexer, before the module
    StringBuffer* reader = nullptr;
    // owned: the analyser sema ran on `mod`, nullptr when the module did not parse
    SemanticAnalyser* sema = nullptr;
    // the records of the parser first, then the ones of sema
    Array<Diagnostic> diagnostics;
    // the module was parsed and sema ran on it (`parsed` false: a parse error, a read error or a
    // recursion error)
    bool parsed = false;
    // a path or a read error, which the tools turn into an isError result
    std::string error;
    // the index of the file was built (`outline`, `show`): the workspace holds it, keyed by this
    // analysis (see Workspace::symbol_index)
    bool indexed = false;

    bool ok() const { return error.empty(); }
};

class Workspace
{
  public:
    // the files of `root` are looked up in the imports of `root` itself, and the modules the
    // register VM provides without a source (rvm::provides_module) are bound as modules of
    // unknown content
    explicit Workspace(std::string root);
    Workspace(Workspace const&) = delete;
    Workspace& operator=(Workspace const&) = delete;

    // frees the analysers, the lexers and the modules of every entry (the analyser first: it
    // refers to the nodes of the module)
    ~Workspace();

    // the analysis of `path`: read, parsed and analysed on the first use, again when the file
    // changed on the disk (its mtime or its size). Never throws: a path outside the root, a file
    // that cannot be read and an input nested too deeply are an analysis with `error` set
    //
    // The analysis of a path the workspace refuses is kept as the entry of that path: the second
    // call answers the same refusal from the cache
    FileAnalysis const& file(std::string const& path);

    // the root the paths are confined to and looked up in
    std::string const& root() const { return root_dir; }

    // the root as the disk sees it: `weakly_canonical(root_dir)`, so a root reached through a link
    // is confined and looked up under its target
    std::string canonical_root() const;

    // the extra import path the server was given (`lython mcp --path`)
    void add_import_path(std::string const& path);

    // the dial of the analyses of the workspace (docs/mode.rst): the mode, the features and the
    // code overrides `lython mcp --mode`, `--feature`, `--enable-code`, `--disable-code` and the
    // pyproject.toml of the root resolved. Set before the first analysis: an entry already cached
    // keeps the options it was analysed with
    AnalysisOptions options;

    // the import paths the modules of the index are looked up in: the canonical root and every
    // `--path` the server was given, in that order
    std::vector<std::string> import_search() const;

    // the paths of every `.py` / `.ly` file of the root, sorted, as `diagnostics` walks them
    std::vector<std::string> python_files() const;

  private:
    struct Entry {
        FileAnalysis analysis;
        // the analysis is in the cache (false: a failed path, a file that cannot be read)
        bool cached = false;
    };

    // the analysis of `path` as the caller addressed it: the confined path, the cache and the
    // entry of that path (nullptr when the entry is not in the cache)
    FileAnalysis const& analyse(std::string const& path, std::string& confined);
    // read, parse and analyse `confined` into `entry->analysis` (the entry is dropped first)
    void read_and_analyse(Entry& entry, std::string const& confined);

    // the index of `path`, built on the first use and kept beside the analysis it was built from
    // (`outline`, `show`): rebuilt whenever the file is analysed again
  public:
    SymbolIndex const& symbol_index(std::string const& path);

    // the index of the usage tracing tools (src/tooling): one per request, never cached.
    //
    // The file the call names is parsed and analysed by the index itself (its own `ImportLib`, so
    // the modules it reads are the modules of the index and the cache never frees them), its
    // imports are loaded and its symbol table and call graph are built. The imports are looked up
    // in the canonical root and in the extra import paths of the server (`--path`), never in the
    // working directory of the process: an import of a file of the root cannot reach out of it.
    //
    // Throws when the workspace refuses the path (the message of the analysis) and when the module
    // of the file could not be parsed at all. A file that parsed with syntax errors is indexed too
    // (`ModuleSource::error` says the index is partial, the tools answer it with `"error": true`)
    std::unique_ptr<tooling::SourceIndex> index(std::string const& path);

    // the symbol of `name` over the files of the workspace, matched on its trailing segments
    // (`C.m`, `mod.C.m` and `pkg.mod.C.m` find the same symbol). A name two files hold resolves
    // to the first one the workspace walked
    //
    // The analysis the symbol was found in is returned beside it (`analysis`): the caller reads
    // the index and the source lines out of that one, never out of `file(path)` again (the file
    // may have changed on the disk in between, and then the analysis - and with it the entry -
    // was freed and made again)
    SymbolEntry const* resolve_symbol(std::string const& name, FileAnalysis const*& analysis);

  private:

    std::string root_dir;
    std::unordered_map<std::string, Entry> entries;
    // the extra import paths the server was given (`lython mcp --path`), the ones the index looks
    // its imports up in beside the root
    std::vector<std::string> import_dirs;
    // the index of every analysis that was indexed, keyed by the analysis it was built from
    // (a file analysed again gets a new analysis and a new index; the one of the analysis that
    // was freed is dropped here)
    std::unordered_map<FileAnalysis const*, std::unique_ptr<SymbolIndex>> indexes;
    // the extra import paths of the workspace (`--path`, the `python-path` of pyproject.toml)
    std::vector<std::string> import_paths;
};

}  // namespace mcp
}  // namespace lython