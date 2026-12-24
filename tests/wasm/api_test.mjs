// The JS API of the wasm bundle (lython.js, src/wasm/api.cpp) in node: Session (files, run,
// capabilities), format, tokens, lowered, disassemble
//
//   node api_test.mjs <lython.js>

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

const dis = ly.disassemble("print(1 + 2)\n");
check("api_disassemble", dis.ok && dis.output.length > 0, JSON.stringify(dis));

const s = new ly.Session();
s.addFile("helper.py", "def double(x):\n    return 2 * x\n");
let r = s.run("import helper\nprint(helper.double(21))\n", "main.py");
check("api_run_import", r.ok && r.stdout === "42\n" && r.status === 0, JSON.stringify(r));

r = s.run("import sys\nprint('out')\nprint('err', file=sys.stderr)\nraise ValueError('boom')\n", "main.py");
check("api_run_traceback",
      !r.ok && r.status === 1 && r.stdout === "out\n" && r.stderr === "err\n" &&
          r.error.includes("ValueError: boom") && r.error.includes("main.py"),
      JSON.stringify(r));

r = s.run("import sys\nsys.exit(3)\n", "main.py");
check("api_run_exit", !r.ok && r.exited && r.status === 3, JSON.stringify(r));

r = s.run("open('/etc/passwd').read()\n", "main.py");
check("api_run_no_disk", !r.ok && r.status === 1, JSON.stringify(r));

r = s.run("import os\nos.listdir('/')\n", "main.py");
check("api_run_no_disk_os", !r.ok && r.error.includes("PermissionError: os.listdir() is not allowed"), JSON.stringify(r));

r = s.run("import os\nprint(os.path.join('a', 'b'), len(os.environ))\n", "main.py");
check("api_run_os_path", r.ok && r.stdout === "a/b 0\n", JSON.stringify(r));

s.addFile("counter.py", "N = 1\n");
r = s.run("import counter, importlib\nprint(importlib.reload(counter).N)\n", "main.py");
check("api_run_reload", r.ok && r.stdout === "1\n", JSON.stringify(r));

check("api_session_capabilities", !s.capabilities().includes("file_read"), s.capabilities());
let threw = false;
try {
    s.setCapabilities(["no_such_capability"]);
} catch (e) {
    threw = true;
}
check("api_unknown_capability", threw);

s.setCapabilities([]);
r = s.run("import time\ntime.time()\n", "main.py");
check("api_run_no_clock", !r.ok && r.error.includes("no 'clock' capability"), JSON.stringify(r));
s.delete();

console.log(`passed: ${passed}, failed: ${failed}`);
process.exit(failed === 0 ? 0 : 1);
