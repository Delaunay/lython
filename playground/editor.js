// The code editor of the page: a textarea, replaced by Monaco (Python highlighting, line numbers)
// once it is loaded from the CDN. Without the network the page keeps the textarea
const version = "0.58.0";
const base = `https://cdn.jsdelivr.net/npm/monaco-editor@${version}/min/vs`;
// of loader.js: to update with the version
const integrity = "sha384-jwxunh5pHKFzi60XobDcwOM7qnk4lSGpdBU/hNn9pUGp+ZUpaHJqadNLRF2k+jPu";

function loadMonaco() {
    return new Promise((resolve, reject) => {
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
}

function textareaEditor(textarea, onRun) {
    textarea.addEventListener("keydown", (event) => {
        if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) {
            event.preventDefault();
            onRun();
        }
        if (event.key === "Tab") {
            event.preventDefault();
            textarea.setRangeText("    ", textarea.selectionStart, textarea.selectionEnd, "end");
        }
    });
    return {
        getValue: () => textarea.value,
        setValue: (code) => { textarea.value = code; },
    };
}

function monacoEditor(monaco, textarea, onRun) {
    const dark = window.matchMedia("(prefers-color-scheme: dark)");
    const theme = () => (dark.matches ? "vs-dark" : "vs");
    const focused = document.activeElement === textarea;
    const { selectionStart, selectionEnd } = textarea;

    const editor = monaco.editor.create(textarea.parentElement, {
        value: textarea.value,
        language: "python",
        theme: theme(),
        ariaLabel: "code",
        automaticLayout: true,
        fontSize: 14,
        insertSpaces: true,
        tabSize: 4,
        minimap: { enabled: false },
        scrollBeyondLastLine: false,
    });
    const model = editor.getModel();
    // the same line endings as the textarea, whatever the platform
    model.setEOL(monaco.editor.EndOfLineSequence.LF);
    dark.addEventListener("change", () => monaco.editor.setTheme(theme()));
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

// The editor in the place of `textarea`: usable at once, `onRun` is called on Ctrl+Enter
export function createEditor(textarea, code, onRun) {
    textarea.value = code;
    let current = textareaEditor(textarea, onRun);
    loadMonaco().then(
        (monaco) => { current = monacoEditor(monaco, textarea, onRun); },
    ).catch((e) => console.warn("no Monaco editor, using a textarea:", e));
    return {
        getValue: () => current.getValue(),
        setValue: (value) => current.setValue(value),
    };
}
