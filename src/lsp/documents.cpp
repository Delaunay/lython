// The documents of the language server: the open documents (their text, their version), the
// modules sema analysed and their diagnostics.

#include "lsp/lsp.h"

#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "sema/importlib.h"
#include "sema/sema.h"
#include "utilities/strings.h"

namespace lython {

namespace {

std::string std_string(String const& text) {
    return std::string(text.data(), text.size());
}

}  // namespace

// --------------------------------------------------------------------------------------------
// The analysis of a document

void DocumentStore::analyse(Entry& entry) {
    entry.document.reset();

    String uri(entry.text.data(), entry.text.size());
    // a document is read from its text, not from the disk: the client may have unsaved changes
    StringBuffer reader(entry.text, uri);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();

    // the diagnostics of the parser and of sema are one list of records
    Array<Diagnostic> diagnostics = parser.diagnostics();

    std::unique_ptr<Document> document(new Document());
    document->mod.reset(mod);
    document->text = entry.text;

    // the modules of the register VM have no source sema can read
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };

    std::unique_ptr<SemanticAnalyser> sema(new SemanticAnalyser());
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
            analyse(entry.second);
            return;
        }
    }
    Entry opened;
    opened.text    = std::move(text);
    opened.version = version;
    documents.emplace_back(std::string(uri.data(), uri.size()), std::move(opened));
    analyse(documents.back().second);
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
    ImportLib::instance()->add_to_path(path);
}

Array<String> DocumentStore::import_paths() const {
    return ImportLib::instance()->paths();
}

}  // namespace lython