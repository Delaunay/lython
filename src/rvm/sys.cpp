//
// The sys module, the builtins module, importlib and builtins.__import__
//
// The sys module is made with the VM: sys.modules is the dict of the importer (VM::modules),
// sys.path the list it searches (read at every import, it can be replaced), sys.stdout /
// sys.stderr the file objects print() writes to (VM::out / VM::err)
//

#include "rvm/compiler.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include "os/process.h"
#include "os/terminal.h"

#include <array>
#include <cfloat>
#include <climits>
#include <cstdlib>
#include <utility>
#include <fstream>
#include <iostream>
#include <sstream>

namespace lython {
namespace rvm {

namespace {

TValue obj(GCObject* o) { return TValue::object(o); }

const char* const VERSION    = "3.12.0 (lython)";
int const         MAJOR      = 3;
int const         MINOR      = 12;
int const         MICRO      = 0;
int64_t const     HEXVERSION = (3 << 24) | (12 << 16) | (0 << 8) | (0xF << 4);

void count_args(VM& vm, CallArgs const& args, const char* name, int min, int max) {
    int n = args.npos;
    if (n >= min && n <= max) {
        return;
    }
    std::string text = std::string(name);
    if (min == max && min == 0) {
        vm.raise(vm.b.TypeError, text + "() takes no arguments (" + std::to_string(n) + " given)");
    }
    if (min == max) {
        vm.raise(vm.b.TypeError,
                 text + "() takes exactly " +
                     (min == 1 ? "one argument" : std::to_string(min) + " arguments") + " (" +
                     std::to_string(n) + " given)");
    }
    if (n < min) {
        vm.raise(vm.b.TypeError,
                 text + " expected at least " + std::to_string(min) + " argument" +
                     (min == 1 ? "" : "s") + ", got " + std::to_string(n));
    }
    vm.raise(vm.b.TypeError,
             text + " expected at most " + std::to_string(max) + " argument" +
                 (max == 1 ? "" : "s") + ", got " + std::to_string(n));
}

int64_t index_arg(VM& vm, TValue v) {
    v = vm.plain(v);
    if (v.is_integral()) {
        return v.as_int();
    }
    if (v.is<Long>()) {
        vm.raise(vm.b.OverflowError, "Python int too large to convert to C int");
    }
    TValue method;
    if (vm.special(v, vm.names.__index__, method)) {
        TValue r = vm.call(method, {});
        if (r.is_integral()) {
            return r.as_int();
        }
    }
    vm.raise(vm.b.TypeError,
             "'" + vm.type_name(v) + "' object cannot be interpreted as an integer");
}

// a read only attribute of a builtin class (a property, python's getset descriptor)
void def_getter(VM& vm, Class* cls, const char* name, NativeFn fn) {
    Native* native = vm.new_native(name, fn);
    native->owner  = cls->name;
    Property* prop = vm.alloc<Property>();
    prop->fget     = obj(native);
    prop->fset     = TValue::none();
    prop->fdel     = TValue::none();
    cls->dict.set(vm.str(name), obj(prop));
}

// the receiver of a method of a builtin class (bound or the first argument)
TValue
receiver(VM& vm, TValue bound, CallArgs const& args, Class* cls, const char* name, int& first) {
    first       = 0;
    TValue self = bound;
    if (bound.is_undef()) {
        if (args.npos == 0) {
            vm.raise(vm.b.TypeError,
                     std::string("descriptor '") + name + "' of '" + cls->name +
                         "' object needs an argument");
        }
        self  = args.pos[0];
        first = 1;
    }
    if (!vm.isinstance(self, cls)) {
        vm.raise(vm.b.TypeError,
                 std::string("descriptor '") + name + "' for '" + cls->name +
                     "' objects doesn't apply to a '" + vm.type_name(self) + "' object");
    }
    return self;
}

// -----------------------------------------------------------------------------
// sys.stdout / sys.stderr (_io.TextIOWrapper)
// -----------------------------------------------------------------------------

std::ostream& stream_of(VM& vm, TValue self) {
    if (self.same(vm.sys_stderr)) {
        return *vm.err;
    }
    return *vm.out;
}

const char* stream_name(VM& vm, TValue self) {
    if (self.same(vm.sys_stdin)) {
        return "<stdin>";
    }
    return self.same(vm.sys_stderr) ? "<stderr>" : "<stdout>";
}

// the input stream of sys.stdin: VM::in (the host's, or the standard input with the Input
// capability). Only for a VM reading a stream: a VM whose host gives the input (VM::input_host)
// reads it line by line (VM::read_input_line), it has no stream
std::istream& input_of(VM& vm, const char* what) {
    if (vm.in == nullptr) {
        vm.require(Capability::Input, what);
        vm.raise(vm.b.RuntimeError, std::string(what) + ": lost sys.stdin");
    }
    return *vm.in;
}

// one line of the input of a VM whose host gives it (VM::input_host): a line with its newline,
// '' at the end of the input. The host is line based: every line it gives ends with a newline
// here, and the lines it gives are cut by `size` (what is cut is lost: the host reads a line at
// a time). `what`: the name of the call, for the errors of a missing capability
std::string host_read_line(VM& vm, const char* what) {
    if (!vm.allowed(Capability::Input)) {
        vm.require(Capability::Input, what);
    }
    std::string line;
    if (!vm.read_input_line(line)) {
        return "";
    }
    return line + "\n";
}

void not_readable(VM& vm, TValue self) {
    if (!self.same(vm.sys_stdin)) {
        vm.raise(vm.b.OSError, "not readable");
    }
}

// a size argument (None or negative: everything)
int64_t size_arg(VM& vm, CallArgs const& args, int first) {
    if (args.npos - first > 1) {
        vm.raise(vm.b.TypeError,
                 "expected at most 1 argument, got " + std::to_string(args.npos - first));
    }
    if (args.npos - first == 0 || args.pos[first].is_none()) {
        return -1;
    }
    return index_arg(vm, args.pos[first]);
}

// readline(size=-1): a line with its newline, '' at the end of the input
std::string read_line(VM& vm, int64_t size) {
    std::istream& in   = input_of(vm, "readline()");
    std::string   line;
    int           c;
    while ((size < 0 || int64_t(line.size()) < size) && (c = in.get()) != EOF) {
        line.push_back(char(c));
        if (c == '\n') {
            break;
        }
    }
    if (in.eof()) {
        in.clear(std::ios::eofbit);
    }
    return line;
}

TValue textio_readline(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "readline", first);
    not_readable(vm, self);
    int64_t size = size_arg(vm, args, first);
    if (vm.input_host) {
        std::string line = host_read_line(vm, "readline()");
        if (size >= 0 && int64_t(line.size()) > size) {
            line.resize(size);
        }
        return vm.str(line);
    }
    return vm.str(read_line(vm, size));
}

TValue textio_read(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "read", first);
    not_readable(vm, self);
    int64_t size = size_arg(vm, args, first);
    if (vm.input_host) {
        // the host reads a line at a time: `size` cuts it, the rest of the line is lost
        std::string text;
        while (size < 0 || int64_t(text.size()) < size) {
            std::string line = host_read_line(vm, "read()");
            if (line.empty()) {
                break;
            }
            text += line;
        }
        if (size >= 0 && int64_t(text.size()) > size) {
            text.resize(size);
        }
        return vm.str(text);
    }
    std::istream& in   = input_of(vm, "read()");
    std::string   text;
    int           c;
    while ((size < 0 || int64_t(text.size()) < size) && (c = in.get()) != EOF) {
        text.push_back(char(c));
    }
    if (in.eof()) {
        in.clear(std::ios::eofbit);
    }
    return vm.str(text);
}

TValue textio_readlines(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "readlines", first);
    not_readable(vm, self);
    List* lines = vm.new_list();
    Pin   pin(vm, {obj(lines)});
    while (true) {
        std::string line = vm.input_host ? host_read_line(vm, "readlines()") : read_line(vm, -1);
        if (line.empty()) {
            break;
        }
        lines->items.push_back(vm.str(line));
    }
    return obj(lines);
}

