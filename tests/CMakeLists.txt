#
# issue: what if *_test need a specific library ?
#

# Includes
INCLUDE_DIRECTORIES(../src)
INCLUDE(CTest)
# INCLUDE_DIRECTORIES(../dependencies/catch2/single_include)

ADD_DEFINITIONS(-DWITH_LOG=${WITH_LOG})
ADD_DEFINITIONS(-DWITH_LIBUV=${WITH_LIBUV})

# Testing utility
ADD_LIBRARY(liblythontest cases_sample.cpp libtest.cpp)
TARGET_LINK_LIBRARIES(liblythontest Catch2::Catch2 liblython liblogging)

SET(TEST_LIBRARIES
  Catch2::Catch2
  liblython
  liblythontooling
  liblogging
  liblythontest
)


# ADD_EXECUTABLE(export export.cpp ${TEST_HEADERS})
# TARGET_LINK_LIBRARIES(export ${TEST_LIBRARIES})
  

# the grammar fuzzer: the grammar and the harness in a library (the `--check` triage of the
# generate-then-break tests link it too), the `fuzzer` command line alone in its own file
ADD_LIBRARY(liblythonfuzz STATIC
  fuzzer/fuzz_harness.cpp
  fuzzer/fuzz_mutate.cpp
  fuzzer/gr_expression.cpp
  fuzzer/gr_statement.cpp
  fuzzer/gr_pattern.cpp
  fuzzer/gr_mod.cpp
  fuzzer/gr_xml.cpp
  fuzzer/gr_typed.cpp
)
TARGET_LINK_LIBRARIES(liblythonfuzz liblython liblogging)
TARGET_INCLUDE_DIRECTORIES(liblythonfuzz PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/fuzzer)

ADD_EXECUTABLE(fuzzer
  fuzzer/libtest_fuzzer_main.cpp
  ${TEST_HEADERS}
)
TARGET_LINK_LIBRARIES(fuzzer liblythonfuzz ${TEST_LIBRARIES})

# the seeded differential tests of the fuzzer (tests/fuzz_test.cpp): the programs the grammar
# writes must pass (the typed rule), must parse (the untyped one), and must survive the whole
# pipeline. The ctest is `fuzz` and the label is `fuzz` too, so `ctest -L fuzz` runs it alone
# (`ctest -R fuzz` also matches `lython_fmt_fuzz`, whose name only holds the word, and `ctest -R
# "^fuzz$"` the new test alone). FUZZ_round_trip is in the binary and fails on master on purpose
# (two printer bugs the grammar writes hit on most seeds, reported to the project); it is tagged
# `[!shouldfail]` in the source, so the binary exits 0 while it fails and this ctest turns red the
# moment the printer is fixed -- that is when the tag comes off.
#
# The eight seeds of `module` round trip since the constants of a tree are compared by
# Value::operator== (src/ast/values/value.cpp, src/ast/ops/equality.cpp): `equal` reads the values
# of the types it did not know, and the two printer bugs above were the only difference left. The
# tag is off in the source, as the note above says it would be.
#
# fuzz_main.cpp is the main of THIS binary only: it reads `--seed-base` / `--count` off the
# command line before Catch2 sees them (docs/fuzzing.rst, "The seeds, the ctests and the long
# sweep"). tests/main.cpp -- every other test binary -- is untouched by construction, and no weak
# symbol is needed: MSVC, which builds these tests on Windows, does not have one.
ADD_EXECUTABLE(fuzz_test fuzz_main.cpp fuzz_test.cpp ${TEST_HEADERS})
TARGET_LINK_LIBRARIES(fuzz_test liblythonfuzz ${TEST_LIBRARIES})
ADD_DEPENDENCIES(fuzz_test liblython liblogging liblythonfuzz)
IF(WITH_COVERAGE)
  ADD_DEPENDENCIES(coverage fuzz_test)
ENDIF()
ADD_TEST(
  NAME fuzz
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fuzz_test)
SET_TESTS_PROPERTIES(fuzz PROPERTIES TIMEOUT 120 LABELS fuzz)

# the mutation sweep alone: FUZZ_mutations walks every mutation over every seeded program,
# FUZZ_mutations_strict_cli runs the same mutants through the CLI contract and
# FUZZ_mutations_corpus pins them on tests/fuzz/cases/mutation_base.py, so one of them can be
# run by itself while `fuzz` keeps the whole binary. One ctest per case, so a failure names the
# case that broke; a run that wants all three asks for them in one comma-separated case spec
# (`fuzz_test "FUZZ_mutations,FUZZ_mutations_strict_cli,FUZZ_mutations_corpus"`), Catch2's `-c`
# being the section filter, not the case selector
ADD_TEST(
  NAME fuzz.mutations
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fuzz_test FUZZ_mutations)
SET_TESTS_PROPERTIES(fuzz.mutations PROPERTIES TIMEOUT 120 LABELS fuzz)
ADD_TEST(
  NAME fuzz.mutations.strict_cli
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fuzz_test FUZZ_mutations_strict_cli)
SET_TESTS_PROPERTIES(fuzz.mutations.strict_cli PROPERTIES TIMEOUT 120 LABELS fuzz)
ADD_TEST(
  NAME fuzz.mutations.corpus
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fuzz_test FUZZ_mutations_corpus)
SET_TESTS_PROPERTIES(fuzz.mutations.corpus PROPERTIES TIMEOUT 120 LABELS fuzz)

# the long sweep: the same binary over 2000 seeds starting at 100000 of every sweep (`typed_program`,
# `module`, the mutation sweep), so it walks seeds the CI set (0..100, the eight of `module`, the
# sixteen of the mutation sweep) never touched. It is a CUSTOM TARGET and never a ctest: a 2000
# seed sweep takes minutes and would make the CI run depend on how long a machine takes. `make fuzz-long` (the hand written Makefile at the root) runs the ctest
# first and then this; see docs/fuzzing.rst, "The seeds, the ctests and the long sweep". The
# failures land in <LY_FUZZ_DIR> (fuzz_failures/ next to the binary by default), each with its
# `.path`, which is what a ticket about a crash carries. FUZZ_SEED_BASE / FUZZ_COUNT are cache
# variables of their own (`cmake -B build/build/Debug -DFUZZ_COUNT=200`)
SET(FUZZ_SEED_BASE "100000" CACHE STRING "the first seed of the fuzz-long sweep")
SET(FUZZ_COUNT "2000" CACHE STRING "how many seeds of each sweep fuzz-long walks")
ADD_CUSTOM_TARGET(fuzz-long
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fuzz_test
          --seed-base ${FUZZ_SEED_BASE} --count ${FUZZ_COUNT}
  DEPENDS fuzz_test
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  COMMENT "the long fuzz sweep: ${FUZZ_COUNT} seeds from ${FUZZ_SEED_BASE} (not a ctest)")
 
ADD_EXECUTABLE(garbage 
  garbage.cpp
)
TARGET_LINK_LIBRARIES(garbage libos)

ADD_EXECUTABLE(docgen 
  docgen.cpp
)
TARGET_LINK_LIBRARIES(docgen liblython liblogging)
 

# Add your test to CMAKE
# to run all tests run 'make test'
MACRO(TEST_MACRO NAME PATH)
  ADD_EXECUTABLE(${NAME}_test main.cpp ${PATH}/${NAME}_test.cpp ${TEST_HEADERS} ${EXTRA})
  TARGET_LINK_LIBRARIES(${NAME}_test ${TEST_LIBRARIES})
  ADD_DEPENDENCIES(${NAME}_test liblython liblogging liblythontest)

  IF(WITH_COVERAGE)
    ADD_DEPENDENCIES(coverage ${NAME}_test)
  ENDIF()

  ADD_TEST(
    NAME ${NAME}
    WORKING_DIRECTORY .
    COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${NAME}_test ${ARGN})
ENDMACRO(TEST_MACRO)

# the slow test cases (tagged [parts], excluded from the ctest of their file) are split in Catch2
# sections: one ctest per section, <name>.<case>.<section>, keeps each well under the 60s
# per-test timeout of CI (and the sanitized builds fast enough). A `-c <section>` that names no
# section fails the test case (require_section / require_a_section_ran of tests/libtest.h): the
# parts of a case are also checked by the case itself (the numbered parts REQUIRE their count)
MACRO(TEST_PARTS NAME CASE)
  FOREACH(PART ${ARGN})
    ADD_TEST(
      NAME ${NAME}.${CASE}.${PART}
      WORKING_DIRECTORY .
      COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${NAME}_test ${CASE} -c ${PART})
  ENDFOREACH()
ENDMACRO(TEST_PARTS)


# add test here
# file_name_test.cpp ==> CBTEST_MACRO(file_name)
TEST_MACRO(logging .)
TEST_MACRO(trie .)
TEST_MACRO(mode .)
# sema over every tests/rvm program is a ctest of its own: sema.<name> (SEMA_rvm_programs)
# `lython lint` (src/cli/commands/linter.cpp) is a command of the CLI, not of liblython: the test
# that runs it (SEMA_Lint_Logs) compiles its source and links argparse (the `lython` executable
# does the same, src/CMakeLists.txt)
FIND_PACKAGE(argparse REQUIRED)
SET(EXTRA "${CMAKE_SOURCE_DIR}/src/cli/commands/linter.cpp"
          "${CMAKE_SOURCE_DIR}/src/cli/mode_options.cpp")
TEST_MACRO(sema . "~SEMA_rvm_programs")
SET(EXTRA "")
TARGET_LINK_LIBRARIES(sema_test argparse::argparse)
TEST_MACRO(anf .)
TEST_MACRO(comptime .)
TEST_MACRO(lexer .)
TEST_MACRO(parser .)
TEST_MACRO(equality .)
TEST_MACRO(pool .)
TEST_MACRO(utilities .)
TEST_MACRO(attribute .)
TEST_MACRO(doctest .)
TEST_MACRO(vm .)
# every tests/rvm/<name>.py program is three ctests of its own (each ctest has the 60s timeout
# of CI): rvm.<name>, rvm_gc_stress.<name> and rvm_no_fold.<name> run one section (-c) of
# RVM_programs / RVM_programs_gc_stress / RVM_programs_no_fold (without the constant folding);
# `rvm` runs the other test cases. `rvm_test RVM_programs` still runs all the programs at once.
TEST_MACRO(rvm . "~RVM_programs" "~RVM_programs_gc_stress" "~RVM_programs_no_fold" "~[parts]")
TEST_PARTS(rvm RVM_gc_in_native_callbacks part0 part1 part2)
TEST_PARTS(rvm RVM_asyncio_loop_backends
  asyncio_module asyncio_wait_timeout asyncio_channels threads_asyncio asyncio_streams errors)
