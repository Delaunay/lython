#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "libtest.h"
#include "revision_data.h"
#include "rvm/compiler.h"
#include "rvm/loop.h"
#include "rvm/vm.h"
#include "os/env.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

using namespace lython;

namespace {

std::string read(std::string const& path) {
    std::ifstream     file(path, std::ios::binary);  // the bytes (io_module.out holds a \r\n)
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

struct Execution {
    rvm::RunResult result;
    std::string    output;
};

Execution execute(std::string const& code,
                  std::string const& filename  = "<string>",
                  std::size_t        gc_stress = 0,
                  bool               fold      = true,
                  int                optimize  = 0) {
    outlog().disable_all();

    std::stringstream out;
    rvm::VM           vm;
    vm.out            = &out;
    vm.fold_constants = fold;
    if (optimize != 0) {
        vm.set_optimize(optimize);
    }
    if (gc_stress > 0) {
        vm.set_gc_stress(gc_stress);
    }

    Execution exec;
    exec.result = vm.run_source(code, filename);
    vm.shutdown();  // atexit, the finalizers left
    exec.output = out.str();
    return exec;
}

}  // namespace

// Every tests/rvm/<name>.py program must print exactly what CPython prints
// (tests/rvm/<name>.out was generated with `python3 <name>.py > <name>.out`)
TEST_CASE("RVM_programs") {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";

    std::vector<std::filesystem::path> programs;
    for (auto const& entry: std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());
    REQUIRE(!programs.empty());

    for (auto const& program: programs) {
        SECTION(program.stem().string()) {
            require_section(program.stem().string());
            std::filesystem::path expected_path = program;
            expected_path.replace_extension(".out");

            Execution exec = execute(read(program.string()), program.string());
            INFO(exec.result.error);
            REQUIRE(exec.result.ok);
            REQUIRE(exec.output == read(expected_path.string()));
        }
    }
    require_a_section_ran();
}

// The programs again, collecting very often: an object the VM holds without rooting it
// (a builtin class, a cached value...) is freed and the output changes or the VM crashes
TEST_CASE("RVM_programs_gc_stress") {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";

    std::vector<std::filesystem::path> programs;
    for (auto const& entry: std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());

    for (auto const& program: programs) {
        SECTION(program.stem().string()) {
            require_section(program.stem().string());
            std::filesystem::path expected_path = program;
            expected_path.replace_extension(".out");

            // the collections are proportional to the live objects: the allocation heavy
            // programs collect less often
            std::string name      = program.stem().string();
            std::size_t gc_stress = name.rfind("gc_", 0) == 0 ? 20000 : 50;

            Execution exec = execute(read(program.string()), program.string(), gc_stress);
            INFO(exec.result.error);
            REQUIRE(exec.result.ok);
            REQUIRE(exec.output == read(expected_path.string()));
        }
    }
    require_a_section_ran();
}

// The programs again without the constant folding (comptime/fold.h): the folded and the
// unfolded programs print the same thing
TEST_CASE("RVM_programs_no_fold") {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";

    std::vector<std::filesystem::path> programs;
    for (auto const& entry: std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());

    for (auto const& program: programs) {
        SECTION(program.stem().string()) {
            require_section(program.stem().string());
            std::filesystem::path expected_path = program;
            expected_path.replace_extension(".out");

            Execution exec = execute(read(program.string()), program.string(), 0, false);
            INFO(exec.result.error);
            REQUIRE(exec.result.ok);
            REQUIRE(exec.output == read(expected_path.string()));
        }
    }
    require_a_section_ran();
}

// A callback loop inside native code (sorted(key=f), map(f, ...), any(generator)) collects:
// the garbage the callbacks make does not accumulate until the native returns
// (in parts: a Catch2 section and a ctest each, rvm.RVM_gc_in_native_callbacks.part<i>)
TEST_CASE("RVM_gc_in_native_callbacks", "[parts]") {
    std::vector<std::string> programs = {
        "r = max(range(300000), key=lambda x: [x])",
        "r = sorted(range(300000), key=lambda x: [x][0])",
        "r = min([str(i) for i in range(1000)] * 300, key=lambda s: [s, s])",
        "r = sum(map(lambda x: len([x]), range(300000)))",
        "for x in map(lambda x: [x], range(300000)):\n    pass",
        "r = list(filter(lambda x: [x] and False, range(300000)))",
        "r = any(len([x]) < 0 for x in range(300000))",
        "r = all(len([x]) > 0 for x in range(300000))",
        "r = ''.join(str([x])[:0] for x in range(300000))",
        "r = set(len([x]) for x in range(300000))",
        "r = tuple(len([x]) for x in range(300000))",
        "r = dict((x % 10, [x]) for x in range(300000))",
        "def f(*a):\n    return len(a)\nr = f(*(len([x]) for x in range(300000)))",
        // the user dunders called by the natives
        "class K:\n    def __init__(self, v):\n        self.v = v\n"
        "    def __lt__(self, o):\n        return [self.v] < [o.v]\n"
        "r = sorted([K(i % 7) for i in range(20000)])",
        "class K:\n    def __init__(self, v):\n        self.v = v\n"
        "    def __hash__(self):\n        return self.v + len([self.v] * 4)\n"
        "    def __eq__(self, o):\n        return [self.v] == [o.v]\n"
        "r = set([K(i % 20) for i in range(30000)])",
    };
    std::size_t const per_part = 5;
    REQUIRE(programs.size() == 3 * per_part);  // the parts tests/CMakeLists.txt runs
    for (std::size_t part = 0; part < 3; part++) {
        SECTION("part" + std::to_string(part)) {
            require_section("part" + std::to_string(part));
            for (std::size_t i = part * per_part; i < (part + 1) * per_part; i++) {
                std::string const& code = programs[i];
                INFO(code);
                outlog().disable_all();
                std::stringstream out;
                rvm::VM           vm;
                vm.out                = &out;
                rvm::RunResult result = vm.run_source(code + "\nprint('ok')\n");
                INFO(result.error);
                REQUIRE(result.ok);
                REQUIRE(out.str() == "ok\n");
                REQUIRE(vm.stats.collections > 0);
                // 300000 lists were made, at most a couple of collection thresholds are alive
                REQUIRE(vm.object_count() < 200000);
            }
        }
    }
    require_a_section_ran();
}

TEST_CASE("RVM_uncaught_exception") {
    Execution exec = execute("def f(x):\n    return x[3]\n\nprint(1)\nf([])\n");
    REQUIRE(!exec.result.ok);
    REQUIRE(exec.output == "1\n");
    REQUIRE(exec.result.error.find("Traceback (most recent call last):") == 0);
    REQUIRE(exec.result.error.find("in f\n") != std::string::npos);
    REQUIRE(exec.result.error.find("IndexError: list index out of range") != std::string::npos);
}

// metaclasses: a conflict is a TypeError; a __prepare__ can return any mapping, the class body
// stores its names with its __setitem__
TEST_CASE("RVM_metaclass_limits") {
    Execution exec = execute("class M1(type):\n    pass\n\nclass M2(type):\n    pass\n\n"
                             "class A(metaclass=M1):\n    pass\n\nclass B(A, metaclass=M2):\n    pass\n");
    REQUIRE(!exec.result.ok);
    REQUIRE(exec.result.error.find("TypeError: metaclass conflict") != std::string::npos);

    exec = execute("class Mapping:\n    def __getitem__(self, key):\n        raise KeyError(key)\n\n"
                   "class M(type):\n    @classmethod\n    def __prepare__(mcs, name, bases):\n"
                   "        return Mapping()\n\nclass A(metaclass=M):\n    pass\n");
    REQUIRE(!exec.result.ok);
    REQUIRE(exec.result.error.find("TypeError: 'Mapping' object does not support item assignment") !=
            std::string::npos);
}

TEST_CASE("RVM_compile_errors") {
    REQUIRE(execute("break\n").result.error == "SyntaxError: 'break' outside loop (line 1)\n");
    REQUIRE(execute("x = 1\nreturn 1\n").result.error == "SyntaxError: 'return' outside function (line 2)\n");

    // found by sema (SEMA -> LOWERING -> VM), the program does not start
    REQUIRE(execute("print(1)\ndef f(x):\n    global x\n").result.error ==
            "SyntaxError: name 'x' is parameter and global (line 3)\n");
    REQUIRE(execute("def f():\n    print(y)\n    global y\n").result.error ==
            "SyntaxError: name 'y' is used prior to global declaration (line 3)\n");
    // the other diagnostics of sema are runtime errors
    REQUIRE(execute("try:\n    len(1)\nexcept TypeError:\n    print('ok')\n").result.ok);

    // async: await / async for / async with need an async function (like CPython's compiler)
    auto error = [](std::string const& code) { return execute(code).result.error; };
    REQUIRE(error("await x\n") == "SyntaxError: 'await' outside function (line 1)\n");
    REQUIRE(error("x = 1\ndef f():\n    await x\n") == "SyntaxError: 'await' outside async function (line 3)\n");
    REQUIRE(error("class A:\n    await x\n") == "SyntaxError: 'await' outside function (line 2)\n");
    REQUIRE(error("async def f():\n    class A:\n        await x\n") ==
            "SyntaxError: 'await' outside function (line 3)\n");
    REQUIRE(error("async def f():\n    def g():\n        return await x\n") ==
            "SyntaxError: 'await' outside async function (line 3)\n");
    REQUIRE(error("async def f():\n    lambda: await x\n") ==
            "SyntaxError: 'await' outside async function (line 2)\n");
    REQUIRE(error("def f():\n    async for x in y: pass\n") ==
            "SyntaxError: 'async for' outside async function (line 2)\n");
    REQUIRE(error("async with a: pass\n") == "SyntaxError: 'async with' outside async function (line 1)\n");
    REQUIRE(error("async def f():\n    x = 1\n    yield from y\n") ==
            "SyntaxError: 'yield from' inside async function (line 3)\n");
    REQUIRE(error("async def f():\n    yield 1\n    return 2\n") ==
            "SyntaxError: 'return' with value in async generator (line 3)\n");
    std::string const async_comp = "SyntaxError: asynchronous comprehension outside of an asynchronous function";
    REQUIRE(error("def f():\n    [x async for x in y]\n") == async_comp + " (line 2)\n");
    REQUIRE(error("def f():\n    return [await x for x in y]\n") == async_comp + " (line 2)\n");
    REQUIRE(error("async def f():\n    class A:\n        [x async for x in y]\n") == async_comp + " (line 3)\n");
    // allowed: an async generator expression anywhere, a bare return in an async generator,
    // await in the first iterable of a comprehension
    REQUIRE(execute("def f():\n    return (x async for x in y)\n").result.ok);
    REQUIRE(execute("async def f():\n    yield\n    return\n").result.ok);
    REQUIRE(execute("async def f():\n    return [x for x in await y]\n").result.ok);
    REQUIRE(execute("async def f():\n    return (await x for x in y)\n").result.ok);
    // except* handlers: their exceptions are collected, nothing can jump out of them
    std::string const star = "SyntaxError: 'break', 'continue' and 'return' cannot appear in an except* block";
    REQUIRE(execute("for x in y:\n    try:\n        pass\n    except* E:\n        break\n").result.error ==
            star + " (line 5)\n");
    REQUIRE(execute("while x:\n    try:\n        pass\n    except* E:\n        if x:\n            continue\n")
                .result.error == star + " (line 6)\n");
    REQUIRE(execute("def f():\n    try:\n        pass\n    except* E:\n        return 1\n").result.error ==
            star + " (line 5)\n");
    REQUIRE(execute("def f():\n    try:\n        pass\n    except* E as e:\n        return\n").result.error ==
            star + " (line 5)\n");
    // a loop or a function inside the handler is fine
    REQUIRE(execute("try:\n    pass\nexcept* E:\n    for x in y:\n        break\n    def f():\n        return 1\n")
                .result.ok);
    REQUIRE(execute("try:\n    pass\nexcept ValueError:\n    pass\nexcept* TypeError:\n    pass\n")
                .result.error.find("cannot have both 'except' and 'except*' on the same 'try'") != std::string::npos);
    REQUIRE(execute("def f():\n    nonlocal x\n").result.error.find("no binding for nonlocal 'x'") !=
            std::string::npos);

    // sema owns these checks (the lowering and the compiler assume valid code): the program
    // does not start, the line is the one of the rejected expression or statement
    REQUIRE(error("print(1)\nf() = 1\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 2)\n");
    REQUIRE(error("del f()\n") == "SyntaxError: cannot delete function call (line 1)\n");
    REQUIRE(error("with a as f():\n    pass\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("with a as b + 1:\n    pass\n") == "SyntaxError: cannot assign to expression (line 1)\n");
    REQUIRE(error("def f():\n    x = yield = 1\n") ==
            "SyntaxError: assignment to yield expression not possible (line 2)\n");
    // python 3.12: a parenthesized yield is an atom, `==` is suggested for a single target only
    REQUIRE(error("def f():\n    x = (yield) = 1\n") ==
            "SyntaxError: cannot assign to yield expression (line 2)\n");
    REQUIRE(error("def f():\n    x = (yield from y) = 1\n") ==
            "SyntaxError: cannot assign to yield expression (line 2)\n");
    REQUIRE(error("def f():\n    (yield) = 1\n") ==
            "SyntaxError: cannot assign to yield expression here. Maybe you meant '==' instead of '='? (line 2)\n");
    REQUIRE(error("def f():\n    [(yield)] = 1\n") ==
            "SyntaxError: cannot assign to yield expression (line 2)\n");
    REQUIRE(error("def f():\n    for (yield) in x:\n        pass\n") ==
            "SyntaxError: cannot assign to yield expression (line 2)\n");
    // the suggestion follows python's `operand = operand`: a parenthesized expression is an atom,
    // an unparenthesized Compare / BoolOp / IfExp / Lambda / NamedExpr is not one as a target
    REQUIRE(error("(a if b else c) = 1\n") ==
            "SyntaxError: cannot assign to conditional expression here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("(a < b) = 1\n") ==
            "SyntaxError: cannot assign to comparison here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("(a and b) = 1\n") ==
            "SyntaxError: cannot assign to expression here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("(lambda: 1) = 1\n") ==
            "SyntaxError: cannot assign to lambda here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("(x := 1) = 2\n") ==
            "SyntaxError: cannot assign to named expression here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("f() = x if True else 1\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 1)\n");
    // the same expressions as a target without their parentheses are not operands
    REQUIRE(error("a if b else c = 1\n") ==
            "SyntaxError: cannot assign to conditional expression (line 1)\n");
    REQUIRE(error("a < b = 1\n") == "SyntaxError: cannot assign to comparison (line 1)\n");
    REQUIRE(error("a == b = 1\n") == "SyntaxError: cannot assign to comparison (line 1)\n");
    REQUIRE(error("a and b = 1\n") == "SyntaxError: cannot assign to expression (line 1)\n");
    REQUIRE(error("lambda: 1 = 1\n") == "SyntaxError: cannot assign to lambda (line 1)\n");
    REQUIRE(error("(a if b else c) = 1 = 2\n") ==
            "SyntaxError: cannot assign to conditional expression (line 1)\n");
    // a lambda is not an operand as a target nor as a value: the value only has to *start* with
    // one (`f() = (lambda: 1)`, `f() = (x := 1)`, `f() = (yield)` are groups, so atoms)
    REQUIRE(error("f() = lambda: 1\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("f() = lambda: 1, 2\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("f() = lambda: 1 if c else 2\n") ==
            "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("f() = (lambda: 1)\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("f() = (x := 1)\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 1)\n");
    // an unparenthesized `not`, `*a` and a yield are not operands as a value either
    REQUIRE(error("f() = not x\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("f() = not a and b\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("f() = *a\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    // the value of a tuple is tested by its first element
    REQUIRE(error("f() = not a, b\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("f() = *a, b\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("def f():\n    f() = yield\n") ==
            "SyntaxError: cannot assign to function call (line 2)\n");
    REQUIRE(error("def f():\n    f() = yield x\n") ==
            "SyntaxError: cannot assign to function call (line 2)\n");
    REQUIRE(error("def f():\n    f() = yield from x\n") ==
            "SyntaxError: cannot assign to function call (line 2)\n");
    REQUIRE(error("def f():\n    f() = (yield)\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 2)\n");
    // a value that only starts with an operand: the comparison, the boolop and the ifexp are
    // recursed into, the tuple value is tested by its first element
    REQUIRE(error("f() = a < b\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("f() = a and b\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("f() = a if b else c, d\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("f() = (not x)\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 1)\n");
    // `None`, `True` and `False` are atoms: `f() = None` gets the suggestion, `(None) = 1` too
    REQUIRE(error("f() = None\n") ==
            "SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("(None) = 1\n") ==
            "SyntaxError: cannot assign to None here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("None = 1\n") == "SyntaxError: cannot assign to None (line 1)\n");
    // a generator expression is never an operand: `(x for x in y)` is a group, `((x for x in y))`
    // is one
    REQUIRE(error("(x for x in y) = 1\n") == "SyntaxError: cannot assign to generator expression (line 1)\n");
    REQUIRE(error("((x for x in y)) = 1\n") ==
            "SyntaxError: cannot assign to generator expression here. Maybe you meant '==' instead of '='? (line 1)\n");
    REQUIRE(error("[x for x in y] = 1\n") ==
            "SyntaxError: cannot assign to list comprehension here. Maybe you meant '==' instead of '='? (line 1)\n");
    // the parentheses of a target list are not in the AST: `(f(), g()) = x` and `f(), g() = x`
    // are both a single target, only the last one gets the suggestion
    REQUIRE(error("(f(), g()) = x\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    // __debug__ is a constant: nothing can bind it
    for (char const* code: {"__debug__ = 1\n",
                            "a.__debug__ = 1\n",
                            "a, [*__debug__] = 1\n",
                            "def f(*, __debug__): pass\n",
                            "def __debug__(): pass\n",
                            "class __debug__: pass\n",
                            "import x as __debug__\n",
                            "from x import __debug__\n",
                            "for __debug__ in x: pass\n",
                            "f(__debug__=1)\n",
                            "(__debug__ := 1)\n",
                            "__debug__ += 1\n",
                            "[1 for __debug__ in x]\n",
                            "lambda __debug__: 1\n",
                            "type __debug__ = 1\n",
                            "def f[__debug__](): pass\n"}) {
        INFO(code);
        REQUIRE(error(code).find("SyntaxError: cannot assign to __debug__") != std::string::npos);
    }
    REQUIRE(error("match x:\n    case [*__debug__]: pass\n").find("cannot assign to __debug__") != std::string::npos);
    REQUIRE(error("try: pass\nexcept E as __debug__: pass\n").find("cannot assign to __debug__") !=
            std::string::npos);
    REQUIRE(error("del __debug__\n").find("SyntaxError: cannot delete __debug__") != std::string::npos);
    REQUIRE(execute("def f():\n    if __debug__:\n        return 1\nf()\n").result.ok);
    REQUIRE(error("x = f() = 1\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("f() = x = 1\n") == "SyntaxError: cannot assign to function call (line 1)\n");
    REQUIRE(error("1 is not not 2\n").find("SyntaxError: invalid syntax") != std::string::npos);
    REQUIRE(error("type X = [await y]\n").find("SyntaxError: await expression cannot be used within a type alias") !=
            std::string::npos);
    REQUIRE(error("f() += 1\n") == "SyntaxError: 'function call' is an illegal expression for augmented assignment (line 1)\n");
    REQUIRE(error("(a.b := 1)\n") == "SyntaxError: cannot use assignment expressions with attribute (line 1)\n");
    REQUIRE(error("*a = 1\n") == "SyntaxError: starred assignment target must be in a list or tuple (line 1)\n");
    REQUIRE(error("print(*a)\n*a\n") == "SyntaxError: can't use starred expression here (line 2)\n");
    REQUIRE(error("def f():\n    from os import *\n") == "SyntaxError: import * only allowed at module level (line 2)\n");
    REQUIRE(error("from __future__ import braces\n") == "SyntaxError: not a chance (line 1)\n");
    REQUIRE(error("from __future__ import nope\n") == "SyntaxError: future feature nope is not defined (line 1)\n");
    REQUIRE(error("x = 1\nfrom __future__ import annotations\n") ==
            "SyntaxError: from __future__ imports must occur at the beginning of the file (line 2)\n");
    REQUIRE(error("def f(a, a):\n    pass\n") == "SyntaxError: duplicate argument 'a' in function definition (line 1)\n");
    REQUIRE(error("f(a=1, a=2)\n") == "SyntaxError: keyword argument repeated: a (line 1)\n");
    REQUIRE(error("def f(x):\n    return [(yield) for y in x]\n") == "SyntaxError: 'yield' inside list comprehension (line 2)\n");
    REQUIRE(error("for x in y:\n    class A:\n        break\n") == "SyntaxError: 'break' outside loop (line 3)\n");
    REQUIRE(error("class A:\n    [(y := x) for x in z]\n") ==
            "SyntaxError: assignment expression within a comprehension cannot be used in a class body (line 2)\n");
    // an asynchronous comprehension makes the enclosing generator expression asynchronous
    REQUIRE(execute("def f():\n    return ([x async for x in y] for z in w)\n").result.ok);
    REQUIRE(execute("def f():\n    return [(await x for x in y) for z in w]\n").result.ok);
    REQUIRE(error("def f():\n    return [[await x for x in y] for z in w]\n") == async_comp + " (line 2)\n");
    REQUIRE(execute("match {}:\n    case {'a': 1, 'a': 2}:\n        pass\n")
                .result.error.find("mapping pattern checks duplicate key ('a')") != std::string::npos);

    // keys are compared by value and reported with their python repr, like CPython
    auto duplicate = [](std::string const& keys) {
        std::string error = execute("match {}:\n    case {" + keys + "}:\n        pass\n").result.error;
        std::size_t start = error.find("duplicate key (");
        std::size_t end   = error.rfind(')');
        if (start == std::string::npos || end == std::string::npos) {
            return std::string("<no error>");
        }
        return error.substr(start + 15, end - start - 15);
    };
    REQUIRE(duplicate("\"a\": x, 'a': y") == "'a'");
    REQUIRE(duplicate("\"it's\": x, \"it's\": y") == "\"it's\"");
    REQUIRE(duplicate("1: x, 1.0: y") == "1.0");
    REQUIRE(duplicate("1: x, True: y") == "True");
    REQUIRE(duplicate("0x10: x, 16: y") == "16");
    REQUIRE(duplicate("-0.0: x, 0: y") == "0");
    REQUIRE(duplicate("-1: x, -1: y") == "-1");
    REQUIRE(duplicate("b'x': x, b\"x\": y") == "b'x'");
    REQUIRE(duplicate("None: x, None: y") == "None");
    REQUIRE(duplicate("1j: x, 1j: y") == "1j");
    REQUIRE(duplicate("1: x, 2: y") == "<no error>");
    REQUIRE(duplicate("'1': x, 1: y") == "<no error>");
    REQUIRE(duplicate("b'a': x, 'a': y") == "<no error>");
}

// compile() / exec() / eval(): an uncaught SyntaxError shows the file, line and caret of the
// error like python
TEST_CASE("RVM_exec_syntax_error") {
    Execution exec = execute("def f():\n    exec('a = 1\\nb = (')\nf()\n");
    REQUIRE(!exec.result.ok);
    INFO(exec.result.error);
    REQUIRE(exec.result.error.find("  File \"<string>\", line 2, in f\n"
                                   "  File \"<string>\", line 2\n"
                                   "    b = (\n"
                                   "        ") != std::string::npos);
    REQUIRE(exec.result.error.find("\nSyntaxError: ") != std::string::npos);

    // a SyntaxError made by the program: its text and offsets
    exec = execute("raise IndentationError('bad', ('m.py', 4, 3, '  x = 1\\n', 4, 6))\n");
    REQUIRE(exec.result.error.find("  File \"m.py\", line 4\n    x = 1\n    ^^^\nIndentationError: bad\n") !=
            std::string::npos);
    exec = execute("raise SyntaxError('no location')\n");
    REQUIRE(exec.result.error.find("\nSyntaxError: no location\n") != std::string::npos);
}

// compile_code: the entry point of the hosts (compile time VMs, macros) compiling a source
TEST_CASE("RVM_compile_code") {
    outlog().disable_all();
    rvm::VM vm;

    rvm::CompileOptions options;
    options.filename = "<host>";
    options.mode     = rvm::CompileMode::Eval;
    rvm::SyntaxErrorInfo error;
    rvm::Proto*          proto = rvm::compile_code(vm, "6 * 7", options, error);
    REQUIRE(proto != nullptr);
    vm.pins.push_back(rvm::TValue::object(proto));
    rvm::TValue value = vm.call(rvm::TValue::object(vm.new_closure(proto, vm.new_dict())), {});
    REQUIRE(value.is_int());
    REQUIRE(value.as_int() == 42);
    vm.pins.pop_back();

    // the errors: kind, message and location
    options.mode = rvm::CompileMode::Exec;
    REQUIRE(rvm::compile_code(vm, "x = 1\nif x:\npass\n", options, error) == nullptr);
    REQUIRE(error.kind == "IndentationError");
    REQUIRE(error.filename == "<host>");
    REQUIRE(error.lineno == 3);
    REQUIRE(error.text == "pass\n");

    error = rvm::SyntaxErrorInfo();
    REQUIRE(rvm::compile_code(vm, "a = 1\nbreak\n", options, error) == nullptr);
    REQUIRE(error.kind == "SyntaxError");
    REQUIRE(error.msg == "'break' outside loop");
    REQUIRE(error.lineno == 2);
    REQUIRE(error.formatted == "SyntaxError: 'break' outside loop (line 2)");

    options.mode = rvm::CompileMode::Eval;
    error        = rvm::SyntaxErrorInfo();
    REQUIRE(rvm::compile_code(vm, "y = 2", options, error) == nullptr);
    REQUIRE(error.msg == "invalid syntax");
}

// python's -O: the `assert` statements are stripped by the lowering and `__debug__` is false
// (ANormalForm::optimize, VM::set_optimize). The programs of tests/rvm are compared against
// CPython's output, so the same source is run here at both levels
TEST_CASE("RVM_optimize") {
    std::string const program = "import sys\n"
                               "def f():\n"
                               "    print('f ran')\n"
                               "    return False\n"
                               "assert 1 == 1, 'never'\n"
                               "assert f(), 'side effect'\n"
                               "if __debug__:\n"
                               "    print('debug block')\n"
                               "print(__debug__, sys.flags.optimize, sys.flags.debug)\n";

    // without -O: the test of the failing assertion runs, its message is raised
    Execution plain = execute(program, "t.py");
    REQUIRE(!plain.result.ok);
    REQUIRE(plain.output == "f ran\n");
    REQUIRE(plain.result.error.find("AssertionError: side effect") != std::string::npos);

    // -O: neither the test nor the message of an assert is evaluated, the `if __debug__:` block
    // is gone from the code and the flags say the level
    Execution opt = execute(program, "t.py", 0, true, 1);
    INFO(opt.result.error);
    REQUIRE(opt.result.ok);
    REQUIRE(opt.output == "False 1 0\n");
    // -OO: the same, at the second level (the docstrings are kept for now)
    Execution opt2 = execute(program, "t.py", 0, true, 2);
    REQUIRE(opt2.result.ok);
    REQUIRE(opt2.output == "False 2 0\n");

    // the folding is off (--no-fold): the asserts are still gone, the lowering strips them
    Execution unfolded = execute(program, "t.py", 0, false, 1);
    REQUIRE(unfolded.result.ok);
    REQUIRE(unfolded.output == "False 1 0\n");

    // an `if __debug__:` block leaves no code at all (`lython rvm --dis -O` shows none)
    Execution block = execute("if __debug__:\n    print('gone')\nprint('kept')\n", "<string>", 0, true, 1);
    REQUIRE(block.result.ok);
    REQUIRE(block.output == "kept\n");

    // compile(source, filename, mode, flags, dont_inherit, optimize): -1 takes the level of the
    // VM, the argument compiles the source at its own level
    outlog().disable_all();
    rvm::VM vm;
    std::stringstream out;
    vm.out = &out;
    vm.set_optimize(1);
    rvm::RunResult run = vm.run_source(
        "code = compile('assert 1 == 2\\nprint(1)', '<s>', 'exec', optimize=1)\nexec(code)\n"
        "plain = compile('assert 1 == 2\\nprint(2)', '<s>', 'exec', optimize=0)\n"
        "try:\n    exec(plain)\nexcept AssertionError:\n    print('raised')\n"
        "inherited = compile('assert 1 == 2\\nprint(3)', '<s>', 'exec')\n"
        "try:\n    exec(inherited)\nexcept AssertionError:\n    print('raised again')\n");
    INFO(run.error);
    REQUIRE(run.ok);
    // the third code is compiled without an `optimize` argument: it takes the level of the VM, so
    // its assert is stripped too
    REQUIRE(out.str() == "1\nraised\n3\n");
    vm.shutdown();

    // the errors of the argument
    run = vm.run_source("compile('x', '<s>', 'exec', optimize=-2)\n");
    REQUIRE(!run.ok);
    REQUIRE(run.error.find("ValueError: optimize must be -1 or greater") != std::string::npos);
    run = vm.run_source("compile('x', '<s>', 'exec', optimize='1')\n");
    REQUIRE(!run.ok);
    REQUIRE(run.error.find("TypeError: 'str' object cannot be interpreted as an integer") !=
            std::string::npos);
    vm.shutdown();

    // CompileOptions::optimize is the level of one compilation, -1 the one of the VM
    rvm::VM host;
    host.set_optimize(1);
    std::stringstream host_out;
    host.out = &host_out;
    rvm::CompileOptions options;
    options.optimize = 0;  // the assert of this compilation is kept, the VM is at level 1
    rvm::SyntaxErrorInfo info;
    rvm::Proto* proto = rvm::compile_code(host, "try:\n    assert 1 == 2\n    print('no')\n"
                                               "except AssertionError:\n    print('raised')\n",
                                         options, info);
    REQUIRE(proto != nullptr);
    host.pins.push_back(rvm::TValue::object(proto));
    rvm::TValue result =
        host.call_rooted(rvm::TValue::object(host.new_closure(proto, host.new_dict())), {});
    REQUIRE(result.is_none());
    REQUIRE(host_out.str() == "raised\n");
    host.pins.pop_back();
    host.shutdown();
}

// An uncaught exception group shows its sub-exceptions in boxes, like python (which also
// shows the traceback of each sub-exception)
TEST_CASE("RVM_exception_group_traceback") {
    std::string error = execute("def f():\n"
                                "    raise ExceptionGroup('eg', [ValueError(1), ExceptionGroup('inner', [TypeError(2)])])\n"
                                "f()\n",
                                "t.py")
                            .result.error;
    CHECK(error ==
          "  + Exception Group Traceback (most recent call last):\n"
          "  |   File \"t.py\", line 3, in <module>\n"
          "  |     f()\n"
          "  |   File \"t.py\", line 2, in f\n"
          "  |     raise ExceptionGroup('eg', [ValueError(1), ExceptionGroup('inner', [TypeError(2)])])\n"
          "  | ExceptionGroup: eg (2 sub-exceptions)\n"
          "  +-+---------------- 1 ----------------\n"
          "    | ValueError: 1\n"
          "    +---------------- 2 ----------------\n"
          "    | ExceptionGroup: inner (1 sub-exception)\n"
          "    +-+---------------- 1 ----------------\n"
          "      | TypeError: 2\n"
          "      +------------------------------------\n");

    // what the except* handlers leave
    error = execute("try:\n"
                    "    raise ExceptionGroup('eg', [ValueError(1), TypeError(2)])\n"
                    "except* ValueError:\n"
                    "    pass\n",
                    "t.py")
                .result.error;
    CHECK(error.find("  | ExceptionGroup: eg (1 sub-exception)\n"
                     "  +-+---------------- 1 ----------------\n"
                     "    | TypeError: 2\n"
                     "    +------------------------------------\n") != std::string::npos);

    // at most 15 sub-exceptions are shown
    error = execute("raise ExceptionGroup('w', [ValueError(i) for i in range(17)])\n", "t.py").result.error;
    CHECK(error.find("    | ValueError: 14\n"
                     "    +---------------- ... ----------------\n"
                     "    | and 2 more exceptions\n"
                     "    +------------------------------------\n") != std::string::npos);
}

// An uncaught exception shows its context ("During handling ...") or its cause first, each
// with the traceback it had when it was caught (the outputs of python 3.12 without the ~~^^
// markers under the source lines)
TEST_CASE("RVM_exception_chain_traceback") {
    auto run = [](std::string const& code) { return execute(code, "t.py").result.error; };

    CHECK(run("def f():\n"
              "    raise KeyError('a')\n"
              "def g():\n"
              "    try:\n"
              "        f()\n"
              "    except KeyError:\n"
              "        raise ValueError('b')\n"
              "g()\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 5, in g\n"
          "    f()\n"
          "  File \"t.py\", line 2, in f\n"
          "    raise KeyError('a')\n"
          "KeyError: 'a'\n"
          "\n"
          "During handling of the above exception, another exception occurred:\n"
          "\n"
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 8, in <module>\n"
          "    g()\n"
          "  File \"t.py\", line 7, in g\n"
          "    raise ValueError('b')\n"
          "ValueError: b\n");

    // a cause, then a context
    CHECK(run("def f():\n"
              "    try:\n"
              "        {}['k']\n"
              "    except KeyError as e:\n"
              "        raise ValueError('v') from e\n"
              "try:\n"
              "    f()\n"
              "except ValueError:\n"
              "    raise RuntimeError('r')\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 3, in f\n"
          "    {}['k']\n"
          "    ~~^^^^^\n"
          "KeyError: 'k'\n"
          "\n"
          "The above exception was the direct cause of the following exception:\n"
          "\n"
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 7, in <module>\n"
          "    f()\n"
          "  File \"t.py\", line 5, in f\n"
          "    raise ValueError('v') from e\n"
          "ValueError: v\n"
          "\n"
          "During handling of the above exception, another exception occurred:\n"
          "\n"
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 9, in <module>\n"
          "    raise RuntimeError('r')\n"
          "RuntimeError: r\n");

    // `from None` hides the context
    CHECK(run("try:\n"
              "    raise KeyError('k')\n"
              "except KeyError:\n"
              "    raise ValueError('v') from None\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 4, in <module>\n"
          "    raise ValueError('v') from None\n"
          "ValueError: v\n");

    // a cause that was never raised has no traceback
    CHECK(run("raise ValueError('v') from OSError('never raised')\n") ==
          "OSError: never raised\n"
          "\n"
          "The above exception was the direct cause of the following exception:\n"
          "\n"
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 1, in <module>\n"
          "    raise ValueError('v') from OSError('never raised')\n"
          "ValueError: v\n");

    // in a finally clause, the re-raised exception keeps the line where it was raised
    CHECK(run("def f():\n"
              "    try:\n"
              "        1 / 0\n"
              "    except ZeroDivisionError:\n"
              "        x = 1\n"
              "        raise\n"
              "try:\n"
              "    f()\n"
              "finally:\n"
              "    raise ValueError('x')\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 8, in <module>\n"
          "    f()\n"
          "  File \"t.py\", line 3, in f\n"
          "    1 / 0\n"
          "    ~~^~~\n"
          "ZeroDivisionError: division by zero\n"
          "\n"
          "During handling of the above exception, another exception occurred:\n"
          "\n"
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 10, in <module>\n"
          "    raise ValueError('x')\n"
          "ValueError: x\n");

    // a bare raise after another exception was handled
    CHECK(run("def f():\n"
              "    try:\n"
              "        raise KeyError('k')\n"
              "    except KeyError:\n"
              "        try:\n"
              "            raise IndexError('i')\n"
              "        except IndexError:\n"
              "            pass\n"
              "        raise\n"
              "f()\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 10, in <module>\n"
          "    f()\n"
          "  File \"t.py\", line 3, in f\n"
          "    raise KeyError('k')\n"
          "KeyError: 'k'\n");

    // the cycle is broken: b is the context of a, not the other way around. `raise a` adds
    // its line to the traceback of a
    CHECK(run("try:\n"
              "    raise ValueError('a')\n"
              "except ValueError as a:\n"
              "    try:\n"
              "        raise KeyError('b')\n"
              "    except KeyError:\n"
              "        raise a\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 5, in <module>\n"
          "    raise KeyError('b')\n"
          "KeyError: 'b'\n"
          "\n"
          "During handling of the above exception, another exception occurred:\n"
          "\n"
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 7, in <module>\n"
          "    raise a\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    raise ValueError('a')\n"
          "ValueError: a\n");

    // the context of a group
    CHECK(run("try:\n"
              "    raise KeyError('k')\n"
              "except KeyError:\n"
              "    raise ExceptionGroup('eg', [ValueError(1)])\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    raise KeyError('k')\n"
          "KeyError: 'k'\n"
          "\n"
          "During handling of the above exception, another exception occurred:\n"
          "\n"
          "  + Exception Group Traceback (most recent call last):\n"
          "  |   File \"t.py\", line 4, in <module>\n"
          "  |     raise ExceptionGroup('eg', [ValueError(1)])\n"
          "  | ExceptionGroup: eg (1 sub-exception)\n"
          "  +-+---------------- 1 ----------------\n"
          "    | ValueError: 1\n"
          "    +------------------------------------\n");
}

// The source line is shown under each entry, stripped, when the source is known (python's
// linecache: none for <string>, <stdin>)
TEST_CASE("RVM_traceback_source_lines") {
    std::string code = "def f(d):\n"
                       "\treturn d['k']   \n"
                       "if True:\n"
                       "    f({})\n";
    CHECK(execute(code, "t.py").result.error ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 4, in <module>\n"
          "    f({})\n"
          "  File \"t.py\", line 2, in f\n"
          "    return d['k']   \n"
          "           ~^^^^^\n"
          "KeyError: 'k'\n");
    CHECK(execute(code).result.error ==
          "Traceback (most recent call last):\n"
          "  File \"<string>\", line 4, in <module>\n"
          "  File \"<string>\", line 2, in f\n"
          "KeyError: 'k'\n");
    // the code compiled is used, the file does not need to exist
    CHECK(execute("1 / 0\n", "missing/t.py").result.error ==
          "Traceback (most recent call last):\n"
          "  File \"missing/t.py\", line 1, in <module>\n"
          "    1 / 0\n"
          "    ~~^~~\n"
          "ZeroDivisionError: division by zero\n");
}

// python 3.12's carets under the failing expression of each traceback entry (the outputs
// are python's)
TEST_CASE("RVM_traceback_carets") {
    auto run = [](std::string const& code) { return execute(code, "t.py").result.error; };

    // a binary operation inside an expression
    CHECK(run("x = 1\n"
              "y = 2 + (x / 0)\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    y = 2 + (x / 0)\n"
          "             ~~^~~\n"
          "ZeroDivisionError: division by zero\n");
    // an attribute of an attribute
    CHECK(run("class A: pass\n"
              "a = A()\n"
              "a.b = A()\n"
              "print(a.b.c)\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 4, in <module>\n"
          "    print(a.b.c)\n"
          "          ^^^^^\n"
          "AttributeError: 'A' object has no attribute 'c'\n");
    // a call in an operation, a subscript
    CHECK(run("def f(x):\n"
              "    return x[\"k\"]\n"
              "def g():\n"
              "    v = f({}) + 1\n"
              "g()\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 5, in <module>\n"
          "    g()\n"
          "  File \"t.py\", line 4, in g\n"
          "    v = f({}) + 1\n"
          "        ^^^^^\n"
          "  File \"t.py\", line 2, in f\n"
          "    return x[\"k\"]\n"
          "           ~^^^^^\n"
          "KeyError: 'k'\n");
    // the operands of a TypeError
    CHECK(run("a = 1\n"
              "b = \"s\"\n"
              "c = a + b\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 3, in <module>\n"
          "    c = a + b\n"
          "        ~~^~~\n"
          "TypeError: unsupported operand type(s) for +: 'int' and 'str'\n");
    // the whole line: the operator is still marked
    CHECK(run("1/0\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 1, in <module>\n"
          "    1/0\n"
          "    ~^~\n"
          "ZeroDivisionError: division by zero\n");
    // a call spanning the whole line: no carets
    CHECK(run("def f():\n"
              "    raise ValueError(\"x\")\n"
              "f()\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 3, in <module>\n"
          "    f()\n"
          "  File \"t.py\", line 2, in f\n"
          "    raise ValueError(\"x\")\n"
          "ValueError: x\n");
    // an expression spanning lines: up to the end of the first line
    CHECK(run("x = [1, 2]\n"
              "y = (x\n"
              "     + \"a\")\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    y = (x\n"
          "         ^\n"
          "TypeError: can only concatenate list (not \"str\") to list\n");
    // utf-8 columns, the trailing spaces of the line are kept
    CHECK(run("def \u00e9(a): return a // 0\n"
              "v = \u00e9( 3 )   \n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    v = \u00e9( 3 )   \n"
          "        ^^^^^^\n"
          "  File \"t.py\", line 1, in \u00e9\n"
          "    def \u00e9(a): return a // 0\n"
          "                     ~~^^~~\n"
          "ZeroDivisionError: integer division or modulo by zero\n");
    // the target of an assignment
    CHECK(run("class A:\n"
              "    __slots__ = ()\n"
              "a = A()\n"
              "a.x = 1\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 4, in <module>\n"
          "    a.x = 1\n"
          "    ^^^\n"
          "AttributeError: 'A' object has no attribute 'x'\n");
    // a subscript of a slice
    CHECK(run("l = []\n"
              "r = l[1:2][5]\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    r = l[1:2][5]\n"
          "        ~~~~~~^^^\n"
          "IndexError: list index out of range\n");
    // assert: the test
    CHECK(run("x = 5\n"
              "assert x < 3, \"bad\"\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    assert x < 3, \"bad\"\n"
          "           ^^^^^\n"
          "AssertionError: bad\n");
    // a decorator
    CHECK(run("def deco(f):\n"
              "    raise ValueError(\"d\")\n"
              "@deco\n"
              "def h(): pass\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 3, in <module>\n"
          "    @deco\n"
          "     ^^^^\n"
          "  File \"t.py\", line 2, in deco\n"
          "    raise ValueError(\"d\")\n"
          "ValueError: d\n");
    // a two character operator after a parenthesized operand
    CHECK(run("x = 2\n"
              "y = x ** 2 // (x - 2)\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    y = x ** 2 // (x - 2)\n"
          "        ~~~~~~~^^~~~~~~~~\n"
          "ZeroDivisionError: integer division or modulo by zero\n");
    // an augmented assignment
    CHECK(run("d = {}\n"
              "d['a'] += 1\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    d['a'] += 1\n"
          "    ~^^^^^\n"
          "KeyError: 'a'\n");
    // spaces in a subscript
    CHECK(run("xs = [1, 2]\n"
              "print(xs [ 5 ])\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    print(xs [ 5 ])\n"
          "          ~~~^^^^^\n"
          "IndexError: list index out of range\n");
    // a chained comparison
    CHECK(run("x = 3\n"
              "if 1 < x < \"a\":\n"
              "    pass\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 2, in <module>\n"
          "    if 1 < x < \"a\":\n"
          "       ^^^^^^^^^^^\n"
          "TypeError: '<' not supported between instances of 'int' and 'str'\n");
    // a method call spanning lines starts at the method
    CHECK(run("class A:\n"
              "    def b(self):\n"
              "        return 1 / 0\n"
              "a = A()\n"
              "r = (a\n"
              "     .b())\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 6, in <module>\n"
          "    .b())\n"
          "     ^^^\n"
          "  File \"t.py\", line 3, in b\n"
          "    return 1 / 0\n"
          "           ~~^~~\n"
          "ZeroDivisionError: division by zero\n");
    // a target tuple
    CHECK(run("a, b = 1\n") ==
          "Traceback (most recent call last):\n"
          "  File \"t.py\", line 1, in <module>\n"
          "    a, b = 1\n"
          "    ^^^^\n"
          "TypeError: 'int' object is not iterable\n");
}

// Statements created by the lowering keep the line of the statement they come from
TEST_CASE("RVM_traceback_lines") {
    // `d["missing"]` is evaluated in an if created by the lowering of `or`
    std::string error = execute("def c(d):\n"
                                "    if d.get('k') or d['missing']:\n"
                                "        return 1\n"
                                "c({})\n",
                                "t.py")
                            .result.error;
    INFO(error);
    REQUIRE(error.find("line 4, in <module>") != std::string::npos);
    REQUIRE(error.find("line 2, in c") != std::string::npos);

    // the call to the comprehension function is a statement created by the lowering
    error = execute("class K:\n"
                    "    def m(self):\n"
                    "        return [i for i in range(3) if i / 0]\n"
                    "K().m()\n",
                    "t.py")
                .result.error;
    INFO(error);
    REQUIRE(error.find("line 3, in m") != std::string::npos);
}

// The host looks up the tables of the VM outside of a call: the hashing of the keys goes through
// current_vm(), the VM is made current for the scope
struct CurrentVM {
    rvm::VM* previous;
    CurrentVM(rvm::VM& vm): previous(rvm::current_vm()) { rvm::current_vm() = &vm; }
    ~CurrentVM() { rvm::current_vm() = previous; }
};

TEST_CASE("RVM_host_api") {
    outlog().disable_all();
    rvm::VM           vm;
    std::stringstream out;
    vm.out = &out;

    rvm::RunResult r = vm.run_source("def add(a, b=10):\n    return a + b\n"
                                     "def gen(n):\n    for i in range(n):\n        yield i * i\n");
    REQUIRE(r.ok);
    CurrentVM current(vm);

    rvm::Module* main = vm.modules->table.find(vm.str("__main__"))->as<rvm::Module>();
    rvm::TValue  add  = *main->globals->table.find(vm.str("add"));
    rvm::TValue  gen  = *main->globals->table.find(vm.str("gen"));

    // call a script function from C++
    REQUIRE(vm.call(add, {rvm::TValue::integer(1), rvm::TValue::integer(2)}).as_int() == 3);
    REQUIRE(vm.call(add, {rvm::TValue::integer(1)}).as_int() == 11);

    // drive a generator from C++
    rvm::TValue      it = vm.call(gen, {rvm::TValue::integer(4)});
    std::vector<int> values;
    rvm::TValue      v;
    while (vm.next(it, v)) {
        values.push_back(int(v.as_int()));
    }
    REQUIRE(values == std::vector<int>{0, 1, 4, 9});

    // script errors surface as rvm::ScriptError
    REQUIRE_THROWS_AS(vm.call(add, {vm.str("a"), rvm::TValue::integer(1)}), rvm::ScriptError);

    // explicit collection keeps reachable values
    vm.collect();
    REQUIRE(vm.call(add, {rvm::TValue::integer(5), rvm::TValue::integer(5)}).as_int() == 10);
}

// Memory of the host seen by a script: an external bytearray and a memoryview of a region the
// host owns (the shared buffers of VMs on different threads will be such regions)
TEST_CASE("RVM_host_buffers") {
    outlog().disable_all();
    std::vector<uint8_t> region(8, 0);
    auto                 owner = std::make_shared<int>(0);
    {
        rvm::VM           vm;
        std::stringstream out;
        vm.out = &out;
        vm.set_gc_stress(1);

        rvm::RunResult r = vm.run_source("def fill(buf, value):\n"
                                         "    for i in range(len(buf)):\n"
                                         "        buf[i] = value\n"
                                         "    return bytes(buf[:2])\n"
                                         "def grow(buf):\n"
                                         "    try:\n"
                                         "        buf.append(1)\n"
                                         "    except BufferError as e:\n"
                                         "        return str(e)\n");
        REQUIRE(r.ok);
        CurrentVM    current(vm);
        rvm::Module* main = vm.modules->table.find(vm.str("__main__"))->as<rvm::Module>();
        rvm::TValue  fill = *main->globals->table.find(vm.str("fill"));
        rvm::TValue  grow = *main->globals->table.find(vm.str("grow"));

        // a bytearray over the region: writes reach the host memory, it can not grow
        rvm::TValue ba = vm.new_bytearray(buffer::ByteArray::external(region.data(), 4, false, owner));
        vm.pins.push_back(ba);
        rvm::TValue head = vm.call(fill, {ba, rvm::TValue::integer(7)});
        REQUIRE(head.as<rvm::Bytes>()->data == std::string("\x07\x07"));
        REQUIRE(region[0] == 7);
        REQUIRE(region[4] == 0);
        REQUIRE(vm.call(grow, {ba}).as<rvm::String>()->data == "external buffer: object cannot be re-sized");

        // a memoryview of the second half (no exporter: the keepalive owns the memory)
        rvm::TValue mv = vm.new_memoryview(buffer::MemoryView::of_memory(region.data() + 4, 4, false, owner));
        vm.pins.push_back(mv);
        vm.call(fill, {mv, rvm::TValue::integer(9)});
        REQUIRE(region[7] == 9);
        REQUIRE(owner.use_count() >= 3);  // the bytearray, the view (and its slices)
        vm.pins.clear();
        vm.collect();
    }
    REQUIRE(owner.use_count() == 1);  // the VM released the memory of the host
}

// Weak references and finalizers in the collector: collect() never runs python code, it clears
// the references to the freed objects and queues the callbacks / finalizers, run_finalizers()
// calls them; a finalizer runs once, a resurrected object survives
TEST_CASE("RVM_weak_references_and_finalizers") {
    outlog().disable_all();
    rvm::VM           vm;
    std::stringstream out;
    vm.out = &out;
    rvm::RunResult r = vm.run_source("import weakref\n"
                                     "log = []\n"
                                     "saved = []\n"
                                     "class C:\n"
                                     "    pass\n"
                                     "class D:\n"
                                     "    def __del__(self):\n"
                                     "        log.append('del')\n"
                                     "        saved.append(self)\n"
                                     "def make():\n"
                                     "    c = C()\n"
                                     "    return c, weakref.ref(c, lambda r: log.append('callback'))\n"
                                     "def make_d():\n"
                                     "    return weakref.ref(D())\n");
    INFO(r.error);
    REQUIRE(r.ok);
    CurrentVM    current(vm);
    rvm::Module* main   = vm.modules->table.find(vm.str("__main__"))->as<rvm::Module>();
    rvm::TValue  make   = *main->globals->table.find(vm.str("make"));
    rvm::TValue  make_d = *main->globals->table.find(vm.str("make_d"));
    rvm::List*   log    = main->globals->table.find(vm.str("log"))->as<rvm::List>();
    rvm::List*   saved  = main->globals->table.find(vm.str("saved"))->as<rvm::List>();

    // the object is alive while it is pinned
    rvm::TValue pair = vm.call(make, {});
    vm.pins.push_back(pair);
    rvm::TValue obj = pair.as<rvm::Tuple>()->items[0];
    rvm::TValue ref = pair.as<rvm::Tuple>()->items[1];
    REQUIRE(ref.is<rvm::WeakRef>());
    vm.collect();
    REQUIRE(ref.as<rvm::WeakRef>()->referent == obj.o);
    REQUIRE(vm.weakrefs.count(obj.o) == 1);

    // freed: the reference is cleared by the collection, its callback only queued
    vm.pins.back() = ref;
    vm.collect();
    REQUIRE(ref.as<rvm::WeakRef>()->referent == nullptr);
    REQUIRE(vm.weakrefs.count(obj.o) == 0);
    REQUIRE(log->items.empty());
    REQUIRE(vm.weak_callbacks.size() == 2);
    vm.run_finalizers();
    REQUIRE(log->items.size() == 1);
    REQUIRE(vm.weak_callbacks.empty());
    REQUIRE(ref.as<rvm::WeakRef>()->callback.is_none());

    // a finalizer is queued, its object survives the collection (with its weak references)
    rvm::TValue dref = vm.call(make_d, {});
    vm.pins.back()   = dref;
    vm.collect();
    REQUIRE(dref.as<rvm::WeakRef>()->referent != nullptr);
    REQUIRE(vm.finalize_queue.size() == 1);
    REQUIRE(log->items.size() == 1);
    vm.run_finalizers();
    REQUIRE(log->items.size() == 2);
    // resurrected by its finalizer: never finalized again
    REQUIRE(saved->items.size() == 1);
    saved->items.clear();
    vm.collect();
    REQUIRE(vm.finalize_queue.empty());
    REQUIRE(dref.as<rvm::WeakRef>()->referent == nullptr);
    vm.run_finalizers();
    REQUIRE(log->items.size() == 2);

    // nothing runs while native code may hold values (nogc)
    {
        rvm::NoGC guard(vm);
        vm.weak_callbacks.push_back(*main->globals->table.find(vm.str("make")));
        vm.weak_callbacks.push_back(rvm::TValue::none());
        vm.run_finalizers();
        REQUIRE(vm.weak_callbacks.size() == 2);
    }
    vm.weak_callbacks.clear();
    vm.pins.clear();
}

// A coroutine that is never awaited is finalized with a RuntimeWarning (written to sys.stderr,
// so a host that keeps it in a buffer sees it); a generator that started and is left suspended
// is closed by its finalizer without a warning
TEST_CASE("RVM_coroutine_never_awaited") {
    outlog().disable_all();
    rvm::VM           vm;
    std::stringstream out;
    std::stringstream err;
    vm.out           = &out;
    vm.err           = &err;
    rvm::RunResult r = vm.run_source("import gc\n"
                                     "async def never_used():\n"
                                     "    return 1\n"
                                     "def counting():\n"
                                     "    try:\n"
                                     "        yield 1\n"
                                     "    finally:\n"
                                     "        print('closed')\n"
                                     "c = never_used()\n"
                                     "del c\n"
                                     "gc.collect()\n"
                                     "g = counting()\n"
                                     "next(g)\n"
                                     "del g\n"
                                     "gc.collect()\n");
    INFO(r.error);
    REQUIRE(r.ok);
    // the warning of the coroutine, at the collection that finalized it (the safe point of the
    // next call); the generator that started is closed by its finalizer, without a warning
    std::string const warnings = err.str();
    INFO(warnings);
    REQUIRE(out.str() == "closed\n");
    REQUIRE(warnings.find("RuntimeWarning: coroutine 'never_used' was never awaited") != std::string::npos);
    REQUIRE(warnings.find("counting") == std::string::npos);
    vm.shutdown();
    // the finalizers ran once: nothing more is printed or warned at the end of the program
    REQUIRE(out.str() == "closed\n");
    REQUIRE(err.str() == warnings);
}

// The registers of the temporaries and scratch registers are only live where the code still
// uses them: an object passed to a call is not kept alive by its argument register
TEST_CASE("RVM_register_liveness") {
    outlog().disable_all();
    rvm::VM           vm;
    std::stringstream out;
    vm.out = &out;
    vm.set_gc_stress(1);
    rvm::RunResult r = vm.run_source("import gc, weakref\n"
                                     "class C:\n"
                                     "    def m(self):\n"
                                     "        return self\n"
                                     "def f():\n"
                                     "    o = C()\n"
                                     "    r = weakref.ref(o)\n"
                                     "    print(o.m() is o, len([o, o.m()]))\n"
                                     "    del o\n"
                                     "    gc.collect()\n"
                                     "    return r() is None\n"
                                     "o = C()\n"
                                     "r = weakref.ref(o)\n"
                                     "print(o.m().m() is o)\n"
                                     "del o\n"
                                     "gc.collect()\n"
                                     "print(f(), r() is None)\n"
                                     "for i in range(3):\n"
                                     "    x = C()\n"
                                     "    w = weakref.ref(x)\n"
                                     "    del x\n"
                                     "    gc.collect()\n"
                                     "    print(w() is None)\n");
    INFO(r.error);
    REQUIRE(r.ok);
    REQUIRE(out.str() == "True\nTrue 2\nTrue True\nTrue\nTrue\nTrue\n");
}

// The end of a VM: the atexit functions, then the finalizers of the objects still alive (the
// referrers first)
TEST_CASE("RVM_shutdown") {
    outlog().disable_all();
    std::stringstream out;
    {
        rvm::VM vm;
        vm.out           = &out;
        rvm::RunResult r = vm.run_source("import atexit\n"
                                         "class R:\n"
                                         "    def __init__(self, name, inner=None):\n"
                                         "        self.name = name\n"
                                         "        self.inner = inner\n"
                                         "    def __del__(self):\n"
                                         "        print('del', self.name)\n"
                                         "outer = R('outer', R('inner'))\n"
                                         "atexit.register(print, 'atexit')\n");
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str().empty());
        // ~VM shuts the VM down when the host did not
    }
    REQUIRE(out.str() == "atexit\ndel outer\ndel inner\n");
}

TEST_CASE("RVM_disassemble") {
    outlog().disable_all();
    rvm::VM     vm;
    std::string error;
    rvm::Proto* proto = rvm::compile_source(vm, "def f(a):\n    return a + 1\n", "<test>", error);
    REQUIRE(proto != nullptr);

    std::stringstream ss;
    vm.disassemble(proto, ss);
    std::string text = ss.str();
    REQUIRE(text.find("function <f> params=1") != std::string::npos);
    REQUIRE(text.find("ADD") != std::string::npos);
    REQUIRE(text.find("RETURN") != std::string::npos);
}

// asyncio runs on every event loop backend lython was built with (rvm/loop.h): libuv and the
// portable one (std::chrono, used without libuv: WebAssembly)
// (in parts: a Catch2 section and a ctest each, rvm.RVM_asyncio_loop_backends.<section>)
TEST_CASE("RVM_asyncio_loop_backends", "[parts]") {
    std::vector<std::string> backends = rvm::loop_backends();
    REQUIRE(std::find(backends.begin(), backends.end(), "portable") != backends.end());
#if WITH_LIBUV
    REQUIRE(backends.front() == "libuv");
#endif

    // the asyncio programs (the streams need the sockets of libuv: the portable backend raises
    // NotImplementedError, the branch below pins it), and the tasks awaiting channels and threads
    // (the inbox of the loop)
    for (const char* name:
         {"asyncio_module", "asyncio_wait_timeout", "asyncio_channels", "threads_asyncio",
          "asyncio_streams"}) {
        SECTION(name) {
            require_section(name);
            std::filesystem::path program =
                std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm" / name;
            program.replace_extension(".py");
            std::filesystem::path expected = program;
            expected.replace_extension(".out");

            for (std::string const& backend: backends) {
                INFO(name << " " << backend);
                outlog().disable_all();
                std::stringstream out, err;
                rvm::VM           vm;
                vm.out                = &out;
                vm.err                = &err;
                vm.loop_backend       = backend;
                rvm::RunResult result = vm.run_source(read(program.string()), program.string());
                INFO(result.error);
                if (name == std::string_view("asyncio_streams") && backend == "portable") {
                    // the streams program needs the sockets of libuv
                    REQUIRE(!result.ok);
                    REQUIRE(result.error.find(
                                "NotImplementedError: the event loop backend 'portable' has no I/O") !=
                            std::string::npos);
                    REQUIRE(out.str().empty());
                } else {
                    REQUIRE(result.ok);
                    REQUIRE(out.str() == read(expected.string()));
                }

                std::stringstream loop_name;
                vm.out = &loop_name;
                REQUIRE(vm.run_source("import _loop\nprint(_loop.backend)\n").ok);
                REQUIRE(loop_name.str() == backend + "\n");
            }
        }
    }

    SECTION("errors") {
        require_section("errors");
        // the sockets need libuv: the portable backend has no I/O
        {
            std::stringstream out;
            rvm::VM           vm;
            vm.out          = &out;
            vm.loop_backend = "portable";
            rvm::RunResult result =
                vm.run_source("import asyncio\n"
                              "async def main():\n"
                              "    try:\n"
                              "        await asyncio.open_connection('127.0.0.1', 1)\n"
                              "    except NotImplementedError as e:\n"
                              "        print(e)\n"
                              "asyncio.run(main())\n");
            INFO(result.error);
            REQUIRE(result.ok);
            REQUIRE(out.str() ==
                    "the event loop backend 'portable' has no I/O (sockets need libuv)\n");
        }

        // an unknown backend
        {
            rvm::VM vm;
            vm.loop_backend       = "nope";
            rvm::RunResult result = vm.run_source("import asyncio\n");
            REQUIRE(!result.ok);
            REQUIRE(result.error.find("ImportError: no event loop backend 'nope' (available: ") !=
                    std::string::npos);
        }
    }
    require_a_section_ran();
}

// the "host" backend (rvm/loop.h): the host of a VM does its waits (the JSPI bundle of wasm
// suspends the VM on a setTimeout), here a host that sleeps and counts: asyncio's timers,
// time.sleep and the yields of print go through it. The time a wait took is measured on the
// monotonic clock around the sleep (the waits asked for are shorter than the timers: the time
// between the start of a timer and the wait is not waited for)
namespace {
using Monotonic = std::chrono::steady_clock;

double seconds_since(Monotonic::time_point start) {
    return std::chrono::duration<double>(Monotonic::now() - start).count();
}

// thread safe: one host can be given to the VMs of several threads
struct CountingHost: rvm::LoopHost {
    std::atomic<int>    waits{0};
    std::atomic<double> asked{0};   // the seconds asked for
    std::atomic<double> waited{0};  // the seconds the waits took
    void                wait(rvm::VM&, double seconds) override {
        waits += 1;
        add(asked, seconds);
        auto start = Monotonic::now();
        std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
        add(waited, seconds_since(start));
    }

    static void add(std::atomic<double>& total, double value) {
        double old = total.load();
        while (!total.compare_exchange_weak(old, old + value)) {
        }
    }

    void reset() {
        waits  = 0;
        asked  = 0;
        waited = 0;
    }
};

// a host that does not sleep: it waits until the loop posts an id to it (a wakeup, or a post of
// another thread), then it posts the id back so the loop can end its wait
struct PostingHost: rvm::LoopHost {
    std::shared_ptr<rvm::LoopInbox> inbox;
    int64_t                         id = 1;
    std::atomic<int>                waits{0};
    bool                            failed = false;
    int64_t                         first = 0;  // the id that ended the first wait

    bool busy() override { return true; }

    void wait(rvm::VM& vm, double) override {
        waits += 1;
        std::unique_lock<std::mutex> lock(inbox->mutex);
        inbox->cond.wait(lock, [&]() { return !inbox->posted.empty(); });
        int64_t posted = inbox->posted.front();
        inbox->posted.erase(inbox->posted.begin());
        if (first == 0) {
            first = posted;
        }
        lock.unlock();
        // the post the loop just took: the loop must not wait for anything else (a REQUIRE in
        // another thread would abort the test binary: the failure is reported by the test)
        if (!inbox->post(id)) {
            failed = true;
        }
    }
};
}  // namespace

TEST_CASE("RVM_loop_host_backend") {
    outlog().disable_all();
    std::vector<std::string> backends = rvm::loop_backends();
    REQUIRE(std::find(backends.begin(), backends.end(), "host") == backends.end());

    CountingHost host;
    {
        // listed for a VM that has a host only
        rvm::VM vm;
        REQUIRE(rvm::make_loop_backend("host", &vm) == nullptr);
        backends = rvm::loop_backends(&vm);
        REQUIRE(std::find(backends.begin(), backends.end(), "host") == backends.end());
        vm.loop_host.host = &host;
        REQUIRE(rvm::loop_backends(&vm).back() == "host");
        REQUIRE(rvm::make_loop_backend("host", &vm) != nullptr);
        REQUIRE(rvm::make_loop_backend("host") == nullptr);
    }

    for (const char* name: {"asyncio_module", "asyncio_wait_timeout"}) {
        std::filesystem::path program = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm" / name;
        program.replace_extension(".py");
        std::filesystem::path expected = program;
        expected.replace_extension(".out");
        INFO(name);
        std::stringstream out;
        rvm::VM           vm;
        vm.out            = &out;
        vm.loop_backend   = "host";
        vm.loop_host.host = &host;
        host.reset();
        rvm::RunResult result = vm.run_source(read(program.string()), program.string());
        INFO(result.error);
        REQUIRE(result.ok);
        REQUIRE(out.str() == read(expected.string()));
        REQUIRE(host.waits > 0);
    }

    {
        // the sleeps of asyncio and time.sleep wait in the host: the program cannot end before
        // its deadlines (the gather ends 0.03 s after it started at the earliest, the time.sleep
        // 0.02 s after that), the host waited for all of time.sleep (it waits until its end) and
        // for most of the gather (the scheduling between the start of the timers and the wait
        // is not waited for: a loaded machine, ThreadSanitizer, take a few ms there)
        std::stringstream out;
        rvm::VM           vm;
        vm.out            = &out;
        vm.loop_backend   = "host";
        vm.loop_host.host = &host;
        host.reset();
        auto           start  = Monotonic::now();
        rvm::RunResult result = vm.run_source("import asyncio, time, _loop\n"
                                              "async def main():\n"
                                              "    await asyncio.gather(asyncio.sleep(0.02), asyncio.sleep(0.03))\n"
                                              "    time.sleep(0.02)\n"
                                              "    return _loop.backend\n"
                                              "print(asyncio.run(main()))\n");
        double         elapsed = seconds_since(start);
        INFO(result.error);
        REQUIRE(result.ok);
        REQUIRE(out.str() == "host\n");
        INFO("elapsed " << elapsed << " waited " << host.waited << " asked " << host.asked);
        REQUIRE(elapsed >= 0.05);
        REQUIRE(host.waits >= 2);
        REQUIRE(host.waited >= 0.02);
        REQUIRE(host.waited <= elapsed);
        // the waits asked for end at the deadlines: never much longer than the sleeps
        REQUIRE(host.asked <= 0.05 + 1e-3);
    }

    {
        // a program that does not wait yields every `slice` (here 0: every 16 prints, the clock is
        // read every 16 calls)
        host.slice = 0;
        host.reset();
        std::stringstream out;
        rvm::VM           vm;
        vm.out                = &out;
        vm.loop_host.host     = &host;
        rvm::RunResult result = vm.run_source("for i in range(64):\n    print(i)\n");
        REQUIRE(result.ok);
        REQUIRE(host.waits == 4);
        host.slice = 0.1;

        // without a host: no yield
        host.reset();
        rvm::VM other;
        other.out = &out;
        REQUIRE(other.run_source("for i in range(64):\n    print(i)\n").ok);
        REQUIRE(host.waits == 0);
    }
}

// a wait of the host is ended by the host alone: a wakeup or a post from another thread does not
// end it (the post is seen at the next iteration of the loop), unlike the portable backend whose
// blocked iteration a wakeup interrupts (RVM_loop_backend_timers)
TEST_CASE("RVM_loop_host_wakeup") {
    outlog().disable_all();
    PostingHost host;
    host.slice = 0;  // the yields of the VM do not wait in the host either: one wait only

    rvm::VM           vm;
    vm.loop_backend   = "host";
    vm.loop_host.host = &host;
    rvm::RunResult result = vm.run_source("import _loop\nprint(_loop.backend)\n");
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(rvm::loop_backends(&vm).back() == "host");
    host.inbox = rvm::loop_of(vm).inbox();
    host.waits = 0;

    // a far timer, no post: the loop waits in the host (busy), which waits for a post. The VM's
    // own loop (loop_of) is used: its inbox is the one the host waits on, so a wakeup and a post
    // from another thread can both reach it
    rvm::LoopBackend* loop = &rvm::loop_of(vm);
    loop->timer_start(1, 30.0);

    std::thread waker([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        loop->wakeup();
    });
    std::atomic<bool> posted_ok{false};
    std::thread poster([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        // no REQUIRE off the main thread: the result is checked after the join
        posted_ok = host.inbox->post(7);
    });
    std::vector<int64_t> fired;
    loop->run_once(true, fired);
    waker.join();
    poster.join();

    REQUIRE(posted_ok);
    // the wakeup did not end the wait: the host was ended by the post of the other thread (id 7,
    // not by a wakeup), and the id the host posted back (1) was drained by this same iteration
    REQUIRE(host.waits == 1);
    REQUIRE(host.first == 7);
    REQUIRE(!host.failed);
    REQUIRE(fired == std::vector<int64_t>{1});
    REQUIRE(loop->pending() == 1);
    loop->timer_stop(1);
    REQUIRE(loop->pending() == 0);
}

// the host is the VM's (VM::loop_host): VMs on several threads yield and wait in their hosts at
// once (one host each, and one host shared by all), the state of the yields is their own; the
// VM of a threads.Thread has no host (its "host" backend is the default one)
TEST_CASE("RVM_loop_host_threads") {
    outlog().disable_all();
    // (the thread imports the program as __mp_main__: the guard)
    std::string const program = "import asyncio, time, _loop, threads\n"
                                "def backend():\n"
                                "    import _loop\n"
                                "    return _loop.backend\n"
                                "async def main():\n"
                                "    await asyncio.gather(asyncio.sleep(0.005), asyncio.sleep(0.01))\n"
                                "    return _loop.backend\n"
                                "if __name__ == '__main__':\n"
                                "    for i in range(200):\n"
                                "        print(i)\n"
                                "    time.sleep(0.005)\n"
                                "    print(asyncio.run(main()))\n"
                                "    t = threads.spawn(backend)\n"
                                "    print(t.join() != 'host')\n";
    std::string expected;
    for (int i = 0; i < 200; i++) {
        expected += std::to_string(i) + "\n";
    }
    expected += "host\nTrue\n";

    constexpr int            n = 4;
    CountingHost             shared;
    CountingHost             own[n];
    std::vector<std::string> outputs(n * 2), errors(n * 2);
    std::vector<int>         ok(n * 2, 0);
    shared.slice = 0;
    for (CountingHost& host: own) {
        host.slice = 0;
    }

    std::vector<std::thread> workers;
    for (int i = 0; i < n * 2; i++) {
        workers.emplace_back([&, i]() {
            std::stringstream out;
            rvm::VM           vm;
            vm.out                = &out;
            vm.loop_backend       = "host";
            vm.loop_host.host     = i < n ? &own[i] : &shared;
            rvm::RunResult result = vm.run_source(program, "<host" + std::to_string(i) + ">");
            ok[i]                 = result.ok;
            errors[i]             = result.error;
            outputs[i]            = out.str();
        });
    }
    for (std::thread& worker: workers) {
        worker.join();
    }

    for (int i = 0; i < n * 2; i++) {
        INFO(i << " " << errors[i]);
        REQUIRE(ok[i]);
        REQUIRE(outputs[i] == expected);
    }
    // each VM yields every 16 prints (slice 0) and waits for its sleeps
    for (CountingHost& host: own) {
        REQUIRE(host.waits >= 200 / 16 + 2);
        REQUIRE(host.waited >= 0.005);
    }
    REQUIRE(shared.waits >= n * (200 / 16 + 2));
}

// the backends themselves: the timers fire in deadline order (then start order), a stopped
// timer does not fire, a blocked iteration waits for the first deadline or a wakeup from
// another thread
TEST_CASE("RVM_loop_backend_timers") {
    for (std::string const& backend: rvm::loop_backends()) {
        INFO(backend);
        std::unique_ptr<rvm::LoopBackend> loop = rvm::make_loop_backend(backend);
        REQUIRE(loop != nullptr);
        REQUIRE(std::string(loop->name()) == backend);

        // timer 1 is started first: 0.04 s after the others, a slow start (ThreadSanitizer, a
        // loaded machine) keeps the order
        double start = loop->time();
        loop->timer_start(1, 0.05);
        loop->timer_start(2, 0.01);
        loop->timer_start(3, 0.01);
        loop->timer_start(4, 0.02);
        loop->timer_stop(4);
        REQUIRE(loop->pending() == 3);

        std::vector<int64_t> fired;
        loop->run_once(false, fired);  // nothing is due yet
        REQUIRE(fired.empty());
        while (loop->pending() > 0) {
            loop->run_once(true, fired);
        }
        REQUIRE(fired == std::vector<int64_t>{2, 3, 1});
        // a timer never fires before its deadline (libuv counts whole milliseconds from a
        // cached loop time: the backend rounds the timeout up from it)
        REQUIRE(loop->time() - start >= 0.05 - 1e-6);

        // nothing pending: a non blocking iteration returns at once
        fired.clear();
        loop->run_once(false, fired);
        REQUIRE(fired.empty());

        // a wakeup interrupts the wait for a far timer
        loop->timer_start(5, 30.0);
        double      before = loop->time();
        std::thread waker([&]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            loop->wakeup();
        });
        loop->run_once(true, fired);
        waker.join();
        REQUIRE(fired.empty());
        REQUIRE(loop->time() - before < 10.0);
        REQUIRE(loop->pending() == 1);
        loop->timer_stop(5);
        REQUIRE(loop->pending() == 0);
    }
}

// the inbox of a loop (LoopInbox): the ids posted from any thread are returned by run_once (after
// the fired timers) in posting order; a post wakes up a blocked iteration (with or without
// timers); a post to a destroyed loop is dropped
TEST_CASE("RVM_loop_backend_inbox") {
    for (std::string const& backend: rvm::loop_backends()) {
        INFO(backend);
        std::unique_ptr<rvm::LoopBackend> loop  = rvm::make_loop_backend(backend);
        std::shared_ptr<rvm::LoopInbox>   inbox = loop->inbox();

        // posted from the loop's thread: returned by the next iteration, even a blocking one
        std::vector<int64_t> fired;
        REQUIRE(inbox->post(7));
        REQUIRE(inbox->post(3));
        loop->run_once(true, fired);
        REQUIRE(fired == std::vector<int64_t>{7, 3});

        // a blocked iteration without timers waits for a post from another thread
        fired.clear();
        double      before = loop->time();
        std::thread poster([&]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            inbox->post(42);
        });
        loop->run_once(true, fired);
        poster.join();
        REQUIRE(fired == std::vector<int64_t>{42});
        REQUIRE(loop->time() - before >= 0.01);

        // with a far timer, and many posting threads
        loop->timer_start(5, 30.0);
        std::vector<std::thread> posters;
        for (int64_t i = 0; i < 8; i++) {
            posters.emplace_back([&inbox, i]() {
                for (int64_t j = 0; j < 100; j++) {
                    inbox->post(i * 1000 + j);
                }
            });
        }
        fired.clear();
        while (fired.size() < 800) {
            loop->run_once(true, fired);
        }
        for (std::thread& t: posters) {
            t.join();
        }
        REQUIRE(fired.size() == 800);
        // each thread's posts in its order
        std::vector<int64_t> next(8, 0);
        for (int64_t id: fired) {
            REQUIRE(id % 1000 == next[std::size_t(id / 1000)]++);
        }
        REQUIRE(loop->pending() == 1);

        // the inbox outlives the loop: its posts are dropped
        loop.reset();
        REQUIRE(!inbox->post(1));
        REQUIRE(inbox->posted.empty());
    }
}

// VM::strict_sema (`lython rvm --strict`): the diagnostics of sema stop the program before it
// runs; the code given to exec / eval is not checked (sema does not know its namespace)
TEST_CASE("RVM_strict_sema") {
    outlog().disable_all();
    std::string code = "print('ran')\n"
                       "try:\n"
                       "    undefined_name\n"
                       "except NameError:\n"
                       "    print('caught')\n";
    {
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        rvm::RunResult r = vm.run_source(code, "strict.py");
        REQUIRE(r.ok);
        REQUIRE(out.str() == "ran\ncaught\n");
    }
    {
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source(code, "strict.py");
        REQUIRE(!r.ok);
        REQUIRE(out.str().empty());
        INFO(r.error);
        REQUIRE(r.error.find("strict.py:3: NameError: name 'undefined_name' is not defined") != std::string::npos);
        REQUIRE(r.error.find("1 error(s) (--strict)") != std::string::npos);
    }
    {
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source("try:\n    eval('undefined_name')\nexcept NameError:\n    print('caught')\n",
                                         "strict.py");
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "caught\n");
    }
}

// VM::strict_sema and the imports: a module the VM cannot import (none of its loaders, none of
// the directories of sys.path -- VM::search_path -- the native modules, the frozen ones and the
// library has it) is a ModuleNotFoundError even though its content stays unknown; the modules it
// can import are silent
TEST_CASE("RVM_strict_sema_imports") {
    outlog().disable_all();
    std::string const missing = "try:\n"
                                "    import no_such_module_xyz\n"
                                "except ModuleNotFoundError:\n"
                                "    print('caught')\n";
    std::string const provided = "import math, json, collections, os.path\n"
                                 "from collections import OrderedDict\n"
                                 "print('ok')\n";

    {
        // without --strict the diagnostic is a runtime error the program catches
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        rvm::RunResult r = vm.run_source(missing, "strict.py");
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "caught\n");
    }
    {
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source(missing, "strict.py");
        REQUIRE(!r.ok);
        REQUIRE(out.str().empty());
        INFO(r.error);
        REQUIRE(r.error.find("strict.py:2: ModuleNotFoundError: No module named 'no_such_module_xyz'") !=
                std::string::npos);
        REQUIRE(r.error.find("1 error(s) (--strict)") != std::string::npos);
    }
    {
        // `from m import thing`: the module is reported once, the name it binds is not reported
        // again (its type is unknown)
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source("from no_such_module_xyz import thing\nthing()\n", "strict.py");
        REQUIRE(!r.ok);
        INFO(r.error);
        REQUIRE(r.error.find("1 error(s) (--strict)") != std::string::npos);
    }
    {
        // the modules the VM provides: native, library, dotted names
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source(provided, "strict.py");
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "ok\n");
    }
    {
        // a module of the program: the loaders of the VM (here a memory file system) find it
        auto fs = std::make_shared<rvm::MemoryFileSystem>();
        fs->add("/lib/strict_mod.py", "x = 1\n");
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        vm.loaders.push_back(rvm::memory_loader(fs));
        vm.path.push_back("/lib");  // the directory of the program, on sys.path
        rvm::RunResult r = vm.run_source("import strict_mod\nprint(strict_mod.x)\n", "strict.py");
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "1\n");
    }
    {
        // the current directory is on sys.path ("." the importer appends): a module there is
        // found. The script is in ANOTHER directory, so the only way to find it is "."
        std::filesystem::path const base = std::filesystem::temp_directory_path() / "rvm_strict_cwd";
        std::filesystem::path const here = base / "here";
        std::filesystem::path const other = base / "other";
        std::filesystem::remove_all(base);
        std::filesystem::create_directories(here);
        std::filesystem::create_directories(other);
        {
            std::ofstream file(here.string() + "/cwdmod.py");
            file << "x = 4\n";
        }
        std::filesystem::path const script = other.string() + "/strict.py";
        std::filesystem::current_path(here);
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source("import cwdmod\nprint(cwdmod.x)\n", script.string());
        std::filesystem::current_path(std::filesystem::temp_directory_path());
        std::filesystem::remove_all(base);
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "4\n");
    }
    {
        // a namespace package (PEP 420): `import nspkg` is the bare directory without
        // __init__.py, found by the loader's namespace_portions only
        auto fs = std::make_shared<rvm::MemoryFileSystem>();
        fs->add("/lib/nspkg/m.py", "x = 2\n");
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        vm.loaders.push_back(rvm::memory_loader(fs));
        vm.path.push_back("/lib");  // the directory of the program, on sys.path
        rvm::RunResult bare = vm.run_source("import nspkg\nprint(nspkg.__path__)\n", "strict.py");
        INFO(bare.error);
        REQUIRE(bare.ok);
        REQUIRE(out.str() == "['/lib/nspkg']\n");
    }
    {
        // a loader the VM was not granted (no FileRead: the disk loaders never run, VM::import
        // raises ModuleNotFoundError): a module that IS on the disk is reported by --strict too,
        // and the same VM with FileRead is silent
        std::filesystem::path const base = std::filesystem::temp_directory_path() / "rvm_strict_caps";
        std::filesystem::remove_all(base);
        std::filesystem::create_directories(base);
        {
            std::ofstream file(base.string() + "/capsmod.py");
            file << "x = 5\n";
        }
        std::string const probe = "import capsmod\nprint(capsmod.x)\n";
        {
            rvm::VM vm{rvm::Capabilities{rvm::Capability::Output}};  // no FileRead
            std::stringstream out;
            vm.out           = &out;
            vm.strict_sema   = true;
            vm.loaders.push_back(std::make_shared<rvm::PathLoader>(std::make_shared<rvm::DiskFileSystem>()));
            vm.path.push_back(base.string());
            rvm::RunResult strict = vm.run_source(probe, "strict.py");
            REQUIRE(!strict.ok);
            INFO(strict.error);
            REQUIRE(strict.error.find("No module named 'capsmod'") != std::string::npos);
            REQUIRE(strict.error.find("1 error(s) (--strict)") != std::string::npos);
        }
        {
            rvm::VM vm{rvm::Capabilities{rvm::Capability::Output, rvm::Capability::FileRead}};
            std::stringstream out;
            vm.out           = &out;
            vm.strict_sema   = true;
            vm.loaders.push_back(std::make_shared<rvm::PathLoader>(std::make_shared<rvm::DiskFileSystem>()));
            vm.path.push_back(base.string());
            rvm::RunResult r = vm.run_source(probe, "strict.py");
            INFO(r.error);
            REQUIRE(r.ok);
            REQUIRE(out.str() == "5\n");
        }
        std::filesystem::remove_all(base);
    }
    {
        // a module already in sys.modules: `import __main__` (the module the VM runs is in the
        // table before its code runs, python does the same) and a module of a first run imported
        // again by a second one
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source("import __main__\nprint('ok')\n", "strict.py");
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "ok\n");
        rvm::RunResult again = vm.run_source("import __main__\nprint('again ok')\n", "strict.py");
        INFO(again.error);
        REQUIRE(again.ok);
        REQUIRE(out.str() == "ok\nagain ok\n");
    }
    {
        // the directories of LYTHONPATH are on sys.path (prepare_sys): a module there is found
        std::string const dir = (std::filesystem::temp_directory_path() / "rvm_strict_sema_path").string();
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        {
            std::ofstream file(dir + "/lpmod.py");
            file << "x = 3\n";
        }
        lython::os::setenv("LYTHONPATH", dir);
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source("import lpmod\nprint(lpmod.x)\n", "strict.py");
        lython::os::unsetenv("LYTHONPATH");
        std::filesystem::remove_all(dir);
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "3\n");
    }
    {
        // the live sys.path: the program appends a directory and imports a module of it, and
        // THAT module imports one of the appended directory. The first import is compiled before
        // the append runs, the second one after: its sema reads the sys.path the program filled
        std::filesystem::path const base = std::filesystem::temp_directory_path() / "rvm_strict_live_path";
        std::filesystem::path const prog = base / "prog";
        std::filesystem::path const extra = base / "extra";
        std::filesystem::remove_all(base);
        std::filesystem::create_directories(prog);
        std::filesystem::create_directories(extra);
        {
            std::ofstream file(prog.string() + "/amod.py");
            file << "import bmod\ny = bmod.x\n";
        }
        {
            std::ofstream file(extra.string() + "/bmod.py");
            file << "x = 9\n";
        }
        std::string const main = "import sys\n"
                                 "sys.path.append(\"" + extra.generic_string() + "\")\n"
                                 "import amod\n"
                                 "print('live ok', amod.y)\n";
        // the path is inside a python string literal: a native windows path ("C:\\Users\\...")
        // would be a lexer error (\U escape), so the source carries the generic form
        REQUIRE(main.find('\\') == std::string::npos);
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source(main, prog.string() + "/main.py");
        std::filesystem::remove_all(base);
        INFO(r.error);
        REQUIRE(r.ok);
        REQUIRE(out.str() == "live ok 9\n");
    }
    {
        // a module of the comptime module is judged after the folding: the post-fold sema answers
        // the imports the same way
        rvm::VM           vm;
        std::stringstream out;
        vm.out           = &out;
        vm.strict_sema   = true;
        rvm::RunResult r = vm.run_source("import comptime as ct\nimport no_such_module_xyz\n", "strict.py");
        REQUIRE(!r.ok);
        INFO(r.error);
        REQUIRE(r.error.find("No module named 'no_such_module_xyz'") != std::string::npos);
        REQUIRE(r.error.find("1 error(s) (--strict)") != std::string::npos);
    }
}