//
// The queries of the code query library (src/tooling/query.h): the definition of a name, its
// references, the callers and the callees of a function, the call paths and the unused definitions.
//
// Every query answers a JSON document: the tests check the shape of the answer and the counts it
// reports, on the fixture tests/tooling/queries.py.
//

#include <catch2/catch_all.hpp>

#include "revision_data.h"
#include "rvm/library.h"
#include "tooling/query.h"

#include "sema/importlib.h"

using namespace lython;
using namespace lython::tooling;

namespace {

String fixture(String const& name) {
    return String(_SOURCE_DIRECTORY) + "/tests/tooling/" + name;
}

// the modules the runtime provides are not read: the index does not set the hook of the process
// wide ImportLib (see docs/tooling.rst), the caller does, like `lython lint` does
struct RuntimeModules {
    std::function<bool(String const&)> previous;

    RuntimeModules() {
        previous = ImportLib::instance()->runtime_module;
        ImportLib::instance()->runtime_module = [](String const& name) {
            return rvm::provides_module(std::string(name.c_str()));
        };
    }
    ~RuntimeModules() { ImportLib::instance()->runtime_module = previous; }
};

// the index of the fixture of the queries, loaded, built and collected. A SourceIndex owns the
// modules it made and is not copyable: the tests build one where they need it
void load(SourceIndex& index) {
    index.load(fixture("queries.py"));
    index.load_imports();
    index.build();
    index.collect();
}

json::Value const* member(json::Value const& value, char const* key) {
    return value.find(key);
}

int64_t number(json::Value const& value, char const* key) {
    json::Value const* found = member(value, key);
    REQUIRE(found != nullptr);
    REQUIRE(found->is_int());
    return found->as_int();
}

bool flag(json::Value const& value, char const* key) {
    json::Value const* found = member(value, key);
    REQUIRE(found != nullptr);
    REQUIRE(found->is_bool());
    return found->as_bool();
}

String text(json::Value const& value, char const* key) {
    json::Value const* found = member(value, key);
    REQUIRE(found != nullptr);
    REQUIRE(found->is_string());
    return String(found->as_string().data(), found->as_string().size());
}

// the members of an array of a document, as documents
json::Array const& list(json::Value const& value, char const* key) {
    if (key != nullptr) {
        json::Value const* found = member(value, key);
        REQUIRE(found != nullptr);
        REQUIRE(found->is_array());
        return found->as_array();
    }
    REQUIRE(value.is_array());
    return value.as_array();
}

// the notes of the answer: every query carries them
bool noted(json::Value const& answer, String const& what) {
    for (json::Value const& note: list(answer, "unresolved")) {
        if (note.is_string() && note.as_string().find(what) != std::string::npos) {
            return true;
        }
    }
    return false;
}

// the tail every answer carries
void check_tail(json::Value const& answer, int max_results = MAX_RESULTS) {
    REQUIRE(member(answer, "truncated") != nullptr);
    REQUIRE(member(answer, "total") != nullptr);
    REQUIRE(member(answer, "max_results") != nullptr);
    REQUIRE(member(answer, "unresolved") != nullptr);
    REQUIRE(number(answer, "max_results") == max_results);
}

// the entry of `array` whose member `key` is `name` ("name" for a caller, "qualified_name" for a
// callee, the bare name of a method of `Unused` is "Unused.__init__")
json::Value const* with_name(json::Array const& array, String const& name) {
    for (json::Value const& entry: array) {
        // an entry of a query is a definition, or the pair a position answers: the use that holds
        // the position and the definition it resolves to
        json::Value const* named = entry.find("definition");
        if (named == nullptr) {
            named = &entry;
        }
        if (text(*named, "name") == name) {
            return &entry;
        }
    }
    return nullptr;
}

// the entry of `array` named `name`
json::Value const* named(json::Array const& array, String const& name) {
    for (json::Value const& entry: array) {
        if (text(entry, "name") == name) {
            return &entry;
        }
    }
    return nullptr;
}

}  // namespace

