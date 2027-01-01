// the registry of the feature names (src/lython_features.h)
#include "lython_features.h"

#include "pyproject.h"
#include "os/files.h"
#include "utilities/strings.h"

#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

namespace lython {

// whether a code / a path is already in the list of the options (Array has no `contains`)
template <typename T>
static bool in_list(Array<T> const& list, String const& value) {
    for (T const& item: list) {
        if (item == value) {
            return true;
        }
    }
    return false;
}

namespace {

// the text of a file, empty when it cannot be read
String read_text(String const& path) {
    std::string code;
    if (files::read_file(path.c_str(), code) != 0) {
        return String();
    }
    return String(code.c_str(), code.size());
}

// strip the spaces and tabs of both ends
String trim(String const& text) {
    std::size_t begin = 0;
    std::size_t end   = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t')) {
        begin += 1;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) {
        end -= 1;
    }
    return text.substr(begin, end - begin);
}

// the elements of `[a, b, 'c']`, the quotes taken off
Array<String> list_items(String const& text) {
    Array<String> items;
    std::size_t   at = 0;
    while (at < text.size()) {
        char c = text[at];
        if (c == ' ' || c == '\t' || c == ',') {
            at += 1;
            continue;
        }
        if (c != '"' && c != '\'') {
            at += 1;
            continue;
        }
        char quote = c;
        at += 1;
        std::size_t begin = at;
        while (at < text.size() && text[at] != quote) {
            at += 1;
        }
        items.push_back(text.substr(begin, at - begin));
        at += 1;
    }
    return items;
}

// the line is the key of the table (`key = ...`): the rest of the line, `found` false otherwise
String table_rest(String const& line, String const& key, bool& found) {
    found = false;
    // the key of the line, then the `=` of it: `key = value`, `key=value`
    if (line.size() <= key.size() || line.compare(0, key.size(), key) != 0) {
        return String();
    }
    std::size_t at = key.size();
    while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) {
        at += 1;
    }
    if (at >= line.size() || line[at] != '=') {
        return String();
    }
    found = true;
    return trim(line.substr(at + 1));
}

// `key = "value"` or `key = value`: the value, quotes taken off
String table_value(String const& rest) {
    if (rest.size() >= 2 && (rest[0] == '"' || rest[0] == '\'') && rest[rest.size() - 1] == rest[0]) {
        return rest.substr(1, rest.size() - 2);
    }
    // an unquoted value: a boolean or a number, kept as written
    return rest;
}

// `key = ["a", "b"]`: the elements, `found` false when the value is not a list
Array<String> table_list(String const& rest, bool& found) {
    found = !rest.empty() && rest[0] == '[';
    return found ? list_items(rest) : Array<String>();
}

}  // namespace

PyProjectOptions parse_pyproject(String const& path, String const& text) {
    PyProjectOptions options;
    options.path = path;

    // the `[tool.lython]` table: the lines up to the next table (`[`) are its keys. A document
    // with no such table has no options (found stays false)
    bool in_table = false;
    std::size_t at = 0;
    while (at <= text.size()) {
        std::size_t const end = text.find('\n', at);
        String line = end == String::npos ? text.substr(at) : text.substr(at, end - at);
        String const body = trim(line);
        if (!body.empty() && body[0] == '[') {
            in_table      = body == "[tool.lython]";
            options.found = options.found || in_table;
        } else if (in_table && !body.empty() && body[0] != '#') {
            bool   found = false;
            String rest  = table_rest(body, "mode", found);
            if (found) {
                Mode mode;
                if (mode_by_name(table_value(rest), mode)) {
                    options.mode     = mode;
                    options.has_mode = true;
                }
            }
            rest = table_rest(body, "features", found);
            if (found) {
                options.features = table_list(rest, found);
            }
            rest = table_rest(body, "enable", found);
            if (found) {
                options.enable = table_list(rest, found);
            }
            rest = table_rest(body, "disable", found);
            if (found) {
                options.disable = table_list(rest, found);
            }
            rest = table_rest(body, "python-path", found);
            if (found) {
                options.python_path = table_list(rest, found);
            }
        }
        if (end == String::npos) {
            break;
        }
        at = end + 1;
    }
    return options;
}

PyProjectOptions read_pyproject(String const& path) {
    PyProjectOptions options;
    if (path.empty()) {
        return options;
    }

    // the nearest pyproject.toml wins: the directory of the file, then the parent of it, up to
    // the root of the filesystem. The walk stops at the root: `parent_path` of `/` is `/`, and a
    // loop that walks it never ends
    std::error_code error;
    fs::path        start(path.c_str());
    if (!fs::is_directory(start, error)) {
        error.clear();
        start = start.parent_path();
    }
    if (start.empty()) {
        return options;
    }

    for (fs::path directory = fs::absolute(start, error); !directory.empty();
         directory          = directory.parent_path()) {
        fs::path candidate = directory / "pyproject.toml";
        String   text      = read_text(candidate.generic_string().c_str());
        if (text.empty()) {
            // no pyproject.toml here: the parent of the directory, unless the directory is the
            // root of the filesystem (its parent is itself)
            if (directory.parent_path() == directory) {
                break;
            }
            continue;
        }
        PyProjectOptions found = parse_pyproject(candidate.generic_string().c_str(), text);
        if (found.found) {
            return found;
        }
        if (directory.parent_path() == directory) {
            break;
        }
    }
    return options;
}

void apply_pyproject(PyProjectOptions const& project, AnalysisOptions& options) {
    if (!project.found) {
        return;
    }
    if (project.has_mode) {
        options.mode = project.mode;
    }
    for (String const& name: project.features) {
        options.features.enable(name);
    }
    for (String const& code: project.enable) {
        if (!in_list(options.enabled_codes, code)) {
            options.enabled_codes.push_back(code);
        }
    }
    for (String const& code: project.disable) {
        if (!in_list(options.disabled_codes, code)) {
            options.disabled_codes.push_back(code);
        }
    }
    for (String const& path: project.python_path) {
        if (!in_list(options.import_paths, path)) {
            options.import_paths.push_back(path);
        }
    }
}

AnalysisOptions resolve_analysis_options(String const& path, bool use_pyproject) {
    AnalysisOptions options;
    // the default of the extension: `.py` is python's own, `.ly` (and the code without a file)
    // is lython's
    options.mode = mode_of_path(path);
    // the project of the nearest pyproject.toml
    if (use_pyproject && !path.empty()) {
        apply_pyproject(read_pyproject(path), options);
    }
    // the pragma of the file is read by the parser (Parser::pragma_mode, src/parser/parser.cpp)
    // from the leading comments and from the docstring of the module: it is applied on top of
    // what is here, before the command line
    return options;
}

}  // namespace lython