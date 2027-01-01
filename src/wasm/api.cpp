// The JS API of the WebAssembly bundles (ES modules made with MODULARIZE): what the playground
// (web/playground) and the node tests (tests/wasm) use. This file makes two bundles:
//
//   lython.js + lython.wasm            Session.run() returns the result: the waits of the
//                                      program (time.sleep, asyncio's timers) block the thread
//   lython-jspi.js + lython-jspi.wasm  (LY_WASM_JSPI) Session.run() returns a Promise: the VM is
//                                      suspended while the program waits (JSPI, WebAssembly
//                                      JavaScript Promise Integration) and the JS event loop
//                                      runs: timers, messages, the output shown while it runs
//
//   import createLython from "./lython-jspi.js";   // or "./lython.js"
//   const ly = await createLython();
//
//   const session = new ly.Session();          // the files the programs can import
//   session.addFile("helper.py", "def f(): return 1\n");
//   session.setOutput((stream, text) => ...);  // (JSPI) what the program printed, while it runs
//   const r = await session.run("import helper\nprint(helper.f())\n", "main.py");
//   // r: {ok, stdout, stderr, status, exited, error} (stdout / stderr: all the output)
//   session.delete();                           // embind objects are freed by hand
//
//   ly.suspending         // true in the JSPI bundle (run() returns a Promise)
//   ly.format(code)       // {ok, output, error}  the code printed back from its AST
//   ly.tokens(code)       // {ok, output, error}  the tokens of the lexer
//   ly.lowered(code)      // {ok, output, error}  the A-normal form the compiler gets
//   ly.sema(code)         // {ok, output, error, diagnostics}  the errors of the semantic analysis
//                          //   (types, names); `diagnostics` is their JSON document
//   ly.ast(code)          // {ok, output, error}  the AST of the code as a JSON document
//                          //   (one object per node: its stable id, its kind, its range, the type
//                          //   sema gave it, its fields); `output` the JSON text of that document
//   ly.ast_json(code)      // the JSON text of the same document, and nothing else: a string when
//                          //   the code parses, false when it does not (the error of the parser)
//   ly.disassemble(code)  // {ok, output, error}  the bytecode of the register VM
//   ly.capabilities()     // the names of the capabilities a Session can grant
//
//   session.setInput(() => ...);            // (JSPI) the line input() / sys.stdin reads: a string
//                                            // or a Promise of it, false at the end (EOFError).
//                                            // A page may give the lines with their newline: one
//                                            // trailing newline is removed
//
// Every run makes a new VM: no state is kept between runs, except the files of the session.
// The VM gets the capabilities of the session (Session.setCapabilities(["clock", ...]), the names
// of ly.capabilities(): the case, the '_' and the '-' do not matter, "FileRead" and "FILE-READ"
// name file_read); by default everything but the disk (file_read, file_write), the process' stdin /
// stdout / stderr (input, output: print() is captured), sys.argv and os.environ (environment),
// threads and the network (no sockets: the portable loop has no I/O). With the input capability
// and a handler (Session.setInput, JSPI only) input() and sys.stdin read what the page gives:
// the VM is suspended while it waits for the line, the prompt goes to the output handler.
// Without the capability they raise a PermissionError; with the capability but without a handler
// the input is empty (EOFError): the page never reads the process' stdin (std::cin,
// window.prompt()).
// The modules are found in the frozen stdlib and in the files of the session (a MemoryFileSystem,
// "/" is sys.path).
//
// JSPI (the browsers that have WebAssembly.Suspending: Chrome / Edge 137+, node with
// --experimental-wasm-jspi): the VM runs the "host" event loop backend (rvm/loop.h): while the
// program waits for a timer (asyncio, time.sleep) the VM is suspended on a setTimeout, and a
// program that runs without waiting yields every 0.1 s (in print and in a busy asyncio loop).
// The output handler is called before each suspension with the new output. One run at a time:
// a run() while another one is suspended rejects (the suspended VM owns the C stack); the other
// functions (format, ...) can be called while a run is suspended. The session must not be
// deleted before its run is done.
//
// Without JSPI (lython.js): run() returns when the program is done, time.sleep() and asyncio's
// timers (the portable loop) wait by blocking the thread: fine in node or in a Web Worker, it
// freezes the page when it runs on the main thread of a browser.

