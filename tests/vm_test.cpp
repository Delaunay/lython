#include "lexer/buffer.h"
#include "parser/parser.h"
#include "revision_data.h"
#include "sema/native_module.h"
#include "sema/sema.h"
#include "utilities/printing.h"
#include "utilities/strings.h"
#include "vm/tree.h"

#include <catch2/catch_all.hpp>
#include <sstream>

#include "logging/logging.h"

#include <catch2/catch_all.hpp>
#include <iostream>

// #include "cases_vm.h"
#include "libtest.h"

using namespace lython;

double native_add(double a, double b) { return a + b; }

struct Pnt {
    int x;
    int y;

    Pnt(int x = 0, int y = 0): x(x), y(y) {}

    Pnt add(Pnt* a) { return Pnt(x + a->x, y + a->y); }
};

// a member of a native class whose C++ type sema does not know: not a scalar of the metadata
// (the switch of SemanticAnalyser::native_attribute maps i8..i64, u8..u64, f32, f64, bool), so
// the attribute is of unknown type
struct Tint {
    int r;
    int g;
    int b;
    // a member of a type sema does not know (not a builtin scalar type)
    Pnt c;

    Tint(int r = 0, int g = 0, int b = 0, Pnt c = Pnt(0, 0)): r(r), g(g), b(b), c(c) {}
};

template <>
struct lython::meta::ReflectionTrait<Tint> {
    static int register_members() {
        lython::meta::register_member<&Tint::r>("r");
        lython::meta::register_member<&Tint::g>("g");
        lython::meta::register_member<&Tint::b>("b");
        lython::meta::register_member<&Tint::c>("c");
        return 1;
    }
};

template <>
struct lython::meta::ReflectionTrait<Pnt> {
    static int register_members() {
        lython::meta::register_member<&Pnt::x>("x");
        lython::meta::register_member<&Pnt::y>("y");
        // lython::meta::new_method("add", &Pnt::add);
        // lython::meta::new_method("sum", &Pnt::sum);

        return 1;
    }
};

int get_x(Pnt* pnt) { return pnt->x; }

String test_modules_path() { return String(_SOURCE_DIRECTORY) + "/code"; }

int compile_time_add(int a, int b) { return a + b; }

void make_native_module() {
#if 1
    ImportLib&          imported = *ImportLib::instance();
    NativeModuleBuilder nativemodule("nmodule", imported);

    int (*fun)(int, int)              = [](int a, int b) -> int { return a + b; };
    std::function<int(int, int)> fun2 = [](int a, int b) -> int { return a + b; };
    Pnt* (*stuff)(Pnt*, Pnt*)         = [](Pnt* a, Pnt* b) -> Pnt* {
        return new Pnt(a->x + b->x, a->y + b->y);
    };

    nativemodule
        // Compile time function
        .function<decltype(compile_time_add)>("native_add")
        .set<compile_time_add>()
        .args("a", "b")
        .end()

        // Simplified
        .def<&compile_time_add>("new_add", "a", "b")

        // Runtime function
        // This could only work if I move away from a C function pointer
        // which I am not sure I want to
        //.function<decltype(fun)>("runtime_add")
        //    .set(fun)
        //.end()
        // .function("add2", [](int a, int b) -> int { return a + b; })
        // .function("add3", fun2)

        .klass<Pnt>("Point")
            .constructor<int, int>({"x", "y"})
            // the fields are `int x; int y;`: the declared type is the one of the member
            .attribute<int>("x")
            .attribute<int>("y")
            .def<&Pnt::add>("add", "self", "b")

            // .method<decltype(&Pnt::add)>("add")
            // .set<&Pnt::add>()
        .end();

    imported.add_module("nmodule", nativemodule.module);

    meta::TypeRegistry::instance().dump(std::cout);
#endif
}

