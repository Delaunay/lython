// The documents of the language server: the open documents (their text, their version), the
// modules sema analysed and their diagnostics.

#include "lsp/lsp.h"

#include "diagnostics_json.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "os/files.h"
#include "sema/importlib.h"
#include "sema/sema.h"
#include "utilities/strings.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <ranges>
#include <string>
#include <vector>

namespace lython {

namespace {

std::string std_string(String const& text) {
    return std::string(text.data(), text.size());
}

// the path of a `file://` uri, empty for any other uri (the uri of a document is the name of its
// source: the directory of that path is where its imports are looked for)
std::string std_file_path(String const& uri) {
    std::string const text  = std_string(uri);
    std::string const scheme = "file://";
    if (text.size() <= scheme.size() || text.compare(0, scheme.size(), scheme) != 0) {
        return std::string();
    }
    std::string const path = text.substr(scheme.size());
    // a uri escapes the characters that would end it: `#` and `?` (see file_uri of navigation.cpp)
    static char const hex[] = "0123456789ABCDEF";
    auto const digit = [](char c) -> int {
        char const* found = std::strchr(hex, static_cast<unsigned char>(c));
        return found != nullptr ? int(found - hex) : -1;
    };
    std::string unescaped;
    for (std::size_t i = 0; i < path.size(); i++) {
        if (path[i] == '%' && i + 2 < path.size()) {
            int const high = digit(path[i + 1]);
            int const low  = digit(path[i + 2]);
            if (high >= 0 && low >= 0) {
                unescaped += static_cast<char>((high << 4) | low);
                i += 2;
                continue;
            }
        }
        unescaped += path[i];
    }
    return unescaped;
}

}  // namespace

// --------------------------------------------------------------------------------------------
// The analysis of a document

DocumentStore::DocumentStore(): imports(new ImportLib()) {
    // the modules of the register VM have no source sema can read: an import of one binds it as a
    // module of unknown content
    set_runtime_module([](std::string const& name) {
        return rvm::provides_module(name);
    });
}

void DocumentStore::analyse(Entry& entry) {
    entry.document.reset();

    // the directory of the document is an import path: a client opens `main.py` of a workspace
    // and `from greeter import greet` of that workspace reads `greeter.py` next to it, the way
    // python reads it from the directory of the script it runs. The uri of a document is the name
    // of its source, so the directory of that name is where its imports are looked for
    std::string const directory = std_file_path(entry.uri);
    if (!directory.empty()) {
        std::string const parent = std::filesystem::path(directory).parent_path().string();
        add_import_path(String(parent.c_str()));
    }

    // a document is read from its text, not from the disk: the client may have unsaved changes
    StringBuffer reader(entry.text, entry.uri);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();

    // the diagnostics of the parser and of sema are one list of records
    Array<Diagnostic> diagnostics = parser.diagnostics();

    std::unique_ptr<Document> document(new Document());
    document->mod.reset(mod);
    document->text = entry.text;

    // the document is analysed with the importer of the store: its modules are not shared with
    // the rest of the process (ImportLib::instance())
    std::unique_ptr<SemanticAnalyser> sema(new SemanticAnalyser(imports.get()));
    sema->exec(mod, 0);
    for (Diagnostic const& diagnostic: sema->diagnostics(&lex)) {
        diagnostics.push_back(diagnostic);
    }
    document->diagnostics = std::move(diagnostics);
    document->sema        = std::move(sema);

    entry.document = std::move(document);
}

// --------------------------------------------------------------------------------------------
// The store

std::string DocumentStore::text(String const& uri) const {
    for (auto const& entry: documents) {
        if (entry.first == uri) {
            return entry.second.text;
        }
    }
    return std::string();
}

bool DocumentStore::is_open(String const& uri) const {
    for (auto const& entry: documents) {
        if (entry.first == uri) {
            return true;
        }
    }
    return false;
}

void DocumentStore::open(String const& uri, std::string text, int version) {
    for (auto& entry: documents) {
        if (entry.first == uri) {
            entry.second.text    = std::move(text);
            entry.second.version = version;
            entry.second.publish = on_diagnostics;
            analyse(entry.second);
            publish_diagnostics(uri, entry.second);
            return;
        }
    }
    Entry opened;
    opened.uri     = uri;
    opened.text    = std::move(text);
    opened.version = version;
    opened.publish = on_diagnostics;
    documents.emplace_back(std::string(uri.data(), uri.size()), std::move(opened));
    analyse(documents.back().second);
    publish_diagnostics(uri, documents.back().second);
}

void DocumentStore::close(String const& uri) {
    for (std::size_t i = 0; i < documents.size(); i++) {
        if (documents[i].first == uri) {
            documents.erase(documents.begin() + std::ptrdiff_t(i));
            return;
        }
    }
}

Document const* DocumentStore::document(String const& uri) const {
    for (auto const& entry: documents) {
        if (entry.first == uri) {
            return entry.second.document.get();
        }
    }
    return nullptr;
}

Array<String> DocumentStore::opened_uris() const {
    Array<String> uris;
    for (auto const& entry: documents) {
        uris.push_back(entry.first);
    }
    return uris;
}

Array<Diagnostic> const& DocumentStore::diagnostics(String const& uri) const {
    static Array<Diagnostic> none;
    for (auto const& entry: documents) {
        if (entry.first == uri) {
            return entry.second.document != nullptr ? entry.second.document->diagnostics : none;
        }
    }
    return none;
}

void DocumentStore::add_import_path(String const& path) {
    imports->add_to_path(path);
}

Array<String> DocumentStore::import_paths() const {
    return imports->paths();
}

std::string DocumentStore::module_file(String const& name) const {
    // the file the importer read the module from: the same file its diagnostics are reported at,
    // and the file the ranges of its AST are about
    return imports->module_file(name);
}

std::string DocumentStore::lookup_module_file(String const& name) const {
    namespace fs = std::filesystem;
    // a module of the runtime (the modules of the register VM, its frozen modules): the file the
    // host gives it, when the host gives one
    if (imports->is_runtime_module(name)) {
        return module_file(name);
    }
    // the directories a module is looked up in: the working directory of the process first (the
    // importer looks there first too, ImportLib::lookup_module), then the import paths of the
    // store, in the order they were added
    std::vector<std::string> directories;
    std::error_code          err;
    std::string cwd;
    if (files::getcwd(cwd) == 0 && !cwd.empty()) {
        directories.push_back(cwd);
    }
    for (String const& path: imports->paths()) {
        std::string const directory = std_string(path);
        if (!directory.empty() &&
            std::find(directories.begin(), directories.end(), directory) == directories.end()) {
            directories.push_back(directory);
        }
    }
    for (String const& path: import_paths()) {
        std::string const directory = std_string(path);
        if (!directory.empty() &&
            std::find(directories.begin(), directories.end(), directory) == directories.end()) {
            directories.push_back(directory);
        }
    }
    // the module is a dotted path: `a.b` is `a/b.py` or `a/b/__init__.py`
    std::vector<std::string> fragments;
    std::string const        dotted = std_string(name);
    std::size_t              begin  = 0;
    while (true) {
        std::size_t const dot = dotted.find('.', begin);
        fragments.push_back(dot == std::string::npos ? dotted.substr(begin)
                                                    : dotted.substr(begin, dot - begin));
        if (dot == std::string::npos) {
            break;
        }
        begin = dot + 1;
    }
    if (fragments.empty()) {
        return std::string();
    }
    for (std::string const& directory: directories) {
        fs::path candidate = fs::path(directory);
        for (std::string const& fragment: fragments) {
            candidate /= fragment;
        }
        fs::path source = candidate;
        source += ".py";
        if (fs::is_regular_file(source, err)) {
            return source.string();
        }
        fs::path package = candidate;
        package /= "__init__.py";
        if (fs::is_regular_file(package, err)) {
            return package.string();
        }
    }
    return std::string();
}

void DocumentStore::set_runtime_module(std::function<bool(std::string const&)> provides) {
    runtime_module = std::move(provides);
    imports->runtime_module = [this](String const& name) {
        return runtime_module && runtime_module(std_string(name));
    };
}

// --------------------------------------------------------------------------------------------
// The notifications of the documents
//
// The documents are synchronised in full: `textDocument/didChange` carries the whole document in
// its last change (the server declared `textDocumentSync: 1`). The imported modules are analysed
// by the importer of the store and are not invalidated when a document changes: an import that
// a change adds is read on the next analysis, the modules already read keep their analysis.

namespace {

// the uri of `params.textDocument.uri` ("" when there is none)
std::string document_uri(jsonrpc::Value const& params) {
    jsonrpc::Value const* text_document = params.find("textDocument");
    if (text_document == nullptr || !text_document->is_object()) {
        return std::string();
    }
    jsonrpc::Value const* uri = text_document->find("uri");
    return uri != nullptr && uri->is_string() ? uri->as_string() : std::string();
}

// the version of `params.textDocument.version` (-1 when it has none)
int document_version(jsonrpc::Value const& params) {
    jsonrpc::Value const* text_document = params.find("textDocument");
    if (text_document == nullptr || !text_document->is_object()) {
        return -1;
    }
    jsonrpc::Value const* version = text_document->find("version");
    return version != nullptr && version->is_int() ? int(version->as_int()) : -1;
}

// the whole document of a `textDocument/didChange`: the text of its last change (the server
// synchronises the documents in full), "" when the change carries no text
std::string changed_text(jsonrpc::Value const& params) {
    jsonrpc::Value const* changes = params.find("contentChanges");
    if (changes == nullptr || !changes->is_array() || changes->as_array().empty()) {
        return std::string();
    }
    jsonrpc::Value const& last = changes->as_array().back();
    jsonrpc::Value const* text = last.find("text");
    return text != nullptr && text->is_string() ? text->as_string() : std::string();
}

}  // namespace

int lsp_severity(Severity severity) {
    switch (severity) {
    case Severity::Error: return 1;
    case Severity::Warning: return 2;
    case Severity::Info: return 3;
    case Severity::Hint: return 4;
    }
    return 1;
}

jsonrpc::Value lsp_diagnostic_json(Diagnostic const& diagnostic, std::string const& text) {
    jsonrpc::Value range = range_json(diagnostic.range, text);
    if (range.is_null()) {
        range = range_json(DiagnosticRange::of(1, 0, 0), text);
    }
    jsonrpc::Object members;
    members.emplace_back("range", std::move(range));
    members.emplace_back("severity", jsonrpc::Value(lsp_severity(diagnostic.severity)));
    members.emplace_back("code", jsonrpc::Value(std_string(diagnostic.code)));
    members.emplace_back("source", jsonrpc::Value("lython"));
    members.emplace_back("message", jsonrpc::Value(std_string(diagnostic.message)));
    return jsonrpc::Value(std::move(members));
}

jsonrpc::Value DocumentStore::publish_diagnostics_params(String const&             uri,
                                                         Array<Diagnostic> const& diagnostics,
                                                         std::string const&       text) {
    jsonrpc::Array lsp_diagnostics;
    for (Diagnostic const& diagnostic: diagnostics) {
        lsp_diagnostics.push_back(lsp_diagnostic_json(diagnostic, text));
    }
    jsonrpc::Object members;
    members.emplace_back("uri", jsonrpc::Value(std_string(uri)));
    members.emplace_back("diagnostics", jsonrpc::Value(std::move(lsp_diagnostics)));
    return jsonrpc::Value(std::move(members));
}

void publish_diagnostics(String const& uri, DocumentStore::Entry const& entry) {
    // the callback is set by the server (register_document_methods): a store used in process (the
    // tests, an embedding) simply does not publish
    if (!entry.publish) {
        return;
    }
    entry.publish(uri, entry.document != nullptr ? entry.document->diagnostics : Array<Diagnostic>());
}

void register_document_methods(jsonrpc::Dispatcher& dispatcher,
                               DocumentStore&       store,
                               std::function<void(String const& uri, Array<Diagnostic> const& diagnostics)>
                                   publish) {
    store.on_diagnostics = std::move(publish);

    // textDocument/didOpen: the document the client opened, as it sent it
    dispatcher.register_method("textDocument/didOpen", [&store](jsonrpc::Value const& params) {
        std::string uri = document_uri(params);
        if (uri.empty()) {
            throw jsonrpc::InvalidParams("textDocument/didOpen: no textDocument.uri");
        }
        jsonrpc::Value const* text_document = params.find("textDocument");
        jsonrpc::Value const* text = text_document != nullptr ? text_document->find("text") : nullptr;
        store.open(String(uri.c_str()), text != nullptr && text->is_string() ? text->as_string()
                                                                            : std::string(),
                   document_version(params));
        return jsonrpc::Value();
    });

    // textDocument/didChange: the whole document of its last change
    dispatcher.register_method("textDocument/didChange", [&store](jsonrpc::Value const& params) {
        std::string uri = document_uri(params);
        if (uri.empty()) {
            throw jsonrpc::InvalidParams("textDocument/didChange: no textDocument.uri");
        }
        if (!store.is_open(String(uri.c_str()))) {
            // a change of a document that was never opened: the client did not send a didOpen
            return jsonrpc::Value();
        }
        store.open(String(uri.c_str()), changed_text(params), document_version(params));
        return jsonrpc::Value();
    });

    // textDocument/didClose: the document is forgotten
    dispatcher.register_method("textDocument/didClose", [&store](jsonrpc::Value const& params) {
        std::string uri = document_uri(params);
        if (!uri.empty()) {
            store.close(String(uri.c_str()));
        }
        return jsonrpc::Value();
    });
}

}  // namespace lython
