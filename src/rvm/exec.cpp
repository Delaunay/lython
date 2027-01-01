//
// compile(), exec(), eval(), the SyntaxError exceptions, sys.displayhook and the assert the
// lowering makes (`__builtin_assert_fail`)
//
// The source is compiled by compile_code (compiler.h) like an imported module, without
// semantic analysis: the names are resolved at run time. The module level variables of the
// code are names of its namespace (CompileOptions::namespace_scope, python's LOAD_NAME /
// STORE_NAME): the code runs with a locals dict distinct from its globals, the functions and
// classes it defines are bound to its globals (their __module__ is globals['__name__']).
//
// exec / eval are GC safe natives: the code they run collects like any other.
//

#include "rvm/compiler.h"
#include "rvm/object.h"
#include "rvm/vm.h"

namespace lython {
namespace rvm {

namespace {

TValue obj(GCObject* o) { return TValue::object(o); }

const char* const SYNTAX_ATTRS[] = {"msg",  "filename",   "lineno",     "offset",
                                    "text", "end_lineno", "end_offset", "print_file_and_line"};

// the frame of the python code calling the builtin
Frame* calling_frame(VM& vm) { return vm.frames.empty() ? nullptr : vm.frames.back(); }

// the text of a source argument: str or bytes (utf-8)
bool source_text(VM& vm, TValue v, std::string& out) {
    v = vm.plain(v);
    if (v.is<String>()) {
        out = v.as<String>()->data;
        return true;
    }
    if (v.is<Bytes>()) {
        out = v.as<Bytes>()->data;
        return true;
    }
    return false;
}

// compile `code` or raise its SyntaxError
Proto* compile_or_raise(VM& vm, std::string const& code, CompileOptions const& options) {
    if (code.find('\0') != std::string::npos) {
        TValue exc = vm.call(obj(vm.b.SyntaxError), {vm.str("source code string cannot contain null bytes")});
        vm.raise_value(exc);
    }
    SyntaxErrorInfo error;
    Proto*          proto = compile_code(vm, code, options, error);
    if (proto == nullptr) {
        vm.raise_syntax_error(error);
    }
    return proto;
}

// the code of exec / eval: a code object or a source compiled in `mode`
Proto* code_arg(VM& vm, TValue source, const char* fname, CompileMode mode) {
    if (source.is<Proto>()) {
        return source.as<Proto>();
    }
    std::string text;
    if (!source_text(vm, source, text)) {
        vm.raise(vm.b.TypeError, std::string(fname) + "() arg 1 must be a string, bytes or code object");
    }
    if (mode == CompileMode::Eval) {
        // eval() ignores the leading spaces and tabs of a string (not compile())
        std::size_t start = text.find_first_not_of(" \t");
        text              = start == std::string::npos ? "" : text.substr(start);
    }
    CompileOptions options;
    options.filename        = "<string>";
    options.mode            = mode;
    options.namespace_scope = true;
    options.fold_names      = false;  // the globals and the builtins are given when it runs
    return compile_or_raise(vm, text, options);
}

// exec / eval: run `code` with the globals and locals given (default: the caller's ones)
TValue run_code(VM& vm, CallArgs const& args, const char* fname, CompileMode mode) {
    if (args.npos < 1 || args.npos > 3) {
        vm.raise(vm.b.TypeError, std::string(fname) + " expected " +
                                     (args.npos < 1 ? "at least 1 argument" : "at most 3 arguments") + ", got " +
                                     std::to_string(args.npos));
    }
    TValue globals_arg = args.npos > 1 ? args[1] : TValue::none();
    TValue locals_arg  = args.npos > 2 ? args[2] : TValue::none();
    if (TValue const* v = args.keyword("globals")) {
        globals_arg = *v;
    }
    if (TValue const* v = args.keyword("locals")) {
        locals_arg = *v;
    }
    if (TValue const* v = args.keyword("closure")) {
        if (!v->is_none()) {
            vm.raise(vm.b.TypeError, "closure can only be used when source is a code object with free variables");
        }
    }

    if (!globals_arg.is_none() && !globals_arg.is<Dict>()) {
        vm.raise(vm.b.TypeError, std::string(fname) + "() globals must be a dict, not " + vm.type_name(globals_arg));
    }
    if (!locals_arg.is_none() && !locals_arg.is<Dict>()) {
        TValue getitem;
        if (vm.special(locals_arg, vm.intern("__getitem__"), getitem)) {
            // python accepts any mapping
            vm.raise(vm.b.TypeError, std::string(fname) + "() locals must be a dict in lython, not " +
                                         vm.type_name(locals_arg));
        }
        vm.raise(vm.b.TypeError, "locals must be a mapping or None, not " + vm.type_name(locals_arg));
    }

    Dict* globals = nullptr;
    Dict* locals  = nullptr;
    if (globals_arg.is_none()) {
        Frame* frame = calling_frame(vm);
        if (frame == nullptr || frame->globals == nullptr) {
            vm.raise(vm.b.TypeError, std::string(fname) + "() must be given globals: there is no calling frame");
        }
        globals = frame->globals;
        if (locals_arg.is_none()) {
            TValue frame_ns = frame_locals(vm, frame);
            locals          = frame_ns.is<Dict>() ? frame_ns.as<Dict>() : globals;
        }
    } else {
        globals = globals_arg.as<Dict>();
    }
    if (locals == nullptr) {
        locals = locals_arg.is_none() ? globals : locals_arg.as<Dict>();
    }

    // the builtins of the code (python's are the ones of the calling frame, a dict)
    if (globals->table.find_str(vm.intern("__builtins__")) == nullptr) {
        globals->table.set(vm.str("__builtins__"), obj(vm.builtins));
    }

    Pin    pin(vm, {obj(globals), obj(locals)});
    Proto* code = code_arg(vm, args[0], fname, mode);
    pin.add(obj(code));
    if (!code->upvals.empty()) {
        vm.raise(vm.b.TypeError, std::string("code object passed to ") + fname + "() may not contain free variables");
    }
    if (!code->is_module && (code->nargs > 0 || code->nkwonly > 0 || code->has_vararg || code->has_kwarg)) {
        vm.raise(vm.b.TypeError, std::string("code object passed to ") + fname + "() takes arguments");
    }

    Closure* fn = vm.new_closure(code, globals);
    pin.add(obj(fn));
    if (code->uses_ns) {
        return vm.call_rooted(obj(fn), {obj(locals)});
    }
    return vm.call_rooted(obj(fn), {});
}

// exec(source, globals=None, locals=None, *, closure=None)
TValue fn_exec(VM& vm, TValue, CallArgs const& args) {
    GCSafe safe(vm);
    run_code(vm, args, "exec", CompileMode::Exec);
    return TValue::none();
}

// eval(source, globals=None, locals=None)
TValue fn_eval(VM& vm, TValue, CallArgs const& args) {
    GCSafe safe(vm);
    return run_code(vm, args, "eval", CompileMode::Eval);
}

// compile(source, filename, mode, flags=0, dont_inherit=False, optimize=-1): a code object.
// The flags (__future__ features, PyCF_*), dont_inherit are ignored, there is no ast output
// (PyCF_ONLY_AST). `optimize` is honoured: -1 (the default) takes the level of the VM
// (VM::optimize, what the code of the program is compiled at), 0 and above compile the source at
// that level (1 strips the asserts, `__debug__` is false)
TValue fn_compile(VM& vm, TValue, CallArgs const& args) {
    const char* const names[] = {"source", "filename", "mode", "flags", "dont_inherit", "optimize"};
    TValue            values[6];
    for (TValue& v: values) {
        v = TValue::undef();
    }
    if (args.npos > 6) {
        vm.raise(vm.b.TypeError, "compile() takes at most 6 arguments (" + std::to_string(args.npos) + " given)");
    }
    for (int i = 0; i < args.npos; i++) {
        values[i] = args[i];
    }
    for (int i = 0; i < 6; i++) {
        if (TValue const* v = args.keyword(names[i])) {
            if (!values[i].is_undef()) {
                vm.raise(vm.b.TypeError, std::string("argument for compile() given by name ('") + names[i] +
                                             "') and position (" + std::to_string(i + 1) + ")");
            }
            values[i] = *v;
        }
    }
    for (int i = 0; i < 3; i++) {
        if (values[i].is_undef()) {
            vm.raise(vm.b.TypeError, std::string("compile() missing required argument '") + names[i] + "' (pos " +
                                         std::to_string(i + 1) + ")");
        }
    }

    std::string text;
    if (!source_text(vm, values[0], text)) {
        vm.raise(vm.b.TypeError, "compile() arg 1 must be a string, bytes or AST object");
    }
    std::string filename;
    TValue      file = vm.plain(values[1]);
    if (file.is<String>()) {
        filename = file.as<String>()->data;
    } else if (file.is<Bytes>()) {
        filename = file.as<Bytes>()->data;
    } else {
        TValue fspath;
        if (!vm.special(file, vm.intern("__fspath__"), fspath)) {
            vm.raise(vm.b.TypeError, "expected str, bytes or os.PathLike object, not " + vm.type_name(file));
        }
        TValue path = vm.plain(vm.call(fspath, {}));
        if (!path.is<String>()) {
            vm.raise(vm.b.TypeError, "expected str, bytes or os.PathLike object, not " + vm.type_name(path));
        }
        filename = path.as<String>()->data;
    }
    TValue mode_arg = vm.plain(values[2]);
    if (!mode_arg.is<String>()) {
        vm.raise(vm.b.TypeError, "compile() argument 'mode' must be str, not " + vm.type_name(mode_arg));
    }
    std::string const& mode_name = mode_arg.as<String>()->data;
    CompileOptions     options;
    options.fold_names = false;  // run by exec / eval with any globals
    if (mode_name == "exec") {
        options.mode = CompileMode::Exec;
    } else if (mode_name == "eval") {
        options.mode = CompileMode::Eval;
    } else if (mode_name == "single") {
        options.mode = CompileMode::Single;
    } else if (mode_name == "func_type") {
        vm.raise(vm.b.ValueError, "compile() mode 'func_type' requires flag PyCF_ONLY_AST");
    } else {
        vm.raise(vm.b.ValueError, "compile() mode must be 'exec', 'eval' or 'single'");
    }
    if (!values[3].is_undef()) {
        TValue flags = vm.plain(values[3]);
        if (!flags.is_integral()) {
            vm.raise(vm.b.TypeError, "'" + vm.type_name(flags) + "' object cannot be interpreted as an integer");
        }
        int64_t const PyCF_ONLY_AST = 0x400;
        if (flags.as_int() & PyCF_ONLY_AST) {
            vm.raise(vm.b.ValueError, "compile(): PyCF_ONLY_AST is not supported (there is no ast module)");
        }
    }
    // optimize=-1: the level of the VM, the one the rest of the program is compiled at
    if (!values[5].is_undef()) {
        TValue level = vm.plain(values[5]);
        if (!level.is_integral()) {
            vm.raise(vm.b.TypeError, "'" + vm.type_name(level) + "' object cannot be interpreted as an integer");
        }
        int64_t const given = level.as_int();
        if (given < -1) {
            vm.raise(vm.b.ValueError, "optimize must be -1 or greater");
        }
        options.optimize = int(given);
    }
    options.filename        = filename;
    options.namespace_scope = true;
    // the tracebacks read the lines of a real file from the disk, like python's linecache
    options.register_source = false;
    return obj(compile_or_raise(vm, text, options));
}

// SyntaxError(msg, (filename, lineno, offset, text, end_lineno, end_offset))
TValue syntax_error_init(VM& vm, TValue bound, CallArgs const& args) {
    TValue self = bound;
    TValue const* pos = args.pos;
    int n = args.npos;
    if (self.is_undef()) {
        if (n == 0) {
            vm.raise(vm.b.TypeError, "__init__() needs an argument");
        }
        self = pos[0];
        pos += 1;
        n -= 1;
    }
    if (!self.is<Instance>()) {
        return TValue::none();
    }
    vm.set_exc_args(self, std::vector<TValue>(pos, pos + n));
    HashTable& attrs = self.as<Instance>()->attrs();
    if (n >= 1) {
        attrs.set(vm.str("msg"), pos[0]);
    }
    if (n == 2) {
        std::vector<TValue> info = vm.to_vector(pos[1]);
        if (info.size() < 4 || info.size() > 6) {
            vm.raise(vm.b.IndexError, "tuple index out of range");
        }
        for (std::size_t i = 0; i < info.size(); i++) {
            attrs.set(vm.str(SYNTAX_ATTRS[i + 1]), info[i]);
        }
    }
    return TValue::none();
}

// an attribute of a SyntaxError instance (its class default: None)
TValue syntax_attr(VM& vm, TValue exc, const char* name) {
    TValue value;
    if (!vm.try_getattr(exc, vm.intern(name), value)) {
        return TValue::none();
    }
    return value;
}

// str(SyntaxError): `msg (file, line N)` (python's SyntaxError_str: the base name of the file)
TValue syntax_error_str(VM& vm, TValue bound, CallArgs const& args) {
    TValue self = bound.is_undef() ? (args.npos > 0 ? args[0] : TValue::none()) : bound;
    TValue msg  = syntax_attr(vm, self, "msg");
    std::string text = msg.is_none() ? "None" : vm.to_str(msg);
    if (msg.is_none()) {
        // python: str(self.msg), the args when there is no msg
        text = vm.exception_str(self);
    }
    TValue      filename = syntax_attr(vm, self, "filename");
    TValue      lineno   = syntax_attr(vm, self, "lineno");
    std::string file;
    bool        has_file = filename.is<String>();
    if (has_file) {
        file          = filename.as<String>()->data;
        std::size_t s = file.rfind('/');
        if (s != std::string::npos) {
            file = file.substr(s + 1);
        }
    }
    bool has_line = lineno.is_integral() && !lineno.is_bool();
    if (has_file && has_line) {
        return vm.str(text + " (" + file + ", line " + std::to_string(lineno.as_int()) + ")");
    }
    if (has_file) {
        return vm.str(text + " (" + file + ")");
    }
    if (has_line) {
        return vm.str(text + " (line " + std::to_string(lineno.as_int()) + ")");
    }
    return vm.str(text);
}

// sys.displayhook(value): shows repr(value) on sys.stdout, keeps it in builtins._
TValue sys_displayhook(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, "displayhook() takes exactly one argument (" + std::to_string(args.npos) + " given)");
    }
    TValue value = args[0];
    if (value.is_none()) {
        return TValue::none();
    }
    TValue underscore = vm.str("_");
    vm.builtins->table.set(underscore, TValue::none());
    TValue out = vm.sys_attr("stdout");
    if (out.is_undef() || out.is_none()) {
        vm.raise(vm.b.RuntimeError, "lost sys.stdout");
    }
    vm.write_to(out, vm.repr(value) + "\n");
    vm.builtins->table.set(underscore, value);
    return TValue::none();
}

// `assert a == b` without a message (ANF::assertstmt): the AssertionError says what was
// compared, `assert <repr(left)> <op> <repr(right)>`. The operands are the values the test
// already evaluated (the lowering passes the atoms of the comparison), so a test with a side
// effect is not run twice. `op` is the comparison operator as python writes it ("==", "is not",
// ...): the lowering only makes this call for a single comparison, a chained one keeps the
// message of the assertion.
TValue assert_fail(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 3) {
        vm.raise(vm.b.TypeError, "assert_fail() takes exactly 3 arguments (" + std::to_string(args.npos) +
                                     " given)");
    }
    // the values are held across the repr and the call that makes the exception
    Pin pin(vm, {args[0], args[1], args[2]});
    if (!args[1].is<String>()) {
        vm.raise(vm.b.TypeError, "assert_fail() argument 2 must be str, not " + vm.type_name(args[1]));
    }
    std::string message = "assert " + vm.repr(args[0]) + " " + args[1].as<String>()->data + " " +
                          vm.repr(args[2]);
    // the message is the first argument of the exception, like AssertionError("...")
    vm.raise_value(vm.make_exception(vm.b.AssertionError, message));
}

