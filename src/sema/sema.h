#ifndef LYTHON_SEMA_HEADER
#define LYTHON_SEMA_HEADER

#include "ast/ops.h"
#include "ast/visitor.h"
#include "diagnostics.h"
#include "mode.h"
#include "sema/bindings.h"
#include "sema/builtin.h"
#include "sema/builtin_stub.h"
#include "sema/errors.h"
#include "sema/importlib.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

#include <unordered_map>
#include <unordered_set>

namespace lython {

// The walk of the ownership audit of an analysis (see SemanticAnalyser::audit_ownership): it
// follows the references of the analysis - the tree of the module, the types and the values of
// its bindings, the maps of the analyser - and reports the objects whose tree is neither the
// module being audited nor a tree shared by every analysis of the process. The tests use it to
// check what the walk reaches.
struct Audit {
    Module*                            module;
    Array<String>&                     out;
    std::unordered_map<GCObject*, int> seen;
    // the objects the walk reached, in the order it reached them
    std::unordered_set<GCObject*>      reached;

    Audit(Module* module, Array<String>& out);

    bool own(GCObject* obj) const;
    void object(GCObject* obj);
    void object(GCObject const* obj);
    void objects(Array<GCObject*> const& objects);
    void exprs(Array<ExprNode*> const& exprs);
    void statements(Array<StmtNode*> const& body);
    void keywords(Array<Keyword> const& keywords);
    void arguments(Arguments const& args);
    void type_params(Array<TypeParam> const& params);
    void decorators(Array<Decorator> const& decorators);
    void comprehensions(Array<Comprehension> const& generators);
    void patterns(Array<Pattern*> const& patterns);
    void binding(Node* value, TypeExpr* type, bool imported);
    // the types and the values one node refers to
    void references(Node const* node);
};

// #define SEMA_ERROR(exception)      \
//     kwerror("{}", exception.what()); \
//     errors.push_back(std::unique_ptr<SemaException>(new exception));


struct SemaVisitorTrait {
    using StmtRet = TypeExpr*;
    using ExprRet = TypeExpr*;
    using ModRet  = TypeExpr*;
    using PatRet  = TypeExpr*;
    using IsConst = std::false_type;
    using Trace   = std::true_type;

    enum
    { MaxRecursionDepth = LY_MAX_VISITOR_RECURSION_DEPTH };
};

struct SemaContext {
    bool yield = false;
    bool arrow = false;
    // the function being analysed is a generator: its parser saw a `yield` in the body, so the
    // annotation says what it yields (and a `return value` is the value of the StopIteration)
    bool generator = false;
};

// a name the module binds with a `def` or a `class` (its definition node): the binding is added
// before the module body is analysed, the type of a class is known right away, the type of a
// function is its arrow once the signature was analysed
struct ForwardName {
    StringRef name;
    Node*     value;
    bool      is_class;
};

/* The semantic analysis (SEM-A) happens after the parsing, the AST can be assumed to be
 * syntactically correct its job is to detect issues that could prevent a succesful compilation.
 *
 * Errors caught in that process are undeclared variables and mistypings,
 * this includes missing attributes, missing methods
 *
 * In addition, our SEM-A will deduce types (i.e variables inherit the type of the expressions,
 * this is NOT type inference) and allocate a register to each variables.
 *
 * To support type deduction SEM-A returns the type of the analysed expression,
 * the deduction can then be used for typechecking.
 *
 * Type deduction is a weaker form of type inference where the type of the parent parent
 * expression is deduced from the children. In the future we might add full type inference. Type
 * deduction will still be useful then as it will reduce the cost of type inference for the
 * trivial cases.
 *
 * Type deduction alone should provide a satisfactory development experience, as the user should
 * only have to specify the type of the arguments which is good practice anyway as it serves as
 * documentation.
 *
 * Notes
 * -----
 *
 * SEM-A does a quick first pass through the module to insert definitions
 * that are used before their definitions. This allow us to get away
 * with not forward-declaring everything, but it means some analytics
 * will get delayed until the end. In the case of mutually recursive definitions
 * forward declaration is required so typing can be checked.
 *
 * SEM-A will add type annotation & reorder arguments wherever it can.
 * This has the goal and standardizing the code & simplifying its execution
 * later on.
 *
 * You can inspect the change by saving the resulting AST.
 * You could implement an automatic formatter that executes semantic analysis
 * to format & complete the code. The completed code will then take less time
 * to compile as the representation will be easier to analyse.
 *
 * Raises
 * ------
 *
 * TypeError
 *      Raised when types between expression mismatch
 *
 * UnsupportedOperand
 *      Raised when using an operand on an object that does not support it
 *
 * AttributeError
 *      Raised when using an object attribute that does not exist
 *
 * NameError
 *      Raised when using an undefined variable
 *
 * ModuleNotFoundError
 *      Raised when importing a module that was not found
 *
 * ImportError
 *      Raised when importing a statement that was not found from a module
 *
 */
// @name def f(...): (a plain name decorator)
bool has_decorator(FunctionDef* def, const char* name);

// staticmethod / classmethod (explicit, or the implicit ones: __new__, __init_subclass__, ...)
bool is_staticmethod(FunctionDef* def);
bool is_classmethod(FunctionDef* def);
// the decorators keep the function as it is for sema (staticmethod, classmethod, property,
// abstractmethod, overload, functools.wraps(...), ...): its signature is checked
bool transparent_decorators(FunctionDef* def);

struct SemanticAnalyser: public BaseVisitor<SemanticAnalyser, false, SemaVisitorTrait> {
    Bindings bindings;  // This should be outside of sema so it can live on after sema
    bool     forwardpass = false;
    Array<std::unique_ptr<SemaException>> errors;
    // every error the analysis raised, the ones `errors` dropped because the mode refuses them
    // included (docs/mode.rst): `errors` is the analysis of the mode, this is the analysis of
    // lython. An in process consumer that wants a record the mode refuses (the LSP quickfix of a
    // code the mode drops) reads it here and filters it at its own boundary. Not owning: the
    // exceptions live in `errors` when the mode keeps them, in `dropped_errors` when it refuses
    // them, and the pointers are in the order the analysis raised them
    Array<SemaException*> all_errors;
    // the errors the mode of the analysis refused, in the order they were raised
    Array<std::unique_ptr<SemaException>> dropped_errors;
    Array<StmtNode*>                      nested;

