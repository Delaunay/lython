Cyclomatic complexity
=====================

``lython complexity`` measures the cyclomatic (McCabe) complexity of every function and method
of a lython program, from its AST. The pass is ``function_complexity`` (``src/ast/complexity.h``,
``src/ast/ops/complexity.cpp``): it is independent of the CLI, a lint rule could call it too.

::

    lython complexity [paths...] [--min N] [--max N] [--json]

* ``paths``: files or directories (every ``.py`` and ``.ly`` file of a directory). A lython case
  file is read as its code: the ``# >`` header and the ``# >> code::`` line are not python.
* ``--min N``: show only the functions of complexity N and above.
* ``--max N``: exit 1 as soon as a function is above N (for CI), 0 otherwise.
* ``--json``: one JSON array of objects, one per function, instead of the table.

A file that could not be parsed is reported on stderr and the run exits 2, whatever ``--max``
says: a CI gate must not pass on a file it did not look at.

The table is sorted by complexity, the most complex first. The name is qualified by the module:
the last component of the path without its extension (``lib/copy.py`` gives ``copy``, so a method
of a class of that file is ``copy.Class.method``). The second column is the file and the line of
the function, ``path/to/file.py:160``::

    Function                    File                                   Rank  Cplx  Stmts Depth
    complexity.everything       tests/cases/complexity/complexity.py:160  B     6      6      8
    complexity.if_elif_else     tests/cases/complexity/complexity.py:18   A     4      5      4
    complexity.C.method         tests/cases/complexity/complexity.py:171  A     2      2      5

``Stmts`` is the length of the function (the number of statements of its body, the docstring and
the comment lines of the body do not count) and ``Depth`` its maximum nesting depth: a statement
of the body of a function of the module is at depth 2 (the body of the function is one block
deep), a statement of a block inside it is one deeper.

The rank follows radon's:

===========  ==============
complexity   rank
===========  ==============
1-5          A
6-10         B
11-20        C
21-30        D
31-40        E
41 and more  F
===========  ==============

What is counted
---------------

The complexity of a function is ``1 + the number of decision points of its body``:

===================================  =========================================
construct                            counts
===================================  =========================================
``if``                               1, and 1 per ``elif``
``while``, ``for``, ``async for``    1 each
each ``except`` handler of a ``try`` 1 (``try:`` itself is 0, a bare ``try:``
                                     costs 0)
each ``case`` of a ``match``         1, except a wildcard (``case _``,
                                     ``case *_``)
                                     written as the *last* case of the ``match``
the guard of a ``case ... if ...``   1
``and`` / ``or``                     the operands beyond the first (n - 1)
conditional expression               1 (``a if c else b``)
a comprehension                      1 per ``for`` clause and per ``if`` clause
``assert``                           1
``with``, ``async with``             0
the ``else:`` of a loop or of a try  0
===================================  =========================================

``assert``

    radon counts an ``assert``, mccabe's number does not. lython follows radon: an ``assert`` is
    a decision (it can fail).

``with``

    radon does not count a ``with``: it may raise, but it does not branch. lython agrees.

``elif``

    lython's parser pushes every ``elif`` of an ``if`` flat into ``If::tests`` / ``If::bodies``
    (``Parser::parse_if_alt``), there is no nested ``If``. An ``if`` therefore costs
    ``1 + tests.size()``: one for the ``if``, one per ``elif``. An ``else:`` that holds an ``If``
    (an ``elif`` written after an ``else``, which python does not accept) is walked at the depth
    of the ``if`` it belongs to and is not counted as a statement of the body.

``match``

    A ``case`` is a decision, its ``if`` guard is one too.
    A *final* ``case _`` or ``case *_`` binds nothing, it is not a decision; a wildcard written
    before another case is (python warns about the unreachable one, it is still a decision).
    ``case None`` is a ``MatchSingleton``, it is a decision.