TValue textio_iter(VM& vm, TValue bound, CallArgs const& args) {
    int first = 0;
    return receiver(vm, bound, args, vm.b.textio, "__iter__", first);
}

TValue textio_next(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "__next__", first);
    not_readable(vm, self);
    std::string line = vm.input_host ? host_read_line(vm, "__next__()") : read_line(vm, -1);
    if (line.empty()) {
        vm.raise(vm.b.StopIteration, "");
    }
    return vm.str(line);
}

TValue textio_writelines(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "writelines", first);
    if (args.npos - first != 1) {
        vm.raise(vm.b.TypeError,
                 "writelines() takes exactly one argument (" + std::to_string(args.npos - first) +
                     " given)");
    }
    if (self.same(vm.sys_stdin)) {
        vm.raise(vm.b.OSError, "not writable");
    }
    std::vector<TValue> lines = vm.to_vector(args.pos[first]);
    PinVector           pinned(vm, lines);
    // what the stream wrote (VM::count_output, the output limit of the sandbox)
    std::size_t written = 0;
    for (TValue const& line: lines) {
        if (!line.is<String>()) {
            vm.raise(vm.b.TypeError, "write() argument must be str, not " + vm.type_name(line));
        }
        // the output limit is checked before the write: a sandbox writes at most max_output bytes
        vm.may_write(line.as<String>()->data.size());
        written += line.as<String>()->data.size();
        stream_of(vm, self) << line.as<String>()->data;
    }
    vm.count_output(written);
    return TValue::none();
}

// sys.stdout.buffer / sys.stderr.buffer: the bytes are written as they are
TValue buffer_write(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.stdio_buffer, "write", first);
    if (args.npos - first != 1) {
        vm.raise(vm.b.TypeError,
                 "write() takes exactly one argument (" + std::to_string(args.npos - first) +
                     " given)");
    }
    TValue data = args.pos[first];
    if (data.is<String>()) {
        vm.raise(vm.b.TypeError, "a bytes-like object is required, not 'str'");
    }
    if (!data.is<Bytes>()) {
        data = vm.call(obj(vm.b.bytes), {data});
    }
    TValue      name   = vm.getattr(self, vm.intern("name"));
    bool        is_err = vm.to_str(name) == "<stderr>";
    std::string const& bytes = data.as<Bytes>()->data;
    // the output limit is checked before the write (VM::may_write)
    vm.may_write(bytes.size());
    (is_err ? *vm.err : *vm.out) << bytes;
    vm.count_output(bytes.size());
    return TValue::integer(int64_t(bytes.size()));
}

TValue buffer_flush(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.stdio_buffer, "flush", first);
    TValue name  = vm.getattr(self, vm.intern("name"));
    (vm.to_str(name) == "<stderr>" ? *vm.err : *vm.out).flush();
    return TValue::none();
}

TValue buffer_repr(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.stdio_buffer, "__repr__", first);
    return vm.str("<_io.BufferedWriter name='" + vm.to_str(vm.getattr(self, vm.intern("name"))) +
                  "'>");
}

TValue textio_enter(VM& vm, TValue bound, CallArgs const& args) {
    int first = 0;
    return receiver(vm, bound, args, vm.b.textio, "__enter__", first);
}

TValue textio_noop(VM& vm, TValue bound, CallArgs const& args) {
    int first = 0;
    receiver(vm, bound, args, vm.b.textio, "close", first);
    return TValue::none();
}

TValue textio_write(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "write", first);
    if (args.npos - first != 1) {
        vm.raise(vm.b.TypeError,
                 "write() takes exactly one argument (" + std::to_string(args.npos - first) +
                     " given)");
    }
    TValue text = args.pos[first];
    if (!text.is<String>()) {
        vm.raise(vm.b.TypeError, "write() argument must be str, not " + vm.type_name(text));
    }
    if (self.same(vm.sys_stdin)) {
        vm.raise(vm.b.OSError, "not writable");
    }
    String* s = text.as<String>();
    // the output limit is checked before the write (VM::may_write)
    vm.may_write(s->data.size());
    stream_of(vm, self) << s->data;
    vm.count_output(s->data.size());
    return TValue::integer(int64_t(s->length));
}

TValue textio_flush(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "flush", first);
    stream_of(vm, self).flush();
    return TValue::none();
}

TValue textio_fileno(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "fileno", first);
    return TValue::integer(self.same(vm.sys_stdin) ? 0 : self.same(vm.sys_stderr) ? 2 : 1);
}

TValue textio_isatty(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "isatty", first);
    // a VM writing to a stream of its own (tests, embedding) is not a terminal
    if (self.same(vm.sys_stdin)) {
        return TValue::boolean(vm.input_host == nullptr && vm.in == &std::cin && os::isatty(0));
    }
    bool own = self.same(vm.sys_stderr) ? vm.err != &std::cerr : vm.out != &std::cout;
    return TValue::boolean(!own && os::isatty(self.same(vm.sys_stderr) ? 2 : 1));
}

TValue textio_writable(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "writable", first);
    return TValue::boolean(!self.same(vm.sys_stdin));
}

TValue textio_readable(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "readable", first);
    return TValue::boolean(self.same(vm.sys_stdin));
}

TValue textio_repr(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.textio, "__repr__", first);
    return vm.str(std::string("<_io.TextIOWrapper name='") + stream_name(vm, self) +
                  "' mode='" + (self.same(vm.sys_stdin) ? "r" : "w") + "' encoding='utf-8'>");
}

// exit / quit: _sitebuiltins.Quitter, calling it raises SystemExit(code)
TValue quitter_call(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.quitter, "__call__", first);
    if (!vm.allowed(Capability::Exit)) {
        vm.require(Capability::Exit, vm.to_str(vm.getattr(self, vm.intern("name"))) + "()");
    }
    TValue code  = TValue::none();
    int    n     = args.npos - first;
    if (n > 1) {
        vm.raise(vm.b.TypeError,
                 "Quitter.__call__() takes from 1 to 2 positional arguments but " +
                     std::to_string(n + 1) + " were given");
    }
    if (n == 1) {
        code = args.pos[first];
    }
    if (TValue const* v = args.keyword("code")) {
        if (n == 1) {
            vm.raise(vm.b.TypeError, "Quitter.__call__() got multiple values for argument 'code'");
        }
        code = *v;
    }
    (void)self;
    vm.raise_value(vm.call(obj(vm.b.SystemExit), {code}));
}