    // the dial of the analysis (src/mode.h, docs/mode.rst): the mode, the features and the code
    // overrides the caller resolved (the command line, the pyproject.toml of the project, the
    // `# lython:` pragma of the file, the extension of the file it is read from). Public and set
    // before `exec`: `sema_error` drops an error whose code it refuses, so one place filters the
    // whole analysis instead of 101 SEMA_ERROR sites
    AnalysisOptions options;

    // type of the value matched by the pattern being analysed (nullptr when unknown)
    Array<TypeExpr*> match_subjects;

    // the class patterns whose type is being worked out right now. A class pattern nested in an
    // `as` or in an `|` is analysed against the type its own pattern narrows the subject to, and
    // working that type out again would ask the same question: the pattern is not narrowed twice
    Array<MatchClass*> narrowing_patterns;

    TypeExpr* match_subject() const {
        return match_subjects.empty() ? nullptr : match_subjects[match_subjects.size() - 1];
    }
    bool narrowing(MatchClass* pattern) const {
        for (MatchClass* other: narrowing_patterns) {
            if (other == pattern) {
                return true;
            }
        }
        return false;
    }
    void exec_pattern(Pattern* pattern, TypeExpr* subject, int depth) {
        match_subjects.push_back(subject);
        exec(pattern, depth);
        match_subjects.pop_back();
    }

    // the members of a union type (empty when the type is not one)
    Array<TypeExpr*> members_of(TypeExpr* type) const;

    // a class of builtins.pyi: a builtin type (int, str, list, ...) or a protocol, a type the
    // programs do not bind as a name
    bool builtin_stub_class(ClassDef* cls) const;

    // the class a class pattern matches the instances of: a class of the program, nullptr when
    // it is not one (a builtin type of the stub is not: see stub_class_of)
    ClassDef* class_pattern_class(MatchClass* pattern);

    // the builtin type of the stub a class pattern names (`case int(x)`, `case str(x)`)
    TypeExpr* stub_class_of(MatchClass* pattern);

    // the type a class pattern narrows the subject to: the members of the subject it can match
    // (`case int(x)` on an `i32 | str` narrows it to `i32`, `case str() | bytes()` on an
    // `i32 | str | bytes` binds its capture as a `str | bytes`), the class of the pattern
    // otherwise
    TypeExpr* narrowed_pattern_type(MatchClass* pattern, int depth);

    // the members of a union subject a pattern can match (all of them when the pattern does not
    // narrow it, none when it can match none of them)
    Array<TypeExpr*> narrowed_members(Pattern* pattern, TypeExpr* subject, int depth);

    // the type the class pattern narrows the subject to: a class of the program, or a builtin
    // type of the stub (`case int(x)` narrows the subject to an int)
    TypeExpr* class_pattern_type(MatchClass* pattern, int depth);

    // the types a pattern narrows the subject to: the types of the values it matches
    // (`case 1:`, `case int:`, `case None:`), the class of a class pattern, the union of the
    // ones of its members. Empty: a pattern that narrows nothing (`case _:`) or that sema cannot
    // type
    Array<TypeExpr*> pattern_types(Pattern* pattern, int depth);

    // the type the pattern narrows the subject to (the members of a union it can match, the
    // class of a class pattern), nullptr when the pattern does not narrow it
    TypeExpr* narrow_type(Pattern* pattern, TypeExpr* subject, int depth);

    Array<String>                         namespaces;
    Dict<StringRef, bool>                 flags;
    ImportLib*                            importsys = nullptr;
    Array<Exported*>                      exported_stack;
    bool                                  eager        = false;
    // calls of the functions of the program get their keywords moved to positions (for the
    // tree evaluator). Off for the register VM: it would change the evaluation order
    bool                                  rewrite_calls = true;
    ExprContext                           expr_context = ExprContext::Load;

    // the package of the module being analysed (Module::package, the file it was read from),
    // empty for the code given to exec / eval / compile: the relative imports (`from .m import x`)
    // are resolved against it
    String module_package;
    // the names of `from m import x` of a module sema read
    TypeExpr* bind_imported(ImportLib::ImportedLib* imported, class ImportFrom* n);
    // the names of an import whose module sema does not read are unknown
    void bind_unknown(class ImportFrom* n);

    Logger& semalog = lython::outlog();

    // Should I remove the types for the runtime info
    // the type can have their own query struct
    // which might or might not be included in the final binary
    // `builtins`: bind the declarations of builtins.pyi (false only to analyse the stub itself)
    SemanticAnalyser(ImportLib* import = ImportLib::instance(), bool builtins = true);

    // object of builtins.pyi: every class inherits from it
    ClassDef* builtin_object = nullptr;

    // the module this analyser analyses (set by SemanticAnalyser::module): the objects sema makes
    // for the analysis belong to it, even the ones it makes from the nodes of a tree it reads -
    // the declarations of builtins.pyi, the AST of an imported module (GCObject::new_object).
    // nullptr until the analysis starts and after it: an analyser that was never run made no
    // object of its own
    Module* own = nullptr;
    // the tree the analysis is reading right now (the module of an import, the module it analyses
    // at its own level): the objects sema makes are made under it (GCObject::new_object), not
    // under the tree they refer to
    GCObject* reading = nullptr;
    // analysing builtins.pyi itself: Any is compatible with every type
    bool stub_mode = false;

    // maybe conbine the semacontext with samespace
    Array<SemaContext> semactx;

    bool has_errors() const;

    BindingEntry const* lookup(Name_t* n);

    // the context outside of any scope (one per analyser)
    SemaContext global_ctx;

    SemaContext& get_context() {
        if (semactx.size() == 0) {
            return global_ctx;
        }
        return semactx[semactx.size() - 1];
    }

    template <typename... Args>
    TypeExpr* exec_with_ctx(ExprContext ctx, Args... args) {
        ExprContext old = expr_context;
        expr_context    = ctx;
        TypeExpr* r     = exec(args...);
        expr_context    = old;
        return r;
    }

    // the diagnostics of the errors of the module (in source order, as the analyser sorted them)
    Array<Diagnostic> diagnostics(AbstractLexer* lexer = nullptr);

    void show_diagnostic(std::ostream& out, AbstractLexer* lexer = nullptr);

