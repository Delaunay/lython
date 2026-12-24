#include "buffer/memoryview.h"

#include "buffer/bytes_ops.h"

#include <cstring>

namespace lython {
namespace buffer {

MemoryView::MemoryView(Exporter& exporter, std::shared_ptr<void> keepalive):
    view_(exporter.acquire(false)), exporter_(&exporter), keepalive_(std::move(keepalive)), released_(false) {}

MemoryView MemoryView::of_memory(uint8_t* data, std::size_t size, bool readonly, std::shared_ptr<void> keepalive) {
    return MemoryView(View::bytes(data, size, readonly), nullptr, std::move(keepalive));
}

MemoryView::MemoryView(View view, Exporter* exporter, std::shared_ptr<void> keepalive):
    view_(std::move(view)), exporter_(exporter), keepalive_(std::move(keepalive)), released_(false) {}

MemoryView::MemoryView(MemoryView const& other):
    view_(other.view_), exporter_(other.exporter_), keepalive_(other.keepalive_), released_(other.released_) {
    if (!released_ && exporter_ != nullptr) {
        exporter_->retain();
    }
}

MemoryView& MemoryView::operator=(MemoryView const& other) {
    if (this != &other) {
        MemoryView copy(other);
        *this = std::move(copy);
    }
    return *this;
}

MemoryView::MemoryView(MemoryView&& other) noexcept:
    view_(std::move(other.view_)), exporter_(other.exporter_), keepalive_(std::move(other.keepalive_)),
    released_(other.released_), exports_(other.exports_) {
    other.exporter_ = nullptr;
    other.released_ = true;
    other.exports_  = 0;
}

MemoryView& MemoryView::operator=(MemoryView&& other) noexcept {
    if (this != &other) {
        if (!released_ && exporter_ != nullptr) {
            exporter_->release();
        }
        view_           = std::move(other.view_);
        exporter_       = other.exporter_;
        keepalive_      = std::move(other.keepalive_);
        released_       = other.released_;
        exports_        = other.exports_;
        other.exporter_ = nullptr;
        other.released_ = true;
        other.exports_  = 0;
    }
    return *this;
}

MemoryView::~MemoryView() {
    if (!released_ && exporter_ != nullptr) {
        exporter_->release();
    }
}

void MemoryView::release() {
    if (released_) {
        return;
    }
    if (exports_ > 0) {
        raise(ErrorKind::BufferError, "memoryview has " + std::to_string(exports_) + " exported buffer" +
                                          (exports_ == 1 ? "" : "s"));
    }
    if (exporter_ != nullptr) {
        exporter_->release();
    }
    exporter_ = nullptr;
    released_ = true;
    keepalive_.reset();
}

void MemoryView::detach() {
    exporter_ = nullptr;
    released_ = true;
    keepalive_.reset();
}

void MemoryView::check_released() const {
    if (released_) {
        raise(ErrorKind::ValueError, "operation forbidden on released memoryview object");
    }
}

void MemoryView::check_writable() const {
    if (view().readonly) {
        raise(ErrorKind::TypeError, "cannot modify read-only memory");
    }
}

View const& MemoryView::view() const {
    check_released();
    return view_;
}

int64_t MemoryView::length() const {
    View const& v = view();
    if (v.ndim() == 0) {
        raise(ErrorKind::TypeError, "0-dim memory has no length");
    }
    return v.shape[0];
}

MemoryView MemoryView::derived(View v) const {
    if (exporter_ != nullptr) {
        exporter_->retain();
    }
    return MemoryView(std::move(v), exporter_, keepalive_);
}

// Items
// -----

uint8_t* MemoryView::item(int64_t index) const {
    View const& v = view();
    if (v.ndim() == 0) {
        raise(ErrorKind::TypeError, "invalid indexing of 0-dim memory");
    }
    if (v.ndim() > 1) {
        raise(ErrorKind::NotImplementedError, "multi-dimensional sub-views are not implemented");
    }
    return item(std::vector<int64_t>{index});
}

uint8_t* MemoryView::item(std::vector<int64_t> const& indices) const {
    View const& v = view();
    if (indices.size() > v.ndim()) {
        raise(ErrorKind::TypeError, "cannot index " + std::to_string(v.ndim()) + "-dimension view with " +
                                        std::to_string(indices.size()) + "-element tuple");
    }
    if (indices.size() < v.ndim()) {
        raise(ErrorKind::NotImplementedError, "sub-views are not implemented");
    }
    uint8_t* p = v.buf;
    for (std::size_t k = 0; k < indices.size(); k++) {
        int64_t i = indices[k];
        if (i < 0) {
            i += v.shape[k];
        }
        if (i < 0 || i >= v.shape[k]) {
            raise(ErrorKind::IndexError, "index out of bounds on dimension " + std::to_string(k + 1));
        }
        p += i * v.strides[k];
    }
    return p;
}

Scalar MemoryView::get(int64_t index) const { return unpack(view().parsed_format(), item(index)); }

Scalar MemoryView::get(std::vector<int64_t> const& indices) const {
    return unpack(view().parsed_format(), item(indices));
}

void MemoryView::set(int64_t index, Scalar const& value) {
    check_writable();
    if (view().ndim() > 1) {
        raise(ErrorKind::NotImplementedError, "sub-views are not implemented");
    }
    pack(view().parsed_format(), item(index), value);
}

void MemoryView::set(std::vector<int64_t> const& indices, Scalar const& value) {
    check_writable();
    pack(view().parsed_format(), item(indices), value);
}

std::vector<Scalar> MemoryView::items() const {
    View const&         v      = view();
    Format              format = v.parsed_format();
    std::vector<Scalar> out;
    out.reserve(std::size_t(v.count()));
    v.for_each([&](uint8_t const* p) { out.push_back(unpack(format, p)); });
    return out;
}

// Views
// -----

MemoryView MemoryView::slice(int64_t start, int64_t stop, int64_t step) const {
    View const& v = view();
    if (v.ndim() == 0) {
        raise(ErrorKind::TypeError, "invalid indexing of 0-dim memory");
    }
    int64_t n = adjust_slice(v.shape[0], start, stop, step);
    View    s = v;
    if (n > 0) {
        s.buf = v.buf + start * v.strides[0];
    }
    s.shape[0]   = n;
    s.strides[0] = v.strides[0] * step;
    s.len        = std::size_t(s.count()) * s.itemsize;
    return derived(std::move(s));
}

MemoryView MemoryView::cast(std::string_view format, std::vector<int64_t> const* shape) const {
    View const& v = view();
    if (!v.c_contiguous()) {
        raise(ErrorKind::TypeError, "memoryview: casts are restricted to C-contiguous views");
    }
    bool zeros = false;
    for (std::size_t k = 0; k < v.ndim(); k++) {
        zeros = zeros || v.shape[k] == 0 || v.strides[k] == 0;
    }
    if ((shape != nullptr || v.ndim() != 1) && zeros) {
        raise(ErrorKind::TypeError, "memoryview: cannot cast view with zeros in shape or strides");
    }
    if (shape != nullptr) {
        if (shape->size() > 64) {
            raise(ErrorKind::ValueError, "memoryview: number of dimensions must not exceed 64");
        }
        if (v.ndim() != 1 && shape->size() != 1) {
            raise(ErrorKind::TypeError, "memoryview: cast must be 1D -> ND or ND -> 1D");
        }
    }
    Format dest;
    if (!Format::parse(format, dest)) {
        raise(ErrorKind::ValueError, "memoryview: destination format must be a native single character "
                                     "format prefixed with an optional '@'");
    }
    Format src;
    if (!Format::parse(v.format, src) || (!src.is_byte() && !dest.is_byte())) {
        raise(ErrorKind::TypeError, "memoryview: cannot cast between two non-byte formats");
    }
    if (v.len % dest.itemsize != 0) {
        raise(ErrorKind::TypeError, "memoryview: length is not a multiple of itemsize");
    }
    View c     = v;
    c.format   = std::string(format);
    c.itemsize = dest.itemsize;
    c.shape    = {int64_t(v.len / dest.itemsize)};
    c.strides  = {int64_t(dest.itemsize)};
    if (shape != nullptr) {
        int64_t product = 1;
        for (int64_t d: *shape) {
            if (d <= 0) {
                raise(ErrorKind::ValueError, "memoryview.cast(): elements of shape must be integers > 0");
            }
            product *= d;
        }
        if (uint64_t(product) * dest.itemsize != v.len) {
            raise(ErrorKind::TypeError, "memoryview: product(shape) * itemsize != buffer size");
        }
        c.shape = *shape;
        c.set_c_strides();
    }
    return derived(std::move(c));
}

MemoryView MemoryView::toreadonly() const {
    View r     = view();
    r.readonly = true;
    return derived(std::move(r));
}

void MemoryView::assign(int64_t start, int64_t stop, int64_t step, View const& src) {
    View const& v = view();
    check_writable();
    if (v.ndim() != 1) {
        raise(ErrorKind::NotImplementedError, "memoryview slice assignments are currently restricted to ndim = 1");
    }
    int64_t n = adjust_slice(v.shape[0], start, stop, step);
    auto    strip = [](std::string_view f) {
        if (!f.empty() && f[0] == '@') {
            f.remove_prefix(1);
        }
        return f;
    };
    if (strip(v.format) != strip(src.format) || v.itemsize != src.itemsize || src.ndim() != 1 ||
        src.shape[0] != n) {
        raise(ErrorKind::ValueError, "memoryview assignment: lvalue and rvalue have different structures");
    }
    // the source may overlap the destination (the same bytearray): copy it first
    std::string bytes = src.tobytes();
    for (int64_t k = 0; k < n; k++) {
        std::memcpy(v.buf + (start + k * step) * v.strides[0], bytes.data() + k * int64_t(v.itemsize),
                    v.itemsize);
    }
}

// Conversions
// -----------

std::string MemoryView::hex(std::string_view sep, int64_t bytes_per_sep) const {
    return ops::hex(tobytes(), sep, bytes_per_sep);
}

std::string MemoryView::hash_bytes() const {
    View const& v = view();
    if (!v.readonly) {
        raise(ErrorKind::ValueError, "cannot hash writable memoryview object");
    }
    Format f;
    if (!Format::parse(v.format, f) || !f.is_byte()) {
        raise(ErrorKind::ValueError, "memoryview: hashing is restricted to formats 'B', 'b' or 'c'");
    }
    return v.tobytes();
}

bool MemoryView::equal(View const& a, View const& b) {
    if (a.ndim() != b.ndim()) {
        return false;
    }
    for (std::size_t k = 0; k < a.ndim(); k++) {
        if (a.shape[k] != b.shape[k]) {
            return false;
        }
    }
    Format fa = a.parsed_format();
    Format fb = b.parsed_format();
    bool raw = fa.kind != Format::Kind::Float && fa.kind != Format::Kind::Bool;  // bytes equal iff values equal
    if (fa.code == fb.code && raw && a.c_contiguous() && b.c_contiguous()) {
        return a.len == b.len && (a.len == 0 || std::memcmp(a.buf, b.buf, a.len) == 0);
    }
    std::vector<Scalar> items;
    items.reserve(std::size_t(a.count()));
    a.for_each([&](uint8_t const* p) { items.push_back(unpack(fa, p)); });
    std::size_t k     = 0;
    bool        equal = true;
    b.for_each([&](uint8_t const* p) {
        if (equal && !(items[k] == unpack(fb, p))) {
            equal = false;
        }
        k += 1;
    });
    return equal;
}

}  // namespace buffer
}  // namespace lython
