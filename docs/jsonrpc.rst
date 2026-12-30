JSON-RPC 2.0 over stdio
=======================

``lython lsp`` (the language server) and ``lython mcp`` (the MCP server) speak the same protocol
over the same streams. The transport is written once, in ``src/jsonrpc`` (``jsonrpc.h`` /
``jsonrpc.cpp``, on top of ``src/json``: no VM, no interpreter), and the two commands differ by
the framing they use and by the methods they register.

The two framings
----------------

============ ================= ==========================
framing      used by          one message is
============ ================= ==========================
``Header``   ``lython lsp``   ``Content-Length: N\r\n\r\n<body>`` (the LSP base protocol)
``Line``     ``lython mcp``   one JSON message per line (the MCP stdio transport)
============ ================= ==========================

Both framers are resumable: they are fed the bytes read so far and answer with one complete
message (``Frame::body``) and the number of bytes they took (``Frame::consumed``), or with an
incomplete frame when the message is not over. A message split over any number of reads is
reassembled, and one read may hold any number of messages. The header framing is byte oriented:
``Content-Length`` counts bytes, the bodies are kept as bytes end to end and the text is UTF-8.

The dispatcher
--------------

``Dispatcher`` holds the handlers registered by method name (``register_method``). One
``Dispatcher`` serves both framings: the methods of the transport itself are registered by
``register_transport_methods`` (``src/cli/commands/tooling.cpp``) and the language server or MCP
methods are registered on top of the same dispatcher.

The rules of the protocol, as implemented by ``Dispatcher::dispatch``:

* a **request** (an ``id``) gets a reply: the result of its handler, or an error object;
* a **notification** (no ``id``) never gets a reply, and an unknown notification is ignored;
* a message that is not a message of the protocol (no ``jsonrpc: "2.0"``, no ``method``, a
  ``params`` that is neither an object nor an array, an ``id`` that is not a number, a string or
  null) gets no reply: there is no id to answer to. The message is written on the log (stderr by
  default), never on the protocol stream.

The error codes are the ones of the protocol (``ErrorCode``):

======== ========== ==========================================================
code     constant   when
======== ========== ==========================================================
-32700   ParseError     the body is not JSON (its id is unknown: the reply has none)
-32600   InvalidRequest a message that is not a message of the protocol
-32601   MethodNotFound the method is not registered, or the handler threw ``MethodNotFound``
-32602   InvalidParams  the handler threw ``InvalidParams`` (its parameters are not what it takes)
-32603   InternalError  any other exception that escaped a handler
======== ========== ==========================================================

A handler never ends the server: an exception that escapes it becomes an internal error reply, and
the failure of a notification handler is written to the log (a notification has no reply to carry
it). ``Dispatcher::handle`` is the whole rule set over the text of one message: it never throws.

The methods of the two servers
------------------------------

``register_transport_methods`` (``src/cli/commands/tooling.cpp``) registers the methods of the
transport itself; the servers register their own on top of the same dispatcher.

``lython lsp`` answers ``initialize`` (``textDocumentSync``), ``ping`` and the ``exit``
notification. ``lython mcp`` answers ``initialize``, ``tools/list`` and ``ping``:

* ``initialize`` answers the ``protocolVersion`` the client asked for (``2025-06-18`` when it asked
  for none), a ``serverInfo`` of ``lython`` with the revision of the build and
  ``capabilities: {"tools": {}}``;
* ``tools/list`` answers an empty table: the read-only code tools land in a later part;
* ``ping`` answers an empty object (the LSP ``ping`` of the base protocol answers ``null``);
* every other method is a ``-32601``.

Nothing but protocol messages on stdout
---------------------------------------

The protocol stream is fd 1 and the only thing ever written to it is a framed message. Before the
server starts, ``ProtocolStream`` (``src/cli/commands/tooling.cpp``):

* duplicates fd 1 and writes the protocol on the duplicate;
* hands the original stdout over to ``/dev/null`` (``freopen``), so that a stray ``printf``,
  ``std::cout`` or ``puts`` of any part of lython cannot corrupt the protocol;
* drops the stdout sink of the logging system (``outlog().disable_all()`` and
  ``LogSystem::system().remove_output(0)``), so that no log reaches it either.

