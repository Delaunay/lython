
#include "comptime/walk.h"
#include "anf.h"

#include <set>
#include "ast/ops.h"

#include "utilities/strings.h"
#include "utilities/guard.h"

namespace lython {

static void collect_rebindable(Array<StmtNode*> const& body, Array<StringRef>& out);

using ANF     = ANormalForm;
using StmtRet = ANF::StmtRet;
using ExprRet = ANF::ExprRet;
using ModRet  = ANF::ModRet;
using PatRet  = ANF::PatRet;

static String text(StringRef ref) {
    StringView view = ref;
    return String(view.data(), view.size());
}

std::string mangle_private_name(std::string const& private_name, std::string const& name) {
    if (private_name.empty() || name.size() < 3 || name.compare(0, 2, "__") != 0) {
        return name;
    }
    if (name.compare(name.size() - 2, 2, "__") == 0 || name.find('.') != std::string::npos) {
        return name;
    }
    std::size_t start = private_name.find_first_not_of('_');
    if (start == std::string::npos) {
        return name;
    }
    return "_" + private_name.substr(start) + name;
}

String ANF::mangle(StringRef attr) const {
    StringView  view = attr;
    std::string name = mangle_private_name(private_name, std::string(view.data(), view.size()));
    return String(name.data(), name.size());
}

// Copy the tree as is, used for type level expressions (annotations, bases, ...)
struct PlainCopy: public TreeWalk<PlainCopy, false, ANFVisitorTrait> {
    // the tree is copied node by node: a postfix chain (`x.a.b...`, `f(1)(2)`, `s[0][1]`) is
    // walked by a loop (TreeWalk) but it is as many nodes deep as the input is long, the C stack
    // must not be the limit of the pass (utilities/recursion.h)
    void expr(ExprNode* expr) {
        check_recursion();
        Super::exec(expr, 0);
    }
};

// =============================================================================
// Node builders
// =============================================================================

// Statements created by the pass have no location: they get the location of the next
// statement of their body (temporaries are computed for the statement that follows them)
// or of the enclosing statement
static void fill_locations(Array<StmtNode*>& body, CommonAttributes const* parent);

static void fill_children_locations(StmtNode* stmt) {
    // `a and b and ...` is lowered to nested ifs
    RecursionScope recursion_scope;
    // a chain of postfix operations is lowered to statements that follow each other (`x.a.b = v`
    // is a setattr then a getattr, ...): they are walked by a loop, the scope counts one of them
    Array<StmtNode*> chain;
    for (StmtNode* next = stmt; next != nullptr; next = chain_statement(next)) {
        chain.push_back(next);
    }
    for (StmtNode* stmt: chain) {
        switch (stmt->kind) {
        case NodeKind::If: {
            If* n = cast<If>(stmt);
            fill_locations(n->body, stmt);
            for (auto& b: n->bodies) {
                fill_locations(b, stmt);
            }
            fill_locations(n->orelse, stmt);
            return;
        }
        case NodeKind::While:
            fill_locations(cast<While>(stmt)->body, stmt);
            fill_locations(cast<While>(stmt)->orelse, stmt);
            return;
        case NodeKind::For:
            fill_locations(cast<For>(stmt)->body, stmt);
            fill_locations(cast<For>(stmt)->orelse, stmt);
            return;
        case NodeKind::With: fill_locations(cast<With>(stmt)->body, stmt); return;
        case NodeKind::Try: {
            Try* n = cast<Try>(stmt);
            fill_locations(n->body, stmt);
            for (ExceptHandler& handler: n->handlers) {
                fill_locations(handler.body, stmt);
            }
            fill_locations(n->orelse, stmt);
            fill_locations(n->finalbody, stmt);
            return;
        }
        case NodeKind::FunctionDef: fill_locations(cast<FunctionDef>(stmt)->body, stmt); return;
        case NodeKind::ClassDef: fill_locations(cast<ClassDef>(stmt)->body, stmt); return;
        default: return;
        }
    }
}


static void fill_locations(Array<StmtNode*>& body, CommonAttributes const* parent) {
    CommonAttributes const* next = parent;
    for (int i = int(body.size()) - 1; i >= 0; i--) {
        StmtNode* stmt = body[i];
        if (stmt->lineno <= 0 && next != nullptr && next->lineno > 0) {
            static_cast<CommonAttributes&>(*stmt) = *next;
        }
        if (stmt->lineno > 0) {
            next = stmt;
        }
    }
    for (StmtNode* stmt: body) {
        fill_children_locations(stmt);
    }
}

// `from __future__ import annotations` among the future imports at the top of the module
// (after its docstring), python's PEP 563: the annotations are strings, never evaluated
static bool future_annotations_of(Module* mod) {
    bool first = true;
    for (StmtNode* stmt: mod->body) {
        if (Expr* e = cast<Expr>(stmt)) {
            if (e->value != nullptr && e->value->kind == NodeKind::Comment) {
                continue;
            }
            Constant* cst = cast<Constant>(e->value);
            if (first && cst != nullptr && cst->value.is_type<String>()) {
                first = false;
                continue;  // the docstring
            }
            return false;
        }
        first           = false;
        ImportFrom* imp = cast<ImportFrom>(stmt);
        if (imp == nullptr || !imp->module.has_value() || text(imp->module.value()) != "__future__") {
            return false;
        }
        for (Alias& alias: imp->names) {
            if (text(alias.name) == "annotations") {
                return true;
            }
        }
    }
    return false;
}

// an annotation the compiler cannot evaluate as it is
static bool needs_lowering(ExprNode* expr) {
    // *args: *Ts, the one element Ts unpacks to
    return expr->kind == NodeKind::Starred || comptime::is_value_expression(expr);
}

// the parameter and return annotations of a function in python's order of evaluation (the
// regular parameters before the positional only ones, *args, the keyword only ones, **kwargs,
// the return)
static Array<Optional<ExprNode*>*> annotation_slots(Arguments& args, Optional<ExprNode*>& returns) {
    Array<Optional<ExprNode*>*> slots;
    for (Arg& arg: args.args) {
        slots.push_back(&arg.annotation);
    }
    for (Arg& arg: args.posonlyargs) {
        slots.push_back(&arg.annotation);
    }
    if (args.vararg.has_value()) {
        slots.push_back(&args.vararg.value().annotation);
    }
    for (Arg& arg: args.kwonlyargs) {
        slots.push_back(&arg.annotation);
    }
    if (args.kwarg.has_value()) {
        slots.push_back(&args.kwarg.value().annotation);
    }
    slots.push_back(&returns);
    return slots;
}

// Pick a temporary prefix no identifier of the module starts with.
// Every identifier is printed, a match inside a string or a longer name only
// makes us pick another prefix, which is harmless
ANF::ModRet ANF::module(Module_t* n, int depth) {
    StringStream printed;
    // print() (not <<) throws RecursionDepthError when the module is too deep to print
    print(static_cast<ModNode const*>(n), printed);
    String code = printed.str();

    temp_prefix = "LY_";
    for (int k = 1; code.find(temp_prefix) != String::npos; k++) {
        StringStream ss;
        ss << "LY" << k << "_";
        temp_prefix = ss.str();
    }
    unique_count = 0;
    temps.clear();

    rebindable.clear();
    collect_rebindable(n->body, rebindable);
    future_annotations = future_annotations_of(n);

    Module_st cpy  = new_from(n, depth);
    cpy->docstring = n->docstring;

    // every node of the pass is a child of the lowered module: when the pass fails (the
    // module nests too deeply: RecursionDepthError) the module is freed with them
    struct FreeOnError {
        Module* mod;
        ~FreeOnError() { delete mod; }
    } on_error{cpy};

    lower_body(cpy->body, n->body, depth);

    // nested statements created by the pass (bodies of the generated ifs, ...)
    fill_locations(cpy->body, nullptr);
    on_error.mod = nullptr;
    return cpy;
}

StringRef ANF::new_temp() {
    StringStream ss;
    ss << temp_prefix << unique_count;
    unique_count += 1;
    StringRef id = StringRef(ss.str());
    temps.push_back(id);
    return id;
}

Name* ANF::store(StringRef id) {
    Name* name = new_object<Name>();
    name->id   = id;
    name->ctx  = ExprContext::Store;
    return name;
}

Name* ANF::load(StringRef id) {
    Name* name = new_object<Name>();
    name->id   = id;
    name->ctx  = ExprContext::Load;
    return name;
}

Assign* ANF::make_assign(StringRef id, ExprNode* value) {
    Assign* assign = new_object<Assign>();
    assign->targets.push_back(store(id));
    assign->value = value;
    return assign;
}

void ANF::emit_assign(StringRef id, ExprNode* value) { emit(make_assign(id, value)); }

StringRef ANF::assign_temp_id(ExprNode* value) {
    StringRef id = new_temp();
    emit_assign(id, value);
    return id;
}

ExprNode* ANF::assign_temp(ExprNode* value) { return load(assign_temp_id(value)); }

Call* ANF::make_call(String const& function, Array<ExprNode*> const& args) {
    Call* call = new_object<Call>();
    call->func = load(StringRef(function));
    call->args = args;
    return call;
}

// a call to the builtin `function` the lowering introduces: __builtin_<function>, a name the
// program does not shadow (a module defining getitem or a local named len do not change a[i])
Call* ANF::builtin_call(String const& function, Array<ExprNode*> const& args) {
    return make_call(String("__builtin_") + function, args);
}

Expr* ANF::make_expr(ExprNode* value) {
    Expr* expr  = new_object<Expr>();
    expr->value = value;
    return expr;
}

If* ANF::make_if(ExprNode* test) {
    If* branch   = new_object<If>();
    branch->test = test;
    return branch;
}

UnaryOp* ANF::make_not(ExprNode* operand) {
    UnaryOp* op = new_object<UnaryOp>();
    op->op      = UnaryOperator::Not;
    op->operand = operand;
    return op;
}

Compare* ANF::make_compare(ExprNode* left, CmpOperator op, ExprNode* right) {
    Compare* cmp = new_object<Compare>();
    cmp->left    = left;
    cmp->ops.push_back(op);
    cmp->comparators.push_back(right);
    return cmp;
}

Constant* ANF::make_const(Value value) {
    Constant* cst = new_object<Constant>();
    cst->value    = value;
    return cst;
}

Constant* ANF::const_none() { return make_const(make_value<_None>()); }
Constant* ANF::const_bool(bool value) { return make_const(make_value<bool>(value)); }
Constant* ANF::const_int(int value) { return make_const(make_value<int32>(int32(value))); }
Constant* ANF::const_str(String const& value) { return make_const(make_value<String>(value)); }

// =============================================================================
// Statement helpers
// =============================================================================

Array<StmtNode*>* ANF::current_body() {
    if (body_stack.empty()) {
        return nullptr;
    }
    return body_stack.back();
}

void ANF::emit(StmtNode* stmt) {
    Array<StmtNode*>* body = current_body();
    if (body == nullptr) {
        kwerror(outlog(), "Cannot emit a statement outside of a body");
        return;
    }
    body->push_back(stmt);
}

void ANF::lower_body_into_current(Array<StmtNode*>& source, int depth) {
    Array<StmtNode*>* body = current_body();

    for (StmtNode* stmt: source) {
        int       start   = body != nullptr ? int(body->size()) : 0;
        StmtNode* lowered = exec(stmt, depth);
        if (lowered != nullptr) {
            emit(lowered);
        }

        // the statements created for `stmt` take its location (tracebacks)
        for (int i = start; body != nullptr && i < int(body->size()); i++) {
            StmtNode* created = (*body)[i];
            if (created->lineno <= 0) {
                static_cast<CommonAttributes&>(*created) = static_cast<CommonAttributes const&>(*stmt);
            }
        }
    }
}

void ANF::lower_body(Array<StmtNode*>& dest, Array<StmtNode*>& source, int depth) {
    with_body(dest, [&]() { lower_body_into_current(source, depth); });
}

// =============================================================================
// Expression helpers
// =============================================================================

bool ANF::is_atom(ExprNode* expr) const {
    if (expr == nullptr) {
        return true;
    }
    return expr->kind == NodeKind::Name || expr->kind == NodeKind::Constant;
}

bool ANF::is_temp(ExprNode* expr) const {
    Name* name = cast<Name>(expr);
    if (name == nullptr) {
        return false;
    }
    String id = text(name->id);
    return id.rfind(temp_prefix, 0) == 0;
}

// the node replacing an expression keeps its location (the columns of the tracebacks)
ExprNode* ANF::simple(ExprNode* expr, int depth) {
    ExprNode* lowered = exec(expr, depth);
    if (lowered != nullptr && lowered != expr && lowered->lineno <= 0 && expr->lineno > 0 &&
        lowered->kind != NodeKind::Name && lowered->kind != NodeKind::Constant) {
        static_cast<CommonAttributes&>(*lowered) = static_cast<CommonAttributes const&>(*expr);
    }
    return lowered;
}

// `node` gets the location of `from` (the target of a setattr made by the pass, ...)
template <typename T>
static T* located(T* node, CommonAttributes const* from) {
    if (node != nullptr && from != nullptr && from->lineno > 0) {
        static_cast<CommonAttributes&>(*node) = *from;
    }
    return node;
}

ExprNode* ANF::atomize(ExprNode* lowered) {
    if (is_atom(lowered)) {
        return lowered;
    }
    return assign_temp(lowered);
}

ExprNode* ANF::atom(ExprNode* expr, int depth) { return atomize(simple(expr, depth)); }

ExprNode* ANF::operand(ExprNode* expr, int depth) {
    if (Starred* star = cast<Starred>(expr)) {
        Starred* lowered = new_object<Starred>();
        lowered->ctx     = ExprContext::Load;
        lowered->value   = atom(star->value, depth);
        return lowered;
    }
    return atom(expr, depth);
}

ExprNode* ANF::stable(ExprNode* value) {
    if (value != nullptr && value->kind == NodeKind::Name && !is_temp(value)) {
        return assign_temp(value);
    }
    return value;
}

ExprNode* ANF::dup(ExprNode* value) {
    if (Name* name = cast<Name>(value)) {
        return load(name->id);
    }
    // Constants are never modified, they can be shared
    return value;
}

// Does `target` store into the variable `id`
static bool target_stores_to(ExprNode* target, StringRef id) {
    if (target == nullptr) {
        return false;
    }
    switch (target->kind) {
    case NodeKind::Name: return cast<Name>(target)->id == id;
    case NodeKind::Starred: return target_stores_to(cast<Starred>(target)->value, id);
    case NodeKind::TupleExpr:
        for (ExprNode* elt: cast<TupleExpr>(target)->elts) {
            if (target_stores_to(elt, id)) {
                return true;
            }
        }
        return false;
    case NodeKind::ListExpr:
        for (ExprNode* elt: cast<ListExpr>(target)->elts) {
            if (target_stores_to(elt, id)) {
                return true;
            }
        }
        return false;
    default: return false;
    }
}

static bool body_stores_to(Array<StmtNode*> const& body, std::size_t from, StringRef id);

// Does the lowered statement `stmt` store into the variable `id`
// Note: calls can still modify global and nonlocal variables
static bool stmt_stores_to(StmtNode* stmt, StringRef id) {
    switch (stmt->kind) {
    case NodeKind::Assign:
        for (ExprNode* target: cast<Assign>(stmt)->targets) {
            if (target_stores_to(target, id)) {
                return true;
            }
        }
        return false;
    case NodeKind::AugAssign: return target_stores_to(cast<AugAssign>(stmt)->target, id);
    case NodeKind::AnnAssign: return target_stores_to(cast<AnnAssign>(stmt)->target, id);
    case NodeKind::Delete:
        for (ExprNode* target: cast<Delete>(stmt)->targets) {
            if (target_stores_to(target, id)) {
                return true;
            }
        }
        return false;
    case NodeKind::FunctionDef: return cast<FunctionDef>(stmt)->name == id;
    case NodeKind::ClassDef: return cast<ClassDef>(stmt)->name == id;
    case NodeKind::For: {
        For* loop = cast<For>(stmt);
        return target_stores_to(loop->target, id) || body_stores_to(loop->body, 0, id) ||
               body_stores_to(loop->orelse, 0, id);
    }
    case NodeKind::While: {
        While* loop = cast<While>(stmt);
        return body_stores_to(loop->body, 0, id) || body_stores_to(loop->orelse, 0, id);
    }
    case NodeKind::If: {
        If* branch = cast<If>(stmt);
        if (body_stores_to(branch->body, 0, id) || body_stores_to(branch->orelse, 0, id)) {
            return true;
        }
        for (auto const& body: branch->bodies) {
            if (body_stores_to(body, 0, id)) {
                return true;
            }
        }
        return false;
    }
    case NodeKind::With: {
        With* block = cast<With>(stmt);
        for (WithItem const& item: block->items) {
            if (item.optional_vars.has_value() && target_stores_to(item.optional_vars.value(), id)) {
                return true;
            }
        }
        return body_stores_to(block->body, 0, id);
    }
    case NodeKind::Try: {
        Try* block = cast<Try>(stmt);
        for (ExceptHandler const& handler: block->handlers) {
            if ((handler.name.has_value() && handler.name.value() == id) ||
                body_stores_to(handler.body, 0, id)) {
                return true;
            }
        }
        return body_stores_to(block->body, 0, id) || body_stores_to(block->orelse, 0, id) ||
               body_stores_to(block->finalbody, 0, id);
    }
    default: return false;
    }
}

static bool body_stores_to(Array<StmtNode*> const& body, std::size_t from, StringRef id) {
    for (std::size_t i = from; i < body.size(); i++) {
        if (stmt_stores_to(body[i], id)) {
            return true;
        }
    }
    return false;
}

ANF::Pin ANF::pin() {
    Pin p;
    p.body = current_body();
    p.mark = p.body != nullptr ? p.body->size() : 0;
    return p;
}

// Does the lowered statement run user code (a call can rebind a global or nonlocal)
static bool stmt_runs_code(StmtNode* stmt);

static bool body_runs_code(Array<StmtNode*> const& body, std::size_t from) {
    for (std::size_t i = from; i < body.size(); i++) {
        if (stmt_runs_code(body[i])) {
            return true;
        }
    }
    return false;
}

static bool runs_code(ExprNode* value) {
    if (value == nullptr) {
        return false;
    }
    switch (value->kind) {
    case NodeKind::Call:
    case NodeKind::Await:
    case NodeKind::Yield:
    case NodeKind::YieldFrom: return true;
    default: return false;
    }
}

static bool stmt_runs_code(StmtNode* stmt) {
    switch (stmt->kind) {
    case NodeKind::Assign: return runs_code(cast<Assign>(stmt)->value);
    case NodeKind::Expr: return runs_code(cast<Expr>(stmt)->value);
    case NodeKind::If: {
        If* branch = cast<If>(stmt);
        if (body_runs_code(branch->body, 0) || body_runs_code(branch->orelse, 0)) {
            return true;
        }
        for (auto const& body: branch->bodies) {
            if (body_runs_code(body, 0)) {
                return true;
            }
        }
        return false;
    }
    case NodeKind::While: {
        While* loop = cast<While>(stmt);
        return body_runs_code(loop->body, 0) || body_runs_code(loop->orelse, 0);
    }
    // iterators, context managers, class bodies, ...
    case NodeKind::For:
    case NodeKind::With:
    case NodeKind::Try:
    case NodeKind::ClassDef:
    case NodeKind::Raise:
    case NodeKind::Match: return true;
    default: return false;
    }
}

// The names declared global / nonlocal anywhere in `body`
static void collect_rebindable(Array<StmtNode*> const& body, Array<StringRef>& out) {
    auto add = [&](Array<Identifier> const& names) {
        for (Identifier const& name: names) {
            if (std::find(out.begin(), out.end(), name) == out.end()) {
                out.push_back(name);
            }
        }
    };
    for (StmtNode* stmt: body) {
        switch (stmt->kind) {
        case NodeKind::Global: add(cast<Global>(stmt)->names); break;
        case NodeKind::Nonlocal: add(cast<Nonlocal>(stmt)->names); break;
        case NodeKind::FunctionDef: collect_rebindable(cast<FunctionDef>(stmt)->body, out); break;
        case NodeKind::ClassDef: collect_rebindable(cast<ClassDef>(stmt)->body, out); break;
        case NodeKind::Inline: collect_rebindable(cast<Inline>(stmt)->body, out); break;
        case NodeKind::If: {
            If* n = cast<If>(stmt);
            collect_rebindable(n->body, out);
            collect_rebindable(n->orelse, out);
            for (auto const& b: n->bodies) {
                collect_rebindable(b, out);
            }
            break;
        }
        case NodeKind::For:
            collect_rebindable(cast<For>(stmt)->body, out);
            collect_rebindable(cast<For>(stmt)->orelse, out);
            break;
        case NodeKind::While:
            collect_rebindable(cast<While>(stmt)->body, out);
            collect_rebindable(cast<While>(stmt)->orelse, out);
            break;
        case NodeKind::With: collect_rebindable(cast<With>(stmt)->body, out); break;
        case NodeKind::Try: {
            Try* n = cast<Try>(stmt);
            collect_rebindable(n->body, out);
            for (auto const& h: n->handlers) {
                collect_rebindable(h.body, out);
            }
            collect_rebindable(n->orelse, out);
            collect_rebindable(n->finalbody, out);
            break;
        }
        case NodeKind::Match:
            for (auto const& c: cast<Match>(stmt)->cases) {
                collect_rebindable(c.body, out);
            }
            break;
        default: break;
        }
    }
}

ExprNode* ANF::protect(ExprNode* value, Pin const& p) {
    Name* name = cast<Name>(value);
    if (name == nullptr || is_temp(name) || p.body == nullptr) {
        return value;
    }

    // f(x, g()) where g rebinds the global x: x is read before g runs
    bool rebound = std::find(rebindable.begin(), rebindable.end(), name->id) != rebindable.end() &&
                   body_runs_code(*p.body, p.mark);

    if (!rebound && !body_stores_to(*p.body, p.mark, name->id)) {
        return value;
    }

    StringRef tmp = new_temp();
    p.body->insert(p.body->begin() + p.mark, make_assign(tmp, load(name->id)));
    return load(tmp);
}

Array<ExprNode*> ANF::operands(Array<ExprNode*> const& exprs, int depth) {
    Array<ExprNode*> out;
    Array<Pin>       pins;

    out.reserve(exprs.size());
    pins.reserve(exprs.size());

    for (ExprNode* expr: exprs) {
        out.push_back(expr != nullptr ? operand(expr, depth) : nullptr);
        pins.push_back(pin());
    }

    // f(a, (a := 2))  =>  LY_0 = a; a = 2; f(LY_0, a)
    //
    // `a` must be read before the next operands are evaluated, if they overwrite it
    // copy it first. Going backward keeps the insertion positions valid
    for (int i = int(out.size()) - 2; i >= 0; i--) {
        if (Starred* star = cast<Starred>(out[i])) {
            star->value = protect(star->value, pins[i]);
        } else {
            out[i] = protect(out[i], pins[i]);
        }
    }

    return out;
}

ExprNode* ANF::raw_copy(ExprNode* expr) {
    if (expr == nullptr) {
        return nullptr;
    }
    PlainCopy copier;
    copier.parents = parents;
    return copier.exec(expr, 0);
}

// =============================================================================
// Expressions
// =============================================================================

// a + b + c
//
//  LY_0 = a + b
//  LY_0 + c
//
// the left operands that are binary operations are lowered by a loop (what operands() does for
// each of them), a sum of thousands of terms does not recurse once per term
ExprRet ANF::binop(BinOp_t* n, int depth) {
    Array<BinOp*> chain;
    for (BinOp* node = n; node != nullptr; node = cast<BinOp>(node->left)) {
        chain.push_back(node);
    }

    ExprNode* left     = operand(chain[chain.size() - 1]->left, depth);
    Pin       left_pin = pin();
    BinOp*    binary   = nullptr;

    for (int i = int(chain.size()) - 1; i >= 0; i--) {
        BinOp*    node  = chain[i];
        ExprNode* right = operand(node->right, depth);

        binary        = new_object<BinOp>();
        binary->op    = node->op;
        binary->left  = protect(left, left_pin);
        binary->right = right;

        if (i > 0) {
            // the left operand of the next operation: an atom, like operand() makes it
            if (binary->lineno <= 0 && node->lineno > 0) {
                static_cast<CommonAttributes&>(*binary) = static_cast<CommonAttributes const&>(*node);
            }
            left     = atomize(binary);
            left_pin = pin();
        }
    }
    return binary;
}

ExprRet ANF::unaryop(UnaryOp_t* n, int depth) {
    UnaryOp* unary = new_object<UnaryOp>();
    unary->op      = n->op;
    unary->operand = atom(n->operand, depth);
    return unary;
}

// a and b and c
//
//  LY_0 = a
//  if LY_0:
//      LY_0 = b
//      if LY_0:
//          LY_0 = c
//
// a or b
//
//  LY_0 = a
//  if not LY_0:
//      LY_0 = b
//
ExprRet ANF::boolop(BoolOp_t* n, int depth) {
    if (n->values.empty()) {
        return const_none();
    }

    // a and b or c: the inner boolop result is a temporary, reuse it
    ExprNode* first = simple(n->values[0], depth);
    StringRef result;

    if (is_temp(first)) {
        result = cast<Name>(first)->id;
    } else {
        result = new_temp();
        emit_assign(result, first);
    }

    // a chain of thousands of values: the nested ifs would be as deep, the passes after the
    // lowering recurse on them. A flag keeps the truth of the last value (its __bool__ is
    // called once, like the test of the nested if) and the ifs follow each other
    //
    //  LY_0 = a
    //  LY_1 = not LY_0
    //  if not LY_1:        (or: if LY_1:)
    //      LY_0 = b
    //      LY_1 = not LY_0
    //  if not LY_1:
    //      LY_0 = c        (the last value is not tested)
    if (n->values.size() > flat_chain_length) {
        StringRef flag = new_temp();
        emit_assign(flag, make_not(load(result)));
        for (int i = 1; i < n->values.size(); i++) {
            ExprNode* test = load(flag);
            if (n->op == BoolOperator::And) {
                test = make_not(test);
            }
            If* branch = make_if(test);
            emit(branch);
            body_stack.push_back(&branch->body);
            emit_assign(result, simple(n->values[i], depth));
            if (i + 1 < n->values.size()) {
                emit_assign(flag, make_not(load(result)));
            }
            body_stack.pop_back();
        }
        return load(result);
    }

    int pushed = 0;
    for (int i = 1; i < n->values.size(); i++) {
        ExprNode* test = load(result);
        if (n->op == BoolOperator::Or) {
            test = make_not(test);
        }

        If* branch = make_if(test);
        emit(branch);

        body_stack.push_back(&branch->body);
        pushed += 1;

        emit_assign(result, simple(n->values[i], depth));
    }

    for (int i = 0; i < pushed; i++) {
        body_stack.pop_back();
    }

    return load(result);
}

// a < b < c
//
//  LY_0 = a < b
//  if LY_0:
//      LY_0 = b < c
//
ExprRet ANF::compare(Compare_t* n, int depth) {
    if (n->ops.empty()) {
        return simple(n->left, depth);
    }

    if (n->ops.size() == 1) {
        Array<ExprNode*> ops = operands({n->left, n->comparators[0]}, depth);
        return make_compare(ops[0], n->ops[0], ops[1]);
    }

    StringRef        result = new_temp();
    Array<ExprNode*> ops    = operands({n->left, n->comparators[0]}, depth);

    // the middle operand is used twice but must be evaluated once
    ExprNode* previous     = ops[1];
    Pin       previous_pin = pin();
    // every comparison of the chain has its location (tracebacks)
    emit_assign(result, located(make_compare(ops[0], n->ops[0], dup(previous)), n));

    // a chain of thousands of comparisons: ifs that follow each other (see boolop), the right
    // operand is a temporary (the next if reads it, its statements are not in the same body)
    //
    //  LY_0 = a < b
    //  LY_1 = not LY_0
    //  if not LY_1:
    //      LY_2 = c
    //      LY_0 = b < LY_2
    //      LY_1 = not LY_0
    //  if not LY_1:
    //      LY_0 = LY_2 < d
    if (n->ops.size() > flat_chain_length) {
        StringRef flag = new_temp();
        previous       = stable(protect(previous, previous_pin));
        emit_assign(flag, make_not(load(result)));
        for (int i = 1; i < n->ops.size(); i++) {
            If* branch = make_if(make_not(load(flag)));
            emit(branch);
            body_stack.push_back(&branch->body);

            ExprNode* right = stable(atom(n->comparators[i], depth));
            emit_assign(result, located(make_compare(dup(previous), n->ops[i], dup(right)), n));
            if (i + 1 < n->ops.size()) {
                emit_assign(flag, make_not(load(result)));
            }
            previous = right;

            body_stack.pop_back();
        }
        return load(result);
    }

    int pushed = 0;
    for (int i = 1; i < n->ops.size(); i++) {
        If* branch = make_if(load(result));
        emit(branch);
        body_stack.push_back(&branch->body);
        pushed += 1;

        ExprNode* right     = atom(n->comparators[i], depth);
        Pin       right_pin = pin();

        previous = protect(previous, previous_pin);
        emit_assign(result, located(make_compare(previous, n->ops[i], dup(right)), n));

        previous     = right;
        previous_pin = right_pin;
    }

    for (int i = 0; i < pushed; i++) {
        body_stack.pop_back();
    }

    return load(result);
}

// a name: the type sema found for it (Name::type) is not copied, it is not code (the copy
// would lower it as an expression) and the lowered code is analysed again
ExprRet ANF::name(Name_t* n, int depth) {
    Name_st cpy = new_from(n, depth);
    cpy->id     = n->id;
    cpy->ctx    = n->ctx;
    return cpy;
}

// (a := value)  =>  a = value; a
ExprRet ANF::namedexpr(NamedExpr_t* n, int depth) {
    Name* target = cast<Name>(n->target);
    if (target == nullptr) {
        kwassert(false, "sema rejects a walrus whose target is not a name");
        return simple(n->value, depth);
    }

    emit_assign(target->id, simple(n->value, depth));
    return load(target->id);
}

// body if test else orelse
//
//  if test:
//      LY_0 = body
//  else:
//      LY_0 = orelse
//
ExprRet ANF::ifexp(IfExp_t* n, int depth) {
    StringRef result = new_temp();

    If* branch = make_if(atom(n->test, depth));
    emit(branch);

    with_body(branch->body, [&]() { emit_assign(result, simple(n->body, depth)); });
    with_body(branch->orelse, [&]() { emit_assign(result, simple(n->orelse, depth)); });

    return load(result);
}

// lambda args: body
//
//  def LY_0(args):
//      return body
//
ExprRet ANF::lambda(Lambda_t* n, int depth) {
    FunctionDef* def = new_object<FunctionDef>();
    def->name         = new_temp();
    def->display_name = "<lambda>";
    def->args         = n->args;

    Return* ret = new_object<Return>();
    ret->value  = n->body;
    def->body.push_back(ret);

    StmtNode* lowered = exec(def, depth);
    emit(lowered);

    return load(def->name);
}

// Call `fn` on the direct sub expressions of `e` (comprehensions: element, iterables, filters).
// A chain of postfix operations (`x.a.b...`, `f(1)(2)`, `s[0][1]`) is walked by a loop: it can be
// as deep as the input is long (utilities/recursion.h)
static void for_each_child(ExprNode* e, std::function<void(ExprNode*)> const& fn) {
    auto all = [&](Array<ExprNode*> const& exprs) {
        for (ExprNode* x: exprs) {
            fn(x);
        }
    };
    auto comprehensions = [&](Array<Comprehension>& gens) {
        for (Comprehension& gen: gens) {
            fn(gen.iter);
            all(gen.ifs);
        }
    };
    // the operands of a chain: the chain is split (split_chain, ast/nodes.h) and walked by a
    // loop, the base of the chain is a sub expression of its innermost node so `fn` sees it too
    auto chain = [&](NodeKind kind) {
        switch (kind) {
        case NodeKind::BinOp: {
            fn(cast<BinOp>(e)->left);
            fn(cast<BinOp>(e)->right);
            return;
        }
        case NodeKind::Call: {
            Array<Call*> calls;
            Call*        head = cast<Call>(e);
            ExprNode*    base = nullptr;
            split_chain<Call, ExprNode*>(head, calls, base);
            // the operands of the chain: the callee of each of its calls and its arguments
            // (`f(1)(2)`: f, 1, 2), the base of the chain last (it is the operand of its
            // innermost call). The callee of a method call is an attribute of the object it is
            // looked up on (`obj.m(1)`: obj, 1), the name of the method is not an expression
            for (Call* node: calls) {
                if (Attribute* method = cast<Attribute>(node->func)) {
                    fn(method->value);
                } else {
                    fn(node->func);
                }
                all(node->args);
                for (Keyword& kw: node->keywords) {
                    fn(kw.value);
                }
            }
            fn(base);
            return;
        }
        case NodeKind::Attribute: {
            Array<Attribute*> attrs;
            Attribute*        head = cast<Attribute>(e);
            ExprNode*         base = nullptr;
            split_chain<Attribute, ExprNode*>(head, attrs, base);
            // x.a.b: only the object the chain applies to is an operand of the chain, the names
            // of its suffixes are not expressions
            fn(base);
            return;
        }
        case NodeKind::Subscript: {
            Array<Subscript*> subs;
            Subscript*        head = cast<Subscript>(e);
            ExprNode*         base = nullptr;
            split_chain<Subscript, ExprNode*>(head, subs, base);
            // a[i][j]: the index of each of its subscripts and the object the chain applies to
            for (Subscript* node: subs) {
                fn(node->slice);
            }
            fn(base);
            return;
        }
        default: return;
        }
    };

    switch (e->kind) {
    case NodeKind::NamedExpr: fn(cast<NamedExpr>(e)->value); return;
    case NodeKind::Lambda: fn(cast<Lambda>(e)->body); return;
    case NodeKind::BoolOp: return all(cast<BoolOp>(e)->values);
    case NodeKind::BinOp: return chain(NodeKind::BinOp);
    case NodeKind::UnaryOp: return fn(cast<UnaryOp>(e)->operand);
    case NodeKind::IfExp: {
        IfExp* n = cast<IfExp>(e);
        fn(n->test);
        fn(n->body);
        return fn(n->orelse);
    }
    case NodeKind::DictExpr: all(cast<DictExpr>(e)->keys); return all(cast<DictExpr>(e)->values);
    case NodeKind::SetExpr: return all(cast<SetExpr>(e)->elts);
    case NodeKind::ListExpr: return all(cast<ListExpr>(e)->elts);
    case NodeKind::TupleExpr: return all(cast<TupleExpr>(e)->elts);
    case NodeKind::ListComp: fn(cast<ListComp>(e)->elt); return comprehensions(cast<ListComp>(e)->generators);
    case NodeKind::SetComp: fn(cast<SetComp>(e)->elt); return comprehensions(cast<SetComp>(e)->generators);
    case NodeKind::GeneratorExp:
        fn(cast<GeneratorExp>(e)->elt);
        return comprehensions(cast<GeneratorExp>(e)->generators);
    case NodeKind::DictComp:
        fn(cast<DictComp>(e)->key);
        fn(cast<DictComp>(e)->value);
        return comprehensions(cast<DictComp>(e)->generators);
    case NodeKind::Await: return fn(cast<Await>(e)->value);
    case NodeKind::Yield: return fn(cast<Yield>(e)->value.fold(nullptr));
    case NodeKind::YieldFrom: return fn(cast<YieldFrom>(e)->value);
    case NodeKind::Compare: fn(cast<Compare>(e)->left); return all(cast<Compare>(e)->comparators);
    case NodeKind::Call: return chain(NodeKind::Call);
    case NodeKind::JoinedStr: return all(cast<JoinedStr>(e)->values);
    case NodeKind::FormattedValue: return fn(cast<FormattedValue>(e)->value);
    case NodeKind::Attribute: return chain(NodeKind::Attribute);
    case NodeKind::Subscript: return chain(NodeKind::Subscript);
    case NodeKind::Starred: return fn(cast<Starred>(e)->value);
    default: return;
    }
}

// Targets of the walrus expressions inside a comprehension (not inside a lambda, which
// has its own scope), they bind in the scope enclosing the comprehension
static void collect_walrus(ExprNode* e, Array<StringRef>& out) {
    if (e == nullptr || e->kind == NodeKind::Lambda) {
        return;
    }
    if (NamedExpr* n = cast<NamedExpr>(e)) {
        if (Name* name = cast<Name>(n->target)) {
            if (std::find(out.begin(), out.end(), name->id) == out.end()) {
                out.push_back(name->id);
            }
        }
    }
    for_each_child(e, [&](ExprNode* child) { collect_walrus(child, out); });
}

// Is `e` a zero argument call to super
static bool is_zero_arg_super(ExprNode* e) {
    Call* call = cast<Call>(e);
    if (call == nullptr || !call->args.empty() || !call->keywords.empty() || !call->varargs.empty()) {
        return false;
    }
    Name* name = cast<Name>(call->func);
    return name != nullptr && name->id == StringRef("super");
}

// Does the expression call super() (not inside a lambda, which has no __class__ either)
static bool uses_zero_arg_super(ExprNode* e) {
    if (e == nullptr || e->kind == NodeKind::Lambda) {
        return false;
    }
    if (is_zero_arg_super(e)) {
        return true;
    }
    bool found = false;
    for_each_child(e, [&](ExprNode* child) { found = found || uses_zero_arg_super(child); });
    return found;
}

// Does the expression await (not inside a lambda)
static bool comprehension_is_async(ExprNode* elt, ExprNode* value, Array<Comprehension>& generators);

// `e` makes the code block it is in asynchronous (python 3.12 symtable): an await, or a list, set
// or dict comprehension that is asynchronous itself. A lambda is a block of its own, a generator
// expression is an asynchronous generator (only its first iterable is evaluated in `e`'s block)
static bool contains_await(ExprNode* e) {
    if (e == nullptr || e->kind == NodeKind::Lambda) {
        return false;
    }
    switch (e->kind) {
    case NodeKind::Await: return true;
    case NodeKind::GeneratorExp: {
        GeneratorExp* comp = cast<GeneratorExp>(e);
        return !comp->generators.empty() && contains_await(comp->generators[0].iter);
    }
    case NodeKind::ListComp: {
        ListComp* comp = cast<ListComp>(e);
        return comprehension_is_async(comp->elt, nullptr, comp->generators) ||
               (!comp->generators.empty() && contains_await(comp->generators[0].iter));
    }
    case NodeKind::SetComp: {
        SetComp* comp = cast<SetComp>(e);
        return comprehension_is_async(comp->elt, nullptr, comp->generators) ||
               (!comp->generators.empty() && contains_await(comp->generators[0].iter));
    }
    case NodeKind::DictComp: {
        DictComp* comp = cast<DictComp>(e);
        return comprehension_is_async(comp->key, comp->value, comp->generators) ||
               (!comp->generators.empty() && contains_await(comp->generators[0].iter));
    }
    default: break;
    }
    bool found = false;
    for_each_child(e, [&](ExprNode* child) { found = found || contains_await(child); });
    return found;
}

// [x async for x in y] or [await f(x) for x in y]: the function of the comprehension is async
// (PEP 530), its first iterable is evaluated by the enclosing code
static bool comprehension_is_async(ExprNode* elt, ExprNode* value, Array<Comprehension>& generators) {
    bool is_async = contains_await(elt) || contains_await(value);
    for (int i = 0; i < generators.size(); i++) {
        is_async = is_async || generators[i].is_async;
        is_async = is_async || (i > 0 && contains_await(generators[i].iter));
        for (ExprNode* cond: generators[i].ifs) {
            is_async = is_async || contains_await(cond);
        }
    }
    return is_async;
}

// [elt for target in iter if cond ...]
//
//  def LY_0(LY_1):
//      LY_2 = []
//      for target in LY_1:
//          if cond:
//              LY_2.append(elt)
//      return LY_2
//
//  LY_0(iter(iter))
//
// The first iterator is evaluated in the enclosing scope like python does
// (the register VM compiles the body of a list, set or dict comprehension in place of its
// call, python 3.12 inlines them)
ExprNode* ANF::lower_comprehension(
    NodeKind kind, ExprNode* elt, ExprNode* value, Array<Comprehension>& generators, int depth) {

    if (generators.empty()) {
        kwassert(false, "the parser rejects a comprehension without generators");
        return const_none();
    }

    // python folds the constant set displays iterated into frozensets
    for (Comprehension& gen: generators) {
        if (SetExpr* set = cast<SetExpr>(gen.iter)) {
            set->iterated = true;
        }
    }

    FunctionDef* def = new_object<FunctionDef>();
    def->name        = new_temp();
    switch (kind) {
    case NodeKind::ListComp: def->display_name = "<listcomp>"; break;
    case NodeKind::SetComp: def->display_name = "<setcomp>"; break;
    case NodeKind::DictComp: def->display_name = "<dictcomp>"; break;
    default: def->display_name = "<genexpr>"; break;
    }

    def->async = comprehension_is_async(elt, value, generators);

    // [super().f(x) for x in xs]: the comprehension function has neither __class__ nor self,
    // super() is evaluated by the enclosing method (nested comprehensions share it)
    // (generator expressions are not inlined by CPython either: super() fails there)
    bool uses_super = kind != NodeKind::GeneratorExp &&
                      (uses_zero_arg_super(elt) || uses_zero_arg_super(value));
    for (int i = 0; i < generators.size(); i++) {
        if (kind == NodeKind::GeneratorExp) {
            break;
        }
        uses_super = uses_super || (i > 0 && uses_zero_arg_super(generators[i].iter));
        for (ExprNode* cond: generators[i].ifs) {
            uses_super = uses_super || uses_zero_arg_super(cond);
        }
    }
    StringRef super_temp;
    if (uses_super && !scopes.empty()) {
        LoweredScope const& enclosing = scopes[scopes.size() - 1];
        if (enclosing.comprehension) {
            super_temp = enclosing.super_temp;
        } else if (enclosing.kind == NodeKind::FunctionDef) {
            super_temp = assign_temp_id(make_call("super", {}));
        }
    }

    StringRef iterator = new_temp();
    StringRef result;
    if (kind != NodeKind::GeneratorExp) {
        result = new_temp();
    }

    Arg arg;
    arg.arg = iterator;
    def->args.args.push_back(arg);

    // Accumulator
    switch (kind) {
    case NodeKind::ListComp: {
        ListExpr* init = new_object<ListExpr>();
        init->ctx      = ExprContext::Load;
        def->body.push_back(make_assign(result, init));
        break;
    }
    case NodeKind::SetComp: {
        def->body.push_back(make_assign(result, builtin_call("set", {})));
        break;
    }
    case NodeKind::DictComp: {
        def->body.push_back(make_assign(result, new_object<DictExpr>()));
        break;
    }
    default: break;
    }

    // Loops
    Array<StmtNode*>* cursor = &def->body;

    for (int i = 0; i < generators.size(); i++) {
        Comprehension& gen = generators[i];

        For* loop    = new_object<For>();
        loop->async  = gen.is_async;
        loop->target = gen.target;
        loop->iter   = i == 0 ? load(iterator) : gen.iter;
        // the loop of a comprehension is where its `for` clause is
        static_cast<CommonAttributes&>(*loop) = static_cast<CommonAttributes const&>(gen);
        cursor->push_back(loop);
        cursor = &loop->body;

        for (ExprNode* cond: gen.ifs) {
            If* filter = make_if(cond);
            cursor->push_back(filter);
            cursor = &filter->body;
        }
    }

    // Accumulate
    switch (kind) {
    case NodeKind::ListComp:
    case NodeKind::SetComp: {
        Attribute* method = new_object<Attribute>();
        method->value     = load(result);
        method->attr      = StringRef(kind == NodeKind::ListComp ? "append" : "add");
        method->ctx       = ExprContext::Load;

        Call* call = new_object<Call>();
        call->func = method;
        call->args.push_back(elt);
        cursor->push_back(make_expr(call));
        break;
    }
    case NodeKind::DictComp: {
        // key is evaluated before value
        cursor->push_back(make_expr(builtin_call("setitem", {load(result), elt, value})));
        break;
    }
    case NodeKind::GeneratorExp: {
        Yield* yield = new_object<Yield>();
        yield->value = elt;
        cursor->push_back(make_expr(yield));
        break;
    }
    default: break;
    }

    if (kind != NodeKind::GeneratorExp) {
        Return* ret = new_object<Return>();
        ret->value  = load(result);
        def->body.push_back(ret);
    }

    // [y := f(x) for x in xs]: y belongs to the scope enclosing the comprehension
    Array<StringRef> walrus;
    collect_walrus(elt, walrus);
    collect_walrus(value, walrus);
    // (sema rejects a walrus in the iterables of a comprehension)
    for (int i = 0; i < generators.size(); i++) {
        for (ExprNode* cond: generators[i].ifs) {
            collect_walrus(cond, walrus);
        }
    }
    if (!walrus.empty()) {
        // the nearest scope that is not a comprehension decides
        int owner = int(scopes.size()) - 1;
        while (owner >= 0 && scopes[owner].comprehension) {
            owner -= 1;
        }

        StmtNode* decl = nullptr;
        if (owner < 0) {
            Global* global = new_object<Global>();
            global->names  = walrus;
            decl           = global;
        } else if (scopes[owner].kind == NodeKind::FunctionDef) {
            Nonlocal* nonlocal        = new_object<Nonlocal>();
            nonlocal->names           = walrus;
            // the enclosing function owns the name, outer comprehensions just forward it
            nonlocal->binds_enclosing = owner == int(scopes.size()) - 1;
            decl                      = nonlocal;
        }
        // sema rejects the walrus of a comprehension in a class body
        kwassert(decl != nullptr, "sema rejects the walrus of a comprehension in a class body");
        if (decl != nullptr) {
            def->body.insert(def->body.begin(), decl);
            for (StringRef name: walrus) {
                if (std::find(rebindable.begin(), rebindable.end(), name) == rebindable.end()) {
                    rebindable.push_back(name);
                }
            }
        }
    }

    pending_comprehension = def;
    pending_super_temp    = super_temp;
    emit(exec(def, depth));

    Call* call = new_object<Call>();
    call->func = load(def->name);
    call->args.push_back(builtin_call(generators[0].is_async ? "aiter" : "iter", {generators[0].iter}));

    // an async list / set / dict comprehension is awaited where it is written,
    // an async generator expression gives the async generator
    if (def->async && kind != NodeKind::GeneratorExp) {
        Await* wait = new_object<Await>();
        wait->value = call;
        return simple(wait, depth);
    }
    return simple(call, depth);
}

ExprRet ANF::listcomp(ListComp_t* n, int depth) {
    return lower_comprehension(NodeKind::ListComp, n->elt, nullptr, n->generators, depth);
}

ExprRet ANF::setcomp(SetComp_t* n, int depth) {
    return lower_comprehension(NodeKind::SetComp, n->elt, nullptr, n->generators, depth);
}

ExprRet ANF::dictcomp(DictComp_t* n, int depth) {
    return lower_comprehension(NodeKind::DictComp, n->key, n->value, n->generators, depth);
}

ExprRet ANF::generateexpr(GeneratorExp_t* n, int depth) {
    return lower_comprehension(NodeKind::GeneratorExp, n->elt, nullptr, n->generators, depth);
}

// Apply the suffixes of a postfix chain (`x.a.b...`, `f(1)(2)`, `s[0][1]`) to `value`, the
// lowered expression the chain applies to, innermost first.
//
// The suffixes are applied here and not by `exec` on each of them: the chain is as many nodes
// deep as the input is long (python accepts `x.a.a.a...`, it is not a recursion of the parser)
// and the C stack must not be the limit of the pass (utilities/recursion.h). `fn` is the rest of
// the lowering of one suffix, it never sees the chain.
template <typename Node, typename Fn>
ExprNode* ANF::lower_chain(Array<Node*> const& chain, ExprNode* value, int depth, Fn&& fn) {
    for (Node* node: chain) {
        check_chain_depth(depth);
        value = fn(node, value);
    }
    return value;
}

// fun(a + b, c)  =>  LY_0 = a + b; fun(LY_0, c)
// a chain of calls (`f(1)(2)(3)`, `f().a(1).b`) applies its suffixes by a loop
// (split_chain, ast/nodes.h): the callee of the innermost call is lowered by one call
ExprRet ANF::call(Call_t* n, int depth) {
    // super() inside a comprehension: the value computed by the enclosing method
    if (!scopes.empty() && scopes[scopes.size() - 1].comprehension && is_zero_arg_super(n)) {
        StringRef temp = scopes[scopes.size() - 1].super_temp;
        if (temp != StringRef()) {
            return load(temp);
        }
    }

    Array<Call*> chain;
    Call*        head = n;
    ExprNode*    base = nullptr;
    split_chain<Call, ExprNode*>(head, chain, base);

    // the object of the method of a suffix of the chain (`a.m(1).b(2)`: the `a` of `.m`), the
    // chain is walked from the innermost suffix to the outermost one
    Array<ExprNode*> objects;
    objects.reserve(chain.size());
    for (Call_t* node: chain) {
        Attribute* method = cast<Attribute>(node->func);
        objects.push_back(method == nullptr ? nullptr : method->value);
    }

    // the callee of the innermost call of the chain (`base` is it now)
    ExprNode* value = atom(base, depth);
    int       index = int(chain.size()) - 1;
    return lower_chain(chain, value, depth, [&](Call_t* node, ExprNode* func) {
        ExprNode* object = objects[std::size_t(index--)];
        return lower_call(node, depth, func, object);
    });
}

// obj.m(a, b)  =>  __builtin_getattr(obj, "m")(a, b), `callee` is the lowered `n->func` and
// `object` the object the method is looked up on (nullptr: the call is not a method call)
ExprNode* ANF::lower_call(Call_t* n, int depth, ExprNode* func, ExprNode* object) {
    Attribute* method = cast<Attribute>(n->func);

    Array<ExprNode*> exprs;
    exprs.reserve(1 + n->args.size() + n->keywords.size() + n->varargs.size());

    if (method == nullptr) {
        exprs.push_back(n->func);
    }
    for (ExprNode* arg: n->args) {
        exprs.push_back(arg);
    }
    for (ExprNode* arg: n->varargs) {
        exprs.push_back(arg);
    }
    for (Keyword& kw: n->keywords) {
        exprs.push_back(kw.value);
    }

    // obj.m(a, b)  =>  __builtin_getattr(obj, "m")(a, b) when the arguments are atoms: the call
    // of the method does not need a bound method (the VM looks it up with SELF); the method
    // is looked up before the arguments are evaluated:
    //   obj.m(f())  =>  LY_0 = __builtin_getattr(obj, "m"); LY_1 = f(); LY_0(LY_1)
    Array<ExprNode*> ops;
    if (method != nullptr) {
        StringRef tmp    = new_temp();  // numbered before the temporaries of the arguments
        Pin       before = pin();
        ops              = operands(exprs, depth);
        ExprNode* lookup =
            located(builtin_call("getattr", {func, const_str(mangle(method->attr))}), method);
        if (before.body != nullptr && before.body->size() != before.mark) {
            before.body->insert(before.body->begin() + before.mark, make_assign(tmp, lookup));
            lookup = load(tmp);
        }
        ops.insert(ops.begin(), lookup);
    } else {
        ops = operands(exprs, depth);
    }

    Call* new_call = new_object<Call>();
    new_call->func = ops[0];
    // a method call spanning lines starts at the name of the method (python's
    // update_start_location_to_match_attr)
    if (method != nullptr && n->lineno > 0 && method->end_lineno.has_value() &&
        method->end_col_offset.has_value() && method->end_lineno.value() != n->lineno) {
        static_cast<CommonAttributes&>(*new_call) = *n;
        new_call->lineno     = method->end_lineno.value();
        new_call->col_offset = method->end_col_offset.value() - int(text(method->attr).size());
    }

    int k = 1;
    // the object the method is looked up on is the first argument of the call: the VM calls the
    // unbound method with it (OpCode::CALL, vm.cpp)
    if (method != nullptr) {
        new_call->args.push_back(object != nullptr ? object : func);
    }
    for (int i = 0; i < n->args.size(); i++, k++) {
        new_call->args.push_back(ops[k]);
    }
    for (int i = 0; i < n->varargs.size(); i++, k++) {
        new_call->varargs.push_back(ops[k]);
    }
    for (int i = 0; i < n->keywords.size(); i++, k++) {
        Keyword kw = n->keywords[i];
        kw.value   = ops[k];
        new_call->keywords.push_back(kw);
    }

    return new_call;
}

// a.x.b.c  =>  getattr(getattr(a, "x"), "b").c: the suffixes of the chain are applied by a loop
// (split_chain, ast/nodes.h), the object the chain applies to is lowered by one call
ExprRet ANF::attribute(Attribute_t* n, int depth) {
    Array<Attribute*> chain;
    Attribute*        head = n;
    ExprNode*         base = nullptr;
    split_chain<Attribute, ExprNode*>(head, chain, base);

    // the object the chain applies to (`base` is it now)
    ExprNode* value = atom(base, depth);
    return lower_chain(chain, value, depth, [&](Attribute* node, ExprNode* object) {
        return builtin_call("getattr", {object, const_str(mangle(node->attr))});
    });
}

// a[i][j]  =>  getitem(getitem(a, i), j)
ExprRet ANF::subscript(Subscript_t* n, int depth) {
    Array<Subscript*> chain;
    Subscript*        head = n;
    ExprNode*         base = nullptr;
    split_chain<Subscript, ExprNode*>(head, chain, base);

    // the object the chain applies to (`base` is it now)
    ExprNode* value = atom(base, depth);
    return lower_chain(chain, value, depth, [&](Subscript* node, ExprNode* object) {
        return builtin_call("getitem", operands({object, node->slice}, depth));
    });
}

// a:b:c  =>  slice(a, b, c)
ExprRet ANF::slice(Slice_t* n, int depth) {
    ExprNode* lower = n->lower.has_value() ? n->lower.value() : const_none();
    ExprNode* upper = n->upper.has_value() ? n->upper.value() : const_none();
    ExprNode* step  = n->step.has_value() ? n->step.value() : const_none();

    return builtin_call("slice", operands({lower, upper, step}, depth));
}

ExprRet ANF::starred(Starred_t* n, int depth) { return operand(n, depth); }

ExprRet ANF::listexpr(ListExpr_t* n, int depth) {
    ListExpr* list = new_object<ListExpr>();
    list->ctx      = ExprContext::Load;
    list->elts     = operands(n->elts, depth);
    return list;
}

ExprRet ANF::tupleexpr(TupleExpr_t* n, int depth) {
    TupleExpr* tuple = new_object<TupleExpr>();
    tuple->ctx       = ExprContext::Load;
    tuple->elts      = operands(n->elts, depth);
    return tuple;
}

// a constant for python's folding: a literal, -literal, a tuple of constants
static bool folded_constant(ExprNode* e) {
    if (UnaryOp* unary = cast<UnaryOp>(e)) {
        return (unary->op == UnaryOperator::USub || unary->op == UnaryOperator::UAdd) &&
               unary->operand->kind == NodeKind::Constant;
    }
    if (TupleExpr* tuple = cast<TupleExpr>(e)) {
        for (ExprNode* elt: tuple->elts) {
            if (!folded_constant(elt)) {
                return false;
            }
        }
        return true;
    }
    return e->kind == NodeKind::Constant;
}

ExprRet ANF::setexpr(SetExpr_t* n, int depth) {
    bool constant = true;
    for (ExprNode* elt: n->elts) {
        constant = constant && folded_constant(elt);
    }
    SetExpr* set  = new_object<SetExpr>();
    set->constant = constant;
    set->elts     = operands(n->elts, depth);
    set->iterated = n->iterated;
    return set;
}

ExprRet ANF::dictexpr(DictExpr_t* n, int depth) {
    // key0, value0, key1, value1, ...
    Array<ExprNode*> exprs;
    exprs.reserve(n->keys.size() * 2);
    for (int i = 0; i < n->keys.size(); i++) {
        exprs.push_back(n->keys[i]);
        exprs.push_back(n->values[i]);
    }

    Array<ExprNode*> ops  = operands(exprs, depth);
    DictExpr*        dict = new_object<DictExpr>();

    for (int i = 0; i < n->keys.size(); i++) {
        dict->keys.push_back(ops[2 * i]);
        dict->values.push_back(ops[2 * i + 1]);
    }
    return dict;
}

ExprRet ANF::await(Await_t* n, int depth) {
    Await* await = new_object<Await>();
    await->value = atom(n->value, depth);
    return await;
}

ExprRet ANF::yield(Yield_t* n, int depth) {
    Yield* yield = new_object<Yield>();
    if (n->value.has_value()) {
        yield->value = some<ExprNode*>(atom(n->value.value(), depth));
    }
    return yield;
}

// result = yield from value
//
//  LY_0 = iter(value)
//  LY_1 = None                                     # value sent to the sub iterator
//  while True:
//      LY_2 = __builtin_yield_from(LY_0, LY_1)     # (done, yielded or returned value)
//      LY_3 = getitem(LY_2, 0)
//      if LY_3:
//          break
//      LY_4 = getitem(LY_2, 1)
//      LY_1 = yield LY_4
//  result = getitem(LY_2, 1)
//
// send() is forwarded and the value of the expression is the return value of the
// sub iterator; the VM forwards throw() and close() of the generator to the sub iterator
// while it is suspended in the loop (PEP 380, see gen_throw in src/rvm/builtins.cpp)
ExprRet ANF::yieldfrom(YieldFrom_t* n, int depth) {
    StringRef it   = assign_temp_id(builtin_call("iter", {atom(n->value, depth)}));
    StringRef sent = new_temp();
    StringRef step = new_temp();
    emit_assign(sent, const_none());

    While* loop = new_object<While>();
    loop->test  = const_bool(true);
    with_body(loop->body, [&]() {
        emit_assign(step, make_call("__builtin_yield_from", {load(it), load(sent)}));
        StringRef done = assign_temp_id(builtin_call("getitem", {load(step), const_int(0)}));

        If* finished = make_if(load(done));
        finished->body.push_back(new_object<Break>());
        emit(finished);

        StringRef value = assign_temp_id(builtin_call("getitem", {load(step), const_int(1)}));
        Yield*    yield = new_object<Yield>();
        yield->value    = some<ExprNode*>(load(value));
        emit_assign(sent, yield);
    });
    emit(loop);

    return builtin_call("getitem", {load(step), const_int(1)});
}

// f"{a + b:>{w}}"  =>  LY_0 = a + b; f"{LY_0:>{w}}"
ExprRet ANF::joinedstr(JoinedStr_t* n, int depth) {
    JoinedStr* joined = new_object<JoinedStr>();
    joined->prefix    = n->prefix;
    joined->quote     = n->quote;
    joined->parts     = n->parts;  // the values are lowered one to one

    // f"{x=}": the value is replaced by a temporary, the text `x=` stays a constant
    // and the `!r` conversion becomes explicit
    for (ExprNode* value: n->values) {
        FormattedValue* fmt = cast<FormattedValue>(value);

        if (fmt == nullptr) {
            joined->values.push_back(simple(value, depth));
            continue;
        }

        FormattedValue* lowered = new_object<FormattedValue>();
        lowered->value          = atom(fmt->value, depth);
        lowered->conversion     = fmt->conversion;
        lowered->format_spec    = nullptr;

        if (fmt->format_spec != nullptr) {
            lowered->format_spec = cast<JoinedStr>(joinedstr(fmt->format_spec, depth));
        }

        joined->values.push_back(lowered);
    }

    return joined;
}

// <div class={a + b}>{c * 2}<span/></div>
//
//  LY_0 = a + b
//  LY_1 = c * 2
//  <div class={LY_0}>{LY_1}<span/></div>
//
// Nested elements are kept nested like nested literals, text is kept as is
ExprRet ANF::xml(XML_t* n, int depth) {
    XML* node          = new_object<XML>();
    node->tag          = n->tag;
    node->self_closing = n->self_closing;

    // attributes then children, in source order
    Array<ExprNode*> exprs;
    for (Keyword& attr: n->attributes) {
        exprs.push_back(attr.value);
    }

    Array<ExprNode*> ops = operands(exprs, depth);
    for (int i = 0; i < n->attributes.size(); i++) {
        Keyword attr = n->attributes[i];
        attr.value   = ops[i];
        node->attributes.push_back(attr);
    }

    for (ExprNode* child: n->children) {
        if (child->kind == NodeKind::XML || child->kind == NodeKind::Constant) {
            node->children.push_back(simple(child, depth));
        } else {
            node->children.push_back(atom(child, depth));
        }
    }

    return node;
}

// =============================================================================
// Assignments
// =============================================================================

// Store an already lowered value into a target
void ANF::assign_to(ExprNode* target, ExprNode* lowered, int depth) {
    switch (target->kind) {
    case NodeKind::Name: {
        emit_assign(cast<Name>(target)->id, lowered);
        return;
    }

    // a.x.b = v  =>  setattr(getattr(a, "x"), "b", v): the suffixes of the chain are applied by a
    // loop (split_chain, ast/nodes.h), the object the chain applies to is evaluated once
    case NodeKind::Attribute: {
        Attribute* attr  = cast<Attribute>(target);
        ExprNode*  value = atomize(lowered);
        Array<Attribute*> chain;
        Attribute*        head = attr;
        ExprNode*         base = nullptr;
        split_chain<Attribute, ExprNode*>(head, chain, base);

        // the object the chain applies to (`base` is it now)
        ExprNode* object = atom(base, depth);
        for (Attribute* node: chain) {
            emit(make_expr(located(
                builtin_call("setattr", {object, const_str(mangle(node->attr)), value}), node)));
            object = builtin_call("getattr", {object, const_str(mangle(node->attr))});
        }
        return;
    }

    // a[i][j] = v  =>  setitem(getitem(a, i), j, v): as above
    case NodeKind::Subscript: {
        Subscript*        sub   = cast<Subscript>(target);
        ExprNode*         value = atomize(lowered);
        Array<Subscript*> chain;
        Subscript*        head = sub;
        ExprNode*         base = nullptr;
        split_chain<Subscript, ExprNode*>(head, chain, base);

        // the object the chain applies to (`base` is it now)
        ExprNode* object = atom(base, depth);
        for (Subscript* node: chain) {
            emit(make_expr(located(
                builtin_call("setitem", operands({object, node->slice}, depth)), node)));
            object = builtin_call("getitem", operands({object, node->slice}, depth));
        }
        return;
    }

    case NodeKind::TupleExpr: {
        destructure(cast<TupleExpr>(target)->elts, lowered, depth, target);
        return;
    }

    case NodeKind::ListExpr: {
        destructure(cast<ListExpr>(target)->elts, lowered, depth, target);
        return;
    }

    default: break;
    }

    kwassert(false, "sema rejects the invalid assignment targets");
}

// a, *b, c = value
//
//  LY_0 = __builtin_unpack_ex(value, 1, 1)
//  a = getitem(LY_0, 0)
//  b = getitem(LY_0, 1)
//  c = getitem(LY_0, 2)
//
void ANF::destructure(Array<ExprNode*>& targets, ExprNode* lowered, int depth, ExprNode* where) {
    int size = int(targets.size());
    int star = -1;

    for (int i = 0; i < size; i++) {
        if (targets[i]->kind == NodeKind::Starred) {
            star = i;
        }
    }

    ExprNode* value = atomize(lowered);
    Call*     unpack;

    if (star < 0) {
        unpack = make_call("__builtin_unpack", {value, const_int(size)});
    } else {
        unpack = make_call("__builtin_unpack_ex", {value, const_int(star), const_int(size - star - 1)});
    }

    // the unpacking fails at the target (tracebacks)
    StringRef tuple = assign_temp_id(located(unpack, where));

    for (int i = 0; i < size; i++) {
        ExprNode* target = targets[i];
        if (Starred* starred = cast<Starred>(target)) {
            target = starred->value;
        }
        assign_to(target, builtin_call("getitem", {load(tuple), const_int(i)}), depth);
    }
}

static bool is_sequence_literal(ExprNode* expr) {
    return expr != nullptr && (expr->kind == NodeKind::TupleExpr || expr->kind == NodeKind::ListExpr);
}

static Array<ExprNode*>& sequence_elements(ExprNode* expr) {
    if (TupleExpr* tuple = cast<TupleExpr>(expr)) {
        return tuple->elts;
    }
    return cast<ListExpr>(expr)->elts;
}

static bool has_starred(Array<ExprNode*> const& elts) {
    for (ExprNode* elt: elts) {
        if (elt->kind == NodeKind::Starred) {
            return true;
        }
    }
    return false;
}

StmtRet ANF::assign(Assign_t* n, int depth) {
    // a = <simple>
    if (n->targets.size() == 1 && n->targets[0]->kind == NodeKind::Name) {
        Assign* assign       = make_assign(cast<Name>(n->targets[0])->id, simple(n->value, depth));
        assign->type_comment = n->type_comment;
        return assign;
    }

    // a, b = b, a
    //
    //  LY_0 = b
    //  LY_1 = a
    //  a = LY_0
    //  b = LY_1
    //
    if (n->targets.size() == 1 && is_sequence_literal(n->targets[0]) && is_sequence_literal(n->value)) {
        Array<ExprNode*>& targets = sequence_elements(n->targets[0]);
        Array<ExprNode*>& values  = sequence_elements(n->value);

        if (targets.size() == values.size() && !has_starred(targets) && !has_starred(values)) {
            Array<ExprNode*> ops = operands(values, depth);

            // every value must be read before the first store
            for (ExprNode*& op: ops) {
                Name* name = cast<Name>(op);
                if (name != nullptr && target_stores_to(n->targets[0], name->id)) {
                    op = stable(op);
                }
            }

            for (int i = 0; i < targets.size(); i++) {
                assign_to(targets[i], ops[i], depth);
            }
            return nullptr;
        }
    }

    // a = b = value
    // a.x, b[i] = value
    ExprNode* value = atom(n->value, depth);
    for (ExprNode* target: n->targets) {
        assign_to(target, dup(value), depth);
    }
    return nullptr;
}

// a += b
StmtRet ANF::augassign(AugAssign_t* n, int depth) {
    // keep the augmented assignment because of `__iadd__`
    auto augmented = [&](StringRef target, ExprNode* value) {
        AugAssign* aug = new_object<AugAssign>();
        aug->target    = store(target);
        aug->op        = n->op;
        aug->value     = value;
        return aug;
    };

    switch (n->target->kind) {
    case NodeKind::Name: {
        return augmented(cast<Name>(n->target)->id, atom(n->value, depth));
    }

    // a.x += v
    //
    //  LY_0 = getattr(a, "x")
    //  LY_0 += v
    //  setattr(a, "x", LY_0)
    //
    case NodeKind::Attribute: {
        Attribute* attr    = cast<Attribute>(n->target);
        ExprNode*  obj     = atom(attr->value, depth);
        Pin        mark    = pin();
        String     name    = mangle(attr->attr);
        StringRef  current = assign_temp_id(located(builtin_call("getattr", {dup(obj), const_str(name)}), attr));
        ExprNode*  value   = atom(n->value, depth);

        obj = protect(obj, mark);

        emit(augmented(current, value));
        emit(make_expr(located(builtin_call("setattr", {dup(obj), const_str(name), load(current)}), attr)));
        return nullptr;
    }

    // a[i] += v
    //
    //  LY_0 = getitem(a, i)
    //  LY_0 += v
    //  setitem(a, i, LY_0)
    //
    case NodeKind::Subscript: {
        Subscript*       sub = cast<Subscript>(n->target);
        Array<ExprNode*> ops = operands({sub->value, sub->slice}, depth);

        ExprNode* obj   = ops[0];
        ExprNode* index = ops[1];
        Pin       mark  = pin();

        StringRef current = assign_temp_id(located(builtin_call("getitem", {dup(obj), dup(index)}), sub));
        ExprNode* value   = atom(n->value, depth);

        obj   = protect(obj, mark);
        index = protect(index, mark);

        emit(augmented(current, value));
        emit(make_expr(located(builtin_call("setitem", {dup(obj), dup(index), load(current)}), sub)));
        return nullptr;
    }

    default: break;
    }

    kwassert(false, "sema rejects the invalid augmented assignment targets");
    return Super::augassign(n, depth);
}

// a: T = value
//
// a module or class body evaluates the annotation after the assignment (python), a function
// body does not. An annotation the compiler cannot evaluate as it is (see needs_lowering):
//
//  a = value
//  LY_0 = ...              (the lowered annotation)
//  a: LY_0                 (__annotations__['a'] = LY_0)
//
// self.x: T = value  =>  setattr(self, "x", value); T          (T: evaluated, not recorded)
// d[k]: T            =>  d; k; T                               (nothing is assigned; a function
//                                                               body evaluates d and k, not T)
StmtRet ANF::annassign(AnnAssign_t* n, int depth) {
    bool evaluated = scopes.empty() || scopes[scopes.size() - 1].kind == NodeKind::ClassDef;

    if (Name* name = cast<Name>(n->target)) {
        AnnAssign* assign = new_object<AnnAssign>();
        assign->target    = store(name->id);
        assign->simple    = n->simple;
        if (!evaluated || future_annotations || !needs_lowering(n->annotation)) {
            assign->annotation = raw_copy(n->annotation);
            if (n->value.has_value()) {
                assign->value = some<ExprNode*>(simple(n->value.value(), depth));
            }
            return assign;
        }
        if (n->value.has_value()) {
            emit(located(make_assign(name->id, simple(n->value.value(), depth)), n));
        }
        assign->annotation = atom(n->annotation, depth);
        if (Name* temp = cast<Name>(assign->annotation)) {
            temp->value_annotation = true;
        }
        return assign;
    }

    // self.x: T = value  =>  setattr(self, "x", value)
    if (n->value.has_value()) {
        assign_to(n->target, simple(n->value.value(), depth), depth);
    } else {
        // python evaluates the target's operands without a value (in a function body too): the
        // object, the index
        if (Attribute* attr = cast<Attribute>(n->target)) {
            emit(make_expr(simple(attr->value, depth)));
        } else if (Subscript* sub = cast<Subscript>(n->target)) {
            emit(make_expr(simple(sub->value, depth)));
            std::function<void(ExprNode*)> index = [&](ExprNode* slice) {
                if (lython::Slice* s = cast<lython::Slice>(slice)) {
                    for (Optional<ExprNode*> const& part: {s->lower, s->upper, s->step}) {
                        if (part.has_value()) {
                            emit(make_expr(simple(part.value(), depth)));
                        }
                    }
                } else if (TupleExpr* tuple = cast<TupleExpr>(slice)) {
                    for (ExprNode* elt: tuple->elts) {
                        index(elt);
                    }
                } else {
                    emit(make_expr(simple(slice, depth)));
                }
            };
            index(sub->slice);
        }
    }
    // the annotation is evaluated, not recorded (nothing with `from __future__ import annotations`)
    if (evaluated && !future_annotations) {
        emit(make_expr(located(simple(n->annotation, depth), n->annotation)));
    }
    return nullptr;
}

// del a, b.x, c[i]
//
//  del a
//  delattr(b, "x")
//  delitem(c, i)
//
void ANF::delete_target(ExprNode* target, int depth) {
    switch (target->kind) {
    case NodeKind::Name: {
        Name* name = new_object<Name>();
        name->id   = cast<Name>(target)->id;
        name->ctx  = ExprContext::Del;

        Delete* del = new_object<Delete>();
        del->targets.push_back(name);
        emit(del);
        return;
    }
    case NodeKind::Attribute: {
        Attribute* attr = cast<Attribute>(target);
        Array<Attribute*> chain;
        Attribute*        head = attr;
        ExprNode*         base = nullptr;
        split_chain<Attribute, ExprNode*>(head, chain, base);

        // del a.x.b.c  =>  delattr(getattr(getattr(a, "x"), "y"), "z"): the suffixes of the
        // chain are applied by a loop (split_chain), the object is evaluated once
        ExprNode* object = atom(base, depth);
        for (Attribute* node: chain) {
            emit(make_expr(located(
                builtin_call("delattr", {object, const_str(mangle(node->attr))}), node)));
            object = builtin_call("getattr", {object, const_str(mangle(node->attr))});
        }
        return;
    }
    case NodeKind::Subscript: {
        Subscript* sub = cast<Subscript>(target);
        Array<Subscript*> chain;
        Subscript*        head = sub;
        ExprNode*         base = nullptr;
        split_chain<Subscript, ExprNode*>(head, chain, base);

        // del a[i][j]: as above
        ExprNode* object = atom(base, depth);
        for (Subscript* node: chain) {
            emit(make_expr(located(
                builtin_call("delitem", operands({object, node->slice}, depth)), node)));
            object = builtin_call("getitem", operands({object, node->slice}, depth));
        }
        return;
    }
    case NodeKind::TupleExpr:
    case NodeKind::ListExpr: {
        for (ExprNode* elt: sequence_elements(target)) {
            delete_target(elt, depth);
        }
        return;
    }
    default: break;
    }

    kwassert(false, "sema rejects the invalid delete targets");
}

StmtRet ANF::deletestmt(Delete_t* n, int depth) {
    for (ExprNode* target: n->targets) {
        delete_target(target, depth);
    }
    return nullptr;
}

// =============================================================================
// Simple statements
// =============================================================================

StmtRet ANF::exprstmt(Expr_t* n, int depth) { return make_expr(simple(n->value, depth)); }

StmtRet ANF::returnstmt(Return_t* n, int depth) {
    Return* ret = new_object<Return>();
    if (n->value.has_value()) {
        ret->value = some<ExprNode*>(simple(n->value.value(), depth));
    }
    return ret;
}

StmtRet ANF::raise(Raise_t* n, int depth) {
    Raise* raise = new_object<Raise>();

    if (n->exc.has_value() && n->cause.has_value()) {
        Array<ExprNode*> ops = operands({n->exc.value(), n->cause.value()}, depth);
        raise->exc           = some<ExprNode*>(ops[0]);
        raise->cause         = some<ExprNode*>(ops[1]);
    } else if (n->exc.has_value()) {
        raise->exc = some<ExprNode*>(simple(n->exc.value(), depth));
    }

    return raise;
}

// assert test, msg
//
//  LY_0 = test
//  if not LY_0:
//      raise AssertionError(msg)
//
// `assert a == b` without a message keeps the operands of the comparison: the AssertionError
// then says what was compared (`assert 1 == 2`), the way pytest reports it. The operands are
// the atoms the test compares, so nothing is evaluated twice: `assert next(it) == 1` calls next
// once. A chained comparison, and every other shape, keeps the message of the assertion as it was.
//
StmtRet ANF::assertstmt(Assert_t* n, int depth) {
    Compare* comparison = n->msg.has_value() ? nullptr : cast<Compare>(n->test);
    if (comparison != nullptr && (comparison->ops.size() != 1 || comparison->comparators.size() != 1)) {
        comparison = nullptr;
    }

    // the operands of the message are the atoms the test compares: the two operands are lowered
    // first and a comparison of those atoms is lowered for the test. ANF::compare lowers its
    // operands through ANF::operand, and lowering a name twice makes two loads, so the atoms are
    // kept here: the test and the message read the same values, nothing is evaluated twice
    ExprNode* left  = nullptr;
    ExprNode* right = nullptr;
    ExprNode* test  = nullptr;
    if (comparison != nullptr) {
        Compare* atoms = new_object<Compare>();
        atoms->left    = atom(comparison->left, depth);
        atoms->ops     = {comparison->ops[0]};
        atoms->comparators.push_back(atom(comparison->comparators[0], depth));
        left  = atoms->left;
        right = atoms->comparators[0];
        test  = atom(atoms, depth);
    } else {
        test = atom(n->test, depth);
    }

    If* check = make_if(make_not(test));
    emit(check);

    with_body(check->body, [&]() {
        Array<ExprNode*> args;
        if (n->msg.has_value()) {
            args.push_back(atom(n->msg.value(), depth));
        } else if (left != nullptr) {
            args.push_back(left);
            args.push_back(const_str(String(operator_text(comparison->ops[0]))));
            args.push_back(right);
            emit(make_expr(located(builtin_call("assert_fail", args), n->test)));
            return;
        }

        // python reports the test as the location of the AssertionError
        Raise* raise = located<Raise>(new_object<Raise>(), n->test);
        raise->exc   = some<ExprNode*>(builtin_call("AssertionError", args));
        emit(raise);
    });

    return nullptr;
}

// The type parameters of `type X[T] = ...`, `def f[T]()`, `class C[T]` (PEP 695) live in an
// annotation scope: a function made for them, called once where the statement is.
//
//  def LY_0():                                     (named "<generic parameters of X>", it does
//      T = __builtin_typeparam("T")                 not show in the qualified names)
//      def LY_1():                                 (named "U", an annotation scope too)
//          return int
//      U = __builtin_typeparam("U", LY_1)          U: int (evaluated lazily)
//      V = __builtin_typeparam("V", LY_2, True)    V: (int, str) (constraints)
//      Ts = __builtin_typeparam("*Ts")
//      P = __builtin_typeparam("**P")
//      ...
//
// In a class body, the annotation scopes see the class namespace (FunctionDef::annotation_scope)
// `loads` receives a load of each parameter
FunctionDef* ANF::annotation_scope(Identifier name, Array<TypeParam> const& params, Array<ExprNode*>& loads) {
    FunctionDef* scope      = new_object<FunctionDef>();
    scope->name             = new_temp();
    scope->annotation_scope = true;
    display_names.push_back("<generic parameters of " + std::string(text(name).c_str()) + ">");
    scope->display_name = display_names.back().c_str();

    for (TypeParam const& param: params) {
        String prefix = param.kind == TypeParam::TypeVarTuple ? "*" : param.kind == TypeParam::ParamSpec ? "**" : "";

        Array<ExprNode*> args;
        args.push_back(const_str(prefix + String(param.name)));
        if (param.bound != nullptr) {
            FunctionDef* bound = lazy_scope(param.name, param.bound);
            scope->body.push_back(bound);
            args.push_back(load(bound->name));
            if (param.bound->kind == NodeKind::TupleExpr) {
                args.push_back(const_bool(true));
            }
        }
        scope->body.push_back(make_assign(param.name, make_call("__builtin_typeparam", args)));
        loads.push_back(load(param.name));
    }
    return scope;
}

// def LY_0(): return value   (named `name`): the lazily evaluated value of a type alias or bound
// of a type parameter, an annotation scope
FunctionDef* ANF::lazy_scope(Identifier name, ExprNode* value) {
    FunctionDef* def      = new_object<FunctionDef>();
    def->name             = new_temp();
    def->annotation_scope = true;
    display_names.push_back(std::string(text(name).c_str()));
    def->display_name = display_names.back().c_str();

    Return* ret = located<Return>(new_object<Return>(), value);
    ret->value  = value;
    def->body.push_back(ret);
    return def;
}

// type X = value
//
//  def LY_0():             (named "X", called by X.__value__)
//      return value
//  X = __builtin_typealias("X", LY_0)
//
// type X[T, *Ts] = value
//
//  def LY_0():             (the annotation scope, see annotation_scope)
//      T = __builtin_typeparam("T")
//      Ts = __builtin_typeparam("*Ts")
//      def LY_1():
//          return value
//      return __builtin_typealias("X", LY_1, T, Ts)
//  X = LY_0()
//
// in a class body, the functions see the class variables (annotation scopes)
StmtRet ANF::typealias(TypeAlias_t* n, int depth) {
    FunctionDef* def = lazy_scope(n->name, n->value);

    Array<ExprNode*> args;
    args.push_back(const_str(String(n->name)));
    args.push_back(load(def->name));

    if (n->type_params.empty()) {
        emit(exec(def, depth));
        return make_assign(n->name, make_call("__builtin_typealias", args));
    }

    Array<ExprNode*> params;
    FunctionDef*     scope = annotation_scope(n->name, n->type_params, params);
    scope->body.push_back(def);
    for (ExprNode* param: params) {
        args.push_back(param);
    }
    Return* alias = new_object<Return>();
    alias->value  = make_call("__builtin_typealias", args);
    scope->body.push_back(alias);
    emit(exec(scope, depth));

    return make_assign(n->name, make_call(String(scope->name), {}));
}

// def f[T](x: T = default) -> T: ...  (the decorators and defaults were evaluated before,
// in the enclosing scope, they are passed to the annotation scope)
//
//  def LY_1(LY_0):
//      T = __builtin_typeparam("T")
//      def f(x: T = LY_0) -> T:   (stored in LY_2, not in f: the body sees the f of the
//          ...                     enclosing scope)
//      LY_2.__type_params__ = (T,)
//      return LY_2
//  f = LY_1(default)
//
// class C[T](Base): ...
//
//  def LY_0():
//      T = __builtin_typeparam("T")
//      LY_1 = __builtin_generic(T)                 (typing.Generic[T])
//      class C(Base, LY_1):                        (stored in LY_2)
//          __type_params__ = (T,)
//          ...
//      return LY_2
//  C = LY_0()
//
// in a class body, the annotation scope sees the class variables: so do the bounds, the bases
// and the annotations
StmtRet ANF::generic_definition(StmtNode* n, int depth) {
    FunctionDef* fun = cast<FunctionDef>(n);
    ClassDef*    cls = cast<ClassDef>(n);

    Array<Decorator>& decorator_list = fun != nullptr ? fun->decorator_list : cls->decorator_list;
    Identifier        name           = fun != nullptr ? fun->name : cls->name;

    // decorators, then defaults, in the enclosing scope
    Array<ExprNode*> exprs;
    for (Decorator& deco: decorator_list) {
        exprs.push_back(deco.expr);
    }
    if (fun != nullptr) {
        for (ExprNode* expr: fun->args.defaults) {
            exprs.push_back(expr);
        }
        for (ExprNode* expr: fun->args.kw_defaults) {
            exprs.push_back(expr);
        }
    }
    Array<ExprNode*> ops = operands(exprs, depth);

    Array<ExprNode*> params;
    FunctionDef*     scope = annotation_scope(name, fun != nullptr ? fun->type_params : cls->type_params, params);
    StringRef        value = new_temp();

    auto params_tuple = [&]() {
        TupleExpr* tuple = new_object<TupleExpr>();
        tuple->ctx       = ExprContext::Load;
        for (ExprNode* param: params) {
            tuple->elts.push_back(load(cast<Name>(param)->id));
        }
        return tuple;
    };

    Array<ExprNode*> call_args;
    if (fun != nullptr) {
        // the definition without its type parameters and decorators, the defaults are
        // parameters of the annotation scope
        FunctionDef* def    = new_object<FunctionDef>();
        def->name           = fun->name;
        def->args           = fun->args;
        def->body           = fun->body;
        def->returns        = fun->returns;
        def->type_comment   = fun->type_comment;
        def->docstring      = fun->docstring;
        def->async          = fun->async;
        def->generator      = fun->generator;
        def->store_as       = value;
        def->args.defaults.clear();
        def->args.kw_defaults.clear();

        int k = int(decorator_list.size());
        auto default_param = [&](ExprNode* expr) -> ExprNode* {
            ExprNode* op = ops[k++];
            if (expr == nullptr) {
                return nullptr;  // keyword only argument without default
            }
            StringRef id = new_temp();
            Arg       arg;
            arg.arg = id;
            scope->args.args.push_back(arg);
            call_args.push_back(op);
            return load(id);
        };
        for (ExprNode* expr: fun->args.defaults) {
            def->args.defaults.push_back(default_param(expr));
        }
        for (ExprNode* expr: fun->args.kw_defaults) {
            def->args.kw_defaults.push_back(default_param(expr));
        }
        scope->body.push_back(def);

        // LY_2.__type_params__ = (T,)
        Attribute* attr = new_object<Attribute>();
        attr->value     = load(value);
        attr->attr      = StringRef("__type_params__");
        attr->ctx       = ExprContext::Store;
        Assign* assign  = new_object<Assign>();
        assign->targets.push_back(attr);
        assign->value = params_tuple();
        scope->body.push_back(assign);
    } else {
        StringRef generic = new_temp();
        scope->body.push_back(make_assign(generic, make_call("__builtin_generic", params)));

        ClassDef* def  = new_object<ClassDef>();
        def->name      = cls->name;
        def->bases     = cls->bases;
        def->keywords  = cls->keywords;
        def->docstring = cls->docstring;
        def->store_as  = value;
        def->bases.push_back(load(generic));

        // __type_params__ = (T,) starts the namespace (after __module__ and __qualname__)
        def->body.push_back(make_assign(StringRef("__type_params__"), params_tuple()));
        for (StmtNode* stmt: cls->body) {
            def->body.push_back(stmt);
        }
        scope->body.push_back(def);
    }

    Return* ret = new_object<Return>();
    ret->value  = load(value);
    scope->body.push_back(ret);
    emit(exec(scope, depth));

    // f = deco(LY_1(defaults)), the decorators are applied from the bottom
    StringRef result = assign_temp_id(make_call(String(scope->name), call_args));
    for (int i = int(decorator_list.size()) - 1; i >= 0; i--) {
        Call* call = located<Call>(new_object<Call>(), decorator_list[i].expr);
        call->func = ops[i];
        call->args.push_back(load(result));
        if (i == 0) {
            return make_assign(name, call);
        }
        result = assign_temp_id(call);
    }
    return make_assign(name, load(result));
}

// =============================================================================
// Control flow
// =============================================================================

// if a:           LY_0 = a < b
//     ...         if LY_0:
// elif b < c:         ...
//     ...    =>   else:
//                     LY_1 = b < c
//                     if LY_1:
//                         ...
//
// elif are kept when their test does not need any statements
void ANF::lower_if_chain(If_t* n, int i, int depth) {
    // i == 0 is the `if`, i > 0 are the `elif`
    ExprNode*         test = i == 0 ? n->test : n->tests[i - 1];
    Array<StmtNode*>& body = i == 0 ? n->body : n->bodies[i - 1];

    If* branch = make_if(atom(test, depth));
    emit(branch);
    lower_body(branch->body, body, depth);

    for (int k = i; k < n->tests.size(); k++) {
        Array<StmtNode*> pre;
        ExprNode*        elif_test = nullptr;

        with_body(pre, [&]() { elif_test = atom(n->tests[k], depth); });

        if (!pre.empty()) {
            // The test needs statements, they can only be executed
            // if the previous tests failed
            with_body(branch->orelse, [&]() {
                for (StmtNode* stmt: pre) {
                    emit(stmt);
                }

                If* nested = located(make_if(elif_test), n->tests[k]);
                emit(nested);
                lower_body(nested->body, n->bodies[k], depth);

                // the remaining chain goes inside the nested if
                branch = nested;
            });
            continue;
        }

        branch->tests.push_back(elif_test);
        branch->tests_comment.push_back(nullptr);
        branch->bodies.emplace_back();
        lower_body(branch->bodies.back(), n->bodies[k], depth);
    }

    lower_body(branch->orelse, n->orelse, depth);
}

StmtRet ANF::ifstmt(If_t* n, int depth) {
    lower_if_chain(n, 0, depth);
    return nullptr;
}

// while <test>:
//     body
// else:
//     orelse
//
//  LY_0 = False
//  while True:
//      LY_1 = <test>
//      if not LY_1:
//          LY_0 = True
//          break
//      body
//  if LY_0:
//      orelse
//
// If the test does not need any statement the loop is kept as is
StmtRet ANF::whilestmt(While_t* n, int depth) {
    Array<StmtNode*> pre;
    ExprNode*        test = nullptr;
    with_body(pre, [&]() { test = atom(n->test, depth); });

    if (pre.empty()) {
        While* loop = new_object<While>();
        loop->test  = test;
        lower_body(loop->body, n->body, depth);
        lower_body(loop->orelse, n->orelse, depth);
        return loop;
    }

    bool      has_else = !n->orelse.empty();
    StringRef done;

    if (has_else) {
        done = new_temp();
        emit_assign(done, const_bool(false));
    }

    While* loop = new_object<While>();
    loop->test  = const_bool(true);
    emit(loop);

    with_body(loop->body, [&]() {
        for (StmtNode* stmt: pre) {
            emit(stmt);
        }

        If* exit = located(make_if(make_not(test)), n->test);
        emit(exit);

        with_body(exit->body, [&]() {
            if (has_else) {
                emit_assign(done, const_bool(true));
            }
            emit(new_object<Break>());
        });

        lower_body_into_current(n->body, depth);
    });

    if (has_else) {
        If* orelse = make_if(load(done));
        emit(orelse);
        lower_body(orelse->body, n->orelse, depth);
    }

    return nullptr;
}

// for a.x, b in iter:      LY_0 = iter
//     body                 for LY_1 in LY_0:
//                              LY_2 = __builtin_unpack(LY_1, 2)
//                              ...
//                              body
StmtRet ANF::forstmt(For_t* n, int depth) {
    For* loop   = new_object<For>();
    loop->async = n->async;
    if (SetExpr* set = cast<SetExpr>(n->iter)) {
        set->iterated = true;
    }
    loop->iter         = atom(n->iter, depth);
    loop->type_comment = n->type_comment;
    loop->else_comment = n->else_comment;

    if (Name* name = cast<Name>(n->target)) {
        loop->target = store(name->id);
        lower_body(loop->body, n->body, depth);
    } else {
        StringRef var = new_temp();
        loop->target  = store(var);

        with_body(loop->body, [&]() {
            assign_to(n->target, load(var), depth);
            lower_body_into_current(n->body, depth);
        });
    }

    lower_body(loop->orelse, n->orelse, depth);
    return loop;
}

// with a as x, b as y:     LY_0 = a
//     body                 with LY_0 as x:
//                              LY_1 = b
//                              with LY_1 as y:
//                                  body
void ANF::lower_with(With_t* n, int i, int depth) {
    WithItem& item = n->items[i];

    WithItem lowered;
    lowered.context_expr = atom(item.context_expr, depth);
    static_cast<CommonAttributes&>(lowered) = static_cast<CommonAttributes const&>(item);

    ExprNode* bind = nullptr;
    StringRef var;

    if (item.optional_vars.has_value()) {
        ExprNode* target = item.optional_vars.value();

        if (Name* name = cast<Name>(target)) {
            lowered.optional_vars = some<ExprNode*>(store(name->id));
        } else {
            var                   = new_temp();
            bind                  = target;
            lowered.optional_vars = some<ExprNode*>(store(var));
        }
    }

    With* block         = new_object<With>();
    block->async        = n->async;
    block->type_comment = n->type_comment;
    block->items.push_back(lowered);
    emit(block);

    with_body(block->body, [&]() {
        if (bind != nullptr) {
            assign_to(bind, load(var), depth);
        }

        if (i + 1 < n->items.size()) {
            lower_with(n, i + 1, depth);
        } else {
            lower_body_into_current(n->body, depth);
        }
    });
}

StmtRet ANF::with(With_t* n, int depth) {
    if (n->items.empty()) {
        return Super::with(n, depth);
    }
    lower_with(n, 0, depth);
    return nullptr;
}

StmtRet ANF::trystmt(Try_t* n, int depth) {
    Try* block             = new_object<Try>();
    block->else_comment    = n->else_comment;
    block->finally_comment = n->finally_comment;
    block->is_star         = n->is_star;

    lower_body(block->body, n->body, depth);

    for (ExceptHandler& handler: n->handlers) {
        ExceptHandler lowered;
        lowered.name    = handler.name;
        lowered.comment = handler.comment;
        static_cast<CommonAttributes&>(lowered) = static_cast<CommonAttributes const&>(handler);

        // The exception type is only evaluated when an exception is raised
        // it cannot be hoisted, keep it as is
        if (handler.type.has_value()) {
            lowered.type = some<ExprNode*>(raw_copy(handler.type.value()));
        }

        lower_body(lowered.body, handler.body, depth);

        // except E as e: e is unbound when the handler ends, like python does
        //
        //  except E as e:          except E as e:
        //      body                    try:
        //                                  body
        //                              finally:
        //                                  e = None
        //                                  del e
        if (handler.name.has_value()) {
            StringRef name  = handler.name.value();
            Try*      guard = new_object<Try>();
            guard->body     = lowered.body;
            guard->finalbody.push_back(make_assign(name, const_none()));

            Delete* unbind = new_object<Delete>();
            unbind->targets.push_back(store(name));
            cast<Name>(unbind->targets[0])->ctx = ExprContext::Del;
            guard->finalbody.push_back(unbind);

            lowered.body.clear();
            lowered.body.push_back(guard);
        }
        block->handlers.push_back(lowered);
    }

    lower_body(block->orelse, n->orelse, depth);
    lower_body(block->finalbody, n->finalbody, depth);
    return block;
}

// =============================================================================
// Definitions
// =============================================================================

Arguments ANF::lower_arguments(Arguments&              args,
                               Array<ExprNode*> const& defaults,
                               Array<ExprNode*> const& kw_defaults) {
    // annotations are type level expressions, they are kept as is
    auto lower_arg = [&](Arg const& arg) {
        Arg lowered = arg;
        if (arg.annotation.has_value()) {
            lowered.annotation = some<ExprNode*>(raw_copy(arg.annotation.value()));
        }
        return lowered;
    };

    Arguments lowered;
    for (Arg const& arg: args.posonlyargs) {
        lowered.posonlyargs.push_back(lower_arg(arg));
    }
    for (Arg const& arg: args.args) {
        lowered.args.push_back(lower_arg(arg));
    }
    for (Arg const& arg: args.kwonlyargs) {
        lowered.kwonlyargs.push_back(lower_arg(arg));
    }
    if (args.vararg.has_value()) {
        lowered.vararg = lower_arg(args.vararg.value());
    }
    if (args.kwarg.has_value()) {
        lowered.kwarg = lower_arg(args.kwarg.value());
    }

    lowered.defaults    = defaults;
    lowered.kw_defaults = kw_defaults;
    return lowered;
}

// Decorators, defaults are evaluated in the enclosing scope, in that order
//
//  @deco(1 + 2)                LY_0 = 1 + 2
//  def fun(a=b + c):           LY_1 = deco(LY_0)
//      ...              =>     LY_2 = b + c
//                              @LY_1
//                              def fun(a=LY_2):
//                                  ...
StmtRet ANF::functiondef(FunctionDef_t* n, int depth) {
    if (!n->type_params.empty()) {
        return generic_definition(n, depth);
    }

    Array<ExprNode*> exprs;
    for (Decorator& deco: n->decorator_list) {
        exprs.push_back(deco.expr);
    }
    for (ExprNode* expr: n->args.defaults) {
        exprs.push_back(expr);
    }
    for (ExprNode* expr: n->args.kw_defaults) {
        exprs.push_back(expr);
    }

    // the annotations are evaluated after the defaults (when the function is defined): lowered
    // with them when one of them needs it (an annotation the compiler cannot evaluate as is)
    Optional<ExprNode*>         returns = n->returns;
    Array<Optional<ExprNode*>*> slots   = annotation_slots(n->args, returns);
    bool                        lower_annotations = false;
    for (Optional<ExprNode*>* slot: slots) {
        lower_annotations = lower_annotations || (slot->has_value() && needs_lowering(slot->value()));
    }
    lower_annotations = lower_annotations && !future_annotations;
    std::size_t first_annotation = exprs.size();
    if (lower_annotations) {
        for (Optional<ExprNode*>* slot: slots) {
            if (!slot->has_value()) {
                continue;
            }
            // def f(*args: *Ts): the annotation is `__builtin_unpack(Ts, 1)[0]`
            if (Starred* star = cast<Starred>(slot->value())) {
                Subscript* element = new_object<Subscript>();
                element->value     = located(make_call("__builtin_unpack", {star->value, const_int(1)}), star);
                element->slice     = const_int(0);
                element->ctx       = ExprContext::Load;
                exprs.push_back(element);
            } else {
                exprs.push_back(slot->value());
            }
        }
    }

    Array<ExprNode*> ops = operands(exprs, depth);

    int              k = 0;
    Array<Decorator> decorators;
    for (Decorator& deco: n->decorator_list) {
        // the decorator is called where it is written (tracebacks)
        decorators.emplace_back(located(ops[k++], deco.expr), deco.comment);
    }

    Array<ExprNode*> defaults;
    for (int i = 0; i < n->args.defaults.size(); i++) {
        defaults.push_back(ops[k++]);
    }

    Array<ExprNode*> kw_defaults;
    for (int i = 0; i < n->args.kw_defaults.size(); i++) {
        kw_defaults.push_back(ops[k++]);
    }

    bool      comprehension = pending_comprehension == n;
    StringRef super_temp    = comprehension ? pending_super_temp : StringRef();
    pending_comprehension   = nullptr;
    pending_super_temp      = StringRef();
    PopGuard _scope(scopes, LoweredScope{NodeKind::FunctionDef, comprehension, super_temp});

    FunctionDef_st def  = new_from(n, depth);
    def->name           = n->name;
    def->display_name   = n->display_name;
    def->async          = n->async;
    def->generator      = n->generator;
    def->type_comment   = n->type_comment;
    def->docstring      = n->docstring;
    def->decorator_list = decorators;
    def->args           = lower_arguments(n->args, defaults, kw_defaults);
    def->store_as       = n->store_as;
    def->annotation_scope = n->annotation_scope;

    if (n->returns.has_value()) {
        def->returns = some<ExprNode*>(raw_copy(n->returns.value()));
    }
    if (lower_annotations) {
        std::size_t                 i     = first_annotation;
        Array<Optional<ExprNode*>*> lowered = annotation_slots(def->args, def->returns);
        for (std::size_t j = 0; j < lowered.size(); j++) {
            if (!lowered[j]->has_value()) {
                continue;
            }
            ExprNode* op = ops[i++];
            if (Name* name = cast<Name>(op)) {
                name->value_annotation = needs_lowering(slots[j]->value());
            }
            *lowered[j] = some<ExprNode*>(op);
        }
    }

    lower_body(def->body, n->body, depth);
    return def;
}

StmtRet ANF::classdef(ClassDef_t* n, int depth) {
    if (!n->type_params.empty()) {
        return generic_definition(n, depth);
    }

    // the decorators, then the bases and the keywords (python's order of evaluation): any
    // expression (class C(A if x else B))
    Array<ExprNode*> exprs;
    for (Decorator& deco: n->decorator_list) {
        exprs.push_back(deco.expr);
    }
    for (ExprNode* base: n->bases) {
        exprs.push_back(base);
    }
    for (Keyword const& kw: n->keywords) {
        exprs.push_back(kw.value);
    }
    Array<ExprNode*> ops = operands(exprs, depth);

    PopGuard _scope(scopes, LoweredScope{NodeKind::ClassDef, false});

    ClassDef_st cls = new_from(n, depth);
    cls->name       = n->name;
    cls->docstring  = n->docstring;
    cls->store_as   = n->store_as;

    for (int i = 0; i < n->decorator_list.size(); i++) {
        cls->decorator_list.emplace_back(located(ops[i], n->decorator_list[i].expr),
                                         n->decorator_list[i].comment);
    }

    std::size_t next = n->decorator_list.size();
    for (ExprNode* base: n->bases) {
        cls->bases.push_back(located(ops[int(next++)], base));
    }
    for (Keyword const& kw: n->keywords) {
        Keyword lowered = kw;
        lowered.value   = located(ops[int(next++)], kw.value);
        cls->keywords.push_back(lowered);
    }

    // the body (and its methods) mangle the private names with this class name
    std::string saved = private_name;
    private_name      = std::string(text(n->name).c_str());
    lower_body(cls->body, n->body, depth);
    private_name = saved;
    return cls;
}

// =============================================================================
// Pattern matching
// =============================================================================
//
// match subject:
//     case [x, 1]:
//         body1
//     case _:
//         body2
//
//  LY_0 = subject
//  LY_1 = False                                    # a case matched
//  LY_2 = __builtin_is_sequence(LY_0)
//  if LY_2:
//      LY_3 = len(LY_0)
//      LY_4 = LY_3 == 2
//      if LY_4:
//          LY_5 = getitem(LY_0, 0)
//          x = LY_5
//          LY_6 = getitem(LY_0, 1)
//          LY_7 = LY_6 == 1
//          if LY_7:
//              LY_1 = True
//              body1
//  if not LY_1:
//      body2
//
// No loop is introduced so break/continue/return inside the case bodies
// keep their meaning.
//

static bool is_wildcard(Pattern* pattern) {
    MatchAs* as = cast<MatchAs>(pattern);
    return as != nullptr && !as->pattern.has_value() && !as->name.has_value();
}

void ANF::branch(ExprNode* test, Continuation const& on_true) {
    If* check = make_if(test);
    emit(check);
    with_body(check->body, on_true);
}

StmtRet ANF::match(Match_t* n, int depth) {
    // the subject is evaluated once
    ExprNode* subject = atom(n->subject, depth);
    if (subject->kind == NodeKind::Name && !is_temp(subject)) {
        subject = assign_temp(subject);
    }

    int       count     = int(n->cases.size());
    bool      need_flag = count > 1;
    StringRef matched;

    if (need_flag) {
        matched = new_temp();
        emit_assign(matched, const_bool(false));
    }

    for (int i = 0; i < count; i++) {
        MatchCase& case_ = n->cases[i];
        bool       last  = i + 1 == count;

        Continuation run_body = [&]() {
            if (need_flag && !last) {
                emit_assign(matched, const_bool(true));
            }
            lower_body_into_current(case_.body, depth);
        };

        Continuation on_match = [&]() {
            if (case_.guard.has_value()) {
                branch(atom(case_.guard.value(), depth), run_body);
            } else {
                run_body();
            }
        };

        if (i == 0) {
            compile_pattern(case_.pattern, subject, on_match, depth);
        } else {
            branch(make_not(load(matched)),
                   [&]() { compile_pattern(case_.pattern, subject, on_match, depth); });
        }
    }

    return nullptr;
}

void ANF::compile_pattern(Pattern* pattern, ExprNode* subject, Continuation const& on_match, int depth) {
    switch (pattern->kind) {

    // case _:
    // case x:
    // case <pattern> as x:
    case NodeKind::MatchAs: {
        MatchAs* pat = cast<MatchAs>(pattern);

        Continuation bind = [&]() {
            if (pat->name.has_value()) {
                emit_assign(pat->name.value(), dup(subject));
            }
            on_match();
        };

        if (pat->pattern.has_value()) {
            compile_pattern(pat->pattern.value(), subject, bind, depth);
        } else {
            bind();
        }
        return;
    }

    // case 1:  case mod.Const:
    case NodeKind::MatchValue: {
        MatchValue* pat   = cast<MatchValue>(pattern);
        ExprNode*   value = atom(pat->value, depth);
        branch(assign_temp(make_compare(dup(subject), CmpOperator::Eq, value)), on_match);
        return;
    }

    // case None:
    case NodeKind::MatchSingleton: {
        MatchSingleton* pat = cast<MatchSingleton>(pattern);
        branch(assign_temp(make_compare(dup(subject), CmpOperator::Is, make_const(pat->value))), on_match);
        return;
    }

    case NodeKind::MatchSequence: {
        compile_sequence(cast<MatchSequence>(pattern), subject, on_match, depth);
        return;
    }

    case NodeKind::MatchMapping: {
        compile_mapping(cast<MatchMapping>(pattern), subject, on_match, depth);
        return;
    }

    case NodeKind::MatchClass: {
        compile_class(cast<MatchClass>(pattern), subject, on_match, depth);
        return;
    }

    case NodeKind::MatchOr: {
        compile_or(cast<MatchOr>(pattern), subject, on_match, depth);
        return;
    }

    default: break;
    }

    kwerror(outlog(), "Unsupported pattern {}", str(pattern->kind));
}

// case [a, *rest, b]:
//
//  LY_0 = __builtin_is_sequence(subject)
//  if LY_0:
//      LY_1 = len(subject)
//      LY_2 = LY_1 >= 2
//      if LY_2:
//          a = getitem(subject, 0)
//          rest = list(getitem(subject, slice(1, LY_1 - 1, None)))
//          b = getitem(subject, -1)
//
void ANF::compile_sequence(MatchSequence* pat, ExprNode* subject, Continuation const& on_match, int depth) {
    int size = int(pat->patterns.size());
    int star = -1;

    for (int i = 0; i < size; i++) {
        if (pat->patterns[i]->kind == NodeKind::MatchStar) {
            star = i;
        }
    }

    StringRef length;

    std::function<void(int)> items = [&](int i) {
        if (i == size) {
            return on_match();
        }

        Pattern*     item = pat->patterns[i];
        Continuation next = [&, i]() { items(i + 1); };

        if (i == star) {
            MatchStar* starred = cast<MatchStar>(item);
            if (!starred->name.has_value()) {
                return next();
            }

            int       after = size - star - 1;
            ExprNode* stop  = const_none();

            if (after > 0) {
                BinOp* sub = new_object<BinOp>();
                sub->op    = BinaryOperator::Sub;
                sub->left  = load(length);
                sub->right = const_int(after);
                stop       = assign_temp(sub);
            }

            ExprNode* range = assign_temp(builtin_call("slice", {const_int(star), stop, const_none()}));
            ExprNode* part  = assign_temp(builtin_call("getitem", {dup(subject), range}));
            emit_assign(starred->name.value(), builtin_call("list", {part}));
            return next();
        }

        // nothing to check, nothing to bind
        if (is_wildcard(item)) {
            return next();
        }

        // elements after the star are indexed from the end
        int       index   = (star >= 0 && i > star) ? i - size : i;
        ExprNode* element = assign_temp(builtin_call("getitem", {dup(subject), const_int(index)}));
        compile_pattern(item, element, next, depth);
    };

    branch(assign_temp(make_call("__builtin_is_sequence", {dup(subject)})), [&]() {
        length = assign_temp_id(builtin_call("len", {dup(subject)}));

        ExprNode* check = star < 0 ? make_compare(load(length), CmpOperator::Eq, const_int(size))
                                   : make_compare(load(length), CmpOperator::GtE, const_int(size - 1));

        branch(assign_temp(check), [&]() { items(0); });
    });
}

// case {"a": x, **rest}:
//
//  LY_0 = __builtin_is_mapping(subject)
//  if LY_0:
//      LY_1 = "a" in subject
//      if LY_1:
//          x = getitem(subject, "a")
//          rest = __builtin_mapping_rest(subject, ("a",))
//
void ANF::compile_mapping(MatchMapping* pat, ExprNode* subject, Continuation const& on_match, int depth) {
    int              size = int(pat->keys.size());
    Array<ExprNode*> keys;

    std::function<void(int)> items = [&](int i) {
        if (i == size) {
            if (pat->rest.has_value()) {
                TupleExpr* matched = new_object<TupleExpr>();
                matched->ctx       = ExprContext::Load;
                for (ExprNode* key: keys) {
                    matched->elts.push_back(dup(key));
                }
                emit_assign(pat->rest.value(), make_call("__builtin_mapping_rest", {dup(subject), matched}));
            }
            return on_match();
        }

        ExprNode* key = keys[i];

        branch(assign_temp(make_compare(dup(key), CmpOperator::In, dup(subject))), [&, i, key]() {
            ExprNode* value = assign_temp(builtin_call("getitem", {dup(subject), dup(key)}));
            compile_pattern(pat->patterns[i], value, [&, i]() { items(i + 1); }, depth);
        });
    };

    // like CPython: is a mapping, has enough items, then the keys are evaluated and looked up
    Continuation lookups = [&]() {
        // every key is evaluated before the lookups
        bool computed = false;
        for (int i = 0; i < size; i++) {
            ExprNode* key = pat->keys[i];
            if (UnaryOp* unary = cast<UnaryOp>(key)) {
                key = unary->operand;
            }
            computed = computed || key->kind != NodeKind::Constant;
            keys.push_back(stable(atom(pat->keys[i], depth)));
        }

        // duplicate literal keys are a SyntaxError (parser), the others are checked here
        if (computed && size > 1) {
            TupleExpr* all = new_object<TupleExpr>();
            all->ctx       = ExprContext::Load;
            for (ExprNode* key: keys) {
                all->elts.push_back(dup(key));
            }
            emit(make_expr(make_call("__builtin_check_keys", {all})));
        }
        items(0);
    };

    branch(assign_temp(make_call("__builtin_is_mapping", {dup(subject)})), [&]() {
        if (size == 0) {
            return lookups();
        }
        ExprNode* length = assign_temp(builtin_call("len", {dup(subject)}));
        branch(assign_temp(make_compare(length, CmpOperator::GtE, const_int(size))), lookups);
    });
}

// builtin types matching the subject itself for a single positional pattern
// `case int(x)` binds x to the subject
static bool is_self_matching(ExprNode* cls) {
    Name* name = cast<Name>(cls);
    if (name == nullptr) {
        return false;
    }

    static const char* types[] = {
        "bool", "bytearray", "bytes", "dict", "float", "frozenset", "int", "list", "set", "str", "tuple",
    };

    String id = text(name->id);
    for (const char* type: types) {
        if (id == type) {
            return true;
        }
    }
    return false;
}

// case Point(a, y=b):
//
//  LY_0 = isinstance(subject, Point)
//  if LY_0:
//      LY_1 = getattr(Point, "__match_args__")
//      LY_2 = getitem(LY_1, 0)
//      LY_3 = hasattr(subject, LY_2)
//      if LY_3:
//          a = getattr(subject, LY_2)
//          LY_4 = hasattr(subject, "y")
//          if LY_4:
//              b = getattr(subject, "y")
//
void ANF::compile_class(MatchClass* pat, ExprNode* subject, Continuation const& on_match, int depth) {
    bool self_match = is_self_matching(pat->cls) && pat->patterns.size() == 1;

    // cls is only used before the sub patterns are compiled
    ExprNode* cls = atom(pat->cls, depth);

    int       npos = int(pat->patterns.size());
    int       nkw  = int(pat->kwd_patterns.size());
    StringRef match_args;

    std::function<void(int)> keywords = [&](int i) {
        if (i == nkw) {
            return on_match();
        }

        String name = text(pat->kwd_attrs[i]);
        branch(assign_temp(builtin_call("hasattr", {dup(subject), const_str(name)})), [&, i, name]() {
            ExprNode* value = assign_temp(builtin_call("getattr", {dup(subject), const_str(name)}));
            compile_pattern(pat->kwd_patterns[i], value, [&, i]() { keywords(i + 1); }, depth);
        });
    };

    std::function<void(int)> positional = [&](int i) {
        if (i == npos) {
            return keywords(0);
        }

        if (self_match) {
            return compile_pattern(pat->patterns[0], subject, [&]() { keywords(0); }, depth);
        }

        ExprNode* attr = assign_temp(builtin_call("getitem", {load(match_args), const_int(i)}));
        branch(assign_temp(builtin_call("hasattr", {dup(subject), attr})), [&, i, attr]() {
            ExprNode* value = assign_temp(builtin_call("getattr", {dup(subject), dup(attr)}));
            compile_pattern(pat->patterns[i], value, [&, i]() { positional(i + 1); }, depth);
        });
    };

    branch(assign_temp(builtin_call("isinstance", {dup(subject), dup(cls)})), [&]() {
        // raises TypeError when the class accepts less positional sub-patterns
        if (npos > 0 && !self_match) {
            match_args = assign_temp_id(make_call("__builtin_match_args", {dup(cls), const_int(npos)}));
        }
        positional(0);
    });
}

// case 1 | 2:
//
//  LY_0 = False
//  LY_1 = subject == 1
//  if LY_1:
//      LY_0 = True
//  if not LY_0:
//      LY_2 = subject == 2
//      if LY_2:
//          LY_0 = True
//  if LY_0:
//      ...
//
void ANF::compile_or(MatchOr* pat, ExprNode* subject, Continuation const& on_match, int depth) {
    StringRef matched = new_temp();
    emit_assign(matched, const_bool(false));

    Continuation mark = [&]() { emit_assign(matched, const_bool(true)); };

    for (int i = 0; i < pat->patterns.size(); i++) {
        Pattern* alternative = pat->patterns[i];

        if (i == 0) {
            compile_pattern(alternative, subject, mark, depth);
        } else {
            branch(make_not(load(matched)), [&]() { compile_pattern(alternative, subject, mark, depth); });
        }
    }

    branch(load(matched), on_match);
}

}  // namespace lython
