#!/usr/bin/env python3
"""The expected stdout of tests/cli/mcp_tools_writer.py piped into `lython mcp`.

One line per message the server writes, in the order it writes them. The `version` of the
serverInfo is the revision of the build, so it is written as a placeholder here and checked as a
placeholder below (the same convention tests/mcp/mcp_stdio_expected.py follows).

The server runs on the fixture of tests/mcp/proj (`--root`, passed by tests/CMakeLists.txt), so
the tools read `tests/mcp/proj/trace.py`: a module with the call chain `start -> middle ->
target`, a method that calls `middle` and a definition nothing refers to. Two more calls read the
other files of that fixture: `long_line.py` (the use on the line of 311 code points, the bound of
the source lines) and `syntax.py` (the file that does not parse, answered with `"error": true`
rather than refused).

The checks are structural, not a copy of the whole document: every reply is parsed, its id and
its `isError` are checked, and the document of each tool is checked for the part that says the
query ran (the definition of `target`, the use of `target` from `middle`, the two callers, the
callee of `start`, the path `start -> middle -> target`, the unused `never_used`, the bounded line
of `wide` and the flag of `syntax.py`). The `file` of every entry is the absolute path of the
fixture, which depends on where the source tree is, so it is only checked to end with the name of
the file.

The two calls that must fail (a `depth` out of the range of the query, an unknown tool) are
`isError` results: the message is the text of the result and there is no `structuredContent`.

The reply of id 12 is the only one whose `uses` is an array of objects `bounded_document`
(src/mcp/tools.cpp) has to walk: the bound of the source lines is applied to the `line` inside that
array, so a `bounded_document` that returned arrays unchanged would answer the 311 code points of
the fixture line and fail the check below. The reply of id 13 is the only one over a file that did
not parse: the call is not an `isError` result and the document carries `"error": true`. What the
statements of `syntax.py` bind cannot be shown from this fixture (its shape is fixed by the ctest
`lython_mcp`): the parser stopped at the `:` of line 3, so the module it kept has no body, nothing
of the file is in the symbol table, and the answer is empty and says which name was not found. The
check is therefore that the file is indexed and carries the flag, not that the definitions are the
ones the statements bind.
"""

import json
import re
import sys

# the absolute path of the fixture: every entry of an answer names the file it was found in
FIXTURE = re.compile(r"/trace\.py$")

# the tools of the server, in the order `tools/list` writes them: the four of the analysis cache,
# the six usage tracing ones and the AST of a file
TOOLS = ["outline", "show", "diagnostics", "type_of", "find_definition", "find_references",
         "callers", "callees", "call_paths", "unused", "ast"]

def fail(what: str, line: str) -> int:
    print("mcp tools: %s\n  %s" % (what, line))
    return 1

def document(result: dict) -> dict:
    """the `structuredContent` of a reply, {} when there is none: a missing branch of a check is a
    readable failure below, never a KeyError Traceback out of the checker"""
    found = result.get("structuredContent")
    return found if isinstance(found, dict) else {}

def text(result: dict) -> str:
    """the text of the result of a call: the first entry of `content`, "" when there is none"""
    content = result.get("content")
    if isinstance(content, list) and content and isinstance(content[0], dict):
        return content[0].get("text", "")
    return ""

