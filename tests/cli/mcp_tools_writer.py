#!/usr/bin/env python3
"""The MCP requests of the ctest `lython_mcp_tools`, fed to `lython mcp` one line at a time.

The server runs on `tests/mcp/proj` (`--root`), so the fixture of the usage tracing tools is
`tests/mcp/proj/trace.py`. The script feeds:

  id 1  initialize: the protocolVersion the client asked for and the capabilities of the server
        (its `tools` capability is the one the client reads before it calls `tools/list`)
  id 2  tools/list: the table of the tools of the server, the six usage tracing ones last
  id 3  tools/call find_definition on the fixture: the definition of `target`
  id 4  tools/call find_references on the fixture: the call of `target` from `middle`, with the
        source line it is on
  id 5  tools/call callers on the fixture, depth 2: `middle` and, one level up, `start`
  id 6  tools/call callees on the fixture: what `start` calls
  id 7  tools/call call_paths on the fixture: the chain `start -> middle -> target`
  id 8  tools/call unused on the fixture: the definitions nothing refers to
  id 9  tools/call with a `depth` out of the range of the query: an isError result, not a protocol
        error (the query bounds `depth` to 1..5)
  id 10 tools/call with a `max_results` of 0: an isError result (the bound is at least 1)
  id 11 tools/call of an unknown tool: an isError result (the method exists, the tool does not)

The paths outside the workspace are not asked for here: `diagnostics` already answers them (the
ctest `lython_mcp`), and the confinement of a path is the one of `Workspace::file`, which the
usage tracing tools go through before they read anything.

The replies are checked by the ctest with PASS_REGULAR_EXPRESSION (the convention of the CLI
tests): the reply of `find_references` carries the use of the fixture, no `[E]` and no
`Traceback` reaches stdout.

The script ends with a request, so the server only ends (status 0) when its side of the pipe is
closed.
"""

import sys

MESSAGES = [
    '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}',
    '{"jsonrpc":"2.0","id":2,"method":"tools/list"}',
    '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"find_definition",'
    '"arguments":{"file":"trace.py","symbol":"target"}}}',
    '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"find_references",'
    '"arguments":{"file":"trace.py","symbol":"target","kind":"call"}}}',
    '{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"callers",'
    '"arguments":{"file":"trace.py","function":"target","depth":2}}}',
    '{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"callees",'
    '"arguments":{"file":"trace.py","function":"start"}}}',
    '{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"call_paths",'
    '"arguments":{"file":"trace.py","from":"start","to":"target"}}}',
    '{"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"unused",'
    '"arguments":{"file":"trace.py"}}}',
    '{"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"callers",'
    '"arguments":{"file":"trace.py","function":"target","depth":9}}}',
    '{"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"find_definition",'
    '"arguments":{"file":"trace.py","symbol":"target","max_results":0}}}',
    '{"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"no_such_tool",'
    '"arguments":{}}}',
]


def main() -> int:
    out = sys.stdout
    for message in MESSAGES:
        out.write(message + "\n")
        out.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())