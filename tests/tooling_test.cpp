//
// The code query library (src/tooling): the modules of a program, their symbol table, the uses of
// their names and the edges of their call graph.
//

#include <algorithm>

#include <catch2/catch_all.hpp>

#include "revision_data.h"
#include "rvm/library.h"
#include "tooling/module.h"

#include "os/files.h"
#include "sema/importlib.h"

#include <filesystem>

namespace fs = std::filesystem;

using namespace lython;
using namespace lython::tooling;

namespace {

String fixture(String const& name) {
    return String(_SOURCE_DIRECTORY) + "/tests/tooling/" + name;
}

// the modules the runtime provides are not read: the index does not set the hook of the process
// wide ImportLib (see docs/tooling.rst), the caller does, like `lython lint` does. The working
// directory of the process is searched first by default (python's own rule,
// ImportLib::lookup_module): it is searched again whatever a test before this one did to the cache
struct RuntimeModules {
    std::function<bool(String const&)> previous;
    bool                                previous_cwd;

    RuntimeModules() {
        previous = ImportLib::instance()->runtime_module;
        ImportLib::instance()->runtime_module = [](String const& name) {
            return rvm::provides_module(std::string(name.c_str()));
        };
        previous_cwd    = ImportLib::instance()->search_cwd;
        ImportLib::instance()->search_cwd = true;
    }
    ~RuntimeModules() {
        ImportLib::instance()->runtime_module = previous;
        ImportLib::instance()->search_cwd     = previous_cwd;
    }
};

// the definitions of `name` in the symbol table
Definition const* symbol(SourceIndex const& index, String const& name) {
    auto found = index.symbols().find(name);
    return found == index.symbols().end() ? nullptr : &found->second;
}

// the uses of the name `name`, in the order they were found
Array<Use> uses_of(SourceIndex const& index, String const& name) {
    Array<Use> found;
    for (Use const& use: index.uses()) {
        if (use.target.name == name) {
            found.push_back(use);
        }
    }
    return found;
}

bool has_note(Array<String> const& notes, String const& what) {
    for (String const& note: notes) {
        if (note.find(what.c_str()) != String::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("Tooling_Symbol_Table") {
    RuntimeModules runtime;

    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    ModuleSource* entry = index.load(fixture("fixture.py"));
    REQUIRE(entry != nullptr);
    REQUIRE(index.entry() == entry);
    REQUIRE(entry->mod != nullptr);
    REQUIRE(entry->sema != nullptr);
    // sema ran on the module before its imports were loaded: `import mod` and `import sys` are
    // ModuleNotFoundError here, the index still has them (see Tooling_Imports)
    REQUIRE(entry->error);

    index.load_imports();
    index.build();

    // the entry module is the first one, the imported one is loaded from its own file
    REQUIRE(index.modules().size() == 2);
    REQUIRE(index.modules()[1]->name == "mod");
    REQUIRE(index.modules()[1]->file == fixture("mod.py"));

    // the table is keyed by "module.name": the entry module is the empty one, so its names are
    // the bare ones
    auto f = symbol(index, "f");
    REQUIRE(f != nullptr);
    REQUIRE(f->kind == TargetKind::Function);
    REQUIRE(f->file == fixture("fixture.py"));
    REQUIRE(f->module == "");
    REQUIRE(f->signature == "def f(a, b = 1)");
    REQUIRE(f->range.lineno == 5);
    REQUIRE(cast<FunctionDef>(f->node) != nullptr);

    auto g = symbol(index, "g");
    REQUIRE(g != nullptr);
    REQUIRE(g->kind == TargetKind::Function);
    REQUIRE(g->signature == "def g()");

    auto h = symbol(index, "h");
    REQUIRE(h != nullptr);
    REQUIRE(h->kind == TargetKind::Function);

    auto c = symbol(index, "C");
    REQUIRE(c != nullptr);
    REQUIRE(c->kind == TargetKind::Class);

    auto m = symbol(index, "C.m");
    REQUIRE(m != nullptr);
    REQUIRE(m->kind == TargetKind::Method);
    REQUIRE(m->signature == "def m(self)");
    REQUIRE(m->range.lineno == 18);

    auto alias = symbol(index, "alias");
    REQUIRE(alias != nullptr);
    REQUIRE(alias->kind == TargetKind::Variable);

    auto rec = symbol(index, "rec");
    REQUIRE(rec != nullptr);
    REQUIRE(rec->kind == TargetKind::Function);

    auto apply = symbol(index, "apply");
    REQUIRE(apply != nullptr);
    REQUIRE(apply->kind == TargetKind::Function);
    REQUIRE(apply->signature == "def apply(fn, x)");

    // the imported module has its own symbol table, under its own name, in its own file
    auto k = symbol(index, "mod.k");
    REQUIRE(k != nullptr);
    REQUIRE(k->kind == TargetKind::Function);
    REQUIRE(k->file == fixture("mod.py"));
    REQUIRE(k->module == "mod");

    // the names of the entry module are found by name
    REQUIRE(index.find("f").size() == 1);
    REQUIRE(index.find("f")[0].name == "f");
    REQUIRE(index.find("no_such_name").empty());

    // a second build() rebuilds the same table (the methods are not lost)
    index.build();
    REQUIRE(symbol(index, "C.m") != nullptr);
    REQUIRE(symbol(index, "mod.k") != nullptr);
}

TEST_CASE("Tooling_Uses") {
    RuntimeModules runtime;

    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    index.load(fixture("fixture.py"));
    index.load_imports();
    index.build();
    index.collect();

    // f: the call of g, the call of the method of C, the assignment `alias = f`, the callback
    // argument of `apply(f, 2)`
    Array<Use> f = uses_of(index, "f");
    REQUIRE(f.size() == 4);

    // the uses are in the order of the file, whatever the walk visits first
    std::sort(f.begin(), f.end(), [](Use const& left, Use const& right) {
        return left.range.lineno < right.range.lineno;
    });

    REQUIRE(f[0].kind == UseKind::Call);
    REQUIRE(f[0].enclosing == "g");
    REQUIRE(f[0].range.lineno == 10);
    REQUIRE(f[0].line == "    f(1)");
    REQUIRE(f[0].resolved);
    REQUIRE(f[0].target.kind == TargetKind::Function);
    REQUIRE(f[0].file == fixture("fixture.py"));

    REQUIRE(f[1].kind == UseKind::Call);
    REQUIRE(f[1].enclosing == "C.m");
    REQUIRE(f[1].range.lineno == 19);

    // `alias = f`: f is read, the target of the assignment is written
    REQUIRE(f[2].kind == UseKind::Read);
    REQUIRE(f[2].enclosing == "<module>");
    REQUIRE(f[2].range.lineno == 22);

    REQUIRE(f[3].kind == UseKind::Read);
    REQUIRE(f[3].enclosing == "<module>");
    REQUIRE(f[3].range.lineno == 37);

    // the enclosing definition of every use is the definition it was found in
    for (Use const& use: index.uses()) {
        if (use.kind == UseKind::Import) {
            continue;
        }
        REQUIRE_FALSE(use.enclosing.empty());
    }

    // `alias` is bound once and called once, `rec` calls itself, `apply` is called with its
    // callback and calls it
    auto alias_uses = uses_of(index, "alias");
    REQUIRE(alias_uses.size() == 2);
    REQUIRE(alias_uses[0].kind == UseKind::Write);
    REQUIRE(alias_uses[1].kind == UseKind::Call);

    // `rec` is defined and calls itself: the call of the definition is the definition itself
    auto rec_uses = uses_of(index, "rec");
    REQUIRE(rec_uses.size() >= 1);

    // `apply` is called with its callback: the callback itself is a parameter, it has no
    // definition to resolve to, but its name is there
    auto apply_uses = uses_of(index, "apply");
    REQUIRE(apply_uses.size() == 1);
    REQUIRE(apply_uses[0].kind == UseKind::Call);

    // a tuple target writes both of its names, a chained assignment writes both of its targets
    SourceIndex shapes;
    shapes.load(fixture("shapes.py"));
    shapes.build();
    shapes.collect();
    for (String const& name: {"a", "b", "c", "d"}) {
        bool saw_write = false;
        for (Use const& use: shapes.uses()) {
            if (use.target.name == name && use.kind == UseKind::Write &&
                use.range.lineno >= 27 && use.range.lineno <= 28) {
                saw_write = true;
            }
        }
        REQUIRE(saw_write);
    }

    // the names of the module are in the table, every target of an assignment included
    for (String const& name: {"a", "b", "c", "d"}) {
        REQUIRE(symbol(shapes, name) != nullptr);
        REQUIRE(symbol(shapes, name)->kind == TargetKind::Variable);
    }

    // a name that resolves to nothing keeps its own name (a parameter, a local)
    for (Use const& use: index.uses()) {
        if (use.kind == UseKind::Import) {
            continue;
        }
        REQUIRE_FALSE(use.target.name.empty());
    }
}

TEST_CASE("Tooling_Call_Graph") {
    RuntimeModules runtime;

    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    index.load(fixture("fixture.py"));
    index.load_imports();
    index.build();
    index.collect();

    // one edge per call: f(1), g(), f(self), alias(), rec(n - 1), fn(x), apply(f, 2), mod.k()
    REQUIRE(index.calls().size() == 8);

    auto const& first = index.calls()[0];
    REQUIRE(first.site.enclosing == "g");
    REQUIRE(first.site.range.lineno == 10);
    REQUIRE(first.site.line == "    f(1)");
    REQUIRE(first.callee.name == "f");
    REQUIRE(first.callee.kind == TargetKind::Function);
    // the arguments are the ones as written: the analyser fills in the default values of the call
    // it checked (`f(1)` of `def f(a, b=1)` carries the `b=1` it supplied)
    REQUIRE(first.arguments == "(1)");
    REQUIRE_FALSE(first.variadic);

    // `mod.k()`: the callee is the definition of the imported module
    bool found_mod_k = false;
    for (CallSite const& call: index.calls()) {
        if (call.callee.name == "k" && call.callee.module == "mod") {
            found_mod_k = true;
            REQUIRE(call.callee.file == fixture("mod.py"));
            REQUIRE(call.callee.kind == TargetKind::Function);
            REQUIRE(call.site.enclosing == "<module>");
            REQUIRE(call.arguments == "()");
            // the callee of `mod.k()` is the definition of k of the module
            REQUIRE(call.callee.module == "mod");
        }
    }
    REQUIRE(found_mod_k);

    // the callback of `apply`: the callee is the name of the parameter, not a definition
    bool found_callback = false;
    for (CallSite const& call: index.calls()) {
        if (call.site.enclosing == "apply") {
            found_callback = true;
            REQUIRE(call.arguments == "(x)");
            REQUIRE_FALSE(call.variadic);
        }
    }
    REQUIRE(found_callback);
}

TEST_CASE("Tooling_Imports") {
    RuntimeModules runtime;

    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    index.load(fixture("fixture.py"));
    REQUIRE(index.load_imports());
    index.build();
    index.collect();

    // `import mod` is an import of the entry module
    auto mod = symbol(index, "mod");
    REQUIRE(mod != nullptr);
    REQUIRE(mod->kind == TargetKind::Import);
    REQUIRE_FALSE(mod->native);

    // the name is bound to the module the index loaded from its own file. `mod` is bound to it
    // here because sema read the same file for itself (the import library of the index is given
    // the directory of the fixture): a name is bound to the module of the table only, never to one
    // sema read out of a file the index never loaded
    auto loaded = index.module_bound_to("mod");
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->file == fixture("mod.py"));

    // `import sys`: the runtime provides it, the index does not read it
    auto sys = symbol(index, "sys");
    REQUIRE(sys != nullptr);
    REQUIRE(sys->kind == TargetKind::NativeModule);
    REQUIRE(sys->native);

    REQUIRE(has_note(index.unresolved_notes(), "provided by the runtime"));

    // the notes are the same however many times load_imports is called: a module already walked
    // is not walked again
    index.load_imports();
    REQUIRE(index.unresolved_notes().size() == 1);
    REQUIRE(index.modules().size() == 2);

    // the imports are uses of their own
    bool import_use = false;
    for (Use const& use: index.uses()) {
        if (use.kind == UseKind::Import) {
            import_use = true;
            REQUIRE(use.enclosing == "<module>");
        }
    }
    REQUIRE(import_use);
}

TEST_CASE("Tooling_Multiple_Modules") {
    RuntimeModules runtime;

    // two modules that define the same name keep both definitions: the table is keyed by
    // "module.name", the entry module is the empty one
    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    index.load(fixture("shadow.py"));
    index.load_imports();
    index.build();
    index.collect();

    REQUIRE(index.modules().size() == 2);

    auto own = symbol(index, "f");
    auto other = symbol(index, "shadowed.f");
    REQUIRE(own != nullptr);
    REQUIRE(other != nullptr);
    REQUIRE(own->file == fixture("shadow.py"));
    REQUIRE(other->file == fixture("shadowed.py"));

    // `import shadowed` and `import shadowed as sh` bind the same module, under two names: the
    // module the index loaded, the one of the table. sema did not read `shadowed` for itself (its
    // analyser has no search path here), so the name is not bound to a module of its own
    REQUIRE(index.module_bound_to("shadowed") != nullptr);
    REQUIRE(index.module_bound_to("sh") != nullptr);
    REQUIRE(index.module_bound_to("sh")->file == fixture("shadowed.py"));

    // the attribute of the alias resolves through the module the index loaded
    bool alias_call = false;
    for (CallSite const& call: index.calls()) {
        if (call.site.enclosing == "<module>" && call.callee.name == "g" &&
            call.callee.module == "shadowed") {
            alias_call = true;
            REQUIRE(call.callee.kind == TargetKind::Function);
            REQUIRE(call.callee.file == fixture("shadowed.py"));
        }
    }
    REQUIRE(alias_call);

    // a name the module does not have is not resolved: the call of it keeps its own name and no
    // definition (the receiver of it is the module)
    bool missing = false;
    for (CallSite const& call: index.calls()) {
        if (call.site.range.lineno == 11) {
            missing = true;
            REQUIRE_FALSE(call.callee.resolved());
            REQUIRE(call.callee.name == "nope");
            REQUIRE(call.callee.kind == TargetKind::Unknown);
            REQUIRE(call.site.enclosing == "<module>");
        }
    }
    REQUIRE(missing);
}

TEST_CASE("Tooling_Nested_Shape") {
    RuntimeModules runtime;

    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    index.load(fixture("shapes.py"));
    index.load_imports();
    index.build();
    index.collect();

    // a nested class: its methods are "Outer.Inner.im", the base of a class is a use of the class
    REQUIRE(symbol(index, "Outer.Inner.im") != nullptr);
    REQUIRE(symbol(index, "D.dm") != nullptr);
    REQUIRE(symbol(index, "D")->kind == TargetKind::Class);

    // every target of an assignment and every element of a tuple target is bound
    REQUIRE(symbol(index, "a") != nullptr);
    REQUIRE(symbol(index, "b") != nullptr);
    REQUIRE(symbol(index, "c") != nullptr);
    REQUIRE(symbol(index, "d") != nullptr);

    // the imports nested in an `if` and in a `try` are followed and bound
    REQUIRE(symbol(index, "late") != nullptr);
    REQUIRE(symbol(index, "in_try") != nullptr);

    // `from shadowed import g as helper` binds helper
    REQUIRE(symbol(index, "helper") != nullptr);

    // the base of `class D(Outer)` is a use of the class, in the scope around the class
    bool base_use = false;
    for (Use const& use: index.uses()) {
        if (use.target.name == "Outer" && use.range.lineno == 22) {
            base_use = true;
            REQUIRE(use.kind == UseKind::Read);
            REQUIRE(use.enclosing == "<module>");
            REQUIRE(use.resolved);
            REQUIRE(use.target.kind == TargetKind::Class);
        }
    }
    REQUIRE(base_use);

    // the relative import, the missing module and the native one are notes
    REQUIRE(has_note(index.unresolved_notes(), "relative import"));
    REQUIRE(has_note(index.unresolved_notes(), "nosuchmod"));
    REQUIRE(has_note(index.unresolved_notes(), "provided by the runtime"));

    // the import of a relative module is a use of the name it binds
    bool relative_use = false;
    for (Use const& use: index.uses()) {
        if (use.kind == UseKind::Import && use.target.name == "rel") {
            relative_use = true;
        }
    }
    REQUIRE(relative_use);
}

TEST_CASE("Tooling_Syntax_Error") {
    RuntimeModules runtime;

    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    ModuleSource* entry = index.load(fixture("broken.py"));
    REQUIRE(entry != nullptr);
    REQUIRE(entry->error);

    // the module is still indexed: the names it binds are in the symbol table
    index.build();
    index.collect();
    REQUIRE(symbol(index, "ok") != nullptr);
    REQUIRE(symbol(index, "ok")->kind == TargetKind::Function);

    // the diagnostics of the parser are collected, not reported
    REQUIRE_FALSE(index.diagnostics().empty());
}

TEST_CASE("Tooling_Missing_File") {
    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    REQUIRE(index.load("/no/such/file.py") == nullptr);
    REQUIRE(index.modules().empty());
    REQUIRE(index.entry() == nullptr);
}
TEST_CASE("Tooling_Method_Calls") {
    RuntimeModules runtime;

    SourceIndex index;
    // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
    index.load(fixture("methods.py"));
    index.load_imports();
    index.build();
    index.collect();

    // the calls of the methods of the fixture, in the order they were found
    Array<CallSite const*> calls;
    for (CallSite const& call: index.calls()) {
        if (call.site.range.lineno == 6 || call.site.range.lineno == 10 ||
            call.site.range.lineno == 20) {
            calls.push_back(&call);
        }
    }
    REQUIRE(calls.size() == 3);

    // a call of a method through a Name receiver (`self.m()` inside `C.n`, `c.m()`) resolves to
    // the definition of the method: the module path of the attribute is taken only when the
    // receiver is bound to a module by an import, otherwise the attribute sema resolved is used
    for (CallSite const* call: calls) {
        REQUIRE(call->callee.kind == TargetKind::Method);
        REQUIRE(call->callee.resolved());
        REQUIRE(call->callee.file == fixture("methods.py"));
        REQUIRE(call->callee.module == "");
        // the callee is the definition of the method in the symbol table: "C.m",
        // "Outer.Inner.im"
        REQUIRE(index.symbols().count(call->callee.name) > 0);
        REQUIRE(index.symbols().at(call->callee.name).range.lineno == call->callee.range.lineno);
    }

    // `self.m()` inside `C.n`
    REQUIRE(calls[0]->site.enclosing == "C.n");
    REQUIRE(calls[0]->site.range.lineno == 6);
    REQUIRE(calls[0]->callee.name == "C.m");
    // `c.m()` at the module level
    REQUIRE(calls[1]->site.enclosing == "<module>");
    REQUIRE(calls[1]->site.range.lineno == 10);
    REQUIRE(calls[1]->callee.name == "C.m");

    // the nested class: `self.im()` of `Outer.Inner.outer_im` is "Outer.Inner.im". The enclosing
    // of a use is the qualified name of the scope it is in, the key of the symbol table, so the
    // callers and the callees of a definition join on it ("C.m")
    REQUIRE(calls[2]->site.enclosing == "Outer.Inner.outer_im");
    REQUIRE(calls[2]->callee.name == "Outer.Inner.im");

    // the definition of a module variable is the node that binds it, the Name of the target, not
    // the value the analyser binds it to (the Constant of `x = 1`): a go-to-definition lands on
    // the name
    Definition const* x = symbol(index, "x");
    REQUIRE(x != nullptr);
    REQUIRE(x->kind == TargetKind::Variable);
    REQUIRE(x->range.lineno == 55);
    REQUIRE(x->range.col_offset == 0);
    REQUIRE(x->file == fixture("methods.py"));
    REQUIRE(cast<Name>(x->node) != nullptr);

    // python's scope rules: a name bound anywhere in a function (a parameter, a local, a `for` /
    // `with` / `except` / walrus target, in any block), a nonlocal, a comprehension or lambda
    // variable is not the module level `x` and is left unresolved. A `global` name, a default
    // value (evaluated around the def) and a module level use after a lambda are the module `x`.
    // A class variable is not seen from its methods (`K.m` reads the module `x`)
    Set<String> local_scopes = {"local", "parameter", "loop", "outer", "g", "dflt", "for_body",
                                "with_body", "walrus", "try_body", "if_body", "while_body", "comp",
                                "comp_walrus", "K", "make_class"};
    Set<String> global_scopes = {"read_x", "global_x", "glob", "<module>", "K.m"};
    Set<String> seen;
    int         squares = 0, squares_resolved = 0;
    for (Use const& use: index.uses()) {
        if (use.target.name != "x") {
            continue;
        }
        seen.insert(use.enclosing + ":" + std::to_string(use.range.lineno).c_str());
        // `[x for x in [x]]`: only the first iterable is evaluated around the comprehension
        if (use.range.lineno == 132) {
            squares += 1;
            squares_resolved += use.resolved ? 1 : 0;
            continue;
        }
        // `lambda x: x` (line 130) binds its own x
        bool lambda_x = use.range.lineno == 130;
        bool module_x = global_scopes.count(use.enclosing) > 0 && !lambda_x;
        INFO(use.enclosing << " line " << use.range.lineno);
        REQUIRE((module_x || lambda_x || local_scopes.count(use.enclosing) > 0));
        REQUIRE(use.resolved == module_x);
        if (module_x) {
            REQUIRE(use.target.node == x->node);
            REQUIRE(use.target.range.lineno == 55);
            REQUIRE(use.target.kind == TargetKind::Variable);
            REQUIRE(use.target.file == fixture("methods.py"));
        } else {
            REQUIRE(use.target.node == nullptr);
            REQUIRE(use.target.kind == TargetKind::Unknown);
        }
    }
    // every case of the fixture was seen: the local ones, the `global` ones (read and write), the
    // default of `dflt` and the read after the lambda (both "<module>")
    for (char const* expected: {"local:35", "local:36", "parameter:40", "loop:44", "loop:46",
                                "global_x:51", "global_x:52", "<module>:55", "read_x:59",
                                "outer:63", "g:67", "g:68", "<module>:73", "dflt:74", "glob:84",
                                "glob:85", "for_body:90", "for_body:91", "with_body:96",
                                "with_body:97", "walrus:101", "walrus:103", "try_body:108",
                                "try_body:111", "if_body:116", "if_body:117", "while_body:122",
                                "while_body:123", "comp:127", "<module>:130", "<module>:131",
                                "comp_walrus:136", "comp_walrus:137", "K:141", "K:142",
                                "K.m:145", "make_class:149", "make_class:151"}) {
        INFO(expected);
        REQUIRE(seen.count(expected) > 0);
    }
    REQUIRE(squares == 3);
    REQUIRE(squares_resolved == 1);

    // a nested function is a scope of its own: the call of `inner` is not resolved, but it keeps
    // the name it was called by
    bool inner_call = false;
    for (CallSite const& call: index.calls()) {
        if (call.site.enclosing == "km") {
            inner_call = true;
            REQUIRE_FALSE(call.callee.resolved());
            REQUIRE(call.callee.name == "inner");
            REQUIRE(call.callee.kind == TargetKind::Unknown);
        }
    }
    REQUIRE(inner_call);
}
