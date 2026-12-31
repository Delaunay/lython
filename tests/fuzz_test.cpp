#include <catch2/catch_all.hpp>

// the fuzzer harness (tests/fuzzer/fuzz_harness.h): generate a program, ask lython what it
// did with it, save what failed. The mutation engine (tests/fuzzer/fuzz_mutate.h) breaks one of
// those programs in a known way and the diagnostic it must give
#include "fuzz_harness.h"
#include "fuzz_mutate.h"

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
//  * FUZZ_mutations — the generate-then-break half: a typed program that is clean is broken one
//    way at a time (tests/fuzzer/fuzz_mutate.cpp) and must fail with the diagnostic the
//    mutation names. The base must be clean, the mutant must differ from it, and a mutant whose
//    shape the program does not have is reported as a skip (a run where every mutant is skipped
//    fails)
//  * FUZZ_mutations_strict_cli — the same mutants through the CLI contract: `rvm::VM` with
//    `strict_sema` and a file name that is not `<...>`, what `lython rvm --strict` does
//  * FUZZ_mutations_corpus — the checked-in corpus of tests/fuzz/cases: the mutation semantics
//    pinned on one program, whatever the generator does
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
// the mutation engine (tests/fuzzer/fuzz_mutate.h)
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

// the seeds of the mutation sweep: typed programs that are clean (FUZZ_typed_programs walks
// 0..100), of which the mutations below have the shape of (a loop for `break_outside`, a call
// to a user function outside the `def` lines for `call_arity`). A program without the shape of
// a mutation is a skip, not a failure, so the set is only about the breadth of the sweep: the
// checked-in corpus of tests/fuzz/cases pins the semantics on one program whatever the
// generator does. `fuzzer typed_program --mutations --list -s <seed> -n 1` names the mutations
// a seed has the shape of, which is how the set below was chosen
constexpr int MUTATION_SEEDS[] = {0, 1, 2, 3, 12, 13, 19, 20, 26, 30, 33, 44, 47, 49, 90, 95};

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
    // the last line of `report_strict`: "<n> error(s) (--strict)"
    std::string text(error.formatted);
    std::size_t newline = text.rfind('\n');
    if (newline != std::string::npos) {
        std::string last = text.substr(newline + 1);
        result.errors    = last.empty() ? 0 : std::strtoul(last.c_str(), nullptr, 10);
    }
    return result;
}

// the codes a parser reports: their record is where the parser stopped, not on the line the
// mutation touched (the line of the record is the record's own, it is not computed here)
bool parser_record(String const& code) {
    return fuzz::parser_record(code);
}

// the note of a failing mutant: what was expected, what came, and how to give the mutant back
String mutation_note(Mutant const& mutant, Outcome const& outcome, Program const& base) {
    std::stringstream ss;
    ss << "mutation " << String(mutant.kind.c_str()) << " on " << String(base.rule.c_str())
       << " seed " << base.seed << " (line " << mutant.source_line << ": "
       << String(mutant.source_text.c_str()) << ")\nexpected " << String(mutant.code_expected.c_str())
       << " line " << mutant.line << ", got " << first_diagnostic(outcome);
    return String(ss.str());
}

