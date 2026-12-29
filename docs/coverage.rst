Coverage
========

The register VM can report which lines of the program ran and which branches were taken, without
gcov and without a python-side tool: it knows the line of every instruction (``Proto::lines``,
filled by the compiler from the locations of the statements) and every conditional construct of
the VM is a ``TEST`` + ``JMP`` pair, so the branches are known too.

.. code-block:: text

   lython rvm --coverage --file tests/rvm/fib.py
   lython rvm --coverage=lcov   --file tests/rvm/fib.py > coverage.info
   lython rvm --coverage=json   --file tests/rvm/fib.py > coverage.json
   lython rvm --coverage=annotate --file tests/rvm/fib.py > fib.py.cov

The coverage is off by default: without ``--coverage`` no bitmap is allocated and the dispatch
loop keeps its cost (``scripts/bench.py --coverage`` measures the difference).

Sources: ``src/rvm/coverage.h`` / ``coverage.cpp`` (``Coverage``, ``FileCoverage``, the writers),
``src/rvm/vm.cpp`` (the marking of the instructions and of the branches), ``src/cli/commands/rvm.cpp``
(the flags).


The reports
-----------

``text`` (the default)
   one line per file: the executable lines, the covered ones, the missed ones and the percentage,
   then the same for the branches. A missed line is listed with its number, so a report can be
   read without the source.

``lcov``
   the LCOV trace file (``SF:``, ``DA:<line>,<hits>``, ``BRDA:<line>,<block>,<branch>,<taken>``,
   ``end_of_record``), the format ``genhtml``, ``codecov`` and the editors read. The hits are the
   number of times the line ran (``0``: never), the branches are ``taken`` / ``-`` for the two
   sides of the ``TEST``.

``json``
   the machine readable form (``src/json``), one object per file with the executable lines, the
   covered lines and the branches; what a tool of the host (an editor, a CI job) should consume.

``annotate``
   the source of the file with a marker in front of every line: ``>`` executed, ``!`` executable
   and missed, a space for the lines that are not code (comments, blank lines) and for the lines
   a ``# pragma: no cover`` excludes. The branches are written after the line they belong to.


Line coverage
-------------

A line is *executable* when at least one instruction of the compiled code carries its line
(``Proto::lines``); the lines of the functions and of the classes that never ran are executable
too, which is what a report is for: they show up as missed.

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
asynchronous one. The VM records which side of each of them was taken at those instructions.

A branch is *folded* when the constant folding removed it (``if False:`` and its body, an
``and`` whose left side is a constant): the compiled code holds no test for it, so it is reported
as folded and never as missed.


Excluding code: ``# pragma: no cover``
--------------------------------------

The pragma is read from the comments the parser attaches to the statements
(``StmtNode::comment``, ``src/ast/nodes.h``), before the lowering and the folding:

* on a line (at the end of a statement, or on a line of its own in front of a statement): that
  statement is excluded;
* on a ``def``, a ``class``, an ``if``, a ``for``, a ``while``, a ``try`` or a ``match``: the
  whole block is excluded, from the line of the statement to the end of its body.

An excluded line is not executable: it is neither counted as covered nor as missed, and the
annotate output marks it with a space. ``# pragma: no cover`` alone is enough, the text after it
is free (``# pragma: no cover - a helper of the tests``).


Which files are reported
------------------------

By default a report holds the files of the program only:

* the standard library is left out: the modules of the library directory of the VM
  (``rvm::default_library_dir()``, ``src/rvm/library.h``, the ``lib/`` of the source tree in a
  build tree) and the frozen modules (``<frozen name>``);
* the code compiled at runtime (``<string>``, ``<stdin>``) and the code of the compile time VM.

``--cov-include <glob>`` and ``--cov-omit <glob>`` (repeatable) narrow or widen that: a file is
reported when it matches an ``--cov-include`` (when there is one) and matches no
``--cov-omit``. The patterns are matched against the file name the VM knows (``co_filename``).

.. code-block:: text

   lython rvm --coverage --cov-omit 'lib/*' --file prog.py
   lython rvm --coverage=lcov --cov-include 'src/*' --file prog.py


Threads
-------

``threads`` runs the functions of ``__main__`` in a new VM per OS thread
(``src/rvm/threads.cpp``). Every VM records into the same ``Coverage`` object (shared through a
``std::shared_ptr``, ``VM::coverage``), so the report is the union of what the threads ran.

The merge is keyed on the source lines, never on the instruction counters: each thread compiles
its own copy of the module (``__mp_main__``), so the same line is at another ``pc`` in each VM.


Measuring the overhead
----------------------

``scripts/bench.py --coverage`` times every program of ``tests/bench`` twice, once without and
once with ``--coverage``, and prints the ratio of the two medians:

.. code-block:: text

   python3 scripts/bench.py --lython build/build/Debug/bin/lython --no-python --coverage

The number to quote is the ``cov`` column: the cost of the coverage when it is off is one
predicted branch per instruction, the cost when it is on is the marking of the instructions and
of the branches taken.