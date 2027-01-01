#pragma once

//
// The tools of `lython mcp`: what an agent asks about the code of `--root`, answered as a JSON
// document.
//
//  * `diagnostics(file | all)`: "what is wrong with this project". `file` given, the records of
//    that one file; `all`, every `.py` / `.ly` file of the root, the records merged and sorted by
//    (file, line). The result is
//        {"diagnostics": [...], "files": n, "summary": "3 error(s), 0 warning(s)"}
//    the summary counting the records through `count_blocking` / `is_blocking` (src/diagnostics.h)
//
//  * `outline(file)`: the API of one file, under the qualified names of `SymbolIndex`
//        {"file", "module", "classes": [...], "functions": [...], "methods": [...], "variables": [...]}
//    every entry {"name", "qualified_name", "lineno", "end_lineno", "col_offset", "signature",
//    "type"}; a location the AST does not know (-2) is `null`.
//
//  * `show(symbol)`: the source of one definition, the lines `lineno..end_lineno` of its file
//        {"qualified_name", "file", "lineno", "end_lineno", "source"}
//
//  * `type_of(file, line, col | symbol)`: the type of one name. Given a position, the innermost
//    `Name` of the file whose range holds (line, col) and the type sema recorded on it; given a
//    symbol, the type of its binding
//        {"type", "qualified_name", "file", "lineno", "col", "symbol"}
//    `qualified_name` is the symbol of the file the name *defines* (`m.x` for the `x` of `x: str`
//    at module level), `symbol` the name asked for; a type sema does not know is `"unknown"`, and a
//    name that defines no symbol of the file (a use of a name, a local of a function, a parameter,
//    a builtin) is answered with an empty `qualified_name`
//
//  * `ast(file)`: the AST of one file as the JSON document of `ast_json` (src/ast_json.h): one
//    object per node with its stable id, its kind, its range, the type sema gave it and its fields
//        {"file", "parsed", "ast"}
//    the document is the one of the module the workspace parsed and analysed, so its ids are the
//    ids of that analysis and `type_of` names the same nodes; the summary counts the nodes of the
//    document. A file that did not parse is an `isError` result (sema never ran on it, so its tree
//    is the half built one of a parse that failed and there is no document to write)
//
// The qualified names of `outline` are the ones `show` answers for (`pkg/mod.py` gives `pkg.mod.C`
// and `pkg.mod.C.m`); a name is also matched on its trailing segments, so `C.m` and `mod.C.m` name
// the same symbol as `pkg.mod.C.m`.
//
// The tools talk `std::string` and `json::Value` only (no `lython::String`, no AST of the caller):
// the analysis they read comes from `mcp::Workspace`, which owns it.
//

#include <string>
#include <vector>

#include "ast/nodes.h"
#include "json/json.h"
#include "tooling/module.h"

namespace lython {
namespace mcp {

// the answer of one tool call: `structured` the document the client reads, `summary` the text of
// the result, `is_error` true when the call failed (the client sees isError, not a protocol error)
struct ToolResult {
    json::Value structured;
    std::string summary;
    bool        is_error = false;
};

// what a symbol is: a function of a module, a class, a method of a class or a variable
enum class SymbolKind {
    Function,
    Class,
    Method,
    Variable,
};

// one name of the index of a file: a definition of the module, of a class of the module or of a
// class nested in one.
//
// `node` is the definition itself (a FunctionDef / ClassDef) or the statement that holds it (the
// Assign / AnnAssign / ... a variable is bound by, an Import / ImportFrom / For / With for the
// names they bind): `show` slices the lines of `node`.
//
// `target` is the node the definition is written on: the Name a variable is bound to (its location
// is the one of the name), nullptr for a definition that is its own statement (a function, a class)
// or for a statement that binds no name of its own (an import, a `with ... as` whose target is not
// a name)
struct SymbolEntry {
    std::string name;
    std::string qualified_name;
    std::string file;
    SymbolKind  kind = SymbolKind::Variable;
    // the definition of the symbol, or the statement that holds it
    StmtNode* node = nullptr;
    // the node the definition is written on (the Name of a variable target), nullptr otherwise
    Node* target = nullptr;
    // the type of the symbol: `str(TypeExpr*)` of the binding for a module level name, the type
    // sema recorded on the attribute for a class member, empty when it is not known
    std::string type;
    // the line the definition starts on (the AST location of `node`, -2 when it is not known)
    int lineno = -2;
    // the line the definition ends on: the last line of `node`, or of `target` when the statement
    // does not know it
    int end_lineno = -2;
    int col_offset = -2;
};

// The index of one file: built once per analysis (`Workspace::symbol_index` keeps it beside the
// analysis it was built from), it is the table `outline` and `show` read.
//
// The walk is bounded. It reads the module body and the bodies of the classes it finds, and never
// goes into a function body (a function nested in a function is not a symbol of the module); it
// never descends into an expression either, so an input nested too deeply cannot make it overflow
// the stack.
//
// `FileAnalysis` and `Workspace` are declared in `mcp/workspace.h`, which includes this one: the
// index is built from an analysis and the workspace holds the indexes it built.
struct FileAnalysis;
class Workspace;

class SymbolIndex
{
  public:
    // the index of `analysis`: empty when the analysis failed or the module did not parse
    explicit SymbolIndex(FileAnalysis const& analysis);

