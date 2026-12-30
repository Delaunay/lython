// The tools of `lython mcp`: what an agent asks about the code of `--root`, answered as a JSON
// document.

#include "mcp/tools.h"

#include "diagnostics_json.h"
#include "jsonrpc/jsonrpc.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace lython {
namespace mcp {

namespace {

// what a tool throws to answer an isError result: a parameter of the wrong type, a path the
// workspace refuses, a file it cannot read
struct ToolError: public std::runtime_error {
    using std::runtime_error::runtime_error;
};

// the tools of the server: one entry of `tools/list`
json::Value tool_description(char const* name,
                             char const* description,
                             json::Object properties,
                             json::Array required) {
    json::Object schema;
    schema.emplace_back("type", json::Value("object"));
    schema.emplace_back("properties", json::Value(std::move(properties)));
    schema.emplace_back("required", json::Value(std::move(required)));

    json::Object out;
    out.emplace_back("name", json::Value(name));
    out.emplace_back("description", json::Value(description));
    out.emplace_back("inputSchema", json::Value(std::move(schema)));
    return json::Value(std::move(out));
}

// the string of a parameter: false when it is absent (an absent parameter is not an error, the
// tool decides what it means), ToolError when it is of another type
bool get_string(json::Value const& params, char const* key, std::string& out) {
    json::Value const* value = params.find(key);
    if (value == nullptr || value->is_null()) {
        return false;
    }
    if (!value->is_string()) {
        throw ToolError(std::string("parameter '") + key + "' must be a string");
    }
    out = value->as_string();
    return true;
}

// the answer of a call that failed: the message as the text of the result, isError
ToolResult error_result(std::string const& message) {
    ToolResult result;
    result.is_error = true;
    result.summary  = message;
    json::Object members;
    members.emplace_back("message", json::Value(message));
    result.structured = json::Value(std::move(members));
    return result;
}

// the summary of a list of records: "3 error(s), 0 warning(s)". The errors are counted through
// count_blocking / is_blocking (src/diagnostics.h), the warnings are the records that are not
// blocking and are warnings
std::string summary_of(Array<Diagnostic> const& diagnostics) {
    std::size_t errors   = count_blocking(diagnostics);
    std::size_t warnings = 0;
    for (Diagnostic const& diagnostic: diagnostics) {
        if (!is_blocking(diagnostic.severity) && diagnostic.severity == Severity::Warning) {
            warnings += 1;
        }
    }

    char text[128];
    std::snprintf(text, sizeof(text), "%zu error(s), %zu warning(s)", errors, warnings);
    return std::string(text);
}

// the records of one file of the workspace, with the summary of them
ToolResult one_file(Workspace& workspace, std::string const& path) {
    FileAnalysis const& analysis = workspace.file(path);
    if (!analysis.ok()) {
        throw ToolError(analysis.error);
    }

    std::string const summary = summary_of(analysis.diagnostics);
    json::Object members;
    members.emplace_back("diagnostics", json::Value(diagnostics_array(analysis.diagnostics)));
    members.emplace_back("file", json::Value(analysis.path));
    members.emplace_back("parsed", json::Value(analysis.parsed));
    members.emplace_back("summary", json::Value(summary));
    return ToolResult{json::Value(std::move(members)), summary, false};
}

// every `.py` / `.ly` file of the workspace: the records merged and sorted by (file, line)
ToolResult every_file(Workspace& workspace) {
    Array<Diagnostic>        merged;
    json::Array              skipped;
    std::vector<std::string> files = workspace.python_files();
    for (std::string const& path: files) {
        FileAnalysis const& analysis = workspace.file(path);
        if (!analysis.ok()) {
            // a file the workspace refuses (a symbolic link out of the root, a file it cannot
            // read) is not analysed: it is reported as skipped, so that the answer never claims
            // "0 error(s)" for a file that was never read
            json::Object member;
            member.emplace_back("file", json::Value(analysis.path));
            member.emplace_back("error", json::Value(analysis.error));
            skipped.push_back(json::Value(std::move(member)));
            continue;
        }
        for (Diagnostic const& diagnostic: analysis.diagnostics) {
            merged.push_back(diagnostic);
        }
    }
    std::stable_sort(merged.begin(), merged.end(), [](Diagnostic const& left, Diagnostic const& right) {
        if (left.file != right.file) {
            return left.file < right.file;
        }
        return left.range.lineno < right.range.lineno;
    });

    std::string const summary = summary_of(merged);
    // the summary counts the files that could not be read: a workspace whose analysis was
    // incomplete is not "0 error(s)". Counted before `skipped` is moved into the document
    std::string const text = summary + (skipped.empty() ? std::string()
                                                        : ", " + std::to_string(skipped.size()) +
                                                              " file(s) skipped");
    json::Object members;
    members.emplace_back("diagnostics", json::Value(diagnostics_array(merged)));
    members.emplace_back("files", json::Value(int64_t(files.size())));
    members.emplace_back("skipped", json::Value(std::move(skipped)));
    members.emplace_back("summary", json::Value(text));
    return ToolResult{json::Value(std::move(members)), text, false};
}

}  // namespace

json::Array tool_descriptions() {
    json::Array out;

    json::Object properties;
    // a JSON schema property (type + description): an MCP client validates `inputSchema`
    json::Object file_property;
    file_property.emplace_back("type", json::Value("string"));
    file_property.emplace_back("description",
                               json::Value("the file to analyse, relative to the workspace"));
    properties.emplace_back("file", json::Value(std::move(file_property)));

    json::Object all_property;
    all_property.emplace_back("type", json::Value("boolean"));
    all_property.emplace_back("description",
                              json::Value("analyse every .py / .ly file of the workspace"));
    properties.emplace_back("all", json::Value(std::move(all_property)));

    out.push_back(tool_description("diagnostics",
                                   "the diagnostics of one file of the workspace, or of every file "
                                   "of it (`all`)",
                                   std::move(properties),
                                   json::Array()));

    return out;
}

json::Value const& tool_params(json::Value const& params) {
    static json::Value const empty(json::Object{});
    return params.is_object() ? params : empty;
}

ToolResult tool_diagnostics(Workspace& workspace, json::Value const& params) {
    try {
        json::Value const& arguments = tool_params(params);

        std::string file;
        get_string(arguments, "file", file);

        bool all = false;
        if (json::Value const* asked = arguments.find("all")) {
            if (asked->is_bool()) {
                all = asked->as_bool();
            } else if (asked->is_string()) {
                all = asked->as_string() == "all";
            } else {
                throw ToolError("parameter 'all' must be a boolean");
            }
        }

        if (all) {
            return every_file(workspace);
        }

        if (file.empty()) {
            return error_result("parameter 'file' is required, or 'all' for the whole workspace");
        }
        return one_file(workspace, file);
    } catch (ToolError const& error) {
        return error_result(error.what());
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

json::Value tool_call(Workspace& workspace, json::Value const& params) {
    json::Value const& call = tool_params(params);

    json::Value const* named = call.find("name");
    if (named == nullptr || !named->is_string()) {
        // a call without a name is not a call of a tool: the protocol answers the error object
        throw jsonrpc::InvalidParams("parameter 'name' must be a string");
    }
    std::string const name = named->as_string();

    json::Value const* arguments = call.find("arguments");
    // the parameters of the call: an absent `arguments` gives an empty object, which must not be
    // a temporary the tool then reads through a reference
    json::Value const empty(json::Object{});
    json::Value const& given = arguments != nullptr ? *arguments : empty;

    ToolResult result;
    if (name == "diagnostics") {
        result = tool_diagnostics(workspace, given);
    } else {
        result = error_result("unknown tool: " + name);
    }

    json::Object content;
    content.emplace_back("type", json::Value("text"));
    content.emplace_back("text", json::Value(result.summary));

    json::Object members;
    members.emplace_back("content", json::Value(json::Array{json::Value(std::move(content))}));
    members.emplace_back("isError", json::Value(result.is_error));
    if (!result.is_error) {
        members.emplace_back("structuredContent", result.structured);
    }
    return json::Value(std::move(members));
}

}  // namespace mcp
}  // namespace lython