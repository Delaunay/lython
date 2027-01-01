# the MCP server on stdio: a fixed request script piped into the real binary. The script holds one
# line of every case the transport answers:
#   id 1  initialize: the protocolVersion the client asked for, the serverInfo of lython and its
#          capabilities
#   (no id) notifications/initialized: a notification, answered with nothing
#   id 2  tools/list: the table of the tools of the server (outline, show, diagnostics)
#   id 3  ping: an empty object (the LSP ping of the base protocol answers null)
#   id 6  tools/call diagnostics over the fixture of tests/mcp/proj: the records of the whole
#          workspace, sorted by (file, line)
#   id 10 tools/call outline over the package module of the fixture: its classes, its methods, its
#          functions and its variables, with their qualified names and their signatures
#   id 11 tools/call show over one symbol of that module, asked for under its qualified name
#   id 12 tools/call type_of over the name at a position of that module (the name of a call, a use
#          so it has no qualified name), over one of its symbols, over the name passed to that call
#          (a local, no qualified name either) and over a position outside every name (an isError
#          result)
#   id 16 tools/call ast over the clean file of the fixture: the AST of it as the JSON document of
#          src/ast_json.h (one object per node: its stable id, its kind, its range, the type sema
#          gave it, its fields)
#   id 17 tools/call ast over the file that does not parse: an isError result, no document
#   id 7  tools/call diagnostics over a path outside the workspace: an isError result, not a
#          protocol error
#   id 9  tools/call without a name: a -32602 (the call is not a call of a tool)
#   'not json' a line that is not JSON: a -32700 with an id of null
#   a line over the 16 MiB cap: one -32600 with an id of null; the server drops the line and stays
#          up, so the lines behind it are answered as well
#   id 4  an unknown method: a -32601
#   id null a request with an id of null: answered, with an id of null
#   id 5  a message whose method is not a string: not a message of the protocol, no reply
# The script ends with a request, so the server only ends (status 0) when the input is closed.
printf '%s\n' \
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}' \
  '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
  '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' \
  '{"jsonrpc":"2.0","id":3,"method":"ping"}' \
  '{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"diagnostics","arguments":{"all":true}}}' \
  '{"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"diagnostics","arguments":{"file":"syntax.py"}}}' \
  '{"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"outline","arguments":{"file":"pkg/mod.py"}}}' \
  '{"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"show","arguments":{"symbol":"pkg.mod.C.m"}}}' \
  '{"jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"type_of","arguments":{"file":"pkg/mod.py","line":26,"col":4}}}' \
  '{"jsonrpc":"2.0","id":13,"method":"tools/call","params":{"name":"type_of","arguments":{"symbol":"pkg.mod.C.x"}}}' \
  '{"jsonrpc":"2.0","id":15,"method":"tools/call","params":{"name":"type_of","arguments":{"file":"pkg/mod.py","line":26,"col":8}}}' \
  '{"jsonrpc":"2.0","id":14,"method":"tools/call","params":{"name":"type_of","arguments":{"file":"pkg/mod.py","line":1,"col":0}}}' \
  '{"jsonrpc":"2.0","id":16,"method":"tools/call","params":{"name":"ast","arguments":{"file":"clean.py"}}}' \
  '{"jsonrpc":"2.0","id":17,"method":"tools/call","params":{"name":"ast","arguments":{"file":"syntax.py"}}}' \
  '{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"diagnostics","arguments":{"file":"/etc/passwd"}}}' \
  '{"jsonrpc":"2.0","id":9,"method":"tools/call","params":{}}' \
  'not json' \
  "$(head -c 17000000 /dev/zero | tr '\0' '.')" \
  '{"jsonrpc":"2.0","id":4,"method":"nope"}' \
  '{"jsonrpc":"2.0","id":null,"method":"ping"}' \
  '{"jsonrpc":"2.0","id":5,"method":5}'