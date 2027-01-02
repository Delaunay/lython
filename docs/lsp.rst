The language server
===================

``lython lsp`` is a language server speaking the JSON-RPC 2.0 transport of ``src/jsonrpc`` over
stdio (see :doc:`jsonrpc`). The transport is the server; the language methods live in ``src/lsp``
and are registered on the same dispatcher (``src/cli/commands/tooling.cpp``).

The capabilities
----------------

================================ ===============================================
capability                       what the server answers
================================ ===============================================
``textDocumentSync``             ``1``: the documents are synchronised in full
``hoverProvider``                ``textDocument/hover`` is answered
``definitionProvider``           ``textDocument/definition`` is answered
``referencesProvider``           ``textDocument/references`` is answered
``documentSymbolProvider``       ``textDocument/documentSymbol`` is answered
``documentHighlightProvider``    ``textDocument/documentHighlight`` is answered
================================ ===============================================

The table is exactly what ``lsp_capabilities()`` (``src/lsp/hover.cpp``) writes: the whole
``capabilities`` member of the answer of ``initialize`` (which also carries ``serverInfo``,
``src/cli/commands/tooling.cpp``). A method the server does not advertise is not registered, and a
client that sends one gets a JSON-RPC error of the method not found.

.. _lsp_documents:

The documents
-------------

``DocumentStore`` (``src/lsp/documents.cpp``) holds the documents the client opened: their text as
the client sent it, their version, the module sema analysed and the diagnostics of the analysis.
A request is answered from that text, never from a re-read of the file on the disk: a client may
have unsaved changes.

* ``textDocument/didOpen`` opens a document: it is parsed and analysed here;
* ``textDocument/didChange`` changes it. The sync is full: the last change of ``contentChanges``
  holds the whole document, and the document is analysed again;
* ``textDocument/didClose`` forgets it: a request on a document that is not open is answered with
  nothing.

An import of a document is read from the disk, by the importer of the store: its modules are not
shared with the rest of the process (``ImportLib::instance()``). The modules are looked up in
the current directory and then in the paths of that importer, the ``PYTHONPATH`` of the server and the
directories ``DocumentStore::add_import_path`` added (``ImportLib::lookup_module``,
``src/sema/importlib.cpp:140-188``; the paths are the ones the store passes to
``ImportLib::internal_importfile``, ``src/sema/importlib.cpp:323-332``). A module that is in none of
those directories is not found, and the import gets a ``ModuleNotFoundError``.

Each analysis publishes ``textDocument/publishDiagnostics`` (``{"uri": ..., "diagnostics": [...]}``).
Each record of :doc:`sema` is sent as an LSP ``Diagnostic`` (``lsp_diagnostic_json``): its
``range`` converted with ``lsp_range`` (0 based lines, UTF-16 columns), a numeric ``severity``
(1 error, 2 warning, 3 information, 4 hint), its ``code``, ``source: "lython"`` and its
``message``. The notification is written on the
protocol stream itself: a notification gets no reply, so ``jsonrpc::Server::write`` (which answers
the messages of a dispatcher) writes nothing for it.

The two documents of a package over the wire, with the hover of a name one document imports from
the other, are exercised by ``tests/cli/lsp_cross_document.py`` (the ctest
``lython_lsp_cross_document``); the document flow of one document, and the flow of the whole
protocol, are ``tests/cli/lsp_document_flow.py`` (``lython_lsp_document_flow``).

The positions
-------------

LSP counts lines from 0 and columns in UTF-16 code units; lython counts lines from 1 and columns
in bytes (the four location attributes of the AST nodes, see ``DiagnosticRange``). The conversion
is written once, in ``src/lsp/positions.cpp``:

* a character of two or three bytes (``é``, ``漢``) is one code unit, a character outside the BMP
  (an emoji) is a surrogate pair, that is two code units. A column never lands inside a pair: the
  code unit of a half pair is the column of the pair;
* a column past the end of a line is the end of that line: it does not spill onto the next ones;
* a position outside the document (before the first line or after the last) is refused.

A hover request carries the position the client sent (``params.position``), it is converted once
with ``lython_position`` before the walk of the document, and the answer carries the range of the
word the walk found, converted with ``lsp_range``: the range of the word of the document the client
sent, not the range of the definition it is bound to (a ``textDocument/definition`` request answers
the range of the definition the word is bound to, "The definition" below).
``greet`` of ``return greet("lython")`` (line 5, columns 11 to 16 of ``main.py``) answers the hover
of the function of the package, with the range of that word, not the range of its ``def`` in the
other document.

