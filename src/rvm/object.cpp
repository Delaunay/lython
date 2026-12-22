//
// Object protocol: python semantics for the builtin types and user classes
//

#include "rvm/object.h"
#include "rvm/vm.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace lython {
namespace rvm {

// =============================================================================
// utf-8 helpers
// =============================================================================

int utf8_char_size(unsigned char c) {
    if (c < 0x80) {
        return 1;
    }
    if ((c >> 5) == 0x6) {
        return 2;
    }
    if ((c >> 4) == 0xE) {
        return 3;
    }
    if ((c >> 3) == 0x1E) {
        return 4;
    }
    return 1;
}

std::vector<std::string_view> utf8_chars(std::string_view text) {
    std::vector<std::string_view> chars;
    chars.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        std::size_t n = std::min<std::size_t>(utf8_char_size(text[i]), text.size() - i);
        chars.push_back(text.substr(i, n));
        i += n;
    }
    return chars;
}

uint32_t utf8_decode(std::string_view c) {
    unsigned char b0 = c[0];
    switch (c.size()) {
    case 1: return b0;
    case 2: return ((b0 & 0x1F) << 6) | (c[1] & 0x3F);
    case 3: return ((b0 & 0x0F) << 12) | ((c[1] & 0x3F) << 6) | (c[2] & 0x3F);
    default: return ((b0 & 0x07) << 18) | ((c[1] & 0x3F) << 12) | ((c[2] & 0x3F) << 6) | (c[3] & 0x3F);
    }
}

std::string utf8_encode(uint32_t cp) {
    std::string out;
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
    return out;
}

// =============================================================================
// Number formatting
// =============================================================================

std::string float_repr(double d) {
    if (std::isnan(d)) {
        return "nan";
    }
    if (std::isinf(d)) {
        return d > 0 ? "inf" : "-inf";
    }
    if (d == 0) {
        return std::signbit(d) ? "-0.0" : "0.0";
    }

    // shortest representation that round trips
    char buf[64];
    int  prec = 0;
    for (prec = 0; prec < 17; prec++) {
        snprintf(buf, sizeof(buf), "%.*e", prec, d);
        if (strtod(buf, nullptr) == d) {
            break;
        }
    }

    // buf: [-]d.ddddde[+-]xx
    std::string text(buf);
    bool        negative = text[0] == '-';
    if (negative) {
        text = text.substr(1);
    }

    std::size_t epos     = text.find('e');
    int         exponent = std::atoi(text.c_str() + epos + 1);
    std::string digits;
    for (std::size_t i = 0; i < epos; i++) {
        if (text[i] != '.') {
            digits += text[i];
        }
    }
    while (digits.size() > 1 && digits.back() == '0') {
        digits.pop_back();
    }

    std::string out;
    // python: fixed notation when -4 <= exponent < 16 (repr(1e-05) == "1e-05")
    if (exponent >= -4 && exponent < 16) {
        int n = int(digits.size());
        if (exponent >= 0) {
            std::string ipart = digits.substr(0, std::min(n, exponent + 1));
            while (int(ipart.size()) < exponent + 1) {
                ipart += '0';
            }
            std::string fpart = n > exponent + 1 ? digits.substr(exponent + 1) : "0";
            out               = ipart + "." + fpart;
        } else {
            out = "0." + std::string(-exponent - 1, '0') + digits;
        }
    } else {
        out = digits.substr(0, 1);
        if (digits.size() > 1) {
            out += "." + digits.substr(1);
        }
        char ebuf[16];
        snprintf(ebuf, sizeof(ebuf), "e%c%02d", exponent < 0 ? '-' : '+', std::abs(exponent));
        out += ebuf;
    }
    return negative ? "-" + out : out;
}

std::string string_repr(std::string_view s) {
    bool has_single = s.find('\'') != std::string_view::npos;
    bool has_double = s.find('"') != std::string_view::npos;
    char quote      = (has_single && !has_double) ? '"' : '\'';

    std::string out;
    out += quote;
    for (char c: s) {
        switch (c) {
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\\': out += "\\\\"; break;
        default:
            if (c == quote) {
                out += '\\';
                out += c;
            } else if ((unsigned char)(c) < 0x20 || c == 0x7F) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\x%02x", (unsigned char)(c));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    out += quote;
    return out;
}

static std::string address(void const* ptr) {
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%012llx", (unsigned long long)(uintptr_t)(ptr));
    return buf;
}

// =============================================================================
// Types
// =============================================================================

Class* VM::class_of(TValue v) {
    switch (v.type) {
    case VType::Undef:
    case VType::None: return b.none;
    case VType::Bool: return b.boolean;
    case VType::Int: return b.integer;
    case VType::Float: return b.floating;
    case VType::Obj: break;
    }

    switch (v.o->kind) {
    case ObjType::String: return b.str;
    case ObjType::List: return b.list;
    case ObjType::Tuple: return b.tuple;
    case ObjType::Dict: return b.dict;
    case ObjType::Set: return b.set;
    case ObjType::Proto: return b.code;
    case ObjType::Closure: return b.function;
    case ObjType::UpVal: return b.cell;
    case ObjType::Native: return b.native;
    case ObjType::BoundMethod: return b.method;
    case ObjType::Class: return b.type;
    case ObjType::Instance: return v.as<Instance>()->cls;
    case ObjType::Generator: return b.generator;
    case ObjType::Iterator: return b.iterator;
    case ObjType::Slice: return b.slice;
    case ObjType::Range: return b.range;
    case ObjType::Module: return b.module;
    case ObjType::Property: return b.property;
    case ObjType::StaticMethod: return b.staticmethod;
    case ObjType::ClassMethod: return b.classmethod;
    case ObjType::Super: return b.super;
    }
    return b.object;
}

std::string VM::type_name(TValue v) { return class_of(v)->name; }

bool VM::issubclass(Class* cls, Class* base) {
    if (cls == base) {
        return true;
    }
    for (Class* c: cls->mro) {
        if (c == base) {
            return true;
        }
    }
    return false;
}

bool VM::isinstance(TValue v, Class* cls) { return issubclass(class_of(v), cls); }

bool VM::isinstance_any(TValue v, TValue classinfo) {
    if (classinfo.is<Class>()) {
        return isinstance(v, classinfo.as<Class>());
    }
    if (classinfo.is<Tuple>()) {
        for (TValue const& item: classinfo.as<Tuple>()->items) {
            if (isinstance_any(v, item)) {
                return true;
            }
        }
        return false;
    }
    raise(b.TypeError, "isinstance() arg 2 must be a type or tuple of types");
}

TValue* VM::lookup(Class* cls, String* name) {
    for (Class* c: cls->mro) {
        if (TValue* v = c->dict.find_str(name)) {
            return v;
        }
    }
    return nullptr;
}

// look a special method up on the type (instances only, builtin types are handled natively)
bool VM::special(TValue v, String* name, TValue& method) {
    if (!v.is<Instance>()) {
        return false;
    }
    Class*  cls  = v.as<Instance>()->cls;
    TValue* attr = lookup(cls, name);
    if (attr == nullptr) {
        return false;
    }
    method = bind(*attr, v, cls);
    return true;
}

static bool is_exception(VM& vm, TValue v) { return v.is<Instance>() && vm.isinstance(v, vm.b.BaseException); }

// =============================================================================
// Truth, repr, str
// =============================================================================

bool VM::truthy(TValue v) {
    switch (v.type) {
    case VType::Undef:
    case VType::None: return false;
    case VType::Bool: return v.b;
    case VType::Int: return v.i != 0;
    case VType::Float: return v.f != 0;
    case VType::Obj: break;
    }

    switch (v.o->kind) {
    case ObjType::String: return !v.as<String>()->data.empty();
    case ObjType::List: return !v.as<List>()->items.empty();
    case ObjType::Tuple: return !v.as<Tuple>()->items.empty();
    case ObjType::Dict: return v.as<Dict>()->table.size() > 0;
    case ObjType::Set: return v.as<Set>()->table.size() > 0;
    case ObjType::Range: return v.as<Range>()->length() > 0;
    case ObjType::Instance: {
        TValue method;
        if (special(v, names.__bool__, method)) {
            return truthy(call(method, {}));
        }
        if (special(v, names.__len__, method)) {
            return truthy(call(method, {}));
        }
        return true;
    }
    default: return true;
    }
}

namespace {
// guard against infinite recursion when printing recursive containers
struct ReprGuard {
    static std::vector<GCObject*>& stack() {
        static thread_local std::vector<GCObject*> s;
        return s;
    }

    ReprGuard(GCObject* obj): obj(obj) {
        for (GCObject* o: stack()) {
            if (o == obj) {
                recursive = true;
                return;
            }
        }
        stack().push_back(obj);
    }
    ~ReprGuard() {
        if (!recursive) {
            stack().pop_back();
        }
    }

    GCObject* obj;
    bool      recursive = false;
};
}  // namespace

static std::string join_repr(VM& vm, std::vector<TValue> const& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); i++) {
        if (i > 0) {
            out += ", ";
        }
        out += vm.repr(items[i]);
    }
    return out;
}

