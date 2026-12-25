// The VM runs in this Web Worker: a long program does not freeze the page, and Stop terminates
// the worker. With JSPI (lython-jspi.js) the VM is suspended while the program waits
// (time.sleep, asyncio): the output is sent as it is printed ({id, chunk}); without it the waits
// block the worker and the output comes with the response
import { bundleName, handle } from "./core.js";

const bundle = bundleName();
const ready = import(bundle).then((module) => module.default());

// one request at a time (a run of the JSPI bundle returns while the program waits)
let queue = Promise.resolve();

self.onmessage = (event) => {
    const request = event.data;
    queue = queue.then(async () => {
        const ly = await ready;
        let response;
        try {
            response = await handle(ly, request, (chunk) => self.postMessage({ id: request.id, chunk }));
        } catch (e) {
            response = { ok: false, output: String(e), error: String(e), status: 1 };
        }
        self.postMessage({ id: request.id, ...response });
    });
};

ready.then(
    (ly) => self.postMessage({ ready: true, suspending: ly.suspending }),
    (e) => self.postMessage({ ready: false, error: String(e) }));
