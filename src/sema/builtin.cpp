#include "sema/builtin.h"

namespace lython {

BuiltinType make_type(String const& name) {
    auto expr   = BuiltinType();
    expr.name   = name;
    expr.shared = true;  // used by every analysis (see GCObject::new_object)
    return expr;
}

#define TYPE(name, _)                                   \
    TypeExpr* name##_t() {                              \
        static BuiltinType type##_v = make_type(#name); \
        return &type##_v;                               \
    }

BUILTIN_TYPES(TYPE)

#undef TYPE

// the constants are shared like the types: marked once, by their (thread safe) initialization,
// not on every call (the calls run on the threads of the VMs at the same time)
static Constant* shared_constant(Constant* constant) {
    constant->shared = true;
    return constant;
}

ExprNode* None() {
    static Constant  cst;
    static Constant* shared = shared_constant(&cst);
    return shared;
}

ExprNode* True() {
    static Constant  constant(true);
    static Constant* shared = shared_constant(&constant);
    return shared;
}

ExprNode* False() {
    static Constant  constant(false);
    static Constant* shared = shared_constant(&constant);
    return shared;
}

}  // namespace lython
