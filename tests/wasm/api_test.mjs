// The JS API of the wasm bundles (lython.js and lython-jspi.js, src/wasm/api.cpp) in node:
// Session (files, run, capabilities), format, tokens, lowered, sema, ast, disassemble; with JSPI the
// program's waits suspend the VM: the JS event loop runs meanwhile, the output is streamed
//
//   node [--experimental-wasm-jspi] api_test.mjs <lython.js | lython-jspi.js>

import http from "node:http";
import path from "node:path";
import { pathToFileURL } from "node:url";

const [bundle] = process.argv.slice(2);
if (!bundle) {
    console.error("usage: node api_test.mjs <lython.js>");
    process.exit(2);
}

const createLython = (await import(pathToFileURL(path.resolve(bundle)).href)).default;
const ly = await createLython();

let failed = 0;
let passed = 0;

function check(name, condition, detail) {
    if (condition) {
        passed += 1;
    } else {
        failed += 1;
        console.log(`FAILED: ${name}`);
        if (detail) {
            console.log(String(detail).slice(0, 2000));
        }
    }
}

// the names the JS API prints back: the snake_case spelling of rvm/capabilities.cpp
// (capability_js_names()). Granting takes the CamelCase names of the command line too: the case,
// the '_' and the '-' do not matter (parse_capability, checked below)
const caps = ly.capabilities();
check("api_capabilities", caps.includes("file_read") && caps.includes("output"), caps);

const fmt = ly.format("x=1+2\ndef f(a,b):\n  return a*b\n");
check("api_format", fmt.ok && fmt.output.includes("def f(a, b):"), JSON.stringify(fmt));

const bad = ly.format("def f(:\n");
check("api_format_error", !bad.ok && bad.error.startsWith("SyntaxError"), JSON.stringify(bad));

const tok = ly.tokens("x = 1\n");
check("api_tokens", tok.ok && tok.output.length > 0, JSON.stringify(tok));

const low = ly.lowered("print(f(g(1)))\n");
check("api_lowered", low.ok && low.output.length > 0, JSON.stringify(low));

let sem = ly.sema("import sys, asyncio\nfrom dataclasses import dataclass\ndef f(a: int) -> int:\n    return a + 1\nprint(f(1))\n");
check("api_sema", sem.ok && sem.output === "no errors\n" && sem.error === "", JSON.stringify(sem));
// a program without errors has an empty diagnostics array (the playground parses it)
check("api_sema_diagnostics_empty", JSON.stringify(JSON.parse(sem.diagnostics)) === "[]", JSON.stringify(sem.diagnostics));

sem = ly.sema("import nope\nprint(undefined)\nx: int = 's'\n");
check("api_sema_errors",
      !sem.ok && sem.error.startsWith("Semantic errors (3)") &&
          sem.error.includes("ModuleNotFoundError: No module named 'nope'") &&
          sem.error.includes("line 2, in <module>\n    |print(undefined)\n    |      ^^^^^^^^^\nNameError") &&
          sem.error.includes("TypeError"),
      JSON.stringify(sem));

// the records themselves: one JSON document (code, severity, message, file, range)
let records = JSON.parse(sem.diagnostics);
check("api_sema_diagnostics",
      Array.isArray(records) && records.length === 3 &&
          records.every((d) => d.severity === "error" && typeof d.code === "string" && d.code.startsWith("E-")) &&
          records.some((d) => d.code === "E-name-undefined" &&
              d.range.lineno === 2 && d.range.col_offset === 6 && d.range.end_col_offset === 15),
      JSON.stringify(sem.diagnostics));

sem = ly.sema("def f(:\n");
check("api_sema_syntax", !sem.ok && sem.error.startsWith("SyntaxError"), JSON.stringify(sem));
// the records of a program that does not parse: the ones of the parser
let syntax_records = JSON.parse(sem.diagnostics);
check("api_sema_syntax_diagnostics",
      Array.isArray(syntax_records) && syntax_records.length === 1 &&
          syntax_records[0].code === "E-syntax" && syntax_records[0].severity === "error" &&
          syntax_records[0].message.startsWith("SyntaxError: "),
      JSON.stringify(sem.diagnostics));

const dis = ly.disassemble("print(1 + 2)\n");
check("api_disassemble", dis.ok && dis.output.length > 0, JSON.stringify(dis));

