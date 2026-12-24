#pragma once

//
// MemoryView: python's memoryview without an interpreter
//
// A view of the memory of an Exporter (a ByteArray, an external region, any class implementing
// the buffer protocol of buffer.h) or of memory kept alive by an owner handle. Slicing and
// casting make new views of the same memory (zero copy); each view holds one export of its
// exporter until it is released (release(), or its destruction).
//
//  * items: format (B b c h H i I l L q Q n N f d ?), itemsize, shape, strides (any number of
//    dimensions, negative strides after a reversed slice)
//  * readonly views refuse writes (TypeError "cannot modify read-only memory")
//  * a released view raises ValueError "operation forbidden on released memoryview object"
//  * the lifetime: `keepalive` is any handle owning the exporter or the memory (a shared_ptr
//    to a ByteArray shared by two VMs, to a mapped file...): the view keeps it alive. Without
//    it the caller keeps the exporter alive while the view is not released.
//

#include "buffer/buffer.h"

#include <memory>
#include <string>
#include <vector>

namespace lython {
namespace buffer {

class MemoryView {
  public:
    // a released view
    MemoryView() = default;
    // a view of the whole buffer of `exporter` (one export until released)
    explicit MemoryView(Exporter& exporter, std::shared_ptr<void> keepalive = nullptr);
    // a view of the whole buffer of a shared exporter, kept alive by the view
    template <typename T>
    static MemoryView of(std::shared_ptr<T> exporter) {
        T& ref = *exporter;
        return MemoryView(ref, std::shared_ptr<void>(std::move(exporter)));
    }
    // a view of memory without an exporter (immutable bytes, a region whose owner is
    // `keepalive`): nothing counts the views, the memory must outlive them
    static MemoryView of_memory(uint8_t* data, std::size_t size, bool readonly,
                                std::shared_ptr<void> keepalive = nullptr);
    // adopt `view`, an export of `exporter` already acquired (exporter may be null)
    MemoryView(View view, Exporter* exporter, std::shared_ptr<void> keepalive);

    // copies share the memory: one more export
    MemoryView(MemoryView const& other);
    MemoryView& operator=(MemoryView const& other);
    MemoryView(MemoryView&& other) noexcept;
    MemoryView& operator=(MemoryView&& other) noexcept;
    ~MemoryView();

    // Lifetime
    // --------
    bool released() const { return released_; }
    // release the export (BufferError while buffers acquired from this view are held)
    void release();
    // forget the exporter without releasing the export (the exporter was destroyed)
    void detach();
    Exporter* exporter() const { return exporter_; }
    std::shared_ptr<void> const& keepalive() const { return keepalive_; }

    // the buffers acquired from this view (a consumer reading it), they block release()
    void        acquire_export() { exports_ += 1; }
    void        release_export() { exports_ -= 1; }
    std::size_t exports() const { return exports_; }

    // Attributes (ValueError on a released view)
    // ----------
    View const&                 view() const;
    std::string const&          format() const { return view().format; }
    std::size_t                 itemsize() const { return view().itemsize; }
    std::size_t                 ndim() const { return view().ndim(); }
    std::vector<int64_t> const& shape() const { return view().shape; }
    std::vector<int64_t> const& strides() const { return view().strides; }
    std::size_t                 nbytes() const { return view().len; }
    bool                        readonly() const { return view().readonly; }
    bool                        c_contiguous() const { return view().c_contiguous(); }
    bool                        f_contiguous() const { return view().f_contiguous(); }
    bool                        contiguous() const { return view().contiguous(); }
    // len(): shape[0] (TypeError "0-dim memory has no length")
    int64_t                     length() const;

    // Items
    // -----
    // the address of the item at a python index of a one dimensional view (IndexError "index out
    // of bounds on dimension 1", NotImplementedError "multi-dimensional sub-views are not
    // implemented", TypeError "invalid indexing of 0-dim memory")
    uint8_t* item(int64_t index) const;
    // one index per dimension (TypeError "cannot index 2-dimension view with 3-element tuple")
    uint8_t* item(std::vector<int64_t> const& indices) const;
    Scalar   get(int64_t index) const;
    Scalar   get(std::vector<int64_t> const& indices) const;
    void     set(int64_t index, Scalar const& value);
    void     set(std::vector<int64_t> const& indices, Scalar const& value);
    // the items in C order (tolist: shape() gives the nesting)
    std::vector<Scalar> items() const;

    // Views
    // -----
    // self[start:stop:step] along the first dimension (the slice resolved by adjust_slice)
    MemoryView slice(int64_t start, int64_t stop, int64_t step) const;
    // python's memoryview.cast(format, shape): shape null keeps one dimension
    MemoryView cast(std::string_view format, std::vector<int64_t> const* shape = nullptr) const;
    MemoryView toreadonly() const;
    // self[start:stop:step] = src (a one dimensional view, the same format and as many items:
    // ValueError "memoryview assignment: lvalue and rvalue have different structures")
    void assign(int64_t start, int64_t stop, int64_t step, View const& src);

    // Conversions
    // -----------
    std::string tobytes() const { return view().tobytes(); }
    std::string hex(std::string_view sep = {}, int64_t bytes_per_sep = 1) const;
    // the bytes hashed by hash(): a readonly view of a byte format (ValueError otherwise)
    std::string hash_bytes() const;

    // python's ==: the same shape and equal items (unpacked by their formats)
    static bool equal(View const& a, View const& b);
    bool        operator==(MemoryView const& other) const { return equal(view(), other.view()); }

  private:
    void check_released() const;
    void check_writable() const;
    // retain one more export of the exporter for a new view of it
    MemoryView derived(View view) const;

    View                  view_;
    Exporter*             exporter_ = nullptr;
    std::shared_ptr<void> keepalive_;
    bool                  released_ = true;
    std::size_t           exports_  = 0;
};

}  // namespace buffer
}  // namespace lython
