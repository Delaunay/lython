//
// Portable values (portable.h): copies of VM values that cross VMs
//

#include "rvm/portable.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace lython {
namespace rvm {

namespace {
// the conversions are entry points of the host: the dicts and sets they fill hash through
// current_vm(), `vm` is made current for their duration
struct CurrentVM {
    CurrentVM(VM& vm): previous(current_vm()) { current_vm() = &vm; }
    ~CurrentVM() { current_vm() = previous; }
    VM* previous;
};
}  // namespace

// =============================================================================
// Shared memory
// =============================================================================

namespace {

struct SharedRegion {
    uint8_t*    data = nullptr;
    std::size_t size = 0;
};

// the deleter identifies the regions (std::get_deleter on the owner)
struct SharedRegionDeleter {
    void operator()(SharedRegion* region) const {
        std::free(region->data);
        delete region;
    }
};

}  // namespace

std::shared_ptr<void> new_shared_region(std::size_t size, uint8_t*& data) {
    auto* region = new SharedRegion();
    // calloc: zeroed, aligned for any scalar (the 8 bytes atomics)
    region->data = static_cast<uint8_t*>(std::calloc(std::max<std::size_t>(size, 1), 1));
    region->size = size;
    if (region->data == nullptr) {
        delete region;
        throw std::bad_alloc();
    }
    data = region->data;
    return std::shared_ptr<SharedRegion>(region, SharedRegionDeleter());
}

bool is_shared_region(std::shared_ptr<void> const& owner) {
    return owner != nullptr && std::get_deleter<SharedRegionDeleter>(owner) != nullptr;
}

// =============================================================================
// VM value -> Portable
// =============================================================================

namespace {

struct Copier {
    VM&                     vm;
    std::vector<GCObject*>  active;  // the containers being copied (recursion)

    // a container being copied: ValueError when it holds itself
    struct Enter {
        Enter(Copier& c, GCObject* obj): c(c), depth(c.vm, " while copying a value") {
            if (std::find(c.active.begin(), c.active.end(), obj) != c.active.end()) {
                c.vm.raise(c.vm.b.ValueError, "cannot copy a recursive " + c.vm.type_name(TValue::object(obj)));
            }
            c.active.push_back(obj);
        }
        ~Enter() { c.active.pop_back(); }

        Copier&         c;
        NativeRecursion depth;
    };

    Portable::Items items(std::vector<TValue> const& values) {
        Portable::Items out;
        out.reserve(values.size());
        for (TValue const& v: values) {
            out.push_back(copy(v));
        }
        return out;
    }

    Portable::Items table_keys(HashTable& table) {
        Portable::Items out;
        for (auto& e: table.entries) {
            if (e.alive) {
                out.push_back(copy(e.key));
            }
        }
        return out;
    }

    [[noreturn]] void cannot(TValue v) {
        vm.raise(vm.b.TypeError, "cannot copy a '" + vm.type_name(v) + "' object to another VM");
    }

