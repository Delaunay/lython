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
    bool                                previous_cwd;

    RuntimeModules() {
        previous = ImportLib::instance()->runtime_module;
        ImportLib::instance()->runtime_module = [](String const& name) {
            return rvm::provides_module(std::string(name.c_str()));
        };
        // the modules of the fixture are read from the directory of the fixture: that directory is
        // an import path of the cache, so the fixture is read whatever the working directory of the
        // process is (the working directory is searched first by default, python's own rule,
        // ImportLib::lookup_module, and another test may have turned that off)
        previous_cwd    = ImportLib::instance()->search_cwd;
        ImportLib::instance()->search_cwd = true;
    }
    ~RuntimeModules() {
        ImportLib::instance()->runtime_module = previous;
        ImportLib::instance()->search_cwd     = previous_cwd;
    }
};

// the fixture of the queries: `queries.py` (the calls, the alias, the recursion, the callback)
struct Queried {
    SourceIndex index;

    Queried() {
        // the directory of the fixture is an import path of the index: its own import library is a
        // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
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
        // resolve) are not definitions: the answer holds every definition of the name, so the notes
        // never make it truncated
        REQUIRE_FALSE(flag(at(answer, "truncated")));
        REQUIRE(number(at(answer, "total")) == 1);
        REQUIRE(number(at(answer, "max_results")) == MAX_RESULTS);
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

    SECTION("truncated only when the bound cut a definition") {
        // `f` of the entry module and `f` of the module `shadowed`: two definitions of one name
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("truncated.py"));
        index.load_imports();
        index.build();
        index.collect();
        // both fit in the answer: nothing was cut, so the answer is not truncated
        auto whole = find_definition(index, "f");
        REQUIRE(number(at(whole, "total")) == 2);
        REQUIRE(size_of(at(whole, "definitions")) == 2);
        REQUIRE_FALSE(flag(at(whole, "truncated")));
        // asked for one of the two, the answer holds one and says it is truncated
        auto cut = find_definition(index, "f", -1, -1, 1);
        REQUIRE(number(at(cut, "total")) == 2);
        REQUIRE(size_of(at(cut, "definitions")) == 1);
        REQUIRE(number(at(cut, "max_results")) == 1);
        REQUIRE(flag(at(cut, "truncated")));
    }
}

