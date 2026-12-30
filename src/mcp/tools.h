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
// The tools talk `std::string` and `json::Value` only (no `lython::String`, no AST of the caller):
// the analysis they read comes from `mcp::Workspace`, which owns it.
//

#include <string>

#include "json/json.h"
#include "mcp/workspace.h"

namespace lython {
namespace mcp {

// the answer of one tool call: `structured` the document the client reads, `summary` the text of
// the result, `is_error` true when the call failed (the client sees isError, not a protocol error)
struct ToolResult {
    json::Value structured;
    std::string summary;
    bool        is_error = false;
};

// the tools of the server, as `tools/list` writes them: one entry per tool (name, description and
// the JSON schema of its parameters)
json::Array tool_descriptions();

// the parameters of a tool call as an object (a message without `params` gives an empty one)
json::Value const& tool_params(json::Value const& params);

// the tools of the server: `tools/call` dispatches on the name of `params`
json::Value tool_call(Workspace& workspace, json::Value const& params);

// `diagnostics`: the records of one file (`file`) or of every file of the root
ToolResult tool_diagnostics(Workspace& workspace, json::Value const& params);

}  // namespace mcp
}  // namespace lython