// the registry of the feature names (src/lython_features.h)
#include "lython_features.h"

#include "cli/mode_options.h"
#include "os/files.h"
#include "parser/parser.h"
#include "pyproject.h"

#include <stdexcept>

namespace lython {

namespace {

// the option `flag` and the token after it, taken out of `argv`
void take_pair(std::vector<std::string>& argv, std::size_t at, std::string const& flag, std::string& value) {
    if (at + 1 >= argv.size()) {
        throw std::invalid_argument(flag + " expects a value");
    }
    value = argv[at + 1];
    argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at),
               argv.begin() + static_cast<std::ptrdiff_t>(at) + 2);
}

// the mode of a name, an unknown name is the error the parser gives an option it cannot parse
Mode mode_of(std::string const& name) {
    Mode mode;
    if (!mode_by_name(String(name.c_str()), mode)) {
        throw std::invalid_argument("--mode expects python, gradual or lython, got '" + name + "'");
    }
    return mode;
}

// the feature of a name, an unknown name is the error the parser gives an option it cannot parse
// (the registry of the names is src/lython_features.h)
void feature_of(ModeOptions& options, std::string const& name) {
    if (feature_index(String(name)) == -1) {
        throw std::invalid_argument("--feature expects one of the features of lython, got '" + name + "'");
    }
    options.features.push_back(name);
}

// the text of a file, empty when it cannot be read
std::string read_source(std::string const& path) {
    std::string code;
    files::read_file(path.c_str(), code);
    return code;
}

}  // namespace

void add_mode_arguments(argparse::ArgumentParser* parser) {
    parser->add_argument("--mode")  //
        .help("how much of the analysis runs: python (what python also reports), gradual (the "
              "type diagnostics too), lython (every diagnostic, the default of a .ly file)")
        .default_value(std::string(""));

    parser->add_argument("--enable-code")  //
        .nargs(argparse::nargs_pattern::any)
        .help("report a diagnostic code whatever the mode is (repeatable)");

    parser->add_argument("--disable-code")  //
        .nargs(argparse::nargs_pattern::any)
        .help("drop a diagnostic code whatever the mode is (repeatable)");

    parser->add_argument("--feature")  //
        .nargs(argparse::nargs_pattern::any)
        .help("the lython extension the file uses (repeatable)");

    parser->add_argument("--python")  //
        .nargs(argparse::nargs_pattern::any)
        .help("a source root the imports are looked up in (repeatable)");

    parser->add_argument("--no-pyproject")  //
        .help("do not read the pyproject.toml of the project")
        .default_value(false)
        .implicit_value(true);
}

ModeOptions read_mode_options(std::vector<std::string>& argv) {
    ModeOptions options;
    // the tokens the command takes: every one of them is erased, so the parser never sees the `=`
    // spellings (`lython lint --mode=python` would otherwise read `python` as the file of the
    // command). The parser is given the argv they were taken out of (cli.cpp), the command reads
    // them off its own copy (Command::argv)
    for (std::size_t at = 0; at < argv.size();) {
        // a copy: `take_pair` erases two elements out of `argv` below, and a reference into it
        // would then name the next option (or an erased element)
        std::string const token = argv[at];
        std::string        value;
        // the subcommand and the tokens before it are not ours: `lython lint --mode=python`
        // starts with `lint`. They are skipped, not taken: the option after a path is still the
        // option of the command
        if (token.empty() || token[0] != '-') {
            at += 1;
            continue;
        }
        if (token == "--no-pyproject") {
            argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
            options.no_pyproject = true;
            continue;
        }
        if (token == "--mode" || token == "--enable-code" || token == "--disable-code" ||
            token == "--feature" || token == "--python") {
            take_pair(argv, at, token, value);
            if (token == "--mode") {
                options.mode     = mode_of(value);
                options.has_mode = true;
            } else if (token == "--enable-code") {
                options.enable.push_back(value);
            } else if (token == "--disable-code") {
                options.disable.push_back(value);
            } else if (token == "--feature") {
                feature_of(options, value);
            } else {
                options.python_paths.push_back(value);
            }
            continue;
        }
        std::size_t const equal = token.find('=');
        if (equal != std::string::npos) {
            value           = token.substr(equal + 1);
            std::string const flag = token.substr(0, equal);
            if (flag == "--mode") {
                argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
                options.mode     = mode_of(value);
                options.has_mode = true;
                continue;
            }
            if (flag == "--enable-code") {
                argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
                options.enable.push_back(value);
                continue;
            }
            if (flag == "--disable-code") {
                argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
                options.disable.push_back(value);
                continue;
            }
            if (flag == "--feature") {
                argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
                feature_of(options, value);
                continue;
            }
            if (flag == "--python") {
                argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
                options.python_paths.push_back(value);
                continue;
            }
        }
        // another option of the command (`--mode-thing`): it is not one of these
        at += 1;
    }
    return options;
}