std::string VM::repr(TValue v) {
    switch (v.type) {
    case VType::Undef: return "<unbound>";
    case VType::None: return "None";
    case VType::Bool: return v.b ? "True" : "False";
    case VType::Int: return std::to_string(v.i);
    case VType::Float: return float_repr(v.f);
    case VType::Obj: break;
    }

    switch (v.o->kind) {
    case ObjType::String: return string_repr(v.as<String>()->data);
    case ObjType::List: {
        ReprGuard guard(v.o);
        if (guard.recursive) {
            return "[...]";
        }
        return "[" + join_repr(*this, v.as<List>()->items) + "]";
    }
    case ObjType::Tuple: {
        auto& items = v.as<Tuple>()->items;
        if (items.size() == 1) {
            return "(" + repr(items[0]) + ",)";
        }
        return "(" + join_repr(*this, items) + ")";
    }
    case ObjType::Dict: {
        ReprGuard guard(v.o);
        if (guard.recursive) {
            return "{...}";
        }
        std::string out = "{";
        bool        first = true;
        for (auto& e: v.as<Dict>()->table.entries) {
            if (!e.alive) {
                continue;
            }
            if (!first) {
                out += ", ";
            }
            first = false;
            out += repr(e.key) + ": " + repr(e.value);
        }
        return out + "}";
    }
    case ObjType::Set: {
        Set* s = v.as<Set>();
        if (s->table.size() == 0) {
            return "set()";
        }
        std::string out = "{";
        bool        first = true;
        for (auto& e: s->table.entries) {
            if (!e.alive) {
                continue;
            }
            if (!first) {
                out += ", ";
            }
            first = false;
            out += repr(e.key);
        }
        return out + "}";
    }
    case ObjType::Proto: return "<code object " + v.as<Proto>()->name + ">";
    case ObjType::Closure:
        return "<function " + v.as<Closure>()->proto->name + " at " + address(v.o) + ">";
    case ObjType::UpVal: return "<cell>";
    case ObjType::Native: {
        Native* n = v.as<Native>();
        if (!n->self.is_undef()) {
            return "<built-in method " + n->name + " of " + type_name(n->self) + " object>";
        }
        return "<built-in function " + n->name + ">";
    }
    case ObjType::BoundMethod: {
        BoundMethod* m    = v.as<BoundMethod>();
        std::string  name = m->func.is<Closure>() ? m->func.as<Closure>()->proto->name : repr(m->func);
        return "<bound method " + name + " of " + repr(m->self) + ">";
    }
    case ObjType::Class: return "<class '" + v.as<Class>()->name + "'>";
    case ObjType::Instance: {
        TValue method;
        if (special(v, names.__repr__, method)) {
            TValue r = call(method, {});
            if (!r.is<String>()) {
                raise(b.TypeError, "__repr__ returned non-string (type " + type_name(r) + ")");
            }
            return r.as<String>()->data;
        }
        if (is_exception(*this, v)) {
            TValue* args = v.as<Instance>()->attrs.find_str(names.args);
            std::string inner;
            if (args != nullptr && args->is<Tuple>()) {
                inner = join_repr(*this, args->as<Tuple>()->items);
            }
            return v.as<Instance>()->cls->name + "(" + inner + ")";
        }
        return "<" + v.as<Instance>()->cls->name + " object at " + address(v.o) + ">";
    }
    case ObjType::Generator: {
        Generator*  g    = v.as<Generator>();
        std::string name = g->frame ? g->frame->proto->name : "?";
        return "<generator object " + name + " at " + address(v.o) + ">";
    }
    case ObjType::Iterator: return "<iterator object at " + address(v.o) + ">";
    case ObjType::Slice: {
        Slice* s = v.as<Slice>();
        return "slice(" + repr(s->start) + ", " + repr(s->stop) + ", " + repr(s->step) + ")";
    }
    case ObjType::Range: {
        Range* r = v.as<Range>();
        if (r->step == 1) {
            return "range(" + std::to_string(r->start) + ", " + std::to_string(r->stop) + ")";
        }
        return "range(" + std::to_string(r->start) + ", " + std::to_string(r->stop) + ", " +
               std::to_string(r->step) + ")";
    }
    case ObjType::Module: return "<module '" + v.as<Module>()->name + "'>";
    case ObjType::Property: return "<property object at " + address(v.o) + ">";
    case ObjType::StaticMethod: return "<staticmethod(" + repr(v.as<StaticMethod>()->fn) + ")>";
    case ObjType::ClassMethod: return "<classmethod(" + repr(v.as<ClassMethod>()->fn) + ")>";
    case ObjType::Super: return "<super: <class '" + v.as<Super>()->start->name + "'>>";
    }
    return "<object>";
}

std::string VM::to_str(TValue v) {
    if (v.is<String>()) {
        return v.as<String>()->data;
    }
    if (v.is<Instance>()) {
        TValue method;
        if (special(v, names.__str__, method)) {
            TValue r = call(method, {});
            if (!r.is<String>()) {
                raise(b.TypeError, "__str__ returned non-string (type " + type_name(r) + ")");
            }
            return r.as<String>()->data;
        }
        if (is_exception(*this, v) && lookup(v.as<Instance>()->cls, names.__repr__) == nullptr) {
            TValue* args = v.as<Instance>()->attrs.find_str(names.args);
            if (args == nullptr || !args->is<Tuple>()) {
                return "";
            }
            auto& items = args->as<Tuple>()->items;
            if (items.empty()) {
                return "";
            }
            if (items.size() == 1) {
                // KeyError shows the repr of the missing key
                if (isinstance(v, b.KeyError)) {
                    return repr(items[0]);
                }
                return to_str(items[0]);
            }
            return repr(*args);
        }
    }
    return repr(v);
}

// =============================================================================
// Hash & equality
// =============================================================================

static std::size_t hash_combine(std::size_t seed, std::size_t value) {
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

std::size_t VM::hash(TValue v) {
    switch (v.type) {
    case VType::Undef:
    case VType::None: return 0x5bd1e995;
    case VType::Bool:
    case VType::Int: return std::hash<int64_t>()(v.as_int());
    case VType::Float: {
        double ipart;
        if (std::modf(v.f, &ipart) == 0.0 && std::abs(v.f) < 9.2e18) {
            return std::hash<int64_t>()(int64_t(v.f));
        }
        return std::hash<double>()(v.f);
    }
    case VType::Obj: break;
    }

    switch (v.o->kind) {
    case ObjType::String: return v.as<String>()->hash;
    case ObjType::Tuple: {
        std::size_t h = 0x345678;
        for (TValue const& item: v.as<Tuple>()->items) {
            h = hash_combine(h, hash(item));
        }
        return h;
    }
    case ObjType::List:
    case ObjType::Dict:
    case ObjType::Set: raise(b.TypeError, "unhashable type: '" + type_name(v) + "'");
    case ObjType::Instance: {
        TValue method;
        if (special(v, names.__hash__, method)) {
            if (method.is_none()) {
                raise(b.TypeError, "unhashable type: '" + type_name(v) + "'");
            }
            return std::size_t(call(method, {}).as_int());
        }
        return std::hash<void*>()(v.o);
    }
    case ObjType::Range: {
        Range* r = v.as<Range>();
        return hash_combine(hash_combine(std::size_t(r->start), std::size_t(r->stop)), std::size_t(r->step));
    }
    default: return std::hash<void*>()(v.o);
    }
}

static bool sequence_equal(VM& vm, std::vector<TValue> const& a, std::vector<TValue> const& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); i++) {
        if (!a[i].same(b[i]) && !vm.equal(a[i], b[i])) {
            return false;
        }
    }
    return true;
}

