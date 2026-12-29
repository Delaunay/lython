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

Two different things are called coverage here.

The tests of the C++ code (which line of ``src/`` the test suite runs) is gcovr: CI builds with
``-fprofile-instr-generate`` and publishes the report of the tests job
(``.github/workflows/tests.yml``, the gh-pages branch holds the history). Locally the ``coverage``
target needs gcovr, which is not installed in the sandboxes; keep ``-DWITH_COVERAGE=OFF`` (the
default of ``tools/lython-build.sh``) and do not build it.

The coverage of a python program (which line of the program ran) is built into the register VM:
``lython rvm --coverage`` and its reports (``text``, ``lcov``, ``json``, ``annotate``), the
``# pragma: no cover`` rules, ``--cov-include`` / ``--cov-omit`` and the default exclusion of the
standard library are documented in ``docs/coverage.rst``.

The tests of that feature pin the reports with expected files, the same way ``tests/rvm/*.out``
pins the output of a program:

* the programs are ``tests/coverage/*.py``, kept out of ``tests/rvm/`` because their report, not
  their output, is the expected result;
* ``tests/coverage/<name>.text`` is the text report, ``<name>.lcov`` the LCOV trace file,
  ``<name>.json`` the json report and ``<name>.annotate`` the annotated source, written by
  ``lython rvm --coverage[=<report>] --file tests/coverage/<name>.py``;
* to regenerate them after a change of the format (and only then: a regenerated file that is not
  a change of the *coverage* is a regression), run

.. code-block:: text

   LYTHON=build/build/Debug/bin/lython
   for f in tests/coverage/*.py; do
       n=$(basename "$f" .py)
       "$LYTHON" rvm --coverage          --file "$f" > tests/coverage/$n.text
       "$LYTHON" rvm --coverage=lcov     --file "$f" > tests/coverage/$n.lcov
       "$LYTHON" rvm --coverage=json     --file "$f" > tests/coverage/$n.json
       "$LYTHON" rvm --coverage=annotate --file "$f" > tests/coverage/$n.annotate
   done

and read the diff before committing it.

The tests of the CLI are the ``tests/cli/*.ly`` programs of the ``lython_*`` ctests: they pin the
exact output of the command with ``PASS_REGULAR_EXPRESSION`` (``tests/CMakeLists.txt``).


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