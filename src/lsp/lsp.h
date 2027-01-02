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
//  * the navigation: `textDocument/definition` and `textDocument/references`
//    (src/lsp/navigation.cpp)
//    answer the definition the word under the cursor is bound to, and the places where that
//    definition is used. The word is read by the same pass the hover reads it with, and a binding
//    whose value belongs to another module (an import) is answered from that module
//  * the outline and the highlights: `textDocument/documentSymbol` (the hierarchical outline of
//    the document) and `textDocument/documentHighlight` (the ranges of the word under the cursor
//    that the same name has in the document) (src/lsp/symbols.cpp)
//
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

// the path of a `file://` uri, its `%XX` escapes decoded; empty for any other uri (the uri of a
// document is the name of its source: the directory of that path is where its imports are looked
// for)
std::string std_file_path(String const& uri);

// the position of a lython location as an LSP position (false when the location is unknown)
bool lsp_position(LythonPosition const& position, std::string const& text, LspPosition& out);
// the LSP range of a lython range (false when its start is unknown)
bool lsp_range(DiagnosticRange const& range, std::string const& text, LspRange& out);
// the same with the lines of `text` split once by the caller (many ranges of one document)
bool lsp_position(LythonPosition const& position, std::string const& text, Lines const& lines,
                  LspPosition& out);
bool lsp_range(DiagnosticRange const& range, std::string const& text, Lines const& lines,
               LspRange& out);

// the lython location of an LSP position (false when the position is outside the document)
bool lython_position(LspPosition const& position, std::string const& text, LythonPosition& out);

// the position as a JSON object ({"line": n, "character": m})
jsonrpc::Value position_json(LspPosition const& position);
// a range as a JSON object ({"start": ..., "end": ...}), null when the range is unknown
jsonrpc::Value range_json(DiagnosticRange const& range, std::string const& text);
jsonrpc::Value range_json(DiagnosticRange const& range, std::string const& text,
                          Lines const& lines);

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

    // the uris of the open documents, in the order they were opened (textDocument/references
    // looks the uses of a definition up in every document the server holds)
    Array<String> opened_uris() const;

    // the diagnostics of a document, in the order sema sorted them
    Array<Diagnostic> const& diagnostics(String const& uri) const;

    // the paths the modules are looked up in (the import paths of the analysis)
    void          add_import_path(String const& path);
    Array<String> import_paths() const;

    // the file a module the analysis imported was read from, empty when the server did not read
    // it (a module of the runtime, a module that was not found). The AST of an imported module is
    // owned by the importer, so its ranges are converted with that file, not with the text of the
    // client (textDocument/definition answers a definition of another module from that module)
    std::string module_file(String const& name) const;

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

// the word under the cursor: the node it is about, its identifier, its range in the document and
// what it is (a parameter of a definition, a word of an import statement). One definition, in the
// two translation units that read the word (src/lsp/hover.cpp for the hover, src/lsp/navigation.cpp
// for the definition and the references): the hover and the navigation must answer the same word
struct NameHit {
    // the node under the cursor: a `Name`, an `Attribute`, the `FunctionDef` / `ClassDef` whose
    // name is under the cursor, or the import statement a word of an import is on
    Node const* node = nullptr;
    // the identifier the word is: the name of a name or of an attribute, the name of a definition,
    // the name of a parameter, the word of an import
    StringRef id;
    // the range of the word in the document (lython: lines from 1, columns in bytes)
    DiagnosticRange range;
    // the word is the name of a parameter of the definition `node`
    bool parameter = false;
    // the word is a word of an import statement (`import m`, `from m import x`, `from m import x
    // as y`): it names a module or a name of that module, not a name of this document
    bool imported_word = false;
    // the word is the name of the module an import names (`import m`, `from m import x`): it is
    // answered by the module itself, not by the name the import binds. False for the names of an
    // import and for their aliases, which are answered by the definition they bind
    bool module_word = false;

    // the kinds of the words `name_at` reads, ordered from the strongest to the weakest: a word
    // of an import is answered by the import whatever else is on the line, the name of a
    // definition by the definition it names, an attribute by the attribute, a `Name` last of all
    // (a `Name` is a use, the others are declarations). Of one kind the smallest word wins
    enum WordKinds : int {
        Import     = 0,
        Definition = 1,
        Attribute  = 2,
        Name       = 3,
        Count      = 4,
    };
    // the kind of the word the pass read (`WordKinds::Count`: no word yet) and its width in
    // bytes: the two together order the candidates of the line
    int kind        = WordKinds::Count;
    int found_width = 0;
};

// the word under the cursor of a module at a lython location (a line from 1, a column in bytes):
// the innermost name that covers it, the attribute of an `Attribute`, the name of a `def` /
// `class`, a parameter on the line of its `def`, or a word of an import statement on that line
NameHit name_at(Module* mod, bool analysed, LythonPosition const& position,
                std::string const& text);

// textDocument/hover: the type of the name under the cursor and the docstring of its definition
// (markdown). Null when there is nothing to show
jsonrpc::Value hover(DocumentStore& store, jsonrpc::Value const& params);

// textDocument/definition: the definition of the word under the cursor, as an LSP Location
// ({"uri": ..., "range": ...}). The answer is always an array: one location for one definition,
// several for a name bound to more than one definition. Null (not an empty array) when the word
// is not bound to a definition the server can locate
jsonrpc::Value definition(DocumentStore& store, jsonrpc::Value const& params);

// textDocument/references: the locations of every reference of the word under the cursor, as an
// array of LSP Locations. `params.context.includeDeclaration` (false when it is absent) adds the
// definition itself to the answer. Null when the word is not bound
jsonrpc::Value references(DocumentStore& store, jsonrpc::Value const& params);

// textDocument/documentSymbol: the hierarchical outline of the document, as an array of LSP
// DocumentSymbols ({"name", "kind", "range", "selectionRange", "children"}). The definitions of
// the module body first, the members of a class right after the class itself and the definitions
// of a function body nested in one; the bodies of the functions are read one level deep and no
// deeper. Null when the document has no definition of its own
jsonrpc::Value document_symbol(DocumentStore& store, jsonrpc::Value const& params);

// textDocument/documentHighlight: the ranges of the word under the cursor that the same name has
// in the document, as an array of {"range", "kind"} (1 read, 2 write, 3 the declaration itself).
// The word under the cursor is answered first, then the rest of the document. Null when the
// request carries no position or the word has no highlight
jsonrpc::Value document_highlight(DocumentStore& store, jsonrpc::Value const& params);

}  // namespace lython