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

// the word under the cursor (`NameHit` and `name_at`, src/lsp/lsp.h) is read by the hover here and
// by the navigation of src/lsp/navigation.cpp: one definition, declared in the header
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

}  // namespace

// the name under the cursor: the innermost expression node that starts on its line and ends
// after it. A name is a leaf, the smallest one wins. The name of a definition is a word of the
// source, not a node: it is answered by the statement that declares it. A word of an import
// statement is a word of the source too, and it is answered by the import.
//
// `position` is a lython location (a line from 1, a column in bytes): the columns of the AST are
// bytes, the LSP positions are converted once, before the walk.
//
// This is the `lython::name_at` of src/lsp/lsp.h: the hover reads the word under the cursor with
// it here, the navigation of src/lsp/navigation.cpp with the same definition
NameHit name_at(Module* mod, bool analysed, LythonPosition const& position,
                std::string const& text) {
    NameHit hit;
    // the definitions the walk read, and their parameters: the parameters are looked for after
    // the walk, so that a definition whose name is found is answered by the definition, not by a
    // parameter of another definition of the same line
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

    // the candidate under the cursor: the walk reads every word of the line and keeps the one the
    // order of the kinds gives. A word of an import is answered by the import whatever else is on
    // the line, the name of a definition by the definition it names, an attribute by the
    // attribute, a `Name` last of all; of one kind the smallest word wins. The candidate is the
    // hit itself, so the parameter pass at the end of the walk reads and writes the same one
    auto candidate = [&hit](NameHit next) -> bool {
        if (hit.kind == NameHit::Count) {
            hit = next;
            return true;
        }
        // a word of an import beats everything else on the line: `from m import x` has no `Name`
        // of its own, and the module word of the line is not the answer to the name of its alias
        if (next.kind == NameHit::Import) {
            hit = next;
            return true;
        }
        if (next.kind > hit.kind) {
            return false;
        }
        if (next.kind < hit.kind) {
            hit = next;
            return true;
        }
        if (next.found_width < hit.found_width) {
            hit = next;
            return true;
        }
        return false;
    };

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
            // a `Name` is the weakest candidate: the name of a definition and a word of an import
            // are answered by what they name, not by the use of the name
            if (under) {
                Name const* name = cast<Name>(node);
                if (name == nullptr) {
                    return;
                }
                NameHit next;
                next.node          = name;
                next.id            = name->id;
                next.range         = DiagnosticRange::of(static_cast<Node const*>(name));
                next.kind          = NameHit::Name;
                next.found_width   = width;
                next.imported_word = false;
                next.module_word   = false;
                candidate(std::move(next));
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
                    NameHit next;
                    next.node          = attr;
                    next.id            = attr->attr;
                    next.range         = word;
                    next.kind          = NameHit::Attribute;
                    next.found_width   = width;
                    next.imported_word = false;
                    next.module_word   = false;
                    candidate(std::move(next));
                    return;
                }
            }
        }

        // the words of an import statement on the line of the cursor: `import m`, `import m as n`,
        // `from m import x`, `from m import x as y`. Those words are identifiers of the source, not
        // nodes of the AST. Each `Alias` of the names of the statement carries the location of its
        // own word (the parser gives the location of the whole alias, the path and its `as name`),
        // so the word is looked for as a whole word at that column: `from greeter import greet`
        // takes the `greet` of the alias and not the `greeter` of the module, and
        // `from m import x as y` takes the `y` of the alias and not the `x` of its name. The
        // module of a `from m import x` carries no location, its word is the first word of the
        // line. A word of an import is answered by the import whatever else is on the line: the
        // `Name` of the line of an import is not a candidate, so the module word of the line does
        // not take the name of the alias
        if (range.known() && range.lineno == position.line) {
            auto import_word = [&](Identifier const& name, int col, bool is_module) {
                if (str(name).size() == 0 || col < 0) {
                    return false;
                }
                DiagnosticRange word = identifier_range(line, range, name, std::size_t(col));
                // the cursor is inside the word: its first character included, its last excluded
                if (!word.known() || position.col < word.col_offset ||
                    position.col >= word.end_col_offset) {
                    return false;
                }
                // a word of an import is answered by the import, whatever else is on the line:
                // `from m import x` has no `Name` of its own, and the `x` of an alias is not the
                // name of a definition of the document. The module of the statement is the module
                // itself, the names and the aliases are the definitions they bind
                NameHit next;
                next.node          = node;
                next.id            = name;
                next.range         = word;
                next.kind          = NameHit::Import;
                next.found_width   = int(str(name).size());
                next.parameter     = false;
                next.imported_word = true;
                next.module_word   = is_module;
                candidate(std::move(next));
                return true;
            };
            // the column of the `as` name of an alias: the parser gives no location to the alias of
            // an `as`, only to the name it renames, so the word is looked for after it
            auto asname_col = [](Alias const& alias) -> int {
                if (!alias.asname.has_value() || alias.col_offset < 0) {
                    return -1;
                }
                return alias.col_offset + int(str(alias.name).size()) + 4;  // ` as `
            };
            if (node->kind == NodeKind::Import) {
                Import* import = cast<Import>(node);
                if (import != nullptr) {
                    // the name of an `import` is the module: the alias carries the location of the
                    // whole alias (the path and its `as name`), so the word is looked for at its
                    // column
                    for (Alias const& alias: import->names) {
                        import_word(alias.name, alias.col_offset, true);
                        if (alias.asname.has_value()) {
                            import_word(alias.asname.value(), asname_col(alias), false);
                        }
                    }
                }
            } else if (node->kind == NodeKind::ImportFrom) {
                ImportFrom* from = cast<ImportFrom>(node);
                if (from != nullptr) {
                    // the names of a `from m import x` are the definitions they bind. The module of
                    // the statement carries no location of its own (the parser reads the path with
                    // no location), so its word is looked for after the keyword that introduces the
                    // statement: the first word of the line, which is the module of
                    // `from m import x`
                    for (Alias const& alias: from->names) {
                        import_word(alias.name, alias.col_offset, false);
                        if (alias.asname.has_value()) {
                            import_word(alias.asname.value(), asname_col(alias), false);
                        }
                    }
                    // the module of the statement is the first word of the line: it is a candidate
                    // of its own kind, and the name of an alias under the cursor beats it
                    if (from->module.has_value() && str(from->module.value()).size() > 0) {
                        import_word(from->module.value(), 0, true);
                    }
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
                // the cursor is inside the word of the name (its first character included: the
                // word starts after the keyword, so the keyword is never the answer)
                if (word.known() && position.col >= word.col_offset &&
                    position.col < word.end_col_offset) {
                    int width = word.end_col_offset - word.col_offset;
                    // the name of a definition is answered by the definition, whatever else is on
                    // the line (`def f(x)` has a `Name` of `x` too, and a `Name` of the same word
                    // is a use of it): the name of a definition beats a `Name` and an `Attribute`,
                    // a word of an import beats it
                    NameHit next;
                    next.node          = node;
                    next.id            = name;
                    next.range         = word;
                    next.kind          = NameHit::Definition;
                    next.found_width   = width;
                    next.imported_word = false;
                    next.module_word   = false;
                    // the name of a definition is the definition: a parameter of the same word is
                    // not looked for again after the walk
                    next.parameter = false;
                    candidate(std::move(next));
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
            if (word.known() && position.col >= word.col_offset &&
                position.col < word.end_col_offset) {
                int width = word.end_col_offset - word.col_offset;
                // the parameters are the weakest candidates and they are read last: the name of a
                // definition is answered by the definition, not by a parameter of the same word,
                // and a word of an import is answered by the import
                NameHit next;
                next.node          = definition;
                next.id            = param.name;
                next.range         = word;
                next.kind          = NameHit::Name;
                next.found_width   = width;
                next.imported_word = false;
                next.module_word   = false;
                next.parameter     = true;
                candidate(std::move(next));
            }
        }
    }
    return hit;
}

// the type sema bound to a parameter of a definition: the argument of the signature of the
// definition at the index of the parameter (see parameters_of). The parameters the walk read do not
// outlive name_at, so the signature is read again here
TypeExpr* parameter_type(Document const& document, NameHit const& hit) {
    if (document.sema == nullptr || hit.node == nullptr ||
        hit.node->kind != NodeKind::FunctionDef) {
        return nullptr;
    }
    FunctionDef* def = cast<FunctionDef>(const_cast<Node*>(hit.node));
    if (def == nullptr) {
        return nullptr;
    }
    Arrow const* arrow = def->type != nullptr ? cast<Arrow>(def->type) : nullptr;
    if (arrow == nullptr) {
        return nullptr;
    }
    Array<Param> const params = parameters_of(def, true);
    for (std::size_t i = 0; i < params.size(); i++) {
        if (params[i].name == hit.id) {
            return params[i].type;
        }
    }
    return nullptr;
}

// the hover of a name: its type and the docstring of its definition
jsonrpc::Value hover_of(Document const& document, NameHit const& hit) {
    if (str(hit.id).size() == 0) {
        return jsonrpc::Value();
    }

    // a word of an import statement (`import m`, `from m import x`, `x as y`): the node under the
    // cursor is the statement, not a name, so the hover is the binding sema made for the word: the
    // type it bound to the name it binds and the docstring of its definition
    if (hit.imported_word) {
        BindingEntry const* entry =
            document.sema != nullptr ? document.sema->bindings.find(hit.id) : nullptr;
        if (entry == nullptr) {
            return jsonrpc::Value();
        }
        std::string type = entry->type != nullptr ? type_name(entry->type) : std::string();
        Docstring const* doc = docstring_of(definition_of(entry->value));
        if (doc == nullptr) {
            doc = builtin_docstring(entry->value);
        }
        if (type.empty() && doc == nullptr) {
            return jsonrpc::Value();
        }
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
        jsonrpc::Object members;
        members.emplace_back("contents", jsonrpc::Value(jsonrpc::Object{
                                         {"kind", jsonrpc::Value("markdown")},
                                         {"value", jsonrpc::Value(contents)},
                                     }));
        members.emplace_back("range", range_json(hit.range, document.text));
        return jsonrpc::Value(std::move(members));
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
    } else if (hit.node != nullptr && hit.parameter) {
        // the name of a parameter of a definition: the type sema bound to it in the signature of
        // the definition. A parameter is not a name of a scope sema stores a type on, and it is not
        // bound in the module bindings either: the signature is the only place its type is
        type = type_name(parameter_type(document, hit));
        // (the hit node is the definition the parameter belongs to: this is tested before the
        // branch of the name of a definition)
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

    jsonrpc::Object members;
    members.emplace_back("contents", jsonrpc::Value(jsonrpc::Object{
                                         {"kind", jsonrpc::Value("markdown")},
                                         {"value", jsonrpc::Value(contents)},
                                     }));
    members.emplace_back("range", range_json(hit.range, document.text));
    return jsonrpc::Value(std::move(members));
}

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
    server_capabilities.emplace_back("definitionProvider", jsonrpc::Value(true));
    server_capabilities.emplace_back("referencesProvider", jsonrpc::Value(true));
    server_capabilities.emplace_back("documentSymbolProvider", jsonrpc::Value(true));
    server_capabilities.emplace_back("documentHighlightProvider", jsonrpc::Value(true));
    return jsonrpc::Value(std::move(server_capabilities));
}

void register_lsp_language_methods(jsonrpc::Dispatcher& dispatcher, DocumentStore& store) {
    dispatcher.register_method("textDocument/hover", [&store](jsonrpc::Value const& params) {
        return hover(store, params);
    });
    dispatcher.register_method("textDocument/definition", [&store](jsonrpc::Value const& params) {
        return definition(store, params);
    });
    dispatcher.register_method("textDocument/references", [&store](jsonrpc::Value const& params) {
        return references(store, params);
    });
    dispatcher.register_method("textDocument/documentSymbol",
                               [&store](jsonrpc::Value const& params) {
                                   return document_symbol(store, params);
                               });
    dispatcher.register_method("textDocument/documentHighlight",
                               [&store](jsonrpc::Value const& params) {
                                   return document_highlight(store, params);
                               });
}

}  // namespace lython