String eval_it(String const& code, String const& expr, Module*& mod) {
    std::cout << ">>>>>> Start\n";

    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);

    kwinfo(outlog(), "Code:\n{}", code.c_str());
    kwinfo(outlog(), "Expr: {}", expr.c_str());
    kwinfo(outlog(), "{}", "Parse");
    mod = parser.parse_module();

    if (code != "") {
        lyassert(mod->body.size() > 0, "Should parse more than one expression");
        REQUIRE(parser.has_errors() == false);
    }
    parser.show_diagnostics(std::cout);

    kwinfo(outlog(), "{}", "Sema");
    make_native_module();
    SemanticAnalyser sema;

    // Add Native first
    // register_native_function(mod, sema.bindings, "add", native_add);
    // register_native_object<Pnt, int, int>(mod, sema.bindings, "Pnt");
    // register_native_function(mod, sema.bindings, "get_x", get_x);

    // execute script
    ImportLib::instance()->add_to_path(test_modules_path());

    sema.exec(mod, 0);
    sema.show_diagnostic(std::cout);
    REQUIRE(sema.has_errors() == false);

    // Parse the expression itself
    StringBuffer expr_reader(expr);
    Lexer        expr_lex(expr_reader);
    Parser       expr_parser(expr_lex);

    auto* emod = expr_parser.parse_module();
    expr_parser.show_diagnostics(std::cout);
    REQUIRE(expr_parser.has_errors() == false);

    auto* stmt = emod->body[0];

    // Sema the code with module sema
    sema.exec(stmt, 0);
    sema.bindings.dump(std::cout);
    sema.show_diagnostic(std::cout);
    REQUIRE(sema.has_errors() == false);

    kwinfo(outlog(), "{}", "Eval");
    TreeEvaluator eval;
    eval.module(mod, 0);
    auto partial = str(eval.eval(stmt));

    std::cout << "Value Tree\n";
    eval.root.dump(std::cout);

    std::cout << "Module dump\n";
    emod->dump(std::cout);
    delete emod;

    std::cout << "<<<<<< End\n";

    return partial;
}

void run_test_case(VMTestCase const& testcase) {
    Module* mod = nullptr;

    auto result = eval_it(testcase.code, testcase.call, mod);

    delete mod;
    REQUIRE(result == testcase.expected_type);
}

void run_test_case(String const& code, String const& expr, String const& expected) {
    VMTestCase original(code, expr, expected);
    run_test_case(original);
}

void run_vm_testcases(String const& name, Array<VMTestCase> const& cases) {
    kwinfo(outlog(), "Testing {}", name);

    auto new_cases = transition("vm", name, cases);

    int i = 0;
    for (auto& c: new_cases) {
        SECTION(c.name.c_str()) {
            Module* mod;

            String result = eval_it(c.get_code(), c.get_call(), mod);

            REQUIRE(result == c.get_result());

            delete mod;

            kwinfo(outlog(), "<<<<<<<<<<<<<<<<<<<<<<<< DONE");
            i += 1;
        }
    }
}

#ifndef EXPERIMENT

TEST_CASE("VM_FunctionDef") {
    run_vm_testcases("VM_FunctionDef", get_test_cases("vm", "VM_FunctionDef"));
}

TEST_CASE("NativeModule") {
    run_vm_testcases("NativeModule", get_test_cases("cases", "NativeModule"));
}

// a program sema analyses: the module the audit of the ownership starts from
static Module* analyse_program(String const& code, SemanticAnalyser*& sema,
                               ImportLib* importsys = ImportLib::instance()) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    sema = new SemanticAnalyser(importsys);
    sema->exec(mod, 0);
    for (auto& err: sema->errors) {
        UNSCOPED_INFO(err->what());
    }
    REQUIRE(sema->errors.empty());
    return mod;
}

