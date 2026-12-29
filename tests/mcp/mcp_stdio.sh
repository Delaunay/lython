# the MCP server on stdio: a fixed request script piped into the real binary, the framed answers
# of initialize / tools/list / ping, the errors of a malformed line, of an over long line and of
# an unknown method, and a notification that is answered with nothing. The last line is a request,
# so the server only ends (status 0) when the input is closed.
printf '%s\n' \
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}' \
  '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
  '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' \
  '{"jsonrpc":"2.0","id":3,"method":"ping"}' \
  'not json' \
  "$(printf '.%.0s' $(seq 1 17000000))" \
  '{"jsonrpc":"2.0","id":4,"method":"nope"}' \
  '{"jsonrpc":"2.0","id":null,"method":"ping"}' \
  '{"jsonrpc":"2.0","id":5,"method":5}'