#include "ast/ops.h"
#include "ast_json.h"
#include "diagnostics_json.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "lowering/anf.h"
#include "parser/parser.h"
#include "rvm/capabilities.h"
#include "rvm/compiler.h"
#include "rvm/library.h"
#include "rvm/loader.h"
#include "rvm/loop.h"
#include "rvm/object.h"
#include "rvm/vm.h"
#include "sema/sema.h"
#include "utilities/printing.h"
#include "utilities/recursion.h"
#include "utilities/strings.h"

#ifndef LY_WASM_JSPI
#define LY_WASM_JSPI 0
#endif

#include <emscripten/bind.h>
#include <emscripten/val.h>
#if LY_WASM_JSPI
#include <emscripten/em_js.h>
#endif

#include <cstdlib>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using emscripten::val;

namespace lython {
namespace wasm {

namespace {

// the capabilities and the names they are granted by: the single list of rvm/capabilities.cpp.
// The JS API prints the snake_case names (ly.capabilities(), Session.capabilities()); granting
// takes either spelling, rvm::parse_capability ignores the case, the '_' and the '-'
std::vector<rvm::CapabilityName> const& capability_names() { return rvm::capability_js_names(); }

rvm::Capabilities default_capabilities() {
    return rvm::Capabilities{
        rvm::Capability::Clock,
        rvm::Capability::Random,
        rvm::Capability::EventLoop,
        rvm::Capability::Exit,
    };
}

void quiet() {
    static bool done = false;
    if (!done) {
        outlog().disable_all();
        done = true;
    }
}

std::string absolute(std::string const& path) {
    return !path.empty() && path.front() == '/' ? path : "/" + path;
}

val text_result(bool ok, std::string const& output, std::string const& error) {
    val r       = val::object();
    r.set("ok", ok);
    r.set("output", output);
    r.set("error", error);
    return r;
}

// parses `code`, the error message when it does not parse
lython::Module* parse(std::string const& code, std::string& error) {
    StringBuffer reader(lython::String(code.c_str()), lython::String("<playground>"));
    Lexer        lex(reader);
    Parser       parser(lex);
    lython::Module* mod = parser.parse_module();
    if (parser.has_errors()) {
        StringStream ss;
        parser.show_diagnostics(ss);
        error = std::string("SyntaxError: ") + ss.str().c_str();
        delete mod;
        return nullptr;
    }
    return mod;
}

}  // namespace

#if LY_WASM_JSPI
// suspends the VM until a timer of the JS event loop fires after `ms` (< 0: no timer), or a JS
// operation the VM waits for is done (Module.lyWake: a fetch of the module js). JSPI: the export
// that called it returns a Promise
EM_ASYNC_JS(void, ly_suspend, (double ms), {
    await new Promise((resolve) => {
        const timer = ms >= 0 ? setTimeout(resolve, Math.ceil(ms)) : null;
        Module.lyWake = () => {
            if (timer !== null) {
                clearTimeout(timer);
            }
            resolve();
        };
        if (Module.lyReady && Module.lyReady.length > 0) {
            Module.lyWake();
        }
    });
    Module.lyWake = null;
});

// The JS operations of the module js (a fetch): started with the watch id of the asyncio
// future that waits for it; once done its id is in Module.lyReady (taken by the host's wait, which
// posts it to the loop) and its result in Module.lyDone
EM_JS_DEPS(ly_js, "$UTF8ToString");

EM_JS(void, ly_fetch_start, (const char* url, double id), {
    Module.lyReady ??= [];
    Module.lyDone ??= new Map();
    Module.lyPending = (Module.lyPending ?? 0) + 1;
    fetch(UTF8ToString(url))
        .then(async (response) => {
            if (!response.ok) {
                throw new Error(`HTTP ${response.status} ${response.statusText}`);
            }
            return response.text();
        })
        .then((text) => Module.lyDone.set(id, { ok: true, text }),
              (e) => Module.lyDone.set(id, { ok: false, text: String(e && e.message || e) }))
        .finally(() => {
            Module.lyPending -= 1;
            Module.lyReady.push(id);
            if (Module.lyWake) {
                Module.lyWake();
            }
        });
});

// the id of a done operation, -1 when there is none
EM_JS(double, ly_take_ready, (), {
    return Module.lyReady && Module.lyReady.length > 0 ? Module.lyReady.shift() : -1;
});

EM_JS(int, ly_js_pending, (), { return Module.lyPending ?? 0; });

// The standard input of the page: the handler of the run that is suspended (Session.setInput,
// put in Module.lyIn.fn by Session::run, a slot ly_input_slot makes: it is not a property of the
// Module object) gives the line the program reads (a string, or a Promise of it), false / null /
// undefined at the end of the input (an EOFError). The line comes back as a C string the caller
// frees (stringToNewUTF8), 0 at the end of the input. The VM is suspended while the promise is
// pending (JSPI): the JS event loop runs meanwhile
EM_JS_DEPS(ly_input, "$stringToNewUTF8");

EM_ASYNC_JS(char*, ly_input_line, (), {
    const fn = Module.lyIn && Module.lyIn.fn;
    let answer = null;
    if (typeof fn === "function") {
        try {
            answer = await fn();
        } catch (e) {
            answer = false;
        }
    }
    if (answer === false || answer === null || answer === undefined) {
        return 0;
    }
    return stringToNewUTF8(String(answer));
});

// the slot of the handler of the input (Module.lyIn)
EM_JS(void, ly_input_slot, (), { Module.lyIn ??= {}; });

// the python side of the module js (the JSPI bundle only)
// src/wasm/js.py, embedded at build time (scripts/embed_python.py)
extern char const js_module_source[];

rvm::TValue js_fetch_start(rvm::VM& vm, rvm::TValue, rvm::CallArgs const& args) {
    vm.require(rvm::Capability::Network, "fetch");
    if (args.npos != 2 || !args[0].is<rvm::String>() || !args[1].is_int()) {
        vm.raise(vm.b.TypeError, "fetch_start(url, id)");
    }
    ly_fetch_start(args[0].as<rvm::String>()->data.c_str(), double(args[1].as_int()));
    return rvm::TValue::none();
}

rvm::TValue js_fetch_result(rvm::VM& vm, rvm::TValue, rvm::CallArgs const& args) {
    if (args.npos != 1 || !args[0].is_int()) {
        vm.raise(vm.b.TypeError, "fetch_result(id)");
    }
    val done = val::module_property("lyDone");
    val key(double(args[0].as_int()));
    if (done.isUndefined() || !done.call<bool>("has", key)) {
        vm.raise(vm.b.ValueError, "no result for this fetch");
    }
    val result = done.call<val>("get", key);
    done.call<bool>("delete", key);
    std::string text = result["text"].as<std::string>();
    if (!result["ok"].as<bool>()) {
        vm.raise(vm.b.OSError, "fetch failed: " + text);
    }
    return vm.str(text);
}

rvm::TValue module_js_native(rvm::VM& vm, rvm::TValue, rvm::CallArgs const&) {
    rvm::Module* mod = vm.new_module("_js");
    rvm::Pin     pin(vm, {rvm::TValue::object(mod)});
    vm.def(mod->globals, "fetch_start", js_fetch_start);
    vm.def(mod->globals, "fetch_result", js_fetch_result);
    return rvm::TValue::object(mod);
}

// removes one trailing newline of the answer of the page (a page may give lines with it): the
// lines of sys.stdin get their newline back (host_read_line), input() gets the line as it is
std::string strip_newline(std::string text) {
    if (!text.empty() && text.back() == '\n') {
        text.pop_back();
        if (!text.empty() && text.back() == '\r') {
            text.pop_back();
        }
    }
    return text;
}

#endif  // LY_WASM_JSPI

class Session;

// the session whose run is suspended or running (one at a time)
Session* running = nullptr;

// the host that does the waits of the VMs of the runs (JSHost below; null without JSPI)
rvm::LoopHost* page_host = nullptr;

#if LY_WASM_JSPI
// the standard input of a run: what the page gives (JSInput below, defined after Session: it
// flushes the output of the run that is suspended before it asks)
std::unique_ptr<rvm::VMInput> make_page_input();
#endif

class Session {
    public:
    Session(): fs(std::make_shared<rvm::MemoryFileSystem>()), caps(default_capabilities()) {
        quiet();
    }

