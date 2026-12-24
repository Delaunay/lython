//
// Exception groups (PEP 654): BaseExceptionGroup / ExceptionGroup and the semantics of except*
//
// A group is an exception instance with read only `message` and `exceptions` (a tuple)
// attributes (kept in its ExcState), its `args` are the arguments of the constructor (python
// keeps them as given)
//

#include "rvm/object.h"
#include "rvm/vm.h"

#include <algorithm>
#include <unordered_set>

namespace lython {
namespace rvm {

namespace {

TValue obj(GCObject* o) { return TValue::object(o); }

// the receiver of a method: bound, or the first argument (BaseExceptionGroup.split(eg, E))
struct Method {
    Method(VM& vm, TValue bound, CallArgs const& args, const char* name, Class* cls) {
        pos = args.pos;
        n   = args.npos;
        if (bound.is_undef()) {
            if (n == 0) {
                vm.raise(vm.b.TypeError,
                         std::string("descriptor '") + name + "' of '" + cls->name +
                             "' object needs an argument");
            }
            self = pos[0];
            pos += 1;
            n -= 1;
        } else {
            self = bound;
        }
        if (!vm.isinstance(self, cls)) {
            vm.raise(vm.b.TypeError,
                     std::string("descriptor '") + name + "' requires a '" + cls->name +
                         "' object but received a '" + vm.type_name(self) + "'");
        }
    }
    void count(VM& vm, const char* name, int expected) const {
        if (n != expected) {
            vm.raise(vm.b.TypeError,
                     std::string(name) + " expected " + std::to_string(expected) +
                         " argument, got " + std::to_string(n));
        }
    }

