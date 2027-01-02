The code query library
======================

``src/tooling`` (``module.h`` / ``module.cpp``, the library ``liblythontooling``) answers the
questions a tool asks about a program: what does this file define, where is this name used, who
calls this function, what does this function call. It sits on top of ``liblython`` (the lexer, the
parser, sema, the import library) and, like ``src/jsonrpc``, without the VM and without the
servers: ``lython lsp`` and ``lython mcp`` are its callers.

The index
---------

One ``SourceIndex`` is one query. It is built in four steps, each of which may be skipped:

.. code-block:: cpp

   std::unique_ptr<SourceIndex> index = std::make_unique<SourceIndex>();
   ModuleSource* entry = index->load("prog.py");   // parse + analyse one file
   index->load_imports();                          // load the modules it imports
   index->build();                                 // the symbol table
   index->collect();                               // the uses and the call sites

The index is not copyable and it owns what it made (see below), so a caller holds it by
``unique_ptr`` and frees it with the call: ``lython mcp`` builds one per request
(``Workspace::index``), never one it keeps. A ``Use`` or a ``Definition`` copied out of it points
into it and dangles once it is gone.

``load`` is exactly what ``ImportLib`` does for an imported module: a ``FileBuffer``, a ``Lexer``,
a ``Parser`` and a ``SemanticAnalyser``. The diagnostics of the parser and of sema are **collected,
not reported** (``SourceIndex::diagnostics``): a tool answers on a file with errors too, and
``ModuleSource::error`` says the index of that module is partial. A file that does not exist makes
``load`` return ``nullptr``.

