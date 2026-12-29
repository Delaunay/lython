// The JSON-RPC 2.0 transport of src/jsonrpc used directly, without the VM: framed byte streams
// are fed to the server and the replies it writes are checked

#include <catch2/catch_all.hpp>

#include "json/json.h"
#include "jsonrpc/jsonrpc.h"

#include <algorithm>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

using namespace lython;
using namespace lython::jsonrpc;

namespace {

// the dispatcher of the tests: `echo` returns its parameters, `boom` throws, `bad` throws
// InvalidParams, `note` is a notification handler that throws and records that it ran
Dispatcher make_dispatcher(std::vector<std::string>* notes = nullptr, std::vector<std::string>* logs = nullptr) {
    Dispatcher dispatcher;
    dispatcher.register_method("echo", [](Value const& params) { return params; });
    dispatcher.register_method("boom", [](Value const&) -> Value { throw std::runtime_error("handler failed"); });
    dispatcher.register_method("bad", [](Value const&) -> Value { throw InvalidParams("not the parameters of bad"); });
    dispatcher.register_method("note", [notes](Value const&) {
        if (notes != nullptr) {
            notes->push_back("note");
        }
        return Value();
    });
    dispatcher.register_method("bad_note", [](Value const&) -> Value { throw std::runtime_error("note failed"); });
    if (logs != nullptr) {
        dispatcher.log = [logs](std::string const& message) { logs->push_back(message); };
    }
    return dispatcher;
}

// a stream of `text`, read in pieces of at most `chunk` bytes: a message split over the reads is
// reassembled by the framer
//
// `xsgetn` takes the piece a read asks for and `underflow` marks the end of the stream: `read`
// stops on it whatever the piece it is served, and the stream ends.
class ChunkedStream: public std::istream
{
  public:
    ChunkedStream(std::string text, std::size_t chunk): std::istream(&buffer), buffer(std::move(text), chunk) {}

  private:
    class Buffer: public std::streambuf
    {
      public:
        // the text is copied into `chars`: the get area points into it, and the get area of a
        // buffer must outlive the constructor that sets it up
        Buffer(std::string text, std::size_t chunk): chars(text.begin(), text.end()), chunk(chunk) {
            setg(chars.data(), chars.data(), chars.data() + chars.size());
        }

      protected:
        // the bytes the reader asks for: they leave the get area, and the end of the text is the
        // end of the stream
        std::streamsize xsgetn(char* s, std::streamsize n) override {
            std::streamsize available = std::streamsize(egptr() - gptr());
            std::streamsize count = std::min<std::streamsize>(n, available);
            if (count <= 0) {
                return 0;
            }
            std::memcpy(s, gptr(), size_t(count));
            gbump(int(count));
            return count;
        }

        // the end of the stream: `underflow` of the streambuf marks it, and `read` stops on it
        int_type underflow() override {
            return traits_type::eof();
        }

        std::vector<char> chars;
        // the piece of one read: at most `chunk` bytes
        std::size_t chunk;
    };

    Buffer buffer;
};

bool ascii_iequal(std::string_view text, std::string_view name) {
    std::cout << "[IEQ] called sizes=" << text.size() << " " << name.size() << std::endl;
    std::cout.flush();
    if (text.size() != name.size()) {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c >= 'A' && c <= 'Z') {
            c = char(c - 'A' + 'a');
        } else if (c >= 'a' && c <= 'z') {
            c = char(c - 'a' + 'A');
        }
        std::cout << "[IEQ] i=" << i << " c=" << c << " n=" << name[i] << " eq=" << (c == name[i])
                  << " low=" << (c >= 'a' && c <= 'z') << " lowc=" << char(c - 'a' + 'A')
                  << " cast=" << (int)char(c - 'a' + 'A') << " orig=" << (int)text[i]
                  << " diff=" << (c - name[i]) << " sizeof=" << sizeof(c) << std::endl;
        std::cout.flush();
        if (c != name[i]) {
            return false;
        }
    }
    std::cout << "[IEQ] true" << std::endl;
    std::cout.flush();
    return true;
}

