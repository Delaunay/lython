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

#include <deque>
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

bool is_identifier_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// the word of the keyword that introduces a definition, in bytes: the name of a `def` / `class`
// is looked for after it, so that `def f` does not take the `f` of `def` and `class s` does not
// take the `s` of `class`
std::size_t keyword_width(Node const* definition) {
    if (definition == nullptr) {
        return 0;
    }
    if (definition->kind == NodeKind::ClassDef) {
        return 5;  // "class"
    }
    // "def", and "async def" when the definition is a coroutine
    FunctionDef const* def = definition->kind == NodeKind::FunctionDef
                                 ? static_cast<FunctionDef const*>(definition)
                                 : nullptr;
    return def != nullptr && def->async ? 10 : 3;
}

// a parameter of a definition, as the hover reads it: its name, the column its word is looked for
// from, and its type (nullptr: the parameter has no type of its own)
struct Param {
    Identifier  name;
    std::size_t from = 0;
    TypeExpr* type = nullptr;
};

// the parameters of a definition, in the order of the source: the positional ones, then the
// keyword only ones, then `*args` and `**kwargs`.
//
// The name of a parameter is the word of the source the AST gives it (`Arg::arg`). The type of a
// parameter that is part of the signature is the one sema bound to it: the argument of the
// signature at the same index, which is the type of the annotation when there is one and the type
// of the default value otherwise. The signature of a method takes the class as its first argument,
// which is the type of `self` too, so the index of the argument of the signature is the index of
// the parameter. `*args` and `**kwargs` are not part of the signature: their type is the
// annotation they carry.
//
// The word of a parameter is looked for from the column of the parameter itself when the AST
// locates it, and from the parenthesis the arguments are in otherwise: the annotation of a
// previous parameter, which may hold the same word, is not taken for it
Array<Param> parameters_of(FunctionDef const* def, bool analysed) {
    Array<Param> params;
    if (def == nullptr) {
        return params;
    }
    // the signature sema bound to the definition (nullptr: the definition was not analysed)
    Arrow const* arrow = def->type != nullptr ? cast<Arrow>(def->type) : nullptr;
    // the groups of the parameters, in the order of the source
    Array<Array<Arg> const*> groups;
    groups.push_back(&def->args.posonlyargs);
    groups.push_back(&def->args.args);
    groups.push_back(&def->args.kwonlyargs);

    int index = 0;
    for (Array<Arg> const* group: groups) {
        for (Arg const& arg: *group) {
            Param param;
            param.name = arg.arg;
            // the column of the `(` of the arguments: the column of the definition, plus the
            // keyword that introduces it, its name and the parenthesis (`async def f(`, `def f(`).
            // A definition whose arguments are on another line has no parenthesis on the line of
            // its name, and the column of the first argument is the one the word is looked for
            // from
            param.from = std::size_t(std::max(def->col_offset, 0)) + keyword_width(def) +
                         str(def->name).size() + 1;
            if (def->args.args.size() > 0 && def->args.args[0].lineno > def->lineno) {
                param.from = std::numeric_limits<std::size_t>::max();
            }
            if (arg.col_offset >= 0 && arg.lineno == def->lineno) {
                // the AST locates the parameter: its own column is the one the word is looked for
                // from
                param.from = std::size_t(arg.col_offset);
            }
            // the type sema bound to the parameter, when the signature has one at this index
            if (arrow != nullptr && index < int(arrow->args.size())) {
                param.type = arrow->args[index];
            }
            index += 1;
            params.push_back(param);
        }
    }
    // `*args` and `**kwargs`: not part of the signature, they follow the positional parameters.
    // Their type is the annotation they carry
    for (Optional<Arg> const& variadic: {def->args.vararg, def->args.kwarg}) {
        if (!variadic.has_value()) {
            continue;
        }
        Arg const& arg = variadic.value();
        Param param;
        param.name = arg.arg;
        param.from = arg.col_offset >= 0 ? std::size_t(arg.col_offset)
                                        : std::size_t(std::max(def->col_offset, 0));
        // the annotation of a variadic parameter is its type when the document was analysed
        if (analysed && arg.annotation.has_value()) {
            param.type = arg.annotation.value();
        }
        params.push_back(param);
    }
    return params;
}

struct NameHit {
    // the node the hover is about: a `Name`, an `Attribute`, or the `FunctionDef` / `ClassDef`
    // whose name is under the cursor (a definition name and a parameter name are words of the
    // source, not nodes of the AST)
    Node const* node = nullptr;
    // the identifier the hover is about: the name of a name or of an attribute, the name of a
    // definition, the name of a parameter of a definition
    StringRef id;
    // the range of the name in the document (lython: lines from 1, columns in bytes)
    DiagnosticRange range;
    // the parameters of the definition the hit is about, when the hit is the name of one of them
    // (the type of a parameter is read from the signature sema bound to the definition)
    std::vector<Param> const* params = nullptr;
    int                      param  = -1;
};

