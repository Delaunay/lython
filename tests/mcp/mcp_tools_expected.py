#!/usr/bin/env python3
"""The expected stdout of tests/cli/mcp_tools_writer.py piped into `lython mcp`.

One line per message the server writes, in the order it writes them. The `version` of the
serverInfo is the revision of the build, so it is written as a placeholder here and checked as a
placeholder below (the same convention tests/mcp/mcp_stdio_expected.py follows).

The server runs on the fixture of tests/mcp/proj (`--root`, passed by tests/CMakeLists.txt), so
the tools read `tests/mcp/proj/trace.py`: a module with the call chain `start -> middle ->
target`, a method that calls `middle` and a definition nothing refers to.

The checks are structural, not a copy of the whole document: every reply is parsed, its id and
its `isError` are checked, and the document of each tool is checked for the part that says the
query ran (the definition of `target`, the use of `target` from `middle`, the two callers, the
callee of `start`, the path `start -> middle -> target`, the unused `never_used`). The `file` of
every entry is the absolute path of the fixture, which depends on where the source tree is, so it
is only checked to end with the name of the file.

The two calls that must fail (a `depth` out of the range of the query, an unknown tool) are
`isError` results: the message is the text of the result and there is no `structuredContent`.
"""

import json
import re
import sys

# the absolute path of the fixture: every entry of an answer names the file it was found in
FIXTURE = re.compile(r"/trace\.py$")

# the tools of the server, in the order `tools/list` writes them: the four of the analysis cache
# and the six usage tracing ones
TOOLS = ["outline", "show", "diagnostics", "type_of", "find_definition", "find_references",
         "callers", "callees", "call_paths", "unused"]


def fail(what: str, line: str) -> int:
    print("mcp tools: %s\n  %s" % (what, line))
    return 1


def check(result: dict, line: str) -> int:
    """the checks of one `tools/call` reply, keyed on the id of the request"""
    identifier = result["id"]
    if identifier == 3:
        # find_definition: the definition of `target`, with the signature printed from the def
        definitions = result["structuredContent"]["definitions"]
        if len(definitions) != 1:
            return fail("find_definition answered %d definitions" % len(definitions), line)
        found = definitions[0]
        if found["name"] != "target" or found["kind"] != "function":
            return fail("find_definition answered %s" % json.dumps(found), line)
        if found["signature"] != "def target(a, b = 1)":
            return fail("find_definition answered the signature %r" % found["signature"], line)
        if not FIXTURE.search(found["file"]):
            return fail("find_definition named %r" % found["file"], line)
    elif identifier == 4:
        # find_references: the call of `target` from `middle`, the source line it is on
        uses = result["structuredContent"]["uses"]
        if len(uses) != 1:
            return fail("find_references answered %d uses" % len(uses), line)
        use = uses[0]
        if use["kind"] != "call" or use["enclosing"] != "middle":
            return fail("find_references answered %s" % json.dumps(use), line)
        if use["line"] != "    target(1)":
            return fail("find_references answered the line %r" % use["line"], line)
        if not use["resolved"] or use["target"]["name"] != "target":
            return fail("find_references did not resolve the use", line)
    elif identifier == 5:
        # callers, depth 2: `middle` at depth 1, `start` and `Box.open` at depth 2
        callers = result["structuredContent"]["callers"]
        by_name = {caller["name"]: caller for caller in callers}
        if by_name.get("middle", {}).get("depth") != 1:
            return fail("callers did not answer `middle` at depth 1", line)
        if by_name.get("start", {}).get("depth") != 2:
            return fail("callers did not answer `start` at depth 2", line)
        sites = by_name["middle"]["sites"]
        if len(sites) != 1 or sites[0]["arguments"] != "(1)":
            return fail("callers answered the sites %s" % json.dumps(sites), line)
    elif identifier == 6:
        # callees of `start`: `middle`
        callees = result["structuredContent"]["callees"]
        if [callee["name"] for callee in callees] != ["middle"]:
            return fail("callees answered %s" % json.dumps(callees), line)
    elif identifier == 7:
        # call_paths: the chain `start -> middle -> target`
        paths = result["structuredContent"]["paths"]
        if paths != [["start", "middle", "target"]]:
            return fail("call_paths answered %s" % json.dumps(paths), line)
    elif identifier == 8:
        # unused: `never_used` is the definition nothing refers to, `Box` is never instantiated
        document = result["structuredContent"]
        names = [entry["name"] for entry in document["functions"]]
        if "never_used" not in names:
            return fail("unused did not answer `never_used`: %s" % json.dumps(names), line)
        if "target" in names or "middle" in names:
            return fail("unused answered a definition that is used: %s" % json.dumps(names), line)
        if [entry["name"] for entry in document["classes"]] != ["Box"]:
            return fail("unused answered %s" % json.dumps(document["classes"]), line)
    elif identifier == 9:
        # a `depth` out of the range of the query: an isError result, not a protocol error
        if "structuredContent" in result:
            return fail("the out of range call answered a document", line)
        if result["content"][0]["text"] != "parameter 'depth' must be between 1 and 5":
            return fail("the out of range call answered %r" % result["content"][0]["text"], line)
    elif identifier == 10:
        # an unknown tool: an isError result (the method `tools/call` exists, the tool does not)
        if "structuredContent" in result:
            return fail("the unknown tool answered a document", line)
        if result["content"][0]["text"] != "unknown tool: no_such_tool":
            return fail("the unknown tool answered %r" % result["content"][0]["text"], line)
    return 0