    void add_file(std::string const& path, std::string const& content) { fs->add(absolute(path), content); }
    void clear_files() { fs->files.clear(); }

    val files() const {
        val out = val::array();
        for (auto const& item: fs->files) {
            out.call<void>("push", item.first);
        }
        return out;
    }

    // the names of rvm::capability_names(), unknown names are an error
    void set_capabilities(val names) {
        rvm::Capabilities granted;
        unsigned          n = names["length"].as<unsigned>();
        for (unsigned i = 0; i < n; ++i) {
            std::string name = names[i].as<std::string>();
            try {
                granted = granted.with(rvm::parse_capability(name));
            } catch (std::invalid_argument const& error) {
                // the same Error the unknown names raised before: embind takes a std::string
                val::global("Error").new_(std::string(error.what())).throw_();
            }
        }
        caps = granted;
    }

    val capabilities() const {
        val out = val::array();
        for (rvm::CapabilityName const& c: capability_names()) {
            if (caps.has(c.second)) {
                out.call<void>("push", std::string(c.first));
            }
        }
        return out;
    }

    // fn(stream, text), stream: "stdout" / "stderr", called with the new output before the VM is
    // suspended (JSPI only: the other bundle never calls it); null removes it
    void set_output(val fn) { output = fn; }

    // fn(): the line the program's input() / sys.stdin reads (a string, or a Promise of it),
    // false / null / undefined at the end of the input (an EOFError). JSPI only (the other
    // bundle never calls it). The "input" capability is needed too: without it input() raises a
    // PermissionError, with it but without a handler the input is empty (EOFError): the page
    // never reads the process' stdin. Null removes the handler. The handler is called while the
    // run is suspended: it must not start another run (the session's) nor delete the session. It
    // gets no prompt: the VM wrote it to its own output (shown by the output handler, if there is
    // one). The handler of a run is the one of the session that started it (run() puts it where
    // the JS side reads it): two sessions cannot overwrite each other
    void set_input(val fn) { input = fn; }