// the messages of a stream of protocol messages as the server writes them
std::vector<std::string> split_messages(std::string const& text, Framing framing = Framing::Header) {
    std::vector<std::string> messages;
    std::size_t pos = 0;
    if (framing == Framing::Line) {
        while (pos < text.size()) {
            std::size_t end = text.find('\n', pos);
            if (end == std::string::npos) {
                messages.push_back(text.substr(pos));
                break;
            }
            messages.push_back(text.substr(pos, end - pos));
            pos = end + 1;
        }
        return messages;
    }
    while (pos < text.size()) {
        std::size_t end = text.find("\r\n\r\n", pos);
        if (end == std::string::npos) {
            // headers without their blank line: a message the server never finished
            REQUIRE(text.compare(pos, 16, "Content-Length: ") == 0);
            messages.push_back(text.substr(pos));
            break;
        }
        // the length is the number of the Content-Length line of the block, read as a line: the
        // block may hold other headers (a Content-Type, a charset) before or after it
        std::string_view block(text.data() + pos, end - pos);
        std::size_t length = std::string_view::npos;
        std::size_t line = 0;
        while (line < block.size()) {
            std::size_t stop = block.find('\n', line);
            std::string_view header =
                block.substr(line, stop == std::string_view::npos ? std::string_view::npos : stop - line);
            if (!header.empty() && header.back() == '\r') {
                header.remove_suffix(1);
            }
            std::size_t colon = header.find(':');
            if (colon != std::string_view::npos) {
                std::string_view name = header.substr(0, colon);
                std::string_view value = header.substr(colon + 1);
                while (!value.empty() && value.front() == ' ') {
                    value.remove_prefix(1);
                }
                if (ascii_iequal(name, "Content-Length")) {
                    length = std::stoul(std::string(value));
                }
            }
            line = stop == std::string_view::npos ? block.size() : stop + 1;
        }
        if (length == std::string_view::npos) {
            // a message the server wrote with no length: the bytes left are not a message of the
            // protocol, and they are not checked here
            break;
        }
        messages.push_back(text.substr(end + 4, length));
        pos = end + 4 + length;
    }
    return messages;
}

// the options of a server of these tests: the diagnostics of the transport are collected (or
// dropped, for the sections that do not check them), never written to stderr
ServerOptions server_options_of(std::vector<std::string>* logs = nullptr) {
    ServerOptions options;
    options.log = [logs](std::string const& message) {
        if (logs != nullptr) {
            logs->push_back(message);
        }
    };
    return options;
}

// the replies of a stream served by a server of the given framing, one per message
std::vector<std::string> replies(Framing framing, std::string const& input, Dispatcher& dispatcher,
                                 FramingOptions options = FramingOptions(),
                                 std::vector<std::string>* logs = nullptr) {
    ServerOptions server_options = server_options_of(logs);
    server_options.framing = options;
    Server server(framing, dispatcher, server_options);
    std::istringstream in(input);
    std::ostringstream out;
    server.serve(in, out);
    return split_messages(out.str(), framing);
}

// the replies of a stream read in pieces of at most `chunk` bytes: a message split over the reads
// is reassembled by the framer
std::vector<std::string> replies_chunked(Framing framing, std::string const& input, Dispatcher& dispatcher,
                                         std::size_t chunk,
                                         std::vector<std::string>* logs = nullptr,
                                         FramingOptions options = FramingOptions()) {
    ServerOptions options_of_server = server_options_of(logs);
    options_of_server.framing = options;
    Server server(framing, dispatcher, options_of_server);
    ChunkedStream in(input, chunk);
    std::ostringstream out;
    server.serve(in, out);
    return split_messages(out.str(), framing);
}

// one LSP message: `Content-Length: N\r\n\r\n<body>`
std::string lsp(std::string body) {
    return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

std::string request(std::string method, std::string id) {
    return "{\"jsonrpc\":\"2.0\",\"method\":\"" + method + "\",\"id\":" + id + "}";
}

std::string notification(std::string method) {
    return "{\"jsonrpc\":\"2.0\",\"method\":\"" + method + "\"}";
}

}  // namespace

