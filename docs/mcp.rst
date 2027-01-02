The MCP server
==============

``lython mcp`` is a `Model Context Protocol <https://modelcontextprotocol.io>`_ server over the
code of one directory. An agent connects to it and asks about the project it works in: what the
files define, what is wrong with them, what a name evaluates to. The server is read only: it reads
the files of ``--root``, it never writes one.

Registration
------------

.. code-block:: console

   claude mcp add lython -- lython mcp --root .

``--root`` is the directory the tools read and the paths they are confined to; it defaults to the
current directory, so ``lython mcp`` alone works from a project directory. ``--path`` adds an
import path, as ``lython lint --path`` does.

The transport
-------------

One JSON-RPC 2.0 message per line, on stdin and on stdout (newline delimited, no framing header as
the language server has). Nothing else is written on stdout: the logging system is dropped and
stdout itself is handed over to ``/dev/null`` before the loop starts, so a stray write of any part
of lython cannot corrupt the protocol. A message over 16 MiB is refused with a ``-32600`` and an id
of ``null``; the server drops the line and stays up.

The handshake
-------------

The client sends ``initialize`` and the server answers with the version it implements, the name and
the revision of the build, and its capabilities::

   {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}
   {"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18",
     "serverInfo":{"name":"lython","version":"3962d711b1b99fa09bdf3aa2ff0aa6491dad0558"},
     "capabilities":{"tools":{}}}}

The version the client asked for is echoed back; when it sends none (or an empty one) the server
advertises ``2025-06-18``, the version it implements. ``notifications/initialized`` is a
notification and gets no reply. ``ping`` answers an empty object, not ``null`` (the LSP ``ping`` of
the base protocol answers ``null``).

The tools
---------

``tools/list`` writes the table of the tools, each with the JSON schema of its parameters.
``tools/call`` takes ``{"name": ..., "arguments": {...}}`` and answers with a result object::

   {"content":[{"type":"text","text":<the summary>}],
    "structuredContent":<the document>,
    "isError":false}

``isError`` is the convention of the server for a call that failed: the message is the text of the
result, there is no ``structuredContent``, and the JSON-RPC reply is a result, never an error
object. A protocol error (an unknown method, a ``tools/call`` without a ``name``) is the only thing
answered as an error object.

``diagnostics``
~~~~~~~~~~~~~~~

``{"file": "pkg/mod.py"}`` gives the records of one file, ``{"all": true}`` the records of every
``.py`` / ``.ly`` file of the root, merged and sorted by (file, line). The records are the ones of
``src/diagnostics.h`` (see :doc:`sema`), serialized through ``diagnostics_array``. A file the
workspace refuses is reported as ``skipped`` rather than left out, so that the summary never claims
``0 error(s)`` for a file that was never read::

   {"diagnostics":[{"code":"E-import-module-not-found","severity":"error",
     "message":"ModuleNotFoundError: No module named 'nope'","file":"import.py",
     "range":{"lineno":2,"col_offset":0,"end_lineno":2,"end_col_offset":11},"related":[]}],
    "file":"import.py","parsed":true,"summary":"1 error(s), 0 warning(s)"}

The summary counts the errors through ``count_blocking`` / ``is_blocking`` and the warnings that are
not blocking.

``outline``
~~~~~~~~~~~

``{"file": "pkg/mod.py"}`` gives the API of one file under the qualified names of the module
(``pkg/mod.py`` gives ``pkg.mod``, ``pkg/__init__.py`` gives ``pkg``). The members of ``object`` and
of every base are not listed: a class holds what its own body defines::

   {"classes":[{"name":"C","qualified_name":"pkg.mod.C","lineno":4,"end_lineno":12,
     "col_offset":0,"signature":"C()","type":"Type"}],
    "file":"pkg/mod.py",
    "functions":[{"name":"top","qualified_name":"pkg.mod.top","lineno":15,"end_lineno":16,
      "col_offset":0,"signature":"(z)","type":"(None) -> None"}],
    "methods":[{"name":"m","qualified_name":"pkg.mod.C.m","lineno":7,"end_lineno":8,
      "col_offset":4,"signature":"(self, a: int = 2, *args, b, **kw) -> str",
      "type":"(C, int, None) -> str"}],
    "module":"pkg.mod",
    "variables":[{"name":"x","qualified_name":"pkg.mod.C.x","lineno":5,"end_lineno":5,
      "col_offset":4,"signature":"","type":"i32"}]}

The signature of a function is built out of the ``Arguments`` the parser wrote (the annotations, the
defaults, ``*args`` / ``**kwargs`` and the ``/`` and ``*`` markers) and its arrow; the ``type`` of a
function is the arrow sema resolved. A location the AST does not know is ``null``.

