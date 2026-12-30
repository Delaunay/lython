#include "os/stack.h"

#if defined(__EMSCRIPTEN__)
#    include <emscripten/stack.h>
#elif defined(__linux__)
#    include <pthread.h>
#endif

namespace lython {
namespace os {

StackBounds thread_stack() {
    StackBounds bounds;
#if defined(__EMSCRIPTEN__)
    // the stack of the wasm program (-sSTACK_SIZE) is in the linear memory, it grows down to
    // emscripten_stack_get_end()
    bounds.low  = reinterpret_cast<std::uintptr_t>(emscripten_stack_get_end());
    bounds.high = reinterpret_cast<std::uintptr_t>(emscripten_stack_get_base());
#elif defined(__linux__)
    pthread_attr_t attr;
    if (pthread_getattr_np(pthread_self(), &attr) == 0) {
        void*       addr = nullptr;
        std::size_t size = 0;
        if (pthread_attr_getstack(&attr, &addr, &size) == 0 && addr != nullptr) {
            bounds.low  = reinterpret_cast<std::uintptr_t>(addr);
            bounds.high = bounds.low + size;
        }
        pthread_attr_destroy(&attr);
    }
#endif
    return bounds;
}

std::uintptr_t stack_address() {
#if defined(__EMSCRIPTEN__)
    return static_cast<std::uintptr_t>(emscripten_stack_get_current());
#else
    return reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
#endif
}

}  // namespace os
}  // namespace lython
