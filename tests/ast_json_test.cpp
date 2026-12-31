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

// the document of a program and the tree it was made from. The tree is kept so the document can
// be read back
struct Parsed {
    json::Value             document;
    std::unique_ptr<Module> module;
};

Parsed program(String const& code) {
    auto   mod = parse(code, false);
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

// the fields of a node as text, so the ones that differ are named
std::map<std::string, std::string> tree_fields(Node* node) {
    std::map<std::string, std::string> out;
    std::ostringstream                 text;
    switch (node->kind) {
    case NodeKind::TupleExpr: {
        TupleExpr* const n = static_cast<TupleExpr*>(node);
        text << n->elts.size() << " " << (int)n->ctx;
        out["elts,ctx"] = text.str();
        out["type"] = n->type == nullptr ? "null" : "set";
        out["comments"] = std::to_string(n->comments.size());
        break;
    }
    case NodeKind::ListExpr: {
        ListExpr* const n = static_cast<ListExpr*>(node);
        text << n->elts.size() << " " << (int)n->ctx;
        out["elts,ctx"] = text.str();
        break;
    }
    case NodeKind::Call: {
        Call* const n = static_cast<Call*>(node);
        text << n->args.size() << " " << n->keywords.size() << " " << n->varargs.size();
        out["args,keywords,varargs"] = text.str();
        for (std::size_t i = 0; i < n->args.size(); i++) {
            out["arg" + std::to_string(i)] = std::to_string(
                n->args[i] == nullptr ? -1 : (int)n->args[i]->kind);
        }
        break;
    }
    case NodeKind::Module: {
        Module* const n = static_cast<Module*>(node);
        text << n->body.size();
        out["body"] = text.str();
        for (std::size_t i = 0; i < n->body.size(); i++) {
            out["stmt" + std::to_string(i)] = std::to_string(
                n->body[i] == nullptr ? -1 : (int)n->body[i]->kind);
        }
        break;
    }
    case NodeKind::Constant: {
        Constant* const n = static_cast<Constant*>(node);
        text << n->source.data() << " " << (int)n->kind.has_value();
        out["source,kind"] = text.str();
        out["value"] = std::to_string((int)n->value.tag);
        out["value_tag"] = std::to_string((int)n->value.tag);
        break;
    }
    case NodeKind::Name: {
        Name* const n = static_cast<Name*>(node);
        text << (n->id == StringDatabase::instance().string("print")) << " " << (int)n->ctx;
        out["id,ctx"] = text.str();
        out["lineno"] = std::to_string(n->lineno);
        out["col_offset"] = std::to_string(n->col_offset);
        out["end_lineno"] = std::to_string(n->end_lineno.has_value() ? n->end_lineno.value() : -1);
        out["end_col_offset"] = std::to_string(n->end_col_offset.has_value() ? n->end_col_offset.value() : -1);
        break;
    }
    default:
        break;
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

// The document of a program reads back as the same tree: every node of the imported tree is equal
// to the node of the parsed one (ast::equal), the kinds are the same and the ids of the imported
// tree are the ones the document names
TEST_CASE("AstJson_RoundTrip") {
    // a program with one node of every kind the import reads. The statements with a body (a def,
    // a class, a loop, a `with`, a `try`, an `import`) and the annotated assignment are part 2,
    // so the nodes here are the expressions and the simple statements of a program that holds them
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
print(f"{x!r:>{w}} {y}")
print({1: 2}, {3}, {4 for _ in ()}, (i for i in x), [i for i in x if i], {i: i for i in x})
print(x if x else -x, (lambda: x)(), x @ y, x := y, x < y <= z, not x, -x, ~x, +x, x ** y,
      x | y, x & y, x ^ y, x << y, x >> y, x // y, x % y, x / y, x * y, x - y, x + y)
print((1, 2), [1], ...)
)"""
;
    Parsed const parsed = program(code);
    json::Value const& document = parsed.document;
    Module* const mod = parsed.module.get();

    ImportOptions options;
    options.assign_ids = true;
    Module* imported = import_module(json::parse(json::dump(document)), options);
    REQUIRE(imported != nullptr);

    // the same tree
    CHECK(equal(mod, imported));
    // the ids of the imported tree are the ones the document names, and every node of it has one
    Array<uint32>      document_ids_list;
    Array<std::string> no_range;
    document_ids(document, document_ids_list, no_range);
    std::sort(document_ids_list.begin(), document_ids_list.end());
    std::map<uint32, Node*> made;
    tree_nodes(imported, made);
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
    json::Value again = ast_json(imported);
    CHECK(again == document);

    delete imported;
}

// one case at a time: a round trip that fails says which one. The case is named by the
// environment variable AST_JSON_CASE
TEST_CASE("AstJson_RoundTrip_Case") {
    char const* env = std::getenv("AST_JSON_CASE");
    if (env == nullptr) {
        SUCCEED("no case named");
        return;
    }
    String const     code = read_file(std::string(_SOURCE_DIRECTORY) + "/cases/cases/"
                                      + std::string(env) + ".py");
    auto             mod = parse(code, false);
    json::Value const document = ast_json(mod.get());
    Module*          imported = import_module(json::parse(json::dump(document)), ImportOptions());
    REQUIRE(imported != nullptr);
    CHECK(equal(mod.get(), imported));
    CHECK(ast_json(imported) == document);
    delete imported;
}

// the nodes of the round trip that differ, one after the other: the program is named by the
// environment variable AST_JSON_CODE
TEST_CASE("AstJson_RoundTrip_Difference") {
    char const* env = std::getenv("AST_JSON_CODE");
    if (env == nullptr) {
        SUCCEED("no code named");
        return;
    }
    auto             mod = parse(String(env), false);
    json::Value const document = ast_json(mod.get());
    Module*          imported = import_module(json::parse(json::dump(document)), ImportOptions());
    REQUIRE(imported != nullptr);
    std::map<uint32, Node*> written;
    std::map<uint32, Node*> made;
    tree_nodes(mod.get(), written);
    tree_nodes(imported, made);
    for (auto const& [id, node]: written) {
        auto it = made.find(id);
        if (it == made.end()) {
            std::fprintf(stderr, "PROBE missing id=%u kind=%d\n", id, (int)node->kind);
            continue;
        }
        if (!equal(node, it->second)) {
            std::fprintf(stderr, "PROBE different id=%u kind=%d\n", id, (int)node->kind);
            std::fprintf(stderr, "PROBE id %u %u\n", node->id, it->second->id);
            std::fprintf(stderr, "PROBE children %d %d\n", (int)node->get_children().size(),
                         (int)it->second->get_children().size());
            // the fields of the tree, every field of the kind of the node
            std::map<std::string, std::string> const ta = tree_fields(node);
            std::map<std::string, std::string> const tb = tree_fields(it->second);
            for (auto const& [name, a]: ta) {
                auto found = tb.find(name);
                if (found == tb.end() || found->second != a) {
                    std::fprintf(stderr, "PROBE tree field %s: [%s] vs [%s]\n", name.c_str(),
                                 a.c_str(),
                                 found == tb.end() ? "<missing>" : found->second.c_str());
                }
            }
            // the documents of the two, whole: the fields that differ are named
            std::string const da = json::dump(ast_json(node));
            std::string const db = json::dump(ast_json(it->second));
            std::size_t       at = 0;
            while (at < da.size() && at < db.size() && da[at] == db[at]) {
                at++;
            }
            std::fprintf(stderr, "PROBE document %s\n",
                         da.substr(std::size_t(at > 60 ? at - 60 : 0), 120).c_str());
            std::fprintf(stderr, "PROBE document %s\n",
                         db.substr(std::size_t(at > 60 ? at - 60 : 0), 120).c_str());
            std::fprintf(stderr, "PROBE sizes %zu %zu\n", da.size(), db.size());
            std::fprintf(stderr, "PROBE equal %d\n", (int)(da == db));
            // the children of the two, one level down
            Array<GCObject*> const& ca = node->get_children();
            Array<GCObject*> const& cb = it->second->get_children();
            std::size_t const       count = std::min(ca.size(), cb.size());
            for (std::size_t i = 0; i < count; i++) {
                Node* const xa = dynamic_cast<Node*>(ca[i]);
                Node* const xb = dynamic_cast<Node*>(cb[i]);
                if (xa == nullptr || xb == nullptr || !equal(xa, xb)) {
                    std::fprintf(stderr, "PROBE child %zu %d %d\n", i, xa ? (int)xa->kind : -1,
                                 xb ? (int)xb->kind : -1);
                }
            }
            // the same, compared as nodes
            std::fprintf(stderr, "PROBE node %d\n", (int)equal(static_cast<Node*>(node),
                                                               static_cast<Node*>(it->second)));
            // the same, compared as expressions
            std::fprintf(stderr, "PROBE expr %d\n",
                         (int)equal(static_cast<ExprNode*>(node),
                                    static_cast<ExprNode*>(it->second)));
            // the family of the two
            std::fprintf(stderr, "PROBE family %d %d\n", (int)node->family(),
                         (int)it->second->family());
            // the kind of the two
            std::fprintf(stderr, "PROBE kind %d %d\n", (int)node->kind, (int)it->second->kind);
            // the value of the constant of the two, as the equality compares it
            if (node->kind == NodeKind::Constant) {
                Constant* const ca = static_cast<Constant*>(node);
                Constant* const cb = static_cast<Constant*>(it->second);
                std::fprintf(stderr, "PROBE value %d %d equal=%d\n", (int)ca->value.tag,
                             (int)cb->value.tag, (int)(ca->value == cb->value));
                std::fprintf(stderr, "PROBE value equal=%d\n",
                             (int)(ca->value == ca->value));
                std::string const ba(ca->value.as<Bytes>().data.data(),
                                     ca->value.as<Bytes>().data.size());
                std::string const bb(cb->value.as<Bytes>().data.data(),
                                     cb->value.as<Bytes>().data.size());
                std::fprintf(stderr, "PROBE bytes [%s] [%s] sizes %zu %zu\n", ba.c_str(),
                             bb.c_str(), ca->value.as<Bytes>().data.size(),
                             cb->value.as<Bytes>().data.size());
                std::fprintf(stderr, "PROBE source [%s] [%s]\n", ca->source.data(),
                             cb->source.data());
                std::fprintf(stderr, "PROBE equal %d %d %d\n", (int)equal(ca, ca),
                             (int)equal(cb, cb), (int)equal(ca, cb));
                std::fprintf(stderr, "PROBE equal %d\n",
                             (int)equal(static_cast<ExprNode*>(ca), static_cast<ExprNode*>(ca)));
                std::fprintf(stderr, "PROBE self %d\n", (int)(ca == ca));
                std::fprintf(stderr, "PROBE self %d\n", (int)(ca->value == ca->value));
                std::fprintf(stderr, "PROBE self %d\n", (int)(ca->value.tag == ca->value.tag));
                std::fprintf(stderr, "PROBE self %d\n", (int)(ca->value.tag < int(meta::ValueTypes::Max)));
                std::fprintf(stderr, "PROBE self %d\n", (int)(ca->value.tag == meta::type_id<Bytes>()));
                std::fprintf(stderr, "PROBE self %d %d\n", (int)ca->value.tag,
                             (int)meta::type_id<Bytes>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Bytes>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<String>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<int32>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<int>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<float64>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<bool>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<_None>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<_Ellipsis>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Imaginary>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<BigInt>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<StringView>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Value>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<String>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<int32>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<ExprNode*>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<int>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<int>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Value>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ExprNode*>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<StmtNode*>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Node*>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<GCObject*>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Comment*>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<WithItem>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Arg>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Keyword>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Comprehension>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<WithItem>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Alias>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchCase>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<TypeParam>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Pattern*>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ExprNode>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<StmtNode>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Node>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ModNode>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Pattern>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<VMNode>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Constant>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Name>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Call>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<TupleExpr>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ListExpr>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Module>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Expr>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Assign>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<AugAssign>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Return>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Pass>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Delete>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Attribute>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Subscript>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Starred>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Slice>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<BoolOp>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<BinOp>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<UnaryOp>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Compare>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<JoinedStr>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<FormattedValue>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Placeholder>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<DictExpr>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<SetExpr>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ListComp>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<GeneratorExp>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<SetComp>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<DictComp>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Await>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Yield>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<YieldFrom>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<NamedExpr>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<IfExp>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Lambda>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Exported>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<XML>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Comment>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<DictType>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ArrayType>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<TupleType>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Arrow>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ClassType>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<SetType>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<BuiltinType>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<FunctionDef>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ExceptHandler>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<For>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<While>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<If>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<With>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Raise>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Try>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Assert>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Import>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ImportFrom>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Global>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Nonlocal>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Break>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Continue>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Match>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Inline>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<TypeAlias>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<AnnAssign>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<InvalidStatement>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchValue>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchSingleton>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchSequence>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchMapping>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchClass>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchStar>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchAs>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<MatchOr>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<CondJump>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<Jump>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<VMStmt>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<VMNativeFunction>>>());
                std::fprintf(stderr, "PROBE self %d\n", (int)ca->value.is_type<Array<Array<ClassDef>>>());
            }
        }
    }
    delete imported;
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
1.5j
"s"
's'
b"bytes"
r"raw"
u"unicode"
f"f"
...
(1, 2)
[1]
{1}
{1: 2}
b"\x00\xff"
"é"
'''
multi
''' 
)"""
;
    Parsed const parsed = program(code);
    json::Value const& document = parsed.document;
    Module* const mod = parsed.module.get();
    // the ids of the document are the ids of the imported tree, so the imported nodes can be
    // found by the id of the parsed ones
    ImportOptions options;
    options.assign_ids = true;
    Module* imported = import_module(document, options);
    REQUIRE(imported != nullptr);
    CHECK(equal(mod, imported));

    // the literal as written is the one of the parsed tree, and the kind of a string is the one
    // of the document
    std::map<uint32, Node*> written;
    std::map<uint32, Node*> made;
    tree_nodes(mod, written);
    tree_nodes(imported, made);
    for (auto const& [id, node]: written) {
        if (made.count(id) == 0) {
            std::cout << "MISSING id=" << id << " kind=" << str(node->kind) << "\n";
        } else if (!equal(node, made[id])) {
            std::cout << "DIFFERENT id=" << id << " kind=" << str(node->kind) << "\n";
            if (Constant* a = cast<Constant>(node)) {
                Constant* b = cast<Constant>(made[id]);
                std::cout << "  source=[" << a->source << "] vs [" << b->source << "]\n";
                std::cout << "  kind=[" << (a->kind.has_value() ? a->kind.value() : String())
                          << "] vs [" << (b->kind.has_value() ? b->kind.value() : String())
                          << "] tag=" << a->value.tag << " vs " << b->value.tag << "\n";
            }
        }
    }

    for (auto const& [id, node]: written) {
        if (Constant* constant = cast<Constant>(node)) {
            REQUIRE(made.count(id) == 1);
            Constant* other = cast<Constant>(made[id]);
            REQUIRE(other != nullptr);
            CHECK(other->source == constant->source);
            CHECK(other->kind == constant->kind);
        }
    }
    delete imported;
}

// The errors of the import: a document that is not a node, a kind the import does not read, a
// member of the wrong type, a member the reader does not know, and a document that nests deeper
// than the recursion limit
TEST_CASE("AstJson_Errors") {
    Parsed const parsed = program("x = 1");
    json::Value const& document = parsed.document;
    Module* const mod = parsed.module.get();

    // a document that is not an object
    CHECK_THROWS_AS(import_json(mod, "1", ImportOptions()), AstJsonError);
    CHECK_THROWS_AS(import_json(mod, "[]", ImportOptions()), AstJsonError);
    // a node without a kind, and a node whose kind is not a string
    CHECK_THROWS_AS(import_json(mod, "{}", ImportOptions()), AstJsonError);
    CHECK_THROWS_AS(import_json(mod, "{\"kind\": 1}", ImportOptions()), AstJsonError);
    // a kind the import does not read: the statements with a body are part 2
    CHECK_THROWS_AS(import_json(mod,
                                "{\"kind\": \"FunctionDef\"}",
                                ImportOptions()),
                    AstJsonError);
    // a node of the wrong kind: the document says a Name, the reader of a Name reads another kind
    CHECK_THROWS_AS(import_json(mod,
                                "{\"kind\": \"Name\", \"fields\": {\"value\": 1}}",
                                ImportOptions()),
                    AstJsonError);
    // a member of the wrong type: the id of a Name is a string, not an integer
    CHECK_THROWS_AS(import_json(mod,
                                "{\"kind\": \"Name\", \"fields\": {\"id\": 1, \"ctx\": \"Load\"}}",
                                ImportOptions()),
                    AstJsonError);
    // a member the reader does not know
    CHECK_THROWS_AS(import_json(mod,
                                "{\"kind\": \"Name\", \"fields\": {\"id\": \"x\", \"ctx\": "
                                "\"Load\", \"other\": 1}}",
                                ImportOptions()),
                    AstJsonError);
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
        Module* without = import_module(json::Value(std::move(members)), ImportOptions());
        REQUIRE(without != nullptr);
        CHECK(equal(mod, without));
        delete without;
    }
    Module* imported = import_module(document, ImportOptions());
    REQUIRE(imported != nullptr);
    CHECK(equal(mod, imported));
    CHECK(imported->body.size() == mod->body.size());
    delete imported;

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
}
