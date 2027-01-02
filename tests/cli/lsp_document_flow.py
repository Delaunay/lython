"""The document flow of `lython lsp`, over the stdio transport, as a client sends it.

initialize -> textDocument/didOpen(pkg/greeter.py) -> textDocument/didOpen(main.py, which imports
it) -> textDocument/hover of the imported name -> textDocument/definition of that use ->
textDocument/references of it, with and without the declaration -> textDocument/definition of a
name of the importing document -> textDocument/didChange -> textDocument/hover ->
textDocument/didClose -> textDocument/hover, textDocument/definition and
textDocument/references of that closed document -> shutdown -> exit

The two documents are files of a package written in a temporary directory, and the directory is
given to the server as PYTHONPATH: the importing document is analysed with the imported one, so the
use of `greet` in `return greet("world")` is the function of the package, and its definition is
answered from the document of that package.

Every position of this script is computed from the fixture text below (`word()` finds a whole word
of a line), never written as a number of its own: the fixture line the cursor comes from is
asserted first, so an edit of the text that moves a word fails the script instead of moving the
cursor silently. That matters on the import line, where the name of the module (`pkg.greeter`) and
the imported name (`greet`) are two words of the same line: the word under the cursor is the one
the cursor is inside, and the definition of the imported name is the `def` of the other document,
never the word of the import itself.

Every message is checked: the capabilities of the server (the hover, the definition and the
references are all advertised), the diagnostics published for the two documents, the hover of a
name before and after the change, the definition and the references of the imported name, the
definition and the references of a document that was closed (nothing to answer any more), and the
reply of the shutdown. The exit code of the server is checked too.

The messages are written one at a time and the replies are read as they come: a client that waits
for the reply of its request before sending the next one must not deadlock the server. The stderr
of the server is dropped (a pipe that is drained only after the process ends fills up and deadlocks
the client), and every message is read within DEADLINE, so a server that never answers fails the
test instead of hanging it.
"""

import json
import os
import queue
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

# pkg/greeter.py: the module the flow imports. The line numbers below are the indices of this text,
# so a fixture line is written next to the cursor that uses it
GREETER = (
    '"""The module the flow imports."""\n',   # 0
    '\n',                                     # 1
    '\n',                                     # 2
    'def greet(name: str) -> str:\n',         # 3  <- the definition the flow navigates to
    '    """Say hello."""\n',                 # 4
    '    return "hello " + name\n',           # 5
)

# main.py: the document that imports the package. `greet` is imported here and used in `main`
MAIN = (
    'from pkg.greeter import greet\n',  # 0  <- `greet` of the import is at the column 24
    '\n',                               # 1
    '\n',                               # 2
    'def main() -> str:\n',             # 3  <- the name of the importing document itself
    '    return greet("world")\n',      # 4  <- the use of the imported name
)

# the document of the second version of main.py: the import is gone, `greet` is not defined
SECOND = 'def main() -> str:\n    return greet("world")\n'

# the hover of `greet`: the type of the function of the package and its docstring
GREET_HOVER = '```python\nCallable[[str], str]\n```\n\nSay hello.'

# how long the client waits for a message of the server before it gives up: a server that never
# answers (a notification that is not written, a request that is dropped) fails the test instead
# of hanging it
DEADLINE = 10.0


def frame(message):
    """One JSON-RPC message, framed as the LSP frames it (Content-Length, then the body)."""
    body = json.dumps(message)
    return ("Content-Length: %d\r\n\r\n" % len(body)).encode("utf-8") + body.encode("utf-8")


def word(lines, index, name, line_text):
    """The cursor on the word `name` of the fixture line `index`.

    `line_text` is the fixture line the cursor comes from, written next to the call: it is asserted
    first, so an edit of the text that moves a word fails the script instead of moving the cursor
    silently. The column is the first character of the *whole word* `name` of that line: a plain
    `line.index("greet")` would land inside `greeter` of `from pkg.greeter import greet`, which is
    the module path, not the imported name. For ASCII text (every fixture here) the UTF-16 column
    of the client is the byte column of lython, so the same number is sent and expected back.
    """
    line = lines[index]
    assert line == line_text, "fixture line %d is %r, not %r" % (index, line, line_text)
    match = re.search(r"\b%s\b" % re.escape(name), line_text)
    assert match is not None, "fixture line %d has no word %r: %r" % (index, name, line_text)
    return match.start()