    // is this expression a type? A value (`x: 1`, `x: f()`) is not one; an annotation that is
    // not a type is an unknown type, not an error (python accepts any expression), so `report`
    // is false for the annotations and true for the values used as types
    bool is_type(TypeExpr* node, int depth, lython::CodeLocation const& loc, bool report = true);

    bool reorder_arguments(Call* call, FunctionDef* def);

    template <typename T, typename... Args>
    void sema_error(Node* node, lython::CodeLocation const& loc, Args... args) {
        auto exception = std::unique_ptr<SemaException>(new T(args...));
        // the location of the error is set whatever the mode is: a record the mode refuses is
        // still a record with a code and a line, which is what an in process consumer reads
        exception->set_node(node);

        all_errors.push_back(exception.get());

        // the mode of the analysis (src/diagnostic_codes.h, docs/mode.rst): an error whose code the
        // mode refuses is not part of this analysis. One place, not the 101 SEMA_ERROR sites.
        // The codes the command line dropped (`--disable-code`) are *not* dropped here: they are a
        // display choice, applied by filter_diagnostics at the consumer boundary
        if (!diagnostic_allowed(exception->diagnostic(), options)) {
            dropped_errors.push_back(std::move(exception));
            return;
        }
        SemaException* reported = exception.get();
        errors.push_back(std::move(exception));

        // use the LOC from parent function
        lython::outlog().log(lython::LogLevel::Error, loc, "{}", reported->what());
    }

#define SEMA_ERROR(expr, exception, ...) sema_error<exception>(expr, LOC, __VA_ARGS__)

    public:
    virtual ~SemanticAnalyser() {}

    StmtNode* current_namespace() {
        if (nested.size() > 0) {
            return nested[nested.size() - 1];
        }
        return nullptr;
    }

    Tuple<ClassDef*, FunctionDef*>
    find_method(TypeExpr* class_type, String const& methodname, int depth);

    bool typecheck(
        ExprNode* lhs, TypeExpr* lhs_t, ExprNode* rhs, TypeExpr* rhs_t, CodeLocation const& loc);

    bool add_name(StringRef name, ExprNode* value, ExprNode* type);
    bool add_name(ExprNode* expr, ExprNode* value, ExprNode* type);

    String operator_function(TypeExpr* expr_t, StringRef op);

    Arrow* functiondef_arrow(FunctionDef* n, StmtNode* class_t, int depth);
    void   record_ctor_attributes(ClassDef* n, FunctionDef* ctor, int depth);

    String generate_function_name(FunctionDef* n);

    // the type sema makes for a name of another module (an import binds it): a node of the tree
    // of this analysis that refers to `type` (the node of the AST of the module read). The type
    // of the analysis is owned by its module, not by the AST it reads
    Name* make_ref(Node* parent, TypeExpr* type);

    // the type sema takes from the AST of a module it does not own: a *copy* of it, made under
    // the module of this analysis, so that no type of the analysis points into the AST of another
    // module (see read_type, read_result). The nodes sema made for the analysis of a module are
    // its own (GCObject::new_object), the static types of builtins.pyi have no owner and no
    // children, and a type of this analysis is as it is
    TypeExpr* own_type(TypeExpr* type);

    // the type of a name an import binds: the binding of this analysis must not point into the
    // AST of the module read (the cache frees its modules, a module a caller published is freed
    // by its builder): the type is copied of this analysis (own_type)
    TypeExpr* read_type(TypeExpr* type);

    // the type sema returns from the AST of a module it does not own (the arrow of one of its
    // functions, the type of one of its attributes, the return type of one of its methods):
    // copied of this analysis too, so that no type of the analysis points into that AST
    TypeExpr* read_result(TypeExpr* type);

    Arrow* get_arrow(ExprNode* fun, ExprNode* type, int depth, int& offset, ClassDef*& cls);

    Arrow* build_constructor_type(ExprNode* fun, ClassDef* cls, int depth);

    TypeExpr* oneof(Array<TypeExpr*> types) {
        if (types.size() > 0) {
            return types[0];
        }
        return nullptr;
    }

    Node* load_name(Name_t* variable);

    Array<TypeExpr*> exec_body(Array<StmtNode*>& body, int depth);

    Name* make_ref(Node* parent, StringRef const& name, ExprNode* type = nullptr);
    Name* make_ref(Node* parent, String const& name, ExprNode* type = nullptr);

    void record_attributes(ClassDef*               n,
                           Array<StmtNode*> const& body,
                           Array<StmtNode*>&       methods,
                           FunctionDef**           ctor,
                           int                     depth);

    // a value of type `actual` can be used where `expected` is: same type, subclass,
    // or a function whose arguments and return type are compatible
    bool compatible(TypeExpr* expected, TypeExpr* actual, int depth = 0);

    // `Any` (or a union holding it): the name is not checked against its type any more, it
    // opts out of the "one name, one type" rule. An unknown type (nullptr) is not `Any`.
    static bool type_is_any(TypeExpr* type);

    // the annotation `x: Any` written in the source (`Any`, `typing.Any`, `int | Any`): the
    // name opts out of the rule, its type is the marker itself (`Any` is not a name of a program)
    static bool annotation_is_any(ExprNode* annotation);

    // a type holding a type parameter of the enclosing class or function (`list[T]`, `dict[K, V]`)
    bool holds_type_param(TypeExpr* type);

    // a type sema does not know the content of (`Iterator[]`, `dict_keys[T]`, `list[]`)
    bool unknown_type(TypeExpr* type);

    // an instance of a class of the program (sema does not know its whole content)
    bool is_class_type(TypeExpr* type);

    // the names the "one name, one type" rule reported in the scope now analysed, one entry per
    // scope: a name of one function is not the name of another one, so the report of the rule is
    // made once per scope and name
    Array<Array<StringRef>> scope_reported;

    // the report of the rule is made once per name of the scope now analysed (an accumulator
    // loop binds its name again at every step, the errors do not cascade)
    bool name_reported(StringRef name) const;
    void mark_reported(StringRef name);

    // the names of the scope now analysed the rule did not hold for yet (their bindings are
    // accepted, see scope_open_names)
    Array<Array<StringRef>> scope_open_names;
    bool                    scope_open(StringRef name) const;
    void                    mark_scope_open(StringRef name);