The ranges are written in the LSP form (0 based lines, end exclusive): ``greet`` of
``return greet("lython")`` answers the range ``5:11-5:16``. The numbers are the same on both sides
only because the line is ASCII: LSP counts UTF-16 code units, lython counts bytes, and a character
of two or three bytes is one code unit but two or three bytes (``LSP_Hover_Unicode``,
``tests/lsp_test.cpp``).

The hover
---------

``textDocument/hover`` answers with the type of the word under the cursor and the docstring of its
definition, as markdown::

    ```python
    Callable[[str], str]
    ```

    Say hello.

The word under the cursor is the innermost ``Name`` node that covers it, the attribute of an
``Attribute`` (``pt.x``), the name of a ``def`` / ``class``, a word of an import statement, or the
name of a parameter on the line of its ``def`` (those are identifiers of the source, not nodes of
the AST: their word is looked for in the line, as a whole word after the keyword, so ``def f`` and
``self.s`` find their own ``f`` and ``s``). The order of the words of one line is written once, in
"The word under the cursor" below.

The type of a name is the one sema stored on the node when it resolved it, so the hover is about
the scope the name was resolved in: a local, the use of a parameter or a method of the same name
as a module function shows its own type, not the one of the module. The name of a parameter on
the line of its ``def`` shows the type the signature of the function gives it. The docstring is the one of the definition
the name is bound to, and only when that definition has the same type: a local that shadows a
module function does not show the docstring of the function.

The type of a definition is the type sema bound to it: the arrow of a function
(``Callable[[str], str]``), the type of a class (``Type``: sema models a class as the type
``Type``, not by its name).

.. _lsp_limits:

Known limits
------------

* a class shows ``Type``, not its name: the type of a class is the type ``Type`` in sema, and the
  name of the class is not part of it. A type annotation (the ``int`` of ``x: int``) shows
  ``Type`` for the same reason;
* the attribute of an assignment target (the ``x`` of ``self.x = 1``) has no hover: sema does not
  record the attribute a store resolves to (its loads do: ``return self.x``);
* the name of a parameter is found only on the line of its ``def``: a parameter written on a line
  of its own has no hover there (its uses do);
* the hover of a method shows the signature sema bound to it (its first argument is the class);
* a name that is not bound (undefined) and a document that was never opened have no hover.

The word under the cursor
-------------------------

The hover and the navigation read the word under the cursor with the same pass
(``name_at``, ``src/lsp/lsp.h``), so both answer the same word. The word is, in this order:

* a word of an import statement (``import m``, ``from m import x``, ``from m import x as y``):
  those words are identifiers of the source, not nodes of the AST. Each ``Alias`` of the names of
  the statement carries the location of its own word (the parser gives the location of the whole
  alias, the path and its ``as name``), so the word is looked for as a whole word at that column:
  ``from greeter import greet`` takes the ``greet`` of the alias and not the ``greeter`` of the
  module. The name of the module a statement names carries no location of its own, so its word is
  the first word of the line, and it is answered only when no name of the same line is under the
  cursor;
* the name of a ``def`` / ``class`` on its line;
* the attribute of an ``Attribute`` (``pt.x``);
* the innermost ``Name`` node that covers the cursor;
* the name of a parameter on the line of its ``def`` (last: a parameter never beats the name of a
  definition on the same word).

The definition
--------------

``textDocument/definition`` answers with an **array of one location** (LSP allows a single
location or an array; the array is the one this server answers, so a client reads one shape)::

    [{"uri": "file:///greeter.py", "range": {"start": {"line": 0, "character": 4},
                                             "end": {"line": 0, "character": 9}}}]

The word is mapped to the definition it is bound to:

* a ``Name``: the target of the assignment that binds it, the definition of the value of its
  binding (``document.sema->bindings.find(id)``) when the binding has no target of its own. A name
  an import binds is answered by the definition of the word of that import (the last import
  statement that binds it): the target ``c`` of ``c = d = 3``, not the value ``3``, so the import
  word and every use of it share one definition. A module that was not found gives no definition,
  even when another import names a module that holds the same name;
* the name of a ``def`` / ``class``: the definition itself;
* a parameter: the definition it belongs to;
* an ``Attribute``: the statement sema resolved it to (``attr->resolved->stmt``);
* a word of an import: the binding sema made for the word (``from m import x`` binds ``x`` to the
  definition of ``x`` in ``m``, ``import m`` binds ``m`` to the module of ``m``).

