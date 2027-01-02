// The requests of the playground, answered with the lython module (lython-jspi.js or lython.js):
// shared by the Web Worker (worker.js) and the node test (tests/wasm/playground_test.mjs)
//
//   request:  {op: "run" | "format" | "tokens" | "lowered" | "sema" | "ast" | "disassemble", code, files}
//   response: {ok, output, error, status} (a Promise)
//
// `files` ({path: content}) are the modules the program can import; the names are checked here
// (checkPath / checkContent of modules.js) before they reach the session. `onOutput(text)` is
// given what a run prints while it runs (the JSPI bundle: before each wait of the program, and
// every 0.1 s of a program that prints); the response has the whole output.
import { checkContent } from "./modules.js";

// the bundle to load: the JSPI one when WebAssembly can suspend (Chrome / Edge 137+, node with
// --experimental-wasm-jspi), else the one whose waits block the worker
export function bundleName() {
    return typeof WebAssembly.Suspending === "function" ? "./lython-jspi.js" : "./lython.js";
}

export async function handle(ly, request, onOutput) {
    const code = request.code ?? "";
    switch (request.op) {
        case "run": {
            const session = new ly.Session();
            try {
                for (const [file, content] of Object.entries(request.files ?? {})) {
                    const problem = checkContent(file, content);
                    if (problem) {
                        // Session::addFile would take it (MemoryFileSystem::normalize accepts
                        // `../..`, api.cpp prefixes it with "/"): the run is not started
                        return { ok: false, output: `bad module name: ${file}: ${problem}`,
                                 error: `bad module name: ${file}`, status: 1 };
                    }
                    session.addFile(file, content);
                }
                session.setOutput(onOutput ? (stream, text) => onOutput(text) : null);
                if (ly.suspending) {
                    // `await js.fetch_text(url)`: the browser's fetch (CORS applies)
                    session.setCapabilities([...session.capabilities(), "network"]);
                }
                const r = await session.run(code, "main.py");
                // the traceback follows what the program wrote to stderr
                const output = r.stdout + r.stderr + r.error;
                return { ok: r.ok, output, error: r.error, status: r.status };
            } finally {
                session.delete();
            }
        }
        case "format":
        case "tokens":
        case "lowered":
        case "sema":
        case "ast":
        case "disassemble": {
            const r = ly[request.op](code);
            return { ok: r.ok, output: r.ok ? r.output : r.error, error: r.error, status: r.ok ? 0 : 1 };
        }
        default:
            return { ok: false, output: "", error: `unknown request: ${request.op}`, status: 1 };
    }
}
