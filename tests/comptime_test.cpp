#include <catch2/catch_all.hpp>

#include "comptime/constant.h"
#include "comptime/fold.h"
#include "comptime/purity.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "parser/parser.h"
#include "rvm/compiler.h"
#include "rvm/vm.h"
#include "sema/sema.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

#include <memory>
#include <string>

using namespace lython;

namespace {

std::unique_ptr<Module> parse(std::string const& code) {
    StringBuffer reader(String(code.c_str()));
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());
    return std::unique_ptr<Module>(mod);
}

std::string strip(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) {
        text.pop_back();
    }
    return text;
}

// the module after the folding, printed
std::string folded(std::string const& code, comptime::FoldStats* stats = nullptr) {
    outlog().disable_all();
    std::unique_ptr<Module> mod    = parse(code);
    comptime::FoldStats     result = comptime::fold_module(mod.get());
    if (stats != nullptr) {
        *stats = result;
    }
    String text = str(mod.get());
    return strip(std::string(text.c_str()));
}

// the value of a python expression computed by `vm`
rvm::TValue eval(rvm::VM& vm, std::string const& expr) {
    rvm::CompileOptions  options;
    rvm::SyntaxErrorInfo error;
    options.mode      = rvm::CompileMode::Eval;
    options.fold      = false;
    rvm::Proto* proto = rvm::compile_code(vm, expr, options, error);
    REQUIRE(proto != nullptr);
    rvm::Module* module = vm.new_module("__eval__");
    rvm::RunResult r    = vm.run_module(proto, module);
    INFO(r.error);
    REQUIRE(r.ok);
    return r.value;
}

std::string repr(rvm::VM& vm, rvm::TValue v) { return vm.repr(v); }

// value -> AST -> value: the same value (same repr, same type)
void round_trip(rvm::VM& vm, std::string const& expr) {
    INFO(expr);
    Module      owner;
    rvm::TValue value = eval(vm, expr);
    ExprNode*   node  = comptime::to_ast(vm, value, &owner);
    REQUIRE(node != nullptr);
    REQUIRE(comptime::is_constant(node));
    rvm::TValue back;
    REQUIRE(comptime::to_value(vm, node, back));
    REQUIRE(repr(vm, back) == repr(vm, value));
    REQUIRE(vm.type_name(back) == vm.type_name(value));
}

}  // namespace

TEST_CASE("COMPTIME_value_to_ast") {
    outlog().disable_all();
    rvm::VM vm(rvm::Capabilities::comptime());

    for (const char* expr: {"None",
                            "True",
                            "False",
                            "0",
                            "-7",
                            "2 ** 31",
                            "-2 ** 63",
                            "2 ** 64",
                            "-(10 ** 40)",
                            "1.5",
                            "-0.0",
                            "1e300 * 10",
                            "-1e300 * 10",
                            "2j",
                            "1 - 2j",
                            "complex(-0.0, 1)",
                            "'text'",
                            "'é\\u2603\\U0001F600'",
                            "''",
                            "b'\\x00\\xff'",
                            "...",
                            "()",
                            "(1,)",
                            "(1, 'a', (2.5, None), b'')",
                            "frozenset()",
                            "frozenset({1, 2, 3})",
                            "(frozenset({(1, 2)}),)"}) {
        round_trip(vm, expr);
    }

    // nan: not equal to itself, the same repr
    round_trip(vm, "float('nan')");

    // no constant form: mutable values, user values, the instances of subclasses
    Module owner;
    for (const char* expr: {"[]",
                            "{}",
                            "{1}",
                            "([],)",
                            "bytearray(b'a')",
                            "len",
                            "int",
                            "range(3)",
                            "type('S', (str,), {})('x')",
                            "type('I', (int,), {})(1)"}) {
        INFO(expr);
        REQUIRE(comptime::to_ast(vm, eval(vm, expr), &owner) == nullptr);
    }

    // the limits of the constants in the tree
    comptime::ConstantLimits limits;
    REQUIRE(comptime::to_ast(vm, eval(vm, "'a' * 4096"), &owner, limits) != nullptr);
    REQUIRE(comptime::to_ast(vm, eval(vm, "'a' * 4097"), &owner, limits) == nullptr);
    REQUIRE(comptime::to_ast(vm, eval(vm, "b'a' * 4097"), &owner, limits) == nullptr);
    REQUIRE(comptime::to_ast(vm, eval(vm, "2 ** 4095"), &owner, limits) != nullptr);
    REQUIRE(comptime::to_ast(vm, eval(vm, "2 ** 4096"), &owner, limits) == nullptr);
    REQUIRE(comptime::to_ast(vm, eval(vm, "tuple(range(256))"), &owner, limits) != nullptr);
    REQUIRE(comptime::to_ast(vm, eval(vm, "tuple(range(257))"), &owner, limits) == nullptr);
    REQUIRE(comptime::to_ast(vm, eval(vm, "((1,) * 200, (2,) * 100)"), &owner, limits) == nullptr);

    // a shadowed frozenset: no constant form
    REQUIRE(comptime::to_ast(vm, eval(vm, "frozenset({1})"), &owner, limits, false) == nullptr);
}

