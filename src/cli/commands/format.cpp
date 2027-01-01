#include "cli/commands/format.h"

#include "cli/mode_options.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "ast/ops.h"
#include "utilities/recursion.h"
#include "os/files.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <system_error>

namespace fs = std::filesystem;

namespace lython {
argparse::ArgumentParser* FormatCmd::parser() {
    argparse::ArgumentParser* p = new_parser();
    p->add_description("Format lython source files");
    p->add_argument("sources")                      //
        .remaining()                                //
        .help("Directories or files to reformat");  //

    p->add_argument("--inplace")
        .default_value(false)
        .implicit_value(true)
        .help("Write the reformatted code back to the files (only the ones without errors)");

    // the AST reformat is the default, --tokens selects the token based one
    p->add_argument("--ast")   //
        .default_value(false)  //
        .implicit_value(true)  //
        .help("Use the AST to reformat the code (the default)");

    p->add_argument("--tokens")  //
        .default_value(false)    //
        .implicit_value(true)    //
        .help("Use the tokens to reformat the code (no parsing)");

    p->add_argument("--fuzz")  //
        .default_value(false)  //
        .implicit_value(true)  //
        .help("Reads from stdin for fuzzing");

    p->add_argument("--extension")                       //
        .default_value(std::vector<std::string>{".ly"})  //
        .nargs(argparse::nargs_pattern::any)
        .help("File extensions require, this is to prevent trying to reformat files that are not "
              "lython code");

    // the AST is printed even with syntax errors unless --no-dump
    p->add_argument("--dump")  //
        .default_value(false)  //
        .implicit_value(true)  //
        .help("Always print the parsed AST even if an error occurred (the default)");

    p->add_argument("--no-dump")  //
        .default_value(false)     //
        .implicit_value(true)     //
        .help("Do not print the parsed AST when an error occurred");

    // the dial (docs/mode.rst): the mode, the features and the code overrides of the file
    add_mode_arguments(p);

    return p;
}

void find_regular_files(std::string const&              path,
                        std::vector<std::string> const& extensions,
                        Array<fs::path>&                out);
bool has_extension(fs::path const& file, std::vector<std::string> const& extensions);
int  ast_reformat_file(fs::path const& file, bool dump = false, bool inplace = false,
                       AnalysisOptions const& options = AnalysisOptions());

// The code, read whole: no file stays open (--inplace replaces the file, which Windows refuses for
// an open file). --fuzz reads the standard input (the descriptor 0: /dev/stdin is POSIX only)
static const char* const stdin_name = "<stdin>";

static Unique<AbstractBuffer> open_source(fs::path const& file) {
    String      file_str = file.generic_string().c_str();
    std::string code;
    if (file == stdin_name) {
        std::size_t size = 0;
        do {
            size = code.size();
        } while (files::read(0, 65536, code) == 0 && code.size() > size);
    } else if (files::read_file(file.u8string(), code) != 0) {
        return std::make_unique<FileBuffer>(file_str);  // its error
    }
    return std::make_unique<StringBuffer>(String(code.c_str(), code.size()), file_str);  // \r\n read as \n
}

int  tok_reformat_file(fs::path const& file, bool _ = false);

int FormatCmd::main(argparse::ArgumentParser const& args) {
    //
    if (!args.is_used("sources")) {
        std::cout << "No sources provided" << std::endl;
        return -1;
    }

    auto paths = args.get<std::vector<std::string>>("sources");

    Array<fs::path>          regular_files;
    std::vector<std::string> extensions = args.get<std::vector<std::string>>("extension");

    for (std::string const& path: paths) {
        find_regular_files(path, extensions, regular_files);
    }

    kwinfo(outlog(), "Found {} files", regular_files.size());

    bool ast  = !args.get<bool>("--tokens");
    bool dump = !args.get<bool>("--no-dump");
    if (args.get<bool>("--tokens") && args.get<bool>("--ast")) {
        std::cout << "--ast and --tokens cannot be used together" << std::endl;
        return -1;
    }
    if (args.get<bool>("--no-dump") && args.get<bool>("--dump")) {
        std::cout << "--dump and --no-dump cannot be used together" << std::endl;
        return -1;
    }
    bool inplace = args.get<bool>("--inplace");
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
        return -1;
    }
    if (inplace && (!ast || args.get<bool>("--fuzz"))) {
        std::cout << "--inplace reformats files with the AST (not with --tokens or --fuzz)"
                  << std::endl;
        return -1;
    }
    if (args.get<bool>("--fuzz")) {
        if (ast) {
            return ast_reformat_file(stdin_name, dump);
        } else {
            return tok_reformat_file(stdin_name);
        }
    }

