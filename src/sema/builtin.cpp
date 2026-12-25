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

ExprNode* None() {
    static Constant cst;
    cst.shared = true;
    return &cst;
}

ExprNode* True() {
    static Constant constant(true);
    constant.shared = true;
    return &constant;
}

ExprNode* False() {
    static Constant constant(false);
    constant.shared = true;
    return &constant;
}

}  // namespace lython