TEST_CASE("COMPTIME_ast_to_value") {
    rvm::VM vm(rvm::Capabilities::comptime());

    std::unique_ptr<Module> mod = parse("a = 1\n"
                                        "a = 'x'\n"
                                        "a = (1, 2.5, (None, b'z'))\n"
                                        "a = 123456789012345678901234567890\n"
                                        "a = 18446744073709551615\n"
                                        "a = 3j\n"
                                        "a = ...\n"
                                        "a = frozenset((1, 2))\n"
                                        "a = [1]\n"
                                        "a = (1, b)\n"
                                        "a = -1\n");
    std::vector<std::string> expected = {"1",
                                         "'x'",
                                         "(1, 2.5, (None, b'z'))",
                                         "123456789012345678901234567890",
                                         "18446744073709551615",
                                         "3j",
                                         "Ellipsis",
                                         "frozenset({1, 2})",
                                         "",
                                         "",
                                         ""};
    REQUIRE(mod->body.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); i++) {
        ExprNode* value = cast<Assign>(mod->body[i])->value;
        INFO(i);
        rvm::TValue v;
        bool        ok = comptime::to_value(vm, value, v);
        REQUIRE(ok == !expected[i].empty());
        REQUIRE(comptime::is_constant(value) == ok);
        if (ok) {
            REQUIRE(repr(vm, v) == expected[i]);
        }
    }
}

TEST_CASE("COMPTIME_constant_properties") {
    std::unique_ptr<Module> mod = parse("a = None\na = 0\na = 1.5\na = ''\na = 'x'\na = ()\na = (0,)\n"
                                        "a = b''\na = 0j\na = 10 ** 30\na = 123456789012345678901234567890\n");
    std::vector<int>  truth    = {0, 0, 1, 0, 1, 0, 1, 0, 0, -1, 1};
    std::vector<bool> identity = {true, true, true, true, true, false, false, false, false, false, false};
    for (std::size_t i = 0; i < truth.size(); i++) {
        INFO(i);
        ExprNode* value = cast<Assign>(mod->body[i])->value;
        REQUIRE(comptime::truthiness(value) == truth[i]);
        REQUIRE(comptime::is_identity_free(value) == identity[i]);
    }
}

TEST_CASE("COMPTIME_module_names") {
    comptime::ModuleNames names;
    std::unique_ptr<Module> mod = parse("import os.path\n"
                                        "from typing import Final\n"
                                        "X: Final = 1\n"
                                        "Y = 2\n"
                                        "Y += 1\n"
                                        "def f(len, *args, key=1, **kw):\n"
                                        "    global Z\n"
                                        "    for i in range(3): pass\n"
                                        "    return [j for j in args]\n"
                                        "class C: pass\n"
                                        "C.attr = 1\n"
                                        "try: pass\n"
                                        "except Exception as err: pass\n"
                                        "match 1:\n"
                                        "    case [a, *rest]: pass\n"
                                        "    case {'k': v, **others}: pass\n"
                                        "(w := 3)\n");
    names.analyse(mod.get());
    REQUIRE(!names.dynamic);
    REQUIRE(names.count("os") == 1);
    REQUIRE(names.count("Final") == 1);
    REQUIRE(names.bound_once("X"));
    REQUIRE(names.count("Y") == 2);
    REQUIRE(names.count("len") == 1);
    REQUIRE(!names.is_builtin("len"));
    REQUIRE(names.is_builtin("max"));
    REQUIRE(names.count("Z") == 2);
    REQUIRE(names.count("i") == 1);
    REQUIRE(names.count("j") == 1);
    REQUIRE(names.count("args") == 1);
    REQUIRE(names.count("kw") == 1);
    REQUIRE(names.count("key") == 1);
    REQUIRE(names.bound_once("f"));
    REQUIRE(names.count("C") == 1);
    REQUIRE(!names.bound_once("C"));  // its attributes are set
    REQUIRE(names.count("err") == 1);
    REQUIRE(names.count("a") == 1);
    REQUIRE(names.count("rest") == 1);
    REQUIRE(names.count("v") == 1);
    REQUIRE(names.count("others") == 1);
    REQUIRE(names.count("w") == 1);

    // the modules that change their globals or the builtins dynamically
    for (const char* code: {"globals()['x'] = 1\n",
                            "exec('x = 1')\n",
                            "import builtins\n",
                            "from builtins import len\n",
                            "from os import *\n",
                            "__builtins__.len = None\n"}) {
        INFO(code);
        comptime::ModuleNames dynamic;
        dynamic.analyse(parse(code).get());
        REQUIRE(dynamic.dynamic);
        REQUIRE(!dynamic.is_builtin("len"));
    }
}

