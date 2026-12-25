//
// asyncio: the python code of the module (src/rvm/lib/asyncio.py), compiled when it is first
// imported (like abc)
//
// The coroutines are driven by tasks (Task._step sends to the coroutine, a Future it awaits
// wakes the task up) scheduled by an event loop whose timers are the ones of the loop of the VM
// (the _loop module, src/rvm/loop.h: libuv or the portable backend): asyncio.sleep(t) is a timer
// of the loop. The tasks awaiting a threads.Channel / threads.Thread (recv_async, send_async,
// join_async, to_thread) wait for a future the channel / thread wakes up by posting its id to the
// inbox of the loop (LoopInbox), from any thread (_wait_native, _channel_recv...).
//

#include "rvm/frozen.h"
#include "rvm/compiler.h"
#include "rvm/object.h"
#include "rvm/vm.h"

namespace lython {
namespace rvm {


TValue module_asyncio(VM& vm, TValue, CallArgs const&) {
    std::string error;
    Proto*      proto = compile_source(vm, frozen_source("asyncio"), "<frozen asyncio>", error);
    if (proto == nullptr) {
        vm.raise(vm.b.ImportError, "cannot compile module 'asyncio': " + error);
    }
    vm.protos.push_back(proto);
    Module* mod = vm.new_module("asyncio");
    Pin     pin(vm, {TValue::object(mod)});
    vm.call(TValue::object(vm.new_closure(proto, mod->globals)), {});
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
