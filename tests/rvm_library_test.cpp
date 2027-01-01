#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "libtest.h"
#include "revision_data.h"
#include "rvm/library.h"
#include "rvm/vm.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

// The standard library (lib/, rvm/library.h) is optional: the VM core runs the programs that do
// not import it, the others fail with a ModuleNotFoundError of a library module

using namespace lython;
namespace fs = std::filesystem;

namespace {

std::string read(fs::path const& path) {
    std::ifstream     file(path);
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

fs::path source_dir() { return fs::path(_SOURCE_DIRECTORY); }

struct Run {
    rvm::RunResult result;
    std::string    out;
    std::string    err;
};

// runs `code` in a VM without the standard library
Run run_core(std::string const& code, std::string const& filename = "<string>") {
    outlog().disable_all();
    std::stringstream out;
    std::stringstream err;
    rvm::VM           vm;
    vm.set_library("");
    vm.out = &out;
    vm.err = &err;
    Run r;
    r.result = vm.run_source(code, filename);
    vm.shutdown();
    r.out = out.str();
    r.err = err.str();
    return r;
}

// the last line of the traceback of a failed run
std::string error_line(rvm::RunResult const& result) {
    std::string text = result.error;
    while (!text.empty() && text.back() == '\n') {
        text.pop_back();
    }
    return text.substr(text.rfind('\n') + 1);
}

// the module of `ModuleNotFoundError: No module named 'name'...`, empty for another error
std::string missing_module(std::string const& line) {
    std::string const prefix = "ModuleNotFoundError: No module named '";
    if (line.compare(0, prefix.size(), prefix) != 0) {
        return "";
    }
    std::size_t end = line.find('\'', prefix.size());
    return end == std::string::npos ? "" : line.substr(prefix.size(), end - prefix.size());
}

// `name` (dotted) is a module of lib/
bool library_module(std::string const& name) {
    std::string top = name.substr(0, name.find('.'));
    fs::path    lib = source_dir() / "lib";
    return fs::exists(lib / (top + ".py")) || fs::exists(lib / top / "__init__.py");
}

}  // namespace

// Every tests/rvm program without the library: it prints what CPython prints, or it stops on the
// ModuleNotFoundError of a module of the library (no crash, no other error)
TEST_CASE("RVM_programs_without_library") {
    fs::path folder = source_dir() / "tests" / "rvm";

    std::vector<fs::path> programs;
    for (auto const& entry: fs::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());
    REQUIRE(!programs.empty());

    for (auto const& program: programs) {
        SECTION(program.stem().string()) {
            require_section(program.stem().string());
            fs::path expected = program;
            expected.replace_extension(".out");

            Run r = run_core(read(program), program.string());
            INFO(r.result.error);
            if (r.result.ok) {
                REQUIRE(r.out == read(expected));
            } else {
                std::string missing = missing_module(error_line(r.result));
                INFO(missing);
                REQUIRE(!missing.empty());
                REQUIRE(library_module(missing));
            }
        }
    }
    require_a_section_ran();
}

// The programs that use the core only must run without the library
TEST_CASE("RVM_core_programs") {
    fs::path folder = source_dir() / "tests" / "rvm";
    for (const char* name: {"basics", "classes", "containers", "generators", "exceptions", "closures",
                            "comprehensions", "strings"}) {
        fs::path program = folder / (std::string(name) + ".py");
        if (!fs::exists(program)) {
            continue;
        }
        SECTION(name) {
            require_section(name);
            fs::path expected = program;
            expected.replace_extension(".out");
            Run r = run_core(read(program), program.string());
            INFO(r.result.error);
            REQUIRE(r.result.ok);
            REQUIRE(r.out == read(expected));
        }
    }
    require_a_section_ran();
}

TEST_CASE("RVM_without_library") {
    // the native modules: rvm/library.cpp lists them (the single source of truth, what sema binds
    // through provides_module without reading a file). Every one of them is registered by the VM
    // and importable without the standard library.
    std::vector<std::string> const& natives = rvm::native_module_names();

    SECTION("the list is the list of the factories the VM registers") {
        // the other direction: a `__native_module_<name>` factory added in builtins.cpp /
        // weakref.cpp and left out of library.cpp would be invisible to sema (a false
        // ModuleNotFoundError of `lython lint`) and would not be imported by the VM without a
        // loader. `__native_module__js` (src/wasm/api.cpp) is the one platform specific native,
        // registered by the wasm host only, outside of a VM built here.
        outlog().disable_all();
        rvm::VM vm;
        vm.set_library("");
        std::vector<std::string> registered;
        for (auto const& entry: vm.builtins->table.entries) {
            if (!entry.alive || !entry.key.is<rvm::String>()) {
                continue;
            }
            std::string const key = entry.key.as<rvm::String>()->data;
            if (key.rfind("__native_module_", 0) == 0) {
                registered.push_back(key.substr(strlen("__native_module_")));
            }
        }
        vm.shutdown();

        std::sort(registered.begin(), registered.end());
        std::vector<std::string> sorted = natives;
        std::sort(sorted.begin(), sorted.end());
        std::string joined;
        for (std::string const& name: registered) {
            joined += name + " ";
        }
        INFO(joined);
        REQUIRE(registered == sorted);
    }

    SECTION("every native module is provided by the VM core") {
        for (std::string const& name: natives) {
            INFO(name);
            REQUIRE(rvm::is_native_module(name));
            REQUIRE(rvm::provides_module(name));
        }
        REQUIRE(!rvm::is_native_module("json"));
        REQUIRE(!rvm::is_native_module(""));
    }

    SECTION("every native module imports without the library") {
        for (std::string const& name: natives) {
            INFO(name);
            Run r = run_core("import " + name + "\n");
            INFO(r.result.error);
            REQUIRE(r.result.ok);
        }
        // the ones the program uses: their objects are made by the core, not by lib/
        Run r = run_core("import math, sys, gc, types, errno, atexit, _weakref, builtins, comptime\n"
                         "print(math.sqrt(16), type(sys.path).__name__, gc.isenabled())\n"
                         "print(types.FunctionType.__name__, errno.ENOENT)\n"
                         "print(list[int], int | None)\n"
                         "print(comptime.Name('x').id, isinstance(comptime.Name('x'), comptime.Node))\n");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out == "4.0 list True\nfunction 2\nlist[int] int | None\nx True\n");
    }

