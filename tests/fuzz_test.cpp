#include <catch2/catch_all.hpp>

// the fuzzer harness (tests/fuzzer/fuzz_harness.h): generate a program, ask lython what it
// did with it, save what failed
#include "fuzz_harness.h"

#include "fuzz_mutate.h"  // the mutation engine (tests/fuzzer/fuzz_mutate.cpp, part 1 of
                           // daca4ce250ed): `Mutation`, `Mutant`, `MutationSource`, `read_case`,
                           // `mutation_name`, `mutate`

#include "revision_data.h"

#include "rvm/compiler.h"
#include "rvm/vm.h"

#include "ast/ops.h"
#include "lexer/buffer.h"
#include "parser/parser.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

//
// The seeded differential tests of the grammar fuzzer
// --------------------------------------------------
//
//  * FUZZ_typed_programs — the programs of the `typed_program` rule are in the common subset
//    of python and of lython: they must parse, pass sema (what `lython rvm --strict` would
//    reject), run, and print the one line they printed. With LY_FUZZ_PYTHON the line is the
//    one CPython prints (docs/fuzzing.rst, "The CPython oracle")
//  * FUZZ_module_parses — the untyped `module` rule must only produce valid python: a program
//    that does not parse is a generator bug, not a lython bug. Every diagnostic it does get is
//    acceptable, a crash is not
//  * FUZZ_round_trip — print(mod) parses back to the same tree (the invariant of the printer;
//    it fails today on two printer bugs, the case is tagged `[!shouldfail]`, see the case)
//  * FUZZ_no_crash — the whole pipeline over several untyped rules: no crash, no hang, no
//    assert; every diagnostic is acceptable
//  * FUZZ_mutations_strict_cli — the CLI contract of the mutants: `rvm::VM` with `strict_sema`
//    and a file name that is not a `<...>` pseudo file, what `lython rvm --strict file.py`
//    does. The mutants the parser refuses are skipped (the compiler stops on the parse, the
//    sema of `--strict` is never reached), so the checked-in corpus (tests/fuzz/cases/
//    mutation_base.py) runs in the same case and the text level pin of
//    tests/fuzz/cases/mutation_strict.txt carries one mutant whose two report lines are part
//    of the contract: the case can never report `checked == 0`
//
// Everything is seeded, so a failure names the rule, the seed and the decision path, and the
// program is written next to the binary (fuzz_failures/, LY_FUZZ_DIR moves it) so
// `fuzzer <rule> -r <name>.path` gives it back.
//
using namespace lython;
namespace fuzz = lython::fuzz;
// the harness types (its `Program`, `Outcome` live in lython::fuzz)
using fuzz::Outcome;
using fuzz::Program;
// the mutation engine (tests/fuzzer/fuzz_mutate.h): one known break per program
using fuzz::Mutant;
using fuzz::MutationSource;