    Portable copy(TValue v) {
        using K = Portable::Kind;
        switch (v.type) {
        case VType::None: return Portable();
        case VType::Bool: return Portable(K::Bool, int64_t(v.b));
        case VType::Int: return Portable(K::Int, v.i);
        case VType::Float: return Portable(K::Float, v.f);
        case VType::Undef: cannot(v);
        case VType::Obj: break;
        }
        if (v.same(vm.ellipsis)) {
            return Portable(K::Ellipsis, std::monostate());
        }
        // the instances of the user subclasses of the builtin types would lose their class
        if (v.o->subclass != nullptr) {
            cannot(v);
        }
        switch (v.o->kind) {
        case ObjType::String: return Portable(K::Str, v.as<String>()->data);
        case ObjType::Bytes: return Portable(K::Bytes, v.as<Bytes>()->data);
        case ObjType::ByteArray: return Portable(K::ByteArray, v.as<ByteArray>()->data.str());
        case ObjType::Long: return Portable(K::Long, v.as<Long>()->value);
        case ObjType::BoxedFloat: return Portable(K::Float, v.as<BoxedFloat>()->value);
        case ObjType::Complex: {
            Complex* c = v.as<Complex>();
            return Portable(K::Complex, std::complex<double>(c->real, c->imag));
        }
        case ObjType::Tuple: {
            Enter enter(*this, v.o);
            return Portable(K::Tuple, items(v.as<Tuple>()->items));
        }
        case ObjType::List: {
            Enter enter(*this, v.o);
            return Portable(K::List, items(v.as<List>()->items));
        }
        case ObjType::Set: {
            Enter enter(*this, v.o);
            Set* s = v.as<Set>();
            return Portable(s->frozen ? K::FrozenSet : K::Set, table_keys(s->table));
        }
        case ObjType::Dict: {
            Enter           enter(*this, v.o);
            Portable::Items out;
            for (auto& e: v.as<Dict>()->table.entries) {
                if (e.alive) {
                    out.push_back(copy(e.key));
                    out.push_back(copy(e.value));
                }
            }
            return Portable(K::Dict, std::move(out));
        }
        case ObjType::MemoryView: {
            buffer::MemoryView const& mv = v.as<MemoryView>()->view;
            if (mv.released()) {
                vm.raise(vm.b.ValueError, "operation forbidden on released memoryview object");
            }
            if (!is_shared_region(mv.keepalive())) {
                vm.raise(vm.b.TypeError,
                         "cannot copy a 'memoryview' object to another VM: only the views of shared "
                         "memory (threads.shared_buffer) are shared, send bytes(view) to copy it");
            }
            auto pv       = std::make_shared<PortableView>();
            pv->view      = mv.view();
            pv->keepalive = mv.keepalive();
            return Portable(K::View, std::move(pv));
        }
        case ObjType::Instance: {
            Instance* inst = v.as<Instance>();
            if (inst->native != nullptr) {
                return Portable(K::Native, inst->native);
            }
            cannot(v);
        }
        default: cannot(v);
        }
    }
};

}  // namespace

Portable to_portable(VM& vm, TValue value) {
    CurrentVM current(vm);
    Copier    copier{vm, {}};
    return copier.copy(value);
}

// =============================================================================
// Portable -> VM value
// =============================================================================

namespace {

TValue make(VM& vm, Portable const& p);

std::vector<TValue> make_items(VM& vm, Portable::Items const& items, Pin& pin) {
    std::vector<TValue> out;
    out.reserve(items.size());
    for (Portable const& item: items) {
        out.push_back(make(vm, item));
        pin.add(out.back());
    }
    return out;
}

TValue make(VM& vm, Portable const& p) {
    using K = Portable::Kind;
    switch (p.kind) {
    case K::None: return TValue::none();
    case K::Bool: return TValue::boolean(p.integer() != 0);
    case K::Int: return TValue::integer(p.integer());
    case K::Long: return vm.make_int(std::get<lython::BigInt>(p.data));
    case K::Float: return TValue::number(p.number());
    case K::Complex: {
        auto c = std::get<std::complex<double>>(p.data);
        return vm.new_complex(c.real(), c.imag());
    }
    case K::Str: return vm.str(p.text());
    case K::Bytes: return vm.new_bytes(p.text());
    case K::ByteArray: return vm.new_bytearray(buffer::ByteArray(std::string_view(p.text())));
    case K::Ellipsis: return vm.ellipsis;
    case K::Tuple: {
        NativeRecursion depth(vm, " while copying a value");
        Pin             pin(vm, {});
        return TValue::object(vm.new_tuple(make_items(vm, p.items(), pin)));
    }
    case K::List: {
        NativeRecursion depth(vm, " while copying a value");
        Pin             pin(vm, {});
        return TValue::object(vm.new_list(make_items(vm, p.items(), pin)));
    }
    case K::Set:
    case K::FrozenSet: {
        NativeRecursion depth(vm, " while copying a value");
        Set*            s = vm.new_set();
        Pin             pin(vm, {TValue::object(s)});
        for (Portable const& item: p.items()) {
            TValue key = make(vm, item);
            pin.add(key);
            s->table.set(key, TValue::none());
        }
        s->frozen = p.kind == K::FrozenSet;
        return TValue::object(s);
    }
    case K::Dict: {
        NativeRecursion        depth(vm, " while copying a value");
        Dict*                  d     = vm.new_dict();
        Pin                    pin(vm, {TValue::object(d)});
        Portable::Items const& items = p.items();
        for (std::size_t i = 0; i + 1 < items.size(); i += 2) {
            TValue key = make(vm, items[i]);
            pin.add(key);
            TValue value = make(vm, items[i + 1]);
            pin.add(value);
            d->table.set(key, value);
        }
        return TValue::object(d);
    }
    case K::View: {
        auto const& pv = std::get<std::shared_ptr<PortableView>>(p.data);
        return vm.new_memoryview(buffer::MemoryView(pv->view, nullptr, pv->keepalive));
    }
    case K::Native: {
        auto const& state = std::get<std::shared_ptr<NativeState>>(p.data);
        TValue      v     = state->wrap(vm, state);
        if (v.is_undef()) {
            vm.raise(vm.b.TypeError, "this object can not be used by another VM");
        }
        return v;
    }
    }
    return TValue::none();
}

}  // namespace

TValue from_portable(VM& vm, Portable const& value) {
    CurrentVM current(vm);
    // the values made are held by C++ code until they are in their containers
    NoGC guard(vm);
    return make(vm, value);
}

// =============================================================================
// repr
// =============================================================================

std::string Portable::repr() const {
    auto join = [](Items const& items, std::string const& sep, std::size_t step) {
        std::string out;
        for (std::size_t i = 0; i < items.size(); i += step) {
            if (i > 0) {
                out += ", ";
            }
            out += items[i].repr();
            if (step == 2 && i + 1 < items.size()) {
                out += sep + items[i + 1].repr();
            }
        }
        return out;
    };
    switch (kind) {
    case Kind::None: return "None";
    case Kind::Bool: return integer() != 0 ? "True" : "False";
    case Kind::Int: return std::to_string(integer());
    case Kind::Long: return std::get<lython::BigInt>(data).to_string();
    case Kind::Float: return float_repr(number());
    case Kind::Complex: {
        auto c = std::get<std::complex<double>>(data);
        return complex_repr(c.real(), c.imag());
    }
    case Kind::Str: return string_repr(text());
    case Kind::Bytes: return bytes_repr(text());
    case Kind::ByteArray: return "bytearray(" + bytes_repr(text()) + ")";
    case Kind::Ellipsis: return "Ellipsis";
    case Kind::Tuple: return items().size() == 1 ? "(" + items()[0].repr() + ",)" : "(" + join(items(), "", 1) + ")";
    case Kind::List: return "[" + join(items(), "", 1) + "]";
    case Kind::Dict: return "{" + join(items(), ": ", 2) + "}";
    case Kind::Set: return items().empty() ? "set()" : "{" + join(items(), "", 1) + "}";
    case Kind::FrozenSet: return items().empty() ? "frozenset()" : "frozenset({" + join(items(), "", 1) + "})";
    case Kind::View: return "<shared memory>";
    case Kind::Native: return "<native object>";
    }
    return "?";
}

// =============================================================================
// Exceptions
// =============================================================================

namespace {

std::string class_module(VM& vm, Class* cls) {
    TValue* mod = cls->dict.find_str(vm.intern("__module__"));
    if (mod != nullptr && mod->is<String>()) {
        return mod->as<String>()->data;
    }
    return "builtins";
}

// the class `module.qualname` in vm (null when it is not there)
Class* find_class(VM& vm, std::string const& module, std::string const& qualname) {
    TValue scope;
    if (module == "builtins") {
        scope = TValue::object(vm.builtins_module);
    } else {
        // the modules the VM imported (the main module of a thread is `__mp_main__`, the
        // same code as `__main__`), then an import
        for (std::string const& name: {module,
                                       module == "__mp_main__" ? std::string("__main__")
                                       : module == "__main__"  ? std::string("__mp_main__")
                                                               : std::string()}) {
            if (TValue* found = name.empty() ? nullptr : vm.modules->table.find(vm.str(name))) {
                scope = *found;
                break;
            }
        }
        if (scope.is_undef() && module != "__main__" && module != "__mp_main__") {
            try {
                scope = vm.import(module, nullptr);
            } catch (ScriptError&) {
                return nullptr;
            }
        }
    }
    if (scope.is_undef()) {
        return nullptr;
    }
    std::size_t start = 0;
    while (start <= qualname.size()) {
        std::size_t end  = qualname.find('.', start);
        std::string part = qualname.substr(start, end == std::string::npos ? std::string::npos : end - start);
        try {
            scope = vm.getattr(scope, vm.intern(part));
        } catch (ScriptError&) {
            return nullptr;
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return scope.is<Class>() ? scope.as<Class>() : nullptr;
}

}  // namespace

PortableException to_portable_exception(VM& vm, TValue exc) {
    PortableException out;
    Class*            cls = vm.class_of(exc);
    out.module            = class_module(vm, cls);
    out.qualname          = cls->qualname.empty() ? cls->name : cls->qualname;
    try {
        out.message = vm.to_str(exc);
    } catch (ScriptError&) {
        out.message = "<exception str() failed>";
    }
    Portable::Items args;
    if (exc.is<Instance>()) {
        TValue tuple = vm.exc_args(exc);
        if (tuple.is<Tuple>()) {
            for (TValue const& arg: tuple.as<Tuple>()->items) {
                try {
                    args.push_back(to_portable(vm, arg));
                } catch (ScriptError&) {
                    std::string text;
                    try {
                        text = vm.to_str(arg);
                    } catch (ScriptError&) {
                        text = "<unprintable " + vm.type_name(arg) + " object>";
                    }
                    args.push_back(Portable(Portable::Kind::Str, text));
                }
            }
        }
    }
    out.args = Portable(Portable::Kind::Tuple, std::move(args));
    try {
        out.traceback = vm.format_uncaught(exc);
    } catch (ScriptError&) {
        out.traceback = out.qualname + ": " + out.message + "\n";
    }
    return out;
}

TValue from_portable_exception(VM& vm, PortableException const& exc) {
    CurrentVM current(vm);
    NoGC      guard(vm);
    Class* cls = find_class(vm, exc.module, exc.qualname);
    if (cls != nullptr && vm.issubclass(cls, vm.b.BaseException)) {
        try {
            TValue args = from_portable(vm, exc.args);
            Pin    pin(vm, {args});
            auto&  items = args.as<Tuple>()->items;
            CallArgs call;
            call.pos     = items.data();
            call.npos    = int(items.size());
            TValue value = vm.call(TValue::object(cls), call);
            if (vm.isinstance(value, vm.b.BaseException)) {
                return value;
            }
        } catch (ScriptError&) {
        }
    }
    std::string name = exc.module == "builtins" ? exc.qualname : exc.module + "." + exc.qualname;
    return vm.make_exception(vm.b.RuntimeError, exc.message.empty() ? name : name + ": " + exc.message);
}

}  // namespace rvm
}  // namespace lython