``load_imports`` walks the ``import`` / ``from ... import`` statements of every module loaded so
far -- the ones nested in an ``if``, a ``try`` or a function too -- and loads the modules they
name, the way ``ImportLib`` looks them up (the directory of the entry file first, then the import
paths). A module that cannot be found, that is provided by the runtime, or that is a relative
import is recorded as unresolved (``unresolved_notes``) instead of being loaded. A visited set and
``MAX_IMPORT_DEPTH`` (python's own limit is 100, counted per import, not per module) keep a cycle
or a diamond from loading a module twice. Calling it twice records the same notes and no more: a
module already walked is not walked again.

``build`` makes the symbol table out of the bindings of every module, and ``collect`` walks every
module once and records the uses of the names and the call sites.

The data model
--------------

``Definition`` is one definition site of a name: what it is bound to
(``TargetKind::Function`` / ``Class`` / ``Method`` / ``Variable`` / ``Import`` / ``Builtin`` /
``NativeModule`` / ``Unknown``), the file and the module that define it, its range, and its
``signature`` -- the header of a ``def`` only (``"def f(a, b = 1)"``), never its body, because the
signature goes into every result a tool prints. ``Definition::resolved()`` says whether it points
at a definition site: a name that resolves to nothing (a parameter, a local, an attribute of a
module that has no such name) keeps its name and its kind, but points at nothing.

``Use`` is one reference of a name: its ``UseKind`` (``Read``, ``Write`` -- an assignment target,
a ``for`` target, a walrus -- ``Call`` -- the ``func`` of a call -- or ``Import``), the file and
the module it was found in, its range, the source line it is on (``line``), the definition it was
found in (``enclosing``), and what it resolves to (``target``, ``resolved``).

``enclosing`` is the qualified name of the scope the use is in, the key of the symbol table:
``"<module>"``, ``"f"``, ``"C.m"``, ``"Outer.Inner.im"``. A function nested in a function has no
key of its own: its ``enclosing`` is its bare name (``"inner"``). A lambda or a comprehension keeps
the ``enclosing`` of the scope it is in.

``CallSite`` is one edge of the call graph: the call as a ``Use`` (``site``), the definition it
calls (``callee``, resolved or ``TargetKind::Unknown``), the arguments **as written**
(``arguments``) and whether they are all known (``variadic``: ``f(*xs)``, ``f(**kw)``).

``symbols()`` is keyed by ``"module.name"`` (``"C.m"`` for a method, ``"f"`` for the entry module,
``"mymod.f"`` for a name of an imported module), so two modules that define the same name keep both
definitions; ``find(name)`` gives every definition of that bare name.

The ownership rules
-------------------

* the index owns every ``Module``, ``Lexer``, ``FileBuffer``, ``SemanticAnalyser`` and
  ``ModuleSource`` it made, and frees them in that order (the analysers first: they refer to the
  nodes). One index per request, never a static.
* the index has its **own** ``ImportLib``: the modules it loads are the modules of the index, the
  process wide cache never parses a second copy of them and never frees them. It does not set the
  ``runtime_module`` hook of ``ImportLib::instance()`` either (the caller does, like ``lython
  lint`` does), and it never deletes an ``ImportedLib::mod``.
* a ``Use`` or a ``Definition`` copied out of the index (its ``node``, its ``bound``, the
  ``ModuleSource*`` of the module it belongs to) points into the index: it dangles once the index
  is destroyed.

The unresolved notes
--------------------

``unresolved_notes()`` says, one note per module (``"file: reason"``), why a name could not be
resolved: a module the runtime provides (``sys``), a module that was not found, a relative import,
a source line that could not be read. A tool prints them instead of failing: an index of a program
whose imports are not all there is still the index of the part that is.

The names the analysis of a module could not resolve are kept too (``ModuleSource::unresolved``,
the names of the ``NameError`` -- ``E-name-undefined`` -- of the module, read out of its
diagnostics and of the text of the line they are on). ``getattr(m, "f")()`` and ``obj.method()``
are calls the index cannot resolve either, so the queries that read the call graph report them
under ``unresolved`` instead of dropping them silently.

Six things the analyser does that the index works around:

* sema has no search path: ``import mod`` of a file next to the entry one is a
  ``ModuleNotFoundError`` for it. The index loads that module itself and binds the name to it.
* sema fills in the default values of the call it checked (``f(1)`` of ``def f(a, b=1)`` gains the
  ``b = 1`` it supplied) and leaves the context of the target of ``alias = f`` as ``Load``. The
  walk of ``collect`` tells a target from an expression by its position in the tree, and the
  arguments of a call site are the source text of the call, so ``arguments`` is what the source
  says, not what sema left in the tree.
* sema resolves ``mod.k`` of an imported module to the definition of ``k`` in that module, and
  ``import shadowed as sh`` leaves ``sh`` bound to the module while the index loaded it under the
  name ``shadowed``. An attribute whose receiver is a name bound to a module is therefore resolved
  through the module the index loaded, and a name the module does not have is not resolved at all.
* ``SemanticAnalyser::module_start`` is restored when the analyser leaves a module, so it cannot
  mark the bindings of the module: the table is built from the module level statements instead. A
  name bound inside a function, a class or an ``if`` is not a name of the module and is not in the
  table (the imports nested in them are: they bind their name in the module).
* the analyser restores the module level bindings when it leaves a scope, so the binding it has
  for a local is the one of the module. A first pass collects the scopes of the module (function,
  lambda, class body, comprehension) and the names each binds -- parameters, targets in any block,
  walrus targets (in the scope around a comprehension), ``except ... as``, match captures, imports,
  ``def`` / ``class`` names, ``del``, and the ``global`` / ``nonlocal`` declarations. A use is then
  resolved by python's rule (a class body is not seen from the scopes nested in it): only a name
  that is the module level binding is resolved, a local, a parameter, a nonlocal or a class
  variable is left unresolved instead of sending a go-to-definition to an unrelated global.
* the value of a binding of a scope is what the name holds (the ``Constant`` of ``x = 1``), not
  the node that binds it. The definition of a module variable is the ``Name`` of its target, so a
  go-to-definition lands on the name and not on its value.

The queries
-----------

``src/tooling/query.h`` (``query.cpp``, the library ``liblythontooling``) is the layer a tool calls:
one function per tool, each of them taking a ``SourceIndex const&`` and answering a ``json::Value``
by ``unique_ptr``, one per request. Every answer ends with the same tail -- ``truncated``,
``total``, ``max_results`` and ``unresolved`` -- built by ``bounded_result``, so the six queries
cannot drift. ``unresolved`` holds the notes of the index (a module that could not be loaded, a
call the index could not resolve) and the names the analysis of the module left unresolved: a note
is never dropped silently. The notes are not entries of the answer, so an answer that holds every
definition of a name is not ``truncated`` because of them. ``truncated`` is ``total`` greater than
the number of entries the answer holds, and that count is read before the array it comes from is
moved into the answer: an answer that holds every entry it found is never ``truncated``, while one
the bound cut is -- a name defined twice answers one definition of the two with ``max_results`` of
one and ``truncated: true``.

.. code-block:: cpp

   json::Value find_definition(SourceIndex const&, String const& symbol,
                               int line = -1, int col = -1, int max_results = MAX_RESULTS);
   json::Value find_references(SourceIndex const&, String const& symbol,
                               String const& kind = "all", int max_results = MAX_RESULTS);
   json::Value callers(SourceIndex const&, String const& function,
                       int depth = 1, int max_results = MAX_RESULTS);
   json::Value callees(SourceIndex const&, String const& function,
                       int depth = 1, int max_results = MAX_RESULTS);
   json::Value call_paths(SourceIndex const&, String const& from, String const& to,
                          int max_results = MAX_RESULTS);
   json::Value unused(SourceIndex const&, String const& scope = "",
                      int max_results = MAX_RESULTS);

``MAX_RESULTS`` (50) is the default bound and ``HARD_CAP`` (500) the one a caller cannot go past;
``MAX_DEPTH`` (5) caps a transitive query. ``tests/tooling_query_test.cpp`` runs them on
``tests/tooling/queries.py`` (and on ``fanout.py``, ``exported.py``, ``alias.py``, ``methods.py``,
``shadow.py``, ``sites.py``, the ``all_*.py`` fixtures of ``__all__``, the ``dynamic_*.py``
fixtures and ``truncated.py``, the fixture of a name two modules define, of the same directory).

``find_definition``
~~~~~~~~~~~~~~~~~~~

By name it answers the definitions of that name in the symbol table (the entry module first, then
the imported modules), each with its kind, its file, its range and its signature. By position --
``line`` greater than 0, 1 based like the AST, ``col`` the 0 based column of the source -- it
answers the ``Name`` / ``Attribute`` whose range holds the position and the definition it resolves
to. A name that is not there, or a position with no name at it, answers a note. The answer holds at
most ``max_results`` definitions, ``total`` counts every definition of the name there is and
``truncated`` says the bound cut some of them: a name the entry module and an imported one both
define answers one definition of the two with ``max_results`` of one and ``truncated: true``.

``find_references``
~~~~~~~~~~~~~~~~~~~

Every ``Use`` whose target is the definition of the symbol -- matched by node, not by name, so a
local ``f`` is not a use of the module ``f`` -- filtered by ``kind`` (``read``, ``write``, ``call``
or ``all``) and sorted by (file, lineno). The answer holds at most ``max_results`` uses, ``total``
counts every use there is and ``truncated`` says the answer stopped before it had read them all (a
name used two hundred and five times answers fifty uses with ``total: 205`` and
``truncated: true``). A name the symbol table does not have (a parameter, a local, an attribute of
an object) still answers the uses that were never resolved.

``callers`` and ``callees``
~~~~~~~~~~~~~~~~~~~~~~~~~~~

The reverse and the forward edges of the call graph, grouped by the scope that holds them (the
``enclosing`` of the call site: ``"C.m"``, ``"f"``, ``"<module>"``). ``callers`` lists, for every
caller, its call sites **with the arguments as written** (``CallSite::arguments``, the source text
of the call), and ``depth`` walks the graph backwards (default 1, cap ``MAX_DEPTH``) with cycle
detection: a callee already on the current path stops the walk and the edge is marked
``"cycle": true``. A recursive function is a caller of itself: the edge is kept and marked.
``callees`` resolves every callee to a definition (``builtin`` / ``native`` come from the stub and
from ``rvm::is_native_module``); the ones it could not resolve (``obj.method()``, ``getattr(m,
"f")()``, a call of a parameter) are listed under ``unresolved``, never dropped.

The bound of both is the one of ``max_results`` and it counts the **edges**: ``total`` is the
number of call sites the traversal read, ``shown`` -- what the ``edges`` array holds -- the ones
the answer reports and ``truncated`` says whether the answer stopped before it had read them all.
A group is reported only when it holds an edge the answer reports, so a group is never listed
without a site of its own. The traversal reads each neighbour once per level and each call site
once, however many paths reach it, and its node budget is the bound the caller asked for
(``max_results * 8`` call sites). An edge always reads from the caller to the callee (``callers("f",
3)`` on ``main -> h -> g -> f`` has ``h -> g`` at depth 2). A depth cut is a truncation only when
the level it leaves has edges of its own.

The note of such a call names the callee as it was written (``CallSite::callee_text``: the name of
a ``Name``, the attribute of an ``Attribute``, the source text of anything else), so
``getattr(m, "f")(1)`` is reported as ``getattr``, not as an anonymous call. The names the analysis
of the module left unresolved (the attribute of an ``AttributeError``, ``obj.method()``) are notes
of the answer too, read from the module the query named.

``call_paths``
~~~~~~~~~~~~~~

Breadth first search over the reverse graph from ``to`` up to ``from``, bounded by ``max_results``
paths and by a node budget. The entry point is a module top level (``"<module>"``) or a function
name. The answer is ``{"from": ..., "to": ..., "paths": [[...], ...]}``, ``truncated`` saying the
search stopped before it had read all of it. A path is answered once, however many call sites
each of its callers has.

``unused``
~~~~~~~~~~

The definitions of a module (``scope``, ``""`` for the entry module) with no ``Use`` at all, minus
the ones a tool must not report: the names of ``__all__`` (read out of the module's ``Assign`` to
the ``Name`` ``__all__``, which sema does not read; a name of the module is read out of the
``Constant`` of the module it is bound to, so ``__all__ = ("kept",)`` of the module ``alias``
exports ``alias.kept`` and the query of the entry module asks for ``kept``), the dunder methods (a
name between two ``__``), the names a decorator or a base class refers to, and everything of a
module that writes a name the index cannot see (``exec``, ``eval``, ``globals``, ``locals``,
``builtins.x = v``: the module binds a name sema did not resolve). A call the index could not
resolve is not one of them: it is a note of the answer and the query still reports the names of the
module that are unused. The answer holds at most ``max_results`` of them, ``total`` counts every
unused definition of the module and ``truncated`` says the answer stopped before it had read them
all. The answer is
``{"functions": [...], "classes": [...], "methods": [...], "imports": [...], "variables": [...]}``
with the usual tail.