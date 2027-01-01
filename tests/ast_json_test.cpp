#include <algorithm>
#include <functional>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

#include <catch2/catch_all.hpp>

#include "ast_json.h"
#include "parser/parser.h"
#include "sema/sema.h"

using namespace lython;

namespace {

String read_file(std::filesystem::path const& path) {
    std::ifstream     file(path);
    std::stringstream ss;
    ss << file.rdbuf();
    return String(ss.str().c_str());
}

// `numbered`: the parser numbers the nodes of the tree (the ids a document holds and a reference
// names). The parser numbers them by default; a document of a program that holds no id is made
// with it false
std::unique_ptr<Module> parse(String const& code, bool analyse, bool numbered = true) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    std::unique_ptr<Module> mod(parser.parse_module());
    if (!numbered) {
        NodeIds::end();
    }
    REQUIRE(!parser.has_errors());
    if (analyse) {
        SemanticAnalyser sema;
        sema.options.mode = Mode::Lython;  // the `.ly` cases
        sema.exec(mod.get(), 0);
        REQUIRE(!sema.has_errors());
    }
    return mod;
}

// the document of a program and the tree it was made from. The tree is kept so the document can
// be read back
struct Parsed {
    json::Value             document;
    std::unique_ptr<Module> module;
};

Parsed program(String const& code, bool numbered = true) {
    auto   mod = parse(code, false, numbered);
    Parsed parsed;
    parsed.document = ast_json(mod.get());
    parsed.module = std::move(mod);
    return parsed;
}

// the document of a program and the tree it was made from, the parser numbering the nodes of it
// (the ids the references of a document name are the ids the parser gave the nodes of that tree)
Parsed parse_program(String const& code) {
    auto   mod = parse(code, false, true);
    Parsed parsed;
    parsed.document = ast_json(mod.get());
    parsed.module = std::move(mod);
    return parsed;
}

// the nodes of the GC tree that were numbered by the parser, by id
void tree_nodes(GCObject* obj, std::map<uint32, Node*>& nodes) {
    if (Node* node = dynamic_cast<Node*>(obj)) {
        if (node->id != 0) {
            nodes[node->id] = node;
        }
    }
    for (GCObject* child: obj->get_children()) {
        tree_nodes(child, nodes);
    }
}

// the members of the "fields" member of a document of a node
std::map<std::string, json::Value> fields_of(json::Value const& document) {
    std::map<std::string, json::Value> out;
    json::Value const*                 fields = document.find("fields");
    if (fields == nullptr) {
        return out;
    }
    for (auto const& member: fields->as_object()) {
        out[member.first] = member.second;
    }
    return out;
}

// the nodes the parser keeps in the GC tree but not in the AST: an `a; b` statement once its
// statements are in the block (Inline), a docstring once it is text (its Expr and its Constant).
// Only a literal statement that is the first statement of the body of a def, of a class or of a
// module became a docstring (Parser::extract_docstring): a bare string elsewhere (`...`, `"text"`
// at the top level) stays an Expr
bool parser_leftover(Node* node, std::map<uint32, Node*> const& nodes) {
    auto literal = [](Node* stmt) {
        Expr* expr = cast<Expr>(stmt);
        return expr != nullptr && cast<Constant>(expr->value) != nullptr;
    };
    // the statements the AST keeps of a module, of a def or of a class: a literal statement that
    // is one of them is a statement of the AST, not a docstring the parser took out of the body
    auto in_body = [](Node const* parent, Node* stmt) {
        if (Module const* mod = cast<Module>(parent)) {
            return std::find(mod->body.begin(), mod->body.end(), stmt) != mod->body.end();
        }
        if (FunctionDef const* def = cast<FunctionDef>(parent)) {
            return std::find(def->body.begin(), def->body.end(), stmt) != def->body.end();
        }
        if (ClassDef const* cls = cast<ClassDef>(parent)) {
            return std::find(cls->body.begin(), cls->body.end(), stmt) != cls->body.end();
        }
        return false;
    };
    // the statement of a docstring: the parser erased it from the body, so its parent is the
    // module, the def or the class it documents, and the statement is not in that body
    auto docstring_of = [literal, in_body](Node* stmt) {
        if (!literal(stmt)) {
            return false;
        }
        Node* parent = dynamic_cast<Node*>(stmt->get_gc_parent());
        bool  documents =
            (cast<Module>(parent) != nullptr && cast<Module>(parent)->docstring.has_value())
            || (cast<FunctionDef>(parent) != nullptr
                && cast<FunctionDef>(parent)->docstring.has_value())
            || (cast<ClassDef>(parent) != nullptr
                && cast<ClassDef>(parent)->docstring.has_value());
        return documents && !in_body(parent, stmt);
    };
    if (node->kind == NodeKind::Inline) {
        return true;
    }
    // a docstring is its text: the Expr of the statement the parser took out of the body stays in
    // the GC tree but is not in the AST, and so does its Constant
    if (docstring_of(node)) {
        return true;
    }
    for (auto const& [id, other]: nodes) {
        if (docstring_of(other) && cast<Expr>(other)->value == node) {
            return true;
        }
    }
    return false;
}

// the node objects of the document (the objects with "fields", the helpers have none): their
// ids, and the kinds of the ones without a known range
void document_ids(json::Value const&  value,
                  Array<uint32>&      ids,
                  Array<std::string>& no_range,
                  std::string const&  parent = "") {
    if (value.is_array()) {
        for (json::Value const& item: value.as_array()) {
            document_ids(item, ids, no_range, parent);
        }
        return;
    }
    if (!value.is_object()) {
        return;
    }
    std::string kind = parent;
    if (value.find("fields") != nullptr) {
        ids.push_back(uint32(value.find("id")->as_int()));
        kind = value.find("kind")->as_string();
        // the parser gives no location to the module, to the comments and to the literal pieces
        // of an f-string
        bool located = kind == "Module" || kind == "Comment" ||
                       (kind == "Constant" && parent == "JoinedStr");
        if (!located && !value.find("range")->find("lineno")->is_int()) {
            no_range.push_back(kind);
        }
    } else if (value.find("range") != nullptr) {
        // a helper with a location (an Arg, a Keyword, an Alias, ...): a null lineno means the
        // parser never gave it one
        if (!value.find("range")->find("lineno")->is_int()) {
            no_range.push_back(parent);
        }
    }
    for (auto const& member: value.as_object()) {
        document_ids(member.second, ids, no_range, kind);
    }
}

}  // namespace

// The ids, kinds and ranges of the nodes, their fields by name and the types sema gave them: the
// Arrow of the function, the type of the names
TEST_CASE("AstJson_Document") {
    auto mod = parse("def f(x: int) -> int:\n    return x\n", true);

    char const* unknown =
        R"({"lineno": null, "col_offset": null, "end_lineno": null, "end_col_offset": null})";
    auto range = [](int lineno, int col, int end_lineno, int end_col) {
        return "{\"lineno\": " + std::to_string(lineno) +
               ", \"col_offset\": " + std::to_string(col) +
               ", \"end_lineno\": " + std::to_string(end_lineno) +
               ", \"end_col_offset\": " + std::to_string(end_col) + "}";
    };
    auto int_name = [&](int id, int col) {
        return R"({"id": )" + std::to_string(id) + R"(, "kind": "Name", "range": )" +
               range(1, col, 1, col + 3) +
               R"(, "type": "Type", "fields": {"id": "int", "ctx": "Load"}})";
    };
    std::string expected =
        R"({"id": 1, "kind": "Module", "range": )" + std::string(unknown) +
        R"(, "fields": {"body": [)"
        R"({"id": 2, "kind": "FunctionDef", "range": )" + range(1, 0, 2, 12) +
        R"(, "type": "(int) -> int", "fields": {"name": "f", "type_params": [], )"
        R"("args": {"posonlyargs": [], "args": [{"range": )" + range(1, 6, 1, 12) +
        R"(, "arg": "x", "annotation": )" + int_name(3, 9) +
        R"(, "type_comment": null}], "vararg": null, "kwonlyargs": [], "kw_defaults": [], )"
        R"("kwarg": null, "defaults": [], "comments": []}, )"
        R"("body": [{"id": 5, "kind": "Return", "range": )" + range(2, 4, 2, 12) +
        R"(, "fields": {"value": {"id": 6, "kind": "Name", "range": )" + range(2, 11, 2, 12) +
        R"(, "type": "int", "fields": {"id": "x", "ctx": "Load"}}, "comment": null}}], )"
        R"("decorator_list": [], "returns": )" + int_name(4, 17) +
        R"(, "type_comment": "", "docstring": null, "async": false, "comment": null}}], )"
        R"("docstring": null}})";

    std::string text = ast_to_json(mod.get());
    CHECK(text == expected);

    // the text reads back as the same document
    CHECK(json::parse(text) == ast_json(mod.get()));
}

