#!/usr/bin/env python3
"""The expected stdout of tests/mcp/mcp_stdio.sh piped into `lython mcp`.

One line per message the server writes, in the order it writes them. The `version` of the
serverInfo is the revision of the build, so it is written as a placeholder here and checked as a
placeholder in tests/CMakeLists.txt (the `lython_mcp` ctest).

The script of mcp_stdio.sh holds one line of every case: initialize (its protocolVersion echoed),
a notification (no reply), tools/list, ping, a line that is not JSON (-32700, id null), a line over
the 16 MiB cap (one -32600, id null: the server drops the line and stays up), an unknown method
(-32601), a request with an id of null (answered with an id of null) and a message whose method is
not a string (not a message of the protocol: no reply), plus one `outline` and one `show` call over
the package module of the fixture.

`ping` answers an empty object, not null: a mutant that answers null is caught by the line below.

The server runs on the fixture of tests/mcp/proj (tests/CMakeLists.txt passes `--root`), so the
`tools/list` reply holds the tool table, the `tools/call` replies of `diagnostics` are the records
of that fixture (five files, two records, sorted by (file, line)) and the ones of `outline` and of
`show` are the API of its package module.
"""

import re
import sys

# the tool table of `tools/list`: the name and the schema of `outline` and of `show`, then the one
# of `diagnostics`. Every property is a JSON schema object (type + description): an MCP client
# validates `inputSchema`
OUTLINE_TOOL = ('{"tools":[{"name":"outline",'
                '"description":"the classes, the functions, the methods and the variables one '
                'file of the workspace defines, with their qualified names, their locations and '
                'their signatures",'
                '"inputSchema":{"type":"object","properties":{"file":{"type":"string",'
                '"description":"the file to outline, relative to the workspace"}},'
                '"required":["file"]}}')
SHOW_TOOL = (',{"name":"show","description":"the source of one symbol of the workspace, the '
             'lines of its definition",'
             '"inputSchema":{"type":"object","properties":{"symbol":{"type":"string",'
             '"description":"the qualified name of the symbol to show (a bare `C.m` or `mod.C.m` '
             'matches the same symbol as `pkg.mod.C.m`)"}},'
             '"required":["symbol"]}}')

# the tool table of `tools/list`: the name and the schema of the `diagnostics` tool
DIAGNOSTICS_TOOL = (',{"name":"diagnostics",'
                    '"description":"the diagnostics of one file of the workspace, or of every file '
                    'of it (`all`)",'
                    '"inputSchema":{"type":"object","properties":{'
                    '"file":{"type":"string","description":"the file to analyse, relative to '
                    'the workspace"},'
                    '"all":{"type":"boolean","description":"analyse every .py / .ly file of the '
                    'workspace"}},'
                    '"required":[]}}')

# the tool table of `tools/list`: the name and the schema of the `type_of` tool. Every parameter is
# optional: a call gives either a position (`file`, `line`, `col`) or a `symbol`
TYPE_OF_TOOL = (',{"name":"type_of",'
                '"description":"the type of one name: the name at a position of a file, or the '
                'type of one of its symbols",'
                '"inputSchema":{"type":"object","properties":{'
                '"file":{"type":"string","description":"the file the name is read from, '
                'relative to the workspace"},'
                '"line":{"type":"integer","description":"the 1-based line of the name"},'
                '"col":{"type":"integer","description":"the 0-based column of the name"},'
                '"symbol":{"type":"string","description":"the qualified name of the symbol '
                'whose type is asked for"}},'
                '"required":[]}}')