    SECTION("the modules of the library are not found") {
        for (const char* module: {"json", "abc", "asyncio", "typing", "io", "os", "re", "collections",
                                  "dataclasses", "enum", "functools", "warnings"}) {
            INFO(module);
            Run r = run_core(std::string("import ") + module + "\n");
            REQUIRE(!r.result.ok);
            REQUIRE(error_line(r.result) == std::string("ModuleNotFoundError: No module named '") + module + "'");
        }
        Run r = run_core("from json import dumps\n");
        REQUIRE(error_line(r.result) == "ModuleNotFoundError: No module named 'json'");
    }

    SECTION("the program catches the ModuleNotFoundError") {
        Run r = run_core("try:\n"
                         "    import json\n"
                         "except ImportError as e:\n"
                         "    print(type(e).__name__, e.name)\n");
        REQUIRE(r.result.ok);
        REQUIRE(r.out == "ModuleNotFoundError json\n");
    }

    SECTION("the features written with the library name it") {
        Run r = run_core("open('x')\n");
        REQUIRE(error_line(r.result) ==
                "ModuleNotFoundError: No module named 'io' (used by open()): the standard library is not available");

        r = run_core("class C[T]:\n    pass\n");
        REQUIRE(error_line(r.result) ==
                "ModuleNotFoundError: No module named 'typing' (used by type parameters): the standard "
                "library is not available");
    }

