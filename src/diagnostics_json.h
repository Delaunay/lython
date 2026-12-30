#pragma once

//
// The diagnostics as a JSON document (python's json module through src/json), what the language
// server, the MCP server and the wasm bundle ship.
//
// One object per diagnostic:
//
//   {"code": "E-name-undefined", "severity": "error",
//    "message": "NameError: name 'undefined' is not defined", "file": "a.py",
//    "range": {"lineno": 2, "col_offset": 6, "end_lineno": 2, "end_col_offset": 15},
//    "related": [{"message": "first defined here", "range": {...}}]}
//
// Every member is always written (an unknown location is null), so a consumer can rely on the
// keys. The AST node the record points at is not written.
//

#include <string>

#include "diagnostics.h"
#include "json/json.h"

namespace lython {

// the four location attributes of a range, null when the node has none (the AST export writes
// its ranges with it too)
json::Value range_json(DiagnosticRange const& range);

// one diagnostic as a JSON object
json::Value diagnostic_json(Diagnostic const& diagnostic);

// the diagnostics as a JSON array
json::Array diagnostics_array(Array<Diagnostic> const& diagnostics);

// the JSON text of the diagnostics (python's json.dumps of the array)
std::string diagnostics_to_json(Array<Diagnostic> const& diagnostics,
                                json::Format const&      format = json::Format());

}  // namespace lython