TEST_CASE("COMPTIME_function_purity") {
    struct Case {
        const char* code;
        bool        pure;
    };
    std::vector<Case> cases = {
        {"def f(x):\n    return x * x\n", true},
        {"def f(x, y=2, *args, k=(1, 'a'), **kw):\n    return x + y\n", true},
        {"def f(n):\n    r = 1\n    for i in range(2, n + 1):\n        r *= i\n    return r\n", true},
        {"def f(n):\n    while n > 1:\n        n = n // 2 if n % 2 == 0 else 3 * n + 1\n    return n\n", true},
        {"def f(s):\n    out = []\n    for c in s:\n        out.append(c.upper())\n    return ''.join(out)\n", true},
        {"def f(s):\n    d = {}\n    d[s] = len(s)\n    return tuple(sorted(d.items()))\n", true},
        {"def f(x: int) -> int:\n    y: int = x\n    return f(y - 1) if y > 0 else 0\n", true},
        {"def f(x):\n    if x < 0:\n        raise ValueError('negative')\n    assert x != 3\n    return [v for v in range(x)]\n",
         true},
        // effects, or what the folding does not evaluate
        {"def f(x):\n    print(x)\n", false},
        {"def f(x):\n    return g(x)\n", false},
        {"def f(x):\n    global y\n    y = x\n", false},
        {"def f(x):\n    x.attr = 1\n", false},
        {"def f(x):\n    return x.__class__\n", false},
        {"def f(x, items=[]):\n    items.append(x)\n    return len(items)\n", false},
        {"def f(x):\n    try:\n        return 1 // x\n    except ZeroDivisionError:\n        return 0\n", false},
        {"def f(x):\n    yield x\n", false},
        {"async def f(x):\n    return x\n", false},
        {"def f(x):\n    return lambda: x\n", false},
        {"def f(x):\n    def g():\n        return x\n    return g()\n", false},
        {"def f(x):\n    import math\n    return math.sqrt(x)\n", false},
        {"def f(x):\n    del x\n", false},
        {"@decorator\ndef f(x):\n    return x\n", false},
        {"def f(x):\n    with x:\n        return 1\n", false},
        {"def f(x):\n    return open(x)\n", false},
        {"def f(x):\n    return id(x)\n", false},
        {"def f(x):\n    return x\nf = None\n", false},
        {"def f(x):\n    return x\nf.__defaults__ = (1,)\n", false},
    };
    for (Case const& c: cases) {
        INFO(c.code);
        std::unique_ptr<Module> mod = parse(c.code);
        comptime::ModuleNames   names;
        names.analyse(mod.get());
        FunctionDef* def = nullptr;
        for (StmtNode* stmt: mod->body) {
            if (cast<FunctionDef>(stmt) != nullptr) {
                def = cast<FunctionDef>(stmt);
            }
        }
        REQUIRE(def != nullptr);
        std::string reason =
            comptime::FunctionPurity::check(def, names, [&](comptime::NameId name) { return name == comptime::name_id("f"); });
        INFO(reason);
        REQUIRE(reason.empty() == c.pure);
    }
}