TValue quitter_repr(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.quitter, "__repr__", first);
    TValue name  = vm.getattr(self, vm.intern("name"));
    TValue eof   = vm.getattr(self, vm.intern("eof"));
    return vm.str("Use " + vm.to_str(name) + "() or " + vm.to_str(eof) + " to exit");
}

// module(name, doc=None): types.ModuleType
TValue module_ctor(VM& vm, TValue, CallArgs const& args) {
    TValue name = args.npos > 0 ? args.pos[0] : TValue::undef();
    TValue doc  = args.npos > 1 ? args.pos[1] : TValue::none();
    if (TValue const* v = args.keyword("name")) {
        name = *v;
    }
    if (TValue const* v = args.keyword("doc")) {
        doc = *v;
    }
    if (name.is_undef() || args.npos > 2) {
        vm.raise(vm.b.TypeError,
                 name.is_undef() ? "module() missing required argument 'name' (pos 1)"
                                 : "module() takes at most 2 arguments (" +
                                       std::to_string(args.npos) + " given)");
    }
    if (!name.is<String>()) {
        vm.raise(vm.b.TypeError,
                 "module.__init__() argument 'name' must be str, not " + vm.type_name(name));
    }
    Module* mod = vm.new_module(name.as<String>()->data);
    Pin     pin(vm, {obj(mod)});
    mod->globals->table.set(obj(vm.names.__doc__), doc);
    mod->globals->table.set(obj(vm.names.__package__), TValue::none());
    mod->globals->table.set(vm.str("__loader__"), TValue::none());
    mod->globals->table.set(vm.str("__spec__"), TValue::none());
    return obj(mod);
}

TValue no_instances(VM& vm, TValue cls, CallArgs const&) {
    std::string name = cls.is<Class>() ? cls.as<Class>()->name : "object";
    vm.raise(vm.b.TypeError, "cannot create '" + name + "' instances");
}

// -----------------------------------------------------------------------------
// sys.version_info (a tuple with named fields)
// -----------------------------------------------------------------------------

TValue version_field(VM& vm, CallArgs const& args, std::size_t index) {
    TValue self = args.npos > 0 ? args.pos[0] : TValue::none();
    if (!self.is<Tuple>() || self.as<Tuple>()->items.size() <= index) {
        vm.raise(vm.b.TypeError,
                 "descriptor for 'sys.version_info' objects doesn't apply to a '" +
                     vm.type_name(self) + "' object");
    }
    return self.as<Tuple>()->items[index];
}

TValue version_major(VM& vm, TValue, CallArgs const& args) { return version_field(vm, args, 0); }
TValue version_minor(VM& vm, TValue, CallArgs const& args) { return version_field(vm, args, 1); }
TValue version_micro(VM& vm, TValue, CallArgs const& args) { return version_field(vm, args, 2); }
TValue version_releaselevel(VM& vm, TValue, CallArgs const& args) {
    return version_field(vm, args, 3);
}
TValue version_serial(VM& vm, TValue, CallArgs const& args) { return version_field(vm, args, 4); }

TValue version_repr(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.version_info, "__repr__", first);
    std::vector<TValue> const& items   = self.as<Tuple>()->items;
    const char*                names[] = {"major", "minor", "micro", "releaselevel", "serial"};
    std::string                out     = "sys.version_info(";
    for (std::size_t i = 0; i < 5 && i < items.size(); i++) {
        out += std::string(i > 0 ? ", " : "") + names[i] + "=" + vm.repr(items[i]);
    }
    return vm.str(out + ")");
}

// -----------------------------------------------------------------------------
// sys.flags / sys.float_info / sys.int_info: python's structseqs, tuples with named fields
// (the names are the class's __match_args__)
// -----------------------------------------------------------------------------

template <std::size_t I>
TValue structseq_field(VM& vm, TValue, CallArgs const& args) {
    TValue self = args.npos > 0 ? args.pos[0] : TValue::none();
    if (!self.is<Tuple>() || self.as<Tuple>()->items.size() <= I) {
        vm.raise(vm.b.TypeError, "descriptor doesn't apply to a '" + vm.type_name(self) + "' object");
    }
    return self.as<Tuple>()->items[I];
}

template <std::size_t... I>
constexpr std::array<NativeFn, sizeof...(I)> structseq_fields(std::index_sequence<I...>) {
    return {&structseq_field<I>...};
}

constexpr std::size_t STRUCTSEQ_MAX = 20;

TValue structseq_repr(VM& vm, TValue bound, CallArgs const& args) {
    TValue self = bound.is_undef() && args.npos > 0 ? args.pos[0] : bound;
    if (!self.is<Tuple>() || self.as<Tuple>()->subclass == nullptr) {
        vm.raise(vm.b.TypeError, "descriptor '__repr__' needs a structseq");
    }
    Tuple*  tuple  = self.as<Tuple>();
    Class*  cls    = tuple->subclass;
    TValue* names  = cls->dict.find(vm.str("__match_args__"));
    TValue* module = cls->dict.find(vm.str("__module__"));
    std::string out = (module != nullptr ? vm.to_str(*module) + "." : "") + cls->name + "(";
    if (names != nullptr && names->is<Tuple>()) {
        std::vector<TValue> const& keys = names->as<Tuple>()->items;
        for (std::size_t i = 0; i < keys.size() && i < tuple->items.size(); i++) {
            out += (i > 0 ? ", " : "") + vm.to_str(keys[i]) + "=" + vm.repr(tuple->items[i]);
        }
    }
    return vm.str(out + ")");
}

// sys.audit(event, *args): there are no audit hooks
TValue sys_audit(VM& vm, TValue, CallArgs const& args) {
    if (args.npos < 1) {
        vm.raise(vm.b.TypeError, "audit() missing 1 required positional argument: 'event'");
    }
    if (!args.pos[0].is<String>()) {
        vm.raise(vm.b.TypeError, "expected str for argument 'event', not " + vm.type_name(args.pos[0]));
    }
    return TValue::none();
}

// sys.getsizeof(object, default): object.__sizeof__() and the header of the garbage
// collector for the containers
TValue sys_getsizeof(VM& vm, TValue, CallArgs const& args) {
    if (args.npos < 1 || args.npos > 2) {
        vm.raise(vm.b.TypeError,
                 "getsizeof() takes at most 2 arguments (" + std::to_string(args.npos) + " given)");
    }
    TValue value = args.pos[0];
    TValue size;
    try {
        TValue method = vm.getattr(value, vm.intern("__sizeof__"));
        Pin    pin(vm, {method});
        size = vm.call(method, {});
    } catch (ScriptError& e) {
        if (args.npos == 2 && vm.isinstance(e.exception, vm.b.TypeError)) {
            return args.pos[1];
        }
        throw;
    }
    int64_t n = index_arg(vm, size);
    if (n < 0) {
        vm.raise(vm.b.ValueError, "__sizeof__() should return >= 0");
    }
    TValue plain = vm.plain(value);
    if (plain.is<List>() || plain.is<Tuple>() || plain.is<Dict>() || plain.is<Instance>() ||
        plain.is<Class>() || plain.is<Closure>()) {
        n += 16;
    }
    return TValue::integer(n);
}

