// The outline and the highlights of the language server: `textDocument/documentSymbol` and
// `textDocument/documentHighlight`.
//
// Both answer about the document the client opened, from the text the client sent:
//
//  * `documentSymbol` answers the hierarchical outline of the document, as an array of LSP
//    DocumentSymbols: the definitions of the module body (functions, classes, the variables the
//    module binds, the imports), the members of a class right after the class itself, and the
//    definitions of a function body nested in one. The bodies of the functions are read one level
//    deep and no deeper, so a document nested too deeply cannot make the walk overflow the stack;
//  * `documentHighlight` answers the ranges of the word under the cursor that the same name has in
//    the document, each with its kind (1 read, 2 write, 3 for the declaration itself). The word is
//    read by the same pass the hover and the navigation read it with (`name_at`), and the ranges
//    are the words of the source: the name of a `def` / `class` is looked for after its keyword,
//    the attribute of `pt.x` after the dot.
//
// The words of the source are looked for with the same rules as the navigation (src/lsp/
// navigation.cpp): a word is a whole word of the line it is on, and the word of a definition is
// looked for after the keyword that introduces it.

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include "ast/nodes.h"
#include "jsonrpc/jsonrpc.h"
#include "lsp/lsp.h"
#include "tooling/module.h"
#include "utilities/strings.h"

