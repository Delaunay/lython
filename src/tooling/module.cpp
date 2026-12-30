#include "tooling/module.h"

#include <algorithm>
#include <filesystem>

#include "comptime/walk.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "sema/builtin_stub.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

namespace lython {
namespace tooling {

namespace {

// the key of the symbol table: "module.name", the bare name of the entry module
String symbol_key(String const& module, String const& name) {
    return module.empty() ? name : module + "." + name;
}

// a module the runtime provides without a source the index could read: a native module
// (`import sys`), a frozen one, or a module of the standard library directory
bool is_runtime_module(String const& name) { return rvm::provides_module(name.c_str()); }

// the directory the modules are looked up in: the directory of the entry file (python: the
// directory of the script), then the import paths
String entry_directory(SourceIndex const& index) {
    String entry_file = index.modules().empty() ? String() : index.modules()[0]->file;
    std::size_t slash = entry_file.find_last_of("/\\");
    return slash == String::npos ? String() : entry_file.substr(0, slash);
}

// the file a module is looked up in, the way ImportLib does it (the directory of the entry file
// first, then the import paths): empty when there is no such file
String resolve_module(SourceIndex const& index, String const& module, String const& entry_dir) {
    namespace fs = std::filesystem;

    auto in = [&](String const& dir) -> String {
        if (dir.empty()) {
            return String();
        }
        String relative = join("/", split('.', module));
        String path     = dir + "/" + relative;

        std::error_code err;
        if (fs::is_directory(fs::path(path.c_str()), err)) {
            path += "/__init__.py";
        } else {
            path += ".py";
        }
        if (fs::exists(fs::path(path.c_str()), err)) {
            return path;
        }
        return String();
    };

    String found = in(entry_dir);
    if (!found.empty()) {
        return found;
    }
    // the import paths of the index's own import library (not the cache: it has its own, see
    // `SourceIndex::SourceIndex`)
    for (String const& path: index.import_paths()) {
        found = in(path);
        if (!found.empty()) {
            return found;
        }
    }
    return in(".");
}

// the name a definition node binds: the name of a FunctionDef / ClassDef, the name of a Name
StringRef binding_name(Node const* node) {
    if (FunctionDef const* def = cast<FunctionDef>(node)) {
        return StringRef(def->name);
    }
    if (ClassDef const* def = cast<ClassDef>(node)) {
        return StringRef(def->name);
    }
    if (Name const* name = cast<Name>(node)) {
        return name->id;
    }
    return StringRef();
}

// the node is a declaration of builtins.pyi (the stub is shared by every analysis)
bool is_builtin_stub(Node const* node) {
    BuiltinStub const& stub = builtin_stub();
    return (cast<FunctionDef>(node) != nullptr && stub.function_defs.count(cast<FunctionDef>(node)) > 0) ||
           (cast<ClassDef>(node) != nullptr && stub.class_defs.count(cast<ClassDef>(node)) > 0);
}

// the kind of the definition node a binding holds: a definition of the module, or a plain name
TargetKind definition_kind(Node const* node) {
    if (FunctionDef const* def = cast<FunctionDef>(node)) {
        return is_builtin_stub(def) ? TargetKind::Builtin : TargetKind::Function;
    }
    if (ClassDef const* def = cast<ClassDef>(node)) {
        return is_builtin_stub(def) ? TargetKind::Builtin : TargetKind::Class;
    }
    if (Name const* name = cast<Name>(node)) {
        return TargetKind::Variable;
    }
    if (Module const* mod = cast<Module>(node)) {
        return TargetKind::Import;
    }
    return TargetKind::Unknown;
}

// the arguments of a call as written: the source text of the call minus its callee. The analyser
// fills in the default values of the call it checked (`f(1)` of `def f(a, b=1)` gains `b = 1`),
// so the arguments are read from the source, not from the tree
String call_arguments(ModuleSource const* source, Call* call) {
    if (source->text.empty() || call->lineno < 1 || int(source->lines.size()) < call->lineno) {
        return String();
    }
    String const& written_line = source->lines[call->lineno - 1];

    auto column = [&](int col) -> int {
        // the columns are byte columns of the line
        if (col < 0) {
            return -1;
        }
        return col > int(written_line.size()) ? int(written_line.size()) : col;
    };

    int begin = column(call->col_offset);
    int end   = call->end_col_offset.has_value() ? column(call->end_col_offset.value()) : -1;
    if (begin < 0 || end < 0 || end <= begin) {
        return String();
    }
    String written = written_line.substr(begin, end - begin);

    // the callee: the name, or the whole receiver of an attribute (`mod.k(...)`)
    // the callee, written as it is: the name, or the whole attribute (`mod.k`)
    String callee;
    if (Name* name = cast<Name>(call->func)) {
        callee = str(name->id);
    } else if (Attribute* attribute = cast<Attribute>(call->func)) {
        callee = str(attribute->value) + "." + str(attribute->attr);
    }
    if (callee.empty()) {
        return written;
    }
    std::size_t at = written.find(callee.c_str());
    if (at == String::npos) {
        return written;
    }
    return written.substr(at + callee.size());
}

// "def f(a, b=1, *args, c, **kw)": the header of a FunctionDef, without its body
String function_signature(FunctionDef* def) {
    StringStream ss;
    ss << (def->async ? "async def " : "def ") << str(def->name) << "(";

    Arguments const& args       = def->args;
    int const        positional = int(args.posonlyargs.size()) + int(args.args.size());
    int              offset     = int(args.defaults.size()) - positional;
    int              k          = 0;

    auto argument = [&](Arg const& arg, ExprNode* value, char const* prefix) {
        if (k > 0) {
            ss << ", ";
        }
        k += 1;
        if (prefix != nullptr) {
            ss << prefix;
        }
        ss << str(arg.arg);
        if (value != nullptr) {
            ss << " = " << str(value);
        }
    };

    for (Arg const& arg: args.posonlyargs) {
        int i = offset + k;
        argument(arg, i >= 0 && i < int(args.defaults.size()) ? args.defaults[i] : nullptr, nullptr);
    }
    for (Arg const& arg: args.args) {
        int i = offset + k;
        argument(arg, i >= 0 && i < int(args.defaults.size()) ? args.defaults[i] : nullptr, nullptr);
    }
    if (args.posonlyargs.size() > 0 && args.args.size() > 0) {
        ss << ", /";
        k += 1;
    }
    if (args.vararg.has_value()) {
        argument(args.vararg.value(), nullptr, "*");
    }
    if (!args.vararg.has_value() && args.kwonlyargs.size() > 0) {
        ss << (k > 0 ? ", " : "") << "*";
        k += 1;
    }
    for (std::size_t i = 0; i < args.kwonlyargs.size(); i++) {
        ExprNode* value = i < args.kw_defaults.size() ? args.kw_defaults[i] : nullptr;
        argument(args.kwonlyargs[i], value, nullptr);
    }
    if (args.kwarg.has_value()) {
        argument(args.kwarg.value(), nullptr, "**");
    }

    ss << ")";
    if (def->returns.has_value()) {
        ss << " -> " << str(def->returns.value());
    }
    return ss.str();
}

}  // namespace

// the walk that records the uses of the names and the call sites of one module. It is a
// comptime::Walk (src/comptime/walk.h): it recurses into every node by default, and it tells a
// target (an assignment, a `for`, a walrus: UseKind::Write) from an expression (UseKind::Read).
// BaseVisitor would need one method per node kind, TreeWalk copies the nodes it walks.
struct Indexer: comptime::Walk {
    SourceIndex&  index;
    ModuleSource* source;
    String        module;
    // the qualified name of the definition being walked ("C.m", "Outer.Inner.im", "<module>"):
    // the enclosing of a use is that, the key of the symbol table, so the callers and the callees
    // of a definition join on it
    String enclosing = "<module>";
    // the body of the function whose scope is being opened: `collect_bound` reads it
    Array<StmtNode*> pending_body;
    // the enclosing of the function / class whose body is being walked: the base walk calls
    // scope_begin() on it, and the enclosing of the uses of its body is that
    String pending_scope;
    // the names the scope being walked binds itself, innermost last: a local, a `for` target, an
    // `as` name. The analyser restores the module level bindings when it leaves a module, so the
    // binding it has for such a name is the one of the module: the use is left unresolved instead
    // of pointing at an unrelated global
    Array<Set<String>> bound;
    // the names of the innermost scope declared `global`: they name the module level binding, not
    // a local of the scope
    Set<String> globals;
    // the func of the calls being visited: the name of one is a Call use, not a Read
    Array<ExprNode*> callees;