TEST_CASE("COMPTIME_vm_limits") {
    // the size limit and the step budget of a compile time VM
    rvm::VM vm(rvm::Capabilities::comptime());
    vm.max_object_size = 1 << 16;
    vm.warnings_raise  = true;

    auto raises = [&](std::string const& code, std::string const& error) {
        INFO(code);
        vm.step_limited = true;
        vm.step_budget  = 10000;
        rvm::RunResult r = vm.run_source(code);
        vm.step_limited = false;
        REQUIRE(!r.ok);
        REQUIRE(r.error.find(error) != std::string::npos);
    };
    raises("x = 'a' * (1 << 30)", "MemoryError");
    raises("x = b'a' * (1 << 30)", "MemoryError");
    raises("x = (1,) * (1 << 30)", "MemoryError");
    raises("x = 3 ** (1 << 30)", "MemoryError");
    raises("x = 1 << (1 << 30)", "MemoryError");
    raises("x = 'a'.ljust(1 << 30)", "MemoryError");
    raises("x = 'a'.zfill(1 << 30)", "MemoryError");
    raises("x = format(1, '1000000000')", "MemoryError");
    raises("x = '%1000000000d' % 1", "MemoryError");
    raises("x = bytes(1 << 30)", "MemoryError");
    raises("x = range(1 << 30)", "MemoryError");
    raises("x = 2\nfor i in range(100): x = x * x", "MemoryError");
    raises("while True: pass", "step budget");
    raises("def f(): return f()\nf()", "RecursionError");
    raises("x = bool(NotImplemented)", "DeprecationWarning");

    // below the limits
    vm.step_limited  = true;
    vm.step_budget   = 10000;
    rvm::RunResult r = vm.run_source("x = 'a' * 1000\nfor i in range(1000): pass\n");
    vm.step_limited  = false;
    REQUIRE(r.ok);

    // the natives are interrupted too: a native whose work is not bounded by the size of its
    // input (a find per occurrence of str.count, a shift per byte of int.from_bytes, the
    // conversions of a big int) would run to the end of its loop otherwise, the size limit does
    // not stop it. The charge comes off the same budget, so the run stops where the work is
    // (a few iterations of a quadratic native), not only at the next safe point
    vm.max_object_size = 1 << 20;
    raises("x = ('a' * (1 << 20)).count('a')", "step budget");
    raises("x = ('a' * (1 << 20)).replace('a', 'bb')", "step budget");
    raises("x = ('a' * (1 << 20)).split('a')", "step budget");
    raises("x = ','.join(['a'] * (1 << 20))", "step budget");
    raises("x = ('a' * (1 << 20)).translate({97: 98})", "step budget");
    raises("x = int('9' * (1 << 20))", "step budget");
    raises("x = int.from_bytes(b'a' * (1 << 20))", "step budget");
    // the decimal digits of a big int: str() and repr() convert it with BigInt::to_string
    raises("x = 1 << (8 * 200000)\nlen(str(x))", "step budget");
    raises("x = 1 << (8 * 200000)\nrepr(x)", "step budget");
    raises("x = 1 << (8 * 200000)\nformat(x, ',d')", "step budget");
    // the loop of to_bytes is quadratic in the length: the value must fit in it, and it is made
    // by a shift (not by from_bytes, whose own charge would spend the budget first)
    raises("x = 1 << (8 * (1 << 16) - 8)\nx.to_bytes(1 << 16, 'little')", "step budget");
    vm.max_object_size = 1 << 16;

    // the charge of a native is in proportion to the bytes it moves: one step per 256 bytes, so
    // a budget of `steps` buys about `steps` steps of native work, not `steps` of them per byte.
    // Measured: a 1 MiB from_bytes / to_bytes stops in a fraction of a second with 100000 steps
    // (with a charge scaled down by 64 it ran for 5 s / 13 s whatever the input size)
    auto budget_run = [&](std::string const& code) {
        vm.max_object_size = 1 << 21;
        vm.step_limited    = true;
        vm.step_budget     = 100000;
        rvm::RunResult r   = vm.run_source(code);
        vm.step_limited   = false;
        vm.max_object_size = 1 << 16;
        INFO(code);
        REQUIRE(!r.ok);
        REQUIRE(r.error.find("step budget") != std::string::npos);
    };
    budget_run("x = int.from_bytes(b'a' * (1 << 20))\n");
    budget_run("x = 1 << (8 * (1 << 20) - 8)\ny = x.to_bytes(1 << 20, 'little')\n");

    // a small input of the same natives still runs: the charge is one step per 256 bytes
    vm.step_limited = true;
    vm.step_budget  = 10000;
    rvm::RunResult small = vm.run_source("x = ('a' * 10000).count('a')\n"
                                         "y = int('9' * 1000)\n"
                                         "z = int.from_bytes(b'a' * 1000)\n"
                                         "w = str(10 ** 1000)\n"
                                         "print(x, y, z, w)\n");
    vm.step_limited = false;
    INFO(small.error);
    REQUIRE(small.ok);

    // the natives charge the same budget the interpreter counts, not an allowance of their own
    // that every safe point restores: a native called again and again spends it once
    vm.max_object_size = 1 << 20;
    vm.step_limited = true;
    vm.step_budget  = 100000;
    rvm::RunResult loop = vm.run_source("s = 'a' * 90000\n"
                                        "n = 0\n"
                                        "for i in range(30000):\n"
                                        "    n += s.count('a')\n"
                                        "print(n)\n");
    vm.step_limited = false;
    vm.max_object_size = 1 << 16;
    REQUIRE(!loop.ok);
    // the budget is a limit of the host (LimitError, rvm/limits.h): the run reports its message,
    // there is no python exception the guest could catch
    INFO(loop.error);
    REQUIRE(loop.reason == rvm::StopReason::Budget);
    REQUIRE(loop.error.find("step budget") != std::string::npos);
    REQUIRE(vm.limits_hit > 0);

    // every call of a native uses a step of the budget too, even the ones that charge nothing of
    // their own (a builtin whose work is bounded by the size of its inputs): 1000 calls of `abs`
    // spend 1000 steps, so a budget of 500 stops the loop
    rvm::VM cheap(rvm::Capabilities::comptime());
    cheap.step_limited = true;
    cheap.step_budget  = 500;
    rvm::RunResult many_calls = cheap.run_source("n = 0\nfor i in range(1000):\n    n += abs(-1)\n");
    REQUIRE(!many_calls.ok);
    REQUIRE(many_calls.error.find("step budget") != std::string::npos);
}

TEST_CASE("COMPTIME_fold") {
    struct Case {
        const char* code;
        const char* expected;
    };
    std::vector<Case> cases = {
        // literals, operators, pure builtins
        {"x = 1 + 2 * 3", "x = 7"},
        {"x = -5", "x = -5"},
        {"x = not 0", "x = True"},
        {"x = 2 ** 62", "x = 4611686018427387904"},
        // no big int constant (sema does not type them as int yet)
        {"x = 2 ** 100", "x = 2 ** 100"},
        {"x = 2 ** 100 // 2 ** 90", "x = 1024"},
        {"x = 1 / 4", "x = 0.25"},
        {"x = 'ab' * 2 + 'c'.upper()", "x = \"ababC\""},
        {"x = (1, 2) + (3,)", "x = 1, 2, 3"},
        {"x = len('hello') + abs(-3) + max(1, 5, 2) + min((4, 2))", "x = 15"},
        {"x = 'a,b'.split(',')[1]", "x = \"b\""},
        {"x = sorted('cba')", "x = sorted('cba')"},
        {"x = tuple(sorted('cba'))", "x = \"a\", \"b\", \"c\""},
        {"x = 3 in {1, 2, 3}", "x = True"},
        {"x = frozenset({2, 1})", "x = frozenset((1, 2))"},
        {"x = 1 + 2j", "x = (1+2j)"},
        {"x = b'ab' + b'c'", "x = b'abc'"},
        {"x = f'{1 + 1} and {\"x\"!r:>5}'", "x = \"2 and   'x'\""},
        {"x = int('ff', base=16)", "x = 255"},
        {"x = 1 < 2 < 3", "x = True"},
        {"x = 1e308 * 10", "x = 1e309"},
        {"x = isinstance(1, int)", "x = True"},
        // the evaluations that raise are left to the program
        {"x = 1 / 0", "x = 1 / 0"},
        {"x = (1 + 1) * (1 / 0)", "x = 2 * (1 / 0)"},
        {"x = int('z')", "x = int('z')"},
        // too large for the tree, or for the VM
        {"x = 'a' * 5000", "x = 'a' * 5000"},
        {"x = len('a' * 5000)", "x = 5000"},
        {"x = 'a' * 10 ** 12", "x = 'a' * 1000000000000"},
        {"x = 2 ** 100000000", "x = 2 ** 100000000"},
        // the mutable values are not folded, their parts are
        {"x = [1 + 1, 2]", "x = [2, 2]"},
        {"x = {'a': 1 + 1}", "x = {'a': 2}"},
        // a name rebound by the module is not the builtin
        {"len = print\nx = len('abc')", "len = print\nx = len('abc')"},
        {"def f(len):\n    return len\nx = len('abc')", "def f(len):\n    return len\n\n\nx = len('abc')"},
        // conditional expressions with a constant test
        {"x = a if 1 else b", "x = a"},
        {"x = a if () else b", "x = b"},
        {"x = 0 and f()", "x = 0"},
        {"x = 1 and f()", "x = f()"},
        {"x = '' or f() or g()", "x = f() or g()"},
        {"def h():\n    return (y := 1) if 0 else 2", "def h():\n    return (y := 1) if 0 else 2"},
        // the warnings are left to the program
        {"x = bool(NotImplemented)", "x = bool(NotImplemented)"},
        // the effects
        {"x = print(1)", "x = print(1)"},
        {"x = input()", "x = input()"},
        {"x = id(1)", "x = id(1)"},
    };
    for (Case const& c: cases) {
        INFO(c.code);
        CHECK(folded(c.code) == c.expected);
    }
}