static bool table_keys_subset(VM& vm, HashTable& a, HashTable& b) {
    for (auto& e: a.entries) {
        if (e.alive && b.find(e.key) == nullptr) {
            return false;
        }
    }
    return true;
}

bool VM::equal(TValue a, TValue b_) {
    if (a.is_number() && b_.is_number()) {
        if (a.is_integral() && b_.is_integral()) {
            return a.as_int() == b_.as_int();
        }
        return a.as_float() == b_.as_float();
    }
    if (a.is_none() || b_.is_none()) {
        return a.type == b_.type;
    }

    if (a.is<Instance>() || b_.is<Instance>()) {
        TValue method;
        if (special(a, names.__eq__, method)) {
            return truthy(call(method, {b_}));
        }
        if (special(b_, names.__eq__, method)) {
            return truthy(call(method, {a}));
        }
        return a.same(b_);
    }

    if (!a.is_obj() || !b_.is_obj()) {
        return false;
    }
    if (a.o == b_.o) {
        return true;
    }
    if (a.o->kind != b_.o->kind) {
        return false;
    }

    switch (a.o->kind) {
    // strings are interned
    case ObjType::String: return false;
    case ObjType::List: return sequence_equal(*this, a.as<List>()->items, b_.as<List>()->items);
    case ObjType::Tuple: return sequence_equal(*this, a.as<Tuple>()->items, b_.as<Tuple>()->items);
    case ObjType::Dict: {
        HashTable& ta = a.as<Dict>()->table;
        HashTable& tb = b_.as<Dict>()->table;
        if (ta.size() != tb.size()) {
            return false;
        }
        for (auto& e: ta.entries) {
            if (!e.alive) {
                continue;
            }
            TValue* other = tb.find(e.key);
            if (other == nullptr || !equal(e.value, *other)) {
                return false;
            }
        }
        return true;
    }
    case ObjType::Set: {
        HashTable& ta = a.as<Set>()->table;
        HashTable& tb = b_.as<Set>()->table;
        return ta.size() == tb.size() && table_keys_subset(*this, ta, tb);
    }
    case ObjType::Range: {
        Range* ra = a.as<Range>();
        Range* rb = b_.as<Range>();
        return ra->start == rb->start && ra->stop == rb->stop && ra->step == rb->step;
    }
    case ObjType::BoundMethod: {
        BoundMethod* ma = a.as<BoundMethod>();
        BoundMethod* mb = b_.as<BoundMethod>();
        return ma->self.same(mb->self) && ma->func.same(mb->func);
    }
    default: return false;
    }
}

std::size_t KeyHash::operator()(TValue const& v) const { return current_vm()->hash(v); }

bool KeyEq::operator()(TValue const& a, TValue const& b) const {
    return a.same(b) || current_vm()->equal(a, b);
}

// =============================================================================
// Hash table
// =============================================================================

TValue* HashTable::find(TValue const& key) {
    auto it = index.find(key);
    if (it == index.end()) {
        return nullptr;
    }
    return &entries[it->second].value;
}

void HashTable::set(TValue const& key, TValue const& value) {
    auto it = index.find(key);
    if (it != index.end()) {
        entries[it->second].value = value;
        return;
    }
    index.emplace(key, uint32_t(entries.size()));
    entries.push_back({key, value, true});
    live += 1;
}

bool HashTable::erase(TValue const& key) {
    auto it = index.find(key);
    if (it == index.end()) {
        return false;
    }
    Entry& e = entries[it->second];
    e.alive  = false;
    e.key    = TValue();
    e.value  = TValue();
    index.erase(it);
    live -= 1;

    if (entries.size() > 16 && live < entries.size() / 2) {
        compact();
    }
    return true;
}

void HashTable::clear() {
    entries.clear();
    index.clear();
    live = 0;
}

void HashTable::compact() {
    std::vector<Entry> alive;
    alive.reserve(live);
    for (Entry& e: entries) {
        if (e.alive) {
            alive.push_back(e);
        }
    }
    entries = std::move(alive);
    index.clear();
    for (std::size_t i = 0; i < entries.size(); i++) {
        index.emplace(entries[i].key, uint32_t(i));
    }
}

TValue const* CallArgs::keyword(const char* name) const {
    if (kwnames == nullptr) {
        return nullptr;
    }
    for (int i = 0; i < nkw; i++) {
        if (kwnames->items[i].as<String>()->data == name) {
            return &kw[i];
        }
    }
    return nullptr;
}

// =============================================================================
// Comparisons
// =============================================================================

static const char* compare_symbol(OpCode op) {
    switch (op) {
    case OpCode::LT: return "<";
    case OpCode::LE: return "<=";
    case OpCode::GT: return ">";
    case OpCode::GE: return ">=";
    case OpCode::EQ: return "==";
    case OpCode::NE: return "!=";
    default: return "?";
    }
}

static OpCode swapped(OpCode op) {
    switch (op) {
    case OpCode::LT: return OpCode::GT;
    case OpCode::LE: return OpCode::GE;
    case OpCode::GT: return OpCode::LT;
    case OpCode::GE: return OpCode::LE;
    default: return op;
    }
}

static String* compare_dunder(VM& vm, OpCode op) {
    switch (op) {
    case OpCode::LT: return vm.names.__lt__;
    case OpCode::LE: return vm.names.__le__;
    case OpCode::GT: return vm.names.__gt__;
    case OpCode::GE: return vm.names.__ge__;
    case OpCode::EQ: return vm.names.__eq__;
    case OpCode::NE: return vm.names.__ne__;
    default: return nullptr;
    }
}

template <typename T>
static bool ordered(OpCode op, T const& a, T const& b) {
    switch (op) {
    case OpCode::LT: return a < b;
    case OpCode::LE: return a <= b;
    case OpCode::GT: return a > b;
    case OpCode::GE: return a >= b;
    default: return false;
    }
}

static bool sequence_compare(VM& vm, OpCode op, std::vector<TValue> const& a, std::vector<TValue> const& b) {
    std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; i++) {
        if (!vm.equal(a[i], b[i])) {
            return vm.truthy(vm.compare(op, a[i], b[i]));
        }
    }
    return ordered(op, a.size(), b.size());
}

TValue VM::compare(OpCode op, TValue a, TValue b_) {
    switch (op) {
    case OpCode::EQ:
        if (!a.is<Instance>() && !b_.is<Instance>()) {
            return TValue::boolean(equal(a, b_));
        }
        break;
    case OpCode::NE:
        if (!a.is<Instance>() && !b_.is<Instance>()) {
            return TValue::boolean(!equal(a, b_));
        }
        break;
    case OpCode::IS: return TValue::boolean(a.same(b_));
    case OpCode::ISNOT: return TValue::boolean(!a.same(b_));
    case OpCode::IN: return TValue::boolean(contains(b_, a));
    case OpCode::NOTIN: return TValue::boolean(!contains(b_, a));
    default: break;
    }

    if (a.is_number() && b_.is_number()) {
        if (a.is_integral() && b_.is_integral()) {
            return TValue::boolean(ordered(op, a.as_int(), b_.as_int()));
        }
        return TValue::boolean(ordered(op, a.as_float(), b_.as_float()));
    }

    // user defined comparisons
    if (a.is<Instance>() || b_.is<Instance>()) {
        TValue method;
        if (special(a, compare_dunder(*this, op), method)) {
            return call(method, {b_});
        }
        if (special(b_, compare_dunder(*this, swapped(op)), method)) {
            return call(method, {a});
        }
        if (op == OpCode::EQ) {
            return TValue::boolean(equal(a, b_));
        }
        if (op == OpCode::NE) {
            TValue eq;
            if (special(a, names.__eq__, eq)) {
                return TValue::boolean(!truthy(call(eq, {b_})));
            }
            return TValue::boolean(!equal(a, b_));
        }
    }

    if (a.is<String>() && b_.is<String>()) {
        return TValue::boolean(ordered(op, a.as<String>()->data, b_.as<String>()->data));
    }
    if (a.is<List>() && b_.is<List>()) {
        return TValue::boolean(sequence_compare(*this, op, a.as<List>()->items, b_.as<List>()->items));
    }
    if (a.is<Tuple>() && b_.is<Tuple>()) {
        return TValue::boolean(sequence_compare(*this, op, a.as<Tuple>()->items, b_.as<Tuple>()->items));
    }
    if (a.is<Set>() && b_.is<Set>()) {
        HashTable& ta = a.as<Set>()->table;
        HashTable& tb = b_.as<Set>()->table;
        switch (op) {
        case OpCode::LE: return TValue::boolean(table_keys_subset(*this, ta, tb));
        case OpCode::LT: return TValue::boolean(ta.size() < tb.size() && table_keys_subset(*this, ta, tb));
        case OpCode::GE: return TValue::boolean(table_keys_subset(*this, tb, ta));
        case OpCode::GT: return TValue::boolean(ta.size() > tb.size() && table_keys_subset(*this, tb, ta));
        default: break;
        }
    }

    raise(b.TypeError,
          std::string("'") + compare_symbol(op) + "' not supported between instances of '" + type_name(a) +
              "' and '" + type_name(b_) + "'");
}

