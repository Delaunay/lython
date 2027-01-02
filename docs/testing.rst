Testing
=======


Tests have 3 sections, the setup code, the expression usally a function call and finally the expected result
Each section starts with a line ``# >>> <section>`` and finishes with ``# <<<``.

.. code-block:: text

   # >>> case: VM_AnnAssign
   # >>> code
   def fun(a: i32) -> i32:
      b: i32 = 3
      b: i32 = a * b
      return b
   # <<<


   # >>> call
   fun(2)# <<<


   # >>> expected
   6# <<<


Register VM programs
--------------------

Every ``tests/rvm/<name>.py`` is a program whose output must be ``tests/rvm/<name>.out``,
the output of CPython 3.12 (``rvm.<name>``, ``rvm_gc_stress.<name>``, ``rvm_core.<name>``
without the library and ``sema.<name>``). The expected output is made by CPython, with the
string hashes of ``PYTHONHASHSEED=0`` (the hash lython uses: the sets of strings iterate in
the same order)::

   PYTHONHASHSEED=0 python3.12 tests/rvm/<name>.py > tests/rvm/<name>.out

A program sema rejects on purpose (it tests the runtime errors) is listed in
``tests/sema/rvm_failures.txt``.

Each of those ctests runs one program: ``rvm_test RVM_programs -c <name>`` selects the section
named after the program. Catch2 runs *no* section when ``-c`` names none of them and the test case
still passes, so a filter with a typo would go unnoticed; the program test cases record the
sections they open (``require_section`` / ``require_a_section_ran``, ``tests/libtest.h``) and fail
when a ``-c`` filter matched nothing. ``rvm_test.unknown_section`` runs
``rvm_test RVM_programs -c lython_no_such_program`` with ``WILL_FAIL`` to keep that guard honest.

The optimize level
------------------