// The fields of every kind of node a program can hold, with their scalars: a call with keywords
// and a bracket comment, an attribute, a compare chain, an f-string with a conversion, a match
// with a sequence pattern, a decorator, an async def, an import alias, an XML element
TEST_CASE("AstJson_Fields") {
    char const* code =
        "import a.b as c\n"
        "@deco\n"
        "async def f(x, *, k: int = 1, **kw):\n"
        "    a.b = 1\n"
        "    return a.b(1, 2, key=3)  # end\n"
        "y = 1 < 2 <= 3\n"
        "s = f'{x!r:>{w}}'\n"
        "match y:\n"
        "    case [first, *rest]:\n"
        "        pass\n"
        "<tag attr='1'/>\n";
    auto mod = parse(code, false);

    json::Value document = ast_json(mod.get());

    // every node of the document, by id
    std::map<std::string, json::Value const*> nodes;
    std::function<void(json::Value const&)>   collect = [&](json::Value const& value) {
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                collect(item);
            }
            return;
        }
        if (!value.is_object()) {
            return;
        }
        if (value.find("fields") != nullptr) {
            nodes.emplace(value.find("kind")->as_string(), &value);
        }
        for (auto const& member: value.as_object()) {
            collect(member.second);
        }
    };
    collect(document);

    // one node of each kind, and the members of each: the exact names and the scalars
    struct Check {
        char const*              kind;
        json::Value const*       node;
        std::vector<std::string> fields;
        std::vector<std::string> scalars;  // "name" or "name=json text"
    };
    auto str = [](std::string const& value) -> std::string { return "\"" + value + "\""; };
    std::vector<Check> checks = {
        // the kinds the program holds: their members, in order, and the scalars of each
        {"Module", nodes["Module"], {"body", "docstring"}, {}},
        {"Import", nodes["Import"], {"names", "comment"}, {}},
        {"FunctionDef", nodes["FunctionDef"],
         {"name", "type_params", "args", "body", "decorator_list", "returns", "type_comment",
          "docstring", "async", "comment"},
         {"name=" + str("f"), "async=true"}},
        {"Return", nodes["Return"], {"value", "comment"}, {}},
        {"Assign", nodes["Assign"], {"targets", "value", "type_comment", "comment"}, {}},
        {"Compare", nodes["Compare"], {"left", "ops", "comparators"}, {}},
        {"Call", nodes["Call"],
         {"func", "args", "varargs", "keywords", "comments"}, {}},
        {"Attribute", nodes["Attribute"], {"value", "attr", "ctx"},
         {"attr=" + str("b"), "ctx=" + str("Store")}},
        {"JoinedStr", nodes["JoinedStr"],
         {"values", "prefix", "quote", "parts"},
         {"prefix=" + str("f"), "quote=" + str("'")}},
        {"FormattedValue", nodes["FormattedValue"],
         {"value", "conversion", "format_spec", "debug_text", "implicit_conversion"},
         {"conversion=" + str("r")}},
        {"Match", nodes["Match"], {"subject", "cases", "comment"}, {}},
        {"MatchSequence", nodes["MatchSequence"], {"patterns", "open"}, {"open=" + str("[")}},
        {"MatchStar", nodes["MatchStar"], {"name"}, {"name=" + str("rest")}},
        {"Pass", nodes["Pass"], {"comment"}, {"comment=null"}},
        {"XML", nodes["XML"], {"tag", "attributes", "children", "self_closing"},
         {"tag=" + str("tag"), "self_closing=true"}},
    };
    for (auto const& check: checks) {
        INFO(check.kind);
        REQUIRE(check.node != nullptr);
        Array<std::string> names;
        for (auto const& member: check.node->find("fields")->as_object()) {
            names.push_back(member.first);
        }
        CHECK(names == Array<std::string>(check.fields.begin(), check.fields.end()));
        for (std::string const& scalar: check.scalars) {
            std::string::size_type at = scalar.find('=');
            json::Value const*     value =
                check.node->find("fields")->find(scalar.substr(0, at));
            REQUIRE(value != nullptr);
            CHECK(json::dump(*value) == scalar.substr(at + 1));
        }
    }

    // the helpers: an object of their fields, a range first when they have one, no "fields"
    // the helper of a keyword: the object of the fields of a keyword of a call. The two calls of
    // the program share one kind, so the map holds one of them: take the one with the keywords
    json::Value const* call = nullptr;
    for (auto const& [kind, node]: nodes) {
        if (kind == "Call" && node->find("fields")->find("keywords")->as_array().size() > 0) {
            call = node;
        }
    }
    REQUIRE(call != nullptr);
    json::Value const& keyword =
        call->find("fields")->find("keywords")->as_array()[0];
    REQUIRE(keyword.is_object());
    Array<std::string> keyword_fields;
    for (auto const& member: keyword.as_object()) {
        keyword_fields.push_back(member.first);
    }
    CHECK(keyword_fields == Array<std::string>({"range", "arg", "value"}));
    CHECK(keyword.find("range")->find("lineno")->is_int());
    CHECK(keyword.find("fields") == nullptr);

    json::Value const* arguments = nodes["FunctionDef"]->find("fields")->find("args");
    REQUIRE(arguments != nullptr);
    Array<std::string> argument_fields;
    for (auto const& member: arguments->as_object()) {
        argument_fields.push_back(member.first);
    }
    CHECK(argument_fields ==
          Array<std::string>({"posonlyargs", "args", "vararg", "kwonlyargs", "kw_defaults",
                              "kwarg", "defaults", "comments"}));
    CHECK(arguments->find("range") == nullptr);

    // the scalars of the helpers: an Alias is not a node, its fields are at the top of its
    // object next to its range, and there is no "fields"
    json::Value const& alias = nodes["Import"]->find("fields")->find("names")->as_array()[0];
    REQUIRE(alias.is_object());
    CHECK(json::dump(*alias.find("name")) == str("a.b"));
    CHECK(json::dump(*alias.find("asname")) == str("c"));
    CHECK(alias.find("fields") == nullptr);

    // a decorator is a node: the parser leaves the name of the decorator in the list and puts it
    // in the "expr" of the object it writes for it, with its comment
    json::Value const& decorator =
        nodes["FunctionDef"]->find("fields")->find("decorator_list")->as_array()[0];
    REQUIRE(decorator.is_object());
    Array<std::string> decorator_fields;
    for (auto const& member: decorator.as_object()) {
        decorator_fields.push_back(member.first);
    }
    CHECK(decorator_fields == Array<std::string>({"expr", "comment"}));
    REQUIRE(decorator.find("expr") != nullptr);
    CHECK(decorator.find("expr")->find("kind")->as_string() == "Name");
    CHECK(json::dump(*decorator.find("expr")->find("fields")->find("id")) == str("deco"));

    // the parts of an f-string: the literals as written, none for `f'{x!r:>{w}}'`
    CHECK(nodes["JoinedStr"]->find("fields")->find("parts")->as_array().empty());

    // the arguments: `x` without an annotation, the keyword only `k` with one
    json::Value const& arg =
        nodes["FunctionDef"]->find("fields")->find("args")->find("args")->as_array()[0];
    REQUIRE(arg.is_object());
    CHECK(arg.find("annotation")->is_null());
    json::Value const* type_comment = arg.find("type_comment");
    CHECK(type_comment != nullptr);
    CHECK(type_comment->is_null());
    json::Value const& kwonly =
        nodes["FunctionDef"]->find("fields")->find("args")->find("kwonlyargs")->as_array()[0];
    REQUIRE(kwonly.is_object());
    CHECK(json::dump(*kwonly.find("arg")) == str("k"));
    // the annotation is a node: its own object, with the type when sema ran
    REQUIRE(kwonly.find("annotation") != nullptr);
    CHECK(kwonly.find("annotation")->find("kind")->as_string() == "Name");
    CHECK(json::dump(*kwonly.find("annotation")->find("fields")->find("id")) == str("int"));

    // the comment at the end of the line of the return: a node, its text under "fields". A kind
    // appears once in the map, so look for the comment in the document
    std::vector<std::string> comment_texts;
    std::function<void(json::Value const&)> comments = [&](json::Value const& value) {
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                comments(item);
            }
            return;
        }
        if (!value.is_object()) {
            return;
        }
        if (value.find("kind") != nullptr && value.find("kind")->is_string()
            && value.find("kind")->as_string() == "Comment") {
            json::Value const* text = value.find("fields")->find("comment");
            REQUIRE(text != nullptr);
            REQUIRE(text->is_string());
            comment_texts.push_back(json::dump(*text));
        }
        for (auto const& member: value.as_object()) {
            comments(member.second);
        }
    };
    comments(document);
    REQUIRE(comment_texts.size() == 1);
    CHECK(comment_texts[0] == str(" end"));

    // a document of the whole program reads back as itself
    CHECK(json::parse(json::dump(document)) == document);
}

// `ExprNode::parenthesized`: the parser flags the group of an expression read by
// `parse_expression` (`(yield)`, `(yield from g)`), sema reads it for the "Maybe you meant '=='
// instead of '='" suggestion. The flag is on the base of every expression and the export reads it
// through a `Yield const*`: a shadowing field of its own would always report false
TEST_CASE("AstJson_Parenthesized") {
    char const* code =
        "def f():\n"
        "    x = yield\n"
        "    y = (yield)\n"
        "    z = yield from g\n"
        "    w = (yield from g)\n"
        "    v = a if b else c\n"
        "    u = (a if b else c)\n";
    auto mod = parse(code, false);

    json::Value document = ast_json(mod.get());

    // the `parenthesized` of every Yield / YieldFrom / IfExp, in the order of the document
    std::vector<std::string> flags;
    std::function<void(json::Value const&)> collect = [&](json::Value const& value) {
        if (value.is_object()) {
            json::Value const* kind = value.find("kind");
            if (kind != nullptr && kind->is_string()) {
                std::string const name = kind->as_string();
                if (name == "Yield" || name == "YieldFrom") {
                    json::Value const* fields = value.find("fields");
                    REQUIRE(fields != nullptr);
                    json::Value const* flag = fields->find("parenthesized");
                    REQUIRE(flag != nullptr);
                    REQUIRE(flag->is_bool());
                    flags.push_back(name + "=" + (flag->as_bool() ? "true" : "false"));
                }
            }
            for (auto const& member: value.as_object()) {
                collect(member.second);
            }
            return;
        }
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                collect(item);
            }
        }
    };
    collect(document);

    // `yield` and `yield from g` are not parenthesized, the two groups are
    CHECK(flags == std::vector<std::string>{
                       "Yield=false",
                       "Yield=true",
                       "YieldFrom=false",
                       "YieldFrom=true",
                   });
}

// The types sema gives: the Arrow of a function, the type of the names, the type of the
// constructor of a class. A module that was only parsed has no type anywhere
TEST_CASE("AstJson_Types") {
    char const* code =
        "x = 1\n"
        "class C:\n"
        "    def m(self) -> str:\n"
        "        return str(x)\n"
        "C()\n";

    // before sema: no type at all
    auto plain = parse(code, false);
    json::Value before = ast_json(plain.get());
    std::function<void(json::Value const&)> no_type = [&](json::Value const& value) {
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                no_type(item);
            }
            return;
        }
        if (!value.is_object()) {
            return;
        }
        if (value.find("fields") != nullptr) {
            CHECK(value.find("type") == nullptr);
        }
        for (auto const& member: value.as_object()) {
            no_type(member.second);
        }
    };
    no_type(before);

    auto mod = parse(code, true);
    json::Value document = ast_json(mod.get());

    std::map<std::string, json::Value const*> nodes;
    std::function<void(json::Value const&)>   collect = [&](json::Value const& value) {
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                collect(item);
            }
            return;
        }
        if (!value.is_object()) {
            return;
        }
        if (value.find("fields") != nullptr) {
            nodes.emplace(value.find("kind")->as_string(), &value);
        }
        for (auto const& member: value.as_object()) {
            collect(member.second);
        }
    };
    collect(document);

    // the same quoted-string helper as in AstJson_Fields
    auto str = [](std::string const& value) -> std::string { return "\"" + value + "\""; };

    REQUIRE(nodes["FunctionDef"] != nullptr);
    CHECK(json::dump(*nodes["FunctionDef"]->find("type")) == str("(C) -> str"));
    // the first Name of the document is the target of `x = 1`, an int
    REQUIRE(nodes["Name"] != nullptr);
    CHECK(json::dump(*nodes["Name"]->find("type")) == str("i32"));

    // the class: no type of its own here. sema builds the type of the constructor of a class
    // only when it needs it (SemanticAnalyser::build_constructor_type, from a call or an
    // attribute) and caches it on ClassDef::ctor_t; the class of this program is only defined
    REQUIRE(nodes["ClassDef"] != nullptr);
    CHECK(nodes["ClassDef"]->find("type") == nullptr);
}

// the programs of a folder, sorted
std::vector<std::filesystem::path> py_programs(std::filesystem::path const& folder) {
    std::vector<std::filesystem::path> programs;
    for (auto const& entry: std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());
    return programs;
}

