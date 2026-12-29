// 
#include <catch2/catch_all.hpp>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

// Kiwi
#include "utilities/printing.h"
#include "lexer/buffer.h"
#include "parser/parser.h"
#include "revision_data.h"
#include "sema/sema.h"
#include "utilities/strings.h"
#include "logging/logging.h"
#include "lowering/anf.h"
#include "comptime/fold.h"
#include "rvm/library.h"

// Test
#include "libtest.h"
//#include "cases.h"

// Path to repository on current system

using namespace lython;

String test_modules_path() { 
    return String(_SOURCE_DIRECTORY) + "/code"; 
}

void run_testcase(String const& folder, String const& name, Array<TestCase> cases);

TEST_CASE("SEMA_FunctionDef_Typing") {
    run_testcase("sema", "FunctionDef", get_test_cases("cases", "FunctionDef_2"));
}

TEST_CASE("SEMA_Match_Details") {}

// builtins.pyi parses and its declarations are types sema knows
TEST_CASE("SEMA_Builtin_Stub") {
    BuiltinStub const& stub = builtin_stub();

    std::stringstream errors;
    for (String const& err: stub.errors) {
        errors << err << "\n";
    }
    INFO(errors.str());
    REQUIRE(stub.errors.empty());

    REQUIRE(stub.object != nullptr);
    REQUIRE(stub.find_method("list", "append") != nullptr);
    REQUIRE(stub.find_method("bool", "bit_length") != nullptr);  // inherited from int
    REQUIRE(stub.find_method("str", "nope") == nullptr);
    REQUIRE(stub.functions.count("print") == 1);
    REQUIRE(stub.functions.at("range").size() == 2);  // @overload

    // the exceptions are classes of the programs, the protocols and builtin types are not
    SemanticAnalyser sema;
    REQUIRE(cast<ClassDef>(sema.bindings.find(StringRef("ValueError"))->value) != nullptr);
    REQUIRE(sema.bindings.find(StringRef("Iterable")) == nullptr);
    REQUIRE(sema.bindings.find(StringRef("list")) == nullptr);
}

// from __future__ import annotations: python never evaluates the annotations, sema does not
// report the ones it cannot use; int op float uses the reflected operators of float
TEST_CASE("SEMA_Future_Annotations") {
    StringBuffer reader(String("from __future__ import annotations\n"
                               "def f(a: Undefined, b: \"it's\", c: 1.5) -> f(*a):\n"
                               "    return a\n"
                               "def g(x: int) -> float:\n"
                               "    return 2 ** 0.5 + x ** 2.0 + 1 / x\n"));
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    sema.exec(mod, 0);
    for (auto& err: sema.errors) {
        INFO(err->what());
    }
    REQUIRE(sema.errors.empty());
    delete mod;
}

// the report goes to the given stream, with the line of the expression it shows
TEST_CASE("SEMA_Show_Diagnostic") {
    StringBuffer reader(String("x = 1\nprint(undefined)\n"));
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    StringStream ss;
    {
        SemanticAnalyser sema;
        sema.exec(mod, 0);
        REQUIRE(sema.errors.size() == 1);
        sema.show_diagnostic(ss, &lex);
    }
    String report = ss.str();
    INFO(report);
    REQUIRE(report.find("line 2, in <module>") != String::npos);
    REQUIRE(report.find("NameError: name 'undefined' is not defined") != String::npos);
    delete mod;
}

// The types sema builds for a module belong to that module: every node sema made is owned by
// the module (GCObject::shared_owner) or by a node of its own AST (GCObject::new_object). A
// node owned by another tree (the AST of an imported module, the declarations of builtins.pyi)
// is a type that points into an AST that can be freed: deleting that module would leave the
// types of this module dangling.
static Array<String> foreign_nodes(GCObject const* root) {
    Array<String>              foreign;
    std::unordered_map<GCObject*, int> seen;
    const_cast<GCObject*>(root)->audit_sema_types(root, foreign, seen);
    return foreign;
}

static void report_foreign(Array<String> const& foreign) {
    std::stringstream shown;
    for (std::size_t i = 0; i < foreign.size() && i < 20; i++) {
        shown << "  " << foreign[i] << "\n";
    }
    INFO(foreign.size() << " nodes sema built are owned by another AST\n" << shown.str());
}

// a module the program imports: sema reads its classes and functions to type the calls
static Module* analyse_imported_module(String const& code) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    sema.exec(mod, 0);
    REQUIRE(sema.errors.empty());
    return mod;
}

// the module sema analyses: the one the audit of the ownership starts from
static Module* analyse_module(String const& code, SemanticAnalyser*& sema) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    sema = new SemanticAnalyser;
    sema->exec(mod, 0);
    for (auto& err: sema->errors) {
        UNSCOPED_INFO(err->what());
    }
    REQUIRE(sema->errors.empty());
    return mod;
}

static Module* analyse_module(String const& code) {
    SemanticAnalyser* sema = nullptr;
    Module*           mod  = analyse_module(code, sema);
    delete sema;
    return mod;
}