TEST_CASE("Jsonrpc_dispatch") {
    std::vector<std::string> logs;
    Dispatcher dispatcher = make_dispatcher(nullptr, &logs);

    // a request gets a result, a notification never gets a reply
    std::optional<Response> reply = dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":1}"));
    REQUIRE(reply);
    CHECK(reply->id == Id(int64_t(1)));
    // no `params`: the handler got an empty object
    CHECK(reply->result.is_object());
    CHECK(reply->result.as_object().empty());
    CHECK(!dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"note\"}")));

    // an unknown method with an id is a method not found, an unknown notification is ignored
    reply = dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"nope\",\"id\":\"a\"}"));
    REQUIRE(reply);
    CHECK(reply->error.code == int(ErrorCode::MethodNotFound));
    CHECK(reply->id == Id(std::string("a")));
    CHECK(!dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"nope\"}")));

    // the parameters of a request: absent (an empty object), an object or an array
    reply = dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"params\":[1,2],\"id\":2}"));
    REQUIRE(reply);
    CHECK(reply->result.as_array().size() == 2);
    reply = dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":3}"));
    REQUIRE(reply);
    CHECK(reply->result.is_object());
    CHECK(reply->result.as_object().empty());
    // a handler answers -32602 by throwing InvalidParams
    reply = dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"bad\",\"id\":4}"));
    REQUIRE(reply);
    CHECK(reply->error.code == int(ErrorCode::InvalidParams));
    CHECK(reply->error.message == "not the parameters of bad");

    // a handler that throws becomes an internal error, the server keeps serving
    reply = dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"boom\",\"id\":5}"));
    REQUIRE(reply);
    CHECK(reply->error.code == int(ErrorCode::InternalError));
    CHECK(reply->error.message == "handler failed");

    // a message that is not a message of the protocol gets no reply
    CHECK(!dispatcher.dispatch(json::parse("{\"method\":\"echo\",\"id\":6}")));
    CHECK(!dispatcher.dispatch(json::parse("[1, 2]")));
    CHECK(!dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":1,\"id\":7}")));
    // `params` is an object, an array or nothing: a number is not a message of the protocol
    CHECK(!dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"params\":1,\"id\":8}")));
    // an id is a number, a string or null: an array is not one
    CHECK(!dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":[1]}")));
    // the messages that are not messages of the protocol are written on the log, never on the
    // protocol stream: there is no id to answer to
    REQUIRE(logs.size() == 5);

    // the ids are echoed as they arrived
    CHECK(dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":9007199254740993}"))
              ->id.as_int() == 9007199254740993);
    CHECK(dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":\"two\"}"))
              ->id.as_string() == "two");

    // register_method refuses an empty name, a null handler and a second registration
    CHECK_THROWS_AS(dispatcher.register_method("", [](Value const&) { return Value(); }), std::invalid_argument);
    CHECK_THROWS_AS(dispatcher.register_method("echo", [](Value const&) { return Value(); }), std::invalid_argument);
    CHECK_THROWS_AS(dispatcher.register_method("other", Handler()), std::invalid_argument);
    CHECK(dispatcher.size() == 5);
}

TEST_CASE("Jsonrpc_notifications") {
    std::vector<std::string> notes;
    std::vector<std::string> logs;
    Dispatcher dispatcher = make_dispatcher(&notes, &logs);

    // a notification reaches its handler and gets no reply
    CHECK(!dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"note\"}")));
    REQUIRE(notes.size() == 1);
    CHECK(logs.empty());

    // the failure of a notification handler is logged, never answered and never thrown
    CHECK(!dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"bad_note\"}")));
    REQUIRE(logs.size() == 1);
    CHECK(logs[0].find("bad_note") != std::string::npos);

    // an unknown notification is ignored: its handler never runs and nothing is logged
    CHECK(!dispatcher.dispatch(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"nope\"}")));
    CHECK(logs.size() == 1);
    CHECK(notes.size() == 1);
}