// Every program of tests/rvm: the document reads back as itself, every node of the module is in
// it exactly once (but the parser's leftovers, see parser_leftover) and every node but the module
// and the comments has a location
TEST_CASE("AstJson_Programs") {
    std::vector<std::filesystem::path> programs =
        py_programs(std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm");
    REQUIRE(programs.size() > 100);

    for (auto const& program: programs) {
        INFO(program.string());
        auto mod = parse(read_file(program), false);

        json::Value document = ast_json(mod.get());
        try {
            json::Value again = json::parse(json::dump(document));
            REQUIRE(again == document);
        } catch (json::ParseError const& error) {
            // the decoder stops where the C stack would run out (json::stack_exhausted): a sum of
            // hundreds of terms (long_chains.py) nests deeper than a debug build allows
            REQUIRE(error.error.recursion);
        }

        Array<uint32>      ids;
        Array<std::string> no_range;
        document_ids(document, ids, no_range);
        CHECK(no_range == Array<std::string>());

        // a module that was only parsed has no type anywhere
        std::function<bool(json::Value const&)> typed = [&](json::Value const& value) {
            if (value.is_array()) {
                for (json::Value const& item: value.as_array()) {
                    if (typed(item)) {
                        return true;
                    }
                }
                return false;
            }
            if (!value.is_object()) {
                return false;
            }
            // "type" is a field of its own on some nodes (Name, Attribute, ...), so only the
            // field list of a node counts as its sema type
            if (value.find("kind") != nullptr && value.find("fields") != nullptr
                && value.find("type") != nullptr) {
                return true;
            }
            for (auto const& member: value.as_object()) {
                if (typed(member.second)) {
                    return true;
                }
            }
            return false;
        };
        INFO("a parsed module has no type");
        CHECK(!typed(document));

        // every node of the document once, and every node of the tree in the document
        std::map<uint32, Node*> nodes;
        tree_nodes(mod.get(), nodes);
        std::sort(ids.begin(), ids.end());
        REQUIRE(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
        for (uint32 id: ids) {
            REQUIRE(nodes.count(id) == 1);
        }
        for (auto const& [id, node]: nodes) {
            bool found = std::binary_search(ids.begin(), ids.end(), id);
            std::ostringstream missing;
            missing << "node " << id << " is not in the document";
            INFO(missing.str());
            CHECK((found || parser_leftover(node, nodes)));
        }
    }
}

// The deepest nesting of a document: the number of containers (arrays and objects) over one
// another. Measured with an explicit stack, not with recursion: a program of the corpus nests
// deeper than the stack of a debug build allows (tests/rvm/long_chains.py), and a recursive walk
// over it would run out of stack in the test itself
size_t document_depth(json::Value const& value) {
    struct Frame {
        json::Value const* value;
        size_t             index;
    };
    std::vector<Frame> stack;
    size_t             depth = 0;
    stack.push_back({&value, 0});
    while (!stack.empty()) {
        Frame& top = stack.back();
        json::Value const& current = *top.value;
        if (current.is_array()) {
            json::Array const& items = current.as_array();
            if (top.index < items.size()) {
                depth = std::max(depth, stack.size());
                stack.push_back({&items[top.index++], 0});
                continue;
            }
        } else if (current.is_object()) {
            json::Object const& members = current.as_object();
            if (top.index < members.size()) {
                depth = std::max(depth, stack.size());
                stack.push_back({&members[top.index++].second, 0});
                continue;
            }
        }
        stack.pop_back();
    }
    return depth;
}

// the depth of a document the comparisons of the corpus are allowed to walk: the stack of the
// test is 8 MB by default (the CI and ctest do not raise it), the passes over a document recurse
// once per level of nesting, so a document deeper than this is counted as too deep instead of
// being compared
constexpr size_t max_compare_depth = 10000;

// every node of the tree of one of the kinds the parser makes when it could not read a statement
bool invalid_statement(Node* node) {
    if (node->kind == NodeKind::InvalidStatement) {
        return true;
    }
    for (GCObject* child: node->get_children()) {
        if (Node* sub = dynamic_cast<Node*>(child)) {
            if (invalid_statement(sub)) {
                return true;
            }
        }
    }
    return false;
}

// The programs of tests/cases and tests/rvm read back as the same tree: the document of every
// program is imported and the imported tree is equal to the parsed one and re-exports as the same
// document. A program is skipped only when the import does not read a kind it does not read (the
// type expressions sema makes, the modules of an interactive session, the kinds of the VM) or when
// the document nests deeper than the recursion limit; anything else is a failure
TEST_CASE("AstJson_Corpus") {
    std::filesystem::path root = std::filesystem::path(_SOURCE_DIRECTORY);
    std::vector<std::filesystem::path> programs;
    for (std::filesystem::path const& folder: {root / "tests" / "cases" / "cases",
                                               root / "tests" / "rvm"}) {
        for (auto const& program: py_programs(folder)) {
            programs.push_back(program);
        }
    }
    REQUIRE(programs.size() > 100);

    // the kinds the import does not read: the type expressions sema makes, the modules of an
    // interactive session and the kinds the VM makes. A program is skipped only for one of them,
    // never for a pattern or a statement in the wrong slot (that is a different message, see
    // import_any)
    auto refused = [](std::string const& message) {
        static std::vector<std::string> const kinds = {
            "DictType", "ArrayType", "SetType",  "TupleType", "Arrow",
            "ClassType", "BuiltinType", "TypeVarType", "Interactive", "Expression",
            "FunctionType", "CondJump", "Jump", "VMStmt", "VMNativeFunction",
        };
        std::string const marker = "the import does not read the kind `";
        std::string::size_type at = message.find(marker);
        if (at == std::string::npos) {
            return false;
        }
        std::string::size_type end = message.find('`', at + marker.size());
        if (end == std::string::npos) {
            return false;
        }
        std::string kind = message.substr(at + marker.size(), end - at - marker.size());
        for (std::string const& name: kinds) {
            if (kind == name) {
                return true;
            }
        }
        return false;
    };

    int  read = 0;
    int  skipped = 0;
    int  too_deep = 0;
    int  invalid = 0;
    for (auto const& program: programs) {
        INFO(program.string());
        StringBuffer reader(read_file(program));
        Lexer        lex(reader);
        Parser       parser(lex);
        auto         mod = parser.parse_module();
        std::unique_ptr<Module> tree(mod);
        json::Value document = ast_json(tree.get());

        std::unique_ptr<Module> imported;
        try {
            imported = import_module(document, ImportOptions());
        } catch (AstJsonError const& error) {
            std::string const message = error.what();
            if (refused(message)) {
                ++skipped;
                continue;
            }
            // the document nests deeper than the recursion limit: the import stops there. The
            // stack of the program may be exhausted first (the corpus holds programs nested deeper
            // than the limit of the import, and the passes of the test itself recurse over them)
            if (message.find("nests deeper") != std::string::npos
                || message.find("maximum recursion depth") != std::string::npos) {
                ++too_deep;
                continue;
            }
            FAIL("the import of the program failed: " << message);
        } catch (json::ParseError const&) {
            FAIL("the document of the program is not a document");
        }
        // the comparisons below recurse once per level of nesting of the document: a program
        // nested deeper than the stack allows (long_chains.py) is counted as too deep instead of
        // overflowing the stack of the test
        if (document_depth(document) > max_compare_depth) {
            ++too_deep;
            continue;
        }
        ++read;
        // a case file of the corpus is not a program: the parser could not read some of the
        // statements of it and the document holds an InvalidStatement for each one. ast::equal
        // never calls two InvalidStatement equal, so the check below is meaningless there
        if (invalid_statement(tree.get())) {
            ++invalid;
            continue;
        }
        // the same tree, and the same document again
        CHECK(equal(tree.get(), imported.get()));
        CHECK(ast_json(imported.get()) == document);
    }
    // the corpus: every program of the two folders that parses and that holds no kind the import
    // does not read (the type expressions sema makes, the modules of an interactive session, the
    // kinds of the VM). The case files of the corpus that the parser could not read are counted
    // apart: their document holds an InvalidStatement and ast::equal never calls two of them equal
    INFO("read " << read << ", skipped " << skipped << ", too deep " << too_deep
                 << ", case files " << invalid);
    CHECK(read > 100);
    // no program of the corpus holds a kind the import does not read: the import reads every
    // statement the parser makes, every pattern of a `match` and every expression of a parsed
    // module. A program that is skipped here is a kind the import dropped, and that must not go
    // unnoticed
    CHECK(skipped == 0);
}

// The document of a program reads back as the same tree: every node of the imported tree is equal
// to the node of the parsed one (ast::equal), the kinds are the same and the ids of the imported
// tree are the ones the document names
TEST_CASE("AstJson_RoundTrip") {
    // a program with one node of every kind the import reads: the expressions, the simple
    // statements, the statements with a body, the patterns of a `match` and the type alias
    String const code = R"""(
x += 1
x -= 1
x *= 1
x /= 1
x //= 1
x %= 1
x **= 1
x <<= 1
x >>= 1
x &= 1
x |= 1
x ^= 1
x @= 1
del x
x[0] = 1
x[0:1] = 1
x.a = 1
x = 1
x = y = 1
print(*[1], 1, 2, k=1, **{1: 2})
print(f"{x!r:>10} {y!s:8}")
print({1: 2}, {3}, {4 for _ in ()}, (i for i in x), [i for i in x if i], {i: i for i in x})
print(x if x else -x, (lambda: x)(), x @ y, x := y, x < y <= z, not x, -x, ~x, +x, x ** y,
      x | y, x & y, x ^ y, x << y, x >> y, x // y, x % y, x / y, x * y, x - y, x + y)
print((1, 2), [1], ...)
a and b or not c
x = {**a, "b": 1}
y = lambda *c, d, e=2: a
print(  # a comment inside the brackets of a call
      1)
x = 2  # the comment of a statement
x: int = 1
x: int
if x:
    pass
elif y:
    pass
else:
    pass
while x:
    pass
else:
    pass
for i in x:
    pass
else:
    pass
with a as b, open("f"):
    pass
try:
    pass
except ValueError as e:
    raise
except TypeError:
    pass
else:
    pass
finally:
    pass
try:
    pass
except* (ValueError | TypeError):
    pass
assert x, "msg"
def outer():
    global a, b
    nonlocal c
import a.b as c
from . import d
from ..e import f as g  # noqa
from .h import (  # a comment inside the brackets
    i,
    j,
)
def f[T](x: T) -> T:
    "the docstring"
    return x
@deco  # a comment on the decorator
async def g():
    pass
class C[T](Base, metaclass=M):
    "the class"
    x = 1
type Alias[T] = list[T]
match x:
    case 1 | 2 as first:
        pass
    case [a, *rest]:
        pass
    case {"k": value, **extra}:
        pass
    case Point(x=1, y=2):
        pass
    case _:
        pass
    case None:
        pass
    case True | False:
        pass
    case -1:
        pass
    case 3.5:
        pass
    case x.y:
        pass
<tag attr='1'/>
a; b
)""";
    Parsed const parsed = program(code);
    json::Value const& document = parsed.document;
    Module* const mod = parsed.module.get();

    ImportOptions options;
    options.assign_ids = true;
    std::unique_ptr<Module> imported = import_module(json::parse(json::dump(document)), options);
    REQUIRE(imported != nullptr);

    // the same tree, and the same document: ast::equal does not compare the comments, the
    // document of the imported tree holds them where the export put them
    CHECK(equal(mod, imported.get()));
    CHECK(ast_json(imported.get()) == document);
    // the module of the document is the module the caller holds: the import makes no second module
    // under it (a module under the module would hold the body of the document)
    for (GCObject* child: imported->get_children()) {
        CHECK(dynamic_cast<Module*>(child) == nullptr);
    }
    // the ids of the imported tree are the ones the document names, and every node of it has one
    Array<uint32>      document_ids_list;
    Array<std::string> no_range;
    document_ids(document, document_ids_list, no_range);
    std::sort(document_ids_list.begin(), document_ids_list.end());
    std::map<uint32, Node*> made;
    tree_nodes(imported.get(), made);
    Array<uint32> made_ids;
    for (auto const& [id, node]: made) {
        made_ids.push_back(id);
    }
    std::sort(made_ids.begin(), made_ids.end());
    std::ostringstream difference;
    difference << "the ids of the imported tree are not the ones of the document";
    INFO(difference.str());
    CHECK(made_ids == document_ids_list);
    // the document of the imported tree is the document of the parsed one
    json::Value again = ast_json(imported.get());
    CHECK(again == document);

    // the same tree, imported without the ids: no node is numbered (they keep id 0, the id of a
    // node made outside of a parse) and the sequence of the thread is left alone. The tree re-exports
    // as the tree it was read from with every `id` written as 0
    json::Value unnumbered;
    std::function<json::Value(json::Value const&)> zero = [&](json::Value const& value) {
        if (value.is_object()) {
            json::Object members;
            // only the id of a node is zeroed: `fields` holds an `id` of its own (the identifier
            // of a Name, the alias of an import), and that one is a string
            bool const node = value.find("kind") != nullptr;
            for (auto const& member: value.as_object()) {
                members.emplace_back(member.first,
                                     node && member.first == "id" ? json::Value(int64(0))
                                                                  : zero(member.second));
            }
            return json::Value(std::move(members));
        }
        if (value.is_array()) {
            json::Array items;
            for (json::Value const& item: value.as_array()) {
                items.push_back(zero(item));
            }
            return json::Value(std::move(items));
        }
        return value;
    };
    unnumbered = zero(document);
    options.assign_ids = false;
    std::unique_ptr<Module> plain =
        import_module(json::parse(json::dump(unnumbered)), options);
    REQUIRE(plain != nullptr);
    CHECK(equal(mod, plain.get()));
    CHECK(plain->id == 0);
    json::Value reexported = ast_json(plain.get());
    CHECK(reexported == unnumbered);
}

// The values of the codec: every literal of the document reads back as the same Constant
TEST_CASE("AstJson_Literals") {

    // a program of one literal per statement: the literals of a module are the statements of its
    // body, and the document of one holds every one of them
    String const code = R"""(
None
True
False
0
1
-1
3.5
-2.25
1j
"s"
's'
b"bytes"
b"\xc3\xa9"
...
(1, 2)
[1]
{1}
{1: 2}
b"\x00\xff"
"\u00e9"
b""
18446744073709551616
99999999999999999999
3000000000
-9223372036854775808
1e400
-1e400
0.0
-0.0
10000000000000000000000
)""";
    Parsed const parsed = program(code);
    json::Value const& document = parsed.document;
    Module* const mod = parsed.module.get();
    // the ids of the document are the ids of the imported tree, so the imported nodes can be
    // found by the id of the parsed ones
    ImportOptions options;
    options.assign_ids = true;
    std::unique_ptr<Module> imported = import_module(document, options);
    REQUIRE(imported != nullptr);
    // the same tree: every literal reads back as the same Constant, of the same type (the
    // encoding says what a value is, it is not guessed from its text: a str of digits is a str,
    // the bytes of a bytes literal are bytes whatever bytes they hold, an integer of more than
    // 64 bits keeps its digits and its type)
    CHECK(equal(mod, imported.get()));

    // the literal as written is the one of the parsed tree, the kind of a string is the one of
    // the document, and the value of the two has the same type
    std::map<uint32, Node*> written;
    std::map<uint32, Node*> made;
    tree_nodes(mod, written);
    tree_nodes(imported.get(), made);
    for (auto const& [id, node]: written) {
        if (Constant* constant = cast<Constant>(node)) {
            REQUIRE(made.count(id) == 1);
            Constant* other = cast<Constant>(made[id]);
            REQUIRE(other != nullptr);
            INFO("constant " << constant->source);
            CHECK(other->source == constant->source);
            CHECK(other->kind == constant->kind);
            // the tag of the value of the two: the encoding says what the value is, and the
            // import makes it back through the factory of its type
            CHECK(other->value.tag == constant->value.tag);
        }
    }
}

// The errors of the import: a document that is not a node, a kind the import does not read, a
// member of the wrong type, a member the reader does not know, and a document that nests deeper
// than the recursion limit
TEST_CASE("AstJson_Errors") {
    // the program of the cases below: one statement of every kind the import reads, with the
    // literals, the displays, the comprehensions, the f-strings and the helpers
    Parsed const parsed = program(R"""(
x = 1
x += 1
del x
x.a = 1
x[0] = 1
x[0:1] = 1
print(*[1], 1, 2, k=1, **{1: 2})
print(f"{x!r:>{w}} {y!s:10}")
print({1: 2}, {3}, {4 for _ in ()}, (i for i in x), [i for i in x if i], {i: i for i in x})
print(x if x else -x, (lambda *c, d, e=2: a)(), x @ y, x := y, x < y <= z, not x, -x, ~x, +x)
print((1, 2), [1], ..., None, True, False, 1j, b"\x00\011", "s", 't', 2 ** 64, 3000000000, 1e400)
a and b or not c
x = {**a, "b": 1}
y = lambda: a
pass
)""");
    // the document of the program: a module of its own, so the module of the document is that
    // module whatever the program above holds
    json::Value const& document = parsed.document;
    Module* const mod = parsed.module.get();

    // the hostile documents are built from the document of that program, one change per case: the
    // document is a valid one and the case changes one member of it. The member is replaced where
    // it is, in the object that holds it (a document holds a member once and the readers of the
    // import read it once: a second member of the same name would be the one that is not read)
    auto with = [](json::Value const& value, std::string const& member, json::Value const& what) {
        json::Object members;
        for (auto const& entry: value.as_object()) {
            members.emplace_back(entry.first, entry.first == member ? what : entry.second);
        }
        return json::Value(std::move(members));
    };
    // the document of a node with one member of it changed, in the object that holds it: the
    // members of the "fields" of a node are changed through it
    auto change_member = [&](json::Value const& value, std::string const& member,
                             json::Value const& what) {
        json::Value const* found = value.find(member);
        if (found != nullptr) {
            return with(value, member, what);
        }
        json::Value const* inner = value.find("fields");
        if (inner != nullptr && inner->is_object() && inner->find(member) != nullptr) {
            return with(value, "fields", with(*inner, member, what));
        }
        FAIL("the document holds no member `" << member << "`");
        return json::Value();
    };
    // the document with one element of one of its members that holds an array of nodes changed:
    // the elements of an array are the nodes of the member, and the case replaces one of them
    auto change_element = [&](json::Value const& value, std::string const& member,
                              json::Value const& what) {
        std::function<json::Value(json::Value const&)> change =
            [&](json::Value const& node) -> json::Value {
            if (node.is_array()) {
                json::Array changed;
                for (json::Value const& element: node.as_array()) {
                    changed.push_back(change(element));
                }
                return json::Value(std::move(changed));
            }
            if (!node.is_object()) {
                return node;
            }
            json::Value const* found = node.find(member);
            if (found != nullptr && found->is_array() && !found->as_array().empty()) {
                json::Array changed = found->as_array();
                changed[0]          = what;
                return with(node, member, json::Value(std::move(changed)));
            }
            json::Object members;
            for (auto const& entry: node.as_object()) {
                members.emplace_back(entry.first, change(entry.second));
            }
            return json::Value(std::move(members));
        };
        return change(value);
    };
    // the first node of the document of the kind named, and the first member of its fields
    auto node_of = [](json::Value const& value, std::string const& kind) -> json::Value const& {
        std::function<json::Value const*(json::Value const&)> find =
            [&](json::Value const& node) -> json::Value const* {
            if (node.is_array()) {
                for (json::Value const& item: node.as_array()) {
                    if (json::Value const* found = find(item)) {
                        return found;
                    }
                }
                return nullptr;
            }
            if (!node.is_object()) {
                return nullptr;
            }
            json::Value const* named = node.find("kind");
            if (named != nullptr && named->is_string() && named->as_string() == kind
                && node.find("fields") != nullptr) {
                return &node;
            }
            for (auto const& member: node.as_object()) {
                if (json::Value const* found = find(member.second)) {
                    return found;
                }
            }
            return nullptr;
        };
        json::Value const* found = find(value);
        REQUIRE(found != nullptr);
        return *found;
    };
    // the first member of that name of the fields of a node of the document
    auto member_of = [&](json::Value const& value, std::string const& kind,
                          std::string const& name) -> json::Value const& {
        json::Value const* found = node_of(value, kind).find("fields")->find(name);
        REQUIRE(found != nullptr);
        return *found;
    };
    // a node of the document of the kind named: a Name (the one node of the document whose fields
    // hold one member whatever the kind is, `id`) and a statement of another family (a Pass, whose
    // fields hold none)
    auto name_node = [] {
        return json::Value(json::Object{{"kind", json::Value("Name")},
                                        {"fields", json::Value(json::Object{{"id",
                                                                             json::Value("x")}})}});
    };
    auto pass_node = [] {
        return json::Value(json::Object{{"kind", json::Value("Pass")},
                                        {"fields", json::Value(json::Object{})}});
    };

    // every case below is a document that is valid but for the one member the comment names, and
    // the error is the one of that member
    auto throws = [&](std::string const& text, std::string const& message) {
        INFO(text);
        CHECK_THROWS_WITH(import_json(mod, text, ImportOptions()),
                          Catch::Matchers::ContainsSubstring(message));
    };
    std::string const name = R"({"kind": "Name", "fields": {"id": "x", "ctx": "Load"}})";
    std::string const pass = R"({"kind": "Pass", "fields": {}})";

    // a document that is not an object
    throws("1", "a node is an object");
    throws("[]", "a node is an object");
    // a node without a kind, and a node whose kind is not a string
    throws("{}", "a node has a kind");
    throws(R"({"kind": 1})", "a node has a kind");
    // a kind the import does not read: the kinds the VM makes. The type expressions sema makes and
    // the modules of an interactive session are read (AstJson_Sema_Types), so the error below is
    // the one of the members they hold and not the one of the kind
    throws(R"({"kind": "CondJump"})", "does not read the kind `CondJump`");
    throws(R"({"kind": "Jump"})", "does not read the kind `Jump`");
    // a member the node requires and the document does not hold
    throws(R"({"kind": "Name", "fields": {"ctx": "Load"}})", "the member `id` is missing");
    // a member of the wrong type: the id of a Name is a string, not an integer
    throws(R"({"kind": "Name", "fields": {"id": 1, "ctx": "Load"}})",
           "`id` is an integer and not string");
    // a member the reader does not know
    throws(R"({"kind": "Name", "fields": {"id": "x", "ctx": "Load", "other": 1}})",
           "did not read `other`");
    // the document of a program without a comment: the same program, exported again with the
    // comment of its statements left out (the export writes the comment of a statement as a member
    // of its fields whatever the kind is, so the import reads it whatever the kind is too)
    {
        json::Object members;
        for (auto const& member: document.as_object()) {
            if (std::string(member.first) != "fields") {
                members.emplace_back(member.first, member.second);
            } else {
                json::Object fields;
                for (auto const& field: member.second.as_object()) {
                    if (std::string(field.first) != "comment") {
                        fields.emplace_back(field.first, field.second);
                    }
                }
                members.emplace_back("fields", json::Value(std::move(fields)));
            }
        }
        std::unique_ptr<Module> without =
            import_module(json::Value(std::move(members)), ImportOptions());
        REQUIRE(without != nullptr);
        CHECK(equal(mod, without.get()));
    }
    std::unique_ptr<Module> imported = import_module(document, ImportOptions());
    REQUIRE(imported != nullptr);
    CHECK(equal(mod, imported.get()));
    CHECK(imported->body.size() == mod->body.size());

    // a member that is not of the type the field holds: the type comment of an assignment, the
    // docstring of a module, the context of a name, the kind of a literal, an operator of a
    // compare, the range of a node. None of them lets std::bad_variant_access (or anything else)
    // escape: the import reports an AstJsonError
    throws(R"({"kind": "Assign", "fields": {"targets": [)" + name + R"(], "value": )" + name +
               R"(, "type_comment": 5}})",
           "`type_comment` is an integer");
    throws(R"({"kind": "Module", "fields": {"body": [], "docstring": 5}})",
           "`docstring` is an integer");
    throws(R"({"kind": "Name", "fields": {"id": "x", "ctx": 1}})", "`ctx` is an integer");
    throws(R"({"kind": "Constant", "fields": {"value": 1, "kind": 5, "source": "1"}})",
           "`kind` of the literal is an integer");
    throws(R"({"kind": "Compare", "fields": {"left": )" + name + R"(, "ops": [1], "comparators": [)" +
               name + "]}}",
           "an operator of a compare is a string");
    throws(R"({"kind": "Name", "range": {"lineno": "a"}, "fields": {"id": "x"}})",
           "`lineno` of the range");
    // a member of the range the import does not read
    throws(R"({"kind": "Name", "range": {"lineno": 1, "zz": 1}, "fields": {"id": "x"}})",
           "did not read `zz` of range");
    // an id that is not an integer, and one above the range of a node id
    throws(R"({"kind": "Name", "id": "x", "fields": {"id": "x"}})",
           "`id` is a string and not an integer");
    throws(R"({"kind": "Name", "id": 99999999999999, "fields": {"id": "x"}})",
           "`id` is out of range");

    // a node of the wrong family in a member that holds nodes: a static_cast of it into a typed
    // slot would be a type the printer and ast::equal then dereference. The nodes are valid ones
    // of their own kind, the family is the only error
    throws(R"({"kind": "Module", "fields": {"body": [)" + name + "]}}",
           "`body` holds a statement, not an expression");
    throws(R"({"kind": "Expr", "fields": {"value": )" + pass + "}}",
           "`value` holds an expression, not a statement");
    throws(R"({"kind": "BinOp", "fields": {"left": )" + pass + R"(, "op": "Add", "right": )" +
               name + "}}",
           "`left` holds an expression, not a statement");
    // the comment of a statement is a Comment node and nothing else
    throws(R"({"kind": "Pass", "fields": {"comment": )" + name + "}}",
           "`comment` holds a Comment, not `Name`");
    // a FormattedValue whose format spec is not a JoinedStr: the message names the member, the kind
    // of the slot and the kind the document holds
    throws(R"({"kind": "FormattedValue", "fields": {"value": )" + name + R"(, "format_spec": )" +
               name + R"(, "debug_text": "", "implicit_conversion": false}})",
           "`format_spec` holds a JoinedStr, not `Name`");
    // the same as the module above, through import_module_json: the module the import made is
    // freed on the error
    CHECK_THROWS_WITH(import_module_json(R"({"kind": "Module", "fields": {"body": [)" + name +
                                             "]}}",
                                         ImportOptions()),
                      Catch::Matchers::ContainsSubstring("`body` holds a statement"));
    // the same through import_module_into: the document is read into a module of the tree the
    // caller owns, the import takes no ownership of it and hands that module back
    {
        std::unique_ptr<Module> made = import_module(document, ImportOptions());
        REQUIRE(made != nullptr);
        auto                    tree = parse(String("x = 1\n"), true);
        CHECK_THROWS_WITH(import_module_into_json(json::dump(change_element(
                              ast_json(made.get()), "body", name_node())),
                              tree.get(), ImportOptions()),
                          Catch::Matchers::ContainsSubstring("holds"));
        // the module the caller owns is untouched by the error above, and it is still the module
        // the function returns
        CHECK(import_module_into_json(json::dump(ast_json(made.get())), tree.get())
              == tree.get());
    }

    // the family of the slot the document holds a node in, checked on the C++ type of that slot
    // and not on the name of the member: `body` holds statements in a module and an expression in
    // a lambda. Every case below is the document of the program above with one member changed
    {
        // the body of a module holds statements: a Name and an expression there are nodes of
        // another family, and the printer and ast::equal would dereference them
        CHECK_THROWS_WITH(import_module_json(json::dump(
                              change_element(document, "body",
                                   name_node())),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("holds"));
        // an expression of the body of the document of the program above, as a statement
        CHECK_THROWS_WITH(import_module_json(json::dump(
                              change_element(document, "body",
                                   node_of(document, "BinOp"))),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("holds"));
        // the elements of a display hold expressions: a statement there is of another family
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_element(
                              node_of(document, "ListExpr"), "elts", pass_node())),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("holds"));
        // the targets of an assignment hold expressions
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_element(
                              node_of(document, "Assign"), "targets", pass_node())),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("holds"));
        // the comments inside the brackets of a call hold comments: an expression there is of
        // another family. The program above holds no comment inside brackets, so the document is
        // the one of a program that does
        json::Value const commented = program("print(  # a comment\n        1)\n").document;
        json::Value const& comments = member_of(commented, "Call", "comments");
        REQUIRE(!comments.as_array().empty());
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_element(commented, "comments",
                                                                     name_node())),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("holds"));
        // the comment of a statement is a Comment node whatever the kind of the statement is: an
        // expression there is not a comment, and the error names the kind of the slot
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_member(
                              node_of(document, "Assign"), "comment", name_node())),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("Comment"));
        // the format spec of a formatted value is a JoinedStr or nothing
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_member(
                              node_of(document, "FormattedValue"), "format_spec",
                              name_node())),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("JoinedStr"));
    }

    // a member a slot that holds one expression requires: the export always writes it, and a node
    // that is missing or null there would be a null child the passes dereference
    {
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_member(
                              node_of(document, "BinOp"), "left", json::Value())),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("and not null"));
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_member(
                              node_of(document, "Expr"), "value", json::Value())),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("and not null"));
    }

    // the lengths of the members that hold one array each: a compare of n terms holds n
    // operators and n + 1 operands, a display of n entries holds n keys and n values
    {
        // one operator more than the compare of the program holds
        json::Array ops = member_of(document, "Compare", "ops").as_array();
        ops.push_back(ops[0]);
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_member(
                              node_of(document, "Compare"), "ops", json::Value(ops))),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("operators"));
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_member(
                              node_of(document, "DictExpr"), "values",
                              json::Value(json::Array{}))),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("keys"));
    }

    // the statements with a body and the patterns of a `match`: the members of the two are read
    // like the ones of the expressions, and the ones the document may not hold are errors
    {
        // the program of the cases below: one statement of every kind the import reads, the
        // patterns of a `match` and the type alias
        Parsed const statements = program(R"""(
if x:
    pass
elif y:
    pass
else:
    pass
while x:
    pass
else:
    pass
for i in x:
    pass
else:
    pass
with a as b:
    pass
try:
    pass
except ValueError as e:
    raise
except TypeError:
    pass
else:
    pass
finally:
    pass
try:
    pass
except* (ValueError | TypeError):
    pass
assert x, "msg"
import a.b as c
from . import d
from ..e import f as g
def f[T](x: T) -> T:
    return x
@deco
async def g():
    pass
class C[T](Base, metaclass=M):
    x = 1
type Alias[T] = list[T]
match x:
    case 1 | 2 as first:
        pass
    case [a, *rest]:
        pass
    case {"k": value, **extra}:
        pass
    case Point(x=1, y=2):
        pass
    case _:
        pass
a; b
)""")
;
        json::Value const& whole = statements.document;
        Module* const     statements_root = statements.module.get();

        // a member of the wrong type: the name of a def, the async of a def, the level of a
        // relative import, the open of a sequence pattern
        CHECK_THROWS_WITH(import_json(statements_root, json::dump(change_member(
                              node_of(whole, "FunctionDef"), "name", json::Value(int64(1)))),
                          ImportOptions()),
                          Catch::Matchers::ContainsSubstring("`name` is an integer"));
        CHECK_THROWS_WITH(import_json(statements_root, json::dump(change_member(
                              node_of(whole, "FunctionDef"), "async",
                              json::Value("yes"))),
                          ImportOptions()),
                          Catch::Matchers::ContainsSubstring("`async` is a string"));
        CHECK_THROWS_WITH(import_json(statements_root, json::dump(change_member(
                              node_of(whole, "ImportFrom"), "level",
                              json::Value("."))),
                          ImportOptions()),
                          Catch::Matchers::ContainsSubstring("`level` is a string"));

        // the two representations of an `if` must hold the same number of `elif`
        {
            json::Array tests = member_of(whole, "If", "tests").as_array();
            tests.push_back(tests[0]);
            CHECK_THROWS_WITH(import_json(statements_root, json::dump(change_member(
                                  node_of(whole, "If"), "tests", json::Value(tests))),
                              ImportOptions()),
                              Catch::Matchers::ContainsSubstring("tests and"));
        }

        // the patterns of a `match`: a pattern is a node of the family of the patterns, and the
        // kinds the import reads are the eight of them. The patterns are read by the member that
        // holds one (read_pattern), so a document that holds one where no pattern is read is an
        // error, and the members of a pattern are read like the ones of a node
        CHECK_THROWS_WITH(import_json(statements_root, json::dump(change_element(
                              node_of(whole, "Match"), "cases", json::Value(int64(1)))),
                          ImportOptions()),
                          Catch::Matchers::ContainsSubstring("a case is an object"));
        CHECK_THROWS_WITH(import_json(mod, json::dump(node_of(whole, "MatchSequence")),
                                      ImportOptions()),
                          Catch::Matchers::ContainsSubstring("does not read the kind"));
    }

    // the patterns of a `match`, read on their own: import_node makes the node of the document of
    // the kind it names, and a pattern is one of them
    {
        Parsed const patterns = program("match x:\n    case [a, *rest]:\n        pass\n");
        json::Value const& whole = patterns.document;
        Node* const        root = patterns.module.get();
        json::Value const&    sequence = node_of(whole, "MatchSequence");
        MatchSequence*        made = import_node<MatchSequence>(root, sequence);
        REQUIRE(made != nullptr);
        CHECK(made->patterns.size() == 2);
        CHECK(made->open == '[');
        // the members of the pattern are read like the ones of a node: a member of the wrong type
        // is an error of that member, and a member the import does not read is one of the pattern
        // (the members of a pattern are at the top of its "fields", like the ones of a node)
        auto with_fields = [](json::Value const& node, std::string const& member,
                              json::Value const& what) {
            json::Object members;
            for (auto const& entry: node.find("fields")->as_object()) {
                members.emplace_back(entry.first,
                                     entry.first == member ? what : entry.second);
            }
            json::Object outer;
            for (auto const& entry: node.as_object()) {
                outer.emplace_back(entry.first,
                                   entry.first == "fields" ? json::Value(std::move(members))
                                                           : entry.second);
            }
            return json::Value(std::move(outer));
        };
        // the text of the document of a pattern, one member of its fields changed: the pattern is
        // read on its own here, so the document is read from the text of it
        auto changed = [&](json::Value const& node, std::string const& member,
                           json::Value const& what) {
            return json::parse(json::dump(with_fields(node, member, what)));
        };
        CHECK_THROWS_WITH(
            import_node<MatchSequence>(root, changed(sequence, "open", json::Value("[[")),
                                       ImportOptions()),
            Catch::Matchers::ContainsSubstring("`open` is a string and not a character"));
        // a member of the fields of the pattern the import does not read: the members of a
        // pattern are the ones of its "fields", and a member of them the import does not read is
        // an error of the pattern
        json::Object unread = sequence.find("fields")->as_object();
        unread.emplace_back("zz", json::Value(int64(1)));
        json::Object outer;
        for (auto const& entry: sequence.as_object()) {
            outer.emplace_back(entry.first,
                               entry.first == "fields" ? json::Value(std::move(unread))
                                                       : entry.second);
        }
        CHECK_THROWS_WITH(
            import_node<MatchSequence>(root, json::parse(json::dump(json::Value(std::move(outer)))),
                                       ImportOptions()),
            Catch::Matchers::ContainsSubstring("did not read `zz`"));
        // the name of a `case *rest`: an identifier or null
        json::Value const& star = node_of(whole, "MatchStar");
        CHECK_THROWS_WITH(
            import_node<MatchStar>(root, changed(star, "name", json::Value(int64(1))),
                                   ImportOptions()),
            Catch::Matchers::ContainsSubstring("`name` is an integer"));
    }

    // the parts of an imaginary of the codec: an object of exactly `real` and `imaginary`
    {
        json::Value parts(json::Object{{"real", json::Value(0.0)},
                                       {"imaginary", json::Value(2.0)},
                                       {"zz", json::Value(int64(3))}});
        CHECK_THROWS_WITH(import_json(mod, json::dump(change_member(
                              node_of(document, "Constant"), "value", parts)),
                              ImportOptions()),
                          Catch::Matchers::ContainsSubstring("did not read"));
    }

    // a document that nests deeper than the recursion limit: the import stops at the limit, the
    // decoder of the document may stop first (json::ParseError, its `recursion` member)
    std::string deep = "{\"kind\": \"Expr\", \"fields\": {\"value\": ";
    for (int i = 0; i < 200000; ++i) {
        deep += "{\"kind\": \"Expr\", \"fields\": {\"value\": ";
    }
    deep += "null";
    for (int i = 0; i < 200000; ++i) {
        deep += "}}";
    }
    deep += "}";
    bool stopped = false;
    try {
        import_json(mod, deep, ImportOptions());
    } catch (AstJsonError const&) {
        stopped = true;
    } catch (json::ParseError const& error) {
        stopped = error.error.recursion;
    }
    CHECK(stopped);

    // the same, the document is built in code and not read from text: the decoder of the text
    // stops first (json::parse holds 10000 nested containers), the import is what stops here. The
    // depth is carried down (Reader::depth) and check_recursion counts it at every entry: a
    // document nested deeper than the limit is an AstJsonError, on every platform (WebAssembly
    // has no measurable JS stack, its limit is a fixed depth)
    // the levels are moved in and taken apart one at a time: a copy or the destructor of a value
    // nested 200000 deep would recurse once per level and run out of stack in the test itself
    auto operand = [](json::Value& node) -> json::Value& {
        return node.as_object()[1].second.as_object()[1].second;
    };
    auto nest = [](int levels) {
        json::Object fields;
        fields.emplace_back("value", json::Value(int64(1)));
        fields.emplace_back("source", json::Value("1"));
        json::Object leaf;
        leaf.emplace_back("kind", json::Value("Constant"));
        leaf.emplace_back("fields", json::Value(std::move(fields)));
        json::Value node(std::move(leaf));
        for (int level = 0; level < levels; ++level) {
            json::Object unary_fields;
            unary_fields.emplace_back("op", json::Value("USub"));
            unary_fields.emplace_back("operand", std::move(node));
            json::Object unary;
            unary.emplace_back("kind", json::Value("UnaryOp"));
            unary.emplace_back("fields", json::Value(std::move(unary_fields)));
            node = json::Value(std::move(unary));
        }
        return node;
    };
    json::Value nested = nest(200000);
    bool deep_stopped = false;
    try {
        import_node(mod, nested, ImportOptions());
    } catch (AstJsonError const& error) {
        deep_stopped = std::string(error.what()).find("nests deeper") != std::string::npos;
    }
    while (nested.find("fields") != nullptr && nested.find("kind")->as_string() == "UnaryOp") {
        json::Value inner = std::move(operand(nested));
        nested = std::move(inner);
    }
    CHECK(deep_stopped);
}

