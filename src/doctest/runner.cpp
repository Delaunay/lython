//
// The doctests of a source, run by the register VM (see runner.h)
//

#include "doctest/runner.h"

#include "doctest/extract.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "rvm/compiler.h"
#include "rvm/library.h"
#include "rvm/vm.h"
#include "sema/importlib.h"
#include "sema/sema.h"
#include "utilities/object.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace lython {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t npos = String::npos;

// lython::String is a std::basic_string with the allocator of the project
String to_string(std::string const& text) {
    return String(text.begin(), text.end());
}

std::string to_std(String const& text) {
    return std::string(text.data(), text.size());
}

// ---------------------------------------------------------------------------
// the text helpers
// ---------------------------------------------------------------------------

// the lines of `text` (a trailing newline ends the text on an empty line, as python's
// splitlines(keepends=True))
std::vector<std::string> split_lines(std::string const& text) {
    std::vector<std::string> lines;
    std::string              current;
    for (char c: text) {
        if (c == '\n') {
            lines.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    lines.push_back(current);
    return lines;
}

std::string join_lines(std::vector<std::string> const& lines) {
    std::string out;
    for (std::size_t k = 0; k < lines.size(); k++) {
        if (k > 0) {
            out += '\n';
        }
        out += lines[k];
    }
    return out;
}

bool starts_with(std::string const& text, std::string const& prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

std::string strip_left(std::string const& line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        i += 1;
    }
    return line.substr(i);
}

std::string strip_right(std::string const& line) {
    std::size_t end = line.size();
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t' || line[end - 1] == '\r')) {
        end -= 1;
    }
    return line.substr(0, end);
}

std::string strip(String const& line) {
    return strip_right(strip_left(to_std(line)));
}

// the line `number` of `lines` (1-based, empty when it is out of range)
std::string line_at(std::vector<std::string> const& lines, int number) {
    if (number < 1 || size_t(number) > lines.size()) {
        return "";
    }
    return lines[size_t(number - 1)];
}

// ---------------------------------------------------------------------------
// the comparison of the expected and the actual output (python's doctest.OutputChecker)
// ---------------------------------------------------------------------------

// `<BLANKLINE>` is an empty line (python's doctest wants it where the actual output has one)
std::string translate_blanklines(std::string const& want) {
    std::vector<std::string> lines = split_lines(want);
    for (std::size_t k = 0; k < lines.size(); k++) {
        if (strip_right(lines[k]) == "<BLANKLINE>") {
            lines[k].clear();
        }
    }
    return join_lines(lines);
}

// +NORMALIZE_WHITESPACE: every run of whitespace is one space and the leading and the trailing
// whitespace of the text is dropped (python's `_normalize_whitespace`)
std::string normalize_whitespace(std::string const& text) {
    std::string out;
    bool        space = false;
    for (char c: text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
            space = !out.empty();
        } else {
            if (space) {
                out += ' ';
                space = false;
            }
            out += c;
        }
    }
    return out;
}

