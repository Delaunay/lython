#include "rvm/compiler.h"
#include "rvm/vm.h"

#include "lowering/anf.h"
#include "lexer/literals.h"

#include <algorithm>
#include <cstring>

namespace lython {
namespace rvm {

static std::string ident(StringRef ref) {
    StringView view = ref;
    return std::string(view.data(), view.size());
}

static bool is_temp(std::string const& name) {
    return name.rfind(ANormalForm::temp_prefix, 0) == 0;
}

// Names deleted by a statement list (nested functions and classes excluded),
// a loop or a try body can unbind a variable that was bound before it
static void deleted_names(Array<StmtNode*> const& body, std::set<std::string>& out);

static void deleted_names(StmtNode* node, std::set<std::string>& out) {
    switch (node->kind) {
    case NodeKind::Delete:
        for (ExprNode* target: cast<Delete>(node)->targets) {
            if (Name* name = cast<Name>(target)) {
                out.insert(ident(name->id));
            }
        }
        return;
    case NodeKind::If: {
        If* n = cast<If>(node);
        deleted_names(n->body, out);
        for (auto& b: n->bodies) {
            deleted_names(b, out);
        }
        deleted_names(n->orelse, out);
        return;
    }
    case NodeKind::While:
        deleted_names(cast<While>(node)->body, out);
        deleted_names(cast<While>(node)->orelse, out);
        return;
    case NodeKind::For:
        deleted_names(cast<For>(node)->body, out);
        deleted_names(cast<For>(node)->orelse, out);
        return;
    case NodeKind::With: deleted_names(cast<With>(node)->body, out); return;
    case NodeKind::Try: {
        Try* n = cast<Try>(node);
        deleted_names(n->body, out);
        deleted_names(n->orelse, out);
        for (ExceptHandler& handler: n->handlers) {
            deleted_names(handler.body, out);
        }
        deleted_names(n->finalbody, out);
        return;
    }
    default: return;
    }
}

static void deleted_names(Array<StmtNode*> const& body, std::set<std::string>& out) {
    for (StmtNode* stmt: body) {
        deleted_names(stmt, out);
    }
}

// =============================================================================
// Scope analysis
// =============================================================================
//
// Collect the names a scope assigns, declares global/nonlocal, the names its
// nested functions need from it, and the live ranges of the temporaries.
//
// Positions follow the order in which the compiler emits the code.
//
struct ScopeAnalysis {
    bool is_class = false;

    std::vector<std::string> order;  // assigned names, first seen order
    std::set<std::string>    assigned;
    std::set<std::string>    globals;
    std::set<std::string>    nonlocals;
    std::set<std::string>    refs;
    std::set<std::string>    child_free;
    bool                     generator = false;

    struct Occurrence {
        int  first         = -1;
        int  last          = -1;
        bool first_is_load = false;
    };
    std::map<std::string, Occurrence> temps;
    std::vector<std::pair<int, int>>  loops;
    int                               pos = 0;

    void occurrence(std::string const& name, bool is_load) {
        if (!is_temp(name)) {
            return;
        }
        Occurrence& occ = temps[name];
        if (occ.first < 0) {
            occ.first         = pos;
            occ.first_is_load = is_load;
        }
        occ.last = pos;
        pos += 1;
    }

    void load(std::string const& name) {
        refs.insert(name);
        occurrence(name, true);
    }

    void store(std::string const& name) {
        refs.insert(name);
        if (assigned.insert(name).second) {
            order.push_back(name);
        }
        occurrence(name, false);
    }

    void body(Array<StmtNode*> const& stmts) {
        for (StmtNode* stmt: stmts) {
            this->stmt(stmt);
        }
    }

    void target(ExprNode* node) {
        if (node == nullptr) {
            return;
        }
        switch (node->kind) {
        case NodeKind::Name: store(ident(cast<Name>(node)->id)); return;
        case NodeKind::Attribute: expr(cast<Attribute>(node)->value); return;
        case NodeKind::Subscript:
            expr(cast<Subscript>(node)->value);
            expr(cast<Subscript>(node)->slice);
            return;
        case NodeKind::Starred: target(cast<Starred>(node)->value); return;
        case NodeKind::TupleExpr:
            for (ExprNode* elt: cast<TupleExpr>(node)->elts) {
                target(elt);
            }
            return;
        case NodeKind::ListExpr:
            for (ExprNode* elt: cast<ListExpr>(node)->elts) {
                target(elt);
            }
            return;
        default: expr(node);
        }
    }

    void expr(ExprNode* node) {
        if (node == nullptr) {
            return;
        }
        switch (node->kind) {
        case NodeKind::Name: load(ident(cast<Name>(node)->id)); return;
        case NodeKind::BinOp:
            expr(cast<BinOp>(node)->left);
            expr(cast<BinOp>(node)->right);
            return;
        case NodeKind::UnaryOp: expr(cast<UnaryOp>(node)->operand); return;
        case NodeKind::BoolOp:
            for (ExprNode* v: cast<BoolOp>(node)->values) {
                expr(v);
            }
            return;
        case NodeKind::Compare: {
            Compare* cmp = cast<Compare>(node);
            expr(cmp->left);
            for (ExprNode* v: cmp->comparators) {
                expr(v);
            }
            return;
        }
        case NodeKind::Call: {
            Call* call = cast<Call>(node);
            expr(call->func);
            for (ExprNode* v: call->args) {
                expr(v);
            }
            for (ExprNode* v: call->varargs) {
                expr(v);
            }
            for (Keyword& kw: call->keywords) {
                expr(kw.value);
            }
            return;
        }
        case NodeKind::Attribute: expr(cast<Attribute>(node)->value); return;
        case NodeKind::Subscript:
            expr(cast<Subscript>(node)->value);
            expr(cast<Subscript>(node)->slice);
            return;
        case NodeKind::Starred: expr(cast<Starred>(node)->value); return;
        case NodeKind::ListExpr:
            for (ExprNode* v: cast<ListExpr>(node)->elts) {
                expr(v);
            }
            return;
        case NodeKind::TupleExpr:
            for (ExprNode* v: cast<TupleExpr>(node)->elts) {
                expr(v);
            }
            return;
        case NodeKind::SetExpr:
            for (ExprNode* v: cast<SetExpr>(node)->elts) {
                expr(v);
            }
            return;
        case NodeKind::DictExpr: {
            DictExpr* dict = cast<DictExpr>(node);
            for (std::size_t i = 0; i < dict->values.size(); i++) {
                if (i < dict->keys.size()) {
                    expr(dict->keys[i]);
                }
                expr(dict->values[i]);
            }
            return;
        }
        case NodeKind::Yield:
            generator = true;
            if (cast<Yield>(node)->value.has_value()) {
                expr(cast<Yield>(node)->value.value());
            }
            return;
        case NodeKind::YieldFrom:
            generator = true;
            expr(cast<YieldFrom>(node)->value);
            return;
        case NodeKind::Await:
            generator = true;
            expr(cast<Await>(node)->value);
            return;
        case NodeKind::JoinedStr:
            for (ExprNode* v: cast<JoinedStr>(node)->values) {
                expr(v);
            }
            return;
        case NodeKind::FormattedValue: {
            FormattedValue* fmt = cast<FormattedValue>(node);
            expr(fmt->value);
            if (fmt->format_spec != nullptr) {
                expr(fmt->format_spec);
            }
            return;
        }
        case NodeKind::Slice: {
            lython::Slice* s = cast<lython::Slice>(node);
            if (s->lower.has_value()) {
                expr(s->lower.value());
            }
            if (s->upper.has_value()) {
                expr(s->upper.value());
            }
            if (s->step.has_value()) {
                expr(s->step.value());
            }
            return;
        }
        case NodeKind::IfExp: {
            IfExp* e = cast<IfExp>(node);
            expr(e->test);
            expr(e->body);
            expr(e->orelse);
            return;
        }
        case NodeKind::NamedExpr:
            expr(cast<NamedExpr>(node)->value);
            target(cast<NamedExpr>(node)->target);
            return;
        default: return;
        }
    }