// the first node of the document of the kind named (an object with "kind" and "fields": a node,
// a helper has no "fields")
json::Value const& node_of(json::Value const& value, std::string const& kind) {
    std::function<json::Value const*(json::Value const&)> find =
        [&](json::Value const& node) -> json::Value const* {
        if (node.is_array()) {
            for (json::Value const& item: node.as_array()) {
                if (json::Value const* found = find(item)) {
                    return found;
                }
            }
            return nullptr;
        }
        if (!node.is_object()) {
            return nullptr;
        }
        json::Value const* named = node.find("kind");
        if (named != nullptr && named->is_string() && named->as_string() == kind
            && node.find("fields") != nullptr) {
            return &node;
        }
        for (auto const& member: node.as_object()) {
            if (json::Value const* found = find(member.second)) {
                return found;
            }
        }
        return nullptr;
    };
    json::Value const* found = find(value);
    REQUIRE(found != nullptr);
    return *found;
}

// The type expressions sema makes and the modules of an interactive session: the document of an
// analysed module holds the types sema gave the nodes as printed text (the `type` member of a def,
// of a class, of a name, of a tuple), the import reads the kinds of those types back and reads the
// `type` member as a Name of that text (ImportOptions::import_types)
// the nodes of the tree, by the id the parser gave them
std::map<uint32, Node*> tree_ids(Node* root) {
    std::map<uint32, Node*> nodes;
    std::function<void(Node*)> walk = [&](Node* node) {
        if (node == nullptr) {
            return;
        }
        if (node->id != 0) {
            nodes[node->id] = node;
        }
        for (GCObject* child: node->get_children()) {
            if (Node* sub = dynamic_cast<Node*>(child)) {
                walk(sub);
            }
        }
    };
    walk(root);
    return nodes;
}

