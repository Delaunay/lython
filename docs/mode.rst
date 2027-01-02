The mode: the strictness dial
=============================

``lython`` analyses a file under one setting: the **mode**. It says how much of the analysis runs,
so that the same tool can be used on a plain python project (only what python also reports) and on
a lython one (every diagnostic, the behaviour of a ``.ly`` file). The mode is an *analysis* choice:
it changes which diagnostics are produced, not what the program does.

The three modes
---------------

``python``
    what python also reports: the core codes only (an unknown name, an unknown attribute, an
    import that cannot be resolved, a syntax error, an indentation error, a tab error, a recursion
    that went too deep).

``gradual``
    the core codes and the type diagnostics python's type checker also has (an incompatible
    assignment, a call that is not callable or has the wrong arity, an operand an operator does not
    take, an index out of range, a value that cannot be unpacked, a recursive definition).

``lython``
    every diagnostic, the lython rules included. This is the behaviour of a ``.ly`` file.

Where the mode comes from
-------------------------

The commands ask for a mode first: ``lython lint`` asks for ``lython`` when the command line names
none (it reports every diagnostic, the behaviour it has always had), the other commands ask for
none and let the file decide. Each rung below is then read on top of what is there:

1. **the mode the command asked for**, or **the extension of the file** when it asked for none:
   ``.py`` is ``python``, ``.ly`` is ``lython``; anything else (the code of a REPL, of a string)
   is ``lython`` (``Mode::mode_of_path``, ``src/mode.h``).
2. **the pyproject.toml of the project**: the ``[tool.lython]`` table of the nearest one, walking
   up from the file (``src/pyproject.h``).
3. **the pragma of the file**: ``# lython: mode=gradual`` in its leading comments, or in its
   docstring (``Parser::pragma_mode``, ``src/parser/parser.cpp``).
4. **the command line**: ``--mode``, which wins over all of them -- and a mode named there is not
   overridden by the pragma of the file (``AnalysisOptions::mode_from_command_line``).

The pragma
----------

One line, ``# lython: <key>=<value>``, in the leading comments of the file (before the first
statement) or in its docstring::

    # lython: mode=gradual
    # lython: features=xml,ifexp
    # lython: disable=E-type-arity
    # lython: enable=E-lython-redeclared

``mode`` names one of the three modes; an unknown name is not a mode and changes nothing.
``features`` names the features of the file (``src/lython_features.h`` holds the list),
``disable`` / ``enable`` the diagnostic codes (they win over the mode: a dropped code is dropped
whatever the mode is, an enabled one is reported whatever it is).

The keys of pyproject.toml
--------------------------

::

    [tool.lython]
    mode = "gradual"
    features = ["xml"]
    enable = ["E-lython-redeclared"]
    disable = ["E-type-arity"]
    python-path = ["src"]

The reader is the flat table only (``src/pyproject.cpp``): a document with no ``[tool.lython]``
table changes nothing, and a malformed one is no project.

The command line
----------------

``lython lint``, ``lython fmt``, ``lython complexity``, ``lython tests`` / ``lython test`` and
``lython mcp`` take the same options::

    --mode python|gradual|lython     how much of the analysis runs
    --enable-code CODE               report a code whatever the mode is (repeatable)
    --disable-code CODE              drop a code whatever the mode is (repeatable)
    --feature NAME                   the feature a file uses (repeatable)
    --python PATH                    a source root the imports are looked up in (repeatable)
    --no-pyproject                   ignore the pyproject.toml of the project

The ``=`` spellings (``--mode=python``) work too: ``src/cli/mode_options.cpp`` reads them off the
command line of the process before argparse sees them, the same way ``--path=`` is read for the
coverage options (``src/cli/coverage_options.cpp``). An option whose value cannot be read
(``--mode bogus``, ``--enable-code`` with no value) is a usage error: the message goes to stderr,
the exit status is 2.

The codes and their level
-------------------------

The table of the codes is ``LYTHON_DIAGNOSTIC_CODES`` (``src/diagnostic_codes.h``); the table of
the errors of sema and of their level is in `sema <sema.html>`_. A code the table does not know is
``core``: a diagnostic of a new code is reported by every mode rather than silently dropped.

The filter
----------

Two rules, one file (``src/diagnostics.h``):

``diagnostic_allowed(Diagnostic const&, AnalysisOptions const&)``
    the mode: a code the command line enabled is reported, otherwise the level of the code decides.

``diagnostic_shown(Diagnostic const&, AnalysisOptions const&)`` and
``filter_diagnostics(Array<Diagnostic>, AnalysisOptions const&)``
    the mode and the codes the command line dropped (``--disable-code``, the ``disable`` key of
    pyproject.toml).

The mode is an analysis choice and sema applies it at the source:
``SemanticAnalyser::sema_error`` drops an error whose code the mode refuses (one place, not the
101 ``SEMA_ERROR`` sites) and ``SemanticAnalyser::diagnostics`` filters again
(``filter_for_mode``), so the records of an analysis never carry a code its mode refuses.

The dropped codes are *not* dropped there: they are a display choice, applied at the consumer
boundary (``lython lint``, the MCP workspace, the language server) by ``filter_diagnostics``. A
record of a dropped code stays in ``SemanticAnalyser::errors``, and every error the analysis raised
-- the ones the mode refused included -- is in ``SemanticAnalyser::all_errors`` (the owning
records of the refused ones are in ``SemanticAnalyser::dropped_errors``): an in process consumer
that wants a diagnostic the mode dropped (the LSP quickfix of a code the mode refuses, TIDE) reads
it there and filters it at its own boundary. Every record of ``all_errors`` carries its code and
its location, the refused ones included.

The ``Diagnostic`` record gains no member for the mode: the code is the key, and the record stays
stable for ``diagnostics_json``, the language server and the wasm bundle.
