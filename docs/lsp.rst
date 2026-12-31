The language server
===================

``lython lsp`` is a language server speaking the JSON-RPC 2.0 transport of ``src/jsonrpc`` over
stdio (see :doc:`jsonrpc`). The transport is the server; the language methods live in ``src/lsp``
and are registered on the same dispatcher (``src/cli/commands/tooling.cpp``).

The capabilities
----------------

=============================== ===============================================
capability                      what the server answers
=============================== ===============================================
``textDocumentSync``            ``1``: the documents are synchronised in full
``hoverProvider``               ``textDocument/hover`` is answered
=============================== ===============================================

These are the two members ``lsp_capabilities()`` (``src/lsp/hover.cpp``) writes, and the whole
answer of ``initialize``: the server advertises nothing else. A request it does not advertise is
not answered (``textDocument/definition`` and ``textDocument/references`` are not registered, see
:ref:`lsp_limits`), and a client that sends one gets a JSON-RPC error of the method not found.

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

An import of a document is read from the disk, from the directories of the process: the
``PYTHONPATH`` of the server and the current directory (``ImportLib::lookup_module``,
``src/sema/importlib.cpp:140-188``). ``DocumentStore::add_import_path`` adds a directory to the
paths of the importer of the store, and the importer of the store reads the modules of the import
paths through ``ImportLib::internal_importfile``, which does not look a module up in those
directories (``src/sema/importlib.cpp:323-332``): a module that is neither in the ``PYTHONPATH`` of
the process nor in the current directory is not found, whatever the paths of the store say, and
the import gets a ``ModuleNotFoundError``.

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

A request carries the position the client sent (``params.position``), it is converted once with
``lython_position`` before the walk of the document, and the answer carries the range of the word
the walk found, converted with ``lsp_range``: the range of the word of the document the client
sent, not the range of the definition it is bound to. ``greet`` of ``return greet("lython")``
(line 5, columns 11 to 16 of ``main.py``) answers the hover of the function of the package, with
the range of that word, not the range of its ``def`` in the other document. The columns are the
byte columns of the line: ``from pkg.greeter import greet`` has ``greet`` at 24..28, where
``from greeter import greet`` has it at 20..25.

The hover
---------

``textDocument/hover`` answers with the type of the word under the cursor and the docstring of its
definition, as markdown::

    ```python
    Callable[[str], str]
    ```

    Say hello.

The word under the cursor is the innermost ``Name`` node that covers it, the attribute of an
``Attribute`` (``pt.x``), the name of a ``def`` / ``class``, or the name of a parameter on the line
of its ``def`` (the last two are identifiers of the source, not nodes of the AST: their word is
looked for in the line, as a whole word after the keyword, so ``def f`` and ``self.s`` find their
own ``f`` and ``s``).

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
* the modules an ``import`` reads are looked up in the ``PYTHONPATH`` of the process and in the
  current directory only: a directory given to ``DocumentStore::add_import_path`` is not read
  (see :ref:`lsp_documents`);
* ``textDocument/definition`` and ``textDocument/references`` are not answered: the server
  registers ``textDocument/hover`` and nothing else (``register_lsp_language_methods``,
  ``src/lsp/hover.cpp``);
* the words of an ``import`` have no hover: the walk of ``name_at`` reads the words of a ``def`` /
  ``class`` and of an ``Attribute``, not the words of an import, so the cursor on the ``greet`` of
  ``from pkg.greeter import greet`` has nothing to show (``tests/cli/lsp_cross_document.py``). When
  the module of the import *is* resolved the word shows the module itself (``Type``,
  ``LSP_Documents_Two_Documents`` in ``tests/lsp_test.cpp``); the use of the name
  (``return greet("lython")``) and its definition show the function;
* the attribute of an assignment target (the ``x`` of ``self.x = 1``) has no hover: sema does not
  record the attribute a store resolves to (its loads do: ``return self.x``);
* the name of a parameter is found only on the line of its ``def``: a parameter written on a line
  of its own has no hover there (its uses do);
* the hover of a method shows the signature sema bound to it (its first argument is the class);
* a name that is not bound (undefined) and a document that was never opened have no hover.