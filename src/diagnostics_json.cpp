#include "diagnostics_json.h"

namespace lython {

namespace {

// the four location attributes of a range, null when the node has none
json::Value range_json(DiagnosticRange const& range) {
    json::Object members;
    members.emplace_back("lineno", range.lineno > 0 ? json::Value(range.lineno) : json::Value());
    members.emplace_back("col_offset",
                         range.col_offset >= 0 ? json::Value(range.col_offset) : json::Value());
    members.emplace_back("end_lineno",
                         range.end_lineno > 0 ? json::Value(range.end_lineno) : json::Value());
    members.emplace_back("end_col_offset",
                         range.end_col_offset >= 0 ? json::Value(range.end_col_offset)
                                                   : json::Value());
    return json::Value(std::move(members));
}

json::Array related_json(Array<RelatedLocation> const& related) {
    json::Array out;
    for (RelatedLocation const& location: related) {
        json::Object members;
        members.emplace_back(
            "message", json::Value(std::string(location.message.data(), location.message.size())));
        members.emplace_back("range", range_json(location.range));
        out.push_back(json::Value(std::move(members)));
    }
    return out;
}

}  // namespace

json::Value diagnostic_json(Diagnostic const& diagnostic) {
    json::Object members;
    members.emplace_back("code",
                         json::Value(std::string(diagnostic.code.data(), diagnostic.code.size())));
    members.emplace_back("severity", json::Value(severity_name(diagnostic.severity)));
    members.emplace_back(
        "message", json::Value(std::string(diagnostic.message.data(), diagnostic.message.size())));
    members.emplace_back("file",
                         json::Value(std::string(diagnostic.file.data(), diagnostic.file.size())));
    members.emplace_back("range", range_json(diagnostic.range));
    members.emplace_back("related", json::Value(related_json(diagnostic.related)));
    return json::Value(std::move(members));
}

json::Array diagnostics_array(Array<Diagnostic> const& diagnostics) {
    json::Array out;
    for (Diagnostic const& diagnostic: diagnostics) {
        out.push_back(diagnostic_json(diagnostic));
    }
    return out;
}

std::string diagnostics_to_json(Array<Diagnostic> const& diagnostics, json::Format const& format) {
    return json::dump(json::Value(diagnostics_array(diagnostics)), format);
}

}  // namespace lython
