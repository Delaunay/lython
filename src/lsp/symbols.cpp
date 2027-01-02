// The outline and the highlights of the language server: `textDocument/documentSymbol` and
// `textDocument/documentHighlight`.
//
// Both answer about the document the client opened, from the text the client sent:
//
//  * `documentSymbol` answers the hierarchical outline of the document, as an array of LSP
//    DocumentSymbols: the definitions of the module body (functions, classes, the variables the
//    module binds, the imports), the members of a class right after the class itself, and the
//    definitions of a function body nested in one. The bodies of the functions are read one level
//    deep and no deeper, so a document nested too deeply cannot make the walk overflow the stack.
//    The `range` of a symbol is the whole statement that defines it (a `def` / `class` down to the
//    end of its body), its `selectionRange` is the range of its word;
//  * `documentHighlight` answers the ranges of the word under the cursor that the same name has in
//    the document, each with its kind (1 read, 2 write, 3 for the declaration itself). The word is
//    read by the same pass the hover and the navigation read it with (`name_at`), and the ranges
//    are the words of the source: the name of a `def` / `class` is looked for after its keyword.
//    The highlights are the words of **one** binding: the scope the word is bound in (python's
//    LEGB rule) holds them, so the uses of the module level name `x` are not the highlights of a
//    local `x` of a function, a local `x` of a function is not a highlight of the module `x` it
//    shadows, and the attribute of `pt.x` is not the name `x` (it is highlighted only under its
//    own word, and never together with the `Name`s).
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

