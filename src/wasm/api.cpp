// The JS API of the WebAssembly bundle (lython.js + lython.wasm, an ES module made with
// MODULARIZE): what the playground (web/playground) and the node tests (tests/wasm) use.
//
//   import createLython from "./lython.js";
//   const ly = await createLython();
//
//   const session = new ly.Session();          // the files the programs can import
//   session.addFile("helper.py", "def f(): return 1\n");
//   const r = session.run("import helper\nprint(helper.f())\n", "main.py");
//   // r: {ok, stdout, stderr, status, exited, error}
//   session.delete();                           // embind objects are freed by hand
//
//   ly.format(code)       // {ok, output, error}  the code printed back from its AST
//   ly.tokens(code)       // {ok, output, error}  the tokens of the lexer
//   ly.lowered(code)      // {ok, output, error}  the A-normal form the compiler gets
//   ly.disassemble(code)  // {ok, output, error}  the bytecode of the register VM
//   ly.capabilities()     // the names of the capabilities a Session can grant
//
// Every run makes a new VM: no state is kept between runs, except the files of the session.
// The VM gets the capabilities of the session (Session.setCapabilities(["clock", ...])); by
// default everything but the disk (FileRead, FileWrite), the process' stdin / stdout / stderr
// (Input, Output: print() is captured), sys.argv and os.environ (Environment), threads and the
// network (no sockets: the portable loop has no I/O). The modules are found in the frozen stdlib
// and in the files of the session (a MemoryFileSystem, "/" is sys.path).
//
// Blocking: run() returns when the program is done. time.sleep() and asyncio's timers (the
// portable loop) wait by blocking the thread: fine in node or in a Web Worker, it freezes the
// page when it runs on the main thread of a browser.

#include "ast/ops.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "lowering/anf.h"
#include "parser/parser.h"
#include "rvm/compiler.h"
#include "rvm/vm.h"
#include "utilities/printing.h"
#include "utilities/recursion.h"
#include "utilities/strings.h"

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <memory>
#include <sstream>
#include <string>

using emscripten::val;

namespace lython {
namespace wasm {

namespace {

struct CapabilityName {
    const char*     name;
    rvm::Capability cap;
};

const CapabilityName capability_names[] = {
    {"file_read", rvm::Capability::FileRead},
    {"output", rvm::Capability::Output},
    {"clock", rvm::Capability::Clock},
    {"random", rvm::Capability::Random},
    {"event_loop", rvm::Capability::EventLoop},
    {"environment", rvm::Capability::Environment},
    {"exit", rvm::Capability::Exit},
    {"threads", rvm::Capability::Threads},
    {"file_write", rvm::Capability::FileWrite},
    {"input", rvm::Capability::Input},
    {"network", rvm::Capability::Network},
};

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

    // the names of capability_names, unknown names are an error
    void set_capabilities(val names) {
        rvm::Capabilities granted;
        unsigned          n = names["length"].as<unsigned>();
        for (unsigned i = 0; i < n; ++i) {
            std::string name  = names[i].as<std::string>();
            bool        found = false;
            for (CapabilityName const& c: capability_names) {
                if (name == c.name) {
                    granted = granted.with(c.cap);
                    found   = true;
                }
            }
            if (!found) {
                val::global("Error").new_(std::string("unknown capability: ") + name).throw_();
            }
        }
        caps = granted;
    }

    val capabilities() const {
        val out = val::array();
        for (CapabilityName const& c: capability_names) {
            if (caps.has(c.cap)) {
                out.call<void>("push", std::string(c.name));
            }
        }
        return out;
    }

    // runs `code` as __main__ in a new VM: {ok, stdout, stderr, status, exited, error}
    val run(std::string const& code, std::string const& filename) {
        rvm::VM vm(caps);
        vm.loop_backend = "portable";
        vm.path         = {"/"};
        vm.loaders.push_back(rvm::memory_loader(fs));

        std::string    file   = absolute(filename.empty() ? "main.py" : filename);
        rvm::RunResult result = vm.run_source(code, file);

        // with Output the program wrote to the process (node's stdout), nothing is captured
        std::string out = caps.has(rvm::Capability::Output) ? "" : vm.captured_stdout();
        std::string err = caps.has(rvm::Capability::Output) ? "" : vm.captured_stderr();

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
};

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
    for (CapabilityName const& c: capability_names) {
        out.call<void>("push", std::string(c.name));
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
        .function("run", &Session::run);

    emscripten::function("format", &format);
    emscripten::function("tokens", &tokens);
    emscripten::function("lowered", &lowered);
    emscripten::function("disassemble", &disassemble);
    emscripten::function("capabilities", &capability_list);
}
