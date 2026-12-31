#include "lexer/literals.h"
#include "ast/values/value.h"

namespace lython {

bool Value::operator==(Value const& val) const {
    if (tag == val.tag) {
        // is there a risk that when the value is smaller some garbage remain ?
        switch (meta::ValueTypes(tag)) {

#define CASE(type, name) \
    case meta::ValueTypes::name: return value.name == val.value.name;
            KIWI_VALUE_TYPES(CASE)
#undef CASE
        // the types of the registry are not in the enum above: they are compared through the
        // operator of their type, the ones the AST holds (an imaginary, bytes, an ellipsis, a
        // BigInt) included. Without this a value of such a type is never equal to another one of
        // the same type: the tree walks that compare the values of the constants report a
        // difference between two trees that hold the same literal
        default: {
            if (tag == meta::type_id<Imaginary>()) {
                return as<Imaginary>() == val.as<Imaginary>();
            }
            if (tag == meta::type_id<Bytes>()) {
                return as<Bytes>() == val.as<Bytes>();
            }
            if (tag == meta::type_id<_Ellipsis>()) {
                return as<_Ellipsis>() == val.as<_Ellipsis>();
            }
            if (tag == meta::type_id<BigInt>()) {
                return as<BigInt>() == val.as<BigInt>();
            }
            if (tag == meta::type_id<String>()) {
                // a String is held in the stack by its type (KIWI_VALUE_TYPES), so the switch
                // above holds it too: this is the tag of the String the printer makes
                return as<String>() == val.as<String>();
            }
            return false;
        }
    case meta::ValueTypes::Max:
        return false;
        }
    }

    return false;
}

Value binary_invoke(void* ctx, Value fun, Value a, Value b) {
    Array<Value> value_args = {a, b};
    return fun.as<Function>()(ctx, value_args);
}

Value unary_invoke(void* ctx, Value fun, Value a) {
    Array<Value> value_args = {a};
    return fun.as<Function>()(ctx, value_args);
}

thread_local GetterError Value::global_err = GetterError{false};


std::ostream& ostream_op(std::ostream& os, bool const& v) { 
    if (v) 
        return os << "True"; 
    return os << "False"; 
}
std::ostream& ostream_op(std::ostream& os, uint64 const& v) { return os << v; }
std::ostream& ostream_op(std::ostream& os, int64 const& v) { return os << v; }
std::ostream& ostream_op(std::ostream& os, uint32 const& v) { return os << v; }
std::ostream& ostream_op(std::ostream& os, int32 const& v) { return os << v; }
std::ostream& ostream_op(std::ostream& os, uint16 const& v) { return os << v; }
std::ostream& ostream_op(std::ostream& os, int16 const& v) { return os << v; }
std::ostream& ostream_op(std::ostream& os, uint8 const& v) { return os << v; }
std::ostream& ostream_op(std::ostream& os, int8 const& v) { return os << v; }
std::ostream& ostream_op(std::ostream& os, float32 const& v) { 
    // python repr, shortest round trip (1.0, 1e+20, 0.1)
    return os << float_repr(v); 
}
std::ostream& ostream_op(std::ostream& os, float64 const& v) { 
    return os << float_repr(v);  
}
std::ostream& ostream_op(std::ostream& os, Function const& v) { return os << "Function"; }
std::ostream& ostream_op(std::ostream& os, _None const& v) { return os << "None"; }
std::ostream& ostream_op(std::ostream& os, _Invalid const& v) { return os << "Invalid"; }

std::ostream& ostream_op(std::ostream& os, Pointf const& v) { return os << "Point(" << v.x << ", " << v.y << ")"; }
std::ostream& ostream_op(std::ostream& os, Pointi const& v) { return os << "Point(" << v.x << ", " << v.y << ")"; }
std::ostream& ostream_op(std::ostream& os, Color const& v) { return os << "Color("<< v.r << ", " << v.g << v.b << ", " << v.a << ")"; }

std::ostream& operator<<(std::ostream& os, Value const& v) {
    switch (meta::ValueTypes(v.tag)) {
#define CASE(type, name)                            \
    case meta::ValueTypes::name:                    \
            return ostream_op(os, v.value.name);
        
        KIWI_VALUE_TYPES(CASE)
#undef CASE

    case meta::ValueTypes::Max: break;
    }

    static int strtid = meta::type_id<String>();

    if (strtid == v.tag) {
        return os << '"' << v.as<String const&>() << '"';
    }

    auto& registry = meta::TypeRegistry::instance();
    auto& meta = registry.get(v.tag);

    if (meta.printer) {
        meta.printer(os, v);
        return os;
    }

    // we could insert a function for a given typeid
    return os << "obj";
}

std::ostream& Value::print(std::ostream& os) const {
    return os << (*this);
}

String Value::__repr__() const {
    StringStream ss;
    debug_print(ss);
    return ss.str();
}

std::ostream& Value::debug_print(std::ostream& os) const {
    switch (meta::ValueTypes(tag)) {
#define CASE(type, name)                            \
    case meta::ValueTypes::name:                    \
            return os << value.name << ": " << #type;
        
        KIWI_VALUE_TYPES(CASE)
#undef CASE

    case meta::ValueTypes::Max: break;
    }

    meta::ClassMetadata& meta = meta::classmeta(tag);
    if (meta.printer) {
        meta.printer(os, *this);
        return os << ": " << meta.name;
    }
    return os << "obj: " << meta.name;
}


bool Value::destroy() {
    meta::ClassMetadata& metadata = meta::classmeta(tag);

    if (metadata.deleter) {
        metadata.deleter(nullptr, *this);
        return true;
    }
    return false;
}

Value Value::copy() const {
    auto& registry = meta::TypeRegistry::instance();
    auto& meta = registry.get(tag);
    if (meta.copier) {
        return meta.copier(*this);
    }
    return Value();
}

Value Value::ref() {
    // skip lookup for common types
    switch (meta::ValueTypes(tag)) {
#define CASE(type, name)                            \
    case meta::ValueTypes::name:                    \
            return _ref<type>::ref(*this);
        KIWI_VALUE_TYPES(CASE)
#undef CASE

    case meta::ValueTypes::Max: break;
    }

    auto& registry = meta::TypeRegistry::instance();
    auto& meta = registry.get(tag);
    if (meta.ref) {
        return meta.ref(*this);
    }
    
    return *this;
}

std::size_t Value::hash() const {
    auto& registry = meta::TypeRegistry::instance();
    auto& meta = registry.get(tag);
    if (meta.hasher) {
        return meta.hasher(*this);
    }
    return 0;
}

bool register_metadata(int type_id, const char* name, ValueDeleter deleter, ValueCopier copier, ValuePrinter printer, ValueHash hasher, ValueRef     refmaker) {
    auto& registry = meta::TypeRegistry::instance();
    auto& meta = registry.get(type_id);
    meta.name    = name;

    meta.deleter = deleter;
    meta.copier  = copier;
    meta.printer = printer;
    meta.hasher  = hasher;
    meta.ref     = refmaker;

    return true;
}

uint8* value_memory(meta::ClassMetadata const& meta, Value& obj) {
    if (meta.size <= sizeof(Value::Holder) && meta.is_trivially_copyable) {
        return (uint8*)(&obj.value);
    } else {
        return (uint8*)(obj.value.obj);
    }
}


// Find the property `name` of the object held by `obj`
static meta::Property* find_property(meta::ClassMetadata& meta, String const& name) {
    for(meta::Property& member: meta.members) {
        if (String(member.name.c_str()) == name) {
            return &member;
        }
    }
    return nullptr;
}

// Properties work on the object itself, not on the Value holding it
Value getattr(Value obj, String const& name)
{
    meta::ClassMetadata& meta = meta::classmeta(obj.tag);
    if (meta::Property* member = find_property(meta, name)) {
        return member->impl_getattr(value_memory(meta, obj));
    }

    kwassert(false, "Not handled");
    return Value(_None());
}

Value getattrref(Value& obj, String const& name)
{
    meta::ClassMetadata& meta = meta::classmeta(obj.tag);
    meta::Property* member = find_property(meta, name);
    if (member != nullptr && member->impl_getattrref != nullptr) {
        return member->impl_getattrref(value_memory(meta, obj));
    }

    kwassert(false, "Not handled");
    return Value(_None());
}

Value make_pointer(int tag, void* ptr) {
    Value vptr;
    vptr.tag = tag;
    vptr.value.obj = ptr;
    return vptr;
};


Value setattr(Value& obj, String const& name, Value val) {
    meta::ClassMetadata& meta = meta::classmeta(obj.tag);
    if (meta::Property* member = find_property(meta, name)) {
        member->impl_setattr(value_memory(meta, obj), val);
        return Value(true);
    }

    kwassert(false, "Not handled");
    return Value(false);
}


Value Value::operator() (void* ctx, Array<Value> args) {
    if (meta::type_id<Function>() == tag) {
        return as<Function>()(ctx, args);
    }
    return Value();
}

namespace meta {

Value Property::getattr(void* obj) {
    return impl_getattr(obj);
}

}

}  // namespace lython
