#include "cli/commands/format.h"

#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "ast/ops.h"
#include "utilities/recursion.h"

#include <filesystem>
#include <memory>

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
        .help("Reformat files inplace");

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

    return p;
}

void find_regular_files(std::string const&              path,
                        std::vector<std::string> const& extensions,
                        Array<fs::path>&                out);
bool has_extension(fs::path const& file, std::vector<std::string> const& extensions);
int  ast_reformat_file(fs::path const& file, bool _ = false);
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
    if (args.get<bool>("--fuzz")) {
        if (ast) {
            return ast_reformat_file("/dev/stdin", dump);
        } else {
            return tok_reformat_file("/dev/stdin");
        }
    }

    int result = 0;

    for (auto const& path: regular_files) {
        if (ast) {
            result += ast_reformat_file(path, dump);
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

    String file_str = file.generic_string().c_str();

    Unique<AbstractBuffer> reader = std::make_unique<FileBuffer>(file_str);
    Lexer                  lex(*reader.get());

    StringStream ss;
    lex.print(ss);

    std::cout << ss.str() << "\n";
    return 0;
}

int ast_reformat_file(fs::path const& file, bool dump) {
    std::cout << "reformat: " << file << std::endl;

    String file_str = file.generic_string().c_str();

    Unique<AbstractBuffer> reader = std::make_unique<FileBuffer>(file_str);
    Lexer                  lex(*reader.get());
    Parser                 parser(lex);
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