// +ELLIPSIS: `...` of the expected output matches any text. A port of python's
// `doctest.OutputChecker._ellipsis_match`: the expected output is split on the wildcards, the way
// `"a....b".split("...")` does — the pieces of `a....b` are `a`, the empty one and `b`, so a
// run of four dots is one wildcard and one dot, not a longer wildcard — the first piece must be
// a prefix of the actual one, the last one a suffix, and the pieces between two wildcards are
// found left to right (`[1, ..., 4]` matches `[1, 2, 3, 4]`, `a...b...c` matches `axxbyyc`).
// The wildcards match only what the prefix and the suffix leave between them: they may not run
// into the suffix (`a...xy...y` does not match `axy`) and they may not overlap each other
// (`aa...aa` does not match `aaa`). Without a wildcard the two texts must be equal.
bool ellipsis_match(std::string const& want, std::string const& got) {
    // the pieces of `want` around its wildcards: python's `want.split('...')`
    static std::string const wildcard = "...";
    std::vector<std::string> pieces;
    std::size_t              from = 0;
    while (true) {
        std::size_t const at = want.find(wildcard, from);
        if (at == npos) {
            pieces.push_back(want.substr(from));
            break;
        }
        pieces.push_back(want.substr(from, at - from));
        from = at + wildcard.size();
    }

    // a single piece is no wildcard at all: the texts must be equal
    if (pieces.size() == 1) {
        return want == got;
    }

    // the first piece is a prefix, the last one a suffix, the wildcards between them match
    // whatever is left, from left to right
    std::string const prefix = pieces.front();
    std::string const suffix = pieces.back();
    if (got.size() < prefix.size() || got.size() < suffix.size() ||
        got.compare(0, prefix.size(), prefix) != 0 ||
        got.compare(got.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return false;
    }
    std::size_t const start = prefix.size();
    std::size_t const end   = got.size() - suffix.size();
    if (start > end) {
        // the prefix and the suffix leave nothing between them
        return false;
    }
    std::size_t pos = start;
    for (std::size_t i = 1; i + 1 < pieces.size(); i++) {
        std::size_t const found = got.find(pieces[i], pos);
        if (found == npos || found + pieces[i].size() > end) {
            return false;
        }
        pos = found + pieces[i].size();
    }
    return true;
}

// the unified diff of the expected and the actual output: `-` the expected lines, `+` the actual
// ones, `@@` the hunk headers (python's doctest writes the same, with `*** 1,3 ****` when it has
// no difflib). Equal lines are context, three of them around every change.
std::string unified_diff(std::string const& want, std::string const& got) {
    std::vector<std::string> const a = split_lines(want);
    std::vector<std::string> const b = split_lines(got);

    // the length of the longest common subsequence of the two lists of lines, then the edit
    // script difflib's SequenceMatcher walks it with (equal, delete, insert)
    std::vector<std::vector<int>> table(a.size() + 1, std::vector<int>(b.size() + 1, 0));
    for (std::size_t i = a.size(); i-- > 0;) {
        for (std::size_t j = b.size(); j-- > 0;) {
            if (a[i] == b[j]) {
                table[i][j] = table[i + 1][j + 1] + 1;
            } else {
                table[i][j] = std::max(table[i + 1][j], table[i][j + 1]);
            }
        }
    }
    std::vector<char> script;
    std::size_t       i = 0;
    std::size_t       j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) {
            script.push_back(' ');
            i += 1;
            j += 1;
        } else if (table[i + 1][j] >= table[i][j + 1]) {
            script.push_back('-');
            i += 1;
        } else {
            script.push_back('+');
            j += 1;
        }
    }
    while (i < a.size()) {
        script.push_back('-');
        i += 1;
    }
    while (j < b.size()) {
        script.push_back('+');
        j += 1;
    }

    // the text of every line of the script, with its sign
    std::vector<std::string> text;
    std::size_t              old_line = 0;
    std::size_t              new_line = 0;
    for (char mark: script) {
        if (mark == ' ') {
            text.push_back(" " + a[old_line]);
            old_line += 1;
            new_line += 1;
        } else if (mark == '-') {
            text.push_back("-" + a[old_line]);
            old_line += 1;
        } else {
            text.push_back("+" + b[new_line]);
            new_line += 1;
        }
    }

    std::string out;
    std::size_t k = 0;
    while (k < script.size()) {
        if (script[k] == ' ') {
            k += 1;
            continue;
        }
        // the hunk: three lines of context before, the change, then up to three lines of
        // context after it (a change is a run of `-` / `+` lines)
        std::size_t const start = k >= 3 ? k - 3 : 0;
        std::size_t       last  = k;
        std::size_t       equal = 0;
        while (last < script.size()) {
            if (script[last] == ' ') {
                equal += 1;
                if (equal >= 3) {
                    break;
                }
            } else {
                equal = 0;
            }
            last += 1;
        }
        std::size_t const stop = std::min(last + 3, script.size());

        int old_start = 1;
        int new_start = 1;
        int old_count = 0;
        int new_count = 0;
        for (std::size_t m = 0; m < start; m++) {
            if (script[m] != '+') {
                old_start += 1;
            }
            if (script[m] != '-') {
                new_start += 1;
            }
        }
        for (std::size_t m = start; m < stop; m++) {
            if (script[m] != '+') {
                old_count += 1;
            }
            if (script[m] != '-') {
                new_count += 1;
            }
        }
        out += "@@ -" + std::to_string(old_start) + "," + std::to_string(old_count) + " +" +
               std::to_string(new_start) + "," + std::to_string(new_count) + " @@\n";
        for (std::size_t m = start; m < stop; m++) {
            out += text[m] + "\n";
        }
        // the next hunk starts after this one and its context
        k = stop;
    }
    return out;
}

