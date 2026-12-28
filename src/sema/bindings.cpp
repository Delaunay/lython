#include "sema/bindings.h"
#include "ast/ops.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

namespace lython {

Bindings::Bindings() {
    bindings.reserve(128);

#define TYPE(name, native) add(String(#name), name##_t(), Type_t(), meta::type_id<native>());

    BUILTIN_TYPES(TYPE)

#undef TYPE

    // Builtin constant
    add(String("None"), None(), None_t());
    add(String("True"), True(), bool_t());
    add(String("False"), False(), bool_t());

    // python's float is a double: `float` is an alias of f64 (resolve_type uses the name of the
    // BuiltinType, f64)
    add(String("float"), f64_t(), Type_t(), meta::type_id<float64>());

    // the builtin functions and classes come from builtins.pyi (SemanticAnalyser constructor)
}

std::ostream& print(std::ostream& out, int i, BindingEntry const& entry);

void Bindings::dump(std::ostream& out) const {
    auto big   = String(40, '-');
    auto small = String(20, '-');
    auto sep   = fmt::format("{:>40}-+-{:>20}-+-{}", big, small, small);

    out << sep << '\n';
    out << fmt::format("    {:40} | {:20} | {}", "name", "type", "value") << "\n";
    out << sep << '\n';
    int i = 0;
    for (auto& e: bindings) {
        print(out, i, e);
        i += 1;
    }
    out << sep << '\n';
}

inline std::ostream& print(std::ostream& out, int i, BindingEntry const& entry) {
    String n = str(entry.name);
    String v = str(entry.value);
    String t = str(entry.type);

    auto frags = split('\n', v);

    out << fmt::format("{:3d} {:>40} | {:>20} | {}", i, n, t, frags[0]) << '\n';

    for (int i = 1; i < frags.size(); i++) {
        if (strip(frags[i]) == "") {
            continue;
        }
        out << fmt::format("    {:>40} | {:>20} | {}", "", "", frags[i]) << '\n';
    }
    return out;
}

// the forward reference of `name`: the binding of the definition of the module bound after this
// point (the names of the module are bound before its body is analysed, see SemanticAnalyser)
BindingEntry const* Bindings::forward(StringRef const& name) const {
    for (int i = int(bindings.size()) - 1; i >= 0; i--) {
        BindingEntry const& entry = bindings[i];
        if (entry.forward && entry.name == name) {
            return &entry;
        }
    }
    return nullptr;
}

// the forward bindings are dropped: the module level bindings are the real ones
void Bindings::drop_forward() {
    for (int i: forward_ids) {
        if (i >= 0 && i < int(bindings.size())) {
            bindings[i].name = StringRef();
        }
    }
    forward_ids.clear();
}

// returns the varid it was inserted as
int Bindings::add(StringRef const& name, Node* value, TypeExpr* type, int type_id, int store_id,
                  bool forward) {
    COZ_BEGIN("T::Bindings::add");

    // It is possile the name is missing during edit
    // lyassert(name != StringRef(), "Should have a name");

    bool dynamic = !nested;
    int  id      = int(bindings.size());
    bindings.push_back({name, value, type, type_id, store_id < 0 ? id : store_id, forward});
    if (forward) {
        forward_ids.push_back(id);
    }

    if (!nested) {
        global_index += 1;
    }

    COZ_PROGRESS_NAMED("Bindings::add");
    COZ_END("T::Bindings::add");
    return id;
}

struct Name* Bindings::make_reference(Node* parent, StringRef const& name, ExprNode* type) {
    Name* ref = parent->new_object<Name>();
    ref->id   = name;
    ref->ctx  = ExprContext::Load;
    ref->type = type;
    return ref;
}

}  // namespace lython