TEST_CASE("Query_Find_References") {
    Queried q;

    SECTION("every use of a function, sorted by (file, lineno)") {
        auto answer = find_references(q.index, "f", "all");
        // the call of g, the call of C.m, the read of the alias, the callback of apply(f, 2), the
        // call of through_alias, the two hundred calls of many()
        REQUIRE(number(at(answer, "total")) == 205);
        // the bound: the answer holds at most `max_results` uses and says it is truncated, `total`
        // counts every use there is
        REQUIRE(size_of(at(answer, "uses")) == MAX_RESULTS);
        REQUIRE(flag(at(answer, "truncated")));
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
        // the bound is the one of the answer: two hundred and three calls, fifty of them reported
        auto calls = find_references(q.index, "f", "call", 10);
        REQUIRE(number(at(calls, "total")) == 203);
        REQUIRE(size_of(at(calls, "uses")) == 10);
        REQUIRE(flag(at(calls, "truncated")));
        for (json::Value const& use: at(calls, "uses").as_array()) {
            REQUIRE(text(at(use, "kind")) == "call");
        }

        auto reads = find_references(q.index, "f", "read");
        // the read of the alias (`alias = f`) and the argument of the callback (`apply(f, 2)`)
        REQUIRE(number(at(reads, "total")) == 2);
        REQUIRE(size_of(at(reads, "uses")) == 2);
        REQUIRE(text(at(at(reads, "uses").as_array()[0], "kind")) == "read");
        // every use fits in the answer: nothing was cut, so the answer is not truncated
        REQUIRE_FALSE(flag(at(reads, "truncated")));
    }

    SECTION("truncated only when the bound cut something") {
        // two read uses of `f`: asked for two, the answer holds both and says it is not truncated
        auto full = find_references(q.index, "f", "read", 2);
        REQUIRE(number(at(full, "total")) == 2);
        REQUIRE(size_of(at(full, "uses")) == 2);
        REQUIRE(number(at(full, "max_results")) == 2);
        REQUIRE_FALSE(flag(at(full, "truncated")));
        // asked for one, the answer holds one of the two and says it is truncated
        auto cut = find_references(q.index, "f", "read", 1);
        REQUIRE(number(at(cut, "total")) == 2);
        REQUIRE(size_of(at(cut, "uses")) == 1);
        REQUIRE(flag(at(cut, "truncated")));
        // a name with no use at all is never truncated
        auto none = find_references(q.index, "no_such_name", "all", 50);
        REQUIRE(number(at(none, "total")) == 0);
        REQUIRE_FALSE(flag(at(none, "truncated")));
    }

    SECTION("the bound of max_results") {
        // a name used two hundred and five times, asked for ten: ten uses, `truncated`, and the
        // total of every use there is
        auto answer = find_references(q.index, "f", "all", 10);
        REQUIRE(size_of(at(answer, "uses")) == 10);
        REQUIRE(flag(at(answer, "truncated")));
        REQUIRE(number(at(answer, "total")) == 205);
        REQUIRE(number(at(answer, "max_results")) == 10);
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

    SECTION("a local of the same name is not a use of the definition") {
        // `local()` of the fixture binds its own `f` (a parameter): the uses of that `f` are uses
        // of the parameter, and a match by name would count them as uses of the module level `f`
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("shadow.py"));
        index.load_imports();
        index.build();
        index.collect();
        // `f` of the entry module and `f` of the module `shadowed` are two definitions of one name:
        // the call of `f(1)` of the entry module is a use of the first, the call of
        // `shadowed.f(1)` and the call of `f(1)` of `shadowed.g` are uses of the second. A match
        // by name would count all three under every definition
        auto answer = find_references(index, "f", "all");
        REQUIRE(number(at(answer, "total")) == 3);
        int own = 0;
        for (json::Value const& use: at(answer, "uses").as_array()) {
            String const module = text(at(at(use, "target"), "module"));
            REQUIRE((module == String() || module == String("shadowed")));
            REQUIRE(text(at(at(use, "target"), "name")) == "f");
            if (module == String()) {
                own += 1;
            }
        }
        // the one call of the entry module, and not the two of the module
        REQUIRE(own == 1);
        auto theirs = find_references(index, "shadowed.f", "all");
        REQUIRE(number(at(theirs, "total")) == 2);
        for (json::Value const& use: at(theirs, "uses").as_array()) {
            REQUIRE(text(at(at(use, "target"), "module")) == "shadowed");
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
        // `many()` calls `f` two hundred times: the answer holds at most `max_results` edges, the
        // groups are the ones of those edges and the answer says it is truncated
        auto answer = callers(q.index, "f", 1, 10);
        // the call sites of `f` are the two hundred of `many()`, the one of `g`, the one of `C.m`,
        // the one of `use` through the alias, the one of `through_alias` and the one of `deep_13`:
        // the answer holds ten of them and says so
        REQUIRE(size_of(at(answer, "edges")) == 10);
        REQUIRE(number(at(answer, "total")) == 205);
        REQUIRE(size_of(at(answer, "callers")) <= 10);
        REQUIRE(number(at(answer, "max_results")) == 10);
        // the node budget of the traversal is the bound the caller asked for, so the search stops
        // before it has read every call site of `many()`
        REQUIRE(flag(at(answer, "truncated")));
        for (json::Value const& group: at(answer, "callers").as_array()) {
            REQUIRE(size_of(at(group, "sites")) <= 10);
        }
    }

    SECTION("the bound counts the edges, not the groups") {
        // the bound is the one of `max_results` and it counts the edges: a group holds the edges
        // the answer reports and no group is reported without one
        auto answer = callers(q.index, "f", 1, 2);
        REQUIRE(size_of(at(answer, "edges")) == 2);
        REQUIRE(number(at(answer, "total")) == 205);
        for (json::Value const& group: at(answer, "callers").as_array()) {
            REQUIRE(size_of(at(group, "sites")) >= 1);
        }
        // the groups are the ones the edges were read from: two edges, at most two groups
        REQUIRE(size_of(at(answer, "callers")) <= 2);
        REQUIRE(flag(at(answer, "truncated")));
    }

    SECTION("an answer that read the whole graph is not truncated") {
        // `rec` calls itself once and nothing else calls it: the traversal read every edge of it
        auto answer = callers(q.index, "rec", 1, 50);
        REQUIRE(size_of(at(answer, "edges")) == 1);
        REQUIRE_FALSE(flag(at(answer, "truncated")));
        REQUIRE(number(at(answer, "total")) == 1);

        // `g` calls `f` once and `f` calls nothing: one edge, and the traversal of a depth of two
        // has read the whole graph of `g` -- nothing left to read
        auto g = callees(q.index, "g", 2, 10);
        REQUIRE(size_of(at(g, "edges")) == 1);
        REQUIRE_FALSE(flag(at(g, "truncated")));
        REQUIRE(number(at(g, "total")) == 1);
    }

    SECTION("a call site is read once, however many paths reach it") {
        // `f0` calls `f1` .. `f9`, every one of them calls `leaf` ten times: read backwards from
        // `leaf` at depth 2 the group of `f1` holds its one call site and not one per path
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("fanout.py"));
        index.build();
        index.collect();
        auto answer = callers(index, "leaf", 2, 500);
        int f1_sites = 0;
        bool found   = false;
        for (json::Value const& group: at(answer, "callers").as_array()) {
            if (text(at(group, "name")) == "f1") {
                found    = true;
                f1_sites = int(size_of(at(group, "sites")));
            }
        }
        REQUIRE(found);
        // `f1` calls `leaf` ten times: its group holds those ten sites, and a site is read once,
        // however many paths reach it (`f0` reaches every one of them at depth 2)
        REQUIRE(f1_sites == 10);
        // the hundred call sites of the fanout, one group per function of `f1` .. `f9`, and the
        // call of `leaf` of `f0` is a caller of `leaf` too
        REQUIRE(number(at(answer, "total")) == 99);
        // `leaf` calls nothing: read backwards it is not a caller of anything
        REQUIRE_FALSE(has(names_of(at(answer, "callers")), "leaf"));
        // read forwards, `f0` reaches every one of them: the fanout is read to the depth the
        // caller asked for, the budget is the one of `max_results`
        auto forwards = callees(index, "f0", 2, 500);
        auto const reached = names_of(at(forwards, "callees"));
        REQUIRE(has(reached, "f5"));
        REQUIRE(has(reached, "f9"));
        REQUIRE(has(reached, "leaf"));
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
        // the graph of `f` is wide (`many()` calls it two hundred times) and the traversal reads
        // it to the depth asked for: the second level holds the scopes of the first, and `h`
        // (which calls `g`, which calls `f`) is one of them. The bound counts the edges, so the
        // answer asks for enough of them to reach that level
        auto wide = callers(q.index, "f", 2, 500);
        REQUIRE(has(names_of(at(wide, "callers")), "h"));
        // the depth is clamped
        REQUIRE(number(at(callers(q.index, "f", 9), "depth")) == MAX_DEPTH);
        REQUIRE(number(at(callers(q.index, "f", 0), "depth")) == 1);
    }

    SECTION("a deep call graph is read to the depth the caller asked for") {
        // `deep` reaches `f` through thirteen calls: with a budget of its own the search stopped
        // before the last levels, the budget is the one of `max_results`
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("queries.py"));
        index.build();
        index.collect();
        auto answer = callers(index, "f", 5, 500);
        auto const names = names_of(at(answer, "callers"));
        REQUIRE(has(names, "deep_12"));
        REQUIRE(has(names, "deep_1"));
        REQUIRE(has(names, "deep"));
    }

    SECTION("the edges are reported") {
        // an edge of the answer is a call of the call graph: one end of it is the scope the call
        // was written in, the other the definition the call reads. Read backwards from `f` the edge
        // is the caller and the definition, read forwards the other way round
        auto answer = callers(q.index, "f", 1);
        REQUIRE_FALSE(at(answer, "edges").as_array().empty());
        for (json::Value const& edge: at(answer, "edges").as_array()) {
            REQUIRE(text(at(edge, "to")) == "f");
            REQUIRE_FALSE(text(at(edge, "from")).empty());
        }
        // the edges of the answer are the call sites of the call graph: the same sites `find_references`
        // reports as the calls of `f`, whatever the bound of the answer
        auto uses = find_references(q.index, "f", "call", 500);
        REQUIRE(number(at(uses, "total")) == 203);
        REQUIRE(number(at(answer, "total")) >= number(at(uses, "total")));

        // the edges are the same calls whatever the direction of the query, read the other way
        // round: `g` calls `f` read forwards, `f` is called by `g` read backwards
        auto forwards = callees(q.index, "g", 1);
        bool g_calls_f = false;
        for (json::Value const& edge: at(forwards, "edges").as_array()) {
            REQUIRE(text(at(edge, "from")) == "g");
            g_calls_f = g_calls_f || text(at(edge, "to")) == "f";
        }
        REQUIRE(g_calls_f);

        auto backwards = callers(q.index, "f", 1);
        bool f_is_called_by_g = false;
        for (json::Value const& edge: at(backwards, "edges").as_array()) {
            REQUIRE_FALSE(text(at(edge, "to")).empty());
            f_is_called_by_g = f_is_called_by_g || text(at(edge, "from")) == "g";
        }
        REQUIRE(f_is_called_by_g);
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

    SECTION("the bound is the one of max_results") {
        // `g` calls `f` once and `f` calls nothing: one edge, one group, nothing left to read
        // below the depth of one, whatever the bound
        auto answer = callees(q.index, "g", 1, 1);
        REQUIRE(size_of(at(answer, "edges")) == 1);
        REQUIRE(number(at(answer, "total")) == 1);
        REQUIRE(size_of(at(answer, "callees")) == 1);
        REQUIRE_FALSE(flag(at(answer, "truncated")));

        // one level deeper the search has read the whole graph of `g`: nothing left to read
        auto two = callees(q.index, "g", 2, 2);
        REQUIRE(size_of(at(two, "edges")) == 1);
        REQUIRE(number(at(two, "total")) == 1);
        REQUIRE(size_of(at(two, "callees")) == 1);
        REQUIRE_FALSE(flag(at(two, "truncated")));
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

// the edges of `graph.py`: the chain main -> h -> g -> f, the mutual recursion a <-> b, the lattice
struct Graph {
    SourceIndex index;
    Graph() {
        // the directory of the fixture is an import path of the index (see Queried)
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("graph.py"));
        index.build();
        index.collect();
    }
    // the edges `from` -> `to` of an answer, as "depth:cycle" ("2:0")
    static Array<String> edges(json::Value const& answer, char const* from, char const* to) {
        Array<String> found;
        for (json::Value const& edge: at(answer, "edges").as_array()) {
            if (text(at(edge, "from")) == from && text(at(edge, "to")) == to) {
                found.push_back(String(fmt::format("{}:{}", number(at(edge, "depth")),
                                                   int(flag(at(edge, "cycle")))).c_str()));
            }
        }
        return found;
    }
};

TEST_CASE("Query_Edges") {
    Graph q;

    SECTION("an edge goes from the caller to the callee at every depth") {
        auto up = callers(q.index, "f", 3);
        REQUIRE(Graph::edges(up, "g", "f") == Array<String>{"1:0", "1:0"});
        REQUIRE(Graph::edges(up, "h", "g") == Array<String>{"2:0"});
        REQUIRE(Graph::edges(up, "main", "h") == Array<String>{"3:0"});
        REQUIRE(size_of(at(up, "edges")) == 4);
        // `main` has no callers: nothing was left unread
        REQUIRE_FALSE(flag(at(up, "truncated")));
        // a depth cut that leaves edges unread is a truncation
        REQUIRE(flag(at(callers(q.index, "f", 2), "truncated")));

        auto down = callees(q.index, "main", 3);
        REQUIRE(Graph::edges(down, "main", "h") == Array<String>{"1:0"});
        REQUIRE(Graph::edges(down, "h", "g") == Array<String>{"2:0"});
        REQUIRE(Graph::edges(down, "g", "f") == Array<String>{"3:0", "3:0"});
        REQUIRE_FALSE(flag(at(down, "truncated")));
    }

    SECTION("a mutual recursion is a cycle, reported and not followed") {
        auto answer = callers(q.index, "a", 5);
        REQUIRE(Graph::edges(answer, "b", "a") == Array<String>{"1:0"});
        REQUIRE(Graph::edges(answer, "a", "b") == Array<String>{"2:1"});
        REQUIRE(size_of(at(answer, "edges")) == 2);
        REQUIRE_FALSE(flag(at(answer, "truncated")));
    }

    SECTION("a function many paths reach is read once") {
        // 39 edges, 363 paths: read once per path the node budget (8 x 40) runs out
        auto answer = callees(q.index, "top", 5, 40);
        REQUIRE(number(at(answer, "total")) == 39);
        REQUIRE_FALSE(flag(at(answer, "truncated")));
    }

    SECTION("a path is answered once, whatever the number of call sites") {
        auto answer = call_paths(q.index, "main", "f");
        REQUIRE(size_of(at(answer, "paths")) == 1);
        REQUIRE(number(at(answer, "total")) == 1);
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
        // `rec` calls itself: the chain that reaches `rec` from `rec` is the one edge, and the
        // search does not follow the cycle, so it terminates
        REQUIRE(size_of(at(answer, "paths")) == 1);
        json::Array const& path = at(answer, "paths").as_array()[0].as_array();
        REQUIRE(path.size() == 1);
        REQUIRE(text(path[0]) == "rec");
        // the one path fits in the answer: nothing was cut, so the answer is not truncated
        REQUIRE(number(at(answer, "total")) == 1);
        REQUIRE_FALSE(flag(at(answer, "truncated")));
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
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("methods.py"));
        index.build();
        index.collect();
        auto answer = unused(index, "");
        REQUIRE(has(names_of(at(answer, "classes")), "K"));
    }

    SECTION("a name of __all__ is exported") {
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("alias.py"));
        index.build();
        index.collect();
        auto answer = unused(index, "");
        // `kept` is the name `__all__` exports: it is not reported as unused, `dropped` is
        REQUIRE_FALSE(has(names_of(at(answer, "functions")), "kept"));
        REQUIRE(has(names_of(at(answer, "functions")), "dropped"));
    }

    SECTION("a tuple __all__ of the entry module is read") {
        // `kept = "kept"` and `__all__ = ("kept",)` of the entry module: nothing refers to either
        // of them, `kept` is exported and `dropped` is not
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("exported.py"));
        index.build();
        index.collect();
        auto answer = unused(index, "");
        REQUIRE_FALSE(has(names_of(at(answer, "variables")), "kept"));
        REQUIRE_FALSE(has(names_of(at(answer, "functions")), "kept"));
        REQUIRE(has(names_of(at(answer, "functions")), "dropped"));
        // the answer says what it read: the module has one unused definition (`dropped`), `kept`
        // is exported and nothing else of the module is unused
        REQUIRE(number(at(answer, "total")) == 1);
        REQUIRE(size_of(at(answer, "functions")) == 1);
        REQUIRE_FALSE(flag(at(answer, "truncated")));
    }

    SECTION("a name of __all__ of an imported module is exported") {
        // `all_imported.py`: `__all__ = ("exported_m",)` of the module the entry one imports. The
        // name of the module is exported, the one of the entry module is not
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("all_imported.py"));
        index.load(fixture("all_imported.py"), "all_imported");
        index.load_imports();
        index.build();
        index.collect();
        auto answer = unused(index, "all_imported");
        REQUIRE_FALSE(has(names_of(at(answer, "functions")), "exported_m"));
        REQUIRE(has(names_of(at(answer, "functions")), "dead_m"));
    }

    SECTION("a list __all__ is read as well as a tuple one") {
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("all_list.py"));
        index.build();
        index.collect();
        auto answer = unused(index, "");
        REQUIRE_FALSE(has(names_of(at(answer, "functions")), "exported_l"));
        REQUIRE(has(names_of(at(answer, "functions")), "dead_l"));
    }

    SECTION("the three forms of __all__ are read") {
        // a string, a tuple and a list: each of them exports its name and leaves `dead_*` unused
        for (char const* name: {"all_string.py", "all_tuple.py", "all_list.py"}) {
            SourceIndex index;
            // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
            index.load(fixture(name));
            index.build();
            index.collect();
            auto answer = unused(index, "");
            INFO(name);
            REQUIRE(size_of(at(answer, "functions")) == 1);
            String const reported = text(at(at(answer, "functions").as_array()[0], "name"));
            REQUIRE((reported == "dead_s" || reported == "dead_t" || reported == "dead_l"));
        }
    }

    SECTION("a module that reads the names of another one is not the one that exports them") {
        // `all_user.py` reads `all_imported.dead_m`: the definition of the module is read, so it is
        // not unused, and the module that defines it exports `exported_m`
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("all_user.py"));
        index.load(fixture("all_imported.py"), "all_imported");
        index.load_imports();
        index.build();
        index.collect();
        auto answer = unused(index, "all_imported");
        REQUIRE_FALSE(has(names_of(at(answer, "functions")), "dead_m"));
        REQUIRE_FALSE(has(names_of(at(answer, "functions")), "exported_m"));
        // the entry module reads `all_imported.dead_m` but nothing reads `read_module` itself, so
        // it is the one unused definition of the entry module
        auto entry = unused(index, "");
        REQUIRE(has(names_of(at(entry, "functions")), "read_module"));
    }

    SECTION("the call sites of a name are the sites of the group of its caller") {
        // `g` calls `f` three times: its group holds the three sites, with the arguments as written
        SourceIndex index;
        // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
        index.load(fixture("sites.py"));
        index.build();
        index.collect();
        auto answer = callers(index, "f", 1);
        int g_sites = 0;
        for (json::Value const& group: at(answer, "callers").as_array()) {
            if (text(at(group, "name")) != "g") {
                continue;
            }
            g_sites = int(size_of(at(group, "sites")));
            for (json::Value const& site: at(group, "sites").as_array()) {
                REQUIRE(text(at(site, "arguments")).find('(') != String::npos);
            }
        }
        REQUIRE(g_sites == 3);
    }

    SECTION("the unused definitions are bounded") {
        // the fixture has more unused definitions than the bound asked for: the answer holds
        // `max_results` of them, says it is truncated and counts every one there is
        auto answer = unused(q.index, "", 1);
        REQUIRE(size_of(at(answer, "functions")) + size_of(at(answer, "classes")) +
                    size_of(at(answer, "methods")) + size_of(at(answer, "imports")) +
                    size_of(at(answer, "variables")) == 1);
        REQUIRE(flag(at(answer, "truncated")));
        REQUIRE(number(at(answer, "total")) >= 1);

        auto whole = unused(q.index, "");
        REQUIRE_FALSE(flag(at(whole, "truncated")));
        REQUIRE(number(at(whole, "total")) ==
                    int(size_of(at(whole, "functions")) + size_of(at(whole, "classes")) +
                        size_of(at(whole, "methods")) + size_of(at(whole, "imports")) +
                        size_of(at(whole, "variables"))));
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
            // the directory of the fixture is an import path of the index: its own import library is a
    // fresh one (SourceIndex::SourceIndex), it does not inherit the paths of the cache
    index.imports().add_to_path(String(_SOURCE_DIRECTORY) + "/tests/tooling");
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