TEST_CASE("COMPTIME_fold_names") {
    // Final constants: their uses after them
    REQUIRE(folded("from typing import Final\n"
                   "def before():\n"
                   "    return N\n"
                   "N: Final = 3\n"
                   "M: Final[int] = N * 2\n"
                   "def after():\n"
                   "    return N + M\n"
                   "x = N * M\n") ==
            "from typing import Final\n"
            "\n"
            "\n"
            "def before():\n"
            "    return N\n"
            "\n"
            "\n"
            "N: Final = 3\n"
            "M: Final[int] = 6\n"
            "\n"
            "\n"
            "def after():\n"
            "    return 9\n"
            "\n"
            "\n"
            "x = 18");

    // not a Final, rebound, a value with an identity of its own
    REQUIRE(folded("from typing import Final\n"
                   "A = 1\n"
                   "B: Final = 2\n"
                   "B = 3\n"
                   "T: Final = (1, 2)\n"
                   "x = A + B + len(T)\n") == "from typing import Final\n"
                                              "A = 1\n"
                                              "B: Final = 2\n"
                                              "B = 3\n"
                                              "T: Final = (1, 2)\n"
                                              "x = A + B + len(T)");

    // a module that changes its globals dynamically
    REQUIRE(folded("from typing import Final\n"
                   "N: Final = 3\n"
                   "globals()['N'] = 4\n"
                   "x = N + len('ab')\n") == "from typing import Final\n"
                                             "N: Final = 3\n"
                                             "globals()['N'] = 4\n"
                                             "x = N + len('ab')");
}

TEST_CASE("COMPTIME_fold_functions") {
    comptime::FoldStats stats;
    std::string         result = folded("from typing import Final\n"
                                        "K: Final = 10\n"
                                        "def sq(x):\n"
                                        "    return x * x\n"
                                        "def fact(n):\n"
                                        "    r = 1\n"
                                        "    for i in range(2, n + 1):\n"
                                        "        r *= i\n"
                                        "    return r\n"
                                        "def scaled(x):\n"
                                        "    return sq(x) * K\n"
                                        "def loop():\n"
                                        "    while True:\n"
                                        "        pass\n"
                                        "def deep(n):\n"
                                        "    return 0 if n == 0 else 1 + deep(n - 1)\n"
                                        "def shout(s):\n"
                                        "    print(s)\n"
                                        "    return s\n"
                                        "a = sq(4)\n"
                                        "b = fact(20)\n"
                                        "c = scaled(3)\n"
                                        "d = loop()\n"
                                        "e = deep(10)\n"
                                        "f = deep(100000)\n"
                                        "g = shout('x')\n"
                                        "h = sq('x')\n"
                                        "i = sq(y)\n",
                                        &stats);
    REQUIRE(stats.functions == 5);  // not shout
    REQUIRE(result.substr(result.find("a = ")) == "a = 16\n"
                                                  "b = 2432902008176640000\n"
                                                  "c = 90\n"
                                                  "d = loop()\n"
                                                  "e = 10\n"
                                                  "f = deep(100000)\n"
                                                  "g = shout('x')\n"
                                                  "h = sq('x')\n"
                                                  "i = sq(y)");

    // the calls before the definition are not folded
    REQUIRE(folded("x = sq(2)\n"
                   "def sq(x):\n"
                   "    return x * x\n") == "x = sq(2)\n"
                                           "\n"
                                           "\n"
                                           "def sq(x):\n"
                                           "    return x * x");

    // without the calls of the user functions
    std::unique_ptr<Module> mod = parse("def sq(x):\n    return x * x\na = sq(4)\n");
    comptime::FoldOptions   options;
    options.user_functions = false;
    comptime::fold_module(mod.get(), options);
    std::string text = strip(std::string(str(mod.get()).c_str()));
    REQUIRE(text.substr(text.find("a = ")) == "a = sq(4)");
}