// the AST as a JSON document (src/ast_json.h): `output` the text of the document, nothing else
let tree = ly.ast("x: int = 1\nprint(x)\n");
check("api_ast", tree.ok && tree.error === "", JSON.stringify(tree).slice(0, 400));
check("api_ast_text", tree.output.startsWith('{"id": 1, "kind": "Module"'), tree.output.slice(0, 200));
let document = JSON.parse(tree.output);
// the range of the module is not known (the parser gives no location to the module itself), the
// ones of the nodes it holds are
check("api_ast_module",
      document.id === 1 && document.kind === "Module" && document.range.lineno === null &&
          document.range.col_offset === null && Array.isArray(document.fields.body),
      JSON.stringify(document.range));
// one object per node, the ids unique and from 1, every node with a kind and a range. The walk goes
// through `fields`: a field that holds one node is the node itself, a field that holds several is an
// array of them, and a field that holds a value that is not a node (a name, a number) is skipped
let ids = new Set();
let kinds = new Set();
(function walk(value) {
    if (Array.isArray(value)) {
        for (const item of value) {
            walk(item);
        }
        return;
    }
    if (value === null || typeof value !== "object" || !Object.hasOwn(value, "kind")) {
        return;
    }
    check("api_ast_node", typeof value.id === "number" && value.id > 0 &&
          typeof value.kind === "string", JSON.stringify(value).slice(0, 200));
    ids.add(value.id);
    kinds.add(value.kind);
    check("api_ast_range", value.range !== null && Object.hasOwn(value.range, "lineno"),
          JSON.stringify(value.range));
    walk(Object.values(value.fields ?? {}));
})(document);
// nine nodes: the module, the annotated assignment, its name and its annotation, the constant,
// the expression, the call and the two names of the call. The ids are the ones the parser gave in
// the order it made the nodes, from 1 up: not in the order of the document (the annotation of
// `x: int = 1` is made after its value), so check the set, not the order
check("api_ast_ids_unique", ids.size === 9 && [...ids].sort((a, b) => a - b).join(",") === "1,2,3,4,5,6,7,8,9",
      [...ids].join(","));
check("api_ast_kinds", kinds.has("AnnAssign") && kinds.has("Name") && kinds.has("Call"),
      [...kinds].join(","));
// the document is the one of an analysed module: the type sema gave the names is in it
check("api_ast_type", JSON.stringify(document).includes('"type":"int"'), tree.output.slice(0, 400));

// `ly.ast_json`: the same document and nothing else -- the text, or false when the code does not
// parse (the error of the parser then)
let text = ly.ast_json("x: int = 1\nprint(x)\n");
check("api_ast_json_text", typeof text === "string" && text === tree.output, String(text).slice(0, 200));
text = ly.ast_json("def f(:\n");
check("api_ast_json_syntax_error", text === false, JSON.stringify(text));

// a program that does not parse has no document: the error of the parser, an empty output
tree = ly.ast("def f(:\n");
check("api_ast_syntax_error", !tree.ok && tree.output === "" && tree.error.startsWith("SyntaxError"),
      JSON.stringify(tree).slice(0, 300));

const s = new ly.Session();
s.addFile("helper.py", "def double(x):\n    return 2 * x\n");
let r = await s.run("import helper\nprint(helper.double(21))\n", "main.py");
check("api_run_import", r.ok && r.stdout === "42\n" && r.status === 0, JSON.stringify(r));

r = await s.run("import sys\nprint('out')\nprint('err', file=sys.stderr)\nraise ValueError('boom')\n", "main.py");
check("api_run_traceback",
      !r.ok && r.status === 1 && r.stdout === "out\n" && r.stderr === "err\n" &&
          r.error.includes("ValueError: boom") && r.error.includes("main.py"),
      JSON.stringify(r));

r = await s.run("import sys\nsys.exit(3)\n", "main.py");
check("api_run_exit", !r.ok && r.exited && r.status === 3, JSON.stringify(r));

r = await s.run("open('/etc/passwd').read()\n", "main.py");
check("api_run_no_disk", !r.ok && r.status === 1, JSON.stringify(r));

r = await s.run("import os\nos.listdir('/')\n", "main.py");
check("api_run_no_disk_os", !r.ok && r.error.includes("PermissionError: os.listdir() is not allowed"), JSON.stringify(r));

r = await s.run("import os\nprint(os.path.join('a', 'b'), len(os.environ))\n", "main.py");
check("api_run_os_path", r.ok && r.stdout === "a/b 0\n", JSON.stringify(r));

s.addFile("counter.py", "N = 1\n");
r = await s.run("import counter, importlib\nprint(importlib.reload(counter).N)\n", "main.py");
check("api_run_reload", r.ok && r.stdout === "1\n", JSON.stringify(r));