    // the symbols of the file, in the order they were found (the module level ones first, the
    // members of a class right after the class)
    std::vector<SymbolEntry> const& symbols() const { return entries; }

    // the qualified name the file itself has: `pkg/mod.py` gives `pkg.mod`, `pkg/__init__.py`
    // gives `pkg`
    std::string const& module_name() const { return module; }

    // the symbol of `name`, or nullptr. The name is matched on its trailing segments: `C.m`,
    // `mod.C.m` and `pkg.mod.C.m` all find the same symbol
    SymbolEntry const* find(std::string const& name) const;

    // the members of a class: the functions and the variables of its body. The inherited ones
    // (the members of `object` and of every base) are not indexed at all
    std::vector<SymbolEntry const*> members(SymbolEntry const& klass) const;

  private:
    // the definitions of one body (the module body or a class body): the functions and the classes
    // it holds, the bodies of the functions never entered. `in_class` marks the methods
    void walk_body(Array<StmtNode*> const& body, std::string const& prefix, bool in_class);
    // the members of one class: its own body only (`ClassDef::attributes` is the namespace after
    // sema, inherited members included, so it is not read here)
    void walk_class(ClassDef* klass, std::string const& prefix);
    // the module level names: sema's bindings of the module (`bindings.bindings[module_start..]`,
    // they already skip the builtins and the hidden ranges), the definitions taken from the body
    // walked above: the names the walk indexed are read out of `entries`, so that no name is added
    // twice
    void index_bindings();
    // the members of a class body: the names the walk found in it, the type of each one out of the
    // attribute sema recorded on the class (its own ones, `Attr::inherited` left out)
    void index_class_members(ClassDef* klass, std::string const& prefix);

    std::string               module;
    std::vector<SymbolEntry>  entries;
    // the qualified names of the classes, for `members`
    std::vector<ClassDef*>    classes;
    // the analysis the index was built from (its bindings and its source lines)
    FileAnalysis const* const analysis;
};

// the tools of the server, as `tools/list` writes them: one entry per tool (name, description and
// the JSON schema of its parameters)
json::Array tool_descriptions();

// the parameters of a tool call as an object (a message without `params` gives an empty one)
json::Value const& tool_params(json::Value const& params);

// the tools of the server: `tools/call` dispatches on the name of `params`
json::Value tool_call(Workspace& workspace, json::Value const& params);

// the parameters of one usage tracing tool, and the index of the file they read: built once per
// call (`Workspace::index`, one per request, never cached) and freed with the call. `max_results`
// is read out of the parameters (1..HARD_CAP, MAX_RESULTS when the call gives none)
struct QueryCall {
    json::Value const& arguments;
    std::unique_ptr<tooling::SourceIndex> index;

    QueryCall(json::Value const& arguments, std::unique_ptr<tooling::SourceIndex> built);

    int max_results() const;

  private:
    QueryCall(QueryCall const&) = delete;
};

// `diagnostics`: the records of one file (`file`) or of every file of the root
ToolResult tool_diagnostics(Workspace& workspace, json::Value const& params);

// `outline`: the classes, the functions, the methods and the variables of one file
ToolResult tool_outline(Workspace& workspace, json::Value const& params);

// `show`: the source lines of one symbol, matched on its trailing segments
ToolResult tool_show(Workspace& workspace, json::Value const& params);

// `type_of`: the type of the name at a position of a file, or of one of its symbols
ToolResult tool_type_of(Workspace& workspace, json::Value const& params);

// the usage tracing tools: every one of them reads one file of the workspace, builds the index of
// it (`Workspace::index`, one per request) and answers the document of one query of
// src/tooling/query.h, with its `line` and its `arguments` bounded to 200 characters

// `find_definition`: the definition of a symbol, or the definition of the node at a position
ToolResult tool_find_definition(Workspace& workspace, json::Value const& params);

// `find_references`: every use of a symbol, filtered by kind
ToolResult tool_find_references(Workspace& workspace, json::Value const& params);

// `callers`: the functions that call one function, up to a depth
ToolResult tool_callers(Workspace& workspace, json::Value const& params);

// `callees`: the functions one function calls, up to a depth
ToolResult tool_callees(Workspace& workspace, json::Value const& params);

// `call_paths`: the call chains that reach one function from another one
ToolResult tool_call_paths(Workspace& workspace, json::Value const& params);

// `unused`: the definitions of one file nothing refers to
ToolResult tool_unused(Workspace& workspace, json::Value const& params);

// `ast`: the AST of one file as the JSON document of `ast_json` (src/ast_json.h)
ToolResult tool_ast(Workspace& workspace, json::Value const& params);

// the innermost name of `names` whose range holds (line, col): python's 1-based line, 0-based
// column, the end of a range exclusive. A name whose `end_col_offset` is not known holds every
// column of its line past its start; the name of the smallest range wins, so a position a name
// holds twice (the name of a call and the name of its function) answers the innermost one.
// nullptr when no name holds the position
Name* name_at(std::vector<Name*> const& names, int line, int col);

}  // namespace mcp
}  // namespace lython