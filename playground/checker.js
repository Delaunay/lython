// The errors of the code (ly.sema: syntax, names, types), found again as it is edited. The checks
// have their own worker: they go on while a program runs, and Stop does not end them

// the pause in the typing (ms) that starts a check
const delay = 400;
// a check that takes longer (ms) is given up: its worker is killed
const limit = 10000;

// `getCode()` is the code to check, `show({ok, output})` is given the errors of the last edit.
// The worker is made by the first check, `edited()` asks for one once the typing pauses
export function createChecker(getCode, show) {
    let worker = null;
    let ready = false;
    let running = false;   // one check at a time
    let stale = false;     // edited since the running check was sent
    let typing = null;     // the timer of the pause
    let watchdog = null;
    let id = 0;

    function start() {
        ready = false;
        worker = new Worker(new URL("./worker.js", import.meta.url), { type: "module" });
        worker.onmessage = ({ data }) => {
            if (data.ready !== undefined) {
                if (data.ready) {
                    ready = true;
                    check();
                } else {
                    show({ ok: false, output: "failed to load: " + data.error });
                }
            } else if (data.id === id && data.chunk === undefined) {
                done(data);
            }
        };
        worker.onerror = (event) => {
            show({ ok: false, output: "worker error: " + event.message });
        };
    }

    function done(result) {
        clearTimeout(watchdog);
        running = false;
        if (stale) {
            check();
        } else if (typing === null) {
            show(result);
        }
    }

    function check() {
        if (worker === null) {
            start();
        }
        if (!ready) {
            return;     // checked once loaded
        }
        if (running) {
            stale = true;
            return;
        }
        running = true;
        stale = false;
        id += 1;
        worker.postMessage({ id, op: "sema", code: getCode() });
        watchdog = setTimeout(() => {
            worker.terminate();
            worker = null;
            done({ ok: false, output: "the check takes too long" });
        }, limit);
    }

    return {
        check,
        edited: () => {
            clearTimeout(typing);
            typing = setTimeout(() => {
                typing = null;
                check();
            }, delay);
        },
    };
}
