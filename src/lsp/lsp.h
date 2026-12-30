#pragma once

//
// The language server protocol of `lython lsp`: the positions, the documents and the language
// methods of the server.
//
//  * the positions: LSP counts lines from 0 and columns in UTF-16 code units, lython counts
//    lines from 1 and columns in bytes. `lsp_position` / `lsp_range` / `lython_position` convert
//    one to the other, in one place (src/lsp/positions.cpp)
//  * the documents: `DocumentStore` holds the open documents (their text, their version), the
//    modules sema analysed (`Document`) and the diagnostics of each of them, so that a request
//    can be answered without re-reading the file on the disk
//  * the language methods: `textDocument/hover` (the type of the name under the cursor and the
//    docstring of its definition, as markdown). The type of a name is the one sema stored on the
//    node, so the hover is about the scope the name was resolved in (a local, a parameter or a
//    method of the same name as a module function shows its own type); the type of a `def` / `class`
//    is the one sema bound to that definition
//
// The methods are registered on the dispatcher of the transport (`register_lsp_methods`,
// src/cli/commands/tooling.cpp): the server itself stays the JSON-RPC transport.
//
// The documents are read through `textDocument/didOpen`, `textDocument/didChange` (full sync:
// the last change of `contentChanges` holds the whole document) and `textDocument/didClose`,
// which the store answers (`register_document_methods`, src/lsp/documents.cpp); the diagnostics
// of a document are published with `textDocument/publishDiagnostics`.
//

#include <functional>
#include <memory>
#include <string>

#include "ast/nodes.h"
#include "diagnostics.h"
#include "jsonrpc/jsonrpc.h"
#include "lsp/positions.h"
#include "sema/importlib.h"
#include "sema/sema.h"

namespace lython {

// --------------------------------------------------------------------------------------------
// Positions

// a lython location: a 1 based line and a 0 based column in bytes (the four location attributes
// of the AST nodes, see DiagnosticRange)
struct LythonPosition {
    int line = 1;
    int col  = 0;
};

// an LSP position: a 0 based line and a 0 based column in UTF-16 code units
struct LspPosition {
    int line      = 0;
    int character = 0;
};

// an LSP range: two LSP positions
struct LspRange {
    LspPosition start;
    LspPosition end;
};

// the position of a lython location as an LSP position (false when the location is unknown)
bool lsp_position(LythonPosition const& position, std::string const& text, LspPosition& out);
// the LSP range of a lython range (false when its start is unknown)
bool lsp_range(DiagnosticRange const& range, std::string const& text, LspRange& out);

// the lython location of an LSP position (false when the position is outside the document)
bool lython_position(LspPosition const& position, std::string const& text, LythonPosition& out);

// the position as a JSON object ({"line": n, "character": m})
jsonrpc::Value position_json(LspPosition const& position);
// a range as a JSON object ({"start": ..., "end": ...}), null when the range is unknown
jsonrpc::Value range_json(DiagnosticRange const& range, std::string const& text);

// the LSP severity of a lython severity: 1 error, 2 warning, 3 information, 4 hint
int lsp_severity(Severity severity);

// a lython diagnostic as an LSP Diagnostic: {"range": {"start", "end"} (0 based lines, UTF-16
// columns of `text`), "severity": 1..4, "code", "source": "lython", "message"}. A diagnostic
// without a location is put at the start of the document (an LSP Diagnostic needs a range)
jsonrpc::Value lsp_diagnostic_json(Diagnostic const& diagnostic, std::string const& text);

// --------------------------------------------------------------------------------------------
// The documents

// the analysis of one document: the module sema analysed (owned, it keeps the nodes the
// analyser made), its analyser (the bindings of its names) and its diagnostics
struct Document {
    std::unique_ptr<Module>          mod;
    std::unique_ptr<SemanticAnalyser> sema;
    Array<Diagnostic>                diagnostics;
    // the text of the document, as the client sent it (the ranges are converted with it)
    std::string text;
};

// the documents the server holds: the open ones (their text and their version) and the analysis
// of each of them. `textDocument/didOpen` and `textDocument/didChange` (re)analyse a document,
// every other request reads it
class DocumentStore
{
  public:
    DocumentStore();
    DocumentStore(DocumentStore const&) = delete;
    DocumentStore& operator=(DocumentStore const&) = delete;

