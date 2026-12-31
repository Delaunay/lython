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

std::unique_ptr<Module> parse(String const& code, bool analyse) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    std::unique_ptr<Module> mod(parser.parse_module());
    REQUIRE(!parser.has_errors());
    if (analyse) {
        SemanticAnalyser sema;
        sema.exec(mod.get(), 0);
        REQUIRE(!sema.has_errors());
    }
    return mod;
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

// Every program of tests/rvm: the document reads back as itself, every node of the module is in
// it exactly once (but the parser's leftovers, see parser_leftover) and every node but the module
// and the comments has a location
TEST_CASE("AstJson_Programs") {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";
    std::vector<std::filesystem::path> programs;
    for (auto const& entry: std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());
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