namespace lython {
namespace {

std::string std_string(String const& text) {
    return std::string(text.data(), text.size());
}

// --------------------------------------------------------------------------------------------
// The words of the source

// a character of an identifier: a word of the source is looked for as a whole word
bool is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// the range of the whole word `word` of the line `lineno` of `text`, looked for from the column
// `from` (unknown: the word is not on the line, or not as a whole word from there). A word inside
// another word is not the word: `greet` of `greeting` is not found
DiagnosticRange word_range(std::string const& line, int lineno, std::string_view word,
                           std::size_t from = 0) {
    DiagnosticRange out = DiagnosticRange();
    if (lineno < 1 || word.empty()) {
        return out;
    }
    std::size_t at = from <= line.size() ? line.find(word, from) : std::string::npos;
    while (at != std::string::npos) {
        bool const before = at > 0 && is_word_char(line[at - 1]);
        bool const after  = at + word.size() < line.size() && is_word_char(line[at + word.size()]);
        if (!before && !after) {
            out.lineno         = lineno;
            out.col_offset     = int(at);
            out.end_lineno     = lineno;
            out.end_col_offset = int(at) + int(word.size());
            return out;
        }
        at = line.find(word, at + 1);
    }
    return out;
}

// the word of the keyword that introduces a definition, in bytes: the name of a `def` / `class` is
// looked for after it, so that `def f` does not take the `f` of `def` and `class s` does not take
// the `s` of `class` (the same rule as the hover and the navigation)
std::size_t keyword_width(Node const* definition) {
    if (definition == nullptr) {
        return 0;
    }
    if (definition->kind == NodeKind::ClassDef) {
        return 5;  // "class"
    }
    FunctionDef const* def = definition->kind == NodeKind::FunctionDef
                                 ? static_cast<FunctionDef const*>(definition)
                                 : nullptr;
    return def != nullptr && def->async ? 10 : 3;  // "def", "async def"
}

// --------------------------------------------------------------------------------------------
// The ranges of the words

// the range of the word of a definition: the name of a `def` / `class` (looked for after its
// keyword, the statement is more than its name), the target of an assignment, the word of an
// import. The word is looked for on the line of the definition, in the text of the document that
// holds it (unknown: the node carries no range, or its word is not a word of that line)
DiagnosticRange definition_word_range(Node const* definition, std::string const& text,
                                      Lines const& lines) {
    if (definition == nullptr) {
        return DiagnosticRange();
    }
    DiagnosticRange const range = DiagnosticRange::of(definition);
    if (!range.known()) {
        return DiagnosticRange();
    }
    std::string word;
    if (definition->kind == NodeKind::FunctionDef || definition->kind == NodeKind::ClassDef) {
        Identifier const& named = definition->kind == NodeKind::FunctionDef
                                      ? cast<FunctionDef>(definition)->name
                                      : cast<ClassDef>(definition)->name;
        word = std_string(str(named));
        std::size_t const after =
            std::size_t(std::max(range.col_offset, 0)) + keyword_width(definition);
        if (DiagnosticRange const found = word_range(line_text(lines, text,
                                                            std::size_t(range.lineno) - 1),
                                                     range.lineno, word, after);
            found.known()) {
            return found;
        }
        return DiagnosticRange();
    }
    // the other definitions are the statements that bind a name: the range of the statement is the
    // range of the symbol (the target of the assignment is the `Name` the walk answers)
    return range;
}

// the range of the word of a `Name`: the node carries the range of its identifier, and the word is
// the whole word of the line it is on
DiagnosticRange name_word_range(Document const* document, Lines const& lines, Name* use) {
    DiagnosticRange const range = DiagnosticRange::of(static_cast<Node const*>(use));
    if (!range.known()) {
        return DiagnosticRange();
    }
    std::string const line = line_text(lines, document->text, std::size_t(range.lineno) - 1);
    if (DiagnosticRange const found =
            word_range(line, range.lineno, std_string(str(use->id)),
                       std::size_t(std::max(range.col_offset, 0)));
        found.known()) {
        return found;
    }
    return range;
}

// the range of the word of an alias of an import: the name of `from m import x` and the alias of
// `from m import x as y`, each at the location the parser gave its own `Alias`
DiagnosticRange alias_word_range(Document const* document, StmtNode* statement, std::size_t which,
                                 bool alias) {
    if (document == nullptr || statement == nullptr) {
        return DiagnosticRange();
    }
    Array<Alias> const& names = statement->kind == NodeKind::Import
                                    ? cast<Import>(statement)->names
                                    : statement->kind == NodeKind::ImportFrom
                                          ? cast<ImportFrom>(statement)->names
                                          : Array<Alias>();
    if (which >= names.size()) {
        return DiagnosticRange();
    }
    Alias const& entry = names[which];
    Identifier const& id = alias && entry.asname.has_value() ? entry.asname.value() : entry.name;
    DiagnosticRange const found = DiagnosticRange::of(&entry);
    if (!found.known() || str(id).empty()) {
        return DiagnosticRange();
    }
    std::string const line = line_text(split_lines(document->text), document->text,
                                       std::size_t(found.lineno) - 1);
    if (DiagnosticRange const word =
            word_range(line, found.lineno, std_string(str(id)),
                       std::size_t(std::max(found.col_offset, 0)));
        word.known()) {
        return word;
    }
    return DiagnosticRange();
}

// the LSP kind of a symbol: LSP counts 1..25 (the order of the protocol, not the one of python)
int symbol_kind(NodeKind kind) {
    switch (kind) {
    case NodeKind::FunctionDef:
        return 12;  // Function
    case NodeKind::ClassDef:
        return 5;  // Class
    case NodeKind::Import:
    case NodeKind::ImportFrom:
        return 15;  // Module: an import binds a module
    case NodeKind::TypeAlias:
        return 26;  // TypeParameter
    default:
        return 13;  // Variable
    }
}

// --------------------------------------------------------------------------------------------
// The outline

// what a statement binds: the target of an `Assign` / `AugAssign` / `AnnAssign`, the target of a
// `For`, the targets of a `Delete`, the target of a `with ... as`, the names of an import, the
// names of a `global` / `nonlocal`, the name of a `type X = ...`. An `Alias` and an `Identifier`
// are not nodes of the AST: they are the words of the source the statement carries, and `node` is
// nullptr for them (the `Alias` and the `StringRef` themselves are kept)
struct BoundName {
    Node const* node  = nullptr;  // the target of the statement (a `Name`, or another expression)
    Alias const* alias = nullptr;  // the name of an import
    StringRef const* declared = nullptr;  // the name of a `global` / `nonlocal` / `type`
};

// the name a bound target carries, empty when it carries none (a target that is not a name,
// `a, b = xs`, `pt.x = 1`, is the statement that binds it and has no name of its own)
std::string bound_name(BoundName const& target) {
    if (target.alias != nullptr) {
        Identifier const& entry = target.alias->asname.has_value() ? target.alias->asname.value()
                                                                   : target.alias->name;
        return std_string(str(entry));
    }
    if (target.declared != nullptr) {
        return std_string(str(*target.declared));
    }
    if (Name const* named = target.node != nullptr
                               ? dynamic_cast<Name const*>(target.node)
                               : nullptr) {
        return std_string(str(named->id));
    }
    return std::string();
}

// the range of the word of a bound target: the word of the name it carries, looked for in the
// line the target is on (unknown: the target carries no word, or that word is not a whole word of
// the line)
DiagnosticRange bound_name_range(BoundName const& target, StmtNode* statement,
                                 std::string const& text, Lines const& lines) {
    std::string const name = bound_name(target);
    if (name.empty()) {
        return DiagnosticRange();
    }
    DiagnosticRange const range = target.alias != nullptr
                                      ? DiagnosticRange::of(target.alias)
                                      : DiagnosticRange::of(static_cast<Node const*>(statement));
    if (!range.known()) {
        return DiagnosticRange();
    }
    std::string const line = line_text(lines, text, std::size_t(range.lineno) - 1);
    if (DiagnosticRange const found =
            word_range(line, range.lineno, name, std::size_t(std::max(range.col_offset, 0)));
        found.known()) {
        return found;
    }
    return DiagnosticRange();
}

// the statements of a body, in order (a `Module` is its own body)
void body_statements(Node* node, std::vector<StmtNode*>& out) {
    if (node == nullptr) {
        return;
    }
    if (Module* mod = dynamic_cast<Module*>(node)) {
        for (StmtNode* stmt: mod->body) {
            out.push_back(stmt);
        }
        return;
    }
    if (FunctionDef* def = cast<FunctionDef>(node)) {
        for (StmtNode* stmt: def->body) {
            out.push_back(stmt);
        }
        return;
    }
    if (ClassDef* cls = cast<ClassDef>(node)) {
        for (StmtNode* stmt: cls->body) {
            out.push_back(stmt);
        }
    }
}

void bound_names(StmtNode* statement, std::vector<BoundName>& out) {
    if (statement == nullptr) {
        return;
    }
    auto names = [&](ExprNode* target) {
        if (target != nullptr) {
            out.push_back(BoundName{target, nullptr, nullptr});
        }
    };
    switch (statement->kind) {
    case NodeKind::Assign: {
        Assign* assign = cast<Assign>(statement);
        if (assign != nullptr) {
            for (ExprNode* target: assign->targets) {
                names(target);
            }
        }
        return;
    }
    case NodeKind::AnnAssign:
        names(cast<AnnAssign>(statement)->target);
        return;
    case NodeKind::AugAssign:
        names(cast<AugAssign>(statement)->target);
        return;
    case NodeKind::For:
        names(cast<For>(statement)->target);
        return;
    case NodeKind::Delete: {
        Delete* del = cast<Delete>(statement);
        if (del != nullptr) {
            for (ExprNode* target: del->targets) {
                names(target);
            }
        }
        return;
    }
    case NodeKind::With: {
        With* with = cast<With>(statement);
        if (with != nullptr) {
            for (WithItem const& item: with->items) {
                if (item.optional_vars.has_value()) {
                    names(item.optional_vars.value());
                }
            }
        }
        return;
    }
    case NodeKind::Import:
    case NodeKind::ImportFrom: {
        Array<Alias> const& aliases = statement->kind == NodeKind::Import
                                          ? cast<Import>(statement)->names
                                          : cast<ImportFrom>(statement)->names;
        for (Alias const& entry: aliases) {
            // the name an import binds is its alias when it has one, its name otherwise
            out.push_back(BoundName{nullptr, &entry, nullptr});
        }
        return;
    }
    case NodeKind::Global:
    case NodeKind::Nonlocal: {
        Array<Identifier> const& declared = statement->kind == NodeKind::Global
                                                ? cast<Global>(statement)->names
                                                : cast<Nonlocal>(statement)->names;
        for (Identifier const& name: declared) {
            out.push_back(BoundName{nullptr, nullptr, &name});
        }
        return;
    }
    case NodeKind::TypeAlias:
        out.push_back(BoundName{nullptr, nullptr, &cast<TypeAlias>(statement)->name});
        return;
    default:
        return;
    }
}

// the symbol of one statement of a body: the definition itself for a `def` / `class`, one symbol
// per name the statement binds otherwise (nullptr: the statement binds no symbol)
void symbols_of(StmtNode* statement, std::vector<jsonrpc::Value>& out, bool in_class,
                std::string const& text, Lines const& lines, int depth);

// the symbols of a body, at the depth `depth` (the bodies of the functions are read one level
// deep and no deeper)
void symbols_of_body(Node* body, std::vector<jsonrpc::Value>& out, bool in_class,
                     std::string const& text, Lines const& lines, int depth) {
    std::vector<StmtNode*> statements;
    body_statements(body, statements);
    for (StmtNode* statement: statements) {
        symbols_of(statement, out, in_class, text, lines, depth);
    }
}

void symbols_of(StmtNode* statement, std::vector<jsonrpc::Value>& out, bool in_class,
                std::string const& text, Lines const& lines, int depth) {
    // the bodies of the functions are read one level deep and no deeper: a definition of a
    // function nested in a function is not a symbol of the document
    if (statement == nullptr || depth > 1) {
        return;
    }
    // a `def` / `class` is a symbol of its own, and the definitions of its body are its children
    if (statement->kind == NodeKind::FunctionDef || statement->kind == NodeKind::ClassDef) {
        bool const function = statement->kind == NodeKind::FunctionDef;
        Identifier const& named = function ? cast<FunctionDef>(statement)->name
                                           : cast<ClassDef>(statement)->name;
        jsonrpc::Object members;
        members.emplace_back("name", jsonrpc::Value(std_string(str(named))));
        members.emplace_back("kind", jsonrpc::Value(symbol_kind(statement->kind)));
        // the range of the symbol is the word of its name: the statement is more than its name
        DiagnosticRange const word = definition_word_range(statement, text, lines);
        jsonrpc::Value const   span = range_json(word, text, lines);
        members.emplace_back("range", span);
        members.emplace_back("selectionRange", span);
        // the members of a class and the definitions of a function body, one level deep
        jsonrpc::Array children;
        symbols_of_body(statement, children, !function, text, lines, depth + 1);
        members.emplace_back("children", jsonrpc::Value(std::move(children)));
        out.push_back(jsonrpc::Value(std::move(members)));
        return;
    }
    // the other statements bind names: one symbol per name they bind
    std::vector<BoundName> targets;
    bound_names(statement, targets);
    for (BoundName const& target: targets) {
        // the name the target carries and the range of that word: a `Name` carries the range of
        // its own identifier, an `Alias` the range of the whole alias (the path and its `as
        // name`) and an identifier of a `global` / `nonlocal` / `type` the range of the statement
        // that declares it, so the word is looked for in the line the target is on
        std::string const    name  = bound_name(target);
        DiagnosticRange const word = bound_name_range(target, statement, text, lines);
        DiagnosticRange     range  = word;
        if (!range.known() && target.node != nullptr) {
            // a target that is not a name (`a, b = xs`, `pt.x = 1`) carries no name of its own:
            // the symbol is the statement that binds it
            range = DiagnosticRange::of(static_cast<Node const*>(statement));
        }
        if (name.empty() || !range.known()) {
            continue;
        }
        jsonrpc::Object members;
        members.emplace_back("name", jsonrpc::Value(std::move(name)));
        members.emplace_back("kind", jsonrpc::Value(symbol_kind(statement->kind)));
        jsonrpc::Value const span = range_json(range, text, lines);
        members.emplace_back("range", span);
        members.emplace_back("selectionRange", span);
        out.push_back(jsonrpc::Value(std::move(members)));
    }
}

// --------------------------------------------------------------------------------------------
// The highlights

// the kinds of the highlights of the LSP protocol: 1 read, 2 write, 3 for the declaration itself
enum HighlightKind : int {
    Read        = 1,
    Write       = 2,
    Declaration = 3,
};

// one highlight: a range of the document and its kind
struct Highlight {
    DiagnosticRange range;
    int             kind = Read;
};

// the highlights of one name of a document: every `Name` of the document that carries the name,
// the attribute of an `Attribute` of that word, the word of the imports that bind it and the word
// of the definitions that name it. The names a scope of their own binds (a local, a parameter) are
// not highlights of the module name they shadow (python's LEGB rule, `tooling::local_names`)
void collect_highlights(Document const& document, StringRef const& name,
                        std::vector<Highlight>& out) {
    if (document.mod == nullptr || str(name).empty()) {
        return;
    }
    String const word = str(name);
    Set<Node const*> const locals = tooling::local_names(document.mod.get());
    Lines const           lines   = split_lines(document.text);

    std::function<void(Node*)> walk = [&](Node* node) {
        if (node == nullptr) {
            return;
        }
        if (node->kind == NodeKind::Name) {
            Name* use = cast<Name>(node);
            if (use != nullptr && use->id == word && locals.count(use) == 0) {
                // a `Name` is a read, except the target of the statement that binds it: the
                // context the parser gave it (`Store` on a target, `Del` on a `del`,
                // `LoadStore` on a walrus), or the statement it is the target of
                Node* parent = const_cast<Node*>(node->get_parent());
                bool const stores = use->ctx != ExprContext::Load ||
                                    (parent != nullptr &&
                                     (parent->kind == NodeKind::Assign ||
                                      parent->kind == NodeKind::AnnAssign ||
                                      parent->kind == NodeKind::AugAssign ||
                                      parent->kind == NodeKind::For ||
                                      parent->kind == NodeKind::Delete ||
                                      parent->kind == NodeKind::With ||
                                      parent->kind == NodeKind::NamedExpr));
                if (DiagnosticRange const found = name_word_range(&document, lines, use);
                    found.known()) {
                    out.push_back({found, stores ? Write : Read});
                }
            }
        } else if (node->kind == NodeKind::Attribute) {
            // the word of the attribute of `pt.x` is a word of the source too, and it is a
            // highlight of the name when it is that word
            Attribute const* attr = cast<Attribute>(const_cast<Node*>(node));
            if (attr != nullptr && attr->attr == word) {
                DiagnosticRange const range =
                    DiagnosticRange::of(static_cast<Node const*>(attr));
                if (range.known()) {
                    std::string const line = line_text(lines, document.text,
                                                       std::size_t(range.lineno) - 1);
                    if (DiagnosticRange const found =
                            word_range(line, range.lineno, std_string(str(attr->attr)),
                                           std::size_t(std::max(range.col_offset, 0)));
                            found.known()) {
                            // the attribute of a store (`pt.x = 1`) is a write, the attribute of a
                            // load (`return pt.x`) a read: the context the parser gave it
                            out.push_back({found, attr->ctx == ExprContext::Store ? Write : Read});
                        }
                }
            }
        }
        for (GCObject* child: node->get_children()) {
            if (Node* child_node = dynamic_cast<Node*>(child)) {
                walk(child_node);
            }
        }
    };
    walk(document.mod.get());

    // the words of the definitions and of the imports of the document: the name of a `def` /
    // `class` that carries the word, the target of the statements that bind it and the words of
    // the imports that name it
    std::vector<StmtNode*> statements;
    body_statements(document.mod.get(), statements);
    for (StmtNode* statement: statements) {
        if (statement == nullptr) {
            continue;
        }
        if (statement->kind == NodeKind::FunctionDef || statement->kind == NodeKind::ClassDef) {
            Identifier const& named = statement->kind == NodeKind::FunctionDef
                                          ? cast<FunctionDef>(statement)->name
                                          : cast<ClassDef>(statement)->name;
            if (named == word) {
                if (DiagnosticRange const found = definition_word_range(statement, document.text,
                                                                       lines);
                    found.known()) {
                    out.push_back({found, Declaration});
                }
            }
            continue;
        }
        std::vector<BoundName> targets;
        bound_names(statement, targets);
        for (BoundName const& target: targets) {
            if (bound_name(target) != std_string(word)) {
                continue;
            }
            // the word of the target: the word of the alias of an import is looked for at the
            // location the parser gave that alias, the target of the other statements carries the
            // range of its own identifier
            DiagnosticRange found = bound_name_range(target, statement, document.text, lines);
            if (!found.known() && target.node != nullptr) {
                found = definition_word_range(const_cast<Node*>(target.node), document.text, lines);
            }
            if (found.known()) {
                out.push_back({found, Write});
            }
        }
    }
}

// --------------------------------------------------------------------------------------------
// The parameters of a request

// the uri of `params.textDocument.uri` ("" when there is none)
std::string document_uri(jsonrpc::Value const& params) {
    jsonrpc::Value const* text_document = params.find("textDocument");
    if (text_document == nullptr || !text_document->is_object()) {
        return std::string();
    }
    jsonrpc::Value const* uri = text_document->find("uri");
    return uri != nullptr && uri->is_string() ? uri->as_string() : std::string();
}

// the position of `params.position` (false: the request carries none)
bool request_position(jsonrpc::Value const& params, LspPosition& out) {
    jsonrpc::Value const* position  = params.find("position");
    jsonrpc::Value const* line      = position != nullptr ? position->find("line") : nullptr;
    jsonrpc::Value const* character = position != nullptr ? position->find("character") : nullptr;
    if (position == nullptr || !position->is_object() || line == nullptr || character == nullptr ||
        !line->is_int() || !character->is_int()) {
        return false;
    }
    out.line      = int(line->as_int());
    out.character = int(character->as_int());
    return true;
}

// the document of a request (false: it is not open, or it was never analysed)
bool open_document(DocumentStore& store, jsonrpc::Value const& params, Document const*& document,
                   std::string& text) {
    std::string uri = document_uri(params);
    if (uri.empty()) {
        return false;
    }
    String const uri_value(uri.c_str());
    if (!store.is_open(uri_value)) {
        return false;
    }
    document = store.document(uri_value);
    if (document == nullptr || document->mod == nullptr) {
        return false;
    }
    text = store.text(uri_value);
    return true;
}

}  // namespace

// --------------------------------------------------------------------------------------------
// The requests

jsonrpc::Value document_symbol(DocumentStore& store, jsonrpc::Value const& params) {
    Document const* document = nullptr;
    std::string     text;
    if (!open_document(store, params, document, text)) {
        return jsonrpc::Value();
    }
    Lines const lines = split_lines(text);
    jsonrpc::Array symbols;
    symbols_of_body(document->mod.get(), symbols, false, text, lines, 0);
    if (symbols.empty()) {
        // a document with no definition of its own has no symbol to answer
        return jsonrpc::Value();
    }
    return jsonrpc::Value(std::move(symbols));
}

jsonrpc::Value document_highlight(DocumentStore& store, jsonrpc::Value const& params) {
    Document const* document = nullptr;
    std::string     text;
    if (!open_document(store, params, document, text)) {
        return jsonrpc::Value();
    }
    // a document the analysis could not make (a syntax error: `DocumentStore::analyse` keeps the
    // module and leaves the analyser null) still has an outline, but no highlights: the words of
    // the highlights are read out of the bindings sema made
    if (document->sema == nullptr) {
        return jsonrpc::Value();
    }
    LspPosition position;
    if (!request_position(params, position)) {
        return jsonrpc::Value();
    }
    LythonPosition location;
    if (!lython_position(position, text, location)) {
        return jsonrpc::Value();
    }
    NameHit const hit = name_at(document->mod.get(), document->sema != nullptr, location, text);
    if (str(hit.id).empty()) {
        return jsonrpc::Value();
    }

    std::vector<Highlight> found;
    collect_highlights(*document, hit.id, found);
    if (found.empty()) {
        return jsonrpc::Value();
    }

    // the ranges are the words of the document, in the order they were found: the word under the
    // cursor first (a client puts the cursor of the highlight there), then the rest of the
    // document. A range is answered once, and the declaration of the word is the kind of its own
    // range whatever else the walk found for it
    Lines const lines = split_lines(text);
    jsonrpc::Array highlights;
    std::vector<std::pair<int, int>> kept;
    auto keep = [&](DiagnosticRange const& range, int kind) {
        if (!range.known()) {
            return;
        }
        for (auto const& [line, character]: kept) {
            if (line == range.lineno && character == range.col_offset) {
                return;
            }
        }
        kept.push_back({range.lineno, range.col_offset});
        jsonrpc::Value const span = range_json(range, text, lines);
        if (span.is_null()) {
            return;
        }
        jsonrpc::Object members;
        members.emplace_back("range", span);
        members.emplace_back("kind", jsonrpc::Value(kind));
        highlights.push_back(jsonrpc::Value(std::move(members)));
    };

    // the word under the cursor: the range the pass read is the word of the document the cursor is
    // inside, and its kind is the one the walk gave to that range when it found it
    DiagnosticRange const cursor = hit.range;
    int                  cursor_kind = Read;
    for (Highlight const& entry: found) {
        if (entry.range.lineno == cursor.lineno && entry.range.col_offset == cursor.col_offset) {
            cursor_kind = entry.kind;
            break;
        }
    }
    keep(cursor, cursor_kind);
    for (Highlight const& entry: found) {
        keep(entry.range, entry.kind);
    }
    return jsonrpc::Value(std::move(highlights));
}

}  // namespace lython