static void report_foreign(Array<String> const& foreign) {
    std::stringstream shown;
    for (std::size_t i = 0; i < foreign.size() && i < 20; i++) {
        shown << "  " << foreign[i] << "\n";
    }
    INFO(foreign.size() << " nodes sema built are owned by another AST\n" << shown.str());
}
// The module a native builder makes is owned by the ImportLib that gave it (newmodule): the cache
// publishes it with add_module, which shares it, and drops it with remove_module. The nodes sema
// builds for a program that reads it are made under that program (GCObject::new_object /
// GCObject::shared_owner), not under the AST of the module read: the module can be freed without
// leaving a type of the program pointing into it. The ImportLib is a private one (the register VM
// analyses its modules with a cache of its own) so the test can free the native module (with the
// ImportLib that made it) and read the types of the program afterwards
TEST_CASE("NativeModule_Ownership") {
    ImportLib* imported = new ImportLib();
    imported->add_to_path(test_modules_path());

    NativeModuleBuilder nativemodule("ownership_native_module", *imported);
    nativemodule
        .def<&native_add>("add", "a", "b")
        .klass<Pnt>("Point")
            .constructor<int, int>({"x", "y"})
            .attribute<int>("x")
            .attribute<int>("y")
            .def<&Pnt::add>("add", "self", "b")
        .end();

    Module* mod = nativemodule.get_module();
    REQUIRE(mod != nullptr);
    ClassDef* point = cast<ClassDef>(find(mod->body, StringRef("Point")));
    REQUIRE(point != nullptr);

    // the cache publishes the module the builder made: the program that reads it does not free it
    REQUIRE(imported->add_module("ownership_native_module", mod));
    // the builder does not free the module it made: the ImportLib that made it owns it
    // (ImportLib::newmodule), the cache only publishes it (add_module)
    CHECK(nativemodule.get_module() == mod);

    // a program that reads the native module: every node sema makes for it is owned by that
    // program, none of them is made under the AST of the module it read
    SemanticAnalyser* sema   = nullptr;
    Module*           reader = analyse_program(String("import ownership_native_module as m\n"
                                                      "from ownership_native_module import add\n"
                                                      "p = m.Point(1, 2)\n"
                                                      "v = p.add(1)\n"
                                                      "n: i32 = p.x\n"
                                                      "s = add(1.0, 2.0)\n"
                                                      "xs: list[int] = [1, 2]\n"),
                                               sema,
                                               imported);

    Array<String> reader_foreign;
    sema->audit_ownership(reader, reader_foreign);
    report_foreign(reader_foreign);
    CHECK(reader_foreign.empty());

    // `n: i32 = p.x`: the attribute of a native class is the member of its metadata, typed with
    // the sema name of the C++ type of the member (the annotation of the program is checked)
    BindingEntry const* n = sema->bindings.find(StringRef("n"));
    REQUIRE(n != nullptr);
    REQUIRE(n->type != nullptr);
    CHECK(str(n->type) == String("i32"));

    for (StringRef bound: {StringRef("add"), StringRef("s")}) {
        BindingEntry const* entry = sema->bindings.find(bound);
        REQUIRE(entry != nullptr);
        REQUIRE(entry->type != nullptr);
        UNSCOPED_INFO(bound << " (before the free): " << str(entry->type));
        CHECK(!GCObject::owned_by(entry->type, mod));
    }

    // the module is dropped from the cache and freed with the ImportLib that made it: the types of
    // the program are read afterwards, while the program and its analysis are still there (a type
    // that points into the AST of the native module is a heap-use-after-free under ASan here)
    REQUIRE(imported->remove_module(StringRef("ownership_native_module")));
    delete imported;
    imported = nullptr;
    mod      = nullptr;
    sema->importsys = nullptr;

    for (StringRef bound: {StringRef("add"), StringRef("s"), StringRef("xs"), StringRef("n")}) {
        BindingEntry const* entry = sema->bindings.find(bound);
        REQUIRE(entry != nullptr);
        REQUIRE(entry->type != nullptr);
        String shown = str(entry->type);
        UNSCOPED_INFO(bound << ": " << shown);
        CHECK(!shown.empty());
        CHECK(GCObject::tree_root(entry->type) == reader);
    }

    delete reader;
    delete sema;
}