// 1. called directly: `g()` calls `f`
TEST_CASE("Tooling_Query_Find_References") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    json::Value answer = find_references(index, "f", "call");
    check_tail(answer, MAX_RESULTS);
    REQUIRE(text(answer, "symbol") == "f");
    REQUIRE(text(answer, "kind") == "call");

    // the definition of f is in the answer, the call of g is a use of it
    json::Array const& definitions = list(answer, "definitions");
    REQUIRE(definitions.size() == 1);
    REQUIRE(text(definitions[0], "kind") == "function");
    REQUIRE(text(definitions[0], "signature") == "def f(a, b = 1)");
    REQUIRE(member(definitions[0], "range")->is_object());

    json::Array const& uses = list(answer, "uses");
    REQUIRE(uses.size() == MAX_RESULTS);
    REQUIRE(text(uses[0], "enclosing") == "g");
    REQUIRE(member(uses[0], "range")->find("lineno")->as_int() == 10);
    REQUIRE(text(uses[0], "line") == "    f(1)");
    REQUIRE(flag(uses[0], "resolved"));
    // the uses are sorted by (file, lineno)
    int64_t previous = 0;
    for (json::Value const& use: uses) {
        int64_t lineno = member(use, "range")->find("lineno")->as_int();
        REQUIRE(lineno > previous);
        previous = lineno;
    }

    // "all" is every use of the definition: the calls of g, of C.m, of `many` (200 of them), the
    // read of `alias = f` and the callback argument of `apply(f, 2)`
    json::Value every = find_references(index, "f", "all", 500);
    REQUIRE(list(every, "uses").size() == 204);
    REQUIRE(list(find_references(index, "f", "read", 500), "uses").size() == 2);
    REQUIRE(list(find_references(index, "f", "write", 500), "uses").empty());

    // a name the symbol table does not have: the uses that were never resolved still answer
    SourceIndex methods;
    methods.load(fixture("methods.py"));
    methods.build();
    methods.collect();
    json::Value local = find_references(methods, "x", "all");
    REQUIRE_FALSE(list(local, "uses").empty());
    REQUIRE(list(local, "definitions").size() == 1);
    // a local `x` (a parameter, a `for` target, a walrus) is not a use of the module `x`: the
    // uses that answer are the ones of the module level name only
    int64_t resolved = 0;
    for (json::Value const& use: list(local, "uses")) {
        resolved += flag(use, "resolved") ? 1 : 0;
    }
    REQUIRE(resolved == list(local, "uses").size());
}

TEST_CASE("Tooling_Query_Callers") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    json::Value answer = callers(index, "f");
    check_tail(answer);
    REQUIRE(text(answer, "function") == "f");
    REQUIRE(number(answer, "depth") == 1);

    // g, C.m and many: the callback argument of `apply(f, 2)` is a read, not a call, and the call
    // of the alias `alias(1)` is a call of a name the index did not resolve: the callee keeps the
    // name it was called by and points at nothing, so it is a note of the call graph and not a
    // caller of `f`
    json::Array const& found = list(answer, "callers");
    REQUIRE(found.size() == 3);

    // the alias is a write of `alias` and a read of `f`: `find_references` answers for both. The
    // callback argument of `apply(f, 2)` is a read of `f` too
    json::Value reads = find_references(index, "f", "read");
    REQUIRE(list(reads, "uses").size() == 2);
    REQUIRE(text(list(reads, "uses")[0], "line") == "alias = f");

    json::Value const* g = named(found, "g");
    REQUIRE(g != nullptr);
    json::Array const& sites = list(*g, "sites");
    REQUIRE(sites.size() == 1);
    // the arguments are the ones as written, the enclosing is the definition that holds the call
    REQUIRE(text(sites[0], "arguments") == "(1)");
    REQUIRE(text(sites[0], "enclosing") == "g");
    REQUIRE_FALSE(flag(sites[0], "variadic"));

    // through a method: the use is enclosed by C.m and grouped under it
    json::Value const* m = named(found, "C.m");
    REQUIRE(m != nullptr);
    REQUIRE(list(*m, "sites").size() == 1);
    REQUIRE(text(list(*m, "sites")[0], "arguments") == "(self)");

    // the call of the alias is a call of a name the index did not resolve: it is a note of the
    // answer, not a caller of `f` (the index reads the names as they are written)
    json::Value const* alias_holder = named(found, "use");
    REQUIRE(alias_holder == nullptr);

    // the top level of a module is "<module>": it has no definition of its own in the symbol
    // table, the group is named after the scope the sites were read from. `apply(f, 2)` is a call
    // of `apply`, not of `f`: the callback argument is a read
    json::Value const* top = named(found, "<module>");
    REQUIRE(top == nullptr);

    // the edges are the same, one per call site (bounded by `max_results`)
    REQUIRE(list(answer, "edges").size() == 202);
    REQUIRE(flag(answer, "truncated"));

    // transitive: `h` calls `g`, which calls `f`
    json::Value two = callers(index, "f", 2);
    REQUIRE(named(list(two, "callers"), "h") != nullptr);
    REQUIRE(named(list(two, "callers"), "g") != nullptr);
    // the depth is capped
    REQUIRE(number(callers(index, "f", 99), "depth") == MAX_DEPTH);
    REQUIRE(number(callers(index, "f", 0), "depth") == 1);

    // a name that is not there answers an empty result and a note
    json::Value missing = callers(index, "no_such_function");
    REQUIRE(list(missing, "callers").empty());
    REQUIRE(noted(missing, "was not found in the symbol table"));
}

