#include "comptime/constant.h"

#include "lexer/literals.h"
#include "rvm/vm.h"

#include <cmath>

namespace lython {
namespace comptime {

String float_source(double f) {
    if (std::isnan(f)) {
        return "(1e309 - 1e309)";
    }
    if (std::isinf(f)) {
        return f > 0 ? "1e309" : "-1e309";
    }
    return float_repr(f);
}

namespace {

struct ToAst {
    rvm::VM&              vm;
    Node*                 owner;
    ConstantLimits const& limits;
    bool                  frozenset_builtin;
    std::size_t           items = 0;

    Constant* constant(Value value) {
        Constant* cst = owner->new_object<Constant>();
        cst->value    = value;
        return cst;
    }

    // the elements of a tuple / frozenset, nullptr when one has no constant form
    TupleExpr* tuple(std::vector<rvm::TValue> const& values) {
        items += values.size();
        if (items > limits.max_items) {
            return nullptr;
        }
        Array<ExprNode*> elts;
        for (rvm::TValue const& item: values) {
            ExprNode* elt = convert(item);
            if (elt == nullptr) {
                return nullptr;
            }
            elts.push_back(elt);
        }
        TupleExpr* expr = owner->new_object<TupleExpr>();
        expr->ctx       = ExprContext::Load;
        expr->elts      = elts;
        return expr;
    }