TEST_CASE("SEMA_Ownership") {
    // a module the program imports: sema reads its classes and functions to type the calls, the
    // cache publishes it (its nodes are shared by every analysis of the process, like the ones of
    // builtins.pyi). The cache is a singleton: the sections of a Catch2 test case run it again,
    // the module is published once
    static String name = fmtstr("ownership_helper_{}", (void*)&builtin_stub());
    Module*      helper = analyse_imported_module(String("class Helper:\n"
                                                         "    def __init__(self, n: int):\n"
                                                         "        self.n = n\n"
                                                         "    def get(self) -> int:\n"
                                                         "        return self.n\n"
                                                         "def twice(x: int) -> int:\n"
                                                         "    return x * 2\n"));
    ImportLib&   imported = *ImportLib::instance();
    imported.add_to_path(test_modules_path());
    if (!imported.is_imported(StringRef(str(name)))) {
        REQUIRE(imported.add_module(str(name), helper));
    }
    REQUIRE(imported.is_imported(StringRef(str(name))));

    SECTION("the classes and functions of the program") {
        Module* mod = analyse_module(String("class Point:\n"
                                            "    def __init__(self, x: int, y: int = 0):\n"
                                            "        self.x = x\n"
                                            "        self.y = y\n"
                                            "    def get(self) -> int:\n"
                                            "        return self.x\n"
                                            "p = Point(1, 2)\n"
                                            "q = p.get()\n"
                                            "r = len([1, 2])\n"
                                            "s = 'a'.upper()\n"
                                            "t = range(3)\n"
                                            "def f(a: int) -> int:\n"
                                            "    return a\n"
                                            "u = f(1)\n"));
        Array<String> foreign = foreign_nodes(mod);
        report_foreign(foreign);
        CHECK(foreign.empty());
        delete mod;
    }

    SECTION("the nodes of the module sema made") {
        // the same program, walked from the module sema analysed (the one exec was called on):
        // every node sema made for it is owned by that module or by one of its nodes. The
        // analyser is kept: it refers to the nodes of the module (the bindings, the attributes)
        SemanticAnalyser* sema = nullptr;
        Module*           mod  = analyse_module(String("class Point:\n"
                                            "    def __init__(self, x: int, y: int = 0):\n"
                                            "        self.x = x\n"
                                            "    def get(self) -> int:\n"
                                            "        return self.x\n"
                                            "p = Point(1, 2)\n"
                                            "q = p.get()\n"
                                            "r = len([1, 2])\n"
                                            "def f(a: int) -> int:\n"
                                            "    return a\n"
                                            "u = f(1)\n"),
                        sema);
        Array<String> foreign = foreign_nodes(mod);
        for (std::size_t i = 0; i < foreign.size(); i++) {
            UNSCOPED_INFO(foreign[i]);
        }
        CHECK(foreign.empty());
        delete sema;
        delete mod;
    }

    SECTION("the names an import binds") {
        // `from ownership_helper import Helper, twice` binds the class and the function of the
        // imported module: their types (the arrow of the function, the constructor of the class)
        // are read from that AST, they are made under the module that reads them
        Module* mod = analyse_imported_module(String("from " + str(name) +
                                                      " import Helper, twice\n"
                                                      "h = Helper(1)\n"
                                                      "v = h.get()\n"
                                                      "w = twice(2)\n"));
        Array<String> foreign = foreign_nodes(mod);
        report_foreign(foreign);
        CHECK(foreign.empty());
        delete mod;
    }

    SECTION("the type of a class of builtins.pyi is not cached on it") {
        Module* mod = analyse_imported_module(String("r = len([1, 2])\n"
                                                      "t = range(3)\n"
                                                      "s = 'a'.upper()\n"));
        Array<String> foreign = foreign_nodes(mod);
        report_foreign(foreign);
        CHECK(foreign.empty());

        // the declarations of the stub are shared by every analysis of the process: the type of
        // their constructor is not cached on them (it would belong to the module that read them
        // last, see SemanticAnalyser::build_constructor_type)
        for (auto const& entry: builtin_stub().class_defs) {
            ClassDef const* cls = entry.first;
            INFO(str(entry.second));
            CHECK(cls->shared);
            CHECK(cls->ctor_t == nullptr);
        }

        // the type of a class of the program is cached on the class (its AST): the cache is the
        // type sema built for the constructor of the class, it is made under the class
        Module* program = analyse_module(String("class Point:\n"
                                                "    def __init__(self, x: int):\n"
                                                "        self.x = x\n"
                                                "p = Point(1)\n"));
        ClassDef* point = cast<ClassDef>(find(program->body, StringRef("Point")));
        REQUIRE(point != nullptr);
        REQUIRE(point->ctor_t != nullptr);
        REQUIRE(point->ctor_t->get_gc_parent() == point);
        delete program;
        delete mod;
    }
}

TEST_CASE("SEMA_ClassDef_Attribute") {
    run_testcase("sema", "ClassDef_3", get_test_cases("cases", "ClassDef_03"));
}