// The methods a native class binds with `.def<&T::m>` are members of the class metadata too
// (meta::register_member), so `getattr` finds them like the data members of the ReflectionTrait.
// Building the same class twice does not register a method twice. The method is called through the
// member the metadata registered (the tree evaluator does the same, TreeEvaluator::call_native).
template <auto method>
struct NativeMethodCall {
    static Value call(void* obj, Array<Value>& args) {
        Value bound = meta::ForwardAsValue<method>::fetch(obj);
        if (!bound.is_valid<Function>()) {
            return Value();
        }
        return bound.as<Function>()(nullptr, args);
    }
};

TEST_CASE("NativeModule_Methods") {
    ImportLib* imported = new ImportLib();
    imported->add_to_path(test_modules_path());

    NativeModuleBuilder nativemodule("method_native_module", *imported);
    nativemodule.klass<Pnt>("Point").constructor<int, int>({"x", "y"}).def<&Pnt::add>("add", "self", "b").end();

    meta::Property add = meta::member<Pnt>("add");
    CHECK(add.name == "add");
    CHECK(add.callable);

    Pnt p(1, 2);
    Value bound = add.getattr((void*)&p);
    REQUIRE(bound.is_valid<Function>());

    // the arguments of a method are the object first, then the arguments of the call
    // (TreeEvaluator::call_native builds them the same way)
    Pnt other(1, 2);
    Array<Value> args{make_value<Pnt*>(&p), make_value<Pnt*>(&other)};
    CHECK(bound.as<Function>()(&p, args).as<Pnt>().y == 4);

    // the tree evaluator calls a native method through the member it registered
    CHECK(NativeMethodCall<&Pnt::add>::call(&p, args).as<Pnt>().y == 4);

    // the data members of the ReflectionTrait are still there, and `add` was not registered twice
    CHECK(meta::member<Pnt>("x").name == "x");
    int members = int(meta::classmeta<Pnt>().members.size());
    NativeModuleBuilder again("method_native_module_again", *imported);
    again.klass<Pnt>("Point").constructor<int, int>({"x", "y"}).def<&Pnt::add>("add", "self", "b").end();
    CHECK(int(meta::classmeta<Pnt>().members.size()) == members);

    delete imported;
}

// The attributes of a native class are the members of its metadata: the ones it does not have are
// an AttributeError and the ones it has are typed with the sema name of the C++ type of the member
TEST_CASE("NativeModule_Attributes") {
    ImportLib* imported = new ImportLib();
    imported->add_to_path(test_modules_path());

    NativeModuleBuilder nativemodule("attribute_native_module", *imported);
    nativemodule
        .klass<Pnt>("Point")
            .constructor<int, int>({"x", "y"})
            .def<&Pnt::add>("add", "self", "b")
        .end();
    REQUIRE(imported->add_module("attribute_native_module", nativemodule.get_module()));

    auto analyse = [&](String const& code, Array<String> const& expected) {
        SECTION(code.c_str()) {
            StringBuffer reader_buffer(code);
            Lexer        lex(reader_buffer);
            Parser       parser(lex);
            Module*      reader = parser.parse_module();
            REQUIRE(!parser.has_errors());

            SemanticAnalyser* sema = new SemanticAnalyser(imported);
            // the cases are the cases of a `.ly` file: lython mode, the one that reports every
            // diagnostic (docs/mode.rst)
            sema->options.mode = Mode::Lython;
            sema->exec(reader, 0);

            Array<String> reported;
            for (auto& err: sema->errors) {
                reported.push_back(err->what());
            }
            CHECK(reported.size() == expected.size());
            for (std::size_t i = 0; i < reported.size() && i < expected.size(); i++) {
                UNSCOPED_INFO(reported[i]);
                CHECK(reported[i] == expected[i]);
            }
            delete reader;
            delete sema;
        }
    };

    // the name the native module binds is a class sema reads (a module imported with `as` binds
    // the module itself, its attributes are not checked)
    String const program("from attribute_native_module import Point\n"
                         "p = Point(1, 2)\n");

    // the members of the ReflectionTrait: `x` is an i32, `add` is a method of the class
    analyse(program + "n: i32 = p.x\nn: i32 = p.y\nv = p.add(p)\n", {});
    analyse(program + "z: str = p.x\n",
            {"TypeError: expression `z` of type `str` is not compatible with expression `p.x` "
             "of type `i32`"});
    // the class does not declare it: an AttributeError, like any other class sema knows
    analyse(program + "w = p.nope\n", {"AttributeError: 'Point' has no attribute 'nope'"});

    delete imported;
}

