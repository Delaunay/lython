// The page: an editor, the requests are sent to the worker (worker.js)
const editor = document.getElementById("code");
const output = document.getElementById("output");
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
            output.textContent += msg.chunk;
            output.classList.remove("error");
            return;
        }
        if (pending && msg.id === pending.id) {
            const ms = (performance.now() - pending.start).toFixed(1);
            output.textContent = msg.output;
            output.classList.toggle("error", !msg.ok);
            status.textContent = `${pending.op}: ${msg.ok ? "ok" : "status " + msg.status} (${ms} ms)`;
            if (pending.op === "format" && msg.ok) {
                editor.value = msg.output;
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
        output.textContent = "";
    }
    try {
        localStorage.setItem("lython.code", editor.value);
    } catch (e) {}
    worker.postMessage({ id: pending.id, op, code: editor.value });
}

for (const b of buttons) {
    b.addEventListener("click", () => send(b.dataset.op));
}

// a program that does not end: the worker is killed and made again
stop.addEventListener("click", () => {
    worker.terminate();
    pending = null;
    output.textContent = "stopped";
    start();
});

editor.addEventListener("keydown", (event) => {
    if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) {
        event.preventDefault();
        if (!pending) {
            send("run");
        }
    }
    if (event.key === "Tab") {
        event.preventDefault();
        editor.setRangeText("    ", editor.selectionStart, editor.selectionEnd, "end");
    }
});

let saved = null;
try {
    saved = localStorage.getItem("lython.code");
} catch (e) {}
editor.value = saved || example;
start();
