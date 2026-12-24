#include "buffer/bytearray.h"

#include <algorithm>

namespace lython {
namespace buffer {

ByteArray ByteArray::external(uint8_t* data, std::size_t size, bool readonly, std::shared_ptr<void> owner) {
    return ByteArray(Storage::external(data, size, readonly, std::move(owner)));
}

ByteArray& ByteArray::operator=(ByteArray const& other) {
    if (this != &other) {
        assign(other.view());
    }
    return *this;
}

uint8_t ByteArray::check_byte(int64_t value) {
    if (value < 0 || value > 255) {
        raise(ErrorKind::ValueError, "byte must be in range(0, 256)");
    }
    return uint8_t(value);
}

void ByteArray::check_resize(std::size_t new_size) const {
    if (new_size == size()) {
        return;
    }
    if (exports() > 0) {
        raise(ErrorKind::BufferError, "Existing exports of data: object cannot be re-sized");
    }
    if (storage_.is_external()) {
        raise(ErrorKind::BufferError, "external buffer: object cannot be re-sized");
    }
}

void ByteArray::check_writable() const {
    if (storage_.readonly()) {
        raise(ErrorKind::TypeError, "cannot modify read-only memory");
    }
}

int64_t ByteArray::item_index(int64_t index, char const* what) const {
    int64_t n = int64_t(size());
    if (index < 0) {
        index += n;
    }
    if (index < 0 || index >= n) {
        raise(ErrorKind::IndexError, what);
    }
    return index;
}

uint8_t ByteArray::get(int64_t index) const {
    return data()[item_index(index, "bytearray index out of range")];
}

void ByteArray::set(int64_t index, int64_t value) {
    uint8_t byte = check_byte(value);
    int64_t i    = item_index(index, "bytearray index out of range");
    check_writable();
    data()[i] = byte;
}

void ByteArray::append(int64_t value) {
    uint8_t byte = check_byte(value);
    check_writable();
    check_resize(size() + 1);
    storage_.resize(size() + 1, byte);
}

void ByteArray::extend(std::string_view bytes) {
    check_writable();
    check_resize(size() + bytes.size());
    storage_.splice(size(), 0, bytes);
}

void ByteArray::insert(int64_t index, int64_t value) {
    uint8_t byte = check_byte(value);
    int64_t n    = int64_t(size());
    if (index < 0) {
        index = std::max<int64_t>(index + n, 0);
    }
    index = std::min(index, n);
    check_writable();
    check_resize(size() + 1);
    char c = char(byte);
    storage_.splice(std::size_t(index), 0, std::string_view(&c, 1));
}

uint8_t ByteArray::pop(int64_t index) {
    if (empty()) {
        raise(ErrorKind::IndexError, "pop from empty bytearray");
    }
    int64_t i = item_index(index, "pop index out of range");
    check_writable();
    check_resize(size() - 1);
    uint8_t byte = data()[i];
    storage_.splice(std::size_t(i), 1, {});
    return byte;
}

void ByteArray::remove(int64_t value) {
    uint8_t     byte = check_byte(value);
    std::size_t pos  = view().find(char(byte));
    if (pos == std::string_view::npos) {
        raise(ErrorKind::ValueError, "value not found in bytearray");
    }
    check_writable();
    check_resize(size() - 1);
    storage_.splice(pos, 1, {});
}

void ByteArray::clear() {
    check_writable();
    check_resize(0);
    storage_.resize(0);
}

void ByteArray::reverse() {
    check_writable();
    std::reverse(data(), data() + size());
}

void ByteArray::repeat(int64_t n) {
    if (n <= 0 || empty()) {
        check_writable();
        check_resize(0);
        storage_.resize(0);
        return;
    }
    if (uint64_t(n) > uint64_t(INT64_MAX) / size()) {
        raise(ErrorKind::OverflowError, "repeated bytes are too long");
    }
    std::size_t total = size() * std::size_t(n);
    check_writable();
    check_resize(total);
    if (total == size()) {
        return;
    }
    std::size_t one = size();
    storage_.reserve(total);
    for (int64_t k = 1; k < n; k++) {
        storage_.splice(size(), 0, std::string_view(reinterpret_cast<char const*>(data()), one));
    }
}

void ByteArray::resize(std::size_t new_size, uint8_t fill) {
    check_writable();
    check_resize(new_size);
    storage_.resize(new_size, fill);
}

void ByteArray::assign(std::string_view bytes) {
    check_writable();
    check_resize(bytes.size());
    storage_.splice(0, size(), bytes);
}

void ByteArray::assign_slice(int64_t start, int64_t stop, int64_t step, std::string_view bytes) {
    int64_t n = adjust_slice(int64_t(size()), start, stop, step);
    check_writable();
    if (step == 1) {
        // a plain slice can change the size
        if (stop < start) {
            stop = start;
        }
        std::size_t new_size = size() - std::size_t(stop - start) + bytes.size();
        check_resize(new_size);
        storage_.splice(std::size_t(start), std::size_t(stop - start), bytes);
        return;
    }
    if (int64_t(bytes.size()) != n) {
        raise(ErrorKind::ValueError, "attempt to assign bytes of size " + std::to_string(bytes.size()) +
                                         " to extended slice of size " + std::to_string(n));
    }
    std::string copy(bytes);  // may alias the bytearray
    uint8_t*    p = data();
    for (int64_t k = 0; k < n; k++) {
        p[start + k * step] = uint8_t(copy[std::size_t(k)]);
    }
}

void ByteArray::delete_slice(int64_t start, int64_t stop, int64_t step) {
    int64_t n = adjust_slice(int64_t(size()), start, stop, step);
    if (n == 0) {
        return;
    }
    check_writable();
    check_resize(size() - std::size_t(n));
    if (step == 1) {
        storage_.splice(std::size_t(start), std::size_t(n), {});
        return;
    }
    if (step < 0) {
        // the same items, walked forward
        start = start + (n - 1) * step;
        step  = -step;
    }
    std::string kept;
    kept.reserve(size() - std::size_t(n));
    std::string_view v = view();
    for (int64_t i = 0; i < int64_t(v.size()); i++) {
        bool deleted = i >= start && (i - start) % step == 0 && (i - start) / step < n;
        if (!deleted) {
            kept += v[std::size_t(i)];
        }
    }
    storage_.splice(0, size(), kept);
}

View ByteArray::acquire(bool writable) {
    if (writable && storage_.readonly()) {
        raise(ErrorKind::BufferError, "Object is not writable.");
    }
    View v = View::bytes(data(), size(), storage_.readonly());
    retain();
    return v;
}

}  // namespace buffer
}  // namespace lython