The word of an import is the word of the source the cursor is inside: the name of an import and its
alias are answered by the definition they bind, and the name of the module the statement names is
answered by the module itself. When the word names no binding of its own (the module of a
``from m import x``, a module sema did not read) the definition is the one the module the statement
names holds under that word. A relative import names no module the server can read, so it is
answered with nothing ("Known limits of the navigation" below). The module is the tree of the
first name of the statement whose value is a node of another module (``GCObject::tree_root``), and
the names of a statement are read in order, so the first one that belongs to another tree gives
that tree.

The range of the answer is the word of the definition, not the whole statement: the name of a
``def`` / ``class`` (looked for after its keyword), the target of an assignment, or the word of the
value the name is bound to. The value of a binding is the *expression* a name is bound to, and the
definition of a name is the word that binds it, so the definition of ``message`` in
``message = greet("world")`` is the target ``message`` of that assignment (``3:0-3:7``), not the
value ``greet("world")``; a definition whose word cannot be found in its source falls back to the
range of the node. A module carries no word of its own: the definition of the module an import
names is the whole file that module was read from, starting at its first line and its first
character (``location_of``, ``src/lsp/navigation.cpp``). ``from pkg.greeter import greet`` answers
the range ``0:0-5:0`` of the six line ``pkg/greeter.py`` of ``tests/cli/lsp_document_flow.py``
(measured there). The end of that range is measured, not intended: it stops at the start of the
last line of the file, one line too early (aa3f507f4f78).

A name an import bound is answered by the file of the module it was read from: ``from
pkg.greeter import greet`` gives the ``def`` of ``pkg/greeter.py``, and ``import pkg.greeter as
greeter`` answers the file of that module under the alias the statement binds (``greeter``, and
every use of it). A dotted ``import pkg.greeter`` with no ``as`` binds no word of its own, so
neither the module it names nor a use of it is answered.

A definition of another module is answered from that module. The AST of an imported module is
owned by the importer of the store (``ImportLib::owns_mod``), so its ranges are converted with the
text of the file the module was read from (``ImportLib::module_file``), never with the text of the
client. The uri of a module is the uri the client opened it under when the server holds it as one
of its documents, and the file the importer read it from otherwise, which is not always the same
string for one file: a location the server builds from the file the importer read is written with a
slash of its own (see the limits below).

The references
--------------

``textDocument/references`` answers with an array of ``{"uri", "range"}`` locations: every place
the definition is used, in every document the server holds. ``context.includeDeclaration`` (false
by default) adds the declaration itself, as the last location and only then: the declaration is
never a use of itself, so it is not answered when the client does not ask for it.

The references are looked for under the word under the cursor, which is the word the uses carry:
the alias of ``from m import shout as yell`` is used as ``yell``, and the ``def`` it names carries
the word ``shout``, which is not a word of the document that reads it. The attribute of ``pt.x`` is
looked for under the word of the attribute: the word of the value of the attribute
(``nav_greeter`` of ``nav_greeter.shout``) is not a use of the declaration the attribute resolves
to.

The documents that are searched are the ones the server holds: the document of the definition
itself, under the uri the client opened it under, the document of the file that its module was
read from, and the documents that hold a binding whose value is a node of it or of another tree of
the same file (a binding sema made without a value reads the module the import that binds it
names). Two documents that do not import each other are not readers of each other, and a use
written in a module the analysis read but that no document holds is not found either ("Known
limits of the navigation" below). A reference is the word of the name of the definition (a
``def`` / ``class``), the word of an ``Attribute`` whose attribute is that name, every ``Name`` of
a document that carries the name it is bound to and is not bound by a scope of its own (see
below), and the word ``x`` of an import that names the definition (``from m import x``, ``from m
import x as y``). That word is a reference from every cursor position
and whatever ``includeDeclaration`` says: the declaration is only the definition itself (the
``def`` / ``class``, or the target of the assignment that binds a name), answered once and only
when the client asked for it. The alias ``y`` is a reference only under its own word (see the
limits below).

A definition that is used nowhere has no reference: the answer is ``null``, not an empty array
(``references``, ``src/lsp/navigation.cpp``). ``context.includeDeclaration`` does not change that:
the declaration of a name that is used nowhere is answered only when the client asked for it, and
then it is the one location of the answer.

