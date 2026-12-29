#pragma once

//
// The MCP transport: newline delimited JSON-RPC 2.0 on a pair of streams.
//
// One message per line (no Content-Length framing), written with the compact `json::Format()`
// so that a message is never split. The transport knows nothing of lython: it only moves
// `json::Value` documents and `std::string`, so it can be lifted out of the binary (or replaced
// by another transport) without touching the AST or the VM.
//

#include "json/json.h"

#include <functional>
#include <istream>
#include <ostream>
#include <string>

namespace lython {
namespace mcp {

// the JSON-RPC 2.0 error codes
enum ErrorCode {
    ParseError     = -32700,
    InvalidRequest = -32600,
    MethodNotFound = -32601,
    InvalidParams  = -32602,
    InternalError  = -32603,
};

// the largest line read_message accepts: a guard against a peer that never sends a newline, not
// a policy. A longer line is an InvalidRequest, never an abort.
constexpr std::size_t max_message_size = 16 * 1024 * 1024;

// what read_line found on the input
enum class ReadResult {
    Message,  // a line, in `line`
    Eof,      // the end of the input: the loop ends
    TooLong,  // a line over `max_message_size`: the caller answers an InvalidRequest and keeps reading
};

// a request of a document: its `id` (null for a notification), its `method` and its `params`.
// `has_id` tells a request from a notification: an `id` of null is still an id.
struct Request {
    json::Value  id;
    std::string  method;
    json::Value  params;
    bool         has_id = false;

    // a request has an id, a notification has none: the server never answers a notification
    bool notification() const { return !has_id; }
};

// the answer of a request: `result` or `error`, never both
struct Response {
    json::Value id;
    json::Value result;
    json::Value error;

    bool is_error() const { return !error.is_null(); }
};

// reads one line of input into `line` (without its newline): Message, Eof or TooLong. An over
// long line does not end the input: the rest of it is dropped and the next read starts on the
// message after it.
ReadResult read_line(std::istream& in, std::string& line);

// the same, as a boolean: false at the end of the input *and* for an over long line (use
// read_line when the two must be told apart)
bool read_message(std::istream& in, std::string& line);

// writes `message` as one compact JSON document followed by a newline, and flushes
void write_message(std::ostream& out, json::Value const& message);

// the handler of a method: it returns the result of the request and throws for a failure (a
// tool that cannot run, a parameter of the wrong type)
using Handler = std::function<json::Value(Request const&)>;

// what a handler throws to answer a request with a JSON-RPC error of its own: a method it does
// not know is a MethodNotFound, a parameter of the wrong type an InvalidParams. Any other
// exception is an InternalError.
struct HandlerError: public std::runtime_error {
    HandlerError(int code, std::string message):
        std::runtime_error(message), code(code) {}

    int code;
};

// answers `message`: null when it is a notification (nothing is written for it), a result for
// `ping` and a known method, an error object otherwise. A handler that throws becomes an
// InternalError (-32603): a failing tool never takes the server down.
json::Value dispatch(json::Value const& message, Handler const& call);

// the loop of the server: read a line, parse it, answer it, until the end of the input. A line
// that is not a document is a ParseError (-32700), one over `max_message_size` an
// InvalidRequest (-32600); neither ends the loop. Returns the status of the process.
int serve(std::istream& in, std::ostream& out, Handler const& call);

}  // namespace mcp
}  // namespace lython