// -----------------------------------------------------------------------------
// types.SimpleNamespace
// -----------------------------------------------------------------------------

TValue namespace_ctor(VM& vm, TValue, CallArgs const& args) {
    if (args.npos > 0) {
        vm.raise(vm.b.TypeError, "no positional arguments expected");
    }
    Instance* ns = vm.alloc<Instance>();
    ns->cls      = vm.b.simplenamespace;
    for (int i = 0; i < args.nkw; i++) {
        ns->attrs().set(args.kwnames[std::size_t(i)], args.kw[i]);
    }
    return obj(ns);
}

TValue namespace_repr(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.simplenamespace, "__repr__", first);
    // the objects being printed (recursion)
    std::vector<GCObject*>& active = vm.repr_stack;
    if (std::find(active.begin(), active.end(), self.o) != active.end()) {
        return vm.str("namespace(...)");
    }
    active.push_back(self.o);
    std::string out = "namespace(";
    try {
        bool first_item = true;
        for (auto& e: self.as<Instance>()->attrs().entries) {
            if (!e.alive || !e.key.is<String>()) {
                continue;
            }
            out += (first_item ? "" : ", ") + e.key.as<String>()->data + "=" + vm.repr(e.value);
            first_item = false;
        }
    } catch (...) {
        active.pop_back();
        throw;
    }
    active.pop_back();
    return vm.str(out + ")");
}

TValue namespace_eq(VM& vm, TValue bound, CallArgs const& args) {
    int    first = 0;
    TValue self  = receiver(vm, bound, args, vm.b.simplenamespace, "__eq__", first);
    if (args.npos - first != 1) {
        vm.raise(vm.b.TypeError, "expected 1 argument, got " + std::to_string(args.npos - first));
    }
    TValue other = args.pos[first];
    if (!vm.isinstance(other, vm.b.simplenamespace)) {
        return vm.not_implemented;
    }
    HashTable& a = self.as<Instance>()->attrs();
    HashTable& b = other.as<Instance>()->attrs();
    if (a.size() != b.size()) {
        return TValue::boolean(false);
    }
    for (auto& e: a.entries) {
        if (!e.alive) {
            continue;
        }
        TValue* v = b.find(e.key);
        if (v == nullptr || !vm.equal(e.value, *v)) {
            return TValue::boolean(false);
        }
    }
    return TValue::boolean(true);
}

// -----------------------------------------------------------------------------
// frame objects (sys._getframe, traceback.tb_frame)
// -----------------------------------------------------------------------------

// the index of the live frame of a frame object, -1 when its frame returned (or for the
// frames of the tracebacks)
int live_frame(VM& vm, TValue self) {
    for (std::size_t i = vm.frames.size(); i-- > 0;) {
        if (vm.frames[i]->object.same(self)) {
            return int(i);
        }
    }
    return -1;
}

TValue frame_self(VM& vm, CallArgs const& args, const char* name) {
    TValue self = args.npos > 0 ? args.pos[0] : TValue::none();
    if (!self.is<Instance>() || !vm.isinstance(self, vm.b.frame)) {
        vm.raise(vm.b.TypeError,
                 std::string("descriptor '") + name + "' for 'frame' objects doesn't apply to a '" +
                     vm.type_name(self) + "' object");
    }
    return self;
}

// the attribute saved in the frame object (a traceback's frame, a frame that returned)
TValue saved(VM& vm, TValue self, const char* name) {
    TValue* v = self.as<Instance>()->attrs().find(vm.str(name));
    return v != nullptr ? *v : TValue::none();
}

int current_line(Frame* f, int& lasti) {
    lasti = std::max(f->pc - 1, 0);
    return lasti < int(f->proto->lines.size()) ? f->proto->lines[std::size_t(lasti)] : -1;
}

TValue frame_lineno(VM& vm, TValue, CallArgs const& args) {
    TValue self = frame_self(vm, args, "f_lineno");
    int    i    = live_frame(vm, self);
    if (i < 0) {
        return saved(vm, self, "f_lineno");
    }
    int lasti = 0;
    int line  = current_line(vm.frames[std::size_t(i)], lasti);
    return line > 0 ? TValue::integer(line) : TValue::none();
}

TValue frame_lasti(VM& vm, TValue, CallArgs const& args) {
    TValue self = frame_self(vm, args, "f_lasti");
    int    i    = live_frame(vm, self);
    if (i < 0) {
        return saved(vm, self, "f_lasti");
    }
    int lasti = 0;
    current_line(vm.frames[std::size_t(i)], lasti);
    return TValue::integer(lasti);
}

TValue frame_locals_get(VM& vm, TValue, CallArgs const& args) {
    TValue self = frame_self(vm, args, "f_locals");
    int    i    = live_frame(vm, self);
    if (i < 0) {
        return saved(vm, self, "f_locals");
    }
    return frame_locals(vm, vm.frames[std::size_t(i)]);
}

TValue frame_back(VM& vm, TValue, CallArgs const& args) {
    TValue self = frame_self(vm, args, "f_back");
    int    i    = live_frame(vm, self);
    if (i < 0) {
        return saved(vm, self, "f_back");
    }
    return i > 0 ? vm.frame_object(std::size_t(i - 1)) : TValue::none();
}

TValue frame_repr(VM& vm, TValue bound, CallArgs const& args) {
    int         first = 0;
    TValue      self  = receiver(vm, bound, args, vm.b.frame, "__repr__", first);
    TValue      code  = saved(vm, self, "f_code");
    TValue      line  = vm.getattr(self, vm.intern("f_lineno"));
    std::string text =
        "<frame at " + vm.repr(TValue::integer(int64_t(reinterpret_cast<intptr_t>(self.o))));
    if (code.is<Proto>()) {
        text += ", file '" + code.as<Proto>()->source + "', line " + vm.repr(line) + ", code " +
                code.as<Proto>()->name;
    }
    return vm.str(text + ">");
}

// -----------------------------------------------------------------------------
// sys functions
// -----------------------------------------------------------------------------

TValue sys_exit(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "exit", 0, 1);
    vm.require(Capability::Exit, "sys.exit()");
    // sys.exit(None) is sys.exit()
    TValue exc = args.npos == 0 || args.pos[0].is_none()
                   ? vm.call(obj(vm.b.SystemExit), {})
                   : vm.call(obj(vm.b.SystemExit), {args.pos[0]});
    vm.raise_value(exc);
}

TValue sys_exception(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "exception", 0, 0);
    return vm.handled_exception();
}

TValue sys_exc_info(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "exc_info", 0, 0);
    TValue exc = vm.handled_exception();
    if (exc.is_none()) {
        return obj(vm.new_tuple({TValue::none(), TValue::none(), TValue::none()}));
    }
    TValue tb = vm.getattr(exc, vm.intern("__traceback__"));
    return obj(vm.new_tuple({obj(vm.class_of(exc)), exc, tb}));
}