    TValue        self;
    TValue const* pos = nullptr;
    int           n   = 0;
};

TValue attr(VM& vm, TValue exc, const char* name) {
    if (!exc.is<Instance>()) {
        return TValue::undef();
    }
    TValue* value = exc.as<Instance>()->attrs().find_str(vm.intern(name));
    return value != nullptr ? *value : TValue::undef();
}

// the message / exceptions of a group (undef when it is not one)
TValue group_message(TValue group) {
    if (!group.is<Instance>() || !group.as<Instance>()->exc) {
        return TValue::undef();
    }
    return group.as<Instance>()->exc->message;
}

std::vector<TValue> const& group_exceptions(VM& vm, TValue group) {
    static std::vector<TValue> const empty;
    if (!group.is<Instance>() || !group.as<Instance>()->exc) {
        return empty;
    }
    TValue excs = group.as<Instance>()->exc->exceptions;
    return excs.is<Tuple>() ? excs.as<Tuple>()->items : empty;
}

bool is_exception_class(VM& vm, TValue v) {
    return v.is<Class>() && vm.issubclass(v.as<Class>(), vm.b.BaseException);
}

// python's PySequence_Check: list, tuple, str, bytes, range or an object with __getitem__
// that is not a mapping
bool is_sequence(VM& vm, TValue v) {
    if (v.is<List>() || v.is<Tuple>() || v.is<String>() || v.is<Bytes>() || v.is<Range>()) {
        return true;
    }
    if (v.is<Dict>() || v.is<Set>()) {
        return false;
    }
    TValue method;
    return v.is<Instance>() && vm.special(v, vm.intern("__getitem__"), method);
}

// how split / subgroup / except* select the exceptions of a group
struct Matcher {
    enum Kind {
        Type,       // an exception class or a tuple of them
        Predicate,  // a callable taking the exception
        Leaves,     // the leaf exceptions of a set (the groups never match)
    } kind;
    TValue                              value;
    std::unordered_set<GCObject const*> leaves;
};

Matcher make_matcher(VM& vm, TValue cond) {
    Matcher m;
    m.value = cond;
    if (is_exception_class(vm, cond)) {
        m.kind = Matcher::Type;
        return m;
    }
    if (cond.is<Tuple>()) {
        auto const& items = cond.as<Tuple>()->items;
        if (std::all_of(
                items.begin(), items.end(), [&](TValue v) { return is_exception_class(vm, v); })) {
            m.kind = Matcher::Type;
            return m;
        }
    }
    TValue call;
    bool   callable = cond.is<Closure>() || cond.is<Native>() || cond.is<BoundMethod>() ||
                    (cond.is<Instance>() && vm.special(cond, vm.intern("__call__"), call));
    if (callable && !cond.is<Class>()) {
        m.kind = Matcher::Predicate;
        return m;
    }
    vm.raise(vm.b.TypeError, "expected a function, exception type or tuple of exception types");
}

bool matches(VM& vm, Matcher const& m, TValue exc) {
    switch (m.kind) {
    case Matcher::Type: return vm.isinstance_any(exc, m.value);
    case Matcher::Predicate: return vm.truthy(vm.call(m.value, {exc}));
    case Matcher::Leaves:
        return !vm.isinstance(exc, vm.b.BaseExceptionGroup) && exc.is_obj() &&
               m.leaves.count(exc.o) > 0;
    }
    return false;
}

// eg.derive(excs) with the metadata of eg (python's exceptiongroup_subset)
TValue subset(VM& vm, TValue group, std::vector<TValue> const& excs) {
    TValue derive = vm.getattr(group, vm.intern("derive"));
    TValue result = vm.call(derive, {obj(vm.new_list(excs))});
    if (!vm.isinstance(result, vm.b.BaseExceptionGroup)) {
        vm.raise(vm.b.TypeError, "derive must return an instance of BaseExceptionGroup");
    }
    ExcState& from = vm.exc_state(group.as<Instance>());
    ExcState& to   = vm.exc_state(result.as<Instance>());
    to.traceback   = from.traceback;
    to.context     = from.context;
    to.cause       = from.cause;
    // python sets the cause with PyException_SetCause, which also sets __suppress_context__
    to.suppress_context = true;
    TValue notes = attr(vm, group, "__notes__");
    if (!notes.is_undef()) {
        if (!is_sequence(vm, notes)) {
            vm.raise(vm.b.TypeError, "Cannot add non-sequence notes");
        }
        result.as<Instance>()->attrs().set(vm.str("__notes__"),
                                           obj(vm.new_list(vm.to_vector(notes))));
    }
    return result;
}

// python's exceptiongroup_split_recursive: match / rest are undef when empty
void split(VM& vm, TValue exc, Matcher const& m, bool want_rest, TValue& match, TValue& rest) {
    match = TValue::undef();
    rest  = TValue::undef();
    if (matches(vm, m, exc)) {
        match = exc;
        return;
    }
    if (!vm.isinstance(exc, vm.b.BaseExceptionGroup)) {
        if (want_rest) {
            rest = exc;
        }
        return;
    }

    std::vector<TValue> match_list;
    std::vector<TValue> rest_list;
    PinVector           pin_match(vm, match_list);
    PinVector           pin_rest(vm, rest_list);
    std::vector<TValue> excs = group_exceptions(vm, exc);
    PinVector           pin_excs(vm, excs);
    for (TValue const& e: excs) {
        TValue m_part, r_part;
        split(vm, e, m, want_rest, m_part, r_part);
        if (!m_part.is_undef()) {
            match_list.push_back(m_part);
        }
        if (!r_part.is_undef()) {
            rest_list.push_back(r_part);
        }
    }
    if (!match_list.empty()) {
        match = subset(vm, exc, match_list);
    }
    Pin pin(vm, {match});
    if (want_rest && !rest_list.empty()) {
        rest = subset(vm, exc, rest_list);
    }
}

TValue or_none(TValue v) { return v.is_undef() ? TValue::none() : v; }

void collect_leaves(VM& vm, TValue exc, std::unordered_set<GCObject const*>& leaves) {
    if (exc.is_none() || exc.is_undef()) {
        return;
    }
    if (vm.isinstance(exc, vm.b.BaseExceptionGroup)) {
        for (TValue const& e: group_exceptions(vm, exc)) {
            collect_leaves(vm, e, leaves);
        }
    } else if (exc.is_obj()) {
        leaves.insert(exc.o);
    }
}

// Natives
// -------

// BaseExceptionGroup.__new__(cls, message, exceptions)
TValue eg_new(VM& vm, TValue, CallArgs const& args) {
    if (args.npos == 0 || !args[0].is<Class>()) {
        vm.raise(vm.b.TypeError, "BaseExceptionGroup.__new__(X): X is not a type object");
    }
    Class* cls = args[0].as<Class>();
    if (!vm.issubclass(cls, vm.b.BaseExceptionGroup)) {
        vm.raise(vm.b.TypeError,
                 "BaseExceptionGroup.__new__(" + cls->name + "): " + cls->name +
                     " is not a subtype of BaseExceptionGroup");
    }
    CallArgs rest = args;
    rest.pos += 1;
    rest.npos -= 1;
    return vm.new_exception_group(cls, rest);
}

// BaseExceptionGroup.__init__(self, *args): no keywords, args = the arguments
TValue eg_init(VM& vm, TValue bound, CallArgs const& args) {
    TValue        self = bound.is_undef() ? (args.npos > 0 ? args[0] : TValue::none()) : bound;
    TValue const* pos  = args.pos + (bound.is_undef() ? 1 : 0);
    int           n    = args.npos - (bound.is_undef() ? 1 : 0);
    if (args.nkw > 0) {
        vm.raise(vm.b.TypeError, vm.class_of(self)->name + "() takes no keyword arguments");
    }
    if (self.is<Instance>()) {
        vm.set_exc_args(self, std::vector<TValue>(pos, pos + n));
    }
    return TValue::none();
}

// str(eg): "message (2 sub-exceptions)"
TValue eg_str(VM& vm, TValue bound, CallArgs const& args) {
    Method      m(vm, bound, args, "__str__", vm.b.BaseExceptionGroup);
    TValue      message = group_message(m.self);
    std::size_t count   = group_exceptions(vm, m.self).size();
    std::string text    = message.is<String>() ? message.as<String>()->data : "";
    return vm.str(text + " (" + std::to_string(count) + " sub-exception" + (count == 1 ? "" : "s") +
                  ")");
}

TValue eg_derive(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "derive", vm.b.BaseExceptionGroup);
    m.count(vm, "derive", 1);
    TValue message = group_message(m.self);
    return vm.call(obj(vm.b.BaseExceptionGroup), {or_none(message), m.pos[0]});
}

TValue eg_get_message(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "message", vm.b.BaseExceptionGroup);
    TValue message = group_message(m.self);
    return message.is_undef() ? TValue::none() : message;
}

TValue eg_get_exceptions(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "exceptions", vm.b.BaseExceptionGroup);
    TValue excs = m.self.as<Instance>()->exc ? m.self.as<Instance>()->exc->exceptions : TValue::undef();
    return excs.is_undef() ? TValue::object(vm.new_tuple()) : excs;
}

