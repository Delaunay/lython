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
     "capabilities":{"tools":{"listChanged":false}}}}

The version the client asked for is echoed back; when it sends none (or an empty one) the server
advertises ``2025-06-18``, the version it implements. ``notifications/initialized`` is a
notification and gets no reply. ``ping`` answers an empty object, not ``null`` (the LSP ``ping`` of
the base protocol answers ``null``).

The ``tools`` capability carries ``listChanged: false``: the table ``tools/list`` writes never
changes while the server runs, so a client may cache it and need not listen for a
``notifications/tools/list_changed``.

The tools
---------

``tools/list`` writes the table of the ten tools, each with the JSON schema of its parameters: the
four that read the analysis cache (``diagnostics``, ``outline``, ``show``, ``type_of``) and the six
usage tracing ones (``find_definition``, ``find_references``, ``callers``, ``callees``,
``call_paths``, ``unused``). ``tools/call`` takes ``{"name": ..., "arguments": {...}}`` and answers
with a result object::

   {"content":[{"type":"text","text":<the summary>}],
    "structuredContent":<the document>,
    "isError":false}

``isError`` is the convention of the server for a call that failed: the message is the text of the
result, there is no ``structuredContent``, and the JSON-RPC reply is a result, never an error
object. A protocol error (an unknown method, a ``tools/call`` without a ``name``) is the only thing
answered as an error object. An unknown **tool** name is an ``isError`` result, not a ``-32602``:
the method ``tools/call`` exists, the tool it names does not.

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
naming the first record of the parser: sema never ran on it, so its names have no type (the usage
tracing tools answer it too, with ``"error": true``; see below). A ``file`` given without a
position and without a ``symbol`` is an ``isError`` result asking for ``'line'/'col' or 'symbol'``.

The usage tracing tools
-----------------------

The six usage tracing tools read the source index of the code query library (``src/tooling``, see
:doc:`tooling`) over one file of the workspace: the file is read, parsed and analysed, the modules
it imports are loaded, and the symbol table, the uses and the call graph are built. Every one of
them takes ``file`` (required, relative to the workspace, confined to the root like every other
path) and ``max_results`` (optional, 50 by default, at most 500).

The index is **not** cached: it is built for the call and freed when the call ends. A file edited
between two calls is therefore read again, and the answer is the one of the file as it is now.

Every answer ends with the same tail, so a consumer can rely on it whatever the tool::

   {"truncated":false,"total":1,"max_results":50,"unresolved":[]}

``total`` counts every entry the query found, ``truncated`` says whether the answer stopped before
it had read them all, and ``unresolved`` holds the notes of the index: a module that could not be
loaded (``"trace.py: `nope` was not found"``), a module the runtime provides without a source
(``"trace.py: `sys` is provided by the runtime (no source)"``), a call the index could not resolve
(``obj.method()``, ``getattr(m, "f")()``), a name the analysis of the module left unresolved. The
notes are the contract of the answer: **the answer may be incomplete, and it says so**. A tool never
drops a name it could not resolve silently.

A file that parsed with **syntax errors** is indexed too, and its answer carries ``"error": true``
beside that tail: sema never ran on it, so its symbol table holds the names its statements bind and
nothing more. The answer is not an ``isError`` result -- the query did answer, out of the part of
the file that parses -- but a consumer must read the flag: the names of a file with syntax errors
are the ones its statements bind, not the ones the program has.

The source line a use is on and the arguments of a call site are bounded to 200 **characters**
(``...`` is appended, and the cut lands on a character boundary, so the text stays valid UTF-8):
one pathological line does not blow the reply.

``find_definition``
~~~~~~~~~~~~~~~~~~~

``{"file": "trace.py", "symbol": "target"}`` gives the definitions of that name in the symbol table
(the file itself first, then the modules it imports); ``{"file": "trace.py", "line": 15,
"col": 4}`` gives the definition of the name at that position (python's 1-based ``line``, 0-based
``col``, the way :func:`type_of` reads them)::

   {"symbol":"target",
    "definitions":[{"name":"target","qualified_name":"target","kind":"function",
      "file":"/proj/trace.py","module":"",
      "range":{"lineno":10,"col_offset":0,"end_lineno":11,"end_col_offset":16},
      "signature":"def target(a, b = 1)","builtin":false,"native":false}],
    "truncated":false,"total":1,"max_results":50,"unresolved":[]}

``symbol`` is a bare name, a method (``C.m``) or the name of an imported module (``mod.k``). A name
that is not there answers an empty ``definitions`` and a note; a file with neither ``symbol`` nor
``line`` is an ``isError`` result asking for ``'symbol' or 'line'/'col'``.

``find_references``
~~~~~~~~~~~~~~~~~~~

``{"file": "trace.py", "symbol": "target", "kind": "call"}`` gives every use of that definition --
matched by node, not by name, so a local ``target`` is not a use of the module one -- filtered by
``kind`` (``read``, ``write``, ``call``, ``import`` or ``all``, the default) and sorted by
(file, lineno)::

   {"symbol":"target","kind":"call",
    "definitions":[...],
    "uses":[{"file":"/proj/trace.py","module":"",
      "range":{"lineno":15,"col_offset":4,"end_lineno":15,"end_col_offset":10},
      "kind":"call","enclosing":"middle","line":"    target(1)","resolved":true,
      "target":{...}}],
    "truncated":false,"total":1,"max_results":50,"unresolved":[]}