bool VM::less(TValue a, TValue b_) { return truthy(compare(OpCode::LT, a, b_)); }

bool VM::contains(TValue container, TValue item) {
    if (container.is_obj()) {
        switch (container.o->kind) {
        case ObjType::String: {
            if (!item.is<String>()) {
                raise(b.TypeError, "'in <string>' requires string as left operand, not " + type_name(item));
            }
            return container.as<String>()->data.find(item.as<String>()->data) != std::string::npos;
        }
        case ObjType::List:
            for (TValue const& v: container.as<List>()->items) {
                if (v.same(item) || equal(v, item)) {
                    return true;
                }
            }
            return false;
        case ObjType::Tuple:
            for (TValue const& v: container.as<Tuple>()->items) {
                if (v.same(item) || equal(v, item)) {
                    return true;
                }
            }
            return false;
        case ObjType::Dict: return container.as<Dict>()->table.find(item) != nullptr;
        case ObjType::Set: return container.as<Set>()->table.find(item) != nullptr;
        case ObjType::Range: {
            if (!item.is_number()) {
                return false;
            }
            Range* r = container.as<Range>();
            if (item.is_float() && std::floor(item.f) != item.f) {
                return false;
            }
            int64_t x = item.is_float() ? int64_t(item.f) : item.as_int();
            if (r->step > 0 ? (x < r->start || x >= r->stop) : (x > r->start || x <= r->stop)) {
                return false;
            }
            return (x - r->start) % r->step == 0;
        }
        case ObjType::Instance: {
            TValue method;
            if (special(container, names.__contains__, method)) {
                return truthy(call(method, {item}));
            }
            break;
        }
        default: break;
        }
    }

    // fallback: iterate
    TValue it = iter(container);
    TValue v;
    while (next(it, v)) {
        if (v.same(item) || equal(v, item)) {
            return true;
        }
    }
    return false;
}

// =============================================================================
// Arithmetic
// =============================================================================

struct BinOpInfo {
    OpCode      op;
    const char* symbol;
    const char* dunder;
    const char* rdunder;
    const char* idunder;
};

static const BinOpInfo binop_table[] = {
    {OpCode::ADD, "+", "__add__", "__radd__", "__iadd__"},
    {OpCode::SUB, "-", "__sub__", "__rsub__", "__isub__"},
    {OpCode::MUL, "*", "__mul__", "__rmul__", "__imul__"},
    {OpCode::DIV, "/", "__truediv__", "__rtruediv__", "__itruediv__"},
    {OpCode::IDIV, "//", "__floordiv__", "__rfloordiv__", "__ifloordiv__"},
    {OpCode::MOD, "%", "__mod__", "__rmod__", "__imod__"},
    {OpCode::POW, "**", "__pow__", "__rpow__", "__ipow__"},
    {OpCode::MATMUL, "@", "__matmul__", "__rmatmul__", "__imatmul__"},
    {OpCode::SHL, "<<", "__lshift__", "__rlshift__", "__ilshift__"},
    {OpCode::SHR, ">>", "__rshift__", "__rrshift__", "__irshift__"},
    {OpCode::BAND, "&", "__and__", "__rand__", "__iand__"},
    {OpCode::BOR, "|", "__or__", "__ror__", "__ior__"},
    {OpCode::BXOR, "^", "__xor__", "__rxor__", "__ixor__"},
};

static BinOpInfo const& binop_info(OpCode op) {
    for (BinOpInfo const& info: binop_table) {
        if (info.op == op) {
            return info;
        }
    }
    return binop_table[0];
}

static int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) {
        q -= 1;
    }
    return q;
}

static int64_t floor_mod(int64_t a, int64_t b) {
    int64_t m = a % b;
    if (m != 0 && ((m < 0) != (b < 0))) {
        m += b;
    }
    return m;
}

static double float_mod(double a, double b) {
    double m = std::fmod(a, b);
    if (m != 0 && ((m < 0) != (b < 0))) {
        m += b;
    }
    return m;
}

static TValue int_arith(VM& vm, OpCode op, int64_t x, int64_t y, bool both_bool) {
    switch (op) {
    case OpCode::ADD: return TValue::integer(int64_t(uint64_t(x) + uint64_t(y)));
    case OpCode::SUB: return TValue::integer(int64_t(uint64_t(x) - uint64_t(y)));
    case OpCode::MUL: return TValue::integer(int64_t(uint64_t(x) * uint64_t(y)));
    case OpCode::DIV:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "division by zero");
        }
        return TValue::number(double(x) / double(y));
    case OpCode::IDIV:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "integer division or modulo by zero");
        }
        return TValue::integer(floor_div(x, y));
    case OpCode::MOD:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "integer modulo by zero");
        }
        return TValue::integer(floor_mod(x, y));
    case OpCode::POW: {
        if (y < 0) {
            if (x == 0) {
                vm.raise(vm.b.ZeroDivisionError, "0.0 cannot be raised to a negative power");
            }
            return TValue::number(std::pow(double(x), double(y)));
        }
        uint64_t result = 1;
        uint64_t base   = uint64_t(x);
        while (y > 0) {
            if (y & 1) {
                result *= base;
            }
            base *= base;
            y >>= 1;
        }
        return TValue::integer(int64_t(result));
    }
    case OpCode::SHL:
        if (y < 0) {
            vm.raise(vm.b.ValueError, "negative shift count");
        }
        return TValue::integer(y >= 64 ? 0 : int64_t(uint64_t(x) << y));
    case OpCode::SHR:
        if (y < 0) {
            vm.raise(vm.b.ValueError, "negative shift count");
        }
        return TValue::integer(y >= 64 ? (x < 0 ? -1 : 0) : (x >> y));
    case OpCode::BAND: return both_bool ? TValue::boolean(x & y) : TValue::integer(x & y);
    case OpCode::BOR: return both_bool ? TValue::boolean(x | y) : TValue::integer(x | y);
    case OpCode::BXOR: return both_bool ? TValue::boolean(x ^ y) : TValue::integer(x ^ y);
    default: break;
    }
    return TValue::undef();
}

static TValue float_arith(VM& vm, OpCode op, double x, double y) {
    switch (op) {
    case OpCode::ADD: return TValue::number(x + y);
    case OpCode::SUB: return TValue::number(x - y);
    case OpCode::MUL: return TValue::number(x * y);
    case OpCode::DIV:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "float division by zero");
        }
        return TValue::number(x / y);
    case OpCode::IDIV:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "float floor division by zero");
        }
        return TValue::number(std::floor(x / y));
    case OpCode::MOD:
        if (y == 0) {
            vm.raise(vm.b.ZeroDivisionError, "float modulo");
        }
        return TValue::number(float_mod(x, y));
    case OpCode::POW:
        if (x == 0 && y < 0) {
            vm.raise(vm.b.ZeroDivisionError, "0.0 cannot be raised to a negative power");
        }
        return TValue::number(std::pow(x, y));
    default: break;
    }
    return TValue::undef();
}

