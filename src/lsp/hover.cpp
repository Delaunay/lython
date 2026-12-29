// The language methods of `lython lsp`: the hover of a name (its type and the docstring of its
// definition), on top of the document store.
//
// The requests are answered from the documents the store holds: a document that was never opened
// has no analysis, and a request on it is answered with nothing rather than with a re-read of
// the file on the disk.

#include "lsp/lsp.h"

#include "ast/ops.h"
#include "sema/builtin_stub.h"
#include "sema/sema.h"
#include "utilities/printing.h"
#include "utilities/recursion.h"
#include "utilities/strings.h"

#include <functional>
#include <limits>
#include <sstream>

namespace lython {

namespace {

std::string std_string(String const& text) {
    return std::string(text.data(), text.size());
}

// the lython strings are built with the allocator of the project: the names are assembled as
// std::string, the standard library builds
String ly_string(std::string const& text) {
    return String(text.begin(), text.end());
}
// the same, the other way round
std::string ly_to_std(String const& text) {
    return std::string(text.begin(), text.end());
}

// --------------------------------------------------------------------------------------------
// The parameters of the requests

// the member named `key` of an object, as a string (null or absent: the empty string)
std::string member_string(jsonrpc::Value const& params, char const* key) {
    jsonrpc::Value const* value = params.find(key);
    return value != nullptr && value->is_string() ? value->as_string() : std::string();
}

// the member named `key` of an object, as a position (absent or null: false)
bool member_position(jsonrpc::Value const& params, char const* key, LspPosition& out) {
    jsonrpc::Value const* value = params.find(key);
    if (value == nullptr || !value->is_object()) {
        return false;
    }
    jsonrpc::Value const* line = value->find("line");
    jsonrpc::Value const* col  = value->find("character");
    if (line == nullptr || col == nullptr || !line->is_int() || !col->is_int()) {
        return false;
    }
    out.line      = int(line->as_int());
    out.character = int(col->as_int());
    return true;
}

// --------------------------------------------------------------------------------------------
// The types as python writes them

// the type of a value as python writes it (`int`, `Array[str]`, `Point`, `Iterable[str]`),
// `depth` keeps the recursive types bounded
std::string type_name(TypeExpr* type, int depth = 0) {
    if (type == nullptr || depth > 8) {
        return std::string();
    }

    switch (type->kind) {
    case NodeKind::BuiltinType: {
        BuiltinType* builtin = cast<BuiltinType>(type);
        return builtin != nullptr ? std_string(str(builtin->name)) : std::string();
    }
    case NodeKind::Name: {
        Name* name = cast<Name>(type);
        return name != nullptr ? std_string(str(name->id)) : std::string();
    }
    case NodeKind::ClassType: {
        ClassType* cls = cast<ClassType>(type);
        if (cls == nullptr || cls->def == nullptr) {
            return std::string();
        }
        // a class is a type: the hover says what it is, not only its name
        return "class " + std_string(str(cls->def->name));
    }
    case NodeKind::ArrayType: {
        ArrayType* array = cast<ArrayType>(type);
        return "Array[" + type_name(array != nullptr ? array->value : nullptr, depth + 1) + "]";
    }
    case NodeKind::SetType: {
        SetType* set = cast<SetType>(type);
        return "Set[" + type_name(set != nullptr ? set->value : nullptr, depth + 1) + "]";
    }
    case NodeKind::DictType: {
        DictType* dict = cast<DictType>(type);
        return "Dict[" + type_name(dict != nullptr ? dict->key : nullptr, depth + 1) + ", " +
               type_name(dict != nullptr ? dict->value : nullptr, depth + 1) + "]";
    }
    case NodeKind::TupleType: {
        TupleType* tuple = cast<TupleType>(type);
        if (tuple == nullptr) {
            return std::string();
        }
        Array<String> members;
        for (TypeExpr* elt: tuple->types) {
            members.push_back(ly_string(type_name(elt, depth + 1)));
        }
        String joined = join(String(", "), members);
        String prefix = tuple->variadic ? joined + String(", ...") : joined;
        return ly_to_std(String("Tuple[").append(prefix).append("]"));
    }
    case NodeKind::Arrow: {
        // (int, str) -> bool
        Arrow* arrow = cast<Arrow>(type);
        if (arrow == nullptr) {
            return std::string();
        }
        Array<String> args;
        for (TypeExpr* arg: arrow->args) {
            args.push_back(ly_string(type_name(arg, depth + 1)));
        }
        String returns   = ly_string(type_name(arrow->returns, depth + 1));
        String signature = String("Callable[[").append(join(String(", "), args)).append("], ")
                               .append(returns)
                               .append("]");
        return ly_to_std(signature);
    }
    case NodeKind::Subscript: {
        // Iterable[str], Iterator[int]
        Subscript* sub = cast<Subscript>(type);
        if (sub == nullptr) {
            return std::string();
        }
        return type_name(sub->value, depth + 1) + "[" + type_name(sub->slice, depth + 1) + "]";
    }
    case NodeKind::BinOp: {
        // int | None: a union of types
        BinOp* op = cast<BinOp>(type);
        if (op != nullptr && op->op == BinaryOperator::BitOr) {
            return type_name(op->left, depth + 1) + " | " + type_name(op->right, depth + 1);
        }
        return std::string();
    }
    default:
        break;
    }

    // the types sema does not model are printed as the code that makes them
    StringStream printed;
    try {
        print(type, printed);
    } catch (RecursionDepthError const&) {
        return std::string();
    }
    return std_string(printed.str());
}

// --------------------------------------------------------------------------------------------
// The definitions

// the definition a name refers to: the node sema bound it to (a `def`, a `class`, an import,
// the target of an assignment, a module), or nullptr
Node* definition_of(Node* value) {
    if (value == nullptr) {
        return nullptr;
    }
    switch (value->kind) {
    case NodeKind::Import:
    case NodeKind::ImportFrom:
    case NodeKind::Module:
    case NodeKind::FunctionDef:
    case NodeKind::ClassDef:
    case NodeKind::TypeAlias:
    case NodeKind::Name:
    case NodeKind::Assign:
    case NodeKind::AnnAssign:
        return value;
    default:
        return nullptr;
    }
}

// the docstring of a definition, nullptr when it has none
Docstring const* docstring_of(Node* definition) {
    if (definition == nullptr) {
        return nullptr;
    }
    switch (definition->kind) {
    case NodeKind::FunctionDef: {
        FunctionDef* def = cast<FunctionDef>(definition);
        return def != nullptr && def->docstring.has_value() ? &def->docstring.value() : nullptr;
    }
    case NodeKind::ClassDef: {
        ClassDef* def = cast<ClassDef>(definition);
        return def != nullptr && def->docstring.has_value() ? &def->docstring.value() : nullptr;
    }
    default:
        return nullptr;
    }
}

// the binding a definition is bound to: the last one whose value is `definition` (a name bound
// twice, `f = 1` then `def f()`, is the function). The lookup is by the definition itself, not by
// name: a method and a module function of the same name are two definitions, and only one of them
// holds this one
BindingEntry const* binding_of_definition(Bindings const& bindings, Node* definition) {
    if (definition == nullptr) {
        return nullptr;
    }
    BindingEntry const* found = nullptr;
    for (BindingEntry const& entry: bindings.bindings) {
        if (entry.value == definition) {
            found = &entry;
        }
    }
    return found;
}

// the docstring of a builtin declaration (a function of builtins.pyi, a class of the stub)
Docstring const* builtin_docstring(Node* definition) {
    if (definition == nullptr) {
        return nullptr;
    }
    BuiltinStub const& stub = builtin_stub();
    // the declarations of builtins.pyi: the function they declare, when the binding holds one
    // (the arrow of the stub is made by the stub itself, its parent is the declaration)
    if (definition->kind == NodeKind::Arrow) {
        // the declaration of a builtin function: its arrow, made by the stub
        Node* parent = const_cast<Node*>(definition->get_parent());
        if (parent != nullptr && parent->kind == NodeKind::FunctionDef) {
            if (Overloads const* overloads = stub.function(parent)) {
                return overloads->empty() ? nullptr : docstring_of(overloads->front().decl);
            }
        }
        return nullptr;
    }
    if (Overloads const* overloads = stub.function(definition)) {
        return overloads->empty() ? nullptr : docstring_of(overloads->front().decl);
    }
    if (StubClass const* cls = stub.regular_class(definition)) {
        return docstring_of(cls->def);
    }
    return nullptr;
}

// --------------------------------------------------------------------------------------------
// The hover

struct NameHit {
    // the node the hover is about: a `Name`, or the `Attribute` whose attribute is under the
    // cursor (nullptr for the name of a definition, which is not a node)
    Node const* node = nullptr;
    // the identifier the hover is about: the name of a name or of an attribute, the name of a
    // definition (a word of the source, not a node)
    StringRef id;
    // the range of the name in the document (lython: lines from 1, columns in bytes)
    DiagnosticRange range;
};

bool is_identifier_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// the word of the source of an identifier: the name of a `def` / `class` and the attribute of an
// `Attribute` are not nodes of the AST, their word is looked for in the line they are on, after
// the node that carries them (`async def`, `def  h`, `pt . x`: the word is found, not counted)
DiagnosticRange identifier_range(std::string const& line, DiagnosticRange const& range,
                                 Identifier const& name) {
    DiagnosticRange out = DiagnosticRange();
    if (range.lineno < 1 || range.col_offset < 0 || str(name).size() == 0) {
        return out;
    }
    // the word of the line that is the identifier, after the node it belongs to
    std::size_t const width = str(name).size();
    std::size_t       at    = line.find(str(name), std::size_t(range.col_offset));
    if (at == std::string::npos) {
        return out;
    }
    // the whole word: `point` is not the identifier `point` of `points = ...`
    if (at > 0 && is_identifier_char(line[at - 1])) {
        return out;
    }
    if (at + width < line.size() && is_identifier_char(line[at + width])) {
        return out;
    }
    out.lineno         = range.lineno;
    out.col_offset     = int(at);
    out.end_lineno     = range.lineno;
    out.end_col_offset = int(at) + int(width);
    return out;
}

// the name under the cursor: the innermost expression node that starts on its line and ends
// after it. A name is a leaf, the smallest one wins. The name of a definition is a word of the
// source, not a node: it is answered by the statement that declares it.
//
// `position` is a lython location (a line from 1, a column in bytes): the columns of the AST are
// bytes, the LSP positions are converted once, before the walk
NameHit name_at(Module* mod, LythonPosition const& position, std::string const& text) {
    NameHit hit;
    int     found_width = 0;
    // the line of the cursor: the words of the source of the definitions and of the attributes are
    // looked for in it
    Lines const lines = split_lines(std::string_view(text));
    // the line of the cursor, in bytes: the columns of the AST and the columns of the walk are
    // bytes, the position of the client is converted once, before the walk
    std::string line = line_text(lines, text, std::size_t(position.line) - 1);
    // the cursor is inside a word of the line when it is not on one of its edges: the hover of a
    // name is about the word around it, not about the name that ends right before it
    bool inside_word = false;
    for (std::size_t i = position.col; i > 0 && i < line.size(); i--) {
        if (is_identifier_char(line[i - 1]) && is_identifier_char(line[i])) {
            inside_word = true;
            break;
        }
    }

    std::function<void(Node*)> walk = [&](Node* node) {
        if (node == nullptr) {
            return;
        }
        DiagnosticRange range = DiagnosticRange::of(node);
        // the module itself has no location of its own: its children are walked whatever the
        // range of the node is
        if (node->family() != NodeFamily::Module && !range.known()) {
            return;
        }
        int end_lineno = range.end_lineno > 0 ? range.end_lineno : range.lineno;
        // a node without an end column ends at the end of its last line
        int end_col = range.end_col_offset >= 0
                          ? range.end_col_offset
                          : (end_lineno > range.lineno ? std::numeric_limits<int>::max()
                                                       : range.col_offset);

        // the node spans the line of the cursor: it starts on it (or above) and ends on it (or
        // below), and the cursor is inside it
        if (range.known()) {
            if (range.lineno > position.line || end_lineno < position.line) {
                return;
            }
            if (range.lineno == position.line && range.col_offset > position.col) {
                return;
            }
            if (end_lineno == position.line && end_col >= 0 && position.col > end_col) {
                return;
            }
        }

        if (node->kind == NodeKind::Name) {
            int width = end_col - range.col_offset;
            // the cursor is inside the word of the name (not on its right edge, where the next
            // name of the line starts)
            bool under = !inside_word || position.col < end_col || position.col == range.col_offset;
            if (under && (hit.node == nullptr || width < found_width)) {
                Name const* name = cast<Name>(node);
                if (name == nullptr) {
                    return;
                }
                hit.node        = name;
                found_width     = width;
                hit.id          = name->id;
                hit.range       = DiagnosticRange::of(static_cast<Node const*>(name));
            }
            return;
        }

        // `pt.x`: the attribute of the value is a word of the source too, and the hover is about
        // it, not about the value. The attribute is the smallest node on the line that ends after
        // the cursor, so the cursor is inside its last word
        if (node->kind == NodeKind::Attribute) {
            Attribute const* attr = cast<Attribute>(node);
            if (attr != nullptr && end_lineno == position.line && position.col <= end_col &&
                (!inside_word || position.col < end_col) && end_col >= range.col_offset) {
                DiagnosticRange const word = identifier_range(line, range, attr->attr);
                if (word.known() && position.col >= word.col_offset && position.col < word.end_col_offset) {
                    int width = word.end_col_offset - word.col_offset;
                    if (hit.node == nullptr || width < found_width) {
                        hit.node    = attr;
                        found_width = width;
                        hit.id      = attr->attr;
                        hit.range   = word;
                    }
                    return;
                }
            }
        }

        // the name of a definition is an identifier, not a node of its own: the statement is the
        // only node that covers it, so the definition is a candidate for the name under the
        // cursor when the cursor is inside the word that follows its keyword
        if (node->kind == NodeKind::FunctionDef || node->kind == NodeKind::ClassDef) {
            // a `class` is not a `FunctionDef`: each of them reads its own name
            Identifier const& name = node->kind == NodeKind::FunctionDef
                                         ? cast<FunctionDef>(node)->name
                                         : cast<ClassDef>(node)->name;
            if (range.lineno == position.line) {
                DiagnosticRange const word = identifier_range(line, range, name);
                if (word.known() && position.col >= word.col_offset && position.col < word.end_col_offset) {
                    int width = word.end_col_offset - word.col_offset;
                    if (hit.node == nullptr || width < found_width) {
                        hit.node    = node;
                        found_width = width;
                        hit.id      = name;
                        hit.range   = word;
                    }
                }
            }
        }

        // the children of a node are its own children, not the objects it owns: only the nodes
        // are walked
        Array<GCObject*> const& children = node->get_children();
        for (GCObject* child: children) {
            if (Node* child_node = dynamic_cast<Node*>(child)) {
                walk(child_node);
            }
        }
    };

    walk(mod);
    return hit;
}

// the hover of a name: its type and the docstring of its definition
jsonrpc::Value hover_of(Document const& document, NameHit const& hit) {
    if (str(hit.id).size() == 0) {
        return jsonrpc::Value();
    }

    // the type of the name, and the definition it is bound to (its docstring is the second half
    // of the hover)
    std::string type;
    Docstring const* doc = nullptr;

    if (hit.node != nullptr && hit.node->kind == NodeKind::Attribute) {
        // `pt.x`: the attribute sema resolved on the class of the value (its declared type), the
        // attribute of a value of unknown type is unknown
        Attribute const* attr = cast<Attribute>(const_cast<Node*>(hit.node));
        if (attr == nullptr) {
            return jsonrpc::Value();
        }
        if (attr->resolved != nullptr && attr->resolved->type != nullptr) {
            type = type_name(attr->resolved->type);
        }
        doc = docstring_of(definition_of(attr->resolved != nullptr ? attr->resolved->stmt : nullptr));
    } else if (hit.node != nullptr &&
               (hit.node->kind == NodeKind::FunctionDef || hit.node->kind == NodeKind::ClassDef)) {
        // the name of a definition: the node under the cursor is the definition itself, so the
        // hover is about it. Its type is the type sema bound to it (the arrow of a function, the
        // type of a class), and its docstring is the one it carries
        Node* const definition = const_cast<Node*>(hit.node);
        // the binding of the definition, when the name is bound to it: a method `f` under a
        // module function `f` is bound only inside the class body, and the module binding of the
        // name is the other definition. The binding is looked up by the definition, not by name
        BindingEntry const* entry =
            document.sema != nullptr ? binding_of_definition(document.sema->bindings, definition)
                                     : nullptr;
        if (entry != nullptr && entry->type != nullptr) {
            type = type_name(entry->type);
        }
        doc = docstring_of(definition);
        if (doc == nullptr && entry != nullptr) {
            doc = builtin_docstring(entry->value);
        }
    } else if (hit.node != nullptr) {
        // a name: the type sema stored on the node when it resolved it (SemanticAnalyser::name).
        // Looking the name up in the module bindings would answer with the binding of the module
        // for a name of a function or of a class, and with nothing for a parameter
        TypeExpr* name_type = const_cast<Name*>(static_cast<Name const*>(hit.node))->type;
        if (name_type != nullptr) {
            type = type_name(name_type);
        }
        // the docstring is the one of the definition the name is bound to: the binding is looked
        // up by name (the type above already comes from the scope the name was resolved in), and
        // only when it is the binding of the same type, so that a local that shadows a module
        // function does not show the docstring of the function
        if (name_type != nullptr && document.sema != nullptr) {
            BindingEntry const* entry = document.sema->bindings.find(hit.id);
            if (entry != nullptr && entry->type == name_type) {
                doc = docstring_of(definition_of(entry->value));
                if (doc == nullptr) {
                    doc = builtin_docstring(entry->value);
                }
            }
        }
    } else {
        return jsonrpc::Value();
    }

    if (type.empty() && doc == nullptr) {
        return jsonrpc::Value();
    }

    StringStream contents;
    if (!type.empty()) {
        contents << "```python\n";
        contents << type;
        contents << "\n```";
    }
    if (doc != nullptr && !doc->docstring.empty()) {
        if (!type.empty()) {
            contents << "\n\n";
        }
        contents << doc->docstring;
    }

    jsonrpc::Object members;
    members.emplace_back("contents", jsonrpc::Value(jsonrpc::Object{
                                         {"kind", jsonrpc::Value("markdown")},
                                         {"value", jsonrpc::Value(std_string(contents.str()))},
                                     }));
    members.emplace_back("range", range_json(hit.range, document.text));
    return jsonrpc::Value(std::move(members));
}

}  // namespace

// --------------------------------------------------------------------------------------------
// The requests

jsonrpc::Value hover(DocumentStore& store, jsonrpc::Value const& params) {
    // the uri of the document: params.textDocument.uri
    std::string uri;
    if (jsonrpc::Value const* text_document = params.find("textDocument")) {
        uri = text_document->is_object() ? member_string(*text_document, "uri") : std::string();
    }

    LspPosition position;
    if (!member_position(params, "position", position)) {
        throw jsonrpc::InvalidParams("textDocument/hover: no position");
    }

    // the document is read from the text the client sent, not from the disk
    String document_uri(uri.c_str());
    if (!store.is_open(document_uri)) {
        return jsonrpc::Value();
    }

    std::string text = store.text(document_uri);
    LythonPosition location;
    if (!lython_position(position, text, location)) {
        return jsonrpc::Value();
    }

    Document const* document = store.document(document_uri);
    if (document == nullptr || document->mod == nullptr) {
        return jsonrpc::Value();
    }

    NameHit name = name_at(document->mod.get(), location, text);
    return hover_of(*document, name);
}

// --------------------------------------------------------------------------------------------
// The registration

jsonrpc::Value lsp_capabilities() {
    jsonrpc::Object server_capabilities;
    // the documents are kept as they are sent (1: full)
    server_capabilities.emplace_back("textDocumentSync", jsonrpc::Value(1));
    server_capabilities.emplace_back("hoverProvider", jsonrpc::Value(true));
    return jsonrpc::Value(std::move(server_capabilities));
}

void register_lsp_language_methods(jsonrpc::Dispatcher& dispatcher, DocumentStore& store) {
    dispatcher.register_method("textDocument/hover", [&store](jsonrpc::Value const& params) {
        return hover(store, params);
    });
}

}  // namespace lython