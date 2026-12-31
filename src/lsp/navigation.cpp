// The navigation of the language server: `textDocument/definition` and `textDocument/references`.
//
// The word under the cursor is read by the same pass the hover reads it with (name_at,
// src/lsp/hover.cpp): a `Name`, the attribute of an `Attribute`, the name of a `def` / `class`, the
// name of a parameter on the line of its `def`, or a word of an import statement (`import m`,
// `from m import x`, `from m import x as y`). What this file adds is the definition that word is
// bound to, and the places where that definition is used:
//
//  * a `Name` is answered by the binding sema made for it (`Bindings::find`), and its definition is
//    the word that binds it: the target of the assignment that holds the value of the binding, the
//    name of a `def` / `class`, the word of an import;
//  * the name of a definition is the definition itself, a parameter is the definition it belongs
//    to, the attribute of `pt.x` is the declaration sema resolved it to, or, when the value of the
//    attribute is a name bound to a module, the definition that module holds under that name;
//  * a binding whose value belongs to another tree (an import: the value is a node of the module
//    the importer of the store read) is answered from that module, and its uri is the file that
//    module was read from (`ImportLib::module_file`), not a path of the workspace of the client.
//
// `definition` answers an array of one location, `references` answers every use of the definition
// in the documents the server holds that read its module, plus the declaration when
// `context.includeDeclaration` asks for it (the declaration is never a use of itself: it is
// answered only on request, once, and last).

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "ast/nodes.h"
#include "jsonrpc/jsonrpc.h"
#include "lsp/lsp.h"
#include "sema/bindings.h"
#include "sema/importlib.h"
#include "utilities/object.h"
#include "utilities/strings.h"

