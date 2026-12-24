// The VM runs in this Web Worker: a long program, time.sleep() or asyncio (its loop blocks
// while it waits for a timer) do not freeze the page, and Stop terminates the worker
import createLython from "./lython.js";
import { handle } from "./core.js";

const ready = createLython();

self.onmessage = async (event) => {
    const ly = await ready;
    let response;
    try {
        response = handle(ly, event.data);
    } catch (e) {
        response = { ok: false, output: String(e), error: String(e), status: 1 };
    }
    self.postMessage({ id: event.data.id, ...response });
};

ready.then(() => self.postMessage({ ready: true }));