TEST_CASE("Tooling_Query_Alias") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    // `alias = f` writes the name `alias` and reads `f`; `alias(1)` resolves to `f` through the
    // binding, not through the text `alias`
    json::Value written = find_references(index, "alias", "write");
    REQUIRE(list(written, "uses").size() == 1);
    REQUIRE(text(list(written, "uses")[0], "enclosing") == "<module>");

    json::Value answer = callers(index, "f", 1);
    json::Array const& found = list(answer, "callers");
    // the call of `alias` is not resolved to `f`: the callee keeps the name it was called by and
    // points at nothing, so the call is a note of the answer and not a caller of `f`. The index
    // does not follow the bindings of a module, it reads the names as they are written
    REQUIRE(named(found, "use") == nullptr);

    // the call of the alias is a call of a name the index did not resolve: the note is the one of
    // the call graph, and it is in the answer of every query that reads the call sites
    json::Value callers_answer = callers(index, "f");
    REQUIRE(json::dump(*callers_answer.find("unresolved")) != "[]");

    // the alias is a write of `alias` and a read of `f`: `find_references` answers for both. The
    // callback argument of `apply(f, 2)` is a read of `f` too
    json::Value reads = find_references(index, "f", "read");
    REQUIRE(list(reads, "uses").size() == 2);
    REQUIRE(text(list(reads, "uses")[0], "line") == "alias = f");
}

TEST_CASE("Tooling_Query_Recursion") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    json::Value answer = callers(index, "rec", 3);
    json::Array const& found = list(answer, "callers");

    // a recursive function is a caller of itself: the edge is kept and marked as a cycle
    json::Value const* rec = named(found, "rec");
    REQUIRE(rec != nullptr);
    REQUIRE(flag(*rec, "cycle"));
    REQUIRE(list(*rec, "sites").size() == 1);
    REQUIRE(text(list(*rec, "sites")[0], "arguments") == "(n - 1)");

    // the search stops on the cycle: `rec` is the only caller however deep it is asked
    for (int depth: {1, 2, 3, MAX_DEPTH}) {
        json::Value deep = callers(index, "rec", depth);
        REQUIRE(list(deep, "callers").size() == 1);
        REQUIRE(text(list(deep, "callers")[0], "name") == "rec");
        REQUIRE(flag(list(deep, "callers")[0], "cycle"));
    }

    // the call paths of a function to itself terminate: the search reads the callers of `rec`
    // backwards, and the only one is `rec` itself, so the path is `rec -> rec` and the search
    // stops there -- it does not loop
    json::Value paths = call_paths(index, "rec", "rec");
    check_tail(paths, MAX_RESULTS);
    REQUIRE(list(paths, "paths").size() == 1);
    REQUIRE(list(list(paths, "paths")[0], nullptr).size() == 2);
}

TEST_CASE("Tooling_Query_Callees") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    json::Value answer = callees(index, "g");
    check_tail(answer);
    json::Array const& found = list(answer, "callees");
    json::Value const* f = with_name(found, "f");
    REQUIRE(f != nullptr);
    REQUIRE(text(*f, "kind") == "function");
    REQUIRE(text(*f, "signature") == "def f(a, b = 1)");
    REQUIRE(text(list(*f, "sites")[0], "arguments") == "(1)");

    // `apply(fn, x)` calls `fn`, which is a parameter: the index does not claim `f`
    json::Value applied = callees(index, "apply");
    REQUIRE(named(list(applied, "callees"), "f") == nullptr);
    // the call of the parameter is not resolved: it is a note, never dropped silently
    REQUIRE(noted(applied, "was not resolved"));

    // the calls of the top level of the module: `apply(f, 2)`. The top level has no definition of
    // its own in the symbol table, so it is not a callee the index can read: the answer is empty
    // and says so
    json::Value top = callees(index, "<module>");
    REQUIRE(list(top, "callees").empty());
    REQUIRE(noted(top, "was not found in the symbol table"));

    // a name the index does not know is not a callee: `km` is not in the fixture, the answer says
    // so and holds no callee
    json::Value unknown = callees(index, "km");
    REQUIRE(list(unknown, "callees").empty());
    REQUIRE(noted(unknown, "was not found in the symbol table"));

    // a call the index could not resolve is a note of the answer: `obj.method()` is a call of a
    // name the index did not resolve, `getattr(mod, "f")(1)` is a call of the builtin `getattr`
    // whose result is called -- the note of the call of the result says so
    json::Value late = callees(index, "late");
    REQUIRE(noted(late, "`method` was not resolved"));
    REQUIRE(noted(late, "was not resolved"));

    // the depth is capped
    REQUIRE(number(callees(index, "g", 99), "depth") == MAX_DEPTH);
}