def main() -> int:
    # the replies come on stdin: a run of the checker by hand reads the file it is given
    stream = open(sys.argv[1], encoding="utf-8") if len(sys.argv) > 1 else sys.stdin
    got = [line for line in stream.read().split("\n") if line]
    if len(got) != 10:
        print("mcp tools: %d replies, 10 expected" % len(got))
        for line in got:
            print("  got: %s" % line)
        return 1

    # id 1: the handshake, the version the client asked for echoed back and the capabilities
    handshake = json.loads(got[0])
    if handshake.get("id") != 1:
        return fail("the first reply is not the initialize one", got[0])
    result = handshake["result"]
    if result.get("protocolVersion") != "2025-06-18":
        return fail("the server answered the protocol %r" % result.get("protocolVersion"), got[0])
    info = result.get("serverInfo", {})
    if info.get("name") != "lython" or not re.match(r"^[0-9a-f]{7,40}$", info.get("version", "")):
        return fail("the serverInfo is %s" % json.dumps(info), got[0])
    if result.get("capabilities", {}).get("tools") != {"listChanged": False}:
        return fail("the tools capability is %s" % json.dumps(result.get("capabilities")), got[0])

    # id 2: the table of the tools, each with the JSON schema of its parameters
    listing = json.loads(got[1])
    if listing.get("id") != 2:
        return fail("the second reply is not the tools/list one", got[1])
    tools = listing["result"]["tools"]
    if [tool["name"] for tool in tools] != TOOLS:
        return fail("tools/list answered %s" % json.dumps([t["name"] for t in tools]), got[1])
    for tool in tools:
        schema = tool.get("inputSchema", {})
        if schema.get("type") != "object" or "properties" not in schema or "required" not in schema:
            return fail("the schema of %s is %s" % (tool["name"], json.dumps(schema)), got[1])
        if not tool.get("description"):
            return fail("the tool %s has no description" % tool["name"], got[1])

    # the calls: every reply is a result (never an error object) and its document is checked
    for index, line in enumerate(got[2:], start=3):
        message = json.loads(line)
        if "error" in message:
            return fail("the call answered an error object", line)
        if message.get("id") != index:
            return fail("the reply of id %d has the id %r" % (index, message.get("id")), line)
        result = message["result"]
        # the checks of the document are keyed on the id of the request
        result["id"] = message["id"]
        if result.get("isError") not in (True, False):
            return fail("the reply has no isError", line)
        if result.get("isError") is False and "structuredContent" not in result:
            return fail("the reply of a call that answered has no document", line)
        code = check(result, line)
        if code:
            return code
    return 0


if __name__ == "__main__":
    sys.exit(main())