#pragma once

// The compiler differences of lython, in one place (the system ones are os.h: posix.cpp /
// windows.cpp). gcc and clang: their builtins. MSVC: the same operations written portably.
// Macros, not functions: a function is a call in a -O0 build, and the VM's arithmetic uses them.

#include <cstdint>
#include <limits>
#include <type_traits>

#if defined(_MSC_VER) && !defined(__clang__)
#    define LY_MSVC 1
#else
#    define LY_MSVC 0
#endif

#if !LY_MSVC

// Acquire load / release store of a plain variable
#    define LY_LOAD_ACQUIRE(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#    define LY_STORE_RELEASE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

// a OP b into *r; true when the exact result does not fit (*r is then the wrapped value)
#    define LY_ADD_OVERFLOW __builtin_add_overflow
#    define LY_SUB_OVERFLOW __builtin_sub_overflow
#    define LY_MUL_OVERFLOW __builtin_mul_overflow

#    define LY_POPCOUNT64(x) __builtin_popcountll(x)

#else

#    include <intrin.h>

// x86 / x64 with /volatile:ms (MSVC's default there): a volatile load is an acquire, a store a release
#    define LY_LOAD_ACQUIRE(x) (*static_cast<decltype(x) volatile*>(&(x)))
#    define LY_STORE_RELEASE(x, v) (*static_cast<decltype(x) volatile*>(&(x)) = (v))

namespace lython {
namespace intrinsics {

template <typename T>
bool add_overflow(T a, T b, T* r) {
    static_assert(std::is_integral<T>::value, "integers only");
    using U = typename std::make_unsigned<T>::type;
    *r      = T(U(a) + U(b));
    if (std::is_signed<T>::value) {
        return (b > 0 && a > std::numeric_limits<T>::max() - b) ||
               (b < 0 && a < std::numeric_limits<T>::min() - b);
    }
    return U(*r) < U(a);
}

template <typename T>
bool sub_overflow(T a, T b, T* r) {
    static_assert(std::is_integral<T>::value, "integers only");
    using U = typename std::make_unsigned<T>::type;
    *r      = T(U(a) - U(b));
    if (std::is_signed<T>::value) {
        return (b < 0 && a > std::numeric_limits<T>::max() + b) ||
               (b > 0 && a < std::numeric_limits<T>::min() + b);
    }
    return U(b) > U(a);
}

template <typename T>
bool mul_overflow(T a, T b, T* r) {
    static_assert(std::is_integral<T>::value, "integers only");
    using U = typename std::make_unsigned<T>::type;
    *r      = T(U(a) * U(b));
    if (a == 0 || b == 0) {
        return false;
    }
    if (std::is_signed<T>::value) {
        constexpr T max = std::numeric_limits<T>::max();
        constexpr T min = std::numeric_limits<T>::min();
        if (a > 0) {
            return b > 0 ? a > max / b : b < min / a;
        }
        return b > 0 ? a < min / b : b < max / a;
    }
    return U(a) > U(std::numeric_limits<T>::max()) / U(b);
}

}  // namespace intrinsics
}  // namespace lython

#    define LY_ADD_OVERFLOW ::lython::intrinsics::add_overflow
#    define LY_SUB_OVERFLOW ::lython::intrinsics::sub_overflow
#    define LY_MUL_OVERFLOW ::lython::intrinsics::mul_overflow

#    define LY_POPCOUNT64(x) int(__popcnt64(uint64_t(x)))

#endif