    Indexer(SourceIndex& index, ModuleSource* source):
        index(index), source(source), module(source->name) {}

    // the text of a source line (1 based), empty when it could not be read
    String line(int lineno) {
        if (lineno < 1 || lineno > int(source->lines.size())) {
            index.notes.push_back(String(fmt::format("{}: the source line {} could not be read",
                                                     source->file, lineno)));
            return String();
        }
        return source->lines[lineno - 1];
    }

    // the scope binds the name `name` itself (a local, a `for` target, an `as` name)
    bool binds_self(StringRef const& name) const {
        String key = str(name);
        if (globals.count(key) > 0) {
            return false;
        }
        if (bound.empty()) {
            return false;
        }
        return bound.back().count(key) > 0;
    }

    // a `global` / `nonlocal` name: the base walk calls bind() on it with `declared`, and the
    // name it declares is the module level binding, not a local of the scope
    void bind(StringRef const& name, bool declared) override {
        if (declared) {
            globals.insert(str(name));
        }
    }

    // the body of a function / class starts: the enclosing of its uses is the one `stmt` set
    void scope_begin(Node*) override {
        enclosing = pending_scope;
    }

    // the names `body` binds, without going into a nested function or class (they are scopes of
    // their own): the target of an assignment, an augmented assignment, an annotation with a
    // value, a `for`, a `with ... as`, the `as` of an `except`, a `global` / `nonlocal` name.
    // A comprehension binds its own scope, which is not walked here
    static void binds_in(Array<StmtNode*> const& body, Set<String>& out) {
        for (StmtNode* stmt: body) {
            if (stmt == nullptr) {
                continue;
            }
            switch (stmt->kind) {
            case NodeKind::Global:
            case NodeKind::Nonlocal:
                for (Identifier& name: cast<Global>(stmt)->names) {
                    out.insert(str(name));
                }
                break;
            case NodeKind::Try: {
                Try* n = cast<Try>(stmt);
                binds_in(n->body, out);
                for (ExceptHandler& handler: n->handlers) {
                    if (handler.name.has_value()) {
                        out.insert(str(handler.name.value()));
                    }
                    binds_in(handler.body, out);
                }
                binds_in(n->orelse, out);
                binds_in(n->finalbody, out);
                continue;
            }
            case NodeKind::If: {
                If* n = cast<If>(stmt);
                binds_in(n->body, out);
                for (Array<StmtNode*> const& block: n->bodies) {
                    binds_in(block, out);
                }
                binds_in(n->orelse, out);
                continue;
            }
            case NodeKind::While: {
                While* n = cast<While>(stmt);
                binds_in(n->body, out);
                binds_in(n->orelse, out);
                continue;
            }
            case NodeKind::Inline: binds_in(cast<Inline>(stmt)->body, out); continue;
            default: break;
            }
            // the names of the targets: `SourceIndex::bound_names` collects them the same way
            Array<Node const*> names;
            if (Assign* assign = cast<Assign>(stmt)) {
                for (ExprNode* target: assign->targets) {
                    SourceIndex::bound_names(target, names);
                }
            } else if (AugAssign* aug = cast<AugAssign>(stmt)) {
                SourceIndex::bound_names(aug->target, names);
            } else if (AnnAssign* ann = cast<AnnAssign>(stmt)) {
                if (ann->value != nullptr) {
                    SourceIndex::bound_names(ann->target, names);
                }
            } else if (For* loop = cast<For>(stmt)) {
                SourceIndex::bound_names(loop->target, names);
            } else if (With* with = cast<With>(stmt)) {
                for (WithItem& item: with->items) {
                    if (item.optional_vars.has_value()) {
                        SourceIndex::bound_names(item.optional_vars.value(), names);
                    }
                }
            }
            for (Node const* name: names) {
                out.insert(str(cast<Name>(name)->id));
            }
        }
    }

