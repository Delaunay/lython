#include "comptime/fold.h"

#include "comptime/purity.h"
#include "comptime/walk.h"
#include "lowering/anf.h"
#include "rvm/compiler.h"
#include "rvm/vm.h"
#include "utilities/recursion.h"

#include <chrono>
#include <memory>
#include <unordered_map>
#include <vector>

namespace lython {
namespace comptime {

namespace {

void copy_location(CommonAttributes* dest, CommonAttributes const* src) {
    dest->lineno         = src->lineno;
    dest->col_offset     = src->col_offset;
    dest->end_lineno     = src->end_lineno;
    dest->end_col_offset = src->end_col_offset;
}

// the location of a folded expression: every node of the constant has it
struct Locate: public Walk {
    CommonAttributes const* where;

    Locate(CommonAttributes const* w): where(w) {}

    void expr(ExprNode*& slot) override {
        if (slot != nullptr) {
            copy_location(slot, where);
            children(slot);
        }
    }
    bool enter_operation(ExprNode*& slot) override {
        copy_location(slot, where);
        return true;
    }
};

// the expression binds a name or makes its function a generator / coroutine: it can not be
// dropped even when it is never evaluated ((x := 1) makes x a local of the function)
struct ScopeEffect: public Walk {
    bool found = false;