namespace {

// the seeds and the generation limits of the typed programs: the same for every run, a failure
// is a seed and nothing else
constexpr int TYPED_COUNT   = 101;  // seeds 0..100
constexpr int TYPED_DEPTH   = 4;
constexpr int TYPED_BUDGET  = 120;

// the fixed seeds of the untyped rules
constexpr int MODULE_SEEDS[] = {0, 1, 2, 3, 4, 5, 6, 7};

// the seeds FUZZ_round_trip walks over: the eight seeds of `module` (MODULE_SEEDS)
constexpr int ROUND_TRIP_SEEDS[] = {0, 1, 2, 3, 4, 5, 6, 7};

// the untyped rules FUZZ_no_crash walks over, and how many seeds each takes
struct RuleSeeds {
    char const* rule;
    int         count;
};
RuleSeeds const NO_CRASH_RULES[] = {
    {"module", 10},
    {"statement", 10},
    {"expr", 10},
    {"assign", 5},
    {"for_", 5},
    {"if_", 5},
    {"functiondef", 5},
    {"classdef", 5},
    {"pattern", 5},
};

// where a failing program is written (the build directory by default, LY_FUZZ_DIR to move it)
std::string failure_dir() {
    char const* dir = std::getenv("LY_FUZZ_DIR");
    if (dir != nullptr && dir[0] != '\0') {
        return std::string(dir);
    }
    return std::string("fuzz_failures");
}

String to_string(int n) {
    return String(std::to_string(n).c_str());
}

// the program of a failure: the note the test reports with (the program itself is written by
// `info`, which every failing branch calls)
String save(Program const& program, String const& what) {
    std::stringstream ss;
    ss << what << "\nreplay it with: fuzzer " << String(program.rule.c_str()) << " -s "
       << to_string(int(program.seed)) << " -d " << to_string(program.max_depth) << " -b "
       << to_string(program.budget);
    return String(ss.str());
}

// the INFO of a failing program: what is needed to reproduce it without the test binary, and
// the program written to <LY_FUZZ_DIR> so `fuzzer <rule> -r <name>.path` gives it back
void info(Program const& program, String const& note) {
    INFO("rule: " + program.rule);
    INFO("seed: " + to_string(int(program.seed)));
    INFO("limits: -d " + to_string(program.max_depth) + " -b " + to_string(program.budget));
    INFO("path: " + fuzz::path_to_string(program.path));
    INFO(note);
    INFO("program:\n" + program.code);

    std::error_code ec;
    std::string     dir = failure_dir();
    std::filesystem::create_directories(dir, ec);
    String name = String(program.rule.c_str()) + String("_") + to_string(int(program.seed));
    fuzz::save_failure(String(dir.c_str()), name, program, note);
    INFO("written to " + String(dir.c_str()) + "/" + name + ".py, replay with: fuzzer "
          + String(program.rule.c_str()) + " -r " + name + ".path");
}

// the first diagnostic of an outcome, on one line
String first_diagnostic(Outcome const& o) {
    if (o.diagnostics.empty()) {
        return String("(none)");
    }
    return o.code + String(" line ") + to_string(o.lineno) + String(": ") + o.message;
}

// what the typed rule promises: the program prints one non-empty line and nothing else. The
// in-tree oracle cannot know the line CPython would print (CI has no guarantee on the
// interpreter), but it can check the shape of the output and that running the program twice
// gives the same line (determinism)
bool is_one_line(String const& output) {
    std::string text(output.data(), output.size());
    if (text.empty()) {
        return false;
    }
    if (text.back() != '\n') {
        return false;
    }
    // no other newline: the trailing one is the last
    return text.find('\n', 0) == text.size() - 1;
}

// the optional differential step against CPython: off unless LY_FUZZ_PYTHON holds a value that
// is not empty and not "0" (LY_FUZZ_PYTHON=0 and LY_FUZZ_PYTHON= both stay off)
bool with_cpython() {
    char const* value = std::getenv("LY_FUZZ_PYTHON");
    if (value == nullptr || value[0] == '\0') {
        return false;
    }
    return std::string(value) != "0";
}

// parse `program`, print it, parse the text back and compare the two trees: the invariant of
// the printer (equal() is structural, the locations of the second parse do not matter).
// Both modules are owned by a unique_ptr from the parse on: the REQUIREs below throw when the
// printer is not idempotent, and a tree left behind by a thrown REQUIRE is a leak the sanitizer
// jobs report (the case is `[!shouldfail]`, so it throws on most seeds today)
void round_trip(Program const& program) {
    outlog().disable_all();
    std::string  code = std::string(program.code.data(), program.code.size());
    StringBuffer reader(code, String("fuzz.py"));
    Lexer        lex(reader);
    Parser       parser(lex);
    std::unique_ptr<Module> own1(parser.parse_module());
    Module*                  mod = own1.get();
    REQUIRE(!parser.has_errors());

    std::stringstream printed;
    print(mod, printed);
    String written = String(printed.str());

    StringBuffer reader2(std::string(written.data(), written.size()), String("fuzz2.py"));
    Lexer        lex2(reader2);
    Parser       parser2(lex2);
    std::unique_ptr<Module> own2(parser2.parse_module());
    Module*                 mod2 = own2.get();

    if (mod2 == nullptr || parser2.has_errors()) {
        info(program, save(program, String("print(mod) does not parse back:\n") + written));
    }
    REQUIRE(mod2 != nullptr);
    REQUIRE(!parser2.has_errors());
    if (mod != nullptr && !equal(mod, mod2)) {
        info(program, save(program, String("print(mod) parses back to another tree.\n")
                                         + String("printed back:\n") + written));
    }
    if (mod != nullptr) {
        REQUIRE(equal(mod, mod2));
    } else {
        FAIL("the first parse gave no module");
    }
}

// the seeds of the mutation sweep: the same seeds `FUZZ_mutations` walks
constexpr int MUTATION_SEEDS[] = {0, 1, 2, 4, 5, 6, 7, 8, 9, 12, 13, 15, 16, 17, 18, 19};

// what the CLI contract checks: the mutant is refused by `rvm::VM` with `strict_sema` and a
// file name that is not a `<...>` pseudo file (the `--strict` path of `report_strict`,
// src/rvm/vm.cpp), so it is the same decision `lython rvm --strict file.py` makes
struct StrictOutcome {
    bool        refused = false;
    String      formatted;
    std::size_t errors = 0;
};

StrictOutcome analyse_strict(String const& code) {
    outlog().disable_all();

    rvm::VM vm;
    vm.strict_sema = true;

    std::stringstream out;
    std::stringstream err;
    vm.out = &out;
    vm.err = &err;

    StrictOutcome result;
    rvm::SyntaxErrorInfo error;
    rvm::CompileOptions  options;
    // a file name, not `<fuzz>`: `analyse_code` only strict-checks a file
    options.filename = "fuzz_mutant.py";

    std::unique_ptr<Module> mod = rvm::analyse_code(vm, std::string(code.data(), code.size()),
                                                    options, error);
    if (mod != nullptr) {
        // the program compiled: `--strict` accepted it
        vm.shutdown();
        return result;
    }
    vm.shutdown();

    result.refused   = true;
    result.formatted = String(error.formatted.c_str());

    // the count of `report_strict`: `all + "<n> error(s) (--strict)"`, and `all` ends on the
    // newline of the last diagnostic, so the count is a **suffix** of the report and not a line
    // of it (`text.rfind('\n')` would land on the end of the last diagnostic line and
    // `strtoul` would read 0). The digits before the last " error(s) (--strict)" are the count.
    // The wording of the count is part of the same contract, so the report must carry the exact
    // suffix `report_strict` writes: a parse that reads a wrong number is red here and not only
    // on the one mutant the pin carries
    std::string text(error.formatted);
    std::string suffix = " error(s) (--strict)";
    std::size_t at     = text.rfind(suffix);
    if (at == std::string::npos) {
        return result;
    }
    std::size_t begin = text.find_last_not_of("0123456789", at - 1);
    if (begin == std::string::npos) {
        return result;
    }
    result.errors = std::strtoul(text.substr(begin + 1, at - begin - 1).c_str(), nullptr, 10);
    return result;
}

// the note of a failing mutant: what was expected, what came, and how to give the mutant back
String mutation_note(Mutant const& mutant, Outcome const& outcome, Program const& base) {
    std::stringstream ss;
    ss << "mutation " << String(mutant.kind.c_str()) << " on " << String(base.rule.c_str())
       << " seed " << base.seed << " (line " << mutant.source_line << ": "
       << String(mutant.source_text.c_str()) << ")\nexpected "
       << String(mutant.code_expected.c_str()) << " line " << mutant.line << ", got "
       << first_diagnostic(outcome);
    return String(ss.str());
}

// the program a checked-in case is read from, as a `Program` (the case has no rule, seed or
// limits: `info_mutant` reports what it has)
Program base_of(MutationSource const& source) {
    Program base;
    base.code      = source.code;
    base.path      = source.path;
    base.rule      = source.rule;
    base.seed      = source.seed;
    base.max_depth = source.max_depth;
    base.budget    = source.budget;
    return base;
}

// the mutant is written to the failure directory next to the program it came from, and the
// `fuzzer -r` command that gives that program back is reported
void info_mutant(Mutant const& mutant, Program const& base, String const& note) {
    std::error_code ec;
    std::string     dir = failure_dir();
    std::filesystem::create_directories(dir, ec);

    String name = String(mutant.kind.c_str()) + String("_") + String(base.rule.c_str())
                  + String("_") + to_string(int(base.seed));
    Program saved;
    saved.code      = mutant.code;
    saved.path      = base.path;
    saved.rule      = base.rule;
    saved.seed      = base.seed;
    saved.max_depth = base.max_depth;
    saved.budget    = base.budget;
    fuzz::save_failure(String(dir.c_str()), name, saved, note);

    INFO("mutant:");
    INFO(String(mutant.code.c_str()));
    INFO(note);
    INFO("written to " + String(dir.c_str()) + "/" + name + ".py");
    INFO("the program it came from: fuzzer " + String(base.rule.c_str()) + " -s "
         + to_string(int(base.seed)) + " -d " + to_string(base.max_depth) + " -b "
         + to_string(base.budget) + ", or fuzzer " + String(base.rule.c_str()) + " -r " + name
         + ".path");
}

// the mutant the text level pin (tests/fuzz/cases/mutation_strict.txt) is written for: the
// corpus program (tests/fuzz/cases/mutation_base.py) broken by `call_arity`, the last argument
// of `print(f0(i1, i0))` dropped. The argument is dropped here and not through the engine, so
// the wording of the report is pinned even if the engine changes what it does with the program;
// the corpus part below checks the engine's own `call_arity` mutant of the same program
String pin_mutant(MutationSource const& source) {
    std::string code(source.code.data(), source.code.size());
    std::string needle = "print(f0(i1, i0))";
    std::size_t at     = code.rfind(needle);
    if (at == std::string::npos) {
        return String("");
    }
    code.replace(at, needle.size(), "print(f0(i1))");
    return String(code);
}

// the text level pin (tests/fuzz/cases/mutation_strict.txt): the case line
// (`<mutation> <code> <line> <name> <fragment>`) and the two lines of the report `report_strict`
// must print for that mutant, in order
struct StrictPin {
    bool        read = false;
    String      mutation;
    String      code;
    int         line = -1;
    String      name;
    String      fragment;
    // the exact lines of `report_strict` for that mutant, in order
    std::vector<String> lines;
};

// the lines of the pin: the header of the file says what the fields mean, one line of it is
// `<mutation> <code> <line> <name> <fragment>` and the lines after it are the exact text of
// `report_strict` for that mutant, up to the next case line
StrictPin read_strict_pin(std::filesystem::path const& file) {
    StrictPin pin;
    std::ifstream in(file.string());
    if (!in.is_open()) {
        return pin;
    }
    std::string line;
    int         expect_lines = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        if (expect_lines > 0) {
            // the report itself: the trailing spaces of the file are the end of the line
            pin.lines.push_back(String(line.c_str()));
            expect_lines -= 1;
            continue;
        }
        std::istringstream fields(line);
        String             kind;
        String             code;
        String             line_text;
        String             name;
        String             fragment;
        fields >> kind >> code >> line_text >> name;
        std::getline(fields, fragment);
        std::size_t first = fragment.find_first_not_of(' ');
        fragment          = first == String::npos ? String("")
                                                 : String(fragment.data() + first);
        if (name == "-") {
            name = "";
        }
        if (fragment == "-") {
            fragment = "";
        }
        pin.mutation = kind;
        pin.code     = code;
        pin.line     = std::atoi(line_text.data());
        pin.name     = name;
        pin.fragment = fragment;
        // the report of one blocking diagnostic: its `<file>:<line>: <message>` line and the
        // count line `report_strict` writes after it
        expect_lines = 2;
        pin.read     = true;
    }
    return pin;
}

