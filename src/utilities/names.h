#ifndef LYTHON_SRC_AST_HEADER
#define LYTHON_SRC_AST_HEADER

#include <atomic>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <fmt/core.h>

#include "dtypes.h"
#include "logging/exceptions.h"
#include "logging/logging.h"
#include "utilities/stopwatch.h"

namespace lython {
// /!\ string a allocated twice

NEW_EXCEPTION(NameTaken);

#define ASSERT(pred, msg)         \
    {                             \
        if (!(pred)) {            \
            throw NameTaken(msg); \
        }                         \
    }

class StringRef;


// Should be careful to only use this for name-like strings
// Since we keep the strings forever
// At the moment this is global but we should maybe tie this to a Module
// so the strings can expire
class StringDatabase {
    public:
    bool print_stats = false;

    static StringDatabase& instance();

    StringView operator[](std::size_t i) const;

    StringRef string(String const& name);

    StringDatabase();

    ~StringDatabase() {
        if (print_stats) {
            report(std::cout);
        }
    }

    std::ostream& report(std::ostream& out) const;

    struct StringEntry {
        String data;
        int    count = 1;  // lookups (StringDatabase::string), for the report
    };

    private:
    StringRef lookup_or_insert_string(String const& name);
    StringRef insert_string(String const& name);

    // the references are not counted: copying or destroying a StringRef costs nothing,
    // inc only checks the id
    std::size_t inc(std::size_t i) const;

    std::size_t count() const { return size.load(std::memory_order_acquire); }

    Array<StringEntry>& newblock();
    Array<StringEntry>& current_block();

    // the entries never move (blocks of block_size reserved entries, the table of the blocks
    // has a fixed capacity): the ids below `size` are read without the lock
    StringEntry const& get(std::size_t i) const {
        size_t block = i / block_size;
        size_t entry = i % block_size;
        return (*blocks[block].load(std::memory_order_acquire))[entry];
    }

    StringEntry& get(std::size_t i) {
        return const_cast<StringEntry&>(static_cast<StringDatabase const*>(this)->get(i));
    }

    // insertions (lookup_or_insert_string) are serialized
#if !BUILD_WEBASSEMBLY
    mutable std::recursive_mutex mu;
#endif

    friend class StringRef;
    friend bool _metadata_init_names();

    // Used to check if the string is already stored
    Dict<StringView, std::size_t> defined;

    // Allocates strings in block to avoid reallocation
    static constexpr std::size_t block_size = 1024;
    static constexpr std::size_t max_blocks = 1 << 14;  // 16M strings

    // published (release) once the entry is constructed: the ids below it are valid
    std::atomic<std::size_t> size{0};

    List<Array<StringEntry>>                             memory_blocks;
    std::unique_ptr<std::atomic<Array<StringEntry>*>[]> blocks;
    std::size_t                                          block_count = 0;

    friend bool _metadata_init_names();
};

#define STRING_VIEW(X) X

// Very Cheap string reference
class StringRef {
    public:
    StringRef():
        StringRef(std::size_t(0))
    {}

    explicit StringRef(std::size_t r): ref(StringDatabase::instance().inc(r)) {
        lyassert(ref < StringDatabase::instance().count(), "StringRef is valid");
        STRING_VIEW(debug_view = StringDatabase::instance()[ref]);
    }

    explicit StringRef(const char* str): StringRef(String(str))
    {
    }

    StringRef(String const& name): ref(StringDatabase::instance().string(name).ref) {
        lyassert(ref < StringDatabase::instance().count(), "StringRef is valid");
        STRING_VIEW(debug_view = StringDatabase::instance()[ref]);
    }

    // a copy is the id (and the view of the debugger)
    StringRef(StringRef const& name) = default;

    // the id of a reference that was never in the database (the empty one): reading it must not
    // read the database with it
    static constexpr std::size_t empty_id = 0;

    // a reference that was never in the database: the printing of a debug dump must not read
    // the database with it
    StringRef(std::nullptr_t): ref(empty_id) {}

    bool operator==(StringRef const& b) const { return ref == b.ref; }

    bool operator!=(StringRef const& b) const { return ref != b.ref; }

    StringRef& operator=(String const& name) {
        ref = StringDatabase::instance().string(name).ref;
        STRING_VIEW(debug_view = StringDatabase::instance()[ref]);
        return *this;
    }

    StringRef& operator=(StringRef const& name) {
        ref = name.ref;
        STRING_VIEW(debug_view = name.debug_view);
        return *this;
    }

    void print(std::ostream& out) const;

    operator StringView() const;

    // the string of the reference, StringView() for the empty one (see view)
    StringView view() const;

    operator bool() const { return ref != 0; }

    std::size_t __id__() const { return ref; }

    private:
    std::size_t ref = 0;
    StringView  debug_view;
};

std::ostream& operator<<(std::ostream& out, StringRef ref);

// the generic str() goes through a stringstream (a locale, an allocation): 1us per name
inline String str(StringRef const& ref) {
    StringView view = ref;
    return String(view.data(), view.size());
}

String join(String const& sep, Array<StringRef> const& strs);

// hash the reference instead of the string itself
// This could cause issues if we have multiple string databases
struct string_ref_hash {
    std::size_t            operator()(StringRef const& v) const noexcept { return _h(v.__id__()); }
    std::hash<std::size_t> _h;
};

inline void show_string_stats_on_destroy(bool enabled) {
    StringDatabase::instance().print_stats = enabled;
}


struct Field {
    Field(StringRef name, std::size_t o, std::size_t s, StringRef type_name):
        name(name), offset(o), size(s), type_name(type_name)
    {}

    StringRef name;
    std::size_t offset;
    std::size_t size;
    StringRef type_name;
};

}  // namespace lython


template <>
struct std::hash<lython::StringRef> {
    std::size_t operator()(lython::StringRef const& s) const noexcept {
        return std::hash<std::size_t>{}(s.__id__());
    }
};


#endif
