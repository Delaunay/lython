# the MCP server on stdio: a fixed request script piped into the real binary, the framed answers
# of initialize / tools/list / ping, the errors of a malformed line, of a line over the 16 MiB cap
# (an InvalidRequest, the server stays up and the lines after it are answered) and of an unknown
# method, an id of null (a request, answered) and a notification (answered with nothing). The
# script ends with a request, so the server only ends (status 0) when the input is closed.
printf '%s\n' \
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}' \
  '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
  '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' \
  '{"jsonrpc":"2.0","id":3,"method":"ping"}' \
  'not json' \
  "$(head -c 17000000 /dev/zero | tr '\0' '.')" \
  '{"jsonrpc":"2.0","id":4,"method":"nope"}' \
  '{"jsonrpc":"2.0","id":null,"method":"ping"}' \
  '{"jsonrpc":"2.0","id":5,"method":5}'