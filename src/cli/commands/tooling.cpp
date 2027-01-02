#include "cli/commands/tooling.h"

#include "cli/mode_options.h"
#include "diagnostics_json.h"
#include "json/json.h"
#include "lsp/lsp.h"
#include "logging/logging.h"
#include "mcp/tools.h"
#include "os/terminal.h"
#include "revision_data.h"
#include "sema/importlib.h"
#include "utilities/strings.h"

#include <cstdio>
#include <iostream>
#include <memory>

#if BUILD_POSIX
#include <unistd.h>
#endif

namespace lython {

namespace {

// `initialize`: the capabilities of the server and its name
void register_initialize(jsonrpc::Dispatcher& dispatcher, jsonrpc::Value capabilities) {
    dispatcher.register_method("initialize", [capabilities](jsonrpc::Value const&) {
        jsonrpc::Object result;
        result.emplace_back("capabilities", capabilities);
        result.emplace_back("serverInfo", jsonrpc::Value(jsonrpc::Object{{"name", jsonrpc::Value("lython")}}));
        return jsonrpc::Value(std::move(result));
    });
}

// `shutdown`: the server keeps serving (the LSP base protocol: the client sends `exit` after it)
void register_shutdown(jsonrpc::Dispatcher& dispatcher) {
    dispatcher.register_method("shutdown", [](jsonrpc::Value const&) { return jsonrpc::Value(); });
}

// the documents of the language server: the open ones and the analysis of each of them
DocumentStore& document_store() {
    static DocumentStore store;
    return store;
}

// the messages the server writes on its own (a notification of the protocol): the stream of the
// protocol, set by `serve`
std::ostream* protocol_out = nullptr;

// a notification of the protocol, written and flushed on the stream of the protocol. A
// notification gets no reply, so it is framed and written here: `jsonrpc::Server::write` answers
// the messages of a dispatcher and writes nothing for one that has no reply
void write_notification(jsonrpc::Value const& message) {
    if (protocol_out == nullptr) {
        return;
    }
    std::string const body = json::dump(message, jsonrpc::reply_format());
    *protocol_out << "Content-Length: " << body.size() << "\r\n\r\n" << body;
    protocol_out->flush();
}

// the LSP methods of the transport itself: `initialize`, `shutdown` and the `exit` notification of
// the base protocol, and `ping` (every LSP client sends one). The language server methods are
// registered on top of the same dispatcher
void register_lsp_methods(jsonrpc::Dispatcher& dispatcher) {
    register_initialize(dispatcher, lsp_capabilities());
    register_shutdown(dispatcher);
    dispatcher.register_method("ping", [](jsonrpc::Value const&) { return jsonrpc::Value(); });
    dispatcher.register_method("exit", [](jsonrpc::Value const&) { return jsonrpc::Value(); });
    // the documents the client opens and changes, and the diagnostics of each of them: the server
    // writes the notifications of the protocol itself
    DocumentStore& store = document_store();
    register_document_methods(dispatcher, store, [&store](String const& uri,
                                                          Array<Diagnostic> const& diagnostics) {
        jsonrpc::Value notification;
        jsonrpc::Object members;
        members.emplace_back("jsonrpc", jsonrpc::Value("2.0"));
        members.emplace_back("method", jsonrpc::Value("textDocument/publishDiagnostics"));
        members.emplace_back("params", DocumentStore::publish_diagnostics_params(uri, diagnostics, store.text(uri)));
        notification = jsonrpc::Value(std::move(members));
        write_notification(notification);
    });
    register_lsp_language_methods(dispatcher, store);
}

// the version of the protocol the MCP server implements, answered when the client asks for none
constexpr char const* mcp_protocol_version = "2025-06-18";

// the MCP methods of the transport itself: `initialize` (the version the client asked for, ours
// when it asked for none), `tools/list`, `tools/call` and `ping`. The tools are registered on top
// of the same dispatcher (the tool table is the one of src/mcp/tools.cpp)
void register_mcp_methods(jsonrpc::Dispatcher& dispatcher, mcp::Workspace& workspace) {
    dispatcher.register_method("initialize", [](jsonrpc::Value const& params) {
        jsonrpc::Value version(mcp_protocol_version);
        if (jsonrpc::Value const* asked = params.find("protocolVersion")) {
            if (asked->is_string() && !asked->as_string().empty()) {
                version = jsonrpc::Value(asked->as_string());
            }
        }

        jsonrpc::Object server_info;
        server_info.emplace_back("name", jsonrpc::Value("lython"));
        server_info.emplace_back("version", jsonrpc::Value(std::string(_HASH)));

        jsonrpc::Object capabilities;
        capabilities.emplace_back("tools", jsonrpc::Value(jsonrpc::Object{}));

        jsonrpc::Object result;
        result.emplace_back("protocolVersion", version);
        result.emplace_back("serverInfo", jsonrpc::Value(std::move(server_info)));
        result.emplace_back("capabilities", jsonrpc::Value(std::move(capabilities)));
        return jsonrpc::Value(std::move(result));
    });

    // the tools of the server: the table of `src/mcp/tools.cpp`, the calls answered by the tools
    // over the analysis cache of the workspace
    dispatcher.register_method("tools/list", [](jsonrpc::Value const&) {
        jsonrpc::Object result;
        result.emplace_back("tools", jsonrpc::Value(mcp::tool_descriptions()));
        return jsonrpc::Value(std::move(result));
    });

    dispatcher.register_method("tools/call", [&workspace](jsonrpc::Value const& params) {
        return mcp::tool_call(workspace, params);
    });

    // the MCP `ping` answers an empty object (the LSP `ping` of the base protocol answers null)
    dispatcher.register_method("ping", [](jsonrpc::Value const&) { return jsonrpc::Value(jsonrpc::Object{}); });
}

}  // namespace

void register_transport_methods(jsonrpc::Dispatcher& dispatcher,
                                jsonrpc::Framing     framing,
                                mcp::Workspace*      workspace) {
    if (framing == jsonrpc::Framing::Line) {
        if (workspace == nullptr) {
            throw std::invalid_argument("the MCP server needs a workspace");
        }
        register_mcp_methods(dispatcher, *workspace);
    } else {
        register_lsp_methods(dispatcher);
    }
}

namespace {

// the stream a `FILE*` is written through
namespace {

class FileBuf: public std::streambuf
{
  public:
    explicit FileBuf(FILE* file): file(file) {}

