#include "jsonrpc/jsonrpc.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <functional>
#include <sstream>
#include <utility>

#include "os/files.h"

namespace lython {
namespace jsonrpc {

// --------------------------------------------------------------------------------------------
// Errors

Error Error::make(ErrorCode code, std::string message, Value data) {
    Error error;
    error.code = int(code);
    error.message = std::move(message);
    error.data = std::move(data);
    return error;
}

Error Error::parse_error(std::string message) {
    return make(ErrorCode::ParseError, std::move(message));
}

Error Error::invalid_request(std::string message) {
    return make(ErrorCode::InvalidRequest, std::move(message));
}

Error Error::method_not_found(std::string_view method) {
    return make(ErrorCode::MethodNotFound, "Method not found: " + std::string(method));
}

Error Error::invalid_params(std::string message) {
    return make(ErrorCode::InvalidParams, std::move(message));
}

Error Error::internal_error(std::string message, Value data) {
    return make(ErrorCode::InternalError, std::move(message), std::move(data));
}

Object Error::to_object() const {
    Object object;
    object.emplace_back("code", Value(int64_t(code)));
    object.emplace_back("message", Value(message));
    // `data` is only written when the handler gave one
    if (!data.is_null()) {
        object.emplace_back("data", data);
    }
    return object;
}

// --------------------------------------------------------------------------------------------
// Id

Value Id::to_value() const {
    if (is_int()) {
        return Value(as_int());
    }
    if (is_string()) {
        return Value(as_string());
    }
    return Value();
}

bool Id::from_value(Value const& value, Id& out) {
    if (value.is_null()) {
        out = Id();
        return true;
    }
    if (value.is_int()) {
        out = Id(value.as_int());
        return true;
    }
    if (value.is_string()) {
        out = Id(value.as_string());
        return true;
    }
    return false;
}

// --------------------------------------------------------------------------------------------
// Messages

bool Request::from_value(Value const& message, Request& out) {
    if (!message.is_object()) {
        return false;
    }
    Value const* jsonrpc = message.find("jsonrpc");
    if (jsonrpc == nullptr || !jsonrpc->is_string() || jsonrpc->as_string() != "2.0") {
        return false;
    }
    Value const* method = message.find("method");
    if (method == nullptr || !method->is_string()) {
        return false;
    }
    out.method = method->as_string();

    // `params` is absent (an empty object), an object or an array; anything else is not a message
    // of the protocol
    Value const* params = message.find("params");
    out.params = params == nullptr ? Value(Object()) : *params;
    if (!out.params.is_null() && !out.params.is_object() && !out.params.is_array()) {
        return false;
    }

    Value const* id = message.find("id");
    if (id == nullptr) {
        out.has_id = false;
        out.id = Id();
        return true;
    }
    if (!Id::from_value(*id, out.id)) {
        return false;
    }
    out.has_id = true;
    return true;
}

Object Request::to_object() const {
    Object object;
    object.emplace_back("jsonrpc", Value(jsonrpc));
    object.emplace_back("method", Value(method));
    if (!params.is_null()) {
        object.emplace_back("params", params);
    }
    if (has_id) {
        object.emplace_back("id", id.to_value());
    }
    return object;
}

Object Response::to_object() const {
    Object object;
    object.emplace_back("jsonrpc", Value(jsonrpc));
    object.emplace_back("id", id.to_value());
    if (has_error) {
        object.emplace_back("error", Value(error.to_object()));
    } else {
        object.emplace_back("result", has_result ? result : Value());
    }
    return object;
}

// --------------------------------------------------------------------------------------------
// Framers

namespace {

// the read of a server: the bytes that are available now, up to `limit` of them, 0 at the end of
// the stream.
//
// The stream is not synchronized with C stdio (the protocol stream of the servers is written
// through a `FILE*` of its own), so the bytes a buffered stream holds are the bytes of the
// descriptor. One byte is read first, which blocks until the first one arrives; the rest of what
// is available is taken without blocking, so a client that waits for the reply of its request
// before closing its side of the pipe is not left waiting for a read of the whole buffer.
std::streamsize read_available(std::istream& in, char* buffer, std::streamsize limit) {
    // the stream is cleared before the read: a stream left in a fail state (the eofbit of a
    // previous read, a badbit) would read nothing and end the loop at once
    in.clear();
    // the bytes of the pipe, read from fd 0 on every system: `read` returns after the first of
    // them, and a stream that is not synchronized with C stdio holds none of them. std::cin
    // itself would not do: its `sgetn` waits until `limit` bytes came (Windows), and a client that
    // waits for the reply of its request before it writes the next one would wait forever
    if (in.rdbuf() == std::cin.rdbuf()) {
        std::string bytes;
        // an error (EAGAIN on a descriptor in non blocking mode): nothing now, and the loop ends
        // rather than spin on it. files::read tries EINTR again
        if (lython::files::read(0, std::size_t(limit), bytes) != 0) {
            return 0;
        }
        std::copy(bytes.begin(), bytes.end(), buffer);
        return std::streamsize(bytes.size());
    }
    // what the stream serves now: one byte is asked for first, so that a streambuf whose get area
    // is momentarily empty (a stream that serves one piece at a time) still serves the first byte
    // of what it holds, and the rest of the piece is taken with `sgetn` (a string stream serves
    // everything it holds). A stream that serves nothing serves nothing: the end of it, and
    // `serve` ends the session on a read of 0
    std::streamsize first = in.rdbuf()->sgetn(buffer, 1);
    if (first <= 0) {
        return 0;
    }
    std::streamsize count = limit > 1 ? in.rdbuf()->sgetn(buffer + 1, limit - 1) : 0;
    return std::streamsize(first + (count > 0 ? count : 0));
}

}  // namespace

std::streamsize read_chunk(std::istream& in, char* buffer, std::streamsize limit) {
    return read_available(in, buffer, limit);
}

namespace {

// the header block ends with a blank line, `end` is the index after it: the last header of the
// block may end with \r\n or with \n alone, a client that speaks LF is served as well
std::size_t header_end(std::string_view buffer) {
    std::size_t pos = buffer.find("\r\n\r\n");
    if (pos != std::string_view::npos) {
        return pos + 4;
    }
    pos = buffer.find("\n\n");
    if (pos != std::string_view::npos) {
        return pos + 2;
    }
    return std::string_view::npos;
}

bool ascii_equal(std::string_view text, std::string_view name) {
    if (text.size() != name.size()) {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c >= 'A' && c <= 'Z') {
            c = char(c - 'A' + 'a');
        }
        if (c != name[i]) {
            return false;
        }
    }
    return true;
}

// the LSP framing: `Content-Length: N\r\n\r\n<body>`, resumable (the headers and the body may be
// split over any number of reads)
class HeaderFramer: public Framer
{
  public:
    explicit HeaderFramer(FramingOptions options): options(options) {}