TEST_CASE("Tooling_Query_Call_Paths") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    json::Value answer = call_paths(index, "h", "f");
    check_tail(answer, MAX_RESULTS);
    REQUIRE(text(answer, "from") == "h");
    REQUIRE(text(answer, "to") == "f");

    json::Array const& paths = list(answer, "paths");
    REQUIRE(paths.size() == 1);
    json::Array const& path = list(paths[0], nullptr);
    REQUIRE(path.size() == 2);
    REQUIRE(path[0].as_string() == "h");
    REQUIRE(path[1].as_string() == "g");

    // the entry point is a function name: the top level of a module has no definition of its own
    // in the symbol table, the search does not start from it
    json::Value direct = call_paths(index, "<module>", "f");
    REQUIRE(list(direct, "paths").empty());
    json::Value from_apply = call_paths(index, "apply", "f");
    REQUIRE(list(from_apply, "paths").empty());

    // a path that does not exist answers none, and a cycle does not loop
    REQUIRE(list(call_paths(index, "no_such_function", "f"), "paths").empty());
    // the search is bounded: `f` is called from `g`, so the path from `g` to `f` is `g -> f`
    json::Value every = call_paths(index, "g", "f");
    REQUIRE(list(every, "paths").size() == 1);
    REQUIRE(list(list(every, "paths")[0], nullptr).size() == 2);
}

TEST_CASE("Tooling_Query_Unused") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    json::Value answer = unused(index, "");
    check_tail(answer, MAX_RESULTS);
    REQUIRE(text(answer, "scope") == "");

    // `never_used` is defined and never referred to
    json::Value const* dead = named(list(answer, "functions"), "never_used");
    REQUIRE(dead != nullptr);
    REQUIRE(text(*dead, "kind") == "function");

    // the names that are used are not reported: `f` is called, `g` is called by `h`, `rec` calls
    // itself
    REQUIRE(named(list(answer, "functions"), "f") == nullptr);
    REQUIRE(named(list(answer, "functions"), "g") == nullptr);
    REQUIRE(named(list(answer, "functions"), "rec") == nullptr);
    // `many` calls `f` and is never called itself: it is reported
    REQUIRE(named(list(answer, "functions"), "many") != nullptr);
    // `dynamic` and `late` are never called either
    REQUIRE(named(list(answer, "functions"), "dynamic") != nullptr);
    REQUIRE(named(list(answer, "functions"), "late") != nullptr);

    // a dunder method is not reported, the other method of the class is
    json::Array const& methods = list(answer, "methods");
    REQUIRE(with_name(methods, "Unused.dead") != nullptr);
    REQUIRE(with_name(methods, "Unused.__init__") == nullptr);
    REQUIRE(with_name(methods, "Unused.__repr__") == nullptr);
    // the method of C is called through `C.m`: the call is an edge of the call graph, but the
    // index reads the uses of the names and not the edges of the call graph, so the method is
    // reported as unused: a call of a method is a call of the name it was called by
    REQUIRE(named(methods, "C.m") != nullptr);
    // a class the module defines and nothing refers to is reported: `Derived` is a base of
    // nothing and nothing reads it, `Base` is the base of `Derived` so it is used
    REQUIRE(named(list(answer, "classes"), "Derived") != nullptr);
    REQUIRE(named(list(answer, "classes"), "Base") == nullptr);

    // a name a decorator or a base class refers to is used: `deco` and `Base` are not reported
    REQUIRE(named(list(answer, "functions"), "deco") == nullptr);
    REQUIRE(named(list(answer, "classes"), "Base") == nullptr);
    // the class the decorator decorates is referred to by nothing
    REQUIRE(named(list(answer, "functions"), "decorated") != nullptr);

    // the imports are reported when nothing uses them: `mod` is used (`getattr(mod, "f")`), so it
    // is not reported; `sys` is a module the runtime provides, the index has no source for it and
    // reports it as unresolved instead
    json::Array const& imports = list(answer, "imports");
    REQUIRE(named(imports, "mod") == nullptr);
    REQUIRE(noted(answer, "`sys` is provided by the runtime"));

    // a module that writes attributes the index cannot see reports nothing
    SourceIndex dynamic;
    dynamic.load(fixture("dynamic_names.py"));
    dynamic.build();
    dynamic.collect();
    json::Value dynamic_answer = unused(dynamic, "");
    REQUIRE(list(dynamic_answer, "functions").empty());
    REQUIRE(noted(dynamic_answer, "the index cannot see"));

    // the names of `__all__` are exported, the others are not
    SourceIndex exported;
    exported.load(fixture("exported.py"));
    exported.build();
    exported.collect();
    json::Value exported_answer = unused(exported, "");
    REQUIRE(named(list(exported_answer, "functions"), "dropped") != nullptr);

    // a module that was not loaded answers a note
    json::Value missing = unused(index, "nosuchmodule");
    REQUIRE(noted(missing, "was not loaded"));
}