``enclosing`` is the scope the use is in (``"<module>"``, ``"middle"``, ``"C.m"``) and ``line`` is
the source line it is on.

``callers`` and ``callees``
~~~~~~~~~~~~~~~~~~~~~~~~~~~

``{"file": "trace.py", "function": "target", "depth": 2}`` gives the functions that call ``target``
(``callees``: the functions ``start`` calls), ``depth`` walking the call graph (1 to 5, the default
is 1; a value out of that range is an ``isError`` result). A group is one caller (or callee), with
its call sites and the arguments of each one **as written**::

   {"function":"target","depth":2,
    "callers":[{"name":"middle","kind":"function","file":"/proj/trace.py","module":"",
      "range":{...},"signature":"def middle()","builtin":false,"native":false,
      "depth":1,"cycle":false,
      "sites":[{"file":"/proj/trace.py","range":{...},"enclosing":"middle",
        "line":"    target(1)","arguments":"(1)","variadic":false}]},
      {"name":"start", ..., "depth":2, ...}],
    "edges":[{"from":"middle","to":"target","depth":1,"cycle":false},
             {"from":"start","to":"middle","depth":2,"cycle":false}],
    "truncated":false,"total":3,"max_results":50,"unresolved":[]}

A recursive function is a caller of itself: the edge is kept and marked ``"cycle": true``. The
bound counts the **edges**: ``total`` is the number of call sites the traversal read.

``call_paths``
~~~~~~~~~~~~~~

``{"file": "trace.py", "from": "start", "to": "target"}`` gives the call chains that reach ``to``
from ``from``, read backwards over the call graph up to five edges and ``max_results`` paths. The
entry point is a function name or ``<module>`` for the top level of the file::

   {"from":"start","to":"target","paths":[["start","middle","target"]],
    "truncated":false,"total":1,"max_results":50,"unresolved":[]}

A path is answered once, however many call sites each of its callers has. ``from: "<module>"``
answers the paths that start at a module top level: a chain that only runs through function bodies
has none.

``unused``
~~~~~~~~~~

``{"file": "trace.py"}`` gives the definitions of the file (``scope``, optional, names an imported
module) that nothing refers to. The names of ``__all__``, the dunder methods, the names a decorator
or a base class refers to and everything of a module that writes a name the index cannot see
(``exec``, ``setattr``, ``builtins.x = v``) are left out::

   {"scope":"",
    "functions":[{"name":"start","definition":{...}},{"name":"never_used","definition":{...}}],
    "classes":[{"name":"Box","definition":{...}}],
    "methods":[],"imports":[],"variables":[],
    "truncated":false,"total":3,"max_results":50,"unresolved":[]}

A function is unused when no other definition of the index calls it: ``start`` is reported above
because nothing calls it, ``target`` and ``middle`` are not because ``start`` and ``Box.open`` do.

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

A tool that cannot answer (a parameter of the wrong type or of the wrong size -- ``max_results`` is
between 1 and 500, ``depth`` between 1 and 5 --, a path outside the root, a file that cannot be
read, a position outside every name, an unknown symbol) is an ``isError`` result, not one of those
codes: the client reads the message, it does not retry the call. A file that parsed with syntax
errors is not one of them: it answers with ``"error": true``.

The analysis cache
------------------

Every file of the root is read, parsed and analysed on the first use and again whenever it changes
on the disk. The cache key is the ``(mtime, size)`` pair of the file: a file edited between two
calls is analysed again, an untouched one is not read a second time. A file that did not parse is
not analysed (sema assumes a syntactically correct AST), so its records are the ones of the parser
only.

The modules of the root are analysed by the server, never through ``ImportLib``: its ``importfile``
keeps one ``SemanticAnalyser`` per imported module for the life of the process, so a long lived
server would leak one analyser per import per file.

The usage tracing tools build their own ``SourceIndex`` per call, which owns its modules and frees
them when the call ends (the analysers first, then the modules). The index has its **own**
``ImportLib``, so the modules it loads are the modules of the index: they are never parsed a second
time, never kept by the process wide cache and never leak one analyser per import. The hooks of
that library (the modules the runtime provides, the source of the modules of the host) are set on
it, as ``lython lint`` sets them on the process wide one; ``ImportLib::instance()`` is not touched.

The path confinement
--------------------

A path is resolved against ``--root`` and must stay under it: an absolute path, and any ``..``
escaping the root, are refused with ``path is outside the workspace: <path>``. The refusal is kept
as the entry of that path, so the second call answers it from the cache without resolving the path
again.

The confinement reaches the imports of the source indexes too. The index of a file looks the
modules it imports up in the directory of that file, then in the extra import paths of the server
(``--path``), then in the root itself -- the working directory is **not** one of them: a module of
the directory the server was started in is not a module of its root. A symbolic link is resolved
before it is read, so a link inside the root that points out of it is not read either; the module
is recorded as not found (``"a.py: `b` was not found"`` under ``unresolved``) rather than answered
from outside the workspace.

What is not implemented
-----------------------

``resources/list`` and ``resources/read`` for the files of ``--root``, the
``notifications/resources/list_changed`` notification and ``prompts/*`` are not implemented: the
server advertises the ``tools`` capability only.

There is no notion of a project beyond ``--root``: every usage tracing tool takes **one** file, and
a query that spans the whole directory ("every reference in the repository") is out of scope. A
cross-file query would need the source index of every file of the root; the analysis cache holds
every file of it, the source index reads one.