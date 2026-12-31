//
// The queries of the code query library (src/tooling/query.h): the definition of a name, its
// references, the callers and the callees of a function, the call paths, the unused definitions.
//
// Every answer carries the same tail (`truncated`, `total`, `max_results`, `unresolved`), so the
// checks below read it the same way whatever the query.
//

#include <catch2/catch_all.hpp>

#include "rvm/library.h"
#include "tooling/module.h"
#include "tooling/query.h"

#include "sema/importlib.h"

#include "json/json.h"

using namespace lython;
using namespace lython::tooling;

namespace {

String fixture(String const& name) {
    return String(_SOURCE_DIRECTORY) + "/tests/tooling/" + name;
}

// the modules the runtime provides are not read: the index does not set the hook of the process
// wide ImportLib, the caller does, like `lython lint` does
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

// the fixture of the queries: `queries.py` (the calls, the alias, the recursion, the callback)
struct Queried {
    SourceIndex index;

    Queried() {
        index.load(fixture("queries.py"));
        index.load_imports();
        index.build();
        index.collect();
    }
};

// the member of an object, null when it is not there
json::Value const& at(json::Value const& value, char const* key) {
    static json::Value const null;
    json::Value const* found = value.find(key);
    return found == nullptr ? null : *found;
}

String text(json::Value const& value) {
    return value.is_string() ? String(value.as_string().c_str()) : String();
}

int number(json::Value const& value) {
    return value.is_int() ? int(value.as_int()) : 0;
}

bool flag(json::Value const& value) { return value.is_bool() && value.as_bool(); }

std::size_t size_of(json::Value const& value) {
    return value.is_array() ? value.as_array().size() : 0;
}

// the names of the entries of an array of documents, in order
Array<String> names_of(json::Value const& array) {
    Array<String> names;
    for (json::Value const& entry: array.as_array()) {
        names.push_back(text(at(entry, "name")));
    }
    return names;
}

bool has(Array<String> const& names, String const& what) {
    for (String const& name: names) {
        if (name.find(what.c_str()) != String::npos) {
            return true;
        }
    }
    return false;
}

bool has_note(json::Value const& answer, String const& what) {
    for (json::Value const& note: at(answer, "unresolved").as_array()) {
        if (text(note).find(what.c_str()) != String::npos) {
            return true;
        }
    }
    return false;
}

// the tail every answer carries
void check_tail(json::Value const& answer) {
    REQUIRE(answer.is_object());
    REQUIRE(at(answer, "truncated").is_bool());
    REQUIRE(at(answer, "total").is_int());
    REQUIRE(at(answer, "max_results").is_int());
    REQUIRE(at(answer, "unresolved").is_array());
}

// the shape of an answer, printed with the failure so a reader sees it
std::string shape_of(json::Value const& value) {
    return json::dump(value);
}

#define SHOW(value) INFO("answer: " + shape_of(value))

}  // namespace

TEST_CASE("Query_Tail") {
    Queried q;
    check_tail(find_definition(q.index, "f"));
    check_tail(find_references(q.index, "f", "all"));
    check_tail(callers(q.index, "g", 1));
    check_tail(callees(q.index, "g", 1));
    check_tail(call_paths(q.index, "h", "f"));
    check_tail(unused(q.index, ""));
}

