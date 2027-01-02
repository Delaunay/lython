Fuzzing
=======

lython ships a grammar based fuzzer: it writes random python programs from a grammar of the
language, then asks lython what it does with them. It lives in ``tests/fuzzer`` and is used
two ways: as a command line tool (``fuzzer``, the manual triage) and as a library
(``liblythonfuzz``, what the tests link to generate a program and check what lython made of
it).

The grammar
-----------

``tests/fuzzer/libtest_fuzzer.h`` describes the language with a small DSL (``Builder``) as a
graph of generator nodes. Rules are created lazily and memoized by name in a ``Forest``, so a
recursive rule (``expr`` -> ``binary`` -> ``expr``) resolves to the same node. Every choice a
generator makes goes through ``Generator::next``, which records the decision: the sequence of
decisions is the *decision path*, and it is enough to reproduce a program.

The grammar is in the ``lython::grammar`` namespace: its own ``String``, ``Keyword``,
``Optional``, ``Pair`` nodes and its ``Array`` / ``Str`` aliases would clash with the ones of
the AST, and a program that generates a program *and* analyses it includes both.

Termination is guaranteed by a static ``cost`` on every node (the size of its smallest
derivation, computed by fixed point over the cyclic graph): once the generator is exhausted it
always takes the cheapest alternative.

The rules
---------

``fuzzer -l`` lists them. They are grouped here:

* ``module``, ``mod`` — a whole file (a sequence of statements)
* patterns: ``pattern``, ``match_value``, ``match_singleton``, ``match_sequence``,
  ``match_mapping``, ``match_class``, ``match_star``, ``match_as``, ``match_or``
* statements: ``statement``, ``functiondef``, ``classdef``, ``return_``, ``del``, ``assign``,
  ``typealias``, ``aug_assign``, ``ann_assign``, ``for_``, ``while_``, ``if_``, ``with``,
  ``match``, ``raise``, ``try_``, ``try_star``, ``assert_``, ``import``, ``import_from``,
  ``global``, ``nonlocal``, ``expression``, ``pass``, ``break_``, ``continue_``
* expressions: ``expr``, ``bool_``, ``namedexpr``, ``binary``, ``unary``, ``compare``,
  ``lambda``, ``ifexp``, ``await``, ``yield``, ``yield_from``, ``call``, ``formatted_value``,
  ``joined_str``, ``constant``, ``attribute``, ``subscript``, ``starred``, ``name``, ``list``,
  ``slice``, ``tuple``, ``dict``, ``set``, ``listcomp``, ``setcomp``, ``dictcomp``,
  ``generatorexp``
* the lython extension: ``xml``
* the typed subset (``gr_typed.cpp``): ``typed_program``, ``typed_statement``, ``typed_expr``,
  ``typed_atom`` — programs that parse, pass sema and print one line (see `The seeded tests`_)

The command line
----------------

::

   fuzzer [rule...] [-n count] [-s seed] [-d depth] [-b budget] [-o dir] [-r path] [-l] [--check]

* ``rule`` — the rules to generate, all of them when none is given
* ``-n <count>`` — samples per rule (default 1); sample ``i`` uses the seed ``seed + i``
* ``-s <seed>`` — the seed of the first sample (default: ``std::random_device``)
* ``-d <depth>`` — the nesting the generator reaches before it only makes the cheapest choices
  (default 10)
* ``-b <budget>`` — the number of tokens it writes before that (default 250)
* ``-o <dir>`` — write each sample to ``<dir>/<rule>_<i>.py`` instead of stdout
* ``-r <path>`` — replay a decision path instead of generating (see below)
* ``-p`` — accepted and ignored: the decision path is always printed
* ``-l`` — list the rules
* ``--check`` — parse, analyse and run each sample instead of printing it

Every sample is printed with a header naming the rule, the seed and the decision path::

   # rule: expr seed: 42
   # path: 3,0,2,18,...
   f"{(True - a)!r}" ; assert [*f""]

The same ``(rule, seed, -d, -b)`` always gives the same program.

A replayed sample keeps the same header, with ``(replayed)`` instead of the seed: it does not
depend on one.

``--check``
-----------

``--check`` is the triage of the generator: for each sample it runs the pipeline and prints
what lython did with it::

   $ fuzzer module -n 20 -s 1 --check
   ok   module #1
   FAIL module #2 parse E-syntax line 4: SyntaxError: await expression cannot be used ...
   FAIL module #3 run: NameError: name 'x' is not defined
   ...
   19 failure(s)