    // the bindings the "one name, one type" rule accepted without a report: the value of a
    // binding is unknown to sema (an unannotated parameter, the target of a `for`, a name bound
    // by a statement it does not walk), so the binding does not fix the type of the name and the
    // next binding of it is its first one sema knows. Keyed by the name and the binding node
    Dict<StringRef, Dict<Node*, bool>> open_types;

    // the names the "one name, one type" rule does not hold for: the names of the lowering pass
    // (its temporaries are bound with the values of the expressions it evaluates, the rule does
    // not hold on the lowered tree). The lowering registers them, the analyser of the lowered
    // tree accepts every binding of them
    Array<StringRef> open_names;

    // the binding does not fix the type of the name (see open_types)
    void mark_open_type(StringRef name, Node* binding) {
        if (binding != nullptr) {
            open_types[name][binding] = true;
        }
    }

    // the binding that did not fix the type of the name (an unannotated parameter of the
    // signature): the marks are dropped when the scope of the function that binds them is left
    Dict<StringRef, Node*> open_bindings;

    void mark_open_binding(StringRef name, Node* binding) {
        if (binding != nullptr) {
            open_bindings[name] = binding;
        }
    }

    // the binding that did not fix the type of the name (the parameter of the signature): the
    // first binding of the body is its first one sema knows, the mark of the first declaration
    // does not point at the parameter any more. See add_name
    bool open_binding(StringRef name) const {
        auto it = open_bindings.find(name);
        return it != open_bindings.end() && it->second != nullptr;
    }

    // the marks of the open bindings of the scope now analysed are dropped when it is left
    struct OpenBindingScope {
        SemanticAnalyser*    sema;
        Dict<StringRef, Node*> saved;
        OpenBindingScope(SemanticAnalyser* sema, Dict<StringRef, Node*> saved)
            : sema(sema), saved(saved) {}
        ~OpenBindingScope() { sema->open_bindings = saved; }
    };

    // the marks of the bindings that did not fix the type of a name of the scope now analysed
    // (the parameters of its signature): they are dropped when the scope is left, the name of
    // another function is another name
    OpenBindingScope open_bindings_scope() { return OpenBindingScope{this, open_bindings}; }

    // the binding fixes the type of the name: a later binding of it is checked against it even
    // when the type of the binding sema bound was not a type of its own (an annotation that did
    // not resolve, a value sema could not type). See add_name
    Dict<StringRef, bool> type_known;

    void mark_type_known(StringRef name) { type_known[name] = true; }

    bool type_known_name(StringRef name) const {
        auto it = type_known.find(name);
        return it != type_known.end() && it->second;
    }

    // the name is declared (`global x`, `nonlocal x`) in the binding now analysed: the binding
    // of the declaration is not a binding of its own, the type of the name is the one of its
    // first binding in the scope it is declared for. See add_name
    Dict<StringRef, bool> declared_names;

    void mark_declared_name(StringRef name) { declared_names[name] = true; }

    bool declared_name(StringRef name) const {
        auto it = declared_names.find(name);
        return it != declared_names.end() && it->second;
    }

    // the mark is kept only while the binding of the name is analysed: the name is a
    // declaration of the scope that declared it, not of the scopes it is looked up in
    struct DeclaredName {
        SemanticAnalyser*    sema;
        StringRef            name;
        bool                 saved;
        DeclaredName(SemanticAnalyser* sema, StringRef name)
            : sema(sema), name(name), saved(sema->declared_name(name)) {
            sema->mark_declared_name(name);
        }
        ~DeclaredName() { sema->declared_names[name] = saved; }
    };

    // the scope of the function now analysed: the parameters annotated in its signature fix
    // their type, the names of the scope are dropped when the returned guard is destroyed
    struct DeclaredParameters {
        SemanticAnalyser* sema;
        Dict<StringRef, bool> saved;
        ~DeclaredParameters() { sema->type_known = saved; }
    };

    DeclaredParameters declared_parameters(Array<StringRef> const& names) {
        Dict<StringRef, bool> saved = type_known;
        for (StringRef name: names) {
            mark_type_known(name);
        }
        return DeclaredParameters{this, saved};
    }

    // the node sema bound for the *first* binding of `name` in its scope (the target of it, the
    // declaration of it for a `global x` or for an attribute of a class body): the related
    // location of the report of the rule. The binding entry of a name is replaced by every
    // binding of it, so the node of the first one is kept here
    Dict<StringRef, Node*> first_declarations;

    void mark_first_declaration(StringRef name, Node* binding) {
        if (binding != nullptr && first_declarations.find(name) == first_declarations.end()) {
            first_declarations[name] = binding;
        }
    }

    // the marks of the first declaration of a name: the binding entry of a name is replaced by
    // every binding of it, so the marks are the only record of the statement that bound the
    // name the first time. The marks are dropped when the scope of the name is left
    struct FirstDeclarationScope {
        SemanticAnalyser* sema;
        StringRef         name;
        Node*             saved;
        bool              had;
        FirstDeclarationScope(SemanticAnalyser* sema, StringRef name)
            : sema(sema), name(name) {
            auto it = sema->first_declarations.find(name);
            had = it != sema->first_declarations.end();
            if (had) {
                saved = it->second;
            }
        }
        ~FirstDeclarationScope() {
            if (had) {
                sema->first_declarations[name] = saved;
            } else {
                sema->first_declarations.erase(name);
            }
        }
    };

    // the marks of the first declaration of `name` are dropped: the binding entry of a name is
    // replaced by every binding of it, so the marks are the only record of the statement that
    // bound the name the first time, and the target of a later binding of the name is not the
    // declaration of the name (`def f(a):` then `a = 1` then `a = "s"`: the report points at the
    // `a` of `a = 1`, not at the parameter of the signature)
    void drop_first_declarations(StringRef name) { first_declarations.erase(name); }

    // the target of the statement that binds a name (the `Name` of `x = 1`, the `Attribute` of
    // `self.x = 1`, the `Target` of `for x in ...`): the related location of the report of the
    // rule is the name of the first declaration, not the value it binds. nullptr when the
    // statement has no target of its own
    static Node* binding_target(Node* binding);
    Node*        first_binding(StringRef name, Node* binding);

