"""The LSP `ping` message of the ctest `lython_lsp_split`, written two bytes at a time.

The server must answer the message that arrived instead of waiting for a whole buffer or for the
end of the stream: a client that waits for the reply of its request before closing its side of the
pipe would then wait for the server, and the server for it.
"""

import sys
import time

# `Content-Length: 40\r\n\r\n{"jsonrpc":"2.0","method":"ping","id":1}`: 40 bytes of body. Bytes, written
# on the binary stream: the text stream of Windows would write each \n as \r\n (\r\r\n here)
MESSAGE = b'Content-Length: 40\r\n\r\n{"jsonrpc":"2.0","method":"ping","id":1}'


def main() -> int:
    out = sys.stdout.buffer
    for i in range(0, len(MESSAGE), 2):
        out.write(MESSAGE[i:i + 2])
        out.flush()
        time.sleep(0.05)
    # the client closes its side: the server ends the session on the read that returns nothing
    return 0


if __name__ == "__main__":
    sys.exit(main())