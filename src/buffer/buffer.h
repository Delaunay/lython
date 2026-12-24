#pragma once

//
// Buffers: byte storage and the buffer protocol, reusable without a VM
//
//  * `Error`: the errors of the buffer operations, with python's exception kind and message
//  * `Storage`: the bytes of a buffer, owned (growable) or external (memory the buffer does not
//    own: a mapped file, a region shared between threads; kept alive by an owner handle)
//  * `Format` / `Scalar`: the struct-like item formats of a buffer (B b c h H i I l L q Q n N
//    f d ?) and the values they hold
//  * `View` / `Exporter`: python's Py_buffer and getbuffer / releasebuffer. An exporter counts
//    its exports (a resize is refused while one is held)
//
// ByteArray (bytearray.h) and MemoryView (memoryview.h) are built on them, bytes_ops.h holds the
// algorithms of python's bytes methods. There is no global state: the export counts are atomic,
// a buffer can be read by several threads (writes need the caller's synchronisation).
//

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lython {
namespace buffer {

// The python exception an error maps to
enum class ErrorKind : uint8_t
{
    BufferError,
    ValueError,
    IndexError,
    TypeError,
    OverflowError,
    NotImplementedError,
};

struct Error: public std::exception {
    Error(ErrorKind kind, std::string message): kind(kind), message(std::move(message)) {}

    const char* what() const noexcept override { return message.c_str(); }

    ErrorKind   kind;
    std::string message;
};

[[noreturn]] void raise(ErrorKind kind, std::string message);

// python's slice.indices(): start / stop / step of a slice of a sequence of `length` items
// (step != 0), returns the number of items of the slice
int64_t adjust_slice(int64_t length, int64_t& start, int64_t& stop, int64_t step);
// the start / end arguments of find, count, startswith... (ADJUST_INDICES of CPython)
void adjust_indices(int64_t length, int64_t& start, int64_t& end);

// =============================================================================
// Storage
// =============================================================================

// The bytes of a buffer. Owned storage grows; external storage is a fixed region of memory the
// storage does not own: `owner` (any handle: a shared_ptr to the mapping, the shared region of
// two VMs...) keeps it alive as long as a storage or a view of it exists.
class Storage {
  public:
    Storage() = default;
    explicit Storage(std::string_view bytes);
    Storage(std::size_t size, uint8_t fill);

    static Storage external(uint8_t* data, std::size_t size, bool readonly, std::shared_ptr<void> owner);

    // a copy owns its bytes (the copy of an external storage too)
    Storage(Storage const& other);
    Storage& operator=(Storage const& other);
    Storage(Storage&& other) noexcept            = default;
    Storage& operator=(Storage&& other) noexcept = default;

    uint8_t*         data() { return external_ ? external_ : bytes_.data(); }
    uint8_t const*   data() const { return external_ ? external_ : bytes_.data(); }
    std::size_t      size() const { return external_ ? external_size_ : bytes_.size(); }
    std::size_t      capacity() const { return external_ ? external_size_ : bytes_.capacity(); }
    bool             empty() const { return size() == 0; }
    bool             is_external() const { return external_ != nullptr || owner_ != nullptr; }
    bool             readonly() const { return readonly_; }
    std::string_view view() const { return {reinterpret_cast<char const*>(data()), size()}; }

    std::shared_ptr<void> const& owner() const { return owner_; }

    // the resizing operations (BufferError on external storage)
    void resize(std::size_t size, uint8_t fill = 0);
    void reserve(std::size_t size);
    // replace the bytes [pos, pos + count) by `bytes` (may alias the storage)
    void splice(std::size_t pos, std::size_t count, std::string_view bytes);

  private:
    void check_resizable() const;

    std::vector<uint8_t>  bytes_;
    uint8_t*              external_      = nullptr;
    std::size_t           external_size_ = 0;
    bool                  readonly_      = false;
    std::shared_ptr<void> owner_;
};

// =============================================================================
// Formats
// =============================================================================

// A native single character format of the struct module ('@' prefix allowed)
struct Format {
    enum class Kind : uint8_t
    {
        Signed,
        Unsigned,
        Float,
        Bool,
        Char,  // 'c': a bytes object of length 1
    };

    char        code     = 'B';
    Kind        kind     = Kind::Unsigned;
    std::size_t itemsize = 1;

    // false when the format is not supported
    static bool parse(std::string_view format, Format& out);
    static Format byte() { return Format(); }

    // b, B, c: the formats a cast can convert from / to any other
    bool is_byte() const { return code == 'B' || code == 'b' || code == 'c'; }
    std::string str() const { return std::string(1, code); }
};

// The value of an item of a buffer
struct Scalar {
    enum class Kind : uint8_t
    {
        Int,    // i
        UInt,   // u: above INT64_MAX (Q, L, N formats)
        Float,  // f
        Bool,   // b
        Char,   // c: one byte
    };

    Kind kind = Kind::Int;
    union {
        int64_t  i;
        uint64_t u;
        double   f;
        bool     b;
        uint8_t  c;
    };

    Scalar(): i(0) {}

    static Scalar integer(int64_t v) {
        Scalar s;
        s.i = v;
        return s;
    }
    static Scalar unsigned_integer(uint64_t v) {
        if (v <= uint64_t(INT64_MAX)) {
            return integer(int64_t(v));
        }
        Scalar s;
        s.kind = Kind::UInt;
        s.u    = v;
        return s;
    }
    static Scalar number(double v) {
        Scalar s;
        s.kind = Kind::Float;
        s.f    = v;
        return s;
    }
    static Scalar boolean(bool v) {
        Scalar s;
        s.kind = Kind::Bool;
        s.i    = 0;
        s.b    = v;
        return s;
    }
    static Scalar character(uint8_t v) {
        Scalar s;
        s.kind = Kind::Char;
        s.i    = 0;
        s.c    = v;
        return s;
    }

    // python's == of the values (1 == 1.0 == True, b'a' != 97)
    bool operator==(Scalar const& other) const;
    bool operator!=(Scalar const& other) const { return !(*this == other); }
};

// the item at `p` (unaligned access is fine)
Scalar unpack(Format const& format, uint8_t const* p);
// write `value` at `p`: TypeError "memoryview: invalid type for format 'h'" when the value has
// the wrong type, ValueError "memoryview: invalid value for format 'h'" when it is out of range
void pack(Format const& format, uint8_t* p, Scalar const& value);

// =============================================================================
// The buffer protocol
// =============================================================================

// python's Py_buffer: `buf` points to the first item (with negative strides, the last bytes
// of the memory come first), `len` is the number of bytes of the items
struct View {
    uint8_t*             buf      = nullptr;
    std::size_t          len      = 0;
    std::size_t          itemsize = 1;
    bool                 readonly = true;
    std::string          format   = "B";
    std::vector<int64_t> shape;    // ndim = shape.size(), () for a scalar
    std::vector<int64_t> strides;  // in bytes

    // a one dimensional view of bytes
    static View bytes(uint8_t* data, std::size_t size, bool readonly);

    std::size_t ndim() const { return shape.size(); }
    int64_t     count() const;  // the number of items: product(shape)
    bool        c_contiguous() const;
    bool        f_contiguous() const;
    bool        contiguous() const { return c_contiguous() || f_contiguous(); }
    Format      parsed_format() const;

    // the strides of a C contiguous view of this shape
    void set_c_strides();
    // the address of the item at the given indices (one per dimension, in range)
    uint8_t* item(int64_t const* indices) const;
    // the items in C order (row major), as bytes
    std::string tobytes() const;
    void        copy_to(uint8_t* out) const;
    // calls fn(pointer) for each item in C order
    template <typename Fn>
    void for_each(Fn&& fn) const;
};

// An object whose memory can be viewed (python's bf_getbuffer / bf_releasebuffer). Each
// successful acquire() or retain() must be matched by a release().
class Exporter {
  public:
    virtual ~Exporter() = default;

    // a view of the whole buffer, counted as an export. writable: the consumer will write
    // (BufferError "Object is not writable." when the buffer is read only)
    virtual View acquire(bool writable) = 0;
    // one more export of a view acquired before (a copy or a slice of it)
    virtual void retain() = 0;
    virtual void release() = 0;
    virtual std::size_t exports() const = 0;
};

// An exporter counting its exports (atomically: views can be released by another thread)
class CountedExporter: public Exporter {
  public:
    void        retain() override { exports_.fetch_add(1, std::memory_order_relaxed); }
    void        release() override { exports_.fetch_sub(1, std::memory_order_acq_rel); }
    std::size_t exports() const override { return exports_.load(std::memory_order_acquire); }

  protected:
    CountedExporter() = default;
    // the counts are not copied: a copy is a new buffer without views
    CountedExporter(CountedExporter const&) {}
    CountedExporter& operator=(CountedExporter const&) { return *this; }

  private:
    std::atomic<std::size_t> exports_{0};
};

template <typename Fn>
void View::for_each(Fn&& fn) const {
    std::size_t n = ndim();
    if (n == 0) {
        fn(buf);
        return;
    }
    for (int64_t d: shape) {
        if (d == 0) {
            return;
        }
    }
    std::vector<int64_t> index(n, 0);
    while (true) {
        fn(item(index.data()));
        std::size_t d = n;
        while (d > 0) {
            d -= 1;
            index[d] += 1;
            if (index[d] < shape[d]) {
                break;
            }
            index[d] = 0;
            if (d == 0) {
                return;
            }
        }
    }
}

}  // namespace buffer
}  // namespace lython