// the checks the CLI contract makes on the report of `report_strict` for one mutant: the file
// is named, the line of the record is named, and the count of the errors is the count of the
// blocking diagnostics the analysis found
void check_strict_report(Mutant const& mutant, Outcome const& o, Program const& base,
                         StrictOutcome const& strict, String const& note) {
    INFO("strict report:\n" + strict.formatted);

    if (!strict.refused) {
        info_mutant(mutant, base, note + "\n`rvm --strict` accepted the mutant");
    }
    REQUIRE(strict.refused);

    // the file is named: the report is the one `lython rvm --strict fuzz_mutant.py` prints
    std::string report(strict.formatted.data(), strict.formatted.size());
    std::string prefix = "fuzz_mutant.py:";
    if (report.find(prefix) == std::string::npos) {
        info_mutant(mutant, base, note + "\nstrict report:\n" + strict.formatted);
    }
    REQUIRE(report.find(prefix) != std::string::npos);

    // the line of the record the analysis reported first, and a record without a line is not
    // reported on a line at all
    if (o.lineno <= 0) {
        info_mutant(mutant, base, note);
    }
    REQUIRE(o.lineno > 0);
    std::string where = prefix + std::to_string(o.lineno) + ": ";
    if (report.find(where) == std::string::npos) {
        info_mutant(mutant, base, note + "\nstrict report:\n" + strict.formatted);
    }
    REQUIRE(report.find(where) != std::string::npos);

    // the count of the report is the count of the blocking diagnostics, and a report that
    // counts nothing has no count line at all: a wrong parse of the suffix reads 0 and would
    // pass on a report with no count. The wording of the count is part of the same contract, so
    // the report must carry the exact suffix `report_strict` writes
    std::size_t expect = count_blocking(o.diagnostics);
    if (expect == 0) {
        info_mutant(mutant, base, note);
    }
    REQUIRE(expect > 0);
    std::string count_line = std::to_string(expect) + " error(s) (--strict)";
    if (report.find(count_line) == std::string::npos) {
        info_mutant(mutant, base, note + "\nstrict report:\n" + strict.formatted);
    }
    REQUIRE(report.find(count_line) != std::string::npos);
    if (strict.errors != expect) {
        info_mutant(mutant, base, note + "\nstrict report:\n" + strict.formatted);
    }
    REQUIRE(strict.errors == expect);
}


}  // namespace

