#pragma once

//
// JSON-RPC 2.0 over stdio, the transport shared by `lython lsp` and `lython mcp`
//
//  * the messages: `Request`, `Response`, `Error` and `ErrorCode`, built from and dumped to a
//    `json::Value` (src/json: no VM, no logging, no interpreter)
//  * the framings, as two resumable framers over one dispatcher:
//      - `header_framer()`: LSP, `Content-Length: N\r\n\r\n<body>`
//      - `line_framer()`: MCP stdio, newline delimited JSON
//  * the `Dispatcher`: the handlers registered by method name and the whole rule set of the
//    protocol (a request gets a result or an error object, a notification never gets a reply,
//    an unknown notification is ignored)
//  * the `Server`: read -> frame -> dispatch -> write, over any pair of streams
//
// The text is UTF-8 and `Content-Length` counts bytes: the bodies are kept as bytes end to end.
// Nothing is ever written to a stream but protocol messages: the diagnostics of the transport
// go to `log` (stderr by default), never to the protocol stream.
//

#include "json/json.h"

#include <cstddef>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace lython {
namespace jsonrpc {

using json::Array;
using json::Format;
using json::Object;
using json::Value;

// --------------------------------------------------------------------------------------------
// Errors

// the codes of the protocol (the -32603 of the python sketch of lython/jsonrpc/messages.py)
enum class ErrorCode: int
{
    ParseError     = -32700,
    InvalidRequest = -32600,
    MethodNotFound = -32601,
    InvalidParams  = -32602,
    InternalError  = -32603,
};

struct Error {
    int         code    = 0;
    std::string message;
    // `data` is optional (json::Value() is null)
    Value data;

    static Error make(ErrorCode code, std::string message, Value data = Value());

    // the error objects of the protocol
    static Error parse_error(std::string message);
    static Error invalid_request(std::string message);
    static Error method_not_found(std::string_view method);
    static Error invalid_params(std::string message);
    static Error internal_error(std::string message, Value data = Value());

    Object to_object() const;

    bool operator==(Error const& other) const {
        return code == other.code && message == other.message && data == other.data;
    }
};

// --------------------------------------------------------------------------------------------
// Messages

// the id of a request: a string, a number or null (a request that was never sent). The ids are
// echoed back as they arrived, an integer too large for int64 is kept as the text of the message
class Id
{
  public:
    Id() = default;
    Id(int64_t number): data(number) {}
    Id(std::string text): data(std::move(text)) {}

    bool is_null() const { return std::holds_alternative<std::monostate>(data); }
    bool is_int() const { return std::holds_alternative<int64_t>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_number() const { return is_int(); }

    int64_t            as_int() const { return std::get<int64_t>(data); }
    std::string const& as_string() const { return std::get<std::string>(data); }

    // the id as it is written in a reply: a number, a string or null
    Value to_value() const;
    // the id of a message: a number, a string or null; false for any other value (an id is not
    // a bool, an object or an array)
    static bool from_value(Value const& value, Id& out);

    bool operator==(Id const& other) const { return data == other.data; }

    std::variant<std::monostate, int64_t, std::string> data;
};

// a call or a notification
struct Request {
    std::string   jsonrpc = "2.0";
    std::string   method;
    // the parameters: absent (null), an object or an array
    Value         params;
    Id            id;
    bool          has_id = false;  // a request has an id, a notification has none

    bool is_notification() const { return !has_id; }

    static bool from_value(Value const& message, Request& out);
    Object to_object() const;
};

// the answer of a request: `result` or `error`
struct Response {
    std::string jsonrpc = "2.0";
    Id          id;
    Value       result;
    bool        has_result = false;
    Error       error;
    bool        has_error  = false;

    Object to_object() const;
};

// --------------------------------------------------------------------------------------------
// Framing

// one message of the stream: `body` its bytes, `consumed` the bytes of this feed() the frame took.
// A framer that needs more bytes returns a frame with `complete` false and `consumed` 0: nothing
// is lost, the next feed() gets the rest of the stream
//
// The framer owns the bytes it was given: it keeps them past the read that brought them, so a
// message split over any number of reads is reassembled and one read may hold any number of
// messages. A caller feeds every read exactly once and drops what a frame consumed: a feed() that
// completes no message consumes nothing and its bytes stay in the buffer, and `consumed` of a
// complete frame counts every byte of the buffer the frame took, the header block with its body.
struct Frame {
    bool        complete = false;
    std::string body;
    std::size_t consumed = 0;
    // the message is too large for this framing: `consumed` counts the bytes it took (the whole
    // over-long line, dropped without being held). The line framing answers it with an
    // InvalidRequest and keeps serving; the header framing cannot recover and throws instead
    bool too_long = false;
};

// a framing error: the bytes read cannot be framed (no Content-Length, a length the transport
// cannot hold). The server logs it and stops reading this stream. The header framing throws it;
// the line framing answers an over-long line with a `Frame::too_long` instead (a line is bounded
// by its own newline, so the stream is still trustworthy after it)
struct FramingError: public std::runtime_error {
    using std::runtime_error::runtime_error;
};

// the bytes of one read of a server: what is available now, up to `limit` bytes, or 0 at the end
// of the stream.
//
// A read of the whole buffer would block until the buffer is full or the stream ends: a client
// that waits for the reply of its request before closing its side of the pipe would then wait for
// the server, and the server for it. `read_chunk` returns after the first bytes, so that the
// server answers the messages that arrived.
//
// The stream is not synchronized with C stdio (the protocol stream of the servers is written
// through a `FILE*` of its own): the bytes a buffered stream holds are the bytes of the pipe.
std::streamsize read_chunk(std::istream& in, char* buffer, std::streamsize limit);

class Framer
{
  public:
    virtual ~Framer() = default;