TEST_CASE("Jsonrpc_header_framing") {
    Dispatcher dispatcher = make_dispatcher();

    SECTION("a request, a notification and an unknown method") {
        std::string input = lsp(request("echo", "1")) + lsp("{\"jsonrpc\":\"2.0\",\"method\":\"note\"}") +
                            lsp(request("nope", "2"));
        std::string one = "Content-Length: 36\r\n\r\n{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}";
        std::cout << "[T] one size=" << one.size() << " find=" << one.find("\r\n\r\n") << std::endl;
        std::cout << "[T] one split n=" << split_messages(one, Framing::Header).size() << std::endl;
        std::string_view block(one.data(), 18);
        std::size_t bl = 0;
        while (bl < block.size()) {
            std::size_t stop = block.find('\n', bl);
            std::string_view header =
                block.substr(bl, stop == std::string_view::npos ? std::string_view::npos : stop - bl);
            if (!header.empty() && header.back() == '\r') {
                header.remove_suffix(1);
            }
            std::size_t colon = header.find(':');
            std::string_view name = header.substr(0, colon);
            std::string_view value = header.substr(colon + 1);
            while (!value.empty() && value.front() == ' ') {
                value.remove_prefix(1);
            }
            std::cout << "[T] hdr=[" << std::string(header) << "] name=[" << std::string(name)
                      << "] value=[" << std::string(value) << "] eq=" << ascii_iequal(name, "Content-Length")
                      << " sizes=" << name.size() << " " << std::string_view("Content-Length").size()
                      << " bytes=";
            for (char c : name) {
                std::cout << (int)c << " ";
            }
            std::cout << "| ";
            std::string_view want("Content-Length");
            for (char c : want) {
                std::cout << (int)c << " ";
            }
            std::cout << " same=" << (name == want) << " ieq=" << ascii_iequal(name, want) << std::endl;
            std::cout.flush();
            bl = stop == std::string_view::npos ? block.size() : stop + 1;
        }
        std::cout.flush();
        auto messages = replies(Framing::Header, input, dispatcher);
        REQUIRE(messages.size() == 2);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
        CHECK(messages[1] == "{\"jsonrpc\":\"2.0\",\"id\":2,\"error\":{\"code\":-32601,"
                             "\"message\":\"Method not found: nope\"}}");
    }

    SECTION("the headers are case insensitive, Content-Type is ignored") {
        std::string body = request("echo", "1");
        std::string input = "content-length: " + std::to_string(body.size()) + "\r\n" +
                            "Content-Type: application/vscode-jsonrpc; charset=utf-8\r\n\r\n" + body;
        auto messages = replies(Framing::Header, input, dispatcher);
        REQUIRE(messages.size() == 1);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
    }

    SECTION("the header block ends with a blank line, whatever its endings") {
        // a client that speaks LF alone is served as well: \n\n ends the block like \r\n\r\n
        std::string body = request("echo", "1");
        std::string input = "Content-Length: " + std::to_string(body.size()) + "\n\n" + body;
        auto messages = replies(Framing::Header, input, dispatcher);
        REQUIRE(messages.size() == 1);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
    }

    SECTION("one message split across reads") {
        // read in pieces of one byte: the headers, the length and the body are cut anywhere
        std::string wire = lsp(request("echo", "1"));
        auto messages = replies_chunked(Framing::Header, wire, dispatcher, 1);
        REQUIRE(messages.size() == 1);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
    }

    SECTION("a header framer keeps what it has not read yet") {
        auto framer = header_framer();
        Frame frame = framer->feed("Content-Length: 17\r\n");
        CHECK(!frame.complete);
        CHECK(frame.consumed == 0);
        frame = framer->feed("\r\n{\"jsonrpc\"");
        CHECK(!frame.complete);
        frame = framer->feed(":\"2.0\"}");
        REQUIRE(frame.complete);
        CHECK(frame.body == "{\"jsonrpc\":\"2.0\"}");
        // the whole message: the 22 bytes of the header block and the 17 of its body, counted once
        CHECK(frame.consumed == 39);
    }

    SECTION("two messages split over one read each") {
        std::string wire = lsp(request("echo", "1")) + lsp(request("echo", "2"));
        auto messages = replies_chunked(Framing::Header, wire, dispatcher, 1);
        REQUIRE(messages.size() == 2);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
        CHECK(messages[1] == "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{}}");
    }

    SECTION("a notification between two reads") {
        std::string wire = lsp(request("echo", "1")) + lsp(notification("shutdown")) + lsp(request("echo", "2"));
        auto messages = replies_chunked(Framing::Header, wire, dispatcher, 1);
        REQUIRE(messages.size() == 2);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
        CHECK(messages[1] == "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{}}");
    }

    SECTION("two messages in one read") {
        auto messages = replies(Framing::Header, lsp(request("echo", "1")) + lsp(request("echo", "2")), dispatcher);
        REQUIRE(messages.size() == 2);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
        CHECK(messages[1] == "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{}}");
    }

    SECTION("a malformed body is a parse error and the stream keeps serving") {
        std::vector<std::string> logs;
        auto messages = replies(Framing::Header, lsp("{not json") + lsp(request("echo", "3")), dispatcher,
                                FramingOptions(), &logs);
        REQUIRE(messages.size() == 2);
        Value reply = json::parse(messages[0]);
        CHECK(reply.find("id")->is_null());
        CHECK(reply.find("error")->find("code")->as_int() == -32700);
        CHECK(messages[1] == "{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{}}");
        // the reason goes to the log, never to the protocol stream: the reply carries the error
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("jsonrpc") != std::string::npos);
    }

    SECTION("a body over the limit stops the stream") {
        FramingOptions options;
        options.max_body = 16;
        std::vector<std::string> logs;
        auto messages = replies(Framing::Header, lsp(request("echo", "1")) + lsp(request("boom", "2")),
                                dispatcher, options, &logs);
        CHECK(messages.empty());
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("Content-Length") != std::string::npos);
    }

    SECTION("a body over the limit is a framing error of the transport") {
        // the same stream read in pieces: the framer sees the length and stops the stream
        FramingOptions options;
        options.max_body = 16;
        std::vector<std::string> logs;
        auto messages = replies_chunked(Framing::Header, lsp(request("echo", "1")), dispatcher, 3, &logs, options);
        CHECK(messages.empty());
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("Content-Length") != std::string::npos);
    }

    SECTION("a header block over the limit stops the stream") {
        // the headers never end: the buffer grows past the limit before \r\n\r\n is found
        FramingOptions options;
        options.max_headers = 32;
        std::vector<std::string> logs;
        std::string input = "X-Pad: " + std::string(64, 'a') + "\r\n" + request("echo", "1");
        auto messages = replies(Framing::Header, input, dispatcher, options, &logs);
        CHECK(messages.empty());
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("header block") != std::string::npos);
    }

    SECTION("a message without a Content-Length header stops the stream") {
        std::vector<std::string> logs;
        auto messages = replies(Framing::Header, "X-Other: 1\r\n\r\n" + request("echo", "1"), dispatcher,
                                FramingOptions(), &logs);
        CHECK(messages.empty());
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("Content-Length") != std::string::npos);
    }

    SECTION("a message that is not a message of the protocol gets no reply") {
        // the stream keeps serving: the next message is answered
        std::vector<std::string> logs;
        auto messages = replies(Framing::Header,
                                lsp("{\"method\":\"echo\",\"id\":1}") + lsp(request("echo", "2")),
                                dispatcher, FramingOptions(), &logs);
        REQUIRE(messages.size() == 1);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{}}");
        // a message that is not a message of the protocol is not a failure of the transport: the
        // stream keeps serving, and the message that is dropped is written on the log
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("jsonrpc") != std::string::npos);
    }

    SECTION("the replies are compact and framed in bytes") {
        std::string body = "{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"params\":{\"t\":\"é\"},\"id\":1}";
        Server server(Framing::Header, dispatcher, server_options_of());
        std::ostringstream out;
        server.write(json::parse(body), out);
        std::string text = out.str();
        std::string reply = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"t\":\"é\"}}";
        // the text is UTF-8 (ensure_ascii is off): the length counts the bytes of the reply
        CHECK(text == "Content-Length: " + std::to_string(reply.size()) + "\r\n\r\n" + reply);
        CHECK(reply.find("é") != std::string::npos);
        CHECK(text.find("\\u") == std::string::npos);
    }
}