// the text without its last newline (python's doctest strips one from the expected output and
// from the actual one before comparing them)
std::string strip_trailing_newline(std::string const& text) {
    if (!text.empty() && text.back() == '\n') {
        return text.substr(0, text.size() - 1);
    }
    return text;
}

// the exception of the last line of a traceback: `ValueError: bad` -> ("ValueError", "bad"),
// `ValueError` -> ("ValueError", ""). The type is matched by its last component, so the
// `module.ValueError` a docstring writes matches the ValueError of the VM
std::pair<std::string, std::string> exception_of(std::string const& line) {
    std::size_t const colon = line.find(':');
    if (colon == npos) {
        return {line, ""};
    }
    std::string type = strip_right(line.substr(0, colon));
    std::string rest = strip_left(line.substr(colon + 1));
    std::size_t const dot = type.rfind('.');
    if (dot != npos && dot + 1 < type.size()) {
        type = type.substr(dot + 1);
    }
    return {type, rest};
}

// the example raises the exception it expects (python's doctest: the type, then the message as a
// prefix; an empty expected message accepts any one, `+IGNORE_EXCEPTION_DETAIL` the message too)
bool exception_matches(DoctestDirective const& directive, DoctestExample const& example,
                       std::string const& type, std::string const& message) {
    if (!example.exception_type.empty() && to_std(example.exception_type) != type) {
        return false;
    }
    if (directive.ignore_exception_detail || example.exception_message.empty()) {
        return true;
    }
    return starts_with(message, to_std(example.exception_message));
}

// ---------------------------------------------------------------------------
// the blocks
// ---------------------------------------------------------------------------

// the test id of a block: "mod.py::mod.Class.method[doctest]" for a docstring,
// "docs/x.rst[doctest:42]" for a text block (42 is the file line of its first `>>>`)
std::string block_id(DoctestBlock const& block) {
    std::string const file = to_std(block.filename);
    if (block.qualname.empty()) {
        return file + "[doctest:" + std::to_string(block.offset) + "]";
    }
    std::string const qualname = to_std(block.qualname);
    if (qualname == "<module>") {
        return file + "[doctest]";
    }
    return file + "::" + qualname + "[doctest]";
}

// the module name of a path: the file name without its extension, the package path of a file
// inside a package (`pkg/sub/mod.py` -> `pkg.sub.mod`)
std::string module_name(std::string const& path) {
    fs::path    p(path);
    std::string stem = p.stem().string();
    fs::path    dir  = p.parent_path();
    while (!dir.empty() && fs::exists(dir / "__init__.py")) {
        dir  = dir.parent_path();
        stem = dir.stem().string() + "." + stem;
    }
    return stem;
}

bool is_document(std::string const& path) {
    std::string const ext = fs::path(path).extension().string();
    return ext == ".rst" || ext == ".md";
}

bool is_source(std::string const& path) {
    std::string const ext = fs::path(path).extension().string();
    return ext == ".py" || ext == ".ly";
}

// the file is read into `out`: false when it can not be (missing, a directory, no permission)
bool read_file(std::string const& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// `path` is inside `dir` (the directory of the standard library: its doctests are CPython's)
bool inside(std::string const& path, std::string const& dir) {
    if (dir.empty()) {
        return false;
    }
    std::error_code error;
    fs::path        target = fs::weakly_canonical(fs::path(path), error);
    fs::path        root   = fs::weakly_canonical(fs::path(dir), error);
    if (error) {
        return false;
    }
    std::string const text   = target.generic_string();
    std::string const starts = root.generic_string();
    return starts_with(text, starts) && text.size() > starts.size() && text[starts.size()] == '/';
}

}  // namespace