# the tool table of `tools/list`: the six usage tracing tools, in the order the server registers
# them. Every one takes the file to trace and the bound of the answer (`max_results`, 50 by
# default, at most 500); `callers` and `callees` take the `depth` of the call graph (1 to 5)
FIND_DEFINITION_TOOL = (',{"name":"find_definition",'
                        '"description":"where a name is defined, or the definition of the name '
                        'at a position of a file",'
                        '"inputSchema":{"type":"object","properties":{'
                        '"file":{"type":"string","description":"the file to trace, relative '
                        'to the workspace"},'
                        '"symbol":{"type":"string","description":"the name to look up: a bare '
                        'name, a method (`C.m`) or the name of an imported module (`mod.k`)"},'
                        '"line":{"type":"integer","description":"the 1-based line of a '
                        'position"},'
                        '"col":{"type":"integer","description":"the 0-based column of a '
                        'position"},'
                        '"max_results":{"type":"integer","description":"the most entries the '
                        'answer holds (default 50, at most 500)"}},'
                        '"required":["file"]}}')
FIND_REFERENCES_TOOL = (',{"name":"find_references",'
                        '"description":"every use of a name in the file and in the modules it '
                        'imports, with the scope each one is in and the line it is on",'
                        '"inputSchema":{"type":"object","properties":{'
                        '"file":{"type":"string","description":"the file to trace, relative '
                        'to the workspace"},'
                        '"symbol":{"type":"string","description":"the name whose uses are '
                        'asked for"},'
                        '"kind":{"type":"string","description":"the kind of the uses: `read`, '
                        '`write`, `call`, `import` or `all` (the default)"},'
                        '"max_results":{"type":"integer","description":"the most entries the '
                        'answer holds (default 50, at most 500)"}},'
                        '"required":["file","symbol"]}}')
CALLERS_TOOL = (',{"name":"callers",'
                '"description":"the functions that call one function, with the arguments of each '
                'call site as written",'
                '"inputSchema":{"type":"object","properties":{'
                '"file":{"type":"string","description":"the file to trace, relative to the '
                'workspace"},'
                '"function":{"type":"string","description":"the function whose callers are '
                'asked for"},'
                '"depth":{"type":"integer","description":"how far the call graph is walked (1 '
                'to 5, the default is 1)"},'
                '"max_results":{"type":"integer","description":"the most entries the answer '
                'holds (default 50, at most 500)"}},'
                '"required":["file","function"]}}')
CALLEES_TOOL = (',{"name":"callees",'
                '"description":"the functions one function calls, each resolved to its definition '
                'when the index knows it",'
                '"inputSchema":{"type":"object","properties":{'
                '"file":{"type":"string","description":"the file to trace, relative to the '
                'workspace"},'
                '"function":{"type":"string","description":"the function whose callees are '
                'asked for"},'
                '"depth":{"type":"integer","description":"how far the call graph is walked (1 '
                'to 5, the default is 1)"},'
                '"max_results":{"type":"integer","description":"the most entries the answer '
                'holds (default 50, at most 500)"}},'
                '"required":["file","function"]}}')
CALL_PATHS_TOOL = (',{"name":"call_paths",'
                   '"description":"the call chains that reach one function from another one, or '
                   'from the top level of the file",'
                   '"inputSchema":{"type":"object","properties":{'
                   '"file":{"type":"string","description":"the file to trace, relative to the '
                   'workspace"},'
                   '"from":{"type":"string","description":"the entry point: a function name, '
                   'or `<module>` for the top level of the file"},'
                   '"to":{"type":"string","description":"the function the paths reach"},'
                   '"max_results":{"type":"integer","description":"the most entries the answer '
                   'holds (default 50, at most 500)"}},'
                   '"required":["file","from","to"]}}')
UNUSED_TOOL = (',{"name":"unused",'
               '"description":"the definitions of a module nothing refers to: the names of '
               '`__all__`, the dunder methods and the names a decorator or a base class refers to '
               'are left out",'
               '"inputSchema":{"type":"object","properties":{'
               '"file":{"type":"string","description":"the file to trace, relative to the '
               'workspace"},'
               '"scope":{"type":"string","description":"the module whose definitions are '
               'checked (an empty `scope`, the default, is the file itself)"},'
               '"max_results":{"type":"integer","description":"the most entries the answer '
               'holds (default 50, at most 500)"}},'
               '"required":["file"]}}]}')