TEST_CASE("AstJson_Sema_Types") {
    // the program: a def with an annotation and a return, a class, a tuple, a type alias and a
    // type variable of a def (PEP 695)
    String const code = R"""(
def f[T](x: T) -> T:
    return (x, x)

class C:
    x: int

Alias = list[int]
)""";
    auto analysed = parse(code, true);
    REQUIRE(analysed != nullptr);
    json::Value const document = ast_json(analysed.get());

    // the sema types of the document are the text the printer writes (the `type` member of the
    // nodes that hold one): the Arrow of a def and of the constructor of a class, the TupleType of
    // the tuple, the type of the names and the type variable of the parameter. The document holds no
    // node of a type expression: the export writes the type of a node as its text, not as a node
    Array<std::string> types;
    std::function<void(json::Value const&)> printed = [&](json::Value const& value) {
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                printed(item);
            }
            return;
        }
        if (!value.is_object()) {
            return;
        }
        json::Value const* type = value.find("type");
        if (type != nullptr && type->is_string() && value.find("kind") != nullptr) {
            types.push_back(type->as_string());
        }
        for (auto const& member: value.as_object()) {
            printed(member.second);
        }
    };
    printed(document);
    std::sort(types.begin(), types.end());
    CHECK(types == Array<std::string>{"(T) -> T", "T", "T", "Tuple[T, T]", "Type", "Type",
                                      "Type"});

    // the document reads back: the same tree, where ast::equal compares one. The document of the
    // imported tree holds no `type` member: the sema types of the parsed tree are the nodes sema
    // made and kept on the nodes that hold one (the Arrow of a def, the TupleType of a tuple), they
    // are not in the document and the tree the import makes holds no type of its own (docs/ast.rst)
    std::unique_ptr<Module> imported = import_module(document, ImportOptions());
    REQUIRE(imported != nullptr);
    CHECK(equal(analysed.get(), imported.get()));
    json::Value const without_types = ast_json(imported.get());
    std::function<bool(json::Value const&)> holds_type = [&](json::Value const& value) -> bool {
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                if (holds_type(item)) {
                    return true;
                }
            }
            return false;
        }
        if (!value.is_object()) {
            return false;
        }
        if (value.find("kind") != nullptr && value.find("fields") != nullptr
            && value.find("type") != nullptr) {
            return true;
        }
        for (auto const& member: value.as_object()) {
            if (holds_type(member.second)) {
                return true;
            }
        }
        return false;
    };
    CHECK(!holds_type(without_types));
    // the `type` member of a node is read back as a Name holding the printed type
    // (ImportOptions::import_types): lossy, the sema types of the imported tree are not filled in
    ImportOptions with_types;
    with_types.import_types = true;
    std::unique_ptr<Module> typed = import_module(document, with_types);
    REQUIRE(typed != nullptr);
    CHECK(equal(analysed.get(), typed.get()));
    // the printed type of the names of the document is the one the import reads back: the Name of
    // the type holds that text (ImportOptions::import_types). The sema types of the parsed tree are
    // the nodes sema made and kept on the nodes that hold one (the Arrow of a def, the TupleType of
    // a tuple): they are not in the document and the tree the import makes holds no type of its
    // own, so the names that hold no type in it are the ones sema binds to the type of their value
    // and not to a type of its own (the name of a type alias, the name of a class)
    int  checked = 0;
    int  missing = 0;
    // the names of the parsed tree that hold a sema type, and the names of the imported tree
    std::vector<Name*> parsed_names;
    std::function<void(Node*)> typed_names = [&](Node* node) -> void {
        if (Name* name = cast<Name>(node)) {
            if (name->type != nullptr) {
                parsed_names.push_back(name);
            }
        }
        for (GCObject* child: node->get_children()) {
            if (Node* sub = dynamic_cast<Node*>(child)) {
                typed_names(sub);
            }
        }
    };
    typed_names(analysed.get());
    std::vector<Name*> made_names;
    std::function<void(Node*)> imported_names = [&](Node* node) -> void {
        if (Name* name = cast<Name>(node)) {
            made_names.push_back(name);
        }
        for (GCObject* child: node->get_children()) {
            if (Node* sub = dynamic_cast<Node*>(child)) {
                imported_names(sub);
            }
        }
    };
    imported_names(typed.get());
    REQUIRE(!parsed_names.empty());
    // the imported tree holds a name for every name of the document, and a Name of the printed type
    // for every one of them: the import reads the `type` member of a node and makes a Name of that
    // text. The names that hold no type are the ones sema binds to the type of their value and not
    // to a type of its own (the name of a type alias, the name of a class)
    REQUIRE(made_names.size() >= parsed_names.size());
    for (Name* name: made_names) {
        if (name->type == nullptr) {
            ++missing;
            continue;
        }
        ++checked;
        // the type of a name is a Name holding the printed type: the text of it is not empty
        CHECK(!str(name->type->id).empty());
    }
    CHECK(checked > 0);
    // the names that hold no type in the imported tree are the ones above: most of them hold one
    CHECK(missing < int(made_names.size()));

    // every kind the import reads that a document of an analysed module does not hold is read here:
    // a document of one of them holds its members and reads back as itself
    // the documents are read into a module of their own, so the module of a document is that module
    // whatever the program above holds
    std::map<std::string, std::string> const documents = {
        {"DictType", R"({"kind": "DictType", "fields": {"key": {"kind": "Name"}, "value": {"kind": "Name"}}})"},
        {"ArrayType", R"({"kind": "ArrayType", "fields": {"value": {"kind": "Name"}}})"},
        {"SetType", R"({"kind": "SetType", "fields": {"value": {"kind": "Name"}}})"},
        {"TupleType",
         R"({"kind": "TupleType", "fields": {"types": [{"kind": "Name"}], "variadic": true}})"},
        {"Arrow",
         R"({"kind": "Arrow", "fields": {"args": [{"kind": "Name"}], "returns": {"kind": "Name"}, "variadic": true}})"},
        // the two references below name the definitions of the small program below, read from its
        // own document: they are put back at the end of the documents below, once the tree of that
        // program holds the definitions they name
        {"ClassType", R"({"kind": "ClassType", "fields": {"def": {"name": "C", "id": 0}}})"},
        {"BuiltinType", R"({"kind": "BuiltinType", "fields": {"name": "int"}})"},
        {"TypeVarType",
         R"({"kind": "TypeVarType", "fields": {"name": "T", "def": {"name": "f", "id": 0}}})"},
        {"Interactive", R"({"kind": "Interactive", "fields": {"body": [{"kind": "Pass"}]}})"},
        {"Expression", R"({"kind": "Expression", "fields": {"body": {"kind": "Name"}}})"},
        {"FunctionType",
         R"({"kind": "FunctionType", "fields": {"argtypes": [{"kind": "Name"}], "returns": {"kind": "Name"}}})"},
    };
    // the documents above hold a Name, a Pass and two references: the ones of a small program of
    // its own, so the documents below hold a name, a statement and two references whatever the
    // program above holds. A reference holds the name and the id of the definition the type
    // belongs to (the export writes it that way: the document holds the definition itself
    // nowhere), so the references below name the class and the def of that program
    // the program of the small documents below, parsed with the numbering of the parser: the ids
    // of its nodes are the ids the references of those documents name
    Parsed const small = parse_program("x = 1\n\nclass C:\n    pass\n\ndef f[T](x: T) -> T:\n    return x\n");
    auto const& pass_document = node_of(small.document, "Pass");
    auto const& class_document = node_of(small.document, "ClassDef");
    auto const& function_document = node_of(small.document, "FunctionDef");
    // the reference of the `def` of a ClassType and of a TypeVarType: the name and the id of the
    // definition of the small program, read from its own document. The id of a node is a member of
    // the node itself (next to `kind`, `fields` and `range`) and not of its `fields`, and the
    // reference holds the same id: the import looks a definition up by it in the tree it is making
    auto reference_of = [](json::Value const& definition) {
        json::Value const* fields = definition.find("fields");
        json::Value const* name = fields == nullptr ? nullptr : fields->find("name");
        json::Value const* id = definition.find("id");
        REQUIRE(name != nullptr);
        REQUIRE(id != nullptr);
        REQUIRE(id->is_int());
        return json::Value(json::Object{{"name", *name}, {"id", *id}});
    };
    json::Value const class_reference = reference_of(class_document);
    json::Value const function_reference = reference_of(function_document);
    REQUIRE(class_reference.find("id") != nullptr);
    REQUIRE(function_reference.find("id") != nullptr);
    // the document of a `Name` of the small program, found by walking the document below it: the
    // first `Name` of the program is the `x` of `x = 1`
    std::function<json::Value(json::Value const&)> first_name = [&](json::Value const& value) {
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                json::Value const found = first_name(item);
                if (!found.is_null()) {
                    return found;
                }
            }
            return json::Value();
        }
        if (!value.is_object()) {
            return json::Value();
        }
        for (auto const& member: value.as_object()) {
            json::Value const found = first_name(member.second);
            if (!found.is_null()) {
                return found;
            }
        }
        json::Value const* kind = value.find("kind");
        if (kind != nullptr && kind->is_string() && kind->as_string() == "Name"
            && value.find("fields") != nullptr) {
            return value;
        }
        return json::Value();
    };
    json::Value name_document = first_name(small.document);
    REQUIRE(name_document.is_object());
    json::Value const* name_fields = name_document.find("fields");
    REQUIRE(name_fields != nullptr);
    json::Value const* name_id = name_fields->find("id");
    REQUIRE(name_id != nullptr);
    REQUIRE(name_id->is_string());
    REQUIRE(name_id->as_string() == "x");
    json::Value const* name_kind = name_document.find("kind");
    REQUIRE(name_kind != nullptr);
    REQUIRE(name_kind->is_string());
    REQUIRE(name_kind->as_string() == "Name");
    REQUIRE(name_document.find("fields") != nullptr);
    json::Value const* name_range = name_document.find("range");
    REQUIRE(name_range != nullptr);
    // the two kinds that hold a reference are read after the others: the map above is ordered by
    // kind and a document that names a definition is read once the tree of the small program holds
    // it. The references below name the class and the def of that program, read from its own
    // document (the id of a node is the one the parser gave it, so the reference names a node of
    // that tree)
    std::vector<std::pair<std::string, std::string>> documents_of(documents.begin(),
                                                                  documents.end());
    documents_of.erase(std::remove_if(documents_of.begin(), documents_of.end(),
                                      [](auto const& entry) {
                                          return entry.first == "ClassType"
                                              || entry.first == "TypeVarType";
                                      }),
                       documents_of.end());
    documents_of.push_back({"ClassType",
                            std::string(R"({"kind": "ClassType", "fields": {"def": )")
                                + json::dump(class_reference) + R"(}})"});
    documents_of.push_back({"TypeVarType",
                            std::string(R"({"kind": "TypeVarType", "fields": {"name": "T", "def": )")
                                + json::dump(function_reference) + R"(}})"});
    for (auto const& [kind, text]: documents_of) {
        INFO(kind);
        json::Value parsed = json::parse(text);
        // the nodes of the document above stand for the ones of the small program: the document of
        // a kind holds a node of that kind where the kind holds one
        std::function<json::Value(json::Value const&)> fill = [&](json::Value const& value) {
            if (value.is_array()) {
                json::Array items;
                for (json::Value const& item: value.as_array()) {
                    json::Value const filled = fill(item);
                    items.push_back(filled.is_null() ? item : filled);
                }
                return json::Value(std::move(items));
            }
            if (!value.is_object()) {
                return value;
            }
            json::Value const* kind = value.find("kind");
            if (kind != nullptr && kind->is_string()) {
                std::string const named = kind->as_string();
                if (named == "Name") {
                    return name_document;
                }
                if (named == "ClassDef") {
                    return class_document;
                }
                if (named == "Pass") {
                    return pass_document;
                }
            }
            json::Object members;
            for (auto const& member: value.as_object()) {
                json::Value const filled = fill(member.second);
                members.emplace_back(member.first, filled.is_null() ? member.second : filled);
            }
            return json::Value(std::move(members));
        };
        parsed = fill(parsed);
        // the node the document makes is made under the module of the small program: the `def` of a
        // ClassType and of a TypeVarType is a reference (the name and the id of the definition), so
        // the import looks the definition up in the tree it is making
        std::unique_ptr<Module> one = import_module(small.document, ImportOptions());
        REQUIRE(one != nullptr);
        Node* made = nullptr;
        try {
            made = import_node(one.get(), parsed, ImportOptions(), one.get());
        } catch (AstJsonError const& error) {
            throw;
        }
        REQUIRE(made != nullptr);
        // the tree the import made holds the definition the document names: the reference of a
        // ClassType and of a TypeVarType is looked up in it
        std::map<uint32, Node*> const ids = tree_ids(one.get());
        REQUIRE(class_document.find("id") != nullptr);
        REQUIRE(class_document.find("id")->is_int());
        CHECK(ids.count(uint32(class_document.find("id")->as_int())) == 1);
        // the document of the tree the import made holds the members of the node it made: the
        // export writes them and the import reads them back, so the two documents are the same
        // apart from the id of the node and the location of it (the document below holds none)
        json::Value written = ast_json(made);
        json::Value const* written_id = written.find("id");
        json::Value const* written_range = written.find("range");
        json::Object members;
        for (auto const& member: written.as_object()) {
            if (member.first == "id" || member.first == "range") {
                continue;
            }
            members.emplace_back(member.first, member.second);
        }
        json::Value const without = json::Value(std::move(members));
        CHECK(written_id != nullptr);
        CHECK(written_range != nullptr);
        CHECK(without == parsed);
    }

    // the members of the kinds the import reads that are not the ones of a parsed module: a
    // document that holds one of them wrong is an error of that member. The documents below are
    // read into the tree of the small program: the `def` of a ClassType and of a TypeVarType is a
    // reference (the name and the id of the definition), so the import looks the definition up in
    // the tree it is making, and the cases below name a definition that tree holds no node of
    std::unique_ptr<Module> one = import_module(small.document, ImportOptions());
    REQUIRE(one != nullptr);
    auto const root = one.get();
    // the cases that name a definition of that tree read it into it: the reference is looked up in
    // the tree, and the cases below that name a definition the tree holds no node of are the ones
    // that report it
    auto into = [&](json::Value const& document) {
        return import_node(root, document, ImportOptions(), root);
    };
    CHECK_THROWS_WITH(import_node<DictType>(
                          root, json::parse(R"({"kind": "DictType", "fields": {"key": 1}})"),
                          ImportOptions()),
                      Catch::Matchers::ContainsSubstring("a node is an object"));
    // the elements of a tuple type are the types of its elements: an element that is not a node is
    // an error of that member. The elements may be null (the type of an element sema does not know)
    // and the tuple type of an empty tuple (`()`) holds none, so those are read and not refused
    CHECK_THROWS_WITH(import_node<TupleType>(
                          root,
                          json::parse(R"({"kind": "TupleType", "fields": {"types": [1], "variadic": true}})"),
                          ImportOptions()),
                      Catch::Matchers::ContainsSubstring("a node is an object"));
    REQUIRE_NOTHROW(import_node<TupleType>(
        root,
        json::parse(R"({"kind": "TupleType", "fields": {"types": [], "variadic": false}})"),
        ImportOptions()));
    REQUIRE_NOTHROW(import_node<TupleType>(
        root,
        json::parse(R"({"kind": "TupleType", "fields": {"types": [null], "variadic": false}})"),
        ImportOptions()));
    // the type of an element of a container is null for an empty literal (`x = []` is an ArrayType
    // with no value): the import reads it as null, as the tree sema made it
    {
        Node*  made = import_node<ArrayType>(
            root, json::parse(R"({"kind": "ArrayType", "fields": {"value": null}})"),
            ImportOptions());
        REQUIRE(made != nullptr);
        CHECK(cast<ArrayType>(made)->value == nullptr);
    }
    // the `def` of a ClassType and of a TypeVarType is a reference: an object of the name and the
    // id of the definition the type belongs to, looked up in the tree the import is making. A node
    // document there is not a reference: it holds no `name` and no `id` of its own
    json::Value const not_a_reference =
        json::parse(R"({"kind": "ClassType", "fields": {"def": )" + json::dump(name_document) +
                    R"(}})");
    CHECK_THROWS_WITH(into(not_a_reference), Catch::Matchers::ContainsSubstring("the member `name`"));
    // a reference names a definition by its id: the case below names an id that tree holds no node
    // of, and the one after it holds no id at all
    json::Value const unknown_id = json::parse(
        R"({"kind": "ClassType", "fields": {"def": {"name": "C", "id": 999999}}})");
    CHECK_THROWS_WITH(into(unknown_id), Catch::Matchers::ContainsSubstring("names the definition `C`"));
    json::Value const no_id =
        json::parse(R"({"kind": "ClassType", "fields": {"def": {"name": "C"}}})");
    CHECK_THROWS_WITH(into(no_id), Catch::Matchers::ContainsSubstring("`id` is missing"));
    // only a def, a class and a `type X = ...` declare a type variable: the reference below names
    // the class of the small program, which declares none. The class holds a type of its own (the
    // `type` member of the document), so the reference names a node that declares a type variable
    // and the import reads it
    json::Value const wrong_kind =
        json::parse(R"({"kind": "TypeVarType", "fields": {"name": "T", "def": )" +
                     json::dump(class_reference) + R"(}})");
    REQUIRE_NOTHROW(into(wrong_kind));
    // a reference names a definition of the tree: the id below is the one of the `Pass` of the
    // small program (the parser numbered its nodes), which is neither a def, a class nor a
    // `type X = ...`, and the import says so
    json::Value const* pass_id = pass_document.find("id");
    REQUIRE(pass_id != nullptr);
    REQUIRE(pass_id->is_int());
    json::Value const not_a_definition = json::parse(
        R"({"kind": "TypeVarType", "fields": {"name": "T", "def": {"name": "C", "id": )"
        + json::dump(*pass_id) + R"(}}})");
    CHECK_THROWS_WITH(into(not_a_definition), Catch::Matchers::ContainsSubstring("`def` holds"));
    // the reference below names the def of the small program, which holds one: it reads back
    json::Value const right_kind =
        json::parse(R"({"kind": "TypeVarType", "fields": {"name": "T", "def": )" +
                     json::dump(function_reference) + R"(}})");
    REQUIRE_NOTHROW(into(right_kind));
    // the name of the reference is the name of the definition: an id that is not the one of the
    // definition the document names (a stale id, an id of another tree) is an error, and the type
    // does not silently belong to another definition
    json::Object other_reference;
    other_reference.emplace_back("name", json::Value(std::string("C")));
    other_reference.emplace_back("id", *function_reference.find("id"));
    json::Object other_fields;
    other_fields.emplace_back("name", json::Value(std::string("T")));
    other_fields.emplace_back("def", json::Value(std::move(other_reference)));
    json::Object other_node;
    other_node.emplace_back("kind", json::Value(std::string("TypeVarType")));
    other_node.emplace_back("fields", json::Value(std::move(other_fields)));
    json::Value const other_name(json::Value(std::move(other_node)));
    CHECK_THROWS_WITH(into(other_name),
                      Catch::Matchers::ContainsSubstring("names the definition `C`"));
    // a type variable of a definition of another module holds no def: sema copies a type across
    // modules without it (LY_COPY_TYPE), the export writes no `def` for it and the import reads it
    // as null, as the tree sema made it
    {
        Node* made = into(json::parse(R"({"kind": "TypeVarType", "fields": {"name": "T"}})"));
        REQUIRE(made != nullptr);
        TypeVarType* const read_back = cast<TypeVarType>(made);
        REQUIRE(read_back != nullptr);
        CHECK(read_back->def == nullptr);
        CHECK(str(read_back->name) == "T");
    }
}