    Frame feed(std::string_view bytes) override {
        // the framer owns the bytes it is given: it appends them to what it holds and keeps them
        // past the read that brought them, so a message split over any number of reads is
        // reassembled. `serve` feeds every read exactly once and then drains the buffer with empty
        // feeds, so no byte of the stream is ever fed twice
        buffer.append(bytes);
        if (headers_pending) {
            std::size_t end = header_end(buffer);
            if (end == std::string_view::npos) {
                if (buffer.size() > options.max_headers) {
                    throw FramingError("header block is larger than " +
                                       std::to_string(options.max_headers) + " bytes");
                }
                // the message is not whole: the framer holds every byte of it
                return Frame{};
            }
            std::optional<std::size_t> parsed = parse_headers(buffer.substr(0, end));
            headers_pending = false;
            // the header block stays in the buffer until its body is read: its bytes are counted
            // once, with the body
            headers = end;
            if (!parsed) {
                throw FramingError("no Content-Length header");
            }
            body_length = *parsed;
        }
        // the body is what is left of the buffer after the header block
        if (buffer.size() < headers + body_length) {
            // the message is not whole: the framer holds every byte of it
            return Frame{};
        }
        Frame frame;
        // the bytes of the header block are consumed with the body: one frame, one stretch of the
        // buffer, so the bytes of a message are counted once, whatever the reads. A body of no
        // byte is a complete message too: the messages queued behind it are served by the next
        // feed() of the same buffer
        frame.complete = true;
        frame.body.assign(buffer.data() + headers, body_length);
        std::size_t whole = headers + body_length;
        frame.consumed = whole;
        buffer.erase(0, whole);
        headers_pending = true;
        body_length = 0;
        headers = 0;
        return frame;
    }