# the records of the fixture, in the order the tool sorts them (by file, then by line)
SYNTAX = ('{"code":"E-syntax","severity":"error","message":"SyntaxError: Expected: identifier '
          'token but got \':\'","file":"syntax.py","range":{"lineno":3,"col_offset":11,'
          '"end_lineno":null,"end_col_offset":12},"related":[]}')
MISSING = ('{"code":"E-import-module-not-found","severity":"error","message":"ModuleNotFoundError: '
           'No module named \'nope\'","file":"import.py","range":{"lineno":2,"col_offset":0,'
           '"end_lineno":2,"end_col_offset":11},"related":[]}')
# the files of the fixture: clean.py, import.py, syntax.py, pkg/mod.py and trace.py (the fixture
# of the usage tracing tools, tests/mcp/proj/trace.py)
ALL = ('{"diagnostics":[' + MISSING + ',' + SYNTAX + '],'
       '"files":5,"skipped":[],"summary":"2 error(s), 0 warning(s)"}')

# the API of tests/mcp/proj/pkg/mod.py, as `outline` writes it: the classes (the nested one
# qualified through its own), the functions, the methods (with the signature built out of the
# `Arguments`) and the variables, every one with its qualified name and its locations
OUTLINE = ('{"classes":[{"name":"C","qualified_name":"pkg.mod.C","lineno":4,'
           '"end_lineno":12,"col_offset":0,"signature":"C()","type":"Type"},'
           '{"name":"Inner","qualified_name":"pkg.mod.C.Inner","lineno":10,'
           '"end_lineno":12,"col_offset":4,"signature":"Inner()","type":"Type"}],'
           '"file":"pkg/mod.py","functions":[{"name":"top","qualified_name":"pkg.mod.top",'
           '"lineno":15,"end_lineno":16,"col_offset":0,"signature":"(z)",'
           '"type":"(None) -> None"},{"name":"use","qualified_name":"pkg.mod.use",'
           '"lineno":19,"end_lineno":27,"col_offset":0,"signature":"()",'
           '"type":"() -> i32"},{"name":"posonly","qualified_name":"pkg.mod.posonly",'
           '"lineno":32,"end_lineno":33,"col_offset":0,"signature":"(a, /, b)",'
           '"type":"(None, None) -> None"},{"name":"only","qualified_name":"pkg.mod.only",'
           '"lineno":36,"end_lineno":37,"col_offset":0,"signature":"(a, /)",'
           '"type":"(None) -> None"},{"name":"kwonly","qualified_name":"pkg.mod.kwonly",'
           '"lineno":40,"end_lineno":41,"col_offset":0,"signature":"(*, b)",'
           '"type":"(None) -> None"},{"name":"both","qualified_name":"pkg.mod.both",'
           '"lineno":44,"end_lineno":45,"col_offset":0,"signature":"(a, /, *, b)",'
           '"type":"(None, None) -> None"}],'
           '"methods":[{"name":"m","qualified_name":"pkg.mod.C.m","lineno":7,'
           '"end_lineno":8,"col_offset":4,'
           '"signature":"(self, a: int = 2, *args, b, **kw) -> str",'
           '"type":"(C, int, None) -> str"},'
           '{"name":"im","qualified_name":"pkg.mod.C.Inner.im","lineno":11,'
           '"end_lineno":12,"col_offset":8,"signature":"(self)",'
           '"type":"(Inner) -> None"}],'
           '"module":"pkg.mod","variables":[{"name":"x","qualified_name":"pkg.mod.C.x",'
           '"lineno":5,"end_lineno":5,"col_offset":4,"signature":"","type":"i32"},'
           '{"name":"VALUE","qualified_name":"pkg.mod.VALUE","lineno":48,'
           '"end_lineno":48,"col_offset":0,"signature":"","type":"i32"}]}')

