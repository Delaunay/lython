// The buffer classes of src/buffer used directly, without a VM

#include <catch2/catch_all.hpp>

#include "buffer/bytearray.h"
#include "buffer/bytes_ops.h"
#include "buffer/memoryview.h"

#include <cstring>
#include <thread>

using namespace lython::buffer;

namespace {

// the kind and message of the Error thrown by fn
template <typename Fn>
std::pair<ErrorKind, std::string> error_of(Fn&& fn) {
    try {
        fn();
    } catch (Error const& err) {
        return {err.kind, err.message};
    }
    FAIL("no error");
    return {};
}

std::vector<std::string> strings(std::vector<std::string_view> const& parts) {
    return std::vector<std::string>(parts.begin(), parts.end());
}

using Parts = std::vector<std::string>;

}  // namespace

TEST_CASE("Buffer_ops_search") {
    CHECK(ops::find("abcabc", "c") == 2);
    CHECK(ops::find("abcabc", "c", 3) == 5);
    CHECK(ops::find("abcabc", "c", 3, 5) == -1);
    CHECK(ops::find("abc", "", 3) == 3);
    CHECK(ops::find("abc", "", 4) == -1);
    CHECK(ops::rfind("abcabc", "ab") == 3);
    CHECK(ops::rfind("abc", "") == 3);
    CHECK(ops::find("abc", "c", -1) == 2);
    CHECK(ops::count("aaaa", "aa") == 2);
    CHECK(ops::count("abc", "") == 4);
    CHECK(ops::count("abc", "", 4) == 0);
    CHECK(ops::startswith("abc", "ab"));
    CHECK(ops::startswith("abc", "bc", 1));
    CHECK(!ops::startswith("abc", "", 4));
    CHECK(ops::endswith("abc", "bc"));
    CHECK(ops::endswith("abc", "b", 0, 2));
    CHECK(!ops::endswith("abc", "abcd"));
}

TEST_CASE("Buffer_ops_split") {
    std::string_view comma = ",";
    CHECK(strings(ops::split("  a b  c  ", nullptr)) == Parts{"a", "b", "c"});
    CHECK(strings(ops::split("  a b  c  ", nullptr, 1)) == Parts{"a", "b  c  "});
    CHECK(strings(ops::rsplit("  a b  c  ", nullptr, 1)) == Parts{"  a b", "c"});
    CHECK(strings(ops::split("a,b,,c", &comma)) == Parts{"a", "b", "", "c"});
    CHECK(strings(ops::rsplit("a,b,c", &comma, 1)) == Parts{"a,b", "c"});
    CHECK(strings(ops::split("", &comma)) == Parts{""});
    CHECK(ops::split("", nullptr).empty());
    std::string_view empty;
    CHECK(error_of([&] { ops::split("a", &empty); }) == std::make_pair(ErrorKind::ValueError, std::string("empty separator")));
    CHECK(strings(ops::splitlines("a\r\nb\nc\rd")) == Parts{"a", "b", "c", "d"});
    CHECK(strings(ops::splitlines("a\r\nb\n", true)) == Parts{"a\r\n", "b\n"});

    bool found = false;
    auto p     = ops::partition("a=b=c", "=", found);
    CHECK(found);
    CHECK((p[0] == "a" && p[1] == "=" && p[2] == "b=c"));
    p = ops::rpartition("a=b=c", "=", found);
    CHECK((p[0] == "a=b" && p[2] == "c"));
    p = ops::partition("abc", "=", found);
    CHECK((!found && p[0] == "abc" && p[1].empty() && p[2].empty()));
    p = ops::rpartition("abc", "=", found);
    CHECK((!found && p[0].empty() && p[2] == "abc"));

    CHECK(ops::join("-", {"a", "b", "c"}) == "a-b-c");
    CHECK(ops::join("-", {}).empty());
}

