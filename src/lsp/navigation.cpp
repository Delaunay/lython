// The navigation of the language server: `textDocument/definition` and `textDocument/references`.
//
// The word under the cursor is read by the same pass the hover reads it with (name_at,
// src/lsp/hover.cpp): a `Name`, the attribute of an `Attribute`, the name of a `def` / `class`, the
// name of a parameter on the line of its `def`, or a word of an import statement (`import m`,
// `from m import x`, `from m import x as y`). What this file adds is the definition that word is
// bound to, and the places where that definition is used:
//
//  * a name is answered by the binding sema made for it (`Bindings::find`), whose value is the
//    definition: a `def`, a `class`, the target of an assignment, an import, a module;
//  * the name of a definition is the definition itself, a parameter is the definition it belongs
//    to, the attribute of `pt.x` is the declaration sema resolved it to;
//  * a binding whose value belongs to another tree (an import: the value is a node of the module
//    the importer of the store read) is answered from that module, and its uri is the file that
//    module was read from, not a path of the workspace of the client.
//
// `definition` always answers an array of locations (one for one definition, several for a name
// bound to more than one), `references` answers every use of the definition in the open documents
// that read its module, plus the declaration when `context.includeDeclaration` asks for it.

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
    if (str(file).empty()) {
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
// The definitions

// the module a node belongs to: the root of the tree it is in (nullptr: no tree of its own)
Module* tree_module(Node* node);

// the binding a name is bound to in a document: the last one sema made for it (nullptr: the name
// is not bound, or the document was not analysed)
BindingEntry const* binding_of(Document const* document, StringRef const& name) {
    if (document == nullptr || document->sema == nullptr || str(name).empty()) {
        return nullptr;
    }
    return document->sema->bindings.find(name);
}

// the definition a name is bound to: the value of its binding
Node* bound_value(Document const* document, StringRef const& name) {
    BindingEntry const* entry = binding_of(document, name);
    return entry != nullptr ? entry->value : nullptr;
}

// the node of the definition a hit names, in the document it was read in (nullptr: the word is not
// bound to a definition)
Node* definition_at(Document const* document, NameHit const& hit) {
    if (document == nullptr || hit.node == nullptr || str(hit.id).empty()) {
        return nullptr;
    }
    // a word of an import: the name it binds is the binding sema made for it (`from m import x`
    // binds `x` to the definition of `x` in `m`, `import m` binds `m` to the module of `m`)
    if (hit.imported_word) {
        BindingEntry const* entry = binding_of(document, hit.id);
        // `from m import x` binds the name to the definition it names in `m`, `import m` binds it
        // to the module of `m`, and a module sema does not read (`import missing`) to nothing
        return entry != nullptr ? entry->value : nullptr;
    }
    // the attribute of `pt.x`: the declaration sema resolved it to
    if (hit.node->kind == NodeKind::Attribute) {
        Attribute const* attr = cast<Attribute>(const_cast<Node*>(hit.node));
        return attr != nullptr && attr->resolved != nullptr ? attr->resolved->stmt : nullptr;
    }
    // a parameter: the definition it belongs to is the hit node itself
    if (hit.parameter) {
        return const_cast<Node*>(hit.node);
    }
    // the name of a `def` / `class`: the node under the cursor is the definition
    if (hit.node->kind == NodeKind::FunctionDef || hit.node->kind == NodeKind::ClassDef) {
        return const_cast<Node*>(hit.node);
    }
    // a name: the binding sema made for it
    return bound_value(document, hit.id);
}

// the module a node belongs to: the root of the tree it is in (nullptr: no tree of its own)
Module* tree_module(Node* node) {
    return node != nullptr ? dynamic_cast<Module*>(GCObject::tree_root(node)) : nullptr;
}

// --------------------------------------------------------------------------------------------
// The locations

// a character of an identifier: the word of a name is looked for as a whole word
bool is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// the range of the whole word `word` on the line `lineno` of `text`, looked for from the column
// `from` (unknown: the word is not on the line, or not as a whole word from there). A word inside
// another word is not the word: `greet` of `greeting` is not found
DiagnosticRange word_range(std::string const& text, int lineno, std::string_view word,
                           std::size_t from = 0) {
    DiagnosticRange out = DiagnosticRange();
    if (lineno < 1 || word.empty()) {
        return out;
    }
    Lines const lines  = split_lines(std::string_view(text));
    std::string line   = line_text(lines, text, std::size_t(lineno) - 1);
    std::size_t       at = from <= line.size() ? line.find(word, from) : std::string::npos;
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

// the word of the source a definition carries: the name of a `def` / `class`, the target of an
// assignment when it is a name, nothing for the other definitions (an import, a module)
std::string_view definition_word(Node* definition) {
    if (definition == nullptr) {
        return std::string_view();
    }
    switch (definition->kind) {
    case NodeKind::FunctionDef: {
        FunctionDef* def = cast<FunctionDef>(definition);
        return def != nullptr ? std::string_view(str(def->name)) : std::string_view();
    }
    case NodeKind::ClassDef: {
        ClassDef* def = cast<ClassDef>(definition);
        return def != nullptr ? std::string_view(str(def->name)) : std::string_view();
    }
    case NodeKind::Assign: {
        Assign* assign = cast<Assign>(definition);
        Name* target = assign != nullptr && !assign->targets.empty()
                           ? cast<Name>(assign->targets[0])
                           : nullptr;
        return target != nullptr ? std::string_view(str(target->id)) : std::string_view();
    }
    case NodeKind::AnnAssign: {
        AnnAssign* assign = cast<AnnAssign>(definition);
        Name* target = assign != nullptr ? cast<Name>(assign->target) : nullptr;
        return target != nullptr ? std::string_view(str(target->id)) : std::string_view();
    }
    default:
        return std::string_view();
    }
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

// the file a module of the store's importer was read from (empty: the server did not read it)
std::string module_file_of(DocumentStore& store, Module* module) {
    return module == nullptr ? std::string()
                             : store.module_file(String(std_string(module->name)));
}

// the uri of the document a module is: the uri the client opened it under when the server holds
// it as one of its documents (the uri of a document is the one the client sent, not a path of the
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

// the text of a module the store's importer read: the file it was read from. An imported module
// is not a document of the client, so its text is not the text of the opened document: the ranges
// of its AST are about that file, and they are converted with it
std::string read_module_text(DocumentStore& store, Module* module) {
    if (module == nullptr || str(module->name).empty()) {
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
    // the text the ranges of the definition are converted with, and the uri of that text: the
    // text of the client and its uri for the document it holds, the file of the importer and its
    // uri for a module it read (the AST of an imported module is not the text of the client, and
    // its ranges are about its own source)
    std::string const text = document->mod.get() == foreign
                                 ? document->text
                                 : read_module_text(store, foreign);
    std::string location_uri = module_uri(store, foreign, uri);
    if (location_uri.empty()) {
        return false;
    }
    // a module the importer did not read from a file (a module of the runtime, a module that was
    // not found): its ranges are not about a source the client can open, so there is no location
    // to answer. The definition is still the answer of `textDocument/references`, which looks the
    // uses of a name up in the documents the server holds
    if (text.empty()) {
        return false;
    }
    DiagnosticRange const range = DiagnosticRange::of(definition);
    if (!range.known()) {
        return false;
    }
    // the word of the source the definition carries: the name of a `def` / `class` (looked for
    // after its keyword, the statement is more than its name) or the target of an assignment
    std::string_view word = definition_word(definition);
    if (!word.empty()) {
        std::size_t const after = std::size_t(std::max(range.col_offset, 0)) +
                                  keyword_width(definition);
        DiagnosticRange const named = word_range(text, range.lineno, word, after);
        if (named.known()) {
            out = location_json(location_uri, named, text);
            return !out.is_null();
        }
    }
    out = location_json(location_uri, range, text);
    return !out.is_null();
}

// --------------------------------------------------------------------------------------------
// The references

// the references of a definition in one document: the word of the name of the definition itself
// (a `def` / `class`) and every `Name` of the document that carries the name it is bound to
void collect_references(Document const* document, Node* definition, StringRef const& name,
                        std::vector<DiagnosticRange>& out) {
    if (document == nullptr || document->mod == nullptr || definition == nullptr) {
        return;
    }
    std::string const text = document->text;

    std::function<void(Node*)> walk = [&](Node* node) {
        if (node == nullptr) {
            return;
        }
        DiagnosticRange range = DiagnosticRange::of(node);
        if (node->family() != NodeFamily::Module && !range.known()) {
            return;
        }
        if (node->kind == NodeKind::FunctionDef || node->kind == NodeKind::ClassDef) {
            // the declaration itself: the word of its name, when this is the definition
            if (node == definition) {
                std::string_view word = definition_word(node);
                if (!word.empty() && range.known()) {
                    std::size_t const after =
                        std::size_t(std::max(range.col_offset, 0)) + keyword_width(node);
                    DiagnosticRange const named = word_range(text, range.lineno, word, after);
                    if (named.known()) {
                        out.push_back(named);
                    }
                }
            }
        } else if (node->kind == NodeKind::Name) {
            Name* use = cast<Name>(node);
            if (use != nullptr && str(use->id) == str(name)) {
                out.push_back(DiagnosticRange::of(static_cast<Node const*>(use)));
            }
        }
        for (GCObject* child: node->get_children()) {
            if (Node* child_node = dynamic_cast<Node*>(child)) {
                walk(child_node);
            }
        }
    };

    walk(document->mod.get());
}

// the documents that read the module a definition belongs to: the document of that module itself,
// and the documents that hold a binding whose value is a node of it (an import binds the
// definitions of the module it read)
Array<std::pair<Document const*, String>> readers(DocumentStore& store, Module* module) {
    Array<std::pair<Document const*, String>> documents;
    if (module == nullptr) {
        return documents;
    }
    for (String const& uri: store.opened_uris()) {
        Document const* document = store.document(uri);
        if (document == nullptr || document->mod == nullptr || document->sema == nullptr) {
            continue;
        }
        if (document->mod.get() == module) {
            // the document of the module itself: it is answered under the uri the client opened it
            // under, not under a path of the workspace
            documents.emplace_back(document, std::string(uri.data(), uri.size()));
            continue;
        }
        for (BindingEntry const& binding: document->sema->bindings.bindings) {
            if (binding.value != nullptr && tree_module(binding.value) == module) {
                documents.emplace_back(document, std::string(uri.data(), uri.size()));
                break;
            }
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
    if (!location_of(store, definition_at(document, hit), document, document_uri(params),
                     location)) {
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

    Node* definition_node = definition_at(document, hit);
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

    jsonrpc::Array locations;
    if (include_declaration) {
        jsonrpc::Value location;
        if (location_of(store, definition_node, document, document_uri(params), location)) {
            locations.push_back(std::move(location));
        }
    }

    // the module the references are looked for in: the module the definition belongs to (another
    // one when the word is an import: the definition is a node of the module the importer read),
    // the module of the definition itself otherwise
    Module* module = tree_module(definition_node);
    if (module == nullptr) {
        module = document->mod.get();
    }
    // the name the references are looked for under in that module: the word under the cursor when
    // the definition is in another module (`greet` of `from greeter import greet` is the `greet`
    // of greeter.py), the name of the definition otherwise
    StringRef name = hit.id;
    if (module != document->mod.get()) {
        String const named(std::string(definition_word(definition_node)));
        if (!named.empty()) {
            name = named;
        }
    }

    for (auto const& reader: readers(store, module)) {
        Document const* other = reader.first;
        std::string const other_uri(reader.second);
        std::vector<DiagnosticRange> found;
        collect_references(other, definition_node, name, found);
        for (DiagnosticRange const& range: found) {
            jsonrpc::Value location = location_json(other_uri, range, other->text);
            if (!location.is_null()) {
                locations.push_back(std::move(location));
            }
        }
    }

    if (locations.empty()) {
        return jsonrpc::Value();
    }
    return jsonrpc::Value(std::move(locations));
}

}  // namespace lython