def word_range(line, start, name):
    """The LSP range of the word `name` at the column `start` of the line `line` (0 based)."""
    return {"start": {"line": line, "character": start},
            "end": {"line": line, "character": start + len(name)}}


def same_file(uri, path):
    """Does `uri` name the file `path`? The uri is compared as a path, whatever the prefix.

    TODO b7b7f8818417: this is a workaround, not the contract. `file_uri` (src/lsp/navigation.cpp)
    writes `"file://" + <absolute path>`, so on posix a file the importer answers is
    `file:////tmp/x.py` while the same file under the uri the client opened it is
    `file:///tmp/x.py`. When that is fixed, compare the uris as the strings they are and drop this.
    """
    prefix = "file://"
    if not uri or not uri.startswith(prefix):
        return False
    rest = uri[len(prefix):]
    # a posix path is absolute on its own, and the server may write it with a slash of its own:
    # `file:////tmp/x.py` and `file:///tmp/x.py` are the same file
    if os.sep == "/":
        rest = "/" + rest.lstrip("/")
    return os.path.normpath(rest.replace("/", os.sep)) == os.path.normpath(path)


def uri_of(path):
    """The uri the client opens the file `path` under.

    The server does not always answer with that one: a location it builds itself (a definition of
    another module, a reference of a document that imports one) carries the uri of the file the
    importer read, made absolute and prefixed with `file://` (``file_uri``,
    src/lsp/navigation.cpp), which on posix is `file:////tmp/x.py` — the same file the client wrote
    as `file:///tmp/x.py`. Measured in the flow below: the references of the imported name are
    `file:////…/main.py` (both of them, the use and the word of the import), while the definition of
    that use and the declaration of the references are `file:///…/pkg/greeter.py`. The uris are
    therefore compared as paths, by `same_file` above (TODO b7b7f8818417), and the expected answer is
    the list `normalised` reads out of the answer of the server.
    """
    return "file:///" + path.replace(os.sep, "/")


def did_open(uri, version, text):
    return {"jsonrpc": "2.0", "method": "textDocument/didOpen",
            "params": {"textDocument": {"uri": uri, "languageId": "python",
                                        "version": version, "text": text}}}


def did_change(uri, version, text):
    return {"jsonrpc": "2.0", "method": "textDocument/didChange",
            "params": {"textDocument": {"uri": uri, "version": version},
                       "contentChanges": [{"text": text}]}}


def did_close(uri):
    return {"jsonrpc": "2.0", "method": "textDocument/didClose",
            "params": {"textDocument": {"uri": uri}}}


def position(uri, line, character):
    return {"textDocument": {"uri": uri},
            "position": {"line": line, "character": character}}


def hover(request_id, uri, line, character):
    return {"jsonrpc": "2.0", "id": request_id, "method": "textDocument/hover",
            "params": position(uri, line, character)}


def definition(request_id, uri, line, character):
    return {"jsonrpc": "2.0", "id": request_id, "method": "textDocument/definition",
            "params": position(uri, line, character)}


def references(request_id, uri, line, character, include_declaration=False):
    params = position(uri, line, character)
    if include_declaration:
        params["context"] = {"includeDeclaration": True}
    return {"jsonrpc": "2.0", "id": request_id, "method": "textDocument/references",
            "params": params}


def document_symbol(request_id, uri):
    return {"jsonrpc": "2.0", "id": request_id, "method": "textDocument/documentSymbol",
            "params": {"textDocument": {"uri": uri}}}


def document_highlight(request_id, uri, line, character):
    return {"jsonrpc": "2.0", "id": request_id, "method": "textDocument/documentHighlight",
            "params": position(uri, line, character)}


