#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "revision_data.h"
#include "rvm/vm.h"
#include "os/env.h"
#include "os/files.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

using namespace lython;
using rvm::Capabilities;
using rvm::Capability;

// A VM is made with capabilities (rvm/capabilities.h): what it may do besides computing.
// The compile time VMs have none: the pure code runs, the access to the host fails cleanly.

namespace {

struct Run {
    rvm::RunResult result;
    std::string    out;
    std::string    err;
};

Run run(rvm::VM& vm, std::string const& code) {
    Run r;
    r.result = vm.run_source(code);
    r.out    = vm.captured_stdout();
    r.err    = vm.captured_stderr();
    return r;
}

Run run(Capabilities caps, std::string const& code) {
    rvm::VM vm(caps);
    return run(vm, code);
}

// the last line of the traceback of a failed run
std::string error_line(Run const& r) {
    std::string text = r.result.error;
    while (!text.empty() && text.back() == '\n') {
        text.pop_back();
    }
    return text.substr(text.rfind('\n') + 1);
}

}  // namespace

TEST_CASE("RVM_capabilities_pure_code") {
    outlog().disable_all();
    // the standard library (lib/, library.h) works without any capability
    Run r = run(Capabilities::comptime(),
                "import math, functools, itertools, collections, operator, heapq, bisect, copy, string\n"
                "import dataclasses, enum\n"
                "print(math.factorial(10), math.gcd(12, 18))\n"
                "print(functools.reduce(operator.add, range(10)))\n"
                "print(list(itertools.accumulate([1, 2, 3])))\n"
                "print(collections.Counter('abca').most_common(1))\n"
                "@dataclasses.dataclass\n"
                "class P:\n"
                "    x: int\n"
                "    y: int = 2\n"
                "print(P(1))\n"
                "class C(enum.Enum):\n"
                "    A = 1\n"
                "print(C.A)\n"
                "@functools.lru_cache\n"
                "def fib(n):\n"
                "    return n if n < 2 else fib(n - 1) + fib(n - 2)\n"
                "print(fib(50))\n"
                "print(heapq.nsmallest(2, [5, 1, 4]), bisect.bisect([1, 3], 2), copy.deepcopy([[1]]))\n"
                "print(string.ascii_lowercase[:3])\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "3628800 6\n45\n[1, 3, 6]\n[('a', 2)]\nP(x=1, y=2)\nC.A\n12586269025\n[1, 4] 1 [[1]]\nabc\n");
}

// compile / exec / eval are pure computation: no capability needed (compile time VMs)
TEST_CASE("RVM_capabilities_exec") {
    outlog().disable_all();
    Run r = run(Capabilities::comptime(),
                "ns = {}\n"
                "exec('def square(x):\\n    return x * x', ns)\n"
                "code = compile('square(7) + 1', '<gen>', 'eval')\n"
                "print(eval(code, ns), ns['square'].__module__)\n"
                "exec(compile('40 + 2', '<gen>', 'single'))\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "50 None\n42\n");
}

TEST_CASE("RVM_capabilities_output") {
    outlog().disable_all();
    // without Output, print() and sys.stderr write to the buffers of the VM
    Run r = run(Capabilities::none(), "import sys\nprint('hello')\nprint('oops', file=sys.stderr)\nsys.stdout.write('x\\n')\n");
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "hello\nx\n");
    REQUIRE(r.err == "oops\n");

    // the host can still give its own stream: the program writes to it, and the buffers of the
    // VM stay empty (VM::run_module does not redirect a stream the host set)
    std::stringstream out;
    rvm::VM           vm(Capabilities::none());
    vm.out = &out;
    REQUIRE(vm.run_source("print(1)\n").ok);
    REQUIRE(out.str() == "1\n");
    REQUIRE(vm.captured_stdout().empty());

    // a VM with Output has no buffers
    rvm::VM all;
    REQUIRE(all.out == &std::cout);
}

TEST_CASE("RVM_capabilities_gated") {
    outlog().disable_all();
    Capabilities none = Capabilities::comptime();

    // the clock and the event loop: the modules can not be imported
    Run r = run(none, "import time\n");
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r) == "ImportError: import of '_time' is not allowed: the VM has no 'clock' capability");
    r = run(none, "import asyncio\n");
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r) == "ImportError: import of 'asyncio' is not allowed: the VM has no 'event loop' capability");
    r = run(none, "try:\n    import _loop\nexcept ImportError as e:\n    print(e.name)\n");
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "_loop\n");

    // the randomness of the system: a PermissionError (an OSError); the generators seeded by
    // the program are deterministic, the module level one is seeded with 0
    r = run(none,
            "import random\n"
            "print(random.Random(42).random() == random.Random(42).random())\n"
            "print(random.random() == random.Random(0).random())\n"
            "for f in [random.seed, lambda: random.Random(), lambda: random.SystemRandom().random(),\n"
            "          lambda: random.randbytes(2) and random.SystemRandom().randbytes(2)]:\n"
            "    try:\n"
            "        f()\n"
            "    except OSError as e:\n"
            "        print(type(e).__name__, e)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out ==
            "True\nTrue\n"
            "PermissionError seeding from the system randomness is not allowed: the VM has no 'random' capability\n"
            "PermissionError seeding from the system randomness is not allowed: the VM has no 'random' capability\n"
            "PermissionError os.urandom() is not allowed: the VM has no 'random' capability\n"
            "PermissionError os.urandom() is not allowed: the VM has no 'random' capability\n");

    // the exit of the process
    for (const char* code: {"import sys\nsys.exit(3)\n", "exit(3)\n", "quit()\n"}) {
        r = run(none, code);
        REQUIRE(!r.result.ok);
        REQUIRE(!r.result.exited);
        REQUIRE(error_line(r).rfind("PermissionError: ", 0) == 0);
        REQUIRE(error_line(r).find("is not allowed: the VM has no 'exit' capability") != std::string::npos);
    }

    // the arguments of the process
    {
        rvm::VM vm(none);
        vm.argv = {"script.py", "--secret"};
        Run r   = run(vm, "import sys\nprint(sys.argv)\n");
        REQUIRE(r.out == "['']\n");
    }
    {
        rvm::VM vm(none.with(Capability::Environment).with(Capability::Output));
        std::stringstream out;
        vm.out  = &out;
        vm.argv = {"script.py", "--x"};
        REQUIRE(vm.run_source("import sys\nprint(sys.argv)\n").ok);
        REQUIRE(out.str() == "['script.py', '--x']\n");
    }

    // a single capability: the clock
    r = run(none.with(Capability::Clock), "import time\nprint(time.monotonic() > 0)\n");
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "True\n");
}