TEST_CASE("SEMA_IfStmt") {
    run_testcase("sema", "Conditional_Assign", get_test_cases("cases", "Conditional_Assign"));
}

TEST_CASE("SEMA_Unpacking") {
    run_testcase("sema", "Unpacking", get_test_cases("cases", "Unpacking"));
}

TEST_CASE("SEMA_ClassDef_Static_Attribute") {
    run_testcase("sema", "ClassDef_1", get_test_cases("cases", "ClassDef_01"));
}

TEST_CASE("SEMA_ClassDef_Magic_BoolOperator") {
    run_testcase("sema", "ClassDef_0", get_test_cases("cases", "ClassDef_00"));
}


FILE* get_fuzz_file() {
    static FILE* file = fopen("fizz.ly", "w");
    return file;
}

void write_fuzz_file(String const& name, String const& code) {
    String path = String("in/") + name + String(".ly");

    FILE* file = fopen(path.c_str(), "w");

    if (file) {
        fprintf(file, "%s\n", code.c_str());
        fclose(file);
    }
}

// The sema errors of a lowered module (SEMA -> LOWERING -> SEMA)
static Array<String> lowered_sema_errors(Module* lowered) {
    SemanticAnalyser sema;
    sema.rewrite_calls = false;
    sema.exec(lowered, 0);
    Array<String> errors;
    for (auto& err: sema.errors) {
        errors.push_back(err->what());
    }
    return errors;
}

// The sema errors of a module printed and parsed again (SEMA -> FOLD -> SEMA)
static Array<String> printed_sema_errors(Module* mod) {
    String        text = str(mod);
    StringBuffer  reader(text);
    Lexer         lex(reader);
    Parser        parser(lex);
    Module*       printed = parser.parse_module();
    Array<String> errors;
    if (parser.has_errors()) {
        errors.push_back("the printed program does not parse");
    } else {
        SemanticAnalyser sema;
        sema.rewrite_calls = false;
        sema.exec(printed, 0);
        for (auto& err: sema.errors) {
            errors.push_back(err->what());
        }
    }
    delete printed;
    return errors;
}

inline Tuple<TypeExpr*, Array<String>> sema_it(String code, String call, Module*& mod) {

    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);

    kwinfo(outlog(), "{}", "Parse");
    mod = parser.parse_module();
    lyassert(mod->body.size() > 0, "Should parse more than one expression");

    // the call is analysed in the same module so it can see the definitions
    if (!call.empty()) {
        StringBuffer call_reader(call);
        Lexer        call_lex(call_reader);
        Parser       call_parser(call_lex);
        call_parser.parse_to_module(mod);
    }

    kwinfo(outlog(), "{}", "Sema");

    ImportLib::instance()->add_to_path(test_modules_path());

    SemanticAnalyser sema;
    sema.exec(mod, 0);

    // Without a call: type of the last binding
    TypeExpr* type = sema.bindings.bindings.back().type;

    Array<String> errors;
    for (auto& err: sema.errors) {
        errors.push_back(err->what());
    }

    // With a call: type of the call expression,
    // module level bindings are still alive so we can re-analyse it
    if (!call.empty() && mod->body.size() > 0) {
        if (Expr* expr = cast<Expr>(mod->body[int(mod->body.size()) - 1])) {
            type = sema.exec(expr->value, 0);
        }
    }

    return std::make_tuple(type, errors);
}

// Case files are in the v2 format: the data lives in `values`, the legacy
// `code`/`call`/`errors`/`expected_type` fields are only set by v1 cases
static Array<String> case_section(TestCase const& c, String const& name) {
    for (Section const& section: c.values) {
        if (section.name == name) {
            return section.content;
        }
    }
    return Array<String>();
}

static String case_one(TestCase const& c, String const& name, String const& legacy) {
    Array<String> content = case_section(c, name);
    if (content.size() > 0) {
        return content[0];
    }
    return legacy;
}