static std::vector<TValue> repeat(VM& vm, std::vector<TValue> const& items, int64_t n) {
    std::vector<TValue> out;
    if (n <= 0) {
        return out;
    }
    out.reserve(items.size() * std::size_t(n));
    for (int64_t i = 0; i < n; i++) {
        out.insert(out.end(), items.begin(), items.end());
    }
    return out;
}

std::string percent_format(VM& vm, std::string const& fmt, TValue args);

TValue VM::binop(OpCode op, TValue a, TValue b_) {
    // numbers
    if (a.is_number() && b_.is_number()) {
        if (a.is_integral() && b_.is_integral()) {
            return int_arith(*this, op, a.as_int(), b_.as_int(), a.is_bool() && b_.is_bool());
        }
        TValue r = float_arith(*this, op, a.as_float(), b_.as_float());
        if (!r.is_undef()) {
            return r;
        }
    }

    // user defined operators
    if (a.is<Instance>() || b_.is<Instance>()) {
        BinOpInfo const& info = binop_info(op);
        TValue           method;
        if (special(a, intern(info.dunder), method)) {
            return call(method, {b_});
        }
        if (special(b_, intern(info.rdunder), method)) {
            return call(method, {a});
        }
    }

    if (a.is_obj()) {
        switch (a.o->kind) {
        case ObjType::String: {
            std::string const& s = a.as<String>()->data;
            if (op == OpCode::ADD && b_.is<String>()) {
                return str(s + b_.as<String>()->data);
            }
            if (op == OpCode::MUL && b_.is_integral()) {
                std::string out;
                for (int64_t i = 0; i < b_.as_int(); i++) {
                    out += s;
                }
                return str(out);
            }
            if (op == OpCode::MOD) {
                return str(percent_format(*this, s, b_));
            }
            if (op == OpCode::ADD && !b_.is<Instance>()) {
                raise(b.TypeError, "can only concatenate str (not \"" + type_name(b_) + "\") to str");
            }
            break;
        }
        case ObjType::List: {
            auto& items = a.as<List>()->items;
            if (op == OpCode::ADD && b_.is<List>()) {
                std::vector<TValue> out = items;
                auto&               rhs = b_.as<List>()->items;
                out.insert(out.end(), rhs.begin(), rhs.end());
                return TValue::object(new_list(std::move(out)));
            }
            if (op == OpCode::MUL && b_.is_integral()) {
                return TValue::object(new_list(repeat(*this, items, b_.as_int())));
            }
            if (op == OpCode::ADD && !b_.is<Instance>()) {
                raise(b.TypeError, "can only concatenate list (not \"" + type_name(b_) + "\") to list");
            }
            break;
        }
        case ObjType::Tuple: {
            auto& items = a.as<Tuple>()->items;
            if (op == OpCode::ADD && b_.is<Tuple>()) {
                std::vector<TValue> out = items;
                auto&               rhs = b_.as<Tuple>()->items;
                out.insert(out.end(), rhs.begin(), rhs.end());
                return TValue::object(new_tuple(std::move(out)));
            }
            if (op == OpCode::MUL && b_.is_integral()) {
                return TValue::object(new_tuple(repeat(*this, items, b_.as_int())));
            }
            if (op == OpCode::ADD && !b_.is<Instance>()) {
                raise(b.TypeError, "can only concatenate tuple (not \"" + type_name(b_) + "\") to tuple");
            }
            break;
        }
        case ObjType::Set: {
            if (!b_.is<Set>()) {
                break;
            }
            HashTable& ta  = a.as<Set>()->table;
            HashTable& tb  = b_.as<Set>()->table;
            Set*       out = new_set();
            switch (op) {
            case OpCode::BOR:
                for (auto& e: ta.entries) {
                    if (e.alive) {
                        out->table.set(e.key, TValue());
                    }
                }
                for (auto& e: tb.entries) {
                    if (e.alive) {
                        out->table.set(e.key, TValue());
                    }
                }
                return TValue::object(out);
            case OpCode::BAND:
                for (auto& e: ta.entries) {
                    if (e.alive && tb.find(e.key)) {
                        out->table.set(e.key, TValue());
                    }
                }
                return TValue::object(out);
            case OpCode::SUB:
                for (auto& e: ta.entries) {
                    if (e.alive && !tb.find(e.key)) {
                        out->table.set(e.key, TValue());
                    }
                }
                return TValue::object(out);
            case OpCode::BXOR:
                for (auto& e: ta.entries) {
                    if (e.alive && !tb.find(e.key)) {
                        out->table.set(e.key, TValue());
                    }
                }
                for (auto& e: tb.entries) {
                    if (e.alive && !ta.find(e.key)) {
                        out->table.set(e.key, TValue());
                    }
                }
                return TValue::object(out);
            default: break;
            }
            break;
        }
        case ObjType::Dict: {
            if (op == OpCode::BOR && b_.is<Dict>()) {
                Dict* out = new_dict();
                for (auto& e: a.as<Dict>()->table.entries) {
                    if (e.alive) {
                        out->table.set(e.key, e.value);
                    }
                }
                for (auto& e: b_.as<Dict>()->table.entries) {
                    if (e.alive) {
                        out->table.set(e.key, e.value);
                    }
                }
                return TValue::object(out);
            }
            break;
        }
        default: break;
        }
    }

    // int * sequence
    if (op == OpCode::MUL && a.is_integral() && b_.is_obj() &&
        (b_.is<String>() || b_.is<List>() || b_.is<Tuple>())) {
        return binop(op, b_, a);
    }

    raise(b.TypeError,
          std::string("unsupported operand type(s) for ") + binop_info(op).symbol + ": '" + type_name(a) +
              "' and '" + type_name(b_) + "'");
}

TValue VM::inplace(OpCode op, TValue a, TValue b_) {
    if (a.is<Instance>()) {
        TValue method;
        if (special(a, intern(binop_info(op).idunder), method)) {
            return call(method, {b_});
        }
        return binop(op, a, b_);
    }

    // mutable containers are updated in place
    if (a.is<List>()) {
        if (op == OpCode::ADD) {
            std::vector<TValue> items = to_vector(b_);
            auto&               dest  = a.as<List>()->items;
            dest.insert(dest.end(), items.begin(), items.end());
            return a;
        }
        if (op == OpCode::MUL && b_.is_integral()) {
            a.as<List>()->items = repeat(*this, a.as<List>()->items, b_.as_int());
            return a;
        }
    }
    if (a.is<Set>() && b_.is<Set>()) {
        TValue result      = binop(op, a, b_);
        a.as<Set>()->table = result.as<Set>()->table;
        return a;
    }
    if (a.is<Dict>() && op == OpCode::BOR) {
        HashTable& dest = a.as<Dict>()->table;
        if (b_.is<Dict>()) {
            for (auto& e: b_.as<Dict>()->table.entries) {
                if (e.alive) {
                    dest.set(e.key, e.value);
                }
            }
            return a;
        }
    }
    return binop(op, a, b_);
}

TValue VM::unary(OpCode op, TValue a) {
    switch (op) {
    case OpCode::NOT: return TValue::boolean(!truthy(a));
    case OpCode::UNM:
        if (a.is_integral()) {
            return TValue::integer(int64_t(0 - uint64_t(a.as_int())));
        }
        if (a.is_float()) {
            return TValue::number(-a.f);
        }
        break;
    case OpCode::UPLUS:
        if (a.is_integral()) {
            return TValue::integer(a.as_int());
        }
        if (a.is_float()) {
            return a;
        }
        break;
    case OpCode::INVERT:
        if (a.is_integral()) {
            return TValue::integer(~a.as_int());
        }
        break;
    default: break;
    }

    String* dunder = op == OpCode::UNM ? names.__neg__ : op == OpCode::UPLUS ? names.__pos__ : names.__invert__;
    TValue  method;
    if (special(a, dunder, method)) {
        return call(method, {});
    }

    const char* symbol = op == OpCode::UNM ? "-" : op == OpCode::UPLUS ? "+" : "~";
    raise(b.TypeError, std::string("bad operand type for unary ") + symbol + ": '" + type_name(a) + "'");
}

// =============================================================================
// Attributes
// =============================================================================