FILE(GLOB RVM_PROGRAMS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/rvm/*.py)
FOREACH(RVM_PROGRAM ${RVM_PROGRAMS})
  GET_FILENAME_COMPONENT(RVM_PROGRAM_NAME ${RVM_PROGRAM} NAME_WE)
  ADD_TEST(
    NAME rvm.${RVM_PROGRAM_NAME}
    WORKING_DIRECTORY .
    COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/rvm_test "RVM_programs" -c ${RVM_PROGRAM_NAME})
  ADD_TEST(
    NAME rvm_gc_stress.${RVM_PROGRAM_NAME}
    WORKING_DIRECTORY .
    COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/rvm_test "RVM_programs_gc_stress" -c ${RVM_PROGRAM_NAME})
  ADD_TEST(
    NAME rvm_no_fold.${RVM_PROGRAM_NAME}
    WORKING_DIRECTORY .
    COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/rvm_test "RVM_programs_no_fold" -c ${RVM_PROGRAM_NAME})
  SET_TESTS_PROPERTIES(rvm.${RVM_PROGRAM_NAME} rvm_gc_stress.${RVM_PROGRAM_NAME}
    rvm_no_fold.${RVM_PROGRAM_NAME} PROPERTIES LABELS rvm_programs)
  ADD_TEST(
    NAME sema.${RVM_PROGRAM_NAME}
    WORKING_DIRECTORY .
    COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/sema_test "SEMA_rvm_programs" -c ${RVM_PROGRAM_NAME})
  SET_TESTS_PROPERTIES(sema.${RVM_PROGRAM_NAME} PROPERTIES LABELS sema_programs)
  # without the standard library (lib/): the output of CPython or a ModuleNotFoundError of a
  # library module (rvm_library_test.cpp)
  ADD_TEST(
    NAME rvm_core.${RVM_PROGRAM_NAME}
    WORKING_DIRECTORY .
    COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/rvm_library_test "RVM_programs_without_library" -c ${RVM_PROGRAM_NAME})
  SET_TESTS_PROPERTIES(rvm_core.${RVM_PROGRAM_NAME} PROPERTIES LABELS rvm_core_programs)
  # the programs that start threads or wake event loops from other threads
  IF(RVM_PROGRAM_NAME MATCHES "^(threads_|asyncio_)")
    SET_PROPERTY(TEST rvm.${RVM_PROGRAM_NAME} rvm_gc_stress.${RVM_PROGRAM_NAME}
      rvm_no_fold.${RVM_PROGRAM_NAME} rvm_core.${RVM_PROGRAM_NAME} APPEND PROPERTY LABELS threads)
  ENDIF()
ENDFOREACH()
# a `-c` that names no section fails the test case: Catch2 runs no section of the test case and
# the run would exit 0 (a typo in a hand written filter went unnoticed). The ctests above are
# generated from the glob of tests/rvm/*.py, so they cannot name a program that is not there; this
# one is the hand written filter, run on purpose with a name that is not a program. WILL_FAIL:
# ctest passes only while the binary exits non-zero, i.e. only while the guard works
ADD_TEST(
  NAME rvm_test.unknown_section
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/rvm_test "RVM_programs" -c lython_no_such_program)
SET_TESTS_PROPERTIES(rvm_test.unknown_section PROPERTIES WILL_FAIL TRUE)
TEST_MACRO(rvm_library . "~RVM_programs_without_library")
TEST_MACRO(rvm_threads . "~[parts]")
TEST_PARTS(rvm_threads RVM_concurrent_vms part0 part1 part2 part3 part4)
TEST_PARTS(rvm_threads RVM_concurrent_vms_gc_stress part0 part1 part2 part3 part4)
# the line and branch coverage of the register VM (src/rvm/coverage.h): the programs are under
# tests/coverage/, not under tests/rvm/ (every tests/rvm/*.py is compared against CPython and
# spawns five ctests)
TEST_MACRO(rvm_coverage . "~RVM_coverage_concurrent")
ADD_TEST(NAME rvm_coverage.concurrent WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/rvm_coverage_test RVM_coverage_concurrent)
SET_TESTS_PROPERTIES(rvm_coverage.concurrent PROPERTIES LABELS threads)
TEST_MACRO(rvm_capabilities .)
# the thread cases of the sandbox (tagged [threads]) are a ctest of their own, labelled threads,
# so the tsan job (ctest -L threads) runs them
TEST_MACRO(rvm_sandbox . "~[threads]")
ADD_TEST(NAME rvm_sandbox.threads WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/rvm_sandbox_test "[threads]")
SET_TESTS_PROPERTIES(rvm_sandbox.threads PROPERTIES LABELS threads)
# the MCP server: the analysis cache of `--root` (src/mcp/workspace) and its tools
# (src/mcp/tools). LY_MCP_FIXTURE is the source tree, so the test reads the same fixture
# (tests/mcp/proj) as the `lython_mcp` ctest
TEST_MACRO(mcp .)
TARGET_COMPILE_DEFINITIONS(mcp_test PRIVATE LY_MCP_FIXTURE="${CMAKE_SOURCE_DIR}/tests/mcp")
TEST_MACRO(meta .)
TEST_MACRO(value .)
TEST_MACRO(complexity .)
TEST_MACRO(ast_json .)
TEST_MACRO(garbage .)
TEST_MACRO(array stdlib)

# the language server protocol of `lython lsp` (the positions, the documents, the hover), on top
# of the VM-free libraries and of sema
ADD_EXECUTABLE(lsp_test lsp_main.cpp lsp_test.cpp ${TEST_HEADERS})
TARGET_LINK_LIBRARIES(lsp_test Catch2::Catch2 liblython_lsp liblython liblogging)
ADD_DEPENDENCIES(lsp_test liblython liblogging liblython_lsp)
IF(UNIX AND WITH_COVERAGE)
  ADD_DEPENDENCIES(coverage lsp_test)
ENDIF()
ADD_TEST(NAME lsp WORKING_DIRECTORY . COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lsp_test)

if (WITH_LLVM)
  TEST_MACRO(llvm .)
  ADD_DEFINITIONS(-DWITH_LLVM=${WITH_LLVM})
  ADD_DEFINITIONS(-DWITH_LLVM_CODEGEN=${WITH_LLVM})
endif()
 
MACRO(STDLIB_TEST_MACRO NAME)
  ADD_EXECUTABLE(${NAME}_test standalone_main.cpp ${NAME}_test.cpp ${TEST_HEADERS})
  TARGET_LINK_LIBRARIES(${NAME}_test Catch2::Catch2 stblyb ${LIBRARIES})
  ADD_DEPENDENCIES(${NAME}_test stblyb)
 
  IF(UNIX AND WITH_COVERAGE)
    ADD_DEPENDENCIES(coverage ${NAME}_test)
  ENDIF()

  ADD_TEST(
    NAME ${NAME}
    WORKING_DIRECTORY .
    COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${NAME}_test)
ENDMACRO(STDLIB_TEST_MACRO)

STDLIB_TEST_MACRO(hashtable)

# the buffer classes alone (src/buffer), without the VM
ADD_EXECUTABLE(buffer_test standalone_main.cpp buffer_test.cpp)
TARGET_LINK_LIBRARIES(buffer_test Catch2::Catch2 libbuffer)
IF(UNIX AND WITH_COVERAGE)
  ADD_DEPENDENCIES(coverage buffer_test)
ENDIF()
ADD_TEST(NAME buffer WORKING_DIRECTORY . COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/buffer_test)

# the json functions and document alone (src/json), without the VM
ADD_EXECUTABLE(json_test standalone_main.cpp json_test.cpp)
TARGET_LINK_LIBRARIES(json_test Catch2::Catch2 libjson)
IF(UNIX AND WITH_COVERAGE)
  ADD_DEPENDENCIES(coverage json_test)
ENDIF()
ADD_TEST(NAME json WORKING_DIRECTORY . COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/json_test)

# the JSON-RPC 2.0 transport alone (src/jsonrpc), without the VM
ADD_EXECUTABLE(jsonrpc_test standalone_main.cpp jsonrpc_test.cpp)
TARGET_LINK_LIBRARIES(jsonrpc_test Catch2::Catch2 libjsonrpc)
IF(UNIX AND WITH_COVERAGE)
  ADD_DEPENDENCIES(coverage jsonrpc_test)
ENDIF()
ADD_TEST(NAME jsonrpc WORKING_DIRECTORY . COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/jsonrpc_test)

# The tooling queries: they need the index, the analyser that built it and the JSON of the
# results the MCP tools return.
ADD_EXECUTABLE(tooling_query_test tooling_query_test.cpp)
TARGET_LINK_LIBRARIES(tooling_query_test liblythontooling liblogging Catch2::Catch2WithMain)
add_test(NAME tooling_query COMMAND tooling_query_test)
IF(UNIX AND WITH_COVERAGE)
  ADD_DEPENDENCIES(coverage tooling_query_test)
ENDIF()

# the code query library alone (src/tooling): the modules, the symbol table, the call graph
TEST_MACRO(tooling .)

# the regular expression engine alone (src/regex), without the VM
ADD_EXECUTABLE(regex_test standalone_main.cpp regex_test.cpp)
TARGET_LINK_LIBRARIES(regex_test Catch2::Catch2 libregex)
IF(UNIX AND WITH_COVERAGE)
  ADD_DEPENDENCIES(coverage regex_test)
ENDIF()
ADD_TEST(NAME regex WORKING_DIRECTORY . COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/regex_test)

#
# CLI
#
ADD_TEST(
  NAME lython_internal
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython internal --file ${CMAKE_SOURCE_DIR}/code/python_test.ly
)

# fmt reformats the file it is given, not stdin (stdin holds other code)
ADD_TEST(
  NAME lython_fmt
  WORKING_DIRECTORY .
  COMMAND sh -c "printf 'y=2\\n' | \"$0\" fmt \"$1\""
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/fmt_input.ly
)
SET_TESTS_PROPERTIES(lython_fmt PROPERTIES
  PASS_REGULAR_EXPRESSION "x = 1\nprint\\(x\\)"
  FAIL_REGULAR_EXPRESSION "y = 2")

# fmt keeps the comments inside brackets: the call is printed one argument per line
ADD_TEST(
  NAME lython_fmt_comments
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython fmt ${CMAKE_SOURCE_DIR}/tests/cli/fmt_comments.ly
)
SET_TESTS_PROPERTIES(lython_fmt_comments PROPERTIES
  PASS_REGULAR_EXPRESSION "f\\(\n    a,  # why\n    b,\n\\)")

# fmt --inplace writes the reformatted code back to the file (fmt prints nothing of it), the
# file prints the same again; a file with a syntax error is left as it is
ADD_TEST(
  NAME lython_fmt_inplace
  WORKING_DIRECTORY .
  COMMAND sh -c "cp \"$1\" fmt_inplace.ly && \"$0\" fmt --inplace fmt_inplace.ly > fmt_inplace.out && ! grep -q 'a,  # why' fmt_inplace.out && cp fmt_inplace.ly fmt_inplace.1.ly && \"$0\" fmt --inplace fmt_inplace.ly > /dev/null && cmp fmt_inplace.ly fmt_inplace.1.ly && cat fmt_inplace.ly"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/fmt_comments.ly
)
SET_TESTS_PROPERTIES(lython_fmt_inplace PROPERTIES
  PASS_REGULAR_EXPRESSION "^f\\(\n    a,  # why\n    b,\n\\)\n$")
ADD_TEST(
  NAME lython_fmt_inplace_error
  WORKING_DIRECTORY .
  COMMAND sh -c "cp \"$1\" fmt_inplace_error.ly && \"$0\" fmt --inplace fmt_inplace_error.ly; cmp fmt_inplace_error.ly \"$1\" && echo unchanged"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/syntax_error.ly
)
SET_TESTS_PROPERTIES(lython_fmt_inplace_error PROPERTIES
  PASS_REGULAR_EXPRESSION "SyntaxError.*unchanged")

# fmt --fuzz reformats stdin
ADD_TEST(
  NAME lython_fmt_fuzz
  WORKING_DIRECTORY .
  COMMAND sh -c "printf 'y=2\\n' | \"$0\" fmt --fuzz \"$1\""
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/fmt_input.ly
)
SET_TESTS_PROPERTIES(lython_fmt_fuzz PROPERTIES
  PASS_REGULAR_EXPRESSION "y = 2"
  FAIL_REGULAR_EXPRESSION "x = 1")
# fmt --tokens: the token based reformat (no parsing, the syntax error is printed back)
ADD_TEST(
  NAME lython_fmt_tokens
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython fmt --tokens ${CMAKE_SOURCE_DIR}/tests/cli/syntax_error.ly
)
SET_TESTS_PROPERTIES(lython_fmt_tokens PROPERTIES
  PASS_REGULAR_EXPRESSION "x = = 2"
  FAIL_REGULAR_EXPRESSION "SyntaxError")
# fmt prints the AST of a file with a syntax error (its invalid statements as written), not
# with --no-dump
ADD_TEST(
  NAME lython_fmt_dump
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython fmt ${CMAKE_SOURCE_DIR}/tests/cli/syntax_error.ly
)
SET_TESTS_PROPERTIES(lython_fmt_dump PROPERTIES
  PASS_REGULAR_EXPRESSION "SyntaxError.*# a syntax error, its message names this file\nx = = 2")
ADD_TEST(
  NAME lython_fmt_no_dump
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython fmt --no-dump ${CMAKE_SOURCE_DIR}/tests/cli/syntax_error.ly
)
SET_TESTS_PROPERTIES(lython_fmt_no_dump PROPERTIES
  PASS_REGULAR_EXPRESSION "SyntaxError"
  FAIL_REGULAR_EXPRESSION "# a syntax error")
# the text of the diagnostics of `lython lint`: a sema error that points at a statement alone
# (`import nope`) prints the statement and no caret, a parsing error prints the source line as
# written (not the text of the half built node) and the location of the compiler
ADD_TEST(
  NAME lython_lint_text
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/lint_text.ly
)
SET_TESTS_PROPERTIES(lython_lint_text PROPERTIES
  PASS_REGULAR_EXPRESSION "Parsing error messages \\(1\\)\n[^\n]*File \"[^\"]*tests/cli/lint_text.ly\", line 2[^\n]*\n[^\n]*    \|x = = 2\n[^\n]*    \|    \^\n[^\n]*SyntaxError: Expected an expression\n[^\n]*\n[^\n]*File \"[^\"]*tests/cli/lint_text.ly\", line 3, in <module>\n    \|import nope\nModuleNotFoundError: No module named 'nope'\n\nstatus=1")

# the dial of the analysis (docs/mode.rst): the same file fails in lython mode and passes in
# python mode, where the lython rules are not reported
ADD_TEST(
  NAME lython_lint_mode_python
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint --mode lython \"$1\" >/dev/null 2>&1; echo lython=$?; \"$0\" lint --mode python \"$1\"; echo python=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/mode_lython_only.py
)
SET_TESTS_PROPERTIES(lython_lint_mode_python PROPERTIES
  PASS_REGULAR_EXPRESSION "lython=1\npython=0")

# the pyproject.toml of the project (tests/cli/mode_pyproject.toml, [tool.lython] mode = "python")
# is read by `lython lint`: the file of the project passes without any option on the command line,
# and --no-pyproject makes it fail again. The project is a copy of the two files in a directory of
# the build tree: the repository itself has a pyproject.toml of its own, and the nearest one wins
ADD_TEST(
  NAME lython_lint_mode_pyproject
  WORKING_DIRECTORY .
  COMMAND sh -c "mkdir -p proj; cp \"$1\" proj/pyproject.toml; cp \"$2\" proj/a.py; \"$0\" lint proj/a.py; echo pyproject=$?; \"$0\" lint --no-pyproject proj/a.py >/dev/null 2>&1; echo no_pyproject=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
    ${CMAKE_SOURCE_DIR}/tests/cli/mode_pyproject.toml
    ${CMAKE_SOURCE_DIR}/tests/cli/mode_pyproject.py
)
SET_TESTS_PROPERTIES(lython_lint_mode_pyproject PROPERTIES
  PASS_REGULAR_EXPRESSION "pyproject=0\nno_pyproject=1")

# the `# lython:` pragma of the file names the mode of the analysis, but the command line is the
# last rung of the dial: `--mode lython` beats the pragma of the file
ADD_TEST(
  NAME lython_lint_mode_pragma
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint \"$1\"; echo pragma=$?; \"$0\" lint --mode lython \"$1\" >/dev/null 2>&1; echo command_line=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/mode_pragma.py
)
SET_TESTS_PROPERTIES(lython_lint_mode_pragma PROPERTIES
  PASS_REGULAR_EXPRESSION "pragma=0\ncommand_line=1")

# --disable-code is a display choice, applied at the consumer boundary (docs/mode.rst): the record
# of a dropped code is not shown, and a file whose only diagnostic is dropped passes
ADD_TEST(
  NAME lython_lint_disable_code
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint --quiet --disable-code E-lython-redeclared \"$1\"; echo disabled=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/mode_lython_only.py
)
SET_TESTS_PROPERTIES(lython_lint_disable_code PROPERTIES
  PASS_REGULAR_EXPRESSION "disabled=0")

# two dial options in a row: the tokens of `--mode` are taken out of the command line before the
# parser sees them, and the option that follows must not be read as their value
ADD_TEST(
  NAME lython_lint_mode_then_code
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint --mode python --enable-code E-nothing \"$1\"; echo pair=$?; \"$0\" lint --mode python --feature xml \"$1\"; echo feature=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/mode_lython_only.py
)
SET_TESTS_PROPERTIES(lython_lint_mode_then_code PROPERTIES
  PASS_REGULAR_EXPRESSION "pair=0\nfeature=0")

# a bad --mode is a usage error: every command that carries the dial reports it the way cli.cpp
# reports an option it cannot parse -- on stderr, exit status 2
ADD_TEST(
  NAME lython_lint_bad_mode
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint --mode bogus \"$1\" 2>/dev/null; echo lint=$?; \"$0\" fmt --mode bogus \"$1\" >/dev/null 2>&1; echo fmt=$?; \"$0\" complexity --mode bogus \"$1\" >/dev/null 2>&1; echo complexity=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/mode_lython_only.py
)
SET_TESTS_PROPERTIES(lython_lint_bad_mode PROPERTIES
  PASS_REGULAR_EXPRESSION "lint=2\nfmt=2\ncomplexity=2")

# repl with its input from a pipe: the statements are executed until the end of the input,
# backslashes, open brackets and blocks continue on the next lines
ADD_TEST(
  NAME lython_repl
  WORKING_DIRECTORY .
  COMMAND sh -c "cat \"$1\" | \"$0\" repl"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/repl_input.ly
)
SET_TESTS_PROPERTIES(lython_repl PROPERTIES
  PASS_REGULAR_EXPRESSION "1\n3\n\\[3, 3\\]\nyes no\nthree\n\\['a', 'b'\\]\nfive\n5\nTraceback[^\n]*\n[^\n]*\nNameError: name 'undefined' is not defined\nafter the error"
  FAIL_REGULAR_EXPRESSION "SyntaxError")

# the servers speak JSON-RPC 2.0 over stdio: the framed replies are the only thing written to
# stdout (the logs go to stderr), for both framings. The body of the LSP message is 40 bytes
ADD_TEST(
  NAME lython_lsp
  WORKING_DIRECTORY .
  COMMAND sh -c "printf 'Content-Length: 40\\r\\n\\r\\n{\"jsonrpc\":\"2.0\",\"method\":\"ping\",\"id\":1}' | \"$0\" lsp"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_lsp PROPERTIES
  PASS_REGULAR_EXPRESSION "Content-Length: [0-9]+

\{\"jsonrpc\":\"2\.0\",\"id\":1,\"result\":null\}"
  # the brackets of the error marker are escaped: an unescaped \[E\] is the character class of
  # CMake, which would match any capital E of the output
  FAIL_REGULAR_EXPRESSION "\\[E\\]|Traceback")

# the MCP server on stdio: the request script of tests/mcp/mcp_stdio.sh piped into the binary, its
# stdout compared with the expected replies of tests/mcp/mcp_stdio_expected.py. The script holds one
# line of every case: initialize, a notification (no reply), tools/list, ping, a line that is not
# JSON, a line over the 16 MiB cap (one InvalidRequest, the server stays up and the lines after it
# are answered), an unknown method, an id of null (a request, answered) and a message that is not a
# message of the protocol (no reply). The script ends with a request, so the server only ends
# (status 0) when the input is closed.
#
# The server runs on the fixture of tests/mcp/proj (`--root`): the tools/list reply is the table of
# the tools and the tools/call replies are the diagnostics of that fixture (six files: one clean,
# one that does not parse, one importing a module that is not there, one package module, one
# line of 311 code points -- `long_line.py`, the fixture of the bound of the source lines the tools
# answer -- and `trace.py`, the module of the usage tracing tools of `lython_mcp_tools`. It parses,
# analyses and imports nothing, so the fixture keeps its "2 error(s), 0 warning(s)".
#
# Every reply is checked, not one of a list: CMake passes a test when its output matches ANY
# pattern of a PASS_REGULAR_EXPRESSION list, so a list of patterns would let a missing or a wrong
# reply through (a `ping` that answers null passed such a test). The checker compares the whole
# stream, one line per message, and the revision of the build is checked as a placeholder.
ADD_TEST(
  NAME lython_mcp
  WORKING_DIRECTORY .
  COMMAND sh -c "sh \"$1\" | \"$0\" mcp --root \"$3\" 2>/dev/null | python3 \"$2\""
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/mcp/mcp_stdio.sh
    ${CMAKE_SOURCE_DIR}/tests/mcp/mcp_stdio_expected.py
    ${CMAKE_SOURCE_DIR}/tests/mcp/proj
)
SET_TESTS_PROPERTIES(lython_mcp PROPERTIES
  # the error marker of the logging system (its brackets are escaped: an unescaped \[E\] is the
  # character class of CMake, which would match any capital E of the output), a crash, and the
  # `ping` that answers null instead of the empty object the MCP spec asks for
  FAIL_REGULAR_EXPRESSION "\\[E\\]|Traceback|terminate called|status=1[3-9]|\"id\":3,\"result\":null")

# the usage tracing tools of the MCP server: the requests of tests/cli/mcp_tools_writer.py piped
# into the binary, over the fixture of tests/mcp/proj/trace.py. The writer feeds initialize,
# tools/list and one tools/call of every usage tracing tool (find_definition, find_references,
# callers, callees, call_paths, unused), plus two calls that must answer an isError result (a
# `depth` out of the range of the query, an unknown tool).
#
# Two more calls read the other files of that fixture: `long_line.py`, the line of 311 code points
# (the bound of the source lines, applied to the `line` inside the array of `uses`), and
# `syntax.py`, the file that does not parse (its answer is not an isError result, it carries
# `"error": true`).
#
# The server runs on tests/mcp/proj (`--root`), so the fixture needs no temporary directory. The
# confinement cases are NOT here: a symlink out of the root and an import answered by the working
# directory of the process need files and links of their own, which a ctest whose output is checked
# by a python checker cannot make without a temporary directory of its own -- they are covered by
# `tests/mcp_test.cpp` (the sections `MCP_workspace` and `MCP_usage_tracing_tools`, which build
# their root under the temporary directory with `scratch_root`).
#
# Every reply is checked, not one of a list: CMake passes a test when its output matches ANY
# pattern of a PASS_REGULAR_EXPRESSION list, so the checker compares the whole stream, one line
# per message, and the revision of the build is checked as a placeholder
ADD_TEST(
  NAME lython_mcp_tools
  WORKING_DIRECTORY .
  COMMAND sh -c "python3 \"$2\" | \"$0\" mcp --root \"$3\" 2>/dev/null | python3 \"$1\""
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
    ${CMAKE_SOURCE_DIR}/tests/mcp/mcp_tools_expected.py
    ${CMAKE_SOURCE_DIR}/tests/cli/mcp_tools_writer.py
    ${CMAKE_SOURCE_DIR}/tests/mcp/proj
)
SET_TESTS_PROPERTIES(lython_mcp_tools PROPERTIES
  # the error marker of the logging system (its brackets are escaped: an unescaped \[E\] is the
  # character class of CMake, which would match any capital E of the output) and a crash
  FAIL_REGULAR_EXPRESSION "\\[E\\]|Traceback|terminate called|status=1[3-9]")

# the same message, written two bytes at a time with a pause between them: the server answers the
# message that arrived instead of waiting for a whole buffer or for the end of the stream (a read
# of the whole buffer would deadlock a client that waits for the reply before closing its side).
# The writer is a script of its own: a command line holds the backslashes of the framing and the
# quotes of the message, and a script holds them as they are
ADD_TEST(
  NAME lython_lsp_split
  WORKING_DIRECTORY .
  COMMAND sh -c "python3 ${CMAKE_SOURCE_DIR}/tests/cli/lsp_split_writer.py | \"$0\" lsp"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli
)
SET_TESTS_PROPERTIES(lython_lsp_split PROPERTIES
  PASS_REGULAR_EXPRESSION "Content-Length: [0-9]+

\{\"jsonrpc\":\"2\.0\",\"id\":1,\"result\":null\}"
  # the brackets of the error marker are escaped: an unescaped \[E\] is the character class of
  # CMake, which would match any capital E of the output
  FAIL_REGULAR_EXPRESSION "\\[E\\]|Traceback")
SET_TESTS_PROPERTIES(lython_lsp_split PROPERTIES
  PASS_REGULAR_EXPRESSION "Content-Length: [0-9]+

\{\"jsonrpc\":\"2\.0\",\"id\":1,\"result\":null\}"
  # the brackets of the error marker are escaped: an unescaped \[E\] is the character class of
  # CMake, which would match any capital E of the output
  FAIL_REGULAR_EXPRESSION "\\[E\\]|Traceback")

# the whole document flow of the language server over stdio: initialize, didOpen (and the
# diagnostics it publishes), hover, didChange (and the diagnostics of the new text), hover, didClose,
# hover, shutdown, exit. The client is a script of its own: it writes one message and reads its
# reply before sending the next one, which the two tests above do not do
ADD_TEST(
  NAME lython_lsp_document_flow
  WORKING_DIRECTORY .
  COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/cli/lsp_document_flow.py ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_lsp_document_flow PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "lsp document flow: ok"
  # the brackets of the error marker are escaped: an unescaped \[E\] is the character class of
  # CMake, which would match any capital E of the output
  FAIL_REGULAR_EXPRESSION "FAIL|\\[E\\]|Traceback")

# `lython lsp --path`: the extra import paths of the analyses, over the wire. The same document is
# opened twice, once with no `--path` (the module of the other directory is not found) and once with
# `--path` pointing at it (the document is clean and the hover shows the function of that module)
ADD_TEST(
  NAME lython_lsp_import_path
  WORKING_DIRECTORY .
  COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/cli/lsp_import_path.py ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_lsp_import_path PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "lsp import path: ok"
  # the brackets of the error marker are escaped: an unescaped \[E\] is the character class of
  # CMake, which would match any capital E of the output
  FAIL_REGULAR_EXPRESSION "FAIL|\\[E\\]|Traceback")

# the same flow over two documents of a package: the package is written in a temporary directory,
# the two documents are opened, the hover of the name one imports from the other, the change of the
# importing document and its hover, the close of it. The client is a script of its own
ADD_TEST(
  NAME lython_lsp_cross_document
  WORKING_DIRECTORY .
  COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/cli/lsp_cross_document.py ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_lsp_cross_document PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "lsp cross document flow: ok"
  # the brackets of the error marker are escaped: an unescaped \[E\] is the character class of
  # CMake, which would match any capital E of the output
  FAIL_REGULAR_EXPRESSION "FAIL|\\[E\\]|Traceback")

# SyntaxErrors name the file: the --file of `lython rvm`, <stdin> for the repl
ADD_TEST(
  NAME lython_rvm_syntax_error
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython rvm --file ${CMAKE_SOURCE_DIR}/tests/cli/syntax_error.ly
)
SET_TESTS_PROPERTIES(lython_rvm_syntax_error PROPERTIES
  PASS_REGULAR_EXPRESSION "SyntaxError[^\n]*\n  File \"[^\"]*tests/cli/syntax_error.ly\", line 2"
  FAIL_REGULAR_EXPRESSION "c\\+\\+ string")
# --strict: the sema diagnostics stop the program (without it, the NameError is caught at runtime)
ADD_TEST(
  NAME lython_rvm_strict
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --file \"$1\"; \"$0\" rvm --strict --file \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/strict.ly
)
SET_TESTS_PROPERTIES(lython_rvm_strict PROPERTIES
  # one line per marker, in order: ctest 4.5 does not let a `.` of a PASS_REGULAR_EXPRESSION
  # cross a newline, so a pattern spanning two lines of the output never matches
  PASS_REGULAR_EXPRESSION "^ran\ncaught\n[^\n]*strict.ly:3: NameError: name 'undefined_name' is not defined\n1 error")
SET_TESTS_PROPERTIES(lython_rvm_strict PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "ran\n[^\n]*ran")
# --strict and the imports: a module the VM cannot import (no loader, no directory of the search
# path, no native or frozen module has it) is a ModuleNotFoundError, reported even though its
# content stays unknown; without --strict the program catches it and runs
ADD_TEST(
  NAME lython_rvm_strict_import
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --file \"$1\"; \"$0\" rvm --strict --file \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/strict_import.ly
)
SET_TESTS_PROPERTIES(lython_rvm_strict_import PROPERTIES
  PASS_REGULAR_EXPRESSION "^caught\n[^\n]*strict_import.ly:2: ModuleNotFoundError: No module named 'no_such_module_xyz'\n1 error")
SET_TESTS_PROPERTIES(lython_rvm_strict_import PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "caught\n[^\n]*caught")
# the sandbox flags (rvm/limits.h): --sandbox refuses the modules that touch the OS and captures
# the output, --allow grants exactly the capabilities it names, --deny takes names out of the whole
# set, an unknown name is an error. One test per run: ctest matches a PASS_REGULAR_EXPRESSION
# against the whole output of the test, so two patterns of one test are one pattern
ADD_TEST(
  NAME lython_rvm_sandbox
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --sandbox --file \"$1\" 2>/dev/null; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sandbox.ly
)
SET_TESTS_PROPERTIES(lython_rvm_sandbox PROPERTIES
  # no capability: print() goes to the buffer of the VM (nothing on stdout), open() is refused
  PASS_REGULAR_EXPRESSION "^status=0")
ADD_TEST(
  NAME lython_rvm_sandbox_allow
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --allow=FileRead,Output --file \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sandbox.ly
)
SET_TESTS_PROPERTIES(lython_rvm_sandbox_allow PROPERTIES
  # the sandbox refuses the modules that touch the OS: the io module needs _os, open() is refused
  PASS_REGULAR_EXPRESSION "^hello.120.refused: No module named '_os'.status=0")
ADD_TEST(
  NAME lython_rvm_sandbox_deny
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --deny=Output --file \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sandbox.ly
)
SET_TESTS_PROPERTIES(lython_rvm_sandbox_deny PROPERTIES
  # --deny=Output takes the Output capability out of the whole set: the program runs (status 0)
  # and print() goes to the buffer of the VM, so nothing reaches stdout
  PASS_REGULAR_EXPRESSION "^status=0")
SET_TESTS_PROPERTIES(lython_rvm_sandbox_deny PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "^hello")
ADD_TEST(
  NAME lython_rvm_sandbox_unknown
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --allow=Syscall --file \"$1\" 2>&1; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sandbox.ly
)
SET_TESTS_PROPERTIES(lython_rvm_sandbox_unknown PROPERTIES
  PASS_REGULAR_EXPRESSION "^unknown capability: Syscall.status=1")
# --stop-reason: one line on stderr when the run did not finish
ADD_TEST(
  NAME lython_rvm_stop_reason
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --stop-reason --file \"$1\" 2>&1; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/uncaught.ly
)
SET_TESTS_PROPERTIES(lython_rvm_stop_reason PROPERTIES
  # the traceback is between the two lines: the reason is matched on its own, and a run that
  # finished must not print one at all
  PASS_REGULAR_EXPRESSION "stopped: exception")
SET_TESTS_PROPERTIES(lython_rvm_stop_reason PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "stopped: finished")
# sys.exit(): the run stopped on an exit, its code is the status of the process
ADD_TEST(
  NAME lython_rvm_stop_reason_exit
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --stop-reason --file \"$1\" 5 2>&1; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sys_exit.ly
)
SET_TESTS_PROPERTIES(lython_rvm_stop_reason_exit PROPERTIES
  PASS_REGULAR_EXPRESSION "finally.stopped: exit.status=5")
# a program that ran to its end: no 'stopped:' line at all
ADD_TEST(
  NAME lython_rvm_stop_reason_finished
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --stop-reason --file \"$1\" 2>&1; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sandbox.ly
)
SET_TESTS_PROPERTIES(lython_rvm_stop_reason_finished PROPERTIES
  PASS_REGULAR_EXPRESSION "^hello.120.read: # the.status=0")
SET_TESTS_PROPERTIES(lython_rvm_stop_reason_finished PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "stopped:")
# python's -O (`lython rvm -O`): the asserts are left out, neither their test nor their message is
# evaluated, and __debug__ is false so the `if __debug__:` block is gone from the code
ADD_TEST(
  NAME lython_rvm_optimize
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --file \"$1\" 2>/dev/null; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/optimize.ly
)
SET_TESTS_PROPERTIES(lython_rvm_optimize PROPERTIES
  PASS_REGULAR_EXPRESSION "^side effect ran\nstatus=1")
SET_TESTS_PROPERTIES(lython_rvm_optimize PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "debug block")
ADD_TEST(
  NAME lython_rvm_optimize_O
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm -O --file \"$1\" 2>/dev/null; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/optimize.ly
)
SET_TESTS_PROPERTIES(lython_rvm_optimize_O PROPERTIES
  PASS_REGULAR_EXPRESSION "^False 1 0\nstatus=0"
  FAIL_REGULAR_EXPRESSION "side effect ran|debug block|AssertionError")
# -OO is the second level: the same code, sys.flags.optimize is 2
ADD_TEST(
  NAME lython_rvm_optimize_OO
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm -OO --file \"$1\" 2>/dev/null; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/optimize.ly
)
SET_TESTS_PROPERTIES(lython_rvm_optimize_OO PROPERTIES
  PASS_REGULAR_EXPRESSION "^False 2 0\nstatus=0"
  FAIL_REGULAR_EXPRESSION "side effect ran|debug block|AssertionError")
# the code the lowering made shows the asserts gone and no `if __debug__:` left: the module holds
# the definition of side_effect and the last print, nothing else
ADD_TEST(
  NAME lython_rvm_optimize_dis
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --dis -O --file \"$1\" 2>/dev/null"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/optimize.ly
)
SET_TESTS_PROPERTIES(lython_rvm_optimize_dis PROPERTIES
  # the module holds the definition of side_effect and the last print only: no assertion, no
  # `if __debug__:` (without -O the same file disassembles to RAISE instructions)
  PASS_REGULAR_EXPRESSION "^function <<module>>"
  FAIL_REGULAR_EXPRESSION "AssertionError|__debug__|RAISE|debug block")
# the traceback of an uncaught exception shows the source lines of the file
ADD_TEST(
  NAME lython_rvm_uncaught
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython rvm --file ${CMAKE_SOURCE_DIR}/tests/cli/uncaught.ly
)
SET_TESTS_PROPERTIES(lython_rvm_uncaught PROPERTIES
  PASS_REGULAR_EXPRESSION "Traceback \\(most recent call last\\):\n  File \"[^\"]*tests/cli/uncaught.ly\", line 5, in <module>\n    f\\(\\[\\]\\)\n  File \"[^\"]*tests/cli/uncaught.ly\", line 2, in f\n    return x\\[3\\]\n           ~\\^\\^\\^\nIndexError: list index out of range")
# sys.argv holds the arguments after the file, SystemExit is the exit status (no traceback)
ADD_TEST(
  NAME lython_rvm_sys_exit
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --file \"$1\" 3 x -y 2>/dev/null; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sys_exit.ly
)
SET_TESTS_PROPERTIES(lython_rvm_sys_exit PROPERTIES
  PASS_REGULAR_EXPRESSION "argv \\['3', 'x', '-y'\\]\nfinally\nstatus=3"
  FAIL_REGULAR_EXPRESSION "not reached")
# the coverage of `lython rvm` (src/rvm/coverage.h): the programs are under tests/coverage/ (the
# rvm_coverage ctest compares their reports), run here through the command line. `--coverage=lcov`
# is the spelling of the ticket: argparse has no option with an `=` value, the command reads it
# off the command line of the process (src/cli/coverage_options.cpp)
ADD_TEST(
  NAME lython_rvm_coverage
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --coverage=lcov --file \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/coverage/if_else.py
)
SET_TESTS_PROPERTIES(lython_rvm_coverage PROPERTIES
  PASS_REGULAR_EXPRESSION "SF:[^\n]*tests/coverage/if_else.py\nDA:4,1\nDA:7,1\nDA:8,1\nDA:9,0\nDA:10,1\nDA:15,1\nBRDA:8,8,0,0\nBRDA:8,8,1,1\nLF:6\nLH:5\nBRF:2\nBRH:1\nend_of_record\nstatus=0")
SET_TESTS_PROPERTIES(lython_rvm_coverage PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "Name .*Stmts")
# --cov-omit takes a file out of the report: nothing to report, only the output of the program
# and the status of the run (the shell echoes the command line, which holds the glob)
ADD_TEST(
  NAME lython_rvm_coverage_omit
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --coverage --file \"$1\" --cov-omit if_else.py 2>/dev/null; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/coverage/if_else.py
)
SET_TESTS_PROPERTIES(lython_rvm_coverage_omit PROPERTIES
  PASS_REGULAR_EXPRESSION "^not positive\nstatus=0")
SET_TESTS_PROPERTIES(lython_rvm_coverage_omit PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "Stmts")
ADD_TEST(
  NAME lython_rvm_coverage_include
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --coverage --file \"$1\" --cov-include 'tests/coverage/if_else.py' --cov-omit 'lib/*'; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/coverage/if_else.py
)
SET_TESTS_PROPERTIES(lython_rvm_coverage_include PROPERTIES
  PASS_REGULAR_EXPRESSION "Name .*Stmts.*Miss.*Branch.*Partial.*Cover")
# the report of a run that starts a thread holds the lines of both VMs (src/rvm/threads.cpp: the
# job carries the Coverage of the parent, the child snapshots into it when it is over)
ADD_TEST(
  NAME lython_rvm_coverage_threads
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --coverage --file \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/coverage/threads_merge.py
)
SET_TESTS_PROPERTIES(lython_rvm_coverage_threads PROPERTIES
  PASS_REGULAR_EXPRESSION "tests/coverage/threads_merge.py *[0-9]+ *[0-9]+ *[0-9]+ *[0-9]+ *[0-9]+%")
SET_TESTS_PROPERTIES(lython_rvm_coverage_threads PROPERTIES LABELS threads)
# print(file=sys.stderr) and sys.stderr.write write to stderr
ADD_TEST(
  NAME lython_rvm_sys_stderr
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --file \"$1\" 0 >/dev/null; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sys_exit.ly
)
SET_TESTS_PROPERTIES(lython_rvm_sys_stderr PROPERTIES
  PASS_REGULAR_EXPRESSION "to stderr\nwritten to stderr\nstatus=0"
  FAIL_REGULAR_EXPRESSION "argv|Traceback")
# sys.exit(message): the message is printed to stderr, the exit status is 1
ADD_TEST(
  NAME lython_rvm_sys_exit_message
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --file \"$1\" 2>&1; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/sys_exit_message.ly
)
SET_TESTS_PROPERTIES(lython_rvm_sys_exit_message PROPERTIES
  PASS_REGULAR_EXPRESSION "^goodbye\nstatus=1"
  FAIL_REGULAR_EXPRESSION "Traceback")
# exit() / quit() raise SystemExit: the exit status of the script and of the repl
ADD_TEST(
  NAME lython_rvm_site_exit
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" rvm --file \"$1\"; echo status=$?; printf 'print(3)\\nquit()\\nprint(4)\\n' | \"$0\" repl; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/site_exit.ly
)
SET_TESTS_PROPERTIES(lython_rvm_site_exit PROPERTIES
  PASS_REGULAR_EXPRESSION "^1\nstatus=5\n3\nstatus=0"
  FAIL_REGULAR_EXPRESSION "2\n|4\n|Traceback")
# SystemExit ends the repl with its code
ADD_TEST(
  NAME lython_repl_sys_exit
  WORKING_DIRECTORY .
  COMMAND sh -c "printf 'import sys\\nprint(1)\\nsys.exit(4)\\nprint(2)\\n' | \"$0\" repl; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_repl_sys_exit PROPERTIES
  PASS_REGULAR_EXPRESSION "^1\nstatus=4"
  FAIL_REGULAR_EXPRESSION "2\n")
ADD_TEST(
  NAME lython_repl_syntax_error
  WORKING_DIRECTORY .
  COMMAND sh -c "cat \"$1\" | \"$0\" repl"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/syntax_error.ly
)
SET_TESTS_PROPERTIES(lython_repl_syntax_error PROPERTIES
  PASS_REGULAR_EXPRESSION "SyntaxError[^\n]*\n  File \"<stdin>\", line 1"
  FAIL_REGULAR_EXPRESSION "c\\+\\+ string")

# Deeply nested inputs fail with python's errors in every stage (parser, sema, lowering,
# compiler, printer), never crash: DEEP_INPUT_TEST(name kind n regex lython arguments...)
MACRO(DEEP_INPUT_TEST NAME KIND N REGEX)
  ADD_TEST(
    NAME lython_deep_${NAME}
    WORKING_DIRECTORY .
    COMMAND sh ${CMAKE_SOURCE_DIR}/tests/cli/deep_input.sh
      ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${KIND} ${N} ${ARGN}
  )
  SET_TESTS_PROPERTIES(lython_deep_${NAME} PROPERTIES
    PASS_REGULAR_EXPRESSION "${REGEX}"
    FAIL_REGULAR_EXPRESSION "terminate called|status=1[3-9][0-9]|status=2[0-4][0-9]")
ENDMACRO()
SET(TOO_DEEP "RecursionError: maximum recursion depth exceeded during compilation")
SET(PARSER_STACK "MemoryError: Parser stack overflowed - Python source too complex to parse")
# a sum of thousands of terms (python compiles up to ~10000): the left associative chains are
# handled by loops (parser, printer, sema, folding, lowering), the lowered code is flat
DEEP_INPUT_TEST(rvm_sum sum 3000 "^3000\nstatus=0" rvm --file FILE)
DEEP_INPUT_TEST(rvm_sum_100k sum 100000 "^100000\nstatus=0" rvm --file FILE)
DEEP_INPUT_TEST(rvm_sum_no_fold sum 30000 "^30000\nstatus=0" rvm --no-fold --file FILE)
# `and` chains are lowered to nested ifs, a long chain to ifs that follow each other (without
# the constant folding: it reduces `1 and 1 and ...` to 1, the lowering never sees the chain)
DEEP_INPUT_TEST(rvm_and and 1000 "^1\\nstatus=0" rvm --file FILE)
DEEP_INPUT_TEST(rvm_and_no_fold and 30000 "^1\nstatus=0" rvm --no-fold --file FILE)
DEEP_INPUT_TEST(rvm_and_folded and 100000 "^1\\nstatus=0" rvm --file FILE)
DEEP_INPUT_TEST(rvm_cmp_no_fold cmp 30000 "^True\nstatus=0" rvm --no-fold --file FILE)
# a chain of comparisons is a single Compare node: parsed in linear time (it was quadratic)
DEEP_INPUT_TEST(fmt_cmp cmp 100000 "< 99999\nprint.x.\nstatus=0" fmt FILE)
SET_TESTS_PROPERTIES(lython_deep_fmt_cmp PROPERTIES TIMEOUT 30)
DEEP_INPUT_TEST(lint_cmp cmp 100000 "status=0" lint FILE)
# 14-27 s under the sanitizers (ctest --parallel 4): 30 s timed out on a busy runner. A quadratic
# parse of 100000 comparisons takes far longer than 120 s, so the limit still catches it
SET_TESTS_PROPERTIES(lython_deep_lint_cmp PROPERTIES TIMEOUT 120)
DEEP_INPUT_TEST(rvm_attr_too_deep attr 100000 "${TOO_DEEP}\nstatus=1" rvm --file FILE)
DEEP_INPUT_TEST(fmt_sum sum 100000 "1 . 1\nprint.x.\nstatus=0" fmt FILE)
DEEP_INPUT_TEST(lint_sum sum 30000 "status=0" lint FILE)
# the tree evaluator still recurses on the binary operations: beyond max_ast_depth (100000) it
# is a RecursionError whatever the stack (a release build or the sanitizers have room for a sum
# of 30000 terms). (`lython vm` is not tested: it crashes on any builtin call, see the TODO)
DEEP_INPUT_TEST(internal_sum_too_deep sum 120000 "${TOO_DEEP}" internal --file FILE)
SET_TESTS_PROPERTIES(lython_deep_internal_sum_too_deep PROPERTIES TIMEOUT 300)
# the limits of python's tokenizer and parser
DEEP_INPUT_TEST(rvm_parens parens 200 "^1\nstatus=0" rvm --file FILE)
DEEP_INPUT_TEST(rvm_parens_too_deep parens 201 "SyntaxError: too many nested parentheses" rvm --file FILE)
DEEP_INPUT_TEST(rvm_lists_too_deep lists 201 "SyntaxError: too many nested parentheses" rvm --file FILE)
DEEP_INPUT_TEST(rvm_fstr_too_deep fstr 150 "SyntaxError: too many nested f-strings" rvm --file FILE)
DEEP_INPUT_TEST(rvm_if if 99 "^1\nstatus=0" rvm --file FILE)
DEEP_INPUT_TEST(rvm_if_too_deep if 100 "IndentationError: too many levels of indentation" rvm --file FILE)
DEEP_INPUT_TEST(rvm_neg_too_deep neg 100000 "${PARSER_STACK}" rvm --file FILE)
DEEP_INPUT_TEST(rvm_not_too_deep not 100000 "${PARSER_STACK}" rvm --file FILE)
DEEP_INPUT_TEST(fmt_neg_too_deep neg 100000 "${PARSER_STACK}" fmt FILE)

ADD_TEST(
  NAME lython_codegen
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython codegen -h
)

ADD_TEST(
  NAME lython_debug
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython debug -h
)

ADD_TEST(
  NAME lython_doc
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython doc -h
)

ADD_TEST(
  NAME lython_install
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython install -h
)

ADD_TEST(
  NAME lython_lint
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython lint -h
)

# the help of the MCP server: its two options, --root (the directory the tools read, the cwd by
# default) and --path (an extra import path)
ADD_TEST(
  NAME lython_mcp_help
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython mcp -h
)
SET_TESTS_PROPERTIES(lython_mcp_help PROPERTIES
  # the brackets of the error marker are escaped: an unescaped \[E\] is the character class of
  # CMake, which would match any capital E of the output
  PASS_REGULAR_EXPRESSION "--root[^\n]*the directory the server works in"
  FAIL_REGULAR_EXPRESSION "\\[E\\]|Traceback")

# the diagnostics of a module as a JSON document (the parser and sema emit one record: code,
# severity, message, file, range), what the language server, the MCP server and the wasm bundle ship
ADD_TEST(
  NAME lython_lint_json
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython lint --json ${CMAKE_SOURCE_DIR}/tests/cli/strict.ly
)
SET_TESTS_PROPERTIES(lython_lint_json PROPERTIES
  # the same reason: one line per field, in order, the fields of the object indented
  PASS_REGULAR_EXPRESSION "\"code\": \"E-name-undefined\"[^\n]*\n[^\n]*\"severity\": \"error\"[^\n]*\n[^\n]*\"message\": \"NameError: name 'undefined_name' is not defined\"[^\n]*\n[^\n]*\"file\": \"[^\"]*tests/cli/strict.ly\"")

# the AST of a file as a JSON document (`lython lint --ast-json`, src/ast_json.h): one object per
# node with its stable id, its kind, its range, the type sema gave it and its fields, and nothing
# else on stdout (the diagnostics are not printed with it)
ADD_TEST(
  NAME lython_lint_ast_json
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint --ast-json \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/lint_ast_json.ly
)
SET_TESTS_PROPERTIES(lython_lint_ast_json PROPERTIES
  # the module is the node of id 1, the def of id 6 the module holds, and the types sema gave are
  # in the document (the arrow of the def, the `int` of the name it returns); no diagnostic is
  # printed with it. The markers are checked on their own line, one pattern per SET_TESTS_PROPERTIES
  # below: ctest matches a PASS_REGULAR_EXPRESSION against the whole output of the test, and a `.`
  # of a pattern does not cross a newline
  PASS_REGULAR_EXPRESSION "^{\"id\": 1, \"kind\": \"Module\"")
SET_TESTS_PROPERTIES(lython_lint_ast_json PROPERTIES APPEND PROPERTY
  PASS_REGULAR_EXPRESSION "\"kind\": \"FunctionDef\"")
SET_TESTS_PROPERTIES(lython_lint_ast_json PROPERTIES APPEND PROPERTY
  PASS_REGULAR_EXPRESSION "\"type\": \"\(int\) -> int\"")
SET_TESTS_PROPERTIES(lython_lint_ast_json PROPERTIES APPEND PROPERTY
  PASS_REGULAR_EXPRESSION "status=0")
SET_TESTS_PROPERTIES(lython_lint_ast_json PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "SyntaxError|NameError|def f")

# --ast-json-pretty: the same document, indented
ADD_TEST(
  NAME lython_lint_ast_json_pretty
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint --ast-json-pretty \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/lint_ast_json.ly
)
SET_TESTS_PROPERTIES(lython_lint_ast_json_pretty PROPERTIES
  PASS_REGULAR_EXPRESSION "^{\n    \"id\": 1,")
SET_TESTS_PROPERTIES(lython_lint_ast_json_pretty PROPERTIES APPEND PROPERTY
  PASS_REGULAR_EXPRESSION "    \"kind\": \"Module\"")
SET_TESTS_PROPERTIES(lython_lint_ast_json_pretty PROPERTIES APPEND PROPERTY
  PASS_REGULAR_EXPRESSION "status=0")
SET_TESTS_PROPERTIES(lython_lint_ast_json_pretty PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "SyntaxError|NameError|def f")

# a file that does not parse has no AST document: the error of the parser goes to stderr (the
# document is the whole output on stdout) and the run fails
ADD_TEST(
  NAME lython_lint_ast_json_syntax_error
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint --ast-json \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/syntax_error.ly
)
SET_TESTS_PROPERTIES(lython_lint_ast_json_syntax_error PROPERTIES
  # the error of the parser (stderr) and the status of the run, no document. The two markers are
  # checked on their own line: ctest matches a PASS_REGULAR_EXPRESSION against the whole output of
  # the test, and a `.` of a pattern does not cross a newline
  PASS_REGULAR_EXPRESSION "^SyntaxError")
SET_TESTS_PROPERTIES(lython_lint_ast_json_syntax_error PROPERTIES APPEND PROPERTY
  PASS_REGULAR_EXPRESSION "status=1")
# the document is the whole output on stdout: nothing of it is written for a file that did not parse
SET_TESTS_PROPERTIES(lython_lint_ast_json_syntax_error PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "Module")

# --ast-json and --json together: the document is the whole output, the diagnostics have nowhere to
# go, so the run says so and fails with 2 without writing anything
ADD_TEST(
  NAME lython_lint_ast_json_with_json
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" lint --ast-json --json \"$1\"; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/lint_ast_json.ly
)
SET_TESTS_PROPERTIES(lython_lint_ast_json_with_json PROPERTIES
  PASS_REGULAR_EXPRESSION "mutually exclusive")
SET_TESTS_PROPERTIES(lython_lint_ast_json_with_json PROPERTIES APPEND PROPERTY
  PASS_REGULAR_EXPRESSION "status=2")
# neither the document nor the diagnostics are written
SET_TESTS_PROPERTIES(lython_lint_ast_json_with_json PROPERTIES APPEND PROPERTY
  FAIL_REGULAR_EXPRESSION "Module|E-name-undefined")

# the cyclomatic complexity of the functions of a file (src/ast/complexity.h)
ADD_TEST(
  NAME lython_complexity
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity -h
)

# the table of the case file: one record per function, sorted by complexity, the file and the
# line of the function in one column
ADD_TEST(
  NAME lython_complexity_table
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity ${CMAKE_SOURCE_DIR}/tests/cases/complexity/complexity.py
)
SET_TESTS_PROPERTIES(lython_complexity_table PROPERTIES
  PASS_REGULAR_EXPRESSION "complexity\\.py:160")

# --min shows only the functions of complexity N and above
ADD_TEST(
  NAME lython_complexity_min
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity --min 3 ${CMAKE_SOURCE_DIR}/tests/cases/complexity/complexity.py
)
SET_TESTS_PROPERTIES(lython_complexity_min PROPERTIES
  PASS_REGULAR_EXPRESSION "complexity\.everything" FAIL_REGULAR_EXPRESSION "complexity\.plain")

# --max: 0 while every function is at or below N, 1 as soon as one is above it (for CI)
ADD_TEST(
  NAME lython_complexity_max_ok
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity --max 10 ${CMAKE_SOURCE_DIR}/tests/cases/complexity/complexity.py
)
SET_TESTS_PROPERTIES(lython_complexity_max_ok PROPERTIES WILL_FAIL FALSE)

ADD_TEST(
  NAME lython_complexity_max_fail
  WORKING_DIRECTORY .
  # the exit code is checked, not only "the run failed": a crash would pass a bare WILL_FAIL
  COMMAND ${CMAKE_COMMAND} -E env
          sh -c "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity --max 2 ${CMAKE_SOURCE_DIR}/tests/cases/complexity/complexity.py > /dev/null 2>&1; test \$? -eq 1"
)
SET_TESTS_PROPERTIES(lython_complexity_max_fail PROPERTIES WILL_FAIL FALSE)

# --max 1: every function of the case file is above it, the run fails
ADD_TEST(
  NAME lython_complexity_max_fail_all
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_COMMAND} -E env
          sh -c "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity --max 1 ${CMAKE_SOURCE_DIR}/tests/cases/complexity/complexity.py > /dev/null 2>&1; test \$? -eq 1"
)
SET_TESTS_PROPERTIES(lython_complexity_max_fail_all PROPERTIES WILL_FAIL FALSE)

# --max 100: nothing is above it, the run passes
ADD_TEST(
  NAME lython_complexity_max_ok_all
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_COMMAND} -E env
          sh -c "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity --max 100 ${CMAKE_SOURCE_DIR}/tests/cases/complexity/complexity.py > /dev/null 2>&1; test \$? -eq 0"
)
SET_TESTS_PROPERTIES(lython_complexity_max_ok_all PROPERTIES WILL_FAIL FALSE)

# a file that could not be parsed is reported and the run fails with 2, whatever --max says:
# a CI gate must not pass on a file it did not look at
ADD_TEST(
  NAME lython_complexity_syntax_error
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_COMMAND} -E env
          sh -c "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity --max 100 ${CMAKE_SOURCE_DIR}/tests/cli/syntax_error.ly > /dev/null 2>&1; test \$? -eq 2"
)
SET_TESTS_PROPERTIES(lython_complexity_syntax_error PROPERTIES WILL_FAIL FALSE)

# --json: one array of objects, one per function
ADD_TEST(
  NAME lython_complexity_json
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity --json ${CMAKE_SOURCE_DIR}/tests/cases/complexity/complexity.py
)
SET_TESTS_PROPERTIES(lython_complexity_json PROPERTIES
  PASS_REGULAR_EXPRESSION "\\{\"name\": \"complexity\\.everything\", \"file\": \"[^\\\"]*\", \"lineno\": 160, \"complexity\": 6, \"statements\": 6, \"depth\": 4, \"rank\": \"B\"")

# the output of --json is one JSON array and nothing else: it starts with `[`, ends with `]`,
# holds the records separated by a single comma, and parses. A ctest cannot run a JSON parser
# portably, so the shape is checked with a script: `,,` (two records written one after the other,
# the bug this guards against) and the leading and trailing brackets are what is looked at
ADD_TEST(
  NAME lython_complexity_json_array
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_COMMAND} -E env
          sh -c "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython complexity --json ${CMAKE_SOURCE_DIR}/tests/cases/complexity/complexity.py 2>/dev/null | grep -v stdout > '${CMAKE_CURRENT_BINARY_DIR}/complexity.json'; test \$(head -c 1 '${CMAKE_CURRENT_BINARY_DIR}/complexity.json') = '[' -a \$(tail -c 2 '${CMAKE_CURRENT_BINARY_DIR}/complexity.json' | head -c 1) = ']' -a \$(grep -c ',,' '${CMAKE_CURRENT_BINARY_DIR}/complexity.json') -eq 0"
)
SET_TESTS_PROPERTIES(lython_complexity_json_array PROPERTIES WILL_FAIL FALSE)

ADD_TEST(
  NAME lython_profile
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython profile -h
)

ADD_TEST(
  NAME lython_tests
  WORKING_DIRECTORY .
  COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython tests -h
)

# the runner: the fixtures are plain programs under tests/cli/tests/<name>/ (not tests/rvm/, which
# would make them rvm.<name>, sema.<name> and rvm_core.<name>). LYTHON_TESTS(name arguments...)
# runs `lython tests` on them and checks the output and the exit status. The options come after
# the path: argparse of this build stops a positional at an option looking token, so
# `tests -k x path` would read -k as the path
MACRO(LYTHON_TESTS NAME)
  STRING(REPLACE ";" " " LYTHON_TESTS_ARGS "${ARGN}")
  ADD_TEST(
    NAME lython_tests_${NAME}
    WORKING_DIRECTORY .
    COMMAND sh -c "\"$0\" tests \"${CMAKE_SOURCE_DIR}/tests/cli/tests/${NAME}\" ${LYTHON_TESTS_ARGS}; echo status=$?"
      ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
  )
ENDMACRO()

# a module of functions and a Test* class with setup / teardown: every test passes and the class
# of a NotATest class is not collected. setup_module / teardown_module and the setup / teardown
# methods run the expected number of times: the fixture asserts on the lists they append to, so
# running one of them too often (setup_module inside the loop of run_file, a class teardown never
# called) fails a test and shows up here -- the output of a test that passed is dropped, a
# printed marker can not be seen in this ctest
LYTHON_TESTS(all_pass -v)
SET_TESTS_PROPERTIES(lython_tests_all_pass PROPERTIES
  PASS_REGULAR_EXPRESSION "::test_passes PASSED.*::test_setup_module_once PASSED.*::TestStuff::test_method PASSED.*::TestStuff::test_another PASSED.*::TestStuff::test_class_teardown_runs PASSED.*all tests passed.*status=0"
  FAIL_REGULAR_EXPRESSION "SETUP_MODULE|TEARDOWN_MODULE|NotATest|\\[doctest\\]|did not pass")

# the coverage of `lython tests` (src/rvm/coverage.h): every test file runs in its own VM and
# they share one Coverage, so the report of the run holds the files of all of them. One test per
# run: ctest matches a PASS_REGULAR_EXPRESSION against the whole output of the test
ADD_TEST(
  NAME lython_tests_coverage
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" tests \"${CMAKE_SOURCE_DIR}/tests/cli/tests/all_pass\" --coverage; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_tests_coverage PROPERTIES
  PASS_REGULAR_EXPRESSION "all tests passed.*Name .*Stmts.*Miss.*Branch.*Partial.*Cover.*TOTAL.*status=0"
  FAIL_REGULAR_EXPRESSION "did not pass")
# the same run as an LCOV tracefile: one record per test file
ADD_TEST(
  NAME lython_tests_coverage_lcov
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" tests \"${CMAKE_SOURCE_DIR}/tests/cli/tests/all_pass\" --coverage=lcov; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_tests_coverage_lcov PROPERTIES
  # one record per test file: the lines of the file and the summary of the record
  PASS_REGULAR_EXPRESSION "SF:[^\n]*test_all_pass.py\nDA:6,0\nDA:7,0\nDA:10,0\nDA:11,0\nDA:14,0\nDA:15,0\nDA:18,0\nDA:19,0\nDA:22,0\nDA:24,0\nDA:27,0\nDA:29,0\nDA:32,0\nDA:33,0\nDA:34,0\nDA:36,0\nDA:37,0\nDA:39,0\nDA:40,0\nDA:42,0\nDA:43,0\nDA:45,0\nDA:47,0\nDA:50,0\nDA:51,0\nDA:52,0\nLF:26\nLH:0\nBRF:0\nBRH:0\nend_of_record\nstatus=0")

# a failing test: FAILED, the assertion, the exception and the exit status 1
LYTHON_TESTS(failure)
SET_TESTS_PROPERTIES(lython_tests_failure PROPERTIES
  PASS_REGULAR_EXPRESSION "F   .*::test_fails.*AssertionError.*did not pass.*status=1"
  FAIL_REGULAR_EXPRESSION "KeyError|\\[doctest\\]")
# -O is refused by the runner: a test suite compiled with it tests nothing (the asserts are gone).
# The flags are read by argparse, which reaches them after a positional too (`nargs(any)`)
ADD_TEST(
  NAME lython_tests_optimize_refused
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" tests -O \"$1\" 2>&1; echo status=$?; \"$0\" tests \"$1\" -O 2>&1; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython ${CMAKE_SOURCE_DIR}/tests/cli/tests/failure
)
SET_TESTS_PROPERTIES(lython_tests_optimize_refused PROPERTIES
  # the runner refuses -O before it collects anything: no test ran, nothing passed. Both the flag
  # before the path and the one after it are refused, each with the usage status
  PASS_REGULAR_EXPRESSION "-O is refused.*status=2.*-O is refused.*status=2"
  FAIL_REGULAR_EXPRESSION "PASSED|all tests passed|::test_")

# an assert without a message reports the values of the comparison (`assert 1 == 2`), not the
# operands of a chained one (they are kept only for a single comparison). The expectations are
# chained with `.*` in the order the tests run: a PASS_REGULAR_EXPRESSION passes on any one of its
# alternatives, so `a|b` would pass on `b` alone (and on `status=1`)
ADD_TEST(
  NAME lython_tests_assert_values
  WORKING_DIRECTORY .
  COMMAND sh -c "cd ${CMAKE_CURRENT_BINARY_DIR}; \"$0\" tests ${CMAKE_SOURCE_DIR}/tests/cli/tests/assert_values -v; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_tests_assert_values PROPERTIES
  PASS_REGULAR_EXPRESSION "AssertionError: assert 1 == 2.*AssertionError: assert 2 == 5.*AssertionError: assert None is not None.*AssertionError: assert \\['a'\\] == \\['b'\\].*AssertionError: assert 1 < 3 < 2.*did not pass.*status=1"
  FAIL_REGULAR_EXPRESSION "StopIteration|__eq__|__lt__|assert assert")

# the assertions that keep no operands report the line of the source that was asserted, prefixed
# with `assert` (record_failure, src/cli/commands/tests.cpp): the message of an AssertionError
# with no message of its own comes from the traceback the runner already has
ADD_TEST(
  NAME lython_tests_plain_assert
  WORKING_DIRECTORY .
  COMMAND sh -c "cd ${CMAKE_CURRENT_BINARY_DIR}; \"$0\" tests ${CMAKE_SOURCE_DIR}/tests/cli/tests/plain_assert; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_tests_plain_assert PROPERTIES
  PASS_REGULAR_EXPRESSION "AssertionError: assert truthy\\(0\\).*AssertionError: assert 1 < 3 < 2.*AssertionError: very bad.*did not pass.*status=1"
  FAIL_REGULAR_EXPRESSION "assert assert|AssertionError\n")

# the same report, read back: the message of the plain assertions is in the JSON document too
# (tests/cli/tests/check.py checks the records of a run over tests/cli/tests/failure)
ADD_TEST(
  NAME lython_tests_json_plain_assert
  WORKING_DIRECTORY .
  COMMAND sh -c "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython tests ${CMAKE_SOURCE_DIR}/tests/cli/tests/plain_assert --json ${CMAKE_CURRENT_BINARY_DIR}/lython_tests_plain.json > /dev/null; echo status=$?; echo values=$(grep -c 'AssertionError: assert ' ${CMAKE_CURRENT_BINARY_DIR}/lython_tests_plain.json); echo doubled=$(grep -c 'assert assert' ${CMAKE_CURRENT_BINARY_DIR}/lython_tests_plain.json); echo bare=$(grep -c '\"message\": \"AssertionError\"' ${CMAKE_CURRENT_BINARY_DIR}/lython_tests_plain.json)"
)
SET_TESTS_PROPERTIES(lython_tests_json_plain_assert PROPERTIES
  PASS_REGULAR_EXPRESSION "status=1.*values=2.*doubled=0.*bare=0")

# a splice of a test file is expanded into its code: the comptime pass runs on a test file even
# though its constants are not folded (compile_file sets VM::fold_constants, not CompileOptions::fold)
LYTHON_TESTS(splice)
SET_TESTS_PROPERTIES(lython_tests_splice PROPERTIES
  PASS_REGULAR_EXPRESSION "all tests passed|status=0"
  FAIL_REGULAR_EXPRESSION "comptime.splice\\(\\) is replaced|test_spliced FAILED|did not pass")

# the report of a run over a file with a sema diagnostic: the records of the diagnostics are in
# the report (they are made while the module they point into is still there)
ADD_TEST(
  NAME lython_tests_json_diagnostics
  WORKING_DIRECTORY .
  COMMAND sh -c "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython tests ${CMAKE_SOURCE_DIR}/tests/cli/tests/sema_error --json ${CMAKE_CURRENT_BINARY_DIR}/lython_tests_diagnostics.json > /dev/null; echo status=$?; echo records=$(grep -c E-name-undefined ${CMAKE_CURRENT_BINARY_DIR}/lython_tests_diagnostics.json)"
)
SET_TESTS_PROPERTIES(lython_tests_json_diagnostics PROPERTIES
  PASS_REGULAR_EXPRESSION "status=1.*records=2")

# any other exception is an error, its type is in the message (python writes KeyError: 'nope')
LYTHON_TESTS(error -v)
SET_TESTS_PROPERTIES(lython_tests_error PROPERTIES
  PASS_REGULAR_EXPRESSION "::test_errors ERROR.*E   .*::test_errors.*KeyError: 'nope'.*status=1"
  FAIL_REGULAR_EXPRESSION "AssertionError")

# without --strict the sema diagnostics are runtime errors: the file runs and the test errors
LYTHON_TESTS(sema_error)
SET_TESTS_PROPERTIES(lython_tests_sema_error PROPERTIES
  PASS_REGULAR_EXPRESSION "NameError: name 'undefined_name' is not defined.*did not pass.*status=1"
  FAIL_REGULAR_EXPRESSION "error\\\(s\\\) \\\(--strict\\\)")

# a file that holds no test: nothing is run, the exit status is 5 (like pytest)
LYTHON_TESTS(empty)
SET_TESTS_PROPERTIES(lython_tests_empty PROPERTIES
  PASS_REGULAR_EXPRESSION "^no tests found.*status=5")

# -k selects the tests whose id holds the substring, -x stops at the first failure
LYTHON_TESTS(keyword -k TestStuff -v)
SET_TESTS_PROPERTIES(lython_tests_keyword PROPERTIES
  PASS_REGULAR_EXPRESSION "TestStuff::test_method PASSED.*TestStuff::test_another PASSED.*all tests passed.*status=0"
  FAIL_REGULAR_EXPRESSION "test_passes|NotATest|\\[doctest\\]")

LYTHON_TESTS(exitfirst -x -v)
SET_TESTS_PROPERTIES(lython_tests_exitfirst PROPERTIES
  PASS_REGULAR_EXPRESSION "::test_ok PASSED.*::test_fails FAILED.*status=1")

# the doctests: the `>>>` examples of the docstrings and of the .rst / .md documents are tests
# of the same run, with the same outcomes and the same report. The ids are
# `file.py::qualname[doctest]` for a docstring and `file.rst[doctest:<line>]` for a block of a
# document; the standard library is never doctested (a copy of lib/heapq.py's module name holds
# no example of ours)
LYTHON_TESTS(doctest_pass -v)
SET_TESTS_PROPERTIES(lython_tests_doctest_pass PROPERTIES
  PASS_REGULAR_EXPRESSION "::test_add PASSED.*::test_doctest_pass\\[doctest\\] PASSED.*::test_doctest_pass.add\\[doctest\\] PASSED.*all tests passed.*status=0"
  FAIL_REGULAR_EXPRESSION "did not pass")

# a wrong expected output: the file and the line of the example, its source, then the unified
# diff of the expected and the actual output (`-` the expected lines, `+` the actual ones)
LYTHON_TESTS(doctest_diff)
SET_TESTS_PROPERTIES(lython_tests_doctest_diff PROPERTIES
  PASS_REGULAR_EXPRESSION "F   .*test_doctest_diff.py::test_doctest_diff\\[doctest\\].*File \"[^\"]*test_doctest_diff.py\", line 5.*1 \\+ 1.*@@ -1,1 \\+1,1 @@.*-3.*\\+2.*did not pass.*status=1"
  FAIL_REGULAR_EXPRESSION "all tests passed")

# a .rst document: its `>>>` block is a test, the document is not a module
LYTHON_TESTS(doctest_rst -v)
SET_TESTS_PROPERTIES(lython_tests_doctest_rst PROPERTIES
  PASS_REGULAR_EXPRESSION "x\\.rst\\[doctest:6\\] PASSED.*all tests passed.*status=0"
  FAIL_REGULAR_EXPRESSION "did not pass")

# a directory with doctests and no test_* file is a normal run, not "no tests" (exit 5 is only
# when neither kind is found)
LYTHON_TESTS(doctest_only_examples -v)
SET_TESTS_PROPERTIES(lython_tests_doctest_only_examples PROPERTIES
  PASS_REGULAR_EXPRESSION "only.py::only\\[doctest\\] PASSED.*all tests passed.*status=0"
  FAIL_REGULAR_EXPRESSION "no tests found")

# -k matches the id of a doctest like any other: `-k doctest` runs the examples and none of the
# tests, `-k "not doctest"` runs none of the examples and only the test functions. The fixture is
# a neutral directory (`keyword_doc/test_kw.py`): its own directory and file name hold no
# "doctest", so the substring of `-k` is only in the id of the examples.
ADD_TEST(
  NAME lython_tests_doctest_keyword
  WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
  COMMAND ${CMAKE_COMMAND} -E env
          sh -c "rm -rf keyword_copy; mkdir -p keyword_copy/keyword_doc; cp '${CMAKE_SOURCE_DIR}/tests/cli/tests/keyword_doc/'* keyword_copy/keyword_doc/; \"$0\" tests keyword_copy -k doctest -v; echo status=$?; \"$0\" tests keyword_copy -k 'not doctest' -v; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_tests_doctest_keyword PROPERTIES
  PASS_REGULAR_EXPRESSION "keyword_doc/test_kw.py::test_kw\\[doctest\\] PASSED.*all tests passed.*status=0.*::test_not_selected PASSED.*all tests passed.*status=0"
  FAIL_REGULAR_EXPRESSION "test_not_selected\\[doctest\\]|did not pass|no tests found")

# a file whose every example is `# doctest: +SKIP` is skipped: it is reported SKIPPED under -v, it
# does not fail the run and the module body of a file that holds nothing else is not run.
# `lython tests` over the copy of the fixture in the build directory (the source tree holds the
# fixtures of the other doctest ctests too, and their ids would be in the output)
ADD_TEST(
  NAME lython_tests_doctest_skip
  WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
  COMMAND ${CMAKE_COMMAND} -E env
          sh -c "rm -rf skip_copy; cp -r '${CMAKE_SOURCE_DIR}/tests/cli/tests/doctest_skip' skip_copy; \"$0\" tests skip_copy -v; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_tests_doctest_skip PROPERTIES
  PASS_REGULAR_EXPRESSION "::test_ok PASSED.*::test_doctest_skip\\[doctest\\] SKIPPED.*all tests passed.*status=0"
  FAIL_REGULAR_EXPRESSION "did not pass")

# a file inside a package: the id of its doctests carries the dotted module name of the package
# (`pkg/sub/mod.py` -> `pkg.sub.mod`), the VM still binds the file to its own name (`__name__`)
ADD_TEST(
  NAME lython_tests_doctest_package
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" tests ${CMAKE_SOURCE_DIR}/tests/cli/tests/doctest_package -v; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_tests_doctest_package PROPERTIES
  PASS_REGULAR_EXPRESSION "::test_name PASSED.*mod.C.m\\[doctest\\] PASSED.*status=0"
  FAIL_REGULAR_EXPRESSION "did not pass")

# the standard library is not doctested: a directory holding a copy of lib/heapq.py (a module
# the VM provides) collects nothing, the run finds no test (exit 5)
ADD_TEST(
  NAME lython_tests_doctest_stdlib
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  COMMAND ${CMAKE_COMMAND} -E env
          sh -c "mkdir -p '${CMAKE_CURRENT_BINARY_DIR}/stdlib_copy'; cp '${CMAKE_SOURCE_DIR}/lib/heapq.py' '${CMAKE_CURRENT_BINARY_DIR}/stdlib_copy/heapq.py'; \"$0\" tests '${CMAKE_CURRENT_BINARY_DIR}/stdlib_copy'; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_tests_doctest_stdlib PROPERTIES
  PASS_REGULAR_EXPRESSION "^no tests found.*status=5"
  FAIL_REGULAR_EXPRESSION "doctest")

# --strict: a file sema rejects is reported and not run (its tests are not collected), the exit
# status is 2; the other files still run
LYTHON_TESTS(strict --strict)
SET_TESTS_PROPERTIES(lython_tests_strict PROPERTIES
  PASS_REGULAR_EXPRESSION "lython tests: .*test_strict.py.*NameError: name 'undefined_name' is not defined.*1 error.*no tests found.*status=2"
  FAIL_REGULAR_EXPRESSION "did not pass")

# the alias of the command: `lython test` is `lython tests`
ADD_TEST(
  NAME lython_test_alias
  WORKING_DIRECTORY .
  COMMAND sh -c "\"$0\" test ${CMAKE_SOURCE_DIR}/tests/cli/tests/all_pass; echo status=$?"
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython
)
SET_TESTS_PROPERTIES(lython_test_alias PROPERTIES
  PASS_REGULAR_EXPRESSION "all tests passed.*status=0")

# --json <file>: the report is a JSON document (the same writer as `lython lint --json`), read
# back by tests/cli/tests/check.py, a lython program that checks its records with the json module
ADD_TEST(
  NAME lython_tests_json
  WORKING_DIRECTORY .
  COMMAND sh -c "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython tests ${CMAKE_SOURCE_DIR}/tests/cli/tests/failure --json ${CMAKE_CURRENT_BINARY_DIR}/lython_tests_report.json > /dev/null; echo status=$?; ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lython rvm --file ${CMAKE_SOURCE_DIR}/tests/cli/tests/check.py ${CMAKE_CURRENT_BINARY_DIR}/lython_tests_report.json; echo status=$?"
)
SET_TESTS_PROPERTIES(lython_tests_json PROPERTIES
  PASS_REGULAR_EXPRESSION "status=1.*the report is what the runner says it is.*status=0")

IF(UNIX AND WITH_COVERAGE)
  ADD_DEPENDENCIES(coverage lython)
ENDIF()

# add_executable(scratch scratch_test.cpp)
# TARGET_LINK_LIBRARIES(scratch stblyb ${TEST_LIBRARIES})

# the label `threads`: the tests that run code on several threads, what the tsan job of CI runs
# (ThreadSanitizer finds nothing in the single threaded ones and the whole suite takes ~40 min
# under it). `sema` runs SEMA_Import_Shared (several analyses importing the same modules) and
# excludes SEMA_rvm_programs
SET_PROPERTY(TEST pool buffer meta rvm rvm_capabilities rvm_threads sema
  rvm.RVM_asyncio_loop_backends.asyncio_module rvm.RVM_asyncio_loop_backends.asyncio_wait_timeout
  rvm.RVM_asyncio_loop_backends.asyncio_channels rvm.RVM_asyncio_loop_backends.threads_asyncio
  rvm.RVM_asyncio_loop_backends.asyncio_streams rvm.RVM_asyncio_loop_backends.errors
  rvm_threads.RVM_concurrent_vms.part0 rvm_threads.RVM_concurrent_vms.part1
  rvm_threads.RVM_concurrent_vms.part2 rvm_threads.RVM_concurrent_vms.part3
  rvm_threads.RVM_concurrent_vms.part4
  rvm_threads.RVM_concurrent_vms_gc_stress.part0 rvm_threads.RVM_concurrent_vms_gc_stress.part1
  rvm_threads.RVM_concurrent_vms_gc_stress.part2 rvm_threads.RVM_concurrent_vms_gc_stress.part3
  rvm_threads.RVM_concurrent_vms_gc_stress.part4
  APPEND PROPERTY LABELS threads)