void run_testcase(String const& folder, String const& name, Array<TestCase> cases) {
    kwinfo(outlog(), "Testing {}", name);

    Array<String> errors;
    TypeExpr*     deduced_type = nullptr;

    // cases = get_test_cases(folder, name, cases);

    int i = 0;
    for (auto& c: cases) {
        String code = case_one(c, "code", c.code);
        String call = case_one(c, "call", c.call);

        // `type` is the type of the call if there is one,
        // else the deduced type of the last binding.
        // `result` is the value of the call for the VM tests
        String expected = case_one(c, "type", c.version != 2 ? c.expected_type : String());

        // Cases that are executed by the VM have a call that must be valid.
        // Other cases can carry a placeholder call (`fun()` for a function with arguments)
        // which is not meant to typecheck
        bool check_call_type = !call.empty() && !expected.empty();
        bool vm_case = !call.empty() && case_section(c, "result").size() > 0;

        Array<String> expected_errors = case_section(c, "error");
        if (c.version != 2) {
            expected_errors = c.errors;
        }

        StringStream ss;
        ss << name << "_" << i;
        String filename = ss.str();
        write_fuzz_file(ss.str(), code);

        SECTION(filename.c_str()) {
            Module* mod;

            std::tie(deduced_type, errors) = sema_it(code, "", mod);

            // the bodies of the module level functions and methods are analysed at the end of
            // the module: their errors come after the errors of the module level statements
            // (in source order among themselves)
            REQUIRE(errors == expected_errors);

            // SEMA -> LOWERING: the lowering assumes the code has no SyntaxError
            bool syntax_error = false;
            for (String const& error: errors) {
                syntax_error = syntax_error || error.rfind("SyntaxError", 0) == 0;
            }
            ANormalForm anf;
            Module*     anf_mod = syntax_error ? nullptr : cast<Module>(anf.module(mod, 0));

            // SEMA -> LOWERING -> SEMA: the lowering of a valid program is valid
            if (errors.empty()) {
                Array<String> lowered_errors = lowered_sema_errors(anf_mod);
                INFO("the lowered code has sema errors: " << join("\n", lowered_errors));
                CHECK(lowered_errors.empty());
            }

            if (expected != "" && !check_call_type) {
                REQUIRE(expected == str(deduced_type));
            }
            delete anf_mod;
            delete mod;

            if (vm_case || check_call_type) {
                Module*       call_mod = nullptr;
                TypeExpr*     call_type = nullptr;
                Array<String> call_errors;
                std::tie(call_type, call_errors) = sema_it(code, call, call_mod);

                // the call should not introduce new errors
                if (vm_case) {
                    REQUIRE(call_errors == expected_errors);
                }
                if (check_call_type) {
                    REQUIRE(expected == str(call_type));
                }
                delete call_mod;
            }

            kwinfo(outlog(), "<<<<<<<<<<<<<<<<<<<<<<<< DONE");

        }
        i += 1;
    }
}

/*
TEST_CASE("Class_Attribute_Lookup") {
    // Futures tests cases
    run_testcase("sema", "ClassDef_New", sema_cases());
}*/



