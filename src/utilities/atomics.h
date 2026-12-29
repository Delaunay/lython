#pragma once

// Acquire loads / release stores of a plain variable, without a function call in a -O0 build
// (std::atomic's methods are calls there). gcc / clang: their builtins. MSVC (x86/x64, the
// default /volatile:ms): a volatile load is an acquire, a volatile store a release.
#if defined(_MSC_VER) && !defined(__clang__)
#    define LY_LOAD_ACQUIRE(x) (*static_cast<decltype(x) volatile*>(&(x)))
#    define LY_STORE_RELEASE(x, v) (*static_cast<decltype(x) volatile*>(&(x)) = (v))
#else
#    define LY_LOAD_ACQUIRE(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#    define LY_STORE_RELEASE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)
#endif