// the network: the sockets of the event loop (asyncio streams) need Network, the rest of asyncio
// only EventLoop
TEST_CASE("RVM_capabilities_network") {
    outlog().disable_all();
    Capabilities loop = Capabilities::comptime().with(Capability::EventLoop);
    std::string  code = "import asyncio\n"
                        "async def main():\n"
                        "    await asyncio.sleep(0)\n"
                        "    for f in [lambda: asyncio.open_connection('127.0.0.1', 1),\n"
                        "              lambda: asyncio.start_server(print, '127.0.0.1', 0)]:\n"
                        "        try:\n"
                        "            await f()\n"
                        "        except OSError as e:\n"
                        "            print(type(e).__name__, e)\n"
                        "asyncio.run(main())\n";
    Run r = run(loop, code);
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "PermissionError opening a connection is not allowed: the VM has no 'network' capability\n"
                     "PermissionError listening for connections is not allowed: the VM has no 'network' capability\n");
    REQUIRE(!Capabilities::comptime().has(Capability::Network));
    REQUIRE(Capabilities::all().has(Capability::Network));

#if WITH_LIBUV
    // granted: a server and a client in the VM
    r = run(loop.with(Capability::Network),
            "import asyncio\n"
            "async def echo(reader, writer):\n"
            "    writer.write(await reader.readline())\n"
            "    writer.close()\n"
            "async def main():\n"
            "    server = await asyncio.start_server(echo, '127.0.0.1', 0)\n"
            "    reader, writer = await asyncio.open_connection('127.0.0.1', server.sockets[0].getsockname()[1])\n"
            "    writer.write(b'ping\\n')\n"
            "    print(await reader.read())\n"
            "    writer.close()\n"
            "    server.close()\n"
            "asyncio.run(main())\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "b'ping\\n'\n");
#endif
}

