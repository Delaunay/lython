#!/usr/bin/env python3
"""Add the ownership tests to sema_test.cpp and vm_test.cpp, keeping the line endings."""
import subprocess
import sys


def load(path):
    data = subprocess.run(["git", "show", "HEAD:" + path], capture_output=True).stdout
    return data.decode("utf-8").replace("\r\n", "\n"), b"\r\n" in data


def save(path, text, crlf):
    text = text.replace("\r\n", "\n")
    if crlf:
        text = text.replace("\n", "\r\n")
    open(path, "wb").write(text.encode("utf-8"))


SEMA_TESTS = '''
// The types sema builds belong to the module it analyses: a type made from a node of another
// module (the declarations of builtins.pyi, an imported class or function) must not point into
// that AST, or deleting the module leaves the type dangling. The types sema returns are the
// types of the module, the ones it cached on a class of builtins.pyi are the ones of the stub
static void collect_ownership(GCObject const* root, Array<String>& out) {
    std::unordered_map<GCObject*, int> seen;
    const_cast<GCObject*>(root)->audit_ownership(root, out, seen);
}

static void analyse_module(String const& code, Module*& mod) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    mod          = parser.parse_module();
    REQUIRE(!parser.has_errors());

    ImportLib::instance()->add_to_path(test_modules_path());
    SemanticAnalyser sema;
    sema.exec(mod, 0);
    for (auto& err: sema.errors) {
        UNSCOPED_INFO(err->what());
    }
    REQUIRE(sema.errors.empty());
}

// every type sema made for a module is owned by it: the declarations of builtins.pyi and the
// AST of an imported module are never pointed into (deleting them would leave the types of the
// module dangling)
TEST_CASE("SEMA_Module_Ownership") {
    Module* mod = nullptr;
    analyse_module(String("class Point:\\n"
                          "    def __init__(self, x: int, y: int = 0):\\n"
                          "        self.x = x\\n"
                          "        self.y = y\\n"
                          "    def get(self) -> int:\\n"
                          "        return self.x\\n"
                          "p = Point(1, 2)\\n"
                          "q = p.get()\\n"

                          "r = len([1, 2])\\n"
                          "s = 'a'.upper()\\n"
                          "t = range(3)\\n"
                          "def f(a: int) -> int:\\n"
                          "    return a\\n"
                          "u = f(1)\\n"),
                   mod);

    Array<String> owned;
    collect_ownership(mod, owned);
    std::stringstream shown;
    for (String const& message: owned) {
        shown << "  " << message << "\\n";
    }
    INFO("the types of the module are not owned by it:\\n" << shown.str());
    CHECK(owned.empty());

    // the type of a class of the program is cached on the class (its AST), the type of a class
    // of builtins.pyi is not: the stub is shared by every analysis of the process
    ClassDef* point = cast<ClassDef>(find(mod->body, StringRef("Point")));
    REQUIRE(point != nullptr);
    REQUIRE(point->ctor_t != nullptr);
    REQUIRE(point->ctor_t->get_gc_parent() == mod);

    delete mod;
}

// the types of the declarations of builtins.pyi (the classes sema reads to type a call to len,
// range, ...) are the ones of the stub: they are shared by every analysis of the process and
// are never owned by a module
TEST_CASE("SEMA_Builtin_Ownership") {
    Module* mod = nullptr;
    analyse_module(String("r = len([1, 2])\\n"
                          "t = range(3)\\n"
                          "s = 'a'.upper()\\n"
                          "u = list((1, 2))\\n"),
                   mod);

    Array<String> owned;
    collect_ownership(mod, owned);
    std::stringstream shown;
    for (String const& message: owned) {
        shown << "  " << message << "\\n";
    }
    INFO("the types of the module are not owned by it:\\n" << shown.str());
    CHECK(owned.empty());

    // the classes of the stub are shared, their constructor type is not cached on them (it
    // would belong to the module that analysed them last)
    for (String const& name: Array<String>{"list", "range", "str"}) {
        ClassDef* cls = cast<ClassDef>(find(mod->body, StringRef(name)));
        if (cls == nullptr) {
            continue;  // the name is bound to the builtin type, not to the declaration
        }
        CHECK(cls->shared);
        CHECK(cls->ctor_t == nullptr);
    }

    delete mod;
}
'''

VM_TEST = '''
// the module a native builder makes is owned by the ImportLib that gave it (newmodule), the
// types sema builds for it belong to that module: deleting the module does not leave types
// that point into another module's AST
TEST_CASE("NativeModule_Ownership") {
    ImportLib& imported = *ImportLib::instance();

    NativeModuleBuilder nativemodule("ownership_module", imported);
    nativemodule
        .def<&compile_time_add>("add", "a", "b")
        .klass<Pnt>("Point")
            .constructor<int, int>({"x", "y"})
            .def<&Pnt::add>("add", "self", "b")
        .end();

    Module* mod = nativemodule.get_module();
    REQUIRE(mod != nullptr);
    REQUIRE(imported.add_module("ownership_module", mod));

    // the types sema made for the module (the arrows of its functions, the types of its
    // arguments) are owned by it, not by the module sema analysed before
    Array<String> owned;
    std::unordered_map<GCObject*, int> seen;
    mod->audit_ownership(mod, owned, seen);
    std::stringstream shown;
    for (String const& message: owned) {
        shown << "  " << message << "\\n";
    }
    INFO("the types of the native module are not owned by it:\\n" << shown.str());
    CHECK(owned.empty());
}
'''

text, crlf = load("tests/sema_test.cpp")
anchor = '\nTEST_CASE("SEMA_ClassDef_Attribute") {'
assert anchor in text
text = text.replace(anchor, SEMA_TESTS + anchor, 1)
save("tests/sema_test.cpp", text, crlf)

text, crlf = load("tests/vm_test.cpp")
anchor = 'TEST_CASE("VM_BinOp")'
assert anchor in text
text = text.replace(anchor, VM_TEST.strip() + "\n\n" + anchor, 1)
save("tests/vm_test.cpp", text, crlf)

print("tests added")