    // the bytes read so far: one complete message, or nothing while the message is not complete.
    // `bytes` are appended to what the framer holds; `consumed` counts from the start of that
    // buffer. Throws FramingError when the stream cannot be trusted any more
    virtual Frame feed(std::string_view bytes) = 0;
};

// the options of a framing
struct FramingOptions {
    // the largest body of one message (LSP: `Content-Length` bytes)
    std::size_t max_body = 32u * 1024 * 1024;
    // the largest header block of one LSP message
    std::size_t max_headers = 64 * 1024;
    // the largest line of a newline delimited stream
    std::size_t max_line = 16 * 1024 * 1024;
};

// `Content-Length: N\r\n\r\n<body>` (the LSP base protocol)
std::unique_ptr<Framer> header_framer(FramingOptions options = FramingOptions());
// newline delimited JSON (the MCP stdio transport)
std::unique_ptr<Framer> line_framer(FramingOptions options = FramingOptions());

// --------------------------------------------------------------------------------------------
// Dispatch

// a handler: its parameters (never null: a message without `params` gives an empty object) and
// the result it returns. An exception that escapes a handler becomes an internal error reply, it
// never ends the server
using Handler = std::function<Value(Value const& params)>;

// what a handler throws to answer -32602 (its parameters are not what it takes)
struct InvalidParams: public std::runtime_error {
    using std::runtime_error::runtime_error;
};

// what a handler throws to answer -32601 (the method it was asked for is not one of the protocol)
struct MethodNotFound: public std::runtime_error {
    MethodNotFound(std::string method): std::runtime_error(method) {}
};

class Dispatcher
{
  public:
    // an empty name or a second registration of the same method throws std::invalid_argument
    void register_method(std::string name, Handler handler);

    // where the failures a notification cannot answer to are written (stderr by default: never
    // the protocol stream)
    std::function<void(std::string const&)> log;

    bool has(std::string_view name) const;
    // the handler of a method, or nullptr
    Handler const* find(std::string_view name) const;
    std::size_t size() const { return handlers.size(); }

    // the reply of one message: null for a notification (and for an unknown notification), the
    // error object of the protocol for everything else. Never throws
    std::optional<Response> dispatch(Value const& message) noexcept;

    // the reply of one message as the text of the protocol (compact, no trailing newline), or
    // the empty string when the message gets no reply (a notification, an unknown notification)
    std::string handle(std::string_view body) noexcept;

  private:
    // where the transport writes what it cannot answer to: `log`, stderr by default
    void log_failure(std::string const& message) const;

    std::vector<std::pair<std::string, Handler>> handlers;
};

// --------------------------------------------------------------------------------------------
// Server

enum class Framing
{
    Header,  // LSP: Content-Length
    Line,    // MCP: newline delimited JSON
};

struct ServerOptions {
    FramingOptions framing;
    // where the diagnostics of the transport go (stderr by default: never the protocol stream)
    std::function<void(std::string const&)> log;
};

// the compact JSON of the replies: no spaces around the separators, UTF-8 as it is
Format reply_format();

class Server
{
  public:
    Server(Framing framing, Dispatcher& dispatcher, ServerOptions options = ServerOptions());

    Dispatcher& methods() { return dispatcher; }
    Framing     framing_kind() const { return framing; }

    // read, frame, dispatch and write until the end of the input. Never throws: a message that
    // cannot be parsed becomes a parse error reply, a framing error is logged and ends the loop
    void serve(std::istream& in, std::ostream& out);

    // one message of the server, framed as this server frames its replies, and flushed: the
    // reply of a request is written, a notification and a message that is not a message of the
    // protocol write nothing. The reply of the messages read by `serve` is written by `serve`
    void write(Value const& message, std::ostream& out);
    // one message as the text of the protocol (framed, with the trailing newline of the line
    // framing only)
    std::string frame_text(std::string const& body) const;

    std::size_t max_body() const { return options.framing.max_body; }

  private:
    void log(std::string const& message) const;

    Framing     framing;
    Dispatcher& dispatcher;
    ServerOptions options;
};

}  // namespace jsonrpc
}  // namespace lython