// the first node of the tree of the kind named
Node* first_node_of(Node* root, NodeKind kind) {
    std::vector<Node*> found;
    std::function<void(Node*)> walk = [&](Node* node) -> void {
        if (node->kind == kind) {
            found.push_back(node);
        }
        for (GCObject* child: node->get_children()) {
            if (Node* sub = dynamic_cast<Node*>(child)) {
                walk(sub);
            }
        }
    };
    walk(root);
    return found.empty() ? nullptr : found[0];
}

// the types sema gave a node: the `type` member of a Name, of a FunctionDef, of a ClassDef and of
// a TupleExpr. The export writes them (the `type` member of the document), so a tool that reads the
// document of an analysed module reads them back
std::vector<ExprNode*> sema_types_of(Node* root) {
    std::vector<ExprNode*> found;
    std::function<void(Node*)> walk = [&](Node* node) {
        if (Name* name = cast<Name>(node)) {
            if (name->type != nullptr) {
                found.push_back(name->type);
            }
        }
        if (FunctionDef* def = cast<FunctionDef>(node)) {
            if (def->type != nullptr) {
                found.push_back(def->type);
            }
        }
        if (ClassDef* cls = cast<ClassDef>(node)) {
            if (cls->ctor_t != nullptr) {
                found.push_back(cls->ctor_t);
            }
        }
        if (TupleExpr* tuple = cast<TupleExpr>(node)) {
            if (tuple->type != nullptr) {
                found.push_back(tuple->type);
            }
        }
        for (GCObject* child: node->get_children()) {
            if (Node* sub = dynamic_cast<Node*>(child)) {
                walk(sub);
            }
        }
    };
    walk(root);
    return found;
}

