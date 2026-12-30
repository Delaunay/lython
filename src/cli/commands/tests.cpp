#include "cli/commands/tests.h"

#include "logging/logging.h"
#include "rvm/coverage.h"
#include "rvm/vm.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

namespace lython {

TestsCmd::TestsCmd(): Command("tests") {}

argparse::ArgumentParser* TestsCmd::parser() {
    argparse::ArgumentParser* p = new_parser();
    p->add_description("Run python files with the register VM and report their coverage");

    p->add_argument("--coverage")
        .help("measure the line and branch coverage of the files")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--coverage-report")
        .help("the report: text (default), lcov, json or annotate")
        .default_value(std::string("text"));
    p->add_argument("--cov-include")
        .help("only the files matching this glob (repeatable)")
        .nargs(1)
        .default_value(std::vector<std::string>{});
    p->add_argument("--cov-omit")
        .help("skip the files matching this glob (repeatable)")
        .nargs(1)
        .default_value(std::vector<std::string>{});
    p->add_argument("paths").help("the files or the directories to run").remaining();
    return p;
}

namespace {

// every `.py` file of `path`: the file itself, or the ones of its directory (not recursive)
std::vector<std::string> python_files(std::string const& path) {
    std::vector<std::string> out;
    std::filesystem::path    p(path);
    std::error_code          error;
    if (std::filesystem::is_directory(p, error)) {
        for (auto const& entry: std::filesystem::directory_iterator(p, error)) {
            if (entry.is_regular_file() && entry.path().extension() == ".py") {
                out.push_back(entry.path().string());
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    if (!error) {
        out.push_back(path);
    }
    return out;
}

}  // namespace

int TestsCmd::main(argparse::ArgumentParser const& args) {
    outlog().disable_all();

    std::vector<std::string> files;
    auto                     given = args.get<std::vector<std::string>>("paths");
    for (std::string const& path: given) {
        for (std::string const& file: python_files(path)) {
            files.push_back(file);
        }
    }
    if (files.empty()) {
        std::cerr << "no python file to run\n";
        return 1;
    }

    bool coverage_on = args.get<bool>("--coverage");
    auto coverage    = std::make_shared<rvm::Coverage>();
    int  status      = 0;
    for (std::string const& file: files) {
        std::ifstream input(file);
        if (!input) {
            std::cerr << "cannot open " << file << "\n";
            status = 1;
            continue;
        }
        std::stringstream buffer;
        buffer << input.rdbuf();

        // one VM per file, one coverage for all of them
        rvm::VM vm;
        if (coverage_on) {
            vm.coverage = coverage;
        }
        vm.argv.push_back(file);
        rvm::RunResult result = vm.run_source(buffer.str(), file);
        std::cout.flush();
        if (!result.ok) {
            std::cerr << result.error;
            std::cerr.flush();
            status = 1;
        }
        // the prototypes of the file this VM compiled are read into the shared record (the
        // threads recompile the main module in their own VM)
        vm.collect_coverage(file, result.protos);
        vm.shutdown();
    }

    if (coverage_on) {
        std::vector<std::string> include = args.get<std::vector<std::string>>("--cov-include");
        std::vector<std::string> omit    = args.get<std::vector<std::string>>("--cov-omit");
        std::string              report  = args.get<std::string>("--coverage-report");
        rvm::CoverageReport      kind    = rvm::coverage_report_kind(report);
        // the reports read the source of the files through the loaders of a VM: a VM of the run
        // (the last one) reads them the same way
        rvm::VM reader;
        switch (kind) {
        case rvm::CoverageReport::Lcov: rvm::coverage_lcov(*coverage, reader, std::cout, include, omit); break;
        case rvm::CoverageReport::Json: rvm::coverage_json(*coverage, reader, std::cout, include, omit); break;
        case rvm::CoverageReport::Annotate:
            rvm::coverage_annotate(*coverage, reader, std::cout, include, omit);
            break;
        case rvm::CoverageReport::Text:
            rvm::coverage_text(*coverage, reader, std::cout, include, omit);
            break;
        }
        std::cout.flush();
    }
    return status;
}

}  // namespace lython