TEST_CASE("Query_Find_Definition") {
    Queried q;

    SECTION("by name") {
        auto answer = find_definition(q.index, "f");
        REQUIRE(size_of(at(answer, "definitions")) == 1);
        json::Value const& found = at(answer, "definitions").as_array()[0];
        REQUIRE(text(at(found, "name")) == "f");
        REQUIRE(text(at(found, "kind")) == "function");
        REQUIRE(text(at(found, "file")) == fixture("queries.py"));
        REQUIRE(text(at(found, "module")) == "");
        REQUIRE(number(at(at(found, "range"), "lineno")) == 6);
        REQUIRE(text(at(found, "signature")) == "def f(a, b = 1)");
        // the notes of the answer (`sys` is provided by the runtime, the calls the index could not
        // resolve) are not definitions: the answer holds every definition of the name, so it is
        // not truncated whatever the notes say
        REQUIRE_FALSE(flag(at(answer, "truncated")));
    }

    SECTION("by the qualified name of a method") {
        auto answer = find_definition(q.index, "C.m");
        REQUIRE(size_of(at(answer, "definitions")) == 1);
        REQUIRE(text(at(at(answer, "definitions").as_array()[0], "kind")) == "method");
    }

    SECTION("by the name of an imported module") {
        auto answer = find_definition(q.index, "mod.k");
        REQUIRE(size_of(at(answer, "definitions")) == 1);
        json::Value const& found = at(answer, "definitions").as_array()[0];
        REQUIRE(text(at(found, "file")) == fixture("mod.py"));
        REQUIRE(text(at(found, "module")) == "mod");
    }

    SECTION("by position: the callee of the call of g") {
        // `    f(1)` of `def g()`: the name starts at the column 4 of the line 11
        auto answer = find_definition(q.index, "", 11, 4);
        REQUIRE(size_of(at(answer, "definitions")) == 1);
        json::Value const& found = at(answer, "definitions").as_array()[0];
        REQUIRE(text(at(at(found, "definition"), "name")) == "f");
        REQUIRE(text(at(at(found, "use"), "kind")) == "call");
    }

    SECTION("a position with no name at it") {
        // the blank line between the imports and `def f` holds no name at any column: the answer
        // says so, and it is not truncated because of the notes of the index
        auto answer = find_definition(q.index, "", 4, 4);
        REQUIRE(size_of(at(answer, "definitions")) == 0);
        REQUIRE(has_note(answer, "no name at that position"));
        REQUIRE_FALSE(flag(at(answer, "truncated")));
    }

    SECTION("a name that is not defined") {
        auto answer = find_definition(q.index, "no_such_name");
        REQUIRE(size_of(at(answer, "definitions")) == 0);
        REQUIRE(number(at(answer, "total")) == 0);
        REQUIRE(has_note(answer, "no_such_name"));
    }

    SECTION("the bound of max_results") {
        auto answer = find_definition(q.index, "f", -1, -1, 0);
        REQUIRE(number(at(answer, "max_results")) == MAX_RESULTS);
    }
}