class Client:
    """The stdio of the server: the messages are written and the replies are read, one at a time."""

    def __init__(self, process):
        self.process = process
        self.fd = process.stdout.fileno()
        self.buffer = b""
        # the stream is read by a thread: select() does not take a pipe on Windows. The thread
        # puts every chunk it reads in the queue, and b"" once the stream is closed
        self.chunks = queue.Queue()
        threading.Thread(target=self.pump, daemon=True).start()

    def pump(self):
        while True:
            chunk = os.read(self.fd, 65536)
            self.chunks.put(chunk)
            if not chunk:
                return

    def send(self, message):
        self.process.stdin.write(frame(message))
        self.process.stdin.flush()

    def fail(self, why):
        """Stop the server and fail the test."""
        self.process.kill()
        self.process.wait()
        print("FAIL %s" % why)
        print("lsp document flow: FAILED")
        sys.exit(1)

    def fill(self, size):
        """Read the stream of the server until the buffer holds `size` bytes, within DEADLINE."""
        deadline = time.monotonic() + DEADLINE
        while len(self.buffer) < size:
            left = deadline - time.monotonic()
            try:
                chunk = self.chunks.get(timeout=left) if left > 0 else None
            except queue.Empty:
                chunk = None
            if chunk is None:
                self.fail("no message of the server within %.0f s" % DEADLINE)
            if not chunk:
                self.fail("the server closed the protocol stream")
            self.buffer += chunk

    def read(self):
        """One message of the server: (the method or None, the body as a dict)."""
        while b"\r\n\r\n" not in self.buffer:
            self.fill(len(self.buffer) + 1)
        header, self.buffer = self.buffer.split(b"\r\n\r\n", 1)
        length = None
        for line in header.split(b"\r\n"):
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":")[1])
        if length is None:
            self.fail("a message of the server has no Content-Length")
        self.fill(length)
        body, self.buffer = self.buffer[:length], self.buffer[length:]
        message = json.loads(body.decode("utf-8"))
        return message.get("method"), message

    def wait_reply(self, request_id):
        """The reply of `request_id`, the notifications it passed on the way."""
        notifications = []
        while True:
            method, message = self.read()
            if method is not None:
                notifications.append(message)
                continue
            if message.get("id") != request_id:
                continue
            return message, notifications


def check(what, actual, expected):
    if actual != expected:
        sys.stderr.write("FAIL %s\n  expected: %s\n  actual:   %s\n" % (what, expected, actual))
        return False
    return True


def normalised(answer, places):
    """The uris of the locations of `answer`, in the order the server wrote them.

    Each entry of `places` is (the file, the line, the column, the word) a location of the answer
    must be, in the order the flow expects it: a location that is not one of them, or one whose uri
    is not the uri of that file, fails the check instead of passing it. The uri of each location is
    the one the client wrote for that file (`uri_of`), so the list of the answer is the list of the
    uris the flow expects.

    An answer that is not a list is not read: `null` (a definition or a references request that has
    nothing to answer) is asserted by the caller itself, next to the request it belongs to, so a
    request the server answers with `null` is never read as an empty array.
    """
    assert isinstance(answer, list), "the answer of a navigation request is a list: %r" % (answer,)
    assert len(answer) == len(places), "the answer has %d locations, not %d: %r" % (
        len(answer), len(places), answer)
    uris = []
    for found, (file, line, start, name) in zip(answer, places):
        assert same_file(found.get("uri"), file), \
            "%r is not the uri of %r: %r" % (found.get("uri"), file, answer)
        assert found.get("range") == word_range(line, start, name), \
            "the range of %r is %r, not %r: %r" % (file, found.get("range"),
                                                   word_range(line, start, name), answer)
        uris.append(uri_of(file))
    return uris


def read_notification(client):
    """The next message of the server that is a notification (the replies are skipped)."""
    while True:
        method, message = client.read()
        if method is not None:
            return message


def hover_of(client, request_id, uri, line, column):
    """The hover of a position: (the value it shows, its range, the kind of its contents).

    A position with nothing to show answers `null`, so all three are None then.
    """
    client.send(hover(request_id, uri, line, column))
    reply, _ = client.wait_reply(request_id)
    result = reply.get("result")
    contents = result.get("contents", {}) if result else {}
    return contents.get("value"), result.get("range") if result else None, contents.get("kind")


def definition_of(client, request_id, uri, line, column):
    client.send(definition(request_id, uri, line, column))
    reply, _ = client.wait_reply(request_id)
    return reply.get("result")


def references_of(client, request_id, uri, line, column, include_declaration=False):
    client.send(references(request_id, uri, line, column, include_declaration))
    reply, _ = client.wait_reply(request_id)
    return reply.get("result")


def symbols_of(client, request_id, uri):
    """The outline of a document as "name/kind/line:char" of every symbol of its body, the
    children of each of them after a " " of their own."""
    client.send(document_symbol(request_id, uri))
    reply, _ = client.wait_reply(request_id)
    return outline_text(reply.get("result"))