A ``Name`` that is not the module level binding of its word is a local: it is not a reference of
the module name it shadows, and its definition is not answered. The scopes are the ones of the code
query library (``tooling::local_names``, ``src/tooling/module.h``, python's LEGB rule): a ``def``,
a ``lambda``, a comprehension or a ``class`` body binds a word with a parameter, a target
(assignment, ``for``, ``with``, ``del``, ``except ... as``, a ``match`` capture), an import (the
first component of ``import a.b``) or a nested ``def`` / ``class``; ``global`` keeps the module
binding, and a class body is not seen from its methods.

The outline
-----------

``textDocument/documentSymbol`` answers the hierarchical outline of the document, as an array of
LSP ``DocumentSymbol``s (``document_symbol``, ``src/lsp/symbols.cpp``)::

    [{"name": "greet", "kind": 12, "range": {...}, "selectionRange": {...}},
     {"name": "main", "kind": 12, ..., "children": [{"name": "inner", "kind": 13, ...}]}]

The definitions of the module body come first, in the order of the source: the ``def`` / ``class``
of the module, the names the assignments and the other statements of the module bind, the names
the imports bind (each one under the name it is imported as: ``from os import path as p`` gives
``p``). The members of a class come right after the class itself as its ``children``, and the
definitions of a function body are the ``children`` of that function. The bodies of the functions
are read **one level deep and no deeper**: a ``def`` nested in a function is a child of that
function, and a definition of a function nested in it is not indexed at all.

The ``kind`` is the one of the LSP protocol: 12 a function, 5 a class, 13 a variable, 15 a module
(an import binds a module). The ``range`` of a symbol is the whole of it and its ``selectionRange``
is the word inside that range: the range of a ``def`` / ``class`` reaches the end of its body (the
last statement of it), the range of a variable is the statement that binds it, and the selection
range is the name of a ``def`` / ``class`` (looked for after its keyword), the target of an
assignment or the word of an import. Measured in the flow of ``tests/cli/lsp_document_flow.py``:
``from pkg.greeter import greet`` gives ``greet`` with the selection range ``0:24-0:29`` and the
range ``0:0-0:29`` of the whole statement, and ``def greet(name: str) -> str:`` gives the selection
range ``3:4-3:9`` and the range ``3:0-5:26``, the ``return`` of its body included. A target that is
not a name (``a, b = xs``, ``pt.x = 1``) carries no name of its own, so it is not a symbol. A
document with no definition of its own answers ``null``, not an empty array.

The highlights
--------------

``textDocument/documentHighlight`` answers the ranges of the word under the cursor that the same
name has in the document, as an array of ``{"range", "kind"}`` (``document_highlight``,
``src/lsp/symbols.cpp``): ``1`` a read, ``2`` a write, ``3`` the declaration itself.

The word is read by the same pass the hover and the navigation read it with (``name_at``), so the
highlight is about the word the client put the cursor in. The word under the cursor is answered
first, with the kind the walk gave to that range, then the rest of the document in the order it
was read; a range is answered once. The ranges are the words of the source: the name of a
``def`` / ``class`` is looked for after its keyword, the attribute of ``pt.x`` after the dot.

A ``Name`` is a write when the parser gave it a storing context (the target of an assignment, of
a ``for``, of a ``with ... as``, of a ``del``, a walrus) and a read otherwise: the value side of
``total = value + 2`` is a read of ``value``, not a write of it. The attribute of ``pt.x`` is a
write on a store and a read on a load. The target of a statement that binds the word, the word of
an import that binds it, the parameter of a definition that binds it and the word of a
``global`` / ``nonlocal`` statement that names it are writes (``2``); the name of a ``def`` /
``class`` is the declaration itself (``3``). A ``def`` / ``class`` is bound in the scope it is
written in (the module, or the function or class body around it), so a cursor on the name of a
``def`` highlights the calls of it in that scope, and a cursor on a call highlights the name of
the ``def``: in the document of ``LSP_Document_Highlight`` the call ``main()`` of line 8 answers
``8:0-8:4`` (a read) and ``4:4-4:8`` (the declaration), and a nested ``def inc()`` is highlighted
with the call ``inc()`` another function nested in the same one makes.

The highlights are the words of **one binding**: the scope the code query library binds the word
in (``tooling::name_scope``, python's LEGB rule) holds them, and only the ``Name``\ s of that very
scope are answered. A cursor on the module level ``value`` highlights the target of the assignment
and the reads of it that are not the local of a function; a cursor on a local of a function
highlights the words of that function only, never the module name it shadows; a cursor on a
parameter highlights the parameter and the uses of it in that definition. A name a class body binds
is not the name its methods read, a closure variable is the local of the function that binds it,
a ``global`` name is the module level binding of its word whatever the scope it is written in,
and a ``nonlocal`` name is the local of the function around that binds it (the target ``total = 0``
of ``outer``, the ``nonlocal total`` of ``inc`` and the uses in ``inc`` are one binding). The
word of a ``global`` / ``nonlocal`` statement is a cursor too.
Measured in the unit tests of ``tests/lsp_test.cpp`` (``LSP_Document_Highlight``,
``LSP_Document_Highlight_Scopes``): a cursor on the target of a local ``name`` of ``def f()``
answers ``2:4-2:9`` (the write) and ``3:11-3:16`` (the read of it) and never the module level
``name``; a cursor on the module level ``count`` of a ``global`` name answers ``0:0-0:5``,
``2:11-2:16`` (the word of ``global count``), ``3:4-3:9``, ``3:12-3:17``, ``9:6-9:11`` and
``13:15-13:20`` (the method of a class reads the
module level name, not the one of the class body); a cursor on the ``count = 5`` of a class body
answers ``11:4-11:9`` alone.

The words of the attributes are not the words of the names: under the word of an attribute only
the attributes of that word are answered, and never the ``Name``\ s of the document (``self.name =
name`` under the attribute ``name`` answers the attributes of that word, not the parameter nor a
module level ``name``).
A document that is not open, a position outside it, a word with no highlight and a document sema
did not analyse answer ``null``.

Known limits of the outline and the highlights
----------------------------------------------

* the outline reads the bodies of the functions one level deep and no deeper, and it never reads
  the bodies of the ``if`` / ``while`` / ``try`` blocks of the module: a definition written inside
  one of them is not a symbol of the document;
* the highlights are the words of **one** document: the uses of a name in another document that
  imports it are not highlighted (``textDocument/references`` answers those);
* the highlights of a name an import binds are the words of that import and the uses of it in the
  document, not the ``def`` of the module it was read from: the two are different documents, the
  highlights are about the document the client asked for. Measured in the flow of
  ``tests/cli/lsp_document_flow.py``: the use of ``greet`` in ``return greet("world")`` answers
  ``4:11-4:16`` (a read) and the word of the import ``0:24-0:29`` (a write), and the ``def`` of
  the package is not among them;
* a name of a parameter is highlighted only where the word of the source is: the name of a
  parameter is a word of the line of its ``def`` (the same rule as the hover), so a parameter
  written on a line of its own is not a highlight there;
* the outline of a document whose analysis left a syntax error is partial: the statements the
  parser could not read are not symbols.

Known limits of the navigation
------------------------------

* a module the server did not read from a file (a module of the runtime, a module that was not
  found) has no definition location: its ranges are not about a source the client can open. Its
  references are still answered, from the documents that hold it;
* the uri of a location the importer builds is written with a doubled slash: the file is made
  absolute and prefixed with ``file://``, so on posix it is ``file:////tmp/x.py`` where the uri the
  client opened the same file under is ``file:///tmp/x.py``. Measured in the flow of
  ``tests/cli/lsp_document_flow.py``: the two references of the imported name are
  ``file:////…/main.py``, while the definition of that use and the declaration of the references
  are ``file:///…/pkg/greeter.py``. The two strings name one file, so a client compares a uri as a
  path until this is fixed (b7b7f8818417);
* the type parameters of ``def f[T]()`` are read as names of the scope around the ``def``;
* a definition of another module is answered from the file the importer read: an unsaved change
  of that module in the client moves no range;
* the references are looked for in the documents the server holds, not in the workspace of the
  client: a use in a file that was never opened is not found. There is no workspace wide search.
* a local or a parameter used inside a function body has no definition and no references: sema
  drops the scope of a function when it finishes with it (``Scope::~Scope``), so
  ``Bindings::find`` cannot see it. A local that shadows a name of the module is not answered
  either. The hover answers those words, from the type sema
  stored on the node;
* the references of a definition do not follow an ``as`` alias of an import: the alias of
  ``from m import shout as yell`` carries the word ``yell``, so it is a reference of the ``def``
  ``shout`` only when the references are asked for under the word ``yell`` (the cursor on the
  alias), not under the word ``shout`` (the cursor on the ``def``);
* a name sema does not bind is not answered: the bindings sema keeps are the ones of the scope it
  left open when it read the document, so a name whose binding was dropped has none;
* the file a module was read from is the one the importer recorded when it read it
  (``ImportLib::recorded_file``), and a module the importer did not read from a file has none:
  the module of a relative import, a module that was not found, a module of the runtime. Those
  have no definition and no references, whatever the word that names them;
* the attribute of a use of a name of the runtime (``system.path`` of ``import sys as system``)
  has no definition: sema resolves no attribute of a module it did not read from a source.
