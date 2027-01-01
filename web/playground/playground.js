// The page: an editor (editor.js), the requests are sent to the worker (worker.js),
// the errors of the code are shown below it as it is edited (checker.js)
//
// The editor shows one file at a time: main.py, the program itself, and the modules it can import
// (modules.js). The code and the modules are kept in the storage of the browser, and Share puts
// them in the address bar (a link, no server: the fragment is never sent).
import { createEditor, createOutput } from "./editor.js";
import { createChecker } from "./checker.js";
import { MAIN, createModules, encodeShare, decodeShare } from "./modules.js";

const output = createOutput(document.getElementById("output"));
const problems = document.getElementById("problems");
const status = document.getElementById("status");
const buttons = document.querySelectorAll("button[data-op]");
const stop = document.getElementById("stop");
const share = document.getElementById("share");
const fileSelect = document.getElementById("files");
const addModule = document.getElementById("add-module");
const delModule = document.getElementById("del-module");
const modulesStatus = document.getElementById("modules-status");

const example = `def fib(n):
    a, b = 0, 1
    for _ in range(n):
        a, b = b, a + b
    return a

print([fib(i) for i in range(15)])
`;

// the requests answered with Python code (shown in the read only editor)
const pythonOutputs = ["format", "lowered"];
// the requests answered with a JSON document (shown as text: the editor highlights Python)
const textOutputs = ["tokens", "ast"];

let worker = null;
let pending = null;
let next = 0;
let current = MAIN;      // the file the editor shows (its text is in `modules`)
let busy = false;        // a request goes on: the program of the page does not change

function save() {
    // a module the program made at run time is not kept: every run makes a new VM (api.cpp)
    try {
        localStorage.setItem("lython.code", modules.get(MAIN));
        localStorage.setItem("lython.files", JSON.stringify(modules.collect()));
    } catch (e) {}
}

// the address bar holds the program: a copy of it is a link that opens the same page
function updateAddress() {
    try {
        history.replaceState(null, "", encodeShare(modules.get(MAIN), modules.collect()));
    } catch (e) {}
}

function showFiles() {
    const paths = modules.paths();
    fileSelect.textContent = "";
    for (const path of paths) {
        const option = document.createElement("option");
        option.value = path;
        option.textContent = path === MAIN ? `${path} (program)` : path;
        fileSelect.append(option);
    }
    fileSelect.value = current;
    delModule.disabled = current === MAIN || busy;
}

function setBusy(value) {
    busy = value;
    for (const b of buttons) {
        b.disabled = value;
    }
    stop.disabled = !value;
    addModule.disabled = value;
    delModule.disabled = value || current === MAIN;
    fileSelect.disabled = value;
    share.disabled = value;
}

function note(text) {
    modulesStatus.textContent = text;
}

// The modules of the page, in the list of the editor. What the editor shows is one of them: the
// file selected below, main.py being the program itself
const modules = createModules(() => {
    save();
    showFiles();
}, note);

function select(path) {
    if (path === current || !modules.has(path)) {
        return;
    }
    modules.set(current, editor.getValue());
    current = path;
    editor.setValue(modules.get(path));
    showFiles();
    checker.check();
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
            if (msg.ok && pythonOutputs.includes(pending.op) && !textOutputs.includes(pending.op)) {
                output.showCode(msg.output);
            } else {
                output.showText(msg.output, !msg.ok);
            }
            status.textContent = `${pending.op}: ${msg.ok ? "ok" : "status " + msg.status} (${ms} ms)`;
            if (pending.op === "format" && msg.ok) {
                // the formatted file, the one the editor shows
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
    modules.set(current, editor.getValue());
    pending = { id: next++, op, start: performance.now() };
    setBusy(true);
    status.textContent = `${op}...`;
    if (op === "run") {
        output.showText("");
    }
    save();
    updateAddress();
    // a run always runs the program; the other operations work on the file the editor shows
    worker.postMessage({ id: pending.id, op,
                         code: op === "run" ? modules.get(MAIN) : editor.getValue(),
                         files: modules.collect() });
}

for (const b of buttons) {
    b.addEventListener("click", () => send(b.dataset.op));
}

// a program that does not end: the worker is killed and made again. The VM has no interrupt, so
// there is no other way to end a run that never yields; with JSPI a cooperative stop could be
// checked at the suspensions (src/wasm/api.cpp, JSHost::wait)
stop.addEventListener("click", () => {
    worker.terminate();
    pending = null;
    output.showText("stopped");
    start();
});

// the link: the code and the modules in the address bar, copied to the clipboard
share.addEventListener("click", async () => {
    save();
    const url = location.href.split("#")[0] + encodeShare(modules.get(MAIN), modules.collect());
    history.replaceState(null, "", url.slice(url.indexOf("#")));
    try {
        await navigator.clipboard.writeText(url);
        status.textContent = "the link is in the clipboard";
    } catch (e) {
        status.textContent = "copy failed, the link is in the address bar";
    }
});

fileSelect.addEventListener("change", () => select(fileSelect.value));

addModule.addEventListener("click", () => {
    const name = prompt("Name of the new module, imported by the program with `import <name>`:",
                        "helper.py");
    if (name === null) {
        return;
    }
    const path = name.trim();
    if (path === "") {
        return;
    }
    if (modules.add(path)) {
        select(path);
        note("");
    }
});

delModule.addEventListener("click", () => {
    if (current === MAIN || !modules.remove(current)) {
        return;
    }
    current = MAIN;
    editor.setValue(modules.get(MAIN));
    showFiles();
    checker.check();
});

let saved = null;
let savedFiles = null;
try {
    saved = localStorage.getItem("lython.code");
    savedFiles = JSON.parse(localStorage.getItem("lython.files") ?? "{}");
} catch (e) {}
const editor = createEditor(document.getElementById("code"), saved || example, () => {
    // Ctrl+Enter: like the button, nothing while the worker loads or runs
    if (stop.disabled) {
        send("run");
    }
}, () => {
    // what the editor shows belongs to the file it shows
    modules.set(current, editor.getValue());
    checker.edited();
});

problems.textContent = "checking...";
const checker = createChecker(() => editor.getValue(), (result) => {
    problems.textContent = result.output;
    problems.classList.toggle("error", !result.ok);
});

// a link beats the storage: the page it opens is the program of the link
const link = decodeShare(location.hash);
if (link) {
    if (typeof link.code === "string" && link.code !== "") {
        editor.setValue(link.code);
    }
    modules.load(link.files);
    current = MAIN;
    modules.set(MAIN, editor.getValue());
    save();
    // the link is now the state of the page: a copy of the address bar is not a 10 KB link
    history.replaceState(null, "", location.pathname + location.search);
    status.textContent = "loaded from the link";
} else {
    modules.load(savedFiles ?? {});
    modules.set(MAIN, editor.getValue());
    save();
}
showFiles();

start();
checker.check();
