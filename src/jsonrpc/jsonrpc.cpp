#include "jsonrpc/jsonrpc.h"

#include <algorithm>
#include <charconv>
#include <sstream>
#include <utility>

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
        buffer.append(bytes.data(), bytes.size());
        if (headers_pending) {
            std::size_t end = header_end(buffer);
            if (end == std::string_view::npos) {
                if (buffer.size() > options.max_headers) {
                    throw FramingError("header block is larger than " +
                                       std::to_string(options.max_headers) + " bytes");
                }
                return Frame();
            }
            std::optional<std::size_t> parsed = parse_headers(buffer.substr(0, end));
            // the header block leaves the buffer whatever it holds
            headers_pending = false;
            // the bytes of the header block are consumed with it: the caller drops them
            headers = end;
            buffer.erase(0, end);
            if (!parsed) {
                throw FramingError("no Content-Length header");
            }
            body_length = *parsed;
        }
        // the body is what is left of the buffer
        if (buffer.size() < body_length) {
            return Frame();
        }
        if (body_length == 0) {
            // an empty body is not a message: the next byte starts the next one
            Frame frame;
            frame.consumed = headers;
            return frame;
        }
        Frame frame;
        frame.complete = true;
        frame.body.assign(buffer.data(), body_length);
        frame.consumed = body_length;
        buffer.erase(0, body_length);
        headers_pending = true;
        body_length = 0;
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
        buffer.append(bytes.data(), bytes.size());
        // one message per call: the buffer holds at most one line, so a line split over any number
        // of reads is kept whole
        std::size_t end = buffer.find('\n');
        if (end == std::string::npos) {
            // the line is not over: the next feed() continues it
            if (buffer.size() > options.max_line) {
                throw FramingError("a line is larger than " + std::to_string(options.max_line) + " bytes");
            }
            return Frame();
        }
        std::string line = buffer.substr(0, end);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        buffer.erase(0, end + 1);
        if (line.empty()) {
            // an empty line is not a message: the next line is the next message
            return feed(std::string_view());
        }
        Frame frame;
        frame.complete = true;
        frame.body = std::move(line);
        frame.consumed = end + 1;
        return frame;
    }

  private:
    FramingOptions options;
    std::string buffer;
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

// the log of a dispatcher with no log of its own: stderr, never the protocol stream
static void default_log(std::string const& message) {
    std::cerr << message << std::endl;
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
        std::function<void(std::string const&)> log_failure = log ? log : default_log;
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
            std::function<void(std::string const&)> log_failure = log ? log : default_log;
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
    // where the transport writes what it cannot answer to: stderr by default, never the protocol
    // stream
    std::function<void(std::string const&)> log_failure = log ? log : default_log;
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
    if (!options.log) {
        options.log = [](std::string const& message) {
            std::cerr << message << std::endl;
        };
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

    // the bytes read and not framed yet: a message may be split over any number of reads, and one
    // read may hold any number of messages
    std::string pending;
    std::vector<char> bytes(64 * 1024);
    for (;;) {
        // the stream is cleared before the read: a stream left in a fail state (the eofbit of a
        // previous read, a badbit) would read nothing and end the loop at once
        in.clear();
        in.read(bytes.data(), std::streamsize(bytes.size()));
        std::streamsize read = in.gcount();
        if (read <= 0) {
            break;
        }
        pending.append(bytes.data(), std::size_t(read));

        for (;;) {
            Frame frame;
            try {
                frame = framer->feed(std::string_view(pending));
            } catch (FramingError const& err) {
                // the bytes of the stream cannot be framed any more: the session is over, the
                // reason goes to the log and never to the protocol stream
                log("jsonrpc: " + std::string(err.what()));
                return;
            }
            if (!frame.complete) {
                break;
            }
            // what the framer consumed leaves the buffer, the rest of the read is the next message
            std::size_t consumed = frame.consumed;
            std::string body = std::move(frame.body);
            if (consumed > pending.size()) {
                log("jsonrpc: the framer consumed more than it was given");
                return;
            }
            pending.erase(0, consumed);
            if (body.empty()) {
                continue;
            }
            std::string text = dispatcher.handle(body);
            if (!text.empty()) {
                out << frame_text(text);
            }
        }
        out.flush();
    }
    out.flush();
}

}  // namespace jsonrpc
}  // namespace lython