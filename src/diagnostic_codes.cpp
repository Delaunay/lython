#include "diagnostic_codes.h"

#include <unordered_map>

namespace lython {

char const* level_name(Level level) {
    switch (level) {
    case Level::Core: return "core";
    case Level::Type: return "type";
    case Level::LythonOnly: return "lython-only";
    }
    return "core";
}

bool level_allowed(Level level, Mode mode) {
    switch (mode) {
    case Mode::Python: return level == Level::Core;
    case Mode::Gradual: return level == Level::Core || level == Level::Type;
    case Mode::Lython: return true;
    }
    return true;
}

Array<DiagnosticCodeEntry> diagnostic_code_table() {
    Array<DiagnosticCodeEntry> table;
#define TABLE_ENTRY(code, level, what) table.push_back(DiagnosticCodeEntry{String(code), level, what});
    LYTHON_DIAGNOSTIC_CODES(TABLE_ENTRY)
#undef TABLE_ENTRY
    return table;
}

namespace {

// the level of a code, looked up once: the table is built the first time it is asked for
struct CodeTable {
    std::unordered_map<std::string, Level> levels;

    CodeTable() {
        for (DiagnosticCodeEntry const& entry: diagnostic_code_table()) {
            levels[std::string(entry.code.data(), entry.code.size())] = entry.level;
        }
    }
};

CodeTable const& code_table() {
    static CodeTable table;
    return table;
}

}  // namespace

Level diagnostic_level(String const& code) {
    auto found = code_table().levels.find(std::string(code.data(), code.size()));
    // a code the table does not know is core: a diagnostic of a new code is reported by every
    // mode rather than silently dropped
    return found != code_table().levels.end() ? found->second : Level::Core;
}

}  // namespace lython