TEST_CASE("Buffer_ops_transform") {
    CHECK(ops::replace("aaa", "a", "bb") == "bbbbbb");
    CHECK(ops::replace("aaa", "a", "b", 2) == "bba");
    CHECK(ops::replace("abc", "", "-") == "-a-b-c-");
    CHECK(ops::replace("abc", "", "-", 2) == "-a-bc");
    CHECK(ops::replace("", "", "x") == "x");
    std::string_view chars = "xa";
    CHECK(ops::strip("  ab \n") == "ab");
    CHECK(ops::lstrip("xxabx", &chars) == "bx");
    CHECK(ops::rstrip("xxabx", &chars) == "xxab");
    CHECK(ops::removeprefix("abc", "ab") == "c");
    CHECK(ops::removesuffix("abc", "bc") == "a");
    CHECK(ops::removesuffix("abc", "") == "abc");
    CHECK(ops::upper("aBc1\xe9") == "ABC1\xe9");
    CHECK(ops::lower("AbC") == "abc");
    CHECK(ops::swapcase("aB") == "Ab");
    CHECK(ops::capitalize("hELLO") == "Hello");
    CHECK(ops::title("hello wORLD 2x") == "Hello World 2X");
    CHECK(ops::center("ab", 7, '*') == "***ab**");
    CHECK(ops::center("abc", 6) == " abc  ");
    CHECK(ops::ljust("ab", 4) == "ab  ");
    CHECK(ops::rjust("ab", 4) == "  ab");
    CHECK(ops::zfill("-5", 4) == "-005");
    CHECK(ops::zfill("12", 1) == "12");
    CHECK(ops::expandtabs("a\tb\n\tc", 4) == "a   b\n    c");
    CHECK(ops::repeat("ab", 3) == "ababab");
    CHECK(ops::repeat("ab", -1).empty());
    std::string table = ops::maketrans("ab", "xy");
    std::string_view t = table;
    CHECK(ops::translate("abc", &t) == "xyc");
    CHECK(ops::translate("abc", nullptr, "b") == "ac");
    CHECK(error_of([] { ops::maketrans("a", ""); }).first == ErrorKind::ValueError);
}

TEST_CASE("Buffer_ops_classes") {
    CHECK(ops::isalnum("a1"));
    CHECK(!ops::isalnum(""));
    CHECK(ops::isalpha("ab"));
    CHECK(ops::isdigit("12"));
    CHECK(ops::isspace(" \t"));
    CHECK(ops::isascii(""));
    CHECK(!ops::isascii("\x80"));
    CHECK(ops::islower("a1"));
    CHECK(!ops::islower("1"));
    CHECK(ops::isupper("A1"));
    CHECK(ops::istitle("Hello World"));
    CHECK(!ops::istitle("Hello world"));
    CHECK(!ops::istitle(""));
}

TEST_CASE("Buffer_ops_text") {
    std::string_view s = "abcdefgh";
    CHECK(ops::hex(s) == "6162636465666768");
    CHECK(ops::hex(s, ":") == "61:62:63:64:65:66:67:68");
    CHECK(ops::hex(s, "-", 3) == "6162-636465-666768");
    CHECK(ops::hex(s, " ", -3) == "616263 646566 6768");
    CHECK(ops::fromhex("61 62\n63") == "abc");
    CHECK(error_of([] { ops::fromhex("a"); }).second ==
          "non-hexadecimal number found in fromhex() arg at position 1");
    CHECK(error_of([] { ops::fromhex("zz"); }).second ==
          "non-hexadecimal number found in fromhex() arg at position 0");
    CHECK(ops::repr("a'b") == "b\"a'b\"");
    CHECK(ops::repr("a'b", true) == "b\"a\\'b\"");
    CHECK(ops::repr("a'\"\x01\xff\\") == "b'a\\'\"\\x01\\xff\\\\'");
}

TEST_CASE("Buffer_bytearray") {
    ByteArray ba("abc");
    ba.append('d');
    ba.extend("ef");
    ba.insert(0, 'z');
    ba.insert(-100, 'y');
    ba.insert(100, '!');
    CHECK(ba.str() == "yzabcdef!");
    CHECK(ba.pop() == '!');
    CHECK(ba.pop(0) == 'y');
    ba.remove('z');
    CHECK(ba.str() == "abcdef");
    CHECK(ba.get(-1) == 'f');
    ba.set(0, 'A');
    ba.reverse();
    CHECK(ba.str() == "fedcbA");
    ba.repeat(2);
    CHECK(ba.str() == "fedcbAfedcbA");
    ba.repeat(0);
    CHECK(ba.empty());

    CHECK(error_of([&] { ba.pop(); }).second == "pop from empty bytearray");
    CHECK(error_of([&] { ba.append(256); }) ==
          std::make_pair(ErrorKind::ValueError, std::string("byte must be in range(0, 256)")));
    CHECK(error_of([&] { ba.get(0); }) ==
          std::make_pair(ErrorKind::IndexError, std::string("bytearray index out of range")));
    CHECK(error_of([&] { ba.remove(1); }).second == "value not found in bytearray");
    ba.extend("abc");
    CHECK(error_of([&] { ba.pop(5); }).second == "pop index out of range");

    // copies own their bytes
    ByteArray copy = ba;
    copy.append('x');
    CHECK(ba.str() == "abc");
    CHECK(copy.str() == "abcx");
}

