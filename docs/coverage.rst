Coverage
========

.. note::

   The register VM coverage is built in parts. This page describes the feature as designed; the
   flags and the report formats are the contract, the implementation lives in ``src/rvm/coverage.h``
   and in the CLI wiring (``lython rvm --coverage``, ``lython tests --coverage``).

The register VM can report which lines of a program ran and which of its branches were taken,
without gcov and without a python-side tool: it knows the line of every instruction
(``Proto::lines``, filled by the compiler from the locations of the statements), and every
conditional construct of the VM is a ``TEST`` + ``JMP`` pair, so the branches are known too.

.. code-block:: text

   lython rvm --coverage                 --file prog.py
   lython rvm --coverage --coverage-report lcov     --file prog.py > coverage.info
   lython rvm --coverage --coverage-report json     --file prog.py > coverage.json
   lython rvm --coverage --coverage-report annotate --file prog.py > prog.py.annotated

``lython tests`` runs several files with the register VM, one VM per file, and reports the merged
coverage of all of them:

.. code-block:: text

   lython tests --coverage tests/rvm/
   lython tests --coverage --coverage-report lcov --cov-include 'src/*' tests/

The coverage is off by default: without ``--coverage`` no bitmap is allocated and the dispatch
loop keeps its cost, which is one predicted branch per instruction (``scripts/bench.py
--coverage``, see `Measuring the overhead`_).

Sources: ``src/rvm/coverage.h`` / ``coverage.cpp`` (``Coverage``, ``FileCoverage``, the writers),
``src/rvm/compiler.cpp`` (the branch table of the prototypes), ``src/rvm/vm.cpp`` (the marking of
the instructions and of the branches), ``src/rvm/threads.cpp`` (the coverage shared by the
threads), ``src/cli/commands/rvm.cpp`` and ``src/cli/commands/tests.cpp`` (the flags).


The reports
-----------

``text`` (the default)
   the summary of the ticket: one line per file with ``Stmts``, ``Miss``, ``Branch``, ``Partial``
   and ``Cover``, then a ``TOTAL`` line, then the branches that never ran per file:

   .. code-block:: text

      Name                 Stmts   Miss  Branch  Partial  Cover
      prog.py                 24      3      10        2    87%
      TOTAL                   24      3      10        2    87%
      prog.py:
        line 12: never jumped to the body
        line 19: never jumped past the test

``lcov``
   an LCOV trace file (``SF:``, ``DA:<line>,<taken>``, ``BRDA:<line>,<block>,<branch>,<taken>``,
   ``LF`` / ``LH`` / ``BRF`` / ``BRH``, ``end_of_record``), the format ``genhtml``, ``codecov``
   and the editors read. One record per side of a branch: the jump side first, the fallthrough one
   after it; ``-`` when the two sides are unknown.

``json``
   the machine readable form (``src/json``): one object per file with ``file``, ``statements``,
   ``missed``, ``branches``, ``partial``, ``percent``, ``lines`` and ``branches`` (each branch with
   its ``line``, ``jump``, ``fallthrough`` and ``folded``); what a tool of the host (an editor, a
   CI job) should consume.

``annotate``
   the source of the file with the prefixes of coverage.py: ``>>>>>> `` a line that ran,
   ``!!!!! `` an executable line that never ran, ``????? `` a line whose branch never ran on one
   of its sides. The lines that are not code and the lines a ``# pragma: no cover`` excludes are
   not written at all.

Hits are **not** counted: the recording of a line is a bit that says whether one of its
instructions ran, so every record is ``DA:<line>,1``. Counting would need a counter per
instruction instead of the bitmap; the reports answer covered and missed only.


Line coverage
-------------

A line is *executable* when at least one instruction of the compiled code carries its line
(``Proto::lines``); the lines of the functions and of the classes that never ran are executable
too, which is what a report is for: they show up as missed. A line is covered when one of the
instructions on it ran; the instruction is marked before it runs, so a line whose instruction
raised is covered.

The lines of a multi-line statement carry the line the statement starts at, so a statement spanning
several lines is one executable line. A comprehension is inlined into the enclosing prototype
(PEP 709, the header comment of ``src/rvm/compiler.h``): its lines belong to the scope that holds
it, and the annotate output shows them there.

``exec`` / ``eval`` / ``compile()`` compile code whose file is ``<string>``, and the code of the
compile time VM (``VM::comptime_vm``) is not recorded at all: neither ever appears in a report.


Branch coverage
---------------