namespace lython {
namespace {

std::string std_string(String const& text) {
    return std::string(text.data(), text.size());
}

// --------------------------------------------------------------------------------------------
// The uris

// the file a module was read from, as an LSP uri: the name the importer gives it, made absolute
// against the working directory of the process (the imports are looked up in it, ImportLib)
std::string file_uri(String const& file) {
    if (std_string(file).empty()) {
        return std::string();
    }
    std::filesystem::path path = std::filesystem::path(std_string(file));
    std::error_code       err;
    if (!path.is_absolute()) {
        std::filesystem::path absolute = std::filesystem::absolute(path, err);
        if (!err) {
            path = absolute;
        }
    }
    // a uri is a path with the characters that would end it escaped: `#` and `?`
    std::string escaped;
    for (char c: path.string()) {
        unsigned char const byte = static_cast<unsigned char>(c);
        if (c == '#' || c == '?') {
            static char const hex[] = "0123456789ABCDEF";
            escaped += '%';
            escaped += hex[(byte >> 4) & 0xF];
            escaped += hex[byte & 0xF];
        } else {
            escaped += c;
        }
    }
    return "file://" + escaped;
}

// --------------------------------------------------------------------------------------------
// The words of the source

// a character of an identifier: the word of a name is looked for as a whole word
bool is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// the range of the whole word `word` on the line `lineno` of `text`, looked for from the column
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
// the `s` of `class` (the same rule as the hover, src/lsp/hover.cpp)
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
// The definitions

// the module a node belongs to: the root of the tree it is in (nullptr: no tree of its own)
Module* tree_module(Node* node) {
    return node != nullptr ? dynamic_cast<Module*>(GCObject::tree_root(node)) : nullptr;
}

// the binding a name is bound to in a document: the last one sema made for it (nullptr: the name
// is not bound, or the document was not analysed)
BindingEntry const* binding_of(Document const* document, StringRef const& name) {
    if (document == nullptr || document->sema == nullptr || str(name).empty()) {
        return nullptr;
    }
    return document->sema->bindings.find(name);
}

// the value of the binding of a name in a document (nullptr: the name is not bound)
Node* bound_value(Document const* document, StringRef const& name) {
    BindingEntry const* entry = binding_of(document, name);
    return entry != nullptr ? entry->value : nullptr;
}

// the statements of a body, in order (a `Module` is its own body)
void body_statements(Node* node, std::vector<StmtNode*>& out);

// the definition a module holds under a name: the `def` / `class` of its body whose name is that
// name, the statement that binds that name otherwise (nullptr: the module holds no such name)
Node* module_definition(Module* module, StringRef const& name);

// the target of `stmt` when it binds `name`: the `Name` of the target of an `Assign` / `AnnAssign`
// whose target is that name (nullptr: no such target). The target of a statement is the definition
// of the name it binds, so the definition of a name is answered at its target, not at the value of
// its binding
Name* binding_target(StmtNode* stmt, StringRef const& name);

// the statement of a body that binds `name`: the `Assign` / `AnnAssign` whose target is that name
// (nullptr: no such statement). A binding keeps the value of the expression a name is bound to, not
// the statement that binds it, so the target of the name is found through the value of the binding
Name* binding_statement(Node* module_body, Node* value, StringRef const& name);

// the names and the aliases an import statement binds, in order: the name of `import m`, the alias
// of `import m as n`, the name of `from m import x` and the alias of `from m import x as y` (an
// empty alias: the statement gives no `as name`)
void import_names(StmtNode* statement, std::vector<Identifier>& names,
                  std::vector<Identifier>& aliases);

// the definition the `i`-th name of an import statement names in the module it reads: the value of
// the binding sema made for that name (nullptr: the name is not bound, the statement binds no name
// at that index)
Node* definition_of_import(Document const* document, StmtNode* statement, std::size_t i);

// the module a name of an import names, when the word under the cursor is that module
Module* imported_module(Document const* document, NameHit const& hit);

// the definition of a name bound in a body: the target of the statement that binds it when the
// binding has one, the value of the binding otherwise (a name bound to a definition of another
// module, to a builtin, to a node sema made)
Node* definition_of_binding(Node* body, Document const* document, StringRef const& name) {
    BindingEntry const* entry = binding_of(document, name);
    Node* value = entry != nullptr ? entry->value : nullptr;
    // a name an import binds without a value (`from m import x` of a module sema did not read,
    // `from m import shout as yell`): the definition is the one the module the import names holds
    // under that name. The module is the one the import that binds the name names: the statement
    // of the line the import is on, the first one whose names are bound by this analysis
    if (value == nullptr && entry != nullptr && entry->imported) {
        for (GCObject* child: document->mod->get_children()) {
            Node* statement = dynamic_cast<Node*>(child);
            if (statement == nullptr ||
                (statement->kind != NodeKind::Import && statement->kind != NodeKind::ImportFrom)) {
                continue;
            }
            NameHit hit;
            hit.id            = name;
            hit.node          = statement;
            hit.imported_word = true;
            hit.module_word   = false;
            if (Module* foreign = imported_module(document, hit)) {
                if (Node* definition = module_definition(foreign, name)) {
                    return definition;
                }
            }
        }
        return nullptr;
    }
    if (value == nullptr) {
        return nullptr;
    }
    // the target of the assignment that binds the name is the definition of the name: the value of
    // the binding is the expression the name is bound to, which is not where the name is defined
    if (Name* target = binding_statement(body, value, name)) {
        return target;
    }
    return value;
}

// the definition of a word an import names in the module it names: the definition that module
// holds under that word (nullptr: the module holds no such name, a name of a branch, a submodule,
// a name sema did not read)
Node* imported_name_definition(Document const* document, NameHit const& hit) {
    if (document == nullptr || hit.node == nullptr || str(hit.id).empty()) {
        return nullptr;
    }
    // the module the statement names: the tree of the first name of the statement whose value is a
    // node of another module (sema binds the names of a `from m import x` to the definitions they
    // name in `m`, the module itself is not bound)
    NameHit module_hit = hit;
    module_hit.module_word = true;
    Module* foreign = imported_module(document, module_hit);
    if (foreign == nullptr || foreign == document->mod.get()) {
        return nullptr;
    }
    return module_definition(foreign, hit.id);
}

// the definition a word of an import names: the binding sema made for it, or, when the word names
// no binding of its own (the module of a `from m import x`, a relative import, a module sema did
// not read), the definition the document holds under that word
Node* import_definition(Document const* document, NameHit const& hit);

// the module a name of an import names, when the word under the cursor is that module
// (`import m`, `from m import x`): sema binds the names of the statement to the definitions they
// name in `m`, and the module itself is bound only under its alias (`import m as n`). The module
// of a `from m import x` is therefore answered from the statement the cursor is on: its names are
// read in order, and the first one whose value belongs to another tree gives that tree
Module* imported_module(Document const* document, NameHit const& hit) {
    if (document == nullptr || !hit.module_word || hit.node == nullptr || !hit.imported_word) {
        return nullptr;
    }
    // the module an `import m as n` names: the binding of the alias is the module itself
    if (Node* bound = bound_value(document, hit.id)) {
        return bound->family() == NodeFamily::Module ? dynamic_cast<Module*>(bound) : nullptr;
    }
    // the module of a `from m import x`: sema binds the names of the statement to the definitions
    // they name in `m`, the module itself is not bound. The tree of the first name of the
    // statement whose value is a node of another module is that module
    std::vector<Identifier> names;
    std::vector<Optional<Identifier>> aliases;
    if (hit.node->kind == NodeKind::Import) {
        Import const* import = cast<Import>(hit.node);
        if (import != nullptr) {
            for (Alias const& alias: import->names) {
                names.push_back(alias.name);
                aliases.push_back(alias.asname);
            }
        }
    } else if (hit.node->kind == NodeKind::ImportFrom) {
        ImportFrom const* from = cast<ImportFrom>(hit.node);
        if (from != nullptr) {
            for (Alias const& alias: from->names) {
                names.push_back(alias.name);
                aliases.push_back(alias.asname);
            }
        }
    }
    for (std::size_t i = 0; i < names.size(); i++) {
        // the name the statement binds: its alias when it has one, its name otherwise
        Identifier const name = aliases[i].has_value() ? aliases[i].value() : names[i];
        Node* value           = bound_value(document, name);
        if (value == nullptr) {
            continue;
        }
        Module* foreign = dynamic_cast<Module*>(GCObject::tree_root(value));
        if (foreign != nullptr && foreign != document->mod.get()) {
            return foreign;
        }
    }
    return nullptr;
}

// true when the scope `scope` (a `def`, a `lambda`, a `class`, a comprehension) binds `word`
// itself: a parameter, a target (`Name` in a store context, the target of an `AugAssign`), an
// import or a nested `def` / `class` of its body. A `global word` keeps it a name of the module
bool scope_binds(Node* scope, String const& word) {
    bool bound  = false;
    bool global = false;
    Arguments const* args = scope->kind == NodeKind::FunctionDef ? &cast<FunctionDef>(scope)->args
                            : scope->kind == NodeKind::Lambda    ? &cast<Lambda>(scope)->args
                                                                 : nullptr;
    if (args != nullptr) {
        for (Array<Arg> const* group: {&args->posonlyargs, &args->args, &args->kwonlyargs}) {
            for (Arg const& arg: *group) {
                bound = bound || arg.arg == word;
            }
        }
        for (Optional<Arg> const* rest: {&args->vararg, &args->kwarg}) {
            bound = bound || (rest->has_value() && rest->value().arg == word);
        }
    }
    std::function<void(Node*)> walk = [&](Node* node) {
        for (GCObject* child: node->get_children()) {
            Node* n = dynamic_cast<Node*>(child);
            if (n == nullptr) {
                continue;
            }
            switch (n->kind) {
            case NodeKind::Name: {
                Name const* name = cast<Name>(n);
                bound = bound || (name->id == word && (name->ctx == ExprContext::Store ||
                                                       node->kind == NodeKind::AugAssign));
                break;
            }
            case NodeKind::FunctionDef:
            case NodeKind::ClassDef:
                bound = bound || (n->kind == NodeKind::FunctionDef ? cast<FunctionDef>(n)->name
                                                                   : cast<ClassDef>(n)->name) ==
                                     word;
                continue;  // a scope of its own
            case NodeKind::Lambda:
            case NodeKind::ListComp:
            case NodeKind::SetComp:
            case NodeKind::DictComp:
            case NodeKind::GeneratorExp: continue;
            case NodeKind::Import:
            case NodeKind::ImportFrom: {
                std::vector<Identifier> names, aliases;
                import_names(cast<StmtNode>(n), names, aliases);
                for (std::size_t i = 0; i < names.size(); i++) {
                    bound = bound || (str(aliases[i]).empty() ? names[i] : aliases[i]) == word;
                }
                break;
            }
            case NodeKind::Global:
                for (Identifier const& name: cast<Global>(n)->names) {
                    global = global || name == word;
                }
                break;
            default: break;
            }
            walk(n);
        }
    };
    walk(scope);
    return bound && !global;
}

// true when the name `use` is bound by a scope it is in, not by the module: a local or a parameter
// that shadows a name of the module is neither a use nor a definition of the module binding. The
// body of a class is a scope only for the names written directly in it, not for its methods
bool locally_bound(Node const* use, String const& word) {
    bool innermost = true;
    for (Node const* scope = use->get_parent(); scope != nullptr; scope = scope->get_parent()) {
        switch (scope->kind) {
        case NodeKind::ClassDef:
            if (!innermost) {
                break;
            }
            [[fallthrough]];
        case NodeKind::FunctionDef:
        case NodeKind::Lambda:
        case NodeKind::ListComp:
        case NodeKind::SetComp:
        case NodeKind::DictComp:
        case NodeKind::GeneratorExp:
            if (scope_binds(const_cast<Node*>(scope), word)) {
                return true;
            }
            innermost = false;
            break;
        default: break;
        }
    }
    return false;
}

// the node of the definition a hit names, in the body of `body` (the module of the document), or
// nullptr when the word is not bound to a definition the server can answer
Node* definition_at(Document const* document, Node* body, NameHit const& hit) {
    if (document == nullptr || hit.node == nullptr || str(hit.id).empty()) {
        return nullptr;
    }
    // a word of an import (`import m`, `import m as n`, `from m import x`, `from m import x as y`)
    if (hit.imported_word) {
        // the module word of the statement is the module itself, in the tree the module was read
        // from: the names of the statement are bound to the definitions they name there, and the
        // module is bound only under its alias
        if (Module* foreign = imported_module(document, hit)) {
            return foreign;
        }
        // the word of the name of a `from m import x` is the definition of `m` it names, whether
        // sema bound it (`from m import x`) or not (`from m import shout as yell` binds the alias
        // only): the definition is the one the module the statement names holds under that word
        if (Node* definition = imported_name_definition(document, hit)) {
            return definition;
        }
        return import_definition(document, hit);
    }
    // the attribute of `pt.x`: the declaration sema resolved it to. A module holds no attribute of
    // its own, so sema resolves no attribute of a name bound to a module (`greeter.shout`): the
    // declaration is the one that module holds under that name
    if (hit.node->kind == NodeKind::Attribute) {
        Attribute const* attr = cast<Attribute>(const_cast<Node*>(hit.node));
        if (attr == nullptr) {
            return nullptr;
        }
        if (attr->resolved != nullptr) {
            return attr->resolved->stmt;
        }
        Name* value = attr->value != nullptr ? cast<Name>(attr->value) : nullptr;
        if (value != nullptr) {
            Node* bound = bound_value(document, value->id);
            if (bound != nullptr) {
                // the value of the attribute is a name bound to a module: the declaration is the
                // definition that module holds under that name
                if (bound->family() == NodeFamily::Module) {
                    return module_definition(static_cast<Module*>(bound), attr->attr);
                }
                // the name is bound to a definition of another module (an import): the attribute of
                // it is the name that module holds under that word
                Module* foreign = tree_module(bound);
                if (foreign != nullptr && foreign != document->mod.get()) {
                    return module_definition(foreign, attr->attr);
                }
            }
        }
        return nullptr;
    }
    // a parameter: the definition it belongs to is the hit node itself
    if (hit.parameter) {
        return const_cast<Node*>(hit.node);
    }
    // the name of a `def` / `class`: the node under the cursor is the definition
    if (hit.node->kind == NodeKind::FunctionDef || hit.node->kind == NodeKind::ClassDef) {
        return const_cast<Node*>(hit.node);
    }
    // a name: the definition of its binding, in the body of the document. A local or a parameter
    // that shadows a name of the module is not that name (its binding is gone, see the docs)
    if (locally_bound(hit.node, str(hit.id))) {
        return nullptr;
    }
    return definition_of_binding(body, document, hit.id);
}

// the definition a word of an import names. The names and the aliases of a `from m import x` are
// bound to the definition they name in `m`, and the name of the module the statement names is bound
// to the module itself; when the word names no binding of its own (the module of a `from m import
// x`, a relative import, a module sema did not read) the definition is the one the document holds
// under that word
Node* import_definition(Document const* document, NameHit const& hit) {
    if (document == nullptr || str(hit.id).empty()) {
        return nullptr;
    }
    Node* bound = bound_value(document, hit.id);
    if (bound != nullptr) {
        // a module is answered by the module itself, the other values by the statement that binds
        // them (`from m import x` binds `x` to the `def` of `m`)
        if (bound->family() == NodeFamily::Module) {
            return bound;
        }
        return definition_of_binding(document->mod.get(), document, hit.id);
    }
    return document->mod != nullptr ? module_definition(document->mod.get(), hit.id) : nullptr;
}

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

Node* module_definition(Module* module, StringRef const& name) {
    if (module == nullptr || str(name).empty()) {
        return nullptr;
    }
    std::vector<StmtNode*> body;
    body_statements(module, body);
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        if (stmt->kind == NodeKind::FunctionDef || stmt->kind == NodeKind::ClassDef) {
            // the name of a definition is a word of its source, not a node of the AST: it is
            // compared with the name the node carries
            Identifier const named = stmt->kind == NodeKind::FunctionDef
                                         ? cast<FunctionDef>(stmt)->name
                                         : cast<ClassDef>(stmt)->name;
            if (str(named) == str(name)) {
                return stmt;
            }
        } else if (stmt->kind == NodeKind::Assign || stmt->kind == NodeKind::AnnAssign) {
            if (binding_target(stmt, name) != nullptr) {
                return stmt;
            }
        }
    }
    return nullptr;
}

// the target of `stmt` when it binds `name`: the `Name` of the target of an `Assign` / `AnnAssign`
// whose target is that name (nullptr: no such target). The target of a statement is the definition
// of the name it binds, so the definition of a name is answered at its target, not at the value of
// its binding
Name* binding_target(StmtNode* stmt, StringRef const& name) {
    if (stmt == nullptr || str(name).empty()) {
        return nullptr;
    }
    if (Assign* assign = cast<Assign>(stmt)) {
        for (ExprNode* target: assign->targets) {
            if (Name* named = cast<Name>(target)) {
                if (named->id == name) {
                    return named;
                }
            }
        }
        return nullptr;
    }
    if (AnnAssign* annotated = cast<AnnAssign>(stmt)) {
        if (Name* named = cast<Name>(annotated->target)) {
            if (named->id == name) {
                return named;
            }
        }
    }
    return nullptr;
}

// the names and the aliases an import statement binds, in order: the name of `import m`, the alias
// of `import m as n`, the name of `from m import x` and the alias of `from m import x as y` (an
// empty alias: the statement gives no `as name`)
void import_names(StmtNode* statement, std::vector<Identifier>& names,
                  std::vector<Identifier>& aliases) {
    if (statement == nullptr) {
        return;
    }
    Array<Alias> const& entries = statement->kind == NodeKind::Import
                                     ? cast<Import>(statement)->names
                                     : statement->kind == NodeKind::ImportFrom
                                           ? cast<ImportFrom>(statement)->names
                                           : Array<Alias>();
    for (Alias const& entry: entries) {
        names.push_back(entry.name);
        aliases.push_back(entry.asname.has_value() ? entry.asname.value() : Identifier());
    }
}

// the definition the `i`-th name of an import statement names in the module it reads: the value of
// the binding sema made for that name (`from m import shout as yell` binds `yell` to the `def
// shout` of `m`; the name is not bound when the statement gives an alias, and the definition is
// then the one the module the statement names holds under that name)
Node* definition_of_import(Document const* document, StmtNode* statement, std::size_t i) {
    if (document == nullptr || statement == nullptr) {
        return nullptr;
    }
    std::vector<Identifier> names;
    std::vector<Identifier> aliases;
    import_names(statement, names, aliases);
    if (i >= names.size() || str(names[i]).empty()) {
        return nullptr;
    }
    if (BindingEntry const* entry = binding_of(document, names[i]); entry != nullptr) {
        return entry->value;
    }
    // the name of a statement that gives an alias is not bound: the definition is the one the
    // module the statement names holds under that name
    NameHit hit;
    hit.id            = names[i];
    hit.node          = statement;
    hit.imported_word = true;
    hit.module_word   = false;
    return imported_name_definition(document, hit);
}

// the target of the statement of a body that binds `name`: the `Name` of the target of the
// `Assign` / `AnnAssign` whose target is that name and whose value is `value` (nullptr: no such
// statement, or no such target). The value of a binding is the expression a name is bound to, not
// the statement that binds it, so the statement is found through the value and its target is the
// definition of the name
Name* binding_statement(Node* body_node, Node* value, StringRef const& name) {
    if (body_node == nullptr || value == nullptr || str(name).empty()) {
        return nullptr;
    }
    std::vector<StmtNode*> body;
    body_statements(body_node, body);
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        if (Assign* assign = cast<Assign>(stmt)) {
            if (assign->value == value) {
                if (Name* target = binding_target(stmt, name)) {
                    return target;
                }
            }
            continue;
        }
        if (AnnAssign* annotated = cast<AnnAssign>(stmt)) {
            if (annotated->value.has_value() && annotated->value.value() == value) {
                if (Name* target = binding_target(stmt, name)) {
                    return target;
                }
            }
        }
    }
    return nullptr;
}