TValue sys_getframe(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "_getframe", 0, 1);
    int64_t depth = args.npos > 0 ? index_arg(vm, args.pos[0]) : 0;
    if (vm.frames.empty()) {
        vm.raise(vm.b.ValueError, "call stack is not deep enough");
    }
    depth = std::max<int64_t>(depth, 0);
    if (depth >= int64_t(vm.frames.size())) {
        vm.raise(vm.b.ValueError, "call stack is not deep enough");
    }
    return vm.frame_object(vm.frames.size() - 1 - std::size_t(depth));
}

TValue sys_getrecursionlimit(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "getrecursionlimit", 0, 0);
    return TValue::integer(vm.max_depth);
}

TValue sys_setrecursionlimit(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "setrecursionlimit", 1, 1);
    TValue v = vm.plain(args.pos[0]);
    if (v.is_float()) {
        vm.raise(vm.b.TypeError, "'float' object cannot be interpreted as an integer");
    }
    int64_t limit = index_arg(vm, v);
    if (limit < 1) {
        vm.raise(vm.b.ValueError, "recursion limit must be greater or equal than 1");
    }
    if (limit > INT_MAX) {
        vm.raise(vm.b.OverflowError, "Python int too large to convert to C int");
    }
    int64_t depth = int64_t(vm.frames.size());
    if (limit <= depth) {
        vm.raise(vm.b.RecursionError,
                 "cannot set the recursion limit to " + std::to_string(limit) +
                     " at the recursion depth " + std::to_string(depth) + ": the limit is too low");
    }
    vm.max_depth = int(limit);
    return TValue::none();
}

TValue sys_intern(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "intern", 1, 1);
    TValue s = args.pos[0];
    if (!s.is<String>() || s.o->subclass != nullptr) {
        vm.raise(vm.b.TypeError, "intern() argument must be str, not " + vm.type_name(s));
    }
    return vm.str(s.as<String>()->data);
}

TValue sys_getdefaultencoding(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "getdefaultencoding", 0, 0);
    return vm.str("utf-8");
}

// -----------------------------------------------------------------------------
// importlib
// -----------------------------------------------------------------------------

TValue importlib_import_module(VM& vm, TValue, CallArgs const& args) {
    TValue name    = args.npos > 0 ? args.pos[0] : TValue::undef();
    TValue package = args.npos > 1 ? args.pos[1] : TValue::none();
    if (TValue const* v = args.keyword("name")) {
        name = *v;
    }
    if (TValue const* v = args.keyword("package")) {
        package = *v;
    }
    if (name.is_undef() || args.npos > 2) {
        vm.raise(vm.b.TypeError,
                 name.is_undef() ? "import_module() missing 1 required positional argument: 'name'"
                                 : "import_module() takes from 1 to 2 positional arguments but " +
                                       std::to_string(args.npos) + " were given");
    }
    if (!name.is<String>()) {
        vm.raise(vm.b.AttributeError,
                 "'" + vm.type_name(name) + "' object has no attribute 'startswith'");
    }
    std::string text = name.as<String>()->data;
    if (!text.empty() && text[0] == '.') {
        if (!package.is<String>() || package.as<String>()->data.empty()) {
            vm.raise(vm.b.TypeError,
                     "the 'package' argument is required to perform a relative import for " +
                         vm.repr(name));
        }
        Dict* globals = vm.new_dict();
        Pin   pin(vm, {obj(globals)});
        globals->table.set(obj(vm.names.__package__), package);
        text = vm.resolve_relative(text, globals);
    }
    if (text.empty()) {
        vm.raise(vm.b.ValueError, "Empty module name");
    }
    return vm.import(text, nullptr);
}

TValue importlib_reload(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "reload", 1, 1);
    TValue module = args.pos[0];
    if (!module.is<Module>()) {
        vm.raise(vm.b.TypeError, "reload() argument must be a module");
    }
    Module* mod = module.as<Module>();
    TValue* in  = vm.modules->table.find(vm.str(mod->name));
    if (in == nullptr || !in->same(module)) {
        vm.raise_import(vm.b.ImportError, "module " + mod->name + " not in sys.modules", mod->name);
    }
    TValue* file = mod->globals->table.find(vm.str("__file__"));
    if (file == nullptr || !file->is<String>()) {
        return module;  // a native module
    }
    // read by the loaders of the VM (the disk needs FileRead, the memory file systems)
    std::string path = file->as<String>()->data;
    std::string code;
    if (!vm.read_source(path, code)) {
        vm.raise_import(vm.b.ModuleNotFoundError, "No module named '" + mod->name + "'", mod->name);
    }
    // the SyntaxError of the source (a RecursionError when it is nested too deeply)
    CompileOptions options;
    options.filename   = path;
    options.fold_names = false;  // run in the globals of the previous version of the module
    SyntaxErrorInfo error;
    Proto*          proto = compile_code(vm, code, options, error);
    if (proto == nullptr) {
        vm.raise_syntax_error(error);
    }
    vm.protos.push_back(proto);
    Closure* cl = vm.new_closure(proto, mod->globals);
    vm.call(obj(cl), {});
    return module;
}

TValue importlib_invalidate_caches(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "invalidate_caches", 0, 0);
    return TValue::none();
}

}  // namespace

// -----------------------------------------------------------------------------
// VM
// -----------------------------------------------------------------------------