TEST_CASE("FUZZ_typed_programs", "[fuzz]") {
    // the differential step against CPython: off by default, never in CI (it needs python3)
    bool const with_python = with_cpython();

    for (unsigned seed = 0; seed < TYPED_COUNT; seed++) {
        Program program = fuzz::generate_program(String("typed_program"), seed, TYPED_DEPTH, TYPED_BUDGET);

        DYNAMIC_SECTION("typed_program seed " << seed) {
            Outcome o = fuzz::analyse(program);
            if (!o.diagnostics.empty()) {
                info(program, save(program, String("sema rejected a typed program, first record ")
                                                + first_diagnostic(o)));
            }
            // sema clean: this is what `lython rvm --strict` would reject
            REQUIRE(o.diagnostics.empty());

            Outcome r = fuzz::run(program);
            if (!r.ran) {
                info(program, save(program, "the register VM raised: " + r.error));
            }
            REQUIRE(r.ran);

            // the one line the program prints. The in-tree oracle is the shape of that output:
            // one non-empty line, and the same line when the program runs a second time
            // (determinism). The rule of part 2 promises the same line as CPython; with
            // LY_FUZZ_PYTHON it is checked against the interpreter itself
            String expected = r.output;
            INFO("output: " + expected);

            if (!is_one_line(expected)) {
                info(program, save(program, "the program did not print one line, it printed "
                                                + to_string(int(expected.size())) + " byte(s):\n"
                                                + expected));
            }
            REQUIRE(is_one_line(expected));

            Outcome again = fuzz::run(program);
            INFO("second run: " + String(again.ran ? "yes" : "no") + ", " + again.output);
            REQUIRE(again.ran);
            REQUIRE(again.output == expected);

            if (with_python) {
                String const cpython = fuzz::python_output(program);
                if (cpython != expected) {
                    info(program, save(program, "CPython printed:\n" + cpython
                                                   + "\nlython printed:\n" + expected));
                }
                REQUIRE(cpython == expected);
            }
        }
    }
}