// --------------------------------------------------------------------------------------------
// The locations

// the line `lineno` of `text` (empty: no such line)
std::string line_of(std::string const& text, int lineno) {
    if (lineno < 1) {
        return std::string();
    }
    Lines const lines = split_lines(std::string_view(text));
    return line_text(lines, text, std::size_t(lineno) - 1);
}

// the word of the source a definition carries: the name of a `def` / `class`, the target of an
// assignment, the name of an import (`import m`, `from m import x`), nothing for the other
// definitions (a module, a call)
//
// The word is returned by value: `str` of a `StringRef` makes a `String` (a stringstream, see
// src/utilities/names.h), so a `string_view` over it would be a view of a temporary that is gone
// when the function returns
std::string definition_word(Node* definition) {
    if (definition == nullptr) {
        return std::string();
    }
    switch (definition->kind) {
    case NodeKind::FunctionDef: {
        FunctionDef* def = cast<FunctionDef>(definition);
        return def != nullptr ? std_string(String(str(def->name))) : std::string();
    }
    case NodeKind::ClassDef: {
        ClassDef* def = cast<ClassDef>(definition);
        return def != nullptr ? std_string(String(str(def->name))) : std::string();
    }
    case NodeKind::Assign: {
        Assign* assign = cast<Assign>(definition);
        Name* target = assign != nullptr && !assign->targets.empty()
                           ? cast<Name>(assign->targets[0])
                           : nullptr;
        return target != nullptr ? std_string(String(str(target->id))) : std::string();
    }
    case NodeKind::AnnAssign: {
        AnnAssign* assign = cast<AnnAssign>(definition);
        Name* target = assign != nullptr ? cast<Name>(assign->target) : nullptr;
        return target != nullptr ? std_string(String(str(target->id))) : std::string();
    }
    case NodeKind::Import: {
        Import* import = cast<Import>(definition);
        if (import != nullptr && !import->names.empty()) {
            // the module an `import m as n` binds is the name it is imported as
            Alias const& first = import->names[0];
            if (first.asname.has_value()) {
                return std_string(String(str(first.asname.value())));
            }
            return std_string(String(str(first.name)));
        }
        return std::string();
    }
    case NodeKind::ImportFrom: {
        ImportFrom* from = cast<ImportFrom>(definition);
        if (from != nullptr && !from->names.empty()) {
            // the name of a `from m import x as y` is the name it is imported as
            Alias const& first = from->names[0];
            if (first.asname.has_value()) {
                return std_string(String(str(first.asname.value())));
            }
            return std_string(String(str(first.name)));
        }
        return std::string();
    }
    default:
        return std::string();
    }
}