#if 1
#define GENTEST(name)                                               \
    TEMPLATE_TEST_CASE("SEMA_" #name, #name, name) {                \
        auto cases = get_test_cases("cases", #name);\
        run_testcase("sema", str(nodekind<TestType>()), cases); \
    }

#define X(name, _)
#define SSECTION(name)
#define EXPR(name, _) GENTEST(name)
#define STMT(name, _) GENTEST(name)
#define MOD(name, _)
#define MATCH(name, _)
#define VM(n, m)

NODEKIND_ENUM(X, SSECTION, EXPR, STMT, MOD, MATCH, VM)

#undef X
#undef SSECTION
#undef EXPR
#undef STMT
#undef MOD
#undef MATCH
#undef VM

#undef GENTEST
#endif

// Sema over the register VM programs (tests/rvm/*.py): they are valid python that CPython and
// the VM run, sema should accept them. The programs sema still reports errors for are listed in
// tests/sema/rvm_failures.txt (the metric of the progress of sema): a program that is not listed
// must have no error, a listed one that has none now must be removed from the list.
// Every program is a ctest of its own (sema.<name>, see tests/CMakeLists.txt)
static std::set<std::string> sema_rvm_failures() {
    std::filesystem::path path =
        std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "sema" / "rvm_failures.txt";
    std::ifstream         file(path);
    std::set<std::string> names;
    std::string           line;
    while (std::getline(file, line)) {
        std::size_t comment = line.find('#');
        if (comment != std::string::npos) {
            line = line.substr(0, comment);
        }
        std::istringstream words(line);
        std::string        name;
        if (words >> name) {
            names.insert(name);
        }
    }
    return names;
}

// The declarations of builtins.pyi are shared by every analysis of the process (and the
// threads of the VM): sema reads them, never writes into them. The bytes of their nodes (and of
// the attribute tables of their classes) are compared before and after the analysis of a program
static std::size_t node_size(NodeKind kind) {
    switch (kind) {
#define X(name, _)
#define NODE_SECTION(name)
#define NODE(name, _) \
    case NodeKind::name: return sizeof(name);
        NODEKIND_ENUM(X, NODE_SECTION, NODE, NODE, NODE, NODE, NODE)
#undef X
#undef NODE_SECTION
#undef NODE
    default: return 0;
    }
}

static std::vector<std::string> stub_snapshot() {
    std::vector<std::string>     snapshot;
    std::vector<GCObject const*> stack{builtin_stub().module};
    while (!stack.empty()) {
        GCObject const* obj = stack.back();
        stack.pop_back();
        for (GCObject const* child: obj->get_children()) {
            stack.push_back(child);
        }
        Node const* node = dynamic_cast<Node const*>(obj);
        if (node == nullptr) {
            continue;
        }
        std::string bytes(reinterpret_cast<char const*>(node), node_size(node->kind));
        if (ClassDef const* cls = cast<ClassDef>(const_cast<Node*>(node))) {
            for (ClassDef::Attr const& attr: cls->attributes) {
                bytes.append(reinterpret_cast<char const*>(&attr), sizeof(attr));
            }
        }
        snapshot.push_back(str(node->kind).c_str() + std::string(": ") + bytes);
    }
    return snapshot;
}

static std::string stub_changes(std::vector<std::string> const& before,
                                std::vector<std::string> const& after) {
    if (before.size() != after.size()) {
        return "the number of nodes changed";
    }
    std::string changed;
    for (std::size_t i = 0; i < before.size(); i++) {
        if (before[i] != after[i]) {
            changed += before[i].substr(0, before[i].find(':')) + " ";
        }
    }
    return changed;
}

TEST_CASE("SEMA_rvm_programs") {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";

    // the programs import their sibling modules and the modules of the VM
    ImportLib::instance()->add_to_path(String(folder.string().c_str()));
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };

    std::vector<std::filesystem::path> programs;
    for (auto const& entry: std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());
    REQUIRE(!programs.empty());

    std::set<std::string> failures = sema_rvm_failures();

    for (auto const& program: programs) {
        std::string name = program.stem().string();
        SECTION(name) {
            std::ifstream     file(program);
            std::stringstream code;
            code << file.rdbuf();

            StringBuffer reader(String(code.str().c_str()));
            Lexer        lex(reader);
            Parser       parser(lex);
            Module*      mod = parser.parse_module();
            REQUIRE(!parser.has_errors());

            // as the register VM runs it (rvm::compile_code): the calls are not rewritten
            std::vector<std::string> stub_before = stub_snapshot();
            REQUIRE(stub_before.size() > 1000);  // the nodes of the stub are its children
            SemanticAnalyser sema;
            sema.rewrite_calls = false;
            sema.exec(mod, 0);

            {
                std::string changes = stub_changes(stub_before, stub_snapshot());
                INFO(name << ": sema wrote into the nodes of builtins.pyi: " << changes);
                CHECK(changes.empty());
            }

            std::stringstream errors;
            for (std::size_t i = 0; i < sema.errors.size() && i < 20; i++) {
                errors << "  " << sema.errors[i]->what() << "\n";
            }
            INFO(name << ": " << sema.errors.size() << " sema errors\n" << errors.str());

            // a program importing comptime is complete once its splices are expanded: sema
            // judges the program the folding makes (SEMA -> FOLD -> SEMA)
            bool generated = code.str().find("import comptime") != std::string::npos ||
                             code.str().find("from comptime import") != std::string::npos;
            if (failures.count(name)) {
                INFO("sema accepts the program now: remove it from tests/sema/rvm_failures.txt");
                CHECK(!sema.errors.empty());
            } else if (!generated) {
                CHECK(sema.errors.empty());
            }

            if (generated) {
                comptime::FoldStats folding = comptime::fold_module(mod);
                REQUIRE(folding.errors.empty());
                Array<String>     folded_errors = printed_sema_errors(mod);
                std::stringstream folded_shown;
                for (std::size_t i = 0; i < folded_errors.size() && i < 20; i++) {
                    folded_shown << "  " << folded_errors[i] << "\n";
                }
                INFO(name << ": the folded program has sema errors\n" << folded_shown.str());
                CHECK(folded_errors.empty());

                ANormalForm   folded_anf;
                Module*       folded_lowered        = cast<Module>(folded_anf.module(mod, 0));
                Array<String> folded_lowered_errors = lowered_sema_errors(folded_lowered);
                INFO(name << ": the lowered folded program has " << folded_lowered_errors.size() << " sema errors");
                CHECK(folded_lowered_errors.empty());
                delete folded_lowered;
            }

            // SEMA -> LOWERING -> SEMA: the lowering of a valid program is valid
            if (sema.errors.empty() && !generated) {
                ANormalForm anf;
                Module*     lowered = cast<Module>(anf.module(mod, 0));

                Array<String>     lowered_errors = lowered_sema_errors(lowered);
                std::stringstream shown;
                for (std::size_t i = 0; i < lowered_errors.size() && i < 20; i++) {
                    shown << "  " << lowered_errors[i] << "\n";
                }
                INFO(name << ": the lowered program has sema errors\n" << shown.str());
                CHECK(lowered_errors.empty());
                delete lowered;

                std::string changes = stub_changes(stub_before, stub_snapshot());
                INFO(name << ": the sema of the lowered program wrote into builtins.pyi: " << changes);
                CHECK(changes.empty());

                // SEMA -> FOLD -> SEMA: the folded program is valid, printed and parsed again
                // (when the printer prints the program before the folding back as valid code)
                bool printable = printed_sema_errors(mod).empty();
                comptime::fold_module(mod);
                if (printable) {
                    Array<String>     folded_errors = printed_sema_errors(mod);
                    std::stringstream folded_shown;
                    for (std::size_t i = 0; i < folded_errors.size() && i < 20; i++) {
                        folded_shown << "  " << folded_errors[i] << "\n";
                    }
                    INFO(name << ": the folded program has sema errors\n" << folded_shown.str());
                    CHECK(folded_errors.empty());
                }

                // SEMA -> FOLD -> LOWERING -> SEMA
                ANormalForm   folded_anf;
                Module*       folded_lowered = cast<Module>(folded_anf.module(mod, 0));
                Array<String> folded_lowered_errors = lowered_sema_errors(folded_lowered);
                std::stringstream folded_lowered_shown;
                for (std::size_t i = 0; i < folded_lowered_errors.size() && i < 20; i++) {
                    folded_lowered_shown << "  " << folded_lowered_errors[i] << "\n";
                }
                INFO(name << ": the lowered folded program has sema errors\n" << folded_lowered_shown.str());
                CHECK(folded_lowered_errors.empty());
                delete folded_lowered;

                std::string folded_changes = stub_changes(stub_before, stub_snapshot());
                INFO(name << ": the sema of the folded program wrote into builtins.pyi: " << folded_changes);
                CHECK(folded_changes.empty());
            }
            delete mod;
        }
    }
}