// ---------------------------------------------------------------------------
// running one example
// ---------------------------------------------------------------------------

namespace {

// the namespace of the examples: a copy of the globals of the module (python's doctest copies
// them, the examples never write into the module)
rvm::Dict* copy_namespace(rvm::VM& vm, rvm::Dict* globals) {
    rvm::Dict* ns = vm.new_dict();
    if (globals != nullptr) {
        for (rvm::HashTable::Entry const& entry: globals->table.entries) {
            if (entry.alive) {
                ns->table.set(entry.key, entry.value);
            }
        }
    }
    return ns;
}

// the output of the VM while an example runs: `vm.out` is swapped for a buffer, so the output of
// the example is compared and not printed, and it is put back afterwards. Only stdout is
// captured (as python's doctest does): what the example writes to sys.stderr goes where it went.
struct Captured {
    Captured(rvm::VM& vm, std::stringstream& buffer): vm(vm), out(vm.out), stream(buffer) {
        vm.out = &buffer;
    }
    ~Captured() { vm.out = out; }

    rvm::VM&           vm;
    std::ostream*      out;
    std::stringstream& stream;
};

// the result of one example: what it wrote, whether it raised, the line of the exception it
// raised and the message of the compiler when the example does not compile.
//
// The exception is formatted here, while the example runs: its text is built by calling the
// exception (`__str__`, `format_exception`), which is a VM call that can collect, and the value
// of an exception is only reachable from the C++ stack of the caller.
struct Ran {
    bool        raised = false;
    std::string error;   // the message of the compiler when the example does not compile
    std::string raised_text;  // the last line of the traceback of the exception raised
};

// the last line of a traceback (`ValueError: bad`): the text of the exception the example raised
std::string last_traceback_line(rvm::VM& vm, rvm::TValue exc) {
    std::string           text  = vm.format_uncaught(exc);
    std::vector<std::string> lines = split_lines(text);
    while (!lines.empty() && lines.back().empty()) {
        lines.pop_back();
    }
    return lines.empty() ? "" : lines.back();
}

// Compiles the example like the code of exec() (`CompileMode::Single`: the value of an
// expression statement goes to sys.displayhook, `namespace_scope`: the names it reads and writes
// are the ones of the namespace it is given) and runs it in a closure of it, with `vm.out`
// swapped for `out`.
Ran run_example(rvm::VM& vm, rvm::Dict* ns, DoctestExample const& example, std::string const& id,
                std::stringstream& out) {
    Ran ran;

    rvm::CompileOptions options;
    options.filename        = "<doctest " + id + ">";
    options.mode            = rvm::CompileMode::Single;
    options.namespace_scope = true;
    // the names of the namespace are known only when it runs: nothing is folded on them
    options.fold_names = false;

    rvm::SyntaxErrorInfo info;
    rvm::Proto* proto = rvm::compile_code(vm, to_std(example.source), options, info);
    if (proto == nullptr) {
        ran.error = info.formatted.empty() ? info.msg : info.formatted;
        return ran;
    }

    rvm::Closure* fn       = vm.new_closure(proto, ns);
    rvm::TValue   fn_value = rvm::TValue::object(fn);
    // the Dict, the Closure and the Proto are GC objects: they are pinned for the whole run
    rvm::Pin pin(vm, {fn_value, rvm::TValue::object(ns)});

    Captured capture(vm, out);
    try {
        // the code compiled with namespace_scope takes its namespace as argument (Proto::uses_ns)
        if (proto->uses_ns) {
            vm.call_rooted(fn_value, {rvm::TValue::object(ns)});
        } else {
            vm.call_rooted(fn_value, {});
        }
    } catch (rvm::ScriptError& err) {
        ran.raised      = true;
        ran.raised_text = last_traceback_line(vm, err.exception);
    }
    return ran;
}


// the failure of one example: `detail` is the message of the compiler (SyntaxError) or the
// exception that was raised (Exception), `diff` the unified diff of the two outputs (Output)
DoctestFailure failure_of(std::string const& id, DoctestExample const& example,
                          std::string const& source, std::string const& want,
                          std::string const& got, DoctestFailure::Kind kind,
                          std::string const& detail, std::string const& diff = "") {
    DoctestFailure failure;
    failure.id           = id;
    failure.example_line = example.line;
    failure.source       = source;
    failure.want         = want;
    failure.got          = got;
    failure.kind         = kind;
    failure.exception    = detail;
    failure.diff         = diff;
    return failure;
}

}  // namespace