    ~FileBuf() override { std::fflush(file); }

  private:
    int_type overflow(int_type c) override {
        if (c == traits_type::eof()) {
            return traits_type::eof();
        }
        char ch = traits_type::to_char_type(c);
        return std::fputc(ch, file) == EOF ? traits_type::eof() : c;
    }

    std::streamsize xsputn(const char* s, std::streamsize n) override {
        std::size_t written = std::fwrite(s, 1, std::size_t(n), file);
        return written == std::size_t(n) ? n : std::streamsize(written);
    }

    int sync() override { return std::fflush(file) == 0 ? 0 : -1; }

    FILE* file;
};

}  // namespace

// The protocol stream is fd 1. The stdout sink of the logging system is dropped (no logger, not
// even the ones of KW_NEWLOG, writes to stdout any more) and stdout itself is handed over to
// /dev/null, so that a stray write of any part of lython cannot corrupt the protocol.
class ProtocolStream
{
  public:
    ProtocolStream() {
        std::cout.flush();
        // the protocol is written on a stream of its own, on a duplicate of fd 1: the original
        // stdout is then handed over to /dev/null, so that nothing but the protocol messages
        // reaches the client
        FILE* fd = nullptr;
#if BUILD_POSIX
        fd = fdopen(dup(STDOUT_FILENO), "wb");
#endif
        if (fd != nullptr) {
            protocol = fd;
            // the streambuf is owned by `buffer`, declared before `out_stream`: an ostream does
            // not own the streambuf it is built on, and the buffer outlives it
            buffer = std::make_unique<FileBuf>(fd);
            out_stream = std::make_unique<std::ostream>(buffer.get());
            std::freopen("/dev/null", "wb", stdout);
        }
        // the input is read from the descriptor itself, byte by byte: `std::cin` is not
        // synchronized with C stdio, so the bytes it holds are the bytes of the pipe
        std::ios::sync_with_stdio(false);
        // no logger writes to stdout any more (the logs go to stderr)
        outlog().disable_all();
        LogSystem::system().remove_output(0);
    }

