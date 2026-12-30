#!/usr/bin/env python3
"""The expected stdout of tests/mcp/mcp_stdio.sh piped into `lython mcp`.

One line per message the server writes, in the order it writes them. The `version` of the
serverInfo is the revision of the build, so it is written as a placeholder here and checked as a
placeholder in tests/CMakeLists.txt (the `lython_mcp` ctest).

The script of mcp_stdio.sh holds one line of every case: initialize (its protocolVersion echoed),
a notification (no reply), tools/list, ping, a line that is not JSON (-32700, id null), a line over
the 16 MiB cap (one -32600, id null: the server drops the line and stays up), an unknown method
(-32601), a request with an id of null (answered with an id of null) and a message whose method is
not a string (not a message of the protocol: no reply).

`ping` answers an empty object, not null: a mutant that answers null is caught by the line below.
"""

import re
import sys

EXPECTED = [
    '{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18","serverInfo":'
    '{"name":"lython","version":"<hash>"},"capabilities":{"tools":{}}}}',
    '{"jsonrpc":"2.0","id":2,"result":{"tools":[]}}',
    '{"jsonrpc":"2.0","id":3,"result":{}}',
    '{"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"Expecting value"}}',
    '{"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"Request too large"}}',
    '{"jsonrpc":"2.0","id":4,"error":{"code":-32601,"message":"Method not found: nope"}}',
    '{"jsonrpc":"2.0","id":null,"result":{}}',
]

# the revision of the build: the hash of the commit, checked as a placeholder here
# the pattern is built from the expected reply, so the escaping of the braces and of the dots is
# the one `re` asks for and the hash of the revision is the only free part of it
VERSION = re.compile(
    '^'
    + re.escape('{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18",'
                '"serverInfo":{"name":"lython","version":"')
    + '[0-9a-f]{7,40}'
    + re.escape('"},"capabilities":{"tools":{}}}}')
    + '$')


def main() -> int:
    got = [line for line in sys.stdin.read().split("\n") if line]
    if len(got) != len(EXPECTED):
        print("mcp: %d replies, %d expected" % (len(got), len(EXPECTED)))
        for line in got:
            print("  got: %s" % line)
        return 1
    for want, have in zip(EXPECTED, got):
        if want.startswith('{"jsonrpc":"2.0","id":1,'):
            if not VERSION.match(have):
                print("mcp: the initialize reply is not the one expected:\n  %s" % have)
                return 1
            continue
        if have != want:
            print("mcp: a reply differs\n  want: %s\n  got:  %s" % (want, have))
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())