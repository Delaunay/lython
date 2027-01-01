// The tools of `lython mcp`: what an agent asks about the code of `--root`, answered as a JSON
// document.

#include "mcp/tools.h"

#include "mcp/workspace.h"

#include "ast/nodes.h"
#include "ast/ops.h"
#include "ast_json.h"
#include "diagnostics_json.h"
#include "jsonrpc/jsonrpc.h"
#include "lexer/buffer.h"
#include "sema/sema.h"
#include "tooling/query.h"
#include "utilities/magic.h"
#include "utilities/recursion.h"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <utility>

namespace lython {
namespace mcp {

namespace {

// what a tool throws to answer an isError result: a parameter of the wrong type, a path the
// workspace refuses, a file it cannot read
struct ToolError: public std::runtime_error {
    using std::runtime_error::runtime_error;
};

// the tools of the server: one entry of `tools/list`
json::Value tool_description(char const* name,
                             char const* description,
                             json::Object properties,
                             json::Array required) {
    json::Object schema;
    schema.emplace_back("type", json::Value("object"));
    schema.emplace_back("properties", json::Value(std::move(properties)));
    schema.emplace_back("required", json::Value(std::move(required)));

    json::Object out;
    out.emplace_back("name", json::Value(name));
    out.emplace_back("description", json::Value(description));
    out.emplace_back("inputSchema", json::Value(std::move(schema)));
    return json::Value(std::move(out));
}

// a JSON schema property: an MCP client validates `inputSchema`, every property carries its type
// and says what it is for
json::Value property(char const* type, char const* description) {
    json::Object members;
    members.emplace_back("type", json::Value(type));
    members.emplace_back("description", json::Value(description));
    return json::Value(std::move(members));
}

// the string of a parameter: false when it is absent (an absent parameter is not an error, the
// tool decides what it means), ToolError when it is of another type
bool get_string(json::Value const& params, char const* key, std::string& out) {
    json::Value const* value = params.find(key);
    if (value == nullptr || value->is_null()) {
        return false;
    }
    if (!value->is_string()) {
        throw ToolError(std::string("parameter '") + key + "' must be a string");
    }
    out = value->as_string();
    return true;
}

// the string of a required parameter: ToolError when it is absent or of another type
std::string require_string(json::Value const& params, char const* key) {
    std::string out;
    if (!get_string(params, key, out)) {
        throw ToolError(std::string("parameter '") + key + "' is required");
    }
    return out;
}

// the integer of a parameter: `default` when it is absent, ToolError when it is of another type or
// out of [low, high]
int get_int(json::Value const& params, char const* key, int default_value, int low, int high) {
    json::Value const* value = params.find(key);
    if (value == nullptr || value->is_null()) {
        return default_value;
    }
    if (!value->is_int()) {
        throw ToolError(std::string("parameter '") + key + "' must be an integer");
    }
    int number = int(value->as_int());
    if (number < low || number > high) {
        throw ToolError(std::string("parameter '") + key + "' must be between " +
                        std::to_string(low) + " and " + std::to_string(high));
    }
    return number;
}



// the answer of a call that failed: the message as the text of the result, isError
ToolResult error_result(std::string const& message) {
    ToolResult result;
    result.is_error = true;
    result.summary  = message;
    json::Object members;
    members.emplace_back("message", json::Value(message));
    result.structured = json::Value(std::move(members));
    return result;
}

// the summary of a list of records: "3 error(s), 0 warning(s)". The errors are counted through
// count_blocking / is_blocking (src/diagnostics.h), the warnings are the records that are not
// blocking and are warnings
std::string summary_of(Array<Diagnostic> const& diagnostics) {
    std::size_t errors   = count_blocking(diagnostics);
    std::size_t warnings = 0;
    for (Diagnostic const& diagnostic: diagnostics) {
        if (!is_blocking(diagnostic.severity) && diagnostic.severity == Severity::Warning) {
            warnings += 1;
        }
    }

    char text[128];
    std::snprintf(text, sizeof(text), "%zu error(s), %zu warning(s)", errors, warnings);
    return std::string(text);
}

// the nodes of a document of `ast_json`: the size of the AST a tool is given. The document is
// read, not the tree it was written from: the GC tree of a module holds the nodes the passes made
// (the type expressions of sema, the temporaries of the lowering) as well as the ones the export
// writes, so counting the children of a node counts more than the document does. The document is a
// tree (the export never writes a node twice), so the walk visits every node once
std::size_t count_nodes(json::Value const& document) {
    if (!document.is_object()) {
        return 0;
    }
    std::size_t count = 1;
    json::Value const* fields = document.find("fields");
    if (fields == nullptr || !fields->is_object()) {
        return count;
    }
    // a field holds one node, an array of them, or a value that is not a node (a name, a number):
    // only the objects that hold a `kind` are nodes
    std::function<void(json::Value const&)> walk = [&](json::Value const& value) {
        if (value.is_object()) {
            if (value.find("kind") != nullptr) {
                count += 1;
                json::Value const* sub = value.find("fields");
                if (sub != nullptr && sub->is_object()) {
                    for (auto const& member: sub->as_object()) {
                        walk(member.second);
                    }
                }
                return;
            }
            // not a node: an object of plain values (a range, a position)
            return;
        }
        if (value.is_array()) {
            for (json::Value const& item: value.as_array()) {
                walk(item);
            }
        }
    };
    for (auto const& member: fields->as_object()) {
        walk(member.second);
    }
    return count;
}

// the records of one file of the workspace, with the summary of them
ToolResult one_file(Workspace& workspace, std::string const& path) {
    FileAnalysis const& analysis = workspace.file(path);
    if (!analysis.ok()) {
        throw ToolError(analysis.error);
    }

    std::string const summary = summary_of(analysis.diagnostics);
    json::Object members;
    members.emplace_back("diagnostics", json::Value(diagnostics_array(analysis.diagnostics)));
    members.emplace_back("file", json::Value(analysis.path));
    members.emplace_back("parsed", json::Value(analysis.parsed));
    members.emplace_back("summary", json::Value(summary));
    return ToolResult{json::Value(std::move(members)), summary, false};
}

// every `.py` / `.ly` file of the workspace: the records merged and sorted by (file, line)
ToolResult every_file(Workspace& workspace) {
    Array<Diagnostic>        merged;
    json::Array              skipped;
    std::vector<std::string> files = workspace.python_files();
    for (std::string const& path: files) {
        FileAnalysis const& analysis = workspace.file(path);
        if (!analysis.ok()) {
            // a file the workspace refuses (a symbolic link out of the root, a file it cannot
            // read) is not analysed: it is reported as skipped, so that the answer never claims
            // "0 error(s)" for a file that was never read
            json::Object member;
            member.emplace_back("file", json::Value(analysis.path));
            member.emplace_back("error", json::Value(analysis.error));
            skipped.push_back(json::Value(std::move(member)));
            continue;
        }
        for (Diagnostic const& diagnostic: analysis.diagnostics) {
            merged.push_back(diagnostic);
        }
    }
    std::stable_sort(merged.begin(), merged.end(), [](Diagnostic const& left, Diagnostic const& right) {
        if (left.file != right.file) {
            return left.file < right.file;
        }
        return left.range.lineno < right.range.lineno;
    });

    std::string const summary = summary_of(merged);
    // the summary counts the files that could not be read: a workspace whose analysis was
    // incomplete is not "0 error(s)". Counted before `skipped` is moved into the document
    std::string const text = summary + (skipped.empty() ? std::string()
                                                        : ", " + std::to_string(skipped.size()) +
                                                              " file(s) skipped");
    json::Object members;
    members.emplace_back("diagnostics", json::Value(diagnostics_array(merged)));
    members.emplace_back("files", json::Value(int64_t(files.size())));
    members.emplace_back("skipped", json::Value(std::move(skipped)));
    members.emplace_back("summary", json::Value(text));
    return ToolResult{json::Value(std::move(members)), text, false};
}

// ---------------------------------------------------------------------------------------------
// The names of the symbols

// the text of a name (an `Identifier` is a `StringRef`, a view into the string database)
std::string name_text(StringRef const& name) {
    StringView view = name;
    return std::string(view.data(), view.size());
}

// the name of a file as a module name: the extension dropped, `__init__` dropped, the directories
// of the path turned into `pkg.`. `pkg/mod.py` gives `pkg.mod`, `mod.py` gives `mod`,
// `pkg/__init__.py` gives `pkg`
//
// The whole relative path is read, the directories of it are not left out: `pkg/mod.py` is the
// module `mod` of the package `pkg`, and the qualified names `outline` reports are the ones a
// client asks `show` for, so the index keys them the same way (`pkg.mod.C.m`)
std::string module_name_of(std::string const& path) {
    std::size_t slash = path.find_last_of('/');
    std::string stem  = path.substr(slash == std::string::npos ? 0 : slash + 1);

    std::size_t dot = stem.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        stem = stem.substr(0, dot);
    }
    if (stem == "__init__") {
        // the package itself: the name of the directory holding it
        stem.clear();
        if (slash != std::string::npos) {
            std::size_t parent = path.find_last_of('/', slash - 1);
            if (parent != std::string::npos) {
                stem = path.substr(0, parent);
            } else {
                stem = path;
            }
        }
    }
    // the directories of the path, as `pkg.`, then the stem of the file itself
    std::string out;
    if (slash != std::string::npos) {
        out = std::string(path.data(), slash);
        for (char& c: out) {
            if (c == '/') {
                c = '.';
            }
        }
        out += '.';
    }
    out += stem;
    return out;
}

// the name of a file as the index of src/tooling names it: the stem of the file, the extension
// dropped (`pkg/mod.py` gives `mod`, `pkg/__init__.py` gives `pkg`). It is the name python's own
// imports give, so the symbol table of the index keys the definitions of that file on it
std::string index_module_name(std::string const& path) {
    std::size_t slash = path.find_last_of('/');
    std::string stem  = path.substr(slash == std::string::npos ? 0 : slash + 1);
    std::size_t dot   = stem.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        stem = stem.substr(0, dot);
    }
    return stem;
}

// the qualified name the index holds for the file it loaded under the name `name`: the entry module
// is the file itself, an imported one is the name of its module. The qualified names of the index
// are the ones `outline` reports, so the two agree (`pkg.mod.C.m`)
std::string index_qualified_name(std::string const& path, std::string const& name) {
    return name.empty() ? module_name_of(path) : name;
}

// whether the index of the call was made out of a file that did not parse: the entry module of the
// index is the one the tool read, and its analysis left a record. A file that parsed with syntax
// errors is indexed too (its statements still bind their names), and the answer says so
bool partial(tooling::SourceIndex const& index) {
    tooling::ModuleSource const* entry = index.entry();
    return entry != nullptr && entry->error;
}

// the text of a node, `...` when it is nested too deeply to be printed (print() throws
// RecursionDepthError, the same guard operator<< has, src/ast/ops/print.cpp): the signature and the
// type of a symbol are a summary, never a reason to fail
std::string text_of(Node const* node) {
    if (node == nullptr) {
        return std::string();
    }
    StringStream out;
    try {
        print(*node, out);
    } catch (RecursionDepthError const&) {
        return "...";
    }
    String text = out.str();
    return std::string(text.c_str(), text.size());
}

// the text of an expression, empty when there is none
std::string expr_text(ExprNode const* node) {
    return node == nullptr ? std::string() : text_of(node);
}

// the number of UTF-8 code points of a text: the continuation bytes of a multi byte sequence are
// not code points of their own, so they are not counted
std::size_t code_point_length(std::string const& text) {
    std::size_t count = 0;
    for (unsigned char byte: text) {
        if ((byte & 0xC0) != 0x80) {
            count += 1;
        }
    }
    return count;
}

// the text of one line of a query answer: the `line` of a use and the `arguments` of a call site
// are the source of the file, and one pathological line must not blow the reply.
//
// The bound counts **code points**, not bytes, and the cut lands on a code point boundary: a byte
// count would cut a line of non-ASCII text inside a UTF-8 sequence, and half of a character is not
// a string a JSON client can read. The answer is then the `limit` code points of the text and `...`
std::string bounded_text(std::string const& text, std::size_t limit = 200) {
    if (code_point_length(text) <= limit) {
        return text;
    }
    // the byte index just past the `limit`-th code point: the bytes before it are whole code
    // points, so the cut lands on a code point boundary and no UTF-8 sequence is left half read.
    // The index is walked over the bytes, counting the ones that start a sequence (the continuation
    // ones, (byte & 0xC0) == 0x80, are not code points); a counted code point is walked over whole,
    // continuation bytes and all, so the sequence the count stopped on is never left half read
    std::size_t cut  = 0;
    std::size_t seen = 0;
    while (cut < text.size() && seen < limit) {
        if ((static_cast<unsigned char>(text[cut]) & 0xC0) != 0x80) {
            seen += 1;
        }
        cut += 1;
        while (cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) {
            cut += 1;
        }
    }
    return text.substr(0, cut) + "...";
}

// the document of a query answer, with its `line` / `arguments` bounded: the queries write the
// source line a use is on and the arguments of a call as written, and a tool answers a document a
// client reads, never a file.
//
// The whole document is walked -- an array of uses, the sites of a caller, the target of a use --
// so a bound is never left out by the shape of the answer
json::Value bounded_document(json::Value const& document);

json::Value bounded_document(json::Value const& document) {
    if (document.is_array()) {
        json::Array entries;
        for (json::Value const& entry: document.as_array()) {
            entries.push_back(bounded_document(entry));
        }
        return json::Value(std::move(entries));
    }
    if (!document.is_object()) {
        return document;
    }

    json::Object members;
    for (auto const& item: document.as_object()) {
        std::string const& key = item.first;
        if (key == "line" || key == "arguments") {
            if (item.second.is_string()) {
                members.emplace_back(key, json::Value(bounded_text(item.second.as_string())));
                continue;
            }
        }
        members.emplace_back(key, bounded_document(item.second));
    }
    return json::Value(std::move(members));
}

// the summary of a query answer: the counts of the document itself. `truncated` is read out of the
// bounded document, before it is moved into the result
std::string document_summary(json::Value const& document) {
    if (!document.is_object()) {
        return std::string();
    }
    json::Value const* cut = document.find("truncated");
    bool const         stopped = cut != nullptr && cut->is_bool() && cut->as_bool();

    // the entries of the answer, however the query shapes them: `definitions`, `uses`, `callers`,
    // `callees`, `paths`, `functions`, `classes`, `methods`, `imports`, `variables`
    std::size_t shown = 0;
    for (auto const& item: document.as_object()) {
        if (item.second.is_array()) {
            shown += item.second.as_array().size();
        }
    }

    char text[128];
    std::snprintf(text, sizeof(text), "%zu entr%s%s", shown, shown == 1 ? "y" : "ies",
                  stopped ? " (truncated)" : "");
    return std::string(text);
}

// the `error: true` flag of a document read out of a file that parsed with errors. The flag is
// carried whatever shape the document has: a query answers an object, but a document that is an
// array (the documents of one file) or a scalar is not one, and a flag that could not be carried
// would be dropped silently -- the answer would say the file parsed
json::Value with_flag(json::Value document) {
    if (document.is_object()) {
        json::Object members;
        for (auto const& item: document.as_object()) {
            members.emplace_back(item.first, item.second);
        }
        members.emplace_back("error", json::Value(true));
        return json::Value(std::move(members));
    }
    json::Object members;
    members.emplace_back("error", json::Value(true));
    json::Array  wrapped;
    wrapped.push_back(std::move(document));
    members.emplace_back("documents", json::Value(std::move(wrapped)));
    return json::Value(std::move(members));
}

// the answer of one usage tracing tool: the document of the query, verbatim, with its `line` and
// its `arguments` bounded, and the `error` of the file it was read from (a file that parsed with
// syntax errors is indexed too, and the answer says so)
ToolResult query_result(json::Value const& document, bool error = false) {
    json::Value bounded = bounded_document(document);
    if (error) {
        bounded = with_flag(std::move(bounded));
    }
    return ToolResult{bounded, document_summary(bounded), false};
}


// the name a target binds: a `Name` is the name. An `Attribute` (`a.b`), a subscript (`a[0]`) or a
// tuple target is not a name the index knows
bool target_name(ExprNode* target, std::string& out) {
    Name* name = target != nullptr ? cast<Name>(target) : nullptr;
    if (name == nullptr || !name->id) {
        return false;
    }
    out = name_text(name->id);
    return !out.empty();
}

// the signature of a function, out of its `Arguments` through ArgumentIter<true> (the names, the
// annotations, the defaults, `*args` / `**kwargs` and the `/` and `*` markers) and its `returns`.
// The type of a function is its arrow, which keeps every argument and the return type: the
// signature is built out of the `Arguments` the parser wrote, not out of the arrow sema resolved
//
// The parts of the signature (an argument, the `/` and the `*` markers) are collected and joined
// with ", ": python writes the markers as their own elements of the signature, and joining keeps
// the separators right whatever the shape of the def is (`def f(a, /, b)` -> `(a, /, b)`)
std::string function_signature(FunctionDef const& fun) {
    std::vector<std::string> parts;

    ArgumentKind previous = ArgumentKind::None;
    fun.args.visit([&](ArgumentIter<true> const& iter) {
        ArgumentKind kind = iter.kind;

        // the markers of python's own signature: `/` closes the positional only ones, `*` opens
        // the keyword only ones (a `*args` already is one)
        if (previous == ArgumentKind::PosOnly && kind != ArgumentKind::PosOnly) {
            parts.push_back("/");
        }
        if (kind == ArgumentKind::KwOnly && previous != ArgumentKind::VarArg &&
            previous != ArgumentKind::KwOnly) {
            parts.push_back("*");
        }

        Arg const& arg = iter.arg;
        std::string part;
        if (kind == ArgumentKind::VarArg || kind == ArgumentKind::KwArg) {
            part += kind == ArgumentKind::VarArg ? "*" : "**";
        }
        part += name_text(arg.arg);

        if (arg.annotation.has_value()) {
            part += ": ";
            part += expr_text(arg.annotation.value());
        }
        if (iter.value != nullptr) {
            part += arg.annotation.has_value() ? " = " : "=";
            part += expr_text(iter.value);
        }
        parts.push_back(part);
        previous = kind;
    });

    // only positional only arguments: def f(a, /)
    if (previous == ArgumentKind::PosOnly) {
        parts.push_back("/");
    }

    std::string out = "(";
    for (std::size_t i = 0; i < parts.size(); i++) {
        if (i > 0) {
            out += ", ";
        }
        out += parts[i];
    }
    out += ")";

    if (fun.returns.has_value()) {
        out += " -> ";
        out += expr_text(fun.returns.value());
    }
    return out;
}

// the signature of a class: `name(bases...)`, the keywords of the bases (`metaclass=...`) left out
std::string class_signature(ClassDef const& klass) {
    std::string out = name_text(klass.name);
    out += "(";
    for (std::size_t i = 0; i < klass.bases.size(); i++) {
        if (i > 0) {
            out += ", ";
        }
        out += expr_text(klass.bases[i]);
    }
    out += ")";
    return out;
}

// the last line a definition ends on: its own `end_lineno`, or the last line of the statement that
// holds it when the parser left the definition's one unknown (a `-2` location)
int end_line_of(CommonAttributes const& node, StmtNode* fallback) {
    if (node.end_lineno.has_value()) {
        return node.end_lineno.value();
    }
    if (fallback != nullptr && fallback->end_lineno.has_value()) {
        return fallback->end_lineno.value();
    }
    return node.lineno;
}

// the symbol of `index` whose qualified name ends with `name` on the same segments: `C.m`,
// `mod.C.m` and `pkg.mod.C.m` all find the same symbol. The whole qualified name is the best match,
// then the longest one that ends with the segments asked for
SymbolEntry const* find_by_suffix(SymbolIndex const& index, std::string const& name) {
    SymbolEntry const* best = nullptr;
    std::size_t        best_length = 0;
    for (SymbolEntry const& entry: index.symbols()) {
        std::string const& held = entry.qualified_name;
        if (held.size() < name.size()) {
            continue;
        }
        if (held.compare(held.size() - name.size(), name.size(), name) != 0) {
            continue;
        }
        // the segment before the match must be a `.`: `mod.C.m` is not the end of `amod.C.m`
        if (held.size() > name.size() && held[held.size() - name.size() - 1] != '.') {
            continue;
        }
        // the longest qualified name wins: `pkg.mod.C.m` is asked for as `mod.C.m` and as
        // `pkg.mod.C.m`, and the answer is the one symbol both name
        if (best == nullptr || held.size() > best_length) {
            best  = &entry;
            best_length = held.size();
        }
    }
    return best;
}

// ---------------------------------------------------------------------------------------------
// The tools

// the document of one symbol, as `outline` writes it
json::Value symbol_json(SymbolEntry const& entry, std::string const& signature) {
    // a location the AST does not know (-2) is null
    auto location = [](int line) -> json::Value {
        return line < 0 ? json::Value() : json::Value(int64_t(line));
    };

    json::Object members;
    members.emplace_back("name", json::Value(entry.name));
    members.emplace_back("qualified_name", json::Value(entry.qualified_name));
    members.emplace_back("lineno", location(entry.lineno));
    members.emplace_back("end_lineno", location(entry.end_lineno));
    members.emplace_back("col_offset", location(entry.col_offset));
    members.emplace_back("signature", json::Value(signature));
    members.emplace_back("type", json::Value(entry.type));
    return json::Value(std::move(members));
}

// the signature of a symbol: the arguments of a function, the bases of a class, nothing else
std::string signature_of(SymbolEntry const& entry) {
    if (entry.kind == SymbolKind::Function || entry.kind == SymbolKind::Method) {
        FunctionDef const* fun = entry.node != nullptr ? cast<FunctionDef>(entry.node) : nullptr;
        return fun != nullptr ? function_signature(*fun) : std::string();
    }
    if (entry.kind == SymbolKind::Class) {
        ClassDef const* klass = entry.node != nullptr ? cast<ClassDef>(entry.node) : nullptr;
        return klass != nullptr ? class_signature(*klass) : std::string();
    }
    return std::string();
}

// ---------------------------------------------------------------------------------------------
// The names of one file, for `type_of`

// the names of one module, in the order the parser wrote them
//
// The walk descends into every child the parser linked into a node (`Node::get_children`,
// src/utilities/object.h), so no statement shape is left out, and it guards the depth
// (`check_recursion`, src/utilities/recursion.h -- the guard the AST visitors take at every node)
// so an input nested too deeply throws a RecursionDepthError instead of overflowing the stack. The
// caller catches it and answers an isError result.
//
// Read-only on purpose. `TreeWalk` (src/ast/ops/treewalk.h) is a *copying* walker: every node it
// descends into is rebuilt with `new_from` into an arena of the copy it returns, so collecting the
// names through it allocated a whole copy of the module per `type_of` and threw it away -- one
// leak per request in the long lived server. `BaseVisitor` (src/ast/visitor.h) does not descend by
// itself either: its `module`/`assign`/... visit the node and stop, the descent being the job of a
// walker built on it. Here the descent is the children of the node, which the parser linked with
// `add_child` while it built the tree; a leaf (`Name`, `Constant`) has none.
//
// Only the nodes of the module are walked: a `Name` of an annotation is linked to the statement
// that carries it and is reached through it, while the types sema builds over the AST are not
// children of any node of the module.
struct NameCollector {
    explicit NameCollector(std::vector<lython::Name*>& out): collected(out) {}