``show``
~~~~~~~~

``{"symbol": "pkg.mod.C.m"}`` gives the source of one definition, the lines ``lineno..end_lineno``
of its file. The source is sliced out of the file, never printed from the AST (``print()`` prints
the AST sema modified, whose line numbers are not the source's)::

   {"end_lineno":8,"file":"pkg/mod.py","lineno":7,"qualified_name":"pkg.mod.C.m",
    "source":"    def m(self, a: int = 2, *args, b, **kw) -> str:\n        return \"m\""}

A name is matched on its trailing segments on whole segments only: ``C.m`` and ``mod.C.m`` name the
same symbol as ``pkg.mod.C.m``, while ``od.C.m`` names none.

``type_of``
~~~~~~~~~~~

``{"file": "pkg/mod.py", "line": 26, "col": 4}`` gives the type of the name at that position,
``{"symbol": "pkg.mod.C.x"}`` the type of one symbol. The position is python's: a 1-based ``line``
and a 0-based ``col``. The innermost ``Name`` whose range holds the position is the one answered
for, and its type is the one sema recorded on it::

   {"type":"(None) -> None","qualified_name":"","file":"pkg/mod.py",
    "lineno":26,"col":4,"symbol":"top"}

``symbol`` is the name asked for. ``qualified_name`` is the symbol of the file the name *defines*,
the one ``outline`` and ``show`` answer for: ``s.x`` for the ``x`` of ``x: str = 'a'`` at module
level, ``pkg.mod.VALUE`` for the variable ``VALUE = 1`` defines. It is ``""`` when the name defines
no symbol of the file: a use of a name (the ``top`` of ``top(v)`` above, the ``x`` of ``z = x``), a
local of a function, a parameter, a builtin (the ``int`` of an annotation), and a name bound by a
statement the index holds no target for (a ``with ... as``)::

   {"type":"int","qualified_name":"","file":"pkg/mod.py","lineno":26,"col":8,"symbol":"v"}

The name is matched against the index of the file by the node it is written on, never against the
``value`` of a binding (which is the value a statement binds, the right hand side of an assign): a
local ``x`` inside a function is not the ``x`` of the module that shadows it, and the ``x`` of
``z = x`` is not ``m.z``. The symbol of a file is asked for by its name
(``{"symbol": "pkg.mod.C.x"}``), which is what ``outline`` and ``show`` answer for.

A type sema does not know is ``"unknown"``. A file that did not parse is an ``isError`` result
naming the first record of the parser: sema never ran on it, so its names have no type. A ``file``
given without a position and without a ``symbol`` is an ``isError`` result asking for
``'line'/'col' or 'symbol'``.

``ast``
~~~~~~~

``{"file": "clean.py"}`` gives the AST of one file as the JSON document of :doc:`ast`
(``ast_json``, ``src/ast_json.h``): one object per node, with the stable id of the node, its kind,
its range, the type sema gave it and its fields. The result holds ``file``, ``parsed`` and ``ast``,
and its summary is the number of nodes the document holds (``6 node(s)`` for the fixture below, the
module, the expression and the comment of its first line, the assign, the name it binds and the
constant it binds it to)::

    {"file":"clean.py","parsed":true,"ast":{"id":1,"kind":"Module",
      "range":{"lineno":null,"col_offset":null,"end_lineno":null,"end_col_offset":null},
      "fields":{"body":[{"id":2,"kind":"Expr","range":{"lineno":1,"col_offset":0,
      "end_lineno":1,"end_col_offset":64},"fields":{"value":{"id":3,"kind":"Comment",
      "range":{"lineno":1,"col_offset":0,"end_lineno":1,"end_col_offset":64},
      "fields":{"comment":" the fixture of the MCP tools: a file with no diagnostic at all",
      "element":-1,"own_line":false}},"comment":null}},
      {"id":5,"kind":"Assign","range":{"lineno":2,"col_offset":0,
      "end_lineno":2,"end_col_offset":9},"fields":{"targets":[{"id":4,"kind":"Name",
      "range":{"lineno":2,"col_offset":0,"end_lineno":2,"end_col_offset":5},"type":"i32",
      "fields":{"id":"VALUE","ctx":"Store"}}],"value":{"id":6,"kind":"Constant",
      "range":{"lineno":2,"col_offset":8,"end_lineno":2,"end_col_offset":9},
      "fields":{"value":1,"kind":null,"source":"1"}},"type_comment":null,"comment":null}}],
      "docstring":null}}}

The document is the one of the module the workspace parsed and analysed, so the ids it holds are the
ids of that analysis: the ones ``outline`` and ``type_of`` name are the ids of the same nodes, and
the ids of a file are the same on every call while its file does not change (they are numbered from
1 in the order the parser makes the nodes, see :doc:`ast`).

A file that did not parse is an ``isError`` result naming the first record of the parser: sema never
ran on it, so its tree is the half built one of a parse that failed and there is no document to
write. A path the workspace refuses is the error of the workspace (``path is outside the
workspace: ...``).

The error codes
---------------

=========================================== =====================================================
code                                        when
=========================================== =====================================================
``-32700`` (ParseError)                      the line is not JSON
``-32600`` (InvalidRequest)                  the line is over the 16 MiB cap
``-32601`` (MethodNotFound)                  an unknown method
``-32602`` (InvalidParams)                   a ``tools/call`` without a ``name``, or one that is
                                             not a string
=========================================== =====================================================

A tool that cannot answer (a parameter of the wrong type, a path outside the root, a file that
cannot be read, a position outside every name, an unknown symbol, a file that did not parse) is an
``isError`` result, not one of those codes: the client reads the message, it does not retry the
call.

The analysis cache
------------------

Every file of the root is read, parsed and analysed on the first use and again whenever it changes
on the disk. The cache key is the ``(mtime, size)`` pair of the file: a file edited between two
calls is analysed again, an untouched one is not read a second time. A file that did not parse is
not analysed (sema assumes a syntactically correct AST), so its records are the ones of the parser
only.

The modules of the root are analysed by the server, never through ``ImportLib``: its ``importfile``
keeps one ``SemanticAnalyser`` per imported module for the life of the process, so a long lived
server would leak one analyser per import per file. The modules the root's files *import* do go
through it, which parses and analyses them once and keeps them: a known, bounded cost.

The usage tracing tools (``find_definition``, ``find_references``, ``callers``, ``callees``,
``call_paths``, ``unused``) read the code query library instead of the cache
(:doc:`tooling`): each of them builds one ``SourceIndex`` per request -- one ``unique_ptr``, freed
with the call, never cached and never a static -- with its **own** ``ImportLib`` (the process wide
cache is never touched, so a module the index loads is never parsed twice and never freed by it).
A file that parsed with syntax errors is indexed too: the answer carries ``"error": true`` and the
records of the parser are still in the diagnostics of the index. The flag is the one of the index of
the call, so it is on every answer of the six tools for that file (``partial``,
``src/mcp/tools.cpp``).

The source lines those tools answer with (the ``line`` of a use, the ``arguments`` of a call site)
are the source of the file, bounded to 200 **code points** and cut on a code point boundary, so a
pathological line neither blows the reply nor leaves a UTF-8 sequence half read: the answer holds
the 200 code points of the line and ``...``, which is 203 code points whatever the line is made of.
A line that is already short is answered verbatim.

The path confinement
--------------------

A path is resolved against ``--root`` and must stay under it: an absolute path, and any ``..``
escaping the root, are refused with ``path is outside the workspace: <path>``. The refusal is kept
as the entry of that path, so the second call answers it from the cache without resolving the path
again. The root itself is added to the import paths, so the files of the root import each other
wherever the server was started, and a file of a subdirectory imports the module that sits beside
it (the lookup is in the directory of the entry file, not in its parent). The imports are looked up
in those paths and nowhere else: ``ImportLib::search_cwd`` is false on the cache of the process and
on the import library of every index, so the working directory of the process is not an import path
and an import of a file of the root is answered by the module of the root, never by a file of that
name the process runs beside.

A symbolic link inside the root that points out of it is refused like any other path that leaves
the root. The imports are confined too (``ImportLib::confined_to``, set by the server on the cache
of the process and on the import library of every index): a module the lookup found is read only
when its canonical path -- the links of the file and of every directory it sits in resolved -- sits
under one of the confined directories, so neither a link to a file outside nor a link to a directory
outside is read, and the import is a ``ModuleNotFoundError`` of the analysis of the file that
imports it. The same rule answers the directories of the imports as namespace packages: a directory
of the root that is a link out of it is not a package of the root.

The confined directories are the ``--root`` and every ``--path`` the server was given, canonical
(``weakly_canonical``); a module sits under ANY of them, not under all. ``add_to_path`` adds a
directory to the confinement of a cache that is confined, so a module of a ``--path`` directory
outside the root is read -- the server gives the same paths to the cache of the process and to the
import library of every index -- while a module of the working directory, of ``PYTHONPATH`` or of
any other directory is not.

What is not implemented
-----------------------

``resources/list`` and ``resources/read`` for the files of ``--root``, the
``notifications/resources/list_changed`` notification and ``prompts/*`` are not implemented: the
server advertises the ``tools`` capability only.