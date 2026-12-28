#include "names.h"
#include "dependencies/coz_wrap.h"
#include "logging/logging.h"

namespace lython {

std::ostream& operator<<(std::ostream& out, StringRef ref) {
    return out << StringDatabase::instance()[ref.__id__()];
}

// the empty reference (a copy of a name of an object that was freed, an id that was never in
// the database) has no entry to read: the database is only read with a published id
StringView StringRef::view() const {
    return ref == StringRef::empty_id ? StringView() : StringDatabase::instance()[ref];
}

void StringRef::print(std::ostream& out) const {
    StringView str = view();
    out << String(str);
}

StringRef::operator StringView() const { return view(); }

std::ostream& StringDatabase::report(std::ostream& out) const {
    std::size_t size  = 0;
    std::size_t saved = 0;

    out << fmt::format("| {:30} | {:6} |\n", "str", "#");

    for (auto& strings: memory_blocks) {
        for (auto& entry: strings) {
            size += entry.data.size();
            saved += entry.data.size() * std::size_t(entry.count > 1 ? entry.count - 1 : 0);

            if (entry.count <= 1) {
                continue;
            }
            out << fmt::format("| {:30} | {:6} |\n", entry.data, entry.count);
        }
    }

    out << fmt::format("Size {}: Saved {} bytes\n", size, saved);
    return out;
}

StringDatabase& StringDatabase::instance() {
    static StringDatabase db;
    return db;
}

StringView StringDatabase::operator[](std::size_t i) const {
    // lock free: the entries never move and `size` is published after the entry is written
    if (i < count()) {
        [[likely]] return get(i).data;
    }
    lyassert(false, "array out of bound");
    [[unlikely]] return StringView();
}

std::size_t StringDatabase::inc(std::size_t i) const {
    if (i >= count()) {
        kwdebug(outlog(), "Critical error {} < {}", i, count());
        return 0;
    }
    return i;
}

Array<StringDatabase::StringEntry>& StringDatabase::current_block() {
    Array<StringEntry>& last = *memory_blocks.rbegin();

    if (last.capacity() != last.size())
        return last;

    return newblock();
}

StringRef StringDatabase::string(String const& name) {
    COZ_BEGIN("T::StringDatabase::string");
    auto str = lookup_or_insert_string(name);

    COZ_PROGRESS_NAMED("StringDatabase::string");
    COZ_END("T::StringDatabase::string");
    return str;
}

StringRef StringDatabase::insert_string(String const& name) {
    COZ_BEGIN("T::StringDatabase::insert");
    std::size_t id      = size;
    auto&       strings = current_block();
    std::size_t n       = strings.size();

    strings.push_back({name, 1});
    StringView str = strings[n].data;

    defined[str] = {id};
    size.store(id + 1, std::memory_order_release);

    COZ_PROGRESS_NAMED("StringDatabase::insert");
    COZ_END("T::StringDatabase::insert");
    return StringRef(id);
}

StringRef StringDatabase::lookup_or_insert_string(String const& name) {

#if !BUILD_WEBASSEMBLY
    std::lock_guard<std::recursive_mutex> guard(mu);
#endif

    auto val = defined.find(name);

    if (val == defined.end()) {
        return insert_string(name);
    }

    auto  ref   = val->second;
    auto& entry = get(ref);
    entry.count += 1;

    return StringRef(ref);
}

Array<StringDatabase::StringEntry>& StringDatabase::newblock() {
    memory_blocks.push_back(Array<StringEntry>());
    Array<StringEntry>& last = *memory_blocks.rbegin();
    last.reserve(block_size);
    if (block_count >= max_blocks) {
        throw NameTaken("StringDatabase: too many strings");
    }
    blocks[block_count].store(&last, std::memory_order_release);
    block_count += 1;
    return last;
}

StringDatabase::StringDatabase(): blocks(new std::atomic<Array<StringEntry>*>[max_blocks]) {
    for (std::size_t i = 0; i < max_blocks; i++) {
        blocks[i].store(nullptr, std::memory_order_relaxed);
    }

    auto& block = newblock();
    block.push_back({"", 0});
    StringView str = block[0].data;

    defined[str] = {0};
    size.store(1, std::memory_order_release);
}

}  // namespace lython