    // the text of a document ("" when it is not open), and whether it is open
    std::string text(String const& uri) const;
    bool        is_open(String const& uri) const;

    // open or change a document: `version` is the version the client sent (-1 when it has none).
    // The document is parsed and analysed here; the diagnostics of the analysis are the ones the
    // server publishes
    void open(String const& uri, std::string text, int version);

    // forget a document (textDocument/didClose)
    void close(String const& uri);

    // the analysis of a document (nullptr when it is not open or was never analysed)
    Document const* document(String const& uri) const;

    // the diagnostics of a document, in the order sema sorted them
    Array<Diagnostic> const& diagnostics(String const& uri) const;

    // the paths the modules are looked up in (the import paths of the analysis)
    void          add_import_path(String const& path);
    Array<String> import_paths() const;

    // the analysis of a document: the modules it imported are analysed by its own importer, the
    // modules of the register VM bound without a source (rvm::provides_module)
    void set_runtime_module(std::function<bool(std::string const&)> provides);

    // where the server publishes the diagnostics of a document that was opened or changed
    // (`textDocument/publishDiagnostics`); null: they are not published
    std::function<void(String const& uri, Array<Diagnostic> const& diagnostics)> on_diagnostics;

    // the parameters of `textDocument/publishDiagnostics` of a document ({"uri": ...,
    // "diagnostics": [...]}): what a client that wants the notifications itself sends. Each
    // diagnostic is an LSP Diagnostic (lsp_diagnostic_json); `text` is the text of the document,
    // the ranges are converted with it
    static jsonrpc::Value publish_diagnostics_params(String const&             uri,
                                                     Array<Diagnostic> const& diagnostics,
                                                     std::string const&       text);

  private:
    struct Entry {
        // the uri of the document, as the client sent it (the name of its source)
        String uri;
        // the text of the document, as the client sent it
        std::string text;
        // the version of the client (-1 when it has none)
        int version = -1;
        // the analysis of the text above (nullptr: not analysed yet)
        std::unique_ptr<Document> document;
        // where the diagnostics of this document are published (null: nowhere)
        std::function<void(String const& uri, Array<Diagnostic> const& diagnostics)> publish;
    };

    // parse, analyse and keep the diagnostics of `entry`
    void analyse(Entry& entry);

    // the diagnostics of a document the store just analysed, published when the server has
    // somewhere to publish them
    friend void publish_diagnostics(String const& uri, Entry const& entry);

    // the documents, in the order they were opened
    Array<std::pair<String, Entry>> documents;

    // the modules the analysis imports: one for the store, so that the documents of the server
    // do not share a cache with the rest of the process (ImportLib::instance())
    std::unique_ptr<ImportLib> imports;

    // the modules provided by the runtime without a source sema can read (the native modules of
    // the register VM): an import of one binds it as a module of unknown content
    std::function<bool(std::string const&)> runtime_module;
};

// --------------------------------------------------------------------------------------------
// The language methods

// the capabilities of the server: what the client may send
jsonrpc::Value lsp_capabilities();

// register the language methods of the server on a dispatcher (textDocument/hover, ...)
void register_lsp_language_methods(jsonrpc::Dispatcher& dispatcher, DocumentStore& store);

// register the notifications that keep the store up to date (textDocument/didOpen, didChange,
// didClose). They publish the diagnostics of the document they changed with `publish`
void register_document_methods(jsonrpc::Dispatcher& dispatcher,
                               DocumentStore&       store,
                               std::function<void(String const& uri, Array<Diagnostic> const& diagnostics)>
                                   publish);

// --------------------------------------------------------------------------------------------
// The requests

// textDocument/hover: the type of the name under the cursor and the docstring of its definition
// (markdown). Null when there is nothing to show
jsonrpc::Value hover(DocumentStore& store, jsonrpc::Value const& params);

}  // namespace lython