    // the names a function binds itself, before its body is walked: the ones its body binds (the
    // walk does not see the targets of an assignment, a `for`, a `with ... as`)
    void collect_bound() {
        Set<String> names;
        binds_in(pending_body, names);
        bound.push_back(names);
        globals = Set<String>();
        pending_body.clear();
    }

    // the definition a name resolves to: the binding of the module the node belongs to, read
    // directly (`SemanticAnalyser::lookup` would write store_id / load_id). The builtins of
    // builtins.pyi are not in the bindings of the module: they are marked builtin and have no
    // file, the stub is shared by every analysis of the process
    //
    // A name the scope binds itself is not resolved: the analyser restores the module level
    // bindings when it leaves a module, so the binding it has for a local or a `for` target is
    // the one of the module -- a local of `f` is not the `x` of the module. The name it binds is
    // kept, it points at nothing
    Definition resolve(StringRef const& name) {
        Definition definition;
        definition.name = str(name);
        if (binds_self(name)) {
            return definition;
        }
        if (source->sema == nullptr) {
            return definition;
        }
        BindingEntry const* entry = source->sema->bindings.find(name);
        if (entry == nullptr || entry->value == nullptr) {
            return definition;
        }
        definition.node = entry->value;

        TargetKind kind = definition_kind(entry->value);

        // the definition of the name is the node that binds it: the one of the symbol table of
        // the module, when the name is one of its own. The value of a binding of a scope is what
        // the name holds (the value of the assignment, the Constant of `x = 1`), not the node
        // that binds it
        Definition own = index.symbol_of(source, str(name));
        if (own.resolved()) {
            definition.node = const_cast<Node*>(own.node);
            if (kind == TargetKind::Unknown) {
                kind = own.kind;
            }
        }
        // the name of the builtins of builtins.pyi: the stub is shared by every analysis of the
        // process, the name has no file of its own
        if (is_builtin_stub(definition.node)) {
            kind        = TargetKind::Builtin;
            definition.builtin = true;
            definition.file    = String();
            definition.module  = String();
        }
        definition.kind = kind;
        if (kind == TargetKind::Builtin) {
            definition.builtin = true;
        }
        if (FunctionDef const* def = cast<FunctionDef>(definition.node)) {
            definition.signature = function_signature(const_cast<FunctionDef*>(def));
        }
        if (Module const* mod = cast<Module>(entry->value)) {
            // the module the index loaded from its file, when it loaded it
            for (ModuleSource* other: index.modules()) {
                if (other->mod == mod) {
                    definition.file   = other->file;
                    definition.module = other->name;
                    break;
                }
            }
        }
        definition.range = Location::of(definition.node);
        if (definition.file.empty()) {
            definition.file   = source->file;
            definition.module = module;
        }
        return definition;
    }

    Use use_of(Node const* node, UseKind kind) {
        Use        use;
        use.kind      = kind;
        use.file      = source->file;
        use.module    = module;
        // the qualified name of the scope the use is in, the key of the symbol table
        use.enclosing = enclosing;
        use.range     = Location::of(node);
        use.node      = node;
        use.line      = line(use.range.lineno);
        return use;
    }