TEST_CASE("COMPTIME_fold_budget") {
    // the steps of all the evaluations of a module are limited
    comptime::FoldOptions options;
    options.steps       = 1000;
    options.total_steps = 1500;
    std::unique_ptr<Module> mod = parse("def count(n):\n"
                                        "    i = 0\n"
                                        "    while i < n:\n"
                                        "        i += 1\n"
                                        "    return i\n"
                                        "a = count(900)\n"
                                        "b = count(900)\n"
                                        "c = count(10)\n");
    comptime::FoldStats     stats = comptime::fold_module(mod.get(), options);
    std::string             text  = strip(std::string(str(mod.get()).c_str()));
    REQUIRE(text.substr(text.find("a = ")) == "a = 900\nb = count(900)\nc = count(10)");
    REQUIRE(stats.vm);
}

TEST_CASE("COMPTIME_pipeline") {
    // compile_code folds (VM::fold_constants), the tracebacks keep their lines
    for (bool fold: {true, false}) {
        INFO(fold);
        rvm::VM           vm;
        std::stringstream out;
        vm.out            = &out;
        vm.fold_constants = fold;
        rvm::RunResult r  = vm.run_source("x = 2 * 3\n"
                                           "print(x, len('abc'))\n"
                                           "y = (1 + 1,\n"
                                           "     1 // 0)\n",
                                           "prog.py");
        REQUIRE(!r.ok);
        REQUIRE(out.str() == "6 3\n");
        REQUIRE(r.error.find("line 4") != std::string::npos);
        REQUIRE(r.error.find("ZeroDivisionError") != std::string::npos);
        REQUIRE((vm.stats.folded > 0) == fold);
    }

    // the code of exec / eval / compile() runs with globals given when it runs: its names are
    // not resolved at compile time
    rvm::VM           vm;
    std::stringstream out;
    vm.out           = &out;
    rvm::RunResult r = vm.run_source("exec('print(len(\"abc\"), 1 + 1)', {'len': lambda s: 42})\n"
                                     "print(eval('abs(-1)', {'abs': lambda x: 'mine'}))\n"
                                     "code = compile('print(max(1, 2))', '<s>', 'exec')\n"
                                     "exec(code, {'max': min})\n");
    INFO(r.error);
    REQUIRE(r.ok);
    REQUIRE(out.str() == "42 2\nmine\n1\n");
}

TEST_CASE("COMPTIME_factory_purity") {
    struct Case {
        const char* code;
        bool        factory;
    };
    std::vector<Case> cases = {
        {"def f(n):\n    def g(x):\n        return x + n\n    return g\n", true},
        {"def f(n):\n    return lambda x: x * n\n", true},
        {"def f(name, fields):\n    def init(self, *a):\n        for k, v in zip(fields, a):\n            setattr(self, k, v)\n"
         "    return type(name, (), {'__init__': init})\n",
         true},
        {"def f(cls):\n    cls.x = 1\n    cls.__repr__ = lambda self: 'c'\n    return cls\n", true},
        {"def f(n):\n    class C:\n        k = n\n        def m(self):\n            print(self)\n    return C\n", true},
        {"def f(n):\n    try:\n        return 1 // n\n    except ZeroDivisionError:\n        return 0\n", true},
        {"def f(f2):\n    def g(*a):\n        return f2(*a)\n    g.__name__ = f2.__name__\n    return g\n", true},
        // the code made would depend on more than the program text, or change after the call
        {"def f(n):\n    def g():\n        nonlocal n\n        n += 1\n        return n\n    return g\n", false},
        {"def f(n):\n    def g():\n        global k\n        k = n\n    return g\n", false},
        {"def f(n):\n    def g():\n        return id(n)\n    return g\n", false},
        {"def f(n):\n    def g():\n        return globals()\n    return g\n", false},
        {"def f(n):\n    return unknown(n)\n", false},
        {"def f(n):\n    print(n)\n", false},
        {"def f(n):\n    import math\n    return math\n", false},
        {"def f(n):\n    yield n\n", false},
        {"async def f(n):\n    return n\n", false},
        {"@deco\ndef f(n):\n    return n\n", false},
        {"def f(n, d=[]):\n    return n\n", false},
    };
    for (Case const& c: cases) {
        INFO(c.code);
        std::unique_ptr<Module> mod = parse(c.code);
        comptime::ModuleNames   names;
        names.analyse(mod.get());
        FunctionDef* def = nullptr;
        for (StmtNode* stmt: mod->body) {
            if (cast<FunctionDef>(stmt) != nullptr) {
                def = cast<FunctionDef>(stmt);
            }
        }
        REQUIRE(def != nullptr);
        std::string reason =
            comptime::FactoryPurity::check(def, names, [&](comptime::NameId name) { return name == comptime::name_id("f"); });
        INFO(reason);
        REQUIRE(reason.empty() == c.factory);
    }
}

