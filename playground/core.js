// The requests of the playground, answered with the lython module (lython.js): shared by the
// Web Worker (worker.js) and the node test (tests/wasm/playground_test.mjs)
//
//   request:  {op: "run" | "format" | "tokens" | "lowered" | "disassemble", code, files}
//   response: {ok, output, error, status}
//
// `files` ({path: content}) are the modules the program can import.

export function handle(ly, request) {
    const code = request.code ?? "";
    switch (request.op) {
        case "run": {
            const session = new ly.Session();
            try {
                for (const [file, content] of Object.entries(request.files ?? {})) {
                    session.addFile(file, content);
                }
                const r = session.run(code, "main.py");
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
        case "disassemble": {
            const r = ly[request.op](code);
            return { ok: r.ok, output: r.ok ? r.output : r.error, error: r.error, status: r.ok ? 0 : 1 };
        }
        default:
            return { ok: false, output: "", error: `unknown request: ${request.op}`, status: 1 };
    }
}
