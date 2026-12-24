#pragma once

//
// Portable values: a VM value copied out of its VM
//
// A Portable is a tree of plain C++ data that owns no object of a VM: it can cross to another
// VM (another thread: threads.Channel, the arguments and the result of a threads.Thread) and,
// later, carry the values the compile time VM folds into the compiled code.
//
//     Portable p = to_portable(vm_a, value);      // on the thread of vm_a
//     TValue   v = from_portable(vm_b, p);        // on the thread of vm_b: a copy
//
// What can be copied: None, bool, int (any size), float, complex, str, bytes, bytearray,
// Ellipsis, tuple, list, dict, set, frozenset, nested. The values of the user subclasses of these
// types and every other object (functions, classes, instances...) are a TypeError. A container
// holding itself is a ValueError (the identity of the objects is not kept: a list held twice is
// copied twice).
//
// Two kinds of values are passed by reference instead:
//  * the memoryviews of shared memory (new_shared_region, threads.shared_buffer): the receiving
//    VM gets a memoryview of the same memory (same format, shape, strides, read only flag)
//  * the instances of native classes whose state is transferable (NativeState::wrap: a
//    threads.Channel, a threads.Thread): the receiving VM gets an instance on the same state
//
// Exceptions cross VMs as a PortableException: the module and qualified name of the class, its
// args (copied when they can be, else their str) and the formatted traceback.
//

#include "rvm/value.h"

#include <complex>
#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace lython {
namespace rvm {

// A memoryview of shared memory: the view (buf points into the region) and the region's owner
struct PortableView {
    buffer::View          view;
    std::shared_ptr<void> keepalive;
};

struct Portable {
    enum class Kind : uint8_t
    {
        None,
        Bool,       // int64
        Int,        // int64
        Long,       // BigInt
        Float,      // double
        Complex,    // complex<double>
        Str,        // string (utf-8)
        Bytes,      // string
        ByteArray,  // string
        Ellipsis,
        Tuple,      // items
        List,       // items
        Dict,       // items: key, value, key, value...
        Set,        // items
        FrozenSet,  // items
        View,       // PortableView: a memoryview of shared memory
        Native,     // NativeState: an object of a native class
    };

    using Items = std::vector<Portable>;
    using Data  = std::variant<std::monostate,
                              int64_t,
                              double,
                              std::complex<double>,
                              std::string,
                              lython::BigInt,
                              Items,
                              std::shared_ptr<PortableView>,
                              std::shared_ptr<NativeState>>;

    Kind kind = Kind::None;
    Data data;

    Portable() = default;
    Portable(Kind k, Data d): kind(k), data(std::move(d)) {}

    int64_t                  integer() const { return std::get<int64_t>(data); }
    double                   number() const { return std::get<double>(data); }
    std::string const&       text() const { return std::get<std::string>(data); }
    Items const&             items() const { return std::get<Items>(data); }
    Items&                   items() { return std::get<Items>(data); }

    // python's repr of the value (tests, error messages), without a VM
    std::string repr() const;
};

// a copy of `value` (TypeError / ValueError when it can not be copied, see above)
Portable to_portable(VM& vm, TValue value);

// the value in `vm` (new objects, the shared memory and native states are shared)
TValue from_portable(VM& vm, Portable const& value);

// An exception of a VM
struct PortableException {
    std::string module;    // the module of its class ("builtins" for the builtin exceptions)
    std::string qualname;  // the qualified name of its class
    std::string message;   // str(exc)
    Portable    args;      // exc.args (a tuple, each argument copied or its str when it can not be)
    std::string traceback;  // the text python prints for it when it is not caught
};

PortableException to_portable_exception(VM& vm, TValue exc);

// the exception in `vm`: the class is found in builtins or in an imported module (`__mp_main__`
// and `__main__` are the same module), called with the args; RuntimeError("module.qualname:
// message") when the class can not be found or made
TValue from_portable_exception(VM& vm, PortableException const& exc);

// Shared memory
// -------------
// a zeroed region of `size` bytes (16 bytes aligned) kept alive by the returned owner: the
// keepalive of the memoryviews of it (buffer::MemoryView::of_memory)
std::shared_ptr<void> new_shared_region(std::size_t size, uint8_t*& data);
// the owner of a region made by new_shared_region
bool is_shared_region(std::shared_ptr<void> const& owner);

}  // namespace rvm
}  // namespace lython
