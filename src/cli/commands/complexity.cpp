#include "cli/commands/complexity.h"

#include "ast/complexity.h"
#include "ast/nodes.h"
#include "cli/mode_options.h"
#include "json/json.h"
#include "lexer/lexer.h"
#include "parser/parser.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace lython {

argparse::ArgumentParser* ComplexityCmd::parser() {
    argparse::ArgumentParser* p = new_parser();
    p->add_description("The cyclomatic complexity of every function of the files given");

    p->add_argument("paths")  //
        .remaining()          //
        .help("Files or directories to analyse (every .py and .ly file of a directory)");

    p->add_argument("--min")  //
        .help("show only the functions of complexity N and above")
        .default_value(0)
        .scan<'i', int>();

    p->add_argument("--max")  //
        .help("exit 1 when a function is above this complexity (for CI)")
        .default_value(-1)
        .scan<'i', int>();

    p->add_argument("--json")  //
        .help("one JSON array of objects, one per function, instead of the table")
        .default_value(false)
        .implicit_value(true);

    // the dial (docs/mode.rst): the mode, the features and the code overrides of the files
    add_mode_arguments(p);

    return p;
}

namespace {

// the files of a directory, sorted (.py and .ly only)
Array<fs::path> directory_files(fs::path const& path) {
    Array<fs::path> found;
    for (fs::directory_iterator it(path), end; it != end; ++it) {
        if (!it->is_regular_file()) {
            continue;
        }
        fs::path const& file = it->path();
        if (file.extension() == ".py" || file.extension() == ".ly") {
            found.push_back(file);
        }
    }
    std::sort(found.begin(), found.end());
    return found;
}

// the code of one file, as one String: a lython case file starts with `# > <description>` and
// `# >> code::`, the code of the cases follows. Those lines are not python, the rest is (the
// other comments are python comments and the lexer skips them).
String read_file(fs::path const& path) {
    String        code;
    std::ifstream file(path.generic_string().c_str());
    std::string   line;
    while (std::getline(file, line)) {
        if (line.rfind("# >", 0) == 0 || line.rfind("# >>", 0) == 0) {
            continue;
        }
        code += String(line.c_str());
        code += "\n";
    }
    return code;
}

// the files to analyse: the paths given, the files of the directories given
Array<fs::path> collect(std::vector<std::string> const& paths) {
    Array<fs::path> files;
    for (std::string const& path: paths) {
        fs::path p(path.c_str());
        if (fs::is_regular_file(p)) {
            files.push_back(p);
        } else if (fs::is_directory(p)) {
            Array<fs::path> found = directory_files(p);
            files.insert(files.end(), found.begin(), found.end());
        } else {
            std::cerr << "complexity: " << p << " is not a file or a directory\n";
        }
    }
    return files;
}

// the records of one file, in source order. A file with a syntax error is reported and skipped
// (its AST is half built): `analysed` says whether the file could be read at all, so that the
// caller can fail the run instead of reporting the complexity of nothing
Array<FunctionComplexity> file_complexity(fs::path const& path, bool& analysed,
                                          AnalysisOptions const& options = AnalysisOptions()) {
    String name = path.generic_string().c_str();

    StringBuffer reader(read_file(path));
    Lexer        lex(reader);
    Parser       parser(lex);
    // the dial of the file (docs/mode.rst): the parser carries it and reads the `# lython:`
    // pragma of the file into it
    parser.options = options;
    std::unique_ptr<Module> mod(parser.parse_module());

    if (parser.has_errors()) {
        std::cerr << "complexity: " << path << " has syntax errors\n";
        analysed = false;
        return Array<FunctionComplexity>();
    }

    return function_complexity(mod.get(), name);
}

// one record as a JSON object (the keys are always written, as in diagnostics_json.h)
json::Value record_json(FunctionComplexity const& record) {
    json::Object members;
    members.emplace_back("name", json::Value(std::string(record.name.data(), record.name.size())));
    members.emplace_back("file", json::Value(std::string(record.file.data(), record.file.size())));
    members.emplace_back("lineno", json::Value(record.lineno));
    members.emplace_back("complexity", json::Value(record.complexity));
    members.emplace_back("statements", json::Value(record.statements));
    members.emplace_back("depth", json::Value(record.depth));
    members.emplace_back("rank", json::Value(std::string(1, record.rank)));
    return json::Value(std::move(members));
}

}  // namespace