    SECTION("the warnings of the VM are printed on stderr") {
        // CPython's fallback without the warnings module: file:line: Category: message
        Run r = run_core("x = 1\nprint(1 if NotImplemented else 2)\n", "prog.py");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out == "1\n");
        REQUIRE(r.err == "prog.py:2: DeprecationWarning: NotImplemented should not be used in a boolean context\n");
    }
}

TEST_CASE("RVM_library_directory") {
    outlog().disable_all();

    SECTION("a build tree finds the library of the source tree") {
        REQUIRE(!rvm::default_library_dir().empty());
        REQUIRE(fs::exists(fs::path(rvm::default_library_dir()) / "typing.py"));
        REQUIRE(rvm::provides_module("json"));
        REQUIRE(rvm::provides_module("json.decoder"));
        REQUIRE(rvm::provides_module("math"));
        REQUIRE(!rvm::provides_module("no_such_module"));
    }

    SECTION("the modules of the library have their file") {
        std::stringstream out;
        rvm::VM           vm;
        vm.out           = &out;
        rvm::RunResult r = vm.run_source("import abc, json\nprint(abc.__file__.endswith('/lib/abc.py'))\n"
                                         "print(json.__file__.endswith('/lib/json/__init__.py'))\n");
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "True\nTrue\n");
    }

    SECTION("a VM given another directory") {
        fs::path dir = fs::temp_directory_path() / "lython_library_test";
        fs::create_directories(dir);
        std::ofstream(dir / "mylib.py") << "VALUE = 42\n";

        std::stringstream out;
        rvm::VM           vm;
        vm.set_library(dir.generic_string());
        vm.out           = &out;
        rvm::RunResult r = vm.run_source("import mylib\nprint(mylib.VALUE)\n"
                                         "try:\n    import json\nexcept ImportError as e:\n    print(e)\n");
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "42\nNo module named 'json'\n");
        fs::remove_all(dir);
    }
}

// CPython's order: the directory of the script (sys.path[0]) and the other directories of sys.path
// before the standard library, which sits after them (its directory is in sys.path)
TEST_CASE("RVM_library_import_order") {
    outlog().disable_all();

    fs::path dir = fs::temp_directory_path() / "lython_import_order_test";
    fs::create_directories(dir);
    std::ofstream(dir / "random.py") << "WHERE = 'script directory'\n";
    std::string script = (dir / "prog.py").generic_string();
    std::string code   = "import sys, random, json\nprint(random.WHERE)\n"
                         "print(json.__file__.endswith('/lib/json/__init__.py'))\n"
                         "print(sys.path.index(" + std::string("'") + dir.generic_string() + "') < "
                         "sys.path.index('" + rvm::default_library_dir() + "'))\n";

    SECTION("a module next to the script shadows the library one") {
        std::stringstream out;
        rvm::VM           vm;
        vm.out           = &out;
        rvm::RunResult r = vm.run_source(code, script);
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "script directory\nTrue\nTrue\n");
    }

    SECTION("the library without its directory in sys.path is searched after sys.path") {
        std::stringstream out;
        rvm::VM           vm;
        vm.out           = &out;
        rvm::RunResult r = vm.run_source("import sys\nsys.path = ['" + dir.generic_string() +
                                             "']\nimport random, json\nprint(random.WHERE, json.dumps(1))\n",
                                         script);
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "script directory 1\n");
    }

    SECTION("a VM without FileRead imports the library, not the disk") {
        std::stringstream out;
        rvm::VM           vm(rvm::Capabilities::none());
        vm.out           = &out;
        rvm::RunResult r = vm.run_source("import random\nprint(hasattr(random, 'WHERE'), random.randint(3, 3))\n",
                                         script);
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(vm.captured_stdout() + out.str() == "False 3\n");
    }

    fs::remove_all(dir);
}