// the disk: the modules of sys.path are not found without FileRead
TEST_CASE("RVM_capabilities_disk") {
    outlog().disable_all();
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "lython_capabilities_test";
    std::filesystem::create_directories(dir);
    {
        std::ofstream file(dir / "disk_module.py");
        file << "value = 42\n";
    }
    std::string code = "import disk_module\nprint(disk_module.value)\n";

    rvm::VM restricted(Capabilities::comptime());
    restricted.path = {dir.generic_string()};
    Run r           = run(restricted, code);
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r) == "ModuleNotFoundError: No module named 'disk_module'");

    rvm::VM vm(Capabilities::all().without(Capability::Output));
    vm.path = {dir.generic_string()};
    r       = run(vm, code);
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "42\n");

    std::filesystem::remove_all(dir);
}

// the modules of a memory file system (WebAssembly, tests, compile time)
TEST_CASE("RVM_memory_loader") {
    outlog().disable_all();
    auto fs = std::make_shared<rvm::MemoryFileSystem>();
    fs->add("/lib/helper.py", "def double(x):\n    return 2 * x\n\ndef fail():\n    raise ValueError('from memory')\n");
    fs->add("/lib/pkg/__init__.py", "from .mod import NAME\n");
    fs->add("/lib/pkg/mod.py", "from helper import double\nNAME = 'mod' + str(double(21))\n");
    fs->add("/lib/./ns//part.py", "X = 'portion'\n");

    rvm::VM vm(Capabilities::comptime());
    vm.path = {"/lib"};
    vm.loaders.push_back(rvm::memory_loader(fs));

    Run r = run(vm,
                "import helper, pkg, pkg.mod\n"
                "from ns import part\n"
                "import ns\n"
                "print(helper.double(4), pkg.NAME, pkg.mod.NAME, part.X)\n"
                "print(helper.__file__, pkg.__path__, ns.__path__, pkg.__package__)\n"
                "try:\n"
                "    import missing\n"
                "except ModuleNotFoundError as e:\n"
                "    print(e)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "8 mod42 mod42 portion\n"
                     "/lib/helper.py ['/lib/pkg'] ['/lib/ns'] pkg\n"
                     "No module named 'missing'\n");

    // a module that does not compile: its SyntaxError (python's)
    fs->add("/lib/broken.py", "x = 1\ndef f(:\n    pass\n");
    r = run(vm,
            "try:\n"
            "    import broken\n"
            "except SyntaxError as e:\n"
            "    print(type(e).__name__, e.filename, e.lineno)\n");
    INFO(r.result.error);
    REQUIRE(r.out.find("SyntaxError /lib/broken.py 2\n") != std::string::npos);

    // the tracebacks show the lines of the memory files
    r = run(vm, "import helper\nhelper.fail()\n");
    REQUIRE(!r.result.ok);
    REQUIRE(r.result.error.find("File \"/lib/helper.py\", line 5, in fail\n    raise ValueError('from memory')\n") !=
            std::string::npos);

    // importlib.reload reads the module again through the loaders (the memory file system)
    {
        rvm::VM reloading(Capabilities::comptime());
        reloading.path = {"/lib"};
        reloading.loaders.push_back(rvm::memory_loader(fs));
        fs->add("/lib/counter.py", "N = 1\n");
        r = run(reloading, "import importlib, counter\nprint(counter.N)\n");
        REQUIRE(r.out == "1\n");
        fs->add("/lib/counter.py", "N = 2\n");
        // the memory loader: the modules of the run are the ones of the memory file system, and
        // the output of the run goes to the buffer of the VM (the host gave it no stream of its
        // own). The output of a run is its own (VM::run_module gives every run a buffer of its
        // own, so a VM run twice does not append the output of the second run to the first): the
        // `1` printed above is in the buffer of the run before this one
        r = run(reloading, "import importlib, counter\nprint(importlib.reload(counter) is counter, counter.N)\n");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out == "True 2\n");
    }

    // the memory file system itself
    REQUIRE(rvm::MemoryFileSystem::normalize("./a//b/../c/") == "a/c");
    REQUIRE(rvm::MemoryFileSystem::normalize("/x/./y") == "/x/y");
    REQUIRE(fs->is_directory("/lib/pkg"));
    REQUIRE(fs->is_directory("/lib/ns/"));
    REQUIRE(!fs->is_directory("/lib/helper.py"));
    REQUIRE(!fs->is_directory("/li"));
}

