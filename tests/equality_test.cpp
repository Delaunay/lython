#include <catch2/catch_all.hpp>

// Kiwi
#include "ast/ops.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "utilities/printing.h"
#include "utilities/strings.h"
#include "logging/logging.h"

// Test
//#include "cases.h"
#include "cases_sample.h"
#include "libtest.h"

using namespace lython;

#define TEST_PARSING(code) \
    SECTION(#code) { REQUIRE(strip(parse_it(code())) == strip(code())); }

void run_testcase_notequal();

TEST_CASE("Equality_notequal") { run_testcase_notequal(); }

Array<Array<TestCase>> const& Not_Equal_examples() {
    static Array<Array<TestCase>> ex = {
        {
            // node kind is different
            {"continue"},
            {"pass"},
        },
        {
            // value is different
            {"1"},
            {"2"},
        },
        {
            /// type is different
            {"1"},
            {"1.2"},
        },
        {
            // variable name is different
            {"a"},
            {"b"},
        },
    };
    return ex;
}

// Equality is longest when checking for code that are equals
// Unequal code will fail very fast as node kind will be different
inline bool equal_it(String code_a, String code_b) {

    StringBuffer reader1(code_a);
    Lexer        lex1(reader1);
    Parser       parser1(lex1);
    Module*      mod1 = parser1.parse_module();
    lyassert(mod1->body.size() > 0, "Should parse more than one expression");

    StringBuffer reader2(code_b);
    Lexer        lex2(reader2);
    Parser       parser2(lex2);
    Module*      mod2 = parser2.parse_module();
    lyassert(mod2->body.size() > 0, "Should parse more than one expression");

    auto a        = mod1->body[0];
    auto b        = mod2->body[0];
    auto is_equal = equal(a, b);

    delete mod1;
    delete mod2;
    return is_equal;
}

inline bool equal_it(String code_a) { return equal_it(code_a, code_a); }

void run_testcase_notequal() {
    auto& cases = Not_Equal_examples();

    kwinfo(outlog(), "Testing {}", "NotEqual");
    for (auto& c: cases) {
        auto a = c[0];
        auto b = c[1];

        REQUIRE(equal_it(a.code, b.code) == false);
        kwinfo(outlog(), "<<<<<<<<<<<<<<<<<<<<<<<< DONE");
    }
}

void run_testcase(String const& name, Array<TestCase> cases) {
    kwinfo(outlog(), "Testing {}", name);
    for (auto& c: cases) {
        REQUIRE(equal_it(c.code) == true);
        kwinfo(outlog(), "<<<<<<<<<<<<<<<<<<<<<<<< DONE");
    }
}

// the nodes the parser does not make: a type variable is a type sema builds for the type
// parameters of a definition (PEP 695). It is a leaf, equal to itself and to a copy of itself
// with the same name and the same definition
TEST_CASE("Equal_type_variable") {
    Module root;

    // the type variable sema makes for the parameter `T` of `def f[T](x: T) -> T`, with the
    // type of the parameter and of the return annotation resolved
    String code = "def f[T](x: T) -> T:\n    return x\n";
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(mod->body.size() == 1);

    FunctionDef* def = cast<FunctionDef>(mod->body[0]);
    REQUIRE(def != nullptr);
    REQUIRE(def->type_params.size() == 1);

    SemanticAnalyser sema;
    sema.exec(mod, 0);
    REQUIRE(sema.errors.empty());

    // one type variable per parameter, cached on the definition
    REQUIRE(def->param_types.size() == 1);
    TypeVarType* var = def->param_types[0];
    REQUIRE(var != nullptr);
    REQUIRE(var->kind == NodeKind::TypeVarType);
    REQUIRE(str(var->name) == "T");
    REQUIRE(var->def == def);

    // the parameter and the return annotation resolved to it
    REQUIRE(def->type != nullptr);
    REQUIRE(equal(def->type->args[0], var) == true);
    REQUIRE(equal(def->type->returns, var) == true);

    // the same node is equal to itself, a copy of it (the same name, the same definition) too
    TypeVarType* same = root.new_object<TypeVarType>();
    same->name        = "T";
    same->def         = def;
    REQUIRE(equal(static_cast<ExprNode*>(same), static_cast<ExprNode*>(var)) == true);

    // the type variable of a parameter of another definition is another type
    TypeVarType* other = root.new_object<TypeVarType>();
    other->name        = "T";
    REQUIRE(equal(static_cast<ExprNode*>(other), static_cast<ExprNode*>(var)) == false);

    // it is a leaf: no circle in it, and it prints as the name of the parameter
    REQUIRE(!has_circle(static_cast<ExprNode*>(var)));
    StringStream out;
    print(static_cast<ExprNode const*>(var), out);
    REQUIRE(out.str() == "T");

    // Box[T]: the subscript of a generic class keeps its arguments, the argument is the type
    // variable of the parameter of the class. The annotation of the return of `pick` is the one
    // that shows it: the annotation of the name `b` of the body of `pick` is read as a value
    // (the subscript of a name of a body is evaluated, python does), so it is the class itself
    String subscript = "class Box[T]:\n    def __init__(self, item: T):\n        self.item = item\n\n"
                       "def pick[T](x: T) -> Box[T]:\n"
                       "    b: Box[T] = Box(x)\n"
                       "    return b\n";
    StringBuffer sub_reader(subscript);
    Lexer        sub_lex(sub_reader);
    Parser       sub_parser(sub_lex);
    Module*      sub_mod = sub_parser.parse_module();
    REQUIRE(sub_mod->body.size() > 0);

    SemanticAnalyser sub_sema;
    sub_sema.exec(sub_mod, 0);
    for (std::unique_ptr<SemaException> const& error: sub_sema.errors) {
        INFO("the analysis of the program has an error: " << error->what());
    }
    REQUIRE(sub_sema.errors.empty());

    // the type of the annotation of the parameter `x` of `pick`: its type variable, and the
    // return annotation is the subscript of the class parameterized by it
    FunctionDef* pick = cast<FunctionDef>(sub_mod->body[1]);
    REQUIRE(pick != nullptr);
    REQUIRE(pick->type != nullptr);
    REQUIRE(pick->type->args.size() == 1);
    StringStream arg;
    print(pick->type->args[0], arg);
    REQUIRE(arg.str() == "T");

    StringStream printed;
    print(pick->type->returns, printed);
    REQUIRE(pick->type->returns != nullptr);
    // the type parameter of the annotation is the type variable of the parameter of the class
    REQUIRE(printed.str() == "Box[T]");

    delete sub_mod;
    delete mod;
}

// a type variable is a type of a program: `x: T` resolves to the variable of the parameter of
// the definition, the subscript of a generic class keeps its arguments, and the analysis of a
// program that uses them has no error (the generics are not erased any more)
TEST_CASE("Type_variable_is_a_type") {
    // the annotation of a generic function is the type variable of its parameter
    auto generic_function = "def f[T](x: T) -> T:\n    return x\n";
    // a type variable in a container type
    auto generic_container = "def g[T](xs: list[T]) -> T:\n    return xs[0]\n";
    // the annotation of a generic class
    auto generic_class = "class Pair[T]:\n"
                         "    def __init__(self, first: T, second: T):\n"
                         "        self.first = first\n";
    // the subscript of a generic class, with its arguments
    auto subscripted = "class Holder[T]:\n"
                       "    def __init__(self, item: T):\n"
                       "        self.item = item\n\n"
                       "b: Holder[int] = Holder(1)\n";
    // a type variable of a generic class in a container type
    auto nested = "class Bag[T]:\n"
                  "    def __init__(self, items: list[T]):\n"
                  "        self.items = items\n\n"
                  "d: dict[str, Bag[int]] = {}\n";
    // a type variable used as a value: `T` is still a name of the definition, not a NameError
    // (the program of tests/rvm/type_params.py, its body is analysed with the module)
    auto as_value = "def outer[T]():\n"
                    "    def inner():\n"
                    "        return T\n"
                    "    return inner\n"
                    "outer()()\n";
    // the same program without the type parameter: the name is a name of the function
    auto plain_value = "def outer():\n"
                      "    def inner():\n"
                      "        return 1\n"
                      "    return inner\n"
                      "outer()()\n";

    for (String const& code: {generic_function, generic_container, generic_class, subscripted,
                              nested, as_value, plain_value}) {
        SECTION(code.c_str()) {
            StringBuffer reader(code);
            Lexer        lex(reader);
            Parser       parser(lex);
            Module*      mod = parser.parse_module();
            REQUIRE(mod->body.size() > 0);

            SemanticAnalyser sema;
            sema.exec(mod, 0);
            Array<String> errors;
            for (auto const& error: sema.errors) {
                errors.push_back(error->what());
            }
            INFO("the program has sema errors: " << join("\n", errors));
            REQUIRE(errors.empty());
            delete mod;
        }
    }
}

#define GENTEST(name)                                               \
    TEMPLATE_TEST_CASE("EQUAL_" #name, #name, name) {               \
        auto cases = get_test_cases("cases", #name);\
        run_testcase(str(nodekind<TestType>()), cases); \
    }

// a type variable is a type sema makes, the parser never parses one: its cases are the generic
// programs of Equal_type_variable above, there is no case file for them
#define GENTEST_SEMA(name)                                          \
    TEMPLATE_TEST_CASE("EQUAL_" #name, #name, name) {               \
        if constexpr (!std::is_same_v<TestType, TypeVarType>) {     \
            auto cases = get_test_cases("cases", #name);            \
            run_testcase(str(nodekind<TestType>()), cases);         \
        }                                                           \
    }

#define X(name, _)
#define SSECTION(name)
#define EXPR(name, _) GENTEST_SEMA(name)
#define STMT(name, _) GENTEST(name)
#define MOD(name, _)
#define MATCH(name, _)
#define VM(n, m)

// every kind the parser makes, the ones of tests/cases/cases/<name>.py
NODEKIND_ENUM(X, SSECTION, EXPR, STMT, MOD, MATCH, VM)

#undef X
#undef SSECTION
#undef EXPR
#undef STMT
#undef MOD
#undef MATCH
#undef VM

#undef GENTEST

// has_circle reports cycles, a node shared by two branches is not one
TEST_CASE("Circle_shared_node_is_not_a_cycle") {
    Module root;

    // (list[None]) -> None with the same None node used twice
    BuiltinType* none = root.new_object<BuiltinType>();
    none->name        = "None";

    ArrayType* list = root.new_object<ArrayType>();
    list->value     = none;

    Arrow* arrow = root.new_object<Arrow>();
    REQUIRE(arrow->add_arg_type(list));
    arrow->returns = none;
    REQUIRE(!has_circle(arrow));

    // list[list[...]] that contains itself
    ArrayType* inner = root.new_object<ArrayType>();
    ArrayType* outer = root.new_object<ArrayType>();
    outer->value     = inner;
    inner->value     = outer;
    REQUIRE(has_circle(outer));

    // an arrow taking itself
    REQUIRE(!arrow->add_arg_type(arrow));
    inner->value = arrow;
    REQUIRE(!arrow->add_arg_type(outer));
}