// the mutant is written to the failure directory next to the program it came from, and the
// `fuzzer -r` command that gives that program back is reported
void info_mutant(Mutant const& mutant, Program const& base, String const& note) {
    std::error_code ec;
    std::string     dir = failure_dir();
    std::filesystem::create_directories(dir, ec);

    String name = String(mutant.kind.c_str()) + String("_") + String(base.rule.c_str()) + String("_")
                   + to_string(int(base.seed));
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

// the generate-then-break sweep: a typed program that is clean, broken one way at a time, must
// fail with the diagnostic the mutation names. The line of the expectation is the line of the
// MUTANT (`Mutant::line`), never a hand computation on the program it came from: the parser
// records carry their own line (`DiagnosticRange::of_token`), and a mutation that drops a line
// shifts every line after it.
TEST_CASE("FUZZ_mutations", "[fuzz]") {
    std::size_t checked = 0;
    std::size_t skipped = 0;

    for (unsigned seed: MUTATION_SEEDS) {
        Program base = fuzz::generate_program(String("typed_program"), seed, TYPED_DEPTH, TYPED_BUDGET);

        DYNAMIC_SECTION("typed_program seed " << seed) {
            // the base is valid: what `lython rvm --strict` would reject is not a base to break
            Outcome clean = fuzz::analyse(base);
            if (!clean.diagnostics.empty()) {
                info(base, save(base, String("the typed program is not clean, first record ")
                                          + first_diagnostic(clean)));
            }
            REQUIRE(clean.diagnostics.empty());

            for (Mutant const& mutant: fuzz::mutate(base)) {
                DYNAMIC_SECTION(String(mutant.kind.c_str())) {
                    if (!mutant.applied) {
                        // the generator did not write the shape the mutation needs: reported,
                        // not silently passed
                        INFO("skipped: the program has no line of the shape of "
                             + String(mutant.kind.c_str()));
                        skipped += 1;
                        continue;
                    }

                    // the mutant is a different program: a mutation that changed nothing would
                    // pass on the clean base
                    if (mutant.code == base.code) {
                        info_mutant(mutant, base, "the mutation did not change the program");
                    }
                    REQUIRE(mutant.code != base.code);

                    Outcome o = fuzz::analyse_text(mutant.code);
                    String  note = mutation_note(mutant, o, base);
                    // the mutant and the program it came from are written whatever the checks
                    // below say: a mutant refused for the wrong reason is the case to look at,
                    // and a note alone does not carry the program
                    info_mutant(mutant, base, note);

                    INFO("expected " + String(mutant.code_expected.c_str()) + " line "
                         + to_string(mutant.line) + ", got " + first_diagnostic(o));

                    // the mutant is refused: either it does not parse, or sema found an error
                    if (o.parsed && !has_blocking(o.diagnostics)) {
                        info_mutant(mutant, base, note + "\nthe mutant is accepted");
                    }
                    REQUIRE((!o.parsed || has_blocking(o.diagnostics)));

                    // ... with the diagnostic the mutation names, on the line it touched
                    if (o.code != mutant.code_expected) {
                        info_mutant(mutant, base, note);
                    }
                    REQUIRE(o.code == mutant.code_expected);

                    // the line of the record. A parser record (`E-syntax`, `E-indentation`,
                    // `E-tab`) is reported where the parser stopped, which is not the line the
                    // mutation touched (a dropped bracket is read at the end of the file, a
                    // re-indented statement at the line the block reads after it): the record
                    // carries its own line (`DiagnosticRange::of_token`) and that is the check,
                    // no hand computation on the mutant. A sema record is on the line of the
                    // statement that is wrong, and for `delete_definition` the record is the use
                    // that is now undefined, which is the line `Mutant::line` names
                    if (parser_record(mutant.code_expected)) {
                        // the record carries its own line, and a line of a program is a line of
                        // it: a record with no line at all is not a record of a place
                        if (o.lineno <= 0) {
                            info_mutant(mutant, base, note);
                        }
                        REQUIRE(o.lineno > 0);
                        // the record is on a line of the mutant, so the mutation did not
                        // produce a program the parser cannot place at all
                        if (o.lineno > int(std::count(mutant.code.begin(), mutant.code.end(),
                                                      '\n') + 1)) {
                            info_mutant(mutant, base, note);
                        }
                        REQUIRE(o.lineno <= int(std::count(mutant.code.begin(), mutant.code.end(),
                                                           '\n') + 1));
                    } else {
                        // the record is on the line the mutation touched. A mutation that drops
                        // a line shifts every line after it, so the line is a line of the
                        // MUTANT (`Mutant::line`), and the record of a `NameError` is the use
                        // that is now undefined, which is the line `Mutant::line` names
                        if (o.lineno != mutant.line) {
                            info_mutant(mutant, base, note);
                        }
                        REQUIRE(o.lineno == mutant.line);
                    }

                    // the wording is the check only for the two `SemaSyntaxError` messages
                    // (`'return' outside function`, `'break' outside loop`): every other code is
                    // the contract, the message of it is not
                    if (!mutant.fragment.empty()) {
                        if (o.message.find(mutant.fragment.data()) == String::npos) {
                            info_mutant(mutant, base, note);
                        }
                        REQUIRE(o.message.find(mutant.fragment.data()) != String::npos);
                    }
                    checked += 1;
                }
            }
        }
    }

    INFO("mutants checked: " + to_string(int(checked)) + ", skipped: " + to_string(int(skipped)));
    // a run where every mutant was skipped checked nothing and must fail
    if (checked == 0) {
        FAIL("every mutant was skipped, FUZZ_mutations checked nothing");
    }
}

// the same mutants through the CLI contract: `rvm::VM` with `strict_sema` and a file name that
// is not a `<...>` pseudo file, what `lython rvm --strict file.py` does (the `--strict` path of
// `report_strict`, src/rvm/vm.cpp). The mutants the parser refuses are not strict-checked (the
// compiler stops on the parse), the ones sema refuses are: the program is refused, the report
// names the file and the line, and it ends with "<n> error(s) (--strict)"
TEST_CASE("FUZZ_mutations_strict_cli", "[fuzz]") {
    std::size_t checked = 0;
    std::size_t skipped = 0;

    for (unsigned seed: MUTATION_SEEDS) {
        Program base = fuzz::generate_program(String("typed_program"), seed, TYPED_DEPTH, TYPED_BUDGET);

        DYNAMIC_SECTION("typed_program seed " << seed) {
            Outcome clean = fuzz::analyse(base);
            if (!clean.diagnostics.empty()) {
                info(base, save(base, String("the typed program is not clean, first record ")
                                          + first_diagnostic(clean)));
            }
            REQUIRE(clean.diagnostics.empty());

            for (Mutant const& mutant: fuzz::mutate(base)) {
                DYNAMIC_SECTION(String(mutant.kind.c_str())) {
                    if (!mutant.applied) {
                        INFO("skipped: the program has no line of the shape of "
                             + String(mutant.kind.c_str()));
                        skipped += 1;
                        continue;
                    }
                    REQUIRE(mutant.code != base.code);

                    Outcome o = fuzz::analyse_text(mutant.code);
                    if (!o.parsed) {
                        // the compiler stops on the parse: `lython rvm --strict file.py` never
                        // reaches the sema of a program that does not parse, so the mutants the
                        // parser refuses are not strict-checked here (FUZZ_mutations checks them)
                        INFO("skipped: the parser refuses the mutant, `rvm --strict` does not "
                             "reach its sema");
                        skipped += 1;
                        continue;
                    }
                    if (!has_blocking(o.diagnostics)) {
                        // the same base check as FUZZ_mutations: a mutant sema accepts here is a
                        // mutant the CLI would run
                        info_mutant(mutant, base, mutation_note(mutant, o, base)
                                                      + "\nthe mutant is accepted");
                    }
                    REQUIRE(has_blocking(o.diagnostics));

                    StrictOutcome strict = analyse_strict(mutant.code);
                    if (!strict.refused) {
                        info_mutant(mutant, base, mutation_note(mutant, o, base)
                                                      + "\n`rvm --strict` accepted the mutant");
                    }
                    REQUIRE(strict.refused);

                    // the report of `report_strict`: the file, the line of the first record, and
                    // the count of the errors
                    String prefix = String("fuzz_mutant.py:");
                    if (strict.formatted.find(prefix.data()) == String::npos) {
                        info_mutant(mutant, base, mutation_note(mutant, o, base)
                                                      + "\nstrict report:\n" + strict.formatted);
                    }
                    REQUIRE(strict.formatted.find(prefix.data()) != String::npos);

                    if (o.lineno > 0) {
                        String where = prefix + String(std::to_string(o.lineno).c_str())
                                        + String(": ");
                        if (strict.formatted.find(where.data()) == String::npos) {
                            info_mutant(mutant, base, mutation_note(mutant, o, base)
                                                          + "\nstrict report:\n" + strict.formatted);
                        }
                        REQUIRE(strict.formatted.find(where.data()) != String::npos);
                    }

                    if (count_blocking(o.diagnostics) != strict.errors) {
                        info_mutant(mutant, base, mutation_note(mutant, o, base)
                                                      + "\nstrict report:\n" + strict.formatted);
                    }
                    REQUIRE(strict.errors == count_blocking(o.diagnostics));
                    checked += 1;
                }
            }
        }
    }

    INFO("mutants checked: " + to_string(int(checked)) + ", skipped: " + to_string(int(skipped)));
    if (checked == 0) {
        FAIL("every mutant was skipped, FUZZ_mutations_strict_cli checked nothing");
    }
}

// the checked-in corpus (tests/fuzz/cases/mutation_corpus.txt): one small program and, per
// mutation, the code, the line and the fragment the mutation must give. The mutation semantics
// are pinned here even if the generator changes; the seeded sweep above is the breadth. A line
// of the corpus whose code is "-" says the mutation is not applied to the program (the program
// has no line of that shape) and is checked as a skip
TEST_CASE("FUZZ_mutations_corpus", "[fuzz]") {
    std::filesystem::path cases = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "fuzz" / "cases";

    MutationSource source = fuzz::read_case(String((cases / "mutation_base.py").string().c_str()));
    DYNAMIC_SECTION("mutation_base.py") {
        if (source.code.empty()) {
            FAIL("tests/fuzz/cases/mutation_base.py was not read");
        }
        REQUIRE(!source.code.empty());

        // the base is valid
        Outcome clean = fuzz::analyse_text(source.code);
        if (!clean.diagnostics.empty()) {
            FAIL("the corpus program is not clean: " + first_diagnostic(clean));
        }
        REQUIRE(clean.diagnostics.empty());

        std::ifstream corpus((cases / "mutation_corpus.txt").string());
        if (!corpus.is_open()) {
            FAIL("tests/fuzz/cases/mutation_corpus.txt was not opened");
        }
        REQUIRE(corpus.is_open());

        std::size_t checked = 0;
        std::size_t skipped = 0;
        std::string line;
        while (std::getline(corpus, line)) {
            // the comment of a line is what the fields mean (the head of the file); a line
            // whose first field is a mutation name is a case
            std::string first_field;
            {
                std::istringstream head(line);
                head >> first_field;
            }
            if (first_field.empty() || first_field[0] == '#') {
                continue;
            }
            // the fields are separated by whitespace, the last one (the fragment) holds the
            // rest of the line: a fragment may hold spaces ('return' outside function)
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
            // the line of a record of the parser is where the parser stopped, not the line the
            // mutation touched: the corpus says "-" and the check is that the record has a line
            // of the mutant (the seeded sweep of FUZZ_mutations checks it against the record)
            bool line_of_record = line_text == "-";

            fuzz::Mutation mutation = fuzz::Mutation::Count;
            for (int i = 0; i < int(fuzz::Mutation::Count); i++) {
                if (kind == fuzz::mutation_name(fuzz::Mutation(i))) {
                    mutation = fuzz::Mutation(i);
                }
            }

            DYNAMIC_SECTION(kind) {
                if (mutation == fuzz::Mutation::Count) {
                    FAIL("the corpus names a mutation that does not exist: " + kind);
                }
                Mutant mutant = fuzz::mutate(source, mutation);

                if (code == String("-")) {
                    // the corpus says the mutation does not apply: it must not
                    if (mutant.applied) {
                        FAIL(kind + " is applied to the corpus program, the corpus says it is "
                                    "not");
                    }
                    skipped += 1;
                    continue;
                }

                if (!mutant.applied) {
                    FAIL(kind + " is not applied to the corpus program, the corpus expects "
                         + code + "; the program is\n" + String(source.code.c_str())
                         + "\nthe mutation is " + String(mutant.kind.c_str())
                         + " on the line " + to_string(mutant.source_line));
                }
                REQUIRE(mutant.applied);
                REQUIRE(mutant.code != source.code);

                if (mutant.kind != kind) {
                    FAIL("the corpus names " + kind + ", the mutation is " + mutant.kind);
                }
                REQUIRE(mutant.kind == kind);

                Outcome o = fuzz::analyse_text(mutant.code);
                INFO("expected " + code + " line " + line_text + ", got " + first_diagnostic(o));

                REQUIRE((!o.parsed || has_blocking(o.diagnostics)));
                REQUIRE(o.code == code);
                if (line_of_record) {
                    // a record of the parser: its own line, a line of the mutant
                    REQUIRE(o.lineno > 0);
                    REQUIRE(o.lineno <= int(std::count(mutant.code.begin(), mutant.code.end(),
                                                       '\n') + 1));
                } else {
                    int expect_line = std::atoi(std::string(line_text.data(), line_text.size()).c_str());
                    REQUIRE(o.lineno == expect_line);
                }

                if (!name.empty()) {
                    if (mutant.name != name) {
                        FAIL("the corpus expects the name " + name + ", the mutation touched "
                             + mutant.name);
                    }
                    REQUIRE(mutant.name == name);
                }
                if (!fragment.empty()) {
                    std::string text(o.message.data(), o.message.size());
                    REQUIRE(text.find(std::string(fragment.data(), fragment.size())) != std::string::npos);
                }
                checked += 1;
            }
        }

        INFO("corpus mutants checked: " + to_string(int(checked)) + ", skipped: "
             + to_string(int(skipped)));
        if (checked == 0) {
            FAIL("every mutant of the corpus was skipped");
        }
    }
}