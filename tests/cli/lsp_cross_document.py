"""The language server over two documents of a package, over the stdio transport.

initialize -> didOpen(pkg/greeter.py) -> didOpen(main.py, which imports it) -> hover of the
imported name in the importing document -> hover of the definition in the imported document ->
didChange of the importing document -> hover -> didClose -> hover -> shutdown -> exit

The two documents are files of a package written in a temporary directory, and the directory is
given to the server as PYTHONPATH: the importing document is analysed with the imported one, and
the use of `greet` in `return greet("lython")` is the function of the package. The script pins the
whole flow: the diagnostics of the two documents, the hover of the word of the import, the hover
of the use of the name, the hover of the definition in the other document, the hover of the name
of the importing document itself, the change of the importing document (and the diagnostic of the
name that is not defined any more), the close of it, and the shutdown.

The word of the import (`from pkg.greeter import greet`) has no hover: the walk of `name_at` reads
the words of a `def` / `class` and of an `Attribute`, not the words of an import
(docs/lsp.rst, "Known limits"). The use of the name (`return greet("lython")`) and its definition
show the function of the package.

Every position of this script is computed from the fixture text below (`word()` finds the word of
a line), never written as a number of its own: the fixture line is asserted first, so an edit of
the text that moves a word fails the script instead of moving the cursor.

The definition and the references of a name are not requested here: the server does not answer
them (docs/lsp.rst, "The capabilities"), and a request it does not answer is not a test of what it
does answer.
"""

import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time

# pkg/greeter.py: the package the two documents belong to. The line numbers below are the indices
# of this text, so a fixture line is written next to the cursor that uses it
GREETER = (
    '"""The greeters of the package."""\n',  # 0
    '\n',                                    # 1
    'def greet(name: str) -> str:\n',        # 2  <- the definition the importing document hovers
    '    """Say hello to `name`."""\n',      # 3
    '    return "hello " + name\n',          # 4
    '\n',                                    # 5
    '\n',                                    # 6
    'def main() -> int:\n',                  # 7
    '    return 0\n',                        # 8
)

# main.py: the document that imports the package. `greet` is imported here and used in `run`
MAIN = (
    'from pkg.greeter import greet\n',  # 0  <- the word of the import, hovered (no hover)
    '\n',                               # 1
    '\n',                               # 2
    'def run() -> str:\n',              # 3
    '    """Use the greeter."""\n',     # 4
    '    return greet("lython")\n',     # 5  <- the use of the imported name
    '\n',                               # 6
    '\n',                               # 7
    'run()\n',                          # 8
)

# the document of the second version of main.py: the import is gone, `greet` is not defined
SECOND = 'def run() -> str:\n    return greet("lython")\n'

# the hover of `greet`: the type of the function of the package and its docstring
GREET_HOVER = '```python\nCallable[[str], str]\n```\n\nSay hello to `name`.'

# the hover of `run`: the signature of the function of main.py and its docstring
RUN_HOVER = '```python\nCallable[[], str]\n```\n\nUse the greeter.'

# how long the client waits for a message of the server before it gives up: a server that never
# answers fails the test instead of hanging it
DEADLINE = 10.0


def frame(message):
    """One JSON-RPC message, framed as the LSP frames it (Content-Length, then the body)."""
    body = json.dumps(message)
    return ("Content-Length: %d\r\n\r\n" % len(body)).encode("utf-8") + body.encode("utf-8")


def word(lines, index, name):
    """The cursor on the word `name` of the fixture line `index`.

    The line is asserted first: a fixture edited so that the word is not there any more fails the
    script instead of moving the cursor silently. The column is the index of the word in the line,
    and for ASCII text (every fixture here) the UTF-16 column of the client is the byte column of
    lython, so the same number is sent and expected back.
    """
    line = lines[index]
    assert line.endswith("\n"), "fixture line %d has no newline: %r" % (index, line)
    start = line.index(name)
    assert line[start:start + len(name)] == name, "fixture line %d does not hold %r: %r" % (
        index, name, line)
    return start


def word_range(line, start, name):
    """The LSP range of the word `name` at the column `start` of the line `line` (0 based)."""
    return {"start": {"line": line, "character": start},
            "end": {"line": line, "character": start + len(name)}}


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


def hover(request_id, uri, line, character):
    return {"jsonrpc": "2.0", "id": request_id, "method": "textDocument/hover",
            "params": {"textDocument": {"uri": uri},
                       "position": {"line": line, "character": character}}}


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
        print("lsp cross document flow: FAILED")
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


def read_notification(client):
    """The next message of the server that is a notification (the replies are skipped)."""
    while True:
        method, message = client.read()
        if method is not None:
            return message


def hover_of(client, request_id, uri, line, column):
    """The hover of a position: (the value it shows, its range)."""
    client.send(hover(request_id, uri, line, column))
    reply, _ = client.wait_reply(request_id)
    result = reply.get("result")
    contents = result.get("contents", {}) if result else {}
    return contents.get("value"), result.get("range") if result else None