check("api_session_capabilities", !s.capabilities().includes("file_read"), s.capabilities());
// a capability is granted by any of its spellings: the name the command line uses, the snake_case
// name the JS API prints back, a dash instead of the '_'
s.setCapabilities(["FileRead"]);
check("api_capability_name_cli", s.capabilities().includes("file_read"), s.capabilities());
s.setCapabilities(["file_read"]);
check("api_capability_name_snake", s.capabilities().includes("file_read"), s.capabilities());
s.setCapabilities(["file-read"]);
check("api_capability_name_dash", s.capabilities().includes("file_read"), s.capabilities());
let threw = false;
try {
    s.setCapabilities(["no_such_capability"]);
} catch (e) {
    threw = true;
}
check("api_unknown_capability", threw);

s.setCapabilities([]);
r = await s.run("import time\ntime.time()\n", "main.py");
check("api_run_no_clock", !r.ok && r.error.includes("no 'clock' capability"), JSON.stringify(r));
s.delete();

check("api_suspending", ly.suspending === path.basename(bundle).includes("jspi"), ly.suspending);

if (ly.suspending) {
    // asyncio's sleeps (and time.sleep) return to the JS event loop: a JS timer ticks while the
    // program waits, the CPU is mostly idle (no busy wait), the output is streamed
    const program = [
        "import asyncio, time",
        "async def job(name, delay):",
        "    await asyncio.sleep(delay)",
        "    print(name, flush=True)",
        "    return name",
        "async def main():",
        "    print('start')",
        "    r = await asyncio.gather(job('b', 0.2), job('a', 0.1), job('c', 0.3))",
        "    time.sleep(0.1)",
        "    return r",
        "print(asyncio.run(main()))",
        "",
    ].join("\n");
    const js = new ly.Session();
    const chunks = [];
    js.setOutput((stream, text) => chunks.push([stream, text, ticks]));
    let ticks = 0;
    const timer = setInterval(() => (ticks += 1), 10);
    const cpu = process.cpuUsage();
    const wall = performance.now();
    const pending = js.run(program, "main.py");
    check("api_jspi_promise", pending instanceof Promise, typeof pending);

    // one run at a time, the other functions work while it is suspended
    let rejected = false;
    try {
        await js.run("print(1)\n", "main.py");
    } catch (e) {
        rejected = String(e).includes("already running");
    }
    check("api_jspi_one_run", rejected);
    check("api_jspi_format_while_suspended", ly.format("x=1\n").ok);

    r = await pending;
    const elapsed = performance.now() - wall;
    const used = process.cpuUsage(cpu);
    clearInterval(timer);
    js.delete();
    check("api_jspi_asyncio", r.ok && r.stdout === "start\na\nb\nc\n['b', 'a', 'c']\n", JSON.stringify(r));
    check("api_jspi_elapsed", elapsed >= 390 && elapsed < 5000, elapsed);
    // the JS timer ran during the waits (~40 ticks of 10ms in 0.4s)
    check("api_jspi_timer_ran", ticks >= 15, ticks);
    // no busy wait: the CPU time is a fraction of the wall time
    const cpuMs = (used.user + used.system) / 1000;
    check("api_jspi_no_busy_wait", cpuMs < elapsed * 0.6, `cpu ${cpuMs} ms, wall ${elapsed} ms`);
    // streamed: "start" before the first sleep, then a line per job, the timer ticking between
    const streamed = chunks.map((c) => c[1]).join("");
    check("api_jspi_streamed", chunks.length >= 3 && chunks[0][1] === "start\n" &&
          chunks[0][0] === "stdout" && "start\na\nb\nc\n".startsWith(streamed) &&
          chunks[chunks.length - 1][2] > chunks[0][2], JSON.stringify(chunks));

    // an error after a wait: the run is done, the next one works
    const again = new ly.Session();
    r = await again.run("import asyncio\nasyncio.run(asyncio.sleep(0.01))\n1 / 0\n", "main.py");
    check("api_jspi_error", !r.ok && r.error.includes("ZeroDivisionError"), JSON.stringify(r));
    r = await again.run("import time\ntime.sleep(0.01)\nprint('ok')\n", "main.py");
    check("api_jspi_after_error", r.ok && r.stdout === "ok\n", JSON.stringify(r));
    again.delete();

    // the module js: await a JS promise (fetch) while the other tasks run
    const server = http.createServer((req, res) => {
        if (req.url === "/hello") {
            setTimeout(() => res.end("hello from js"), 150);
        } else {
            res.statusCode = 404;
            res.end("no");
        }
    });
    await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
    const url = `http://127.0.0.1:${server.address().port}`;
    const fetching = [
        "import asyncio, js",
        "async def tick():",
        "    for i in range(3):",
        "        await asyncio.sleep(0.02)",
        "        print('tick', i)",
        "async def main():",
        "    t = asyncio.create_task(tick())",
        `    text = await js.fetch_text('${url}/hello')`,
        "    await t",
        "    print(text)",
        "    try:",
        `        await js.fetch_text('${url}/missing')`,
        "    except OSError as e:",
        "        print(e)",
        "    # only a fetch to wait for (no timer): the loop waits for it",
        `    print(len(await js.fetch_text('${url}/hello')))`,
        "asyncio.run(main())",
        "",
    ].join("\n");
    const net = new ly.Session();
    net.setCapabilities(["clock", "event_loop", "network"]);
    r = await net.run(fetching, "main.py");
    check("api_jspi_fetch", r.ok && r.stdout === "tick 0\ntick 1\ntick 2\nhello from js\nfetch failed: HTTP 404 Not Found\n13\n",
          JSON.stringify(r));
    net.setCapabilities(["clock", "event_loop"]);
    r = await net.run(fetching, "main.py");
    check("api_jspi_fetch_no_network", !r.ok && r.error.includes("PermissionError: fetch is not allowed"), JSON.stringify(r));
    net.delete();
    server.close();
}

