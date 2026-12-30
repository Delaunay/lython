#include <algorithm>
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
// statements are in the block (Inline), a docstring once it is text (its Expr and its Constant)
bool parser_leftover(Node* node, std::map<uint32, Node*> const& nodes) {
    auto docstring = [](Node* stmt) {
        Expr* expr = cast<Expr>(stmt);
        return expr != nullptr && cast<Constant>(expr->value) != nullptr;
    };
    if (node->kind == NodeKind::Inline || docstring(node)) {
        return true;
    }
    for (auto const& [id, other]: nodes) {
        if (docstring(other) && cast<Expr>(other)->value == node) {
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

        // every node of the document once, and every node of the tree in the document
        std::map<uint32, Node*> nodes;
        tree_nodes(mod.get(), nodes);
        std::sort(ids.begin(), ids.end());
        REQUIRE(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
        for (uint32 id: ids) {
            REQUIRE(nodes.count(id) == 1);
        }
        for (auto const& [id, node]: nodes) {
            INFO(id << " " << str(node->kind));
            CHECK((std::binary_search(ids.begin(), ids.end(), id) || parser_leftover(node, nodes)));
        }
    }
}
