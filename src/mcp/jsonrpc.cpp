#include "mcp/jsonrpc.h"

namespace lython {
namespace mcp {

bool read_message(std::istream& in, std::string& line) {
    line.clear();

    char c;
    while (in.get(c)) {
        if (c == '\n') {
            // an empty line carries no document: the next line is the next message
            if (line.empty()) {
                continue;
            }
            // a trailing \r of a CRLF line is not part of the document
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            return true;
        }
        if (line.size() >= max_message_size) {
            // the guard: drop the rest of the line so the next message is still framed, the
            // caller answers with an InvalidRequest
            std::string junk;
            std::getline(in, junk);
            return false;
        }
        line.push_back(c);
    }
    // the end of the input: the last line without a newline is a message of its own
    return !line.empty();
}

void write_message(std::ostream& out, json::Value const& message) {
    // the compact layout: one line, no space around the separators (the framing of a message)
    out << json::dump(message, json::Format::compact()) << "\n";
    out.flush();
}

namespace {

// {"code": <code>, "message": <text>}
json::Value error_object(int code, std::string message) {
    json::Object error;
    error.emplace_back("code", json::Value(int64_t(code)));
    error.emplace_back("message", std::move(message));
    return json::Value(std::move(error));
}

// the error response of a request that could not be read as one
json::Value error_response(json::Value const& id, int code, std::string message) {
    json::Object response;
    response.emplace_back("jsonrpc", "2.0");
    response.emplace_back("id", id);
    response.emplace_back("error", error_object(code, std::move(message)));
    return json::Value(std::move(response));
}

json::Value result_response(json::Value const& id, json::Value result) {
    json::Object response;
    response.emplace_back("jsonrpc", "2.0");
    response.emplace_back("id", id);
    response.emplace_back("result", std::move(result));
    return json::Value(std::move(response));
}

}  // namespace

json::Value dispatch(json::Value const& message, Handler const& call) {
    if (!message.is_object()) {
        return error_response(json::Value(), InvalidRequest, "Invalid request");
    }

    json::Value const* method = message.find("method");
    if (method == nullptr || !method->is_string()) {
        return error_response(json::Value(), InvalidRequest, "Invalid request");
    }

    json::Value const* id     = message.find("id");
    json::Value const* params = message.find("params");

    Request request;
    request.id     = id != nullptr ? *id : json::Value();
    request.has_id = id != nullptr;
    request.method = method->as_string();
    request.params = params != nullptr ? *params : json::Value();

    // a notification is never answered (notifications/initialized, notifications/cancelled)
    if (request.notification()) {
        return json::Value();
    }

    if (request.method == "ping") {
        return result_response(request.id, json::Value(json::Object()));
    }

    try {
        return result_response(request.id, call(request));
    } catch (HandlerError const& e) {
        return error_response(request.id, e.code, e.what());
    } catch (std::exception const& e) {
        return error_response(request.id, InternalError, e.what());
    } catch (...) {
        return error_response(request.id, InternalError, "Internal error");
    }
}

}  // namespace mcp
}  // namespace lython