// ---------------------------------------------------------------------------
// the examples, checked by sema
// ---------------------------------------------------------------------------

namespace {

// the bindings of the module `module` are copied into the analyser `sema`: the value and the
// type of a name of the module are the ones every example sees, so a name keeps the type the
// module gave it in every example of the docstring ("one name, one type"). The forward
// references of the module are skipped: they are bindings of the module, not of an example, and
// the definition they name is bound by the copy of the same name below them. A name the analyser
// already binds (a builtin) keeps the binding it has.
void copy_module_bindings(SemanticAnalyser& sema, Bindings const* module) {
    if (module == nullptr) {
        return;
    }
    for (BindingEntry const& entry: module->bindings) {
        if (entry.forward || !entry.name) {
            continue;
        }
        if (sema.bindings.find(entry.name) != nullptr) {
            continue;
        }
        sema.bindings.add(entry.name, entry.value, entry.type, entry.type_id, entry.store_id);
    }
}

// does the module bind `name`? `Bindings::find` is not const (it is written through the hidden
// range of an analysis) and the bindings of the module are const here: the entries are read
// instead, the forward ones skipped like `Bindings::find` skips them
bool module_binds(Bindings const* module, StringRef const& name) {
    if (module == nullptr) {
        return false;
    }
    for (BindingEntry const& entry: module->bindings) {
        if (!entry.forward && entry.name == name) {
            return true;
        }
    }
    return false;
}

// what one example of a block binds: the names it bound and the types it gave them. An example
// is analysed in its own analyser, so without this the name an earlier example of the same
// docstring bound is undefined in the next one (`>>> x = double(2)` then `>>> x`), which is both
// a false `NameError` and a lost type. The value of a name is not carried over (it is a node of
// the snippet the example was analysed from); the type is, and so is the snippet it belongs to
// until the block is done
struct ExampleBindings {
    // one entry per name, in the order the example bound them, the last binding of a name last
    Array<BindingEntry> entries;
    // the types the entries hold, kept alive here: a type is a node of the snippet the example
    // was analysed from, and the snippet is freed when the example is done (the analyser of the
    // next example would otherwise own a freed type)
    std::vector<std::unique_ptr<Module>> snippets;

    // the entries of `sema` that `module` does not already bind: the names the example made of
    // its own (the builtins of the analyser and the names of the module keep their binding)
    void collect(SemanticAnalyser& sema, Bindings const* module, std::unique_ptr<Module> snippet) {
        bool any = false;
        for (BindingEntry const& entry: sema.bindings.bindings) {
            if (entry.forward || !entry.name) {
                continue;
            }
            if (module_binds(module, entry.name)) {
                continue;
            }
            entries.push_back(entry);
            any = true;
        }
        // the snippet of an example that bound nothing is not kept
        if (any) {
            snippets.push_back(std::move(snippet));
        }
    }

    // the entries are read into `into`, a name the analyser already binds keeps the binding it
    // has: the entries of a later example do not change the type a name of the module has. The
    // value of an entry is a node of the snippet an earlier example was analysed from, and that
    // snippet is freed: the entry carries the type and the type id only, never the node
    void apply(SemanticAnalyser& sema, Bindings const* module) const {
        for (BindingEntry const& entry: entries) {
            if (module_binds(module, entry.name)) {
                continue;
            }
            if (sema.bindings.find(entry.name) != nullptr) {
                continue;
            }
            sema.bindings.add(entry.name, nullptr, entry.type, entry.type_id, entry.store_id);
        }
    }
};

}  // namespace

