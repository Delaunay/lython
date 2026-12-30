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

The server runs on the fixture of tests/mcp/proj (tests/CMakeLists.txt passes `--root`), so the
`tools/list` reply holds the tool table and the two `tools/call` replies are the diagnostics of
that fixture: three files, one record each, sorted by (file, line).
"""

import re
import sys

# the tool table of `tools/list`: the name and the schema of the `diagnostics` tool. Every
# property is a JSON schema object (type + description): an MCP client validates `inputSchema`
TOOLS = ('{"tools":[{"name":"diagnostics",'
         '"description":"the diagnostics of one file of the workspace, or of every file of it '
         '(`all`)",'
         '"inputSchema":{"type":"object","properties":{'
         '"file":{"type":"string","description":"the file to analyse, relative to the workspace"},'
         '"all":{"type":"boolean","description":"analyse every .py / .ly file of the workspace"}},'
         '"required":[]}}]}')

# the records of the fixture, in the order the tool sorts them (by file, then by line)
SYNTAX = ('{"code":"E-syntax","severity":"error","message":"SyntaxError: Expected: identifier '
          'token but got \':\'","file":"syntax.py","range":{"lineno":3,"col_offset":11,'
          '"end_lineno":null,"end_col_offset":12},"related":[]}')
MISSING = ('{"code":"E-import-module-not-found","severity":"error","message":"ModuleNotFoundError: '
           'No module named \'nope\'","file":"import.py","range":{"lineno":2,"col_offset":0,'
           '"end_lineno":2,"end_col_offset":11},"related":[]}')
ALL = ('{"diagnostics":[' + MISSING + ',' + SYNTAX + '],'
       '"files":3,"skipped":[],"summary":"2 error(s), 0 warning(s)"}')

# the records of the one file the script asks for
ONE = ('{"diagnostics":[' + SYNTAX + '],'
       '"file":"syntax.py","parsed":false,"summary":"1 error(s), 0 warning(s)"}')

EXPECTED = [
    '{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18","serverInfo":'
    '{"name":"lython","version":"<hash>"},"capabilities":{"tools":{}}}}',
    '{"jsonrpc":"2.0","id":2,"result":' + TOOLS + '}',
    '{"jsonrpc":"2.0","id":3,"result":{}}',
    '{"jsonrpc":"2.0","id":6,"result":{"content":[{"type":"text","text":"2 error(s), 0 '
    'warning(s)"}],"isError":false,"structuredContent":' + ALL + '}}',
    '{"jsonrpc":"2.0","id":8,"result":{"content":[{"type":"text","text":"1 error(s), 0 '
    'warning(s)"}],"isError":false,"structuredContent":' + ONE + '}}',
    '{"jsonrpc":"2.0","id":7,"result":{"content":[{"type":"text","text":"path is outside the '
    'workspace: /etc/passwd"}],"isError":true}}',
    '{"jsonrpc":"2.0","id":9,"error":{"code":-32602,"message":"parameter \'name\' must be a '
    'string"}}',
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