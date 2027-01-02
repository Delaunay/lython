#include "tooling/query.h"

#include <algorithm>
#include <deque>
#include <functional>
#include <utility>

#include "comptime/walk.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

namespace lython {
namespace tooling {

namespace {

using Document = json::Value;

// the tail every answer carries: `truncated`, `total`, `max_results`, `unresolved`. The six tools
// end with this and with nothing else, so they cannot drift
json::Object bounded_result(int total, int returned, int max_results, Array<String> const& notes,
                            bool cut = false) {
    json::Object members;
    // `returned` is the number of entries the answer holds. Every caller reads it from its array
    // *before* that array is moved into the answer: a moved-from `Array` has size 0, and nothing
    // in the code says `Array` is a `std::vector`.
    // `truncated`: the query stopped before it had read all of the entries (a bound, a node
    // budget, a depth limit). The notes of the answer (`unresolved`) are not entries of it: a
    // query that answers a definition and reports the calls it could not resolve is not truncated
    // because of them, and `total` counts the entries the query found
    members.emplace_back("truncated", json::Value(cut));
    members.emplace_back("total", json::Value(total));
    members.emplace_back("max_results", json::Value(max_results));

    json::Array unresolved;
    // the notes of the index and the ones the query made itself, deduplicated and in order: the
    // calls the index could not resolve are notes of every query that reads the call graph, and a
    // query that reads the same call twice does not report it twice
    Set<String> seen;
    auto        add = [&](String const& what) {
        if (seen.insert(what).second) {
            unresolved.push_back(Document(std::string(what.data(), what.size())));
        }
    };
    for (String const& note: notes) {
        add(note);
    }
    members.emplace_back("unresolved", Document(std::move(unresolved)));
    return members;
}

// the members of an answer, with the tail of `bounded_result`
json::Value result(json::Object members, int total, int returned, int max_results,
                   Array<String> const& notes, bool cut = false) {
    json::Object tail = bounded_result(total, returned, max_results, notes, cut);
    for (auto& member: tail) {
        members.push_back(std::move(member));
    }
    return Document(std::move(members));
}

// the bound a caller asked for
int clamp_results(int asked) {
    if (asked <= 0) {
        return MAX_RESULTS;
    }
    return asked > HARD_CAP ? HARD_CAP : asked;
}

int clamp_depth(int asked) {
    if (asked <= 0) {
        return 1;
    }
    return asked > MAX_DEPTH ? MAX_DEPTH : asked;
}

String kind_name(UseKind kind) {
    switch (kind) {
    case UseKind::Read: return "read";
    case UseKind::Write: return "write";
    case UseKind::Call: return "call";
    case UseKind::Import: return "import";
    }
    return "read";
}

String kind_name(TargetKind kind) {
    switch (kind) {
    case TargetKind::Function: return "function";
    case TargetKind::Class: return "class";
    case TargetKind::Method: return "method";
    case TargetKind::Variable: return "variable";
    case TargetKind::Import: return "import";
    case TargetKind::Builtin: return "builtin";
    case TargetKind::NativeModule: return "native_module";
    case TargetKind::Unknown: return "unknown";
    }
    return "unknown";
}

// the location of a node, 1 based like the AST: a location the AST does not know (-2) is null
json::Value range_json(Location const& range) {
    json::Object members;
    members.emplace_back("lineno", range.lineno > 0 ? Document(range.lineno) : Document());
    members.emplace_back("col_offset", range.col_offset >= 0 ? Document(range.col_offset) : Document());
    members.emplace_back("end_lineno",
                         range.end_lineno > 0 ? Document(range.end_lineno) : Document());
    members.emplace_back("end_col_offset",
                         range.end_col_offset >= 0 ? Document(range.end_col_offset) : Document());
    return Document(std::move(members));
}

// the definition as a document: {"name", "qualified_name", "kind", "file", "module", "range",
// "signature", "builtin", "native"}
json::Value definition_json(Definition const& definition) {
    json::Object members;
    members.emplace_back("name", Document(std::string(definition.name.data(), definition.name.size())));
    members.emplace_back("qualified_name",
                         Document(std::string(definition.name.data(), definition.name.size())));
    members.emplace_back("kind", Document(std::string(kind_name(definition.kind).c_str())));
    members.emplace_back("file", Document(std::string(definition.file.data(), definition.file.size())));
    members.emplace_back("module", Document(std::string(definition.module.data(), definition.module.size())));
    members.emplace_back("range", range_json(definition.range));
    members.emplace_back("signature",
                         Document(std::string(definition.signature.data(), definition.signature.size())));
    members.emplace_back("builtin", json::Value(definition.builtin));
    members.emplace_back("native", json::Value(definition.native));
    return Document(std::move(members));
}

// the use as a document
json::Value use_json(Use const& use) {
    json::Object members;
    members.emplace_back("file", Document(std::string(use.file.data(), use.file.size())));
    members.emplace_back("module", Document(std::string(use.module.data(), use.module.size())));
    members.emplace_back("range", range_json(use.range));
    members.emplace_back("kind", Document(std::string(kind_name(use.kind).c_str())));
    members.emplace_back("enclosing",
                         Document(std::string(use.enclosing.data(), use.enclosing.size())));
    members.emplace_back("line", Document(std::string(use.line.data(), use.line.size())));
    members.emplace_back("resolved", json::Value(use.resolved));
    members.emplace_back("target", definition_json(use.target));
    return Document(std::move(members));
}

// the call site as a document: the arguments as written, the enclosing definition
json::Value site_json(CallSite const& site) {
    json::Object members;
    members.emplace_back("file", Document(std::string(site.site.file.data(), site.site.file.size())));
    members.emplace_back("range", range_json(site.site.range));
    members.emplace_back("enclosing",
                         Document(std::string(site.site.enclosing.data(), site.site.enclosing.size())));
    members.emplace_back("line", Document(std::string(site.site.line.data(), site.site.line.size())));
    members.emplace_back("arguments",
                         Document(std::string(site.arguments.data(), site.arguments.size())));
    members.emplace_back("variadic", json::Value(site.variadic));
    return Document(std::move(members));
}

// a note of the answer: `String` is a std::basic_string with the allocator of the project and
// fmt::format gives a std::string, so every note is made out of the text fmt wrote
template <typename... T> String note(fmt::format_string<T...> format, T&&... args) {
    return String(fmt::format(format, std::forward<T>(args)...).c_str());
}

// the notes of a call site that could not be resolved: "file:lineno: `callee` was not resolved"
String unresolved_note(CallSite const& site) {
    // the callee as it was written: the name of a Name, the attribute of an Attribute, the text of
    // the source line for anything else (`getattr(m, "f")`)
    String name = site.callee_text.empty() ? site.callee.name : site.callee_text;
    if (name.empty()) {
        name = "<anonymous>";
    }
    return note("{}:{}: `{}` was not resolved",
                std::string(site.site.file.data(), site.site.file.size()), site.site.range.lineno,
                name.c_str());
}

// the notes of the names the analysis of the module could not resolve (`getattr(m, "f")()`,
// `obj.method()`): a call the index cannot resolve is a note of the answer, never dropped silently
void add_unresolved_names(ModuleSource const* source, Array<String>& notes) {
    if (source == nullptr) {
        return;
    }
    for (String const& name: source->unresolved) {
        notes.push_back(note("{}: the name `{}` could not be resolved",
                             std::string(source->file.data(), source->file.size()),
                             std::string(name.data(), name.size())));
    }
}

// the uses of `target`: the uses whose target is that definition, matched by the node of the
// definition and not by the name (a local `f` is not a use of the module `f`). A definition that
// points at nothing matches nothing
Array<Use> uses_of_target(SourceIndex const& index, Definition const& target) {
    Array<Use> found;
    if (target.node == nullptr) {
        return found;
    }
    for (Use const& use: index.uses()) {
        if (use.target.node == target.node) {
            found.push_back(use);
        }
    }
    return found;
}

// the uses are sorted by (file, lineno, col_offset): the order a reader expects
void sort_uses(Array<Use>& uses) {
    std::sort(uses.begin(), uses.end(), [](Use const& left, Use const& right) {
        if (left.file != right.file) {
            return left.file < right.file;
        }
        if (left.range.lineno != right.range.lineno) {
            return left.range.lineno < right.range.lineno;
        }
        return left.range.col_offset < right.range.col_offset;
    });
}

// the key of the symbol table a name is in, when the table has one ("C.m" for `m` of `C`,
// "mod.f" for `f` of `mod`, "f" for `f`): empty when it has none
String symbol_key_for(SourceIndex const& index, String const& name) {
    if (index.symbols().count(name) > 0) {
        return name;
    }
    for (auto const& entry: index.symbols()) {
        String const& key = entry.first;
        if (key.size() > name.size() && key[key.size() - name.size() - 1] == '.' &&
            key.compare(key.size() - name.size(), name.size(), name) == 0) {
            return key;
        }
    }
    return String();
}

// the definitions of `symbol`: the definition of the key of the table `symbol` names ("C.m",
// "mod.f", "f") first, then every definition of that bare name (`f` of the entry module, `f` of
// `mod`), then the trailing segments of the keys ("m" finds "C.m"). The bare name comes first:
// `callees("g")` answers the callees of `g`, not the ones of the `g` that calls it
Array<Definition> definitions_of(SourceIndex const& index, String const& symbol) {
    Array<Definition> found;
    if (symbol.empty()) {
        return found;
    }

    Set<Node const*> seen;
    auto add = [&](Definition const& definition) {
        if (definition.node != nullptr) {
            if (!seen.insert(definition.node).second) {
                return;
            }
        } else {
            // a definition with no node of its own (an import: the name is bound by the statement,
            // the definition is the module it names) is the same definition under every key of the
            // table that holds it: one entry, not one per key
            for (Definition const& held: found) {
                if (held.node == nullptr && held.file == definition.file) {
                    return;
                }
            }
        }
        found.push_back(definition);
    };

    auto exact = index.symbols().find(symbol);
    if (exact != index.symbols().end()) {
        add(exact->second);
    }
    for (auto const& entry: index.symbols()) {
        if (entry.second.name == symbol) {
            add(entry.second);
        }
    }
    if (found.empty()) {
        for (auto const& entry: index.symbols()) {
            String const& key = entry.first;
            if (key.size() > symbol.size() && key[key.size() - symbol.size() - 1] == '.' &&
                key.compare(key.size() - symbol.size(), symbol.size(), symbol) == 0) {
                add(entry.second);
            }
        }
    }
    return found;
}

// the module a query named: the module of the definition of the symbol table when the name is one
// of them, the entry module otherwise (`""` names the entry module, a name the table does not have
// is a name of no module)
ModuleSource* named_source(SourceIndex const& index, String const& name) {
    for (Definition const& definition: definitions_of(index, name)) {
        if (ModuleSource* source = index.module_of(definition.file)) {
            return source;
        }
    }
    return index.entry();
}

// the qualified name of the definition `node` in the symbol table ("C.m", "f"), empty when the
// table has no key for it
String qualified_name_of(SourceIndex const& index, Definition const& definition) {
    if (definition.node == nullptr) {
        return definition.name;
    }
    for (auto const& entry: index.symbols()) {
        if (entry.second.node == definition.node) {
            return entry.first;
        }
    }
    return definition.name;
}

// the identity of a definition the traversal groups and follows on: the node of the definition
// when it has one, its qualified name otherwise (a nested function, the top level of a module)
String identity_of(Definition const& definition) {
    if (definition.node != nullptr) {
        return String(fmt::format("#{}", reinterpret_cast<std::uintptr_t>(definition.node)).c_str());
    }
    return definition.name;
}

// the definition a call site is made of: the definition of the scope the site is in when the
// symbol table has one ("C.m"), the definition of the scope the walk recorded for it otherwise
// (a nested function has no key of its own), the enclosing name and the file of the site as a
// last resort. The callers and the call paths group on it, so the top level of a module is
// "<module>"
Definition holder_of(SourceIndex const& index, CallSite const& site) {
    String     key = symbol_key_for(index, site.site.enclosing);
    Definition holder;
    holder.name   = site.site.enclosing;
    holder.file   = site.site.file;
    holder.module = site.site.module;
    if (!key.empty()) {
        auto own = index.symbols().find(key);
        if (own != index.symbols().end()) {
            return own->second;
        }
    }
    if (site.site.node != nullptr) {
        String scope = index.scope_key_of(site.site.node);
        if (!scope.empty()) {
            auto own = index.symbols().find(scope);
            if (own != index.symbols().end()) {
                return own->second;
            }
            holder.name = scope;
            return holder;
        }
    }
    holder.kind = TargetKind::Unknown;
    return holder;
}

// the identity of the scope a call site is in: the definition of the symbol table when the scope
// has one ("g", "C.m"), the enclosing of the site otherwise ("inner", "<module>"). The callers
// group on it, so a site is read from the definition of the scope that holds it
String identity_of_site(SourceIndex const& index, CallSite const& site) {
    Definition holder = holder_of(index, site);
    if (holder.node == nullptr) {
        return site.site.enclosing;
    }
    return identity_of(holder);
}

// the identity of the callee a call site reads: the definition it resolved to, the name it was
// called by when the index resolved nothing
String identity_of_callee(CallSite const& site) {
    return site.callee.node == nullptr ? site.callee.name : identity_of(site.callee);
}

// the name of the definition a call site reads: the name it is written with when the index resolved
// nothing (`getattr(m, "f")`, a call of a parameter). The edges of a traversal read it, so the
// other end of an edge is the name the call was written with and not the name of the query
String neighbour_name(CallSite const& site) {
    if (site.callee.node != nullptr) {
        return site.callee.name;
    }
    return site.callee_text.empty() ? site.callee.name : site.callee_text;
}

// the edges of the call graph that touch `target`: read backwards they are the calls of `target`
// (its callers), read forwards the calls `target` makes (its callees). The calls the index could
// not resolve are collected in `unresolved`, never dropped
struct Edges {
    Array<CallSite> sites;
    Array<CallSite> unresolved;
};

// the name a variable is bound to at module level: `alias = f` binds `alias` to the name `f`,
// `alias = mod.f` to the attribute `f` of `mod`. The value of the `Assign` that binds it, one
// hop, no loop: `alias = alias` and `a = b; b = a` stop here
ExprNode* alias_value(Definition const& variable) {
    if (variable.node == nullptr) {
        return nullptr;
    }
    // the target of an assignment is a Name of the Assign: the index does not own the tree, it
    // only reads it
    Name const* target = cast<Name>(variable.node);
    if (target == nullptr) {
        return nullptr;
    }
    Node const* parent = target->get_parent();
    Assign* assign = parent == nullptr ? nullptr : const_cast<Assign*>(cast<Assign>(parent));
    if (assign == nullptr || assign->value == nullptr) {
        return nullptr;
    }
    // the target of the assignment is the variable itself
    for (ExprNode* bound: assign->targets) {
        if (bound != target) {
            return nullptr;
        }
    }
    return assign->value;
}

// the definitions of the module level names a name is bound to (`alias = f`, `alias = mod.f`):
// the definition the assignment reads, looked up in the module the variable is bound in. The
// index does not walk the assignment targets (a target is a Name of the Assign, its parent is the
// Assign), so the alias is read out of the AST of the module, one hop, no loop
Array<Definition> aliases_of(SourceIndex const& index, Definition const& definition) {
    Array<Definition> found;
    if (definition.kind != TargetKind::Variable || definition.node == nullptr) {
        return found;
    }
    ExprNode* value = alias_value(definition);
    if (value == nullptr) {
        return found;
    }
    ModuleSource* source = index.module_of(definition.file);
    if (source == nullptr) {
        return found;
    }
    if (Name* name = cast<Name>(value)) {
        Definition bound = index.symbol_of(source, str(name->id));
        if (bound.resolved() && bound.node != definition.node) {
            found.push_back(bound);
        }
        return found;
    }
    if (Attribute* attribute = cast<Attribute>(value)) {
        if (Name* receiver = cast<Name>(attribute->value)) {
            Definition bound = index.symbol_of(source, str(receiver->id));
            if (bound.kind == TargetKind::Import || bound.kind == TargetKind::NativeModule) {
                Definition read = index.module_attribute(definition.module, str(receiver->id),
                                                         str(attribute->attr));
                if (read.resolved() && read.node != definition.node) {
                    found.push_back(read);
                }
            }
        }
    }
    return found;
}

// the edges of the call graph that touch `target`, read backwards (the callers of `target`): the
// calls whose callee is that definition, and the calls of a module level alias bound to it
// (`alias = f` makes `alias(1)` a call of `f`). The scope that holds the call is the caller, the
// top level of a module is "<module>"
Edges callers_of(SourceIndex const& index, Definition const& target) {
    Edges edges;
    if (target.node == nullptr) {
        return edges;
    }
    for (CallSite const& site: index.calls()) {
        if (site.callee.node == nullptr) {
            // the call the index could not resolve: a note of the answer, never an edge. A call of
            // a variable the index cannot read (`alias = getattr(m, "f")`) is a note of its own
            if (site.callee.kind == TargetKind::Variable &&
                aliases_of(index, site.callee).empty()) {
                edges.unresolved.push_back(site);
            }
            continue;
        }
        if (site.callee.node == target.node) {
            edges.sites.push_back(site);
            continue;
        }
        // `alias(1)`: the callee is a variable the index resolved to its target, and the value of
        // that assignment is the definition the call reads
        if (site.callee.kind == TargetKind::Variable) {
            Array<Definition> aliases = aliases_of(index, site.callee);
            for (Definition const& alias: aliases) {
                if (alias.node == target.node) {
                    edges.sites.push_back(site);
                    break;
                }
            }
            // the call is read through the binding: it is not an edge of the alias itself. A
            // variable the index cannot read (`alias = getattr(m, "f")`) is a note of the answer,
            // never dropped silently
            if (aliases.empty()) {
                edges.unresolved.push_back(site);
            }
            continue;
        }
    }
    return edges;
}

// the edges of the call graph that touch `target`, read forwards (the calls `target` makes): the
// calls of its own body, the ones it resolves to and the ones it does not. A call the index
// resolved to another definition is an edge to that definition and not an edge of `target`; a
// call it could not resolve (`obj.method()`, `getattr(m, "f")()`, a call of a parameter) is a
// note of the answer, never an edge and never dropped silently. A call of the class itself
// (`C()` of `class C`) is not an edge of it either.
//
// A call of the body of `target` the walk read from another scope -- the call of a nested
// definition, `g()` of `km`'s `inner` -- is a call of that definition and not of `target`: the
// walk records the scope of every body it walks, so the enclosing of a call is the definition
// that holds it. The scope is matched by the node of the definition of the symbol table and not
// by the name it is written with: two modules that define `k` are two scopes.
//
// The callee of a call of a module level alias (`alias(1)` of `alias = f`) is the definition the
// alias reads, not the alias: the callee is `f`, and `f` is a callee of `target` too
Edges callees_of(SourceIndex const& index, Definition const& target) {
    Edges edges;
    if (target.node == nullptr) {
        return edges;
    }
    String key = qualified_name_of(index, target);
    for (CallSite const& site: index.calls()) {
        // the scope the site is in, by node when the walk recorded one, by the key of the table
        // otherwise
        String scope = site.site.node == nullptr ? String() : index.scope_key_of(site.site.node);
        if (scope.empty()) {
            scope = symbol_key_for(index, site.site.enclosing);
        }
        if (scope != key) {
            continue;
        }
        if (site.callee.node == nullptr) {
            // the call the index could not resolve: a note of the answer, never an edge
            edges.unresolved.push_back(site);
            continue;
        }
        // `alias(1)`: the callee is a variable the index cannot read (`alias = getattr(m, "f")`):
        // the call is a note of the answer, never an edge of the alias
        if (site.callee.kind == TargetKind::Variable && aliases_of(index, site.callee).empty()) {
            edges.unresolved.push_back(site);
            continue;
        }
        // `alias(1)`: the callee is a variable the index resolved to its target, and the value of
        // that assignment is the definition the call reads. The edge is the one of the definition
        // the alias reads, so a call of an alias is an edge of that definition and not of the
        // alias itself
        if (site.callee.kind == TargetKind::Variable) {
            Array<Definition> aliases = aliases_of(index, site.callee);
            if (!aliases.empty()) {
                for (Definition const& alias: aliases) {
                    if (alias.node == target.node) {
                        edges.sites.push_back(site);
                        break;
                    }
                }
                continue;
            }
        }
        // a call of the class itself (`C()` of `class C`): the name is the definition of the
        // class, it is not an edge of it. A call of a function that calls itself is an edge of it:
        // the cycle of `rec` is reported whatever the direction of the query reads
        if (site.callee.node == target.node && target.kind != TargetKind::Function) {
            continue;
        }
        edges.sites.push_back(site);
    }
    return edges;
}

Edges edges_of(SourceIndex const& index, Definition const& target, bool reverse) {
    return reverse ? callers_of(index, target) : callees_of(index, target);
}

// the node budget of a traversal: the search reads at most this many call sites, so a dense call
// graph cannot make a query run for ever. The budget is the one the caller asked for (`max_results`),
// so a caller that asks for a few results is not cut off by a budget of its own
int node_budget(int limit) { return limit * 8; }

// one caller / callee of a traversal: the definition, how far it is, whether the edge is a cycle
// and the sites it is reached by
struct Neighbour {
    Definition      definition;
    int             depth = 0;
    bool            cycle = false;
    Array<CallSite> sites;
    // the other end of each site: the definition the step that read it started from
    Array<String> ends;
};

// the answer of a traversal: the neighbours, the calls the index could not resolve on the way
// (notes of the answer, never neighbours of the call graph), and whether the search stopped before
// it had read the whole graph (the node budget ran out, or a level was left)
struct Walk {
    Array<Neighbour> neighbours;
    Array<String>    notes;
    bool             cut = false;
};

// the neighbours of `target` at `depth`, breadth first. `reverse`: the callers, `forward`: the
// callees. `path` is the set of the definitions the current path goes through: an edge that comes
// back to one of them is a cycle -- it is reported ("cycle") and **not followed**, so `f -> g ->
// f` stops. A function that calls itself is a caller of itself: its edge is kept and marked.
//
// The search is bounded twice: one step per distinct (neighbour, level), so a neighbour is followed
// once however many paths reach it, and a node budget on the neighbours it reads, so a call graph
// of a fanout of twenty does not take minutes. The call sites are not bounded by that step: every
// call site of a neighbour is a site of its group, however many of them there are
Walk traverse(SourceIndex const& index, Definition const& target, int depth, bool reverse,
              int limit) {
    Walk walk;
    Array<Neighbour>& out = walk.neighbours;
    Dict<String, std::size_t> grouped;  // the key of the group -> its index in `out`
    int                      budget = node_budget(limit);

    // the neighbours already followed, by (identity, level): a neighbour is followed once, however
    // many paths reach the same neighbour at the same level
    Set<String> enqueued;

    auto group = [&](String const& key, Definition const& definition, int level) -> std::size_t {
        auto found = grouped.find(key);
        if (found != grouped.end()) {
            out[found->second].depth = std::min(out[found->second].depth, level);
            return found->second;
        }
        grouped[key] = out.size();
        out.push_back(Neighbour());
        out.back().definition = definition;
        out.back().depth      = level;
        return out.size() - 1;
    };

    // the call sites a group holds: every call site of the neighbour, one per call node, so a call
    // site reached from two paths is one site of the group and not two
    Dict<Node const*, std::size_t> in_group;

    auto add_site = [&](std::size_t at, CallSite const& site, Definition const& end) {
        Node const* key = site.site.node;
        if (key != nullptr && !in_group.insert({key, at}).second) {
            // the call site was already read into a group
            return;
        }
        out[at].sites.push_back(site);
        out[at].ends.push_back(end.name);
    };

    struct Step {
        Definition target;
        int        level;
        // the identities of the definitions the path goes through: an edge that comes back to one
        // of them closes a cycle, it is reported and not followed
        Set<String> path;
    };
    std::deque<Step> queue;
    queue.push_back({target, 0, {identity_of(target)}});

    while (!queue.empty() && queue.front().level < depth) {
        Step  step  = queue.front();
        queue.pop_front();
        Edges edges = edges_of(index, step.target, reverse);

        // the ones to follow: not the ones whose other end is already on the path, that is the
        // cycle reported below. Both ends of the edge are read the same way round: the neighbour
        // of a reverse edge is the scope that holds the call, the one of a forward edge the callee
        Set<String> blocked;
        for (CallSite const& site: edges.sites) {
            String neighbour = reverse ? identity_of_site(index, site) : identity_of_callee(site);
            String other     = reverse ? identity_of_callee(site) : identity_of_site(index, site);
            if (step.path.count(neighbour) > 0) {
                blocked.insert(other);
            }
        }

        for (CallSite const& site: edges.sites) {
            // the neighbour of the edge: the scope that holds the call, read backwards, the
            // definition the call reads, read forwards
            String key = reverse ? identity_of_site(index, site) : identity_of_callee(site);
            if (key.empty()) {
                key = reverse ? site.site.enclosing : site.callee.name;
            }
            // a function that calls itself is a caller of itself: its edge is kept and marked as
            // a cycle (`rec` of `def rec(n): return rec(n - 1)`), it is not followed. The edge is
            // kept whatever the path holds, so the query of a recursive function answers it
            bool self_call = key == identity_of(step.target);
            if (blocked.count(key) > 0 && !self_call) {
                continue;
            }
            Definition neighbour = reverse ? holder_of(index, site) : site.callee;
            std::size_t at = group(key, neighbour, step.level + 1);
            add_site(at, site, step.target);
            // the other end of the edge is a definition already on the path, or the definition
            // itself: this edge closes a cycle, it is reported and not followed
            out[at].cycle = out[at].cycle || self_call || step.path.count(key) > 0;
            if (out[at].cycle) {
                // the cycle is not followed: the traversal of it stops here
                continue;
            }
            // the neighbour is followed once, however many call sites and paths reach it: the step
            // is enqueued once, the budget counts the steps and not the call sites
            if (!enqueued.insert(String(fmt::format("{}@{}", std::string(key.c_str()),
                                                    step.level + 1).c_str()))
                     .second) {
                continue;
            }
            if (budget <= 0) {
                // the node budget ran out: the answer says it is truncated
                walk.cut = true;
                continue;
            }
            budget -= 1;

            Set<String> deeper = step.path;
            deeper.insert(key);
            queue.push_back({neighbour, step.level + 1, deeper});
        }
        for (CallSite const& site: edges.unresolved) {
            // the call the index could not resolve is a note of the answer, never a neighbour of
            // the call graph: it is not grouped, it is reported as a note. The notes are read
            // whatever the budget is, the budget stops the search and not the reporting
            walk.notes.push_back(unresolved_note(site));
            if (budget <= 0) {
                walk.cut = true;
                break;
            }
            budget -= 1;
        }
    }
    // a level the search did not read is a truncation too: a step one level deeper than the depth
    // asked for that has edges of its own (an empty frontier left nothing unread)
    for (Step const& step: queue) {
        Edges left = edges_of(index, step.target, reverse);
        if (!left.sites.empty() || !left.unresolved.empty()) {
            walk.cut = true;
            break;
        }
    }
    return walk;
}

// the last segment of a qualified name ("C.__init__" -> "__init__", "f" -> "f")
String last_segment(String const& name) {
    std::size_t dot = name.rfind('.');
    return dot == String::npos ? name : name.substr(dot + 1);
}

// the names `__all__` of the module exports: read out of the `Assign` to the Name `__all__` of
// the module (sema does not read it, src/sema/sema_import.cpp). The value is read out of the
// string constants it holds (`"kept"` of `__all__ = ("kept",)`, of `__all__ = ["kept"]`, of
// `__all__ = "kept"`), whatever form the assignment takes, and out of the names the module binds
// (`__all__ = (kept,)` of `kept = "kept"`: the name the tuple holds is the one the module exports)
Set<String> exported_names(ModuleSource const* source) {
    Set<String> names;
    if (source == nullptr || source->mod == nullptr) {
        return names;
    }

    struct FindAll: comptime::Walk {
        Array<ExprNode*> values;
        // the assignments of the module, whatever the walk visits: `__all__ = (kept,)` reads the
        // value the name `kept` holds
        Array<StmtNode*> statements;
        void stmt(StmtNode* stmt) override {
            statements.push_back(stmt);
            if (Assign* assign = cast<Assign>(stmt)) {
                for (ExprNode* target: assign->targets) {
                    if (Name* name = cast<Name>(target)) {
                        if (str(name->id) == "__all__") {
                            values.push_back(assign->value);
                        }
                    }
                }
            } else if (AugAssign* aug = cast<AugAssign>(stmt)) {
                // `__all__ += [...]`: the names it adds are exported too
                if (Name* name = cast<Name>(aug->target)) {
                    if (str(name->id) == "__all__") {
                        values.push_back(aug->value);
                    }
                }
            }
            comptime::Walk::stmt(stmt);
        }
    };

    FindAll found;
    found.body(source->mod->body);

    // the value the name holds in the module: the `Assign` that binds it, one name, no loop
    std::function<ExprNode*(String const&)> value_of = [&](String const& name) -> ExprNode* {
        for (StmtNode* stmt: found.statements) {
            if (Assign* assign = cast<Assign>(stmt)) {
                for (ExprNode* target: assign->targets) {
                    if (Name* bound = cast<Name>(target)) {
                        if (str(bound->id) == name) {
                            return assign->value;
                        }
                    }
                }
            }
        }
        return nullptr;
    };

    // the names the value of `__all__` holds: the string constants it is made of, and the names
    // it holds read one level (`__all__ = (kept,)` of `kept = "kept"`)
    std::function<void(ExprNode*)> read = [&](ExprNode* node) {
        if (node == nullptr) {
            return;
        }
        if (Constant* constant = cast<Constant>(node)) {
            if (constant->value.is_type<String>()) {
                String const& text = constant->value.as<String>();
                names.insert(String(text.data(), text.size()));
            }
            return;
        }
        if (ListExpr* list = cast<ListExpr>(node)) {
            for (ExprNode* elt: list->elts) {
                read(elt);
            }
            return;
        }
        if (TupleExpr* tuple = cast<TupleExpr>(node)) {
            for (ExprNode* elt: tuple->elts) {
                read(elt);
            }
            return;
        }
        if (Name* name = cast<Name>(node)) {
            // the name the module binds is exported: `__all__ = (kept,)` of `kept = "kept"`
            String text = str(name->id);
            names.insert(String(text.data(), text.size()));
            read(value_of(text));
        }
    };
    for (ExprNode* value: found.values) {
        read(value);
    }
    return names;
}

// a dunder method (`__init__`, `__repr__`, ...): a name between two `__`
bool is_dunder(String const& name) {
    return name.size() > 4 && name.compare(0, 2, "__") == 0 &&
           name.compare(name.size() - 2, 2, "__") == 0;
}

// the names a decorator or a base class refers to: they are used even when nothing reads the
// definition they name
void referenced_by_decoration(ModuleSource const* source, Set<String>& names) {
    if (source == nullptr || source->mod == nullptr) {
        return;
    }

    struct Decorations: comptime::Walk {
        Set<String>& names;

        explicit Decorations(Set<String>& into): names(into) {}

        void collect(ExprNode* slot) {
            if (Name* name = cast<Name>(slot)) {
                names.insert(str(name->id));
            }
            children(slot);
        }
        void stmt(StmtNode* stmt) override {
            if (FunctionDef* def = cast<FunctionDef>(stmt)) {
                for (Decorator const& decorator: def->decorator_list) {
                    collect(decorator.expr);
                }
            } else if (ClassDef* def = cast<ClassDef>(stmt)) {
                for (Decorator const& decorator: def->decorator_list) {
                    collect(decorator.expr);
                }
                // the bases and the keywords of a class are evaluated around it
                for (ExprNode* base: def->bases) {
                    collect(base);
                }
                for (Keyword& keyword: def->keywords) {
                    collect(keyword.value);
                }
            }
            comptime::Walk::stmt(stmt);
        }
    };

    Decorations decorations(names);
    decorations.body(source->mod->body);
}

// the module writes names or attributes the index cannot see: sema says so, and the flags it kept
// for the module are the ones the index reads (`SemanticAnalyser::module_flags`, the copy the index
// keeps in `ModuleSource`), so nothing of it is reported as unused. A call the index could not
// resolve (`obj.method()`, `getattr(m, "f")()`) is not one of them: the name is a note of the
// answer and the query still reports the names of the module that are unused
bool writes_what_the_index_cannot_see(ModuleSource const* source) {
    return source != nullptr && (source->dynamic_names || source->dynamic_attributes ||
                                 source->dynamic_imports);
}

// a class that holds a method of the module: the body of a method reads the class it is in, so the
// class is read and not reported as unused (`unused` reads it). The methods are the ones the walk
// read: the walk reads the body of a method and the class it is in, so a method nothing refers to
// is reported as unused and not the class that holds it
bool held_by_a_method(SourceIndex const& index, Definition const& definition) {
    if (definition.node == nullptr) {
        return false;
    }
    for (Use const& use: index.uses()) {
        if (use.target.node == definition.node && use.enclosing.find('.') != String::npos) {
            return true;
        }
    }
    return false;
}

// the definitions of the module `scope`, in the order they were found
Array<Definition> definitions_in(SourceIndex const& index, String const& scope) {
    Array<Definition> found;
    for (auto const& entry: index.symbols()) {
        Definition const& definition = entry.second;
        // the key of the table is "module.name": the definitions of the entry module are keyed by
        // their bare name, the ones of an imported module by "mod.name". The scope the query named
        // is the name the index loaded the module under, so the key is matched against it and the
        // definitions of the entry module are the ones without a dot
        if (scope.empty()) {
            if (entry.first.find('.') != String::npos) {
                continue;
            }
        } else if (entry.first.compare(0, scope.size() + 1, scope + ".") != 0) {
            continue;
        }
        found.push_back(definition);
    }
    return found;
}

// one end of an edge as a document
json::Value name_json(String const& name) {
    return Document(std::string(name.data(), name.size()));
}

// the neighbour of a traversal as a document: the scope the traversal reached (the callers) or the
// definition it calls (the callees), how deep it is, whether the edge is a cycle, and its call
// sites. `sites` holds the edges the answer reports, `qualified` the key of the definition in the
// symbol table when the query reads the callees
json::Value neighbour_json(Neighbour const& neighbour, json::Array const& sites,
                           String const& qualified) {
    json::Object members;
    members.emplace_back("name",
                         Document(std::string(neighbour.definition.name.data(),
                                              neighbour.definition.name.size())));
    if (!qualified.empty()) {
        members.emplace_back("qualified_name", Document(std::string(qualified.data(),
                                                                    qualified.size())));
    }
    members.emplace_back("kind",
                         Document(std::string(kind_name(neighbour.definition.kind).c_str())));
    members.emplace_back("file",
                         Document(std::string(neighbour.definition.file.data(),
                                              neighbour.definition.file.size())));
    members.emplace_back("module",
                         Document(std::string(neighbour.definition.module.data(),
                                              neighbour.definition.module.size())));
    members.emplace_back("range", range_json(neighbour.definition.range));
    members.emplace_back("signature",
                         Document(std::string(neighbour.definition.signature.data(),
                                              neighbour.definition.signature.size())));
    members.emplace_back("builtin", json::Value(neighbour.definition.builtin));
    members.emplace_back("native", json::Value(neighbour.definition.native));
    members.emplace_back("depth", json::Value(neighbour.depth));
    members.emplace_back("cycle", json::Value(neighbour.cycle));
    members.emplace_back("sites", Document(std::move(sites)));
    return Document(std::move(members));
}

// one edge of the call graph as a document: the scope that holds the call and the definition it
// calls, in that order whatever the direction of the query
json::Value edge_json(String const& from, String const& to, int depth, bool cycle) {
    json::Object members;
    members.emplace_back("from", name_json(from));
    members.emplace_back("to", name_json(to));
    members.emplace_back("depth", json::Value(depth));
    members.emplace_back("cycle", json::Value(cycle));
    return Document(std::move(members));
}

// the answer of the graph queries (`callers` / `callees`), read out of one traversal per definition
// the query named.
//
// The bound is one, `max_results`, and it counts the **edges**: a group holds its call sites, an
// edge is one of them, so `total` is the number of call sites the traversal read, `shown` the ones
// the answer holds and `truncated` says whether the answer stopped before it had read them all.
// The groups are the ones the edges were read from, so a group is reported only when it holds an
// edge the answer holds: the groups and the edges cannot disagree. A call site is read once,
// however many neighbours or paths reach it: the same call of the same scope is the same edge.
//
// An edge reads from the scope that holds the call and points at the definition the call reads,
// whatever the direction of the query: the scope of a caller is the one the call was written in,
// the one of a callee the name the call was written with.
struct GraphAnswer {
    json::Array groups;
    json::Array edges;
    Array<String> notes;
    int total  = 0;
    int shown  = 0;
    bool cut   = false;
};

GraphAnswer graph_answer(SourceIndex const& index, Array<Definition> const& targets,
                         int depth, int limit, bool reverse) {
    GraphAnswer answer;
    // the call sites the answer already read: a site is an edge, it is read once
    Set<Node const*> seen_edges;

    for (Definition const& target: targets) {
        Walk walk = traverse(index, target, depth, reverse, limit);
        for (String const& note: walk.notes) {
            answer.notes.push_back(note);
        }
        answer.cut = answer.cut || walk.cut;
        for (Neighbour const& neighbour: walk.neighbours) {
            // the scope the traversal reached is a definition of the call graph: a name it could
            // not resolve (`inner` of a nested function, a parameter) is a note, never a caller
            if (!neighbour.definition.resolved()) {
                continue;
            }
            // the definition the traversal reached is the one the query is about: it is not a
            // caller of itself unless it calls itself (the cycle of `rec`, which the traversal
            // marks and keeps), and a scope the walk read from another module is not a caller of
            // it either
            if (neighbour.definition.node == target.node && !neighbour.cycle) {
                continue;
            }
            // the edges of the group, in the order the traversal read them. A call site is read
            // once, however many neighbours or paths reach it: the same call of the same scope is
            // the same edge, it is not counted once per path that reaches it
            Array<CallSite> sites;
            Array<String>   ends;
            for (std::size_t i = 0; i < neighbour.sites.size(); ++i) {
                if (!seen_edges.insert(neighbour.sites[i].site.node).second) {
                    continue;
                }
                sites.push_back(neighbour.sites[i]);
                ends.push_back(neighbour.ends[i]);
            }
            if (sites.empty()) {
                continue;
            }
            // the bound: the edges the answer does not hold are counted, they are not reported
            int const room = limit - answer.shown;
            int const take = std::min(int(sites.size()), room);
            for (int i = 0; i < take; ++i) {
                // from the scope the call was written in to the definition the call reads: one end
                // is the site, the other the definition the step that read it started from
                String from = reverse ? sites[i].site.enclosing : ends[i];
                String to   = reverse ? ends[i] : neighbour_name(sites[i]);
                answer.edges.push_back(edge_json(from, to, neighbour.depth, neighbour.cycle));
            }
            answer.total += int(sites.size());
            answer.shown += take;
            if (take < int(sites.size())) {
                // the answer stopped before it had read every edge of the group
                answer.cut = true;
            }
            if (take == 0) {
                // the bound is reached: no group is reported without an edge of its own
                continue;
            }
            // the group holds the edges the answer reports, in the order they were read
            json::Array held;
            for (int i = 0; i < take; ++i) {
                held.push_back(site_json(sites[i]));
            }
            String qualified = reverse ? String() : qualified_name_of(index, neighbour.definition);
            answer.groups.push_back(neighbour_json(neighbour, held, qualified));
        }
    }
    return answer;
}

}  // namespace

json::Value find_definition(SourceIndex const& index, String const& symbol, int line, int col,
                            int max_results) {
    Array<String> notes = index.unresolved_notes();
    json::Array  definitions;

    if (line > 0) {
        // by position: the name whose range holds the position, then the definition it resolves to
        // (the use of the name when it is not a definition itself). The line is 1 based (the line
        // of the AST), the column the 0 based column of the AST: the ranges of the nodes are the
        // ranges of the source
        int const column = col;
        // the position is held by a range that holds it: the line of the range, the column of the
        // source at it. A blank line holds no name at any column, so a position on one answers a
        // note and not the definition of the statement around it
        auto holds = [&](Location const& range) {
            if (range.lineno != line || range.col_offset < 0) {
                return false;
            }
            if (range.end_col_offset >= 0 && column > range.end_col_offset) {
                return false;
            }
            return column >= range.col_offset;
        };
        // the definitions of the module first: the position of `def f(a, b=1)` is the definition
        // of `f`, not the parameter `a`
        for (auto const& entry: index.symbols()) {
            Definition const& definition = entry.second;
            if (definition.node != nullptr && holds(definition.range)) {
                json::Object members;
                members.emplace_back("definition", definition_json(definition));
                definitions.push_back(Document(std::move(members)));
                break;
            }
        }
        if (definitions.empty()) {
            for (Use const& use: index.uses()) {
                if (!holds(use.range)) {
                    continue;
                }
                json::Object members;
                members.emplace_back("use", use_json(use));
                members.emplace_back("definition", definition_json(use.target));
                definitions.push_back(Document(std::move(members)));
                break;
            }
        }
        if (definitions.empty()) {
            // the position holds no name: the answer says so, and it is not truncated because of
            // the notes of the index (`sys` is provided by the runtime, the calls the index could
            // not resolve): those are notes of the answer, not entries of it
            notes.clear();
            notes.push_back(note("{}:{}: no name at that position",
                                        index.entry() == nullptr
                                            ? std::string()
                                            : std::string(index.entry()->file.data(),
                                                          index.entry()->file.size()),
                                        line, col));
        }
    } else {
        for (Definition const& definition: definitions_of(index, symbol)) {
            definitions.push_back(definition_json(definition));
        }
        if (definitions.empty() && !symbol.empty()) {
            notes.push_back(note("`{}` was not found in the symbol table",
                                std::string(symbol.data(), symbol.size())));
        }
    }

    int const limit = clamp_results(max_results);
    int const total = int(definitions.size());
    if (total > limit) {
        definitions.resize(limit);
    }

    // the count is read before the array is moved into the answer: a moved-from `Array` has size 0
    int const returned = int(definitions.size());

    json::Object members;
    members.emplace_back("symbol", Document(std::string(symbol.data(), symbol.size())));
    members.emplace_back("definitions", Document(std::move(definitions)));
    // the notes of the index (`sys` is provided by the runtime, the calls the index could not
    // resolve) are notes of the answer, not entries of it, so they never make the answer truncated;
    // the bound does: a name defined twice answers one definition of the two with `max_results` of
    // one, and that answer is truncated
    return result(std::move(members), total, returned, limit, notes, total > returned);
}

json::Value find_references(SourceIndex const& index, String const& symbol, String const& kind,
                            int max_results) {
    Array<String> notes = index.unresolved_notes();

    Array<Definition> found = definitions_of(index, symbol);
    json::Array       definition_docs;
    for (Definition const& definition: found) {
        definition_docs.push_back(definition_json(definition));
    }
    if (found.empty() && !symbol.empty()) {
        notes.push_back(note("`{}` was not found in the symbol table",
                                std::string(symbol.data(), symbol.size())));
    }

    // the uses of every definition of that name, whatever the kind asked for
    Array<Use> uses;
    for (Definition const& definition: found) {
        Array<Use> own = uses_of_target(index, definition);
        uses.insert(uses.end(), own.begin(), own.end());
    }
    // a name the symbol table does not have (a parameter, a local, an attribute of an object):
    // the uses that were never resolved are the ones a tool can still answer for
    if (found.empty() && !symbol.empty()) {
        for (Use const& use: index.uses()) {
            if (!use.resolved && use.target.name == symbol) {
                uses.push_back(use);
            }
        }
        // the calls of that name the index could not resolve: they are notes, never dropped
        for (CallSite const& site: index.calls()) {
            if (!site.callee.resolved() && site.callee.name == symbol) {
                notes.push_back(unresolved_note(site));
            }
        }
    }
    sort_uses(uses);

    Array<Use> kept;
    for (Use const& use: uses) {
        if (kind == "all" || kind.empty() || kind_name(use.kind) == kind) {
            kept.push_back(use);
        }
    }

    int const total = int(kept.size());
    int const limit = clamp_results(max_results);
    json::Array use_docs;
    // the bound: the answer holds at most `max_results` uses, `total` counts every one there is
    // and `truncated` says the answer stopped before it had read them all
    for (std::size_t i = 0; i < kept.size() && int(use_docs.size()) < limit; ++i) {
        use_docs.push_back(use_json(kept[i]));
    }

    // both counts are read before the arrays are moved into the answer: a moved-from `Array` has
    // size 0, and reading it afterwards would report every answer with a use as truncated
    int const returned = int(use_docs.size());

    json::Object members;
    members.emplace_back("symbol", Document(std::string(symbol.data(), symbol.size())));
    members.emplace_back("kind", Document(std::string(kind.data(), kind.size())));
    members.emplace_back("definitions", Document(std::move(definition_docs)));
    members.emplace_back("uses", Document(std::move(use_docs)));
    return result(std::move(members), total, returned, limit, notes, total > returned);
}

json::Value callers(SourceIndex const& index, String const& function, int depth, int max_results) {
    Array<String> notes = index.unresolved_notes();
    int const     level = clamp_depth(depth);
    int const     limit = clamp_results(max_results);

    Array<Definition> found = definitions_of(index, function);
    if (found.empty() && !function.empty()) {
        notes.push_back(note("`{}` was not found in the symbol table",
                                std::string(function.data(), function.size())));
    }
    // the calls the index could not resolve are notes of every query that reads the call graph:
    // a name the index did not resolve (`alias(1)`, `obj.method()`) is never dropped silently
    for (CallSite const& site: index.unresolved_calls()) {
        notes.push_back(unresolved_note(site));
    }
    // the names the analysis of the module could not resolve (`obj.method()`): the module the
    // query named is the one they are read from
    add_unresolved_names(named_source(index, function), notes);

    GraphAnswer answer = graph_answer(index, found, level, limit, true);
    for (String const& note: answer.notes) {
        notes.push_back(note);
    }

    json::Object members;
    members.emplace_back("function", Document(std::string(function.data(), function.size())));
    members.emplace_back("depth", json::Value(level));
    members.emplace_back("callers", Document(std::move(answer.groups)));
    members.emplace_back("edges", Document(std::move(answer.edges)));
    // `total` counts the edges the traversal read and `shown` the ones the answer holds: the bound
    // is the one of `max_results`, and `truncated` says whether the answer stopped before it had
    // read every edge of the call graph
    return result(std::move(members), answer.total, answer.shown, limit, notes, answer.cut);
}

json::Value callees(SourceIndex const& index, String const& function, int depth, int max_results) {
    Array<String> notes = index.unresolved_notes();
    int const     level = clamp_depth(depth);
    int const     limit = clamp_results(max_results);

    Array<Definition> found = definitions_of(index, function);
    if (found.empty() && !function.empty()) {
        notes.push_back(note("`{}` was not found in the symbol table",
                                std::string(function.data(), function.size())));
    }
    // the calls the index could not resolve are notes of every query that reads the call graph:
    // a name the index did not resolve (`alias(1)`, `obj.method()`) is never dropped silently
    for (CallSite const& site: index.unresolved_calls()) {
        notes.push_back(unresolved_note(site));
    }
    // the names the analysis of the module could not resolve (`obj.method()`): the module the
    // query named is the one they are read from
    add_unresolved_names(named_source(index, function), notes);

    // the same bound and the same tail as `callers`: the edges of the call graph, bounded by
    // `max_results`, `total` counting every edge the traversal read
    GraphAnswer answer = graph_answer(index, found, level, limit, false);
    for (String const& note: answer.notes) {
        notes.push_back(note);
    }

    json::Object members;
    members.emplace_back("function", Document(std::string(function.data(), function.size())));
    members.emplace_back("depth", json::Value(level));
    members.emplace_back("callees", Document(std::move(answer.groups)));
    members.emplace_back("edges", Document(std::move(answer.edges)));
    return result(std::move(members), answer.total, answer.shown, limit, notes, answer.cut);
}

json::Value call_paths(SourceIndex const& index, String const& from, String const& to,
                       int max_results) {
    Array<String> notes = index.unresolved_notes();
    int const     limit = clamp_results(max_results);

    // the node budget: the search reads at most this many call sites, so a dense call graph cannot
    // make the query run forever
    int budget = node_budget(limit);

    Array<Definition> start = definitions_of(index, to);
    if (start.empty() && !to.empty()) {
        notes.push_back(note("`{}` was not found in the symbol table",
                                std::string(to.data(), to.size())));
    }

    struct Step {
        Array<Definition> chain;  // `to` .. the definition reached, in that order
        Set<String>       seen;   // the identities already on this chain
    };
    std::deque<Step> queue;
    for (Definition const& definition: start) {
        Step step;
        step.chain.push_back(definition);
        step.seen.insert(identity_of(definition));
        queue.push_back(step);
    }

    json::Array path_docs;
    int         total     = 0;
    bool        truncated = false;
    // the chains the search left: a chain that goes deeper than MAX_DEPTH edges is not answered
    // (`truncated`), a chain the node budget stopped is not answered either, and a chain that ends
    // nowhere is not a truncation -- the search read it to the end and found no way to `from`
    bool left = false;

    // the paths that were found: the search reads at most MAX_DEPTH edges, a chain that is longer
    // than that is not answered (it is truncated, see below)
    std::size_t const longest = size_t(MAX_DEPTH) + 1;

    while (!queue.empty()) {
        Step step = queue.front();
        queue.pop_front();

        // the chain was built backwards, from `to` to `from`: its head is the definition the
        // search reached, `step.chain[0]` is `to`
        Definition const& head = step.chain.back();
        Array<Definition> complete;

        if (head.name != from) {
            if (step.chain.size() >= longest) {
                // deeper than the search goes: the paths through it are not answered
                left = true;
                continue;
            }
            // the callers of `head`, one level up towards `from`: a caller with several call sites
            // of `head` is one step, the path is the same whatever site it goes through
            Set<String> callers_read;
            for (CallSite const& site: edges_of(index, head, true).sites) {
                Definition caller = holder_of(index, site);
                String     identity = identity_of(caller);
                if (step.seen.count(identity) > 0 || !callers_read.insert(identity).second) {
                    continue;
                }
                if (budget <= 0) {
                    left = true;
                    break;
                }
                budget -= 1;
                if (caller.name == from) {
                    // the path is complete: `from` .. `to`
                    complete.insert(complete.end(), step.chain.begin(), step.chain.end());
                    complete.push_back(caller);
                    break;
                }
                Step next;
                next.chain = step.chain;
                next.chain.push_back(caller);
                next.seen = step.seen;
                next.seen.insert(identity);
                queue.push_back(next);
            }
            if (complete.empty()) {
                // the search did not reach `from` through this chain
                continue;
            }
        } else {
            // the search started on `from` (`from == to`): the path is the definition alone
            complete = step.chain;
        }

        total += 1;
        if (int(path_docs.size()) < limit) {
            // the chain reads backwards, from `to` to `from`: the path is `from` .. `to`
            json::Array path;
            for (auto iter = complete.rbegin(); iter != complete.rend(); ++iter) {
                path.push_back(Document(std::string(iter->name.data(), iter->name.size())));
            }
            path_docs.push_back(Document(std::move(path)));
        } else {
            // the bound stopped a chain: the answer is truncated
            truncated = true;
        }
    }

    // the count is read before the array is moved into the answer: a moved-from `Array` has size 0
    int const returned = int(path_docs.size());

    json::Object members;
    members.emplace_back("from", Document(std::string(from.data(), from.size())));
    members.emplace_back("to", Document(std::string(to.data(), to.size())));
    members.emplace_back("paths", Document(std::move(path_docs)));
    return result(std::move(members), total, returned, limit, notes, truncated || left);
}

json::Value unused(SourceIndex const& index, String const& scope, int max_results) {
    Array<String> notes = index.unresolved_notes();
    int const     limit = clamp_results(max_results);

    ModuleSource* source = scope.empty() ? index.entry() : index.module_of_name(scope);
    if (source == nullptr) {
        notes.push_back(note("`{}` was not loaded", std::string(scope.data(), scope.size())));
    }

    Set<String> exported = exported_names(source);
    Set<String> decorated;
    referenced_by_decoration(source, decorated);
    // the names the analysis of the module could not resolve (`getattr(mod, "f")()` of `late`,
    // `obj.method()`) are notes of the answer: a call the index cannot resolve is never dropped
    // silently, and the query still answers
    add_unresolved_names(source, notes);

    // the uses of every definition of the module, by node: a definition with no use at all is
    // unused
    json::Array function_docs, class_docs, method_docs, import_docs, variable_docs;
    int         total = 0;
    int         shown = 0;
    bool        cut   = false;

    if (source != nullptr) {
        Array<Definition> own = definitions_in(index, scope);
        if (writes_what_the_index_cannot_see(source)) {
            // the module writes names or attributes the analysis cannot see: nothing of it is
            // reported as unused, and the answer says so
            notes.push_back(note(
                "{}: the module writes attributes the index cannot see, nothing of it is reported "
                "as unused",
                std::string(source->file.data(), source->file.size())));
        } else {
            for (Definition const& definition: own) {
                if (definition.node == nullptr) {
                    continue;
                }
                if (definition.builtin || definition.native) {
                    continue;
                }
                // the name of a definition is the last segment of its key: `Unused.dead` is the
                // method `dead` of the class `Unused`, and it is `dead` that is unused
                String const& name = definition.name;
                // the names of `__all__` are exported: a name of an imported module ("mod.f") is
                // matched against the bare name `__all__` holds ("f")
                if (exported.count(name) > 0 || exported.count(last_segment(name)) > 0) {
                    continue;
                }
                // a dunder method (`__init__`, `__repr__`, ...): a name between two `__`. The name
                // of a method is its qualified name ("C.__init__"), so the last segment is the one
                // that says whether it is a dunder
                if (definition.kind == TargetKind::Method && is_dunder(last_segment(name))) {
                    continue;
                }
                // a decorator or a base class refers to the name: it is used, whatever the walk
                // made of it (a base of a class is read in the scope around it)
                if (decorated.count(name) > 0 || decorated.count(last_segment(name)) > 0) {
                    continue;
                }
                if (!uses_of_target(index, definition).empty()) {
                    continue;
                }

                // the class a method is in: the body of a method reads the class it is in, so the
                // class is read and not reported as unused (`collect()` reads the class of every
                // method of the module, matched by node here)
                if (definition.kind == TargetKind::Class && held_by_a_method(index, definition)) {
                    continue;
                }

                total += 1;
                json::Array* bucket = &variable_docs;
                if (definition.kind == TargetKind::Function) {
                    bucket = &function_docs;
                } else if (definition.kind == TargetKind::Class) {
                    bucket = &class_docs;
                } else if (definition.kind == TargetKind::Method) {
                    bucket = &method_docs;
                } else if (definition.kind == TargetKind::Import) {
                    bucket = &import_docs;
                }
                // the bound: the answer holds at most `max_results` of them, `total` counts every
                // unused definition of the module and `truncated` says the answer stopped before
                // it had read them all
                if (int(shown) >= limit) {
                    // the bound is reached: the answer is truncated
                    cut = true;
                    continue;
                }
                shown += 1;
                json::Object members;
                members.emplace_back("name", Document(std::string(last_segment(name).c_str())));
                members.emplace_back("definition", definition_json(definition));
                bucket->push_back(Document(std::move(members)));
            }
        }
    }

    json::Object members;
    members.emplace_back("scope", Document(std::string(scope.data(), scope.size())));
    members.emplace_back("functions", Document(std::move(function_docs)));
    members.emplace_back("classes", Document(std::move(class_docs)));
    members.emplace_back("methods", Document(std::move(method_docs)));
    members.emplace_back("imports", Document(std::move(import_docs)));
    members.emplace_back("variables", Document(std::move(variable_docs)));
    // `total` counts every unused definition of the module, `shown` the ones the answer holds
    return result(std::move(members), total, shown, limit, notes, cut);
}

}  // namespace tooling
}  // namespace lython