  private:
    // the length of the body of the message, or nothing when the block holds no Content-Length
    std::optional<std::size_t> parse_headers(std::string_view block) {
        std::optional<std::size_t> length;
        std::size_t pos = 0;
        while (pos < block.size()) {
            std::size_t end = block.find('\n', pos);
            // the block ends with \r\n\r\n: its last header holds no \n of its own
            std::string_view line = block.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos);
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            pos = end == std::string_view::npos ? block.size() : end + 1;
            if (line.empty()) {
                continue;
            }
            std::size_t colon = line.find(':');
            if (colon == std::string_view::npos) {
                continue;
            }
            std::string_view name = line.substr(0, colon);
            std::string_view value = line.substr(colon + 1);
            while (!value.empty() && (value[0] == ' ' || value[0] == '\t')) {
                value.remove_prefix(1);
            }
            while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
                value.remove_suffix(1);
            }
            // the other headers (Content-Type) are ignored
            if (ascii_equal(name, "content-length")) {
                int64_t parsed = 0;
                auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
                if (result.ec != std::errc() || result.ptr != value.data() + value.size() || parsed < 0) {
                    throw FramingError("invalid Content-Length: " + std::string(value));
                }
                if (std::size_t(parsed) > options.max_body) {
                    throw FramingError("Content-Length is larger than " + std::to_string(options.max_body) + " bytes");
                }
                length = std::size_t(parsed);
            }
        }
        return length;
    }

    FramingOptions options;
    std::string buffer;
    // the headers of the message being read are not parsed yet
    bool headers_pending = true;
    std::size_t body_length = 0;
    // the bytes of the header block of the message being read (0 once it is parsed)
    std::size_t headers = 0;
};

// the newline delimited JSON of the MCP stdio transport: one message per line, a trailing \r is
// part of the line ending, the empty lines are skipped
class LineFramer: public Framer
{
  public:
    explicit LineFramer(FramingOptions options): options(options) {}

    Frame feed(std::string_view bytes) override {
        // the bytes of the read are copied into the buffer of the framer: the framer owns them and
        // keeps them past the read that brought them, so a message split over any number of reads
        // is reassembled
        buffer.append(bytes);
        // the bytes of the lines the framer has not given out yet: `consumed` counts the bytes of
        // the buffer the frame took, so a caller that feeds one read never feeds a byte twice
        std::size_t given = 0;
        for (;;) {
            std::size_t end = buffer.find('\n', given);
            if (end == std::string::npos) {
                if (discarding) {
                    // the line is over the cap and its newline has not arrived: its bytes are
                    // dropped as they come (they are never held, the buffer stays empty) and the
                    // framer gives out nothing. The line gets its one InvalidRequest when its
                    // newline arrives, and the bytes it took are counted, so that the session does
                    // not spin on them
                    std::size_t taken = buffer.size();
                    buffer.clear();
                    return Frame{};
                }
                if (buffer.size() - given > options.max_line) {
                    // the line that is not over yet is over the cap: the bytes it holds are gone
                    // and the framer goes on dropping the bytes of the same line, up to its
                    // newline. The framer holds none of them (the cap is a guard, not a policy, and
                    // a client that sends a huge line must not exhaust the memory of the server),
                    // but it gives out nothing yet: one line is one message, so the line gets
                    // exactly one InvalidRequest, given out when its newline arrives. The bytes the
                    // framer took are counted, so that the session does not spin on them
                    discarding = true;
                    // the bytes of the buffer are dropped and counted as given, so the caller does not
                    // feed them twice; `given` stays the bytes of the buffer the framer holds, so the
                    // frame the line gives out when its newline arrives counts only its own bytes
                    std::size_t taken = buffer.size();
                    buffer.clear();
                    Frame frame;
                    // the bytes the framer took: a caller that feeds one read and then drains its
                    // buffer never feeds them again
                    frame.consumed = taken;
                    return frame;
                }
                // the bytes it holds stay, and the next feed() goes on
                buffer.erase(0, given);
                // every byte given is held: the framer completes no message of this feed()
                return Frame{};
            }
            if (discarding) {
                // the over-long line is over, with its newline: the framer drops the rest of it
                // and gives out exactly one frame of it, so that the server answers the line with
                // an InvalidRequest. The bytes it took are counted, so the session does not spin on
                // it, and the messages the same read holds behind it are served by the feeds that
                // follow
                // the bytes of the line are counted from the start of the buffer: the bytes of the
                // line the framer dropped as they came are gone from it, and the `given` of this
                // read counts only the bytes behind them
                discarding = false;
                Frame frame;
                frame.complete = true;
                frame.too_long = true;
                frame.consumed = given + end + 1;
                buffer.erase(0, end + 1);
                return frame;
            }
            if (end - given > options.max_line) {
                // the line is over the cap and its newline is here: the bytes of it are dropped
                // without being held and the line gets exactly one InvalidRequest. The messages
                // the same read holds behind it stay in the buffer and are served by the feeds
                // that follow, so an over-long line never ends the server
                buffer.erase(0, end + 1);
                Frame frame;
                frame.complete = true;
                frame.too_long = true;
                frame.consumed = end + 1;
                return frame;
            }
            std::string line = buffer.substr(given, end - given);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            given = end + 1;
            if (line.empty()) {
                // an empty line is not a message: the next line is the next message
                continue;
            }
            Frame frame;
            frame.complete = true;
            frame.body = std::move(line);
            // the bytes of the buffer the message took: the empty lines before it with its line
            frame.consumed = given;
            buffer.erase(0, given);
            return frame;
        }
    }