def main():
    lython = sys.argv[1]

    # the package of the two documents, in a temporary directory: the server reads it as an import
    # path through PYTHONPATH, and the directory is removed when the test ends
    root = tempfile.mkdtemp(prefix="lython-lsp-cross-")
    try:
        package = os.path.join(root, "pkg")
        os.mkdir(package)
        with open(os.path.join(package, "__init__.py"), "w") as handle:
            handle.write("")
        with open(os.path.join(package, "greeter.py"), "w") as handle:
            handle.write("".join(GREETER))
        with open(os.path.join(root, "main.py"), "w") as handle:
            handle.write("".join(MAIN))

        environment = dict(os.environ)
        environment["PYTHONPATH"] = root
        process = subprocess.Popen([lython, "lsp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=subprocess.DEVNULL, env=environment)
    except OSError as error:
        shutil.rmtree(root, ignore_errors=True)
        print("FAIL the package could not be written: %s" % error)
        print("lsp cross document flow: FAILED")
        return 1

    # the cursors, from the fixtures above: every one asserts its fixture line
    imported_column = word(MAIN, 0, "greet")            # `from pkg.greeter import greet`
    used_column = word(MAIN, 5, "greet")                # `    return greet("lython")`
    definition_column = word(GREETER, 2, "greet")       # `def greet(name: str) -> str:`
    run_column = word(MAIN, 3, "run")                   # `def run() -> str:`
    changed_column = word(SECOND.splitlines(True), 1, "greet")   # `    return greet("lython")`

    main_uri = "file:///" + root.replace(os.sep, "/") + "/main.py"
    package_uri = "file:///" + package.replace(os.sep, "/") + "/greeter.py"

    client = Client(process)
    ok = True

    # initialize
    client.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"capabilities": {}}})
    reply, _ = client.wait_reply(1)
    capabilities = reply.get("result", {}).get("capabilities", {})
    ok &= check("initialize textDocumentSync", capabilities.get("textDocumentSync"), 1)
    ok &= check("initialize hoverProvider", capabilities.get("hoverProvider"), True)

    # didOpen of the package: no diagnostic, and the definition of the imported name is there
    client.send(did_open(package_uri, 1, "".join(GREETER)))
    notification = read_notification(client)
    ok &= check("didOpen published the package", notification.get("params", {}).get("diagnostics"),
                [])

    # didOpen of the document that imports it: the import is read from the package of the temporary
    # directory, no diagnostic
    client.send(did_open(main_uri, 1, "".join(MAIN)))
    notification = read_notification(client)
    ok &= check("didOpen published the importer", notification.get("params", {}).get("diagnostics"),
                [])

    # the word of the import: the cursor is inside it (the column is the one of the fixture above),
    # and it has no hover
    value, span = hover_of(client, 2, main_uri, 0, imported_column)
    ok &= check("hover of the word of the import", value, None)
    ok &= check("hover range of the word of the import", span, None)

    # the use of the same name in the function of the importing document
    value, span = hover_of(client, 3, main_uri, 5, used_column)
    ok &= check("hover of the imported name used", value, GREET_HOVER)
    ok &= check("hover range of the imported name used", span,
                word_range(5, used_column, "greet"))

    # the definition itself, in the document of the package
    value, span = hover_of(client, 4, package_uri, 2, definition_column)
    ok &= check("hover of the definition", value, GREET_HOVER)
    ok &= check("hover range of the definition", span,
                word_range(2, definition_column, "greet"))

    # a name of the importing document: its own signature, not the one of the package
    value, span = hover_of(client, 5, main_uri, 3, run_column)
    ok &= check("hover of the importer's own function", value, RUN_HOVER)
    ok &= check("hover range of the importer's own function", span,
                word_range(3, run_column, "run"))

    # didChange: the import is gone, the use of `greet` is not defined any more
    client.send(did_change(main_uri, 2, SECOND))
    notification = read_notification(client)
    diagnostics = notification.get("params", {}).get("diagnostics", [])
    ok &= check("didChange published a diagnostic",
                [d.get("code") for d in diagnostics], ["E-name-undefined"])
    # the range of the diagnostic, from the new text: line 1, the columns of `greet`
    first = diagnostics[0] if diagnostics else {}
    ok &= check("didChange diagnostic range", first.get("range"),
                word_range(1, changed_column, "greet"))

    # the same hover as before the change: nothing to show, the name is not defined any more
    value, span = hover_of(client, 6, main_uri, 1, changed_column)
    ok &= check("hover of the name that is not defined", value, None)
    ok &= check("hover range of the name that is not defined", span, None)

    # didClose of the importer: only the package is left, and the hover of the importer is nothing
    client.send(did_close(main_uri))
    value, span = hover_of(client, 7, main_uri, 0, imported_column)
    ok &= check("hover of a closed document", value, None)
    ok &= check("hover range of a closed document", span, None)
    # the package is still open: its definition is still answered
    value, span = hover_of(client, 8, package_uri, 2, definition_column)
    ok &= check("hover of the package after the close", value, GREET_HOVER)

    # shutdown, then the exit notification of the base protocol
    client.send({"jsonrpc": "2.0", "id": 9, "method": "shutdown"})
    reply, _ = client.wait_reply(9)
    ok &= check("shutdown", reply.get("result"), None)
    client.send({"jsonrpc": "2.0", "method": "exit"})
    client.process.stdin.close()
    code = client.process.wait(timeout=30)
    ok &= check("exit code", code, 0)

    shutil.rmtree(root, ignore_errors=True)
    print("lsp cross document flow: %s" % ("ok" if ok else "FAILED"))
    sys.stdout.flush()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())