// the file a module of the store's importer was read from (empty: the server did not read it).
// The importer records the file it read the module from (ImportLib::module_file), which is the file
// the ranges of its AST are about
std::string module_file_of(DocumentStore& store, Module* module) {
    if (module == nullptr || str(module->name).empty()) {
        return std::string();
    }
    return store.module_file(module->name);
}

// the uri of the document a module is: the uri the client opened it under when the server holds it
// as one of its documents (the uri of a document is the one the client sent, not a path of the
// workspace), the file the importer read it from when the module is one it read
std::string module_uri(DocumentStore& store, Module* module, std::string const& opened_uri) {
    if (module == nullptr) {
        return std::string();
    }
    for (String const& uri: store.opened_uris()) {
        Document const* document = store.document(uri);
        if (document != nullptr && document->mod.get() == module) {
            return std::string(uri.data(), uri.size());
        }
    }
    std::string const file = module_file_of(store, module);
    if (!file.empty()) {
        return file_uri(String(file.c_str()));
    }
    return opened_uri;
}

// the text of a module the store's importer read: the file it was read from. An imported module is
// not a document of the client, so its text is not the text of the opened document: the ranges of
// its AST are about that file, and they are converted with it
std::string read_module_text(DocumentStore& store, Module* module) {
    if (module == nullptr) {
        return std::string();
    }
    std::string const file = module_file_of(store, module);
    if (file.empty()) {
        return std::string();
    }
    std::ifstream source(file);
    if (!source) {
        return std::string();
    }
    return std::string((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
}

// one location: {"uri": ..., "range": {"start", "end"}}. Null when the range is unknown: a
// location without a range is not one a client can go to
jsonrpc::Value location_json(std::string uri, DiagnosticRange const& range, std::string const& text) {
    jsonrpc::Value const converted = range_json(range, text);
    if (converted.is_null()) {
        return jsonrpc::Value();
    }
    jsonrpc::Object members;
    members.emplace_back("uri", jsonrpc::Value(std::move(uri)));
    members.emplace_back("range", converted);
    return jsonrpc::Value(std::move(members));
}

// the definition as a location: the node of the definition, the text its ranges are converted with
// and the uri of that text. A definition of another module is located in that module, at the file
// the importer read it from
bool location_of(DocumentStore& store, Node* definition, Document const* document,
                 std::string const& uri, jsonrpc::Value& out) {
    if (definition == nullptr || document == nullptr) {
        return false;
    }
    // the uri of the definition: the uri of the document the client opened when the definition is
    // in that document, the file the module was read from when it is in another module (an import:
    // the AST of the imported module belongs to the importer of the store, its uri is the file it
    // was read from, not a path of the workspace of the client)
    Module* foreign = tree_module(definition);
    if (foreign == nullptr) {
        return false;
    }
    // the text the ranges of the definition are converted with: the text of the client and its uri
    // for the document it holds, the file of the importer and its uri for a module it read (the
    // AST of an imported module is not the text of the client, and its ranges are about its own
    // source)
    bool const in_document = foreign == document->mod.get();
    std::string const text = in_document ? document->text : read_module_text(store, foreign);
    std::string location_uri = module_uri(store, foreign, uri);
    if (location_uri.empty()) {
        return false;
    }
    // a module the importer did not read from a file (a module of the runtime, a module that was
    // not found): its ranges are not about a source the client can open, so there is no location
    // to answer
    if (text.empty()) {
        return false;
    }
    DiagnosticRange const range = DiagnosticRange::of(definition);
    // a definition that carries no range of its own (a module: the module node is the module, it
    // has no line of its own) is answered with the start of the text of the module it names
    if (!range.known() && definition->family() != NodeFamily::Module) {
        return false;
    }
    // a module is the file it was read from: its first line, from its first character to its last
    if (definition->family() == NodeFamily::Module) {
        DiagnosticRange start = DiagnosticRange::of(1, 0, 0);
        Lines const lines     = split_lines(std::string_view(text));
        if (lines.starts.size() > 0) {
            start.end_lineno     = int(lines.starts.size()) - 1;
            start.end_col_offset = int(line_text(lines, text, lines.starts.size() - 1).size());
        }
        out = location_json(location_uri, start, text);
        return !out.is_null();
    }
    // the word of the source the definition carries: the name of a `def` / `class` (looked for
    // after its keyword, the statement is more than its name), the target of an assignment, the
    // name of an import. The word is looked for on the line of the definition, in the text of the
    // module that holds it: the line of the statement of the module that imported it is a line of
    // that module, and the word of its own definition is a word of that line
    std::string const word = definition_word(definition);
    if (!word.empty()) {
        std::size_t const after = std::size_t(std::max(range.col_offset, 0)) +
                                  keyword_width(definition);
        std::string const line = line_of(text, range.lineno);
        DiagnosticRange const named = word_range(line, range.lineno, word, after);
        if (named.known()) {
            out = location_json(location_uri, named, text);
            return !out.is_null();
        }
        // the word is not a whole word of the line (`def greet(name: str)`: the name of the `def`
        // ends on the `(`): the word itself is the definition, after the keyword that introduces
        // it, on the line of the definition
        std::size_t const found = line.find(word, after);
        std::size_t const named_col =
            found == std::string::npos ? std::size_t(std::max(range.col_offset, 0)) : found;
        DiagnosticRange named_word;
        named_word.lineno         = range.lineno;
        named_word.col_offset     = int(named_col);
        named_word.end_lineno     = range.lineno;
        named_word.end_col_offset = int(named_col) + int(word.size());
        out = location_json(location_uri, named_word, text);
        return !out.is_null();
    }
    out = location_json(location_uri, range, text);
    return !out.is_null();
}

// --------------------------------------------------------------------------------------------
// The references

// the range of a node, when it carries one (unknown: the node has no line of its own, the `str` of
// an annotation, a module)
DiagnosticRange range_of(Node const* node) {
    DiagnosticRange range = DiagnosticRange::of(node);
    return range.known() ? range : DiagnosticRange();
}

// the range of the word of a definition in the text of the document that holds it: the name of a
// `def` / `class` (looked for after its keyword, the statement is more than its name), the target
// of an assignment, the word of an import. The word is looked for on the line of the definition,
// so a definition of another module is looked for in the file that module was read from
DiagnosticRange definition_range(Document const* document, Node* definition,
                                 std::string const& text) {
    if (definition == nullptr) {
        return DiagnosticRange();
    }
    DiagnosticRange const range = DiagnosticRange::of(definition);
    if (!range.known()) {
        return DiagnosticRange();
    }
    std::string const word = definition_word(definition);
    if (word.empty()) {
        return range;
    }
    std::size_t const after = std::size_t(std::max(range.col_offset, 0)) + keyword_width(definition);
    if (DiagnosticRange const named =
            word_range(line_of(text, range.lineno), range.lineno, word, after);
        named.known()) {
        return named;
    }
    return range;
}

// the word of a `Name` of the document: the node itself carries the range of its identifier
DiagnosticRange name_range(Document const* document, Name* use) {
    DiagnosticRange range = range_of(use);
    if (!range.known()) {
        return range;
    }
    std::string const line = line_of(document->text, range.lineno);
    if (DiagnosticRange const found =
            word_range(line, range.lineno, std_string(str(use->id)),
                       std::size_t(std::max(range.col_offset, 0)));
        found.known()) {
        return found;
    }
    return range;
}

// the range of the word of an `Attribute`: the attribute word of `pt.x`, looked for on the line of
// the attribute
DiagnosticRange attribute_range(Document const* document, Attribute const* attr) {
    DiagnosticRange const range = range_of(attr);
    if (!range.known()) {
        return range;
    }
    std::string const line = line_of(document->text, range.lineno);
    if (DiagnosticRange const found =
            word_range(line, range.lineno, std_string(str(attr->attr)),
                       std::size_t(std::max(range.col_offset, 0)));
        found.known()) {
        return found;
    }
    return range;
}

// the range of the word of an alias of an import: the name of `from m import x` and its alias of
// `from m import x as y`, each at the location the parser gave its own `Alias` (the alias spans
// `x as y`, so the word is looked for in it, at its own column)
DiagnosticRange alias_range(Document const* document, StmtNode* statement,
                            std::size_t which, bool alias) {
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
    std::string const line = line_of(document->text, found.lineno);
    if (DiagnosticRange const word =
            word_range(line, found.lineno, std_string(str(id)),
                       std::size_t(std::max(found.col_offset, 0)));
        word.known()) {
        return word;
    }
    return DiagnosticRange();
}

// the same definition, read in two trees: the document of a module and the copy of it the importer
// read for the document that imports it are different trees of the same file
bool same_definition(DocumentStore& store, Node* a, Node* b) {
    if (a == b) {
        return true;
    }
    Module* ma = tree_module(a);
    Module* mb = tree_module(b);
    if (a == nullptr || b == nullptr || a->kind != b->kind || ma == nullptr || mb == nullptr) {
        return false;
    }
    std::string const uri = module_uri(store, ma, std::string());
    if (uri.empty() || uri != module_uri(store, mb, std::string())) {
        return false;
    }
    DiagnosticRange const ra = DiagnosticRange::of(a);
    DiagnosticRange const rb = DiagnosticRange::of(b);
    return ra.known() && ra.lineno == rb.lineno && ra.col_offset == rb.col_offset;
}

// the words of the imports of a document that name the definition `definition`: the name `x` of
// `from m import x` and of `from m import x as y` is a reference whatever the word under the cursor
// and whatever includeDeclaration says. The alias `y` carries another word: it is a reference only
// when the references are looked for under `y` (see "Known limits of the navigation")
void collect_alias_references(DocumentStore& store, Document const* document, Node* definition,
                              StringRef const& name, std::vector<DiagnosticRange>& out) {
    if (document == nullptr || document->mod == nullptr || definition == nullptr ||
        str(name).empty()) {
        return;
    }
    for (GCObject* child: document->mod->get_children()) {
        StmtNode* statement = dynamic_cast<StmtNode*>(child);
        if (statement == nullptr ||
            (statement->kind != NodeKind::Import && statement->kind != NodeKind::ImportFrom)) {
            continue;
        }
        std::vector<Identifier> names;
        std::vector<Identifier> aliases;
        import_names(statement, names, aliases);
        for (std::size_t i = 0; i < names.size(); i++) {
            if (!same_definition(store, definition_of_import(document, statement, i), definition)) {
                continue;
            }
            out.push_back(alias_range(document, statement, i, false));
            if (str(aliases[i]) == str(name)) {
                out.push_back(alias_range(document, statement, i, true));
            }
        }
    }
}

// a reference of a definition in one document: the word of a `Name` of the document that carries
// the name the definition is bound to, the word of an `Attribute` whose attribute is that name,
// the word of the name of a `def` / `class` whose name is that name, and the word of the alias of
// an import that binds the definition (`from m import shout as yell`: `yell` is a use of the
// `def shout`). The declaration itself (the target of the assignment that binds the name, the name
// of the definition, the name an import binds) is a reference only when the client asked for it,
// and then only once
void collect_references(DocumentStore& store, Document const* document, Node* definition,
                        StringRef const& name, bool include_declaration,
                        std::vector<DiagnosticRange>& out) {
    if (document == nullptr || document->mod == nullptr || definition == nullptr ||
        str(name).empty()) {
        return;
    }
    // the word of the name the references are looked for, as the `String` a `StringRef` compares
    // with: the `str` of a `StringRef` is a temporary, so the comparison is made with it here
    String const word = str(name);

    std::function<void(Node*)> walk = [&](Node* node) {
        if (node == nullptr) {
            return;
        }
        // a node that carries no range of its own is not answered with a range: the `str` of an
        // annotation is a child of the `def` it annotates and has no line of its own, and the walk
        // goes on through it (the children of a `def` are the uses of the words of its signature)
        if (node->kind == NodeKind::Name) {
            Name* use = cast<Name>(node);
            if (use != nullptr && use->id == word && !locally_bound(use, word)) {
                // a use of the name is a reference of the definition whatever the range it carries.
                // The target of the assignment that binds the name is the declaration: it is a
                // reference only when the client asked for the declaration, and then once
                bool const declaration =
                    node == definition ||
                    (node->get_parent() != nullptr &&
                     (node->get_parent()->kind == NodeKind::Assign ||
                      node->get_parent()->kind == NodeKind::AnnAssign) &&
                     binding_target(cast<StmtNode>(const_cast<Node*>(node->get_parent())), name) !=
                         nullptr);
                // the declaration is answered only when the client asked for it: a use of the name
                // is a reference whatever the client asks
                if (!declaration || include_declaration) {
                    if (DiagnosticRange const found = name_range(document, use); found.known()) {
                        out.push_back(found);
                    }
                }
            }
        } else if (node->kind == NodeKind::Attribute) {
            // the word of the attribute of `pt.x`: the attribute is a word of the source too, and
            // it is a reference of the definition when the word is the name the references are
            // looked for under (`nav_greeter.shout` is a reference of the `def shout`)
            Attribute const* attr = cast<Attribute>(const_cast<Node*>(node));
            if (attr != nullptr && attr->attr == name) {
                if (DiagnosticRange const found = attribute_range(document, attr);
                    found.known()) {
                    out.push_back(found);
                }
            }
        }
        for (GCObject* child: node->get_children()) {
            if (Node* child_node = dynamic_cast<Node*>(child)) {
                walk(child_node);
            }
        }
    };

    walk(document->mod.get());

    // the words of the imports of the document that use the definition: the name an import binds
    // and the alias of `from m import x as y` (see collect_alias_references)
    collect_alias_references(store, document, definition, name, out);
}

// the documents that read the module a definition belongs to: the document of that module itself,
// the documents that hold a binding whose value is a node of it (an import binds the definitions of
// the module it read), and the documents whose module is the module under the name of the module
// of the definition (the client opened `greeter.py` and the document imports it as `greeter`: the
// two are different trees, and the uses of the definition are in the one the client opened)
//
// a binding sema made without a value (`from m import shout as yell`, a module sema did not read)
// reads the module the import that binds it names: the name is looked for in the import statements
// of the document, in order, and the first one whose names are bound in another tree is it
Module* imports_module(Document const* document, StringRef const& name) {
    if (document == nullptr || document->mod == nullptr || str(name).empty()) {
        return nullptr;
    }
    for (GCObject* child: document->mod->get_children()) {
        Node* statement = dynamic_cast<Node*>(child);
        if (statement == nullptr ||
            (statement->kind != NodeKind::Import && statement->kind != NodeKind::ImportFrom)) {
            continue;
        }
        NameHit hit;
        hit.id            = name;
        hit.node          = statement;
        hit.imported_word = true;
        hit.module_word   = false;
        if (Module* foreign = imported_module(document, hit)) {
            return foreign;
        }
    }
    return nullptr;
}

Array<std::pair<Document const*, String>> readers(DocumentStore& store, Module* module) {
    Array<std::pair<Document const*, String>> documents;
    if (module == nullptr) {
        return documents;
    }
    std::string const name = std_string(module->name);
    for (String const& uri: store.opened_uris()) {
        Document const* document = store.document(uri);
        if (document == nullptr || document->mod == nullptr || document->sema == nullptr) {
            continue;
        }
        // the document of the module itself: the module the client opened under that uri is the
        // module the importer read it from. The two are different trees when the client opened the
        // file a document imports (`nav_greeter.py` opened next to the document that reads it), so
        // the file the module was read from is compared too: the document of that file is the
        // document of the module
        bool own = document->mod.get() == module ||
                   (!name.empty() && std_string(document->mod->name) == name) ||
                   module_file_of(store, document->mod.get()) == module_file_of(store, module);
        // the document that read the module: an import binds the names of the module it read, and
        // the binding of a name of a `from m import x` is the definition of that module. A binding
        // sema made without a value (`from m import shout as yell`, a module sema did not read) is
        // read from the module the import names, through the import statement of the document
        bool reader = false;
        for (BindingEntry const& binding: document->sema->bindings.bindings) {
            if (binding.value != nullptr) {
                reader = tree_module(binding.value) == module;
            } else if (binding.imported) {
                reader = imports_module(document, binding.name) == module;
            }
            if (reader) {
                break;
            }
        }
        if (own || reader) {
            documents.emplace_back(document, std::string(uri.data(), uri.size()));
        }
    }
    return documents;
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

// the document of a request, its text and the word under the cursor (false: the request is not
// about an open document with a position inside it)
bool hit_of(DocumentStore& store, jsonrpc::Value const& params, Document const*& document,
            std::string& text, NameHit& hit) {
    std::string uri = document_uri(params);
    if (uri.empty()) {
        return false;
    }
    String const uri_value(uri.c_str());
    if (!store.is_open(uri_value)) {
        return false;
    }
    LspPosition position;
    if (!request_position(params, position)) {
        return false;
    }
    text = store.text(uri_value);
    LythonPosition location;
    if (!lython_position(position, text, location)) {
        return false;
    }
    document = store.document(uri_value);
    if (document == nullptr || document->mod == nullptr) {
        return false;
    }
    hit = name_at(document->mod.get(), document->sema != nullptr, location, text);
    return str(hit.id).size() != 0;
}

}  // namespace

// --------------------------------------------------------------------------------------------
// The requests

jsonrpc::Value definition(DocumentStore& store, jsonrpc::Value const& params) {
    Document const* document = nullptr;
    std::string     text;
    NameHit         hit;
    if (!hit_of(store, params, document, text, hit)) {
        return jsonrpc::Value();
    }

    jsonrpc::Value location;
    if (!location_of(store, definition_at(document, document->mod.get(), hit), document,
                     document_uri(params), location)) {
        return jsonrpc::Value();
    }

    // the answer is an array of locations: one for one definition
    jsonrpc::Array locations;
    locations.push_back(std::move(location));
    return jsonrpc::Value(std::move(locations));
}

jsonrpc::Value references(DocumentStore& store, jsonrpc::Value const& params) {
    Document const* document = nullptr;
    std::string     text;
    NameHit         hit;
    if (!hit_of(store, params, document, text, hit)) {
        return jsonrpc::Value();
    }

    // a parameter is a local: its references are not answered (see the docs)
    Node* definition_node = hit.parameter ? nullptr : definition_at(document, document->mod.get(), hit);
    if (definition_node == nullptr) {
        return jsonrpc::Value();
    }

    bool include_declaration = false;
    if (jsonrpc::Value const* context = params.find("context")) {
        if (context->is_object()) {
            if (jsonrpc::Value const* flag = context->find("includeDeclaration")) {
                include_declaration = flag->is_bool() && flag->as_bool();
            }
        }
    }

    // the name the references are looked for under: the word under the cursor, which is the word
    // the uses carry (`from m import shout as yell` is used as `yell`, and the `def` it names
    // carries the word `shout`, which is not a word of the document that reads it). The attribute
    // of `pt.x` is looked for under the word of the attribute: the word of the value of the
    // attribute (`nav_greeter` of `nav_greeter.shout`) is not a use of the declaration the
    // attribute resolves to
    bool const attribute = hit.node != nullptr && hit.node->kind == NodeKind::Attribute;
    std::string const named(definition_word(definition_node));
    String const word(attribute || str(hit.id).empty() ? named : std_string(str(hit.id)));

    jsonrpc::Array locations;
    // one location once: the same word of the same file is one reference, whatever document the
    // server read it in. The declaration is added here too, when the client asked for it, so that
    // it is never answered twice (a definition that is also a use of itself is one location)
    auto keep = [&](std::string const& uri, DiagnosticRange const& range, std::string const& text) {
        if (!range.known()) {
            return;
        }
        for (jsonrpc::Value const& kept: locations) {
            jsonrpc::Value const* kept_uri   = kept.find("uri");
            jsonrpc::Value const* kept_range = kept.find("range");
            if (kept_uri != nullptr && kept_range != nullptr && kept_uri->as_string() == uri &&
                *kept_range == range_json(range, text)) {
                return;
            }
        }
        if (jsonrpc::Value location = location_json(uri, range, text); !location.is_null()) {
            locations.push_back(std::move(location));
        }
    };

    // the module the references are looked for in: the module the definition belongs to. A
    // definition of another module (the `def` an import names) is answered from that module, and
    // its uses are the words of the documents that read it
    Module* owner = tree_module(definition_node);
    if (owner == nullptr) {
        owner = document->mod.get();
    }

    StringRef const name(word);
    for (auto const& reader: readers(store, owner)) {
        Document const* other = reader.first;
        std::string const other_uri(reader.second);
        std::vector<DiagnosticRange> found;
        collect_references(store, other, definition_node, name, include_declaration, found);
        for (DiagnosticRange const& range: found) {
            keep(other_uri, range, other->text);
        }
    }

    // the declaration itself, when the client asked for it: the location of the definition, once,
    // and only then. The uses collected above never carry it
    if (include_declaration) {
        Module* foreign = tree_module(definition_node);
        if (foreign != nullptr) {
            bool const in_document = foreign == document->mod.get();
            std::string const uri  = module_uri(store, foreign, document_uri(params));
            std::string const text = in_document ? document->text : read_module_text(store, foreign);
            if (!uri.empty() && !text.empty()) {
                keep(uri, definition_range(document, definition_node, text), text);
            }
        }
    }

    if (locations.empty()) {
        return jsonrpc::Value();
    }
    return jsonrpc::Value(std::move(locations));
}

}  // namespace lython