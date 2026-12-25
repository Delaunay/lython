// The requests of the playground (web/playground/core.js, what its Web Worker answers) in node
//
//   node [--experimental-wasm-jspi] playground_test.mjs <lython.js | lython-jspi.js> <web/playground>

import path from "node:path";
import { pathToFileURL } from "node:url";

const [bundle, web] = process.argv.slice(2);
if (!bundle || !web) {
    console.error("usage: node playground_test.mjs <lython.js> <web/playground>");
    process.exit(2);
}

const createLython = (await import(pathToFileURL(path.resolve(bundle)).href)).default;
const { handle } = await import(pathToFileURL(path.resolve(web, "core.js")).href);
const ly = await createLython();

let failed = 0;
function check(name, condition, detail) {
    if (!condition) {
        failed += 1;
        console.log(`FAILED: ${name}`);
        console.log(JSON.stringify(detail).slice(0, 2000));
    }
}

let r = await handle(ly, { op: "run", code: "print(sum(range(10)))\n" });
check("run", r.ok && r.output === "45\n" && r.status === 0, r);

r = await handle(ly, { op: "run", code: "import sys\nprint('a')\nprint('b', file=sys.stderr)\n1 / 0\n" });
check("run_error", !r.ok && r.status === 1 && r.output.startsWith("a\nb\nTraceback") &&
      r.output.includes("ZeroDivisionError"), r);

r = await handle(ly, { op: "run", code: "import mod\nprint(mod.X)\n", files: { "mod.py": "X = 7\n" } });
check("run_files", r.ok && r.output === "7\n", r);

r = await handle(ly, { op: "run", code: "import asyncio\nasync def main():\n    await asyncio.sleep(0.01)\n    return 3\nprint(asyncio.run(main()))\n" });
check("run_asyncio", r.ok && r.output === "3\n", r);

// the output while it runs (the JSPI bundle streams it at each wait)
const chunks = [];
r = await handle(ly, { op: "run", code: "import time\nprint('a')\ntime.sleep(0.01)\nprint('b')\n" },
                 (text) => chunks.push(text));
check("run_stream", r.ok && r.output === "a\nb\n" &&
      (ly.suspending ? chunks.join("") === "a\n" : chunks.length === 0), { r, chunks });

r = await handle(ly, { op: "format", code: "x=[1,2 ,3]\n" });
check("format", r.ok && r.output.startsWith("x = [1, 2, 3]"), r);

r = await handle(ly, { op: "format", code: "x = (\n" });
check("format_error", !r.ok && r.output.startsWith("SyntaxError"), r);

for (const op of ["tokens", "lowered", "sema", "disassemble"]) {
    r = await handle(ly, { op, code: "a = 1\nprint(a + 2)\n" });
    check(op, r.ok && r.output.length > 0, r);
}

r = await handle(ly, { op: "sema", code: "x = 1\nprint(undefined)\n" });
check("sema_error", !r.ok && r.status === 1 && r.output.includes("NameError: name 'undefined' is not defined"), r);

r = await handle(ly, { op: "nope" });
check("unknown", !r.ok, r);

console.log(failed === 0 ? "ok" : `failed: ${failed}`);
process.exit(failed === 0 ? 0 : 1);