    void stmt(StmtNode* node) {
        switch (node->kind) {
        case NodeKind::Assign: {
            Assign* n = cast<Assign>(node);
            expr(n->value);
            for (ExprNode* t: n->targets) {
                target(t);
            }
            return;
        }
        case NodeKind::AugAssign: {
            AugAssign* n = cast<AugAssign>(node);
            expr(n->value);
            if (Name* name = cast<Name>(n->target)) {
                std::string id = ident(name->id);
                refs.insert(id);
                if (assigned.insert(id).second) {
                    order.push_back(id);
                }
                occurrence(id, true);
            } else {
                target(n->target);
            }
            return;
        }
        case NodeKind::AnnAssign: {
            AnnAssign* n = cast<AnnAssign>(node);
            if (n->value.has_value()) {
                expr(n->value.value());
                target(n->target);
            } else if (Name* name = cast<Name>(n->target)) {
                // `x: int` makes x local without assigning it
                std::string id = ident(name->id);
                if (assigned.insert(id).second) {
                    order.push_back(id);
                }
            }
            return;
        }
        case NodeKind::Delete:
            for (ExprNode* t: cast<Delete>(node)->targets) {
                target(t);
            }
            return;
        case NodeKind::Expr: expr(cast<Expr>(node)->value); return;
        case NodeKind::Return:
            if (cast<Return>(node)->value.has_value()) {
                expr(cast<Return>(node)->value.value());
            }
            return;
        case NodeKind::Raise: {
            Raise* n = cast<Raise>(node);
            if (n->exc.has_value()) {
                expr(n->exc.value());
            }
            if (n->cause.has_value()) {
                expr(n->cause.value());
            }
            return;
        }
        case NodeKind::If: {
            If* n = cast<If>(node);
            expr(n->test);
            body(n->body);
            for (std::size_t i = 0; i < n->tests.size(); i++) {
                expr(n->tests[i]);
                body(n->bodies[i]);
            }
            body(n->orelse);
            return;
        }
        case NodeKind::While: {
            While* n     = cast<While>(node);
            int    start = pos;
            expr(n->test);
            body(n->body);
            loops.emplace_back(start, pos);
            pos += 1;
            body(n->orelse);
            return;
        }
        case NodeKind::For: {
            For* n = cast<For>(node);
            expr(n->iter);
            int start = pos;
            target(n->target);
            body(n->body);
            loops.emplace_back(start, pos);
            pos += 1;
            body(n->orelse);
            return;
        }
        case NodeKind::With: {
            With* n = cast<With>(node);
            for (WithItem& item: n->items) {
                expr(item.context_expr);
                if (item.optional_vars.has_value()) {
                    target(item.optional_vars.value());
                }
            }
            body(n->body);
            return;
        }
        case NodeKind::Try: {
            Try* n = cast<Try>(node);
            body(n->body);
            body(n->orelse);
            for (ExceptHandler& handler: n->handlers) {
                if (handler.type.has_value()) {
                    expr(handler.type.value());
                }
                if (handler.name.has_value()) {
                    store(ident(handler.name.value()));
                }
                body(handler.body);
            }
            body(n->finalbody);
            return;
        }
        case NodeKind::Global:
            for (Identifier const& name: cast<Global>(node)->names) {
                globals.insert(ident(name));
            }
            return;
        case NodeKind::Nonlocal:
            for (Identifier const& name: cast<Nonlocal>(node)->names) {
                nonlocals.insert(ident(name));
            }
            return;
        case NodeKind::Import:
            for (Alias& alias: cast<Import>(node)->names) {
                if (alias.asname.has_value()) {
                    store(ident(alias.asname.value()));
                } else {
                    std::string name = ident(alias.name);
                    store(name.substr(0, name.find('.')));
                }
            }
            return;
        case NodeKind::ImportFrom:
            for (Alias& alias: cast<ImportFrom>(node)->names) {
                store(ident(alias.asname.has_value() ? alias.asname.value() : alias.name));
            }
            return;
        case NodeKind::FunctionDef: {
            FunctionDef* n = cast<FunctionDef>(node);
            for (Decorator& deco: n->decorator_list) {
                expr(deco.expr);
            }
            for (ExprNode* v: n->args.defaults) {
                expr(v);
            }
            for (ExprNode* v: n->args.kw_defaults) {
                expr(v);
            }
            for (std::string const& name: free_of_function(n)) {
                child_free.insert(name);
            }
            store(ident(n->name));
            return;
        }
        case NodeKind::ClassDef: {
            ClassDef* n = cast<ClassDef>(node);
            for (Decorator& deco: n->decorator_list) {
                expr(deco.expr);
            }
            for (ExprNode* base: n->bases) {
                expr(base);
            }
            for (std::string const& name: free_of_class(n)) {
                child_free.insert(name);
            }
            store(ident(n->name));
            return;
        }
        case NodeKind::Inline: body(cast<Inline>(node)->body); return;
        default: return;
        }
    }

    static std::vector<std::string> params_of(Arguments const& args) {
        std::vector<std::string> params;
        for (Arg const& arg: args.posonlyargs) {
            params.push_back(ident(arg.arg));
        }
        for (Arg const& arg: args.args) {
            params.push_back(ident(arg.arg));
        }
        for (Arg const& arg: args.kwonlyargs) {
            params.push_back(ident(arg.arg));
        }
        if (args.vararg.has_value()) {
            params.push_back(ident(args.vararg.value().arg));
        }
        if (args.kwarg.has_value()) {
            params.push_back(ident(args.kwarg.value().arg));
        }
        return params;
    }

    // names a function needs from its enclosing scopes
    static std::set<std::string> free_of_function(FunctionDef* def) {
        ScopeAnalysis scope;
        scope.body(def->body);

        std::set<std::string> locals;
        for (std::string const& p: params_of(def->args)) {
            locals.insert(p);
        }
        for (std::string const& name: scope.assigned) {
            locals.insert(name);
        }

        std::set<std::string> free;
        auto                  add = [&](std::string const& name) {
            if (locals.count(name) && !scope.globals.count(name) && !scope.nonlocals.count(name)) {
                return;
            }
            if (scope.globals.count(name)) {
                return;
            }
            free.insert(name);
        };
        for (std::string const& name: scope.refs) {
            add(name);
        }
        for (std::string const& name: scope.child_free) {
            add(name);
        }
        for (std::string const& name: scope.nonlocals) {
            free.insert(name);
        }
        return free;
    }