// os: the pure path functions need nothing, the file system needs FileRead / FileWrite, the
// variables of the process Environment (os.environ is an empty mapping without it)
TEST_CASE("RVM_capabilities_os") {
    outlog().disable_all();
    lython::os::setenv("LYTHON_CAPABILITIES_TEST", "visible");
    std::string probe =
        "import os, os.path\n"
        "def check(name, fn):\n"
        "    try:\n"
        "        fn()\n"
        "        print(name, 'ok')\n"
        "    except OSError as e:\n"
        "        print(name, type(e).__name__, e)\n";

    Run r = run(Capabilities::comptime(),
                probe +
                    "print(os.path.join('a', 'b'), os.path.normpath('a/./b/..'), os.path.splitext('x.py'))\n"
                    "print(len(os.environ), os.getenv('LYTHON_CAPABILITIES_TEST'), os.cpu_count())\n"
                    "os.environ['LOCAL'] = '1'\n"
                    "print(os.environ['LOCAL'], os.path.exists('/'), os.path.isdir('/'))\n"
                    "check('listdir', lambda: os.listdir('.'))\n"
                    "check('getcwd', os.getcwd)\n"
                    "check('stat', lambda: os.stat('/'))\n"
                    "check('mkdir', lambda: os.mkdir('lython_never_made'))\n"
                    "check('open', lambda: os.open('/', os.O_RDONLY))\n"
                    "check('open_w', lambda: os.open('lython_never_made', os.O_WRONLY | os.O_CREAT))\n"
                    "check('write', lambda: os.write(1, b'x'))\n"
                    "check('read', lambda: os.read(0, 1))\n"
                    "check('putenv', lambda: os.putenv('A', 'B'))\n"
                    "check('getpid', os.getpid)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out ==
            "a/b a ('x', '.py')\n"
            "0 None None\n"
            "1 False False\n"
            "listdir PermissionError os.listdir() is not allowed: the VM has no 'file read' capability\n"
            "getcwd PermissionError os.getcwd() is not allowed: the VM has no 'file read' capability\n"
            "stat PermissionError os.stat() is not allowed: the VM has no 'file read' capability\n"
            "mkdir PermissionError os.mkdir() is not allowed: the VM has no 'file write' capability\n"
            "open PermissionError opening a file for reading is not allowed: the VM has no 'file read' capability\n"
            "open_w PermissionError opening a file for writing is not allowed: the VM has no 'file write' capability\n"
            "write PermissionError writing to the standard output is not allowed: the VM has no 'output' capability\n"
            "read PermissionError reading the standard input is not allowed: the VM has no 'input' capability\n"
            "putenv PermissionError os.putenv() is not allowed: the VM has no 'environment' capability\n"
            "getpid PermissionError os.getpid() is not allowed: the VM has no 'environment' capability\n");
    // the process environment is not changed by a VM without Environment
    REQUIRE(std::getenv("LOCAL") == nullptr);

    // FileRead: the disk can be read, not changed
    r = run(Capabilities::comptime().with(Capability::FileRead),
            probe +
                "print(os.path.isdir('/'), isinstance(os.listdir('/'), list), os.path.isabs(os.getcwd()))\n"
                "check('mkdir', lambda: os.mkdir('lython_never_made'))\n"
                "check('remove', lambda: os.remove('lython_never_made'))\n"
                "check('chmod', lambda: os.chmod('lython_never_made', 0o600))\n"
                "check('utime', lambda: os.utime('lython_never_made'))\n"
                "check('symlink', lambda: os.symlink('a', 'lython_never_made'))\n"
                "check('link', lambda: os.link('a', 'lython_never_made'))\n"
                "print(os.access('/', os.R_OK), os.access('/lython_never_made', os.F_OK))\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "True True True\n"
                     "mkdir PermissionError os.mkdir() is not allowed: the VM has no 'file write' capability\n"
                     "remove PermissionError os.remove() is not allowed: the VM has no 'file write' capability\n"
                     "chmod PermissionError os.chmod() is not allowed: the VM has no 'file write' capability\n"
                     "utime PermissionError os.utime() is not allowed: the VM has no 'file write' capability\n"
                     "symlink PermissionError os.symlink() is not allowed: the VM has no 'file write' capability\n"
                     "link PermissionError os.link() is not allowed: the VM has no 'file write' capability\n"
                     "True False\n");

    // pathlib / tempfile / shutil go through os: the same errors
    r = run(Capabilities::comptime(),
            "import pathlib, tempfile, shutil\n"
            "print(pathlib.PurePath('a/b').name, pathlib.Path('a') / 'b')\n"
            "for fn in [tempfile.mkdtemp, pathlib.Path('/').exists, pathlib.Path('x').touch,\n"
            "           lambda: shutil.copyfile('a', 'b')]:\n"
            "    try:\n"
            "        fn()\n"
            "    except OSError as e:\n"
            "        print(type(e).__name__)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "b a/b\nPermissionError\nPermissionError\nPermissionError\nPermissionError\n");

    // Environment: the variables of the process, os.environ changes them
    r = run(Capabilities::comptime().with(Capability::Environment),
            "import os\n"
            "print(os.environ['LYTHON_CAPABILITIES_TEST'], os.cpu_count() > 0)\n"
            "os.environ['LYTHON_CAPABILITIES_SET'] = 'from the VM'\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "visible True\n");
    REQUIRE(std::string(std::getenv("LYTHON_CAPABILITIES_SET")) == "from the VM");
    lython::os::unsetenv("LYTHON_CAPABILITIES_SET");
    lython::os::unsetenv("LYTHON_CAPABILITIES_TEST");
}

// open() / io: StringIO and BytesIO need nothing, the files FileRead / FileWrite, input() Input
TEST_CASE("RVM_capabilities_io") {
    outlog().disable_all();
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "lython_capabilities_io_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::string file  = (dir / "data.txt").generic_string();  // in python source: no backslash
    std::string probe =
        "import io\n"
        "FILE = " + std::string("'") + file + "'\n"
        "def check(name, fn):\n"
        "    try:\n"
        "        print(name, repr(fn()))\n"
        "    except OSError as e:\n"
        "        print(name, type(e).__name__, e)\n";

    Run r = run(Capabilities::comptime(),
                probe +
                    "s = io.StringIO()\n"
                    "print('a', 1, file=s)\n"
                    "b = io.BytesIO(b'xy')\n"
                    "print(repr(s.getvalue()), b.read())\n"
                    "check('read', lambda: open(FILE).read())\n"
                    "check('write', lambda: open(FILE, 'w'))\n"
                    "check('input', lambda: input('prompt> '))\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "'a 1\\n' b'xy'\n"
                     "read PermissionError opening a file for reading is not allowed: the VM has no 'file read' capability\n"
                     "write PermissionError opening a file for writing is not allowed: the VM has no 'file write' capability\n"
                     "prompt> input PermissionError input() is not allowed: the VM has no 'input' capability\n");
    REQUIRE(!std::filesystem::exists(file));

    // FileWrite: the file is written, it can not be read back
    r = run(Capabilities::comptime().with(Capability::FileWrite),
            probe +
                "check('write', lambda: open(FILE, 'w').write('written\\n'))\n"
                "check('read', lambda: open(FILE).read())\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "write 8\n"
                     "read PermissionError opening a file for reading is not allowed: the VM has no 'file read' capability\n");
    {
        std::ifstream in(file);
        std::string   line;
        std::getline(in, line);
        REQUIRE(line == "written");
    }

    // FileRead: the other way around
    r = run(Capabilities::comptime().with(Capability::FileRead),
            probe +
                "check('read', lambda: open(FILE).read())\n"
                "check('append', lambda: open(FILE, 'a'))\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "read 'written\\n'\n"
                     "append PermissionError opening a file for writing is not allowed: the VM has no 'file write' capability\n");

    // input() reads the stream of the host when it gives one
    {
        std::istringstream in("first line\nsecond");
        rvm::VM            vm(Capabilities::comptime());
        vm.in = &in;
        Run r = run(vm, "a = input('name? ')\nb = input()\nprint([a, b])\ntry:\n    input()\nexcept EOFError as e:\n    print('EOFError', e)\n");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out == "name? ['first line', 'second']\nEOFError EOF when reading a line\n");
    }

    // the input the host of the process gives the VM (VM::input_host): input() and sys.stdin
    // read it, a line at a time (the JS API of wasm asks the page, src/wasm/api.cpp)
    {
        struct HostInput: rvm::VMInput {
            std::vector<std::string> lines;
            std::size_t              asked = 0;
            bool                     line(rvm::VM&, std::string& text) override {
                asked += 1;
                if (lines.empty()) {
                    return false;
                }
                text = lines.front();
                lines.erase(lines.begin());
                return true;
            }
        };
        // readlines() and the iteration over sys.stdin (a second VM: the host is line based, a
        // program that read it to its end has nothing left to read)
        auto run_host = [](std::vector<std::string> lines, std::string const& code) {
            std::unique_ptr<HostInput> host = std::make_unique<HostInput>();
            host->lines                     = std::move(lines);
            HostInput*                 raw  = host.get();
            rvm::VM                    vm(Capabilities::comptime().with(Capability::Input));
            vm.input_host                   = std::move(host);
            Run                        r    = run(vm, code);
            INFO(r.result.error);
            REQUIRE(r.result.ok);
            return std::pair<std::string, std::size_t>{r.out, raw->asked};
        };
        auto [out, asked] = run_host({"first line", "second", "third"},
                                     "import sys\n"
                                     "a = input('name? ')\n"
                                     "print(a, repr(sys.stdin.readline()))\n"
                                     "print(repr(sys.stdin.read()))\n"
                                     "try:\n"
                                     "    input()\n"
                                     "except EOFError as e:\n"
                                     "    print('EOFError', e)\n"
                                     "print('readable', sys.stdin.readable(), sys.stdin.isatty())\n"
                                     "print(sys.stdin.readlines(), [l for l in sys.stdin])\n");
        REQUIRE(out == "name? first line 'second\\n'\n"
                       "'third\\n'\n"
                       "EOFError EOF when reading a line\n"
                       // the read() above read the host to its end: nothing is left for
                       // readlines() and for the iteration
                       "readable True False\n"
                       "[] []\n");
        // the host is line based: sys.stdin gives every line back with its newline, even the
        // last one (VM::input_host, src/rvm/vm.h); read() read the input to its end (it asked
        // for the line that showed the end of it: the host is asked one time more than the lines
        // it gave)
        REQUIRE(asked == 7);
        std::tie(out, asked) = run_host({"x", "y", "z"},
                                        "import sys\n"
                                        "print(sys.stdin.readlines())\n"
                                        "print([l for l in sys.stdin])\n");
        REQUIRE(out == "['x\\n', 'y\\n', 'z\\n']\n[]\n");
        REQUIRE(asked == 5);
        // the host is the input of the VM: it needs the Input capability like VM::in does
        {
            std::unique_ptr<HostInput> host = std::make_unique<HostInput>();
            host->lines                     = {"ada"};
            rvm::VM vm(Capabilities::comptime());
            vm.input_host                   = std::move(host);
            Run r = run(vm, "input()\n");
            REQUIRE(!r.result.ok);
            REQUIRE(r.result.error.find("PermissionError") != std::string::npos);
        }
    }

    // the files a program does not close are closed with its VM
    int fd = -1;
    {
        rvm::VM vm(Capabilities::comptime().with(Capability::FileRead));
        Run     r = run(vm, "f = open('" + file + "')\nprint(f.fileno())\n");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        fd = std::stoi(r.out);
        lython::files::Stat st;
        REQUIRE(lython::files::fstat(fd, st) == 0);
    }
    lython::files::Stat st;
    REQUIRE(lython::files::fstat(fd, st) == EBADF);

    std::filesystem::remove_all(dir);
}
