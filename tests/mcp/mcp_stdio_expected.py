#!/usr/bin/env python3
"""The expected stdout of tests/mcp/mcp_stdio.sh piped into `lython mcp`.

One line per message the server writes, in the order it writes them. The `version` of the
serverInfo is the revision of the build, so it is written as a placeholder here and checked as a
placeholder in tests/CMakeLists.txt (the `lython_mcp` ctest).

The script of mcp_stdio.sh holds one line of every case: initialize (its protocolVersion echoed),
a notification (no reply), tools/list (the table of every tool of the server), ping, a line that is not JSON (-32700, id null), a line over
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

# the tool table of `tools/list`: the six usage tracing tools. Every one of them reads one file of
# the workspace and answers the document of one query of src/tooling/query.h, so every one of them
# takes a `file` and every one of them ends with the same tail (`truncated`, `total`, `max_results`,
# `unresolved`); the rest of their parameters is the query itself
USAGE_TOOLS = (',{"name":"find_definition","description":"where a name is defined, or what the '
               'node at a position of a file is",'
               '"inputSchema":{"type":"object","properties":{'
               '"file":{"type":"string","description":"the file to read, relative to the '
               'workspace"},'
               '"symbol":{"type":"string","description":"the name to define (a bare name, `C.m` '
               'for a method, the name of an imported module)"},'
               '"line":{"type":"integer","description":"the 1-based line of the position, with '
               'col"},'
               '"col":{"type":"integer","description":"the 0-based column of the position, with '
               'line"},'
               '"max_results":{"type":"integer","description":"the most entries the answer holds '
               '(1..500)"}},"required":["file"]}}')
USAGE_TOOLS += (',{"name":"find_references","description":"every use of a name of one file, '
                'filtered by kind, each with the line it is on",'
                '"inputSchema":{"type":"object","properties":{'
                '"file":{"type":"string","description":"the file to read, relative to the '
                'workspace"},'
                '"symbol":{"type":"string","description":"the name whose uses are asked for"},'
                '"kind":{"type":"string","description":"the kind of the uses: \\"read\\", '
                '\\"write\\", \\"call\\", \\"import\\" or \\"all\\""},'
                '"max_results":{"type":"integer","description":"the most entries the answer holds '
                '(1..500)"}},"required":["file","symbol"]}}')
USAGE_TOOLS += (',{"name":"callers","description":"the functions that call one function, and the '
                'call sites of each of them",'
                '"inputSchema":{"type":"object","properties":{'
                '"file":{"type":"string","description":"the file to read, relative to the '
                'workspace"},'
                '"function":{"type":"string","description":"the function the callers are asked '
                'for"},'
                '"depth":{"type":"integer","description":"how many levels of callers are followed '
                '(1..5)"},'
                '"max_results":{"type":"integer","description":"the most entries the answer holds '
                '(1..500)"}},"required":["file","function"]}}')
USAGE_TOOLS += (',{"name":"callees","description":"the functions one function calls, and the call '
                'sites of each of them",'
                '"inputSchema":{"type":"object","properties":{'
                '"file":{"type":"string","description":"the file to read, relative to the '
                'workspace"},'
                '"function":{"type":"string","description":"the function the callees are asked '
                'for"},'
                '"depth":{"type":"integer","description":"how many levels of callees are followed '
                '(1..5)"},'
                '"max_results":{"type":"integer","description":"the most entries the answer holds '
                '(1..500)"}},"required":["file","function"]}}')
USAGE_TOOLS += (',{"name":"call_paths","description":"the call chains that reach one function from '
                'another one",'
                '"inputSchema":{"type":"object","properties":{'
                '"file":{"type":"string","description":"the file to read, relative to the '
                'workspace"},'
                '"from":{"type":"string","description":"the function the path starts from '
                '(\\"<module>\\" for the top level of the module)"},'
                '"to":{"type":"string","description":"the function the path reaches"},'
                '"max_results":{"type":"integer","description":"the most paths the answer holds '
                '(1..500)"}},"required":["file","from","to"]}}')
USAGE_TOOLS += (',{"name":"unused","description":"the definitions of one file nothing refers to",'
                '"inputSchema":{"type":"object","properties":{'
                '"file":{"type":"string","description":"the file to read, relative to the '
                'workspace"},'
                '"scope":{"type":"string","description":"the module whose unused definitions are '
                'asked for (the entry module when it is absent)"},'
                '"max_results":{"type":"integer","description":"the most entries the answer holds '
                '(1..500)"}},"required":["file"]}}')

# the tool table of `tools/list`: the name and the schema of the `ast` tool
AST_TOOL = (',{"name":"ast",'
            '"description":"the AST of one file of the workspace as a JSON document: every node '
            'with its stable id, its kind, its range, the type sema gave it and its fields",'
            '"inputSchema":{"type":"object","properties":{'
            '"file":{"type":"string","description":"the file whose AST is written, relative to '
            'the workspace"}},'
            '"required":["file"]}}]')

# the records of the fixture, in the order the tool sorts them (by file, then by line)
SYNTAX = ('{"code":"E-syntax","severity":"error","message":"SyntaxError: Expected: identifier '
          'token but got \':\'","file":"syntax.py","range":{"lineno":3,"col_offset":11,'
          '"end_lineno":null,"end_col_offset":12},"related":[]}')
MISSING = ('{"code":"E-import-module-not-found","severity":"error","message":"ModuleNotFoundError: '
           'No module named \'nope\'","file":"import.py","range":{"lineno":2,"col_offset":0,'
           '"end_lineno":2,"end_col_offset":11},"related":[]}')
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

# the AST of tests/mcp/proj/clean.py, the document of src/ast_json.h: the comment of its first
# line is a node of the tree (id 3), the assign of id 5 holds the name it binds (id 4, the type sema
# gave it) and the constant it binds it to (id 6) -- the ids the parser gave, the ones `outline`
# and `type_of` name. Six nodes in all, the ones the summary counts: the document holds the module,
# the expression of the comment, the comment, the assign, the name and the constant, and nothing of
# the nodes the analysis made (the type expressions, the temporaries)
CLEAN_AST = ('{"file":"clean.py","parsed":true,"ast":'
             '{"id":1,"kind":"Module","range":{"lineno":null,"col_offset":null,'
             '"end_lineno":null,"end_col_offset":null},'
             '"fields":{"body":['
             '{"id":2,"kind":"Expr","range":{"lineno":1,"col_offset":0,'
             '"end_lineno":1,"end_col_offset":64},'
             '"fields":{"value":{"id":3,"kind":"Comment","range":{"lineno":1,'
             '"col_offset":0,"end_lineno":1,"end_col_offset":64},'
             '"fields":{"comment":" the fixture of the MCP tools: a file with no diagnostic '
             'at all","element":-1,"own_line":false}},"comment":null}},'
             '{"id":5,"kind":"Assign","range":{"lineno":2,"col_offset":0,'
             '"end_lineno":2,"end_col_offset":9},'
             '"fields":{"targets":[{"id":4,"kind":"Name","range":{"lineno":2,'
             '"col_offset":0,"end_lineno":2,"end_col_offset":5},'
             '"type":"i32","fields":{"id":"VALUE","ctx":"Store"}}],'
             '"value":{"id":6,"kind":"Constant","range":{"lineno":2,'
             '"col_offset":8,"end_lineno":2,"end_col_offset":9},'
             '"fields":{"value":1,"kind":null,"source":"1"}},'
             '"type_comment":null,"comment":null}}],'
             '"docstring":null}}}')

EXPECTED = [
    '{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18","serverInfo":'
    '{"name":"lython","version":"<hash>"},"capabilities":{"tools":{}}}}',
    '{"jsonrpc":"2.0","id":2,"result":' + OUTLINE_TOOL + SHOW_TOOL + DIAGNOSTICS_TOOL +
    TYPE_OF_TOOL + USAGE_TOOLS + AST_TOOL + '}}',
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
    '{"jsonrpc":"2.0","id":16,"result":{"content":[{"type":"text","text":"6 node(s)"}],'
    '"isError":false,"structuredContent":' + CLEAN_AST + '}}',
    '{"jsonrpc":"2.0","id":17,"result":{"content":[{"type":"text","text":"the file has '
    'syntax errors, its AST is not written: SyntaxError: Expected: identifier token but got '
    '\':\'"}],"isError":true}}',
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