Array<Diagnostic> check_doctest_block(DoctestBlock const& block, Module const& module) {
    Array<Diagnostic> out;
    // the file the block was read from and the source of the module: the records name its lines,
    // and the printer prints them
    std::string const             path  = to_std(block.filename);
    std::vector<std::string> const lines = split_lines(to_std(module.source));
    // the bindings the examples are checked against: the ones of the module the host gives
    // (`Module::bindings`). The analyser of the module is gone by the time the examples are
    // checked, so a module without them is checked against the builtins alone
    Bindings const* bindings = module.bindings;
    // the names the examples of one block bind, carried over to the examples after them: a
    // docstring is one narrative, `>>> x = double(2)` and then `>>> x` reads the `x` of the
    // example before it. The carry-over is local to the block and to this call (the Bindings of
    // the module are const here, and the analyser of the next example is seeded from them again)
    ExampleBindings carried;
    ImportLib*      lib      = ImportLib::instance();
    lib->runtime_module      = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };

    for (DoctestExample const& example: block.examples) {
        // `# doctest: +SKIP`: the example is not run, so it is not checked either
        if (example.directive.skip || block.module_default.skip) {
            continue;
        }
        String const source = example.source;
        if (strip_left(to_std(source)).empty()) {
            continue;
        }

        // the example is parsed as its own module: its lines are the lines of the snippet, the
        // `>>>` of the example on line 1
        std::string const text = to_std(source);
        StringBuffer      reader(text, to_string("<doctest>"));
        Lexer             lex(reader);
        Parser            parser(lex);
        std::unique_ptr<Module> snippet(parser.parse_module());
        if (parser.has_errors() || snippet == nullptr) {
            // the example does not parse: the run of its examples reports it (the compiler says
            // it), sema has nothing to say of it
            continue;
        }

        // what sema makes from the shared builtin types belongs to this analysis (as analyse_code
        // and the runner of `lython tests` do)
        GCObject* previous_owner = GCObject::shared_owner();
        GCObject::shared_owner() = snippet.get();

        // one analyser per example: a name keeps the type the module gave it in every example,
        // and what this example binds does not reach the next one
        SemanticAnalyser sema(lib);
        sema.rewrite_calls = false;

        // the example is analysed as a module of its own, like the module of the file is: the
        // statements of its body are analysed at the top level, so the names it binds are the
        // names of the module and the "one name, one type" rule sees one scope across the
        // examples of one docstring. The bindings of the module are copied into the analyser
        // rather than shared: the analyser of a module is built by `module()`, which binds the
        // names of the module as it walks them, and copying keeps every example of a docstring
        // reading the same names with the same types whatever the example before it did.
        struct OwnerGuard {
            SemanticAnalyser& self;
            Module*           saved = self.own;
            ~OwnerGuard() { self.own = saved; }
        } owner{sema, snippet.get()};
        copy_module_bindings(sema, bindings);
        // the names the examples of this block bound before this one, with the types they gave
        // them: a name the module binds keeps the type of the module
        carried.apply(sema, bindings);

        try {
            sema.exec(snippet.get(), 0);
        } catch (RecursionDepthError const&) {
            // the example is too deeply nested to be analysed: nothing is reported of it
        }

        // the records of this example, reported at the file of the module and at the line of the
        // example that made them: the nodes were analysed in a snippet, so their own lines are
        // the ones of that snippet (1, 2, ...) and not the ones of the file. An error on a `...`
        // line of the example is reported on that line of the file
        std::string const file = to_std(block.filename);
        // the columns of the record are the ones of the snippet; the line it is printed on is the
        // one of the file, where the example sits behind its indentation and its `>>> ` / `... `
        // prompt (`after_prompt` drops the prompt and the one space after it, so the prompt is
        // four characters and `example.indent` the indentation the extractor stripped). Adding
        // both makes the columns of the record the ones of that line of the file, which is what
        // the printer underlines. NOTE: `example.indent` is a *character* count while the
        // padding of the printer is byte based: the two agree for an ASCII source (every fixture
        // is), a tab indented docstring would be off.
        int const prompt = 4 + example.indent;
        for (Diagnostic const& diagnostic: sema.diagnostics(nullptr)) {
            int const off = std::max(0, diagnostic.range.lineno - 1);
            Diagnostic record;
            record.code      = diagnostic.code;
            record.severity  = diagnostic.severity;
            record.message   = diagnostic.message;
            record.file      = to_string(file);
            record.related   = diagnostic.related;
            record.line_file = to_string(file);
            record.line      = example.line + off;
            record.line_text = to_string(line_at(lines, record.line));
            // no anchor: the node it pointed at belongs to the snippet, which is gone with this
            // analysis (the printer and the JSON key on the remapped line, not on the node)
            record.range                 = diagnostic.range;
            record.range.col_offset     += prompt;
            record.range.end_col_offset = diagnostic.range.end_col_offset < 0
                                            ? DIAGNOSTIC_UNKNOWN
                                            : diagnostic.range.end_col_offset + prompt;
            out.push_back(record);
        }
        // the names this example bound are the ones the next example of the block sees: their
        // types, not their values (the values are nodes of this snippet). The snippet is kept
        // while a later example reads one of its types
        carried.collect(sema, bindings, std::move(snippet));

        GCObject::shared_owner() = previous_owner;
    }
    return out;
}