TValue VM::bind(TValue attr, TValue self, Class* cls) {
    if (!attr.is_obj()) {
        return attr;
    }
    switch (attr.o->kind) {
    case ObjType::Closure: {
        BoundMethod* m = alloc<BoundMethod>();
        m->self        = self;
        m->func        = attr;
        return TValue::object(m);
    }
    case ObjType::Native: {
        Native* n = attr.as<Native>();
        if (!n->self.is_undef()) {
            return attr;
        }
        return TValue::object(new_native(n->name, n->fn, self));
    }
    case ObjType::StaticMethod: return attr.as<StaticMethod>()->fn;
    case ObjType::ClassMethod: {
        BoundMethod* m = alloc<BoundMethod>();
        m->self        = TValue::object(cls);
        m->func        = attr.as<ClassMethod>()->fn;
        return TValue::object(m);
    }
    case ObjType::Property: {
        TValue getter = attr.as<Property>()->fget;
        if (getter.is_none()) {
            raise(b.AttributeError, "property has no getter");
        }
        return call(getter, {self});
    }
    default: return attr;
    }
}

bool VM::try_getattr(TValue obj, String* name, TValue& out) {
    if (name == names.__class__) {
        out = TValue::object(class_of(obj));
        return true;
    }

    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::Instance: {
            Instance* inst = obj.as<Instance>();
            TValue*   attr = lookup(inst->cls, name);

            // data descriptors have priority
            if (attr != nullptr && attr->is<Property>()) {
                out = bind(*attr, obj, inst->cls);
                return true;
            }
            if (TValue* v = inst->attrs.find_str(name)) {
                out = *v;
                return true;
            }
            if (attr != nullptr) {
                out = bind(*attr, obj, inst->cls);
                return true;
            }
            if (name == names.__dict__) {
                Dict* d = new_dict();
                for (auto& e: inst->attrs.entries) {
                    if (e.alive) {
                        d->table.set(e.key, e.value);
                    }
                }
                out = TValue::object(d);
                return true;
            }
            if (TValue* getattr_ = lookup(inst->cls, names.__getattr__)) {
                out = call(bind(*getattr_, obj, inst->cls), {TValue::object(name)});
                return true;
            }
            return false;
        }

        case ObjType::Class: {
            Class* cls = obj.as<Class>();
            if (TValue* attr = lookup(cls, name)) {
                if (attr->is<StaticMethod>()) {
                    out = attr->as<StaticMethod>()->fn;
                } else if (attr->is<ClassMethod>()) {
                    out = bind(*attr, obj, cls);
                } else if (attr->is<Native>() && cls->is_builtin) {
                    out = *attr;  // unbound builtin method, ex: str.join
                } else {
                    out = *attr;
                }
                return true;
            }
            if (name == names.__name__) {
                out = str(cls->name);
                return true;
            }
            std::string n = name->data;
            if (n == "__mro__") {
                std::vector<TValue> mro;
                for (Class* c: cls->mro) {
                    mro.push_back(TValue::object(c));
                }
                out = TValue::object(new_tuple(std::move(mro)));
                return true;
            }
            if (n == "__bases__") {
                std::vector<TValue> bases;
                for (Class* c: cls->bases) {
                    bases.push_back(TValue::object(c));
                }
                out = TValue::object(new_tuple(std::move(bases)));
                return true;
            }
            if (n == "__qualname__") {
                out = str(cls->name);
                return true;
            }
            return false;
        }

        case ObjType::Module: {
            Module* mod = obj.as<Module>();
            if (TValue* v = mod->globals->table.find_str(name)) {
                out = *v;
                return true;
            }
            if (name == names.__name__) {
                out = str(mod->name);
                return true;
            }
            return false;
        }

        case ObjType::Super: {
            Super* sup = obj.as<Super>();
            Class* cls = class_of(sup->self);
            if (sup->self.is<Class>()) {
                cls = sup->self.as<Class>();
            }
            bool found = false;
            for (Class* c: cls->mro) {
                if (!found) {
                    found = c == sup->start;
                    continue;
                }
                if (TValue* attr = c->dict.find_str(name)) {
                    if (sup->self.is<Class>()) {
                        // super() in a classmethod
                        out = attr->is<ClassMethod>() ? bind(*attr, sup->self, cls) : *attr;
                    } else {
                        out = bind(*attr, sup->self, cls);
                    }
                    return true;
                }
            }
            return false;
        }

        case ObjType::Closure: {
            Closure* fn = obj.as<Closure>();
            if (name == names.__name__) {
                out = str(fn->proto->name);
                return true;
            }
            if (name->data == "__qualname__") {
                out = str(fn->proto->name);
                return true;
            }
            if (name == names.__doc__) {
                out = TValue::none();
                return true;
            }
            break;
        }

        case ObjType::Native:
            if (name == names.__name__) {
                out = str(obj.as<Native>()->name);
                return true;
            }
            break;

        case ObjType::BoundMethod: {
            BoundMethod* m = obj.as<BoundMethod>();
            if (name->data == "__self__") {
                out = m->self;
                return true;
            }
            if (name->data == "__func__") {
                out = m->func;
                return true;
            }
            return try_getattr(m->func, name, out);
        }

        case ObjType::Slice: {
            Slice* s = obj.as<Slice>();
            if (name->data == "start") {
                out = s->start;
                return true;
            }
            if (name->data == "stop") {
                out = s->stop;
                return true;
            }
            if (name->data == "step") {
                out = s->step;
                return true;
            }
            break;
        }

        case ObjType::Range: {
            Range* r = obj.as<Range>();
            if (name->data == "start") {
                out = TValue::integer(r->start);
                return true;
            }
            if (name->data == "stop") {
                out = TValue::integer(r->stop);
                return true;
            }
            if (name->data == "step") {
                out = TValue::integer(r->step);
                return true;
            }
            break;
        }

        case ObjType::Property: {
            Property* p = obj.as<Property>();
            if (name->data == "fget") {
                out = p->fget;
                return true;
            }
            if (name->data == "fset") {
                out = p->fset;
                return true;
            }
            break;
        }

        default: break;
        }
    }

    // builtin types: methods are natives defined on the class
    Class* cls = class_of(obj);
    if (TValue* attr = lookup(cls, name)) {
        out = bind(*attr, obj, cls);
        return true;
    }
    return false;
}

TValue VM::getattr(TValue obj, String* name) {
    TValue out;
    if (try_getattr(obj, name, out)) {
        return out;
    }

    if (obj.is<Module>()) {
        raise(b.AttributeError,
              "module '" + obj.as<Module>()->name + "' has no attribute '" + name->data + "'");
    }
    if (obj.is<Class>()) {
        raise(b.AttributeError,
              "type object '" + obj.as<Class>()->name + "' has no attribute '" + name->data + "'");
    }
    raise(b.AttributeError, "'" + type_name(obj) + "' object has no attribute '" + name->data + "'");
}

bool VM::hasattr(TValue obj, String* name) {
    TValue out;
    try {
        return try_getattr(obj, name, out);
    } catch (ScriptError& err) {
        if (isinstance(err.exception, b.AttributeError)) {
            return false;
        }
        throw;
    }
}

void VM::setattr(TValue obj, String* name, TValue value) {
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::Instance: {
            Instance* inst = obj.as<Instance>();
            if (TValue* attr = lookup(inst->cls, name)) {
                if (attr->is<Property>()) {
                    TValue setter = attr->as<Property>()->fset;
                    if (setter.is_none()) {
                        raise(b.AttributeError,
                              "property '" + name->data + "' of '" + inst->cls->name +
                                  "' object has no setter");
                    }
                    call(setter, {obj, value});
                    return;
                }
            }
            inst->attrs.set(TValue::object(name), value);
            return;
        }
        case ObjType::Class: obj.as<Class>()->dict.set(TValue::object(name), value); return;
        case ObjType::Module: obj.as<Module>()->globals->table.set(TValue::object(name), value); return;
        default: break;
        }
    }
    raise(b.AttributeError,
          "'" + type_name(obj) + "' object has no attribute '" + name->data + "' (read only)");
}