    // calls the output handler with what the VM printed since the last call: the streams of the
    // run are moved to `out_sent` / `err_sent` (no copy of the whole output at each call)
    void flush_output() {
        if (output.isNull() || output.isUndefined() || caps.has(rvm::Capability::Output)) {
            return;
        }
        auto send = [&](const char* name, std::stringstream& stream, std::string& sent) {
            std::string text = stream.str();
            // up to the last whole utf-8 character (a write of bytes can split one)
            std::size_t end = text.size();
            for (std::size_t back = 1; back <= 3 && back <= text.size(); back++) {
                unsigned char c = text[end - back];
                if ((c & 0xC0) != 0x80) {
                    std::size_t length = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                    if (length > back) {
                        end -= back;
                    }
                    break;
                }
            }
            if (end == 0) {
                return;
            }
            stream.str("");
            stream << text.substr(end);
            text.resize(end);
            sent += text;
            output(std::string(name), text);
        };
        send("stdout", out_stream, out_sent);
        send("stderr", err_stream, err_sent);
    }

    // runs `code` as __main__ in a new VM: {ok, stdout, stderr, status, exited, error}
    val run(std::string const& code, std::string const& filename) {
        if (running != nullptr) {
            val::global("Error").new_(std::string("a program is already running: wait for its run() to end")).throw_();
        }
        rvm::VM vm(caps);
        vm.loop_host.host = page_host;
        vm.loop_backend   = page_host != nullptr ? "host" : "portable";
        vm.path         = {"/"};
        vm.loaders.push_back(rvm::memory_loader(fs));
#if LY_WASM_JSPI
        // the module js: its python side is a file of another loader (not in the session's)
        static std::shared_ptr<rvm::MemoryFileSystem> js_files;
        if (!js_files) {
            js_files = std::make_shared<rvm::MemoryFileSystem>();
            js_files->add("/js.py", js_module_source);
        }
        vm.loaders.push_back(rvm::memory_loader(js_files));
        vm.def("__native_module__js", module_js_native);
#endif

        // the output of the program (without Output: it writes to the process, node's stdout)
        out_stream.str("");
        err_stream.str("");
        out_sent.clear();
        err_sent.clear();
        if (!caps.has(rvm::Capability::Output)) {
            vm.out = &out_stream;
            vm.err = &err_stream;
        }
        // the page has no process stdin: with the "input" capability and no handler the input is
        // empty (input(): EOFError), never std::cin (window.prompt() in a browser)
        std::istringstream no_input;
        if (vm.in != nullptr) {
            vm.in = &no_input;
        }
        std::string    file = absolute(filename.empty() ? "main.py" : filename);
        rvm::RunResult result;
        running = this;
#if LY_WASM_JSPI
        // the standard input of the page: the handler of this session, put where the JS side
        // reads it (Module.lyIn.fn) for the whole run: two sessions cannot overwrite each other,
        // and the closure is not kept alive after the run. The "input" capability is still the
        // gate: without it input() and sys.stdin raise a PermissionError
        ly_input_slot();
        val::module_property("lyIn").set(
            "fn", input.isNull() || input.isUndefined() ? val::null() : input);
        if (caps.has(rvm::Capability::Input) && !input.isNull() && !input.isUndefined()) {
            vm.input_host = make_page_input();
        }
#endif
        try {
            result = vm.run_source(code, file);
            // atexit, the finalizers of the objects left (their output is part of the run)
            vm.shutdown();
        } catch (...) {
            running = nullptr;
#if LY_WASM_JSPI
            val::module_property("lyIn").set("fn", val::null());
#endif
            throw;
        }
        running = nullptr;
#if LY_WASM_JSPI
        val::module_property("lyIn").set("fn", val::null());
#endif

        std::string out = out_sent + out_stream.str();
        std::string err = err_sent + err_stream.str();
        out_stream.str("");
        err_stream.str("");
        out_sent.clear();
        err_sent.clear();

        int status = 0;
        if (!result.ok) {
            status = result.exited ? result.exit_code : 1;
        }

        val r = val::object();
        r.set("ok", result.ok);
        r.set("stdout", out);
        r.set("stderr", err);
        r.set("error", result.error);
        r.set("exited", result.exited);
        r.set("status", status);
        return r;
    }