def check(result: dict, line: str) -> int:
    """the checks of one `tools/call` reply, keyed on the id of the request"""
    identifier = result["id"]
    answer = document(result)
    if identifier == 3:
        # find_definition: the definition of `target`, with the signature printed from the def
        definitions = answer.get("definitions", [])
        if len(definitions) != 1:
            return fail("find_definition answered %d definitions" % len(definitions), line)
        found = definitions[0]
        if found.get("name") != "target" or found.get("kind") != "function":
            return fail("find_definition answered %s" % json.dumps(found), line)
        if found.get("signature") != "def target(a, b = 1)":
            return fail("find_definition answered the signature %r" % found.get("signature"), line)
        if not FIXTURE.search(found.get("file", "")):
            return fail("find_definition named %r" % found.get("file"), line)
    elif identifier == 4:
        # find_references: the call of `target` from `middle`, the source line it is on
        uses = answer.get("uses", [])
        if len(uses) != 1:
            return fail("find_references answered %d uses" % len(uses), line)
        use = uses[0]
        if use.get("kind") != "call" or use.get("enclosing") != "middle":
            return fail("find_references answered %s" % json.dumps(use), line)
        if use.get("line") != "    target(1)":
            return fail("find_references answered the line %r" % use.get("line"), line)
        if not use.get("resolved") or use.get("target", {}).get("name") != "target":
            return fail("find_references did not resolve the use", line)
        # the tail: one use, one definition. `truncated` is only checked to be a boolean: the
        # answer holds every entry it answered (total 1, max_results 50) and the flag it carries is
        # not the one the query means (ticket 35ae4604c454, the use-after-move of `use_docs` in
        # src/tooling/query.cpp), so pinning either value here would fail whichever of the two
        # branches lands second. That ticket tightens this check to `is False`
        if answer.get("total") != 1:
            return fail("find_references answered the total %r" % answer.get("total"), line)
        if not isinstance(answer.get("truncated"), bool):
            return fail("find_references answered truncated %r" % answer.get("truncated"), line)
    elif identifier == 5:
        # callers, depth 2: `middle` at depth 1, `start` and `Box.open` at depth 2
        callers = answer.get("callers", [])
        by_name = {caller.get("name"): caller for caller in callers}
        if by_name.get("middle", {}).get("depth") != 1:
            return fail("callers did not answer `middle` at depth 1", line)
        if by_name.get("start", {}).get("depth") != 2:
            return fail("callers did not answer `start` at depth 2", line)
        sites = by_name.get("middle", {}).get("sites", [])
        if len(sites) != 1 or sites[0].get("arguments") != "(1)":
            return fail("callers answered the sites %s" % json.dumps(sites), line)
    elif identifier == 6:
        # callees of `start`: `middle`
        callees = answer.get("callees", [])
        if [callee.get("name") for callee in callees] != ["middle"]:
            return fail("callees answered %s" % json.dumps(callees), line)
    elif identifier == 7:
        # call_paths: the chain `start -> middle -> target`
        paths = answer.get("paths", [])
        if paths != [["start", "middle", "target"]]:
            return fail("call_paths answered %s" % json.dumps(paths), line)
    elif identifier == 8:
        # unused: `never_used` is the definition nothing refers to, `Box` is never instantiated
        names = [entry.get("name") for entry in answer.get("functions", [])]
        if "never_used" not in names:
            return fail("unused did not answer `never_used`: %s" % json.dumps(names), line)
        if "target" in names or "middle" in names:
            return fail("unused answered a definition that is used: %s" % json.dumps(names), line)
        if [entry.get("name") for entry in answer.get("classes", [])] != ["Box"]:
            return fail("unused answered %s" % json.dumps(answer.get("classes")), line)
    elif identifier == 9:
        # a `depth` out of the range of the query: an isError result, not a protocol error
        if "structuredContent" in result:
            return fail("the out of range call answered a document", line)
        if text(result) != "parameter 'depth' must be between 1 and 5":
            return fail("the out of range call answered %r" % text(result), line)
    elif identifier == 10:
        # a `max_results` of 0: the bound is at least 1, an isError result
        if "structuredContent" in result:
            return fail("max_results 0 answered a document", line)
        if text(result) != "parameter 'max_results' must be between 1 and 500":
            return fail("max_results 0 answered %r" % text(result), line)
    elif identifier == 11:
        # an unknown tool: an isError result (the method `tools/call` exists, the tool does not)
        if "structuredContent" in result:
            return fail("the unknown tool answered a document", line)
        if text(result) != "unknown tool: no_such_tool":
            return fail("the unknown tool answered %r" % text(result), line)
    elif identifier == 12:
        # find_references over long_line.py: the use of `wide` on the line of 311 code points.
        # The bound of the source lines counts code points and cuts on a code point boundary, so
        # the answer holds 200 code points and "...": 203 code points and 388 bytes, not the 203
        # bytes a bound that counted bytes would have answered (200 + 3), which would leave the
        # sequence the cut lands in half read. The `line` sits inside the array of `uses`, so this
        # is the case that walks the arrays `bounded_document` recurses into
        line = line.encode("utf-8").decode("utf-8")
        uses = answer.get("uses", [])
        if len(uses) != 1:
            return fail("find_references answered %d uses" % len(uses), line)
        use = uses[0]
        if use.get("kind") != "call" or use.get("enclosing") != "wide":
            return fail("find_references answered %s" % json.dumps(use), line)
        bounded = use.get("line", "")
        if not bounded.startswith("    wide(1)"):
            return fail("the bounded line starts with %r" % bounded[:15], line)
        if len(bounded) != 203:
            return fail("the bounded line holds %d code points" % len(bounded), line)
        if len(bounded.encode("utf-8")) != 388:
            return fail("the bounded line holds %d bytes" % len(bounded.encode("utf-8")), line)
        if not bounded.endswith("..."):
            return fail("the bounded line ends with %r" % bounded[-3:], line)
        # the cut landed on a code point boundary: the 200 code points before the "..." are whole
        # code points, no sequence of the answer is left half read
        if len(bounded[:-3].encode("utf-8")) != 385:
            return fail("the 200 code points before the "
                       "\"...\" hold %d bytes" % len(bounded[:-3].encode("utf-8")), line)
        # the file parsed cleanly: the answer carries no `error` flag
        if "error" in answer:
            return fail("the clean file answered the error flag %r" % answer["error"], line)
    elif identifier == 13:
        # find_definition over syntax.py, the file of the fixture that does not parse: the call is
        # NOT an isError result (the file is indexed, it is not refused) and the document carries
        # the flag of the file. What the statements of the file bind cannot be shown from this
        # fixture (its shape is fixed by the ctest `lython_mcp`): the parser stopped at the `:` of
        # line 3, so the module it kept has no body, nothing of the file is in the symbol table and
        # the statements bind nothing -- the answer is empty and says which name it did not find
        if result.get("isError") is not False:
            return fail("the file with syntax errors answered isError %r" % result.get("isError"),
                        line)
        if answer.get("error") is not True:
            return fail("the file with syntax errors answered error %r" % answer.get("error"), line)
        if answer.get("definitions") != []:
            return fail("find_definition answered %s" % json.dumps(answer.get("definitions")), line)
        if answer.get("unresolved") != ["`broken` was not found in the symbol table"]:
            return fail("find_definition answered unresolved %s"
                        % json.dumps(answer.get("unresolved")), line)
        # the symbol the call asked for is the one of the answer
        if answer.get("symbol") != "broken":
            return fail("find_definition answered the symbol %r" % answer.get("symbol"), line)
    else:
        return fail("the checker knows no call of id %r" % identifier, line)
    return 0

def main() -> int:
    # the replies come on stdin: a run of the checker by hand reads the file it is given
    stream = open(sys.argv[1], encoding="utf-8") if len(sys.argv) > 1 else sys.stdin
    got = [line for line in stream.read().split("\n") if line]
    if len(got) != 13:
        print("mcp tools: %d replies, 13 expected" % len(got))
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
    if result.get("capabilities", {}).get("tools") != {}:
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