// the range of a statement that defines a symbol: the statement itself, and for a `def` / `class`
// the whole of it, the last statement of its body included (the LSP `range` of a DocumentSymbol is
// the whole symbol, its `selectionRange` the name inside it)
DiagnosticRange definition_range(Node* statement, std::string const& text, Lines const& lines) {
    DiagnosticRange range = DiagnosticRange::of(statement);
    if (!range.known()) {
        return range;
    }
    // the end of the last statement of the body, when the body of the definition reaches further
    // than the statement itself (a `def` of one line ends on its own line)
    auto last_line = [&](Array<StmtNode*> const& body) -> int {
        int last = 0;
        for (StmtNode* stmt: body) {
            if (stmt == nullptr) {
                continue;
            }
            DiagnosticRange const span =
                DiagnosticRange::of(static_cast<Node const*>(stmt));
            if (span.known() && span.end_lineno > last) {
                last = span.end_lineno;
            }
        }
        return last;
    };
    int body_end = statement->kind == NodeKind::FunctionDef
                       ? last_line(cast<FunctionDef>(statement)->body)
                       : statement->kind == NodeKind::ClassDef
                             ? last_line(cast<ClassDef>(statement)->body)
                             : 0;
    if (body_end > range.end_lineno) {
        // the body ends on the last line of the definition: the range ends at the end of that
        // line, whatever the column the last statement of it ends at
        std::string const last = line_text(lines, text, std::size_t(body_end) - 1);
        range.end_lineno     = body_end;
        range.end_col_offset = int(last.size());
    }
    return range;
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
        // the range of the symbol is the whole definition, its selection range the word of its
        // name: the statement is more than its name
        DiagnosticRange const word   = definition_word_range(statement, text, lines);
        DiagnosticRange const whole  = definition_range(statement, text, lines);
        members.emplace_back("range", range_json(whole.known() ? whole : word, text, lines));
        members.emplace_back("selectionRange", range_json(word, text, lines));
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
        // the range of the symbol is the statement that binds it, its selection range the word of
        // the name it binds
        DiagnosticRange const whole = definition_range(statement, text, lines);
        members.emplace_back("range", range_json(whole.known() ? whole : range, text, lines));
        members.emplace_back("selectionRange", range_json(range, text, lines));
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

// the words of the parameters of a definition: the names of its arguments are identifiers of the
// source, not nodes of the AST, and they are words of the line of the `def` (the same rule as the
// hover reads them with)
void parameter_words(FunctionDef* definition, std::string const& text, Lines const& lines,
                     std::vector<Highlight>& out) {
    if (definition == nullptr) {
        return;
    }
    DiagnosticRange const range =
        DiagnosticRange::of(static_cast<Node const*>(definition));
    if (!range.known()) {
        return;
    }
    std::string const line = line_text(lines, text, std::size_t(range.lineno) - 1);
    auto parameter = [&](Identifier const& name) {
        if (str(name).empty()) {
            return;
        }
        if (DiagnosticRange const found =
                word_range(line, range.lineno, std_string(str(name)),
                           std::size_t(std::max(range.col_offset, 0)));
            found.known()) {
            // a parameter is bound by the definition: it is a write of the word
            out.push_back({found, Write});
        }
    };
    Arguments const& args = definition->args;
    for (Arg const& arg: args.posonlyargs) {
        parameter(arg.arg);
    }
    for (Arg const& arg: args.args) {
        parameter(arg.arg);
    }
    if (args.vararg.has_value()) {
        parameter(args.vararg.value().arg);
    }
    for (Arg const& arg: args.kwonlyargs) {
        parameter(arg.arg);
    }
    if (args.kwarg.has_value()) {
        parameter(args.kwarg.value().arg);
    }
}

// a word of a `global` / `nonlocal` statement: the statement, the name it declares and the range
// of that word. The parser gives no location to the identifiers of such a statement: the word is
// looked for in the line of the statement, after the keyword that introduces it
struct DeclarationWord {
    Node const*     statement = nullptr;
    StringRef       name;
    DiagnosticRange range;
};

// the words of the `global` / `nonlocal` statements of the whole document that declare `word`
// (every word of them when `word` is empty)
std::vector<DeclarationWord> declaration_words(Document const& document, Lines const& lines,
                                               String const& word) {
    std::vector<DeclarationWord> out;
    std::function<void(Node*)>   walk = [&](Node* node) {
        if (node == nullptr) {
            return;
        }
        if (node->kind == NodeKind::Global || node->kind == NodeKind::Nonlocal) {
            DiagnosticRange const range = DiagnosticRange::of(static_cast<Node const*>(node));
            if (!range.known()) {
                return;
            }
            std::string const line =
                line_text(lines, document.text, std::size_t(range.lineno) - 1);
            Array<Identifier> const& declared = node->kind == NodeKind::Global
                                                    ? cast<Global>(node)->names
                                                    : cast<Nonlocal>(node)->names;
            // the keyword of the statement: `nonlocal` is longer than `global`
            std::size_t const keyword = node->kind == NodeKind::Global ? 6 : 8;
            for (Identifier const& name: declared) {
                if (!word.empty() && !(name == word)) {
                    continue;
                }
                if (DiagnosticRange const found =
                        word_range(line, range.lineno, std_string(str(name)),
                                   std::size_t(std::max(range.col_offset, 0)) + keyword);
                    found.known()) {
                    out.push_back({node, name, found});
                }
            }
            return;
        }
        for (GCObject* child: node->get_children()) {
            if (Node* child_node = dynamic_cast<Node*>(child)) {
                walk(child_node);
            }
        }
    };
    walk(document.mod.get());
    return out;
}

// the highlights of the word under the cursor: the words of the document that carry that word and
// belong to **the binding the cursor is on**, each one a read, a write or the declaration itself.
//
// The binding is the scope the scopes of the code query library bind the word in (python's LEGB
// rule, `tooling::name_scope`): the module for a module level name, the function, the lambda, the
// comprehension or the class body that binds it otherwise. Only the `Name`s of that same scope are
// the highlights of the word, so a cursor on a local of a function never highlights the module
// name it shadows, a cursor on the module name never highlights the locals that shadow it, and a
// name a class body binds is not the name its methods read. The name of a `def` / `class` is
// bound in the scope it is written in, so it is the declaration of the calls of that scope, and a
// `nonlocal` name is the local of the function around that binds it. The words of the attributes (`pt.x`)
// are not the words of the names: they are highlighted only under their own word, and never
// together with the `Name`s.
void collect_highlights(Document const& document, NameHit const& hit,
                        std::vector<Highlight>& out) {
    if (document.mod == nullptr || str(hit.id).empty()) {
        return;
    }
    String  const word  = str(hit.id);
    Lines const   lines = split_lines(document.text);

    // the words of the attributes are not the words of the names: under the word of an attribute
    // only the attributes of that word are answered, and never the `Name`s of the document
    bool const attribute_word = hit.kind == NameHit::WordKinds::Attribute;

    // the scope the binding of the word is in, as the node that holds it: the definition the word
    // is a parameter of, the scope a `def` / `class` binds its name in (the module, or the function
    // or class body it is written in: the calls of a function are bound where it is defined), the
    // scope a `global` / `nonlocal` word names, the scope the scopes pass binds a `Name` in
    // (python's LEGB rule), or the module itself for a word of a module level import
    Module* const mod    = document.mod.get();
    Node*         holder = nullptr;
    if (attribute_word) {
        holder = mod;
    } else if (hit.parameter && hit.node != nullptr && hit.node->kind == NodeKind::FunctionDef) {
        holder = const_cast<Node*>(hit.node);
    } else if (hit.node != nullptr &&
               (hit.node->kind == NodeKind::FunctionDef || hit.node->kind == NodeKind::ClassDef)) {
        holder = const_cast<Node*>(tooling::definition_scope(mod, hit.node));
    } else if (hit.node != nullptr &&
               (hit.node->kind == NodeKind::Global || hit.node->kind == NodeKind::Nonlocal)) {
        holder = const_cast<Node*>(tooling::declaration_scope(mod, hit.node, hit.id));
    } else if (Name const* name =
                   hit.node != nullptr ? dynamic_cast<Name const*>(hit.node) : nullptr) {
        // the scope that binds the word: the definition it is a local of, or the module itself
        // when the name is a module level name
        Node const* scope = tooling::name_scope(mod, name);
        holder = const_cast<Node*>(scope != nullptr ? scope : static_cast<Node const*>(mod));
    } else {
        // a word of an import statement, or a word the pass read no node for: the module holds
        // the binding, and the statements of its body bind the name
        holder = mod;
    }
    if (holder == nullptr) {
        // a `nonlocal` word no function around binds: the word is its only highlight
        out.push_back({hit.range, Write});
        return;
    }

    // the words of the attributes are answered by the walk below alone: the declarations, the
    // parameters and the targets are the words of the names
    if (!attribute_word) {
        // the statements of the holder, the ones that bind the word: the body of the holder is
        // walked without its nested definitions, a definition of its own binds its own names
        std::vector<StmtNode*> statements;
        body_statements(holder, statements);

        for (StmtNode* statement: statements) {
            if (statement == nullptr) {
                continue;
            }
            // a `def` / `class` is answered by the pass over the whole document below (the body
            // of that definition is its own scope, it is not walked here)
            if (statement->kind == NodeKind::FunctionDef ||
                statement->kind == NodeKind::ClassDef) {
                continue;
            }
            // the `global` / `nonlocal` words are answered by the pass over the whole document
            if (statement->kind == NodeKind::Global || statement->kind == NodeKind::Nonlocal) {
                continue;
            }
            // the targets of the statements that bind the word
            std::vector<BoundName> targets;
            bound_names(statement, targets);
            for (BoundName const& target: targets) {
                if (bound_name(target) != std_string(word)) {
                    continue;
                }
                // the word of the target: the word of the alias of an import is looked for at the
                // location the parser gave that alias, the target of the other statements carries
                // the range of its own identifier
                DiagnosticRange found = bound_name_range(target, statement, document.text, lines);
                if (!found.known() && target.node != nullptr) {
                    found = definition_word_range(const_cast<Node*>(target.node), document.text,
                                                  lines);
                }
                if (found.known()) {
                    out.push_back({found, Write});
                }
            }
        }
        // the names of the `def` / `class` statements that bind the word in the holder (written in
        // its body, under an `if` / `try` / `with` of it too) are the declaration of the word
        std::function<void(Node*)> definitions = [&](Node* node) {
            if (node == nullptr) {
                return;
            }
            if (node->kind == NodeKind::FunctionDef || node->kind == NodeKind::ClassDef) {
                Identifier const& named = node->kind == NodeKind::FunctionDef
                                              ? cast<FunctionDef>(node)->name
                                              : cast<ClassDef>(node)->name;
                if (named == word && tooling::definition_scope(mod, node) == holder) {
                    if (DiagnosticRange const found =
                            definition_word_range(node, document.text, lines);
                        found.known()) {
                        out.push_back({found, Declaration});
                    }
                }
            }
            for (GCObject* child: node->get_children()) {
                if (Node* child_node = dynamic_cast<Node*>(child)) {
                    definitions(child_node);
                }
            }
        };
        definitions(mod);
        // the parameters of the holder: a parameter is bound by the definition that takes it, so
        // its word is a write of that binding whatever else the cursor is on
        if (holder->kind == NodeKind::FunctionDef) {
            parameter_words(cast<FunctionDef>(holder), document.text, lines, out);
        }
        // the words of the `global` / `nonlocal` statements of the whole document that name the
        // binding of the holder: `global x` in a function is a word of the module `x`, `nonlocal
        // x` a word of the `x` of the function around that binds it
        for (DeclarationWord const& entry: declaration_words(document, lines, word)) {
            if (tooling::declaration_scope(mod, entry.statement, entry.name) == holder) {
                // the statement that declares the name is a write of it
                out.push_back({entry.range, Write});
            }
        }
    }
    // the uses of the word: the `Name`s the scopes pass binds in the very scope of the cursor
    // (python's LEGB rule, `tooling::name_scope`), and the attributes of that word under the word
    // of an attribute. A `Name` of another scope of its own -- a local of another function, the
    // name a class body binds read from a method, the module name a local shadows -- is not a
    // highlight of the word the cursor is on
    std::function<void(Node*)> walk = [&](Node* node) {
        if (node == nullptr) {
            return;
        }
        if (!attribute_word && node->kind == NodeKind::Name) {
            Name* use = cast<Name>(node);
            if (use != nullptr && use->id == word) {
                Node const* scope = tooling::name_scope(document.mod.get(), use);
                if (scope == holder) {
                    // a `Name` is a write when the parser gave it a storing context (the target of
                    // an assignment, of a `for`, of a `with ... as`, of a `del`, a walrus) and a
                    // read otherwise: the value side of `total = value + 2` is a read
                    bool const stores = use->ctx != ExprContext::Load;
                    if (DiagnosticRange const found = name_word_range(&document, lines, use);
                        found.known()) {
                        out.push_back({found, stores ? Write : Read});
                    }
                }
            }
        } else if (attribute_word && node->kind == NodeKind::Attribute) {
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
    NameHit hit = name_at(document->mod.get(), document->sema != nullptr, location, text);
    if (str(hit.id).empty()) {
        // a word of a `global` / `nonlocal` statement: the parser gives it no node of its own, it
        // is the word of the binding it names
        Lines const lines = split_lines(text);
        for (DeclarationWord const& entry: declaration_words(*document, lines, String())) {
            if (entry.range.lineno == location.line && entry.range.col_offset <= location.col &&
                location.col < entry.range.end_col_offset) {
                hit.node  = entry.statement;
                hit.id    = entry.name;
                hit.range = entry.range;
                hit.kind  = NameHit::Name;
                break;
            }
        }
    }
    if (str(hit.id).empty()) {
        return jsonrpc::Value();
    }

    std::vector<Highlight> found;
    collect_highlights(*document, hit, found);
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