TEST_CASE("COMPTIME_factories") {
    // a function made by a factory: its captured values substituted, its names assigned
    comptime::FoldStats stats;
    std::string         result = folded("def make_adder(n):\n"
                                        "    def add(x):\n"
                                        "        return x + n\n"
                                        "    return add\n"
                                        "add3 = make_adder(3)\n"
                                        "print(add3(4))\n",
                                        &stats);
    REQUIRE(stats.factories == 1);
    REQUIRE(stats.definitions == 1);
    REQUIRE(result.substr(result.find("def add3")) == "def add3(x):\n"
                                                      "    return x + 3\n"
                                                      "\n"
                                                      "\n"
                                                      "add3.__name__ = \"add\"\n"
                                                      "add3.__qualname__ = \"make_adder.<locals>.add\"\n"
                                                      "print(7)");

    // a class: its methods, its attributes; a mutable captured value is defined once, by name
    result = folded("def make(fields):\n"
                    "    class C:\n"
                    "        size = len(fields)\n"
                    "        def names(self):\n"
                    "            return fields\n"
                    "        @staticmethod\n"
                    "        def first():\n"
                    "            return fields[0]\n"
                    "    return C\n"
                    "Rec = make(['a', 'b'])\n");
    REQUIRE(result.substr(result.find("_ct_fields")) == "_ct_fields = [\"a\", \"b\"]\n"
                                                        "\n"
                                                        "\n"
                                                        "class Rec:\n"
                                                        "    size = 2\n"
                                                        "\n"
                                                        "    def names(self):\n"
                                                        "        return _ct_fields\n"
                                                        "\n"
                                                        "    names.__qualname__ = \"make.<locals>.C.names\"\n"
                                                        "\n"
                                                        "    @staticmethod\n"
                                                        "    def first():\n"
                                                        "        return _ct_fields[0]\n"
                                                        "\n"
                                                        "    first.__func__.__qualname__ = \"make.<locals>.C.first\"\n"
                                                        "\n"
                                                        "\n"
                                                        "Rec.__name__ = \"C\"\n"
                                                        "Rec.__qualname__ = \"make.<locals>.C\"");

    // a decorator: the decorated function is kept under a hidden name
    result = folded("def trace(f):\n"
                    "    def wrapper(x):\n"
                    "        return ('traced', f(x))\n"
                    "    return wrapper\n"
                    "@trace\n"
                    "def inc(x):\n"
                    "    return x + 1\n");
    REQUIRE(result.substr(result.find("def _ct_inc")) == "def _ct_inc(x):\n"
                                                       "    return x + 1\n"
                                                       "\n"
                                                       "\n"
                                                       "_ct_inc.__name__ = \"inc\"\n"
                                                       "_ct_inc.__qualname__ = \"inc\"\n"
                                                       "\n"
                                                       "\n"
                                                       "def inc(x):\n"
                                                       "    return 'traced', _ct_inc(x)\n"
                                                       "\n"
                                                       "\n"
                                                       "inc.__name__ = \"wrapper\"\n"
                                                       "inc.__qualname__ = \"trace.<locals>.wrapper\"");
}

TEST_CASE("COMPTIME_factories_left_to_the_program") {
    // the values without source form, the evaluations that fail or change the module: the
    // statement runs when the program runs
    std::vector<std::string> cases = {
        // an instance of a user class
        "class Box:\n    pass\ndef make():\n    return Box()\nX = make()\n",
        // a raise, a print
        "def make(n):\n    def g():\n        return n\n    if n:\n        raise ValueError(n)\n    return g\nX = make(1)\n",
        // a function given as argument changed by the factory (the next evaluations would see it)
        "def base(x):\n    return x\ndef make(f):\n    f.calls = 0\n    return f\nX = make(base)\n",
        // an argument that is not a compile time value
        "def make(n):\n    return lambda: n\nX = make(input())\n",
        // a module that changes its namespace
        "def make(n):\n    return lambda: n\nX = make(1)\nglobals()['Y'] = 2\n",
        // a step budget exceeded, even when the code catches the exception
        "def make():\n    try:\n        while True:\n            pass\n    except RuntimeError:\n        pass\n"
        "    return lambda: 1\nX = make()\n",
    };
    for (std::string const& code: cases) {
        INFO(code);
        comptime::FoldOptions options;
        options.steps = 10000;
        std::unique_ptr<Module> mod   = parse(code);
        comptime::FoldStats     stats = comptime::fold_module(mod.get(), options);
        REQUIRE(stats.definitions == 0);
        std::string text = strip(std::string(str(mod.get()).c_str()));
        REQUIRE(text.find("X = make(") != std::string::npos);
    }

    // the first module runs again correctly after an evaluation changed a shared value
    std::unique_ptr<Module> mod   = parse("def base(x):\n    return x * 2\n"
                                          "def bad(f):\n    f.calls = 0\n    return lambda: 1\n"
                                          "def make(f):\n    return lambda y: f(y) + 1\n"
                                          "X = bad(base)\nY = make(base)\nprint(Y(1))\n");
    comptime::FoldStats     stats = comptime::fold_module(mod.get());
    REQUIRE(stats.definitions == 1);
    std::string text = strip(std::string(str(mod.get()).c_str()));
    REQUIRE(text.find("X = bad(base)") != std::string::npos);
    REQUIRE(text.find("def Y(y):\n    return base(y) + 1") != std::string::npos);
    REQUIRE(text.find("print(3)") != std::string::npos);
}