  private:
    FramingOptions options;
    std::string buffer;
    // the line being dropped: it is over the cap, its bytes are dropped as they come and it gets
    // exactly one `too_long` frame, when its newline arrives
    bool discarding = false;
};

}  // namespace

std::unique_ptr<Framer> header_framer(FramingOptions options) {
    return std::make_unique<HeaderFramer>(options);
}

std::unique_ptr<Framer> line_framer(FramingOptions options) {
    return std::make_unique<LineFramer>(options);
}

// --------------------------------------------------------------------------------------------
// Dispatcher

// the log of a dispatcher or of a server with no log of its own: stderr, never the protocol stream
static void default_log(std::string const& message) {
    std::cerr << message << std::endl;
}

void Dispatcher::log_failure(std::string const& message) const {
    if (log) {
        log(message);
    } else {
        default_log(message);
    }
}

void Dispatcher::register_method(std::string name, Handler handler) {
    if (name.empty()) {
        throw std::invalid_argument("a method name is not empty");
    }
    if (!handler) {
        throw std::invalid_argument("the handler of '" + name + "' is not callable");
    }
    if (has(name)) {
        throw std::invalid_argument("the method '" + name + "' is registered twice");
    }
    handlers.emplace_back(std::move(name), std::move(handler));
}

bool Dispatcher::has(std::string_view name) const {
    return find(name) != nullptr;
}

Handler const* Dispatcher::find(std::string_view name) const {
    for (auto const& entry: handlers) {
        if (entry.first == name) {
            return &entry.second;
        }
    }
    return nullptr;
}

std::optional<Response> Dispatcher::dispatch(Value const& message) noexcept {
    Request request;
    if (!Request::from_value(message, request)) {
        // not a message of the protocol: there is no id to answer to. The message is written on
        // the log (stderr by default), never on the protocol stream
        log_failure("jsonrpc: the message is not a message of the protocol");
        return std::nullopt;
    }

    Response response;
    response.id = request.id;

    Handler const* handler = find(request.method);
    if (handler == nullptr) {
        if (request.is_notification()) {
            // an unknown notification is ignored
            return std::nullopt;
        }
        response.has_error = true;
        response.error = Error::method_not_found(request.method);
        return response;
    }

    if (request.is_notification()) {
        // a notification gets no reply, whatever its handler did: the stream carries protocol
        // messages only, so the failure of a handler is logged and the server keeps serving
        try {
            (*handler)(request.params);
        } catch (...) {
            log_failure("jsonrpc: the handler of the notification '" + request.method + "' threw");
        }
        return std::nullopt;
    }

    try {
        response.result = (*handler)(request.params);
    } catch (MethodNotFound const& err) {
        response.has_error = true;
        response.error = Error::method_not_found(err.what());
        return response;
    } catch (InvalidParams const& err) {
        response.has_error = true;
        response.error = Error::invalid_params(err.what());
        return response;
    } catch (std::exception const& err) {
        response.has_error = true;
        response.error = Error::internal_error(err.what());
        return response;
    } catch (...) {
        response.has_error = true;
        response.error = Error::internal_error("the handler of '" + request.method + "' threw");
        return response;
    }
    response.has_result = true;
    return response;
}

std::string Dispatcher::handle(std::string_view body) noexcept {
    Value message;
    try {
        message = json::parse(body);
    } catch (json::ParseError const& err) {
        // the message cannot be read: its id is unknown, the reply has none. The reason goes to
        // the log (stderr by default), never to the protocol stream
        log_failure("jsonrpc: the message cannot be parsed: " + err.error.message);
        Response response;
        response.has_error = true;
        response.error = Error::parse_error(err.error.message);
        return json::dump(Value(response.to_object()), reply_format());
    } catch (...) {
        // the message cannot be read: its id is unknown, the reply has none. The reason goes to
        // the log (stderr by default), never to the protocol stream
        log_failure("jsonrpc: the message cannot be parsed");
        Response response;
        response.has_error = true;
        response.error = Error::parse_error("the message cannot be parsed");
        return json::dump(Value(response.to_object()), reply_format());
    }

    std::optional<Response> reply;
    try {
        reply = dispatch(message);
    } catch (...) {
        // dispatch answers every failure of a handler, this is the last line of defence: a server
        // that died on one message would take the whole session with it
        log_failure("jsonrpc: the message cannot be dispatched");
        Response response;
        response.has_error = true;
        response.error = Error::internal_error("the message cannot be dispatched");
        return json::dump(Value(response.to_object()), reply_format());
    }
    if (!reply) {
        return {};
    }
    return json::dump(Value(reply->to_object()), reply_format());
}