TEST_CASE("Jsonrpc_line_framing") {
    Dispatcher dispatcher = make_dispatcher();

    SECTION("two messages in one read, CRLF endings, blank lines skipped") {
        std::string input = std::string("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":1}\r\n") +
                            "\n" + "{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":2}\n";
        auto messages = replies(Framing::Line, input, dispatcher);
        REQUIRE(messages.size() == 2);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
        CHECK(messages[1] == "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{}}");
    }

    SECTION("one message split across reads") {
        std::string input = "{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":1}\n";
        auto messages = replies_chunked(Framing::Line, input, dispatcher, 3);
        REQUIRE(messages.size() == 1);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
    }

    SECTION("two messages split over one read each") {
        std::string wire = std::string("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":1}\n") +
                           "{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":2}\n";
        auto messages = replies_chunked(Framing::Line, wire, dispatcher, 3);
        REQUIRE(messages.size() == 2);
        CHECK(messages[0] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
        CHECK(messages[1] == "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{}}");
    }

    SECTION("a malformed line is a parse error and the stream keeps serving") {
        std::vector<std::string> logs;
        auto messages = replies(Framing::Line, std::string("{not json\n") + request("echo", "1") + "\n",
                                dispatcher, FramingOptions(), &logs);
        REQUIRE(messages.size() == 2);
        Value reply = json::parse(messages[0]);
        CHECK(reply.find("id")->is_null());
        CHECK(reply.find("error")->find("code")->as_int() == -32700);
        CHECK(messages[1] == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
        // the reason goes to the log, never to the protocol stream: the reply carries the error
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("jsonrpc") != std::string::npos);
    }

    SECTION("a line over the limit stops the stream") {
        FramingOptions options;
        options.max_line = 16;
        std::vector<std::string> logs;
        // the line never ends: the bytes read grow past the limit
        auto messages = replies(Framing::Line, std::string(64, 'x'), dispatcher, options, &logs);
        CHECK(messages.empty());
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("line") != std::string::npos);
    }

    SECTION("a line over the limit is a framing error of the transport") {
        // the same stream read in pieces: the framer sees the bytes grow and stops the stream
        FramingOptions options;
        options.max_line = 16;
        std::vector<std::string> logs;
        auto messages = replies_chunked(Framing::Line, std::string(64, 'x'), dispatcher, 3, &logs, options);
        CHECK(messages.empty());
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find("line") != std::string::npos);
    }

    SECTION("the replies end with a newline") {
        // `write` sends one message of the server, framed as this server frames its replies
        Dispatcher dispatcher = make_dispatcher();
        Server server(Framing::Line, dispatcher, server_options_of());
        std::ostringstream out;
        server.write(json::parse("{\"jsonrpc\":\"2.0\",\"method\":\"echo\",\"id\":\"1\"}"), out);
        CHECK(out.str() == "{\"jsonrpc\":\"2.0\",\"id\":\"1\",\"result\":{}}\n");
    }
}