TEST_CASE("Buffer_bytearray_slices") {
    ByteArray ba("abcdef");
    ba.assign_slice(1, 3, 1, "XYZW");
    CHECK(ba.str() == "aXYZWdef");
    ba.assign_slice(-1, -9, -2, "1234");
    CHECK(ba.str() == "a4Y3W2e1");
    ba.delete_slice(0, 8, 2);
    CHECK(ba.str() == "4321");
    ba.delete_slice(3, -5, -2);
    CHECK(ba.str() == "42");
    ba.assign_slice(0, 0, 1, "zz");
    CHECK(ba.str() == "zz42");
    // the source can be the bytearray itself
    ba.assign_slice(1, 4, 1, ba.view());
    CHECK(ba.str() == "zzz42");
    CHECK(error_of([&] { ba.assign_slice(0, 5, 2, "ab"); }).second ==
          "attempt to assign bytes of size 2 to extended slice of size 3");
    ba.assign_slice(0, 5, 2, "123");
    CHECK(ba.str() == "1z243");
}

TEST_CASE("Buffer_exports") {
    ByteArray ba("abcdef");
    {
        MemoryView m(ba);
        CHECK(ba.exports() == 1);
        std::string const resize = "Existing exports of data: object cannot be re-sized";
        CHECK(error_of([&] { ba.append(1); }) == std::make_pair(ErrorKind::BufferError, resize));
        CHECK(error_of([&] { ba.pop(); }).second == resize);
        CHECK(error_of([&] { ba.assign_slice(0, 1, 1, "xy"); }).second == resize);
        CHECK(error_of([&] { ba.clear(); }).second == resize);
        // the operations keeping the size are allowed
        ba.assign_slice(0, 1, 1, "z");
        ba.set(1, 'y');
        ba.reverse();
        ba.repeat(1);
        ba.extend("");
        CHECK(m.tobytes() == "fedcyz");

        MemoryView s = m.slice(1, 3, 1);
        CHECK(ba.exports() == 2);
        m.release();
        CHECK(m.released());
        CHECK(ba.exports() == 1);
        CHECK(error_of([&] { m.length(); }) ==
              std::make_pair(ErrorKind::ValueError, std::string("operation forbidden on released memoryview object")));
        CHECK(s.tobytes() == "ed");
    }
    CHECK(ba.exports() == 0);
    ba.append('!');
    CHECK(ba.str() == "fedcyz!");

    // a view with exports of its own can not be released
    MemoryView m(ba);
    m.acquire_export();
    CHECK(error_of([&] { m.release(); }) ==
          std::make_pair(ErrorKind::BufferError, std::string("memoryview has 1 exported buffer")));
    m.release_export();
    m.release();
    CHECK(ba.exports() == 0);
}