Every log therefore goes to stderr (``errlog()``, the ``[E]``/``[I]`` lines of the logging
system), and the diagnostics of the transport itself (a framing error, a body that cannot be
parsed, a message that is not a message of the protocol, a notification handler that threw) go to
``ServerOptions::log`` / ``Dispatcher::log``, stderr by default.

Serving a stream
----------------

``Server::serve`` reads, frames, dispatches and writes until the end of the input::

    jsonrpc::Dispatcher dispatcher;
    register_transport_methods(dispatcher, jsonrpc::Framing::Header);
    jsonrpc::Server server(jsonrpc::Framing::Header, dispatcher);
    server.serve(std::cin, std::cout);

``Server::write`` sends one message of the server (framed as this server frames its replies, and
flushed); the replies of the handlers are written by ``serve``. A framing error is logged and ends
the loop: the bytes of the stream cannot be trusted any more. The header framing throws it (a
``Content-Length`` the transport cannot hold, a header block without a blank line).

The line framing never ends the session on an over-long line: a line larger than
``FramingOptions::max_line`` (16 MiB) is a guard, not a policy. Its bytes are dropped as they grow
(they are never held whole), the framer marks the frame ``too_long`` and ``serve`` answers it with
an ``InvalidRequest`` (``-32600``, ``Request too large``, ``id`` null, since the id of the message
is lost with its bytes) and keeps reading: the next message is answered as usual.

One over-long line gets **one** ``InvalidRequest``, however many reads its bytes arrive in: the
framer keeps a ``discarding`` flag from the moment the line passes the cap, drops the rest of it up
to its newline and gives out the ``too_long`` frame then. The tail of the line is therefore never
framed as a message of its own (no ``-32700`` for it), and the next line is read as usual.

Every byte of a read is fed to the framer **once**: ``serve`` feeds the read, then asks the framer
for the messages the bytes it holds complete (an empty ``feed()`` drains its buffer without
appending anything). A read that holds several messages therefore answers each of them once, and a
message split over two reads is reassembled from the bytes the framer keeps.

What a read does, and when the session ends
------------------------------------------

``serve`` reads what is available now (``read_chunk``: the bytes of the descriptor, up to the size
of its buffer), never a whole buffer. A read that returns nothing is the end of the stream and ends
the session: ``serve`` is one shot, it does not wait for a client that keeps its side of the pipe
open. The reply of a request is written and **flushed before the next read**, so a client that waits
for the reply of its message before closing its side is answered and then let go (the ctest
``lython_lsp_split`` writes one message two bytes at a time and checks that it is answered).

The header framing counts bytes: ``Content-Length`` is the number of **bytes** of the body (UTF-8,
not characters), the bodies are kept as bytes end to end and the replies are written as UTF-8 (no
``\u`` escapes). The header block ends with a blank line, ``\r\n\r\n`` or ``\n\n`` (a client that
speaks LF alone is served as well); the other headers (``Content-Type``) are ignored and the header
names are compared case insensitively.

Logs never reach the protocol stream: the diagnostics of the transport (a framing error, a body
that cannot be parsed, a message that is not a message of the protocol, a notification handler that
threw) go to ``ServerOptions::log`` / ``Dispatcher::log``, stderr by default, and the ``[E]``/``[I]``
lines of the logging system go to stderr as well (see above).

Testing
-------

``tests/jsonrpc_test.cpp`` (the ctest ``jsonrpc``, the binary ``bin/jsonrpc_test``) feeds framed
byte streams to the server and checks the replies it writes: both framings, a message split across
reads (a stream that reads one byte at a time), two messages in one read and a third in the next,
a read that ends in the middle of a message (a stream whose reads return one piece at a time, the
pieces given by the test), a ``Content-Length: 0`` message, CRLF line endings and
blank lines, malformed JSON (a parse error reply, the reason on the log, the stream keeps serving),
a message that is not a message of the protocol, the limits of the framings, a framing error that
writes nothing but protocol messages, and the replies of the dispatcher. The two commands are
checked end to end by the ctests ``lython_lsp`` and ``lython_mcp`` (``tests/CMakeLists.txt``): the
framed reply is the only thing on stdout, and no ``[E]`` line nor traceback appears. The ctest
``lython_lsp_split`` feeds the same message two bytes at a time (``tests/cli/lsp_split_writer.py``)
and checks that it is answered before the end of the stream.