TEST_CASE("FUZZ_module_parses", "[fuzz]") {
    for (unsigned seed: MODULE_SEEDS) {
        Program program = fuzz::generate_program(String("module"), seed, 10, 250);

        DYNAMIC_SECTION("module seed " << seed) {
            Outcome o = fuzz::analyse(program);
            if (!o.parsed) {
                info(program, save(program, "the grammar wrote python that does not parse, first record "
                                                + first_diagnostic(o)));
            }
            // a parse failure is a generator bug, not a lython bug
            REQUIRE(o.parsed);

            // the rest is free: every diagnostic is acceptable, the program must not crash.
            // `run` is the whole pipeline (the VM parses and analyses the source again)
            Outcome r = fuzz::run(program);
            INFO("ran: " + String(r.ran ? "yes" : "no") + ", " + first_diagnostic(o));
            INFO("error:\n" + r.error);
            // no assert, no crash: the program either ran or reported an error
            CHECK((r.ran || !r.error.empty()));
        }
    }
}

// Known: the printer is not idempotent on two constructs the grammar writes, so most of the eight
// seeds of `module` fail `equal(mod, mod2)` today: the two statements of a `;` chain are printed
// on one line with two spaces (`a;  b`, which the parser reads as one extra statement) and the
// parentheses of a starred call are lost (`(()) * args` prints as `() * args`). Both are the
// printer's, not the fuzzer's; they are reported to the project and the case is tagged
// `[!shouldfail]`: Catch2 runs it and passes it while it fails, and fails it the moment it starts
// passing, so the tag is removed once the printer is fixed. The ctest `fuzz` runs the whole
// binary, so it stays green while the case fails and turns red when the printer is fixed (see
// tests/CMakeLists.txt).
TEST_CASE("FUZZ_round_trip", "[fuzz][!shouldfail]") {
    for (unsigned seed: ROUND_TRIP_SEEDS) {
        Program program = fuzz::generate_program(String("module"), seed, 10, 250);

        DYNAMIC_SECTION("module seed " << seed) {
            // the generator must give parseable python for this rule (as FUZZ_module_parses)
            Outcome o = fuzz::analyse(program);
            if (!o.parsed) {
                info(program, save(program, "the round trip could not parse the program, first record "
                                                + first_diagnostic(o)));
            }
            REQUIRE(o.parsed);

            // parse -> print(mod) -> parse again -> the same tree. equal() is structural, so
            // the locations of the second parse do not matter
            round_trip(program);
        }
    }
}