int ComplexityCmd::main(argparse::ArgumentParser const& args) {
    // argparse gives a remaining argument as a std::vector (as `lython format` does)
    auto paths = args.get<std::vector<std::string>>("paths");
    if (paths.empty()) {
        std::cerr << "complexity: no file given\n";
        return 1;
    }

    int  min  = args.get<int>("--min");
    int  max  = args.get<int>("--max");
    bool json = args.get<bool>("--json");

    // the dial of the command line (cli/mode_options.h): the `=` spellings are read off the
    // command line of the process (Command::argv, cli.cpp), the options argparse parsed are
    // merged into them
    ModeOptions command_line;
    try {
        std::vector<std::string> options_argv(argv.begin(), argv.end());
        command_line = read_mode_options(options_argv);
        merge_mode_args(args, command_line);
    } catch (std::invalid_argument const& error) {
        std::cerr << error.what() << std::endl;
        return 2;
    }

    Array<fs::path> files = collect(paths);
    if (files.empty()) {
        std::cerr << "complexity: no file to analyse\n";
        return 1;
    }

    Array<FunctionComplexity> records;
    // a file that could not be parsed is reported on stderr; the run fails with 2 so that a CI
    // gate does not pass on a file it did not look at
    bool analysed = true;
    for (fs::path const& file: files) {
        bool one_ok = true;
        // the options of the file: its extension, the pyproject.toml of its project and the
        // command line on top
        AnalysisOptions options = resolve_options(String(file.generic_string().c_str()), command_line);
        Array<FunctionComplexity> one = file_complexity(file, one_ok, options);
        analysed                      = analysed && one_ok;
        records.insert(records.end(), one.begin(), one.end());
    }

    // a file that could not be analysed: the run fails, whatever `--max` says
    if (!analysed) {
        return 2;
    }

    // the most complex first, the source order breaking a tie (a stable sort)
    std::stable_sort(records.begin(), records.end(),
                     [](FunctionComplexity const& a, FunctionComplexity const& b) {
                         return a.complexity > b.complexity;
                     });

    if (json) {
        // one JSON array of the records, the most complex first: the records are written one
        // after the other, not as one document per function
        json::Array out;
        for (FunctionComplexity const& record: records) {
            if (record.complexity >= min) {
                out.push_back(record_json(record));
            }
        }
        std::cout << json::dump(json::Value(std::move(out))) << "\n";
    } else {
        std::cout << fmt::format("{:<40} {:<40} {:>4} {:>5} {:>6} {:>5}\n", "Function", "File",
                                 "Rank", "Cplx", "Stmts", "Depth");
        for (FunctionComplexity const& record: records) {
            if (record.complexity < min) {
                continue;
            }
            // the file and the line of the function: `path/to/file.py:12`
            std::string where = std::string(record.file.data(), record.file.size()) + ":" +
                                std::to_string(record.lineno);
            std::cout << fmt::format("{:<40} {:<40} {:>4} {:>5} {:>6} {:>5}\n",
                                     std::string(record.name.data(), record.name.size()).c_str(),
                                     where.c_str(), std::string(1, record.rank).c_str(),
                                     record.complexity, record.statements, record.depth);
        }
    }

    // --max: a function above N fails the run (for CI)
    if (max >= 0) {
        for (FunctionComplexity const& record: records) {
            if (record.complexity > max) {
                return 1;
            }
        }
    }

    return 0;
}

}  // namespace lython