    void expr(ExprNode*& slot) override {
        if (slot == nullptr || found) {
            return;
        }
        switch (slot->kind) {
        case NodeKind::NamedExpr:
        case NodeKind::Yield:
        case NodeKind::YieldFrom:
        case NodeKind::Await: found = true; return;
        default: children(slot);
        }
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

bool has_scope_effect(ExprNode* e) {
    ScopeEffect walk;
    walk.expr(e);
    return walk.found;
}

// the names an expression reads
struct ReadNames: public Walk {
    std::vector<NameId> names;

    void expr(ExprNode*& slot) override {
        if (Name* n = cast<Name>(slot)) {
            names.push_back(name_id(n->id));
            return;
        }
        children(slot);
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

struct Folder: public Walk {
    Module*            mod;
    FoldOptions const& options;
    FoldStats          stats;
    ModuleNames        names;

    // the VM of the evaluations: the comptime VM of the host when there is one (it is reused by
    // every module the host compiles), else a VM of this pass
    rvm::VM*                  host = nullptr;
    rvm::VM*                  vm   = nullptr;
    std::unique_ptr<rvm::VM>  owned;
    std::unique_ptr<rvm::Pin> pin_module;  // roots cmod
    // the hash tables hash with rvm::current_vm(): vm is current while the module is folded
    rvm::VM*                  previous_vm = rvm::current_vm();
    // the globals of the evaluations: the Final constants and the pure functions of the module
    rvm::Module*              cmod       = nullptr;
    int64_t                   steps_left = 0;

    // the Final constants met so far (module level, in the order of the module)
    std::unordered_map<NameId, std::pair<StringRef, ExprNode*>> finals;
    // the pure user functions met so far, in the order of the module, the first `defined` ones
    // are defined in the VM
    std::vector<FunctionDef*>               functions;
    std::unordered_map<NameId, size_t>      function_index;
    size_t                                  defined = 0;

    std::unordered_map<ExprNode*, bool> memo;

    Folder(Module* m, FoldOptions const& o, rvm::VM* h): mod(m), options(o), host(h) { steps_left = o.total_steps; }

    ~Folder() {
        // unpinned before the VM it belongs to goes away
        pin_module.reset();
        rvm::current_vm() = previous_vm;
    }

    // Analysis
    // --------
    bool final_name(NameId id) const { return finals.count(id) > 0; }
    bool pure_function(NameId id) const { return function_index.count(id) > 0; }

    bool evaluable(ExprNode* e) {
        if (e == nullptr) {
            return false;
        }
        auto it = memo.find(e);
        if (it != memo.end()) {
            return it->second;
        }
        bool result = compute_evaluable(e);
        memo[e]     = result;
        return result;
    }

    bool all(Array<ExprNode*> const& exprs) {
        for (ExprNode* e: exprs) {
            if (!evaluable(e)) {
                return false;
            }
        }
        return true;
    }

    bool opt(Optional<ExprNode*> const& e) { return !e.has_value() || e.value() == nullptr || evaluable(e.value()); }

    bool fstring(JoinedStr* str) {
        for (ExprNode* value: str->values) {
            if (FormattedValue* fv = cast<FormattedValue>(value)) {
                if (!evaluable(fv->value) || (fv->format_spec != nullptr && !fstring(fv->format_spec))) {
                    return false;
                }
            } else if (!evaluable(value)) {
                return false;
            }
        }
        return true;
    }

    bool compute_evaluable(ExprNode* e) {
        RecursionScope recursion;
        switch (e->kind) {
        case NodeKind::Constant: return true;
        case NodeKind::Name: {
            NameId id = name_id(cast<Name>(e)->id);
            return final_name(id) || (names.is_builtin(id) && is_pure_builtin(id)) ||
                   (options.user_functions && pure_function(id));
        }
        case NodeKind::TupleExpr: return all(cast<TupleExpr>(e)->elts);
        case NodeKind::ListExpr: return all(cast<ListExpr>(e)->elts);
        case NodeKind::SetExpr: return all(cast<SetExpr>(e)->elts);
        case NodeKind::DictExpr: {
            DictExpr* d = cast<DictExpr>(e);
            for (ExprNode* key: d->keys) {
                if (key != nullptr && !evaluable(key)) {
                    return false;
                }
            }
            return all(d->values);
        }
        case NodeKind::Starred: return evaluable(cast<Starred>(e)->value);
        case NodeKind::BinOp: {
            // a + b + c: the left operands that are binary operations by a loop
            Array<BinOp*> chain;
            for (BinOp* node = cast<BinOp>(e); node != nullptr && memo.count(node) == 0;
                 node = cast<BinOp>(node->left)) {
                chain.push_back(node);
            }
            bool result = false;
            for (int i = int(chain.size()) - 1; i >= 0; i--) {
                result          = evaluable(chain[i]->left) && evaluable(chain[i]->right);
                memo[chain[i]] = result;
            }
            return result;
        }
        case NodeKind::UnaryOp: return evaluable(cast<UnaryOp>(e)->operand);
        case NodeKind::BoolOp: return all(cast<BoolOp>(e)->values);
        case NodeKind::Compare: return evaluable(cast<Compare>(e)->left) && all(cast<Compare>(e)->comparators);
        case NodeKind::IfExp: {
            IfExp* n = cast<IfExp>(e);
            return evaluable(n->test) && evaluable(n->body) && evaluable(n->orelse);
        }
        case NodeKind::Subscript: {
            Subscript* n = cast<Subscript>(e);
            return evaluable(n->value) && evaluable(n->slice);
        }
        case NodeKind::Slice: {
            Slice* n = cast<Slice>(e);
            return opt(n->lower) && opt(n->upper) && opt(n->step);
        }
        case NodeKind::Attribute: {
            Attribute* n = cast<Attribute>(e);
            return is_pure_attribute(n->attr) && evaluable(n->value);
        }
        case NodeKind::Call: {
            Call* n = cast<Call>(e);
            if (!evaluable(n->func) || !all(n->args) || !all(n->varargs)) {
                return false;
            }
            for (Keyword& kw: n->keywords) {
                if (!evaluable(kw.value)) {
                    return false;
                }
            }
            return true;
        }
        case NodeKind::JoinedStr: return fstring(cast<JoinedStr>(e));
        default: return false;
        }
    }

    // Skip the roots whose value is known not to convert back to a constant
    // (a range, a list, an exception, a bound method...): evaluating them is wasted
    // work, their parts are still folded
    static bool worth_evaluating(ExprNode* e) {
        if (e->kind == NodeKind::Attribute) {
            static std::unordered_set<NameId> const numeric =
                name_set({"real", "imag", "numerator", "denominator"});
            return numeric.count(name_id(cast<Attribute>(e)->attr)) > 0;
        }
        if (e->kind == NodeKind::Call) {
            ExprNode* func = cast<Call>(e)->func;
            if (func != nullptr && func->kind == NodeKind::Name) {
                static std::unordered_set<NameId> const mutable_results = name_set({
                    "range", "object", "list", "dict", "set", "iter", "map", "filter", "zip",
                    "enumerate", "reversed", "slice", "type", "sorted", "BaseException",
                    "Exception", "ArithmeticError", "AssertionError", "AttributeError",
                    "IndexError", "KeyError", "LookupError", "NameError", "NotImplementedError",
                    "OverflowError", "RuntimeError", "StopIteration", "TypeError", "ValueError",
                    "ZeroDivisionError",
                });
                return mutable_results.count(name_id(cast<Name>(func)->id)) == 0;
            }
        }
        return true;
    }

    // The VM
    // ------
    bool ensure_vm() {
        if (vm != nullptr) {
            return true;
        }
        if (host != nullptr && host->comptime_vm != nullptr) {
            vm = host->comptime_vm.get();
        } else {
            std::unique_ptr<rvm::VM> made = std::make_unique<rvm::VM>(rvm::Capabilities::comptime());
            made->max_object_size         = options.max_object_size;
            made->max_depth               = options.max_depth;
            made->warnings_raise          = true;
            if (host != nullptr && host->gc_stress > 0) {
                made->set_gc_stress(host->gc_stress);  // the tests of the rooting
            }
            stats.vm                      = true;
            if (host != nullptr) {
                host->comptime_vm = std::move(made);
                vm                = host->comptime_vm.get();
            } else {
                owned = std::move(made);
                vm    = owned.get();
            }
        }
        rvm::current_vm() = vm;
        cmod              = vm->new_module("__comptime__");
        pin_module.reset(new rvm::Pin(*vm, {rvm::TValue::object(cmod)}));
        for (auto const& final: finals) {
            define_final(final.second.first, final.second.second);
        }
        return true;
    }

    void define_final(StringRef const& name, ExprNode* value) {
        rvm::TValue v;
        if (to_value(*vm, value, v)) {
            cmod->globals->table.set(vm->str(to_std(name)), v);
        }
    }

    // compile and run `tmp` in the module of the VM: its value, undef when it failed
    rvm::TValue run(lython::Module& tmp, rvm::CompileMode mode) {
        if (steps_left <= 0) {
            return rvm::TValue::undef();
        }
        std::unique_ptr<lython::Module> lowered;
        ANormalForm                     anf;
        try {
            lowered.reset(cast<lython::Module>(anf.module(&tmp, 0)));
        } catch (RecursionDepthError const&) {
            return rvm::TValue::undef();
        }
        rvm::Compiler compiler(*vm, "<comptime>");
        compiler.temp_prefix = anf.temp_prefix.c_str();
        compiler.mode        = mode;
        rvm::Proto* proto    = compiler.compile_module(lowered.get());
        if (proto == nullptr) {
            return rvm::TValue::undef();
        }

        int64_t     budget = std::min(options.steps, steps_left);
        std::size_t out    = vm->captured_stdout().size();
        std::size_t err    = vm->captured_stderr().size();
        rvm::TValue value;
        bool        ok = true;
        {
            rvm::Closure* closure = vm->new_closure(proto, cmod->globals);
            rvm::Pin      pin(*vm, {rvm::TValue::object(closure)});
            vm->step_limited = true;
            vm->step_budget  = budget;
            try {
                value = vm->call_rooted(rvm::TValue::object(closure), {});
            } catch (rvm::ScriptError const&) {
                ok = false;
            }
            vm->step_limited = false;
        }
        steps_left -= budget - std::max<int64_t>(vm->step_budget, 0);
        stats.evaluations += 1;

        // an exception, a warning, a print: the program does it when it runs
        if (!ok || vm->captured_stdout().size() != out || vm->captured_stderr().size() != err) {
            return rvm::TValue::undef();
        }
        if (mode != rvm::CompileMode::Eval) {
            return rvm::TValue::none();
        }
        return value;
    }

    // define the pure functions found so far in the VM
    bool define_functions() {
        while (defined < functions.size()) {
            FunctionDef*   def = functions[defined];
            lython::Module tmp;
            // without its annotations: they are not evaluated by the calls
            FunctionDef* copy = tmp.new_object<FunctionDef>();
            copy_location(copy, def);
            copy->name = def->name;
            copy->args = def->args;
            for (Array<Arg>* args: {&copy->args.posonlyargs, &copy->args.args, &copy->args.kwonlyargs}) {
                for (Arg& arg: *args) {
                    arg.annotation = Optional<ExprNode*>();
                }
            }
            if (copy->args.vararg.has_value()) {
                copy->args.vararg.value().annotation = Optional<ExprNode*>();
            }
            if (copy->args.kwarg.has_value()) {
                copy->args.kwarg.value().annotation = Optional<ExprNode*>();
            }
            copy->body = def->body;
            tmp.body.push_back(copy);
            if (run(tmp, rvm::CompileMode::Exec).is_undef()) {
                // the function can not be called at compile time, nor the ones after it
                functions.resize(defined);
                function_index.clear();
                for (std::size_t i = 0; i < functions.size(); i++) {
                    function_index[name_id(functions[i]->name)] = i;
                }
                memo.clear();
                return false;
            }
            defined += 1;
        }
        return true;
    }

    // -1, +2.5, not 0: the most common folding, without a VM
    ExprNode* fast_path(ExprNode* e) {
        UnaryOp*  n   = cast<UnaryOp>(e);
        Constant* cst = n != nullptr ? cast<Constant>(n->operand) : nullptr;
        if (cst == nullptr) {
            return nullptr;
        }
        Value const& v = cst->value;
        if (n->op == UnaryOperator::Not) {
            int truth = truthiness(cst);
            return truth < 0 ? nullptr : new_constant(make_value<bool>(truth == 0));
        }
        if (n->op != UnaryOperator::USub && n->op != UnaryOperator::UAdd) {
            return nullptr;
        }
        bool neg = n->op == UnaryOperator::USub;
        if (v.is_type<int32>()) {
            int64 x = v.as<int32>();
            x       = neg ? -x : x;
            return new_constant(x >= INT32_MIN && x <= INT32_MAX ? make_value<int32>(int32(x)) : make_value<int64>(x));
        }
        if (v.is_type<int64>() && v.as<int64>() != INT64_MIN) {
            return new_constant(make_value<int64>(neg ? -v.as<int64>() : v.as<int64>()));
        }
        if (v.is_type<float64>()) {
            double    x      = neg ? -v.as<float64>() : v.as<float64>();
            Constant* folded = new_constant(make_value<float64>(x));
            folded->source   = float_source(x);
            return folded;
        }
        return nullptr;
    }

    Constant* new_constant(Value value) {
        Constant* cst = mod->new_object<Constant>();
        cst->value    = value;
        return cst;
    }

    // the constant of the value of `e`, nullptr when it is not folded
    ExprNode* evaluate(ExprNode* e) {
        if (ExprNode* folded = fast_path(e)) {
            return folded;
        }
        if (!ensure_vm()) {
            return nullptr;
        }
        ReadNames read;
        read.expr(e);
        for (NameId id: read.names) {
            if (pure_function(id) && !define_functions()) {
                return nullptr;
            }
        }

        lython::Module tmp;
        Return*        ret = tmp.new_object<Return>();
        copy_location(ret, e);
        ret->value = e;
        tmp.body.push_back(ret);

        rvm::TValue value = run(tmp, rvm::CompileMode::Eval);
        if (value.is_undef()) {
            stats.failures += 1;
            return nullptr;
        }
        ExprNode* result = to_ast(*vm, value, mod, options.limits, names.is_builtin("frozenset"));
        if (result == nullptr) {
            stats.failures += 1;
        }
        return result;
    }

    // Walk
    // ----
    void expr(ExprNode*& slot) override {
        ExprNode* e = slot;
        if (e == nullptr) {
            return;
        }
        RecursionScope recursion;

        switch (e->kind) {
        case NodeKind::Constant: return;
        case NodeKind::BinOp: fold_chain(slot); return;
        case NodeKind::Name: {
            // a Final name is its constant, the other names are not values to fold
            auto it = finals.find(name_id(cast<Name>(e)->id));
            if (it != finals.end()) {
                replace(slot, copy_constant(it->second.second, mod));
            }
            return;
        }
        // their values are mutable: only their parts can be folded
        case NodeKind::ListExpr:
        case NodeKind::SetExpr:
        case NodeKind::DictExpr:
        case NodeKind::Starred:
        case NodeKind::Slice:
        case NodeKind::Lambda:
        case NodeKind::ListComp:
        case NodeKind::SetComp:
        case NodeKind::DictComp:
        case NodeKind::GeneratorExp:
        case NodeKind::XML: break;
        default:
            if (try_fold(slot)) {
                return;
            }
        }
        if (e->kind == NodeKind::XML) {
            return;
        }
        children(e);
        simplify(slot);
    }

    // replaces the expression by its constant
    bool try_fold(ExprNode*& slot) {
        ExprNode* e = slot;
        if (!is_constant(e) && worth_evaluating(e) && evaluable(e)) {
            if (ExprNode* folded = evaluate(e)) {
                replace(slot, folded);
                return true;
            }
        }
        return false;
    }

    // a + b + c + ...: what expr() does to the binary operations of the chain (simplify() does
    // nothing to them) by a loop, a sum of thousands of terms does not recurse once per term.
    // When the evaluation of an operation fails (a result too large to be a constant, an
    // exception), the next operation tried is the one with half of the remaining terms: trying
    // every shorter prefix would evaluate a chain of n terms n times
    void fold_chain(ExprNode*& slot) {
        Array<ExprNode**> spine;
        for (ExprNode** s = &slot; *s != nullptr && (*s)->kind == NodeKind::BinOp; s = &cast<BinOp>(*s)->left) {
            spine.push_back(s);
        }
        int n    = int(spine.size());
        int next = 0;
        int k    = 0;
        for (; k < n; k++) {
            ExprNode* e = *spine[k];
            if (k < next || is_constant(e) || !worth_evaluating(e) || !evaluable(e)) {
                continue;
            }
            if (ExprNode* folded = evaluate(e)) {
                replace(*spine[k], folded);
                break;
            }
            next = k + std::max(1, (n - k) / 2);
        }
        // the operations above the folded one (all of them when none is): their operands
        if (k == n) {
            expr(cast<BinOp>(*spine[n - 1])->left);
        }
        for (int i = k - 1; i >= 0; i--) {
            expr(cast<BinOp>(*spine[i])->right);
        }
    }

    // a target is never replaced: only the loads in it are folded
    void target(ExprNode*& slot) override {
        RecursionScope recursion;
        target_loads(slot);
    }

    void replace(ExprNode*& slot, ExprNode* folded) {
        Locate locate(slot);
        locate.expr(folded);
        slot = folded;
        stats.folded += 1;
    }

    // the branches of a conditional expression that are never evaluated (constant test)
    void simplify(ExprNode*& slot) {
        if (IfExp* n = cast<IfExp>(slot)) {
            int truth = truthiness(n->test);
            if (truth < 0) {
                return;
            }
            ExprNode* taken   = truth ? n->body : n->orelse;
            ExprNode* dropped = truth ? n->orelse : n->body;
            if (!has_scope_effect(dropped)) {
                slot = taken;
                stats.folded += 1;
            }
            return;
        }
        if (BoolOp* n = cast<BoolOp>(slot)) {
            // a and b: a when a is false, else b; a or b: a when a is true, else b
            bool is_and = n->op == BoolOperator::And;
            while (n->values.size() > 1) {
                int truth = truthiness(n->values[0]);
                if (truth < 0) {
                    break;
                }
                if (bool(truth) == is_and) {
                    // the value does not decide: the result is the rest
                    n->values.erase(n->values.begin());
                    n->opcount = int(n->values.size()) - 1;
                    stats.folded += 1;
                    continue;
                }
                // it decides: the rest is never evaluated
                bool effect = false;
                for (std::size_t i = 1; i < n->values.size(); i++) {
                    effect = effect || has_scope_effect(n->values[i]);
                }
                if (!effect) {
                    slot = n->values[0];
                    stats.folded += 1;
                }
                return;
            }
            if (n->values.size() == 1) {
                slot = n->values[0];
            }
        }
    }

    void stmt(StmtNode* s) override {
        RecursionScope recursion;
        stmt_children(s);
    }

    // a module level statement was folded: what it defines can be used by the code after it
    void top_level(StmtNode* s) {
        if (AnnAssign* n = cast<AnnAssign>(s)) {
            Name* target = cast<Name>(n->target);
            if (!options.final_names || target == nullptr || !n->value.has_value() ||
                !is_final_annotation(n->annotation)) {
                return;
            }
            NameId    id    = name_id(target->id);
            ExprNode* value = n->value.value();
            if (names.bound_once(id) && is_identity_free(value)) {
                finals[id] = {target->id, value};
                stats.finals += 1;
                if (vm != nullptr) {
                    define_final(target->id, value);
                }
            }
            return;
        }
        if (FunctionDef* def = cast<FunctionDef>(s)) {
            if (!options.user_functions) {
                return;
            }
            NameId      id     = name_id(def->name);
            std::string reason = FunctionPurity::check(def, names, [&](NameId name) {
                return name == id || final_name(name) || pure_function(name);
            });
            if (reason.empty()) {
                function_index[id] = functions.size();
                functions.push_back(def);
                stats.functions += 1;
            }
        }
    }

    void fold() {
        names.analyse(mod);
        if (!options.names) {
            names.dynamic = true;  // no name is resolved
        }
        for (StmtNode* s: mod->body) {
            stmt(s);
            top_level(s);
        }
    }
};

}  // namespace

FoldStats fold_module(Module* mod, FoldOptions const& options, rvm::VM* host) {
    auto   start = std::chrono::steady_clock::now();
    Folder folder(mod, options, host);
    try {
        folder.fold();
    } catch (RecursionDepthError const&) {
        // too deep for the folding: the rest of the module is not folded (the lowering reports
        // the error when the compiler can not handle it either)
    }
    folder.stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return folder.stats;
}

}  // namespace comptime
}  // namespace lython