TEST_CASE("COMPTIME_splices") {
    // statements and expressions made by the builders of the comptime module
    comptime::FoldStats stats;
    std::string         result = folded("import comptime as ct\n"
                                        "from comptime import splice, Name, BinOp\n"
                                        "def square(v):\n"
                                        "    return BinOp(Name(v), '*', Name(v))\n"
                                        "class C:\n"
                                        "    splice(ct.FunctionDef('sq', ['x'], [ct.Return(square('x'))]))\n"
                                        "y = splice(square('k')) + 1\n"
                                        "splice([ct.Assign(Name('a'), 1), ct.Assign(Name('b'), ct.Tuple([1, 'z']))])\n",
                                        &stats);
    REQUIRE(stats.errors.empty());
    REQUIRE(stats.splices == 3);
    REQUIRE(result.substr(result.find("class C")) == "class C:\n"
                                                     "    def sq(x):\n"
                                                     "        return x * x\n"
                                                     "\n"
                                                     "\n"
                                                     "y = k * k + 1\n"
                                                     "a = 1\n"
                                                     "b = 1, \"z\"");

    // still expanded without the folding of the constants
    comptime::FoldOptions   options;
    options.constants = false;
    options.factories = false;
    std::unique_ptr<Module> mod = parse("from comptime import splice, Constant\n"
                                        "def three():\n"
                                        "    return Constant(1 + 2)\n"
                                        "x = splice(three()) * (2 + 2)\n");
    stats = comptime::fold_module(mod.get(), options);
    REQUIRE(stats.splices == 1);
    std::string text = strip(std::string(str(mod.get()).c_str()));
    REQUIRE(text.substr(text.find("x = ")) == "x = 3 * (2 + 2)");

    // the errors: the module does not compile
    struct Case {
        const char* code;
        const char* error;
    };
    std::vector<Case> errors = {
        {"from comptime import splice\ndef f(x):\n    return splice(x)\n", "not a value known at compile time"},
        {"from comptime import splice\nsplice(1)\n", "a statement is a comptime node"},
        {"import comptime as ct\nsplice = 1\nct.splice(ct.Name('not an identifier'))\n", "must be an identifier"},
        {"import comptime as ct\nct.splice(ct.Name(1 // 0))\n", "ZeroDivisionError"},
        {"import comptime as ct\nct.splice(ct.Return(1), 2)\n", "takes one argument"},
        {"import comptime as ct\nx = ct.splice(ct.Pass())\n", "a Pass is a statement"},
        {"import comptime as ct\nct.splice(ct.Expr(ct.Call(ct.Name('ct.splice'), [])))\n", "must be an identifier"},
    };
    for (Case const& c: errors) {
        INFO(c.code);
        std::unique_ptr<Module> m = parse(c.code);
        comptime::FoldStats     s = comptime::fold_module(m.get());
        REQUIRE(!s.errors.empty());
        INFO(s.errors[0].message);
        REQUIRE(s.errors[0].message.find(c.error) != std::string::npos);
    }

    // a splice making splices: bounded
    std::unique_ptr<Module> loop = parse("import comptime as ct\n"
                                         "def again():\n"
                                         "    return ct.Expr(ct.Call(ct.Attribute(ct.Name('ct'), 'splice'), [ct.Call(ct.Name('again'))]))\n"
                                         "ct.splice(again())\n");
    stats = comptime::fold_module(loop.get());
    REQUIRE(!stats.errors.empty());
    REQUIRE(stats.errors[0].message.find("splices expanded") != std::string::npos);
}

TEST_CASE("COMPTIME_pipeline_generated") {
    // the code made is checked by sema again: an error python reports when it compiles stops
    // the compilation
    rvm::VM           vm;
    std::stringstream out;
    vm.out           = &out;
    rvm::RunResult r = vm.run_source("import comptime as ct\nct.splice(ct.Return(1))\n", "prog.py");
    REQUIRE(!r.ok);
    REQUIRE(r.error.find("in the code made at compile time") != std::string::npos);

    // --strict judges the code made
    rvm::VM strict;
    strict.out         = &out;
    strict.strict_sema = true;
    r                  = strict.run_source("import comptime as ct\n"
                                           "ct.splice(ct.Assign(ct.Name('a'), 1))\n"
                                           "print(a)\n",
                                           "prog.py");
    INFO(r.error);
    REQUIRE(r.ok);
    r = strict.run_source("import comptime as ct\n"
                          "ct.splice(ct.Assign(ct.Name('a'), 1))\n"
                          "print(b)\n",
                          "prog.py");
    REQUIRE(!r.ok);
    REQUIRE(r.error.find("strict") != std::string::npos);
    REQUIRE(out.str() == "1\n");
}

// many definitions with the same base name (`_ct_state_<i>`): the conversion is linear and stops
// at the size limit
TEST_CASE("Fold_factory_many_definitions") {
    std::string const code = "def make(n):\n"
                             "    out = []\n"
                             "    for i in range(n):\n"
                             "        def outer(start):\n"
                             "            state = [start]\n"
                             "            def inc():\n"
                             "                return state\n"
                             "            return inc\n"
                             "        out.append(outer(i))\n"
                             "    return out\n";
    comptime::FoldStats stats;
    std::string         text = folded(code + "fs = make(12)\n", &stats);
    REQUIRE(stats.definitions == 1);
    REQUIRE(text.find("_ct_state_11 = ") != std::string::npos);

    text = folded(code + "fs = make(9000)\n", &stats);
    REQUIRE(stats.definitions == 0);
    REQUIRE(text.find("fs = make(9000)") != std::string::npos);
}