// the expression statements of compile(mode='single') code: sys.displayhook(value)
TValue print_expr(VM& vm, TValue, CallArgs const& args) {
    TValue hook = vm.sys_attr("displayhook");
    if (hook.is_undef()) {
        vm.raise(vm.b.RuntimeError, "lost sys.displayhook");
    }
    return vm.call(hook, {args.npos > 0 ? args[0] : TValue::none()});
}

}  // namespace

void VM::raise_syntax_error(SyntaxErrorInfo const& error) {
    if (error.kind == "RecursionError") {
        raise(b.RecursionError, error.msg);
    }
    Class* cls = error.kind == "IndentationError" ? b.IndentationError
                 : error.kind == "TabError"       ? b.TabError
                                                  : b.SyntaxError;
    auto number = [](int v) { return v >= 0 ? TValue::integer(v) : TValue::none(); };
    // the line of the source with its newline, like python
    TValue text = error.text.empty() ? TValue::none() : str(error.text);
    std::vector<TValue> info = {str(error.filename), number(error.lineno), number(error.offset), text,
                                number(error.end_lineno), number(error.end_offset)};
    Tuple* details = new_tuple(std::move(info));
    Pin    pin(*this, {obj(details)});
    TValue exc = call(obj(cls), {str(error.msg), obj(details)});
    raise_value(exc);
}