    void collect(Node const* node, int depth = 0);

    std::vector<lython::Name*>& collected;
};

void NameCollector::collect(Node const* node, int depth) {
    if (node == nullptr) {
        return;
    }
    // the same guard the AST visitors take at every node (src/ast/visitor.h)
    check_recursion(depth);

    if (node->kind == NodeKind::Name) {
        collected.push_back(const_cast<lython::Name*>(static_cast<Name const*>(node)));
        // a name is a leaf: its type is not a child of it
        return;
    }

    for (GCObject* child: node->get_children()) {
        if (Node* next = dynamic_cast<Node*>(child)) {
            collect(next, depth + 1);
        }
    }
}

// whether a name is written where the index writes a definition: the target of the binding sema
// kept is not always the very node of the AST (the target of an annotated assign is a copy of the
// name), so the two are compared by where they are written. The location of a node is its
// `CommonAttributes` (nodes.h:38); a definition that is its own statement (a function, a class)
// is written where the statement is
bool written_at(Node* node, Name* name) {
    if (node == nullptr || name == nullptr) {
        return false;
    }
    // a name of the AST is read where it is written. It is not an `ExprNode` in the hierarchy the
    // casts below work on (`Name` is a leaf, src/ast/nodekind.h), so it is its own case
    if (NodeKind kind = node->kind; kind == NodeKind::Name) {
        Name* target = static_cast<Name*>(node);
        return target->lineno == name->lineno && target->col_offset == name->col_offset;
    }
    int line = -2;
    int col  = -2;
    if (ExprNode* expr = cast<ExprNode>(node)) {
        line = expr->lineno;
        col  = expr->col_offset;
    } else if (StmtNode* stmt = cast<StmtNode>(node)) {
        line = stmt->lineno;
        col  = stmt->col_offset;
    } else {
        return false;
    }
    return line == name->lineno && col == name->col_offset;
}

// the document of one name, as `type_of` writes it. `Name::type` is the type sema recorded on the
// name itself, so the name is answered under the name it is written as and the qualified name says
// which symbol of the file it is
json::Value type_of_name(std::string const& path, SymbolIndex const& index, Name* name,
                         std::string const& symbol) {
    std::string const type = text_of(name->type);

    // the qualified name of the symbol the name *defines*, empty when it defines none
    //
    // The name is matched against the index of the file, never against the bindings of the module:
    // the `value` of a BindingEntry is the value a statement binds (the right hand side of an
    // assign, the expression of an import), so a *use* of a name would be answered with the
    // qualified name of the variable it is assigned to (`x` of `z = x` would be `m.z`). The index
    // holds the definitions of the module and of its classes, each with the node it is written on:
    // the entry of a variable is the target of the statement that binds it (its `Name`), the entry
    // of a function or of a class is the definition itself, and the name of the position is that
    // node (or the copy sema made of it, so the two are compared by where they are written).
    //
    // A name that defines no symbol of the file is answered with "": a use of a name, a local of a
    // function, a parameter, a builtin (`int` of an annotation), and a name bound by a statement
    // the index holds no target for (a `with ... as`). The symbol of a file is asked for by its
    // name (`{"symbol": "pkg.mod.C.x"}`)
    std::string qualified;
    for (SymbolEntry const& entry: index.symbols()) {
        Node* written = entry.target != nullptr ? entry.target : entry.node;
        if (entry.name == symbol && written_at(written, name)) {
            qualified = entry.qualified_name;
            break;
        }
    }

    json::Object members;
    members.emplace_back("type", json::Value(type.empty() ? std::string("unknown") : type));
    members.emplace_back("qualified_name", json::Value(qualified));
    members.emplace_back("file", json::Value(path));
    members.emplace_back("lineno", name->lineno < 0 ? json::Value() : json::Value(int64_t(name->lineno)));
    members.emplace_back("col", name->col_offset < 0 ? json::Value() : json::Value(int64_t(name->col_offset)));
    members.emplace_back("symbol", json::Value(symbol));
    return json::Value(std::move(members));
}

// the source lines of a symbol: `lineno..end_lineno` of its file, read from the buffer the lexer
// of the analysis reads (never `print()`: it prints the AST sema modified, not the source)
std::string source_of(FileAnalysis const& analysis, SymbolEntry const& entry) {
    std::string out;
    if (analysis.reader == nullptr || entry.lineno < 1) {
        return out;
    }
    int last = std::max(entry.end_lineno, entry.lineno);
    for (int line = entry.lineno; line <= last; line++) {
        String text;
        bool   complete = false;
        if (!analysis.reader->source_line(line, text, complete)) {
            break;
        }
        if (line > entry.lineno) {
            out += "\n";
        }
        StringView view = text;
        out.append(view.data(), view.size());
    }
    return out;
}

// the document of a tool that read a file, with the `error` of that file when it parsed with
// syntax errors: sema never ran on it, so the names it holds are the ones its statements bind and
// the types it did not record are `"unknown"`. The summary is the one the caller gave (the type of
// a name, the counts of a query): the flag is a member of the document, it is not a reason to fail
ToolResult with_error(json::Value document, FileAnalysis const& analysis, std::string summary) {
    if (analysis.parsed) {
        return ToolResult{std::move(document), std::move(summary), false};
    }
    return ToolResult{with_flag(std::move(document)), std::move(summary), false};
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// The names of one file, for `type_of`

// the innermost name of `names` whose range holds (line, col): the one whose range is the smallest,
// a name of a position holds several (the `Name` of a call and the `Name` of its function) and the
// innermost is the one the position is on
//
// It is defined here, out of the anonymous namespace above, because its declaration is in
// mcp/tools.h: tests/mcp_test.cpp reads two synthetic names through it
Name* name_at(std::vector<Name*> const& names, int line, int col) {
    Name* best = nullptr;
    int   best_width = 0;
    for (Name* name: names) {
        if (name->lineno != line) {
            continue;
        }
        int begin = name->col_offset;
        // the end of the name is unknown: it holds every column of its line past its start
        int end = name->end_col_offset.has_value() ? name->end_col_offset.value() : INT_MAX;
        if (col < begin || col >= end) {
            continue;
        }
        int width = end == INT_MAX ? INT_MAX : end - begin;
        if (best == nullptr || width < best_width) {
            best       = name;
            best_width = width;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------------------------
// SymbolIndex

SymbolIndex::SymbolIndex(FileAnalysis const& analysis): analysis(&analysis) {
    module = module_name_of(analysis.path);
    if (!analysis.ok() || !analysis.parsed || analysis.mod == nullptr) {
        // the analysis failed or the module did not parse: there is nothing to index (sema did not
        // run on it, so its bindings are not the ones of the file)
        return;
    }

    walk_body(analysis.mod->body, module + ".", false);
    index_bindings();
}

// the target of a statement that binds a name of the module: the node the definition is written on
// (the Name of an assign, of an annotated assign, of an augmented assign, of a `for`, the
// `optional_vars` of a `with ... as`), nullptr for the statements that bind no name of their own
// (an import binds the module it reads, a `del`, a `global`)
Node* target_of(StmtNode* stmt) {
    if (stmt == nullptr) {
        return nullptr;
    }
    switch (stmt->kind) {
    case NodeKind::Assign: {
        Assign const& assign = *cast<Assign>(stmt);
        return assign.targets.empty() ? nullptr : assign.targets[0];
    }
    case NodeKind::AnnAssign: return cast<AnnAssign>(stmt)->target;
    case NodeKind::AugAssign: return cast<AugAssign>(stmt)->target;
    case NodeKind::For:       return cast<For>(stmt)->target;
    case NodeKind::With: {
        With const& block = *cast<With>(stmt);
        for (WithItem const& item: block.items) {
            if (item.optional_vars.has_value()) {
                return item.optional_vars.value();
            }
        }
        return nullptr;
    }
    default: return nullptr;
    }
}

// the definitions of one body: the functions and the classes it holds, their bodies never entered
// (a function nested in a function is not a symbol of the module). The names the other statements
// bind (an assign, an import, a `for`, a `with ... as`) are the bindings of the module, added by
// index_bindings; inside a class body they are indexed here, a class scope is not a binding the
// analyser keeps
void SymbolIndex::walk_body(Array<StmtNode*> const& body, std::string const& prefix, bool in_class) {
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }

        switch (stmt->kind) {
        case NodeKind::FunctionDef: {
            FunctionDef* fun = cast<FunctionDef>(stmt);
            if (!fun->name) {
                break;
            }
            SymbolEntry entry;
            entry.name           = name_text(fun->name);
            entry.qualified_name = prefix + entry.name;
            entry.kind           = in_class ? SymbolKind::Method : SymbolKind::Function;
            entry.node           = stmt;
            entry.file           = analysis->path;
            entry.lineno         = fun->lineno;
            entry.end_lineno     = end_line_of(*fun, stmt);
            entry.col_offset     = fun->col_offset;
            entries.push_back(entry);
            // the body of the function is not walked: the index is the API of the module, a
            // function nested in a function is not a symbol of it
            break;
        }
        case NodeKind::ClassDef: {
            ClassDef* klass = cast<ClassDef>(stmt);
            if (!klass->name) {
                break;
            }
            SymbolEntry entry;
            entry.name           = name_text(klass->name);
            entry.qualified_name = prefix + entry.name;
            entry.kind           = SymbolKind::Class;
            entry.node           = stmt;
            entry.file           = analysis->path;
            entry.lineno         = klass->lineno;
            entry.end_lineno     = end_line_of(*klass, stmt);
            entry.col_offset     = klass->col_offset;
            entries.push_back(entry);

            // a nested class is qualified recursively (`pkg.mod.Outer.Inner.m`) and its body is
            // walked the same way: the walk is bounded by the bodies, one level per class
            walk_class(klass, entry.qualified_name + ".");
            break;
        }
        default: break;
        }

        if (!in_class) {
            continue;
        }

        // the members of a class body the walk of the module body does not see: the names a
        // statement of the class binds
        ExprNode* target = nullptr;
        switch (stmt->kind) {
        case NodeKind::Assign:
            target = cast<Assign>(stmt)->targets.empty() ? nullptr : cast<Assign>(stmt)->targets[0];
            break;
        case NodeKind::AnnAssign: target = cast<AnnAssign>(stmt)->target; break;
        case NodeKind::AugAssign: target = cast<AugAssign>(stmt)->target; break;
        case NodeKind::For: target = cast<For>(stmt)->target; break;
        case NodeKind::With: {
            With const& block = *cast<With>(stmt);
            for (WithItem const& item: block.items) {
                if (item.optional_vars.has_value()) {
                    target = item.optional_vars.value();
                    break;
                }
            }
            break;
        }
        default: break;
        }

        std::string name;
        if (target == nullptr || !target_name(target, name)) {
            continue;
        }

        SymbolEntry entry;
        entry.name           = name;
        entry.qualified_name = prefix + name;
        entry.kind           = SymbolKind::Variable;
        entry.node           = stmt;
        entry.target         = target;
        entry.file           = analysis->path;
        entry.lineno         = stmt->lineno;
        entry.end_lineno     = end_line_of(*target, stmt);
        entry.col_offset     = target->col_offset;
        entries.push_back(entry);
    }
}


// the members of one class: its own body, walked the way the module body is. `ClassDef::attributes`
// is the class namespace after sema, the inherited members included (every class inherits `object`),
// so it is not read for the names: only for the type of each member the walk found, and the
// inherited ones (`Attr::inherited`) are left out
void SymbolIndex::walk_class(ClassDef* klass, std::string const& prefix) {
    classes.push_back(klass);
    walk_body(klass->body, prefix, true);
    index_class_members(klass, prefix);
}

void SymbolIndex::index_class_members(ClassDef* klass, std::string const& prefix) {
    for (ClassDef::Attr const& attr: klass->attributes) {
        if (attr.inherited || !attr.name || attr.type == nullptr) {
            continue;
        }
        StringView view = attr.name;
        std::string const name(view.data(), view.size());
        std::string const qualified = prefix + name;
        for (SymbolEntry& item: entries) {
            if (item.qualified_name != qualified) {
                continue;
            }
            if (item.type.empty()) {
                item.type = text_of(attr.type);
            }
            break;
        }
    }
}

// the qualified names of `entries`, in order: the table `index_bindings` matches the bindings
// against, so that a name the walk indexed keeps its place and the bindings only add the names they
// did not see
std::vector<std::string> qualified_names(std::vector<SymbolEntry> const& entries) {
    std::vector<std::string> out;
    out.reserve(entries.size());
    for (SymbolEntry const& entry: entries) {
        out.push_back(entry.qualified_name);
    }
    return out;
}

// the module level names: sema's bindings of the module (`sema->bindings.bindings[module_start..]`,
// which already skip the builtins and the hidden ranges). The definitions are the ones the walk
// found in the module body; the bindings add the names the walk did not see (an import, a target
// inside an `if`) and give the type of the definitions
void SymbolIndex::index_bindings() {
    SemanticAnalyser* sema = analysis->sema;
    if (sema == nullptr) {
        return;
    }
    Bindings& bindings = sema->bindings;
    int       start    = sema->module_start;
    if (start < 0 || start >= int(bindings.bindings.size())) {
        return;
    }

    // the names the walk indexed, read out of the entries: `indexed` is only kept in step with them
    // when it is filled, and reading the table from the entries leaves no way for the two to drift
    std::vector<std::string> const indexed = qualified_names(entries);
    // the qualified names this loop adds: a module name bound twice (`x = 1` then `x = 2`) has two
    // bindings, and the second one is not a second symbol of the module
    std::vector<std::string> added;

    for (int i = start; i < int(bindings.bindings.size()); i++) {
        BindingEntry const& entry = bindings.bindings[i];
        if (entry.forward || !entry.name) {
            continue;
        }
        std::string const qualified = module + "." + name_text(entry.name);
        if (std::find(added.begin(), added.end(), qualified) != added.end()) {
            continue;
        }

        // a name the walk indexed keeps its place: the binding only gives its type
        bool known = std::find(indexed.begin(), indexed.end(), qualified) != indexed.end();
        if (known) {
            for (SymbolEntry& item: entries) {
                if (item.qualified_name == qualified && item.type.empty() && entry.type != nullptr) {
                    item.type = text_of(entry.type);
                    break;
                }
            }
            continue;
        }

        // the name is bound by a statement of the module: the definition is that statement. The
        // binding holds the value it binds (`entry.value` is the statement of the `Assign` itself,
        // the `Name` of its target, the expression of the import), so the statement is looked up in
        // the body of the module rather than taken out of the binding
        StmtNode* stmt = nullptr;
        if (entry.value != nullptr) {
            Node* node = entry.value;
            // the value may be the node of the target of the statement, not the statement itself:
            // the statement is the ancestor of the value that is one of the statements of the body
            for (StmtNode* candidate: analysis->mod->body) {
                for (Node const* up = node; up != nullptr; up = up->get_parent()) {
                    if (up == candidate) {
                        stmt = candidate;
                        break;
                    }
                }
                if (stmt != nullptr) {
                    break;
                }
            }
        }
        if (stmt == nullptr) {
            continue;
        }

        SymbolEntry item;
        item.name           = name_text(entry.name);
        item.qualified_name = qualified;
        item.kind           = SymbolKind::Variable;
        item.node           = stmt;
        // the node the definition is written on, when the statement binds a name: the target of it
        // (the Name of an assign, of an annotated assign, of a `for`). A statement that binds no
        // name of its own (an import, a `with ... as` whose target is not a name) keeps no target:
        // `type_of` answers a name by the node it is written on, and such a symbol is then asked
        // for by its name, the way `outline` and `show` answer it
        if (Node* target = target_of(stmt); target != nullptr && target->kind == NodeKind::Name) {
            item.target = target;
        }
        item.file           = analysis->path;
        item.lineno         = stmt->lineno;
        item.end_lineno     = stmt->end_lineno.has_value() ? stmt->end_lineno.value() : stmt->lineno;
        item.col_offset     = stmt->col_offset;
        if (entry.type != nullptr) {
            item.type = text_of(entry.type);
        }
        entries.push_back(item);
        added.push_back(item.qualified_name);
    }
}

std::vector<SymbolEntry const*> SymbolIndex::members(SymbolEntry const& klass) const {
    std::vector<SymbolEntry const*> out;
    std::string const               prefix = klass.qualified_name + ".";
    for (SymbolEntry const& entry: entries) {
        if (entry.qualified_name.size() > prefix.size() &&
            entry.qualified_name.compare(0, prefix.size(), prefix) == 0) {
            out.push_back(&entry);
        }
    }
    return out;
}

SymbolEntry const* SymbolIndex::find(std::string const& name) const {
    // the whole qualified name first, then the trailing segments
    for (SymbolEntry const& entry: entries) {
        if (entry.qualified_name == name) {
            return &entry;
        }
    }
    return find_by_suffix(*this, name);
}

// ---------------------------------------------------------------------------------------------
// The tools of the server

ToolResult tool_outline(Workspace& workspace, json::Value const& params) {
    try {
        json::Value const& arguments = tool_params(params);

        std::string file;
        if (!get_string(arguments, "file", file)) {
            throw ToolError("parameter 'file' is required");
        }

        FileAnalysis const& analysis = workspace.file(file);
        if (!analysis.ok()) {
            throw ToolError(analysis.error);
        }

        SymbolIndex const& index = workspace.symbol_index(file);

        json::Array classes;
        json::Array functions;
        json::Array methods;
        json::Array variables;
        for (SymbolEntry const& entry: index.symbols()) {
            json::Value item = symbol_json(entry, signature_of(entry));
            switch (entry.kind) {
            case SymbolKind::Class:
                classes.push_back(item);
                break;
            case SymbolKind::Function:
                functions.push_back(item);
                break;
            case SymbolKind::Method:
                methods.push_back(item);
                break;
            case SymbolKind::Variable:
                variables.push_back(item);
                break;
            }
        }

        json::Object members;
        members.emplace_back("classes", json::Value(std::move(classes)));
        members.emplace_back("file", json::Value(analysis.path));
        members.emplace_back("functions", json::Value(std::move(functions)));
        members.emplace_back("methods", json::Value(std::move(methods)));
        members.emplace_back("module", json::Value(index.module_name()));
        members.emplace_back("variables", json::Value(std::move(variables)));

        // the counts of the document itself: the arrays were moved out of the members above
        char text[160];
        std::snprintf(text, sizeof(text), "%zu class(es), %zu function(s), %zu method(s), %zu variable(s)",
                      json::Value(members).find("classes")->as_array().size(),
                      json::Value(members).find("functions")->as_array().size(),
                      json::Value(members).find("methods")->as_array().size(),
                      json::Value(members).find("variables")->as_array().size());
        std::string const summary(text);
        return ToolResult{json::Value(std::move(members)), summary, false};
    } catch (ToolError const& error) {
        return error_result(error.what());
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

ToolResult tool_show(Workspace& workspace, json::Value const& params) {
    try {
        json::Value const& arguments = tool_params(params);

        std::string symbol;
        if (!get_string(arguments, "symbol", symbol)) {
            throw ToolError("parameter 'symbol' is required");
        }

        FileAnalysis const* analysis = nullptr;
        SymbolEntry const*  entry    = workspace.resolve_symbol(symbol, analysis);
        if (entry == nullptr) {
            throw ToolError("unknown symbol: " + symbol);
        }
        // the source is sliced out of the analysis the symbol was resolved in: the workspace is not
        // asked for the file again (a file that changed on the disk in between would have been
        // re-analysed, and the entry of the answer would then point into the analysis that was freed)
        std::string source = source_of(*analysis, *entry);

        json::Object members;
        members.emplace_back("end_lineno",
                             entry->end_lineno < 0 ? json::Value() : json::Value(int64_t(entry->end_lineno)));
        members.emplace_back("file", json::Value(analysis->path));
        members.emplace_back("lineno",
                             entry->lineno < 0 ? json::Value() : json::Value(int64_t(entry->lineno)));
        members.emplace_back("qualified_name", json::Value(entry->qualified_name));
        members.emplace_back("source", json::Value(source));

        std::string summary = source.empty() ? entry->qualified_name : source;
        return ToolResult{json::Value(std::move(members)), summary, false};
    } catch (ToolError const& error) {
        return error_result(error.what());
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}


json::Array tool_descriptions() {
    json::Array out;

    json::Object properties;
    properties.emplace_back("file", property("string", "the file to outline, relative to the workspace"));
    out.push_back(tool_description("outline",
                                   "the classes, the functions, the methods and the variables one "
                                   "file of the workspace defines, with their qualified names, "
                                   "their locations and their signatures",
                                   std::move(properties),
                                   json::Array{"file"}));

    properties.clear();
    properties.emplace_back("symbol",
                            property("string",
                                     "the qualified name of the symbol to show (a bare `C.m` or "
                                     "`mod.C.m` matches the same symbol as `pkg.mod.C.m`)"));
    out.push_back(tool_description("show",
                                   "the source of one symbol of the workspace, the lines of its "
                                   "definition",
                                   std::move(properties),
                                   json::Array{"symbol"}));

    properties.clear();
    properties.emplace_back("file", property("string", "the file to analyse, relative to the workspace"));
    properties.emplace_back("all", property("boolean", "analyse every .py / .ly file of the workspace"));
    out.push_back(tool_description("diagnostics",
                                   "the diagnostics of one file of the workspace, or of every file "
                                   "of it (`all`)",
                                   std::move(properties),
                                   json::Array()));

    properties.clear();
    properties.emplace_back("file", property("string", "the file the name is read from, relative to the workspace"));
    properties.emplace_back("line", property("integer", "the 1-based line of the name"));
    properties.emplace_back("col", property("integer", "the 0-based column of the name"));
    properties.emplace_back("symbol",
                            property("string", "the qualified name of the symbol whose type is asked for"));
    out.push_back(tool_description("type_of",
                                   "the type of one name: the name at a position of a file, or the "
                                   "type of one of its symbols",
                                   std::move(properties),
                                   json::Array()));

    // the usage tracing tools: every one of them reads one file of the workspace, builds the index
    // of it (the module and the modules it imports) and answers the document of one query
    // (src/tooling/query.h). Every answer ends with the same tail: `truncated`, `total`,
    // `max_results` and `unresolved`
    properties.clear();
    properties.emplace_back("file", property("string", "the file to read, relative to the workspace"));
    properties.emplace_back("symbol",
                            property("string",
                                     "the name to define (a bare name, `C.m` for a method, the name "
                                     "of an imported module)"));
    properties.emplace_back("line", property("integer", "the 1-based line of the position, with col"));
    properties.emplace_back("col", property("integer", "the 0-based column of the position, with line"));
    properties.emplace_back("max_results",
                            property("integer", "the most entries the answer holds (1..500)"));
    out.push_back(tool_description("find_definition",
                                   "where a name is defined, or what the node at a position of a "
                                   "file is",
                                   std::move(properties),
                                   json::Array{"file"}));

    properties.clear();
    properties.emplace_back("file", property("string", "the file to read, relative to the workspace"));
    properties.emplace_back("symbol", property("string", "the name whose uses are asked for"));
    properties.emplace_back("kind",
                            property("string",
                                     "the kind of the uses: \"read\", \"write\", \"call\", "
                                     "\"import\" or \"all\""));
    properties.emplace_back("max_results",
                            property("integer", "the most entries the answer holds (1..500)"));
    out.push_back(tool_description("find_references",
                                   "every use of a name of one file, filtered by kind, each with "
                                   "the line it is on",
                                   std::move(properties),
                                   json::Array{"file", "symbol"}));

    properties.clear();
    properties.emplace_back("file", property("string", "the file to read, relative to the workspace"));
    properties.emplace_back("function", property("string", "the function the callers are asked for"));
    properties.emplace_back("depth",
                            property("integer", "how many levels of callers are followed (1..5)"));
    properties.emplace_back("max_results",
                            property("integer", "the most entries the answer holds (1..500)"));
    out.push_back(tool_description("callers",
                                   "the functions that call one function, and the call sites of "
                                   "each of them",
                                   std::move(properties),
                                   json::Array{"file", "function"}));

    properties.clear();
    properties.emplace_back("file", property("string", "the file to read, relative to the workspace"));
    properties.emplace_back("function", property("string", "the function the callees are asked for"));
    properties.emplace_back("depth",
                            property("integer", "how many levels of callees are followed (1..5)"));
    properties.emplace_back("max_results",
                            property("integer", "the most entries the answer holds (1..500)"));
    out.push_back(tool_description("callees",
                                   "the functions one function calls, and the call sites of each "
                                   "of them",
                                   std::move(properties),
                                   json::Array{"file", "function"}));

    properties.clear();
    properties.emplace_back("file", property("string", "the file to read, relative to the workspace"));
    properties.emplace_back("from",
                            property("string",
                                     "the function the path starts from (\"<module>\" for the top "
                                     "level of the module)"));
    properties.emplace_back("to", property("string", "the function the path reaches"));
    properties.emplace_back("max_results",
                            property("integer", "the most paths the answer holds (1..500)"));
    out.push_back(tool_description("call_paths",
                                   "the call chains that reach one function from another one",
                                   std::move(properties),
                                   json::Array{"file", "from", "to"}));

    properties.clear();
    properties.emplace_back("file", property("string", "the file to read, relative to the workspace"));
    properties.emplace_back("scope",
                            property("string",
                                     "the module whose unused definitions are asked for (the entry "
                                     "module when it is absent)"));
    properties.emplace_back("max_results",
                            property("integer", "the most entries the answer holds (1..500)"));
    out.push_back(tool_description("unused",
                                   "the definitions of one file nothing refers to",
                                   std::move(properties),
                                   json::Array{"file"}));

    properties.clear();
    properties.emplace_back("file",
                            property("string", "the file whose AST is written, relative to the workspace"));
    out.push_back(tool_description("ast",
                                   "the AST of one file of the workspace as a JSON document: every "
                                   "node with its stable id, its kind, its range, the type sema "
                                   "gave it and its fields",
                                   std::move(properties),
                                   json::Array{"file"}));

    return out;
}

json::Value const& tool_params(json::Value const& params) {
    static json::Value const empty(json::Object{});
    return params.is_object() ? params : empty;
}

QueryCall::QueryCall(json::Value const& arguments, std::unique_ptr<tooling::SourceIndex> built):
    arguments(arguments), index(std::move(built)) {}

int QueryCall::max_results() const {
    return get_int(arguments, "max_results", tooling::MAX_RESULTS, 1, tooling::HARD_CAP);
}

ToolResult tool_diagnostics(Workspace& workspace, json::Value const& params) {
    try {
        json::Value const& arguments = tool_params(params);

        std::string file;
        get_string(arguments, "file", file);

        bool all = false;
        if (json::Value const* asked = arguments.find("all")) {
            if (asked->is_bool()) {
                all = asked->as_bool();
            } else if (asked->is_string()) {
                all = asked->as_string() == "all";
            } else {
                throw ToolError("parameter 'all' must be a boolean");
            }
        }

        if (all) {
            return every_file(workspace);
        }

        if (file.empty()) {
            return error_result("parameter 'file' is required, or 'all' for the whole workspace");
        }
        return one_file(workspace, file);
    } catch (ToolError const& error) {
        return error_result(error.what());
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

// `type_of(file, line, col | symbol)`: the type of one name of one file.
//
// Given a position, the innermost `Name` whose range holds (line, col) and the type sema recorded
// on it; given a symbol, the type of its binding.
//
// A file that parsed with syntax errors is answered too, with `"error": true`: sema never ran on
// it, so the types it did not record are `"unknown"` and the answer says the file is partial. A
// file the workspace refuses (a path outside the root, a file it cannot read) and a file whose
// module the parser could not build at all stay an isError result
ToolResult tool_type_of(Workspace& workspace, json::Value const& params) {
    try {
        json::Value const& arguments = tool_params(params);

        std::string file;
        std::string symbol;
        bool        has_file   = get_string(arguments, "file", file);
        bool        has_symbol = get_string(arguments, "symbol", symbol);
        if (!has_file && !has_symbol) {
            throw ToolError("parameter 'file' is required");
        }

        // the position: python's 1-based line and 0-based column, both required together
        int  line = -2;
        int  col  = -2;
        bool has_position = false;
        if (json::Value const* asked = arguments.find("line")) {
            if (!asked->is_int()) {
                throw ToolError("parameter 'line' must be an integer");
            }
            line = int(asked->as_int());
            json::Value const* column = arguments.find("col");
            if (column == nullptr) {
                throw ToolError("parameter 'col' is required with 'line'");
            }
            if (!column->is_int()) {
                throw ToolError("parameter 'col' must be an integer");
            }
            col  = int(column->as_int());
            has_position = true;
        }
        if (has_position && line < 1) {
            throw ToolError("parameter 'line' must be an integer");
        }
        if (has_position && col < 0) {
            throw ToolError("parameter 'col' must be an integer");
        }

        // the symbol is asked for over the files of the workspace, the way `show` resolves it
        if (has_symbol && !has_file) {
            FileAnalysis const* found = nullptr;
            SymbolEntry const*  entry = workspace.resolve_symbol(symbol, found);
            if (entry == nullptr) {
                throw ToolError("unknown symbol: " + symbol);
            }
            std::string const type = entry->type.empty() ? std::string("unknown") : entry->type;

            json::Object members;
            members.emplace_back("type", json::Value(type));
            members.emplace_back("qualified_name", json::Value(entry->qualified_name));
            members.emplace_back("file", json::Value(found->path));
            members.emplace_back("lineno",
                                 entry->lineno < 0 ? json::Value() : json::Value(int64_t(entry->lineno)));
            members.emplace_back("col",
                                 entry->col_offset < 0 ? json::Value()
                                                       : json::Value(int64_t(entry->col_offset)));
            members.emplace_back("symbol", json::Value(symbol));
            return ToolResult{json::Value(std::move(members)), type, false};
        }

        FileAnalysis const& analysis = workspace.file(file);
        if (!analysis.ok()) {
            throw ToolError(analysis.error);
        }
        if (analysis.mod == nullptr) {
            // the parser could not build a module at all (a read error, an input nested too
            // deeply): there is no name to read out of it
            throw ToolError(analysis.error.empty() ? "cannot read " + analysis.path : analysis.error);
        }
        if (has_position) {
            std::vector<Name*> names;
            NameCollector collector(names);
            collector.collect(analysis.mod, 0);
            Name* name = name_at(names, line, col);
            if (name == nullptr) {
                throw ToolError("no name at that position");
            }
            std::string const text = name_text(name->id);
            json::Value document =
                    type_of_name(analysis.path, workspace.symbol_index(file), name, text);
            std::string const type = document.find("type")->as_string();
            return with_error(document, analysis, type);
        }
        if (!has_symbol) {
            // a file without a position and without a symbol: there is no name to answer for
            throw ToolError("give 'line'/'col' or 'symbol'");
        }

        // a symbol of one file: the index of it holds the type of every name it defines
        SymbolIndex index(analysis);
        SymbolEntry const* entry = index.find(symbol);
        if (entry == nullptr) {
            throw ToolError("unknown symbol: " + symbol);
        }
        std::string const type = entry->type.empty() ? std::string("unknown") : entry->type;

        json::Object members;
        members.emplace_back("type", json::Value(type));
        members.emplace_back("qualified_name", json::Value(entry->qualified_name));
        members.emplace_back("file", json::Value(analysis.path));
        members.emplace_back("lineno",
                             entry->lineno < 0 ? json::Value() : json::Value(int64_t(entry->lineno)));
        members.emplace_back("col",
                             entry->col_offset < 0 ? json::Value()
                                                   : json::Value(int64_t(entry->col_offset)));
        members.emplace_back("symbol", json::Value(symbol));
        json::Value document(std::move(members));
        return with_error(document, analysis, type);
    } catch (ToolError const& error) {
        return error_result(error.what());
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

// ---------------------------------------------------------------------------------------------
// The usage tracing tools
//
// Every one of them reads the file the call names, builds the index of it (the module and the
// modules it imports), runs its query and answers the document the query writes. A file the
// workspace refuses and a file that cannot be read are an isError result (the message of the
// workspace or "cannot read <file>"), never a protocol error. A file that parsed with syntax errors
// is indexed too: its answer carries "error": true (sema never ran on it, so its names are the ones
// its statements bind).

ToolResult tool_find_definition(Workspace& workspace, json::Value const& params) {
    try {
        std::string file = require_string(tool_params(params), "file");
        QueryCall   call(tool_params(params), workspace.index(file));

        std::string symbol;
        get_string(call.arguments, "symbol", symbol);

        int line = get_int(call.arguments, "line", -1, 1, INT_MAX);
        int col  = get_int(call.arguments, "col", -1, 0, INT_MAX);

        return query_result(tooling::find_definition(*call.index, String(symbol.c_str()), line, col,
                                                     call.max_results()),
                            partial(*call.index));
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

ToolResult tool_find_references(Workspace& workspace, json::Value const& params) {
    try {
        std::string file = require_string(tool_params(params), "file");
        QueryCall   call(tool_params(params), workspace.index(file));

        std::string symbol = require_string(call.arguments, "symbol");
        std::string kind;
        get_string(call.arguments, "kind", kind);

        // `partial(...)`: the `error: true` flag of a file that parsed with errors (sema never ran
        // on it, so the names it answers are the ones its statements bind)
        return query_result(tooling::find_references(*call.index, String(symbol.c_str()),
                                                     String(kind.c_str()), call.max_results()),
                            partial(*call.index));
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

ToolResult tool_callers(Workspace& workspace, json::Value const& params) {
    try {
        std::string file = require_string(tool_params(params), "file");
        QueryCall   call(tool_params(params), workspace.index(file));

        std::string function = require_string(call.arguments, "function");
        int         depth    = get_int(call.arguments, "depth", 1, 1, tooling::MAX_DEPTH);

        return query_result(tooling::callers(*call.index, String(function.c_str()), depth,
                                             call.max_results()),
                            partial(*call.index));
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

ToolResult tool_callees(Workspace& workspace, json::Value const& params) {
    try {
        std::string file = require_string(tool_params(params), "file");
        QueryCall   call(tool_params(params), workspace.index(file));

        std::string function = require_string(call.arguments, "function");
        int         depth    = get_int(call.arguments, "depth", 1, 1, tooling::MAX_DEPTH);

        return query_result(tooling::callees(*call.index, String(function.c_str()), depth,
                                             call.max_results()),
                            partial(*call.index));
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

ToolResult tool_call_paths(Workspace& workspace, json::Value const& params) {
    try {
        std::string file = require_string(tool_params(params), "file");
        QueryCall   call(tool_params(params), workspace.index(file));

        std::string from = require_string(call.arguments, "from");
        std::string to   = require_string(call.arguments, "to");

        return query_result(tooling::call_paths(*call.index, String(from.c_str()),
                                                String(to.c_str()), call.max_results()),
                            partial(*call.index));
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

ToolResult tool_unused(Workspace& workspace, json::Value const& params) {
    try {
        std::string file = require_string(tool_params(params), "file");
        QueryCall   call(tool_params(params), workspace.index(file));

        std::string scope;
        get_string(call.arguments, "scope", scope);

        return query_result(tooling::unused(*call.index, String(scope.c_str()), call.max_results()),
                            partial(*call.index));
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

// `ast(file)`: the AST of one file of the workspace as the JSON document of `ast_json`
// (src/ast_json.h), what the tools of TIDE and the playground read.
//
// The document is the one of the module the workspace parsed and analysed: its ids are the ids of
// that analysis, so the ids the document holds are the ones `type_of` and `outline` name. A file
// that did not parse is an isError result (sema never ran on it, the document would hold half built
// nodes); a file it cannot read is the error of the workspace.
ToolResult tool_ast(Workspace& workspace, json::Value const& params) {
    try {
        json::Value const& arguments = tool_params(params);

        std::string file;
        if (!get_string(arguments, "file", file)) {
            throw ToolError("parameter 'file' is required");
        }

        FileAnalysis const& analysis = workspace.file(file);
        if (!analysis.ok()) {
            throw ToolError(analysis.error);
        }
        if (!analysis.parsed) {
            // sema assumes a syntactically correct AST: it never ran on this module, so its tree is
            // the half built one of a parse that failed. The first record of the parser says why
            std::string message = "the file has syntax errors, its AST is not written";
            if (!analysis.diagnostics.empty()) {
                message += ": " + std::string(analysis.diagnostics[0].message.data(),
                                              analysis.diagnostics[0].message.size());
            }
            throw ToolError(message);
        }

        json::Value const document = ast_json(analysis.mod);
        json::Object  members;
        members.emplace_back("file", json::Value(analysis.path));
        members.emplace_back("parsed", json::Value(true));
        members.emplace_back("ast", document);

        char text[64];
        std::snprintf(text, sizeof(text), "%zu node(s)", count_nodes(document));
        return ToolResult{json::Value(std::move(members)), std::string(text), false};
    } catch (ToolError const& error) {
        return error_result(error.what());
    } catch (std::exception const& error) {
        return error_result(error.what());
    }
}

json::Value tool_call(Workspace& workspace, json::Value const& params) {
    json::Value const& call = tool_params(params);

    json::Value const* named = call.find("name");
    if (named == nullptr || !named->is_string()) {
        // a call without a name is not a call of a tool: the protocol answers the error object
        throw jsonrpc::InvalidParams("parameter 'name' must be a string");
    }
    std::string const name = named->as_string();

    json::Value const* arguments = call.find("arguments");
    // the parameters of the call: an absent `arguments` gives an empty object, which must not be
    // a temporary the tool then reads through a reference
    json::Value const empty(json::Object{});
    json::Value const& given = arguments != nullptr ? *arguments : empty;

    ToolResult result;
    if (name == "diagnostics") {
        result = tool_diagnostics(workspace, given);
    } else if (name == "outline") {
        result = tool_outline(workspace, given);
    } else if (name == "show") {
        result = tool_show(workspace, given);
    } else if (name == "type_of") {
        result = tool_type_of(workspace, given);
    } else if (name == "find_definition") {
        result = tool_find_definition(workspace, given);
    } else if (name == "find_references") {
        result = tool_find_references(workspace, given);
    } else if (name == "callers") {
        result = tool_callers(workspace, given);
    } else if (name == "callees") {
        result = tool_callees(workspace, given);
    } else if (name == "call_paths") {
        result = tool_call_paths(workspace, given);
    } else if (name == "unused") {
        result = tool_unused(workspace, given);
    } else if (name == "ast") {
        result = tool_ast(workspace, given);
    } else {
        result = error_result("unknown tool: " + name);
    }

    json::Object content;
    content.emplace_back("type", json::Value("text"));
    content.emplace_back("text", json::Value(result.summary));

    json::Object members;
    members.emplace_back("content", json::Value(json::Array{json::Value(std::move(content))}));
    members.emplace_back("isError", json::Value(result.is_error));
    if (!result.is_error) {
        members.emplace_back("structuredContent", result.structured);
    }
    return json::Value(std::move(members));
}

}  // namespace mcp
}  // namespace lython