// The number of nodes of an AST: sema must not add a node to a class of a module it does not own
static int ast_node_count(GCObject const* node) {
    int count = 1;
    for (GCObject const* child: node->get_children()) {
        count += ast_node_count(child);
    }
    return count;
}

// A native class of a member whose C++ type sema does not know: the attribute is of unknown type,
// it is not an AttributeError. The analyses read the class of the module the builder owns and do
// not write into it: its attribute table and its nodes are the ones the builder made.
TEST_CASE("NativeModule_UnknownType") {
    ImportLib* imported = new ImportLib();
    imported->add_to_path(test_modules_path());

    NativeModuleBuilder nativemodule("unknown_native_module", *imported);
    nativemodule
        .klass<Tint>("Tint")
            .constructor<int, int, int, Pnt>({"r", "g", "b", "c"})
        .end();
    REQUIRE(imported->add_module("unknown_native_module", nativemodule.get_module()));

    Module* mod = nativemodule.get_module();
    ClassDef* tint = cast<ClassDef>(find(mod->body, StringRef("Tint")));
    REQUIRE(tint != nullptr);
    int const attributes = int(tint->attributes.size());
    int const nodes      = ast_node_count(mod);

    auto analyse = [&](String const& code, Array<String> const& expected) {
        SECTION(code.c_str()) {
            StringBuffer reader_buffer(code);
            Lexer        lex(reader_buffer);
            Parser       parser(lex);
            Module*      reader = parser.parse_module();
            REQUIRE(!parser.has_errors());

            SemanticAnalyser* sema = new SemanticAnalyser(imported);
            sema->exec(reader, 0);

            Array<String> reported;
            for (auto& err: sema->errors) {
                reported.push_back(err->what());
            }
            CHECK(reported.size() == expected.size());
            for (std::size_t i = 0; i < reported.size() && i < expected.size(); i++) {
                UNSCOPED_INFO(reported[i]);
                CHECK(reported[i] == expected[i]);
            }
            delete reader;
            delete sema;
        }
    };

    String const program("from unknown_native_module import Tint\n"
                         "t = Tint(1, 2, 3, None)\n");

    // the class has the member `r`, sema does not know the type of it: no error, and no type
    analyse(program + "v = t.r\n", {});
    analyse(program + "v: i32 = t.r\n", {});
    // `c` is a member of a type sema does not know (a Pnt): the attribute is of unknown type, it
    // is not an AttributeError and its type is not the one of the annotation
    analyse(program + "v = t.c\n", {});
    analyse(program + "v: i32 = t.c\n", {});
    // the attribute the class does not have is still an AttributeError
    analyse(program + "v = t.nope\n", {"AttributeError: 'Tint' has no attribute 'nope'"});

    // sema read the class of the module it does not own: it did not write into it
    CHECK(int(tint->attributes.size()) == attributes);
    CHECK(ast_node_count(mod) == nodes);

    delete imported;
}

TEST_CASE("VM_BinOp") { run_vm_testcases("VM_BinOp", get_test_cases("vm", "VM_BinOp")); }

TEST_CASE("VM_Bool") { run_vm_testcases("VM_Bool", get_test_cases("vm", "VM_Bool")); }

TEST_CASE("VM_Compare") { run_vm_testcases("VM_Compare", get_test_cases("vm", "VM_Compare")); }

