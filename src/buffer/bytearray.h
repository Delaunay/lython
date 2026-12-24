#pragma once

//
// ByteArray: python's bytearray without an interpreter
//
//  * a mutable byte string over a Storage (owned and growable, or an external region of fixed
//    size: memory shared with another VM / thread, a mapped file...)
//  * an Exporter: views of it (MemoryView, memoryview.h) are counted, the operations that would
//    move the bytes (resize) raise BufferError while one is held; the operations that keep the
//    size (item / same size slice assignment, reverse) are allowed
//  * indexes and values are python's: negative indexes count from the end, the values are
//    checked to be in range(256)
//
// The errors are buffer::Error (python's exception kind and message).
//

#include "buffer/buffer.h"

#include <string>
#include <string_view>

namespace lython {
namespace buffer {

class ByteArray: public CountedExporter {
  public:
    ByteArray() = default;
    explicit ByteArray(std::string_view bytes): storage_(bytes) {}
    ByteArray(std::size_t size, uint8_t fill): storage_(size, fill) {}
    explicit ByteArray(Storage storage): storage_(std::move(storage)) {}

    // a bytearray of memory it does not own: fixed size, `owner` keeps the memory alive (it is
    // shared with the views of the bytearray)
    static ByteArray external(uint8_t* data, std::size_t size, bool readonly = false,
                              std::shared_ptr<void> owner = nullptr);

    // a copy owns its bytes and has no exports
    ByteArray(ByteArray const& other)            = default;
    ByteArray& operator=(ByteArray const& other);
    // a move takes the storage (an external one stays external); the moved from bytearray must
    // have no exports
    ByteArray(ByteArray&& other) noexcept: storage_(std::move(other.storage_)) {}
    ByteArray& operator=(ByteArray&& other) noexcept {
        storage_ = std::move(other.storage_);
        return *this;
    }

    // Access
    // ------
    std::size_t      size() const { return storage_.size(); }
    bool             empty() const { return storage_.empty(); }
    uint8_t*         data() { return storage_.data(); }
    uint8_t const*   data() const { return storage_.data(); }
    std::string_view view() const { return storage_.view(); }
    std::string      str() const { return std::string(view()); }
    Storage const&   storage() const { return storage_; }
    bool             readonly() const { return storage_.readonly(); }
    bool             is_external() const { return storage_.is_external(); }
    std::size_t      capacity() const { return storage_.capacity(); }

    // the byte at a python index (IndexError "bytearray index out of range")
    uint8_t get(int64_t index) const;
    void    set(int64_t index, int64_t value);

    // Mutation (python's methods)
    // --------
    void    append(int64_t value);
    void    extend(std::string_view bytes);
    void    insert(int64_t index, int64_t value);
    uint8_t pop(int64_t index = -1);
    void    remove(int64_t value);
    void    clear();
    void    reverse();
    // *= n
    void    repeat(int64_t n);
    void    resize(std::size_t size, uint8_t fill = 0);
    // self[start:stop:step] = bytes, the slice resolved by adjust_slice (an extended slice must
    // have as many items as `bytes`: ValueError)
    void    assign_slice(int64_t start, int64_t stop, int64_t step, std::string_view bytes);
    // del self[start:stop:step]
    void    delete_slice(int64_t start, int64_t stop, int64_t step);
    // replace the whole content (`bytes` may alias it)
    void    assign(std::string_view bytes);

    // Exporter
    // --------
    View acquire(bool writable) override;

    // a value of a bytearray item (ValueError "byte must be in range(0, 256)")
    static uint8_t check_byte(int64_t value);

  private:
    void check_resize(std::size_t new_size) const;
    void check_writable() const;
    // a python index of an item (IndexError with `what`)
    int64_t item_index(int64_t index, char const* what) const;

    Storage storage_;
};

}  // namespace buffer
}  // namespace lython