TValue eg_readonly(VM& vm, TValue bound, CallArgs const& args) {
    vm.raise(vm.b.AttributeError, "readonly attribute");
}

TValue eg_split(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "split", vm.b.BaseExceptionGroup);
    m.count(vm, "split", 1);
    Matcher matcher = make_matcher(vm, m.pos[0]);
    TValue  match, rest;
    split(vm, m.self, matcher, true, match, rest);
    return obj(vm.new_tuple({or_none(match), or_none(rest)}));
}

TValue eg_subgroup(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "subgroup", vm.b.BaseExceptionGroup);
    m.count(vm, "subgroup", 1);
    Matcher matcher = make_matcher(vm, m.pos[0]);
    TValue  match, rest;
    split(vm, m.self, matcher, false, match, rest);
    return or_none(match);
}

}  // namespace

TValue VM::new_exception_group(Class* cls, CallArgs const& args) {
    if (args.npos != 2) {
        raise(b.TypeError,
              "BaseExceptionGroup.__new__() takes exactly 2 arguments (" +
                  std::to_string(args.npos) + " given)");
    }
    TValue message = args[0];
    TValue excs    = args[1];
    if (!message.is<String>()) {
        raise(b.TypeError,
              "BaseExceptionGroup.__new__() argument 1 must be str, not " + type_name(message));
    }
    if (!is_sequence(*this, excs)) {
        raise(b.TypeError, "second argument (exceptions) must be a sequence");
    }
    std::vector<TValue> items = to_vector(excs);
    if (items.empty()) {
        raise(b.ValueError, "second argument (exceptions) must be a non-empty sequence");
    }
    bool nested_base = false;
    for (std::size_t i = 0; i < items.size(); i++) {
        if (!isinstance(items[i], b.BaseException)) {
            raise(b.ValueError,
                  "Item " + std::to_string(i) +
                      " of second argument (exceptions) is not an exception");
        }
        nested_base = nested_base || !isinstance(items[i], b.Exception);
    }
    if (cls == b.BaseExceptionGroup) {
        // a group of Exceptions is an ExceptionGroup
        if (!nested_base) {
            cls = b.ExceptionGroup;
        }
    } else if (issubclass(cls, b.Exception) && nested_base) {
        if (cls == b.ExceptionGroup) {
            raise(b.TypeError, "Cannot nest BaseExceptions in an ExceptionGroup");
        }
        raise(b.TypeError, "Cannot nest BaseExceptions in '" + cls->name + "'");
    }

    Instance* inst = alloc<Instance>();
    inst->cls      = cls;
    TValue    result = TValue::object(inst);
    Pin       pin(*this, {result});
    ExcState& st     = exc_state(inst);
    st.args          = TValue::object(new_tuple({message, excs}));
    st.message       = message;
    st.exceptions    = TValue::object(new_tuple(std::move(items)));
    return result;
}