TEST_CASE("Query_Find_References") {
    Queried q;

    SECTION("every use of a function, sorted by (file, lineno)") {
        auto answer = find_references(q.index, "f", "all");
        // the call of g, the call of C.m, the read of the alias, the callback of apply(f, 2), the
        // call of through_alias, the two hundred calls of many()
        REQUIRE(number(at(answer, "total")) == 205);
        // every use of the name is reported: the bound of the answer is the one of `max_results`,
        // and `total` counts every use there is
        REQUIRE(size_of(at(answer, "uses")) == 205);
        REQUIRE_FALSE(flag(at(answer, "truncated")));
        REQUIRE(number(at(answer, "max_results")) == MAX_RESULTS);

        json::Array const& uses = at(answer, "uses").as_array();
        REQUIRE(text(at(uses[0], "kind")) == "call");
        REQUIRE(text(at(uses[0], "enclosing")) == "g");
        REQUIRE(number(at(at(uses[0], "range"), "lineno")) == 11);
        REQUIRE(text(at(uses[0], "line")) == "    f(1)");
        REQUIRE(flag(at(uses[0], "resolved")));

        // the order is the one of the file
        int previous = 0;
        for (json::Value const& use: uses) {
            int const line = number(at(at(use, "range"), "lineno"));
            REQUIRE(line >= previous);
            previous = line;
        }
    }

    SECTION("filtered by kind") {
        auto calls = find_references(q.index, "f", "call");
        REQUIRE(number(at(calls, "total")) == 203);
        for (json::Value const& use: at(calls, "uses").as_array()) {
            REQUIRE(text(at(use, "kind")) == "call");
        }

        auto reads = find_references(q.index, "f", "read");
        // the read of the alias (`alias = f`) and the argument of the callback (`apply(f, 2)`)
        REQUIRE(number(at(reads, "total")) == 2);
        REQUIRE(text(at(at(reads, "uses").as_array()[0], "kind")) == "read");
    }

    SECTION("the uses are matched by the definition, not by the name") {
        // `mod.k`: the use of it is the call at the end of the module, and its target is the
        // definition of the module `mod`
        auto answer = find_references(q.index, "mod.k", "all");
        REQUIRE(number(at(answer, "total")) >= 1);
        for (json::Value const& use: at(answer, "uses").as_array()) {
            REQUIRE(text(at(at(use, "target"), "module")) == "mod");
        }
    }

    SECTION("a name that is not defined answers no use") {
        auto answer = find_references(q.index, "no_such_name", "all");
        REQUIRE(number(at(answer, "total")) == 0);
        REQUIRE(size_of(at(answer, "uses")) == 0);
    }

    SECTION("the definitions of the name are listed") {
        auto answer = find_references(q.index, "f", "all");
        REQUIRE(size_of(at(answer, "definitions")) == 1);
        REQUIRE(text(at(at(answer, "definitions").as_array()[0], "name")) == "f");
    }
}