    // the definition of the callee of a call: the name it is, or the attribute of the receiver
    Definition callee_of(ExprNode* func) {
        if (Name* name = cast<Name>(func)) {
            Definition definition = resolve(name->id);
            if (definition.node == nullptr) {
                // the callee resolves to nothing: it keeps the name it was called by
                definition.kind = TargetKind::Unknown;
                if (definition.name.empty()) {
                    definition.name = str(name->id);
                }
            }
            return definition;
        }
        if (Attribute* attribute = cast<Attribute>(func)) {
            Definition definition;
            // the name of the attribute: it is the name a tool looks up even when nothing
            // resolves it
            definition.name = str(attribute->attr);
            definition.node = attribute;

            // `mod.k`, where the receiver is a name bound to a module by an import: the name is
            // looked up in the table of the module the index loaded itself, never in the modules of
            // the process wide ImportLib cache. It comes first: sema resolves `mod.k` of an
            // imported module to the definition of that module, and a name of a module is not an
            // attribute of the object sema typed the receiver as
            if (Name* receiver = cast<Name>(attribute->value)) {
                Definition bound = index.symbol_of(source, str(receiver->id));
                if (bound.kind == TargetKind::Import || bound.kind == TargetKind::NativeModule) {
                    Definition found =
                        index.module_attribute(module, str(receiver->id), str(attribute->attr));
                    // the name is not in the module: it is not resolved, whatever sema made of the
                    // attribute (a module has no attributes of its own)
                    if (found.node == nullptr || found.kind == TargetKind::Unknown) {
                        definition.node  = nullptr;
                        definition.kind  = TargetKind::Unknown;
                        return definition;
                    }
                    return found;
                }
            }

            // an attribute sema resolved: a method when the definition is a function
            if (attribute->resolved != nullptr && attribute->resolved->stmt != nullptr) {
                Node const* member = attribute->resolved->stmt;
                if (FunctionDef const* def = cast<FunctionDef>(member)) {
                    definition.kind      = TargetKind::Method;
                    definition.range     = Location::of(member);
                    definition.signature = function_signature(const_cast<FunctionDef*>(def));
                    if (is_builtin_stub(member)) {
                        definition.kind    = TargetKind::Builtin;
                        definition.builtin = true;
                    }
                    // the definition of the method in the symbol table, when the module it is in
                    // is loaded: "C.m", "Outer.Inner.im"
                    String key = index.symbol_key_of(member);
                    if (!key.empty()) {
                        definition.name = key;
                    }
                    if (definition.file.empty()) {
                        definition.file   = source->file;
                        definition.module = module;
                    }
                    return definition;
                }
                if (ClassDef const* def = cast<ClassDef>(member)) {
                    definition.kind    = is_builtin_stub(member) ? TargetKind::Builtin : TargetKind::Class;
                    definition.builtin = is_builtin_stub(member);
                    definition.range   = Location::of(member);
                    return definition;
                }
                // a data attribute of the class: it is read, it is not a method
                definition.kind  = TargetKind::Unknown;
                definition.range = Location::of(member);
                return definition;
            }

            // nothing resolved the attribute: it keeps its name, it points at nothing
            definition.node = nullptr;
            definition.kind = TargetKind::Unknown;
            return definition;
        }
        return Definition();
    }

    // the arguments of a call as written (see `call_arguments`)
    String arguments_of(Call* call) { return call_arguments(source, call); }

    void expr(ExprNode*& slot) override {
        if (slot == nullptr) {
            return;
        }
        if (Call* call = cast<Call>(slot)) {
            CallSite site;
            site.site      = use_of(call, UseKind::Call);
            site.callee    = callee_of(call->func);
            site.arguments = arguments_of(call);
            site.variadic  = !call->varargs.empty() ||
                             std::any_of(call->keywords.begin(),
                                         call->keywords.end(),
                                         [](Keyword const& kw) { return !bool(kw.arg); });
            index.calls_.push_back(site);

            callees.push_back(call->func);
            ExprNode* func = call->func;
            expr(func);
            callees.pop_back();
            exprs(call->args);
            for (Keyword& keyword: call->keywords) {
                expr(keyword.value);
            }
            exprs(call->varargs);
            return;
        }
        if (Name* name = cast<Name>(slot)) {
            // the context sema leaves on a name is not its use: it stores the value it supplied
            // for a default into the argument of a call it checked, and it leaves the target of
            // `alias = f` as `Load` (it binds the name instead of storing to it). A name is read
            // or it is the func of a call: the targets are told apart by `target`, which the walk
            // calls for every assignment, `for`, `with`, annotation and walrus target
            UseKind kind;
            if (is_call_target(slot)) {
                kind = UseKind::Call;
            } else {
                kind = UseKind::Read;
            }
            Use        use = use_of(name, kind);
            use.target     = resolve(name->id);
            use.resolved         = use.target.node != nullptr;
            if (use.target.name.empty()) {
                use.target.name = str(name->id);
            }
            index.uses_.push_back(use);
            children(slot);
            return;
        }
        if (Attribute* attribute = cast<Attribute>(slot)) {
            UseKind kind;
            if (is_call_target(slot)) {
                kind = UseKind::Call;
            } else {
                kind = attribute->ctx == ExprContext::Load ? UseKind::Read : UseKind::Write;
            }
            Use        use = use_of(attribute, kind);
            use.target     = callee_of(attribute);
            use.resolved         = use.target.node != nullptr;
            index.uses_.push_back(use);
            children(slot);
            return;
        }
        children(slot);
    }

    void target(ExprNode*& slot) override {
        if (slot == nullptr) {
            return;
        }
        if (Name* name = cast<Name>(slot)) {
            Use        use = use_of(name, UseKind::Write);
            use.target     = resolve(name->id);
            use.resolved         = use.target.node != nullptr;
            if (use.target.name.empty()) {
                use.target.name = str(name->id);
            }
            index.uses_.push_back(use);
            children(slot);
            return;
        }
        if (Attribute* attribute = cast<Attribute>(slot)) {
            Use        use = use_of(attribute, UseKind::Write);
            use.target     = callee_of(attribute);
            use.resolved         = use.target.node != nullptr;
            index.uses_.push_back(use);
        }
        // a tuple / list target, a starred target and a subscript target bind (or load) the names
        // inside them: they are targets too
        if (TupleExpr* tuple = cast<TupleExpr>(slot)) {
            for (ExprNode*& elt: tuple->elts) {
                target(elt);
            }
            return;
        }
        if (ListExpr* list = cast<ListExpr>(slot)) {
            for (ExprNode*& elt: list->elts) {
                target(elt);
            }
            return;
        }
        if (Starred* starred = cast<Starred>(slot)) {
            target(starred->value);
            return;
        }
        if (Subscript* subscript = cast<Subscript>(slot)) {
            expr(subscript->value);
            expr(subscript->slice);
            return;
        }
        children(slot);
    }

