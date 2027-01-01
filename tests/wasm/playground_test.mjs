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
const modules = await import(pathToFileURL(path.resolve(web, "modules.js")).href);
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

// the names of the modules are checked before they reach the session (core.js): the VM would take
// `../x` (MemoryFileSystem::normalize) and api.cpp prefixes every name with "/"
for (const [name, files] of [
    ["absolute", { "/etc/x.py": "X = 1\n" }],
    ["parent", { "../x.py": "X = 1\n" }],
    ["dot_dot", { "a/../x.py": "X = 1\n" }],
    ["suffix", { "mod.txt": "X = 1\n" }],
    ["empty", { "": "X = 1\n" }],
    ["oversized", { "mod.py": "#".repeat(modules.maxContentSize + 1) }],
]) {
    r = await handle(ly, { op: "run", code: "print(1)\n", files });
    check(`run_files_${name}`, !r.ok && r.status === 1 && r.output.startsWith("bad module name:"), r);
}
r = await handle(ly, { op: "run", code: "import pkg.a\nprint(pkg.a.X)\n",
                       files: { "pkg/__init__.py": "", "pkg/a.ly": "X = 5\n" } });
check("run_files_package", r.ok && r.output === "5\n", r);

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

for (const op of ["tokens", "lowered", "sema", "ast", "disassemble"]) {
    r = await handle(ly, { op, code: "a = 1\nprint(a + 2)\n" });
    check(op, r.ok && r.output.length > 0, r);
}

// `ast` answers the document of the AST (the worker reads `output`, the text of the document)
r = await handle(ly, { op: "ast", code: "a = 1\n" });
check("ast_document", r.ok && r.output.startsWith('{"id": 1, "kind": "Module"'), r);
check("ast_document_parses", r.ok && typeof JSON.parse(r.output).fields.body[0].kind === "string",
      r.output.slice(0, 200));
r = await handle(ly, { op: "ast", code: "a = = 1\n" });
check("ast_error", !r.ok && r.status === 1 && r.output.startsWith("SyntaxError"), r);

r = await handle(ly, { op: "sema", code: "x = 1\nprint(undefined)\n" });
check("sema_error", !r.ok && r.status === 1 && r.output.includes("NameError: name 'undefined' is not defined"), r);

r = await handle(ly, { op: "nope" });
check("unknown", !r.ok, r);

// --- the modules of the page (web/playground/modules.js) --------------------------
const notes = [];
const mods = modules.createModules(null, (text) => notes.push(text));
check("modules_main", mods.has("main.py") && !mods.remove("main.py") &&
      mods.paths().join() === "main.py", mods.paths());
check("modules_add", mods.add("helper.py") && mods.has("helper.py") &&
      mods.paths().join() === "main.py,helper.py", mods.paths());
check("modules_add_twice", !mods.add("helper.py") && notes.at(-1).includes("already exists"), notes);
check("modules_add_bad", !mods.add("../x.py") && !mods.add("/x.py") && !mods.add("x.txt"), notes);
check("modules_add_bad_notes", notes.slice(-3)[0].includes("module ../x.py") &&
      notes.slice(-3)[1].includes("module /x.py") && notes.at(-1).includes("module x.txt"), notes);
mods.set("helper.py", "X = 7\n");
check("modules_collect", JSON.stringify(mods.collect()) ===
      JSON.stringify({ "helper.py": "X = 7\n" }), mods.collect());
mods.add("e.py");
check("modules_collect_empty", mods.collect()["e.py"] === "", mods.collect());
mods.remove("e.py");
mods.set("main.py", "print(2)\n");
check("modules_main_code", mods.get("main.py") === "print(2)\n" &&
      !("main.py" in mods.collect()), mods.paths());
check("modules_rename", mods.rename("helper.py", "pkg/helper.py") &&
      mods.has("pkg/helper.py") && !mods.has("helper.py") &&
      mods.get("pkg/helper.py") === "X = 7\n", mods.paths());
check("modules_remove", mods.remove("pkg/helper.py") && !mods.has("pkg/helper.py"), mods.paths());
check("modules_load", mods.load({ "a.py": "A = 1\n", "../bad.py": "B = 2\n", "main.py": "ignored\n" }) === 1 &&
      mods.has("a.py") && !mods.has("../bad.py") && notes.at(-1).includes("not kept"), mods.paths());

// the caps of the share link: over them the modules are dropped, the code is kept
const many = {};
for (let i = 0; i < modules.maxFiles + 5; ++i) {
    many[`m${i}.py`] = "";
}
check("modules_max_files", modules.maxFiles === 64 && Object.keys(modules.validFiles(many)).length ===
      modules.maxFiles, Object.keys(modules.validFiles(many)).length);

// add() stops at maxFiles modules (main.py does not count)
const capped = modules.createModules(null, (text) => notes.push(text));
for (let i = 0; capped.add(`f${i}.py`); ++i) {}
check("modules_add_cap", capped.paths().length === modules.maxFiles + 1 &&
      notes.at(-1).includes("at most"), { paths: capped.paths().length, notes: notes.at(-1) });

// --- the share link ---------------------------------------------------------------
const code = "print('héllo → 🐍')\nx = [1, 2, 3]\n";
const files = { "helper.py": "X = 7\n" };
let link = modules.encodeShare(code, files);
// base64url of the payload: no `+`, no `/`, no `=` padding, so the link needs no escaping
check("share_encode", link.startsWith("#c=") && link.includes("&f=") &&
      !/[+/=]/.test(link.slice(3).split("&")[0]), link);
let back = modules.decodeShare(link);
check("share_roundtrip", back && back.code === code && JSON.stringify(back.files) === JSON.stringify(files), back);

link = modules.encodeShare(code, {});
back = modules.decodeShare(link);
check("share_code_only", back && back.code === code && Object.keys(back.files).length === 0, back);

// a link of more than 8000 characters has the code only, and says so
const dropped = [];
link = modules.encodeShare(code, { "big.py": "#".repeat(modules.maxContentSize) }, (text) => dropped.push(text));
back = modules.decodeShare(link);
check("share_too_big", back && back.code === code && Object.keys(back.files).length === 0 &&
      dropped.length === 1 && dropped[0].includes("too big"), { link: link.length, dropped });

check("share_none", modules.decodeShare("") === null && modules.decodeShare("#") === null &&
      modules.decodeShare("#other=1") === null, "");
check("share_bad", modules.decodeShare("#c=@@not base64@@") === null, "");
// a broken `f=` (not an object) leaves the code of the link good
const broken = modules.decodeShare("#c=Y29kZQ==&f=" + btoa("[1,2]").replaceAll("+", "-").replaceAll("/", "_"));
check("share_bad_files", broken?.code === "code" && Object.keys(broken.files).length === 0, broken);
// a module name a link cannot hold is dropped, the others are kept
const mixed = modules.decodeShare("#c=Y29kZQ==&f=" + btoa(JSON.stringify({ "../x.py": "X = 1\n", "a.py": "Y = 2\n" }))
                                      .replaceAll("+", "-").replaceAll("/", "_"));
check("share_bad_module", mixed && JSON.stringify(mixed.files) === JSON.stringify({ "a.py": "Y = 2\n" }), mixed);

console.log(failed === 0 ? "ok" : `failed: ${failed}`);
process.exit(failed === 0 ? 0 : 1);
