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