#ifndef LYTHON_UTILITIES_ALLOCATOR_HEADER
#define LYTHON_UTILITIES_ALLOCATOR_HEADER

#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#ifdef __clang__
#define KWMETA(...) __attribute__((annotate(#__VA_ARGS__))) 
#else
#define KWMETA(...)
#endif


#include "utilities/metadata_1.h"
#include "logging/logging.h"

namespace lython {

void show_alloc_stats();

namespace meta {

// When type info is not available at compile time
// often when deleting a derived class
AllocationStat& get_stat(int class_id);

// the statistics of T, looked up once (the registry entries never move)
template <typename T>
AllocationStat& get_stat() {
    static AllocationStat& stat = get_stat(type_id<T>());
    return stat;
}
 
}  // namespace meta

// The allocations update the statistics of their type only when they are shown
// (--show-alloc-stats): three atomic additions per allocation and the lookups of the
// statistics are a large part of the time of a -O0 build. Set once at startup, before the
// threads
inline bool alloc_stats_enabled = false;

inline void show_alloc_stats_on_destroy(bool enabled) {
    alloc_stats_enabled                        = enabled;
    meta::TypeRegistry::instance().print_stats = enabled;
}

namespace device {

template <typename Device>
class DeviceAllocatorTrait {
    static void* malloc(std::size_t n) { return Device::malloc(n); }

    static bool free(void* ptr, std::size_t n) { return Device::free(ptr, n); }
};

#ifdef __CUDACC__
struct CUDA: public DeviceAllocatorTrait<CUDA> {
    void* malloc(std::size_t n);
    bool  free(void* ptr, std::size_t n);
};
#endif

struct CPU: public DeviceAllocatorTrait<CPU> {
    static void* malloc(std::size_t n);

    static bool free(void* ptr, std::size_t n);
};

}  // namespace device

inline void manual_free(meta::AllocationStat& stat, std::size_t n) {
    meta::AllocationStat::add(stat.deallocated, 1);
    meta::AllocationStat::add(stat.size_free, int(n));
}

inline void manual_free(int class_id, std::size_t n) {
    if (alloc_stats_enabled) {
        manual_free(meta::get_stat(class_id), n);
    }
}

template <typename T, typename Device>
class Allocator {
    public:
    using size_type       = std::size_t;
    using difference_type = std::ptrdiff_t;
    using pointer         = T*;
    using const_pointer   = const T*;
    using reference       = T&;
    using const_reference = const T&;
    using value_type      = T;

    template <typename _Tp1>
    struct rebind {
        using other = Allocator<_Tp1, Device>;
    };

    bool operator==(Allocator const&) const { return true; }

    bool operator!=(Allocator const& alloc) const { return !(*this == alloc); }

    // template <typename... Args>
    // static void construct(T *value, Args &&...args) {
    //     new ((void *)value) T(std::forward<Args>(args)...);
    // }

    static void deallocate(pointer p, std::size_t n) {
        if (alloc_stats_enabled) {
            manual_free(meta::get_stat<T>(), n);
        }
        Device::free(static_cast<void*>(p), n * sizeof(T));
    }

    static T* allocate(std::size_t n, const void* = nullptr) {
        // registered once (a flag, not a function local static: the registration can allocate
        // a T again; the builtins are not calls in a -O0 build, std::atomic's methods are)
        static bool registered = false;
        if (!__atomic_load_n(&registered, __ATOMIC_ACQUIRE)) {
            meta::register_type<T>(typeid(T).name());
            __atomic_store_n(&registered, true, __ATOMIC_RELEASE);
        }
        if (alloc_stats_enabled) {
            meta::AllocationStat& stat = meta::get_stat<T>();
            meta::AllocationStat::add(stat.allocated, 1);
            meta::AllocationStat::add(stat.size_alloc, int(n));
            stat.bytes.store(int(sizeof(T)), std::memory_order_relaxed);
        }
        return static_cast<T*>(Device::malloc(n * sizeof(T)));
    }

    Allocator() noexcept {}

    Allocator(const Allocator& a) noexcept {}

    template <class U>
    Allocator(const Allocator<U, Device>& a) noexcept {}

    ~Allocator() noexcept = default;
};

template <typename V>
using SharedPtr = std::shared_ptr<V>;

template <typename _Tp, typename... _Args>
inline SharedPtr<_Tp> make_shared(_Args&&... __args) {
    typedef typename std::remove_cv<_Tp>::type _Tp_nc;
    return std::allocate_shared<_Tp>(Allocator<_Tp_nc, device::CPU>(),
                                     std::forward<_Args>(__args)...);
}

template <typename V, typename ...Args>
using UniquePtr = std::unique_ptr<V, Args...>;

template <typename _Tp, typename... _Args>
inline UniquePtr<_Tp> make_unique(_Args&&... __args) {
    auto ptr = Allocator<_Tp, device::CPU>().allocate(1);
    return UniquePtr<_Tp>(new (ptr) _Tp(std::forward<_Args>(__args)...));
}

}

#endif