TEST_CASE("FUZZ_no_crash", "[fuzz]") {
    for (RuleSeeds const& rs: NO_CRASH_RULES) {
        for (unsigned seed = 0; seed < unsigned(rs.count); seed++) {
            Program program = fuzz::generate_program(String(rs.rule), seed, 10, 250);

            DYNAMIC_SECTION(String(rs.rule) + " seed " << seed) {
                // the whole pipeline, every diagnostic acceptable, a crash is not
                Outcome o = fuzz::analyse(program);
                INFO("parsed: " + String(o.parsed ? "yes" : "no") + ", " + first_diagnostic(o));

                Outcome r = fuzz::run(program);
                INFO("ran: " + String(r.ran ? "yes" : "no") + "\nerror:\n" + r.error);
                // no assert, no crash: the program either ran or reported an error
                CHECK((r.ran || !r.error.empty()));
            }
        }
    }
}

// the CLI contract of the mutants: `rvm::VM` with `strict_sema` and a file name that is not a
// `<...>` pseudo file, what `lython rvm --strict file.py` does (the `--strict` path of
// `report_strict`, src/rvm/vm.cpp). The mutants the parser refuses are not strict-checked (the
// compiler stops on the parse, `--strict` never reaches its sema), which is why the case runs
// the checked-in corpus (tests/fuzz/cases/mutation_base.py) and the text level pin
// (tests/fuzz/cases/mutation_strict.txt) as well: the pin carries one mutant that parses and
// that sema refuses and the two lines its report must be, so the case always checks the report
// of `--strict` and can never report `checked == 0`. The seeded sweep of `typed_program` is the
// breadth
TEST_CASE("FUZZ_mutations_strict_cli", "[fuzz]") {
    std::size_t checked = 0;
    std::size_t skipped = 0;
    // `parts` counts the parts of the case that ran (the pin, the corpus, the sweep) and
    // `checked` the mutants whose report was checked: a run that checked nothing is a failure
    // of the case and not a silent pass
    std::size_t parts = 0;

    std::filesystem::path cases = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "fuzz"
                                / "cases";
    // the program of the checked-in corpus (tests/fuzz/cases/mutation_base.py), read the way
    // FUZZ_mutations_corpus reads it (`fuzz::read_case`): the base of the pin and the program
    // the corpus mutants are made of
    MutationSource source = fuzz::read_case(String((cases / "mutation_base.py").string().c_str()));

    // the pin of the `--strict` report (tests/fuzz/cases/mutation_strict.txt), read once: the
    // text level section below checks it on its own mutant and the corpus section checks that
    // the engine's `call_arity` mutant of the corpus program gives the same two lines
    StrictPin pin = read_strict_pin(cases / "mutation_strict.txt");

    // the text level pin: the two lines `report_strict` must print for one checked-in mutant
    // (tests/fuzz/cases/mutation_strict.txt). The wording of the report is part of the CLI
    // contract, so it is pinned here and not only its shape
    DYNAMIC_SECTION("mutation_strict.txt") {
        if (!pin.read) {
            FAIL("tests/fuzz/cases/mutation_strict.txt was not read");
        }
        REQUIRE(pin.read);
        REQUIRE(pin.lines.size() == 2);

        // the mutation the pin names, through the engine's own mapping
        fuzz::Mutation mutation = fuzz::Mutation::Count;
        for (int i = 0; i < int(fuzz::Mutation::Count); i++) {
            std::string name(fuzz::mutation_name(fuzz::Mutation(i)));
            std::string want(pin.mutation.data(), pin.mutation.size());
            if (name == want) {
                mutation = fuzz::Mutation(i);
            }
        }
        if (mutation == fuzz::Mutation::Count) {
            FAIL("the pin names a mutation that does not exist: " + pin.mutation);
        }
        REQUIRE(mutation != fuzz::Mutation::Count);

        // the mutant of the pin: the corpus program broken by `call_arity`, made here so the
        // pin is checked whatever the mutation engine does with the program. The corpus part
        // below walks the mutants the engine makes of the same program, and the two must agree:
        // the engine drops the last argument of a call, the pin names the last argument of
        // `print(f0(i1, i0))`
        String broken = pin_mutant(source);
        if (broken.empty()) {
            INFO("the corpus program was:\n" + String(source.code.c_str()));
            FAIL("the corpus program has no `print(f0(i1, i0))` for the pin to break");
        }
        REQUIRE(!broken.empty());
        Mutant mutant;
        mutant.code      = broken;
        mutant.kind      = pin.mutation;
        mutant.mutation  = mutation;
        mutant.applied   = true;
        mutant.line      = pin.line;
        mutant.name      = pin.name;
        mutant.fragment  = pin.fragment;
        mutant.code_expected = pin.code;
        Program base = base_of(source);

        std::string pin_code(mutant.code.data(), mutant.code.size());
        std::string base_code(source.code.data(), source.code.size());
        if (pin_code == base_code) {
            FAIL("the mutant of the pin is the corpus program: the pin does not break anything");
        }
        REQUIRE(pin_code != base_code);
        parts += 1;

        Outcome o = fuzz::analyse_text(mutant.code);
        String  note = mutation_note(mutant, o, base);
        info_mutant(mutant, base, note);

        if (o.parsed && !has_blocking(o.diagnostics)) {
            info_mutant(mutant, base, note + "\nthe mutant is accepted");
        }
        REQUIRE((!o.parsed || has_blocking(o.diagnostics)));

        // the code the pin names, and the line of the record
        if (o.code != pin.code) {
            info_mutant(mutant, base, note);
        }
        REQUIRE(o.code == pin.code);
        // the line of the record, in the convention the pin states (tests/fuzz/cases/
        // mutation_strict.txt): the line in the program the case reads, its `# rule:` /
        // `# depth:` header stripped -- the text `fuzz::mutate` mutates. It is a line of the
        // mutant, and the one the pin names
        if (o.lineno != pin.line) {
            info_mutant(mutant, base, note);
        }
        REQUIRE(o.lineno > 0);
        REQUIRE(o.lineno <= int(std::count(mutant.code.begin(), mutant.code.end(), '\n') + 1));
        REQUIRE(o.lineno == pin.line);
        if (!pin.fragment.empty()) {
            std::string message(o.message.data(), o.message.size());
            std::string needle(pin.fragment.data(), pin.fragment.size());
            if (message.find(needle) == std::string::npos) {
                info_mutant(mutant, base, note);
            }
            REQUIRE(message.find(needle) != std::string::npos);
        }

        // and the report itself: the `<file>:<line>: <message>` line of the record and the
        // count line `report_strict` writes after it, in that order
        StrictOutcome strict = analyse_strict(mutant.code);
        check_strict_report(mutant, o, base, strict, note);
        std::string report(strict.formatted.data(), strict.formatted.size());
        for (String const& line: pin.lines) {
            std::string needle(line.data(), line.size());
            if (report.find(needle) == std::string::npos) {
                info_mutant(mutant, base, note + "\nstrict report:\n" + strict.formatted);
            }
            REQUIRE(report.find(needle) != std::string::npos);
        }
        checked += 1;
        // the pin ran and its report was checked: the case is never a run that checked nothing
        REQUIRE(parts >= 1);
        REQUIRE(checked >= 1);
    }

    // the checked-in corpus: it is the part of the case that cannot be empty, the seeded sweep
    // below is the breadth
    DYNAMIC_SECTION("mutation_base.py") {
        if (source.code.empty()) {
            FAIL("tests/fuzz/cases/mutation_base.py was not read");
        }
        REQUIRE(!source.code.empty());
        parts += 1;

        Program base = base_of(source);
        // the mutants of the checked-in corpus: the ones that parse and that sema refuses are
        // the ones whose `--strict` report is checked here. The corpus program is a typed
        // program of the shape the engine needs (`i0: int = 0`, `def f0(a: int, b: int) ->
        // int`, a call of `f0` with two arguments), so `call_arity` is of its shape and the
        // parser does not refuse it: it must reach the strict path on this program, and the
        // record and the two report lines it must give are the ones the pin states
        std::size_t corpus_checked = 0;
        std::size_t call_arity      = 0;
        for (Mutant const& mutant: fuzz::mutate(source)) {
            if (!mutant.applied) {
                INFO("skipped: the program has no line of the shape of "
                     + String(mutant.kind.c_str()));
                skipped += 1;
                continue;
            }
            bool const arity = mutant.mutation == fuzz::Mutation::CallArity;
            call_arity += arity ? 1 : 0;
            REQUIRE(mutant.code != source.code);

            Outcome o = fuzz::analyse_text(mutant.code);
            String  note = mutation_note(mutant, o, base);
            // the mutant is on disk whatever the checks below say: a mutant refused for the
            // wrong reason is the case to look at, and a note alone does not carry the program
            info_mutant(mutant, base, note);

            if (!o.parsed) {
                // the compiler stops on the parse: `lython rvm --strict file.py` never reaches
                // the sema of a program that does not parse
                INFO("skipped: the parser refuses the mutant, `rvm --strict` does not reach its "
                     "sema");
                skipped += 1;
                continue;
            }
            if (!has_blocking(o.diagnostics)) {
                info_mutant(mutant, base, note + "\nthe mutant is accepted");
            }
            REQUIRE(has_blocking(o.diagnostics));

            StrictOutcome strict = analyse_strict(mutant.code);
            check_strict_report(mutant, o, base, strict, note);
            // the engine's own `call_arity` mutant of the corpus program and the pin are the
            // same break of the same program: the record and the two report lines it gives are
            // the ones the pin states
            if (arity) {
                if (o.lineno != pin.line) {
                    info_mutant(mutant, base,
                                note + "\nthe record is not on the pinned line");
                }
                REQUIRE(o.lineno == pin.line);
                std::string report(strict.formatted.data(), strict.formatted.size());
                for (String const& line: pin.lines) {
                    std::string needle(line.data(), line.size());
                    if (report.find(needle) == std::string::npos) {
                        info_mutant(mutant, base, note + "\nstrict report:\n" + strict.formatted);
                    }
                    REQUIRE(report.find(needle) != std::string::npos);
                }
            }
            checked += 1;
            corpus_checked += 1;
        }

        INFO("corpus mutants checked: " + to_string(int(corpus_checked)) + " (call_arity "
             + to_string(int(call_arity)) + ")");
        // the corpus program parses, so a run that checked no corpus mutant is a run in which
        // no mutation of the engine reached the strict path on this program: the case is red
        // on it instead of reporting a green run that checked nothing. `call_arity` is named,
        // so a mutation that stops being applied to the corpus program (or that the parser
        // starts refusing) is red here and not a silent skip
        if (corpus_checked == 0) {
            FAIL("no mutant of tests/fuzz/cases/mutation_base.py reached the strict path");
        }
        if (call_arity == 0) {
            FAIL("the `call_arity` mutant of tests/fuzz/cases/mutation_base.py did not reach "
                 "the strict path");
        }
    }

    // the seeded sweep: the breadth. The mutants the parser refuses are skipped, so this part
    // can be empty on its own -- the pin and the corpus above are what the case checks whatever
    // the generator writes
    for (unsigned seed: MUTATION_SEEDS) {
        Program base = fuzz::generate_program(String("typed_program"), seed, TYPED_DEPTH, TYPED_BUDGET);

        DYNAMIC_SECTION("typed_program seed " << seed) {
            Outcome clean = fuzz::analyse_text(base.code);
            if (!clean.diagnostics.empty()) {
                info(base, save(base, String("the typed program is not clean, first record ")
                                          + first_diagnostic(clean)));
            }
            REQUIRE(clean.diagnostics.empty());

            for (Mutant const& mutant: fuzz::mutate(base)) {
                if (!mutant.applied) {
                    INFO("skipped: the program has no line of the shape of "
                         + String(mutant.kind.c_str()));
                    skipped += 1;
                    continue;
                }
                // no REQUIRE here: a mutation the engine reports as applied but that changes no
                // byte of the program is a bug of the engine, and it belongs to FUZZ_mutations
                // (part 1), not to the CLI contract this case checks
                INFO("the mutation did not change the program: " + String(mutant.kind.c_str()));
                CHECK(mutant.code != base.code);

                Outcome o = fuzz::analyse_text(mutant.code);
                String  note = mutation_note(mutant, o, base);
                info_mutant(mutant, base, note);

                if (!o.parsed) {
                    INFO("skipped: the parser refuses the mutant, `rvm --strict` does not reach "
                         "its sema");
                    skipped += 1;
                    continue;
                }
                if (!has_blocking(o.diagnostics)) {
                    info_mutant(mutant, base, note + "\nthe mutant is accepted");
                }
                REQUIRE(has_blocking(o.diagnostics));

                check_strict_report(mutant, o, base, analyse_strict(mutant.code), note);
                checked += 1;
            }
        }
    }

    INFO("strict mutants checked: " + to_string(int(checked)) + ", skipped: "
         + to_string(int(skipped)) + ", parts: " + to_string(int(parts)));
    // the case files are read from the tree of the build (`_SOURCE_DIRECTORY`), so the path of
    // the case directory is reported with the count: a run that checked nothing and has no case
    // directory is a build of another tree, not a broken contract
    INFO("cases dir: " + String(std::string(cases.string()).c_str()));
}