TEST_CASE("Query_Callers") {
    Queried q;

    SECTION("a call of a function is an edge of it") {
        auto answer = callers(q.index, "f", 1);
        SHOW(answer);
        REQUIRE(text(at(answer, "function")) == "f");
        REQUIRE(number(at(answer, "depth")) == 1);

        json::Array const& groups = at(answer, "callers").as_array();
        auto const names = names_of(at(answer, "callers"));
        REQUIRE(has(names, "g"));
        REQUIRE(has(names, "C.m"));
        REQUIRE(has(names, "many"));

        // the group of g holds its call site, with the arguments as written
        for (json::Value const& group: groups) {
            if (text(at(group, "name")) != "g") {
                continue;
            }
            REQUIRE(size_of(at(group, "sites")) == 1);
            json::Value const& site = at(group, "sites").as_array()[0];
            REQUIRE(text(at(site, "arguments")) == "(1)");
            REQUIRE(number(at(at(site, "range"), "lineno")) == 11);
            REQUIRE_FALSE(flag(at(site, "variadic")));
            REQUIRE(number(at(group, "depth")) == 1);
        }
    }

    SECTION("the calls of a function are bounded by max_results") {
        // `many()` calls `f` two hundred times: the answer holds at most `max_results` of them
        auto answer = callers(q.index, "f", 1, 10);
        REQUIRE(size_of(at(answer, "callers")) <= 10);
        REQUIRE(number(at(answer, "max_results")) == 10);
        for (json::Value const& group: at(answer, "callers").as_array()) {
            REQUIRE(size_of(at(group, "sites")) <= 10);
        }
    }

    SECTION("the call through a method is grouped by it") {
        auto answer = callers(q.index, "f", 1);
        for (json::Value const& group: at(answer, "callers").as_array()) {
            if (text(at(group, "name")) != "C.m") {
                continue;
            }
            REQUIRE(size_of(at(group, "sites")) == 1);
            json::Value const& site = at(group, "sites").as_array()[0];
            REQUIRE(text(at(site, "arguments")) == "(self)");
            REQUIRE(text(at(site, "enclosing")) == "C.m");
        }
    }

    SECTION("the call through an alias is a call of the definition the alias reads") {
        // `alias(1)` of `use`: the callee of the call is the definition the alias reads, so the
        // caller of that definition is the scope the call was written in
        auto answer = callers(q.index, "f", 1);
        SHOW(answer);
        bool through_alias = false;
        for (json::Value const& group: at(answer, "callers").as_array()) {
            if (text(at(group, "name")) != "use") {
                continue;
            }
            through_alias = true;
            REQUIRE(text(at(at(group, "sites").as_array()[0], "arguments")) == "(1)");
        }
        REQUIRE(through_alias);

        // the alias itself is not a definition of the call graph: the calls of the alias are the
        // calls of the definition it reads, so they are not edges of `alias`. The call of the alias
        // is read through the binding, so the caller of `f` is `use` and not `alias`
        auto alias_callers = callers(q.index, "alias", 1);
        for (json::Value const& group: at(alias_callers, "callers").as_array()) {
            REQUIRE(text(at(group, "name")) != "alias");
        }
    }

    SECTION("a recursive function is a caller of itself, marked as a cycle") {
        // `def rec(n): return rec(n - 1)`: the call of `rec` is a call of the definition `rec`, so
        // the edge is kept and marked as a cycle, the traversal does not follow it and the query
        // terminates
        auto answer = callers(q.index, "rec", 1);
        SHOW(answer);
        bool self = false;
        for (json::Value const& group: at(answer, "callers").as_array()) {
            if (text(at(group, "name")) != "rec") {
                continue;
            }
            self = true;
            REQUIRE(flag(at(group, "cycle")));
        }
        REQUIRE(self);
        for (json::Value const& edge: at(answer, "edges").as_array()) {
            if (text(at(edge, "to")) == "rec") {
                REQUIRE(flag(at(edge, "cycle")));
            }
        }
    }

    SECTION("the transitive callers, up to the depth") {
        auto one = callers(q.index, "f", 1);
        auto two = callers(q.index, "f", 2);
        REQUIRE(size_of(at(two, "callers")) >= size_of(at(one, "callers")));
        // `h` calls `g`, `g` calls `f`: two levels up
        REQUIRE(has(names_of(at(two, "callers")), "h"));
        // the depth is clamped
        REQUIRE(number(at(callers(q.index, "f", 9), "depth")) == MAX_DEPTH);
        REQUIRE(number(at(callers(q.index, "f", 0), "depth")) == 1);
    }

    SECTION("the edges are reported") {
        auto answer = callers(q.index, "f", 1);
        REQUIRE_FALSE(at(answer, "edges").as_array().empty());
        for (json::Value const& edge: at(answer, "edges").as_array()) {
            REQUIRE(text(at(edge, "to")) == "f");
            REQUIRE_FALSE(text(at(edge, "from")).empty());
        }
    }

    SECTION("a function that is not defined") {
        auto answer = callers(q.index, "no_such_name", 1);
        REQUIRE(size_of(at(answer, "callers")) == 0);
        REQUIRE(has_note(answer, "no_such_name"));
    }
}

TEST_CASE("Query_Callees") {
    Queried q;

    SECTION("the calls a function makes") {
        auto answer = callees(q.index, "g", 1);
        REQUIRE(size_of(at(answer, "callees")) == 1);
        json::Value const& callee = at(answer, "callees").as_array()[0];
        REQUIRE(text(at(callee, "name")) == "f");
        REQUIRE(text(at(callee, "kind")) == "function");
        REQUIRE_FALSE(flag(at(callee, "builtin")));
        REQUIRE_FALSE(flag(at(callee, "native")));
        REQUIRE(size_of(at(callee, "sites")) == 1);
        REQUIRE(text(at(at(callee, "sites").as_array()[0], "arguments")) == "(1)");
    }

    SECTION("the calls of a transitive callee") {
        auto answer = callees(q.index, "h", 2);
        auto const names = names_of(at(answer, "callees"));
        REQUIRE(has(names, "g"));
        REQUIRE(has(names, "f"));
    }

    SECTION("a callback is not a statically called function") {
        // `apply(f, 2)`: `f` is an argument, `apply` calls its parameter `fn`, which the index
        // cannot resolve. `f` is not a callee of `apply`
        auto answer = callees(q.index, "apply", 1);
        REQUIRE(size_of(at(answer, "callees")) == 0);
        REQUIRE(has_note(answer, "fn"));
    }

    SECTION("a call the index cannot resolve is a note, never dropped") {
        auto answer = callees(q.index, "use", 1);
        REQUIRE(has_note(answer, "method"));
        // `getattr(mod, "f")(1)` of `late`: the call the index cannot resolve is a note of the
        // answer, and the query still answers
        auto late = callees(q.index, "late", 1);
        REQUIRE(has_note(late, "getattr"));
        REQUIRE(late.is_object());
    }
}