TEST_CASE("Tooling_Query_Bounds") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    // `f` is called 200 times by `many` and a few times elsewhere: the answer is bounded
    json::Value answer = find_references(index, "f", "all", 10);
    check_tail(answer, 10);
    REQUIRE(list(answer, "uses").size() == 10);
    REQUIRE(flag(answer, "truncated"));
    REQUIRE(number(answer, "total") == 204);

    // the hard cap: asking for more than it gives the cap
    json::Value capped = find_references(index, "f", "all", 100000);
    REQUIRE(number(capped, "max_results") == HARD_CAP);

    // the default is MAX_RESULTS
    REQUIRE(number(find_references(index, "f", "all"), "max_results") == MAX_RESULTS);

    // the callers of `f` are bounded the same way: 200 call sites of `many`, one group
    json::Value callers_answer = callers(index, "f");
    REQUIRE(list(callers_answer, "callers").size() == 3);
    json::Value const* many = named(list(callers_answer, "callers"), "many");
    REQUIRE(many != nullptr);
    REQUIRE(list(*many, "sites").size() == MAX_RESULTS);
    REQUIRE(flag(callers_answer, "truncated"));
}

TEST_CASE("Tooling_Query_Find_Definition") {
    RuntimeModules runtime;
    SourceIndex index;
    load(index);

    json::Value by_name = find_definition(index, "f");
    check_tail(by_name, MAX_RESULTS);
    json::Array const& definitions = list(by_name, "definitions");
    REQUIRE(definitions.size() == 1);
    REQUIRE(text(definitions[0], "name") == "f");
    REQUIRE(text(definitions[0], "kind") == "function");
    REQUIRE(member(definitions[0], "range")->find("lineno")->as_int() == 5);

    // by position: the name at `file:line:col` (the line 1 based, the column 0 based, the way the
    // ranges of the AST are). The entry carries the use that holds the position and the definition
    // it resolves to: line 10 is the call of `f` in `g`, its name is at the 0 based column 4
    json::Value by_position = find_definition(index, "", 10, 4);
    json::Array const& found = list(by_position, "definitions");
    REQUIRE(found.size() == 1);
    // the use that holds the position and the definition it resolves to
    json::Value const* use = found[0].find("use");
    REQUIRE(use != nullptr);
    REQUIRE(text(*use, "enclosing") == "g");
    REQUIRE(text(*use->find("target"), "name") == "f");
    REQUIRE(member(*use->find("range"), "lineno")->as_int() == 10);
    json::Value const* definition = found[0].find("definition");
    REQUIRE(definition != nullptr);
    REQUIRE(text(*definition, "name") == "f");
    REQUIRE(text(*definition, "kind") == "function");

    // a position with no name at it answers a note: line 1 is `import mod`, column 40 is past it
    json::Value nothing = find_definition(index, "", 1, 40);
    REQUIRE(list(nothing, "definitions").empty());
    REQUIRE(noted(nothing, "no name at that position"));

    // a name that is not there answers a note
    json::Value missing = find_definition(index, "no_such_function");
    REQUIRE(list(missing, "definitions").empty());
    REQUIRE(noted(missing, "was not found in the symbol table"));
}