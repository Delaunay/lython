// Runs the tests/rvm programs with the JS API of the wasm bundle (lython.js, src/wasm/api.cpp),
// like the playground does: a Session per program, the files of tests/rvm in the in-memory file
// system (imports of the sibling modules and packages work without the disk), the default
// capabilities (no FileRead, no Output: print() is captured), stdout compared with <name>.out.
//
//   node run_rvm_programs.mjs <lython.js> <tests/rvm> [names...]
//
// Either bundle: lython.js (asyncio runs on the portable loop, which blocks while it waits for a
// timer) or lython-jspi.js (run() returns a Promise, the VM is suspended while it waits: node
// needs --experimental-wasm-jspi before node 25).

import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

// the programs that are not run (tests/wasm/skip.txt and skip_api.txt: `<name> <reason>`)
const skipped = Object.fromEntries(
    ["./skip.txt", "./skip_api.txt"]
        .map((file) => fs.readFileSync(new URL(file, import.meta.url), "utf8"))
        .join("\n")
        .split("\n")
        .filter((line) => line.trim() && !line.startsWith("#"))
        .map((line) => [line.split(" ")[0], line.slice(line.indexOf(" ") + 1)]));

const [bundle, dir, ...only] = process.argv.slice(2);
if (!bundle || !dir) {
    console.error("usage: node run_rvm_programs.mjs <lython.js> <tests/rvm> [names...]");
    process.exit(2);
}

const createLython = (await import(pathToFileURL(path.resolve(bundle)).href)).default;
const ly = await createLython();

// every file below `root`, relative to it
function walk(root, rel = "") {
    const out = [];
    for (const entry of fs.readdirSync(path.join(root, rel), { withFileTypes: true })) {
        const name = path.posix.join(rel, entry.name);
        if (entry.isDirectory()) {
            if (entry.name !== "__pycache__") {
                out.push(...walk(root, name));
            }
        } else if (entry.name.endsWith(".py") || entry.name.endsWith(".ly")) {
            out.push(name);
        }
    }
    return out;
}

const files = walk(dir).map((rel) => [rel, fs.readFileSync(path.join(dir, rel), "utf8")]);

let failed = 0;
let passed = 0;
let skips = 0;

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

// the programs
const programs = fs.readdirSync(dir).filter((f) => f.endsWith(".py")).map((f) => f.slice(0, -3)).sort();
for (const name of programs) {
    if (only.length > 0 && !only.includes(name)) {
        continue;
    }
    if (name in skipped) {
        skips += 1;
        continue;
    }
    const session = new ly.Session();
    for (const [rel, content] of files) {
        session.addFile(rel, content);
    }
    const code = fs.readFileSync(path.join(dir, `${name}.py`), "utf8");
    const expected = fs.readFileSync(path.join(dir, `${name}.out`), "utf8");
    const r = await session.run(code, `${name}.py`);
    session.delete();
    check(name, r.ok && r.stdout === expected, r.error || "output differs:\n" + r.stdout);
}

console.log(`passed: ${passed}, failed: ${failed}, skipped: ${skips}`);
process.exit(failed === 0 ? 0 : 1);