    private:
    std::shared_ptr<rvm::MemoryFileSystem> fs;
    rvm::Capabilities                      caps;
    val                                    output = val::null();
    val                                    input  = val::null();
    std::stringstream                      out_stream;  // the output of the run, not sent yet
    std::stringstream                      err_stream;
    std::string                            out_sent;  // the output given to `output`
    std::string                            err_sent;
};

#if LY_WASM_JSPI
// the waits of the VMs (rvm/loop.h): the output so far, then the JS event loop runs. Only a run
// (an export that returns a Promise) can be suspended: elsewhere the wait returns at once
struct JSHost: rvm::LoopHost {
    void wait(rvm::VM& vm, double seconds) override {
        if (running == nullptr) {
            return;
        }
        running->flush_output();
        ly_suspend(seconds < 0 ? -1.0 : seconds * 1000.0);
        // the JS operations that are done: their futures are set by the loop
        for (double id = ly_take_ready(); id >= 0; id = ly_take_ready()) {
            if (vm.loop != nullptr) {
                vm.loop->inbox()->post(int64_t(id));
            }
        }
    }

    bool busy() override { return running != nullptr && ly_js_pending() > 0; }
};

JSHost js_host;

struct InstallHost {
    InstallHost() { page_host = &js_host; }
} install_host;

// the standard input of the page (see ly_input_line): what the program printed so far is sent to
// the output handler first (the prompt of input() is part of it), then the VM is suspended until
// the page answers (Module.lyIn.fn, Session.setInput)
class JSInput: public rvm::VMInput {
    public:
    JSInput() = default;