TEST_CASE("VM_IfStmt") { run_vm_testcases("VM_IfStmt", get_test_cases("vm", "VM_IfStmt")); }

TEST_CASE("VM_assert") { run_vm_testcases("VM_assert", get_test_cases("vm", "VM_assert")); }

TEST_CASE("VM_UnaryOp") { run_vm_testcases("VM_UnaryOp", get_test_cases("vm", "VM_UnaryOp")); }

TEST_CASE("VM_assign") { run_vm_testcases("VM_assign", get_test_cases("vm", "VM_assign")); }

TEST_CASE("VM_pass") { run_vm_testcases("VM_pass", get_test_cases("vm", "VM_pass")); }

TEST_CASE("VM_inline_stmt") {
    run_vm_testcases("VM_inline_stmt", get_test_cases("vm", "VM_inline_stmt"));
}

TEST_CASE("VM_exception") {
    run_vm_testcases("VM_exception", get_test_cases("vm", "VM_exception"));
}

TEST_CASE("VM_AugAssign") {
    run_vm_testcases("VM_AugAssign", get_test_cases("vm", "VM_AugAssign"));
}

TEST_CASE("VM_While") { run_vm_testcases("VM_While", get_test_cases("vm", "VM_While")); }

TEST_CASE("VM_AnnAssign") {
    run_vm_testcases("VM_AnnAssign", get_test_cases("vm", "VM_AnnAssign"));
}

TEST_CASE("VM_ifexp") { run_vm_testcases("VM_ifexp", get_test_cases("vm", "VM_ifexp")); }

TEST_CASE("VM_NamedExpr") {
    run_vm_testcases("VM_NamedExpr", get_test_cases("vm", "VM_NamedExpr"));
}

TEST_CASE("VM_ClassDef") { run_vm_testcases("VM_ClassDef", get_test_cases("vm", "VM_ClassDef")); }

TEST_CASE("VM_Generator") {
    run_vm_testcases("VM_Generator", get_test_cases("vm", "VM_Generator"));
}

#endif

#if EXPERIMENTAL_TESTS
#define GENTEST(name)                                                      \
    TEMPLATE_TEST_CASE("VM_" #name, #name, name) {                         \
        run_vm_testcases(str(nodekind<TestType>()), name##_vm_examples()); \
    }

#define X(name, _)
#define SSECTION(name)
#define EXPR(name, _) GENTEST(name)
#define STMT(name, _) GENTEST(name)
#define MOD(name, _)
#define MATCH(name, _)

NODEKIND_ENUM(X, SSECTION, EXPR, STMT, MOD, MATCH)

#undef X
#undef SSECTION
#undef EXPR
#undef STMT
#undef MOD
#undef MATCH

#undef GENTEST
#endif
// The `case: VM_*` cases of tests/cases/cases are run by the tree evaluator:
// the call must evaluate to the `result` section.
// Hidden ([.], run with `vm_test VM_Cases`): the tree evaluator fails most of them (see TODO)
TEST_CASE("VM_Cases", "[.]") {
    auto section = [](VMTestCase const& c, String const& name) -> String {
        for (Section const& s: c.values) {
            if (s.name == name && !s.content.empty()) {
                return s.content[0];
            }
        }
        return String();
    };

    int count = 0;
    for (String const& file: case_file_names("cases")) {
        Array<VMTestCase> cases = get_test_cases("cases", file);
        for (VMTestCase const& c: cases) {
            // `# > case: VM_<name>`
            if (c.name.find("case: VM_") == String::npos) {
                continue;
            }
            String code   = section(c, "code");
            String call   = section(c, "call");
            String result = section(c, "result");
            if (code.empty() || call.empty() || result.empty()) {
                continue;
            }
            count += 1;

            SECTION((file + ":" + c.name).c_str()) {
                Module* mod    = nullptr;
                String  output = eval_it(code, call, mod);
                delete mod;
                REQUIRE(output == result);
            }
        }
    }
    REQUIRE(count > 0);
}
