//
// The MCP transport (src/mcp/jsonrpc.h): the framing of a message (one line) and the rules of
// `dispatch`. It does not use libtest's case loader (that one runs python case files): the
// documents are built here as `json::Value` and compared as text.
//
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "json/json.h"
#include "mcp/jsonrpc.h"

using namespace lython;
using namespace lython::mcp;

namespace {

// the same document, parsed: a comparison that does not depend on the order of the members
json::Value doc(std::string const& text) {
    return json::parse(text);
}

// the framed text of a response, for the tests that read it back
std::string round_trip(json::Value const& message) {
    std::stringstream out;
    write_message(out, message);
    return out.str();
}

// the lines of a framed output, one document per line
std::vector<std::string> split_lines(std::string const& text) {
    std::vector<std::string> lines;
    std::stringstream        in(text);
    std::string              line;
    while (read_message(in, line)) {
        lines.push_back(line);
    }
    return lines;
}

}  // namespace

TEST_CASE("MCP framing") {
    SECTION("a message is one line, flushed") {
        std::stringstream out;
        write_message(out, doc("{\"a\": 1}"));

        std::string text = out.str();
        REQUIRE(text == "{\"a\":1}\n");
        REQUIRE(json::parse(text) == doc("{\"a\": 1}"));
    }

    SECTION("the dump is the compact one, never indented") {
        std::stringstream out;
        write_message(out, doc("{\"a\": [1, 2], \"b\": {\"c\": \"d\"}}"));
        REQUIRE(out.str() == "{\"a\":[1,2],\"b\":{\"c\":\"d\"}}\n");
    }

    SECTION("a request in, one line out, no trailing junk") {
        std::stringstream in("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}\n");
        std::stringstream out;

        std::string line;
        std::size_t lines = 0;
        while (read_message(in, line)) {
            lines++;
            write_message(out, dispatch(doc(line), [](Request const&) { return json::Value(); }));
        }
        REQUIRE(lines == 1);

        std::string text = out.str();
        REQUIRE(text == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}\n");
        REQUIRE(json::parse(text) == doc("{\"jsonrpc\": \"2.0\", \"id\": 1, \"result\": {}}"));
    }

    SECTION("a line without its newline at the end of the input is a message") {
        std::stringstream in("{\"id\": 1}");
        std::string   line;
        REQUIRE(read_message(in, line));
        REQUIRE(line == "{\"id\": 1}");
        REQUIRE_FALSE(read_message(in, line));
    }

    SECTION("an empty line is not a message") {
        std::stringstream in("\n\n");
        std::string       line;
        REQUIRE_FALSE(read_message(in, line));
    }

    SECTION("a CRLF line keeps no carriage return") {
        std::stringstream in("{\"id\": 1}\r\n");
        std::string       line;
        REQUIRE(read_message(in, line));
        REQUIRE(line == "{\"id\": 1}");
    }

    SECTION("a line longer than the cap fails, the next message is still framed") {
        std::string huge(max_message_size + 1000, 'x');
        std::stringstream in("{\"id\": 1}\n" + huge + "\n{\"id\": 2}\n");

        std::string line;
        REQUIRE(read_message(in, line));
        REQUIRE(line == "{\"id\": 1}");

        // the over long line: false (the caller answers an InvalidRequest), and the stream is
        // left on the next message
        REQUIRE_FALSE(read_message(in, line));
        REQUIRE(read_message(in, line));
        REQUIRE(line == "{\"id\": 2}");
    }

    SECTION("read_line tells an over long line from the end of the input") {
        std::string huge(max_message_size + 1000, 'x');
        std::stringstream in("{\"id\": 1}\n" + huge + "\n{\"id\": 2}\n");

        std::string line;
        REQUIRE(read_line(in, line) == ReadResult::Message);
        REQUIRE(line == "{\"id\": 1}");

        // the guard is not a policy: the over long line does not end the input
        REQUIRE(read_line(in, line) == ReadResult::TooLong);
        REQUIRE(read_line(in, line) == ReadResult::Message);
        REQUIRE(line == "{\"id\": 2}");
        REQUIRE(read_line(in, line) == ReadResult::Eof);
    }

    SECTION("the end of the input ends the loop") {
        std::stringstream in;
        std::string       line;
        REQUIRE_FALSE(read_message(in, line));
    }
}

