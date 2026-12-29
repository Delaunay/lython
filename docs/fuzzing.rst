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
  (``parse error`` or ``run error``)
* ``<dir>/<name>.path`` — the decision path on one line, what ``fuzzer -r`` takes back

Replaying
---------

::

   fuzzer module -r out/module_3.path      # or -r 4,0,2,18,...

gives back the program of that path, whatever ``-s`` is. This is how a failure found by
``--check`` is reproduced by hand, and how a test that found one reports it. ``-r`` takes a
comma separated path or a ``<name>.path`` file; with several rules the paths are matched to
them in order, one each (``fuzzer -r a.path -r b.path expr constant`` replays ``a`` of
``expr`` and ``b`` of ``constant``). ``--check`` does not replay: it generates.

The library
-----------

``tests/fuzzer/fuzz_harness.h`` is the API the tests use; ``liblythonfuzz`` holds it with the
grammar (``gr_mod.cpp``, ``gr_statement.cpp``, ``gr_expression.cpp``, ``gr_pattern.cpp``,
``gr_xml.cpp``).

* ``generate_program(rule, seed, max_depth, budget)`` — the program and its decision path
* ``replay_program(rule, path)`` — the same program again, from its path
* ``analyse(program)`` — lexer, parser and sema: the ``Diagnostic`` records, in source order
  (the parser's first; the module is not analysed on top of the parser's errors)
* ``run(program)`` — the register VM: what the program printed and what it raised
* ``save_failure(dir, name, program, note)`` — the two files above

``Outcome`` carries ``parsed``, ``ran``, ``output``, ``error``, the ``diagnostics`` and the
``code`` / ``lineno`` / ``message`` of the first one. The records are copied before the module
they were made of is deleted: a diagnostic's ``anchor`` points into the module.

Two rules to respect when using the library:

* **one rule per ``generate_program`` call, no parallelism.** The rules are memoized in
  ``Forest::forest()``, a process wide singleton: two threads generating at the same time race
  on it. Generate one program at a time.
* **delete what you parse.** ``analyse`` deletes the module it built; a caller that parses on
  its own must delete the ``Module*`` after reading its diagnostics.