// --------------------------------------------------------------------------------------------
// Server

Format reply_format() {
    Format format;
    format.item_separator = ",";
    format.key_separator = ":";
    format.ensure_ascii = false;
    return format;
}

Server::Server(Framing framing, Dispatcher& dispatcher, ServerOptions options):
    framing(framing), dispatcher(dispatcher), options(std::move(options)) {
    // the log of a server that was given none: stderr, never the protocol stream. The member is
    // the one that is tested, not the parameter that was moved from
    if (!this->options.log) {
        this->options.log = default_log;
    }
}

void Server::log(std::string const& message) const {
    options.log(message);
}

std::string Server::frame_text(std::string const& body) const {
    if (framing == Framing::Line) {
        return body + "\n";
    }
    return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

// one message of the server: the reply of the message it is given, framed as this server frames
// its replies. A message that gets no reply (a notification, an unknown notification) writes
// nothing
void Server::write(Value const& message, std::ostream& out) {
    std::string text = dispatcher.handle(json::dump(message, reply_format()));
    if (!text.empty()) {
        out << frame_text(text);
        out.flush();
    }
}

void Server::serve(std::istream& in, std::ostream& out) {
    std::unique_ptr<Framer> framer =
        framing == Framing::Line ? line_framer(options.framing) : header_framer(options.framing);

    std::vector<char> bytes(64 * 1024);
    for (;;) {
        // the bytes that are available now: a read of the whole buffer would block until it is
        // full or until the stream ends, and a client that waits for the reply of its request
        // would then wait for the server
        std::streamsize read = read_chunk(in, bytes.data(), std::streamsize(bytes.size()));
        if (read <= 0) {
            break;
        }

        try {
            // the framer owns the bytes it is given: it appends them to what it holds and keeps
            // the bytes of the messages that are not complete yet, so a message split over any
            // number of reads is reassembled. One read may hold any number of messages, so the
            // read is fed once and the framer is then asked for the messages the bytes it holds
            // complete: an empty feed() drains the buffer without appending anything, so no byte
            // of the stream is ever fed twice
            std::string_view chunk(bytes.data(), std::size_t(read));
            for (;;) {
                Frame frame = framer->feed(chunk);
                chunk = {};
                if (!frame.complete) {
                    // the rest of the message arrives with the next read
                    break;
                }
                if (frame.too_long) {
                    // a message the framing cannot hold (a line over the cap): the bytes of it are
                    // dropped without being held, the client is answered with an InvalidRequest and
                    // the stream keeps serving -- an over-long line is recoverable in the line
                    // framing, it is bounded by its own newline. The framer gave out one frame of
                    // the line and holds none of it, so the messages behind it are served by the
                    // feeds that follow
                    log("jsonrpc: a line is larger than " + std::to_string(options.framing.max_line) + " bytes");
                    Response response;
                    response.has_error = true;
                    response.error     = Error::invalid_request("Request too large");
                    std::string text   = json::dump(Value(response.to_object()), reply_format());
                    if (!text.empty()) {
                        out << frame_text(text);
                        out.flush();
                    }
                    // the line is dropped, but the read may hold messages behind it: the framer is
                    // asked again for what its buffer still holds, and the drain of the next feed()
                    // goes on with the next read
                    continue;
                }
                if (frame.consumed == 0) {
                    // the framer completed a message and took nothing of its buffer: it would
                    // take the same bytes for ever. The session is over rather than spin on it
                    log("jsonrpc: the framer consumed nothing of a complete frame");
                    return;
                }
                std::string body = std::move(frame.body);
                if (!body.empty()) {
                    // a message of the stream: its reply, written and flushed with the replies of
                    // the messages of this read, before the next bytes are read
                    std::string text = dispatcher.handle(body);
                    if (!text.empty()) {
                        out << frame_text(text);
                        out.flush();
                    }
                }
            }
        } catch (FramingError const& err) {
            // the bytes of the stream cannot be framed any more: the session is over, the reason
            // goes to the log and never to the protocol stream
            log("jsonrpc: " + std::string(err.what()));
            return;
        }
    }
    out.flush();
}

}  // namespace jsonrpc
}  // namespace lython