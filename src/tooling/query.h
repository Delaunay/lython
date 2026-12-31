#ifndef LYTHON_TOOLING_QUERY_HEADER
#define LYTHON_TOOLING_QUERY_HEADER

//
// The queries of the code query library: one function per question a tool asks about a program.
//
//  * `find_definition`: where a name is defined, or what the node at `file:line:col` is;
//  * `find_references`: every use of a name, filtered by kind;
//  * `callers` / `callees`: the edges of the call graph around one function;
//  * `call_paths`: how one function is reached from a module level or from another function;
//  * `unused`: the definitions nothing refers to.
//
// They all read a `SourceIndex` that was loaded, built and collected (src/tooling/module.h) and
// they all answer a `json::Value`. They never fail: a name that is not there answers an empty
// result, and the index answers the questions it can on a file with errors too.
//
// Every answer carries the same tail -- `truncated`, `total`, `max_results`, `unresolved` -- so a
// consumer can rely on it whatever the query (see `bounded_result`). A name that could not be
// resolved is listed under `unresolved` (with the notes of the index), never dropped silently.
//
// The bounds are the ones of the plan: `max_results` defaults to 50 and is capped at 500, `depth`
// is 1..5, the call paths are bounded by `max_results` and by a node budget. Every answer holds at
// most `max_results` entries: `total` counts every entry the query found and `truncated` says
// whether the answer stopped before it had read them all.
//
// See docs/tooling.rst.
//

#include "json/json.h"
#include "tooling/module.h"

namespace lython {
namespace tooling {

// the bounds every query keeps to: `max_results` defaults to this and is capped at this, `depth`
// is 1..MAX_DEPTH
constexpr int MAX_RESULTS = 50;
constexpr int HARD_CAP    = 500;
constexpr int MAX_DEPTH   = 5;

// `find_definition`: the definition of `symbol` (the bare name, the qualified name of a method
// ("C.m") or the name of an imported module), or the definition of the node at `file:line:col`
// (1 based, like the AST) when `line` is given. `symbol` empty and `line` given: the position
// alone. The answer is
//     {"definitions": [...], "truncated", "total", "max_results", "unresolved"}
// an entry of `definitions` is {"name", "qualified_name", "kind", "file", "module", "lineno",
// "end_lineno", "col_offset", "signature", "builtin", "native"}.
json::Value find_definition(SourceIndex const& index, String const& symbol, int line = -1,
                            int col = -1, int max_results = MAX_RESULTS);

// `find_references`: every use of `symbol` whose target is that definition (matched by the node of
// the definition, not by the name: a local `f` is not a use of the module `f`), filtered by `kind`
// ("read" / "write" / "call" / "import" / "all"), sorted by (file, lineno). The answer is
//     {"symbol", "kind", "definitions": [...], "uses": [...], "truncated", "total", "max_results",
//      "unresolved"}
// an entry of `uses` is {"file", "module", "lineno", "col_offset", "end_lineno", "end_col_offset",
// "kind", "enclosing", "line", "resolved"}.
json::Value find_references(SourceIndex const& index, String const& symbol,
                            String const& kind = "all", int max_results = MAX_RESULTS);

// `callers`: the functions that call `function`, the ones of the ones that call them up to
// `depth` (1..MAX_DEPTH). The answer is
//     {"function", "depth", "callers": [{"name", "file", "module", "depth", "sites": [...]}],
//      "edges": [...], "truncated", "total", "max_results", "unresolved"}
// an entry of `sites` is {"file", "lineno", "col_offset", "enclosing", "line", "arguments",
// "variadic"}; an entry of `edges` is {"from", "to", "depth", "cycle"}.
json::Value callers(SourceIndex const& index, String const& function, int depth = 1,
                    int max_results = MAX_RESULTS);

// `callees`: the functions `function` calls, the ones they call up to `depth`. The answer is
//     {"function", "depth", "callees": [{"name", "qualified_name", "kind", "file", "module",
//       "lineno", "builtin", "native", "depth", "sites": [...]}], "edges": [...],
//      "truncated", "total", "max_results", "unresolved"}
// a callee the index could not resolve (`obj.method()`, `getattr(m, "f")()`) is listed under
// `unresolved`, never dropped.
json::Value callees(SourceIndex const& index, String const& function, int depth = 1,
                    int max_results = MAX_RESULTS);

// `call_paths`: the call chains that reach `to` from `from` (a function name, or "<module>" for
// the top level of a module), read backwards over the call graph, up to MAX_DEPTH edges and
// `max_results` paths. The answer is
//     {"from", "to", "paths": [["main", "g", "f"], ...], "truncated", "total", "max_results",
//      "unresolved"}
json::Value call_paths(SourceIndex const& index, String const& from, String const& to,
                       int max_results = MAX_RESULTS);

// `unused`: the definitions of the module `scope` ("" for the entry module, a module name for an
// imported one) that nothing refers to. The names of `__all__`, the dunder methods, the names a
// decorator or a base class refers to and every definition of a module that writes attributes the
// index cannot see are left out. The answer is
//     {"scope", "functions": [...], "classes": [...], "methods": [...], "imports": [...],
//      "variables": [...], "truncated", "total", "max_results", "unresolved"}
json::Value unused(SourceIndex const& index, String const& scope = "",
                   int max_results = MAX_RESULTS);

}  // namespace tooling
}  // namespace lython

#endif