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

TypeExpr* builtin_function_t() {
    static BuiltinType type = make_type("builtin_function");
    return &type;
}

Array<String> const& builtin_functions() {
    static Array<String> names = {
        // typed from their arguments
        "abs", "all", "any", "chr", "enumerate", "hash", "id", "input", "isinstance",
        "len", "max", "min", "ord", "print", "range", "repr", "reversed", "round", "sorted",
        "sum", "zip",
        // str(x), bool(x), i32(x) are calls to the builtin types
        // accepted, result unknown
        "bin", "callable", "divmod", "filter", "format", "getattr", "hasattr", "hex", "iter",
        "map", "next", "oct", "open", "pow", "setattr", "super", "type", "vars",
    };
    return names;
}

}  // namespace lython