    ExprNode* convert(rvm::TValue v) {
        switch (v.type) {
        case rvm::VType::Undef: return nullptr;
        case rvm::VType::None: return constant(make_value<_None>());
        case rvm::VType::Bool: return constant(make_value<bool>(v.b));
        case rvm::VType::Int:
            if (v.i >= INT32_MIN && v.i <= INT32_MAX) {
                return constant(make_value<int32>(int32(v.i)));
            }
            return constant(make_value<int64>(int64(v.i)));
        case rvm::VType::Float: {
            Constant* cst = constant(make_value<float64>(v.f));
            cst->source   = float_source(v.f);
            return cst;
        }
        case rvm::VType::Obj: break;
        }

        rvm::GCObject* o = v.o;
        if (o->subclass != nullptr) {
            return nullptr;
        }
        switch (o->kind) {
        case rvm::ObjType::String: {
            std::string const& data = v.as<rvm::String>()->data;
            if (data.size() > limits.max_string) {
                return nullptr;
            }
            return constant(make_value<String>(String(data.data(), data.size())));
        }
        case rvm::ObjType::Bytes: {
            std::string const& data = v.as<rvm::Bytes>()->data;
            if (data.size() > limits.max_string) {
                return nullptr;
            }
            return constant(make_bytes(String(data.data(), data.size())));
        }
        case rvm::ObjType::Long: {
            BigInt const& value = v.as<rvm::Long>()->value;
            if (value.bit_length() > limits.max_int_bits) {
                return nullptr;
            }
            if (value.fits_int64()) {
                return constant(make_value<int64>(int64(value.to_int64())));
            }
            return constant(make_bigint(value));
        }
        case rvm::ObjType::Complex: {
            rvm::Complex* c = v.as<rvm::Complex>();
            return constant(make_complex(c->real, c->imag));
        }
        case rvm::ObjType::Ellipsis: return constant(make_ellipsis());
        case rvm::ObjType::Tuple: return tuple(v.as<rvm::Tuple>()->items);
        case rvm::ObjType::Set: {
            rvm::Set* set = v.as<rvm::Set>();
            if (!set->frozen || !frozenset_builtin) {
                return nullptr;
            }
            std::vector<rvm::TValue> values;
            for (rvm::HashTable::Entry const& entry: set->table.entries) {
                if (entry.alive) {
                    values.push_back(entry.key);
                }
            }
            TupleExpr* elts = tuple(values);
            if (elts == nullptr) {
                return nullptr;
            }
            Name* fn = owner->new_object<Name>();
            fn->id   = StringRef("frozenset");
            fn->ctx  = ExprContext::Load;
            Call* call = owner->new_object<Call>();
            call->func = fn;
            call->args.push_back(elts);
            return call;
        }
        default: return nullptr;
        }
    }
};

// frozenset((...)): the form of a frozenset constant
TupleExpr const* frozenset_items(ExprNode const* node) {
    Call const* call = cast<Call>(node);
    if (call == nullptr || call->args.size() != 1 || !call->keywords.empty() || !call->varargs.empty()) {
        return nullptr;
    }
    Name const* fn = cast<Name>(call->func);
    if (fn == nullptr || fn->id != StringRef("frozenset")) {
        return nullptr;
    }
    return cast<TupleExpr>(call->args[0]);
}

}  // namespace

ExprNode*
to_ast(rvm::VM& vm, rvm::TValue v, Node* owner, ConstantLimits const& limits, bool frozenset_builtin) {
    ToAst convert{vm, owner, limits, frozenset_builtin};
    return convert.convert(v);
}

bool to_value(rvm::VM& vm, ExprNode const* node, rvm::TValue& out) {
    if (Constant const* cst = cast<Constant>(node)) {
        Value const& value = cst->value;
        if (value.is_type<_None>()) {
            out = rvm::TValue::none();
        } else if (value.is_type<bool>()) {
            out = rvm::TValue::boolean(value.as<bool>());
        } else if (value.is_type<int32>()) {
            out = rvm::TValue::integer(value.as<int32>());
        } else if (value.is_type<int64>()) {
            out = rvm::TValue::integer(value.as<int64>());
        } else if (value.is_type<uint32>()) {
            out = rvm::TValue::integer(value.as<uint32>());
        } else if (value.is_type<uint64>()) {
            out = vm.make_int(BigInt::from_uint64(value.as<uint64>()));
        } else if (value.is_type<BigInt>()) {
            out = vm.make_int(value.as<BigInt>());
        } else if (value.is_type<float64>()) {
            out = rvm::TValue::number(value.as<float64>());
        } else if (value.is_type<float32>()) {
            out = rvm::TValue::number(value.as<float32>());
        } else if (value.is_type<Imaginary>()) {
            out = vm.new_complex(value.as<Imaginary>().real, value.as<Imaginary>().imag);
        } else if (value.is_type<String>()) {
            String const& s = value.as<String>();
            out             = vm.str(std::string_view(s.data(), s.size()));
        } else if (value.is_type<lython::Bytes>()) {
            String const& data = value.as<lython::Bytes>().data;
            out                = vm.new_bytes(std::string(data.data(), data.size()));
        } else if (value.is_type<_Ellipsis>()) {
            out = vm.ellipsis;
        } else {
            return false;
        }
        return true;
    }

    auto items = [&](TupleExpr const* tuple, std::vector<rvm::TValue>& values) {
        if (tuple == nullptr) {
            return false;
        }
        for (ExprNode const* elt: tuple->elts) {
            rvm::TValue item;
            if (!to_value(vm, elt, item)) {
                return false;
            }
            values.push_back(item);
        }
        return true;
    };

    // the values are not rooted: no collection happens before the next safe point of the VM
    std::vector<rvm::TValue> values;
    if (TupleExpr const* tuple = cast<TupleExpr>(node)) {
        if (!items(tuple, values)) {
            return false;
        }
        out = rvm::TValue::object(vm.new_tuple(values));
        return true;
    }
    if (TupleExpr const* tuple = frozenset_items(node)) {
        if (!items(tuple, values)) {
            return false;
        }
        // the keys hash through the current VM
        struct Current {
            rvm::VM* previous;
            Current(rvm::VM& vm): previous(rvm::current_vm()) { rvm::current_vm() = &vm; }
            ~Current() { rvm::current_vm() = previous; }
        } current(vm);
        rvm::Set* set = vm.new_set();
        set->frozen   = true;
        for (rvm::TValue const& v: values) {
            set->table.set(v, rvm::TValue::none());
        }
        out = rvm::TValue::object(set);
        return true;
    }
    return false;
}

ExprNode* copy_constant(ExprNode const* node, Node* owner) {
    if (Constant const* cst = cast<Constant>(node)) {
        Value const& v    = cst->value;
        Constant*    copy = owner->new_object<Constant>();
        if (v.is_type<String>()) {
            copy->value = make_value<String>(v.as<String>());
        } else if (v.is_type<lython::Bytes>()) {
            copy->value = make_bytes(v.as<lython::Bytes>().data);
        } else if (v.is_type<BigInt>()) {
            copy->value = make_bigint(v.as<BigInt>());
        } else if (v.is_type<Imaginary>()) {
            copy->value = make_complex(v.as<Imaginary>().real, v.as<Imaginary>().imag);
        } else if (v.is_type<_Ellipsis>()) {
            copy->value = make_ellipsis();
        } else {
            copy->value = v;  // bool, int, float, None: trivially copyable
        }
        copy->source = cst->source;
        return copy;
    }
    auto tuple = [&](TupleExpr const* items) -> TupleExpr* {
        TupleExpr* copy = owner->new_object<TupleExpr>();
        copy->ctx       = ExprContext::Load;
        for (ExprNode const* elt: items->elts) {
            copy->elts.push_back(copy_constant(elt, owner));
        }
        return copy;
    };
    if (TupleExpr const* items = cast<TupleExpr>(node)) {
        return tuple(items);
    }
    if (TupleExpr const* items = frozenset_items(node)) {
        Name* fn = owner->new_object<Name>();
        fn->id   = StringRef("frozenset");
        fn->ctx  = ExprContext::Load;
        Call* call = owner->new_object<Call>();
        call->func = fn;
        call->args.push_back(tuple(items));
        return call;
    }
    return nullptr;
}

bool is_constant(ExprNode const* node) {
    if (node == nullptr) {
        return false;
    }
    if (node->kind == NodeKind::Constant) {
        return true;
    }
    auto all = [](TupleExpr const* tuple) {
        if (tuple == nullptr) {
            return false;
        }
        for (ExprNode const* elt: tuple->elts) {
            if (!is_constant(elt)) {
                return false;
            }
        }
        return true;
    };
    if (TupleExpr const* tuple = cast<TupleExpr>(node)) {
        return all(tuple);
    }
    return all(frozenset_items(node));
}

bool is_identity_free(ExprNode const* node) {
    Constant const* cst = cast<Constant>(node);
    if (cst == nullptr) {
        return false;
    }
    Value const& v = cst->value;
    if (v.is_type<uint64>()) {
        return v.as<uint64>() <= uint64(INT64_MAX);
    }
    return v.is_type<_None>() || v.is_type<bool>() || v.is_type<int32>() || v.is_type<int64>() ||
           v.is_type<uint32>() || v.is_type<float64>() || v.is_type<float32>() || v.is_type<String>() ||
           v.is_type<_Ellipsis>();
}

int truthiness(ExprNode const* node) {
    if (Constant const* cst = cast<Constant>(node)) {
        Value const& v = cst->value;
        if (v.is_type<_None>()) {
            return 0;
        }
        if (v.is_type<bool>()) {
            return v.as<bool>() ? 1 : 0;
        }
        if (v.is_type<int32>()) {
            return v.as<int32>() != 0;
        }
        if (v.is_type<int64>()) {
            return v.as<int64>() != 0;
        }
        if (v.is_type<uint32>()) {
            return v.as<uint32>() != 0;
        }
        if (v.is_type<uint64>()) {
            return v.as<uint64>() != 0;
        }
        if (v.is_type<BigInt>()) {
            return !v.as<BigInt>().is_zero();
        }
        if (v.is_type<float64>()) {
            return v.as<float64>() != 0;  // nan is true
        }
        if (v.is_type<float32>()) {
            return v.as<float32>() != 0;
        }
        if (v.is_type<Imaginary>()) {
            return v.as<Imaginary>().real != 0 || v.as<Imaginary>().imag != 0;
        }
        if (v.is_type<String>()) {
            return !v.as<String>().empty();
        }
        if (v.is_type<lython::Bytes>()) {
            return !v.as<lython::Bytes>().data.empty();
        }
        if (v.is_type<_Ellipsis>()) {
            return 1;
        }
        return -1;
    }
    if (!is_constant(node)) {
        return -1;
    }
    if (TupleExpr const* tuple = cast<TupleExpr>(node)) {
        return tuple->elts.empty() ? 0 : 1;
    }
    TupleExpr const* items = frozenset_items(node);
    return items->elts.empty() ? 0 : 1;
}

}  // namespace comptime
}  // namespace lython