Comprehensions

    ``[x for x in xs if p]`` costs 2 (one ``for`` clause, one ``if`` clause); two ``for`` clauses
    cost 2. The element of the comprehension is walked once, at the depth of the comprehension:
    ``[x if y else z for x in xs]`` costs 3 (the ``for`` clause and the conditional expression of
    the element), and a ``lambda`` written in the element gets one record of its own.

Expressions of a statement

    Every expression of a function is walked, not only the ones that sit directly in the test of
    an ``if``: ``return a and b`` costs 2, ``x = 1 if c else 2`` costs 2, a comprehension in an
    assignment costs its clauses, and a ``lambda`` written in a call argument is a function of its
    own. Only the leaves that hold no expression (a constant, a name, an import) stop the walk.

Nested functions, methods and lambdas

    A nested ``def``, a ``class`` body and a ``lambda`` are measured on their own: their body is
    not part of the complexity of the function that holds them, and what the enclosing function
    had counted before them is kept. The ``def`` of a nested function is a statement of the body
    of the function that holds it, so it counts as a statement of that function (radon does the
    same).

    A lambda has no name of its own: python gives every lambda of a scope the name of that scope.
    The records are therefore ``mod.f`` and ``mod.f.<lambda>`` for the lambdas of ``f``, and
    ``mod.<lambda>`` for the lambdas of the module.

Where the numbers differ from radon's and mccabe's

    * ``assert``: radon counts it, mccabe does not, lython counts it (see above).
    * ``match``: radon counts ``len(cases) - 1`` and knows nothing about a guard or about a
      wildcard that binds nothing; lython counts a ``case`` and its guard, and exempts only a
      *final* wildcard. ``match x: case 1 if x: ...`` gives radon 2 and lython 3 (measured);
      ``case _:`` written first and then ``case 2:`` gives radon 2 and lython 3 (counted from
      radon's rule).
    * ``elif``: radon sees the ``elif`` of python's AST as a nested ``If`` and counts one for it;
      lython's AST is flat and counts one per ``elif``. The number is the same.
    * ``boolop`` / ``ifexp``: mccabe's number does not count them, radon's does, lython's does.
    * the ``else:`` of a loop and the ``else:`` of a ``try``: radon counts them (+1 each),
      lython does not (the ticket's rule: an ``else`` is not a decision). ``while x: ... else: ...``
      gives radon 3 and lython 2; a ``try`` with an ``except`` and an ``else`` gives radon 4 and
      lython 3.
    * a ``lambda``: radon folds the decisions of its body into the function that holds it, lython
      gives the lambda a record of its own. ``sorted(xs, key=lambda v: v and 1)`` gives radon 2
      for ``f`` and lython 1 for ``f`` plus 2 for ``f.<lambda>``.
    * The length (``Stmts``) counts the statements of the body, the docstring removed; radon's
      ``lxml`` length counts the lines of the function instead.

Checked against radon
---------------------

The numbers below are radon's (radon 6.0.1, ``radon cc -a -n A --json``) and the ones
``lython complexity --json`` gives for the same file. Every function and method of
``lib/copy.py``, ``lib/functools.py`` and ``lib/contextlib.py`` was compared: 142 functions and
methods, 141 with the same number, the one difference being ``copy._deepcopy_tuple``::

    lib/copy.py::_deepcopy_tuple   radon 6 (B)   lython 5 (A)

    def _deepcopy_tuple(x, memo):
        y = [deepcopy(a, memo) for a in x]      # 1: the comprehension
        try:
            return memo[id(x)]
        except KeyError:                        # 1: the handler
            pass
        for k, j in zip(x, y):                  # 1: the loop
            if k is not j:                      # 1: the if
                y = tuple(y)
                break
        else:                                   # radon counts this, lython does not
            y = x
        return y

The same rule (the ``else:`` of a loop and of a ``try`` is not a decision) is the only one that
makes the two tools differ on these three files; the other differences are the ones listed above
(``assert``, ``match``, a ``lambda`` folded into its function) and none of the functions of these
files uses them.