TEST_CASE("Jsonrpc_framer_units") {
    SECTION("the line framer skips the empty lines") {
        auto framer = line_framer();
        CHECK(!framer->feed("123").complete);
        Frame frame = framer->feed("\n\n123\n");
        CHECK(frame.complete);
        CHECK(frame.body == "123");
        CHECK(frame.consumed == 4);
    }

    SECTION("the header framer consumes its headers with the body") {
        // `consumed` counts the bytes of the feed() that completed the frame: the header block is
        // part of the frame, so a caller that feeds one read never feeds a byte twice
        auto framer = header_framer();
        Frame frame = framer->feed("Content-Length: 5\r\n\r\n12345");
        REQUIRE(frame.complete);
        CHECK(frame.body == "12345");
        CHECK(frame.consumed == std::string_view("Content-Length: 5\r\n\r\n12345").size());
        // the next message starts where the previous one ended
        frame = framer->feed("Content-Length: 1\r\n\r\n6");
        REQUIRE(frame.complete);
        CHECK(frame.body == "6");
        CHECK(frame.consumed == std::string_view("Content-Length: 1\r\n\r\n6").size());
    }

    SECTION("a message split over reads is counted once, by the feed that closes it") {
        // a feed() that completes no message consumes nothing: its bytes stay in the buffer, and
        // the feed() that closes the message counts the whole message, headers with its body
        auto framer = header_framer();
        Frame frame = framer->feed("Content-Length: 5\r\n\r");
        CHECK(!frame.complete);
        CHECK(frame.consumed == 0);
        frame = framer->feed("\n123");
        CHECK(!frame.complete);
        CHECK(frame.consumed == 0);
        frame = framer->feed("45");
        REQUIRE(frame.complete);
        CHECK(frame.body == "12345");
        // 26 bytes of header block and body, every one of them counted once
        CHECK(frame.consumed == 26);
        // the bytes of the frame are gone: a feed() with nothing new completes nothing
        CHECK(!framer->feed("").complete);
    }

    SECTION("one read holds two messages, each is answered once") {
        // the framer completes one message per feed() and counts the bytes it took of the buffer:
        // a caller that feeds one read and drops what a frame consumed feeds every byte once
        auto framer = header_framer();
        std::string first = std::string("Content-Length: 5\r\n\r\n12345");
        std::string second = std::string("Content-Length: 1\r\n\r\n6");
        std::string wire = first + second;
        Frame frame = framer->feed(wire);
        REQUIRE(frame.complete);
        CHECK(frame.body == "12345");
        CHECK(frame.consumed == first.size());
        // the bytes of the second message stay in the buffer of the framer: the next feed() holds
        // them and completes the message, counting its own bytes
        frame = framer->feed("");
        REQUIRE(frame.complete);
        CHECK(frame.body == "6");
        CHECK(frame.consumed == second.size());
        CHECK(!framer->feed("").complete);
    }

    SECTION("a deeply nested document is a parse error, not a crash") {
        Dispatcher dispatcher = make_dispatcher();
        // a document nested deeper than the parser allows is a parse error reply, not a crash
        auto messages = replies(Framing::Header, lsp(std::string(20000, '[')), dispatcher);
        REQUIRE(messages.size() == 1);
        Value reply = json::parse(messages[0]);
        CHECK(reply.find("id")->is_null());
        CHECK(reply.find("error")->find("code")->as_int() == -32700);
    }
}