    Node* first_declaration(StringRef name, Node* binding) const {
        auto it = first_declarations.find(name);
        if (it == first_declarations.end() || it->second == nullptr) {
            return nullptr;
        }
        return it->second == binding ? binding : nullptr;
    }

    // the node sema bound for the statement that binds `name` in its scope (the target of it
    // when the statement has one of its own): the related location of the report of the rule.
    // The binding entry of a name holds the *value* of its statement, so the node of the
    // declaration is looked up in the marks of the first declaration
    Node* declaration_of(StringRef name, BindingEntry const* previous) const;

    // the binding was accepted without a report: the name does not keep its type
    bool open_type(StringRef name, Node* binding) const {
        if (binding == nullptr) {
            return false;
        }
        auto it = open_types.find(name);
        return it != open_types.end() && it->second.find(binding) != it->second.end();
    }

    // a name is bound a second time in its scope with a type that does not match the one its
    // first binding gave it: an error, unless the name is `Any`. `annotated` is the annotation
    // of an `x: T` statement (the name is redeclared), false for a plain assignment.
    void check_one_type(ExprNode* target, ExprNode* value, TypeExpr* type, bool annotated,
                        int depth = 0);

    // the same for the attributes of a class body: `x` is the attribute of `cls` the statement
    // binds (its first binding in the body gives it its type), `annotated` is the annotation of
    // an `x: T` statement
    void check_one_attribute_type(ClassDef* cls, StringRef name, ExprNode* value, TypeExpr* type,
                                  bool annotated, ExprNode* target = nullptr);

    // the attributes `self.x = ...` of a method (a ctor or a `__new__`) give the class: the
    // first binding of the name fixes its type, a later binding of another type is an error
    // (`Any` opts out). The types are kept in `ctor_attributes`, the bindings of the method
    // scope are dropped when it returns
    void check_method_attribute(ClassDef* cls, StringRef name, ExprNode* value, TypeExpr* type,
                                bool annotated, ExprNode* target);

    // the report itself: `old_t` is the type the first binding of `name` gave it, `first` the
    // statement that made it, `type` the type this binding gives it
    // `new_t` the type this binding gives it: the report replaces it by `new_t`, the value sema
    // binds for the uses of the name is the type of the binding the rule was reported on
    void report_retype(ExprNode* target, ExprNode* value, StringRef name, TypeExpr* old_t,
                       Node* first, bool was_annotated, TypeExpr*& new_t, bool annotated,
                       int depth = 0);

    // the binding `add_name` is making now comes from an `x: T` annotation of its own statement
    // (the name is redeclared, not just assigned); annassign sets it around its add_name. A
    // plain assignment (`x = v`) leaves it false: the annotation of the name, when it has one,
    // is not a new declaration of it
    bool binding_annotated = false;

    // the binding `add_name` is making now binds the target of a `for` (the elements of the
    // iterable): the binding does not fix the type of the name, the next one is its first one
    // sema knows. forstmt sets it around its bind_target
    bool binding_for_target = false;

    // the types the methods of a class bound on `self` (`self.x = ...`): the class keeps them
    // but the method scope does not (its bindings are dropped on return), so the "one name, one
    // type" check of the attributes of a method needs its own record. Keyed by the class name
    // and the attribute name
    struct AttributeType {
        TypeExpr* type;
        Node*     stmt;
        bool      annotated;
    };
    Dict<StringRef, Dict<StringRef, AttributeType>> ctor_attributes;

    ClassDef* find_class(ExprNode* ref);

    TypeExpr* builtin_binop_type(Node* n, BinaryOperator op, TypeExpr* lhs_t, TypeExpr* rhs_t);
    // the type of `lhs op rhs` once the operands are analysed (binop: a loop over a chain)
    TypeExpr* binop_type(BinOp* n, TypeExpr* lhs_t, TypeExpr* rhs_t, int depth);

    // receivers of the methods of the builtin types: `xs` in `xs.append`
    Dict<Attribute*, TypeExpr*> container_receivers;

    // Calls (sema_call.cpp)
    // ---------------------
    struct CallArg {
        ExprNode* node = nullptr;
        TypeExpr* type = nullptr;
        StringRef name;  // keyword
    };
    struct CallArgs {
        Array<CallArg> positional;
        Array<CallArg> keywords;
        bool           star   = false;  // f(*xs): the number of positional arguments is unknown
        bool           kwstar = false;  // f(**kw): the keywords are unknown
    };
    CallArgs call_arguments(Call* n, int depth);

    // Check a call against the declarations of a callable, the result type of the first one
    // that accepts the arguments; the errors of the best candidate are reported otherwise
    TypeExpr* call_overloads(Call*             n,
                             Overloads const&  overloads,
                             CallArgs const&   args,
                             TypeParams const& receiver,
                             int               depth);

    struct MatchProblem {
        Node*  node = nullptr;
        String message;
        bool   arity = false;  // the number or names of the arguments
        // the stable code of the diagnostic of the message ("E-type-arity")
        String code = "E-type-incompatible";
        // the type parameters of the declaration the arguments of the call bound to values of
        // unrelated types: a parameter of one of them is not the one the call is wrong about
        Array<StringRef> bound_params;
    };
    bool match_signature(Signature const&     sig,
                         CallArgs const&      args,
                         TypeParams&          subst,
                         Array<MatchProblem>& problems,
                         Node*                n,
                         int                  depth);

    // xs.append(x): a method of a builtin type
    TypeExpr* builtin_method_call(Call* n, TypeExpr* recv, String const& name, CallArgs const& args, int depth);
    // C(args): construct an instance
    TypeExpr* class_call(Call* n, ClassDef* cls, CallArgs const& args, int depth);

    // the class of builtins.pyi describing the values of a type (list for Array[T], int for i32)
    String     stub_type_name(TypeExpr* type);
    TypeParams receiver_params(TypeExpr* type, StubClass const* cls);
    // the type a builtin class produces (list[T] -> Array[T])
    TypeExpr* stub_instance_type(String const& name, TypeParams const& params, Node* parent);
    TypeExpr* builtin_base(ClassDef* cls, int depth = 0);
    bool      stub_binop(Node* n, String const& magic, String const& rmagic, TypeExpr* lhs_t,
                         TypeExpr* rhs_t, TypeExpr*& result, int depth);

    // `actual` can be passed where `expected` is (protocols, unions, Callable, ...)
    bool accepts(TypeExpr* expected, TypeExpr* actual, int depth = 0);
    // the type `actual` has the methods of the protocol (unknown types do)
    bool satisfies(String const& protocol, TypeExpr* actual, int depth = 0);
    // bind the type parameters of `pattern` from the type `actual`
    void unify(TypeExpr* pattern, TypeExpr* actual, TypeParams& subst, int depth = 0);
    // the elements produced by iterating a value of the type (nullptr when unknown)
    TypeExpr* elements_of(TypeExpr* type, int depth = 0);

    // the signature of a function of the program
    Signature user_signature(FunctionDef* def, String const& name, bool method);

    // a class sema cannot know all the attributes of: a base that is not a class sema knows,
    // a decorator, a metaclass, __getattr__
    bool open_class(ClassDef* cls, int depth = 0);
    // the attribute of a native class: the member of its C++ metadata (nullptr: not a member, or
    // a member of a type sema does not know)
    TypeExpr* native_attribute(Attribute* n, ClassDef* class_t);
    // true when the attribute is a data member of the C++ metadata of a native class
    bool native_member(Attribute* n, ClassDef* class_t);
    // the class or one of its bases has a metaclass (`class E(Enum)`)
    bool has_metaclass(ClassDef* cls, int depth = 0);

    void check_yielded(ExprNode* value, TypeExpr* value_t);

    // the type of the decorated value (nullptr: unknown)
    TypeExpr* check_decorators(Array<Decorator>& decorators, TypeExpr* value_t, int depth);

    // the class whose body is analysed: the decorators of its methods see the names of the
    // class body (@prop.setter, @dispatch.register), the bodies of the methods do not
    ClassDef* decorator_class = nullptr;

    // the annotations of a function are evaluated where it is defined, not in its scope:
    // they do not see its parameters (bound from `params_start`); a method's see the names of
    // its class body, after its type parameters (python's annotation scopes)
    struct AnnotationView {
        int                     params_start = 0;
        ClassDef*               cls          = nullptr;
        Array<TypeParam> const* type_params  = nullptr;
    };
    AnnotationView* annotation_view = nullptr;
    // valid: the annotation is a type
    TypeExpr*       resolve_annotation(ExprNode* annotation, int depth, bool& valid);

    // an annotation that is a value (comptime::is_value_expression: `x: (y := int)`, `x: [...]`),
    // not a type: true. `evaluated`: python evaluates it there (its := bind names of the scope).
    // With `from __future__ import annotations` the :=, yield and await are errors
    bool value_annotation(ExprNode* annotation, bool evaluated, int depth);
    // a `yield` / `yield from` of an annotation of a function body (not evaluated) makes the
    // enclosing function a generator, like python's compiler does
    bool annotation_makes_generator(ExprNode* annotation);

    // the value of a type alias, the bound of a type parameter: evaluated lazily, a name
    // unknown when the statement runs is not an error
    int lazy_values = 0;

    // binds the type parameters of a generic in the current scope (the bounds are checked
    // lazily), returns the index of the first one. `params` is the list of the parameters of a
    // definition, `cache` is its `param_types` (the type variable of each parameter, made once
    // and kept on the definition: two analyses of the same module share them)
    int bind_type_params(Array<TypeParam> const& params, Array<TypeVarType*>& cache, StmtNode* def,
                         int depth);

    // in a class body, an annotation scope cannot contain a lambda or a comprehension
    // (python 3.12)
    void check_class_annotation_scope(ExprNode* expr);

    // from __future__ import annotations: the annotations are not evaluated by python
    bool lazy_annotations = false;
    bool resolving_lazy   = false;

    // the method `name` (__get__, __set__) of the class of a class attribute: a descriptor
    FunctionDef* descriptor_method(TypeExpr* attr_t, const char* name);

    TypeExpr* operator_method(
        TypeExpr* self_t, String const& method, TypeExpr* other_t, bool& found, bool& accepted);

    // method resolution order of a class (itself first), false when it is inconsistent
    bool class_mro(ClassDef* cls, Array<ClassDef*>& out, int depth = 0);

    // `derived` is `base` or inherits from it
    bool is_subclass(ClassDef* derived, ClassDef* base, int depth = 0);
    ClassDef* get_class(ExprNode* classref, int depth);
    TypeExpr* resolve_variable(ExprNode* node);

    TypeExpr* attribute_assign(Attribute* n, int depth, TypeExpr* expected);

    // Convert a type annotation to its canonical type expression
    // i.e `list[i32]` -> `Array[i32]`, `Tuple[i32, f64]` -> `Tuple[i32, f64]`
    // so it can be compared with the deduced types
    TypeExpr* resolve_type(ExprNode* annotation, int depth);

    // Type of the elements produced when iterating over a value of type `container`
    TypeExpr* element_type(TypeExpr* container);

    // Type produced when iterating over the expression `iter` of type `iter_t`
    // (containers, generator calls, objects implementing __next__)
    TypeExpr* iterated_type(ExprNode* iter, TypeExpr* iter_t, int depth);

    // Bind the names of an assignment target (Name, Tuple, List, Starred, Attribute, Subscript)
    // `type` is the type of the value being assigned, it is destructured for unpacking
    void bind_target(ExprNode* target, ExprNode* value, TypeExpr* type, int depth);

    // Analyse the `for x in iter if cond` clauses of a comprehension
    void exec_generators(Array<Comprehension>& generators, int depth, ExprNode* comprehension);

    // Return types of the functions being analysed (innermost last)
    Array<Array<TypeExpr*>> return_types;
    Array<Arrow*>           function_types;

    // Index in `bindings` where the scope of each function being analysed starts (innermost last)
    // used to find the bindings of the enclosing functions for `nonlocal`
    Array<int> function_scopes;

    // names declared `global` / `nonlocal` in the functions being analysed (one per scope):
    // assigning them updates the outer binding instead of creating a local one
    struct ScopeDeclarations {
        Array<StringRef> globals;
        Array<StringRef> nonlocals;
        Array<StringRef> used;      // names read so far
        Array<StringRef> assigned;  // names assigned so far
        Array<StringRef> annotated; // names with an annotation (`x: int`)
        Array<StmtNode*> directives; // the global / nonlocal statements

        // the first global / nonlocal statement declaring `name`
        StmtNode* directive(StringRef name, StmtNode* otherwise) const {
            for (StmtNode* stmt: directives) {
                Array<Identifier> const* names = nullptr;
                if (Global* g = cast<Global>(stmt)) {
                    names = &g->names;
                } else if (Nonlocal* nl = cast<Nonlocal>(stmt)) {
                    names = &nl->names;
                }
                if (names != nullptr) {
                    for (Identifier const& id: *names) {
                        if (id == name) {
                            return stmt;
                        }
                    }
                }
            }
            return otherwise;
        }
    };
    Array<ScopeDeclarations> scope_declarations;

    // functions whose body is analysed at the end of the module
    bool                defer_bodies = false;
    Array<FunctionDef*> deferred_bodies;
    // the names bound by the module level functions and classes (in source order), bound before
    // the module body is analysed so a body can use the definitions of the module after it
    Array<ForwardName>  forward_names;
    void                bind_forward_names(Array<StmtNode*> const& body);
    void                unbind_forward_names();

    // the names the current module binds somewhere (assignments, definitions, imports, the
    // `global` declarations of its functions): a function body can use them before they are
    // bound, they are bound when the function runs
    // analysing the body of `if TYPE_CHECKING:` (never run: its imports are not reported)
    int type_checking_only = 0;
    // the annotations of a @no_type_check function are not types
    bool ignore_annotations = false;
    // resolving the annotation of a local variable (python does not evaluate it)
    bool unevaluated_annotation = false;
    Array<StringRef> module_names;
    // the targets of the walrus of the comprehensions being analysed, and their types: bound in
    // the enclosing scope when the outermost comprehension closes
    Array<std::pair<ExprNode*, TypeExpr*>> comprehension_walrus;
    void bind_comprehension_walrus(std::size_t mark);
    // attributes python lets any code create: the names stored or deleted on any object of the
    // module (`obj.x = 1`, `setattr(obj, "x", 1)`), reading them is not checked;
    // dynamic_attributes: the module writes attributes sema cannot name (`setattr(o, name, v)`,
    // `__dict__`, `vars(o)`), the attributes of its classes are not checked at all
    Array<StringRef> stored_attributes;
    bool             dynamic_attributes = false;
    // the attributes stored on a class of the module (`C.x = 1`, `setattr(C, "x", 1)`, where the
    // undecorated `class C:` statement is the one binding of `C` in the module; every class of the
    // module is a key). They exist on the classes related to C by inheritance, not on the other
    // classes. `stored_attributes` keeps the names of the other stores (`self.x = 1`, `it.x = 1`)
    Dict<ClassDef*, Array<StringRef>> stored_on_class;
    // the functions whose defaults or code object the module reassigns (`f.__defaults__ = ()`,
    // `f.__code__ = ...`): the checks of the missing arguments are relaxed for them only
    Dict<FunctionDef*, bool> reassigned_defaults;
    // the module reassigns the defaults of a function sema cannot name (`g = f; g.__defaults__ = ()`,
    // `def set(fn): fn.__defaults__ = ()`): the missing argument checks of every user function of
    // the module are relaxed then
    bool any_defaults_reassigned = false;
    // the module binds names sema cannot see (exec, globals()[...] = v, builtins.x = v,
    // `from m import *` of a module sema cannot read): an unknown name is not a NameError
    bool             dynamic_names = false;
    // the module changes the importer (sys.modules, sys.meta_path, sys.path_hooks, sys.path):
    // a module sema does not find can exist, ModuleNotFoundError is not reported
    bool             dynamic_imports = false;
    // the flags of the module the analyser analysed last, kept when the module is done: the
    // `RestoreAttributes` guard of `module()` clears `dynamic_names` / `dynamic_attributes` /
    // `dynamic_imports` when it leaves the module (an imported module must not mark the module
    // that imported it), so a caller that reads the flags after `exec` cannot tell whether the
    // module wrote a name it could not see. `module_flags` is the copy of them made when the
    // module is analysed, before the bodies of its functions are deferred and before they are
    // cleared (src/tooling/module.cpp reads it)
    struct ModuleFlags {
        bool dynamic_names      = false;
        bool dynamic_attributes = false;
        bool dynamic_imports    = false;
    };
    ModuleFlags module_flags;
    // the default values of the methods, evaluated by the class body (their types)
    Dict<ExprNode*, TypeExpr*> class_defaults;
    // the class of the methods (the private parameter names are mangled)
    Dict<FunctionDef*, String> method_classes;
    // the type parameters the call being matched binds (unify widens them)
    Array<StringRef> widenable_params;
    // the dicts given to exec / eval as namespaces: their values are unknown
    Array<StringRef> namespace_dicts;
    // the functions the lowering makes for the lazy value of a type alias
    // (__builtin_typealias("X", LY_0)): python evaluates them only on X.__value__
    Array<StringRef> lazy_functions;
    // a NameError for the name `n` (not reported when the names are dynamic)
    bool             unknown_name_is_error(ExprNode* n);

    // The errors do not cascade: the uses of a value of unknown type are not reported again.
    // A name sema could not resolve (a NameError, a ModuleNotFoundError) gives an unknown type;
    // the module bound by an import of a module sema cannot read does too. A value of a wrong
    // type is reported where it is used (x: i32 = "a" keeps i32, `x + 1` is checked).
    // `unresolved_names`: the nodes of the names that were reported (they are shared with the
    // stub, only the nodes of the module being analysed are written)
    Dict<Name_t*, bool> unresolved_names;
    // the marks of the module being analysed, dropped by the module() of the analyser
    Array<Name_t*> unresolved_marks;
    // `n` was reported as an unresolved name (or as the name of a module sema cannot read)
    void mark_unresolved(Name_t* n);
    // the type `type` (an annotation, the type of a value) comes from a name sema could not
    // resolve: the uses of the value are not checked again
    bool is_unresolved_type(ExprNode* type);
    // the same, walking the members of a union and the parameters of a subscript (shallow)
    bool unresolved_type(ExprNode* type, int depth);
    void             check_debug_binding(Node* node, StringRef debug);
    void             collect_stored_attributes(Node* root, int depth = 0);
    // does the attribute `name` of a value typed `cls` (an instance of the class or of one of
    // its subclasses) exist? `cls == nullptr` asks about a value of unknown type: only the
    // module wide rules answer then
    bool             attribute_may_exist(ClassDef* cls, StringRef name);
    // does the module reassign the defaults of the function `def` (`f.__defaults__ = ()`,
    // `f.__code__ = ...`)? A missing argument might have one at runtime then
    bool             defaults_reassigned(FunctionDef* def) const;
    // an exception class of builtins.pyi (BaseException and its subclasses)
    bool             builtin_exception(ClassDef* cls, int depth = 0);
    Array<StringRef> global_names;  // the names of the `global` declarations of the module
    bool             is_module_name(StringRef name) const;
    void                deferred_functiondefs(int depth);
    void functiondef_body(FunctionDef* n, Arrow* fun_type, TypeExpr* return_t, int depth);
    // the body calls a function that never returns (`exit(1)`, `quit()`): the code after the
    // call is not reached, the end of the body is not reachable
    bool calls_no_return(Array<StmtNode*> const& body) const;

