"""The document flow of `lython lsp`, over the stdio transport, as a client sends it.

initialize -> textDocument/didOpen -> textDocument/hover -> textDocument/didChange ->
textDocument/hover -> textDocument/didClose -> textDocument/hover -> shutdown -> exit

Every message is checked: the capabilities of the server, the diagnostics published for the
document that was opened and for the one that was changed, the hover of a name before and after
the change, the hover of a document that was closed, and the reply of the shutdown. The exit code
of the server is checked too.

The messages are written one at a time and the replies are read as they come: a client that waits
for the reply of its request before sending the next one must not deadlock the server.
"""

import json
import os
import queue
import subprocess
import sys
import threading
import time

URI = "file:///lsp_document_flow.py"

# the document of the first version: `greet` is a function of one string argument
FIRST = 'def greet(name: str) -> str:\n    """Say hello."""\n    return "hello " + name\n'

# the document of the second version: the same function, with a name that is not defined
SECOND = 'def greet(name: str) -> str:\n    return hello\n'


def frame(message):
    """One JSON-RPC message, framed as the LSP frames it (Content-Length, then the body)."""
    body = json.dumps(message)
    return ("Content-Length: %d\r\n\r\n" % len(body)).encode("utf-8") + body.encode("utf-8")


def did_open(version, text):
    return {"jsonrpc": "2.0", "method": "textDocument/didOpen",
            "params": {"textDocument": {"uri": URI, "languageId": "python",
                                        "version": version, "text": text}}}


def did_change(version, text):
    return {"jsonrpc": "2.0", "method": "textDocument/didChange",
            "params": {"textDocument": {"uri": URI, "version": version},
                       "contentChanges": [{"text": text}]}}


def did_close():
    return {"jsonrpc": "2.0", "method": "textDocument/didClose",
            "params": {"textDocument": {"uri": URI}}}


def hover(request_id, line, character):
    return {"jsonrpc": "2.0", "id": request_id, "method": "textDocument/hover",
            "params": {"textDocument": {"uri": URI},
                       "position": {"line": line, "character": character}}}


# how long the client waits for a message of the server before it gives up: a server that never
# answers (a notification that is not written, a request that is dropped) fails the test instead
# of hanging it
DEADLINE = 10.0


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


def main():
    lython = sys.argv[1]
    process = subprocess.Popen([lython, "lsp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE)
    client = Client(process)
    ok = True

    # initialize: the capabilities of the server (the documents are synchronised in full, the
    # hover is answered)
    client.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"capabilities": {}}})
    reply, _ = client.wait_reply(1)
    capabilities = reply.get("result", {}).get("capabilities", {})
    ok &= check("initialize textDocumentSync", capabilities.get("textDocumentSync"), 1)
    ok &= check("initialize hoverProvider", capabilities.get("hoverProvider"), True)

    # didOpen: the document is analysed, its diagnostics are published
    client.send(did_open(1, FIRST))
    notification = read_notification(client)
    diagnostics = notification.get("params", {}).get("diagnostics")
    ok &= check("didOpen published uri", notification.get("params", {}).get("uri"), URI)
    ok &= check("didOpen published diagnostics", diagnostics, [])

    # hover on the name of the function: its signature and its docstring
    client.send(hover(2, 0, 4))
    reply, _ = client.wait_reply(2)
    contents = reply.get("result", {}).get("contents", {})
    ok &= check("hover kind", contents.get("kind"), "markdown")
    ok &= check("hover value", contents.get("value"),
                "```python\nCallable[[str], str]\n```\n\nSay hello.")
    ok &= check("hover range", reply.get("result", {}).get("range"),
                {"start": {"line": 0, "character": 4}, "end": {"line": 0, "character": 9}})

    # didChange: the document is analysed again, the diagnostics of the new text are published
    client.send(did_change(2, SECOND))
    notification = read_notification(client)
    diagnostics = notification.get("params", {}).get("diagnostics", [])
    ok &= check("didChange published uri", notification.get("params", {}).get("uri"), URI)
    ok &= check("didChange published a diagnostic",
                [d.get("code") for d in diagnostics], ["E-name-undefined"])
    # an LSP Diagnostic: 0 based lines, UTF-16 columns, a numeric severity
    first = diagnostics[0] if diagnostics else {}
    ok &= check("didChange diagnostic range", first.get("range"),
                {"start": {"line": 1, "character": 11}, "end": {"line": 1, "character": 16}})
    ok &= check("didChange diagnostic severity", first.get("severity"), 1)
    ok &= check("didChange diagnostic source", first.get("source"), "lython")

    # hover on the name that is not defined: nothing to show
    client.send(hover(3, 1, 11))
    reply, _ = client.wait_reply(3)
    ok &= check("hover of an undefined name", reply.get("result"), None)

    # didClose: the document is forgotten, a hover on it has nothing to show
    client.send(did_close())
    client.send(hover(4, 0, 4))
    reply, _ = client.wait_reply(4)
    ok &= check("hover of a closed document", reply.get("result"), None)

    # shutdown, then the exit notification of the base protocol: the server ends on the stream
    client.send({"jsonrpc": "2.0", "id": 5, "method": "shutdown"})
    reply, _ = client.wait_reply(5)
    ok &= check("shutdown", reply.get("result"), None)
    client.send({"jsonrpc": "2.0", "method": "exit"})
    client.process.stdin.close()
    code = client.process.wait(timeout=30)
    ok &= check("exit code", code, 0)

    print("lsp document flow: %s" % ("ok" if ok else "FAILED"))
    return 0 if ok else 1


def read_notification(client):
    """The next message of the server that is a notification (the replies are skipped)."""
    while True:
        method, message = client.read()
        if method is not None:
            return message


if __name__ == "__main__":
    sys.exit(main())