// the word of the source of an identifier: the name of a `def` / `class` and the attribute of an
// `Attribute` are not nodes of the AST, their word is looked for in the line they are on, after
// the node that carries them (`async def`, `def  h`, `pt . x`: the word is found, not counted).
//
// The word is the whole word of the line: `def f` does not take the `f` of `def`, and `self.s`
// does not take the `s` of `self`. Every occurrence of the name is tried, and the first one that
// is a whole word and inside the node wins: the first occurrence of a name is often inside the
// keyword or inside another word of the line.
DiagnosticRange identifier_range(std::string const& line, DiagnosticRange const& range,
                                 Identifier const& name, std::size_t from = 0) {
    DiagnosticRange out = DiagnosticRange();
    if (range.lineno < 1 || range.col_offset < 0 || str(name).size() == 0) {
        return out;
    }
    // the word of the line that is the identifier, after the node it belongs to
    std::size_t const width   = str(name).size();
    std::size_t const start   = std::max(from, std::size_t(std::max(range.col_offset, 0)));
    std::size_t       at      = start <= line.size() ? line.find(str(name), start) : std::string::npos;
    while (at != std::string::npos) {
        // the whole word: `point` is not the identifier `point` of `points = ...`, and `f` is not
        // the identifier `f` of `def f`
        bool whole_word = (at == 0 || !is_identifier_char(line[at - 1])) &&
                          (at + width >= line.size() || !is_identifier_char(line[at + width]));
        if (whole_word) {
            out.lineno         = range.lineno;
            out.col_offset     = int(at);
            out.end_lineno     = range.lineno;
            out.end_col_offset = int(at) + int(width);
            return out;
        }
        at = line.find(str(name), at + 1);
    }
    return out;
}