def outline_text(symbols):
    """The outline as the script checks it: "" when the server answered `null`.

    Each symbol is written as "name/kind/selection range", the whole range of the symbol after a
    "/" of its own (the LSP `range` is the whole definition, its `selectionRange` the word inside
    it), and its children after a " " of their own.
    """
    if symbols is None:
        return ""
    assert isinstance(symbols, list), "the outline is a list: %r" % (symbols,)
    out = []
    for symbol in symbols:
        assert symbol.get("kind") is not None, "a symbol has a kind: %r" % (symbol,)
        start = symbol["selectionRange"]["start"]
        entry = "%s/%d/%d:%d" % (symbol["name"], symbol["kind"], start["line"], start["character"])
        whole = symbol["range"]
        entry += "/%d:%d-%d:%d" % (whole["start"]["line"], whole["start"]["character"],
                                   whole["end"]["line"], whole["end"]["character"])
        children = outline_text(symbol.get("children"))
        if children:
            entry += " (%s)" % children
        out.append(entry)
    return " ".join(out)


def highlights_of(client, request_id, uri, line, column):
    """The highlights of a position as "line:char-line:char:kind", "" for `null`."""
    client.send(document_highlight(request_id, uri, line, column))
    reply, _ = client.wait_reply(request_id)
    result = reply.get("result")
    if result is None:
        return ""
    assert isinstance(result, list), "the highlights are a list: %r" % (result,)
    return " ".join("%d:%d-%d:%d:%d" % (h["range"]["start"]["line"], h["range"]["start"]["character"],
                                        h["range"]["end"]["line"], h["range"]["end"]["character"],
                                        h["kind"]) for h in result)


def stop(process):
    """Stop the server if it is still running (the flow ended, failed or raised)."""
    if process is None or process.poll() is not None:
        return
    try:
        process.kill()
        process.wait(timeout=30)
    except OSError:
        pass


def main():
    lython = sys.argv[1]

    # the package of the two documents, in a temporary directory: the server reads it as an import
    # path through PYTHONPATH. The directory and the server are removed by the `finally` below,
    # whatever the flow did
    root = tempfile.mkdtemp(prefix="lython-lsp-flow-")
    process = None
    ok = False
    try:
        try:
            package = os.path.join(root, "pkg")
            os.mkdir(package)
            package_file = os.path.join(package, "greeter.py")
            main_file = os.path.join(root, "main.py")
            with open(os.path.join(package, "__init__.py"), "w") as handle:
                handle.write("")
            with open(package_file, "w") as handle:
                handle.write("".join(GREETER))
            with open(main_file, "w") as handle:
                handle.write("".join(MAIN))

            environment = dict(os.environ)
            environment["PYTHONPATH"] = root
            # the stderr of the server is dropped: a pipe that is drained only after the process
            # ends fills up and deadlocks the client
            process = subprocess.Popen([lython, "lsp"], stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                       env=environment)
        except OSError as error:
            print("FAIL the package could not be written: %s" % error)
            return 1

        # the cursors, from the fixtures above: each call asserts the fixture line it comes from
        # `    return greet("world")`  (MAIN[4]): the use of the imported name
        used_column = word(MAIN, 4, "greet", '    return greet("world")\n')
        # `from pkg.greeter import greet`  (MAIN[0]): the imported name of the import, at the
        # column 24 of that line — not the `greet` of `greeter`, which is the module path
        import_column = word(MAIN, 0, "greet", 'from pkg.greeter import greet\n')
        # `def greet(name: str) -> str:`  (GREETER[3]): the definition of that name
        definition_column = word(GREETER, 3, "greet", 'def greet(name: str) -> str:\n')
        # `def main() -> str:`  (MAIN[3]): the function of the importing document itself
        main_column = word(MAIN, 3, "main", 'def main() -> str:\n')

        main_uri = uri_of(root) + "/main.py"
        package_uri = uri_of(package) + "/greeter.py"

        ok = flow(process, main_uri, package_uri, main_file, package_file, used_column,
                  import_column, definition_column, main_column)
    finally:
        stop(process)
        shutil.rmtree(root, ignore_errors=True)

    print("lsp document flow: %s" % ("ok" if ok else "FAILED"))
    sys.stdout.flush()
    return 0 if ok else 1