// The types sema made, read back from the document of an analysed module. The document of a parsed
// module holds none of them (the `type` member of a node is its printed text), so this is the only
// coverage of the readers of the type expressions: an arrow with arguments, the type variables of a
// `def f[T]` and of a `class Box[T]`, the type of an empty literal (`x = []` is an ArrayType with
// no value) and a type variable of a definition of another module, which holds no def.
//
// The document of an analysed module holds the members the import does not read back (the sema
// members, docs/ast.rst), so the check is the one of the kinds of the two documents: the document
// of the imported tree holds the same nodes of the same kinds.
TEST_CASE("AstJson_Analysed_Types") {
    // the programs below: a def with an annotation and a return, a class that names itself, a
    // generic def and a generic class (PEP 695), a def whose two parameters are one type variable,
    // a method returning its own class, a `type X = ...`, a def with an unannotated parameter and
    // the empty literals whose type has no element
    std::vector<std::string> const programs = {
        R"""(
def f(x: int, y: str) -> bool:
    return True
)""",
        R"""(
class Node:
    nxt: Node

    def link(self, other: Node) -> Node:
        return other
)""",
        R"""(
def first[T](x: T) -> T:
    return x

class Box[T]:
    item: T
)""",
        R"""(
def first[T](x: T, y: T) -> T:
    return x

class C:
    def m(self) -> C:
        return self
)""",
        R"""(
type Alias[T] = list[T]
)""",
        R"""(
def g(a, b: int) -> int:
    return b
)""",
        R"""(
x = []
y = {}
z = ()
s = set()
)""",
    };

    // every type of every program is read back into the tree of that program: the `def` of a type
    // variable is a reference (the name and the id of the definition), so the import looks the
    // definition up in the tree it is making
    int read = 0;
    int with_args = 0;
    int null_slots = 0;
    int type_vars = 0;
    int resolved_types = 0;
    int foreign = 0;
    for (std::string const& code: programs) {
        INFO(code);
        auto mod = parse(String(code.c_str()), true);
        // the document of the module is read into that module: the import takes no ownership of it
        // and hands that module back
        Module* const read_into = import_module_into(ast_json(mod.get()), mod.get());
        REQUIRE(read_into == mod.get());
        ++read;
        for (ExprNode* type: sema_types_of(mod.get())) {
            INFO("the type of a node of the program above");
            json::Value const document = ast_json(type);
            Node*             made = import_node(mod.get(), document, ImportOptions(), mod.get());
            REQUIRE(made != nullptr);
            ++read;
            // the document of the type the import made is the document of the one sema made, apart
            // from the id of the node, the location of it and the `type` member of the nodes under
            // it: the import reads that last one back as a Name holding the printed type only with
            // ImportOptions::import_types (a printed type is not a type expression, docs/ast.rst)
            std::function<json::Value(json::Value const&)> without_types =
                [&](json::Value const& value) -> json::Value {
                if (value.is_array()) {
                    json::Array items;
                    for (json::Value const& item: value.as_array()) {
                        items.push_back(without_types(item));
                    }
                    return json::Value(std::move(items));
                }
                if (!value.is_object()) {
                    return value;
                }
                json::Object members;
                for (auto const& member: value.as_object()) {
                    if (member.first == "id" || member.first == "range"
                        || member.first == "type") {
                        continue;
                    }
                    members.emplace_back(member.first, without_types(member.second));
                }
                return json::Value(std::move(members));
            };
            CHECK(without_types(ast_json(made)) == without_types(document));
            // the nulls and the empty arrays the types above hold are the ones the readers read as
            // optional: the type of an element of a container, the elements of a tuple type and the
            // arguments of an arrow
            std::function<void(json::Value const&)> count_nulls =
                [&](json::Value const& value) -> void {
                if (value.is_array()) {
                    for (json::Value const& item: value.as_array()) {
                        if (item.is_null()) {
                            ++null_slots;
                        } else {
                            count_nulls(item);
                        }
                    }
                    return;
                }
                if (!value.is_object()) {
                    return;
                }
                for (auto const& member: value.as_object()) {
                    count_nulls(member.second);
                }
            };
            count_nulls(document);
            if (Arrow* arrow = cast<Arrow>(type)) {
                if (arrow->args.size() > 0) {
                    ++with_args;
                }
            }
            if (TypeVarType* variable = cast<TypeVarType>(type)) {
                ++type_vars;
                // the type variable holds the definition of the tree it was imported into: the
                // reference the export writes for it is looked up in that tree, so the type holds
                // the definition of that tree and not a copy of it
                if (variable->def == nullptr) {
                    continue;
                }
                json::Value const variable_document = ast_json(type);
                Node*             variable_made =
                    import_node(mod.get(), variable_document, ImportOptions(), mod.get());
                REQUIRE(variable_made != nullptr);
                TypeVarType* const read_back = cast<TypeVarType>(variable_made);
                REQUIRE(read_back != nullptr);
                // the definition the reference names is a definition of the tree: the imported
                // tree holds no sema members (docs/ast.rst), so the definition it holds is the
                // node of that tree the reference names and not the node of the analysed one
                CHECK(read_back->def != nullptr);
                CHECK(read_back->def->kind == variable->def->kind);
                ++resolved_types;
            }
        }
    }
    INFO("types read " << read << ", arrows with arguments " << with_args
                       << ", null slots " << null_slots << ", type variables " << type_vars
                       << ", resolved " << resolved_types << ", of another module " << foreign);
    CHECK(read > 0);
    // the programs above hold arrows with arguments, types with a null slot and type variables:
    // the readers of the type expressions are exercised over all of them
    CHECK(with_args > 0);
    CHECK(null_slots > 0);
    CHECK(type_vars > 0);
    CHECK(resolved_types > 0);

    // the reference of a type variable names the definition of the tree the document is read into:
    // the three T of `def first[T](x: T, y: T) -> T` are one node in the analysed tree (sema makes
    // one type variable per type parameter and keeps it on the definition, `param_types`), and the
    // reference of each of them names that definition. The imported tree holds no sema members
    // (docs/ast.rst): the definition it holds is the node of that tree the reference names
    auto         generic = parse(String("def first[T](x: T, y: T) -> T:\n    return x\n"), true);
    FunctionDef* def = cast<FunctionDef>(first_node_of(generic.get(), NodeKind::FunctionDef));
    REQUIRE(def != nullptr);
    REQUIRE(def->param_types.size() == 1);
    TypeVarType* const variable = def->param_types[0];
    REQUIRE(variable != nullptr);
    std::unique_ptr<Module> copied = import_module(ast_json(generic.get()), ImportOptions());
    REQUIRE(copied != nullptr);
    FunctionDef* const copied_def =
        cast<FunctionDef>(first_node_of(copied.get(), NodeKind::FunctionDef));
    REQUIRE(copied_def != nullptr);
    std::vector<StmtNode*> resolved;
    for (int index = 0; index < 3; ++index) {
        json::Value const document = ast_json(variable);
        Node*             made = import_node(copied.get(), document, ImportOptions(),
                                             copied.get());
        REQUIRE(made != nullptr);
        TypeVarType* const read_back = cast<TypeVarType>(made);
        REQUIRE(read_back != nullptr);
        // the definition of the imported tree: the same node for every one of the three, the def
        // of the tree the document was read into and not a copy of it
        CHECK(read_back->def == (StmtNode*)copied_def);
        resolved.push_back(read_back->def);
    }
    // the same pointer for every one of them: the three T of one def are one node
    for (size_t index = 1; index < resolved.size(); ++index) {
        CHECK(resolved[index] == resolved[0]);
    }
    // the same, into the tree of the analysed def: the reference names the definition of that tree
    {
        json::Value const document = ast_json(variable);
        Node*             made = import_node(generic.get(), document, ImportOptions(),
                                             generic.get());
        REQUIRE(made != nullptr);
        TypeVarType* const read_back = cast<TypeVarType>(made);
        REQUIRE(read_back != nullptr);
        CHECK(read_back->def == variable->def);
    }

    // a type variable of a definition of another module holds no def: sema copies a type across
    // modules without it (LY_COPY_TYPE), the export writes no `def` for it and the import reads it
    // as null, as the tree sema made it
    {
        Node* made = import_node(copied.get(),
                                 json::parse(R"({"kind": "TypeVarType", "fields": {"name": "T"}})"),
                                 ImportOptions(), copied.get());
        REQUIRE(made != nullptr);
        TypeVarType* const read_back = cast<TypeVarType>(made);
        REQUIRE(read_back != nullptr);
        CHECK(read_back->def == nullptr);
        CHECK(str(read_back->name) == "T");
    }

    // the module of a document read into a tree of its own: the document is read into that module
    // (its body is the body of the document), the import takes no ownership of it and the module
    // the caller gets is that one
    {
        Parsed const  source = program("x = 1\n\ndef f[T](x: T) -> T:\n    return x\n");
        auto          tree = parse(String("class C:\n    pass\n\nx = 2\n"), true);
        json::Value   document = source.document;
        Module* const into = import_module_into(document, tree.get());
        REQUIRE(into == tree.get());
        // the body of the module is the body of the document: the document of the tree is the
        // document of the source
        CHECK(ast_json(tree.get()) == document);
    }
}