// the name under the cursor: the innermost expression node that starts on its line and ends
// after it. A name is a leaf, the smallest one wins. The name of a definition is a word of the
// source, not a node: it is answered by the statement that declares it.
//
// `position` is a lython location (a line from 1, a column in bytes): the columns of the AST are
// bytes, the LSP positions are converted once, before the walk
NameHit name_at(Module* mod, bool analysed, LythonPosition const& position,
                std::string const& text) {
    NameHit hit;
    int     found_width = 0;
    // the definitions the walk read, and their parameters: the parameters are looked for after
    // the walk, so that a definition whose name is found is answered by the definition, not by a
    // parameter of another definition of the same line. A deque never moves the vectors it holds,
    // so the pointers the hit keeps stay good
    std::deque<std::pair<Node*, std::vector<Param>>> parameter_sets;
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
                (!inside_word || position.col < end_col) && end_col > range.col_offset) {
                // the attribute of `pt.x` is the word after the dot: the cursor is inside it when
                // it is after the dot, and the value of the attribute is not the answer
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
                // the word is searched after the keyword that introduces the definition, so that
                // the `f` of `def f` is not the `f` of `def` and the `s` of `class s` is not the
                // `s` of `class`
                std::size_t const after =
                    std::size_t(std::max(range.col_offset, 0)) + keyword_width(node);
                DiagnosticRange const word = identifier_range(line, range, name, after);
                // the cursor is inside the word of the name, and not on its left edge: the name of
                // `def f` starts after the keyword, and the keyword before it is not the answer
                if (word.known() && position.col > word.col_offset &&
                    position.col < word.end_col_offset) {
                    int width = word.end_col_offset - word.col_offset;
                    if (hit.node == nullptr || width < found_width) {
                        hit.node    = node;
                        found_width = width;
                        hit.id      = name;
                        hit.range   = word;
                        // the name of a definition is the definition: a parameter of the same
                        // word is not looked for again after the walk
                        hit.param = -1;
                    }
                }
            }
        }

        // the parameters of a definition are read here and looked for after the walk: the walk
        // stops at the first hit, and a parameter of a definition is not on the line of its name
        if (node->kind == NodeKind::FunctionDef) {
            FunctionDef* def = cast<FunctionDef>(node);
            if (def != nullptr && range.lineno == position.line) {
                Array<Param> const found = parameters_of(def, analysed);
                parameter_sets.emplace_back(node, std::vector<Param>(found.begin(), found.end()));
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
    // the parameters of the definitions the walk read, in the order of the walk: a parameter of a
    // definition whose arguments are on another line is not on the line of its name
    for (std::pair<Node*, std::vector<Param>>& entry: parameter_sets) {
        Node* definition = entry.first;
        std::vector<Param>& kept = entry.second;
        DiagnosticRange const range = DiagnosticRange::of(definition);
        for (int i = 0; i < int(kept.size()); i++) {
            Param const& param = kept[i];
            if (param.from == std::numeric_limits<std::size_t>::max()) {
                continue;
            }
            DiagnosticRange const word = identifier_range(line, range, param.name, param.from);
            if (word.known() && position.col > word.col_offset &&
                position.col < word.end_col_offset) {
                int width = word.end_col_offset - word.col_offset;
                // the name of a definition is answered by the definition, not by a parameter of
                // the same word
                if (hit.param < 0 && (hit.node == nullptr || width < found_width)) {
                    hit.node    = definition;
                    found_width = width;
                    hit.id      = param.name;
                    hit.range   = word;
                    hit.params  = &kept;
                    hit.param   = i;
                }
            }
        }
    }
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
        // the type of a definition is the one sema bound to it: the arrow of a function (its
        // signature), the type of a class. The binding of the name is looked up by the definition
        // itself, so a method `f` under a module function `f` is not answered by the other one.
        // A function whose body was deferred (a module function with a return annotation) has no
        // type of its own: its signature is the one of the binding
        Arrow* bound = nullptr;
        if (hit.node->kind == NodeKind::FunctionDef) {
            FunctionDef* def = cast<FunctionDef>(const_cast<Node*>(hit.node));
            bound = def != nullptr ? def->type : nullptr;
            // a module level function with a return annotation has its body analysed at the end
            // of the module: its type is not on the node until then, and the binding of its name
            // holds the signature sema built for it
            if (bound == nullptr && entry != nullptr) {
                bound = cast<Arrow>(entry->type);
            }
        }
        if (bound != nullptr) {
            type = type_name(bound);
        } else if (entry != nullptr && entry->type != nullptr) {
            type = type_name(entry->type);
        }
        std::cout << "HOVER DBG node=" << (void*)hit.node << " kind=" << int(hit.node->kind)
                  << " id=" << std_string(str(hit.id)) << " bound=" << (void*)bound
                  << " entry=" << (void*)entry << " entrytype=" << (entry ? (void*)entry->type : nullptr)
                  << " type='" << type << "' doc=" << (void*)doc << "\n";
        if (type.empty() && hit.params != nullptr && hit.param >= 0) {
            type = type_name((*hit.params)[hit.param].type);
        }
        doc = docstring_of(definition);
        std::cout << "HOVER DBG2 doc=" << (void*)doc
                  << " has=" << (doc != nullptr && doc->docstring.size() > 0)
                  << " text='" << (doc != nullptr ? std_string(doc->docstring) : std_string(String()))
                  << "'\n";
        if (doc == nullptr && entry != nullptr) {
            doc = builtin_docstring(entry->value);
        }
        std::cout << "HOVER DBG3 final doc=" << (void*)doc << " type='" << type << "'\n";
    } else if (hit.node != nullptr && hit.params != nullptr && hit.param >= 0 &&
               hit.param < int(hit.params->size())) {
        // the name of a parameter of a definition: the type sema bound to it in the signature of
        // the definition. A parameter is not a name of a scope sema stores a type on, and it is not
        // bound in the module bindings either: the signature is the only place its type is
        type = type_name((*hit.params)[hit.param].type);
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

    // the contents are assembled as a std::string: the lython strings are built with the
    // allocator of the project, and a stream of that allocator does not print the strings written
    // into it
    std::string contents;
    if (!type.empty()) {
        contents += "```python\n";
        contents += type;
        contents += "\n```";
    }
    if (doc != nullptr && !doc->docstring.empty()) {
        if (!type.empty()) {
            contents += "\n\n";
        }
        contents += std_string(doc->docstring);
    }
    std::cout << "HOVER DBG4 contents='" << contents << "'\n";
    std::cout << "HOVER DBG5 hit.id='" << std_string(str(hit.id)) << "' range=" << hit.range.lineno << ":" << hit.range.col_offset << "-" << hit.range.end_lineno << ":" << hit.range.end_col_offset << " text='" << document.text << "'\n";

    jsonrpc::Object members;
    members.emplace_back("contents", jsonrpc::Value(jsonrpc::Object{
                                         {"kind", jsonrpc::Value("markdown")},
                                         {"value", jsonrpc::Value(contents)},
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

    // the document was analysed: the parameters of a definition that are not part of its
    // signature (`*args`, `**kwargs`) take the type of their annotation
    NameHit name = name_at(document->mod.get(), document->sema != nullptr, location, text);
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