Every conditional of the program funnels through ``Compiler::compile_test_jump``
(``src/rvm/compiler.cpp``): ``if`` / ``else``, ``while``, ``and`` / ``or``, a conditional
expression and a ``match`` are lowered to ``If`` nodes (``src/lowering/anf.cpp``) and compiled as
a test and a jump; a ``for`` adds the ``FORITER`` of its iterator and the ``SEND`` of an
asynchronous one. The compiler records one entry per branch (the pc of its ``TEST``, its line, and
which side is the jump one), and the VM sets the bit of the side it took. A branch is *partial*
when one of its two sides never ran.

A branch is *folded* when the constant folding removed it (``if False:`` and its body, an
``and`` whose left side is a constant): the compiled code holds no test for it, so the branches are
read from the source before the folding rewrites the module, and the text report lists such a
branch as ``folded away`` instead of counting it as missed. ``folded`` is also a field of the json
report.


Excluding code: ``# pragma: no cover``
--------------------------------------

The pragma is read from the comments the parser attaches to the statements
(``StmtNode::comment``, ``src/ast/nodes.h``), before the lowering and the folding:

* at the end of a statement (``def ignored():  # pragma: no cover``): that statement is excluded;
* on a ``def``, a ``class``, an ``if``, a ``for``, a ``while``, a ``try`` or a ``with``: the whole
  block is excluded, from the line of the statement to the end of its body.

An excluded line is not executable: it is neither counted as covered nor as missed, and the
annotate output does not write it. The text ``no cover`` inside the comment is enough, what follows
is free (``# pragma: no cover - a helper of the tests``).


Which files are reported
------------------------

By default a report holds the files of the program only:

* the standard library is left out: the modules of the library directory of the VM
  (``rvm::default_library_dir()``, ``src/rvm/library.h``, the ``lib/`` of the source tree in a
  build tree) and the frozen modules;
* the pseudo files, the code compiled at runtime (``<string>``, ``<stdin>``) and the code of the
  compile time VM.

``--cov-include <glob>`` and ``--cov-omit <glob>`` (repeatable) narrow or widen that: a file is
reported when it matches an ``--cov-include`` (when there is one) and matches no ``--cov-omit``.
The patterns are matched against the file name the VM knows (``co_filename``), ``*`` and ``?``
against a whole name.

.. code-block:: text

   lython rvm --coverage --cov-omit 'tests/*' --file prog.py
   lython rvm --coverage --coverage-report lcov --cov-include 'src/*' --file prog.py


Threads
-------

``threads`` runs a function in a new VM per OS thread (``src/rvm/threads.cpp``). Each VM records
its own bitmaps in the prototypes it compiled, and every VM of a run records into the same
``Coverage`` object (shared through a ``std::shared_ptr``, ``VM::coverage`` and
``ThreadJob::coverage``, guarded by ``Coverage::mutex``), so the report is the union of what the
threads ran.

The merge is keyed on the source lines, never on the instruction counters: each thread compiles
its own copy of the module, so the same line is at another ``pc`` in each VM.


``lython tests``
----------------

``lython tests`` runs python files with the register VM and reports their coverage: one VM per
file, all of them sharing one ``Coverage``, the report is the merged one. The arguments are the
files given, or every ``.py`` of the directories given (not recursive). It is a runner, not a
unittest framework: a file is a program and its output is the program's output.

.. code-block:: text

   lython tests --coverage tests/rvm/
   lython tests --coverage --coverage-report json --cov-omit 'lib/*' prog.py helper.py


Measuring the overhead
----------------------

``scripts/bench.py --coverage`` times every program of ``tests/bench`` twice, once with
``lython rvm`` and once with ``lython rvm --coverage``, and prints the ratio of the two medians:
what the recording costs while it runs.

.. code-block:: text

   python3 scripts/bench.py --lython build/bin/lython --no-python --coverage

The cost of the feature when it is *off* -- one predicted branch per instruction -- cannot be
measured that way: both columns are the same binary. It is measured against a build without the
feature, with ``--save`` and ``--compare``:

.. code-block:: text

   # the build without the feature
   python3 scripts/bench.py --lython build/bin/lython --no-python --save before.json
   # the build with it
   python3 scripts/bench.py --lython build/bin/lython --no-python --save after.json --compare before.json

Run both on an optimized build (``-DCMAKE_BUILD_TYPE=RelWithDebInfo``), several times, and quote
the median of the ``speedup`` column.

The number for the pull request is the median of that column over ``tests/bench/fib.py`` and
``tests/bench/arith_loop.py`` (the two that run long enough to be worth timing):

.. code-block:: text

   python3 scripts/bench.py --lython build/bin/lython --no-python fib arith_loop \
       --save after.json --compare before.json

``scripts/bench.py --coverage`` refuses to run on a build whose ``lython rvm`` has no ``--coverage``
(it exits with 2 and says so), so the same script works on both builds.