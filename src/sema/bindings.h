#ifndef LYTHON_SEMA_BINDINGS_HEADER
#define LYTHON_SEMA_BINDINGS_HEADER

#include "dependencies/coz_wrap.h"
#include "sema/builtin.h"

namespace lython {

struct BindingEntry {
    BindingEntry(StringRef a       = StringRef(),
                 Node*     b       = nullptr,
                 TypeExpr* c       = nullptr,
                 int       type_id = -1,
                 int       store_id = -1,
                 bool      d       = false):
        name(a),
        value(b), type(c), type_id(type_id), store_id(store_id), forward(d)
    {}

    bool operator==(BindingEntry const& b) const {
        return name == b.name && value == b.value && type == b.type;
    }

    StringRef name;
    Node*     value   = nullptr;
    TypeExpr* type    = nullptr;
    int       type_id = -1;
    int       store_id = 0;
    int       load_id  = 0;
    bool      annotated = false;  // `x: T`: the container element type is checked (`x[0] = v`)
    bool      type_param = false; // def f[T] / class C[T]: T is an unknown type in annotations
    // a forward reference: the name of the module is bound after this point (a function or a
    // class defined below it), the binding is the definition itself, its type is not known yet
    bool      forward = false;
    // bound by an import (`import m`, `from m import x`, `from m import *`): the value is a node
    // of the module read, a reference the ownership audit skips (SemanticAnalyser::audit_ownership)
    bool      imported = false;
    // one name, one type: the target of the first binding of the name in its scope (`x` of
    // `x: i32 = 1`), the related location of the report when the name is bound again with
    // another type. Carried over by the later bindings of the name in the same scope
    Node*     declaration = nullptr;
};

std::ostream& print(std::ostream& out, BindingEntry const& entry);

struct Bindings {
    Bindings();

    struct Name* make_reference(Node* parent, StringRef const& name, ExprNode* type = nullptr);

    // returns the varid it was inserted as
    int add(StringRef const& name, Node* value, TypeExpr* type, int type_id = -1, int store_id = -1,
            bool forward = false);

    // the forward reference of `name`: the binding of the definition of the module bound after
    // this point (nullptr when the name is not forward bound)
    BindingEntry const* forward(StringRef const& name) const;

    // the forward references added to `bindings` (in order), dropped by drop_forward
    Array<int> forward_ids;
    void       drop_forward();

    BindingEntry* find(StringRef const& name) const {
        lyassert(bindings.size() > 0 , "");
        int last = int(bindings.size()) - 1;

        for(int i = last; i >= 0; i--){
            if (i < hidden_end && i >= hidden_begin) {
                i = hidden_begin;
                continue;
            }
            BindingEntry const& entry = bindings[i];
            // the forward references are not bindings of this point: they are seen only from a
            // function or a method, through Bindings::forward
            if (!entry.forward && name == entry.name) {
                return const_cast<BindingEntry*>(&entry);
            }
        }

        return nullptr;
    } 

#define GETTER(type, attr, default)             \
    type attr(StringRef const& name) {          \
        if (BindingEntry* entry = find(name)) { \
            return entry->attr;                 \
        }                                       \
        return default;                         \
    }

#define SETTER(type, attr)                              \
    void set_##attr(StringRef const& name, type value) {  \
        if (BindingEntry* entry = find(name)) {         \
            entry->attr = value;                        \
        }                                               \
    }

    GETTER(Node*, value, nullptr)
    GETTER(TypeExpr*, type, nullptr)

    SETTER(Node*, value)
    SETTER(TypeExpr*, type)

    String __str__() const {
        StringStream ss;
        dump(ss);
        return ss.str();
    }

    void dump(std::ostream& out) const;

    Array<BindingEntry> bindings;

    // We keep track of when the global binding starts
    // so we know when we need to do a dynamic lookup of a static one
    int  global_index = 0;
    bool nested       = false;

    // the bindings find does not see: [hidden_begin, hidden_end) (the parameters of a function
    // while its annotations are resolved)
    int hidden_begin = 0;
    int hidden_end   = 0;
};

struct Scope {
    Scope(Bindings& array): bindings(array), oldsize(bindings.bindings.size()) {
        bindings.nested = true;
    }

    ~Scope() {
        bindings.bindings.resize(oldsize);
        bindings.nested = false;
    }

    Bindings&   bindings;
    std::size_t oldsize;
};

struct ScopedFlag {
    ScopedFlag(Dict<StringRef, bool>& array, StringRef flag): flags(array), flag(flag) {
        flags[flag] = true;
    }

    ~ScopedFlag() { flags.erase(flag); }

    Dict<StringRef, bool>& flags;
    StringRef              flag;
};

}  // namespace lython

#endif