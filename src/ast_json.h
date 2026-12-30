#pragma once

//
// The AST as a JSON document (python's json module through src/json), for the tools that refer
// to nodes across calls: TIDE, the MCP server, the wasm bundle. See docs/ast.rst.
//
// One object per node:
//
//   {"id": 3, "kind": "Name",
//    "range": {"lineno": 1, "col_offset": 0, "end_lineno": 1, "end_col_offset": 1},
//    "type": "int",
//    "fields": {"id": "x", "ctx": "Store"}}
//
// `id` is the stable id of the node (Node::id, 0 for a node made after the parse), `kind` the
// NodeKind name, `range` its location (null members when unknown), `type` the type sema gave it
// (a Name, a FunctionDef: written only when it has one) and `fields` its members by name: a node,
// an array, a scalar or an object for the members that are not nodes (an Arg, a Keyword, ...).
// The members only the passes use (sema, lowering) are not written.
//

#include <string>

#include "ast/nodes.h"
#include "json/json.h"

namespace lython {

// the node and everything under it as a JSON object (null for nullptr)
json::Value ast_json(Node const* node);

// the JSON text of the node and everything under it
std::string ast_to_json(Node const* node, json::Format const& format = json::Format());

}  // namespace lython