// except* T: the part of `rest` matching T (python's _PyEval_ExceptionGroupMatch)
void VM::except_star_match(TValue type, TValue& rest, TValue& match) {
    // the types are checked even when there is nothing left to match
    std::vector<TValue> types;
    if (type.is<Tuple>()) {
        types = type.as<Tuple>()->items;
    } else {
        types.push_back(type);
    }
    for (TValue const& t: types) {
        if (!is_exception_class(*this, t)) {
            raise(b.TypeError,
                  "catching classes that do not inherit from BaseException is not allowed");
        }
    }
    for (TValue const& t: types) {
        if (issubclass(t.as<Class>(), b.BaseExceptionGroup)) {
            raise(b.TypeError,
                  "catching ExceptionGroup with except* is not allowed. Use except instead.");
        }
    }

    match = TValue::none();
    if (rest.is_none()) {
        return;
    }
    if (isinstance_any(rest, type)) {
        // a naked exception is wrapped in a group
        if (isinstance(rest, b.BaseExceptionGroup)) {
            match = rest;
        } else {
            match = call(TValue::object(b.BaseExceptionGroup),
                         {str(""), TValue::object(new_tuple({rest}))});
        }
        rest = TValue::none();
        return;
    }
    if (isinstance(rest, b.BaseExceptionGroup)) {
        TValue pair = call(getattr(rest, intern("split")), {type});
        if (!pair.is<Tuple>()) {
            raise(b.TypeError,
                  class_of(rest)->name + ".split must return a tuple, not " + type_name(pair));
        }
        if (pair.as<Tuple>()->items.size() != 2) {
            raise(b.TypeError,
                  class_of(rest)->name + ".split must return a 2-tuple, got tuple of size " +
                      std::to_string(pair.as<Tuple>()->items.size()));
        }
        match = pair.as<Tuple>()->items[0];
        rest  = pair.as<Tuple>()->items[1];
    }
}

// the exception leaving a try with except* handlers, None if there is none
// (python's _PyExc_PrepReraiseStar): `raised` are the exceptions raised by the handlers,
// `reraised` the groups they re-raised (raise / raise e), `rest` the unmatched part of `orig`
TValue VM::except_star_reraise(TValue orig, List* raised, List* reraised, TValue rest) {
    if (!isinstance(orig, b.BaseExceptionGroup)) {
        // a naked exception: at most one handler ran
        if (!raised->items.empty()) {
            return raised->items[0];
        }
        if (!reraised->items.empty()) {
            return reraised->items[0];
        }
        return rest;
    }

    // the re-raised exceptions keep the structure of the original group
    Matcher m;
    m.kind = Matcher::Leaves;
    for (TValue const& e: reraised->items) {
        collect_leaves(*this, e, m.leaves);
    }
    collect_leaves(*this, rest, m.leaves);

    TValue reraised_eg = TValue::undef();
    if (!m.leaves.empty()) {
        TValue unused;
        split(*this, orig, m, false, reraised_eg, unused);
    }

    std::vector<TValue> result = raised->items;
    if (result.empty()) {
        return or_none(reraised_eg);
    }
    if (!reraised_eg.is_undef()) {
        result.push_back(reraised_eg);
    }
    if (result.size() == 1) {
        return result[0];
    }
    return call(TValue::object(b.BaseExceptionGroup),
                {str(""), TValue::object(new_list(std::move(result)))});
}

// the traceback of an exception group: its sub-exceptions are shown in boxes (a port of
// python's TracebackException.format, without the tracebacks and chains of the sub-exceptions)
namespace {
struct GroupPrintContext {
    int  depth      = 0;
    bool need_close = false;

    std::string indent() const { return std::string(std::size_t(2 * depth), ' '); }

