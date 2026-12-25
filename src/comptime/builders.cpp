#include "comptime/builders.h"

#include "comptime/reify.h"
#include "rvm/vm.h"

#include <cstring>

namespace lython {
namespace comptime {

namespace {

using rvm::TValue;

// The node classes and their fields: `name=` defaults to None, `name*` to an empty list,
// `name{` to an empty dict
struct Spec {
    const char* name;
    const char* fields;
};

Spec const specs[] = {
    // expressions
    {"Name", "id"},
    {"Constant", "value"},
    {"Attribute", "value attr"},
    {"Subscript", "value slice"},
    {"Call", "func args* keywords{"},
    {"BinOp", "left op right"},
    {"UnaryOp", "op operand"},
    {"BoolOp", "op values*"},
    {"Compare", "left op right"},
    {"IfExp", "test body orelse"},
    {"Tuple", "elts*"},
    {"List", "elts*"},
    {"Set", "elts*"},
    {"Dict", "keys* values*"},
    {"Lambda", "args* body defaults*"},
    {"Starred", "value"},
    // statements
    {"Expr", "value"},
    {"Assign", "target value"},
    {"AugAssign", "target op value"},
    {"AnnAssign", "target annotation value="},
    {"Return", "value="},
    {"Pass", ""},
    {"Break", ""},
    {"Continue", ""},
    {"If", "test body* orelse*"},
    {"While", "test body* orelse*"},
    {"For", "target iter body* orelse*"},
    {"Raise", "exc= cause="},
    {"Assert", "test msg="},
    {"Delete", "targets*"},
    {"FunctionDef", "name args* body* decorators* defaults* returns="},
    {"ClassDef", "name bases* body* decorators*"},
};

struct Field {
    std::string name;
    char        kind = 0;  // 0: required, '=': None, '*': list, '{': dict
};

std::vector<Field> fields_of(const char* spec) {
    std::vector<Field> out;
    std::string        text(spec);
    std::size_t        pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find(' ', pos);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string word = text.substr(pos, end - pos);
        if (!word.empty()) {
            Field f;
            char  last = word.back();
            if (last == '=' || last == '*' || last == '{') {
                f.kind = last;
                word.pop_back();
            }
            f.name = word;
            out.push_back(f);
        }
        pos = end + 1;
    }
    return out;
}

Spec const* find_spec(std::string const& name) {
    for (Spec const& spec: specs) {
        if (name == spec.name) {
            return &spec;
        }
    }
    return nullptr;
}

bool is_node_class(rvm::Class* cls) {
    if (cls == nullptr || !cls->is_builtin || find_spec(cls->name) == nullptr) {
        return false;
    }
    for (rvm::Class* base: cls->bases) {
        if (base->name == "Node" && base->is_builtin) {
            return true;
        }
    }
    return false;
}

TValue node_ctor(rvm::VM& vm, TValue self, rvm::CallArgs const& args) {
    rvm::Class* cls  = self.as<rvm::Class>();
    Spec const* spec = find_spec(cls->name);
    if (spec == nullptr || !is_node_class(cls)) {
        vm.raise(vm.b.TypeError, "comptime.Node can not be instantiated");
    }
    std::vector<Field> fields = fields_of(spec->fields);
    if (args.npos > int(fields.size())) {
        vm.raise(vm.b.TypeError, cls->name + "() takes " + std::to_string(fields.size()) +
                                     " positional arguments but " + std::to_string(args.npos) + " were given");
    }
    for (int k = 0; k < args.nkw; k++) {
        std::string const& kw    = args.kwnames[k].as<rvm::String>()->data;
        bool               known = false;
        for (std::size_t i = 0; i < fields.size(); i++) {
            if (fields[i].name == kw) {
                known = true;
                if (int(i) < args.npos) {
                    vm.raise(vm.b.TypeError, cls->name + "() got multiple values for argument '" + kw + "'");
                }
            }
        }
        if (!known) {
            vm.raise(vm.b.TypeError, cls->name + "() got an unexpected keyword argument '" + kw + "'");
        }
    }

    rvm::Instance* inst = vm.alloc<rvm::Instance>();
    inst->cls           = cls;
    TValue    result    = TValue::object(inst);
    rvm::Pin  pin(vm, {result});
    for (std::size_t i = 0; i < fields.size(); i++) {
        Field const&  f     = fields[i];
        TValue        value = TValue::undef();
        if (int(i) < args.npos) {
            value = args.pos[i];
        } else if (TValue const* kw = args.keyword(f.name.c_str())) {
            value = *kw;
        }
        if (value.is_undef()) {
            switch (f.kind) {
            case '=': value = TValue::none(); break;
            case '*': value = TValue::object(vm.new_list()); break;
            case '{': value = TValue::object(vm.new_dict()); break;
            default:
                vm.raise(vm.b.TypeError, cls->name + "() missing required argument: '" + f.name + "'");
            }
        } else if (f.kind == '*') {
            // a list of its own (the list given can change after)
            std::vector<TValue> items;
            if (value.is<rvm::List>()) {
                items = value.as<rvm::List>()->items;
            } else if (value.is<rvm::Tuple>()) {
                items = value.as<rvm::Tuple>()->items;
            } else {
                vm.raise(vm.b.TypeError, cls->name + "." + f.name + " must be a list or a tuple");
            }
            value = TValue::object(vm.new_list(items));
        } else if (f.kind == '{' && !value.is<rvm::Dict>()) {
            vm.raise(vm.b.TypeError, cls->name + "." + f.name + " must be a dict");
        }
        rvm::Pin field_pin(vm, {value});
        inst->attrs().set(vm.str(f.name), value);
    }
    return result;
}

TValue node_repr(rvm::VM& vm, TValue self, rvm::CallArgs const& args) {
    TValue node = self.is_undef() && args.npos > 0 ? args.pos[0] : self;
    if (!node.is<rvm::Instance>()) {
        vm.raise(vm.b.TypeError, "Node.__repr__ needs a node");
    }
    rvm::Instance* inst = node.as<rvm::Instance>();
    Spec const*    spec = find_spec(inst->cls->name);
    std::string    out  = inst->cls->name + "(";
    if (spec != nullptr) {
        bool first = true;
        for (Field const& f: fields_of(spec->fields)) {
            TValue* value = inst->attrs().find(vm.str(f.name));
            if (value == nullptr) {
                continue;
            }
            out += (first ? "" : ", ") + f.name + "=" + vm.repr(*value);
            first = false;
        }
    }
    return vm.str(out + ")");
}

TValue fn_splice(rvm::VM& vm, TValue, rvm::CallArgs const&) {
    vm.raise(vm.b.RuntimeError,
             "comptime.splice() is replaced by its code when the module is compiled, it is never called");
}

// gensym(prefix="tmp"): a name no module uses (_ct_<prefix>_g<n>), numbered by the VM
TValue fn_gensym(rvm::VM& vm, TValue, rvm::CallArgs const& args) {
    std::string prefix = "tmp";
    TValue      given  = args.npos > 0 ? args.pos[0] : TValue::undef();
    if (TValue const* kw = args.keyword("prefix")) {
        given = *kw;
    }
    if (!given.is_undef()) {
        if (!given.is<rvm::String>()) {
            vm.raise(vm.b.TypeError, "gensym() argument must be a str");
        }
        prefix = given.as<rvm::String>()->data;
    }
    TValue  module = vm.import("comptime", nullptr);
    rvm::Dict* g   = module.as<rvm::Module>()->globals;
    TValue  key    = vm.str("_gensym_count");
    TValue* count  = g->table.find(key);
    int64_t n      = count != nullptr && count->is_int() ? count->as_int() + 1 : 1;
    g->table.set(key, TValue::integer(n));
    return vm.str("_ct_" + prefix + "_g" + std::to_string(n));
}

const char* binary_name(BinaryOperator op) {
    switch (op) {
    case BinaryOperator::Add: return "+";
    case BinaryOperator::Sub: return "-";
    case BinaryOperator::Mult: return "*";
    case BinaryOperator::MatMult: return "@";
    case BinaryOperator::Div: return "/";
    case BinaryOperator::Mod: return "%";
    case BinaryOperator::Pow: return "**";
    case BinaryOperator::LShift: return "<<";
    case BinaryOperator::RShift: return ">>";
    case BinaryOperator::BitOr: return "|";
    case BinaryOperator::BitXor: return "^";
    case BinaryOperator::BitAnd: return "&";
    case BinaryOperator::FloorDiv: return "//";
    default: return nullptr;
    }
}

bool binary_operator(std::string text, BinaryOperator& out) {
    if (text.size() > 1 && text.back() == '=' && text != "==") {
        text.pop_back();  // "+=" for AugAssign
    }
    for (BinaryOperator op: {BinaryOperator::Add, BinaryOperator::Sub, BinaryOperator::Mult,
                             BinaryOperator::MatMult, BinaryOperator::Div, BinaryOperator::Mod, BinaryOperator::Pow,
                             BinaryOperator::LShift, BinaryOperator::RShift, BinaryOperator::BitOr,
                             BinaryOperator::BitXor, BinaryOperator::BitAnd, BinaryOperator::FloorDiv}) {
        if (text == binary_name(op)) {
            out = op;
            return true;
        }
    }
    return false;
}

bool compare_operator(std::string const& text, CmpOperator& out) {
    static const std::pair<const char*, CmpOperator> ops[] = {
        {"==", CmpOperator::Eq}, {"!=", CmpOperator::NotEq}, {"<", CmpOperator::Lt},   {"<=", CmpOperator::LtE},
        {">", CmpOperator::Gt},  {">=", CmpOperator::GtE},   {"is", CmpOperator::Is}, {"is not", CmpOperator::IsNot},
        {"in", CmpOperator::In}, {"not in", CmpOperator::NotIn},
    };
    for (auto const& op: ops) {
        if (text == op.first) {
            out = op.second;
            return true;
        }
    }
    return false;
}

bool valid_identifier(std::string const& name) {
    if (name.empty() || std::isdigit((unsigned char)name[0])) {
        return false;
    }
    for (char c: name) {
        if (!(std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80)) {
            return false;
        }
    }
    static const char* const keywords[] = {
        "False", "None",   "True",  "and",    "as",       "assert", "async", "await",  "break",
        "class", "continue", "def", "del",    "elif",     "else",   "except", "finally", "for",
        "from",  "global", "if",    "import", "in",       "is",     "lambda", "nonlocal", "not",
        "or",    "pass",   "raise", "return", "try",      "while",  "with",   "yield",
    };
    for (const char* kw: keywords) {
        if (name == kw) {
            return false;
        }
    }
    return true;
}

StringRef make_identifier(std::string const& name) { return StringRef(String(name.data(), name.size())); }

// a value in an error message, without running code (no user __repr__)
std::string describe(rvm::VM& vm, TValue value) {
    if (!value.is_obj() || value.is<rvm::String>()) {
        std::string text = vm.repr(value);
        return text.size() > 60 ? text.substr(0, 57) + "..." : text;
    }
    return "a value of type '" + vm.class_of(value)->name + "'";
}

}  // namespace

std::string builder_kind(rvm::VM& vm, TValue value) {
    if (!value.is<rvm::Instance>() || value.o->subclass != nullptr) {
        return std::string();
    }
    rvm::Class* cls = value.as<rvm::Instance>()->cls;
    return is_node_class(cls) ? cls->name : std::string();
}

TValue module_comptime(rvm::VM& vm, TValue, rvm::CallArgs const&) {
    rvm::Module* mod = vm.new_module("comptime");
    rvm::Pin     pin(vm, {TValue::object(mod)});
    rvm::Dict*   g   = mod->globals;

    rvm::Class* node = vm.new_class("Node", {});
    node->is_builtin = true;
    node->dict.set(vm.str("__module__"), vm.str("comptime"));
    vm.def(node, "__repr__", node_repr);
    g->table.set(vm.str("Node"), TValue::object(node));

    for (Spec const& spec: specs) {
        rvm::Class* cls    = vm.new_class(spec.name, {node});
        cls->is_builtin    = true;
        cls->is_final      = true;
        cls->ctor          = node_ctor;
        cls->ctor_keywords = "*";
        cls->dict.set(vm.str("__module__"), vm.str("comptime"));
        std::vector<TValue> names;
        for (Field const& f: fields_of(spec.fields)) {
            names.push_back(vm.str(f.name));
        }
        cls->dict.set(vm.str("_fields"), TValue::object(vm.new_tuple(names)));
        g->table.set(vm.str(spec.name), TValue::object(cls));
    }
    vm.def(g, "splice", fn_splice);
    vm.def(g, "gensym", fn_gensym, "prefix");
    return TValue::object(mod);
}

// FromBuilder
// -----------

bool FromBuilder::fail(std::string const& why) {
    if (reason.empty()) {
        reason = why;
    }
    return false;
}

std::string FromBuilder::kind(TValue value) { return builder_kind(vm, value); }

TValue FromBuilder::field(TValue node, const char* name) {
    TValue* value = node.as<rvm::Instance>()->attrs().find(vm.str(name));
    return value == nullptr ? TValue::none() : *value;
}

bool FromBuilder::identifier(TValue value, std::string const& what, StringRef& out) {
    if (!value.is<rvm::String>() || !valid_identifier(value.as<rvm::String>()->data)) {
        return fail(what + " must be an identifier, not " + describe(vm, value));
    }
    out = make_identifier(value.as<rvm::String>()->data);
    return true;
}

ExprNode* FromBuilder::target(TValue value) {
    ExprNode* e = expr(value);
    if (e == nullptr) {
        return nullptr;
    }
    switch (e->kind) {
    case NodeKind::Name: cast<Name>(e)->ctx = ExprContext::Store; return e;
    case NodeKind::Attribute: cast<Attribute>(e)->ctx = ExprContext::Store; return e;
    case NodeKind::Subscript: cast<Subscript>(e)->ctx = ExprContext::Store; return e;
    case NodeKind::Starred: cast<Starred>(e)->ctx = ExprContext::Store; return e;
    case NodeKind::TupleExpr:
    case NodeKind::ListExpr: {
        Array<ExprNode*>& elts = e->kind == NodeKind::TupleExpr ? cast<TupleExpr>(e)->elts : cast<ListExpr>(e)->elts;
        for (ExprNode*& elt: elts) {
            switch (elt->kind) {
            case NodeKind::Name: cast<Name>(elt)->ctx = ExprContext::Store; break;
            case NodeKind::Attribute: cast<Attribute>(elt)->ctx = ExprContext::Store; break;
            case NodeKind::Subscript: cast<Subscript>(elt)->ctx = ExprContext::Store; break;
            case NodeKind::Starred: cast<Starred>(elt)->ctx = ExprContext::Store; break;
            default: fail("a target is a name, an attribute, a subscript or a tuple of them"); return nullptr;
            }
        }
        if (e->kind == NodeKind::TupleExpr) {
            cast<TupleExpr>(e)->ctx = ExprContext::Store;
        } else {
            cast<ListExpr>(e)->ctx = ExprContext::Store;
        }
        return e;
    }
    default: fail("a target is a name, an attribute, a subscript or a tuple of them"); return nullptr;
    }
}

bool FromBuilder::arguments(TValue names, TValue defaults, Arguments& out) {
    if (!names.is<rvm::List>() || !defaults.is<rvm::List>()) {
        return fail("the parameters and the defaults are lists");
    }
    bool kwonly = false;
    for (TValue item: names.as<rvm::List>()->items) {
        if (!item.is<rvm::String>()) {
            return fail("a parameter is a str, not " + describe(vm, item));
        }
        std::string text = item.as<rvm::String>()->data;
        if (text == "/") {
            if (kwonly || !out.posonlyargs.empty() || out.args.empty()) {
                return fail("misplaced '/' in the parameters");
            }
            out.posonlyargs = out.args;
            out.args.clear();
            continue;
        }
        if (text == "*") {
            if (kwonly) {
                return fail("two '*' in the parameters");
            }
            kwonly = true;
            continue;
        }
        Arg arg;
        reifier.locate(&arg);
        if (text.rfind("**", 0) == 0) {
            if (!identifier(vm.str(text.substr(2)), "a parameter", arg.arg) || out.kwarg.has_value()) {
                return fail("invalid parameter " + text);
            }
            out.kwarg = arg;
            continue;
        }
        if (text.rfind("*", 0) == 0) {
            if (!identifier(vm.str(text.substr(1)), "a parameter", arg.arg) || kwonly) {
                return fail("invalid parameter " + text);
            }
            out.vararg = arg;
            kwonly     = true;
            continue;
        }
        if (out.kwarg.has_value()) {
            return fail("a parameter after **" + to_std(out.kwarg.value().arg));
        }
        if (!identifier(item, "a parameter", arg.arg)) {
            return false;
        }
        if (kwonly) {
            out.kwonlyargs.push_back(arg);
            out.kw_defaults.push_back(nullptr);
        } else {
            out.args.push_back(arg);
        }
    }
    std::vector<TValue> const& values = defaults.as<rvm::List>()->items;
    if (values.size() > out.posonlyargs.size() + out.args.size()) {
        return fail("more defaults than positional parameters");
    }
    for (TValue value: values) {
        ExprNode* e = expr(value);
        if (e == nullptr) {
            return false;
        }
        out.defaults.push_back(e);
    }
    return true;
}

bool FromBuilder::body(TValue value, Array<StmtNode*>& out) {
    if (!stmts(value, out)) {
        return false;
    }
    if (out.empty()) {
        out.push_back(reifier.make<Pass>());
    }
    return true;
}

bool FromBuilder::stmts(TValue value, Array<StmtNode*>& out) {
    if (value.is<rvm::List>() || value.is<rvm::Tuple>()) {
        std::vector<TValue> const& items =
            value.is<rvm::List>() ? value.as<rvm::List>()->items : value.as<rvm::Tuple>()->items;
        for (TValue item: items) {
            if (!stmts(item, out)) {
                return false;
            }
        }
        return true;
    }
    StmtNode* s = stmt(value);
    if (s == nullptr) {
        return false;
    }
    out.push_back(s);
    return true;
}

StmtNode* FromBuilder::stmt(TValue value) {
    std::string k = kind(value);
    if (k.empty()) {
        fail("a statement is a comptime node, not " + describe(vm, value));
        return nullptr;
    }
    if (++depth > 200) {
        fail("the code is nested too deeply");
        return nullptr;
    }
    struct Leave {
        int& depth;
        ~Leave() { depth -= 1; }
    } leave{depth};

    auto opt_expr = [&](TValue v, Optional<ExprNode*>& out) -> bool {
        if (v.is_none()) {
            return true;
        }
        ExprNode* e = expr(v);
        if (e == nullptr) {
            return false;
        }
        out = e;
        return true;
    };

    if (k == "Expr") {
        Expr* s  = reifier.make<Expr>();
        s->value = expr(field(value, "value"));
        return s->value != nullptr ? s : nullptr;
    }
    if (k == "Assign") {
        Assign*   s      = reifier.make<Assign>();
        ExprNode* target = this->target(field(value, "target"));
        s->value         = target != nullptr ? expr(field(value, "value")) : nullptr;
        if (s->value == nullptr) {
            return nullptr;
        }
        s->targets.push_back(target);
        return s;
    }
    if (k == "AugAssign") {
        AugAssign* s  = reifier.make<AugAssign>();
        TValue     op = field(value, "op");
        if (!op.is<rvm::String>() || !binary_operator(op.as<rvm::String>()->data, s->op)) {
            fail("unknown operator " + describe(vm, op));
            return nullptr;
        }
        s->target = target(field(value, "target"));
        s->value  = s->target != nullptr ? expr(field(value, "value")) : nullptr;
        return s->value != nullptr ? s : nullptr;
    }
    if (k == "AnnAssign") {
        AnnAssign* s = reifier.make<AnnAssign>();
        s->target    = target(field(value, "target"));
        if (s->target == nullptr) {
            return nullptr;
        }
        s->simple     = s->target->kind == NodeKind::Name ? 1 : 0;
        s->annotation = expr(field(value, "annotation"));
        if (s->annotation == nullptr || !opt_expr(field(value, "value"), s->value)) {
            return nullptr;
        }
        return s;
    }
    if (k == "Return") {
        Return* s = reifier.make<Return>();
        return opt_expr(field(value, "value"), s->value) ? s : nullptr;
    }
    if (k == "Pass") {
        return reifier.make<Pass>();
    }
    if (k == "Break") {
        return reifier.make<Break>();
    }
    if (k == "Continue") {
        return reifier.make<Continue>();
    }
    if (k == "If" || k == "While") {
        ExprNode* test = expr(field(value, "test"));
        if (test == nullptr) {
            return nullptr;
        }
        Array<StmtNode*> then, orelse;
        if (!body(field(value, "body"), then) || !stmts(field(value, "orelse"), orelse)) {
            return nullptr;
        }
        if (k == "If") {
            If* s     = reifier.make<If>();
            s->test   = test;
            s->body   = then;
            s->orelse = orelse;
            return s;
        }
        While* s  = reifier.make<While>();
        s->test   = test;
        s->body   = then;
        s->orelse = orelse;
        return s;
    }
    if (k == "For") {
        For* s    = reifier.make<For>();
        s->target = target(field(value, "target"));
        s->iter   = s->target != nullptr ? expr(field(value, "iter")) : nullptr;
        if (s->iter == nullptr || !body(field(value, "body"), s->body) || !stmts(field(value, "orelse"), s->orelse)) {
            return nullptr;
        }
        return s;
    }
    if (k == "Raise") {
        Raise* s = reifier.make<Raise>();
        if (!opt_expr(field(value, "exc"), s->exc) || !opt_expr(field(value, "cause"), s->cause)) {
            return nullptr;
        }
        if (!s->exc.has_value() && s->cause.has_value()) {
            fail("a raise with a cause needs an exception");
            return nullptr;
        }
        return s;
    }
    if (k == "Assert") {
        Assert* s = reifier.make<Assert>();
        s->test   = expr(field(value, "test"));
        if (s->test == nullptr || !opt_expr(field(value, "msg"), s->msg)) {
            return nullptr;
        }
        return s;
    }
    if (k == "Delete") {
        Delete* s = reifier.make<Delete>();
        for (TValue t: field(value, "targets").as<rvm::List>()->items) {
            ExprNode* e = target(t);
            if (e == nullptr) {
                return nullptr;
            }
            s->targets.push_back(e);
        }
        if (s->targets.empty()) {
            fail("del needs a target");
            return nullptr;
        }
        return s;
    }
    if (k == "FunctionDef") {
        FunctionDef* s = reifier.make<FunctionDef>();
        if (!identifier(field(value, "name"), "the name of a function", s->name) ||
            !arguments(field(value, "args"), field(value, "defaults"), s->args) ||
            !body(field(value, "body"), s->body) || !opt_expr(field(value, "returns"), s->returns)) {
            return nullptr;
        }
        for (TValue deco: field(value, "decorators").as<rvm::List>()->items) {
            ExprNode* e = expr(deco);
            if (e == nullptr) {
                return nullptr;
            }
            s->decorator_list.push_back(Decorator(e));
        }
        return s;
    }
    if (k == "ClassDef") {
        ClassDef* s = reifier.make<ClassDef>();
        if (!identifier(field(value, "name"), "the name of a class", s->name) || !body(field(value, "body"), s->body)) {
            return nullptr;
        }
        for (TValue base: field(value, "bases").as<rvm::List>()->items) {
            ExprNode* e = expr(base);
            if (e == nullptr) {
                return nullptr;
            }
            s->bases.push_back(e);
        }
        for (TValue deco: field(value, "decorators").as<rvm::List>()->items) {
            ExprNode* e = expr(deco);
            if (e == nullptr) {
                return nullptr;
            }
            s->decorator_list.push_back(Decorator(e));
        }
        return s;
    }
    // an expression is an expression statement
    Expr* s  = reifier.make<Expr>();
    s->value = expr(value);
    return s->value != nullptr ? s : nullptr;
}

ExprNode* FromBuilder::expr(TValue value) {
    std::string k = kind(value);
    if (k.empty()) {
        // a value: its constant, or the definition that makes it
        ExprNode* e = reifier.expression(value, false);
        if (e == nullptr) {
            fail(reifier.reason);
        }
        return e;
    }
    if (++depth > 200) {
        fail("the code is nested too deeply");
        return nullptr;
    }
    struct Leave {
        int& depth;
        ~Leave() { depth -= 1; }
    } leave{depth};

    auto list = [&](TValue v, Array<ExprNode*>& out) -> bool {
        for (TValue item: v.as<rvm::List>()->items) {
            ExprNode* e = expr(item);
            if (e == nullptr) {
                return false;
            }
            out.push_back(e);
        }
        return true;
    };

    if (k == "Name") {
        Name* e = reifier.make<Name>();
        e->ctx  = ExprContext::Load;
        return identifier(field(value, "id"), "Name.id", e->id) ? e : nullptr;
    }
    if (k == "Constant") {
        ExprNode* e = reifier.expression(field(value, "value"), false);
        if (e == nullptr) {
            fail(reifier.reason);
        }
        return e;
    }
    if (k == "Attribute") {
        Attribute* e = reifier.make<Attribute>();
        e->ctx       = ExprContext::Load;
        e->value     = expr(field(value, "value"));
        if (e->value == nullptr || !identifier(field(value, "attr"), "Attribute.attr", e->attr)) {
            return nullptr;
        }
        return e;
    }
    if (k == "Subscript") {
        Subscript* e = reifier.make<Subscript>();
        e->ctx       = ExprContext::Load;
        e->value     = expr(field(value, "value"));
        e->slice     = e->value != nullptr ? expr(field(value, "slice")) : nullptr;
        return e->slice != nullptr ? e : nullptr;
    }
    if (k == "Call") {
        Call* e = reifier.make<Call>();
        e->func = expr(field(value, "func"));
        if (e->func == nullptr || !list(field(value, "args"), e->args)) {
            return nullptr;
        }
        for (rvm::HashTable::Entry const& entry: field(value, "keywords").as<rvm::Dict>()->table.entries) {
            if (!entry.alive) {
                continue;
            }
            Keyword kw;
            reifier.locate(&kw);
            if (!identifier(entry.key, "a keyword", kw.arg)) {
                return nullptr;
            }
            kw.value = expr(entry.value);
            if (kw.value == nullptr) {
                return nullptr;
            }
            e->keywords.push_back(kw);
        }
        return e;
    }
    if (k == "BinOp") {
        BinOp* e  = reifier.make<BinOp>();
        TValue op = field(value, "op");
        if (!op.is<rvm::String>() || !binary_operator(op.as<rvm::String>()->data, e->op) ||
            op.as<rvm::String>()->data.back() == '=') {
            fail("unknown binary operator " + describe(vm, op));
            return nullptr;
        }
        e->left  = expr(field(value, "left"));
        e->right = e->left != nullptr ? expr(field(value, "right")) : nullptr;
        return e->right != nullptr ? e : nullptr;
    }
    if (k == "UnaryOp") {
        UnaryOp*    e  = reifier.make<UnaryOp>();
        TValue      op = field(value, "op");
        std::string text = op.is<rvm::String>() ? op.as<rvm::String>()->data : std::string();
        if (text == "-") {
            e->op = UnaryOperator::USub;
        } else if (text == "+") {
            e->op = UnaryOperator::UAdd;
        } else if (text == "~") {
            e->op = UnaryOperator::Invert;
        } else if (text == "not") {
            e->op = UnaryOperator::Not;
        } else {
            fail("unknown unary operator " + describe(vm, op));
            return nullptr;
        }
        e->operand = expr(field(value, "operand"));
        return e->operand != nullptr ? e : nullptr;
    }
    if (k == "BoolOp") {
        BoolOp*     e    = reifier.make<BoolOp>();
        TValue      op   = field(value, "op");
        std::string text = op.is<rvm::String>() ? op.as<rvm::String>()->data : std::string();
        if (text != "and" && text != "or") {
            fail("unknown boolean operator " + describe(vm, op));
            return nullptr;
        }
        e->op = text == "and" ? BoolOperator::And : BoolOperator::Or;
        if (!list(field(value, "values"), e->values)) {
            return nullptr;
        }
        if (e->values.size() < 2) {
            fail("a boolean operation has two values or more");
            return nullptr;
        }
        e->opcount = int(e->values.size()) - 1;
        return e;
    }
    if (k == "Compare") {
        Compare*    e  = reifier.make<Compare>();
        TValue      op = field(value, "op");
        CmpOperator cmp;
        if (!op.is<rvm::String>() || !compare_operator(op.as<rvm::String>()->data, cmp)) {
            fail("unknown comparison " + describe(vm, op));
            return nullptr;
        }
        e->left        = expr(field(value, "left"));
        ExprNode* right = e->left != nullptr ? expr(field(value, "right")) : nullptr;
        if (right == nullptr) {
            return nullptr;
        }
        e->ops.push_back(cmp);
        e->comparators.push_back(right);
        return e;
    }
    if (k == "IfExp") {
        IfExp* e  = reifier.make<IfExp>();
        e->test   = expr(field(value, "test"));
        e->body   = e->test != nullptr ? expr(field(value, "body")) : nullptr;
        e->orelse = e->body != nullptr ? expr(field(value, "orelse")) : nullptr;
        return e->orelse != nullptr ? e : nullptr;
    }
    if (k == "Tuple") {
        TupleExpr* e = reifier.make<TupleExpr>();
        e->ctx       = ExprContext::Load;
        return list(field(value, "elts"), e->elts) ? e : nullptr;
    }
    if (k == "List") {
        ListExpr* e = reifier.make<ListExpr>();
        e->ctx      = ExprContext::Load;
        return list(field(value, "elts"), e->elts) ? e : nullptr;
    }
    if (k == "Set") {
        SetExpr* e = reifier.make<SetExpr>();
        if (!list(field(value, "elts"), e->elts)) {
            return nullptr;
        }
        if (e->elts.empty()) {
            fail("an empty set display is a dict: use Call(Name('set'))");
            return nullptr;
        }
        return e;
    }
    if (k == "Dict") {
        DictExpr* e = reifier.make<DictExpr>();
        if (!list(field(value, "keys"), e->keys) || !list(field(value, "values"), e->values)) {
            return nullptr;
        }
        if (e->keys.size() != e->values.size()) {
            fail("a dict display has as many keys as values");
            return nullptr;
        }
        return e;
    }
    if (k == "Lambda") {
        Lambda* e = reifier.make<Lambda>();
        if (!arguments(field(value, "args"), field(value, "defaults"), e->args)) {
            return nullptr;
        }
        e->body = expr(field(value, "body"));
        return e->body != nullptr ? e : nullptr;
    }
    if (k == "Starred") {
        Starred* e = reifier.make<Starred>();
        e->ctx     = ExprContext::Load;
        e->value   = expr(field(value, "value"));
        return e->value != nullptr ? e : nullptr;
    }
    fail("a " + k + " is a statement, not an expression");
    return nullptr;
}

}  // namespace comptime
}  // namespace lython