void VM::delattr(TValue obj, String* name) {
    bool removed = false;
    if (obj.is<Instance>()) {
        Instance* inst = obj.as<Instance>();
        if (TValue* attr = lookup(inst->cls, name)) {
            if (attr->is<Property>() && !attr->as<Property>()->fdel.is_none()) {
                call(attr->as<Property>()->fdel, {obj});
                return;
            }
        }
        removed = inst->attrs.erase(TValue::object(name));
    } else if (obj.is<Class>()) {
        removed = obj.as<Class>()->dict.erase(TValue::object(name));
    } else if (obj.is<Module>()) {
        removed = obj.as<Module>()->globals->table.erase(TValue::object(name));
    }
    if (!removed) {
        raise(b.AttributeError, "'" + type_name(obj) + "' object has no attribute '" + name->data + "'");
    }
}

// =============================================================================
// Items
// =============================================================================

static int64_t to_index(VM& vm, TValue key, const char* what) {
    if (key.is_integral()) {
        return key.as_int();
    }
    TValue method;
    if (vm.special(key, vm.names.__index__, method)) {
        return vm.call(method, {}).as_int();
    }
    vm.raise(vm.b.TypeError,
             std::string(what) + " indices must be integers or slices, not " + vm.type_name(key));
}

static int64_t normalize_index(VM& vm, int64_t index, int64_t size, const char* what) {
    if (index < 0) {
        index += size;
    }
    if (index < 0 || index >= size) {
        vm.raise(vm.b.IndexError, std::string(what) + " index out of range");
    }
    return index;
}

// python's PySlice_AdjustIndices
void slice_indices(VM& vm, Slice* s, int64_t length, int64_t& start, int64_t& stop, int64_t& step) {
    step = s->step.is_none() ? 1 : to_index(vm, s->step, "slice");
    if (step == 0) {
        vm.raise(vm.b.ValueError, "slice step cannot be zero");
    }

    int64_t lower = step < 0 ? -1 : 0;
    int64_t upper = step < 0 ? length - 1 : length;

    auto adjust = [&](TValue v, int64_t def) {
        if (v.is_none()) {
            return def;
        }
        int64_t x = to_index(vm, v, "slice");
        if (x < 0) {
            x += length;
            if (x < lower) {
                x = lower;
            }
        } else if (x > upper) {
            x = upper;
        }
        return x;
    };

    start = adjust(s->start, step < 0 ? upper : lower);
    stop  = adjust(s->stop, step < 0 ? lower : upper);
}

static std::vector<int64_t> slice_positions(VM& vm, Slice* s, int64_t length) {
    int64_t start, stop, step;
    slice_indices(vm, s, length, start, stop, step);

    std::vector<int64_t> out;
    if (step > 0) {
        for (int64_t i = start; i < stop; i += step) {
            out.push_back(i);
        }
    } else {
        for (int64_t i = start; i > stop; i += step) {
            out.push_back(i);
        }
    }
    return out;
}

static std::vector<TValue> slice_items(VM& vm, std::vector<TValue> const& items, Slice* s) {
    std::vector<TValue> out;
    for (int64_t i: slice_positions(vm, s, int64_t(items.size()))) {
        out.push_back(items[std::size_t(i)]);
    }
    return out;
}

TValue VM::getitem(TValue obj, TValue key) {
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::List: {
            auto& items = obj.as<List>()->items;
            if (key.is<Slice>()) {
                return TValue::object(new_list(slice_items(*this, items, key.as<Slice>())));
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "list"), int64_t(items.size()), "list");
            return items[std::size_t(i)];
        }
        case ObjType::Tuple: {
            auto& items = obj.as<Tuple>()->items;
            if (key.is<Slice>()) {
                return TValue::object(new_tuple(slice_items(*this, items, key.as<Slice>())));
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "tuple"), int64_t(items.size()), "tuple");
            return items[std::size_t(i)];
        }
        case ObjType::String: {
            String* s = obj.as<String>();
            if (key.is<Slice>()) {
                if (s->ascii) {
                    std::string out;
                    for (int64_t i: slice_positions(*this, key.as<Slice>(), s->length)) {
                        out += s->data[std::size_t(i)];
                    }
                    return str(out);
                }
                auto        chars = utf8_chars(s->data);
                std::string out;
                for (int64_t i: slice_positions(*this, key.as<Slice>(), int64_t(chars.size()))) {
                    out += chars[std::size_t(i)];
                }
                return str(out);
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "string"), s->length, "string");
            if (s->ascii) {
                return str(std::string_view(s->data).substr(std::size_t(i), 1));
            }
            return str(utf8_chars(s->data)[std::size_t(i)]);
        }
        case ObjType::Dict: {
            if (TValue* v = obj.as<Dict>()->table.find(key)) {
                return *v;
            }
            TValue exc = make_exception(b.KeyError, "");
            exc.as<Instance>()->attrs.set(TValue::object(names.args), TValue::object(new_tuple({key})));
            raise_value(exc);
        }
        case ObjType::Range: {
            Range* r = obj.as<Range>();
            if (key.is<Slice>()) {
                int64_t start, stop, step;
                slice_indices(*this, key.as<Slice>(), r->length(), start, stop, step);
                Range* out = alloc<Range>();
                out->start = r->start + start * r->step;
                out->stop  = r->start + stop * r->step;
                out->step  = r->step * step;
                return TValue::object(out);
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "range"), r->length(), "range object");
            return TValue::integer(r->start + i * r->step);
        }
        case ObjType::Instance: {
            TValue method;
            if (special(obj, names.__getitem__, method)) {
                return call(method, {key});
            }
            break;
        }
        // generic alias: list[int]
        case ObjType::Class: return obj;
        default: break;
        }
    }
    raise(b.TypeError, "'" + type_name(obj) + "' object is not subscriptable");
}

void VM::setitem(TValue obj, TValue key, TValue value) {
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::List: {
            auto& items = obj.as<List>()->items;
            if (key.is<Slice>()) {
                std::vector<TValue> values = to_vector(value);
                Slice*              s      = key.as<Slice>();
                int64_t             start, stop, step;
                slice_indices(*this, s, int64_t(items.size()), start, stop, step);

                if (step == 1) {
                    if (stop < start) {
                        stop = start;
                    }
                    items.erase(items.begin() + start, items.begin() + stop);
                    items.insert(items.begin() + start, values.begin(), values.end());
                    return;
                }
                std::vector<int64_t> positions = slice_positions(*this, s, int64_t(items.size()));
                if (positions.size() != values.size()) {
                    raise(b.ValueError,
                          "attempt to assign sequence of size " + std::to_string(values.size()) +
                              " to extended slice of size " + std::to_string(positions.size()));
                }
                for (std::size_t i = 0; i < positions.size(); i++) {
                    items[std::size_t(positions[i])] = values[i];
                }
                return;
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "list"), int64_t(items.size()), "list assignment");
            items[std::size_t(i)] = value;
            return;
        }
        case ObjType::Dict: obj.as<Dict>()->table.set(key, value); return;
        case ObjType::Instance: {
            TValue method;
            if (special(obj, names.__setitem__, method)) {
                call(method, {key, value});
                return;
            }
            break;
        }
        default: break;
        }
    }
    raise(b.TypeError, "'" + type_name(obj) + "' object does not support item assignment");
}

void VM::delitem(TValue obj, TValue key) {
    if (obj.is_obj()) {
        switch (obj.o->kind) {
        case ObjType::List: {
            auto& items = obj.as<List>()->items;
            if (key.is<Slice>()) {
                std::vector<int64_t> positions = slice_positions(*this, key.as<Slice>(), int64_t(items.size()));
                std::sort(positions.begin(), positions.end());
                for (auto it = positions.rbegin(); it != positions.rend(); ++it) {
                    items.erase(items.begin() + *it);
                }
                return;
            }
            int64_t i = normalize_index(*this, to_index(*this, key, "list"), int64_t(items.size()), "list assignment");
            items.erase(items.begin() + i);
            return;
        }
        case ObjType::Dict:
            if (!obj.as<Dict>()->table.erase(key)) {
                TValue exc = make_exception(b.KeyError, "");
                exc.as<Instance>()->attrs.set(TValue::object(names.args), TValue::object(new_tuple({key})));
                raise_value(exc);
            }
            return;
        case ObjType::Instance: {
            TValue method;
            if (special(obj, names.__delitem__, method)) {
                call(method, {key});
                return;
            }
            break;
        }
        default: break;
        }
    }
    raise(b.TypeError, "'" + type_name(obj) + "' object does not support item deletion");
}