// Sema is sound for what it reports: valid python gets no diagnostic (python would not raise
// it either), what sema cannot know is unknown. Each case is the reduced program of a tests/rvm
// program sema used to reject, with the errors sema must report (none for valid code); a valid
// program also goes SEMA -> LOWERING -> SEMA
struct SoundnessCase {
    const char*              name;
    const char*              code;
    std::vector<std::string> errors;
};

static std::vector<std::string> sema_errors_of(const char* code, bool& lowered_ok) {
    StringBuffer reader{String(code)};
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());

    SemanticAnalyser sema;
    sema.rewrite_calls = false;
    sema.exec(mod, 0);

    std::vector<std::string> errors;
    for (auto& err: sema.errors) {
        errors.push_back(err->what());
    }

    lowered_ok = true;
    if (errors.empty()) {
        ANormalForm   anf;
        Module*       lowered        = cast<Module>(anf.module(mod, 0));
        Array<String> lowered_errors = lowered_sema_errors(lowered);
        for (String const& err: lowered_errors) {
            UNSCOPED_INFO("lowered: " << err);
        }
        lowered_ok = lowered_errors.empty();
        delete lowered;
    }
    delete mod;
    return errors;
}

TEST_CASE("SEMA_Soundness") {
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };

    static const SoundnessCase cases[] = {
        // an operand of unknown type gives an unknown result (`path / "a"` is not a str)
        {"unknown_operand",
         "from pathlib import Path\n"
         "root = Path('x')\n"
         "p = root / 'a' / 'b'\n"
         "p.mkdir()\n",
         {}},
        // bytearray += / *=, memoryview(object=...)
        {"bytearray_inplace",
         "x = bytearray(b'a')\n"
         "x += b'c'\n"
         "x *= 2\n"
         "y = 2 * x + x\n"
         "m = memoryview(object=b'kw')\n",
         {}},
        // python creates the attributes on assignment, anywhere: an attribute stored on any
        // object of the module (later, from outside the class, by setattr) may exist
        {"stored_attributes",
         "class Item:\n"
         "    def __del__(self):\n"
         "        print(self.name, self.size)\n"
         "it = Item()\n"
         "it.name = 'a'\n"
         "setattr(it, 'size', 1)\n"
         "print(it.missing)\n",
         {"AttributeError: 'Item' has no attribute 'missing'"}},
        // setattr with a computed name, __dict__: the attributes are not checked
        {"dynamic_attributes",
         "class P:\n"
         "    pass\n"
         "p = P()\n"
         "p.__dict__.update({'x': 1})\n"
         "print(p.x)\n",
         {}},
        // __new__ receives the class; a constructor assigned in the class body
        {"new_receives_class",
         "class P:\n"
         "    def __new__(cls, v):\n"
         "        print(cls.__name__)\n"
         "        return object.__new__(cls)\n"
         "def init(self, a):\n"
         "    pass\n"
         "class DC:\n"
         "    __init__ = init\n"
         "print(P(1), DC(1).a)\n",
         {}},
        // a walrus in a comprehension binds the name in the enclosing scope (PEP 572)
        {"comprehension_walrus",
         "xs = [1, 2, 3]\n"
         "ys = [y := x * 2 for x in xs]\n"
         "print(ys, y + 1)\n"
         "def g():\n"
         "    pairs = [[(last := a * b) for b in xs] for a in xs if (w := a) > 1]\n"
         "    return last, w, pairs\n"
         "print({k: (v := k * 3) for k in xs}, v, sum(s := x for x in xs), s)\n",
         {}},
        // string annotations are forward references (unknown types), the annotations of the
        // local variables are never evaluated, @no_type_check functions are not typed
        {"annotations",
         "from typing import no_type_check\n"
         "class A:\n"
         "    x: int = 0\n"
         "    me: 'Self'\n"
         "    def f(self, b: 'list[int]' = None) -> 'Dict[str, int]':\n"
         "        n: undefined_name = 1\n"
         "        return {}\n"
         "class B(A):\n"
         "    pass\n"
         "print(B().__annotations__)\n"
         "@no_type_check\n"
         "def untyped(x: int) -> str:\n"
         "    return x\n",
         {}},
        // the imports of `if TYPE_CHECKING:` never run; @dataclass adds __match_args__
        {"type_checking_imports",
         "from typing import TYPE_CHECKING\n"
         "from dataclasses import dataclass\n"
         "if TYPE_CHECKING:\n"
         "    import does_not_exist\n"
         "    from nowhere import thing\n"
         "@dataclass\n"
         "class Point:\n"
         "    x: int\n"
         "    y: int\n"
         "match Point(1, 2):\n"
         "    case Point(a, b):\n"
         "        print(a, b)\n",
         {}},
        // range, generators, coroutines and the dict views are objects of their own types
        {"object_types",
         "r = range(1, 11, 2)\n"
         "print(r.start, r.stop, r.step, r.__bool__(), len(r), r.index(3), 'a' in r, r[0])\n"
         "for i in r:\n"
         "    print(i + 1)\n"
         "gen = (x * x for x in r)\n"
         "print(next(gen), list(gen), gen.__name__, gen.gi_running, sum(x for x in r))\n"
         "def squares(n: int) -> int:\n"
         "    for i in range(n):\n"
         "        yield i * i\n"
         "it = squares(3)\n"
         "print(next(it), it.send(None), it.__qualname__)\n"
         "d = {'a': 1, 'b': 2}\n"
         "k = d.keys()\n"
         "print(len(k), sorted(k & {'a'}), sorted(k | ['z']), k - {'a'}, k ^ {'q'}, d.items() & {('a', 1)})\n"
         "for key, value in d.items():\n"
         "    print(key + '', value + 1)\n"
         "print(d.get(1), 2 in d.values())\n",
         {}},
        {"object_type_errors",
         "r = range(3)\n"
         "print(r.nope)\n"
         "print(len(x for x in r))\n",
         {"AttributeError: 'range' object has no attribute 'nope'",
          "TypeError: object of type 'generator[int]' has no len()"}},
        // async functions return coroutines, await gives what they return
        {"coroutines",
         "async def inner() -> str:\n"
         "    return 'inner'\n"
         "async def outer():\n"
         "    s = await inner()\n"
         "    return s.upper()\n"
         "o = outer()\n"
         "print(o.send(None), o.cr_await, o.cr_running, o.cr_suspended)\n"
         "o.close()\n",
         {}},
        // async with uses __aenter__ / __aexit__; super() has the attributes of the bases
        {"async_with_super",
         "class Resource:\n"
         "    async def __aenter__(self):\n"
         "        return 1\n"
         "    async def __aexit__(self, et, exc, tb):\n"
         "        return False\n"
         "class Registry(dict):\n"
         "    def __init__(self, **kw):\n"
         "        super().__init__(a=1, **kw)\n"
         "async def main():\n"
         "    async with Resource() as r:\n"
         "        print(r)\n"
         "print(Registry(b=2))\n",
         {}},
        {"async_with_protocol",
         "class Plain:\n"
         "    pass\n"
         "async def main():\n"
         "    async with Plain():\n"
         "        pass\n",
         {"TypeError: 'Plain' object does not support the asynchronous context manager protocol"}},
        // names bound by code sema does not see: exec, globals(), builtins, metaclass namespaces
        {"dynamic_names",
         "exec('exec_global = 3')\n"
         "print(exec_global)\n"
         "g = globals()\n"
         "g['y'] = 5\n"
         "print(y)\n",
         {}},
        {"exec_namespace",
         "ns = {'__name__': 'generated'}\n"
         "exec('def bump(n=1):\\n    return n', ns)\n"
         "print(ns['bump'](), ns['bump'].__module__)\n",
         {}},
        {"metaclass_namespace",
         "class Meta(type):\n"
         "    @classmethod\n"
         "    def __prepare__(mcs, name, bases):\n"
         "        return {'injected': 1}\n"
         "    def __init__(cls, name, bases, ns):\n"
         "        super().__init__(name, bases, ns)\n"
         "class C(metaclass=Meta):\n"
         "    print(injected)\n",
         {}},
        // values of different types: the type parameter accepts both, or is unknown
        {"type_param_join",
         "class S(str):\n"
         "    pass\n"
         "class F(float):\n"
         "    pass\n"
         "print(max(S('b'), 'a'), max(F(1.0), 2), {3: 'x'}[F(3.0)], {'abc': 1}[S('abc')])\n",
         {}},
        // operator methods called directly return NotImplemented, builtins have object's methods
        {"operator_methods",
         "d = {'a': 1}\n"
         "s = {1}\n"
         "print((1).__lt__('a'), d.__or__(1), d.__ror__({'z': 0}), s.__rand__({1}), [1].__format__(''))\n"
         "d |= [('b', 2)]\n"
         "s |= {3}\n",
         {}},
        // subclasses of the builtins, __index__, unannotated variables grow
        {"builtin_subclasses",
         "class Registry(dict):\n"
         "    pass\n"
         "r = Registry()\n"
         "r['b'] = 2\n"
         "class I(int):\n"
         "    pass\n"
         "i = I(1)\n"
         "i += 1\n"
         "class Idx:\n"
         "    def __index__(self):\n"
         "        return 3\n"
         "print(range(Idx()), ['a'].index(1))\n"
         "total = 0\n"
         "total += 9223372036854775807\n"
         "total += 10 ** 30\n",
         {}},
        // the bindings of a class body are attributes; del unbinds a name; private parameters
        // are mangled; the attributes of the builtin exceptions are not checked
        {"class_body_names",
         "import math as __m\n"
         "class Box:\n"
         "    type Content = bytes\n"
         "    import math as __alias\n"
         "    for k in range(2):\n"
         "        pass\n"
         "    a, b = 1, 2\n"
         "    def get(self):\n"
         "        return self.Content, self.k, self.a, self.__alias\n"
         "    def __f(self, __a, *, __k=0):\n"
         "        return __a\n"
         "    def call(self):\n"
         "        return self.__f(_Box__a=1, _Box__k=2)\n"
         "type = 3\n"
         "del type\n"
         "print(type(None), list[1, 'a'], list[[int, str]])\n"
         "try:\n"
         "    exit(2)\n"
         "except BaseException as e:\n"
         "    print(e.code)\n"
         "q = Box()\n"
         "q.__class__ = Box\n",
         {}},
        // namespace packages, importers changed at runtime
        {"dynamic_imports",
         "import sys\n"
         "sys.modules['fake'] = sys\n"
         "import fake\n"
         "from fake import answer\n",
         {}},
        {"missing_module", "import missing_xyz\n", {"ModuleNotFoundError: No module named 'missing_xyz'"}},
        {"module_annotation_evaluated", "x: undefined_name = 1\n", {"NameError: name 'undefined_name' is not defined"}},
        // __getattribute__ gives any attribute
        {"getattribute_class",
         "class S:\n"
         "    def __getattribute__(self, name):\n"
         "        return name\n"
         "print(S().anything)\n",
         {}},
        // the value of a type alias is evaluated lazily (also once lowered to a function)
        {"lazy_type_alias", "type Missing = undefined_name\ntype Pair[T] = tuple[T, undefined_name]\n", {}},
        // the lowering writes attributes as __builtin_getattr / __builtin_setattr calls
        // the generics are erased: a type parameter is any type
        {"type_params_erased",
         "def f[T](x: T) -> T:\n    return x\n"
         "print(f(1), f('s'))\n"
         "class Box[T]:\n    def __init__(self, item: T):\n        self.item = item\n"
         "b = Box(1)\n",
         {}},
        // f.__defaults__ = (...): a missing argument might have a default at runtime
        {"reassigned_defaults", "def f(x):\n    return x\nf.__defaults__ = (5,)\nprint(f())\n", {}},
        // builtins.__import__ = hook: an import binds whatever the hook returns
        {"import_hook", "import builtins\nbuiltins.__import__ = lambda *a: 42\nimport anything\n", {}},
        {"lowered_builtins_store", "import builtins\nbuiltins.injected = 1\nprint(injected)\n", {}},
        // a function or a method can use a class or a function of the module defined after it
        // (a nested function using a local of the enclosing function bound after it is a NameError)
        {"forward_references",
         "def make() -> Point:\n"
         "    return Point(1, 2)\n"
         "def make_any():\n"
         "    return Point(3, 4)\n"
         "class Point:\n"
         "    def __init__(self, x: int, y: int):\n"
         "        self.x = x\n"
         "        self.y = y\n"
         "class A:\n"
         "    def other(self) -> B:\n"
         "        return B()\n"
         "class B:\n"
         "    pass\n"
         "def outer():\n"
         "    def inner():\n"
         "        return later\n"
         "    later = 1\n"
         "    return inner\n"
         "print(make().x + make_any().y, A().other().__class__.__name__)\n"
         "try:\n"
         "    outer()()\n"
         "except NameError:\n"
         "    pass\n",
         {"NameError: name 'later' is not defined"}},
        // the names a function or a class binds in its body (a nested function, a method) are not
        // names of the module: another function of the module cannot use them
        {"forward_references_not_module_names",
         "def f():\n"
         "    def helper():\n"
         "        return 1\n"
         "    return helper()\n"
         "def g():\n"
         "    return helper()\n"
         "class C:\n"
         "    def meth(self):\n"
         "        return 1\n"
         "def h():\n"
         "    return meth()\n",
         {"NameError: name 'helper' is not defined",
          "NameError: name 'meth' is not defined"}},
    };

    for (SoundnessCase const& c: cases) {
        SECTION(c.name) {
            bool                     lowered_ok = true;
            std::vector<std::string> errors     = sema_errors_of(c.code, lowered_ok);
            std::stringstream        shown;
            for (std::string const& err: errors) {
                shown << "  " << err << "\n";
            }
            INFO(c.name << "\n" << c.code << "errors:\n" << shown.str());
            CHECK(errors == c.errors);
            CHECK(lowered_ok);
        }
    }
}