# the source of one symbol, the lines `lineno..end_lineno` of its file sliced out of the buffer
SHOW = ('{"end_lineno":8,"file":"pkg/mod.py","lineno":7,'
        '"qualified_name":"pkg.mod.C.m","source":"    def m(self, a: int = 2, *args, b, '
        '**kw) -> str:\\n        return \\"m\\""}')

# the records of the one file the script asks for
ONE = ('{"diagnostics":[' + SYNTAX + '],'
       '"file":"syntax.py","parsed":false,"summary":"1 error(s), 0 warning(s)"}')

# the type of one name, as `type_of` writes it: the name of the call at line 26 col 4 (`top(v)`, a
# use of the function the module defines, so it has no qualified name), the type of one symbol of
# the module, the name passed to that call (`v`, a local of the function: its type is the type of
# the parameter it is passed to, and it has no qualified name either), and the isError result of a
# position outside every name
TYPE_OF_POSITION = ('{"type":"(None) -> None","qualified_name":"","file":"pkg/mod.py",'
                    '"lineno":26,"col":4,"symbol":"top"}')
TYPE_OF_SYMBOL = ('{"type":"i32","qualified_name":"pkg.mod.C.x","file":"pkg/mod.py",'
                  '"lineno":5,"col":4,"symbol":"pkg.mod.C.x"}')
TYPE_OF_ARGUMENT = ('{"type":"int","qualified_name":"","file":"pkg/mod.py",'
                    '"lineno":26,"col":8,"symbol":"v"}')
TYPE_OF_NO_NAME = ('{"message":"no name at that position"}')

EXPECTED = [
    '{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18","serverInfo":'
    '{"name":"lython","version":"<hash>"},'
    '"capabilities":{"tools":{"listChanged":false}}}}',
    '{"jsonrpc":"2.0","id":2,"result":' + OUTLINE_TOOL + SHOW_TOOL + DIAGNOSTICS_TOOL +
    TYPE_OF_TOOL + FIND_DEFINITION_TOOL + FIND_REFERENCES_TOOL + CALLERS_TOOL + CALLEES_TOOL +
    CALL_PATHS_TOOL + UNUSED_TOOL + '}',
    '{"jsonrpc":"2.0","id":3,"result":{}}',
    '{"jsonrpc":"2.0","id":6,"result":{"content":[{"type":"text","text":"2 error(s), 0 '
    'warning(s)"}],"isError":false,"structuredContent":' + ALL + '}}',
    '{"jsonrpc":"2.0","id":8,"result":{"content":[{"type":"text","text":"1 error(s), 0 '
    'warning(s)"}],"isError":false,"structuredContent":' + ONE + '}}',
    '{"jsonrpc":"2.0","id":10,"result":{"content":[{"type":"text","text":"2 class(es), '
    '6 function(s), 2 method(s), 2 variable(s)"}],"isError":false,'
    '"structuredContent":' + OUTLINE + '}}',
    '{"jsonrpc":"2.0","id":11,"result":{"content":[{"type":"text","text":"    def m(self, '
    'a: int = 2, *args, b, **kw) -> str:\\n        return \\"m\\""}],"isError":false,'
    '"structuredContent":' + SHOW + '}}',
    '{"jsonrpc":"2.0","id":12,"result":{"content":[{"type":"text","text":"(None) -> None"}],'
    '"isError":false,"structuredContent":' + TYPE_OF_POSITION + '}}',
    '{"jsonrpc":"2.0","id":13,"result":{"content":[{"type":"text","text":"i32"}],'
    '"isError":false,"structuredContent":' + TYPE_OF_SYMBOL + '}}',
    '{"jsonrpc":"2.0","id":15,"result":{"content":[{"type":"text","text":"int"}],'
    '"isError":false,"structuredContent":' + TYPE_OF_ARGUMENT + '}}',
    '{"jsonrpc":"2.0","id":14,"result":{"content":[{"type":"text","text":"no name at that '
    'position"}],"isError":true}}',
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
    + re.escape('"},"capabilities":{"tools":{"listChanged":false}}}}')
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