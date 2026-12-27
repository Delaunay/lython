// The code of the page, in Monaco (Python highlighting, line numbers) once it is loaded from the
// CDN: the editor and the Python outputs. Without the network the page keeps a textarea and a pre
const version = "0.58.0";
const base = `https://cdn.jsdelivr.net/npm/monaco-editor@${version}/min/vs`;
// of loader.js: to update with the version
const integrity = "sha384-jwxunh5pHKFzi60XobDcwOM7qnk4lSGpdBU/hNn9pUGp+ZUpaHJqadNLRF2k+jPu";

const loading = new Promise((resolve, reject) => {
    const script = document.createElement("script");
    script.src = `${base}/loader.js`;
    script.integrity = integrity;
    script.crossOrigin = "anonymous";
    script.onerror = () => reject(new Error(`cannot load ${script.src}`));
    script.onload = () => {
        window.require.config({ paths: { vs: base } });
        window.require(["vs/editor/editor.main"], () => resolve(window.monaco), reject);
    };
    document.head.append(script);
});

const dark = window.matchMedia("(prefers-color-scheme: dark)");
const theme = () => (dark.matches ? "vs-dark" : "vs");

// what the editor and the outputs have in common
function options() {
    return {
        language: "python",
        theme: theme(),
        automaticLayout: true,
        fontSize: 14,
        minimap: { enabled: false },
        scrollBeyondLastLine: false,
    };
}

loading.then(
    (monaco) => dark.addEventListener("change", () => monaco.editor.setTheme(theme())),
    (e) => console.warn("no Monaco editor, using plain text:", e));

function textareaEditor(textarea, onRun, onEdit) {
    textarea.addEventListener("input", onEdit);
    textarea.addEventListener("keydown", (event) => {
        if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) {
            event.preventDefault();
            onRun();
        }
        if (event.key === "Tab") {
            event.preventDefault();
            textarea.setRangeText("    ", textarea.selectionStart, textarea.selectionEnd, "end");
            onEdit();     // no input event for a change made by a script
        }
    });
    return {
        getValue: () => textarea.value,
        setValue: (code) => { textarea.value = code; onEdit(); },
    };
}

function monacoEditor(monaco, textarea, onRun, onEdit) {
    const focused = document.activeElement === textarea;
    const { selectionStart, selectionEnd } = textarea;

    const editor = monaco.editor.create(textarea.parentElement, {
        ...options(),
        value: textarea.value,
        ariaLabel: "code",
        insertSpaces: true,
        tabSize: 4,
    });
    const model = editor.getModel();
    // the same line endings as the textarea, whatever the platform
    model.setEOL(monaco.editor.EndOfLineSequence.LF);
    model.onDidChangeContent(onEdit);
    editor.addCommand(monaco.KeyMod.CtrlCmd | monaco.KeyCode.Enter, onRun);

    // what was being typed goes on in the new editor
    textarea.hidden = true;
    editor.setSelection(monaco.Range.fromPositions(model.getPositionAt(selectionStart),
                                                   model.getPositionAt(selectionEnd)));
    if (focused) {
        editor.focus();
    }
    return {
        getValue: () => model.getValue(monaco.editor.EndOfLinePreference.LF),
        // an edit, not model.setValue: Ctrl+Z gives back the code from before Format
        setValue: (code) => {
            editor.pushUndoStop();
            editor.executeEdits("playground", [{ range: model.getFullModelRange(), text: code }]);
            editor.pushUndoStop();
        },
    };
}

// The editor in the place of `textarea`: usable at once, `onRun` is called on Ctrl+Enter,
// `onEdit` on every change of the code
export function createEditor(textarea, code, onRun, onEdit) {
    textarea.value = code;
    let current = textareaEditor(textarea, onRun, onEdit);
    loading.then((monaco) => { current = monacoEditor(monaco, textarea, onRun, onEdit); }, () => {});
    return {
        getValue: () => current.getValue(),
        setValue: (value) => current.setValue(value),
    };
}

// The output in the place of `pre`: text, or Python code in a read only Monaco
export function createOutput(pre) {
    const host = document.createElement("div");
    host.className = "code";
    host.hidden = true;
    pre.after(host);
    let monaco = null;
    let view = null;
    loading.then((m) => { monaco = m; }, () => {});

    function showText(text, error = false) {
        host.hidden = true;
        pre.hidden = false;
        pre.textContent = text;
        pre.classList.toggle("error", error);
    }
    return {
        showText,
        append: (text) => { pre.textContent += text; },
        showCode: (code) => {
            if (!monaco) {
                showText(code);
                return;
            }
            pre.hidden = true;
            host.hidden = false;
            view ??= monaco.editor.create(host, { ...options(), ariaLabel: "output", readOnly: true });
            view.setValue(code);
        },
    };
}
