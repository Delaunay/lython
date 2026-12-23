#include "sema/builtin.h"

namespace lython {

BuiltinType make_type(String const& name) {
    auto expr = BuiltinType();
    expr.name = name;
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
    return &cst;
}

ExprNode* True() {
    static Constant constant(true);
    return &constant;
}

ExprNode* False() {
    static Constant constant(false);
    return &constant;
}

TypeExpr* range_t() {
    // Types are referenced by name, like resolved annotations are
    static Name      i32;
    static ArrayType array;
    static Arrow     arrow;
    static bool      init = false;
    if (!init) {
        i32.id      = StringRef("i32");
        i32.type    = Type_t();
        array.value = &i32;
        arrow.args.push_back(&i32);
        arrow.names.push_back(StringRef("stop"));
        arrow.returns = &array;
        init          = true;
    }
    return &arrow;
}

}  // namespace lython