// python's traceback._format_syntax_error
std::string VM::format_syntax_error(TValue exc) {
    if (!isinstance(exc, b.SyntaxError)) {
        return "";
    }
    std::string out;
    try {
        NoGC   guard(*this);
        TValue filename = syntax_attr(*this, exc, "filename");
        TValue lineno   = syntax_attr(*this, exc, "lineno");
        TValue text     = syntax_attr(*this, exc, "text");
        TValue offset   = syntax_attr(*this, exc, "offset");
        TValue end      = syntax_attr(*this, exc, "end_offset");
        TValue msg      = syntax_attr(*this, exc, "msg");

        std::string suffix;
        if (!lineno.is_none()) {
            std::string file = filename.is<String>() && !filename.as<String>()->data.empty()
                                   ? filename.as<String>()->data
                                   : "<string>";
            out += "  File \"" + file + "\", line " + to_str(lineno) + "\n";
        } else if (!filename.is_none()) {
            suffix = " (" + to_str(filename) + ")";
        }
        if (text.is<String>()) {
            std::string const& full  = text.as<String>()->data;
            std::string        rtext = full;
            while (!rtext.empty() && rtext.back() == '\n') {
                rtext.pop_back();
            }
            std::size_t lead  = rtext.find_first_not_of(" \n\f");
            std::string ltext = lead == std::string::npos ? "" : rtext.substr(lead);
            int64_t     spaces = int64_t(rtext.size() - ltext.size());
            out += "    " + ltext + "\n";
            if (offset.is_integral()) {
                int64_t size     = int64_t(full.size());
                int64_t start    = offset.as_int();
                int64_t stop     = end.is_integral() && end.as_int() != 0 ? end.as_int() : start;
                if (size > 0 && start > size) {
                    start = size + 1;
                }
                if (size > 0 && stop > size) {
                    stop = size + 1;
                }
                if (start >= stop || stop < 0) {
                    stop = start + 1;
                }
                int64_t col     = start - 1 - spaces;
                int64_t end_col = stop - 1 - spaces;
                if (col >= 0) {
                    std::string caret;
                    for (int64_t i = 0; i < col && i < int64_t(ltext.size()); i++) {
                        char c = ltext[std::size_t(i)];
                        caret += (c == '\t' || c == '\f' || c == '\v') ? c : ' ';
                    }
                    caret += std::string(std::size_t(std::max<int64_t>(end_col - col, 0)), '^');
                    out += "    " + caret + "\n";
                }
            }
        }
        std::string message = msg.is_none() ? "<no detail available>" : to_str(msg);
        if (message.empty()) {
            message = "<no detail available>";
        }
        std::string name = class_of(exc)->name;
        out += name + ": " + message + suffix + "\n";
    } catch (ScriptError&) {
        return "";
    }
    return out;
}

void VM::init_exec() {
    def("compile", fn_compile, "source filename mode flags dont_inherit optimize _feature_version");
    def("exec", fn_exec, "globals locals closure");
    def("eval", fn_eval, "globals locals");
    def("__builtin_print_expr", print_expr);
    // the assert the lowering makes (ANF::assertstmt): declared in builtins.pyi
    def("__builtin_assert_fail", assert_fail, "left op right /");

    for (const char* name: SYNTAX_ATTRS) {
        b.SyntaxError->dict.set(str(name), TValue::none());
    }
    def(b.SyntaxError, "__init__", syntax_error_init);
    def(b.SyntaxError, "__str__", syntax_error_str);

    Native* hook = new_native("displayhook", sys_displayhook);
    hook->owner  = "sys";
    sys_module->globals->table.set(str("displayhook"), obj(hook));
    sys_module->globals->table.set(str("__displayhook__"), obj(hook));
}

}  // namespace rvm
}  // namespace lython