void VM::init_sys() {
    auto internal = [&](const char* name, const char* module, std::vector<Class*> bases = {}) {
        Class* cls      = new_class(name, std::move(bases));
        cls->is_builtin = true;
        cls->dict.set(str("__module__"), str(module));
        return cls;
    };

    // builtins: the module of the builtins dict
    builtins_module          = alloc_permanent<Module>();
    builtins_module->name    = "builtins";
    builtins_module->globals = builtins;

    b.module->ctor          = module_ctor;
    b.module->ctor_keywords = "name doc";

    // sys.stdout, sys.stderr
    b.textio       = internal("TextIOWrapper", "_io");
    b.textio->ctor = no_instances;
    def(b.textio, "write", textio_write);
    def(b.textio, "flush", textio_flush);
    def(b.textio, "fileno", textio_fileno);
    def(b.textio, "isatty", textio_isatty);
    def(b.textio, "writable", textio_writable);
    def(b.textio, "readable", textio_readable);
    def(b.textio, "__repr__", textio_repr);
    def(b.textio, "read", textio_read);
    def(b.textio, "readline", textio_readline);
    def(b.textio, "readlines", textio_readlines);
    def(b.textio, "writelines", textio_writelines);
    def(b.textio, "__iter__", textio_iter);
    def(b.textio, "__next__", textio_next);
    def(b.textio, "__enter__", textio_enter);
    def(b.textio, "__exit__", textio_noop);
    def(b.textio, "close", textio_noop);  // the standard streams stay open
    b.stdio_buffer       = internal("BufferedWriter", "_io");
    b.stdio_buffer->ctor = no_instances;
    def(b.stdio_buffer, "write", buffer_write);
    def(b.stdio_buffer, "flush", buffer_flush);
    def(b.stdio_buffer, "__repr__", buffer_repr);
    for (TValue* stream: {&sys_stdin, &sys_stdout, &sys_stderr}) {
        const char* name = stream == &sys_stdin    ? "<stdin>"
                           : stream == &sys_stdout ? "<stdout>"
                                                   : "<stderr>";
        Instance* file   = alloc_permanent<Instance>();
        file->cls        = b.textio;
        file->attrs().set(str("name"), str(name));
        file->attrs().set(str("mode"), str(stream == &sys_stdin ? "r" : "w"));
        file->attrs().set(str("encoding"), str("utf-8"));
        file->attrs().set(str("errors"), str(stream == &sys_stderr ? "backslashreplace" : "strict"));
        file->attrs().set(str("newlines"), TValue::none());
        file->attrs().set(str("line_buffering"), TValue::boolean(false));
        file->attrs().set(str("closed"), TValue::boolean(false));
        if (stream != &sys_stdin) {
            Instance* buffer = alloc_permanent<Instance>();
            buffer->cls      = b.stdio_buffer;
            buffer->attrs().set(str("name"), str(name));
            buffer->attrs().set(str("mode"), str("wb"));
            buffer->attrs().set(str("closed"), TValue::boolean(false));
            file->attrs().set(str("buffer"), obj(buffer));
        }
        *stream = obj(file);
    }

    // the site builtins exit() and quit()
    // TODO: help() / copyright / credits / license are missing
    b.quitter       = internal("Quitter", "_sitebuiltins");
    b.quitter->ctor = no_instances;
    def(b.quitter, "__call__", quitter_call, "code");
    def(b.quitter, "__repr__", quitter_repr);
    for (const char* name: {"exit", "quit"}) {
        Instance* quitter = alloc_permanent<Instance>();
        quitter->cls      = b.quitter;
        quitter->attrs().set(str("name"), str(name));
        quitter->attrs().set(str("eof"), str("Ctrl-D (i.e. EOF)"));
        builtins->table.set(str(name), obj(quitter));
    }

    // types.SimpleNamespace (sys.implementation)
    b.simplenamespace                = internal("SimpleNamespace", "types");
    b.simplenamespace->ctor          = namespace_ctor;
    b.simplenamespace->ctor_keywords = "*";
    def(b.simplenamespace, "__repr__", namespace_repr);
    def(b.simplenamespace, "__eq__", namespace_eq);

    // sys.version_info
    b.version_info       = internal("version_info", "sys", {b.tuple});
    b.version_info->ctor = no_instances;
    b.version_info->is_final = true;  // type 'sys.version_info' is not an acceptable base type
    def_getter(*this, b.version_info, "major", version_major);
    def_getter(*this, b.version_info, "minor", version_minor);
    def_getter(*this, b.version_info, "micro", version_micro);
    def_getter(*this, b.version_info, "releaselevel", version_releaselevel);
    def_getter(*this, b.version_info, "serial", version_serial);
    def(b.version_info, "__repr__", version_repr);

    // frame objects: the live attributes
    def_getter(*this, b.frame, "f_lineno", frame_lineno);
    def_getter(*this, b.frame, "f_lasti", frame_lasti);
    def_getter(*this, b.frame, "f_locals", frame_locals_get);
    def_getter(*this, b.frame, "f_back", frame_back);
    def(b.frame, "__repr__", frame_repr);

    Module* sys = new_module("sys");
    permanent.push_back(sys);
    sys_module = sys;
    Dict* g    = sys->globals;
    g->table.set(str("modules"), obj(modules));
    g->table.set(str("path"), obj(new_list()));
    g->table.set(str("argv"), obj(new_list()));
    g->table.set(str("stdin"), sys_stdin);
    g->table.set(str("stdout"), sys_stdout);
    g->table.set(str("stderr"), sys_stderr);
    g->table.set(str("__stdin__"), sys_stdin);
    g->table.set(str("__stdout__"), sys_stdout);
    g->table.set(str("__stderr__"), sys_stderr);
    g->table.set(str("maxsize"), TValue::integer(INT64_MAX));
    g->table.set(str("maxunicode"), TValue::integer(0x10FFFF));
    uint16_t probe = 1;
    g->table.set(str("byteorder"),
                 str(*reinterpret_cast<uint8_t*>(&probe) == 1 ? "little" : "big"));
    g->table.set(str("platform"), str(os::platform()));
    g->table.set(str("version"), str(VERSION));
    g->table.set(str("hexversion"), TValue::integer(HEXVERSION));
    Tuple* version_info    = new_tuple({TValue::integer(MAJOR),
                                        TValue::integer(MINOR),
                                        TValue::integer(MICRO),
                                        str("final"),
                                        TValue::integer(0)});
    version_info->subclass = b.version_info;
    g->table.set(str("version_info"), obj(version_info));
    Instance* implementation = alloc<Instance>();
    implementation->cls      = b.simplenamespace;
    implementation->attrs().set(str("name"), str("lython"));
    implementation->attrs().set(str("cache_tag"), TValue::none());
    implementation->attrs().set(str("version"), obj(version_info));
    implementation->attrs().set(str("hexversion"), TValue::integer(HEXVERSION));
    g->table.set(str("implementation"), obj(implementation));
    // the structseqs
    auto structseq = [&](const char* name, std::vector<std::pair<const char*, TValue>> const& fields) {
        static constexpr auto getters =
            structseq_fields(std::make_index_sequence<STRUCTSEQ_MAX>());
        Class* cls    = internal(name, "sys", {b.tuple});
        cls->ctor     = no_instances;
        cls->is_final = true;
        std::vector<TValue> names;
        std::vector<TValue> values;
        for (std::size_t i = 0; i < fields.size() && i < STRUCTSEQ_MAX; i++) {
            def_getter(*this, cls, fields[i].first, getters[i]);
            names.push_back(str(fields[i].first));
            values.push_back(fields[i].second);
        }
        cls->dict.set(str("__match_args__"), obj(new_tuple(std::move(names))));
        cls->dict.set(str("n_fields"), TValue::integer(int64_t(fields.size())));
        cls->dict.set(str("n_sequence_fields"), TValue::integer(int64_t(fields.size())));
        def(cls, "__repr__", structseq_repr);
        def(cls, "__str__", structseq_repr);
        Tuple* value    = new_tuple(std::move(values));
        value->subclass = cls;
        g->table.set(str(name), obj(value));
    };
    TValue zero = TValue::integer(0);
    // `optimize` follows the optimize level of the VM (VM::set_optimize); the structseq is made
    // here, its fields are read when the program runs. `debug` is the -d parser flag of CPython
    // and has nothing to do with -O: it stays 0
    TValue const optimize_flag = TValue::integer(optimize);
    structseq("flags",
              {{"debug", zero},
               {"inspect", zero},
               {"interactive", zero},
               {"optimize", optimize_flag},
               {"dont_write_bytecode", TValue::integer(1)},
               {"no_user_site", TValue::integer(1)},
               {"no_site", TValue::integer(1)},
               {"ignore_environment", zero},
               {"verbose", zero},
               {"bytes_warning", zero},
               {"quiet", zero},
               {"hash_randomization", zero},
               {"isolated", zero},
               {"dev_mode", TValue::boolean(false)},
               {"utf8_mode", TValue::integer(1)},
               {"warn_default_encoding", zero},
               {"safe_path", TValue::boolean(false)},
               {"int_max_str_digits", zero}});
    structseq("float_info",
              {{"max", TValue::number(DBL_MAX)},
               {"max_exp", TValue::integer(DBL_MAX_EXP)},
               {"max_10_exp", TValue::integer(DBL_MAX_10_EXP)},
               {"min", TValue::number(DBL_MIN)},
               {"min_exp", TValue::integer(DBL_MIN_EXP)},
               {"min_10_exp", TValue::integer(DBL_MIN_10_EXP)},
               {"dig", TValue::integer(DBL_DIG)},
               {"mant_dig", TValue::integer(DBL_MANT_DIG)},
               {"epsilon", TValue::number(DBL_EPSILON)},
               {"radix", TValue::integer(FLT_RADIX)},
               {"rounds", TValue::integer(1)}});
    structseq("int_info",
              {{"bits_per_digit", TValue::integer(30)},
               {"sizeof_digit", TValue::integer(4)},
               {"default_max_str_digits", zero},
               {"str_digits_check_threshold", zero}});
    g->table.set(str("float_repr_style"), str("short"));
    g->table.set(str("warnoptions"), obj(new_list()));
    g->table.set(str("_xoptions"), obj(new_dict()));
    g->table.set(str("executable"), str(""));
    g->table.set(str("prefix"), str(""));
    g->table.set(str("exec_prefix"), str(""));
    g->table.set(str("base_prefix"), str(""));
    g->table.set(str("base_exec_prefix"), str(""));
    g->table.set(str("dont_write_bytecode"), TValue::boolean(true));
    def(g, "getsizeof", sys_getsizeof);
    def(g, "audit", sys_audit);
    def(g, "exit", sys_exit);
    def(g, "exc_info", sys_exc_info);
    def(g, "exception", sys_exception);
    def(g, "_getframe", sys_getframe);
    def(g, "getrecursionlimit", sys_getrecursionlimit);
    def(g, "setrecursionlimit", sys_setrecursionlimit);
    def(g, "intern", sys_intern);
    def(g, "getdefaultencoding", sys_getdefaultencoding);
    def(g, "getfilesystemencoding", sys_getdefaultencoding);

    modules->table.set(str("sys"), obj(sys));
    modules->table.set(str("builtins"), obj(builtins_module));
}