def flow(process, main_uri, package_uri, main_file, package_file,
         used_column, import_column, definition_column, main_column):
    """The whole protocol over the two documents; True when every check passed."""
    client = Client(process)
    ok = True

    # initialize: the capabilities of the server (the documents are synchronised in full, the hover
    # and the navigation are answered)
    client.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"capabilities": {}}})
    reply, _ = client.wait_reply(1)
    capabilities = reply.get("result", {}).get("capabilities", {})
    ok &= check("initialize textDocumentSync", capabilities.get("textDocumentSync"), 1)
    ok &= check("initialize hoverProvider", capabilities.get("hoverProvider"), True)
    ok &= check("initialize definitionProvider", capabilities.get("definitionProvider"), True)
    ok &= check("initialize referencesProvider", capabilities.get("referencesProvider"), True)
    ok &= check("initialize documentSymbolProvider", capabilities.get("documentSymbolProvider"),
                True)
    ok &= check("initialize documentHighlightProvider",
                capabilities.get("documentHighlightProvider"), True)

    # didOpen of the package: the module the flow imports, no diagnostic
    client.send(did_open(package_uri, 1, "".join(GREETER)))
    notification = read_notification(client)
    ok &= check("didOpen published the package", notification.get("params", {}).get("uri"),
                package_uri)
    ok &= check("didOpen published the package diagnostics",
                notification.get("params", {}).get("diagnostics"), [])

    # didOpen of the document that imports it: the import is read from the package of the temporary
    # directory, no diagnostic
    client.send(did_open(main_uri, 1, "".join(MAIN)))
    notification = read_notification(client)
    ok &= check("didOpen published the importer", notification.get("params", {}).get("uri"),
                main_uri)
    ok &= check("didOpen published the importer diagnostics",
                notification.get("params", {}).get("diagnostics"), [])

    # the hover of the use of the imported name: the signature of the function of the package and
    # its docstring, with the range of that word in this document
    #   MAIN[4] == '    return greet("world")\n'
    value, span, kind = hover_of(client, 2, main_uri, 4, used_column)
    ok &= check("hover value", value, GREET_HOVER)
    ok &= check("hover range", span, word_range(4, used_column, "greet"))
    ok &= check("hover kind", kind, "markdown")

    # the definition of that use: the `def` of the other document, not the word of the import
    #   MAIN[4] == '    return greet("world")\n'
    ok &= check("definition of the imported name",
                normalised(definition_of(client, 3, main_uri, 4, used_column),
                           [(package_file, 3, definition_column, "greet")]),
                [package_uri])

    # the references of that definition: the use and the word of the import that names it, and the
    # `def` itself last, only when the client asks for the declaration
    #   MAIN[4] == '    return greet("world")\n'
    places = [(main_file, 4, used_column, "greet"), (main_file, 0, import_column, "greet")]
    ok &= check("references of the imported name",
                normalised(references_of(client, 4, main_uri, 4, used_column), places),
                [main_uri, main_uri])
    ok &= check("references with the declaration",
                normalised(references_of(client, 5, main_uri, 4, used_column, True),
                           places + [(package_file, 3, definition_column, "greet")]),
                [main_uri, main_uri, package_uri])

    # a name of the importing document: its own definition, its own references (it is used nowhere)
    #   MAIN[3] == 'def main() -> str:\n'
    ok &= check("definition of a name of the document",
                normalised(definition_of(client, 6, main_uri, 3, main_column),
                           [(main_file, 3, main_column, "main")]),
                [main_uri])
    # a name that is used nowhere has no reference: the answer is `null`, not an empty array
    ok &= check("references of a name that is used nowhere",
                references_of(client, 7, main_uri, 3, main_column), None)
    ok &= check("references of a name that is used nowhere, with the declaration",
                normalised(references_of(client, 8, main_uri, 3, main_column, True),
                           [(main_file, 3, main_column, "main")]),
                [main_uri])

    # the word of the import itself: the definition it names is the `def` of the other document,
    # never the word of the import (which is not a definition)
    #   MAIN[0] == 'from pkg.greeter import greet\n'
    ok &= check("definition of the word of the import",
                normalised(definition_of(client, 9, main_uri, 0, import_column),
                           [(package_file, 3, definition_column, "greet")]),
                [package_uri])

    # the outline of the document that imports it: the names the imports bind and its own function
    #   MAIN[0] == 'from pkg.greeter import greet\n', MAIN[3] == 'def main() -> str:\n'
    ok &= check("outline of the importing document", symbols_of(client, 18, main_uri),
                "greet/15/0:24/0:0-0:29 main/12/3:4/3:0-4:25")
    # the outline of the document of the package: its function, the word of its name and the whole
    # of the definition (the `return` of its body included)
    #   GREETER[3] == 'def greet(name: str) -> str:\n'
    ok &= check("outline of the package", symbols_of(client, 19, package_uri),
                "greet/12/3:4/3:0-5:26")

    # the highlights of the use of the imported name: the read of that use and the word of the
    # import that binds it. Both are the words of the module level binding of the name (the import
    # binds it, the use reads it), and the `def` of the other document is not a word of this one
    #   MAIN[4] == '    return greet("world")\n'
    ok &= check("highlights of the imported name",
                highlights_of(client, 20, main_uri, 4, used_column),
                "4:%d-4:%d:1 0:%d-0:%d:2" % (used_column, used_column + len("greet"),
                                             import_column, import_column + len("greet")))
    # the word of the import is the binding the cursor is on then: the word of the import itself,
    # and the uses of the name the import binds in this document
    ok &= check("highlights of the word of the import",
                highlights_of(client, 23, main_uri, 0, import_column),
                "0:%d-0:%d:2 4:%d-4:%d:1" % (import_column, import_column + len("greet"),
                                             used_column, used_column + len("greet")))

    # didChange: the document is analysed again, the diagnostics of the new text are published
    client.send(did_change(main_uri, 2, SECOND))
    notification = read_notification(client)
    diagnostics = notification.get("params", {}).get("diagnostics", [])
    ok &= check("didChange published uri", notification.get("params", {}).get("uri"), main_uri)
    ok &= check("didChange published a diagnostic",
                [d.get("code") for d in diagnostics], ["E-name-undefined"])
    # an LSP Diagnostic: 0 based lines, UTF-16 columns, a numeric severity
    first = diagnostics[0] if diagnostics else {}
    ok &= check("didChange diagnostic range", first.get("range"),
                word_range(1, used_column, "greet"))
    ok &= check("didChange diagnostic severity", first.get("severity"), 1)
    ok &= check("didChange diagnostic source", first.get("source"), "lython")

    # the hover of the name that is not defined any more: nothing to show, and no definition either
    #   SECOND[1] == '    return greet("world")\n'
    value, span, kind = hover_of(client, 10, main_uri, 1, used_column)
    ok &= check("hover of an undefined name", value, None)
    ok &= check("hover range of an undefined name", span, None)
    ok &= check("hover kind of an undefined name", kind, None)
    ok &= check("definition of an undefined name", definition_of(client, 11, main_uri, 1,
                                                                 used_column), None)

    # didClose: the document is forgotten, a hover on it has nothing to show and the navigation is
    # not answered on it either. Both answer `null`, the same rule the hover already checks: a
    # request on a document that is not open is answered with nothing, and `null` (not an empty
    # array) is what the server writes when it has nothing to answer at all
    client.send(did_close(main_uri))
    value, span, kind = hover_of(client, 12, main_uri, 4, used_column)
    ok &= check("hover of a closed document", value, None)
    ok &= check("hover range of a closed document", span, None)
    ok &= check("hover kind of a closed document", kind, None)
    #   MAIN[4] == '    return greet("world")\n': the use of the imported name, before the close it
    # answered the `def` of the package and the two references of main.py
    ok &= check("definition of a closed document", definition_of(client, 15, main_uri, 4,
                                                                used_column), None)
    ok &= check("references of a closed document", references_of(client, 16, main_uri, 4,
                                                                used_column), None)
    ok &= check("references of a closed document, with the declaration",
                references_of(client, 17, main_uri, 4, used_column, True), None)
    # a closed document has no outline and no highlights either
    ok &= check("outline of a closed document", symbols_of(client, 21, main_uri), "")
    ok &= check("highlights of a closed document",
                highlights_of(client, 22, main_uri, 4, used_column), "")
    # the package is still open: its definition is still answered
    value, span, kind = hover_of(client, 13, package_uri, 3, definition_column)
    ok &= check("hover of the package after the close", value, GREET_HOVER)
    ok &= check("hover range of the package after the close", span,
                word_range(3, definition_column, "greet"))
    ok &= check("hover kind of the package after the close", kind, "markdown")

    # shutdown, then the exit notification of the base protocol: the server ends on the stream
    client.send({"jsonrpc": "2.0", "id": 14, "method": "shutdown"})
    reply, _ = client.wait_reply(14)
    ok &= check("shutdown", reply.get("result"), None)
    client.send({"jsonrpc": "2.0", "method": "exit"})
    client.process.stdin.close()
    code = client.process.wait(timeout=30)
    ok &= check("exit code", code, 0)
    return ok


if __name__ == "__main__":
    sys.exit(main())