    void emit(std::string& out, std::string const& line, char margin = '|') const {
        out += indent();
        if (depth > 0) {
            out += margin;
            out += ' ';
        }
        out += line + "\n";
    }
};

void format_group(VM&                             vm,
                  TValue                          exc,
                  std::vector<std::string> const* entries,
                  GroupPrintContext&              ctx,
                  std::string&                    out) {
    int const max_depth = 10;
    int const max_width = 15;
    if (!vm.isinstance(exc, vm.b.BaseExceptionGroup)) {
        ctx.emit(out, vm.format_exception(exc));
        return;
    }
    if (ctx.depth > max_depth) {
        ctx.emit(out, "... (max_group_depth is " + std::to_string(max_depth) + ")");
        return;
    }
    bool toplevel = ctx.depth == 0;
    if (toplevel) {
        ctx.depth += 1;
    }
    if (entries != nullptr) {
        ctx.emit(out, "Exception Group Traceback (most recent call last):", toplevel ? '+' : '|');
        for (std::string const& entry: *entries) {
            ctx.emit(out, entry);
        }
    }
    ctx.emit(out, vm.format_exception(exc));

    std::vector<TValue> const& excs = group_exceptions(vm, exc);
    int                        num  = int(excs.size());
    int                        n    = num <= max_width ? num : max_width + 1;
    ctx.need_close                  = false;
    for (int i = 0; i < n; i++) {
        bool last = i == n - 1;
        if (last) {
            ctx.need_close = true;
        }
        bool        truncated = i >= max_width;
        std::string title     = truncated ? "..." : std::to_string(i + 1);
        out += ctx.indent() + (i == 0 ? "+-" : "  ") + "+---------------- " + title +
               " ----------------\n";
        ctx.depth += 1;
        if (!truncated) {
            format_group(vm, excs[std::size_t(i)], nullptr, ctx, out);
        } else {
            int remaining = num - max_width;
            ctx.emit(out,
                     "and " + std::to_string(remaining) + " more exception" +
                         (remaining > 1 ? "s" : ""));
        }
        if (last && ctx.need_close) {
            out += ctx.indent() + "+------------------------------------\n";
            ctx.need_close = false;
        }
        ctx.depth -= 1;
    }
    if (toplevel) {
        ctx.depth = 0;
    }
}
}  // namespace

std::string VM::format_exception_group(TValue exc, std::vector<std::string> const& entries) {
    GroupPrintContext ctx;
    std::string       out;
    format_group(*this, exc, &entries, ctx, out);
    return out;
}

void VM::init_exception_groups() {
    b.BaseExceptionGroup             = new_class("BaseExceptionGroup", {b.BaseException});
    b.BaseExceptionGroup->is_builtin = true;
    builtins->table.set(str("BaseExceptionGroup"), TValue::object(b.BaseExceptionGroup));

    b.ExceptionGroup             = new_class("ExceptionGroup", {b.BaseExceptionGroup, b.Exception});
    b.ExceptionGroup->is_builtin = true;
    builtins->table.set(str("ExceptionGroup"), TValue::object(b.ExceptionGroup));

    Native* native       = new_native("__new__", eg_new, TValue::object(b.BaseExceptionGroup));
    native->keywords     = "*";
    native->owner        = "BaseExceptionGroup";
    StaticMethod* method = alloc<StaticMethod>();
    method->fn           = TValue::object(native);
    b.BaseExceptionGroup->dict.set(str("__new__"), TValue::object(method));

    def(b.BaseExceptionGroup, "__init__", eg_init, "*");
    def(b.BaseExceptionGroup, "__str__", eg_str);
    def(b.BaseExceptionGroup, "derive", eg_derive);
    def(b.BaseExceptionGroup, "split", eg_split);
    def(b.BaseExceptionGroup, "subgroup", eg_subgroup);
    // message and exceptions are read only (python's member descriptors)
    for (const char* name: {"message", "exceptions"}) {
        Native* get    = new_native(name, name[0] == 'm' ? eg_get_message : eg_get_exceptions);
        get->owner     = "BaseExceptionGroup";
        Native* ro     = new_native(name, eg_readonly);
        Property* prop = alloc<Property>();
        prop->fget     = TValue::object(get);
        prop->fset     = TValue::object(ro);
        prop->fdel     = TValue::object(ro);
        b.BaseExceptionGroup->dict.set(str(name), TValue::object(prop));
    }
}

}  // namespace rvm
}  // namespace lython