// The optimize level of the code the VM compiles (python's -O / -OO): the asserts are stripped
// by the lowering (ANormalForm::optimize, set by compile_code from CompileOptions::optimize)
// and `__debug__` is false, so an `if __debug__:` block is gone from the compiled code too.
// The runtime values follow: builtins.__debug__ and the debug / optimize fields of sys.flags.
void VM::set_optimize(int level) {
    optimize = level < 0 ? 0 : level;
    if (builtins != nullptr) {
        builtins->table.set(str("__debug__"), TValue::boolean(optimize == 0));
    }
    if (sys_module != nullptr) {
        if (TValue* flags = sys_module->globals->table.find(str("flags"))) {
            if (flags->is<Tuple>()) {
                Tuple* value = flags->as<Tuple>();
                // the fields are in the order init_sys gives them: optimize is the fourth
                value->items[3] = TValue::integer(optimize);
            }
        }
    }
}

// the directories the importer searches, in order. Once prepare_sys filled sys.path the live
// list is the answer (the program may have appended a directory of its own); before it, the list
// prepare_sys will build. The same list serves prepare_sys and the sema of `--strict`
// (vm_provides_module), so the two cannot drift.
std::vector<std::string> VM::search_path() {
    std::vector<std::string> dirs;
    if (sys_ready && sys_module != nullptr) {
        // the live sys.path: its str items ('' is the current directory, like VM::import)
        TValue sys_path;
        if (TValue* v = sys_module->globals->table.find(str("path"))) {
            sys_path = *v;
        }
        if (sys_path.is<List>()) {
            for (TValue const& dir: sys_path.as<List>()->items) {
                if (dir.is<String>()) {
                    std::string const& text = dir.as<String>()->data;
                    dirs.push_back(text.empty() ? "." : text);
                }
            }
        }
        return dirs;
    }
    dirs.insert(dirs.end(), path.begin(), path.end());
    // LYTHONPATH: the directories of the modules of the user, like PYTHONPATH
    char const* extra = allowed(Capability::Environment) ? std::getenv("LYTHONPATH") : nullptr;
    if (extra != nullptr) {
        std::string dirs_env = extra;
        std::size_t start    = 0;
        while (start <= dirs_env.size()) {
            std::size_t end = std::min(dirs_env.find(':', start), dirs_env.size());
            if (end > start) {
                dirs.push_back(dirs_env.substr(start, end - start));
            }
            start = end + 1;
        }
    }
    // the standard library, where CPython's sits: after the script and LYTHONPATH (the importer
    // searches the directories before it first); a thread has it in `path`
    std::string const& library = library_dir();
    if (!library.empty() && std::find(dirs.begin(), dirs.end(), library) == dirs.end()) {
        dirs.push_back(library);
    }
    if (std::find(dirs.begin(), dirs.end(), ".") == dirs.end()) {
        dirs.push_back(".");
    }
    return dirs;
}

void VM::prepare_sys() {
    if (sys_ready) {
        return;
    }
    // the directories of the search path first (search_path reads the live sys.path once
    // sys_ready is set), then the list itself
    std::vector<std::string> dirs = search_path();
    sys_ready                = true;
    TValue                   sys_path = sys_attr("path");
    if (sys_path.is<List>()) {
        std::vector<TValue>& items = sys_path.as<List>()->items;
        for (std::string const& dir: dirs) {
            items.push_back(str(dir));
        }
    }
    // sys.executable: the interpreter (the host process), it needs the Environment capability
    if (allowed(Capability::Environment)) {
        std::string exe = os::executable_path();
        if (!exe.empty()) {
            sys_module->globals->table.set(str("executable"), str(exe));
        }
    }
    TValue sys_argv = sys_attr("argv");
    if (sys_argv.is<List>()) {
        // the arguments of the process need the Environment capability
        std::vector<TValue>& items = sys_argv.as<List>()->items;
        bool                 given = allowed(Capability::Environment) && !argv.empty();
        if (given) {
            for (std::string const& arg: argv) {
                items.push_back(str(arg));
            }
        } else {
            items.push_back(str(""));
        }
    }
}