    int result = 0;

    for (auto const& path: regular_files) {
        if (ast) {
            // the options of the file: its extension, the pyproject.toml of its project and the
            // command line on top
            AnalysisOptions options = resolve_options(String(path.generic_string().c_str()), command_line);
            result += ast_reformat_file(path, dump, inplace, options);
        } else {
            result += tok_reformat_file(path);
        }
    }

    return result;
};

void find_regular_files(std::string const&              path,
                        std::vector<std::string> const& extensions,
                        Array<fs::path>&                out) {
    if (fs::is_regular_file(path)) {
        out.push_back(path);
        return;
    }

    if (fs::is_directory(path)) {
        for (fs::path const& file: fs::recursive_directory_iterator(path)) {
            if (fs::is_regular_file(file) && has_extension(file, extensions)) {

                out.push_back(file);
            }
        }
    }
}

bool has_extension(fs::path const& file, std::vector<std::string> const& extensions) {

    for (auto const& ext: extensions) {
        if (!file.has_extension())
            return false;

        if (file.extension() == ext) {
            return true;
        }
    }

    return false;
}

int tok_reformat_file(fs::path const& file, bool) {
    std::cout << "reformat: " << file << std::endl;

    Unique<AbstractBuffer> reader = open_source(file);
    Lexer                  lex(*reader.get());

    StringStream ss;
    lex.print(ss);

    std::cout << ss.str() << "\n";
    return 0;
}

// replace the content of `file`: the code is written to a temporary file of the same directory
// renamed over it (a reader sees the old or the new content, never a part of it)
static bool write_atomically(fs::path const& file, String const& content) {
    fs::path tmp = file;
    tmp.replace_filename("." + file.filename().string() + ".lython-fmt.tmp");

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(content.data(), std::streamsize(content.size()));
        out.close();
        if (!out) {
            std::cout << "error: could not write " << tmp << std::endl;
            std::error_code ignored;
            fs::remove(tmp, ignored);
            return false;
        }
    }

    // the file keeps its permissions
    std::error_code err;
    fs::permissions(tmp, fs::status(file, err).permissions(), err);

    fs::rename(tmp, file, err);
    if (err) {
        std::cout << "error: could not replace " << file << ": " << err.message() << std::endl;
        std::error_code ignored;
        fs::remove(tmp, ignored);
        return false;
    }
    return true;
}

int ast_reformat_file(fs::path const& file, bool dump, bool inplace, AnalysisOptions const& options) {
    std::cout << "reformat: " << file << std::endl;

    Unique<AbstractBuffer> reader = open_source(file);
    Lexer                  lex(*reader.get());
    Parser                 parser(lex);
    // the parser carries the options of the file (docs/mode.rst): it reads the `# lython:` pragma
    // of the file into them
    parser.options = options;
    std::unique_ptr<Module> owner(parser.parse_module());
    Module*                 mod = owner.get();
    parser.show_diagnostics(std::cout);
    int ec = 0;

    if (parser.has_errors()) {
        ec = -1;
    }

    if (parser.has_errors() && !dump) {
        return ec;
    }

    // a file with errors is left as it is (its diagnostics were printed)
    if (inplace) {
        if (parser.has_errors()) {
            return ec;
        }
        StringStream ss;
        try {
            print(static_cast<Node const*>(mod), ss);
        } catch (RecursionDepthError const& err) {
            std::cout << "RecursionError: " << err.what() << "\n";
            return -1;
        }
        // one newline at the end of the file
        String code = ss.str();
        while (!code.empty() && code.back() == '\n') {
            code.pop_back();
        }
        if (!code.empty()) {
            code += "\n";
        }
        return write_atomically(file, code) ? 0 : -1;
    }

    if ((parser.has_errors() && dump) || !parser.has_errors()) {
        StringStream ss;
        try {
            print(static_cast<Node const*>(mod), ss);
        } catch (RecursionDepthError const& err) {
            std::cout << "RecursionError: " << err.what() << "\n";
            return -1;
        }

        // We should compute a hash of the original file
        // and a hash of the formated string
        std::cout << ss.str() << "\n";
    }

    return ec;
}

}  // namespace lython