    static std::set<std::string> free_of_class(ClassDef* def) {
        ScopeAnalysis scope;
        scope.is_class = true;
        scope.body(def->body);

        std::set<std::string> free;
        for (std::string const& name: scope.refs) {
            if (!scope.assigned.count(name) && !scope.globals.count(name)) {
                free.insert(name);
            }
        }
        // the class scope is transparent for its methods
        for (std::string const& name: scope.child_free) {
            free.insert(name);
        }
        for (std::string const& name: scope.nonlocals) {
            free.insert(name);
        }
        return free;
    }
};

// Assign registers to temporaries, reusing the registers of dead temporaries
//
// A temporary is live from its first to its last occurrence; when this range
// crosses a loop boundary (or starts with a load inside a loop, i.e. the value
// comes from the previous iteration) it is extended to cover the whole loop.
static std::map<std::string, int> color_temporaries(ScopeAnalysis const& scope,
                                                    std::set<std::string> const& excluded,
                                                    int                          first_register,
                                                    int&                         used) {
    struct Interval {
        std::string name;
        int         start;
        int         end;
    };

    std::vector<Interval> intervals;
    for (auto const& item: scope.temps) {
        if (excluded.count(item.first)) {
            continue;
        }
        Interval interval{item.first, item.second.first, item.second.last};

        bool changed = true;
        while (changed) {
            changed = false;
            for (auto const& loop: scope.loops) {
                int ls = loop.first;
                int le = loop.second;

                bool overlaps     = interval.start <= le && interval.end >= ls;
                bool inside       = interval.start >= ls && interval.end <= le;
                bool loop_carried = inside && item.second.first_is_load;

                if ((overlaps && !inside) || loop_carried) {
                    int start = std::min(interval.start, ls);
                    int end   = std::max(interval.end, le);
                    if (start != interval.start || end != interval.end) {
                        interval.start = start;
                        interval.end   = end;
                        changed        = true;
                    }
                }
            }
        }
        intervals.push_back(interval);
    }

    std::sort(intervals.begin(), intervals.end(), [](Interval const& a, Interval const& b) {
        return a.start < b.start;
    });

    std::map<std::string, int>      assignment;
    std::vector<std::pair<int, int>> active;  // (end, register)
    std::vector<int>                 free_regs;
    used = 0;

    for (Interval const& interval: intervals) {
        // expire
        for (auto it = active.begin(); it != active.end();) {
            if (it->first < interval.start) {
                free_regs.push_back(it->second);
                it = active.erase(it);
            } else {
                ++it;
            }
        }

        int reg;
        if (!free_regs.empty()) {
            auto smallest = std::min_element(free_regs.begin(), free_regs.end());
            reg           = *smallest;
            free_regs.erase(smallest);
        } else {
            reg = first_register + used;
            used += 1;
        }
        assignment[interval.name] = reg;
        active.emplace_back(interval.end, reg);
    }
    return assignment;
}

// =============================================================================
// Compiler
// =============================================================================

Compiler::Compiler(VM& vm, std::string source): vm(vm), source(std::move(source)) {}

Compiler::~Compiler() {}

void Compiler::fail(std::string const& message) {
    CompileError err;
    err.message = message;
    err.line    = fs != nullptr ? fs->line : -1;
    throw err;
}

Proto* Compiler::compile_module(lython::Module* mod) {
    NoGC guard(vm);

    try {
        ScopeAnalysis scope;
        scope.body(mod->body);
        for (std::string const& name: scope.assigned) {
            module_names.insert(name);
        }

        FuncState state;
        Proto*    proto   = open_function(state, ScopeKind::Module, "<module>", scope);
        proto->is_module = true;
        allocate_variables(scope, {});

        compile_body(mod->body);
        emit_ABC(OpCode::RETURN, 0, 0, 0);

        close_function(state);
        return proto;
    } catch (CompileError& err) {
        error = err.message;
        if (err.line > 0) {
            error += " (line " + std::to_string(err.line) + ")";
        }
        fs = nullptr;
        return nullptr;
    }
}

Proto* Compiler::open_function(FuncState& state, ScopeKind kind, std::string const& name, ScopeAnalysis& scope) {
    Proto* proto  = vm.alloc<Proto>();
    proto->name   = name;
    proto->source = source;

    // keep the prototype alive while it is being compiled
    vm.pins.push_back(TValue::object(proto));

    state.parent    = fs;
    state.proto     = proto;
    state.kind      = kind;
    state.globals   = scope.globals;
    state.nonlocals = scope.nonlocals;
    if (fs != nullptr) {
        state.line = fs->line;
    }
    fs = &state;
    return proto;
}

void Compiler::close_function(FuncState& state) {
    Proto* proto = state.proto;
    proto->lines.resize(proto->code.size(), -1);
    if (proto->maxstack > MAX_REGISTERS) {
        fail("function '" + proto->name + "' needs too many registers (" + std::to_string(proto->maxstack) + ")");
    }
    vm.pins.pop_back();
    fs = state.parent;
}

// Reserve the registers of the parameters, the named locals and the temporaries
void Compiler::allocate_variables(ScopeAnalysis& scope, std::vector<std::string> const& params) {
    Proto* proto = fs->proto;
    int    next  = 0;

    auto reserve = [&](std::string const& name) {
        if (fs->locals.count(name)) {
            return;
        }
        fs->locals[name] = next;
        if (int(proto->regnames.size()) <= next) {
            proto->regnames.resize(std::size_t(next) + 1);
        }
        proto->regnames[std::size_t(next)] = name;
        next += 1;
    };

    for (std::string const& p: params) {
        reserve(p);
        // the call binds every parameter (or raises)
        fs->bound.insert(fs->locals[p]);
    }

    // named variables
    std::set<std::string> captured;
    for (std::string const& name: scope.order) {
        if (fs->globals.count(name) || fs->nonlocals.count(name)) {
            continue;
        }
        if (scope.child_free.count(name)) {
            captured.insert(name);
        }

        bool temp = is_temp(name);
        if (fs->kind == ScopeKind::Function && !temp) {
            reserve(name);
        }
        // module & class scopes keep named variables in dictionaries
        if (fs->kind == ScopeKind::Class && !temp) {
            fs->assigned.insert(name);
        }
        // captured temporaries need a dedicated register
        if (temp && captured.count(name)) {
            reserve(name);
        }
    }

    // temporaries
    std::set<std::string> excluded = captured;
    for (std::string const& p: params) {
        excluded.insert(p);
    }
    int  used   = 0;
    auto colors = color_temporaries(scope, excluded, next, used);
    for (auto const& item: colors) {
        if (!scope.assigned.count(item.first) || fs->globals.count(item.first)) {
            continue;
        }
        fs->locals[item.first] = item.second;
    }
    next += used;

    if (int(proto->regnames.size()) < next) {
        proto->regnames.resize(std::size_t(next));
    }

    fs->nfixed      = next;
    fs->freereg     = next;
    proto->maxstack = std::max(next, 1);
}

// -----------------------------------------------------------------------------
// Emission
// -----------------------------------------------------------------------------

int Compiler::emit(Instruction i) {
    Proto* proto = fs->proto;
    proto->code.push_back(i);
    proto->lines.push_back(fs->line);
    return int(proto->code.size()) - 1;
}

int Compiler::emit_ABC(OpCode op, int a, int b, int c) {
    if (a > MAXARG_A || b > MAXARG_B || c > MAXARG_C || a < 0 || b < 0 || c < 0) {
        fail(std::string("instruction operand out of range in ") + opcode_name(op));
    }
    return emit(make_ABC(op, a, b, c));
}

int Compiler::emit_ABx(OpCode op, int a, int bx) {
    if (a > MAXARG_A || bx > MAXARG_Bx || a < 0 || bx < 0) {
        fail(std::string("instruction operand out of range in ") + opcode_name(op));
    }
    return emit(make_ABx(op, a, bx));
}

int Compiler::emit_jump(OpCode op, int a) { return emit(make_AsBx(op, a, 0)); }

int Compiler::here() const { return int(fs->proto->code.size()); }

void Compiler::patch(int jump, int target) {
    int offset = target - (jump + 1);
    if (offset > MAXARG_sBx || offset < -MAXARG_sBx) {
        fail("jump too long");
    }
    Instruction& i = fs->proto->code[std::size_t(jump)];
    i              = set_sBx(i, offset);
}

void Compiler::patch_here(int jump) { patch(jump, here()); }

int Compiler::alloc_reg(int n) {
    int reg = fs->freereg;
    fs->freereg += n;
    if (fs->freereg > MAX_REGISTERS) {
        fail("expression too complex (out of registers)");
    }
    fs->proto->maxstack = std::max(fs->proto->maxstack, fs->freereg);
    return reg;
}

void Compiler::free_to(int reg) { fs->freereg = std::max(reg, fs->nfixed); }

// -----------------------------------------------------------------------------
// Constants
// -----------------------------------------------------------------------------

int Compiler::constant(TValue value) {
    Proto* proto = fs->proto;
    proto->k.push_back(value);
    return int(proto->k.size()) - 1;
}

int Compiler::constant_str(std::string const& value) {
    auto it = fs->kstrings.find(value);
    if (it != fs->kstrings.end()) {
        return it->second;
    }
    int idx                = constant(vm.str(value));
    fs->kstrings[value]    = idx;
    return idx;
}

int Compiler::constant_int(int64_t value) {
    auto it = fs->kints.find(value);
    if (it != fs->kints.end()) {
        return it->second;
    }
    int idx          = constant(TValue::integer(value));
    fs->kints[value] = idx;
    return idx;
}

int Compiler::constant_float(double value) {
    uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    auto it = fs->kfloats.find(bits);
    if (it != fs->kfloats.end()) {
        return it->second;
    }
    int idx           = constant(TValue::number(value));
    fs->kfloats[bits] = idx;
    return idx;
}

// -----------------------------------------------------------------------------
// Variables
// -----------------------------------------------------------------------------

int Compiler::upvalue_index(FuncState* state, std::string const& name) {
    Proto* proto = state->proto;
    for (std::size_t i = 0; i < proto->upvals.size(); i++) {
        if (proto->upvals[i].name == name) {
            return int(i);
        }
    }

    FuncState* parent = state->parent;
    if (parent == nullptr) {
        return -1;
    }

    UpvalDesc desc;
    desc.name = name;

    // the class scope is not visible from its methods, only forwarded
    bool parent_binds = parent->kind != ScopeKind::Class || is_temp(name);
    auto local        = parent->locals.find(name);

    if (parent_binds && local != parent->locals.end() && !parent->globals.count(name)) {
        desc.instack = true;
        desc.index   = uint8_t(local->second);
    } else {
        if (parent->kind == ScopeKind::Module || parent->globals.count(name)) {
            return -1;
        }
        int index = upvalue_index(parent, name);
        if (index < 0) {
            return -1;
        }
        desc.instack = false;
        desc.index   = uint8_t(index);
    }

    if (proto->upvals.size() >= 255) {
        fail("too many upvalues in '" + proto->name + "'");
    }
    proto->upvals.push_back(desc);
    return int(proto->upvals.size()) - 1;
}

Compiler::Var Compiler::resolve(std::string const& name) {
    Var var;
    var.name = name;

    if (fs->globals.count(name)) {
        var.kind = VarKind::Global;
        return var;
    }

    auto local = fs->locals.find(name);
    if (local != fs->locals.end()) {
        var.kind  = VarKind::Local;
        var.index = local->second;
        return var;
    }

    switch (fs->kind) {
    case ScopeKind::Module: var.kind = VarKind::Global; return var;

    case ScopeKind::Class:
        if (fs->assigned.count(name)) {
            var.kind = VarKind::Name;
            return var;
        }
        break;

    case ScopeKind::Function: break;
    }

    int index = upvalue_index(fs, name);
    if (index >= 0) {
        var.kind  = VarKind::Upval;
        var.index = index;
        return var;
    }

    if (fs->nonlocals.count(name)) {
        fail("no binding for nonlocal '" + name + "' found");
    }
    var.kind = fs->kind == ScopeKind::Class ? VarKind::Name : VarKind::Global;
    return var;
}

void Compiler::load_name(std::string const& name, int target) {
    Var var = resolve(name);
    switch (var.kind) {
    case VarKind::Local:
        check_bound(var);
        if (var.index != target) {
            emit_ABC(OpCode::MOVE, target, var.index, 0);
        }
        return;
    case VarKind::Upval: emit_ABC(OpCode::GETUPVAL, target, var.index, 0); return;
    case VarKind::Global: emit_ABx(OpCode::GETGLOBAL, target, constant_str(name)); return;
    case VarKind::Name: emit_ABx(OpCode::GETNAME, target, constant_str(name)); return;
    }
}

void Compiler::store_name(std::string const& name, int src) {
    Var var = resolve(name);
    // class bodies store their named variables in the namespace
    if (fs->kind == ScopeKind::Class && var.kind != VarKind::Local && var.kind != VarKind::Global &&
        !fs->nonlocals.count(name)) {
        var.kind = VarKind::Name;
    }

    switch (var.kind) {
    case VarKind::Local:
        if (var.index != src) {
            emit_ABC(OpCode::MOVE, var.index, src, 0);
        }
        mark_bound(var);
        return;
    case VarKind::Upval: emit_ABC(OpCode::SETUPVAL, src, var.index, 0); return;
    case VarKind::Global: emit_ABx(OpCode::SETGLOBAL, src, constant_str(name)); return;
    case VarKind::Name: emit_ABx(OpCode::SETNAME, src, constant_str(name)); return;
    }
}

void Compiler::check_bound(Var const& var) {
    if (var.kind != VarKind::Local || is_temp(var.name) || fs->bound.count(var.index)) {
        return;
    }
    emit_ABC(OpCode::CHECKBOUND, var.index, 0, 0);
    // the check raised if it was not bound
    fs->bound.insert(var.index);
}

void Compiler::mark_bound(Var const& var) {
    if (var.kind == VarKind::Local) {
        fs->bound.insert(var.index);
    }
}

// builtins the compiler turns into instructions
bool Compiler::is_intrinsic(std::string const& name) {
    if (module_names.count(name)) {
        return false;
    }
    Var var = resolve(name);
    return var.kind == VarKind::Global || (var.kind == VarKind::Name && !fs->assigned.count(name));
}

// -----------------------------------------------------------------------------
// Statements
// -----------------------------------------------------------------------------

void Compiler::compile_body(Array<StmtNode*>& body) {
    for (StmtNode* stmt: body) {
        compile_stmt(stmt);
    }
}

void Compiler::store_target(ExprNode* target, int src) {
    switch (target->kind) {
    case NodeKind::Name: store_name(ident(cast<Name>(target)->id), src); return;
    case NodeKind::Attribute: {
        Attribute* attr = cast<Attribute>(target);
        int        save = fs->freereg;
        int        obj  = operand(attr->value);
        int        k    = constant_str(ident(attr->attr));
        if (k <= MAXARG_B) {
            emit_ABC(OpCode::SETATTR, obj, k, src);
        } else {
            int name = alloc_reg();
            emit_ABx(OpCode::LOADK, name, k);
            emit_ABC(OpCode::SETATTRR, obj, name, src);
        }
        free_to(save);
        return;
    }
    case NodeKind::Subscript: {
        Subscript* sub  = cast<Subscript>(target);
        int        save = fs->freereg;
        int        obj  = operand(sub->value);
        int        key  = operand(sub->slice);
        emit_ABC(OpCode::SETITEM, obj, key, src);
        free_to(save);
        return;
    }
    default: fail("unsupported assignment target, the code should be lowered first");
    }
}

void Compiler::compile_stmt(StmtNode* stmt) {
    if (stmt->lineno > 0) {
        fs->line = stmt->lineno;
    }
    int save = fs->freereg;

    switch (stmt->kind) {
    case NodeKind::Assign: {
        Assign* n = cast<Assign>(stmt);
        if (n->targets.size() == 1 && n->targets[0]->kind == NodeKind::Name) {
            Var var = resolve(ident(cast<Name>(n->targets[0])->id));
            if (var.kind == VarKind::Local) {
                compile_expr(n->value, var.index);
                mark_bound(var);
                break;
            }
        }
        int value = operand(n->value);
        for (ExprNode* target: n->targets) {
            store_target(target, value);
        }
        break;
    }

    case NodeKind::AugAssign: {
        AugAssign* n  = cast<AugAssign>(stmt);
        OpCode     op = OpCode::ADD;
        switch (n->op) {
        case BinaryOperator::Add: op = OpCode::ADD; break;
        case BinaryOperator::Sub: op = OpCode::SUB; break;
        case BinaryOperator::Mult: op = OpCode::MUL; break;
        case BinaryOperator::MatMult: op = OpCode::MATMUL; break;
        case BinaryOperator::Div: op = OpCode::DIV; break;
        case BinaryOperator::Mod: op = OpCode::MOD; break;
        case BinaryOperator::Pow: op = OpCode::POW; break;
        case BinaryOperator::LShift: op = OpCode::SHL; break;
        case BinaryOperator::RShift: op = OpCode::SHR; break;
        case BinaryOperator::BitOr: op = OpCode::BOR; break;
        case BinaryOperator::BitXor: op = OpCode::BXOR; break;
        case BinaryOperator::BitAnd: op = OpCode::BAND; break;
        case BinaryOperator::FloorDiv: op = OpCode::IDIV; break;
        default: fail("unsupported augmented operator");
        }

        Name* name = cast<Name>(n->target);
        if (name == nullptr) {
            fail("augmented assignment target should be lowered to a name");
        }
        std::string id    = ident(name->id);
        int         value = operand(n->value);
        Var         var   = resolve(id);
        if (var.kind == VarKind::Local) {
            check_bound(var);
            emit_ABC(OpCode::AUG, var.index, value, int(op));
        } else {
            int current = alloc_reg();
            load_name(id, current);
            emit_ABC(OpCode::AUG, current, value, int(op));
            store_name(id, current);
        }
        break;
    }

    case NodeKind::AnnAssign: {
        AnnAssign* n = cast<AnnAssign>(stmt);
        if (!n->value.has_value()) {
            break;
        }
        if (Name* name = cast<Name>(n->target)) {
            Var var = resolve(ident(name->id));
            if (var.kind == VarKind::Local) {
                compile_expr(n->value.value(), var.index);
                mark_bound(var);
                break;
            }
        }
        int value = operand(n->value.value());
        store_target(n->target, value);
        break;
    }

    case NodeKind::Expr: {
        ExprNode* value = cast<Expr>(stmt)->value;
        if (value == nullptr || value->kind == NodeKind::Comment || value->kind == NodeKind::Constant) {
            break;
        }
        if (Call* call = cast<Call>(value)) {
            compile_call(call, alloc_reg(), true);
            break;
        }
        compile_expr(value, alloc_reg());
        break;
    }

    case NodeKind::Delete:
        for (ExprNode* target: cast<Delete>(stmt)->targets) {
            switch (target->kind) {
            case NodeKind::Name: {
                std::string id  = ident(cast<Name>(target)->id);
                Var         var = resolve(id);
                switch (var.kind) {
                case VarKind::Local:
                    check_bound(var);
                    emit_ABC(OpCode::LOADUNDEF, var.index, 0, 0);
                    fs->bound.erase(var.index);
                    break;
                case VarKind::Global: emit_ABx(OpCode::DELGLOBAL, 0, constant_str(id)); break;
                case VarKind::Name: emit_ABx(OpCode::DELNAME, 0, constant_str(id)); break;
                case VarKind::Upval: {
                    int r = alloc_reg();
                    emit_ABC(OpCode::LOADUNDEF, r, 0, 0);
                    emit_ABC(OpCode::SETUPVAL, r, var.index, 0);
                    break;
                }
                }
                break;
            }
            case NodeKind::Attribute: {
                Attribute* attr = cast<Attribute>(target);
                int        obj  = operand(attr->value);
                int        name = alloc_reg();
                emit_ABx(OpCode::LOADK, name, constant_str(ident(attr->attr)));
                emit_ABC(OpCode::DELATTR, obj, name, 0);
                break;
            }
            case NodeKind::Subscript: {
                Subscript* sub = cast<Subscript>(target);
                int        obj = operand(sub->value);
                int        key = operand(sub->slice);
                emit_ABC(OpCode::DELITEM, obj, key, 0);
                break;
            }
            default: fail("unsupported delete target");
            }
            free_to(save);
        }
        break;

    case NodeKind::Return: {
        Return* n = cast<Return>(stmt);
        compile_return(stmt, n->value.has_value() ? n->value.value() : nullptr);
        break;
    }

    case NodeKind::Raise: {
        Raise* n = cast<Raise>(stmt);
        if (!n->exc.has_value()) {
            // re-raise the exception being handled
            for (int i = int(fs->blocks.size()) - 1; i >= 0; i--) {
                if (fs->blocks[std::size_t(i)].kind == Block::Handler) {
                    emit_ABC(OpCode::RERAISE, fs->blocks[std::size_t(i)].exc_reg, 0, 0);
                    goto done;
                }
            }
            {
                int exc = alloc_reg();
                int msg = alloc_reg();
                emit_ABx(OpCode::GETGLOBAL, exc, constant_str("RuntimeError"));
                emit_ABx(OpCode::LOADK, msg, constant_str("No active exception to reraise"));
                emit_ABC(OpCode::CALL, exc, 1, 0);
                emit_ABC(OpCode::RAISE, exc, 0, 0);
            }
            break;
        }

        int exc = operand(n->exc.value());
        if (n->cause.has_value()) {
            int cause = operand(n->cause.value());
            emit_ABC(OpCode::RAISE, exc, 1, cause);
        } else {
            emit_ABC(OpCode::RAISE, exc, 0, 0);
        }
        break;
    }

    case NodeKind::If: compile_if(cast<If>(stmt)); break;
    case NodeKind::While: compile_while(cast<While>(stmt)); break;
    case NodeKind::For: compile_for(cast<For>(stmt)); break;
    case NodeKind::Try: compile_try(cast<Try>(stmt)); break;
    case NodeKind::With: {
        // __exit__ can swallow an exception raised anywhere in the body
        With* n = cast<With>(stmt);
        unbind_deleted(n->body);
        std::set<int> before = fs->bound;
        compile_with(n, 0);
        fs->bound = before;
        break;
    }
    case NodeKind::Break: compile_jump_out(true); break;
    case NodeKind::Continue: compile_jump_out(false); break;
    case NodeKind::FunctionDef: compile_function(cast<FunctionDef>(stmt)); break;
    case NodeKind::ClassDef: compile_class(cast<ClassDef>(stmt)); break;

    case NodeKind::Import:
        for (Alias& alias: cast<Import>(stmt)->names) {
            std::string name = ident(alias.name);
            int         r    = alloc_reg();
            emit_ABx(OpCode::IMPORT, r, constant_str(name));
            if (alias.asname.has_value()) {
                store_name(ident(alias.asname.value()), r);
            } else {
                std::string top = name.substr(0, name.find('.'));
                if (top != name) {
                    emit_ABx(OpCode::IMPORT, r, constant_str(top));
                }
                store_name(top, r);
            }
            free_to(save);
        }
        break;

    case NodeKind::ImportFrom: {
        ImportFrom* n = cast<ImportFrom>(stmt);
        if (n->level.has_value() && n->level.value() > 0) {
            fail("relative imports are not supported");
        }
        std::string module = n->module.has_value() ? ident(n->module.value()) : "";
        int         mod    = alloc_reg();
        emit_ABx(OpCode::IMPORT, mod, constant_str(module));
        for (Alias& alias: n->names) {
            std::string name = ident(alias.name);
            if (name == "*") {
                fail("'from module import *' is not supported");
            }
            int value = alloc_reg();
            int k     = constant_str(name);
            if (k <= MAXARG_C) {
                emit_ABC(OpCode::GETATTR, value, mod, k);
            } else {
                emit_ABx(OpCode::LOADK, value, k);
                emit_ABC(OpCode::GETATTRR, value, mod, value);
            }
            store_name(ident(alias.asname.has_value() ? alias.asname.value() : alias.name), value);
            free_to(value);
        }
        break;
    }

    case NodeKind::Inline: compile_body(cast<Inline>(stmt)->body); break;

    case NodeKind::Pass:
    case NodeKind::Global:
    case NodeKind::Nonlocal: break;

    case NodeKind::Assert:
    case NodeKind::Match:
        fail(std::string("'") + str(stmt->kind).c_str() + "' should be lowered before compilation");

    default: fail(std::string("unsupported statement '") + str(stmt->kind).c_str() + "'");
    }

done:
    free_to(save);
}

int Compiler::compile_test_jump(ExprNode* test, bool jump_if) {
    int save = fs->freereg;

    // if not x
    if (UnaryOp* unary = cast<UnaryOp>(test)) {
        if (unary->op == UnaryOperator::Not) {
            int jump = compile_test_jump(unary->operand, !jump_if);
            free_to(save);
            return jump;
        }
    }

    int reg = operand(test);
    emit_ABC(OpCode::TEST, reg, 0, jump_if ? 1 : 0);
    int jump = emit_jump();
    free_to(save);
    return jump;
}

// a local is bound after a branch only if it is bound at the end of every branch
static std::set<int> intersect(std::set<int> const& a, std::set<int> const& b) {
    std::set<int> out;
    for (int r: a) {
        if (b.count(r)) {
            out.insert(r);
        }
    }
    return out;
}

void Compiler::compile_if(If* n) {
    std::vector<int> exits;

    int next = compile_test_jump(n->test, false);

    std::set<int> fallthrough = fs->bound;  // state when the test is false
    compile_body(n->body);
    std::set<int> joined = fs->bound;

    for (std::size_t k = 0; k < n->tests.size(); k++) {
        exits.push_back(emit_jump());
        patch_here(next);
        fs->bound = fallthrough;
        next      = compile_test_jump(n->tests[k], false);

        fallthrough = fs->bound;
        compile_body(n->bodies[k]);
        joined = intersect(joined, fs->bound);
    }

    fs->bound = fallthrough;
    if (!n->orelse.empty()) {
        exits.push_back(emit_jump());
        patch_here(next);
        compile_body(n->orelse);
    } else {
        patch_here(next);
    }
    fs->bound = intersect(joined, fs->bound);

    for (int jump: exits) {
        patch_here(jump);
    }
}

static bool is_true_constant(ExprNode* expr) {
    Constant* cst = cast<Constant>(expr);
    return cst != nullptr && cst->value.is_type<bool>() && cst->value.as<bool>();
}

// Locals deleted inside a loop are not bound at the start of an iteration
void Compiler::unbind_deleted(Array<StmtNode*> const& body) {
    std::set<std::string> names;
    deleted_names(body, names);
    for (std::string const& name: names) {
        auto local = fs->locals.find(name);
        if (local != fs->locals.end()) {
            fs->bound.erase(local->second);
        }
    }
}

void Compiler::compile_while(While* n) {
    unbind_deleted(n->body);
    unbind_deleted(n->orelse);

    int start = here();
    int exit  = -1;
    if (!is_true_constant(n->test)) {
        exit = compile_test_jump(n->test, false);
    }
    // state when the loop exits (the body may run zero times)
    std::set<int> exit_state = fs->bound;

    Block loop;
    loop.kind            = Block::Loop;
    loop.continue_target = start;
    fs->blocks.push_back(loop);

    compile_body(n->body);
    patch(emit_jump(), start);

    std::vector<int> breaks = fs->blocks.back().breaks;
    fs->blocks.pop_back();

    if (exit >= 0) {
        patch_here(exit);
    }
    fs->bound = exit_state;
    compile_body(n->orelse);
    // breaks skip the else clause
    fs->bound = exit_state;
    for (int jump: breaks) {
        patch_here(jump);
    }
}

void Compiler::compile_for(For* n) {
    int save     = fs->freereg;
    int iterable = operand(n->iter);

    unbind_deleted(n->body);
    unbind_deleted(n->orelse);
    std::set<int> exit_state = fs->bound;
    int it       = alloc_reg();
    emit_ABC(OpCode::GETITER, it, iterable, 0);

    // the loop variable is written by FORITER directly when it lives in a register
    int  value  = -1;
    bool direct = false;
    if (Name* name = cast<Name>(n->target)) {
        Var var = resolve(ident(name->id));
        if (var.kind == VarKind::Local) {
            value  = var.index;
            direct = true;
        }
    }
    if (!direct) {
        value = alloc_reg();
    }

    int start = here();
    emit_ABC(OpCode::FORITER, it, value, 0);
    int exit = emit_jump();

    if (!direct) {
        store_target(n->target, value);
    } else {
        fs->bound.insert(value);
    }

    Block loop;
    loop.kind            = Block::Loop;
    loop.continue_target = start;
    fs->blocks.push_back(loop);

    compile_body(n->body);
    patch(emit_jump(), start);

    std::vector<int> breaks = fs->blocks.back().breaks;
    fs->blocks.pop_back();

    patch_here(exit);
    fs->bound = exit_state;
    compile_body(n->orelse);
    // breaks skip the else clause
    fs->bound = exit_state;
    for (int jump: breaks) {
        patch_here(jump);
    }
    free_to(save);
}

void Compiler::unwind_blocks(int level) {
    for (int i = int(fs->blocks.size()) - 1; i >= level; i--) {
        Block block = fs->blocks[std::size_t(i)];
        switch (block.kind) {
        case Block::Loop:
        case Block::Handler: break;
        case Block::Except: emit_ABC(OpCode::POPEXCEPT, 0, 0, 0); break;
        case Block::Finally: {
            emit_ABC(OpCode::POPEXCEPT, 0, 0, 0);
            // the finally body runs outside of the blocks it protects
            std::vector<Block> saved = fs->blocks;
            fs->blocks.resize(std::size_t(i));
            compile_body(*block.finalbody);
            fs->blocks = saved;
            break;
        }
        case Block::With: {
            emit_ABC(OpCode::POPEXCEPT, 0, 0, 0);
            int w = alloc_reg(4);
            emit_ABC(OpCode::MOVE, w, block.exit_reg, 0);
            emit_ABC(OpCode::LOADNONE, w + 1, 2, 0);
            emit_ABC(OpCode::CALL, w, 3, 0);
            free_to(w);
            break;
        }
        }
    }
}

void Compiler::compile_jump_out(bool is_break) {
    int loop = -1;
    for (int i = int(fs->blocks.size()) - 1; i >= 0; i--) {
        if (fs->blocks[std::size_t(i)].kind == Block::Loop) {
            loop = i;
            break;
        }
    }
    if (loop < 0) {
        fail(is_break ? "'break' outside loop" : "'continue' not properly in loop");
    }

    unwind_blocks(loop + 1);

    if (is_break) {
        fs->blocks[std::size_t(loop)].breaks.push_back(emit_jump());
    } else {
        patch(emit_jump(), fs->blocks[std::size_t(loop)].continue_target);
    }
}

void Compiler::compile_return(StmtNode* n, ExprNode* value) {
    if (fs->kind != ScopeKind::Function) {
        fail("'return' outside function");
    }

    bool has_cleanup = false;
    for (Block const& block: fs->blocks) {
        if (block.kind != Block::Loop && block.kind != Block::Handler) {
            has_cleanup = true;
        }
    }

    if (value == nullptr) {
        unwind_blocks(0);
        emit_ABC(OpCode::RETURN, 0, 0, 0);
        return;
    }

    int reg = -1;
    if (has_cleanup) {
        // the value must survive the cleanup code
        reg = alloc_reg();
        compile_expr(value, reg);
        unwind_blocks(0);
    } else {
        reg = operand(value);
    }
    emit_ABC(OpCode::RETURN, reg, 1, 0);
}

void Compiler::compile_try(Try* n) {
    // an exception can interrupt the body anywhere: the handlers, the finally clause
    // and the code after the try only rely on what was bound before it
    unbind_deleted(n->body);
    unbind_deleted(n->orelse);
    for (ExceptHandler& handler: n->handlers) {
        unbind_deleted(handler.body);
    }
    unbind_deleted(n->finalbody);
    std::set<int> before = fs->bound;

    int  save        = fs->freereg;
    bool has_final   = !n->finalbody.empty();
    bool has_handler = !n->handlers.empty();

    int fin_exc   = -1;
    int fin_setup = -1;
    if (has_final) {
        fin_exc   = alloc_reg();
        fin_setup = emit_jump(OpCode::SETUPEXCEPT, fin_exc);

        Block block;
        block.kind      = Block::Finally;
        block.finalbody = &n->finalbody;
        fs->blocks.push_back(block);
    }

    if (has_handler) {
        int exc   = alloc_reg();
        int setup = emit_jump(OpCode::SETUPEXCEPT, exc);

        Block block;
        block.kind = Block::Except;
        fs->blocks.push_back(block);
        compile_body(n->body);
        fs->blocks.pop_back();

        emit_ABC(OpCode::POPEXCEPT, 0, 0, 0);
        compile_body(n->orelse);

        std::vector<int> exits;
        exits.push_back(emit_jump());

        // handlers, R[exc] holds the exception
        patch_here(setup);
        for (ExceptHandler& handler: n->handlers) {
            if (handler.lineno > 0) {
                fs->line = handler.lineno;
            }
            fs->bound = before;

            int next = -1;
            if (handler.type.has_value()) {
                int hsave = fs->freereg;
                int type  = operand(handler.type.value());
                int match = alloc_reg();
                emit_ABC(OpCode::EXCMATCH, match, exc, type);
                emit_ABC(OpCode::TEST, match, 0, 0);
                next = emit_jump();
                free_to(hsave);
            }

            if (handler.name.has_value()) {
                store_name(ident(handler.name.value()), exc);
            }

            Block hblock;
            hblock.kind    = Block::Handler;
            hblock.exc_reg = exc;
            fs->blocks.push_back(hblock);
            compile_body(handler.body);
            fs->blocks.pop_back();

            exits.push_back(emit_jump());
            if (next >= 0) {
                patch_here(next);
            }
        }

        // no handler matched
        emit_ABC(OpCode::RERAISE, exc, 0, 0);
        for (int jump: exits) {
            patch_here(jump);
        }
    } else {
        compile_body(n->body);
        compile_body(n->orelse);
    }

    if (has_final) {
        fs->blocks.pop_back();

        // normal exit
        fs->bound = before;
        emit_ABC(OpCode::POPEXCEPT, 0, 0, 0);
        compile_body(n->finalbody);
        int end = emit_jump();

        // exceptional exit
        fs->bound = before;
        patch_here(fin_setup);
        compile_body(n->finalbody);
        emit_ABC(OpCode::RERAISE, fin_exc, 0, 0);
        patch_here(end);
    }

    fs->bound = before;
    free_to(save);
}

//  with mgr as var:            exit = mgr.__exit__
//      body                    var = mgr.__enter__()
//                              try:
//                                  body
//                              except BaseException as e:
//                                  if not exit(e.__class__, e, None):
//                                      raise
//                              else:
//                                  exit(None, None, None)
void Compiler::compile_with(With* n, int item_index) {
    if (n->async) {
        fail("'async with' is not supported");
    }

    int       save = fs->freereg;
    WithItem& item = n->items[std::size_t(item_index)];

    int mgr    = operand(item.context_expr);
    int exitfn = alloc_reg();
    emit_ABC(OpCode::GETATTR, exitfn, mgr, constant_str("__exit__"));

    int enter = alloc_reg();
    emit_ABC(OpCode::GETATTR, enter, mgr, constant_str("__enter__"));
    emit_ABC(OpCode::CALL, enter, 0, 0);
    if (item.optional_vars.has_value()) {
        store_target(item.optional_vars.value(), enter);
    }
    free_to(enter);

    int exc   = alloc_reg();
    int setup = emit_jump(OpCode::SETUPEXCEPT, exc);

    Block block;
    block.kind     = Block::With;
    block.exit_reg = exitfn;
    fs->blocks.push_back(block);

    if (item_index + 1 < int(n->items.size())) {
        compile_with(n, item_index + 1);
    } else {
        compile_body(n->body);
    }
    fs->blocks.pop_back();

    // normal exit
    emit_ABC(OpCode::POPEXCEPT, 0, 0, 0);
    int w = alloc_reg(4);
    emit_ABC(OpCode::MOVE, w, exitfn, 0);
    emit_ABC(OpCode::LOADNONE, w + 1, 2, 0);
    emit_ABC(OpCode::CALL, w, 3, 0);
    int end = emit_jump();

    // exceptional exit
    patch_here(setup);
    emit_ABC(OpCode::MOVE, w, exitfn, 0);
    emit_ABC(OpCode::GETATTR, w + 1, exc, constant_str("__class__"));
    emit_ABC(OpCode::MOVE, w + 2, exc, 0);
    emit_ABC(OpCode::LOADNONE, w + 3, 0, 0);
    emit_ABC(OpCode::CALL, w, 3, 0);
    emit_ABC(OpCode::TEST, w, 0, 1);
    int swallowed = emit_jump();
    emit_ABC(OpCode::RERAISE, exc, 0, 0);

    patch_here(end);
    patch_here(swallowed);
    free_to(save);
}

void Compiler::compile_function(FunctionDef* n) {
    if (n->async) {
        fail("'async def' is not supported");
    }

    int         save = fs->freereg;
    std::string name = ident(n->name);

    // Body
    ScopeAnalysis scope;
    scope.body(n->body);

    std::vector<std::string> params = ScopeAnalysis::params_of(n->args);

    FuncState state;
    Proto*    proto = open_function(state, ScopeKind::Function, name, scope);
    if (n->lineno > 0) {
        state.line = n->lineno;
    }

    proto->nposonly = int(n->args.posonlyargs.size());
    proto->nargs    = int(n->args.posonlyargs.size() + n->args.args.size());
    proto->nkwonly  = int(n->args.kwonlyargs.size());
    for (int i = 0; i < proto->nargs + proto->nkwonly; i++) {
        proto->params.push_back(vm.intern(params[std::size_t(i)]));
    }
    int next = proto->nargs + proto->nkwonly;
    if (n->args.vararg.has_value()) {
        proto->has_vararg = true;
        proto->vararg_reg = next++;
    }
    if (n->args.kwarg.has_value()) {
        proto->has_kwarg = true;
        proto->kwarg_reg = next++;
    }
    proto->is_generator = scope.generator;

    allocate_variables(scope, params);
    for (std::string const& nonlocal: state.nonlocals) {
        if (upvalue_index(fs, nonlocal) < 0) {
            fail("no binding for nonlocal '" + nonlocal + "' found");
        }
    }
    compile_body(n->body);
    emit_ABC(OpCode::RETURN, 0, 0, 0);
    close_function(state);

    // Closure
    Proto* parent = fs->proto;
    int    index  = int(parent->protos.size());
    parent->protos.push_back(proto);

    int fn = alloc_reg();
    emit_ABx(OpCode::CLOSURE, fn, index);

    // Defaults (already lowered to atoms)
    Array<ExprNode*>& defaults    = n->args.defaults;
    Array<ExprNode*>& kw_defaults = n->args.kw_defaults;

    bool has_kwdefaults = false;
    for (ExprNode* v: kw_defaults) {
        has_kwdefaults |= v != nullptr;
    }

    if (!defaults.empty() || has_kwdefaults) {
        int tuple = alloc_reg();
        int kwd   = has_kwdefaults ? alloc_reg() : -1;

        int window = alloc_reg(int(defaults.size()));
        for (std::size_t i = 0; i < defaults.size(); i++) {
            compile_expr(defaults[i], window + int(i));
        }
        emit_ABC(OpCode::NEWTUPLE, tuple, window, int(defaults.size()));
        free_to(window);

        if (has_kwdefaults) {
            // kw_defaults is aligned with the last keyword only arguments
            Array<Arg>& kwonly = n->args.kwonlyargs;
            std::size_t offset = kwonly.size() - kw_defaults.size();

            int count = 0;
            for (ExprNode* v: kw_defaults) {
                count += v != nullptr;
            }
            int pairs = alloc_reg(2 * count);
            int k     = 0;
            for (std::size_t i = 0; i < kw_defaults.size(); i++) {
                if (kw_defaults[i] == nullptr) {
                    continue;
                }
                emit_ABx(OpCode::LOADK, pairs + 2 * k, constant_str(ident(kwonly[offset + i].arg)));
                compile_expr(kw_defaults[i], pairs + 2 * k + 1);
                k += 1;
            }
            emit_ABC(OpCode::NEWDICT, kwd, pairs, count);
            free_to(pairs);
        }
        emit_ABC(OpCode::DEFAULTS, fn, tuple, has_kwdefaults ? 1 : 0);
    }

    // Decorators, applied bottom up
    for (auto it = n->decorator_list.rbegin(); it != n->decorator_list.rend(); ++it) {
        int w = alloc_reg(2);
        compile_expr(it->expr, w);
        emit_ABC(OpCode::MOVE, w + 1, fn, 0);
        emit_ABC(OpCode::CALL, w, 1, 0);
        emit_ABC(OpCode::MOVE, fn, w, 0);
        free_to(w);
    }

    store_name(name, fn);
    free_to(save);
}

void Compiler::compile_class(ClassDef* n) {
    int         save = fs->freereg;
    std::string name = ident(n->name);

    // Body: a function executed with a namespace, it returns the namespace
    ScopeAnalysis scope;
    scope.is_class = true;
    scope.body(n->body);

    FuncState state;
    Proto*    proto      = open_function(state, ScopeKind::Class, name, scope);
    proto->is_class_body = true;
    if (n->lineno > 0) {
        state.line = n->lineno;
    }
    allocate_variables(scope, {});

    compile_body(n->body);
    int ns = alloc_reg();
    emit_ABC(OpCode::LOADLOCALS, ns, 0, 0);
    emit_ABC(OpCode::RETURN, ns, 1, 0);
    close_function(state);

    Proto* parent = fs->proto;
    int    index  = int(parent->protos.size());
    parent->protos.push_back(proto);

    // ns = body(); cls = BUILDCLASS(name, bases, ns)
    int body = alloc_reg();
    int cls  = alloc_reg();
    int base = alloc_reg();

    emit_ABx(OpCode::CLOSURE, body, index);
    emit_ABC(OpCode::CALL, body, 0, 0);
    emit_ABx(OpCode::LOADK, cls, constant_str(name));

    int window = alloc_reg(int(n->bases.size()));
    for (std::size_t i = 0; i < n->bases.size(); i++) {
        compile_expr(n->bases[i], window + int(i));
    }
    emit_ABC(OpCode::NEWTUPLE, base, window, int(n->bases.size()));
    free_to(window);

    emit_ABC(OpCode::BUILDCLASS, cls, base, body);

    for (auto it = n->decorator_list.rbegin(); it != n->decorator_list.rend(); ++it) {
        int w = alloc_reg(2);
        compile_expr(it->expr, w);
        emit_ABC(OpCode::MOVE, w + 1, cls, 0);
        emit_ABC(OpCode::CALL, w, 1, 0);
        emit_ABC(OpCode::MOVE, cls, w, 0);
        free_to(w);
    }

    store_name(name, cls);
    free_to(save);
}

// -----------------------------------------------------------------------------
// Expressions
// -----------------------------------------------------------------------------

int Compiler::operand(ExprNode* expr) {
    if (Name* name = cast<Name>(expr)) {
        Var var = resolve(ident(name->id));
        if (var.kind == VarKind::Local) {
            check_bound(var);
            return var.index;
        }
    }
    int reg = alloc_reg();
    compile_expr(expr, reg);
    return reg;
}

int Compiler::constant_node(ExprNode* node) {
    Constant* cst   = cast<Constant>(node);
    Value&    value = cst->value;

    if (value.is_type<bool>()) {
        return constant(TValue::boolean(value.as<bool>()));
    }
    if (value.is_type<int32>()) {
        return constant_int(value.as<int32>());
    }
    if (value.is_type<int64>()) {
        return constant_int(value.as<int64>());
    }
    if (value.is_type<uint32>()) {
        return constant_int(value.as<uint32>());
    }
    if (value.is_type<uint64>()) {
        uint64 u = value.as<uint64>();
        if (u > uint64(INT64_MAX)) {
            return constant(vm.make_int(lython::BigInt::from_uint64(u)));
        }
        return constant_int(int64_t(u));
    }
    if (value.is_type<lython::BigInt>()) {
        return constant(vm.make_int(value.as<lython::BigInt>()));
    }
    if (value.is_type<Imaginary>()) {
        return constant(vm.new_complex(0.0, value.as<Imaginary>().imag));
    }
    if (value.is_type<lython::Bytes>()) {
        lython::String data = value.as<lython::Bytes>().data;
        return constant(vm.new_bytes(std::string(data.data(), data.size())));
    }
    if (value.is_type<_Ellipsis>()) {
        return constant(vm.ellipsis);
    }
    if (value.is_type<float64>()) {
        return constant_float(value.as<float64>());
    }
    if (value.is_type<float32>()) {
        return constant_float(value.as<float32>());
    }
    if (value.is_type<lython::String>()) {
        lython::String s = value.as<lython::String>();
        return constant_str(std::string(s.data(), s.size()));
    }
    if (value.is_type<_None>()) {
        if (fs->knone < 0) {
            fs->knone = constant(TValue::none());
        }
        return fs->knone;
    }
    fail("unsupported constant");
}

static OpCode binary_opcode(BinaryOperator op) {
    switch (op) {
    case BinaryOperator::Add: return OpCode::ADD;
    case BinaryOperator::Sub: return OpCode::SUB;
    case BinaryOperator::Mult: return OpCode::MUL;
    case BinaryOperator::MatMult: return OpCode::MATMUL;
    case BinaryOperator::Div: return OpCode::DIV;
    case BinaryOperator::Mod: return OpCode::MOD;
    case BinaryOperator::Pow: return OpCode::POW;
    case BinaryOperator::LShift: return OpCode::SHL;
    case BinaryOperator::RShift: return OpCode::SHR;
    case BinaryOperator::BitOr: return OpCode::BOR;
    case BinaryOperator::BitXor: return OpCode::BXOR;
    case BinaryOperator::BitAnd: return OpCode::BAND;
    case BinaryOperator::FloorDiv: return OpCode::IDIV;
    default: return OpCode::NOP;
    }
}

static OpCode compare_opcode(CmpOperator op) {
    switch (op) {
    case CmpOperator::Eq: return OpCode::EQ;
    case CmpOperator::NotEq: return OpCode::NE;
    case CmpOperator::Lt: return OpCode::LT;
    case CmpOperator::LtE: return OpCode::LE;
    case CmpOperator::Gt: return OpCode::GT;
    case CmpOperator::GtE: return OpCode::GE;
    case CmpOperator::Is: return OpCode::IS;
    case CmpOperator::IsNot: return OpCode::ISNOT;
    case CmpOperator::In: return OpCode::IN;
    case CmpOperator::NotIn: return OpCode::NOTIN;
    default: return OpCode::NOP;
    }
}

// Compile `expr` into `target`. Multi instruction expressions only write
// `target` with their last instruction so `target` can be one of the operands.
void Compiler::compile_expr(ExprNode* expr, int target) {
    if (expr->lineno > 0) {
        fs->line = expr->lineno;
    }
    int save = fs->freereg;

    switch (expr->kind) {
    case NodeKind::Constant: {
        Constant* cst = cast<Constant>(expr);
        if (cst->value.is_type<bool>()) {
            emit_ABC(OpCode::LOADBOOL, target, cst->value.as<bool>() ? 1 : 0, 0);
        } else if (cst->value.is_type<_None>()) {
            emit_ABC(OpCode::LOADNONE, target, 0, 0);
        } else {
            emit_ABx(OpCode::LOADK, target, constant_node(expr));
        }
        break;
    }

    case NodeKind::Name: load_name(ident(cast<Name>(expr)->id), target); break;

    case NodeKind::BinOp: {
        BinOp* n  = cast<BinOp>(expr);
        OpCode op = binary_opcode(n->op);
        if (op == OpCode::NOP) {
            fail("unsupported binary operator");
        }
        int left  = operand(n->left);
        int right = operand(n->right);
        emit_ABC(op, target, left, right);
        break;
    }

    case NodeKind::UnaryOp: {
        UnaryOp* n = cast<UnaryOp>(expr);
        OpCode   op;
        switch (n->op) {
        case UnaryOperator::Not: op = OpCode::NOT; break;
        case UnaryOperator::USub: op = OpCode::UNM; break;
        case UnaryOperator::UAdd: op = OpCode::UPLUS; break;
        case UnaryOperator::Invert: op = OpCode::INVERT; break;
        default: fail("unsupported unary operator");
        }
        int value = operand(n->operand);
        emit_ABC(op, target, value, 0);
        break;
    }

    case NodeKind::Compare: {
        Compare* n = cast<Compare>(expr);
        if (n->ops.size() != 1) {
            fail("chained comparisons should be lowered before compilation");
        }
        OpCode op    = compare_opcode(n->ops[0]);
        int    left  = operand(n->left);
        int    right = operand(n->comparators[0]);
        emit_ABC(op, target, left, right);
        break;
    }

    case NodeKind::Call: compile_call(cast<Call>(expr), target, false); break;

    case NodeKind::ListExpr:
    case NodeKind::TupleExpr:
    case NodeKind::SetExpr: compile_sequence(expr, target); break;

    case NodeKind::DictExpr: compile_dict(expr, target); break;

    case NodeKind::Attribute: {
        Attribute* n   = cast<Attribute>(expr);
        int        obj = operand(n->value);
        int        k   = constant_str(ident(n->attr));
        if (k <= MAXARG_C) {
            emit_ABC(OpCode::GETATTR, target, obj, k);
        } else {
            int name = alloc_reg();
            emit_ABx(OpCode::LOADK, name, k);
            emit_ABC(OpCode::GETATTRR, target, obj, name);
        }
        break;
    }

    case NodeKind::Subscript: {
        Subscript* n   = cast<Subscript>(expr);
        int        obj = operand(n->value);
        int        key = operand(n->slice);
        emit_ABC(OpCode::GETITEM, target, obj, key);
        break;
    }

    case NodeKind::Slice: {
        lython::Slice* n = cast<lython::Slice>(expr);
        int    w = alloc_reg(4);
        emit_ABx(OpCode::GETGLOBAL, w, constant_str("slice"));
        ExprNode* parts[] = {
            n->lower.has_value() ? n->lower.value() : nullptr,
            n->upper.has_value() ? n->upper.value() : nullptr,
            n->step.has_value() ? n->step.value() : nullptr,
        };
        for (int i = 0; i < 3; i++) {
            if (parts[i] == nullptr) {
                emit_ABC(OpCode::LOADNONE, w + 1 + i, 0, 0);
            } else {
                compile_expr(parts[i], w + 1 + i);
            }
        }
        emit_ABC(OpCode::CALL, w, 3, 0);
        emit_ABC(OpCode::MOVE, target, w, 0);
        break;
    }

    case NodeKind::Yield: {
        Yield* n     = cast<Yield>(expr);
        int    value = -1;
        if (n->value.has_value()) {
            value = operand(n->value.value());
        } else {
            value = alloc_reg();
            emit_ABC(OpCode::LOADNONE, value, 0, 0);
        }
        emit_ABC(OpCode::YIELD, target, value, 0);
        break;
    }

    //  it = iter(value)
    //  loop: FORITER it, item
    //        JMP exit
    //        YIELD _, item
    //        JMP loop
    //  exit: target = None
    case NodeKind::YieldFrom: {
        YieldFrom* n     = cast<YieldFrom>(expr);
        int        value = operand(n->value);
        int        it    = alloc_reg();
        int        item  = alloc_reg();
        emit_ABC(OpCode::GETITER, it, value, 0);
        int loop = here();
        emit_ABC(OpCode::FORITER, it, item, 0);
        int exit = emit_jump();
        emit_ABC(OpCode::YIELD, item, item, 0);
        patch(emit_jump(), loop);
        patch_here(exit);
        emit_ABC(OpCode::LOADNONE, target, 0, 0);
        break;
    }

    case NodeKind::JoinedStr: compile_fstring(cast<JoinedStr>(expr), target); break;

    case NodeKind::Comment: emit_ABC(OpCode::LOADNONE, target, 0, 0); break;

    case NodeKind::Await: fail("'await' is not supported");

    case NodeKind::Starred: fail("can't use starred expression here");

    case NodeKind::BoolOp:
    case NodeKind::IfExp:
    case NodeKind::NamedExpr:
    case NodeKind::Lambda:
    case NodeKind::ListComp:
    case NodeKind::SetComp:
    case NodeKind::DictComp:
    case NodeKind::GeneratorExp:
        fail(std::string("'") + str(expr->kind).c_str() + "' should be lowered before compilation");

    default: fail(std::string("unsupported expression '") + str(expr->kind).c_str() + "'");
    }

    free_to(save);
}

void Compiler::compile_sequence(ExprNode* expr, int target) {
    Array<ExprNode*>* elts = nullptr;
    OpCode            op   = OpCode::NEWLIST;
    int               conv = -1;  // LISTCONVERT kind

    switch (expr->kind) {
    case NodeKind::ListExpr: elts = &cast<ListExpr>(expr)->elts; break;
    case NodeKind::TupleExpr:
        elts = &cast<TupleExpr>(expr)->elts;
        op   = OpCode::NEWTUPLE;
        conv = 0;
        break;
    default:
        elts = &cast<SetExpr>(expr)->elts;
        op   = OpCode::NEWSET;
        conv = 1;
        break;
    }

    bool starred = false;
    for (ExprNode* elt: *elts) {
        starred |= elt->kind == NodeKind::Starred;
    }

    if (!starred && elts->size() <= 64) {
        int window = alloc_reg(int(elts->size()));
        for (std::size_t i = 0; i < elts->size(); i++) {
            compile_expr((*elts)[i], window + int(i));
        }
        emit_ABC(op, target, window, int(elts->size()));
        return;
    }

    // build a list then convert it
    int acc = alloc_reg();
    emit_ABC(OpCode::NEWLIST, acc, acc, 0);
    for (ExprNode* elt: *elts) {
        int save = fs->freereg;
        if (Starred* star = cast<Starred>(elt)) {
            emit_ABC(OpCode::LISTEXTEND, acc, operand(star->value), 0);
        } else {
            emit_ABC(OpCode::LISTAPPEND, acc, operand(elt), 0);
        }
        free_to(save);
    }
    if (conv < 0) {
        emit_ABC(OpCode::MOVE, target, acc, 0);
    } else {
        emit_ABC(OpCode::LISTCONVERT, target, acc, conv);
    }
}

void Compiler::compile_dict(ExprNode* expr, int target) {
    DictExpr* dict = cast<DictExpr>(expr);

    bool unpack = dict->keys.size() != dict->values.size();
    for (ExprNode* key: dict->keys) {
        unpack |= key == nullptr;
    }

    std::size_t n = dict->values.size();
    if (!unpack && n <= 32) {
        int window = alloc_reg(int(2 * n));
        for (std::size_t i = 0; i < n; i++) {
            compile_expr(dict->keys[i], window + 2 * int(i));
            compile_expr(dict->values[i], window + 2 * int(i) + 1);
        }
        emit_ABC(OpCode::NEWDICT, target, window, int(n));
        return;
    }

    int acc = alloc_reg();
    emit_ABC(OpCode::NEWDICT, acc, acc, 0);
    for (std::size_t i = 0; i < n; i++) {
        int       save = fs->freereg;
        ExprNode* key  = i < dict->keys.size() ? dict->keys[i] : nullptr;
        if (key == nullptr) {
            emit_ABC(OpCode::DICTUPDATE, acc, operand(dict->values[i]), 0);
        } else {
            int k = operand(key);
            int v = operand(dict->values[i]);
            emit_ABC(OpCode::SETITEM, acc, k, v);
        }
        free_to(save);
    }
    emit_ABC(OpCode::MOVE, target, acc, 0);
}

void Compiler::compile_fstring(JoinedStr* joined, int target) {
    int n      = int(joined->values.size());
    int window = alloc_reg(std::max(n, 1));

    if (n == 0) {
        emit_ABx(OpCode::LOADK, target, constant_str(""));
        return;
    }

    for (int i = 0; i < n; i++) {
        int             save  = fs->freereg;
        ExprNode*       value = joined->values[std::size_t(i)];
        FormattedValue* fmt   = cast<FormattedValue>(value);

        if (fmt == nullptr) {
            compile_expr(value, window + i);
            continue;
        }

        int v = operand(fmt->value);

        ConversionKind conv = fmt->conversion.has_value() ? fmt->conversion.value() : ConversionKind::None;
        if (conv != ConversionKind::None) {
            int converted = alloc_reg();
            emit_ABC(OpCode::CONVERT, converted, v, int(conv));
            v = converted;
        }

        int spec = NO_REG;
        if (fmt->format_spec != nullptr && !fmt->format_spec->values.empty()) {
            spec = alloc_reg();
            compile_fstring(fmt->format_spec, spec);
        }
        emit_ABC(OpCode::FORMAT, window + i, v, spec);
        free_to(save);
    }

    if (n == 1 && cast<FormattedValue>(joined->values[0]) != nullptr) {
        emit_ABC(OpCode::MOVE, target, window, 0);
        return;
    }
    emit_ABC(OpCode::BUILDSTRING, target, window, n);
}

bool Compiler::compile_intrinsic(Call* call, int target, bool discard) {
    Name* fname = cast<Name>(call->func);
    if (fname == nullptr || !call->keywords.empty() || !call->varargs.empty()) {
        return false;
    }
    for (ExprNode* arg: call->args) {
        if (arg->kind == NodeKind::Starred) {
            return false;
        }
    }

    std::string name  = ident(fname->id);
    std::size_t nargs = call->args.size();

    auto constant_name = [&](ExprNode* expr) -> int {
        Constant* cst = cast<Constant>(expr);
        if (cst == nullptr || !cst->value.is_type<lython::String>()) {
            return -1;
        }
        lython::String s = cst->value.as<lython::String>();
        int    k = constant_str(std::string(s.data(), s.size()));
        return k <= MAXARG_C ? k : -1;
    };

    auto result_none = [&]() {
        if (!discard) {
            emit_ABC(OpCode::LOADNONE, target, 0, 0);
        }
    };

    if (name == "getattr" && nargs == 2 && is_intrinsic(name)) {
        int obj = operand(call->args[0]);
        int k   = constant_name(call->args[1]);
        if (k >= 0) {
            emit_ABC(OpCode::GETATTR, target, obj, k);
        } else {
            emit_ABC(OpCode::GETATTRR, target, obj, operand(call->args[1]));
        }
        return true;
    }
    if (name == "setattr" && nargs == 3 && is_intrinsic(name)) {
        int obj   = operand(call->args[0]);
        int k     = constant_name(call->args[1]);
        int value = -1;
        if (k >= 0 && k <= MAXARG_B) {
            value = operand(call->args[2]);
            emit_ABC(OpCode::SETATTR, obj, k, value);
        } else {
            int attr = operand(call->args[1]);
            value    = operand(call->args[2]);
            emit_ABC(OpCode::SETATTRR, obj, attr, value);
        }
        result_none();
        return true;
    }
    if (name == "delattr" && nargs == 2 && is_intrinsic(name)) {
        int obj  = operand(call->args[0]);
        int attr = operand(call->args[1]);
        emit_ABC(OpCode::DELATTR, obj, attr, 0);
        result_none();
        return true;
    }
    if (name == "getitem" && nargs == 2 && is_intrinsic(name)) {
        int obj = operand(call->args[0]);
        int key = operand(call->args[1]);
        emit_ABC(OpCode::GETITEM, target, obj, key);
        return true;
    }
    if (name == "setitem" && nargs == 3 && is_intrinsic(name)) {
        int obj   = operand(call->args[0]);
        int key   = operand(call->args[1]);
        int value = operand(call->args[2]);
        emit_ABC(OpCode::SETITEM, obj, key, value);
        result_none();
        return true;
    }
    if (name == "delitem" && nargs == 2 && is_intrinsic(name)) {
        int obj = operand(call->args[0]);
        int key = operand(call->args[1]);
        emit_ABC(OpCode::DELITEM, obj, key, 0);
        result_none();
        return true;
    }

    // zero argument super() inside a method: super(<class>, <first argument>)
    if (name == "super" && nargs == 0 && is_intrinsic(name) && fs->kind == ScopeKind::Function &&
        fs->proto->nargs > 0) {
        emit_ABC(OpCode::SUPER, target, 0, 0);
        return true;
    }
    return false;
}

void Compiler::compile_call(Call* call, int target, bool discard) {
    int save = fs->freereg;

    if (compile_intrinsic(call, target, discard)) {
        free_to(save);
        return;
    }

    bool dynamic = !call->varargs.empty();
    for (ExprNode* arg: call->args) {
        dynamic |= arg->kind == NodeKind::Starred;
    }
    for (Keyword& kw: call->keywords) {
        StringView name = kw.arg;
        dynamic |= name.size() == 0;
    }

    int npos = int(call->args.size());
    int nkw  = int(call->keywords.size());

    // the call is made in place when the target is on the top of the stack
    bool in_place = target == fs->freereg - 1 && target >= fs->nfixed;

    if (dynamic || npos + nkw > 200) {
        // f(*args, **kwargs)
        int base = in_place ? target : alloc_reg();
        alloc_reg(2);
        compile_expr(call->func, base);

        emit_ABC(OpCode::NEWLIST, base + 1, base + 1, 0);
        for (ExprNode* arg: call->args) {
            int s = fs->freereg;
            if (Starred* star = cast<Starred>(arg)) {
                emit_ABC(OpCode::LISTEXTEND, base + 1, operand(star->value), 0);
            } else {
                emit_ABC(OpCode::LISTAPPEND, base + 1, operand(arg), 0);
            }
            free_to(s);
        }
        for (ExprNode* arg: call->varargs) {
            int s = fs->freereg;
            ExprNode* value = arg;
            if (Starred* star = cast<Starred>(arg)) {
                value = star->value;
            }
            emit_ABC(OpCode::LISTEXTEND, base + 1, operand(value), 0);
            free_to(s);
        }

        bool has_kw = nkw > 0;
        if (has_kw) {
            emit_ABC(OpCode::NEWDICT, base + 2, base + 2, 0);
            for (Keyword& kw: call->keywords) {
                int        s    = fs->freereg;
                StringView name = kw.arg;
                if (name.size() == 0) {
                    emit_ABC(OpCode::DICTUPDATE, base + 2, operand(kw.value), 0);
                } else {
                    int k = alloc_reg();
                    emit_ABx(OpCode::LOADK, k, constant_str(ident(kw.arg)));
                    emit_ABC(OpCode::SETITEM, base + 2, k, operand(kw.value));
                }
                free_to(s);
            }
        }
        emit_ABC(OpCode::CALLEX, base, has_kw ? 1 : 0, 0);
        if (base != target) {
            emit_ABC(OpCode::MOVE, target, base, 0);
        }
        free_to(save);
        return;
    }

    int base = in_place ? target : alloc_reg();
    alloc_reg(npos + nkw);

    compile_expr(call->func, base);
    for (int i = 0; i < npos; i++) {
        compile_expr(call->args[std::size_t(i)], base + 1 + i);
    }
    for (int i = 0; i < nkw; i++) {
        compile_expr(call->keywords[std::size_t(i)].value, base + 1 + npos + i);
    }

    if (nkw > 0) {
        std::vector<TValue> names;
        for (Keyword& kw: call->keywords) {
            names.push_back(vm.str(ident(kw.arg)));
        }
        int k = constant(TValue::object(vm.new_tuple(std::move(names))));
        emit_ABC(OpCode::CALLKW, base, npos, nkw);
        emit(make_Ax(OpCode::EXTRAARG, k));
    } else {
        emit_ABC(OpCode::CALL, base, npos, 0);
    }

    if (base != target) {
        emit_ABC(OpCode::MOVE, target, base, 0);
    }
    free_to(save);
}

}  // namespace rvm
}  // namespace lython