``lython rvm -O`` compiles the program the way ``python -O`` does (``ANormalForm::optimize``,
``VM::set_optimize``): the ``assert`` statements are left out by the lowering, so neither their
test nor their message is evaluated, and ``__debug__`` is the constant ``False``, which drops an
``if __debug__:`` block from the code. ``-OO`` is the second level (the docstrings are kept for
now, and the asserts are gone like at level 1). ``sys.flags.optimize`` reports the level
(``sys.flags.debug`` is CPython's ``-d`` parser flag and stays ``0``), and a thread started with
``threads.Thread`` compiles its own code at the level of the VM that started it.
``compile(source, filename, mode, flags, dont_inherit, optimize)`` takes the level per call (``-1``,
the default, takes the level of the VM). ``lython repl -O`` does the same for the interactive
session.

The programs of ``tests/rvm/`` are compared against the output of CPython, so they are all run at
the default level; ``TEST_CASE("RVM_optimize")`` (``tests/rvm_test.cpp``) runs the same small
program at both levels, and the ctests ``lython_rvm_optimize``, ``lython_rvm_optimize_O``,
``lython_rvm_optimize_OO`` and ``lython_rvm_optimize_dis`` run ``tests/cli/optimize.ly`` through
the command line (``--dis -O`` shows the code the asserts left).

``lython tests`` refuses ``-O`` and ``-OO``: a test suite compiled with them tests nothing, the
asserts of the tests are gone (pytest has the same problem). See the note under "Assertions".


Coverage
--------

The coverage of the C++ code (which lines of ``src/`` the test suite runs) is measured with gcov:
``cmake/CodeCoverage.cmake`` adds ``-fprofile-arcs -ftest-coverage`` for GCC, the compiler CI
uses. A clang build (``-DBUILD_USING_CLANG=ON``) uses clang's source-based coverage instead
(``-fprofile-instr-generate -fcoverage-mapping``, ``CMakeLists.txt``). The tests job of CI
configures with ``-DWITH_COVERAGE=ON``, runs gcovr over the build directory and publishes the
report (``.github/workflows/tests.yml``; the history lives on the gh-pages branch).
``WITH_COVERAGE`` defaults to ``ON``; pass ``-DWITH_COVERAGE=OFF`` when gcov or gcovr are not
installed.

The coverage of a python program run by the register VM (``lython rvm --coverage``) is planned,
not implemented yet: see the note at the top of :doc:`coverage`. Its tests (programs under
``tests/coverage/`` with expected report files) will be documented here when it lands.

The test runner
---------------

``lython tests`` runs the tests of lython programs on the register VM: no pytest, no unittest.
``lython test`` is the same command under a second name. It runs both kinds of test in one run:
the ``test_*`` functions of the test files and the **doctests**, the ``>>>`` examples of the
docstrings and of the ``>>>`` blocks of the documents under the paths.

.. code-block:: text

   lython tests [paths...] [-k <substring>] [-x] [-v] [--strict] [--no-stdlib] [--json <file>]

``-O`` and ``-OO`` are refused by the runner (see "Assertions" below): a test suite compiled with
them tests nothing, the asserts are left out.

Discovery
^^^^^^^^^

The runner walks the paths given on the command line (the current directory when none is given)
and collects the files ``test_*.py`` and ``*_test.py``; a hidden directory, ``__pycache__``,
``build`` and ``node_modules`` are not walked into. The same walk collects the files that hold
doctests: the ``*.py`` / ``*.ly`` sources (the ``>>>`` examples of their docstrings) and the
``*.rst`` / ``*.md`` documents (their ``>>>`` blocks). The standard library is never doctested: a
module the VM provides (``rvm::provides_module``) and anything under the directory of the standard
library are left out.

In each file the runner collects the module level functions ``test_*`` and the methods ``test_*``
of the classes ``Test*`` that have no ``__init__``. The id of a test is ``file::test`` for a
function and ``file::Class::test`` for a method.

.. code-block:: python

   def setup_module() -> None:      # once, before the tests of the file
       ...

   def teardown_module() -> None:   # once, after the tests of the file
       ...

   class TestThing:                 # collected: a Test* class with no __init__
       def setup(self) -> None: ...     # before each of its tests
       def teardown(self) -> None: ...  # after each of its tests, even when the test failed

       def test_one(self) -> None:
           assert 1 + 1 == 2

The tests of a file run in the order they are written.

Doctests
^^^^^^^^

Every docstring of every source file under the paths is a test of the same run, and so is every
``>>>`` block of a ``.rst`` / ``.md`` document. One test item is made per docstring or per block,
and its id names it:

.. code-block:: text

   pkg/mod.py::mod.Class.method[doctest]     a docstring (the qualname of what it documents)
   docs/x.rst[doctest:42]                    a block of a document (42: the file line of its first >>>)

.. code-block:: python

   def add(a: int, b: int) -> int:
       """Adds two numbers.

       >>> add(2, 3)
       5
       """
       return a + b

The examples of a block are one session: they run in order, in a **copy** of the globals of the
module (an example that binds a name does not change the module), and the value of an expression
statement is printed the way the REPL does it. A block whose examples are all ``# doctest: +SKIP``
is **skipped**; the directives of ``src/doctest/extract.h`` (``+ELLIPSIS``,
``+NORMALIZE_WHITESPACE``, ``+SKIP``, ``+IGNORE_EXCEPTION_DETAIL``, ``<BLANKLINE>``) work as they
do in CPython's ``doctest``.

A doctest that did not pass reports the file and the line of the example, its source, then the
unified diff of the expected and the actual output -- where a failed assert prints the values it
compared::

   F   tests/cli/tests/doctest_diff/test_doctest_diff.py::test_doctest_diff[doctest]
         File "tests/cli/tests/doctest_diff/test_doctest_diff.py", line 5
         1 + 1
         @@ -1,1 +1,1 @@
         -3
         +2

``-k`` matches the id of a doctest like any other: ``-k doctest`` runs the examples and none of
the test functions, ``-k "not doctest"`` runs none of them. A directory with doctests and no
``test_*`` file is a normal run: the exit status ``5`` means that neither kind was found.

Assertions
^^^^^^^^^^

``assert test`` raises ``AssertionError`` with no message, like CPython. ``assert test, msg``
raises it with ``msg``.

``assert a <op> b`` -- a comparison with no message of its own -- raises an ``AssertionError``
whose message says what was compared, the way pytest reports it::

   assert 1 == 2         =>  AssertionError: assert 1 == 2
   assert x is not None  =>  AssertionError: assert None is not None
   assert ['a'] == ['b'] =>  AssertionError: assert ['a'] == ['b']

The message is ``assert <repr(left)> <op> <repr(right)>``: the operands are the values the test
already evaluated, so a test with a side effect is not run twice -- ``assert next(it) == 1``
calls ``next`` once and the failure reports the value it returned. The lowering makes the call
(``__builtin_assert_fail``, ``src/rvm/exec.cpp``) inside the ``if not <test>:`` of the lowered
code.

An assertion that keeps no operands -- ``assert f(1)``, a chained comparison, one with a message
of its own -- raises the ``AssertionError`` python's own way, and the runner takes the message of
the traceback it already has: the line of the source that was asserted, without its indentation
(``vm.format_traceback`` gives it). That line is an assertion itself, so it is the message as it
stands; a line that is not one (a call spread over two lines, say) is prefixed with ``assert``::

   assert f(1)        =>  AssertionError: assert f(1)
   assert 1 < 3 < 2   =>  AssertionError: assert 1 < 3 < 2
   assert f(1), 'no'  =>  AssertionError: no

A chained comparison (``assert 1 < 3 < 2``) keeps the operands of no single comparison, so it is
reported like the assertions above. An ``AssertionError`` the program catches itself is not a
failure of the test: the test returns and passes.

The runner never compiles its files with ``-O``: an ``assert`` compiled away tests nothing, so
``lython tests -O`` and ``lython tests -OO`` are refused with a usage error (exit status 2) before
any file is collected. The programs themselves can be run optimized with ``lython rvm -O``, see
the section "The optimize level" above.

Outcomes
^^^^^^^^

Each test file gets its own VM, so the state of one file can not leak into another. A test
**passes** when it returns, **fails** on an ``AssertionError`` and **errors** on any other
exception. What the program printed (``print``, ``sys.stdout``, ``sys.stderr``) goes with the
report of a test that did not pass and is dropped when it passed.

A file the compiler rejects -- a syntax error, or a sema error under ``--strict`` -- is reported
against the file and its tests are not run; the other files still run.

Options
^^^^^^^

``-k <substring>``
    only run the tests whose id contains the substring; repeatable, a test runs when one of the
    substrings matches, ``not <substring>`` the ones whose id holds none of them.
    ``-x`` / ``--failfast`` stops at the first test that did not pass.
    ``-v`` / ``--verbose`` lists each test (``id PASSED``, ``id FAILED``, ``id ERROR``,
    ``id SKIPPED``).
    ``--strict`` makes the sema diagnostics errors: a file sema rejects is not run (as
    ``lython rvm --strict``). ``--no-stdlib`` runs without the standard library, the VM core
    only.

``--json <file>``
    writes the report as a JSON document to the file; stdout keeps the summary and the exit
    status is the one of the run.

Exit status
^^^^^^^^^^^

Like pytest: ``0`` every test passed, ``1`` a test failed or errored, ``2`` a path could not be
read or a file could not be collected, ``5`` no test was found. A file that could not be collected
(a syntax error, a sema error under ``--strict``) is reported on stderr against the file, it is
not run and the run exits ``2``; the other files of the run still run.

.. code-block:: text

   $ lython tests tests/cli/tests/failure -v
   tests/cli/tests/failure/test_failure.py::test_ok PASSED
   tests/cli/tests/failure/test_failure.py::test_fails FAILED
   F   tests/cli/tests/failure/test_failure.py::test_fails
         AssertionError: assert 1 == 2
   1 of 2 test(s) did not pass (2 run)
   $ echo $?
   1

The JSON report
^^^^^^^^^^^^^^^

``--json <file>`` writes the report with the same writer as ``lython lint --json``
(``src/json/json.h``, indented with four spaces). Every member is always written, ``null`` when
it is not known, like the diagnostics: a consumer can rely on the keys.

.. code-block:: json

   {
       "exit_code": 1,
       "collected": 2,
       "passed": 1,
       "failed": 1,
       "errors": 0,
       "tests": [
           {
               "id": "tests/cli/tests/failure/test_failure.py::test_ok",
               "file": "tests/cli/tests/failure/test_failure.py",
               "class": null,
               "name": "test_ok",
               "kind": "test",
               "outcome": "passed",
               "duration": 0.0001,
               "message": null,
               "traceback": null,
               "diagnostics": []
           },
           {
               "id": "tests/cli/tests/failure/test_failure.py::test_fails",
               "file": "tests/cli/tests/failure/test_failure.py",
               "class": null,
               "name": "test_fails",
               "kind": "test",
               "outcome": "failed",
               "duration": 0.0002,
               "message": "AssertionError: assert 1 == 2",
               "traceback": "  File \"tests/cli/tests/failure/test_failure.py\", line 7, in test_fails\n    assert 1 == 2\n           ^^^^^^",
               "diagnostics": []
           }
       ]
   }

``collected`` is the number of tests that ran; ``passed``, ``failed`` and ``errors`` count them
by outcome. ``outcome`` is ``"passed"``, ``"failed"``, ``"error"`` or ``"skipped"`` (a doctest
whose examples are all ``# doctest: +SKIP``); ``kind`` is ``"test"`` or ``"doctest"``.
``message`` is the message of the exception of a test that did not pass (``null`` when it
passed), ``traceback`` the traceback of the failure -- the entries ``vm.format_traceback`` makes,
the file, the line, the source line and the carets, one entry per line, without the
``Traceback (most recent call last):`` header -- and ``duration`` the seconds the test took.
``diagnostics`` is the array of ``diagnostic_json`` records of the file the test comes from
(``src/diagnostics_json.h``): the sema diagnostics of the file, empty for a file that was
collected without any.

``tests/cli/tests/check.py`` reads such a report with the ``json`` module and checks its records;
the ctest ``lython_tests_json`` runs the runner over ``tests/cli/tests/failure`` and that program.

Grammar fuzzer
--------------

``tests/fuzzer`` generates random python programs from a grammar of the language and asks
lython what it does with them: ``liblythonfuzz`` (the grammar and the harness,
``fuzz_harness.h``) generates a program, parses and analyses it, runs it on the register VM
and saves the failures with their decision path so they can be replayed. The ``fuzzer``
executable is the manual triage of the generator (``fuzzer module -n 100 -s 1 --check``);
it is not a ctest. The seeded tests of the harness are: the ctests ``fuzz`` (the whole
``fuzz_test`` binary), ``fuzz.mutations``, ``fuzz.mutations.strict_cli`` and
``fuzz.mutations.corpus``, all with the label ``fuzz``, over the fixed seeds of the CI set;
``make fuzz-long`` walks 2000 more seeds and is a target, never a ctest. See :doc:`fuzzing`
for the rules, the options, the seeds and the replay path.


Round Trips
-----------

* Lexer  -> Unlex   -> Lexer  -> Unlex
* Parser -> Unparse -> Parser -> Unparse
* (Parser -> Sema) -> Unparse -> (Parser -> Sema) -> Unparse
* Sema -> Lowering -> Sema: when sema accepts a program, it accepts its lowered code (the sema
  case data and every tests/rvm program, ``tests/sema_test.cpp``). The helpers the lowering
  calls (``__builtin_getattr``, ``__builtin_unpack``, ...) are declared at the end of
  ``src/sema/builtins.pyi``


Pyramid
-------

* Lexer
* Parser
* Sema
* Tree
* ByteCode
   * LLVM
   * Custom
* JIT
   * LLVM
   * Custom
* Native Gen