    bool line(rvm::VM&, std::string& text) override {
        if (running != nullptr) {
            running->flush_output();
        }
        char* p = ly_input_line();
        if (p == nullptr) {
            return false;
        }
        text = strip_newline(p);
        free(p);
        return true;
    }
};

std::unique_ptr<rvm::VMInput> make_page_input() { return std::make_unique<JSInput>(); }
#endif

// the code printed back from its AST
val format(std::string const& code) {
    quiet();
    std::string     error;
    lython::Module* mod = parse(code, error);
    if (mod == nullptr) {
        return text_result(false, "", error);
    }
    StringStream ss;
    try {
        print(static_cast<Node const*>(mod), ss);
    } catch (RecursionDepthError const& err) {
        delete mod;
        return text_result(false, "", std::string("RecursionError: ") + err.what());
    }
    delete mod;
    return text_result(true, ss.str().c_str(), "");
}

// the tokens of the lexer, one per line
val tokens(std::string const& code) {
    quiet();
    StringBuffer      reader(lython::String(code.c_str()), lython::String("<playground>"));
    Lexer             lex(reader);
    std::stringstream ss;
    try {
        lex.debug_print(ss);
    } catch (std::exception const& err) {
        return text_result(false, ss.str(), err.what());
    }
    return text_result(true, ss.str(), "");
}

// the A-normal form of the code (what the compiler of the register VM gets)
val lowered(std::string const& code) {
    quiet();
    std::string     error;
    lython::Module* mod = parse(code, error);
    if (mod == nullptr) {
        return text_result(false, "", error);
    }
    ANormalForm anf;
    std::string output;
    bool        ok = true;
    try {
        Module* low = cast<Module>(anf.module(mod, 0));
        output      = str(low).c_str();
        delete low;
    } catch (RecursionDepthError const& err) {
        ok    = false;
        error = std::string("RecursionError: ") + err.what();
    }
    delete mod;
    return text_result(ok, output, error);
}

// the semantic analysis (names, types): not ok when it finds errors, `error` has all of them
// (the text of the records of src/diagnostics.h), `diagnostics` the records themselves as a JSON
// document (code, severity, message, file, range) the playground draws: always a JSON array,
// `[]` when the program has none.
// The VM does not need it, a program with errors can still run
val sema(std::string const& code) {
    quiet();
    // the modules of the VM: the ones it has the source of are analysed by sema, the native
    // modules (C++ code) are bound with unknown content
    ImportLib::instance()->runtime_module = [](lython::String const& name) {
        return (LY_WASM_JSPI && name == "js") || rvm::provides_module(std::string(name.c_str()));
    };
    ImportLib::instance()->read_source = [](lython::String const& name) {
        ImportLib::ModuleSource source;
        std::string             code;
        std::string             file;
        if (rvm::module_source(std::string(name.c_str()), code, file)) {
            source.code = lython::String(code.c_str());
            source.file = lython::String(file.c_str());
        }
        return source;
    };

    // the lexer is kept: the errors show its source lines
    StringBuffer    reader(lython::String(code.c_str()), lython::String("<playground>"));
    Lexer           lex(reader);
    Parser          parser(lex);
    lython::Module* mod = parser.parse_module();
    StringStream    ss;
    std::string     error;
    Array<Diagnostic> diagnostics;
    if (parser.has_errors()) {
        // the records of the parser are the diagnostics of the program too
        diagnostics = parser.diagnostics();
        parser.show_diagnostics(ss);
        error = std::string("SyntaxError: ") + ss.str().c_str();
    } else {
        try {
            SemanticAnalyser analyser;
            analyser.exec(mod, 0);
            diagnostics = analyser.diagnostics(&lex);
            if (analyser.has_errors()) {
                ss << "Semantic errors (" << analyser.errors.size() << ")\n";
                analyser.show_diagnostic(ss, &lex);
                error = ss.str().c_str();
            }
        } catch (RecursionDepthError const& err) {
            error = std::string("RecursionError: ") + err.what();
        }
    }
    delete mod;
    val result = text_result(error.empty(), error.empty() ? "no errors\n" : "", error);
    // the records as a JSON document, `[]` when the program has none
    result.set("diagnostics", diagnostics_to_json(diagnostics));
    return result;
}

// the AST of the code as a JSON document (src/ast_json.h): one object per node, with the stable id
// the parser gave it, its kind, its range, the type sema gave it and its fields. `output` is the
// JSON text of that document; when the code does not parse (or the analysis of it does not end) the
// error of the parser (or of the analysis) is `error` and `output` is empty.
//
// The code is parsed and analysed: sema writes the types onto the nodes the document reads, so a
// `Name` of the document holds its type. The records of the analysis are not part of the document,
// `ly.sema(code)` gives them.
//
// The document is the text and nothing but the text: a page reads it with `JSON.parse`, so no JSON
// value crosses the embind boundary here (`json::Value` is not a registered embind type).
std::string ast_document(std::string const& code, std::string& error) {
    // the lexer is kept: the ranges of the document are the locations of the source
    StringBuffer    reader(lython::String(code.c_str()), lython::String("<playground>"));
    Lexer           lex(reader);
    Parser          parser(lex);
    lython::Module* mod = parser.parse_module();
    StringStream    ss;
    if (parser.has_errors()) {
        parser.show_diagnostics(ss);
        error = std::string("SyntaxError: ") + ss.str().c_str();
        delete mod;
        return "";
    }
    try {
        SemanticAnalyser analyser;
        analyser.exec(mod, 0);
    } catch (RecursionDepthError const& err) {
        error = std::string("RecursionError: ") + err.what();
        delete mod;
        return "";
    }
    std::string output;
    try {
        output = ast_to_json(mod);
    } catch (std::exception const& err) {
        // the export of a module the passes did not make (a node of a kind it does not write)
        error = std::string("AstJsonError: ") + err.what();
        delete mod;
        return "";
    }
    delete mod;
    return output;
}

val ast(std::string const& code) {
    quiet();
    std::string error;
    std::string output = ast_document(code, error);
    return text_result(error.empty(), output, error);
}

// the same document as text and nothing else: the string of the document, or false when the code
// does not parse (the error of the parser then). `ly.ast` answers the same text with the ok and the
// error of the analysis next to it
val ast_json(std::string const& code) {
    quiet();
    std::string error;
    std::string output = ast_document(code, error);
    if (!error.empty()) {
        return val(false);
    }
    return val(output);
}

// the bytecode of the register VM
val disassemble(std::string const& code) {
    quiet();
    rvm::VM     vm(rvm::Capabilities::none());
    std::string error;
    rvm::Proto* proto = rvm::compile_source(vm, code, "<playground>", error);
    if (proto == nullptr) {
        return text_result(false, "", error);
    }
    std::stringstream ss;
    vm.disassemble(proto, ss);
    return text_result(true, ss.str(), "");
}

val capability_list() {
    val out = val::array();
    for (rvm::CapabilityName const& c: capability_names()) {
        out.call<void>("push", std::string(c.first));
    }
    return out;
}

}  // namespace wasm
}  // namespace lython

EMSCRIPTEN_BINDINGS(lython) {
    using namespace lython::wasm;

    emscripten::class_<Session>("Session")
        .constructor<>()
        .function("addFile", &Session::add_file)
        .function("clearFiles", &Session::clear_files)
        .function("files", &Session::files)
        .function("setCapabilities", &Session::set_capabilities)
        .function("capabilities", &Session::capabilities)
        .function("setOutput", &Session::set_output)
        .function("setInput", &Session::set_input)
#if LY_WASM_JSPI
        .function("run", &Session::run, emscripten::async());
#else
        .function("run", &Session::run);
#endif

    emscripten::function("format", &format);
    emscripten::function("tokens", &tokens);
    emscripten::function("lowered", &lowered);
    emscripten::function("sema", &sema);
    emscripten::function("ast", &ast);
    emscripten::function("ast_json", &ast_json);
    emscripten::function("disassemble", &disassemble);
    emscripten::function("capabilities", &capability_list);
    emscripten::constant("suspending", bool(LY_WASM_JSPI));
}