TEST_CASE("Buffer_memoryview_items") {
    ByteArray  ba("abcdefgh");
    MemoryView m(ba);
    CHECK(m.format() == "B");
    CHECK(m.itemsize() == 1);
    CHECK(m.ndim() == 1);
    CHECK(m.shape() == std::vector<int64_t>{8});
    CHECK(m.strides() == std::vector<int64_t>{1});
    CHECK(!m.readonly());
    CHECK(m.c_contiguous());
    CHECK(m.get(-1).i == 'h');
    m.set(0, Scalar::integer('A'));
    CHECK(ba.str() == "Abcdefgh");
    CHECK(error_of([&] { m.set(0, Scalar::integer(256)); }) ==
          std::make_pair(ErrorKind::ValueError, std::string("memoryview: invalid value for format 'B'")));
    CHECK(error_of([&] { m.set(0, Scalar::number(1.5)); }) ==
          std::make_pair(ErrorKind::TypeError, std::string("memoryview: invalid type for format 'B'")));
    CHECK(error_of([&] { m.get(8); }) ==
          std::make_pair(ErrorKind::IndexError, std::string("index out of bounds on dimension 1")));

    // zero copy slices
    MemoryView s = m.slice(0, 8, 2);
    CHECK(s.shape() == std::vector<int64_t>{4});
    CHECK(s.strides() == std::vector<int64_t>{2});
    CHECK(!s.c_contiguous());
    CHECK(s.tobytes() == "Aceg");
    s.set(1, Scalar::integer('C'));
    CHECK(ba.str() == "AbCdefgh");
    MemoryView r = m.slice(-1, -9, -1);
    CHECK(r.tobytes() == "hgfedCbA");
    CHECK(r.strides() == std::vector<int64_t>{-1});
    CHECK(m.slice(2, 4, 1).hex() == "4364");

    // slice assignment, from an overlapping view
    m.assign(0, 2, 1, m.slice(6, 8, 1).view());
    CHECK(ba.str() == "ghCdefgh");
    CHECK(error_of([&] { m.assign(0, 2, 1, View::bytes((uint8_t*)"abc", 3, true)); }).second ==
          "memoryview assignment: lvalue and rvalue have different structures");

    // readonly
    MemoryView ro = m.toreadonly();
    CHECK(ro.readonly());
    CHECK(error_of([&] { ro.set(0, Scalar::integer(1)); }) ==
          std::make_pair(ErrorKind::TypeError, std::string("cannot modify read-only memory")));
    CHECK(error_of([&] { m.hash_bytes(); }).second == "cannot hash writable memoryview object");
    CHECK(ro.hash_bytes() == "ghCdefgh");
}

TEST_CASE("Buffer_memoryview_cast") {
    std::string bytes = "abcdefgh";
    MemoryView  m     = MemoryView::of_memory((uint8_t*)bytes.data(), bytes.size(), true);

    MemoryView h = m.cast("H");
    CHECK(h.shape() == std::vector<int64_t>{4});
    CHECK(h.itemsize() == 2);
    uint16_t first;
    std::memcpy(&first, bytes.data(), 2);
    CHECK(h.get(0).i == first);

    std::vector<int64_t> shape = {2, 4};
    MemoryView           c     = m.cast("B", &shape);
    CHECK(c.strides() == std::vector<int64_t>{4, 1});
    CHECK(c.get({1, 2}).i == 'g');
    CHECK(c.items().size() == 8);
    CHECK(error_of([&] { c.get(1); }) ==
          std::make_pair(ErrorKind::NotImplementedError, std::string("multi-dimensional sub-views are not implemented")));
    CHECK(error_of([&] { c.get({1, 2, 3}); }).second == "cannot index 2-dimension view with 3-element tuple");
    CHECK(error_of([&] { c.get({5, 0}); }).second == "index out of bounds on dimension 1");
    // the first dimension can be sliced
    MemoryView rows = c.slice(-1, -3, -1);
    CHECK(rows.tobytes() == "efghabcd");
    CHECK(rows.strides() == std::vector<int64_t>{-4, 1});
    CHECK(!rows.c_contiguous());

    CHECK(error_of([&] { h.cast("I"); }).second == "memoryview: cannot cast between two non-byte formats");
    std::vector<int64_t> three = {3};
    CHECK(error_of([&] { m.cast("H", &three); }).second == "memoryview: product(shape) * itemsize != buffer size");
    CHECK(error_of([&] { m.cast("x"); }).first == ErrorKind::ValueError);
    CHECK(error_of([&] { m.slice(0, 8, 2).cast("B"); }).second ==
          "memoryview: casts are restricted to C-contiguous views");
    CHECK(error_of([&] { m.slice(0, 7, 1).cast("H"); }).second == "memoryview: length is not a multiple of itemsize");

    // formats
    std::string ff(8, '\xff');
    MemoryView  all = MemoryView::of_memory((uint8_t*)ff.data(), 8, true);
    CHECK(all.cast("q").get(0).i == -1);
    CHECK(all.cast("Q").get(0).kind == Scalar::Kind::UInt);
    CHECK(all.cast("Q").get(0).u == UINT64_MAX);
    CHECK(all.cast("b").get(3).i == -1);
    CHECK(all.cast("c").get(0).kind == Scalar::Kind::Char);

    std::string zeros(16, '\0');
    MemoryView  d = MemoryView::of_memory((uint8_t*)zeros.data(), 16, false).cast("d");
    d.set(0, Scalar::number(1.5));
    d.set(1, Scalar::integer(2));
    CHECK(d.get(0).f == 1.5);
    CHECK(d.get(1).f == 2.0);
    CHECK(error_of([&] { d.set(0, Scalar::character('x')); }).second == "memoryview: invalid type for format 'd'");
    MemoryView flags = MemoryView::of_memory((uint8_t*)zeros.data(), 2, false).cast("?");
    flags.set(0, Scalar::integer(5));
    CHECK(flags.get(0).kind == Scalar::Kind::Bool);
    CHECK(flags.get(0).b);
    MemoryView sh = MemoryView::of_memory((uint8_t*)zeros.data(), 4, false).cast("h");
    CHECK(error_of([&] { sh.set(0, Scalar::integer(40000)); }).second == "memoryview: invalid value for format 'h'");
    sh.set(0, Scalar::integer(-2));
    CHECK(sh.get(0).i == -2);
}

