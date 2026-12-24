#include "buffer/buffer.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace lython {
namespace buffer {

void raise(ErrorKind kind, std::string message) { throw Error(kind, std::move(message)); }

int64_t adjust_slice(int64_t length, int64_t& start, int64_t& stop, int64_t step) {
    // PySlice_AdjustIndices
    if (start < 0) {
        start += length;
        if (start < 0) {
            start = step < 0 ? -1 : 0;
        }
    } else if (start >= length) {
        start = step < 0 ? length - 1 : length;
    }
    if (stop < 0) {
        stop += length;
        if (stop < 0) {
            stop = step < 0 ? -1 : 0;
        }
    } else if (stop >= length) {
        stop = step < 0 ? length - 1 : length;
    }
    if (step < 0) {
        if (stop < start) {
            return (start - stop - 1) / (-step) + 1;
        }
    } else if (start < stop) {
        return (stop - start - 1) / step + 1;
    }
    return 0;
}

void adjust_indices(int64_t length, int64_t& start, int64_t& end) {
    if (end > length) {
        end = length;
    } else if (end < 0) {
        end += length;
        if (end < 0) {
            end = 0;
        }
    }
    if (start < 0) {
        start += length;
        if (start < 0) {
            start = 0;
        }
    }
}

// =============================================================================
// Storage
// =============================================================================

Storage::Storage(std::string_view bytes): bytes_(bytes.begin(), bytes.end()) {}

Storage::Storage(std::size_t size, uint8_t fill): bytes_(size, fill) {}

Storage Storage::external(uint8_t* data, std::size_t size, bool readonly, std::shared_ptr<void> owner) {
    Storage s;
    s.external_      = data;
    s.external_size_ = size;
    s.readonly_      = readonly;
    s.owner_         = std::move(owner);
    if (s.external_ == nullptr && s.owner_ == nullptr) {
        // an empty external region: keep it external (not resizable)
        s.owner_ = std::make_shared<int>(0);
    }
    return s;
}

Storage::Storage(Storage const& other) {
    std::string_view v = other.view();
    bytes_.assign(v.begin(), v.end());
}

Storage& Storage::operator=(Storage const& other) {
    if (this != &other) {
        std::string_view v = other.view();
        std::vector<uint8_t> copy(v.begin(), v.end());
        bytes_         = std::move(copy);
        external_      = nullptr;
        external_size_ = 0;
        readonly_      = false;
        owner_.reset();
    }
    return *this;
}

void Storage::check_resizable() const {
    if (is_external()) {
        raise(ErrorKind::BufferError, "external buffer: object cannot be re-sized");
    }
}

void Storage::resize(std::size_t size, uint8_t fill) {
    if (size == this->size()) {
        return;
    }
    check_resizable();
    bytes_.resize(size, fill);
}

void Storage::reserve(std::size_t size) {
    if (!is_external()) {
        bytes_.reserve(size);
    }
}

void Storage::splice(std::size_t pos, std::size_t count, std::string_view bytes) {
    if (count == bytes.size()) {
        if (!bytes.empty()) {
            std::memmove(data() + pos, bytes.data(), bytes.size());
        }
        return;
    }
    check_resizable();
    // `bytes` may point into the storage: copy it before moving the tail
    std::string copy(bytes);
    bytes_.erase(bytes_.begin() + int64_t(pos), bytes_.begin() + int64_t(pos + count));
    bytes_.insert(bytes_.begin() + int64_t(pos), copy.begin(), copy.end());
}

// =============================================================================
// Formats
// =============================================================================

bool Format::parse(std::string_view format, Format& out) {
    if (!format.empty() && format[0] == '@') {
        format.remove_prefix(1);
    }
    if (format.size() != 1) {
        return false;
    }
    Format f;
    f.code = format[0];
    switch (f.code) {
    case 'b': f.kind = Kind::Signed; f.itemsize = 1; break;
    case 'B': f.kind = Kind::Unsigned; f.itemsize = 1; break;
    case 'c': f.kind = Kind::Char; f.itemsize = 1; break;
    case '?': f.kind = Kind::Bool; f.itemsize = sizeof(bool); break;
    case 'h': f.kind = Kind::Signed; f.itemsize = sizeof(short); break;
    case 'H': f.kind = Kind::Unsigned; f.itemsize = sizeof(short); break;
    case 'i': f.kind = Kind::Signed; f.itemsize = sizeof(int); break;
    case 'I': f.kind = Kind::Unsigned; f.itemsize = sizeof(int); break;
    case 'l': f.kind = Kind::Signed; f.itemsize = sizeof(long); break;
    case 'L': f.kind = Kind::Unsigned; f.itemsize = sizeof(long); break;
    case 'q': f.kind = Kind::Signed; f.itemsize = sizeof(long long); break;
    case 'Q': f.kind = Kind::Unsigned; f.itemsize = sizeof(long long); break;
    case 'n': f.kind = Kind::Signed; f.itemsize = sizeof(std::ptrdiff_t); break;
    case 'N': f.kind = Kind::Unsigned; f.itemsize = sizeof(std::size_t); break;
    case 'f': f.kind = Kind::Float; f.itemsize = sizeof(float); break;
    case 'd': f.kind = Kind::Float; f.itemsize = sizeof(double); break;
    default: return false;
    }
    out = f;
    return true;
}

namespace {

int64_t load_signed(uint8_t const* p, std::size_t size) {
    switch (size) {
    case 1: return int8_t(*p);
    case 2: {
        int16_t v;
        std::memcpy(&v, p, 2);
        return v;
    }
    case 4: {
        int32_t v;
        std::memcpy(&v, p, 4);
        return v;
    }
    default: {
        int64_t v;
        std::memcpy(&v, p, 8);
        return v;
    }
    }
}

uint64_t load_unsigned(uint8_t const* p, std::size_t size) {
    switch (size) {
    case 1: return *p;
    case 2: {
        uint16_t v;
        std::memcpy(&v, p, 2);
        return v;
    }
    case 4: {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return v;
    }
    default: {
        uint64_t v;
        std::memcpy(&v, p, 8);
        return v;
    }
    }
}

void store(uint8_t* p, uint64_t bits, std::size_t size) {
    switch (size) {
    case 1: *p = uint8_t(bits); break;
    case 2: {
        uint16_t v = uint16_t(bits);
        std::memcpy(p, &v, 2);
        break;
    }
    case 4: {
        uint32_t v = uint32_t(bits);
        std::memcpy(p, &v, 4);
        break;
    }
    default: std::memcpy(p, &bits, 8); break;
    }
}

[[noreturn]] void invalid(char const* what, Format const& format) {
    raise(std::string(what) == "type" ? ErrorKind::TypeError : ErrorKind::ValueError,
          std::string("memoryview: invalid ") + what + " for format '" + format.code + "'");
}

}  // namespace

Scalar unpack(Format const& format, uint8_t const* p) {
    switch (format.kind) {
    case Format::Kind::Signed: return Scalar::integer(load_signed(p, format.itemsize));
    case Format::Kind::Unsigned: return Scalar::unsigned_integer(load_unsigned(p, format.itemsize));
    case Format::Kind::Bool: return Scalar::boolean(*p != 0);
    case Format::Kind::Char: return Scalar::character(*p);
    case Format::Kind::Float:
        if (format.itemsize == sizeof(float)) {
            float v;
            std::memcpy(&v, p, sizeof(float));
            return Scalar::number(double(v));
        } else {
            double v;
            std::memcpy(&v, p, sizeof(double));
            return Scalar::number(v);
        }
    }
    return Scalar();
}

void pack(Format const& format, uint8_t* p, Scalar const& value) {
    switch (format.kind) {
    case Format::Kind::Signed:
    case Format::Kind::Unsigned: {
        if (value.kind == Scalar::Kind::Float || value.kind == Scalar::Kind::Char) {
            invalid("type", format);
        }
        unsigned bits = unsigned(format.itemsize * 8);
        if (value.kind == Scalar::Kind::UInt) {
            if (format.kind == Format::Kind::Signed || bits < 64) {
                invalid("value", format);
            }
            store(p, value.u, format.itemsize);
            return;
        }
        int64_t v = value.kind == Scalar::Kind::Bool ? int64_t(value.b) : value.i;
        if (format.kind == Format::Kind::Signed) {
            if (bits < 64) {
                int64_t lo = -(int64_t(1) << (bits - 1));
                int64_t hi = (int64_t(1) << (bits - 1)) - 1;
                if (v < lo || v > hi) {
                    invalid("value", format);
                }
            }
        } else {
            if (v < 0 || (bits < 64 && uint64_t(v) >= (uint64_t(1) << bits))) {
                invalid("value", format);
            }
        }
        store(p, uint64_t(v), format.itemsize);
        return;
    }
    case Format::Kind::Bool: {
        bool b = false;
        switch (value.kind) {
        case Scalar::Kind::Int: b = value.i != 0; break;
        case Scalar::Kind::UInt: b = value.u != 0; break;
        case Scalar::Kind::Float: b = value.f != 0; break;
        case Scalar::Kind::Bool: b = value.b; break;
        case Scalar::Kind::Char: b = true; break;  // a non empty bytes is true
        }
        *p = uint8_t(b);
        return;
    }
    case Format::Kind::Char:
        if (value.kind != Scalar::Kind::Char) {
            invalid("type", format);
        }
        *p = value.c;
        return;
    case Format::Kind::Float: {
        double d = 0;
        switch (value.kind) {
        case Scalar::Kind::Int: d = double(value.i); break;
        case Scalar::Kind::UInt: d = double(value.u); break;
        case Scalar::Kind::Float: d = value.f; break;
        case Scalar::Kind::Bool: d = value.b ? 1 : 0; break;
        case Scalar::Kind::Char: invalid("type", format);
        }
        if (format.itemsize == sizeof(float)) {
            if (std::isfinite(d) && std::fabs(d) > double(std::numeric_limits<float>::max())) {
                raise(ErrorKind::OverflowError, "float too large to pack with f format");
            }
            float f = float(d);
            std::memcpy(p, &f, sizeof(float));
        } else {
            std::memcpy(p, &d, sizeof(double));
        }
        return;
    }
    }
}

bool Scalar::operator==(Scalar const& other) const {
    if (kind == Kind::Char || other.kind == Kind::Char) {
        return kind == other.kind && c == other.c;
    }
    if (kind == Kind::Float || other.kind == Kind::Float) {
        auto to_double = [](Scalar const& s) {
            switch (s.kind) {
            case Kind::Int: return double(s.i);
            case Kind::UInt: return double(s.u);
            case Kind::Bool: return s.b ? 1.0 : 0.0;
            default: return s.f;
            }
        };
        return to_double(*this) == to_double(other);
    }
    if (kind == Kind::UInt || other.kind == Kind::UInt) {
        return kind == other.kind && u == other.u;
    }
    int64_t a = kind == Kind::Bool ? int64_t(b) : i;
    int64_t c = other.kind == Kind::Bool ? int64_t(other.b) : other.i;
    return a == c;
}

// =============================================================================
// View
// =============================================================================

View View::bytes(uint8_t* data, std::size_t size, bool readonly) {
    View v;
    v.buf      = data;
    v.len      = size;
    v.itemsize = 1;
    v.readonly = readonly;
    v.format   = "B";
    v.shape    = {int64_t(size)};
    v.strides  = {1};
    return v;
}

int64_t View::count() const {
    int64_t n = 1;
    for (int64_t d: shape) {
        n *= d;
    }
    return n;
}

bool View::c_contiguous() const {
    if (len == 0) {
        return true;
    }
    int64_t expected = int64_t(itemsize);
    for (std::size_t k = ndim(); k > 0; k--) {
        int64_t d = shape[k - 1];
        if (d > 1 && strides[k - 1] != expected) {
            return false;
        }
        expected *= d;
    }
    return true;
}

bool View::f_contiguous() const {
    if (len == 0) {
        return true;
    }
    int64_t expected = int64_t(itemsize);
    for (std::size_t k = 0; k < ndim(); k++) {
        int64_t d = shape[k];
        if (d > 1 && strides[k] != expected) {
            return false;
        }
        expected *= d;
    }
    return true;
}

Format View::parsed_format() const {
    Format f;
    if (!Format::parse(format, f)) {
        raise(ErrorKind::NotImplementedError, "memoryview: unsupported format " + format);
    }
    return f;
}

void View::set_c_strides() {
    strides.assign(ndim(), 0);
    int64_t s = int64_t(itemsize);
    for (std::size_t k = ndim(); k > 0; k--) {
        strides[k - 1] = s;
        s *= shape[k - 1];
    }
}

uint8_t* View::item(int64_t const* indices) const {
    uint8_t* p = buf;
    for (std::size_t k = 0; k < ndim(); k++) {
        p += indices[k] * strides[k];
    }
    return p;
}

void View::copy_to(uint8_t* out) const {
    if (c_contiguous()) {
        if (len > 0) {
            std::memcpy(out, buf, len);
        }
        return;
    }
    for_each([&](uint8_t const* p) {
        std::memcpy(out, p, itemsize);
        out += itemsize;
    });
}

std::string View::tobytes() const {
    std::string out(len, '\0');
    copy_to(reinterpret_cast<uint8_t*>(out.data()));
    return out;
}

}  // namespace buffer
}  // namespace lython