* ``ok`` — the program parsed, was analysed and ran without raising
* ``FAIL ... parse <code> line <n>: <message>`` — the parser rejected it; the code is the
  stable diagnostic code (``E-syntax``, ...) and the line the record points at
* ``FAIL ... sema <code> line <n>: <message>`` — it parsed but sema rejected it, with the
  code of the first of its records
* ``FAIL ... run: <error>`` — it parsed and analysed but the register VM raised (a traceback,
  or the ``SyntaxError`` of the compiler which stops the program before it starts)

A generated program is not required to run: the generator writes syntactically and semantically
valid code only for the rules that can be (``expr``, ``constant``, ...), and the point of
``--check`` is to see which stage of lython chokes and with what. With ``-o <dir>`` each
failure is also written to the directory.

The failure directory
---------------------

``save_failure`` (and ``--check -o``) writes two files per failure:

* ``<dir>/<name>.py`` — the program, with a ``# rule / seed / path`` header and the note
  (``parse error``, ``sema error`` or ``run error``), and the generation limits it was made
  with (``# depth: <max_depth> budget: <budget>``)
* ``<dir>/<name>.path`` — the decision path on one line, what ``fuzzer -r`` takes back
  (its second line holds the same limits, what ``-r`` reads back)

Replaying
---------

::

   fuzzer module -r out/module_3.path      # or -r 4,0,2,18,...

gives back the program of that path, whatever ``-s`` is. This is how a failure found by
``--check`` is reproduced by hand, and how a test that found one reports it. ``-r`` takes a
comma separated path or a ``<name>.path`` file; with several rules the paths are matched to
them in order, one each (``fuzzer -r a.path -r b.path expr constant`` replays ``a`` of
``expr`` and ``b`` of ``constant``). ``--check`` does not replay: it generates.

A file argument is recognised by its ``/``, its ``.path`` suffix or a second line; a bare
comma list is taken as the path itself.

The decision path alone is not enough to replay a program: the generator takes its cheapest
choices once it is exhausted, and whether it is exhausted depends on ``-d`` / ``-b``. A
``<name>.path`` file therefore carries the limits the program was generated with and ``-r``
reads them back, so a failure saved with ``-d 25 -b 1000`` replays with the same ones. Give
``-d`` / ``-b`` on the command line to override them, wherever they are relative to ``-r``
(``fuzzer module -r out/module_3.path -d 3`` gives the same program as
``fuzzer module -d 3 -r out/module_3.path``; a bare comma list has no limits to read, so it
replays with the limits of the command line, the defaults 10 and 250).

``--check -o <dir>`` creates ``<dir>`` when it does not exist.

The library
-----------

``tests/fuzzer/fuzz_harness.h`` is the API the tests use; ``liblythonfuzz`` holds it with the
grammar (``gr_mod.cpp``, ``gr_statement.cpp``, ``gr_expression.cpp``, ``gr_pattern.cpp``,
``gr_xml.cpp``).

* ``generate_program(rule, seed, max_depth, budget)`` — the program and its decision path
* ``replay_program(rule, path, max_depth, budget)`` — the same program again, from its path
  and the limits it was generated with (see `Replaying`_)
* ``analyse(program)`` — lexer, parser and sema: the ``Diagnostic`` records, in source order
  (the parser's first; the module is not analysed on top of the parser's errors)
* ``run(program)`` — the register VM: what the program printed and what it raised
* ``python_output(program)`` — the output of the same program under CPython (``""`` when
  ``python3`` is not there or the program raised); see `The CPython oracle`_
* ``save_failure(dir, name, program, note)`` — the two files above
* ``read_limits(file)`` — the ``max_depth`` / ``budget`` a saved program was made with

``Outcome`` carries ``parsed``, ``ran``, ``output``, ``error``, the ``diagnostics`` and the
``code`` / ``lineno`` / ``message`` of the first one. The records are copied before the module
they were made of is deleted, and their ``anchor`` (which points into it) is nulled: a
``Diagnostic`` copy never outlives the module it was made of.

Two rules to respect when using the library:

* **one rule per ``generate_program`` call, no parallelism.** The rules are memoized in
  ``Forest::forest()``, a process wide singleton: two threads generating at the same time race
  on it. Generate one program at a time.
* **delete what you parse.** ``analyse`` deletes the module it built; a caller that parses on
  its own must delete the ``Module*`` after reading its diagnostics.

The seeded tests
----------------

``tests/fuzz_test.cpp`` (the ``fuzz_test`` binary, the ctest ``fuzz``, label ``fuzz``) runs a
fixed set of seeded programs through the harness. The ctest is run alone with ``ctest -L fuzz``
(the label); ``ctest -R fuzz`` also matches ``lython_fmt_fuzz``, whose name only holds the word,
and ``ctest -R '^fuzz$'`` the new test alone. Every case is seeded, so a failure names the
rule, the seed, the decision path and the program, and writes it to ``fuzz_failures/`` next to
the binary (``LY_FUZZ_DIR=<dir>`` moves it) as ``<rule>_<seed>_<seed-base>.py`` and its
``.path``. The seeds of the run and the long sweep are in `The seeds, the ctests and the long
sweep`_, and how a failure is reproduced is in `Reproducing a failure`_.

* ``FUZZ_typed_programs`` — seeds 0..100 of ``typed_program`` (``-d 4 -b 120``): the program
  must have no diagnostic at all (that is what ``lython rvm --strict`` would reject), must run,
  and must print one non-empty line — the same line when the program runs a second time
  (determinism)
* ``FUZZ_module_parses`` — seeds 0..7 of ``module``: the grammar must only write valid python, a
  program that does not parse is a generator bug. Every diagnostic the program does get is
  acceptable, a crash is not
* ``FUZZ_round_trip`` — the eight ``module`` programs: ``parse`` → ``print(mod)`` → ``parse``
  again must give the same tree (``equal`` is structural, the locations of the second parse do
  not matter). **It fails today, on purpose**: the printer is not idempotent on two constructs
  the grammar writes — the two statements of a ``;`` chain come out on one line with two spaces
  (``a;  b``, which the parser reads as one extra statement) and the parentheses of a starred
  call are lost (``(()) * args`` prints as ``() * args``) — so most of the eight seeds fail (six
  of the eight sections today). Both are the printer's, both are reported to the project, so the
  case is tagged ``[!shouldfail]``: Catch2 runs it and passes it while it fails, and fails it the
  moment it starts passing, which is when the tag comes off. The ctest ``fuzz`` runs the whole
  binary, so it stays green while the case fails and turns red when the printer is fixed; the
  other three cases keep it red on any regression of their own
* ``FUZZ_no_crash`` — 60 programs of nine untyped rules (``module``, ``statement``, ``expr``,
  ``assign``, ``for_``, ``if_``, ``functiondef``, ``classdef``, ``pattern``): the whole pipeline
  (``analyse`` then ``run``), no crash, no hang, no assert; every diagnostic is acceptable

The whole binary takes 1.1 s in a Debug build (``time ./bin/fuzz_test``), so the ctest keeps the
120 s timeout and is not split into sections.

The mutation tests
------------------

``tests/fuzzer/fuzz_mutate.{h,cpp}`` is a second generator, and the opposite one: instead of
writing a program that is valid, it takes a program and breaks it in exactly one known way, so
that the diagnostic lython gives can be checked rather than merely tolerated. ``mutate`` knows
**seven** mutations -- ``delete_definition`` (drop the line that defines a name, keep a use of
it), ``annotation_type`` (the value of an annotated assignment, of the other type),
``call_arity`` (drop one argument of a call to a user function), ``drop_bracket``,
``bad_indent``, ``return_outside`` and ``break_outside`` -- and applies **one break per
program**: each mutant is made on the program as it was generated, never on another mutant, so
a mutant carries one cause and one expected diagnostic. The mutations are line based and the
line a mutant reports (``Mutant::line``) is a line **of the mutant**, never of the program it
came from, a mutation that drops a line shifting every line after it.

What is checked is the **code** of the record and nothing else, with two exceptions: the
wording of the two ``SemaSyntaxError`` messages (``'return' outside function`` of
``return_outside`` and ``'break' outside loop`` of ``break_outside``), whose message is part of
the contract because the code alone does not say which of the two it is. The line follows the
same rule as everywhere else: a **parser** record (``E-syntax``, ``E-indentation``, ``E-tab``,
``E-eof``) is reported where the parser stopped, so its line is the record's own and is only
checked to be a line of the mutant; a **sema** record (``E-name-undefined``,
``E-type-incompatible``, ``E-type-arity``) is on the line of the statement that is wrong, and
the mutation must name the shape it expects without naming the line -- except
``delete_definition``, whose ``Mutant::line`` is ``-1`` because the text cannot say which use
the analysis reports first (the records come in source order and are only sorted by line at the
end of ``exec``, and the first undefined use of a name is reported once per ``Name`` node).
There the record's line is checked to be a line of the mutant, and its message to name the name
the definition left undefined. A mutant whose shape the program does not have is **not applied**
(``applied == false``): the caller reports it as a skip and counts it, and a run over a set of
seeds in which every mutant was skipped fails, because a sweep that checked nothing is not a
green sweep.

The breadth is the sweep (``FUZZ_mutations``: sixteen seeds of ``typed_program``, ``-d 4 -b 120``,
every mutation of every one) and the pin is the **checked-in corpus** under
``tests/fuzz/cases/``: ``mutation_base.py`` is one small program and ``mutation_corpus.txt``
holds, per mutation, the code, the absolute line and the name the mutant must give, so the
mutation semantics stay pinned even if the generator of ``gr_typed.cpp`` changes -- a wrong
line there is the fastest way to catch a regression in the mutation engine. ``mutation_strict.txt``
pins the exact two report lines ``report_strict`` (``src/rvm/vm.cpp``) prints for one corpus
mutant, so the wording of the ``--strict`` report is part of the contract too.

Four ctests run these, all with the label ``fuzz``: ``fuzz`` runs the whole ``fuzz_test`` binary,
``fuzz.mutations`` runs ``FUZZ_mutations`` alone (the sweep), and ``fuzz.mutations.strict_cli``
and ``fuzz.mutations.corpus`` run the other two. Reproducing a failure is the same as for a
generated program: the case names the rule, the seed and the limits, and writes the mutant to
``fuzz_failures/`` next to the binary (``LY_FUZZ_DIR=<dir>`` moves it). The mutant itself is
``fuzz_failures/<mutation>_<rule>_<seed>_<seed-base>.py`` -- ``lython lint`` on that file shows
the diagnostic that was expected or not (the file is a program as it is, see `Reproducing a
failure`_). Its ``.path`` is the decision path of the *program it came from*, so
both ways of getting that program back give the source, not the mutant: ``fuzzer <rule> -s <seed>
-d <depth> -b <budget>``, or ``fuzzer <rule> -r <name>.path`` with the limits the mutant was made
with read back from the file.

The seeds, the ctests and the long sweep
----------------------------------------

Every case is seeded, so the set of programs a run walks is fixed and a failure is a seed and
nothing else. With no argument ``fuzz_test`` is the CI set:

* ``FUZZ_typed_programs`` — the seeds 0..100 of ``typed_program`` (``-d 4 -b 120``)
* ``FUZZ_module_parses``, ``FUZZ_round_trip`` — the seeds 0..7 of ``module`` (``-d 10 -b 250``)
* ``FUZZ_no_crash`` — 10 seeds of ``module``, 10 of ``statement``, 10 of ``expr`` and 5 each of
  ``assign``, ``for_``, ``if_``, ``functiondef``, ``classdef``, ``pattern`` (60 programs)
* ``FUZZ_mutations``, ``FUZZ_mutations_strict_cli`` — the 16 seeds 0, 1, 2, 4, 5, 6, 7, 8, 9,
  12, 13, 15, 16, 17, 18, 19 of ``typed_program``: not every seed of 0..19, seeds 3, 10, 11 and
  14 are left out of the curated list (see below)
* ``FUZZ_mutations_corpus`` — the checked-in corpus, no seed at all

Four ctests run them, all with the label ``fuzz``: ``fuzz`` runs the whole binary, and
``fuzz.mutations``, ``fuzz.mutations.strict_cli`` and ``fuzz.mutations.corpus`` one case each.
``ctest -R '^fuzz'`` runs the four (``ctest -R fuzz`` also matches ``lython_fmt_fuzz``, whose
name only holds the word); ``ctest -L fuzz`` runs them by label. The whole binary takes 1.1 s
in a Debug build (``time ./bin/fuzz_test``), so every one of them keeps the 120 s timeout and
none is split into sections: the tests job of CI runs ctest with ``--timeout 60`` and the
sanitizers job with ``--timeout 600``, and the sweep is well inside both (the sanitized build
runs it 2-5x slower and still under a minute).

``fuzz_test`` takes two options, which Catch2 does not parse (``tests/fuzz_main.cpp`` — the main
of this binary alone, ``tests/main.cpp`` and every other test binary are untouched — reads them
off the command line and keeps them out of Catch2's way):

* ``--seed-base <n>`` — the sweep starts at that seed instead of 0
* ``--count <n>`` — the ``n`` seeds ``base .. base + n - 1`` of **every** sweep, whatever the
  size of its fixed set: ``--count 2000`` walks 2000 seeds of ``typed_program``, of ``module``
  and of each mutation sweep, not the 101 / 8 / 16 of the CI set. ``--count 0`` keeps the fixed
  set of each case (moved by ``--seed-base``). The mutation sweeps keep their curated list when
  no ``--count`` is given, so they never walk a seed the list leaves out

::

   ./bin/fuzz_test                                    # the CI set, what ctest runs
   ./bin/fuzz_test --seed-base 100000 --count 2000    # the long sweep
   ./bin/fuzz_test FUZZ_mutations --count 20          # one case, 20 seeds

A value that is not a number, negative, or an option with no value is an error and stops the
run: a sweep that walked the CI set while someone asked for another one would be a green run
that checked nothing.

The long sweep is a target, never a ctest — a 2000 seed sweep takes minutes and would make the
CI depend on how long a machine takes:

::

   make fuzz-long            # ctest -R '^fuzz' first, then the binary over 2000 seeds
   make fuzz-long FUZZ_COUNT=200 FUZZ_SEED_BASE=500000

``make fuzz-long`` runs the seeded ctests first (the run CI makes, so a regression of the sweep
is caught before the long one) and then ``fuzz_test --seed-base 100000 --count 2000``. The
CMake custom target behind it is ``fuzz-long`` in ``tests/CMakeLists.txt``
(``cmake --build build/build/Debug --target fuzz-long``); its two numbers are cache variables
of their own, so a shorter sweep does not need the Makefile::

   cmake -B build/build/Debug -DFUZZ_COUNT=200
   cmake --build build/build/Debug --target fuzz-long

The mutation sweeps walk the sixteen seeds of the CI set when no ``--count`` is given, and the
seeds ``base .. base + n - 1`` when one is: ``--seed-base 100000`` alone is the sixteen moved,
``--seed-base 100000 --count 2000`` the 2000 of ``make fuzz-long``. The sixteen are a curated
list and not 0..15: seeds 3, 10, 11 and 14 are left out because the mutation engine cannot apply
a mutation to the programs those seeds generate (``delete_definition`` on them picks a name that
is assigned again later, so the mutant is a valid program and the case fails although lython is
right). A long sweep walks every seed and is red on what the curated list never reached, so
``make fuzz-long`` is red today and exits non-zero.

What it walks into, measured on this tree (Debug, ``--seed-base 100000 --count 2000``, 3m57s,
11790 assertions, 95 failed -- every one of them ``FUZZ_module_parses``):

* the ``module`` rule writes python that does not parse on 43 of the 2000 seeds (2.2%), from
  ``await`` in a position python forbids it -- ``def b(kwargs, /, cls: await "".kwargs)`` and
  ``def k[b: ( await "hello"), ...]``. That is a bug of the *generator*, not of lython: the
  parser is right to refuse both lines. The CI set (``module`` seeds 0..7) is clean; over
  ``--count 200`` it is 21 of 200 (10.5%), and over the 50 seeds 500000..500049 that
  ``FUZZ_COUNT=50 FUZZ_SEED_BASE=500000`` walks, 8 of 50 (16%). The rate is not uniform, so a
  short sweep is not a small sample of the long one.
* ``FUZZ_module_parses`` checks that with a fatal ``REQUIRE`` and one ``DYNAMIC_SECTION`` per
  seed, and a fatal assertion aborts the process: the sweep dies on the first bad seed (100012
  here) with ``SIGABRT`` and never reaches the ones after it. The 95 above are what Catch2 had
  reported when it died, not a count of bad seeds.

Every failure is written to ``fuzz_failures/`` with its decision path -- that is the program a
ticket about it carries. Both gaps are tickets of their own. A sweep that found nothing at all
would be a sweep that checked nothing, and the cases say so (``FUZZ_mutations`` fails when every
mutant of its seeds was skipped).

Reproducing a failure
---------------------

A failing case writes the program to ``fuzz_failures/`` next to the binary (``LY_FUZZ_DIR=<dir>``
moves it) and prints the command that gives it back:

::

   $ ctest -R '^fuzz.mutations$' --output-on-failure
   FUZZ_mutations
     typed_program seed 10
   ../../../tests/fuzz_test.cpp:760: FAILED:
     REQUIRE( (!o.parsed || has_blocking(o.diagnostics)) )
   with message:
     mutation delete_definition: expected E-name-undefined line -1, got (none)

The ``INFO`` of the failure (the rule, the seed, the limits, the decision path, the program and
the file it was written to) is printed when the run is verbose enough to show it:
``./bin/fuzz_test FUZZ_mutations -s``. It is the same information the file holds, and the file is
what a ticket carries.

* ``<rule>_<seed>_<seed-base>.py`` — a generated program (``FUZZ_typed_programs``,
  ``FUZZ_module_parses``, ``FUZZ_no_crash``): the program with its ``# rule / seed / depth /
  budget / path`` header and the note of the failure
* ``<mutation>_<rule>_<seed>_<seed-base>.py`` — a mutant (``FUZZ_mutations``,
  ``FUZZ_mutations_strict_cli``): the mutated program, whose ``.path`` is the decision path of
  the *program it came from*

The seed base is in the name so two runs over two seed ranges do not overwrite each other. Two
ways to get the source back -- **always with the rule**: a path holds no rule of its own, and
without one ``fuzzer -r`` replays it as ``module``, which writes a different program. Both give
the *program the seed generated*, never the mutant (the ``.path`` of a mutant is the decision path
of the program it came from):

::

   fuzzer typed_program -s 10 -d 4 -b 120
   # rule: typed_program seed: 10
   # path: 1,1,0,4,1,2,...
   i0: int = 0
   i1: int = 1
   ...

   fuzzer typed_program -r fuzz_failures/delete_definition_typed_program_10_0.path
   # rule: typed_program (replayed)
   # path: 1,1,0,4,1,2,...
   i0: int = 0
   i1: int = 1
   ...

The mutant itself is read with the linter, which is the same analysis the case ran. The saved
file is a program as it is: every header line and the note of the failure are ``#`` comments, so
nothing has to be stripped first. The note is one line -- what the check adds to it is folded
onto it, and the diagnostic the note ends with is folded too, so a note that quotes a source line
stays a comment. The mutant is a program of its own and not a clean one, so ``lython lint`` on it
reports the diagnostic the case expected (or nothing, when the gap is that lython accepted it):

::

   $ lython lint fuzz_failures/delete_definition_typed_program_500068_500068.py
   (no output: the mutant parses and sema finds nothing -- that is the gap, ticket 0884198f)

   $ head -5 fuzz_failures/delete_definition_typed_program_500068_500068.py
   # rule: typed_program seed: 500068
   # depth: 4 budget: 120
   # path: 0,3,0,4,4,5,1,2,...
   # mutation delete_definition on typed_program seed 500068 (line 1: i0: int = 0) -- expected E-name-undefined line -1, got (none) the mutant is accepted

A crash found is its own ticket, with the minimized program attached: the ``.py`` in
``fuzz_failures/`` is exactly that program, and the ``.path`` is what makes it reproducible
without the seed. The ticket names the rule, the seed, the limits and the command above, and
carries the file. A crash of the fuzzer itself (a signal, an abort, a hang) is the same: the
last program it wrote is the one to attach, and ``fuzzer <rule> -r <name>.path`` gives it back
whatever the seed was.

The CPython oracle
------------------

``FUZZ_typed_programs`` has an optional differential step, off by default and never in CI:

::

   LY_FUZZ_PYTHON=1 ./bin/fuzz_test FUZZ_typed_programs

The variable is set when it holds a value that is not empty and not ``0`` (``LY_FUZZ_PYTHON=0``
stays off). With it set, each typed program is also written to a temp file and run with
``python3`` (``python`` on Windows), and the line CPython prints is compared with the one lython
printed. The typed rule is in the common subset of the two languages, so this is the strongest
oracle for it; the in-tree oracle stays "sema clean + the register VM ran + one non-empty line,
the same line twice", because CI has no guarantee on which interpreter it has. A program that
raises under CPython reports ``""`` and fails the comparison: the typed programs are not supposed
to raise.
