#pragma once

#include "cli/command.h"

#include "jsonrpc/jsonrpc.h"
#include "mcp/workspace.h"

namespace lython {

// The servers that speak JSON-RPC 2.0 over stdio: `lython lsp` (the language server, the
// LSP framing) and `lython mcp` (the MCP server, the newline delimited framing of the MCP stdio
// transport).
//
// The protocol stream is fd 1: the stdout sink of the logging system is dropped and stdout is
// handed over to the server, so that nothing but protocol messages is ever written to it and
// every log goes to stderr.

// the methods of the transport itself, answered by both servers (the LSP ones for the header
// framing, the MCP ones for the newline delimited one)
//
// The MCP methods answer `tools/list` and `tools/call` with the tools of `src/mcp/tools.cpp` over
// `workspace` (the analysis cache of `--root`); the line framing needs one.
void register_transport_methods(jsonrpc::Dispatcher& dispatcher,
                                jsonrpc::Framing     framing,
                                mcp::Workspace*      workspace = nullptr);

// `lython lsp`: the language server over stdio (docs/lsp.rst). The client of it is the VS Code
// extension of `editors/vscode`, which starts it with `--path` for the import paths of the
// workspace; every other editor (Neovim, Helix, Emacs, docs/editors.rst) starts it the same way.
struct LspCmd: public Command {
    LspCmd(): Command("lsp") {}

    virtual argparse::ArgumentParser* parser();

    virtual int main(argparse::ArgumentParser const& args);
};

struct McpCmd: public Command {
    McpCmd(): Command("mcp") {}

    virtual argparse::ArgumentParser* parser();

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython