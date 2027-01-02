"""`lython lsp --path`: the extra import paths of the analyses, over the stdio transport.

The document below is written in a directory of its own and imports a module that is *not* next to
it, in another directory given to the server as `--path`. The directory of a document is an import
path of its own (`DocumentStore::analyse`), so the module of the other directory is found only
through the option: without it the import is a `ModuleNotFoundError` and the name it binds is
undefined, with it the document has no diagnostic at all and the hover of the imported name shows
the signature of that module.

The flow runs the server twice, the same document and the same client:

* once with no `--path`: the diagnostics published for the document name the module that was not
  found (the control: the option is what changes the answer, not the fixture);
* once with `--path <the directory of the module>`: no diagnostic, and the hover of the use of the
  imported name answers the markdown of that function.

The server is started with a working directory that is neither of the two directories above, so
neither the module nor the document is reachable from the current directory of the process (the
paths `ImportLib` starts from are the `PYTHONPATH` and the current directory of the process).

Every message is written one at a time and its reply is read before the next one is sent; the
stderr of the server is dropped and every message is read within DEADLINE, so a server that never
answers fails the script instead of hanging it.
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

# the module of the extra import path, `extra/lib.py`
LIB = (
    '"""The module of the extra import path."""\n',  # 0
    '\n',                                           # 1
    '\n',                                           # 2
    'def greet(name: str) -> str:\n',               # 3  <- the definition the hover shows
    '    """Say hello."""\n',                       # 4
    '    return "hello " + name\n',                 # 5
)

# the document, `doc/main.py`: it imports the module of the extra import path
MAIN = (
    'from lib import greet\n',         # 0  <- `greet` of the import is at the column 19
    '\n',                              # 1
    '\n',                              # 2
    'def main() -> str:\n',            # 3
    '    return greet("world")\n',     # 4  <- the use the hover is asked for
)

# the hover of `greet`: the type of the function of the module and its docstring
GREET_HOVER = '```python\nCallable[[str], str]\n```\n\nSay hello.'

# how long the client waits for a message of the server before it gives up
DEADLINE = 10.0


def frame(message):
    """One JSON-RPC message, framed as the LSP frames it (Content-Length, then the body)."""
    body = json.dumps(message)
    return ("Content-Length: %d\r\n\r\n" % len(body)).encode("utf-8") + body.encode("utf-8")


def word(line_text, name):
    """The column of the whole word `name` of the line `line_text` (`greet`, not `greeter`)."""
    match = re.search(r"\b%s\b" % re.escape(name), line_text)
    assert match is not None, "the line %r has no word %r" % (line_text, name)
    return match.start()


def uri_of(path):
    return "file:///" + path.replace(os.sep, "/")


def did_open(uri, version, text):
    return {"jsonrpc": "2.0", "method": "textDocument/didOpen",
            "params": {"textDocument": {"uri": uri, "languageId": "lython",
                                        "version": version, "text": text}}}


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
        self.process.kill()
        self.process.wait()
        print("FAIL %s" % why)
        print("lsp import path: FAILED")
        sys.stdout.flush()
        sys.exit(1)

    def fill(self, size):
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
        return json.loads(body.decode("utf-8"))

    def wait_reply(self, request_id):
        """The reply of `request_id`, the notifications it passed on the way."""
        notifications = []
        while True:
            message = self.read()
            if message.get("method") is not None:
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


def stop(process):
    if process is None or process.poll() is not None:
        return
    try:
        process.kill()
        process.wait(timeout=30)
    except OSError:
        pass


def start(lython, extra, cwd):
    """The server: `lython lsp`, with `--path <extra>` when `extra` is not None."""
    command = [lython, "lsp"]
    if extra is not None:
        command += ["--path", extra]
    # the stderr of the server is dropped: a pipe that is drained only after the process ends fills
    # up and deadlocks the client
    return subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, cwd=cwd)


def without_path(process, main_uri):
    """The control: no `--path`, so the module of the other directory is not found."""
    client = Client(process)
    ok = True
    client.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"capabilities": {}}})
    client.wait_reply(1)
    client.send(did_open(main_uri, 1, "".join(MAIN)))
    notification = client.read()
    diagnostics = notification.get("params", {}).get("diagnostics", [])
    codes = [d.get("code") for d in diagnostics]
    ok &= check("no --path publishes a diagnostic", bool(codes), True)
    ok &= check("no --path names the module that was not found",
                any("lib" in (d.get("message") or "") for d in diagnostics), True)
    client.send({"jsonrpc": "2.0", "id": 2, "method": "shutdown"})
    client.wait_reply(2)
    client.send({"jsonrpc": "2.0", "method": "exit"})
    client.process.stdin.close()
    ok &= check("no --path exit code", client.process.wait(timeout=30), 0)
    return ok


def with_path(process, main_uri):
    """The option: the module of the extra import path is read, the document is clean."""
    client = Client(process)
    ok = True
    client.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"capabilities": {}}})
    reply, _ = client.wait_reply(1)
    ok &= check("initialize textDocumentSync",
                reply.get("result", {}).get("capabilities", {}).get("textDocumentSync"), 1)
    client.send(did_open(main_uri, 1, "".join(MAIN)))
    notification = client.read()
    ok &= check("didOpen published the document",
                notification.get("params", {}).get("uri"), main_uri)
    ok &= check("didOpen published no diagnostic",
                notification.get("params", {}).get("diagnostics"), [])

    #   MAIN[4] == '    return greet("world")\n': the use of the imported name
    column = word(MAIN[4], "greet")
    client.send(hover(2, main_uri, 4, column))
    reply, _ = client.wait_reply(2)
    result = reply.get("result")
    contents = result.get("contents", {}) if result else {}
    ok &= check("hover value", contents.get("value"), GREET_HOVER)
    ok &= check("hover kind", contents.get("kind"), "markdown")

    client.send({"jsonrpc": "2.0", "id": 3, "method": "shutdown"})
    client.wait_reply(3)
    client.send({"jsonrpc": "2.0", "method": "exit"})
    client.process.stdin.close()
    ok &= check("with --path exit code", client.process.wait(timeout=30), 0)
    return ok


def main():
    lython = sys.argv[1]

    root = tempfile.mkdtemp(prefix="lython-lsp-path-")
    processes = []
    ok = False
    try:
        try:
            extra = os.path.join(root, "extra")
            documents = os.path.join(root, "doc")
            os.mkdir(extra)
            os.mkdir(documents)
            with open(os.path.join(extra, "lib.py"), "w") as handle:
                handle.write("".join(LIB))
            with open(os.path.join(documents, "main.py"), "w") as handle:
                handle.write("".join(MAIN))
        except OSError as error:
            print("FAIL the fixture could not be written: %s" % error)
            return 1

        main_uri = uri_of(documents) + "/main.py"
        try:
            # the working directory of the server is the root, which holds neither the document
            # nor the module: the module is reachable only through `--path`
            process = start(lython, None, root)
            processes.append(process)
            ok = without_path(process, main_uri)
            processes.pop()
        except OSError as error:
            print("FAIL the server could not be started: %s" % error)
            return 1
        if ok:
            try:
                process = start(lython, extra, root)
                processes.append(process)
                ok = with_path(process, main_uri)
                processes.pop()
            except OSError as error:
                print("FAIL the server could not be started: %s" % error)
                return 1
    finally:
        for process in processes:
            stop(process)
        shutil.rmtree(root, ignore_errors=True)

    print("lsp import path: %s" % ("ok" if ok else "FAILED"))
    sys.stdout.flush()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())