    ~ProtocolStream() {
        // the stream of the protocol is flushed and destroyed before the duplicate of fd 1 is
        // closed: the messages have reached the client before the process ends, and the streambuf
        // of the stream is gone before the FILE* it writes to
        out_stream.reset();
        buffer.reset();
        if (protocol != nullptr) {
            std::fflush(protocol);
            std::fclose(protocol);
            protocol = nullptr;
        }
        std::cout.flush();
    }

    ProtocolStream(ProtocolStream const&) = delete;
    void operator=(ProtocolStream const&) = delete;

    // the streams the server reads and writes
    std::istream& in() { return std::cin; }
    std::ostream& out() { return out_stream != nullptr ? *out_stream : std::cout; }

  private:
    FILE* protocol = nullptr;
    // the streambuf of the protocol stream: it owns the FILE* of the duplicate of fd 1
    std::unique_ptr<FileBuf> buffer;
    std::unique_ptr<std::ostream> out_stream;
};

int serve(jsonrpc::Framing framing, jsonrpc::Dispatcher& dispatcher) {
    // the messages are counted in bytes: stdin reads them as they are
    os::binary_stdin();
    ProtocolStream stream;
    jsonrpc::Server server(framing, dispatcher);
    // the notifications the server writes on its own (the diagnostics of a document) go on the
    // stream of the protocol, framed as the replies are
    protocol_out = &stream.out();
    server.serve(stream.in(), stream.out());
    protocol_out = nullptr;
    return 0;
}

}  // namespace

argparse::ArgumentParser* LspCmd::parser() {
    argparse::ArgumentParser* p = new_parser();

    // the extra import paths of the analyses, as `lython mcp --path` and `lython lint --path`:
    // the modules of a document are looked up in them too, so a client whose working directory is
    // not the project root still resolves `import mymod`. Repeatable (docs/lsp.rst)
    p->add_argument("--path")  //
        .help("an additional import path (repeatable)")
        .default_value(std::vector<std::string>{})
        .append();

    return p;
}

int LspCmd::main(argparse::ArgumentParser const& args) {
    // the extra import paths of the server: they are read once, before the protocol starts, and
    // every analysis of every document is done with them (`DocumentStore::analyse` runs the
    // importer that holds them)
    DocumentStore& store = document_store();
    for (std::string const& path: args.get<std::vector<std::string>>("--path")) {
        if (!path.empty()) {
            store.add_import_path(String(path.c_str()));
        }
    }

    jsonrpc::Dispatcher dispatcher;
    register_transport_methods(dispatcher, jsonrpc::Framing::Header);
    return serve(jsonrpc::Framing::Header, dispatcher);
}

argparse::ArgumentParser* McpCmd::parser() {
    argparse::ArgumentParser* p = new_parser();

    p->add_argument("--root")  //
        .help("the directory the server works in")
        .default_value(std::string("."));

    p->add_argument("--path")  //
        .help("additional import path")
        .default_value(std::string(""));

    // the dial (docs/mode.rst): the mode, the features and the code overrides of the analyses of
    // the workspace
    add_mode_arguments(p);

    return p;
}

int McpCmd::main(argparse::ArgumentParser const& args) {
    // the directory the tools read and the paths they are confined to
    std::string root = args.get<std::string>("--root");
    mcp::Workspace workspace(root);

    // the extra import path of the tools, as `lython lint --path`
    std::string path = args.get<std::string>("--path");
    workspace.add_import_path(path);

    // the dial of the analyses of the workspace: the extension of each file, the pyproject.toml
    // of its project and the command line on top (docs/mode.rst). The `=` spellings are read off
    // the command line of the process (Command::argv, cli.cpp)
    ModeOptions command_line;
    try {
        command_line = read_command_mode(argv, args);
    } catch (std::invalid_argument const& error) {
        std::cerr << error.what() << std::endl;
        return 2;
    }
    workspace.options = resolve_options(String(root.c_str()), command_line);
    // the source roots of the dial (`--python`, the `python-path` of pyproject.toml)
    for (String const& root_path: workspace.options.import_paths) {
        workspace.add_import_path(std::string(root_path.data(), root_path.size()));
    }

    jsonrpc::Dispatcher dispatcher;
    register_transport_methods(dispatcher, jsonrpc::Framing::Line, &workspace);
    return serve(jsonrpc::Framing::Line, dispatcher);
}

}  // namespace lython