// warnings.warn(message, category, stacklevel); without the standard library (no warnings
// module), the C fallback of CPython: `file:line: Category: message` on sys.stderr
void VM::warn(Class* category, std::string const& message, int stacklevel) {
    if (warnings_raise) {
        raise(category, message);
    }
    TValue warnings = TValue::none();
    try {
        warnings = import("warnings", nullptr);
    } catch (ScriptError& err) {
        if (!missing_module(err.exception, "warnings")) {
            throw;
        }
        std::string where = "sys";
        int         line  = 1;
        std::size_t depth = std::size_t(std::max(stacklevel, 1));
        if (depth <= frames.size()) {
            Frame* frame = frames[frames.size() - depth];
            int    lasti = 0;
            where        = frame->proto->source;
            line         = std::max(current_line(frame, lasti), 1);
        }
        write_to(sys_attr("stderr"),
                 where + ":" + std::to_string(line) + ": " + category->name + ": " + message + "\n");
        return;
    }
    Pin    pin(*this, {warnings});
    TValue fn = getattr(warnings, intern("warn"));
    pin.add(fn);
    TValue text = str(message);
    pin.add(text);
    call(fn, {text, TValue::object(category), TValue::integer(stacklevel)});
}

TValue VM::sys_attr(const char* name) {
    if (TValue* v = sys_module->globals->table.find(str(name))) {
        return *v;
    }
    return TValue::undef();
}

void VM::write_to(TValue file, std::string const& text) {
    if (file.same(sys_stdout)) {
        // the output limit is checked before the write (VM::may_write)
        may_write(text.size());
        *out << text;
        count_output(text.size());
        return;
    }
    if (file.same(sys_stderr)) {
        may_write(text.size());
        *err << text;
        count_output(text.size());
        return;
    }
    TValue write = getattr(file, intern("write"));
    Pin    pin(*this, {write});
    call(write, {str(text)});
}

TValue VM::frame_object(std::size_t index) {
    Frame* frame = frames[index];
    if (frame->object.is_undef()) {
        Instance* object = alloc<Instance>();
        object->cls      = b.frame;
        frame->object    = obj(object);
        object->attrs().set(str("f_code"), obj(frame->proto));
        object->attrs().set(str("f_globals"),
                            frame->globals != nullptr ? obj(frame->globals) : TValue::none());
        object->attrs().set(str("f_builtins"), obj(builtins));
    }
    return frame->object;
}

// the frame object of a frame that returns keeps its last values
void VM::detach_frame_object(Frame* frame) {
    Instance* object = frame->object.as<Instance>();
    int       lasti  = 0;
    int       line   = current_line(frame, lasti);
    object->attrs().set(str("f_lineno"), line > 0 ? TValue::integer(line) : TValue::none());
    object->attrs().set(str("f_lasti"), TValue::integer(lasti));
    object->attrs().set(str("f_locals"), frame_locals(*this, frame));
    object->attrs().set(str("f_back"),
                        frames.empty() ? TValue::none() : frame_object(frames.size() - 1));
}

TValue VM::handled_exception() {
    for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
        std::vector<TValue> const& handling = (*it)->handling;
        for (auto h = handling.rbegin(); h != handling.rend(); ++h) {
            if (!h->is_none() && !h->is_undef()) {
                return *h;
            }
        }
    }
    return TValue::none();
}

void VM::set_module_file(Module* module, std::string const& file) {
    Dict* g = module->globals;
    g->table.set(str("__file__"), str(file));
    g->table.set(str("__cached__"), TValue::none());
    g->table.set(str("__builtins__"), obj(builtins));
}

// python's importlib.__import__
TValue VM::import_builtin(std::string const& name, Dict* globals, TValue fromlist, int level) {
    if (level < 0) {
        raise(b.ValueError, "level must be >= 0");
    }
    if (level == 0 && name.empty()) {
        raise(b.ValueError, "Empty module name");
    }
    std::string requested = std::string(std::size_t(level), '.') + name;
    TValue      module    = import(requested, globals);
    Pin         pin(*this, {module});

    bool has_fromlist = !fromlist.is_none() && truthy(fromlist);
    if (!has_fromlist) {
        // `import a.b` binds the top level package a
        std::size_t dot = name.find('.');
        if (dot == std::string::npos) {
            return module;
        }
        if (level == 0) {
            return import(name.substr(0, dot), globals);
        }
        std::string resolved = resolve_relative(requested, globals);
        return import(resolved.substr(0, resolved.size() - (name.size() - dot)), globals);
    }

    // from package import submodule: the submodules of the fromlist are imported
    if (module.is<Module>() &&
        module.as<Module>()->globals->table.find(str("__path__")) != nullptr) {
        std::string         base  = module.as<Module>()->name;
        std::vector<TValue> items = to_vector(fromlist);
        PinVector           pinned(*this, items);
        for (TValue const& item: items) {
            if (!item.is<String>()) {
                raise(b.TypeError,
                      "Item in " + base + ".__all__ must be str, not " + type_name(item));
            }
            std::string const& sub = item.as<String>()->data;
            if (sub == "*" || hasattr(module, item.as<String>())) {
                continue;
            }
            try {
                import(base + "." + sub, globals);
            } catch (ScriptError& e) {
                if (!isinstance(e.exception, b.ModuleNotFoundError)) {
                    throw;
                }
            }
        }
    }
    return module;
}

// -----------------------------------------------------------------------------
// natives
// -----------------------------------------------------------------------------

TValue module_sys(VM& vm, TValue, CallArgs const&) { return obj(vm.sys_module); }

TValue module_builtins(VM& vm, TValue, CallArgs const&) { return obj(vm.builtins_module); }

TValue module_importlib(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("importlib");
    Pin     pin(vm, {obj(mod)});
    Dict*   g = mod->globals;
    vm.def(g, "import_module", importlib_import_module, "name package");
    vm.def(g, "reload", importlib_reload);
    vm.def(g, "invalidate_caches", importlib_invalidate_caches);
    return obj(mod);
}

// __import__(name, globals=None, locals=None, fromlist=(), level=0)
TValue fn_import(VM& vm, TValue, CallArgs const& args) {
    if (args.npos > 5) {
        vm.raise(vm.b.TypeError,
                 "__import__() takes at most 5 arguments (" + std::to_string(args.npos) +
                     " given)");
    }
    auto arg = [&](int i, const char* key, TValue def) {
        if (i < args.npos) {
            return args.pos[i];
        }
        if (TValue const* v = args.keyword(key)) {
            return *v;
        }
        return def;
    };
    TValue name = args.npos > 0 ? args.pos[0] : TValue::undef();
    if (TValue const* v = args.keyword("name")) {
        name = *v;
    }
    if (name.is_undef()) {
        vm.raise(vm.b.TypeError, "__import__() missing required argument 'name' (pos 1)");
    }
    if (!name.is<String>()) {
        vm.raise(vm.b.TypeError, "module name must be a string");
    }
    TValue  globals  = arg(1, "globals", TValue::none());
    TValue  fromlist = arg(3, "fromlist", TValue::none());
    TValue  level    = arg(4, "level", TValue::integer(0));
    Dict*   g        = globals.is<Dict>() ? globals.as<Dict>() : nullptr;
    int64_t lvl      = index_arg(vm, level);
    if (lvl > 0 && g == nullptr) {
        vm.raise(vm.b.KeyError, "'__name__' not in globals");
    }
    return vm.import_builtin(name.as<String>()->data, g, fromlist, int(lvl));
}

}  // namespace rvm
}  // namespace lython