    void stmt(StmtNode* stmt) override {
        if (stmt == nullptr) {
            return;
        }
        if (FunctionDef* def = cast<FunctionDef>(stmt)) {
            String previous = enclosing;
            enclosing         = str(def->name);
            source->enclosing[def] = enclosing;
            // the names the function binds itself: the ones its body binds (`collect_bound`
            // collects them before the body is walked, the walk does not see the targets of an
            // assignment), less the ones it declares `global`
            pending_body  = def->body;
            pending_scope = enclosing;
            collect_bound();
            comptime::Walk::stmt(stmt);
            pending_scope.clear();
            Set<String> names = bound.back();
            for (String const& name: globals) {
                names.erase(name);
            }
            bound.back() = names;
            bound.pop_back();
            enclosing = previous;
            return;
        }
        if (ClassDef* def = cast<ClassDef>(stmt)) {
            String previous = enclosing;
            String name     = enclosing == "<module>" ? str(def->name)
                                                     : enclosing + "." + str(def->name);
            source->enclosing[def] = name;
            // the bases, the keywords and the decorators of the class are evaluated in the scope
            // around it: the enclosing definition of their uses is the one around the class
            for (Decorator& deco: def->decorator_list) {
                expr(deco.expr);
            }
            exprs(def->bases);
            for (Keyword& keyword: def->keywords) {
                expr(keyword.value);
            }
            // the members are walked by `stmt` with that prefix, so a nested class gets its own
            // prefix
            enclosing = name;
            for (StmtNode* member: def->body) {
                if (FunctionDef* method = cast<FunctionDef>(member)) {
                    String outer = enclosing;
                    enclosing    = name + "." + str(method->name);
                    source->enclosing[method] = enclosing;
                    // the base walk opens the scope of the method with the bare name of it: the
                    // enclosing of its uses is the qualified one
                    pending_scope = enclosing;
                    comptime::Walk::stmt(member);
                    pending_scope.clear();
                    enclosing = outer;
                    continue;
                }
                // a member that is not a method: the base walk opens no scope of its own, so the
                // enclosing of its uses is the class
                pending_scope = name;
                source->enclosing[member] = name;
                comptime::Walk::stmt(member);
                pending_scope.clear();
            }
            enclosing = previous;
            return;
        }
        if (Import* import = cast<Import>(stmt)) {
            for (Alias const& alias: import->names) {
                Use              use = use_of(import, UseKind::Import);
                use.target.kind      = TargetKind::Import;
                use.target.name      = str(alias.name);
                use.target.file      = source->file;
                use.target.module    = module;
                use.target.range     = Location::of(static_cast<Node const*>(import));
                use.target.node      = import;
                index.uses_.push_back(use);
            }
            return;
        }
        if (ImportFrom* from = cast<ImportFrom>(stmt)) {
            // the names the statement binds: `from m import k as j` binds j, `from . import x`
            // binds x (the module of a relative import is its own prefix)
            String module = from->module.has_value() ? str(from->module.value())
                                                     : (from->level.has_value()
                                                            ? String(from->level.value(), '.')
                                                            : String());
            for (Alias const& alias: from->names) {
                Use              use = use_of(from, UseKind::Import);
                use.target.kind      = TargetKind::Import;
                use.target.name      = alias.asname.has_value() ? str(alias.asname.value())
                                                                : str(alias.name);
                use.target.file      = source->file;
                use.target.module    = module;
                use.target.range     = Location::of(static_cast<Node const*>(from));
                use.target.node      = from;
                index.uses_.push_back(use);
            }
            return;
        }
        source->enclosing[stmt] = enclosing;
        comptime::Walk::stmt(stmt);
    }

    // the slot is the func of a call being visited: the name of one is a Call use
    bool is_call_target(ExprNode* slot) {
        for (ExprNode* callee: callees) {
            if (callee == slot) {
                return true;
            }
        }
        return false;
    }

};

Location Location::of(CommonAttributes const* node) {
    Location        location;
    DiagnosticRange range = DiagnosticRange::of(node);
    location.lineno         = range.lineno;
    location.col_offset     = range.col_offset;
    location.end_lineno     = range.end_lineno;
    location.end_col_offset = range.end_col_offset;
    return location;
}

Location Location::of(Node const* node) { return of(DiagnosticRange::attributes(node)); }

SourceIndex::SourceIndex(): imports(std::make_unique<ImportLib>()) {}

SourceIndex::~SourceIndex() {
    // the analysers first: they refer to the nodes of the modules
    for (ModuleSource* source: modules_) {
        delete source->sema;
        source->sema = nullptr;
    }
    // the import library of the index goes first: it holds the modules it parsed, and those are
    // the ModuleSource objects freed below (it does not free them: the index owns them)
    imports.reset();
    for (ModuleSource* source: modules_) {
        delete source->mod;
        delete source->lex;
        delete source->buf;
        delete source;
    }
    modules_.clear();
}

ModuleSource* SourceIndex::load(String file, String name) {
    ModuleSource* source = new ModuleSource();
    source->file         = file;
    source->name         = name;

    try {
        source->buf = new FileBuffer(file);
    } catch (...) {
        // the file does not exist (FileError): the module is not loaded
        delete source;
        return nullptr;
    }

    source->lex = new Lexer(*source->buf);
    Parser      parser(*source->lex);

    source->mod = parser.parse_module();
    for (Diagnostic const& diagnostic: parser.diagnostics()) {
        diagnostics_.push_back(diagnostic);
    }
    source->error = source->mod == nullptr || !parser.get_errors().empty();

    if (source->mod != nullptr) {
        source->sema = new SemanticAnalyser(imports.get());
        try {
            source->sema->exec(source->mod, 0);
        } catch (...) {
            // a module nested too deeply, an internal error: the index of it stays partial
            source->error = true;
        }
        for (Diagnostic const& diagnostic: source->sema->diagnostics(source->lex)) {
            diagnostics_.push_back(diagnostic);
        }
        if (source->sema->has_errors()) {
            source->error = true;
        }

        // the text of every line of the file: `Use::line` and `CallSite::arguments` read it
        // without lexing the file again, and the arguments as written are the source text of the
        // call (the analyser fills in the defaults of the call it checked). The lexer keeps only
        // the lines it consumed, so the source is read once more here, the way the lexer reads it
        // (the same file: one that could not be read here could not be parsed either)
        String code;
        {
            std::FILE* f = std::fopen(file.c_str(), "rb");
            if (f != nullptr) {
                char         buffer[4096];
                std::size_t  got = 0;
                while ((got = std::fread(buffer, 1, sizeof(buffer), f)) > 0) {
                    code.append(buffer, got);
                }
                std::fclose(f);
            }
        }
        source->text = universal_newlines(code);
        String       line;
        for (std::size_t i = 0; i < source->text.size(); i++) {
            if (source->text[i] == '\n') {
                source->lines.push_back(line);
                line.clear();
            } else {
                line.push_back(source->text[i]);
            }
        }
        if (!line.empty()) {
            source->lines.push_back(line);
        }
    }

    modules_.push_back(source);
    return source;
}

ModuleSource* SourceIndex::module_of(String const& file) const {
    for (ModuleSource* source: modules_) {
        if (source->file == file) {
            return source;
        }
    }
    return nullptr;
}

// the module the index loaded under the name `name` ("" for the entry file): the name an import
// gives, not the path it was looked up in
ModuleSource* SourceIndex::module_of_name(String const& name) const {
    for (ModuleSource* source: modules_) {
        if (source->name == name) {
            return source;
        }
    }
    return nullptr;
}

ModuleSource* SourceIndex::module_bound_to(String const& name, String const& from) const {
    auto entry = definitions.find(symbol_key(from, name));
    if (entry == definitions.end() || entry->second.kind != TargetKind::Import) {
        return nullptr;
    }
    // the module sema bound the name to (the value of its binding), the file of the module the
    // index loaded it from
    Module* mod = entry->second.bound;
    if (mod == nullptr) {
        return nullptr;
    }
    for (ModuleSource* source: modules_) {
        if (source->mod == mod) {
            return source;
        }
    }
    return nullptr;
}

bool SourceIndex::load_imports() {
    // the notes recorded by the calls of load_imports so far: a module already walked is not
    // walked again, so a second call records the same notes and no more
    notes.erase(std::remove_if(notes.begin(),
                               notes.end(),
                               [this](String const& note) {
                                   return std::find(import_notes.begin(), import_notes.end(), note) !=
                                          import_notes.end();
                               }),
                notes.end());

    String entry_dir = entry_directory(*this);

    // the modules already loaded, by the file they were loaded from
    Dict<String, ModuleSource*> loaded;
    for (ModuleSource* source: modules_) {
        loaded[source->file] = source;
    }
    // the modules the index does not load (a native module, a module without a file)
    Dict<String, bool> skipped;

    bool   complete = true;
    // the modules to walk, with the depth of the import they were loaded by: a cycle or a diamond
    // loads a module once, an import deeper than MAX_IMPORT_DEPTH is not followed
    Array<std::pair<ModuleSource*, int>> queue;
    for (ModuleSource* source: modules_) {
        queue.push_back({source, 0});
    }
    std::size_t head = 0;

    while (head < queue.size()) {
        ModuleSource* source = queue[head++].first;
        int           depth  = queue[head - 1].second;
        if (source->mod == nullptr) {
            continue;
        }

        Array<std::pair<ModuleSource*, int>> next;

        auto record = [&](String const& module) {
            if (skipped.find(module) != skipped.end()) {
                return;
            }
            if (is_runtime_module(module)) {
                skipped[module] = true;
                String note     = source->file + ": `" + module + "` is provided by the runtime (no source)";
                notes.push_back(note);
                import_notes.push_back(note);
                return;
            }

            String path = resolve_module(*this, module, entry_dir);
            if (path.empty() || loaded.find(path) != loaded.end()) {
                if (path.empty()) {
                    skipped[module] = true;
                    complete        = false;
                    String note     = source->file + ": `" + module + "` was not found";
                    notes.push_back(note);
                    import_notes.push_back(note);
                }
                return;
            }
            if (depth >= MAX_IMPORT_DEPTH) {
                skipped[module] = true;
                complete        = false;
                String note     = source->file + ": `" + module + "` is imported too deeply";
                notes.push_back(note);
                import_notes.push_back(note);
                return;
            }
            ModuleSource* imported = load(path, module);
            if (imported == nullptr) {
                skipped[module] = true;
                complete        = false;
                String note     = source->file + ": `" + module + "` was not found";
                notes.push_back(note);
                import_notes.push_back(note);
                return;
            }
            loaded[path] = imported;
            next.push_back({imported, depth + 1});
        };

        // the imports of every statement of the module: the ones inside an `if`, a `try` or a
        // function are followed too
        struct FindImports: comptime::Walk {
            Array<StmtNode*> found;
            void stmt(StmtNode* stmt) override {
                if (Import* import = cast<Import>(stmt)) {
                    found.push_back(import);
                } else if (ImportFrom* from = cast<ImportFrom>(stmt)) {
                    found.push_back(from);
                }
                comptime::Walk::stmt(stmt);
            }
        };
        FindImports found;
        found.body(source->mod->body);

        for (StmtNode* stmt: found.found) {
            if (Import* import = cast<Import>(stmt)) {
                for (Alias const& alias: import->names) {
                    record(str(alias.name));
                }
            } else if (ImportFrom* from = cast<ImportFrom>(stmt)) {
                if (from->level.has_value() && from->level.value() > 0) {
                    // a relative import: sema does not resolve it either
                    complete = false;
                    String note = source->file + ": the relative import was not resolved";
                    notes.push_back(note);
                    import_notes.push_back(note);
                    continue;
                }
                if (!from->module.has_value()) {
                    continue;
                }
                record(str(from->module.value()));
            }
        }

        for (auto const& imported: next) {
            queue.push_back(imported);
        }
    }

    return complete;
}

void SourceIndex::build() {
    definitions.clear();

    for (ModuleSource* source: modules_) {
        if (source->mod == nullptr || source->sema == nullptr) {
            continue;
        }
        Bindings& bindings = const_cast<Bindings&>(source->sema->bindings);

        // the imports: the module they bind (or the names they bind), in the order of the source.
        // The ones nested in an `if`, a `try` or a function are bound too: they bind their name
        // in the module
        struct FindImports: comptime::Walk {
            Array<StmtNode*> found;
            void stmt(StmtNode* stmt) override {
                if (Import* import = cast<Import>(stmt)) {
                    found.push_back(import);
                } else if (ImportFrom* from = cast<ImportFrom>(stmt)) {
                    found.push_back(from);
                }
                comptime::Walk::stmt(stmt);
            }
        };
        FindImports found;
        found.body(source->mod->body);

        for (StmtNode* stmt: found.found) {
            if (Import* import = cast<Import>(stmt)) {
                for (Alias const& alias: import->names) {
                    String full  = str(alias.name);
                    String bound = alias.asname.has_value()
                                       ? str(alias.asname.value())
                                       : full.substr(0, full.find('.'));
                    BindingEntry const* entry = bindings.find(alias.name);
                    Definition definition;
                    definition.name   = bound;
                    definition.file   = source->file;
                    definition.module = source->name;
                    definition.range  = Location::of(static_cast<Node const*>(stmt));
                    definition.node   = entry != nullptr ? entry->value
                                                        : const_cast<Node*>(
                                                              static_cast<Node const*>(stmt));
                    // the module the index loaded under that name: sema has no search path, `import
                    // mod` of a file next to the entry one is a ModuleNotFoundError for it. The
                    // file is the one the index looked the module up in, so an attribute of the
                    // module resolves even when sema bound the name to another module
                    ModuleSource* loaded = module_of_name(full);
                    definition.bound     = loaded != nullptr ? loaded->mod : nullptr;
                    if (loaded == nullptr) {
                        String path = resolve_module(*this, full, entry_directory(*this));
                        loaded      = module_of(path.empty() ? full : path);
                    }
                    if (loaded != nullptr) {
                        definition.file = loaded->file;
                    }
                    // a module the runtime provides has no source the index could read: it is a
                    // native module, the others are imports of a module with a file
                    definition.native  = is_runtime_module(full);
                    definition.kind    = definition.native ? TargetKind::NativeModule
                                                           : TargetKind::Import;
                    definition.builtin = definition.native;
                    definitions[symbol_key(source->name, bound)] = definition;
                }
            } else if (ImportFrom* from = cast<ImportFrom>(stmt)) {
                if (!from->module.has_value()) {
                    continue;
                }
                String module = str(from->module.value());
                for (Alias const& alias: from->names) {
                    String bound =
                        alias.asname.has_value() ? str(alias.asname.value()) : str(alias.name);
                    // `from mod import k`: the name sema bound to is `k` of the module `mod`
                    ModuleSource* imported = module_of_name(module);
                    Definition definition;
                    definition.kind    = TargetKind::Import;
                    definition.name    = bound;
                    definition.file    = source->file;
                    definition.module  = source->name;
                    definition.range   = Location::of(static_cast<Node const*>(stmt));
                    definition.node    = const_cast<Node*>(static_cast<Node const*>(stmt));
                    definition.bound   = imported != nullptr ? imported->mod : nullptr;
                    definition.native  = is_runtime_module(module);
                    definition.builtin = definition.native;
                    definitions[symbol_key(source->name, bound)] = definition;
                }
            }
        }

        // the names the module binds: the definitions of the module. The analyser starts every
        // module at `module_start` (the bindings before it are the builtin types and the
        // declarations of builtins.pyi, not the names of this module), but it restores that mark
        // when it leaves the module, so the names of the module are the ones its own statements
        // bind: the module level bindings of the source, in the order of the source. A name bound
        // inside a function, a class or an `if` is not a name of the module and is not in the
        // table
        for (StmtNode* stmt: source->mod->body) {
            // the definition of a name is the node that binds it: the FunctionDef / ClassDef of a
            // definition, the Name of an assignment target. Every target of an assignment and
            // every element of a tuple / list / starred target is bound
            Array<Node const*> values;
            if (FunctionDef* def = cast<FunctionDef>(stmt)) {
                values.push_back(def);
            } else if (ClassDef* def = cast<ClassDef>(stmt)) {
                values.push_back(def);
            } else if (Assign* assign = cast<Assign>(stmt)) {
                for (ExprNode* target: assign->targets) {
                    bound_names(target, values);
                }
            } else if (AnnAssign* ann = cast<AnnAssign>(stmt)) {
                bound_names(ann->target, values);
            }
            // the imports are handled by the loop above

            for (Node const* value: values) {
                Definition definition;
                definition.name   = str(binding_name(value));
                if (definition.name.empty()) {
                    continue;
                }
                definition.file   = source->file;
                definition.module = source->name;
                // the definition of the name is the node that binds it: the FunctionDef /
                // ClassDef of a definition, the Name of an assignment target -- not the value the
                // analyser binds the name to (the Constant of `x = 1`), which is where a
                // go-to-definition would land
                definition.node = const_cast<Node*>(value);

                if (FunctionDef const* def = cast<FunctionDef>(value)) {
                    definition.kind      = TargetKind::Function;
                    definition.signature = function_signature(const_cast<FunctionDef*>(def));
                } else if (ClassDef const* def = cast<ClassDef>(value)) {
                    definition.kind = TargetKind::Class;
                } else {
                    definition.kind = TargetKind::Variable;
                }
                definition.range = Location::of(definition.node);

                String key = symbol_key(source->name, definition.name);
                definitions[key] = definition;
            }
        }

        // the methods of the classes of the module: "C.m", and "Outer.Inner.m" for a nested class
        collect_methods(source, source->mod->body, "");
    }

    // the table the other way round (the definition node -> its key), rebuilt from scratch: the
    // walk of collect() looks a definition up by its node, once per method call
    key_of_node.clear();
    for (auto const& entry: definitions) {
        if (entry.second.node != nullptr) {
            key_of_node[entry.second.node] = entry.first;
        }
    }
}

// the names an assignment target binds: the name of a Name, every element of a tuple / list, the
// value of a starred target
void SourceIndex::bound_names(ExprNode* target, Array<Node const*>& out) {
    if (target == nullptr) {
        return;
    }
    if (Name const* name = cast<Name>(target)) {
        out.push_back(name);
        return;
    }
    if (TupleExpr const* tuple = cast<TupleExpr>(target)) {
        for (ExprNode* elt: tuple->elts) {
            bound_names(elt, out);
        }
        return;
    }
    if (ListExpr const* list = cast<ListExpr>(target)) {
        for (ExprNode* elt: list->elts) {
            bound_names(elt, out);
        }
        return;
    }
    if (Starred const* starred = cast<Starred>(target)) {
        bound_names(starred->value, out);
        return;
    }
    if (Subscript const* subscript = cast<Subscript>(target)) {
        bound_names(subscript->value, out);
    }
}

// the functions of a class body are methods: "C.m" in the symbol table of the module, recursing
// into the body of the class so a nested class is "Outer.Inner.m"
void SourceIndex::collect_methods(ModuleSource* source, Array<StmtNode*> const& body,
                                  String const& prefix) {
    if (source->mod == nullptr || source->sema == nullptr) {
        return;
    }

    for (StmtNode* stmt: body) {
        if (ClassDef* cls = cast<ClassDef>(stmt)) {
            String name = prefix.empty() ? str(cls->name) : prefix + "." + str(cls->name);
            for (StmtNode* member: cls->body) {
                if (FunctionDef* def = cast<FunctionDef>(member)) {
                    Definition definition;
                    definition.kind      = TargetKind::Method;
                    definition.name      = name + "." + str(def->name);
                    definition.file      = source->file;
                    definition.module    = source->name;
                    definition.range     = Location::of(static_cast<Node const*>(def));
                    definition.signature = function_signature(def);
                    definition.node      = def;
                    definitions[symbol_key(source->name, definition.name)] = definition;
                }
            }
            collect_methods(source, cls->body, name);
        }
    }
}

void SourceIndex::collect() {
    uses_.clear();
    calls_.clear();

    for (ModuleSource* source: modules_) {
        if (source->mod == nullptr) {
            continue;
        }
        Indexer indexer(*this, source);
        indexer.body(source->mod->body);
    }
}

Array<String> SourceIndex::unresolved_notes() const { return notes; }

Definition SourceIndex::symbol_of(ModuleSource const* source, String const& name) const {
    auto entry = definitions.find(symbol_key(source->name, name));
    return entry == definitions.end() ? Definition() : entry->second;
}

Array<Definition> SourceIndex::find(String const& name) const {
    Array<Definition> found;
    for (auto const& entry: definitions) {
        if (entry.second.name == name) {
            found.push_back(entry.second);
        }
    }
    return found;
}

// the definition `name` has in the module `from` binds the name `receiver` to: the table of the
// module the index loaded itself (never the modules of the process wide ImportLib cache). The
// `node` of the definition is set only when the name is found
Definition SourceIndex::module_attribute(String const& from, String const& receiver,
                                         String const& name) const {
    Definition definition;
    definition.name = name;

    ModuleSource* loaded = module_of(receiver);
    if (loaded == nullptr) {
        // the name sema bound the receiver to: the module the index loaded under it
        // (`import shadowed as sh`: sema binds sh, the index loaded shadowed.py). The file of the
        // definition is the file of the module sema bound the name to, when the index loaded it
        auto entry = definitions.find(symbol_key(from, receiver));
        if (entry == definitions.end() || entry->second.kind != TargetKind::Import) {
            return definition;
        }
        loaded = module_of(entry->second.file);
        if (loaded == nullptr) {
            loaded = module_of_name(entry->second.name.empty() ? receiver : entry->second.name);
        }
    }
    if (loaded == nullptr) {
        return definition;
    }

    Definition found = symbol_of(loaded, name);
    if (found.node == nullptr) {
        return definition;
    }
    found.name = name;
    return found;
}

}  // namespace tooling
}  // namespace lython