TEST_CASE("Buffer_memoryview_equal") {
    std::string a = "ab";
    std::string b = "ab";
    MemoryView  ma = MemoryView::of_memory((uint8_t*)a.data(), 2, true);
    MemoryView  mb = MemoryView::of_memory((uint8_t*)b.data(), 2, true);
    CHECK(ma == mb);
    CHECK(!(ma == ma.cast("c")));  // b'a' != 97
    CHECK(!(ma == ma.slice(0, 1, 1)));
    std::string words(4, '\0');
    MemoryView  h = MemoryView::of_memory((uint8_t*)words.data(), 4, false).cast("H");
    h.set(0, Scalar::integer('a'));
    h.set(1, Scalar::integer('b'));
    CHECK(h == ma);  // the values are equal, not the bytes
    CHECK(Scalar::boolean(true) == Scalar::integer(1));
    CHECK(Scalar::number(2.0) == Scalar::integer(2));
    CHECK(!(Scalar::character('a') == Scalar::integer('a')));
}

uint8_t* region_bytes(MemoryView const& view) { return view.view().buf; }

// a bytearray over memory it does not own: a region shared by two "VMs" (here, threads)
TEST_CASE("Buffer_external") {
    struct Region {
        uint8_t bytes[64] = {};
        bool*   freed     = nullptr;
        ~Region() { *freed = true; }
    };
    bool                    freed  = false;
    auto                    region = std::make_shared<Region>();
    region->freed                  = &freed;

    auto shared = std::make_shared<ByteArray>(ByteArray::external(region->bytes, 64, false, region));
    CHECK(shared->is_external());
    CHECK(error_of([&] { shared->append(1); }) ==
          std::make_pair(ErrorKind::BufferError, std::string("external buffer: object cannot be re-sized")));
    shared->set(0, 7);
    CHECK(region->bytes[0] == 7);

    MemoryView view = MemoryView::of(shared);
    region.reset();
    shared.reset();
    CHECK(!freed);  // the view keeps the bytearray, which keeps the region

    // two threads write their half through their own view
    std::vector<std::thread> threads;
    for (int t = 0; t < 2; t++) {
        threads.emplace_back([view, t]() mutable {
            MemoryView half = view.slice(t * 32, (t + 1) * 32, 1);
            for (int64_t i = 0; i < 32; i++) {
                half.set(i, Scalar::integer(t + 1));
            }
        });
    }
    for (auto& t: threads) {
        t.join();
    }
    CHECK(view.get(0).i == 1);
    CHECK(view.get(63).i == 2);
    CHECK(static_cast<ByteArray*>(view.exporter())->exports() == 1);

    // a move keeps the external storage, a copy owns its bytes
    ByteArray moved;
    moved = ByteArray::external(region_bytes(view), 64);
    CHECK(moved.is_external());
    ByteArray copy = *static_cast<ByteArray*>(view.exporter());
    CHECK(!copy.is_external());
    copy.append(3);
    CHECK(copy.size() == 65);

    view.release();
    CHECK(freed);

    // a read only region
    uint8_t   ro[4] = {1, 2, 3, 4};
    ByteArray fixed = ByteArray::external(ro, 4, true);
    CHECK(error_of([&] { fixed.set(0, 1); }).first == ErrorKind::TypeError);
    CHECK(error_of([&] { fixed.acquire(true); }) ==
          std::make_pair(ErrorKind::BufferError, std::string("Object is not writable.")));
    MemoryView rov(fixed);
    CHECK(rov.readonly());
    CHECK(rov.tobytes() == std::string("\x01\x02\x03\x04", 4));
}
