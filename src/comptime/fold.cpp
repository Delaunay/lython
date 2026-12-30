#include "comptime/fold.h"

#include "comptime/builders.h"
#include "comptime/purity.h"
#include "comptime/reify.h"
#include "comptime/walk.h"
#include "lowering/anf.h"
#include "rvm/compiler.h"
#include "rvm/vm.h"
#include "utilities/recursion.h"

#include <chrono>
#include <cstring>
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

// The name of the module of the compile time evaluations. The module being compiled has a name
// the folding does not know (__main__, the name it is imported by): a constant made at compile
// time that mentions it (the repr of a class, a __module__) is not folded
const char* const comptime_module_name = "__comptime__";

struct MentionsComptime: public Walk {
    bool found = false;
    void expr(ExprNode*& slot) override {
        if (Constant* cst = cast<Constant>(slot)) {
            if (cst->value.is_type<String>()) {
                String const& text = cst->value.as<String>();
                found = found || std::string(text.c_str()).find(comptime_module_name) != std::string::npos;
            }
            return;
        }
        children(slot);
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

bool mentions_comptime_module(ExprNode* e) {
    MentionsComptime walk;
    walk.expr(e);
    return walk.found;
}

// every name the module reads or binds: the hidden names made are none of them
struct AllNames: public Walk {
    std::unordered_set<NameId>& names;

    AllNames(std::unordered_set<NameId>& n): names(n) {}

    void bind(StringRef const& name, bool) override { names.insert(name_id(name)); }
    void expr(ExprNode*& slot) override {
        if (Name* n = cast<Name>(slot)) {
            names.insert(name_id(n->id));
            return;
        }
        children(slot);
    }
    void stmt(StmtNode* s) override {
        if (FunctionDef* def = cast<FunctionDef>(s)) {
            names.insert(name_id(def->name));
        }
        if (ClassDef* def = cast<ClassDef>(s)) {
            names.insert(name_id(def->name));
        }
        stmt_children(s);
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

// What the evaluations may change in the namespace of the compile time evaluations: the values
// of its names, the attributes of its functions, the namespaces of its modules (the comptime
// module) and of their classes. An evaluation that changed them is not used (the next ones
// would see its changes, the program does not)
struct Snapshot {
    std::vector<rvm::TValue> values;

    static void table(rvm::HashTable const& t, std::vector<rvm::TValue>& out, int depth) {
        out.push_back(rvm::TValue::integer(int64_t(t.size())));
        for (rvm::HashTable::Entry const& entry: t.entries) {
            if (!entry.alive) {
                continue;
            }
            if (entry.key.is<rvm::String>() && entry.key.as<rvm::String>()->data == "_gensym_count") {
                continue;
            }
            out.push_back(entry.key);
            value(entry.value, out, depth);
        }
    }

    static void value(rvm::TValue v, std::vector<rvm::TValue>& out, int depth) {
        out.push_back(v);
        if (depth > 2 || !v.is_obj()) {
            return;
        }
        if (rvm::Closure* fn = v.is<rvm::Closure>() ? v.as<rvm::Closure>() : nullptr) {
            out.push_back(rvm::TValue::integer(fn->dict != nullptr ? int64_t(fn->dict->table.size()) + 1 : 0));
            out.push_back(fn->name);
            out.push_back(fn->qualname);
            out.push_back(fn->doc);
            out.push_back(fn->module);
            out.push_back(fn->type_params);
            out.push_back(rvm::TValue::integer(int64_t(fn->defaults.size())));
            out.insert(out.end(), fn->defaults.begin(), fn->defaults.end());
            out.push_back(fn->kwdefaults != nullptr ? rvm::TValue::object(fn->kwdefaults) : rvm::TValue::none());
            if (fn->kwdefaults != nullptr) {
                table(fn->kwdefaults->table, out, depth + 1);
            }
            return;
        }
        if (v.is<rvm::Module>()) {
            table(v.as<rvm::Module>()->globals->table, out, depth + 1);
            return;
        }
        if (v.is<rvm::Class>()) {
            table(v.as<rvm::Class>()->dict, out, depth + 1);
            return;
        }
    }

    void take(rvm::Dict* globals) {
        values.clear();
        table(globals->table, values, 0);
    }
    bool same(rvm::Dict* globals) const {
        std::vector<rvm::TValue> now;
        table(globals->table, now, 0);
        if (now.size() != values.size()) {
            return false;
        }
        for (std::size_t i = 0; i < now.size(); i++) {
            rvm::TValue const& a = now[i];
            rvm::TValue const& b = values[i];
            if (a.type != b.type) {
                return false;
            }
            bool equal = a.type == rvm::VType::Float ? std::memcmp(&a.f, &b.f, sizeof(double)) == 0 : a.same(b);
            if (!equal) {
                return false;
            }
        }
        return true;
    }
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

    // the factories among the functions (FactoryPurity): the evaluations calling them are checked
    // by a Snapshot
    std::unordered_set<NameId> factories;
    // the names bound by the module level imports of the comptime module: the module itself
    // (import comptime as ct), or one of its members (from comptime import splice)
    std::unordered_set<NameId>           comptime_modules;
    std::unordered_map<NameId, std::string> comptime_members;
    std::vector<std::pair<std::string, std::string>> comptime_bindings;  // name, member ("": module)

    // the definitions of the module (the source of the functions made at compile time)
    SourceIndex                sources;
    // the names the module uses and the hidden names made
    std::unordered_set<NameId> taken;
    // the module level statements the code made needs, put before the module level statement
    // being folded
    Array<StmtNode*>           prelude;
    StmtNode*                  top      = nullptr;  // the module level statement being folded
    std::string                last_error;  // the exception of the last failed evaluation
    int                        expansions = 0;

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
    bool comptime_name(NameId id) const { return comptime_modules.count(id) > 0 || comptime_members.count(id) > 0; }
    // the pure function has annotations (not evaluated by its compile time definition)
    bool annotated(NameId id) const {
        auto it = function_index.find(id);
        if (it == function_index.end()) {
            return false;
        }
        FunctionDef* def = functions[it->second];
        if (def->returns.has_value() && def->returns.value() != nullptr) {
            return true;
        }
        for (Array<Arg> const* args: {&def->args.posonlyargs, &def->args.args, &def->args.kwonlyargs}) {
            for (Arg const& a: *args) {
                if (a.annotation.has_value() && a.annotation.value() != nullptr) {
                    return true;
                }
            }
        }
        for (Optional<Arg> const* a: {&def->args.vararg, &def->args.kwarg}) {
            if (a->has_value() && a->value().annotation.has_value() && a->value().annotation.value() != nullptr) {
                return true;
            }
        }
        return false;
    }
    // the names a pure function or a factory may read at module level
    bool global_ok(NameId self, NameId name) const {
        return name == self || final_name(name) || pure_function(name) || comptime_name(name);
    }

    // x.a.b.c, f(1)(2)(3) and s[0][1]: the suffixes of the chain are walked by a loop, the base
    // of the chain (the operand of its innermost suffix) and the operands of the suffixes are
    // analysed by `evaluable` (a chain of thousands of suffixes does not recurse once per suffix).
    // `visit` is the rest of the analysis of a single suffix (the attribute name, the callee)
    template <typename Node, typename Visit>
    bool evaluable_chain(ExprNode* e, Visit&& visit) {
        Array<Node*> chain;
        ExprNode*    base = e;
        while (Node* suffix = cast<Node>(base)) {
            chain.push_back(suffix);
            base = operand(suffix);
        }
        // the base of the chain: the object the innermost suffix applies to
        if (!evaluable(base)) {
            return false;
        }
        for (Node* suffix: chain) {
            if (!visit(suffix)) {
                return false;
            }
            if constexpr (std::is_same_v<Node, Subscript>) {
                if (!evaluable(suffix->slice)) {
                    return false;
                }
            }
            if constexpr (std::is_same_v<Node, Call>) {
                if (!all(suffix->args) || !all(suffix->varargs)) {
                    return false;
                }
                for (Keyword& kw: suffix->keywords) {
                    if (!evaluable(kw.value)) {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    bool evaluable(ExprNode* e) {
        if (e == nullptr) {
            return false;
        }
        if (!comprehension_locals.empty()) {
            // the names of a comprehension: the result holds in its scope only
            return compute_evaluable(e);
        }
        auto it = memo.find(e);
        if (it != memo.end()) {
            return it->second;
        }
        bool result = compute_evaluable(e);
        memo[e]     = result;
        return result;
    }

    // the variables of the comprehensions being analysed
    std::vector<std::unordered_set<NameId>> comprehension_locals;

    bool comprehension_target(ExprNode* target, std::unordered_set<NameId>& out) {
        if (Name* n = cast<Name>(target)) {
            out.insert(name_id(n->id));
            return true;
        }
        Array<ExprNode*>* elts = nullptr;
        if (TupleExpr* t = cast<TupleExpr>(target)) {
            elts = &t->elts;
        } else if (ListExpr* l = cast<ListExpr>(target)) {
            elts = &l->elts;
        }
        if (elts == nullptr) {
            return false;
        }
        for (ExprNode* elt: *elts) {
            if (!comprehension_target(elt, out)) {
                return false;
            }
        }
        return true;
    }

    // [elt for x in it if c ...]: the first iterable is evaluated outside of the scope
    bool comprehension(Array<Comprehension>& generators, std::initializer_list<ExprNode*> results) {
        if (generators.empty() || !evaluable(generators[0].iter)) {
            return false;
        }
        comprehension_locals.emplace_back();
        struct Pop {
            std::vector<std::unordered_set<NameId>>& stack;
            ~Pop() { stack.pop_back(); }
        } pop{comprehension_locals};
        for (std::size_t i = 0; i < generators.size(); i++) {
            Comprehension& gen = generators[i];
            if (gen.is_async || (i > 0 && !evaluable(gen.iter)) ||
                !comprehension_target(gen.target, comprehension_locals.back())) {
                return false;
            }
            for (ExprNode* cond: gen.ifs) {
                if (!evaluable(cond)) {
                    return false;
                }
            }
        }
        for (ExprNode* result: results) {
            if (!evaluable(result)) {
                return false;
            }
        }
        return true;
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
            // a function is a value when the compile time VM makes it as the program does: its
            // annotations are not evaluated at compile time, a function having some is only called
            NameId id = name_id(cast<Name>(e)->id);
            for (auto const& scope: comprehension_locals) {
                if (scope.count(id) > 0) {
                    return true;
                }
            }
            return final_name(id) || (names.is_builtin(id) && is_pure_builtin(id)) ||
                   (options.user_functions && pure_function(id) && !annotated(id)) || comptime_name(id);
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
        case NodeKind::Subscript:
            return evaluable_chain<Subscript>(e, [&](ExprNode* base) { return evaluable(base); });
        case NodeKind::Slice: {
            Slice* n = cast<Slice>(e);
            return opt(n->lower) && opt(n->upper) && opt(n->step);
        }
        case NodeKind::Attribute:
            return evaluable_chain<Attribute>(e, [&](Attribute* suffix) {
                return is_pure_attribute(suffix->attr);
            });
        case NodeKind::Call:
            return evaluable_chain<Call>(e, [&](Call* suffix) {
                Name* callee = cast<Name>(operand(suffix));
                return callee != nullptr && options.user_functions &&
                       pure_function(name_id(callee->id));
            });
        case NodeKind::JoinedStr: return fstring(cast<JoinedStr>(e));
        case NodeKind::ListComp: return comprehension(cast<ListComp>(e)->generators, {cast<ListComp>(e)->elt});
        case NodeKind::SetComp: return comprehension(cast<SetComp>(e)->generators, {cast<SetComp>(e)->elt});
        case NodeKind::GeneratorExp:
            return comprehension(cast<GeneratorExp>(e)->generators, {cast<GeneratorExp>(e)->elt});
        case NodeKind::DictComp:
            return comprehension(cast<DictComp>(e)->generators, {cast<DictComp>(e)->key, cast<DictComp>(e)->value});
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
        new_comptime_module();
        return true;
    }

    // the namespace of the evaluations: the Final constants, the comptime names, the pure
    // functions (defined when first used)
    void new_comptime_module() {
        pin_module.reset();
        cmod = vm->new_module(comptime_module_name);
        pin_module.reset(new rvm::Pin(*vm, {rvm::TValue::object(cmod)}));
        for (auto const& final: finals) {
            define_final(final.second.first, final.second.second);
        }
        if (!comptime_bindings.empty()) {
            try {
                rvm::TValue module = vm->import("comptime", nullptr);
                rvm::Pin    pin(*vm, {module});
                for (auto const& binding: comptime_bindings) {
                    rvm::TValue value = module;
                    if (!binding.second.empty()) {
                        rvm::TValue* member = module.as<rvm::Module>()->globals->table.find(vm->str(binding.second));
                        if (member == nullptr) {
                            continue;
                        }
                        value = *member;
                    }
                    cmod->globals->table.set(vm->str(binding.first), value);
                }
            } catch (rvm::ScriptError const&) {
            }
        }
        defined = 0;
        memo.clear();
    }

    void define_final(StringRef const& name, ExprNode* value) {
        rvm::TValue v;
        if (to_value(*vm, value, v)) {
            cmod->globals->table.set(vm->str(to_std(name)), v);
        }
    }

    // compile and run `tmp` in the module of the VM: its value, undef when it failed.
    // `checked`: the evaluation may not change the namespace (Snapshot). `scratch`: the names the
    // code binds in the namespace, removed after it ran, the value of the first one is the result
    rvm::TValue run(lython::Module& tmp, rvm::CompileMode mode, bool checked = true,
                    std::vector<std::string> const& scratch = {}) {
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
        int64_t     limits = vm->limits_hit;
        rvm::TValue value;
        bool        ok = true;
        Snapshot    before;
        checked = checked && !factories.empty();
        if (checked) {
            before.take(cmod->globals);
        }
        last_error.clear();
        std::vector<rvm::TValue> scratch_keys;
        for (std::string const& name: scratch) {
            scratch_keys.push_back(vm->str(name));
        }
        rvm::PinVector pin_keys(*vm, scratch_keys);
        {
            rvm::Closure* closure = vm->new_closure(proto, cmod->globals);
            rvm::Pin      pin(*vm, {rvm::TValue::object(closure)});
            vm->step_limited = true;
            vm->step_budget  = budget;
            try {
                value = vm->call_rooted(rvm::TValue::object(closure), {});
            } catch (rvm::ScriptError const& error) {
                ok               = false;
                vm->step_limited = false;
                rvm::Pin pin_error(*vm, {error.exception});
                try {
                    last_error = vm->format_exception(error.exception);
                } catch (rvm::ScriptError const&) {
                    last_error = "an exception";
                }
            }
            vm->step_limited = false;
        }
        steps_left -= budget - std::max<int64_t>(vm->step_budget, 0);
        stats.evaluations += 1;

        if (vm->limits_hit != limits) {
            // a limit of the compile time VM, even when the evaluated code caught it
            ok = false;
            if (last_error.empty()) {
                last_error = "the evaluation exceeded the limits of the compile time VM";
            }
        }
        if (!scratch_keys.empty()) {
            rvm::TValue* result = cmod->globals->table.find(scratch_keys[0]);
            value               = result != nullptr ? *result : rvm::TValue::undef();
            for (rvm::TValue const& key: scratch_keys) {
                cmod->globals->table.erase(key);
            }
            if (value.is_undef()) {
                ok = false;
            }
        }
        if (checked && !before.same(cmod->globals)) {
            // the evaluation changed what the next ones see: they start again from the program
            rvm::Pin keep(*vm, {value});
            new_comptime_module();
            ok         = false;
            last_error = "the evaluation changed a value of the module";
        }
        // an exception, a warning, a print: the program does it when it runs
        if (vm->captured_stdout().size() != out || vm->captured_stderr().size() != err) {
            ok = false;
            if (last_error.empty()) {
                last_error = "the evaluation wrote something";
            }
        }
        if (!ok) {
            return rvm::TValue::undef();
        }
        if (mode != rvm::CompileMode::Eval && scratch_keys.empty()) {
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
            copy->body      = def->body;
            copy->docstring = def->docstring;
            tmp.body.push_back(copy);
            if (run(tmp, rvm::CompileMode::Exec, false).is_undef()) {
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

    // the pure functions `e` reads are defined in the VM
    bool define_read_functions(ExprNode* e) {
        ReadNames read;
        read.expr(e);
        for (NameId id: read.names) {
            if (pure_function(id) && !define_functions()) {
                return false;
            }
        }
        return true;
    }

    // the value of `e` (evaluable) computed by the VM, undef when the evaluation failed. The
    // value is not rooted: pin it before the VM allocates
    rvm::TValue evaluate_value(ExprNode* e) {
        if (!ensure_vm()) {
            return rvm::TValue::undef();
        }
        if (!define_read_functions(e)) {
            last_error = "a function it calls can not run at compile time";
            return rvm::TValue::undef();
        }
        lython::Module tmp;
        Return*        ret = tmp.new_object<Return>();
        copy_location(ret, e);
        ret->value = e;
        tmp.body.push_back(ret);
        return run(tmp, rvm::CompileMode::Eval);
    }

    // the constant of the value of `e`, nullptr when it is not folded
    ExprNode* evaluate(ExprNode* e) {
        if (ExprNode* folded = fast_path(e)) {
            return folded;
        }
        rvm::TValue value = evaluate_value(e);
        if (value.is_undef()) {
            stats.failures += 1;
            return nullptr;
        }
        ExprNode* result = to_ast(*vm, value, mod, options.limits, names.is_builtin("frozenset"));
        if (result == nullptr || mentions_comptime_module(result)) {
            stats.failures += 1;
            return nullptr;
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
        // a chain of thousands of suffixes is walked by a loop (children): the scope above is
        // the only one of them
        check_chain();

        if (e->kind == NodeKind::Call && options.splices && !comptime_bindings.empty() && is_splice(e)) {
            expand_splice_expr(slot);
            return;
        }
        if (!options.constants) {
            // only the splices are expanded
            children(e);
            return;
        }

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

    // the operations of a chain a + b + c are visited by a loop when the expressions are not folded
    bool enter_operation(ExprNode*& slot) override { return !options.constants; }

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

    void error(std::string const& message, CommonAttributes const* where) {
        stats.errors.push_back(FoldStats::Error{message, where});
    }

    // Splices
    // -------
    // comptime.splice(code) / splice(code), the names bound by the imports of the comptime module
    bool is_splice(ExprNode* e) const {
        Call* call = cast<Call>(e);
        if (call == nullptr) {
            return false;
        }
        if (Name* n = cast<Name>(call->func)) {
            auto it = comptime_members.find(name_id(n->id));
            return it != comptime_members.end() && it->second == "splice";
        }
        if (Attribute* attr = cast<Attribute>(call->func)) {
            Name* owner = cast<Name>(attr->value);
            return owner != nullptr && comptime_modules.count(name_id(owner->id)) > 0 && to_std(attr->attr) == "splice";
        }
        return false;
    }

    Reifier reifier(CommonAttributes const* where, Array<StmtNode*>* hoisted) {
        Reifier r(
            *vm, mod, names, sources, cmod->globals,
            [this](NameId id) { return pure_function(id) && factories.count(id) == 0; }, taken, where);
        r.prelude = hoisted;
        return r;
    }

    // the value of the argument of a splice, undef after an error
    rvm::TValue splice_value(Call* call) {
        if (call->args.size() != 1 || !call->keywords.empty() || !call->varargs.empty() ||
            call->args[0]->kind == NodeKind::Starred) {
            error("comptime.splice() takes one argument: the code", call);
            return rvm::TValue::undef();
        }
        if (++expansions > options.max_expansions) {
            error("comptime.splice(): more than " + std::to_string(options.max_expansions) +
                      " splices expanded in the module",
                  call);
            return rvm::TValue::undef();
        }
        ExprNode* arg = call->args[0];
        if (!evaluable(arg)) {
            error("comptime.splice(): the code is not a value known at compile time (it reads a variable, "
                  "or calls a function that can not run at compile time)",
                  call);
            return rvm::TValue::undef();
        }
        rvm::TValue value = evaluate_value(arg);
        if (value.is_undef()) {
            error("comptime.splice(): making the code failed: " +
                      (last_error.empty() ? std::string("the evaluation failed") : last_error),
                  call);
        }
        return value;
    }

    // `splice(code)` statement: replaced by the statements of the code
    bool expand_splice_stmt(Array<StmtNode*>& stmts, std::size_t i) {
        Expr* e = cast<Expr>(stmts[i]);
        if (!options.splices || e == nullptr || !is_splice(e->value)) {
            return false;
        }
        Call*       call  = cast<Call>(e->value);
        rvm::TValue value = splice_value(call);
        if (value.is_undef()) {
            stmts.erase(stmts.begin() + i);
            stmts.insert(stmts.begin() + i, pass_at(e));
            return true;
        }
        rvm::Pin         pin(*vm, {value});
        Reifier          r = reifier(e, &prelude);
        FromBuilder      convert(*vm, r);
        Array<StmtNode*> out;
        if (!convert.stmts(value, out)) {
            error("comptime.splice(): " + convert.reason, call);
            out.clear();
        }
        AllNames all(taken);
        all.body(out);
        if (out.empty()) {
            out.push_back(pass_at(e));
        }
        stats.splices += 1;
        stmts.erase(stmts.begin() + i);
        stmts.insert(stmts.begin() + i, out.begin(), out.end());
        return true;
    }

    // `splice(code)` in an expression: replaced by the expression of the code
    void expand_splice_expr(ExprNode*& slot) {
        Call*       call  = cast<Call>(slot);
        rvm::TValue value = splice_value(call);
        if (value.is_undef()) {
            slot = new_constant(make_value<_None>());
            Locate locate(call);
            locate.expr(slot);
            return;
        }
        rvm::Pin    pin(*vm, {value});
        Reifier     r = reifier(call, &prelude);
        FromBuilder convert(*vm, r);
        ExprNode*   made = convert.expr(value);
        if (made == nullptr) {
            error("comptime.splice(): " + convert.reason, call);
            slot = new_constant(make_value<_None>());
            Locate locate(call);
            locate.expr(slot);
            return;
        }
        AllNames all(taken);
        all.expr(made);
        stats.splices += 1;
        slot = made;
        expr(slot);  // the code made is folded, its splices expanded
    }

    StmtNode* pass_at(CommonAttributes const* where) {
        Pass* pass = mod->new_object<Pass>();
        copy_location(pass, where);
        return pass;
    }

    // the bodies: their splice statements are replaced by their code (which is then folded)
    void body(Array<StmtNode*>& stmts) override {
        std::size_t i = 0;
        while (i < stmts.size()) {
            if (expand_splice_stmt(stmts, i)) {
                continue;
            }
            stmt(stmts[i]);
            i += 1;
        }
    }

    // Compile time definitions
    // ------------------------
    // a user function (pure or factory) is called by the expression
    bool calls_user_function(ExprNode* e) {
        ReadNames read;
        read.expr(e);
        for (NameId id: read.names) {
            if (pure_function(id)) {
                return true;
            }
        }
        return false;
    }

    // `X = f(...)`, `X: T = f(...)`, `a, b = f(...)`, a decorated def or class: the value is
    // computed at compile time, the statement becomes the definitions that make it (reify.h)
    bool expand_definition(std::size_t i) {
        if (!options.factories || !options.constants || names.dynamic) {
            return false;
        }
        StmtNode*         s     = mod->body[i];
        ExprNode*         value = nullptr;
        Array<Name*>      targets;
        bool              sequence = false;
        AnnAssign*        annotated = nullptr;
        if (Assign* a = cast<Assign>(s)) {
            if (a->targets.size() != 1) {
                return false;
            }
            value = a->value;
            if (Name* n = cast<Name>(a->targets[0])) {
                targets.push_back(n);
            } else {
                Array<ExprNode*>* elts = nullptr;
                if (TupleExpr* t = cast<TupleExpr>(a->targets[0])) {
                    elts = &t->elts;
                } else if (ListExpr* l = cast<ListExpr>(a->targets[0])) {
                    elts = &l->elts;
                }
                if (elts == nullptr || elts->empty()) {
                    return false;
                }
                for (ExprNode* elt: *elts) {
                    Name* n = cast<Name>(elt);
                    if (n == nullptr) {
                        return false;
                    }
                    targets.push_back(n);
                }
                sequence = true;
            }
        } else if (AnnAssign* a = cast<AnnAssign>(s)) {
            Name* n = cast<Name>(a->target);
            if (n == nullptr || !a->value.has_value() || a->value.value() == nullptr || !a->simple ||
                is_final_annotation(a->annotation)) {
                return false;
            }
            value     = a->value.value();
            annotated = a;
            targets.push_back(n);
        } else if (s->kind == NodeKind::FunctionDef || s->kind == NodeKind::ClassDef) {
            return expand_decorated(i);
        }
        Call* call = cast<Call>(value);
        if (call == nullptr || !calls_user_function(call->func) || !evaluable(call)) {
            return false;
        }

        rvm::TValue result = evaluate_value(call);
        if (result.is_undef()) {
            stats.failures += 1;
            memo[call] = false;  // not evaluated again by the folding
            return false;
        }
        rvm::Pin pin(*vm, {result});
        if (!sequence) {
            // a constant: the folding puts it in place
            ExprNode* cst = to_ast(*vm, result, mod, options.limits, names.is_builtin("frozenset"));
            if (cst != nullptr && mentions_comptime_module(cst)) {
                memo[call] = false;
                return false;
            }
            if (cst != nullptr) {
                if (annotated != nullptr) {
                    replace(annotated->value.value(), cst);
                } else {
                    replace(cast<Assign>(s)->value, cst);
                }
                return false;
            }
        }

        std::vector<rvm::TValue> values;
        if (sequence) {
            if (result.is<rvm::Tuple>()) {
                values = result.as<rvm::Tuple>()->items;
            } else if (result.is<rvm::List>()) {
                values = result.as<rvm::List>()->items;
            }
            if (values.size() != targets.size()) {
                memo[call] = false;
                return false;
            }
        } else {
            values.push_back(result);
        }

        Array<StmtNode*> out;
        Reifier          r = reifier(s, &out);
        r.max_nodes        = options.max_definition_nodes;
        if (annotated != nullptr) {
            AnnAssign* decl  = r.make<AnnAssign>();
            decl->target     = r.name_store(targets[0]->id);
            decl->annotation = annotated->annotation;
            decl->simple     = 1;
            out.push_back(decl);
        }
        for (std::size_t k = 0; k < targets.size(); k++) {
            StringRef const& name = targets[k]->id;
            if (!r.define(name, values[k], out, names.bound_once(name_id(name)))) {
                stats.failures += 1;
                memo[call] = false;
                return false;
            }
        }
        if (!replace_definition(i, out, r)) {
            memo[call] = false;
            return false;
        }
        return true;
    }

    // @decorator def / class: the definition and its decorators run at compile time
    bool expand_decorated(std::size_t i) {
        StmtNode*         s      = mod->body[i];
        FunctionDef*      def    = cast<FunctionDef>(s);
        ClassDef*         cls    = cast<ClassDef>(s);
        Array<Decorator>& decos  = def != nullptr ? def->decorator_list : cls->decorator_list;
        StringRef         name   = def != nullptr ? def->name : cls->name;
        if (decos.empty()) {
            return false;
        }
        bool user = false;
        for (Decorator& deco: decos) {
            if (deco.expr == nullptr || !evaluable(deco.expr)) {
                return false;
            }
            user = user || calls_user_function(deco.expr);
        }
        if (!user || (def != nullptr && !def->type_params.empty()) || (cls != nullptr && !cls->type_params.empty()) ||
            !DefinitionPurity::check(s, names).empty()) {
            return false;
        }
        if (!ensure_vm()) {
            return false;
        }
        rvm::TValue key = vm->str(to_std(name));
        if (cmod->globals->table.find(key) != nullptr) {
            return false;
        }
        // the functions the definition reads (its decorators, the body of a class) are defined
        ReadNames read;
        read.stmt(s);
        for (NameId id: read.names) {
            if (pure_function(id) && !define_functions()) {
                return false;
            }
        }

        // NAME = the definition without its decorators; __ct_result__ = d1(d2(NAME))
        lython::Module tmp;
        if (def != nullptr) {
            FunctionDef* copy = tmp.new_object<FunctionDef>();
            copy_location(copy, def);
            copy->name      = def->name;
            copy->args      = def->args;
            copy->body      = def->body;
            copy->returns   = def->returns;
            copy->async     = def->async;
            copy->docstring = def->docstring;
            tmp.body.push_back(copy);
        } else {
            ClassDef* copy = tmp.new_object<ClassDef>();
            copy_location(copy, cls);
            copy->name      = cls->name;
            copy->bases     = cls->bases;
            copy->keywords  = cls->keywords;
            copy->body      = cls->body;
            copy->docstring = cls->docstring;
            tmp.body.push_back(copy);
        }
        ExprNode* applied = tmp.new_object<Name>();
        cast<Name>(applied)->id  = name;
        cast<Name>(applied)->ctx = ExprContext::Load;
        copy_location(applied, s);
        for (int k = int(decos.size()) - 1; k >= 0; k--) {
            Call* call = tmp.new_object<Call>();
            copy_location(call, decos[k].expr);
            call->func = decos[k].expr;
            call->args.push_back(applied);
            applied = call;
        }
        Name* result = tmp.new_object<Name>();
        result->id   = StringRef(String("__ct_result__"));
        result->ctx  = ExprContext::Store;
        Assign* bind = tmp.new_object<Assign>();
        copy_location(bind, s);
        copy_location(result, s);
        bind->targets.push_back(result);
        bind->value = applied;
        tmp.body.push_back(bind);

        rvm::TValue value = run(tmp, rvm::CompileMode::Exec, true, {"__ct_result__", to_std(name)});
        if (value.is_undef()) {
            stats.failures += 1;
            return false;
        }
        rvm::Pin         pin(*vm, {value});
        Array<StmtNode*> out;
        Reifier          r = reifier(s, &out);
        r.max_nodes        = options.max_definition_nodes;
        if (!r.define(name, value, out, names.bound_once(name_id(name)))) {
            stats.failures += 1;
            return false;
        }
        return replace_definition(i, out, r);
    }

    bool replace_definition(std::size_t i, Array<StmtNode*>& out, Reifier const& r) {
        if (out.empty() || r.made_nodes > options.max_definition_nodes) {
            stats.failures += 1;
            return false;
        }
        stats.definitions += 1;
        mod->body.erase(mod->body.begin() + i);
        mod->body.insert(mod->body.begin() + i, out.begin(), out.end());
        return true;
    }

    // the module level imports of the comptime module
    void scan_imports() {
        for (StmtNode* s: mod->body) {
            if (Import* imp = cast<Import>(s)) {
                for (Alias& alias: imp->names) {
                    if (to_std(alias.name) != "comptime") {
                        continue;
                    }
                    StringRef bound = alias.asname.has_value() ? alias.asname.value() : alias.name;
                    // bound once (in a module that changes its namespace too: the splices are
                    // compile time code, their names are the ones of the imports)
                    if (names.count(name_id(bound)) == 1 && options.names) {
                        comptime_modules.insert(name_id(bound));
                        comptime_bindings.push_back({to_std(bound), ""});
                    }
                }
            }
            if (ImportFrom* imp = cast<ImportFrom>(s)) {
                bool relative = imp->level.has_value() && imp->level.value() > 0;
                if (relative || !imp->module.has_value() || to_std(imp->module.value()) != "comptime") {
                    continue;
                }
                for (Alias& alias: imp->names) {
                    std::string member = to_std(alias.name);
                    StringRef   bound  = alias.asname.has_value() ? alias.asname.value() : alias.name;
                    if (member != "*" && names.count(name_id(bound)) == 1 && options.names) {
                        comptime_members[name_id(bound)] = member;
                        comptime_bindings.push_back({to_std(bound), member});
                    }
                }
            }
        }
    }

    // the statements the code made needs, put at `pos` of the module body: how many
    std::size_t flush_prelude(std::size_t pos) {
        std::size_t n = prelude.size();
        if (n > 0) {
            mod->body.insert(mod->body.begin() + pos, prelude.begin(), prelude.end());
            prelude.clear();
        }
        return n;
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
            NameId                      id = name_id(def->name);
            std::function<bool(NameId)> ok = [&](NameId name) { return global_ok(id, name); };
            std::string                 reason  = FunctionPurity::check(def, names, ok);
            bool                        factory = false;
            if (!reason.empty() && (options.factories || options.splices)) {
                // a factory may read the attributes of the functions it uses: they are made as
                // the program makes them (not the functions with annotations)
                std::function<bool(NameId)> factory_ok = [&](NameId name) {
                    return global_ok(id, name) && !(name != id && pure_function(name) && annotated(name));
                };
                reason  = FactoryPurity::check(def, names, factory_ok);
                factory = reason.empty();
            }
            if (reason.empty()) {
                function_index[id] = functions.size();
                functions.push_back(def);
                stats.functions += 1;
                if (factory) {
                    factories.insert(id);
                    stats.factories += 1;
                }
            }
        }
    }

    void fold() {
        names.analyse(mod);
        if (!options.names) {
            names.dynamic = true;  // no name is resolved
        }
        scan_imports();
        bool splicing = options.splices && !comptime_bindings.empty();
        if (!options.constants && !splicing) {
            return;
        }
        if (splicing || options.factories) {
            sources.add(mod->body);
            AllNames all(taken);
            all.body(mod->body);
            for (auto const& binding: names.bindings) {
                taken.insert(binding.first);
            }
        }
        std::size_t i = 0;
        while (i < mod->body.size()) {
            StmtNode* s = mod->body[i];
            top         = s;
            if (expand_splice_stmt(mod->body, i) || expand_definition(i)) {
                i += flush_prelude(i);
                continue;  // the statements made are folded
            }
            stmt(s);
            top_level(s);
            i += 1 + flush_prelude(i);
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