int64_t VM::len(TValue v) {
    if (v.is_obj()) {
        switch (v.o->kind) {
        case ObjType::String: return v.as<String>()->length;
        case ObjType::List: return int64_t(v.as<List>()->items.size());
        case ObjType::Tuple: return int64_t(v.as<Tuple>()->items.size());
        case ObjType::Dict: return int64_t(v.as<Dict>()->table.size());
        case ObjType::Set: return int64_t(v.as<Set>()->table.size());
        case ObjType::Range: return v.as<Range>()->length();
        case ObjType::Instance: {
            TValue method;
            if (special(v, names.__len__, method)) {
                return call(method, {}).as_int();
            }
            break;
        }
        default: break;
        }
    }
    raise(b.TypeError, "object of type '" + type_name(v) + "' has no len()");
}

// =============================================================================
// Iteration
// =============================================================================

TValue VM::iter(TValue v) {
    if (v.is_obj()) {
        switch (v.o->kind) {
        case ObjType::List:
        case ObjType::Tuple:
        case ObjType::String: {
            Iterator* it  = alloc<Iterator>();
            it->iter_kind = IterKind::Seq;
            it->source    = v;
            return TValue::object(it);
        }
        case ObjType::Range: {
            Range*    r   = v.as<Range>();
            Iterator* it  = alloc<Iterator>();
            it->iter_kind = IterKind::Range;
            it->index     = r->start;
            it->stop      = r->stop;
            it->step      = r->step;
            return TValue::object(it);
        }
        case ObjType::Dict:
        case ObjType::Set: {
            Iterator* it  = alloc<Iterator>();
            it->iter_kind = IterKind::Table;
            it->source    = v;
            it->step      = 0;  // keys
            return TValue::object(it);
        }
        case ObjType::Iterator:
        case ObjType::Generator: return v;
        case ObjType::Instance: {
            TValue method;
            if (special(v, names.__iter__, method)) {
                return call(method, {});
            }
            if (special(v, names.__getitem__, method)) {
                // old style sequence protocol
                Iterator* it  = alloc<Iterator>();
                it->iter_kind = IterKind::Seq;
                it->source    = v;
                return TValue::object(it);
            }
            break;
        }
        default: break;
        }
    }
    raise(b.TypeError, "'" + type_name(v) + "' object is not iterable");
}

bool VM::next(TValue itv, TValue& out) {
    if (itv.is<Iterator>()) {
        Iterator* it = itv.as<Iterator>();
        switch (it->iter_kind) {
        case IterKind::Seq: {
            TValue src = it->source;
            if (src.is<List>()) {
                auto& items = src.as<List>()->items;
                if (it->index >= int64_t(items.size())) {
                    return false;
                }
                out = items[std::size_t(it->index++)];
                return true;
            }
            if (src.is<Tuple>()) {
                auto& items = src.as<Tuple>()->items;
                if (it->index >= int64_t(items.size())) {
                    return false;
                }
                out = items[std::size_t(it->index++)];
                return true;
            }
            if (src.is<String>()) {
                // index is a byte offset
                std::string const& s = src.as<String>()->data;
                if (it->index >= int64_t(s.size())) {
                    return false;
                }
                std::size_t n = std::min<std::size_t>(utf8_char_size(s[std::size_t(it->index)]),
                                                      s.size() - std::size_t(it->index));
                out           = str(std::string_view(s).substr(std::size_t(it->index), n));
                it->index += int64_t(n);
                return true;
            }
            if (src.is<Instance>()) {
                try {
                    out = getitem(src, TValue::integer(it->index++));
                    return true;
                } catch (ScriptError& err) {
                    if (isinstance(err.exception, b.IndexError) || isinstance(err.exception, b.StopIteration)) {
                        return false;
                    }
                    throw;
                }
            }
            return false;
        }
        case IterKind::Range: {
            if (it->step > 0 ? it->index >= it->stop : it->index <= it->stop) {
                return false;
            }
            out = TValue::integer(it->index);
            it->index += it->step;
            return true;
        }
        case IterKind::Table: {
            HashTable& table = it->source.is<Dict>() ? it->source.as<Dict>()->table : it->source.as<Set>()->table;
            while (it->index < int64_t(table.entries.size()) && !table.entries[std::size_t(it->index)].alive) {
                it->index += 1;
            }
            if (it->index >= int64_t(table.entries.size())) {
                return false;
            }
            auto& e = table.entries[std::size_t(it->index++)];
            switch (it->step) {
            case 0: out = e.key; break;
            case 1: out = e.value; break;
            default: out = TValue::object(new_tuple({e.key, e.value}));
            }
            return true;
        }
        case IterKind::Enumerate: {
            TValue v;
            if (!next(it->subs[0], v)) {
                return false;
            }
            out = TValue::object(new_tuple({TValue::integer(it->index++), v}));
            return true;
        }
        case IterKind::Zip: {
            if (it->subs.empty()) {
                return false;
            }
            std::vector<TValue> items;
            items.reserve(it->subs.size());
            for (TValue& sub: it->subs) {
                TValue v;
                if (!next(sub, v)) {
                    return false;
                }
                items.push_back(v);
            }
            out = TValue::object(new_tuple(std::move(items)));
            return true;
        }
        case IterKind::Map: {
            std::vector<TValue> items;
            items.reserve(it->subs.size());
            for (TValue& sub: it->subs) {
                TValue v;
                if (!next(sub, v)) {
                    return false;
                }
                items.push_back(v);
            }
            CallArgs args;
            args.pos  = items.data();
            args.npos = int(items.size());
            out       = call(it->fn, args);
            return true;
        }
        case IterKind::Filter: {
            TValue v;
            while (next(it->subs[0], v)) {
                bool keep = it->fn.is_none() ? truthy(v) : truthy(call(it->fn, {v}));
                if (keep) {
                    out = v;
                    return true;
                }
            }
            return false;
        }
        case IterKind::Reversed: {
            if (it->index < 0) {
                return false;
            }
            out = getitem(it->source, TValue::integer(it->index--));
            return true;
        }
        case IterKind::Callable: {
            TValue v = call(it->fn, {});
            if (equal(v, it->source)) {
                return false;
            }
            out = v;
            return true;
        }
        }
        return false;
    }

    if (itv.is<Generator>()) {
        return resume(itv.as<Generator>(), TValue::none(), out);
    }

    if (itv.is<Instance>()) {
        TValue method;
        if (special(itv, names.__next__, method)) {
            try {
                out = call(method, {});
                return true;
            } catch (ScriptError& err) {
                if (isinstance(err.exception, b.StopIteration)) {
                    return false;
                }
                throw;
            }
        }
    }
    raise(b.TypeError, "'" + type_name(itv) + "' object is not an iterator");
}

std::vector<TValue> VM::to_vector(TValue iterable) {
    if (iterable.is<List>()) {
        return iterable.as<List>()->items;
    }
    if (iterable.is<Tuple>()) {
        return iterable.as<Tuple>()->items;
    }
    std::vector<TValue> out;
    TValue              it = iter(iterable);
    TValue              v;
    while (next(it, v)) {
        out.push_back(v);
    }
    return out;
}

// =============================================================================
// Exceptions
// =============================================================================

TValue VM::make_exception(Class* cls, std::string const& message) {
    Instance* exc = alloc<Instance>();
    exc->cls      = cls;
    std::vector<TValue> args;
    if (!message.empty()) {
        args.push_back(str(message));
    }
    exc->attrs.set(TValue::object(names.args), TValue::object(new_tuple(std::move(args))));
    return TValue::object(exc);
}

void VM::raise(Class* cls, std::string const& message) { raise_value(make_exception(cls, message)); }

void VM::raise_value(TValue exception) { throw ScriptError{exception}; }

std::string VM::format_exception(TValue exc) {
    std::string name = exc.is<Instance>() ? exc.as<Instance>()->cls->name : type_name(exc);
    std::string msg;
    try {
        msg = to_str(exc);
    } catch (ScriptError&) {
        msg = "<exception str() failed>";
    }
    if (msg.empty()) {
        return name;
    }
    return name + ": " + msg;
}

}  // namespace rvm
}  // namespace lython