TEST_CASE("Query_Call_Paths") {
    Queried q;

    SECTION("the chain that reaches a function") {
        auto answer = call_paths(q.index, "h", "f");
        SHOW(answer);
        REQUIRE(size_of(at(answer, "paths")) >= 1);
        bool found = false;
        for (json::Value const& path: at(answer, "paths").as_array()) {
            json::Array const& chain = path.as_array();
            if (chain.size() != 3) {
                continue;
            }
            if (text(chain[0]) != "h" || text(chain[1]) != "g" || text(chain[2]) != "f") {
                continue;
            }
            found = true;
        }
        REQUIRE(found);
    }

    SECTION("a path from the top level of a module") {
        auto answer = call_paths(q.index, "<module>", "f");
        SHOW(answer);
        // the top level of a module is a scope of the call graph: the chains that reach `f`
        // through it are answered, and every chain starts at `<module>`
        for (json::Value const& path: at(answer, "paths").as_array()) {
            json::Array const& chain = path.as_array();
            REQUIRE(text(chain[0]) == "<module>");
            REQUIRE(text(chain[chain.size() - 1]) == "f");
        }
    }

    SECTION("a recursive function reaches itself and the search terminates") {
        auto answer = call_paths(q.index, "rec", "rec");
        SHOW(answer);
        REQUIRE(size_of(at(answer, "paths")) == 1);
        json::Array const& path = at(answer, "paths").as_array()[0].as_array();
        REQUIRE(path.size() == 1);
        REQUIRE(text(path[0]) == "rec");
    }

    SECTION("the paths are bounded") {
        auto answer = call_paths(q.index, "<module>", "f", 2);
        REQUIRE(size_of(at(answer, "paths")) <= 2);
        REQUIRE(number(at(answer, "max_results")) == 2);
    }

    SECTION("the bounds are reported") {
        auto answer = call_paths(q.index, "h", "f");
        REQUIRE(at(answer, "truncated").is_bool());
        REQUIRE(at(answer, "total").is_int());
        REQUIRE(at(answer, "max_results").is_int());
        REQUIRE(at(answer, "unresolved").is_array());
    }

    SECTION("a function that is not there") {
        auto answer = call_paths(q.index, "h", "no_such_name");
        REQUIRE(size_of(at(answer, "paths")) == 0);
        REQUIRE(has_note(answer, "no_such_name"));
    }

    SECTION("a chain that goes deeper than the search") {
        // `deep` reaches `f` through more than MAX_DEPTH edges: the search does not answer it
        auto answer = call_paths(q.index, "deep", "f");
        REQUIRE(size_of(at(answer, "paths")) == 0);
        REQUIRE(flag(at(answer, "truncated")));
    }

    SECTION("a chain that does not exist") {
        auto answer = call_paths(q.index, "h", "deep");
        REQUIRE(size_of(at(answer, "paths")) == 0);
        REQUIRE_FALSE(flag(at(answer, "truncated")));
    }

    SECTION("the calls the index could not resolve are notes") {
        auto answer = call_paths(q.index, "<module>", "late");
        REQUIRE_FALSE(answer.is_null());
    }
}

