#pragma once

#include "cli/command.h"

namespace lython {

// lython mcp [--root DIR] [--path DIR]
//
// An MCP server on stdin / stdout: newline delimited JSON-RPC 2.0, one message per line. The
// logging of the interpreter is off for the whole run (stdout is the protocol), the loop ends at
// the end of the input and returns 0.
//
// The tool table is empty for now: `initialize` answers the server's capabilities, `tools/list`
// answers `{"tools": []}`, every other request is a MethodNotFound.
struct McpCmd: public Command {
    McpCmd(): Command("mcp") {}

    virtual argparse::ArgumentParser* parser();

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython