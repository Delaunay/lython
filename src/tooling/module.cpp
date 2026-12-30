#include "tooling/module.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

#include "comptime/walk.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

namespace lython {
namespace tooling {

// the arguments of a call as written, for CallSite::arguments (defined below)
String call_arguments(Call* call);
// the definition `name` has in the module sema bound `receiver` to (an imported module), it reads
// the table of the index (defined below)
Definition module_attribute(SourceIndex const& index, StringRef const& receiver, String const& name);

namespace {

// a module the runtime provides without a source the index could read: a native module
// (`import sys`), a frozen one, or a module of the standard library directory
bool is_runtime_module(String const& name) { return rvm::provides_module(name.c_str()); }

// the file a module is looked up in, the way ImportLib does it (the directory of the entry file
// first, then the import paths): empty when there is no such file
String resolve_module(String const& module, String const& entry_dir) {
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
    for (String const& path: ImportLib::instance()->paths()) {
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
    // the enclosing definition of the statement being walked, "<module>" at the top level
    String enclosing = "<module>";
    // the func of the calls being visited: the name of one is a Call use, not a Read
    Array<ExprNode*> callees;
    // the arguments of the calls being visited: their context is the value sema supplied
    Array<ExprNode*> arguments;
    // the statements walked so far, in order: a name of one is a Call use when it is the func of
    // the call that statement is (the walk visits the func after the call itself)
    Array<StmtNode*> seen;
    // the expressions walked so far, in order: a walrus is seen before its target
    Array<ExprNode*> seen_exprs;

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

    // the definition a name resolves to: the binding of the module the node belongs to, read
    // directly (`SemanticAnalyser::lookup` would write store_id / load_id)
    Definition resolve(StringRef const& name) {
        Definition definition;
        if (source->sema == nullptr) {
            return definition;
        }
        BindingEntry const* entry = source->sema->bindings.find(name);
        if (entry == nullptr || entry->value == nullptr) {
            return definition;
        }

        definition.name = str(name);
        definition.node = entry->value;
        if (FunctionDef* def = cast<FunctionDef>(entry->value)) {
            definition.kind      = TargetKind::Function;
            definition.signature = function_signature(def);
            definition.range     = Location::of(static_cast<Node const*>(def));
        } else if (ClassDef* def = cast<ClassDef>(entry->value)) {
            definition.kind  = TargetKind::Class;
            definition.range = Location::of(static_cast<Node const*>(def));
        } else if (Name* target = cast<Name>(entry->value)) {
            definition.kind  = TargetKind::Variable;
            definition.range = Location::of(static_cast<Node const*>(target));
        } else if (Module* mod = cast<Module>(entry->value)) {
            definition.kind = TargetKind::Import;
            // the module the index loaded from its file, when it loaded it
            for (ModuleSource* other: index.modules()) {
                if (other->mod == mod) {
                    definition.file   = other->file;
                    definition.module = other->name;
                    break;
                }
            }
        } else {
            definition.kind = TargetKind::Unknown;
        }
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
        use.enclosing = enclosing;
        use.range     = Location::of(node);
        use.node      = node;
        use.line      = line(use.range.lineno);
        return use;
    }

    // the definition of the callee of a call: the name it is, or the attribute of the receiver
    Definition callee_of(ExprNode* func) {
        if (Name* name = cast<Name>(func)) {
            return resolve(name->id);
        }
        if (Attribute* attribute = cast<Attribute>(func)) {
            Definition definition;
            definition.name = str(attribute->attr);
            definition.node = attribute;
            if (attribute->resolved != nullptr && attribute->resolved->stmt != nullptr) {
                definition.kind  = TargetKind::Method;
                definition.range = Location::of(static_cast<Node const*>(attribute->resolved->stmt));
                if (FunctionDef* def = cast<FunctionDef>(attribute->resolved->stmt)) {
                    definition.signature = function_signature(def);
                }
                return definition;
            }
            // `mod.k`: the name of the module of the receiver, looked up in the table of the
            // module sema bound it to (the module of the process wide ImportLib cache: its own
            // bindings, read only)
            if (Name* receiver = cast<Name>(attribute->value)) {
                Definition found = module_attribute(index, receiver->id, str(attribute->attr));
                if (found.node != nullptr) {
                    return found;
                }
            }
            definition.kind = TargetKind::Unknown;
            return definition;
        }
        return Definition();
    }

    void expr(ExprNode*& slot) override {
        if (slot == nullptr) {
            return;
        }
        seen_exprs.push_back(slot);
        if (Call* call = cast<Call>(slot)) {
            CallSite site;
            site.site      = use_of(call, UseKind::Call);
            site.callee    = callee_of(call->func);
            // the arguments as written
            site.arguments = call_arguments(call);
            site.variadic  = !call->varargs.empty() ||
                             std::any_of(call->keywords.begin(),
                                         call->keywords.end(),
                                         [](Keyword const& kw) { return !bool(kw.arg); });
            index.calls_.push_back(site);

            callees.push_back(call->func);
            ExprNode* func = call->func;
            expr(func);
            callees.pop_back();
            for (ExprNode* argument: call->args) {
                arguments.push_back(argument);
            }
            exprs(call->args);
            arguments.resize(arguments.size() - call->args.size());
            for (Keyword& keyword: call->keywords) {
                expr(keyword.value);
            }
            exprs(call->varargs);
            return;
        }
        if (Name* name = cast<Name>(slot)) {
            // the context sema leaves on a name is not its use: it stores the value it supplied
            // for a default into the argument of a call it checked, and it leaves the target of
            // `alias = f` as `Load` (it binds the name instead of storing to it). The walk tells
            // them apart by their position in the tree
            UseKind kind;
            if (is_call_target(slot)) {
                kind = UseKind::Call;
            } else if (is_target(slot)) {
                kind = UseKind::Write;
            } else if (name->ctx == ExprContext::Store) {
                kind = UseKind::Write;
            } else if (is_argument(slot)) {
                kind = UseKind::Read;
            } else if (!seen_exprs.empty() && seen_exprs.back() == slot) {
                // the target of an assignment: the walk visits the value before the targets
                kind = UseKind::Write;
            } else {
                kind = UseKind::Read;
            }
            Use            use = use_of(name, kind);
            use.target           = resolve(name->id);
            use.resolved         = use.target.node != nullptr;
            index.uses_.push_back(use);
            children(slot);
            return;
        }
        if (Attribute* attribute = cast<Attribute>(slot)) {
            UseKind kind;
            if (is_call_target(slot)) {
                kind = UseKind::Call;
            } else if (is_target(slot)) {
                kind = UseKind::Write;
            } else {
                kind = attribute->ctx == ExprContext::Load ? UseKind::Read : UseKind::Write;
            }
            Use            use = use_of(attribute, kind);
            use.target           = callee_of(attribute);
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
            Use            use = use_of(name, UseKind::Write);
            use.target           = resolve(name->id);
            use.resolved         = use.target.node != nullptr;
            index.uses_.push_back(use);
            children(slot);
            return;
        }
        if (Attribute* attribute = cast<Attribute>(slot)) {
            Use            use = use_of(attribute, UseKind::Write);
            use.target           = callee_of(attribute);
            use.resolved         = use.target.node != nullptr;
            index.uses_.push_back(use);
        }
        children(slot);
    }

    void stmt(StmtNode* stmt) override {
        if (stmt == nullptr) {
            return;
        }
        // the statements walked so far: the walk visits the value of an assignment before its
        // targets, the func of a call before its arguments
        seen.push_back(stmt);
        if (FunctionDef* def = cast<FunctionDef>(stmt)) {
            String previous = enclosing;
            enclosing             = str(def->name);
            source->enclosing[def] = enclosing;
            comptime::Walk::stmt(stmt);
            enclosing             = previous;
            return;
        }
        if (ClassDef* def = cast<ClassDef>(stmt)) {
            String previous = enclosing;
            String name     = enclosing == "<module>" ? str(def->name)
                                                     : enclosing + "." + str(def->name);
            source->enclosing[def] = name;
            // the uses of the body are "C.m": the walk visits the body before the name of the
            // class itself, so the name of the class is joined to the one of the method
            enclosing = name;
            for (StmtNode* member: def->body) {
                if (FunctionDef* method = cast<FunctionDef>(member)) {
                    String outer = enclosing;
                    enclosing    = name + "." + str(method->name);
                    source->enclosing[method] = enclosing;
                    comptime::Walk::stmt(member);
                    enclosing = outer;
                    continue;
                }
                source->enclosing[member] = name;
                comptime::Walk::stmt(member);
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
            Use              use = use_of(from, UseKind::Import);
            use.target.kind      = TargetKind::Import;
            use.target.name      = from->module.has_value() ? str(from->module.value()) : String();
            use.target.file      = source->file;
            use.target.module    = module;
            use.target.range     = Location::of(static_cast<Node const*>(from));
            use.target.node      = from;
            index.uses_.push_back(use);
            return;
        }
        source->enclosing[stmt] = enclosing;
        comptime::Walk::stmt(stmt);
    }

    // the slot is an argument of a call being visited: the analyser leaves the `Load` context of
    // the argument of a call it checked as the value it supplied for a default (`f(1)` of
    // `def f(a, b=1)` gains the `b=1`), so the context of an argument is not its use
    bool is_argument(ExprNode* slot) {
        for (ExprNode* argument: arguments) {
            if (argument == slot) {
                return true;
            }
        }
        return false;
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

    // the slot is the target of an assignment, an annotation, a `for`, a walrus or a `with`: the
    // walk visits the value of those before the target, and the analyser does not set the context
    // of the target of a plain assignment, so the walk decides
    bool is_target(ExprNode* slot) {
        for (ExprNode* value: seen_exprs) {
            if (NamedExpr* walrus = cast<NamedExpr>(value)) {
                if (walrus->target == slot) {
                    return true;
                }
            }
        }
        for (StmtNode* stmt: seen) {
            if (Assign* assign = cast<Assign>(stmt)) {
                for (ExprNode*& t: assign->targets) {
                    if (t == slot) {
                        return true;
                    }
                }
            } else if (AnnAssign* ann = cast<AnnAssign>(stmt)) {
                if (ann->target == slot) {
                    return true;
                }
            } else if (For* loop = cast<For>(stmt)) {
                if (loop->target == slot) {
                    return true;
                }
            } else if (AugAssign* aug = cast<AugAssign>(stmt)) {
                if (aug->target == slot) {
                    return true;
                }
            }
        }
        return false;
    }

    // the target of an assignment: the walk visits the value of the statement before its targets
    void record_target(ExprNode* slot) {
        if (Name* name = cast<Name>(slot)) {
            Use            use = use_of(name, UseKind::Write);
            use.target           = resolve(name->id);
            use.resolved         = use.target.node != nullptr;
            index.uses_.push_back(use);
            return;
        }
        if (Attribute* attribute = cast<Attribute>(slot)) {
            Use            use = use_of(attribute, UseKind::Write);
            use.target           = callee_of(attribute);
            use.resolved         = use.target.node != nullptr;
            index.uses_.push_back(use);
            return;
        }
        if (TupleExpr* tuple = cast<TupleExpr>(slot)) {
            for (ExprNode*& elt: tuple->elts) {
                record_target(elt);
            }
            return;
        }
        if (ListExpr* list = cast<ListExpr>(slot)) {
            for (ExprNode*& elt: list->elts) {
                record_target(elt);
            }
            return;
        }
        if (Starred* starred = cast<Starred>(slot)) {
            record_target(starred->value);
            return;
        }
        if (Subscript* subscript = cast<Subscript>(slot)) {
            record_target(subscript->value);
            return;
        }
        if (Attribute* attribute = cast<Attribute>(slot)) {
            record_target(attribute->value);
            return;
        }
    }
};

// the definition of `name` in the module sema bound `receiver` to: the bindings of that module
// (the ImportLib cache holds them, the index reads them without writing), the file of the module
// the index loaded from when it loaded it
Definition module_attribute(SourceIndex const& index, StringRef const& receiver, String const& name) {
    Definition definition;

    auto entry = index.definitions.find(str(receiver));
    if (entry == index.definitions.end() || entry->second.bound == nullptr) {
        return definition;
    }
    Module* mod = entry->second.bound;

    // the module sema bound the name to
    ModuleSource* loaded = nullptr;
    for (ModuleSource* source: index.modules()) {
        if (source->mod == mod) {
            loaded = source;
            break;
        }
    }

    definition.name   = name;
    definition.module = loaded != nullptr ? loaded->name : str(receiver);
    definition.file   = loaded != nullptr ? loaded->file : entry->second.file;
    definition.node   = mod;

    ImportLib::ImportedLib* imported = ImportLib::instance()->importfile(receiver);
    if (imported == nullptr || imported->sema == nullptr) {
        return definition;
    }
    BindingEntry const* binding = imported->sema->bindings.find(StringRef(name));
    if (binding == nullptr || binding->value == nullptr) {
        return definition;
    }

    if (FunctionDef* def = cast<FunctionDef>(binding->value)) {
        definition.kind      = TargetKind::Function;
        definition.signature = function_signature(def);
        definition.range     = Location::of(static_cast<Node const*>(def));
    } else if (ClassDef* def = cast<ClassDef>(binding->value)) {
        definition.kind  = TargetKind::Class;
        definition.range = Location::of(static_cast<Node const*>(def));
    } else {
        definition.kind = TargetKind::Unknown;
    }
    return definition;
}




String call_arguments(Call* call) {
    Array<String> parts;
    for (ExprNode* arg: call->args) {
        parts.push_back(str(arg));
    }
    for (Keyword const& keyword: call->keywords) {
        // a keyword without a name is `**kw`: it is written, it is part of the call site
        parts.push_back((keyword.arg ? str(keyword.arg) : String("**")) + " = " +
                        str(keyword.value));
    }
    String text = "(";
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i) {
            text += ", ";
        }
        text += parts[i];
    }
    return text + ")";
}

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

SourceIndex::SourceIndex() {}

SourceIndex::~SourceIndex() {
    // the analysers first: they refer to the nodes of the modules
    for (ModuleSource* source: modules_) {
        delete source->sema;
        source->sema = nullptr;
    }
    for (ModuleSource* source: modules_) {
        delete source->mod;
        delete source->lex;
        delete source->buf;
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
        source->sema = new SemanticAnalyser(ImportLib::instance());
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

        // the text of every line of the file: `Use::line` reads it without lexing the file again.
        // The lexer keeps only the lines it consumed, and its buffer does not expose the ones
        // after the last statement, so the source is read once more here, the way the lexer reads
        // it (the same buffer: a file that cannot be read here could not be parsed either)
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
        code = universal_newlines(code);
        String line;
        for (std::size_t i = 0; i < code.size(); i++) {
            if (code[i] == '\n') {
                source->lines.push_back(line);
                line.clear();
            } else {
                line.push_back(code[i]);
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

ModuleSource* SourceIndex::module_bound_to(String const& name) const {
    auto entry = definitions.find(name);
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
    // the directory of the entry module is looked up first (python: the directory of the script)
    String entry_file = modules_.empty() ? String() : modules_[0]->file;
    std::size_t slash = entry_file.find_last_of("/\\");
    String entry_dir  = slash == String::npos ? String() : entry_file.substr(0, slash);

    // the modules already loaded, by the file they were loaded from
    Dict<String, ModuleSource*> loaded;
    for (ModuleSource* source: modules_) {
        loaded[source->file] = source;
    }
    // the modules the index does not load (a native module, a module without a file)
    Dict<String, bool> skipped;

    bool   complete = true;
    // the modules to walk, in the order they were found: a cycle or a diamond loads a module once
    Array<ModuleSource*> queue = modules_;
    std::size_t          head  = 0;
    int                  depth = 0;

    while (head < queue.size() && depth < MAX_IMPORT_DEPTH) {
        ModuleSource* source = queue[head++];
        if (source->mod == nullptr) {
            continue;
        }

        Array<ModuleSource*> next;

        auto record = [&](String const& module) {
            if (skipped.find(module) != skipped.end()) {
                return;
            }
            if (is_runtime_module(module)) {
                skipped[module] = true;
                notes.push_back(source->file + ": `" + module + "` is provided by the runtime (no source)");
                return;
            }

            String path = resolve_module(module, entry_dir);
            if (path.empty() || loaded.find(path) != loaded.end()) {
                if (path.empty()) {
                    skipped[module] = true;
                    complete        = false;
                    notes.push_back(source->file + ": `" + module + "` was not found");
                }
                return;
            }
            ModuleSource* imported = load(path, module);
            if (imported == nullptr) {
                skipped[module] = true;
                complete        = false;
                notes.push_back(source->file + ": `" + module + "` was not found");
                return;
            }
            loaded[path] = imported;
            next.push_back(imported);
        };

        for (StmtNode* stmt: source->mod->body) {
            if (Import* import = cast<Import>(stmt)) {
                for (Alias const& alias: import->names) {
                    record(str(alias.name));
                }
            } else if (ImportFrom* from = cast<ImportFrom>(stmt)) {
                if (from->level.has_value() && from->level.value() > 0) {
                    // a relative import: sema does not resolve it either
                    complete = false;
                    notes.push_back(source->file + ": the relative import was not resolved");
                    continue;
                }
                if (!from->module.has_value()) {
                    continue;
                }
                record(str(from->module.value()));
            }
        }

        for (ModuleSource* imported: next) {
            queue.push_back(imported);
        }
        depth += 1;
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

        // the imports: the module they bind (or the names they bind), in the order of `bindings`
        // (the declarations of builtins.pyi come first, they are not the names of the module)
        for (StmtNode* stmt: source->mod->body) {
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
                    // mod` of a file next to the entry one is a ModuleNotFoundError for it
                    ModuleSource* loaded = module_of_name(full);
                    definition.bound     = loaded != nullptr ? loaded->mod : nullptr;
                    // a module the runtime provides has no source the index could read: it is a
                    // native module, the others are imports of a module with a file
                    definition.native  = is_runtime_module(full);
                    definition.kind    = definition.native ? TargetKind::NativeModule
                                                           : TargetKind::Import;
                    definition.builtin = definition.native;
                    definitions[bound] = definition;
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
                    definitions[bound] = definition;
                }
            }
        }

        // the names the module binds: the definitions of the module. The analyser starts every
        // module at `module_start` (the bindings before it are the builtin types and the
        // declarations of builtins.pyi, not the names of this module), but it restores that mark
        // when it leaves the module, so the names of the module are the ones its own statements
        // bind: the module level bindings of the source, in the order of the source
        for (StmtNode* stmt: source->mod->body) {
            // the definition of a name is the node that binds it: the FunctionDef / ClassDef of a
            // definition, the Name of an assignment target, the statement of an import
            Node const* value = nullptr;
            if (FunctionDef* def = cast<FunctionDef>(stmt)) {
                value = def;
            } else if (ClassDef* def = cast<ClassDef>(stmt)) {
                value = def;
            } else if (Assign* assign = cast<Assign>(stmt)) {
                if (!assign->targets.empty()) {
                    value = assign->targets[0];
                }
            } else if (AnnAssign* ann = cast<AnnAssign>(stmt)) {
                value = ann->target;
            } else if (cast<Import>(stmt) != nullptr || cast<ImportFrom>(stmt) != nullptr) {
                value = stmt;
            }
            if (value == nullptr) {
                continue;
            }

            Definition definition;
            definition.name   = str(binding_name(value));
            definition.file   = source->file;
            definition.module = source->name;
            definition.node   = value;

            if (FunctionDef const* def = cast<FunctionDef>(value)) {
                definition.kind      = TargetKind::Function;
                definition.signature = function_signature(const_cast<FunctionDef*>(def));
                definition.range     = Location::of(static_cast<Node const*>(def));
            } else if (ClassDef const* def = cast<ClassDef>(value)) {
                definition.kind  = TargetKind::Class;
                definition.range = Location::of(static_cast<Node const*>(def));
            } else if (Name const* target = cast<Name>(value)) {
                definition.kind  = TargetKind::Variable;
                definition.range = Location::of(static_cast<Node const*>(target));
            } else if (cast<Module>(value) != nullptr) {
                definition.kind = TargetKind::Import;
            } else {
                definition.kind = TargetKind::Unknown;
            }

            definitions[definition.name] = definition;
        }

        // the methods of the classes of the module: "C.m"
        collect_methods(source, "");
    }
}

// the functions of a class body are methods: "C.m" in the symbol table of the module
void SourceIndex::collect_methods(ModuleSource* source, String const& prefix) {
    if (source->mod == nullptr || source->sema == nullptr) {
        return;
    }

    for (StmtNode* stmt: source->mod->body) {
        if (ClassDef* cls = cast<ClassDef>(stmt)) {
            String name = prefix.empty() ? str(cls->name) : prefix + "." + str(cls->name);
            // a class whose name is already in the table is the same class (sema can hold it in
            // its own body): walking it again would not end
            if (visited.find(cls) != visited.end()) {
                continue;
            }
            visited[cls] = true;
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
                    definitions[definition.name] = definition;
                }
            }
            collect_methods(source, name);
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
    for (auto const& entry: definitions) {
        if (entry.second.name == name && entry.second.file == source->file) {
            return entry.second;
        }
    }
    return Definition();
}

Array<Definition> SourceIndex::find_in(String const& file) const {
    Array<Definition> found;
    for (auto const& entry: definitions) {
        if (entry.second.file == file) {
            found.push_back(entry.second);
        }
    }
    return found;
}

Array<Definition> SourceIndex::find(String const& name) const {
    Array<Definition> found;
    auto              entry = definitions.find(name);
    if (entry != definitions.end()) {
        found.push_back(entry->second);
    }
    return found;
}

}  // namespace tooling
}  // namespace lython