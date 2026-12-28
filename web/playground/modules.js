// The modules of the playground (the files a program can import) and the share link: no DOM here,
// so the node test (tests/wasm/playground_test.mjs) imports the same code as the page
//
//   files: an ordered {path: content}, `main.py` always first and never removed
//   encodeShare / decodeShare: the code and the modules in the URL fragment (#c=..., #f=...),
//       which a browser keeps out of the request (a static site has no backend to store them)

// the file the program runs
export const MAIN = "main.py";

// the caps: a share link is a URL, a program of 100 files is not a playground
export const maxFiles = 64;
export const maxContentSize = 64 * 1024;

// a module name: a relative posix path of `.py` / `.ly` files, no `..`, no absolute path. The VM
// would take any of them (MemoryFileSystem::normalize, src/rvm/loader.cpp) and `Session::addFile`
// (src/wasm/api.cpp) prefixes it with "/": the page rejects what it cannot mean
export function checkPath(path) {
    if (typeof path !== "string" || path.length === 0) {
        return "empty module name";
    }
    if (path.startsWith("/")) {
        return "absolute module name";
    }
    if (!path.endsWith(".py") && !path.endsWith(".ly")) {
        return "a module name ends in .py or .ly";
    }
    if (/[\\\x00-\x1f\x7f]/.test(path)) {
        return "a module name has no control character nor backslash";
    }
    for (const part of path.split("/")) {
        if (part === "" || part === "." || part === "..") {
            return "a module name has no empty, `.` nor `..` part";
        }
    }
    return null;
}

// the content of a module: text of at most maxContentSize bytes
export function checkContent(path, content) {
    const problem = checkPath(path);
    if (problem) {
        return problem;
    }
    if (typeof content !== "string") {
        return "not text";
    }
    if (content.length > maxContentSize) {
        return "more than 64 KB";
    }
    return null;
}

// the files to send with a request: the modules that can be given to Session::addFile
export function validFiles(files) {
    const out = {};
    for (const [path, content] of Object.entries(files ?? {})) {
        if (checkContent(path, content) === null) {
            out[path] = content;
        }
    }
    return out;
}

// The modules of the page: `onChange()` after every change, `note(text)` for what they cannot keep.
// `set(path, content)` is what the editor writes; the main file cannot be removed nor renamed
export function createModules(onChange, note) {
    const files = new Map([[MAIN, ""]]);

    function changed() {
        if (onChange) {
            onChange();
        }
    }

    function add(path) {
        const problem = checkPath(path);
        if (problem) {
            note(`module ${path}: ${problem}`);
            return false;
        }
        if (files.has(path)) {
            note(`module ${path} already exists`);
            return false;
        }
        if (files.size >= maxFiles) {
            note(`at most ${maxFiles} modules`);
            return false;
        }
        files.set(path, "");
        changed();
        return true;
    }

    function remove(path) {
        if (path === MAIN) {
            note("main.py is the program: it stays");
            return false;
        }
        if (!files.delete(path)) {
            note(`no module ${path}`);
            return false;
        }
        changed();
        return true;
    }

    function rename(from, to) {
        if (from === to) {
            return true;
        }
        if (from === MAIN || !files.has(from)) {
            note(`no module ${from}`);
            return false;
        }
        const problem = checkPath(to);
        if (problem) {
            note(`module ${to}: ${problem}`);
            return false;
        }
        if (files.has(to)) {
            note(`module ${to} already exists`);
            return false;
        }
        // the order of the list is kept
        const next = new Map();
        for (const [path, content] of files) {
            next.set(path === from ? to : path, content);
        }
        files.clear();
        for (const [path, content] of next) {
            files.set(path, content);
        }
        changed();
        return true;
    }

    // the files of a run: `main.py` is the code of the editor, not a module
    function collect(code) {
        const out = {};
        for (const [path, content] of files) {
            if (path === MAIN) {
                continue;
            }
            out[path] = content === "" ? code : content;
        }
        return out;
    }

    // the modules of a share link: what is over the caps is dropped, and said
    function load(entries) {
        files.clear();
        files.set(MAIN, "");
        let dropped = 0;
        for (const [path, content] of Object.entries(entries ?? {})) {
            if (path === MAIN) {
                continue;
            }
            const problem = checkContent(path, content);
            if (problem) {
                note(`module ${path} not kept: ${problem}`);
                continue;
            }
            if (files.size >= maxFiles) {
                dropped += 1;
                continue;
            }
            files.set(path, content);
        }
        if (dropped > 0) {
            note(`${dropped} module(s) not kept: at most ${maxFiles} modules`);
        }
        changed();
        return files.size - 1;
    }

    return {
        add,
        remove,
        rename,
        collect,
        load,
        has: (path) => files.has(path),
        get: (path) => files.get(path) ?? "",
        paths: () => [...files.keys()],
        // what the editor shows for `path`: the code of the editor for main.py, the module for the
        // others (a module the editor edited is kept here, so switching back and forth keeps it)
        content: (path, code) => (path === MAIN ? code : files.get(path) ?? ""),
        set: (path, content) => {
            if (!files.has(path)) {
                return false;
            }
            if (files.get(path) === content) {
                return false;
            }
            files.set(path, content);
            return true;
        },
    };
}

// --- the share link ---------------------------------------------------------------
// #c=<base64url of the utf-8 code>, &f=<base64url of the utf-8 JSON of the modules>. The fragment
// is never sent to a server: no backend, no expiry, nothing stored anywhere but the URL

function b64encode(text) {
    const bytes = new TextEncoder().encode(text);
    let binary = "";
    for (const byte of bytes) {
        binary += String.fromCharCode(byte);
    }
    return btoa(binary).replaceAll("+", "-").replaceAll("/", "_").replace(/=+$/, "");
}

function b64decode(value) {
    const text = value.replaceAll("-", "+").replaceAll("_", "/");
    const binary = atob(text + "=".repeat((4 - (text.length % 4)) % 4));
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; ++i) {
        bytes[i] = binary.charCodeAt(i);
    }
    return new TextDecoder().decode(bytes);
}

// The link of the page: `code` and `modules` ({path: content}), the modules of a link are the ones
// the page can send (the caps of the modules are checked). A share link of more than 8000
// characters is not a link: the code alone is kept and `note` says why
export function encodeShare(code, modules, note) {
    let out = `#c=${b64encode(code ?? "")}`;
    const files = validFiles(modules);
    if (Object.keys(files).length > 0) {
        const encoded = b64encode(JSON.stringify(files));
        if (out.length + encoded.length <= 8000) {
            out += `&f=${encoded}`;
        } else if (note) {
            note("the modules are too big for a share link: the link has the code only");
        }
    }
    return out;
}

// What a link holds: `{code, files}`, `files` only when the link has them. `null` when the
// fragment is not a playground link (the page then keeps what it has in the storage)
export function decodeShare(fragment) {
    const hash = (fragment ?? "").replace(/^#/, "");
    if (!hash) {
        return null;
    }
    const parts = new URLSearchParams(hash);
    const code = parts.get("c");
    if (code === null) {
        return null;
    }
    let decoded;
    try {
        decoded = b64decode(code);
    } catch (e) {
        return null;
    }
    const out = { code: decoded, files: {} };
    const files = parts.get("f");
    if (files !== null) {
        try {
            const parsed = JSON.parse(b64decode(files));
            if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
                for (const [path, content] of Object.entries(parsed)) {
                    if (checkContent(path, content) === null) {
                        out.files[path] = content;
                    }
                }
            }
        } catch (e) {
            // a broken `f=`: the code of the link is still good
        }
    }
    return out;
}