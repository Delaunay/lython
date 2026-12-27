// The page: an editor (editor.js), the requests are sent to the worker (worker.js),
// the errors of the code are shown below it as it is edited (checker.js)
import { createEditor, createOutput } from "./editor.js";
import { createChecker } from "./checker.js";

const output = createOutput(document.getElementById("output"));
const problems = document.getElementById("problems");
const status = document.getElementById("status");
const buttons = document.querySelectorAll("button[data-op]");
const stop = document.getElementById("stop");

const example = `def fib(n):
    a, b = 0, 1
    for _ in range(n):
        a, b = b, a + b
    return a

print([fib(i) for i in range(15)])
`;

// the requests answered with Python code
const pythonOutputs = ["format", "lowered"];

let worker = null;
let pending = null;
let next = 0;

function setBusy(busy) {
    for (const b of buttons) {
        b.disabled = busy;
    }
    stop.disabled = !busy;
}

function start() {
    worker = new Worker(new URL("./worker.js", import.meta.url), { type: "module" });
    setBusy(true);
    status.textContent = "loading...";
    worker.onmessage = (event) => {
        const msg = event.data;
        if (msg.ready !== undefined) {
            status.textContent = msg.ready ? (msg.suspending ? "ready" : "ready (no JSPI: the output comes at the end)")
                                           : "failed to load: " + msg.error;
            setBusy(!msg.ready);
            return;
        }
        // the output of a run, as it is printed (the JSPI bundle)
        if (pending && msg.id === pending.id && msg.chunk !== undefined) {
            output.append(msg.chunk);
            return;
        }
        if (pending && msg.id === pending.id) {
            const ms = (performance.now() - pending.start).toFixed(1);
            if (msg.ok && pythonOutputs.includes(pending.op)) {
                output.showCode(msg.output);
            } else {
                output.showText(msg.output, !msg.ok);
            }
            status.textContent = `${pending.op}: ${msg.ok ? "ok" : "status " + msg.status} (${ms} ms)`;
            if (pending.op === "format" && msg.ok) {
                editor.setValue(msg.output);
            }
            pending = null;
            setBusy(false);
        }
    };
    worker.onerror = (event) => {
        status.textContent = "worker error: " + event.message;
    };
}

function send(op) {
    pending = { id: next++, op, start: performance.now() };
    setBusy(true);
    status.textContent = `${op}...`;
    if (op === "run") {
        output.showText("");
    }
    try {
        localStorage.setItem("lython.code", editor.getValue());
    } catch (e) {}
    worker.postMessage({ id: pending.id, op, code: editor.getValue() });
}

for (const b of buttons) {
    b.addEventListener("click", () => send(b.dataset.op));
}

// a program that does not end: the worker is killed and made again
stop.addEventListener("click", () => {
    worker.terminate();
    pending = null;
    output.showText("stopped");
    start();
});

let saved = null;
try {
    saved = localStorage.getItem("lython.code");
} catch (e) {}
const editor = createEditor(document.getElementById("code"), saved || example, () => {
    // Ctrl+Enter: like the button, nothing while the worker loads or runs
    if (stop.disabled) {
        send("run");
    }
}, () => checker.edited());

problems.textContent = "checking...";
const checker = createChecker(() => editor.getValue(), (result) => {
    problems.textContent = result.output;
    problems.classList.toggle("error", !result.ok);
});

start();
checker.check();