// the standard input of the host: Session.setInput (JSPI only, the "input" capability): the VM
// is suspended while it waits for the line the page gives
{
    const input = new ly.Session();
    input.setCapabilities([...input.capabilities(), "input"]);
    if (ly.suspending) {
        const answers = ["ada", "guido"];
        input.setInput(() => (answers.length > 0 ? Promise.resolve(answers.shift()) : false));
        let r = await input.run(
            "name = input('name? ')\nprint('hi', name)\nprint(input())\n",
            "main.py",
        );
        check("api_jspi_input", r.ok && r.stdout === "name? hi ada\nguido\n", JSON.stringify(r));
        // the end of the input: an EOFError
        r = await input.run("try:\n    input()\nexcept EOFError as e:\n    print('EOFError', e)\n", "main.py");
        check("api_jspi_input_eof", r.ok && r.stdout === "EOFError EOF when reading a line\n", JSON.stringify(r));
        // sys.stdin reads the same lines
        answers.push("a\n", "b\n");
        r = await input.run(
            "import sys\nprint(repr(sys.stdin.readline()), repr(sys.stdin.read()))\n",
            "main.py",
        );
        check("api_jspi_input_stdin", r.ok && r.stdout === "'a\\n' 'b\\n'\n", JSON.stringify(r));
        // readlines() and iterating over sys.stdin read the host too
        answers.push("x\n", "y\n");
        r = await input.run(
            "import sys\nprint(sys.stdin.readlines(), [l for l in sys.stdin])\n",
            "main.py",
        );
        check("api_jspi_input_stdin_lines", r.ok && r.stdout === "['x\\n', 'y\\n'] []\n", JSON.stringify(r));
        // the capability is still the gate: without it input() raises a PermissionError
        input.setCapabilities([...input.capabilities().filter((c) => c !== "input")]);
        r = await input.run("input()\n", "main.py");
        check("api_jspi_input_no_capability", !r.ok && r.error.includes("PermissionError"), JSON.stringify(r));
        // no handler anymore: the page never reads the process' stdin, so the input is empty
        input.setCapabilities([...input.capabilities(), "input"]);
        input.setInput(null);
        r = await input.run("input()\n", "main.py");
        check("api_jspi_input_no_handler", !r.ok && r.error.includes("EOFError"), JSON.stringify(r));
    } else {
        // lython.js cannot suspend a run: the handler is never called, the input is empty
        let called = false;
        input.setInput(() => {
            called = true;
            return "ada";
        });
        let r = await input.run("input()\n", "main.py");
        check("api_input_no_jspi", !r.ok && r.error.includes("EOFError") && !called, JSON.stringify(r));
        input.setCapabilities(input.capabilities().filter((c) => c !== "input"));
        r = await input.run("input()\n", "main.py");
        check("api_input_no_jspi_no_capability", !r.ok && r.error.includes("PermissionError"), JSON.stringify(r));
    }
    input.delete();
}

console.log(`passed: ${passed}, failed: ${failed}`);
process.exit(failed === 0 ? 0 : 1);