    // the binding an assignment to `name` updates when it was declared global/nonlocal
    BindingEntry* declared_binding(StringRef name);
    int           nonlocal_end() const;

    BindingEntry const* scope_binding(StringRef name);
    int                 module_start          = 0;  // first binding of the module (after the builtins)
    int                 comprehension_targets = 0;
    void          check_declared_before_use(StmtNode* n, StringRef name, const char* kind);

    // The code blocks enclosing the node being analysed (python's symbol table blocks): where
    // `await`, `yield`, `async for`, `return`, `import *`, `:=` ... are allowed. Empty: a module
    struct CodeBlock {
        enum Kind
        {
            Module,
            Class,
            Function,       // def and lambda
            Comprehension,  // list, set and dict comprehensions
            GeneratorExp,
        };
        Kind kind  = Module;
        bool async = false;  // async def, or a comprehension using await / async for

        Node*  node          = nullptr;  // the function, class or comprehension
        int    binding_start = 0;        // the first binding of a class body (nonlocal lookups)
        Return* value_return = nullptr;  // the first `return value` of a function (async generators)
        int    iter_expr     = 0;        // analysing the iterable of a comprehension (walrus)
        Array<StringRef> targets;        // the iteration variables of a comprehension
    };
    Array<CodeBlock> code_blocks;

    CodeBlock::Kind block_kind() const {
        return code_blocks.empty() ? CodeBlock::Module : code_blocks[code_blocks.size() - 1].kind;
    }
    CodeBlock* current_block() {
        return code_blocks.empty() ? nullptr : &code_blocks[code_blocks.size() - 1];
    }

    // a comprehension: its first iterable is analysed in the enclosing block, the rest in the
    // block of the comprehension (pushed by exec_generators, popped by close_comprehension)
    void close_comprehension(ExprNode* n);
    bool check_yield_block(ExprNode* n);
    void check_async_statement(StmtNode* n, const char* what);
    void check_namedexpr(NamedExpr* n);

    // SyntaxErrors of the targets python's parser rejects (`f() = 1`, `del 1`, `(a.b := 1)`)
    enum class TargetUse
    {
        Assign,     // the target of `=`
        Store,      // for, with, comprehension targets, the elements of a target
        Delete,
        AugAssign,
        AnnAssign,
    };
    // `last`: an Assign target followed by an operand (`f() = 1`, `f() = 1 if c else 2`,
    // `(a if b else c) = 1`: python suggests `==`). As a target only an atom is an operand, so
    // an unparenthesized `a if b else c = 1` has none; the AST does not keep the parentheses of
    // a target list, so `(f(), g()) = x` is treated as a single target and gets none either
    bool check_target(ExprNode* target, TargetUse use, bool last = true);
    void check_unique_arguments(Arguments const& args, Node* n);
    void check_unique_type_params(Array<TypeParam> const& params, Node* n);

    // the Starred node an expression list allows (`[*a]`, `f(*a)`, `class A(*b)`); anywhere
    // else `*a` is "can't use starred expression here"
    ExprNode* allowed_starred = nullptr;
    TypeExpr* exec_element(ExprNode* elt, int depth);

    // the `from __future__ import` at the top of the module (where they are allowed)
    Array<StmtNode*> future_imports;

    // Number of loops we are inside of in the current function (break/continue check)
    Array<int> loop_depth = Array<int>(1, 0);
    // Number of except* handlers we are inside of in the current function: break, continue
    // and return cannot leave them
    Array<int> except_star_depth = Array<int>(1, 0);

    void add_arguments(Arguments& args, Arrow*, ClassDef* def, int, bool first_is_class = false);

#define FUNCTION_GEN(name, fun) virtual TypeExpr* fun(name* n, int depth);

#define X(name, _)
#define SSECTION(name)
#define MOD(name, fun)   FUNCTION_GEN(name, fun)
#define EXPR(name, fun)  FUNCTION_GEN(name, fun)
#define STMT(name, fun)  FUNCTION_GEN(name, fun)
#define MATCH(name, fun) FUNCTION_GEN(name, fun)
#define VM(name, fun)

    NODEKIND_ENUM(X, SSECTION, EXPR, STMT, MOD, MATCH, VM)

#undef X
#undef SSECTION
#undef EXPR
#undef STMT
#undef MOD
#undef MATCH
#undef VM

#undef FUNCTION_GEN

    public:
    // The objects sema made for an analysis of `module` are owned by that module
    // (GCObject::new_object): a type of this module owned by an AST of another one is a type that
    // points into an AST that can be freed (the cached ClassDef::ctor_t of a class of
    // builtins.pyi did). The objects owned by another tree are reported in `out`.
    //
    // The walk follows the references of the analysis, not its ownership: the nodes of the tree
    // of the module, the types and the values of its bindings and the maps of the analyser. An
    // object is reported when its tree is neither `module` nor a tree that lives as long as the
    // process (the declarations of builtins.pyi, the static builtin types of builtin.cpp). A
    // module an import bound is reported even though it is shared (the cache parsed it, or a
    // caller published it with ImportLib::add_module or made it with newmodule): it can be freed
    // while this analysis still holds its types. The declarations an import binds (the value of
    // an imported name, a statement node of the module read) are references, not types: skipped
    void audit_ownership(Module* module, Array<String>& out);
};

}  // namespace lython

#endif