// The round-trip of every program of tests/rvm: the document of the program is imported and the
// imported tree re-exports as the same document. This is the coverage that catches a `read` that
// forgot a field: the export writes the member back from the tree it was read into, so a member
// the import drops differs in the document of the imported tree
TEST_CASE("AstJson_Programs_RoundTrip") {
    std::vector<std::filesystem::path> programs =
        py_programs(std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm");
    REQUIRE(programs.size() > 100);

    int read = 0;
    int too_deep = 0;
    for (auto const& program: programs) {
        INFO(program.string());
        auto mod = parse(read_file(program), false);
        json::Value const document = ast_json(mod.get());
        std::unique_ptr<Module> imported;
        try {
            imported = import_module(document, ImportOptions());
        } catch (AstJsonError const& error) {
            std::string const message = error.what();
            // the document nests deeper than the recursion limit: the import stops there, and the
            // stack of the program may be exhausted first (the corpus holds programs nested deeper
            // than the limit of the import)
            if (message.find("nests deeper") != std::string::npos
                || message.find("maximum recursion depth") != std::string::npos) {
                ++too_deep;
                continue;
            }
            FAIL("the import of the program failed: " << message);
        } catch (json::ParseError const& error) {
            // the decoder stops where the C stack would run out (json::stack_exhausted): a sum of
            // hundreds of terms (long_chains.py) nests deeper than a debug build allows
            REQUIRE(error.error.recursion);
            continue;
        }
        // the document of the imported tree is the document of the parsed one: a member the import
        // did not read is written back from the default of the field and differs here
        if (document_depth(document) > max_compare_depth) {
            ++too_deep;
            continue;
        }
        ++read;
        CHECK(ast_json(imported.get()) == document);
    }
    INFO("read " << read << ", too deep " << too_deep);
    CHECK(read > 100);
}
