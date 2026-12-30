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
``lython test`` is the same command under a second name.

.. code-block:: text

   lython tests [paths...] [-k <substring>] [-x] [-v] [--strict] [--no-stdlib]

Discovery
^^^^^^^^^

The runner walks the paths given on the command line (the current directory when none is given)
and collects the files ``test_*.py`` and ``*_test.py``; a hidden directory, ``__pycache__``,
``build`` and ``node_modules`` are not walked into.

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
    substrings matches. ``-x`` / ``--failfast`` stops at the first test that did not pass.
    ``-v`` / ``--verbose`` lists each test (``id PASSED``, ``id FAILED``, ``id ERROR``).
    ``--strict`` makes the sema diagnostics errors: a file sema rejects is not run (as
    ``lython rvm --strict``). ``--no-stdlib`` runs without the standard library, the VM core
    only.

Exit status
^^^^^^^^^^^

Like pytest: ``0`` every test passed, ``1`` a test failed or errored, ``2`` a path could not be
read or a file could not be collected, ``5`` no test was found.

.. code-block:: text

   $ lython tests tests/cli/tests/failure -v
   tests/cli/tests/failure/test_failure.py::test_ok PASSED
   tests/cli/tests/failure/test_failure.py::test_fails FAILED
   F   tests/cli/tests/failure/test_failure.py::test_fails
         AssertionError
   1 of 2 test(s) did not pass (2 run)
   $ echo $?
   1

Grammar fuzzer
--------------

``tests/fuzzer`` generates random python programs from a grammar of the language and asks
lython what it does with them: ``liblythonfuzz`` (the grammar and the harness,
``fuzz_harness.h``) generates a program, parses and analyses it, runs it on the register VM
and saves the failures with their decision path so they can be replayed. The ``fuzzer``
executable is the manual triage of the generator (``fuzzer module -n 100 -s 1 --check``);
it is not a ctest. See :doc:`fuzzing` for the rules, the options and the replay path.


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