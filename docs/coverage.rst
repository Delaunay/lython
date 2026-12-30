Coverage (design, not implemented)
==================================

.. warning::

   **Not implemented yet.** This page is the design of ticket ``1b830eeef446`` (built-in line and
   branch coverage in the register VM). No build of lython has ``--coverage``,
   ``--coverage-report``, ``--cov-include`` / ``--cov-omit`` or ``lython tests --coverage`` today:
   the commands below fail with ``Unknown argument``, and ``src/rvm/coverage.h`` /
   ``coverage.cpp`` do not exist. The implementation is ticket ``98907baa0951`` (recording and the
   text report, then the lcov / json / annotate reports, then the CLI and the threads). When it
   lands, this page must be checked against its code and rewritten as the reference: until then
   every name, flag and format here is planned and may change.

The register VM will be able to report which lines of a program ran and which of its branches were
taken, without gcov and without a python-side tool. Two facts of the current VM make that cheap:

* every instruction already carries its source line (``Proto::lines``, filled by
  ``Compiler::emit`` from the location of the statement being compiled);
* every conditional construct (``if`` / ``while`` / ``for``, ``and`` / ``or``, conditional
  expressions, ``match``) is compiled through ``Compiler::compile_test_jump`` as a ``TEST`` +
  ``JMP`` pair, and the remaining branch points are ``FORITER`` and ``SEND``.


Planned command line
--------------------

``argparse`` has no ``--flag=value`` options, so the plan is a boolean ``--coverage`` and a
separate ``--coverage-report`` (``text`` by default). The report is printed on stdout after the
program's own output.

.. code-block:: text

   lython rvm --coverage --file prog.py
   lython rvm --coverage --coverage-report lcov     --file prog.py > coverage.info
   lython rvm --coverage --coverage-report json     --file prog.py > coverage.json
   lython rvm --coverage --coverage-report annotate --file prog.py > prog.py.annotated

``lython tests`` (an empty command today) is planned as a small runner: every ``.py`` file given
(or found in the directories given) runs in its own VM, and one report covers all of them. It is
not meant to be a unittest framework.

.. code-block:: text

   lython tests --coverage tests/coverage/
   lython tests --coverage --coverage-report lcov --cov-include 'src/*' prog.py helper.py


Planned reports
---------------

``text`` (the default)
   one row per file plus a total, then the partial branches:

   .. code-block:: text

      Name                 Stmts   Miss  Branch  Partial  Cover
      tests/coverage/x.py     24      3      10        2    87%
      TOTAL                   24      3      10        2    87%

   A partial branch is listed as ``line 12: never jumped to 15`` (the line of the test and the
   line of the side that never ran).

``lcov``
   an LCOV trace file: ``SF:``, ``DA:<line>,<hits>``, ``BRDA:<line>,<block>,<branch>,<taken>``,
   ``LF`` / ``LH`` / ``BRF`` / ``BRH``, ``end_of_record``. The recording is a bitmap (ran or did
   not run), so the first version writes ``DA:<line>,1`` for a covered line; real hit counts
   would need a counter per instruction and are not planned.

``json``
   one object per file with ``file``, ``statements``, ``missed``, ``branches``, ``partial``,
   ``percent``, ``lines`` and ``branches``, written with ``src/json`` like the json diagnostics.

``annotate``
   the source with the coverage.py prefixes: ``>>>>>> `` covered, ``!!!!! `` missed,
   ``????? `` partial or excluded. The source is read through the loader, so frozen modules can
   be annotated too.


Planned rules
-------------

Lines
   A line is executable when an instruction of the compiled code carries it. The functions that
   never ran are compiled too, so their lines show up as missed. A line is covered when one of
   its instructions ran; the plan marks an instruction right after it is fetched, so a line whose
   instruction raised counts as covered. A multi-line statement is one executable line (its
   instructions carry its first line). Comprehensions are inlined into the enclosing function
   (PEP 709, see the header comment of ``src/rvm/compiler.h``), so their lines belong to that
   scope.

Branches
   The compiler records one entry per ``TEST`` / ``FORITER`` / ``SEND`` and the VM records which
   side ran. A branch is *partial* when one of its two sides never ran. A branch removed by the
   constant folding (``if False:``) leaves no test in the compiled code: it is at least never
   reported as missed. Showing it as ``folded`` needs the branches of the module before the
   folding; the plan calls this the least well-defined requirement and allows "absent, not
   reported" if the comparison proves unreliable.

``# pragma: no cover``
   read from the comments the parser attaches to statements (``StmtNode::comment``), before the
   lowering and the folding. A trailing pragma excludes its statement; on a ``def``, a ``class``
   or an ``if`` it excludes the whole block. Excluded lines count neither as covered nor as
   missed.

Files
   By default the report leaves out the standard library (the files under
   ``rvm::default_library_dir()``, ``src/rvm/library.h``) and the pseudo files (``<string>``
   from ``exec`` / ``eval`` / ``compile()``, ``<stdin>``, ``<frozen ...>``, ``<thread>``). The
   compile time VM never records. ``--cov-include <glob>`` / ``--cov-omit <glob>`` (repeatable)
   select the files by name.

Threads and several VMs
   ``threads`` starts a new VM per OS thread, and ``lython tests`` one VM per file. Each VM
   records into the prototypes it compiled, and the results are merged into one report. A child
   VM recompiles the module, so the same line sits at a different ``pc`` in each VM: the merge is
   keyed on source lines (and branches on their line), never on ``pc``.


Overhead
--------

The ticket requires the feature to cost close to nothing when it is off. The plan adds one null
check per executed instruction (``if (coverage != nullptr)`` after the fetch in ``VM::run``),
with the marking out of line. **That cost has not been measured**: there is no build with the
check yet. The pull request of the implementation must quote the measured number, obtained with
``scripts/bench.py`` as follows, on an optimized build (``-DCMAKE_BUILD_TYPE=RelWithDebInfo``).

The cost when *off* is a comparison of two binaries: one built from master before the feature,
one built with it.

.. code-block:: text

   # build of master, before the feature
   python3 scripts/bench.py --lython build/bin/lython --no-python fib arith_loop --save before.json
   # build with the feature
   python3 scripts/bench.py --lython build/bin/lython --no-python fib arith_loop \
       --save after.json --compare before.json

The ``speedup`` column of the second run is the number to quote (repeat it a few times, the
timings are noisy).

The cost when *on* (what the recording costs while it runs) is one binary run with and without the
flag: ``scripts/bench.py --coverage`` times each program both ways and prints the ratio. On a build
without ``lython rvm --coverage`` (every build today) it exits with status 2 and says so instead
of printing a ratio.

.. code-block:: text

   python3 scripts/bench.py --lython build/bin/lython --no-python --coverage
