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

   SourceIndex index;
   ModuleSource* entry = index.load("prog.py");   // parse + analyse one file
   index.load_imports();                          // load the modules it imports
   index.build();                                 // the symbol table
   index.collect();                               // the uses and the call sites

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