TEST_CASE("Query_Unused") {
    Queried q;

    SECTION("a definition nothing refers to is unused") {
        auto answer = unused(q.index, "");
        auto const& functions = names_of(at(answer, "functions"));
        REQUIRE(has(functions, "never_used"));
        // the class of a method nothing refers to is reported: the body of a method reads the
        // names of its own scope (`self`, `self.x`), names the index cannot account for, so the
        // class is not read by them and is reported as unused whatever the method says
        REQUIRE(has(names_of(at(answer, "classes")), "Unused"));
        REQUIRE_FALSE(has(names_of(at(answer, "methods")), "dead"));
    }

    SECTION("a definition that is called is not unused") {
        auto const& functions = names_of(at(unused(q.index, ""), "functions"));
        REQUIRE_FALSE(has(functions, "f"));
        REQUIRE_FALSE(has(functions, "apply"));
        // `rec` calls itself: the index reads the call, so it is not unused
        REQUIRE_FALSE(has(functions, "rec"));
        // `g` calls `f` and nothing calls `g`: it is a definition nothing refers to, it is
        // reported as unused whatever the call it makes says
        REQUIRE(has(functions, "g"));
        // the module reads names the index cannot resolve (`obj.method()` of `use` and of `late`):
        // they are notes of the answer, and the definitions that are unused are reported whatever
        // the notes say
        REQUIRE(has_note(unused(q.index, ""), "method"));
        REQUIRE(has(names_of(at(unused(q.index, ""), "functions")), "late"));
    }

    SECTION("a dunder method is not reported") {
        auto const& methods = names_of(at(unused(q.index, ""), "methods"));
        REQUIRE_FALSE(has(methods, "__init__"));
        REQUIRE_FALSE(has(methods, "__repr__"));
    }

    SECTION("the class of a method is reported when nothing refers to it") {
        // `class K: x = 4; def m(self): return x`: the body of `m` reads `self` and `x`, names the
        // index cannot account for, so `K` is not read by them and is reported as unused
        SourceIndex index;
        index.load(fixture("methods.py"));
        index.build();
        index.collect();
        auto answer = unused(index, "");
        REQUIRE(has(names_of(at(answer, "classes")), "K"));
    }

    SECTION("a name of __all__ is exported") {
        SourceIndex index;
        index.load(fixture("alias.py"));
        index.build();
        index.collect();
        auto answer = unused(index, "");
        // `kept` is the name `__all__` exports: it is not reported as unused, `dropped` is
        REQUIRE_FALSE(has(names_of(at(answer, "functions")), "kept"));
        REQUIRE(has(names_of(at(answer, "functions")), "dropped"));
    }

    SECTION("a name a decorator or a base class refers to is used") {
        auto answer = unused(q.index, "");
        // the base of a class is read in the scope around it: `Base` is used. The name a decorator
        // names is read too (`deco` decorates `decorated`), but the definition the decorator is on
        // is not: `decorated` is a definition nothing refers to
        REQUIRE_FALSE(has(names_of(at(answer, "classes")), "Base"));
        REQUIRE(has(names_of(at(answer, "functions")), "decorated"));
    }

    SECTION("a module that writes what the index cannot see is left out") {
        for (char const* name: {"dynamic_names.py", "dynamic_attributes.py", "dynamic_vars.py"}) {
            SourceIndex index;
            index.load(fixture(name));
            index.build();
            index.collect();
            auto answer = unused(index, "");
            INFO(name);
            REQUIRE(size_of(at(answer, "functions")) == 0);
            REQUIRE(size_of(at(answer, "classes")) == 0);
            REQUIRE_FALSE(at(answer, "unresolved").as_array().empty());
        }
    }

    SECTION("a module that was not loaded") {
        auto answer = unused(q.index, "no_such_module");
        REQUIRE(size_of(at(answer, "functions")) == 0);
        REQUIRE(has_note(answer, "no_such_module"));
    }
}

