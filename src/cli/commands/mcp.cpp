#include "cli/commands/mcp.h"

#include "json/json.h"
#include "logging/logger.h"
#include "mcp/jsonrpc.h"
#include "revision_data.h"
#include "sema/importlib.h"
#include "utilities/strings.h"

#include <iostream>
#include <string>

namespace lython {

// the MCP transport (src/mcp/jsonrpc.h): the loop of the server is written against it
namespace rpc = lython::mcp;

namespace {

// the version of the protocol this server implements, answered when the client asks for none
constexpr char const* default_protocol_version = "2025-06-18";

// the methods of the server. The tool table is empty in this part: `initialize` and `tools/list`
// are answered here, every other request is a MethodNotFound
json::Value handle(rpc::Request const& request) {
    if (request.method == "initialize") {
        // the version the client asked for, ours when it asked for none
        std::string version = default_protocol_version;
        if (json::Value const* asked = request.params.find("protocolVersion")) {
            if (asked->is_string() && !asked->as_string().empty()) {
                version = asked->as_string();
            }
        }

        json::Object server_info;
        server_info.emplace_back("name", "lython");
        server_info.emplace_back("version", _HASH);

        json::Object capabilities;
        capabilities.emplace_back("tools", json::Object());

        json::Object result;
        result.emplace_back("protocolVersion", version);
        result.emplace_back("serverInfo", json::Value(std::move(server_info)));
        result.emplace_back("capabilities", json::Value(std::move(capabilities)));
        return json::Value(std::move(result));
    }

    if (request.method == "tools/list") {
        json::Object result;
        result.emplace_back("tools", json::Array());
        return json::Value(std::move(result));
    }

    throw rpc::HandlerError(rpc::MethodNotFound, "Method not found: " + request.method);
}

}  // namespace

argparse::ArgumentParser* McpCmd::parser() {
    argparse::ArgumentParser* p = new_parser();

    p->add_argument("--root")  //
        .help("the directory the server works in")
        .default_value(std::string("."));

    p->add_argument("--path")  //
        .help("additional import path")
        .default_value(std::string(""));

    return p;
}

int McpCmd::main(argparse::ArgumentParser const& args) {
    // stdout is the protocol: nothing of the interpreter may write to it
    outlog().disable_all();

    std::string path = args.get<std::string>("--path");
    if (!path.empty()) {
        ImportLib::instance()->add_to_path(String(path.c_str()));
    }

    // one message per line until the end of the input
    return rpc::serve(std::cin, std::cout, handle);
}

}  // namespace lython