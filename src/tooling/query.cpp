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
    // `truncated`: the answer holds fewer entries than there are, or the query stopped before it
    // had read all of them (a node budget, a depth limit)
    members.emplace_back("truncated", json::Value(returned < total || cut));
    members.emplace_back("total", json::Value(total));
    members.emplace_back("max_results", json::Value(max_results));

    json::Array unresolved;
    for (String const& note: notes) {
        unresolved.push_back(Document(std::string(note.data(), note.size())));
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

json::Array range_array(Location const& range) {
    json::Array out;
    out.push_back(Document(range.lineno));
    out.push_back(Document(range.col_offset));
    out.push_back(Document(range.end_lineno));
    out.push_back(Document(range.end_col_offset));
    return out;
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
    String name = site.callee.name.empty() ? "<anonymous>" : site.callee.name;
    return note("{}:{}: `{}` was not resolved",
                std::string(site.site.file.data(), site.site.file.size()), site.site.range.lineno,
                name.c_str());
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
        if (definition.node != nullptr && !seen.insert(definition.node).second) {
            return;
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

// the edges of the call graph whose callee is the definition `target`, in the order they were
// found
Array<CallSite> call_sites_of(SourceIndex const& index, Definition const& target) {
    Array<CallSite> found;
    if (target.node == nullptr) {
        return found;
    }
    for (CallSite const& site: index.calls()) {
        if (site.callee.node == target.node) {
            found.push_back(site);
        }
    }
    return found;
}

// one caller / callee of a traversal: the definition, how far it is and the sites it is reached by
struct Neighbour {
    Definition          definition;
    int                 depth = 0;
    bool                cycle = false;
    Array<CallSite>     sites;
    Array<CallSite>     unresolved;
};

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

// the identity of a definition the traversal groups and follows on: the node of the definition
// when it has one, its qualified name otherwise (a nested function, the top level of a module)
String identity_of(Definition const& definition) {
    if (definition.node != nullptr) {
        return String(fmt::format("#{}", reinterpret_cast<std::uintptr_t>(definition.node)).c_str());
    }
    return definition.name;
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

// the edges of the call graph that touch `target`: read backwards they are the calls of `target`
// (its callers), read forwards the calls `target` makes (its callees). The calls the index could
// not resolve are collected in `unresolved`, never dropped
struct Edges {
    Array<CallSite> sites;
    Array<CallSite> unresolved;
};

// the definition a call site reads an edge from: the enclosing scope of the site when the edges
// are read backwards (the callers), the callee it resolves to when they are read forwards (the
// callees). `g()` of `h` is the edge `h -> g`, `g()` of `g` is the edge `g -> g`: a cycle,
// reported and not followed
Definition neighbour_of(SourceIndex const& index, CallSite const& site, bool reverse) {
    return reverse ? holder_of(index, site) : site.callee;
}

// the edges of the call graph that touch `target`, read backwards (the callers of `target`): the
// calls whose callee is that definition. The scope that holds the call is the caller, the top
// level of a module is "<module>"
Edges callers_of(SourceIndex const& index, Definition const& target) {
    Edges edges;
    if (target.node == nullptr) {
        return edges;
    }
    for (CallSite const& site: index.calls()) {
        if (site.callee.node == target.node) {
            edges.sites.push_back(site);
        }
    }
    return edges;
}

// the edges of the call graph that touch `target`, read forwards (the calls `target` makes): the
// calls of its own body, the ones it resolves to and the ones it does not. A call the index
// resolved to another definition is an edge to that definition and not an edge of `target`; a
// call it could not resolve (`obj.method()`, `getattr(m, "f")()`, a call of a parameter) is a
// note of the answer, never an edge and never dropped silently.
//
// A call of the body of `target` the walk read from another scope -- the call of a nested
// definition, `g()` of `km`'s `inner` -- is a call of that definition and not of `target`: the
// walk records the scope of every body it walks, so the enclosing of a call is the definition
// that holds it
Edges callees_of(SourceIndex const& index, Definition const& target) {
    Edges edges;
    if (target.node == nullptr) {
        return edges;
    }
    for (CallSite const& site: index.calls()) {
        if (site.site.enclosing != target.name) {
            continue;
        }
        if (site.callee.node == nullptr) {
            edges.unresolved.push_back(site);
        } else if (site.callee.node != target.node) {
            edges.sites.push_back(site);
        }
    }
    return edges;
}

Edges edges_of(SourceIndex const& index, Definition const& target, bool reverse) {
    return reverse ? callers_of(index, target) : callees_of(index, target);
}

// the neighbours of `target` at `depth`, breadth first. `reverse`: the callers, `forward`: the
// callees. `path` is the set of the definitions the sites of the current path were read from: an
// edge that comes back to one of them is a cycle -- it is reported ("cycle") and not followed, so
// `f -> g -> f` stops. A function that calls itself is a caller of itself: its edge is kept and
// marked
Array<Neighbour> traverse(SourceIndex const& index, Definition const& target, int depth,
                          bool reverse) {
    Array<Neighbour> out;
    Dict<String, std::size_t> grouped;  // the key of the group -> its index in `out`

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

        for (CallSite const& site: edges.sites) {
            Definition neighbour = neighbour_of(index, site, reverse);
            // the group is the definition the site reads the edge from: the caller backwards
            // (`C.m`, "<module>"), the callee forwards. Two calls of `g` are one callee, not two
            String key = reverse ? identity_of_site(index, site) : identity_of_callee(site);
            if (key.empty()) {
                key = neighbour.name;
            }
            std::size_t at = group(key, neighbour, step.level + 1);
            out[at].sites.push_back(site);
            // the site is read from a definition already on the path: this edge closes a cycle,
            // it is reported and not followed. Backwards the definition on the path is the caller
            // of the site, forwards it is the callee
            String on_path = reverse ? identity_of_site(index, site) : identity_of_callee(site);
            out[at].cycle = out[at].cycle || step.path.count(on_path.c_str()) > 0;
        }
        for (CallSite const& site: edges.unresolved) {
            out.push_back(Neighbour());
            out.back().definition = holder_of(index, site);
            out.back().depth      = step.level + 1;
            out.back().unresolved.push_back(site);
        }

        // the ones to follow: not the ones the sites of this step are read from, that is the
        // cycle reported above
        Set<String> blocked;
        for (CallSite const& site: edges.sites) {
            String on_path = reverse ? identity_of_site(index, site) : identity_of_callee(site);
            if (step.path.count(on_path.c_str()) > 0) {
                blocked.insert(identity_of_callee(site));
            }
        }
        for (CallSite const& site: edges.sites) {
            Definition neighbour = neighbour_of(index, site, reverse);
            String     identity  = reverse ? identity_of_site(index, site)
                                           : identity_of_callee(site);
            if (blocked.count(identity) > 0) {
                continue;
            }
            Set<String> deeper = step.path;
            deeper.insert(identity.c_str());
            queue.push_back({neighbour, step.level + 1, deeper});
        }
    }
    return out;
}

// the names `__all__` of the module exports: read out of the `Assign` to the Name `__all__` of
// the module (sema does not read it, src/sema/sema_import.cpp)
Set<String> exported_names(ModuleSource const* source) {
    Set<String> names;
    if (source == nullptr || source->mod == nullptr) {
        return names;
    }

    struct FindAll: comptime::Walk {
        Array<ExprNode*> values;
        void stmt(StmtNode* stmt) override {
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
    // the names of `__all__`: a list or a tuple of strings, a string, or a name that holds one of
    // them (`__all__ = [x]`, `__all__ = x + ["y"]`)
    std::function<void(ExprNode*)> read = [&](ExprNode* node) {
        if (node == nullptr) {
            return;
        }
        if (Constant* constant = cast<Constant>(node)) {
            String text = str(constant->value);
            names.insert(String(text.data(), text.size()));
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
            // the value a name holds in the module: the `Assign` that binds it
            for (StmtNode* stmt: source->mod->body) {
                if (Assign* assign = cast<Assign>(stmt)) {
                    for (ExprNode* target: assign->targets) {
                        if (Name* bound = cast<Name>(target)) {
                            if (str(bound->id) == str(name->id)) {
                                read(assign->value);
                            }
                        }
                    }
                }
            }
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

// the last segment of a qualified name ("C.__init__" -> "__init__", "f" -> "f")
String last_segment(String const& name) {
    std::size_t dot = name.rfind('.');
    return dot == String::npos ? name : name.substr(dot + 1);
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

// the module writes attributes the index cannot see (sema: dynamic_names / dynamic_attributes):
// nothing of it can be reported as unused
bool writes_what_the_index_cannot_see(ModuleSource const* source) {
    return source != nullptr && (source->dynamic_names || source->dynamic_attributes);
}

// the definitions of the module `scope`, in the order they were found
Array<Definition> definitions_in(SourceIndex const& index, String const& scope) {
    Array<Definition> found;
    for (auto const& entry: index.symbols()) {
        Definition const& definition = entry.second;
        if (definition.module != scope) {
            continue;
        }
        // the key of the table is "module.name": the name of a definition of the entry module is
        // its bare name, the one of an imported module is "mod.name"
        if (!scope.empty() && definition.name.compare(0, scope.size() + 1, scope + ".") != 0) {
            continue;
        }
        found.push_back(definition);
    }
    return found;
}

}  // namespace

json::Value find_definition(SourceIndex const& index, String const& symbol, int line, int col,
                            int max_results) {
    Array<String> notes = index.unresolved_notes();
    json::Array  definitions;

    if (line > 0) {
        // by position: the Name / Attribute whose range holds the position, then the definition
        // it resolves to. The line is 1 based (the line of the AST), the column is the 0 based
        // column of the AST: the ranges of the nodes are the ranges of the source
        int const column = col;
        for (Use const& use: index.uses()) {
            // the range of a name holds the position when the column is the one the name starts
            // at, or when the range holds it (a position inside a name, an attribute)
            if (use.range.lineno != line) {
                continue;
            }
            bool const holds = column >= use.range.col_offset &&
                               (use.range.end_col_offset < 0 || column <= use.range.end_col_offset);
            bool const starts = column == use.range.col_offset;
            if (!holds && !starts) {
                continue;
            }
            json::Object members;
            members.emplace_back("use", use_json(use));
            members.emplace_back("definition", definition_json(use.target));
            definitions.push_back(Document(std::move(members)));
            break;
        }
        if (definitions.empty()) {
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

    json::Object members;
    members.emplace_back("symbol", Document(std::string(symbol.data(), symbol.size())));
    members.emplace_back("definitions", Document(std::move(definitions)));
    return result(std::move(members), total, int(definitions.size()), limit, notes);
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

    int total = int(kept.size());
    int limit = clamp_results(max_results);
    json::Array use_docs;
    for (std::size_t i = 0; i < kept.size() && int(use_docs.size()) < limit; i++) {
        use_docs.push_back(use_json(kept[i]));
    }

    json::Object members;
    members.emplace_back("symbol", Document(std::string(symbol.data(), symbol.size())));
    members.emplace_back("kind", Document(std::string(kind.data(), kind.size())));
    members.emplace_back("definitions", Document(std::move(definition_docs)));
    members.emplace_back("uses", Document(std::move(use_docs)));
    return result(std::move(members), total, int(use_docs.size()), limit, notes);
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

    json::Array caller_docs;
    json::Array edge_docs;
    int         total = 0;
    int         shown = 0;
    bool        cut   = false;
    Set<Node const*> seen_edges;

    for (Definition const& target: found) {
        for (Neighbour const& neighbour: traverse(index, target, level, true)) {
            for (CallSite const& site: neighbour.sites) {
                // the same call site is in one group only: `total` counts the edges, not the
                // groups they are listed in
                if (!seen_edges.insert(site.site.node).second) {
                    continue;
                }
                total += 1;
                if (int(edge_docs.size()) >= limit) {
                    // the edges are bounded: the answer is truncated
                    cut = true;
                }
                json::Object members;
                members.emplace_back("from",
                                     Document(std::string(site.site.enclosing.data(),
                                                          site.site.enclosing.size())));
                members.emplace_back("to",
                                     Document(std::string(function.data(), function.size())));
                members.emplace_back("depth", json::Value(neighbour.depth));
                members.emplace_back("cycle", json::Value(neighbour.cycle));
                edge_docs.push_back(Document(std::move(members)));
            }
            for (CallSite const& site: neighbour.unresolved) {
                notes.push_back(unresolved_note(site));
            }
            if (int(caller_docs.size()) >= limit) {
                continue;
            }
            shown += 1;
            json::Object members;
            members.emplace_back("name",
                                 Document(std::string(neighbour.definition.name.data(),
                                                      neighbour.definition.name.size())));
            members.emplace_back("file",
                                 Document(std::string(neighbour.definition.file.data(),
                                                      neighbour.definition.file.size())));
            members.emplace_back("module",
                                 Document(std::string(neighbour.definition.module.data(),
                                                      neighbour.definition.module.size())));
            members.emplace_back("depth", json::Value(neighbour.depth));
            members.emplace_back("cycle", json::Value(neighbour.cycle));
            json::Array sites;
            for (CallSite const& site: neighbour.sites) {
                if (int(sites.size()) < limit) {
                    sites.push_back(site_json(site));
                }
            }
            members.emplace_back("sites", Document(std::move(sites)));
            cut = cut || int(sites.size()) < int(neighbour.sites.size());
            caller_docs.push_back(Document(std::move(members)));
        }
    }

    json::Object members;
    members.emplace_back("function", Document(std::string(function.data(), function.size())));
    members.emplace_back("depth", json::Value(level));
    members.emplace_back("callers", Document(std::move(caller_docs)));
    members.emplace_back("edges", Document(std::move(edge_docs)));
    return result(std::move(members), total, shown, limit, notes, cut);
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

    json::Array callee_docs;
    json::Array edge_docs;
    int         total = 0;
    int         shown = 0;
    bool        cut   = false;
    Set<Node const*> seen_edges;

    for (Definition const& target: found) {
        for (Neighbour const& neighbour: traverse(index, target, level, false)) {
            // the calls the index could not resolve are notes, they are never dropped silently:
            // `obj.method()`, `getattr(m, "f")()`, a nested def
            for (CallSite const& site: neighbour.unresolved) {
                notes.push_back(unresolved_note(site));
            }
            for (CallSite const& site: neighbour.sites) {
                if (!seen_edges.insert(site.site.node).second) {
                    continue;
                }
                total += 1;
                if (int(edge_docs.size()) >= limit) {
                    // the edges are bounded: the answer is truncated
                    cut = true;
                }
                json::Object members;
                members.emplace_back("from",
                                     Document(std::string(function.data(), function.size())));
                members.emplace_back("to",
                                     Document(std::string(neighbour.definition.name.data(),
                                                          neighbour.definition.name.size())));
                members.emplace_back("depth", json::Value(neighbour.depth));
                members.emplace_back("cycle", json::Value(neighbour.cycle));
                edge_docs.push_back(Document(std::move(members)));
            }
            if (int(callee_docs.size()) >= limit) {
                continue;
            }
            shown += 1;
            String qualified = qualified_name_of(index, neighbour.definition);
            json::Object members;
            members.emplace_back("name",
                                 Document(std::string(neighbour.definition.name.data(),
                                                      neighbour.definition.name.size())));
            members.emplace_back("qualified_name",
                                 Document(std::string(qualified.data(), qualified.size())));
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
            json::Array sites;
            for (CallSite const& site: neighbour.sites) {
                if (int(sites.size()) < limit) {
                    sites.push_back(site_json(site));
                }
            }
            members.emplace_back("sites", Document(std::move(sites)));
            cut = cut || int(sites.size()) < int(neighbour.sites.size());
            callee_docs.push_back(Document(std::move(members)));
        }
    }

    json::Object members;
    members.emplace_back("function", Document(std::string(function.data(), function.size())));
    members.emplace_back("depth", json::Value(level));
    members.emplace_back("callees", Document(std::move(callee_docs)));
    members.emplace_back("edges", Document(std::move(edge_docs)));
    return result(std::move(members), total, shown, limit, notes, cut);
}

json::Value call_paths(SourceIndex const& index, String const& from, String const& to,
                       int max_results) {
    Array<String> notes = index.unresolved_notes();
    int const     limit = clamp_results(max_results);

    // the node budget: the search reads at most this many call sites, so a dense call graph cannot
    // make the query run forever
    int budget = limit * 8;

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
    int         visited   = 0;

    while (!queue.empty()) {
        Step step = queue.front();
        queue.pop_front();

        Definition const& head   = step.chain.back();
        bool              done   = head.name == from;
        Definition        complete;

        if (!done) {
            if (step.chain.size() > size_t(MAX_DEPTH)) {
                // deeper than the search goes: the paths through it are not answered
                truncated = true;
                continue;
            }
            // the callers of `head`, one level up towards `from`
            for (CallSite const& site: edges_of(index, head, true).sites) {
                if (visited >= budget) {
                    truncated = true;
                    break;
                }
                visited += 1;
                Definition caller = holder_of(index, site);
                String     identity = identity_of(caller);
                if (step.seen.count(identity) > 0) {
                    continue;
                }
                if (caller.name == from) {
                    // the path is complete: `from` .. `to`
                    done      = true;
                    complete  = caller;
                    continue;
                }
                Step next;
                next.chain.push_back(caller);
                next.seen = step.seen;
                next.seen.insert(identity);
                queue.push_back(next);
            }
        }

        if (!done) {
            continue;
        }
        total += 1;
        if (int(path_docs.size()) < limit) {
            // the chain was built backwards, from `to` to `from`, and the entry point is the
            // definition the search stopped on: the path is `from` .. `to`
            json::Array path;
            path.push_back(Document(std::string(complete.name.data(), complete.name.size())));
            for (auto iter = step.chain.rbegin(); iter != step.chain.rend(); ++iter) {
                path.push_back(Document(std::string(iter->name.data(), iter->name.size())));
            }
            path_docs.push_back(Document(std::move(path)));
        } else {
            truncated = true;
        }
    }

    json::Object members;
    members.emplace_back("from", Document(std::string(from.data(), from.size())));
    members.emplace_back("to", Document(std::string(to.data(), to.size())));
    members.emplace_back("paths", Document(std::move(path_docs)));
    return result(std::move(members), total, int(path_docs.size()), limit, notes, truncated);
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

    // the uses of every definition of the module, by node: a definition with no use at all is
    // unused
    json::Array function_docs, class_docs, method_docs, import_docs, variable_docs;
    int         total = 0;

    if (source != nullptr && !writes_what_the_index_cannot_see(source)) {
        for (Definition const& definition: definitions_in(index, scope)) {
            if (definition.node == nullptr) {
                continue;
            }
            if (definition.builtin || definition.native) {
                continue;
            }
            if (exported.count(definition.name) > 0) {
                continue;
            }
            // a dunder method (`__init__`, `__repr__`, ...): a name between two `__`. The name of
            // a method is its qualified name ("C.__init__"), so the last segment is the one that
            // says whether it is a dunder
            if (definition.kind == TargetKind::Method &&
                is_dunder(last_segment(definition.name))) {
                continue;
            }
            // a decorator or a base class refers to the name: it is used, whatever the walk made
            // of it (a base of a class is read in the scope around it)
            if (decorated.count(definition.name) > 0 ||
                decorated.count(last_segment(definition.name)) > 0) {
                continue;
            }
            if (!uses_of_target(index, definition).empty()) {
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
            if (int(bucket->size()) < limit) {
                bucket->push_back(definition_json(definition));
            }
        }
    } else if (source != nullptr) {
        notes.push_back(note("{}: the module writes attributes the index cannot see, nothing "
                                    "of it is reported as unused",
                                    std::string(source->file.data(), source->file.size())));
    }

    json::Object members;
    members.emplace_back("scope", Document(std::string(scope.data(), scope.size())));
    members.emplace_back("functions", Document(std::move(function_docs)));
    members.emplace_back("classes", Document(std::move(class_docs)));
    members.emplace_back("methods", Document(std::move(method_docs)));
    members.emplace_back("imports", Document(std::move(import_docs)));
    members.emplace_back("variables", Document(std::move(variable_docs)));
    return result(std::move(members), total, total, limit, notes);
}

}  // namespace tooling
}  // namespace lython