TEST_CASE("MCP dispatch") {
    // a handler that answers every known method with its name, throws a HandlerError for an
    // unknown one (a MethodNotFound), an InvalidParams for "bad" and an InternalError for "boom"
    auto handler = [](Request const& request) -> json::Value {
        if (request.method == "bad") {
            throw HandlerError(InvalidParams, "Invalid params");
        }
        if (request.method == "boom") {
            throw std::runtime_error("boom");
        }
        if (request.method != "known" && request.method != "initialize" && request.method != "tools/list") {
            throw HandlerError(MethodNotFound, "Method not found: " + request.method);
        }
        return doc("{\"method\": \"" + request.method + "\"}");
    };

    SECTION("a request gets a response, a notification gets none") {
        json::Value response = dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": 7, \"method\": \"known\"}"), handler);
        REQUIRE_FALSE(response.is_null());
        REQUIRE(*response.find("id") == doc("7"));
        REQUIRE(*response.find("result") == doc("{\"method\": \"known\"}"));

        json::Value notification = dispatch(doc("{\"jsonrpc\": \"2.0\", \"method\": \"known\"}"), handler);
        REQUIRE(notification.is_null());
    }

    SECTION("an id of null is an id: the request is answered") {
        // {"id": null, "method": ...} is a request of JSON-RPC 2.0, not a notification: it gets
        // a response whose id is present and null
        json::Value response = dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": null, \"method\": \"known\"}"), handler);
        REQUIRE_FALSE(response.is_null());
        REQUIRE(response.find("id") != nullptr);
        REQUIRE(response.find("id")->is_null());
        REQUIRE(*response.find("result") == doc("{\"method\": \"known\"}"));

        // an error of a request without an id keeps the null id
        json::Value error = dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": null, \"method\": \"nope\"}"), handler);
        REQUIRE_FALSE(error.is_null());
        REQUIRE(error.find("id") != nullptr);
        REQUIRE(error.find("id")->is_null());
        REQUIRE(*error.find("error") == doc("{\"code\": -32601, \"message\": \"Method not found: nope\"}"));
    }

    SECTION("the notifications the protocol sends are dropped silently") {
        for (std::string const& method: {"notifications/initialized", "notifications/cancelled"}) {
            json::Value response = dispatch(doc(std::string("{\"jsonrpc\": \"2.0\", \"method\": \"") + method
                                                             + "\"}"),
                                            handler);
            REQUIRE(response.is_null());
        }
    }

    SECTION("initialize, tools/list and ping") {
        // initialize: the version the client asked for
        json::Value init = dispatch(
            doc("{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"initialize\", "
                "\"params\": {\"protocolVersion\": \"2025-03-26\"}}"),
            handler);
        REQUIRE(*init.find("result") == doc("{\"method\": \"initialize\"}"));

        // tools/list: an empty table
        json::Value list = dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": 2, \"method\": \"tools/list\"}"), handler);
        REQUIRE(*list.find("result") == doc("{\"method\": \"tools/list\"}"));

        // ping: an empty object, the handler is not called
        bool called = false;
        json::Value ping = dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": 3, \"method\": \"ping\"}"),
                                    [&](Request const&) -> json::Value {
                                        called = true;
                                        return json::Value();
                                    });
        REQUIRE_FALSE(called);
        REQUIRE(ping.find("result") != nullptr);
        REQUIRE(*ping.find("result") == doc("{}"));
    }

    SECTION("an unknown method on a request is a MethodNotFound") {
        // the handler answers a method it does not know with a HandlerError of its own
        json::Value response = dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"nope\"}"), handler);
        REQUIRE(*response.find("error") == doc("{\"code\": -32601, \"message\": \"Method not found: nope\"}"));
    }

    SECTION("a handler that throws a HandlerError keeps its code") {
        json::Value response = dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"bad\"}"), handler);
        REQUIRE(*response.find("error") == doc("{\"code\": -32602, \"message\": \"Invalid params\"}"));
    }

    SECTION("a document that is not an object, or without a method, is an InvalidRequest") {
        for (std::string const& text: {"42", "\"text\"", "[1, 2]", "null", "{\"id\": 1}",
                                       "{\"id\": 1, \"method\": 3}"}) {
            json::Value response = dispatch(doc(text), handler);
            REQUIRE_FALSE(response.is_null());
            REQUIRE(response.find("id") != nullptr);
            REQUIRE(response.find("id")->is_null());
            REQUIRE(*response.find("error") == doc("{\"code\": -32600, \"message\": \"Invalid request\"}"));
        }
    }

    SECTION("a handler that throws is an InternalError, not a crash") {
        json::Value response = dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"boom\"}"), handler);
        REQUIRE(*response.find("error") == doc("{\"code\": -32603, \"message\": \"boom\"}"));
    }

    SECTION("a handler that throws on a notification is dropped") {
        json::Value response = dispatch(doc("{\"jsonrpc\": \"2.0\", \"method\": \"boom\"}"), handler);
        REQUIRE(response.is_null());
    }

    SECTION("a malformed line is a ParseError") {
        // the caller parses the line, so the -32700 is its own: what dispatch sees of a broken
        // document is the empty document json::Value() would give, an InvalidRequest
        std::string line = "{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": ";
        REQUIRE_THROWS_AS(json::parse(line), json::ParseError);

        json::Value response = dispatch(doc("null"), handler);
        REQUIRE(response.find("id") != nullptr);
        REQUIRE(response.find("id")->is_null());
        REQUIRE(*response.find("error") == doc("{\"code\": -32600, \"message\": \"Invalid request\"}"));
    }

    SECTION("the params of a request reach the handler") {
        std::string seen;
        dispatch(doc("{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"tools/call\", "
                     "\"params\": {\"name\": \"outline\"}}"),
                 [&](Request const& request) -> json::Value {
                     seen = request.params.find("name")->as_string();
                     return json::Value();
                 });
        REQUIRE(seen == "outline");
    }
}