ModeOptions read_command_mode(std::vector<std::string> const& argv,
                              argparse::ArgumentParser const& args) {
    // a copy: the tokens are erased from the copy, the command's own argv keeps them (cli.cpp)
    std::vector<std::string> options_argv(argv.begin(), argv.end());
    ModeOptions              options;
    options = read_mode_options(options_argv);
    merge_mode_args(args, options);
    return options;
}

void merge_mode_args(const argparse::ArgumentParser& args, ModeOptions& options) {
    if (args.is_used("--mode")) {
        options.mode     = mode_of(args.get<std::string>("--mode"));
        options.has_mode = true;
    }
    if (args.is_used("--enable-code")) {
        for (std::string const& code: args.get<std::vector<std::string>>("--enable-code")) {
            options.enable.push_back(code);
        }
    }
    if (args.is_used("--disable-code")) {
        for (std::string const& code: args.get<std::vector<std::string>>("--disable-code")) {
            options.disable.push_back(code);
        }
    }
    if (args.is_used("--feature")) {
        for (std::string const& name: args.get<std::vector<std::string>>("--feature")) {
            feature_of(options, name);
        }
    }
    if (args.is_used("--python")) {
        for (std::string const& path: args.get<std::vector<std::string>>("--python")) {
            options.python_paths.push_back(path);
        }
    }
    if (args.is_used("--no-pyproject")) {
        options.no_pyproject = args.get<bool>("--no-pyproject");
    }
}

AnalysisOptions resolve_options(String const& path, ModeOptions const& command_line, bool use_pragma,
                               String const& fallback) {
    // the lowest rung of the dial (docs/mode.rst): the mode the command asks for when it names
    // none, otherwise the extension of the file (`.py` is python's own, `.ly` is lython's)
    AnalysisOptions options;
    ::lython::Mode asked;
    if (!fallback.empty() && mode_by_name(fallback, asked)) {
        options.mode = asked;
    } else {
        options.mode = mode_of_path(path);
    }
    // the project of the nearest pyproject.toml
    if (!command_line.no_pyproject && !path.empty()) {
        apply_pyproject(read_pyproject(path), options);
    }
    // the `# lython:` pragma of the file: the commands that parse it read it in
    // Parser::parse_module, the ones that do not (fmt, complexity) read it here
    if (use_pragma && !path.empty()) {
        ::lython::Mode pragma;
        String const source(read_source(std::string(path)));
        if (Parser::pragma_mode(source, pragma)) {
            options.mode = pragma;
        }
    }
    // the command line on top: it wins over the project and over the pragma
    if (command_line.has_mode) {
        options.mode                = command_line.mode;
        options.mode_from_command_line = true;
    }
    for (std::string const& name: command_line.features) {
        options.features.enable(String(name.c_str()));
    }
    for (std::string const& code: command_line.enable) {
        String const text(code.c_str());
        if (!contains(options.enabled_codes, text)) {
            options.enabled_codes.push_back(text);
        }
    }
    for (std::string const& code: command_line.disable) {
        String const text(code.c_str());
        if (!contains(options.disabled_codes, text)) {
            options.disabled_codes.push_back(text);
        }
    }
    for (std::string const& root: command_line.python_paths) {
        String const text(root.c_str());
        if (!contains(options.import_paths, text)) {
            options.import_paths.push_back(text);
        }
    }
    return options;
}

}  // namespace lython