DoctestResult run_doctest_block(rvm::VM& vm, DoctestBlock const& block, rvm::Dict* globals,
                                DoctestRunnerOptions const& options) {
    DoctestResult result;
    std::string const id = block_id(block);

    rvm::Dict* ns  = copy_namespace(vm, globals);
    rvm::Pin   pin(vm, {rvm::TValue::object(ns)});

    for (DoctestExample const& example: block.examples) {
        // the directives of the example, the ones of the block (`# doctest: +NAME` on its own
        // line) and the ones the host gives (DoctestRunnerOptions::directives)
        DoctestDirective directive = example.directive;
        directive.merge(block.module_default);
        directive.merge(options.directives);

        // `# doctest: +SKIP`: the example is counted as skipped, it is not compiled and not run
        if (directive.skip) {
            result.skipped += 1;
            continue;
        }
        result.attempted += 1;

        std::string const source = to_std(example.source);
        std::string const want   = to_std(example.want);
        std::stringstream out;
        Ran               ran = run_example(vm, ns, example, id, out);
        std::string const got = out.str();

        // the example does not compile: nothing ran, the message of the compiler is the failure
        if (!ran.error.empty()) {
            result.failures.push_back(failure_of(id, example, source, want, "",
                                                 DoctestFailure::Kind::SyntaxError, ran.error));
            continue;
        }

        if (example.expect_exception) {
            if (!ran.raised) {
                result.failures.push_back(
                    failure_of(id, example, source, want, got, DoctestFailure::Kind::Exception,
                               "no exception was raised"));
                continue;
            }
            auto const [type, message] = exception_of(ran.raised_text);
            if (!exception_matches(directive, example, type, message)) {
                result.failures.push_back(failure_of(id, example, source, want, got,
                                                     DoctestFailure::Kind::Exception,
                                                     ran.raised_text));
            }
            continue;
        }

        // an example that raises was not expected to: the exception is the failure, whatever it
        // wrote before raising (as python's doctest: the traceback is compared, not the output)
        if (ran.raised) {
            result.failures.push_back(failure_of(id, example, source, want, got,
                                                 DoctestFailure::Kind::Exception,
                                                 ran.raised_text));
            continue;
        }

        // the expected output: `<BLANKLINE>` is an empty line, +NORMALIZE_WHITESPACE and
        // +ELLIPSIS relax the comparison (python's doctest.OutputChecker). With both directives
        // the two texts are normalised first and the wildcards are matched after (python does the
        // same: `_check_output` normalises, then `_ellipsis_match` runs on the normalised text).
        std::string expected = translate_blanklines(want);
        std::string actual   = strip_trailing_newline(got);
        if (directive.normalize_whitespace) {
            expected = normalize_whitespace(expected);
            actual   = normalize_whitespace(actual);
        }
        bool same = false;
        if (directive.ellipsis) {
            same = ellipsis_match(expected, actual);
        } else {
            // python's doctest strips the trailing newline of the expected output and of the
            // actual one, and nothing else: an expected output written with a trailing blank
            // line is not the same as one without it
            same = strip_trailing_newline(expected) == strip_trailing_newline(actual);
        }
        if (!same) {
            // the diff is written on the two texts that were compared: the actual one without
            // its last newline, the expected one with its `<BLANKLINE>` turned into a line
            result.failures.push_back(failure_of(id, example, source, want, got,
                                                 DoctestFailure::Kind::Output, "",
                                                 unified_diff(expected,
                                                              strip_trailing_newline(actual))));
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// collection
// ---------------------------------------------------------------------------

namespace {

// the blocks of one file, empty when the file is not doctested (unreadable, a module of the
// standard library)
DoctestList<DoctestBlock> blocks_of_file(std::string const& path) {
    std::string text;
    if (!read_file(path, text)) {
        return {};
    }
    if (is_document(path)) {
        DoctestKind const kind = fs::path(path).extension().string() == ".md"
                                     ? DoctestKind::Markdown
                                     : DoctestKind::ReStructuredText;
        return extract_text_doctests(to_string(path), to_string(text), kind);
    }
    if (!is_source(path)) {
        return {};
    }
    // a module the VM already provides (the standard library, a native module) is not doctested:
    // its examples are CPython's and running them needs the module itself
    if (rvm::provides_module(module_name(path))) {
        return {};
    }
    return extract_python_doctests(to_string(path), to_string(text));
}

}  // namespace

DoctestList<DoctestBlock> doctests_in_file(std::string const& path) {
    std::string const& library = rvm::default_library_dir();
    if (inside(path, library)) {
        return {};
    }
    return blocks_of_file(path);
}

DoctestList<DoctestBlock> doctests_in_text(std::string const& filename, std::string const& text) {
    if (is_document(filename)) {
        DoctestKind const kind = fs::path(filename).extension().string() == ".md"
                                     ? DoctestKind::Markdown
                                     : DoctestKind::ReStructuredText;
        return extract_text_doctests(to_string(filename), to_string(text), kind);
    }
    return extract_python_doctests(to_string(filename), to_string(text));
}

DoctestList<DoctestBlock> collect_doctests(std::vector<std::string> const& paths) {
    DoctestList<DoctestBlock> blocks;
    std::string const&        library = rvm::default_library_dir();

    for (std::string const& path: paths) {
        if (fs::is_regular_file(path)) {
            if (inside(path, library)) {
                continue;
            }
            for (DoctestBlock const& block: blocks_of_file(path)) {
                blocks.push_back(block);
            }
            continue;
        }
        if (!fs::is_directory(path)) {
            continue;
        }
        std::error_code error;
        fs::recursive_directory_iterator it(path, fs::directory_options::skip_permission_denied,
                                           error);
        for (fs::recursive_directory_iterator end; !error && it != end;
             it.increment(error)) {
            if (!it->is_regular_file(error) || error) {
                continue;
            }
            std::string const file = it->path().generic_string();
            if (inside(file, library)) {
                continue;
            }
            for (DoctestBlock const& block: blocks_of_file(file)) {
                blocks.push_back(block);
            }
        }
    }
    return blocks;
}

DoctestResult run_doctest_file(rvm::VM& vm, rvm::Dict* globals, std::string const& path,
                               DoctestRunnerOptions const& options) {
    DoctestResult result;
    for (DoctestBlock const& block: doctests_in_file(path)) {
        DoctestResult ran = run_doctest_block(vm, block, globals, options);
        result.attempted += ran.attempted;
        result.skipped   += ran.skipped;
        for (DoctestFailure const& failure: ran.failures) {
            result.failures.push_back(failure);
        }
    }
    return result;
}

}  // namespace lython