TEST_CASE("MCP serve") {
    // the loop of the server: read a line, parse it, answer it. The handler answers `known` with
    // its name and `tools/list` with an empty table, and throws a MethodNotFound for any other
    // method (an InternalError for `boom`).
    auto handler = [](Request const& request) -> json::Value {
        if (request.method == "boom") {
            throw std::runtime_error("boom");
        }
        if (request.method == "tools/list") {
            json::Object result;
            result.emplace_back("tools", json::Array());
            return json::Value(std::move(result));
        }
        if (request.method != "known") {
            throw HandlerError(MethodNotFound, "Method not found: " + request.method);
        }
        return doc("{\"method\": \"" + request.method + "\"}");
    };

    SECTION("a request in, one line out, no trailing junk") {
        std::stringstream in("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"known\"}\n");
        std::stringstream out;

        REQUIRE(serve(in, out, handler) == 0);
        REQUIRE(out.str() == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"method\":\"known\"}}\n");
    }

    SECTION("the end of the input ends the loop with status 0") {
        std::stringstream in;
        std::stringstream out;
        REQUIRE(serve(in, out, handler) == 0);
        REQUIRE(out.str().empty());

        // the last line without its newline is a message of its own
        std::stringstream last("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"known\"}");
        std::stringstream out2;
        REQUIRE(serve(last, out2, handler) == 0);
        REQUIRE(out2.str() == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"method\":\"known\"}}\n");
    }

    SECTION("a malformed line is a ParseError and the loop goes on") {
        std::stringstream in("not json\n{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"known\"}\n");
        std::stringstream out;
        REQUIRE(serve(in, out, handler) == 0);

        std::vector<std::string> lines = split_lines(out.str());
        REQUIRE(lines.size() == 2);
        REQUIRE(doc(lines[0]) == doc("{\"jsonrpc\":\"2.0\",\"id\":null,"
                                     "\"error\":{\"code\":-32700,\"message\":\"Parse error\"}}"));
        REQUIRE(doc(lines[1]) == doc("{\"jsonrpc\":\"2.0\",\"id\":2,"
                                     "\"result\":{\"method\":\"known\"}}"));
    }

    SECTION("a line over the cap is an InvalidRequest, not the end of the server") {
        std::string huge(max_message_size + 1000, 'x');
        std::stringstream in("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"known\"}\n"
                             + huge + "\n"
                             + "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}\n");
        std::stringstream out;
        REQUIRE(serve(in, out, handler) == 0);

        std::vector<std::string> lines = split_lines(out.str());
        REQUIRE(lines.size() == 3);
        REQUIRE(doc(lines[0]) == doc("{\"jsonrpc\":\"2.0\",\"id\":1,"
                                     "\"result\":{\"method\":\"known\"}}"));
        REQUIRE(doc(lines[1]) == doc("{\"jsonrpc\":\"2.0\",\"id\":null,"
                                     "\"error\":{\"code\":-32600,\"message\":\"Request too large\"}}"));
        REQUIRE(doc(lines[2]) == doc("{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[]}}"));
    }

    SECTION("a notification produces no output") {
        std::stringstream in("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n"
                             "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"known\"}\n");
        std::stringstream out;
        REQUIRE(serve(in, out, handler) == 0);
        REQUIRE(out.str() == "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"method\":\"known\"}}\n");
    }

    SECTION("a handler that throws is an InternalError, not a crash") {
        std::stringstream in("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"boom\"}\n"
                             "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}\n");
        std::stringstream out;
        REQUIRE(serve(in, out, handler) == 0);

        std::vector<std::string> lines = split_lines(out.str());
        REQUIRE(lines.size() == 2);
        REQUIRE(doc(lines[0]) == doc("{\"jsonrpc\":\"2.0\",\"id\":1,"
                                     "\"error\":{\"code\":-32603,\"message\":\"boom\"}}"));
        REQUIRE(doc(lines[1]) == doc("{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[]}}"));
    }
}