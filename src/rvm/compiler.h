#pragma once

//
// Compile lowered code (see lowering/anf.h) into register VM prototypes
//
// The input is expected to be in A-Normal Form: operands are atoms, each
// statement performs at most one operation. A few constructs the lowering pass
// keeps are lowered here into jumps:
//
//   for            GETITER + FORITER loop
//   while/if       TEST + JMP
//   try/finally    exception handlers (SETUPEXCEPT), finally bodies are inlined on
//                  the exits (break, continue, return) and on the exceptional path
//   with           try/except calling __enter__/__exit__
//   yield from     FORITER + YIELD loop
//   class          the body is a function executed with a namespace
//   comprehension  the lowered function of a list / set / dict comprehension is not made,
//                  its body is compiled where it is called (python 3.12 inlines them, PEP 709):
//                  its variables are temporaries of the enclosing scope, locals() names them
//                  while it runs (Proto::comp_locals), in a class body it does not see the
//                  class variables
//
// Scopes
//
//   function   parameters and assigned names live in registers,
//              variables of enclosing functions are reached through upvalues
//   class      named variables live in the class namespace (GETNAME/SETNAME)
//   module     named variables are globals
//
// Temporaries introduced by the lowering pass (`LY_*`) always live in
// registers. Their registers are reused when their live ranges do not overlap,
// a function can use up to MAX_REGISTERS registers (16 bit operands).
//

#include "ast/nodes.h"
#include "rvm/coverage.h"
#include "rvm/opcodes.h"
#include "rvm/value.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace lython {

namespace rvm {

struct VM;
struct ScopeAnalysis;

struct CompileError {
    std::string message;
    int         line = -1;
};

// what the source is (python's compile() modes)
enum class CompileMode
{
    Exec,    // a module: statements
    Eval,    // a single expression, the code returns its value
    Single,  // an interactive statement: the values of the expression statements are shown
             // (sys.displayhook)
};

struct CompileOptions {
    // the file name of the code (co_filename, tracebacks, SyntaxError.filename)
    std::string filename = "<string>";
    CompileMode mode     = CompileMode::Exec;
    // the module level variables are names of the frame namespace (GETNAME / SETNAME, python's
    // LOAD_NAME): the code of exec() / eval() runs with locals distinct from its globals.
    // The module prototype then takes its namespace as argument (Proto::uses_ns)
    bool namespace_scope = false;
    // record the source for the lines of the tracebacks (VM::sources), unless the file name
    // is a `<...>` pseudo file
    bool register_source = true;
    // fold the constant expressions (comptime/fold.h) when the VM does (VM::fold_constants)
    bool fold = true;
    // the folding resolves the names of the builtins, the Final constants and the pure functions
    // of the code: false for the code that can run with globals given when it runs (exec, eval,
    // compile(), a reloaded module: `exec("len(x)", {"len": f})`)
    bool fold_names = true;
};

// why the source could not be compiled
struct SyntaxErrorInfo {
    // the exception: SyntaxError, IndentationError, TabError, or RecursionError (the code is
    // nested too deeply)
    std::string kind = "SyntaxError";
    std::string msg;
    std::string filename;
    // 1-based like python, -1 when unknown
    int         lineno     = -1;
    int         offset     = -1;
    int         end_lineno = -1;
    int         end_offset = -1;
    // the source line (without its newline), empty when unknown
    std::string text;
    // the diagnostic printed by `lython rvm` (compile_source's error)
    std::string formatted;
};

struct Compiler {
    Compiler(VM& vm, std::string source);
    ~Compiler();

    // returns nullptr on error, see `error`
    Proto* compile_module(lython::Module* mod);

    // prefix of the temporaries of the lowered module (see ANormalForm::temp_prefix)
    std::string temp_prefix = "LY_";

    // see CompileOptions
    CompileMode mode            = CompileMode::Exec;
    bool        namespace_scope = false;

    // `from __future__ import annotations` (PEP 563): the annotations are stored as strings
    bool future_annotations = false;

    std::string error;
    // the error without its line, and its line (-1 when unknown)
    std::string error_message;
    int         error_line = -1;
    // the error is a RecursionDepthError: the module is nested too deeply
    bool too_deep = false;

    enum class ScopeKind
    {
        Module,
        Function,
        Class,
    };

    struct Block {
        enum Kind
        {
            Loop,
            Except,   // try body with handlers
            Finally,  // try body/handlers with a finally clause
            With,     // with body
            AsyncWith,  // async with body (exit_reg: bound __aexit__)
            Handler,  // except handler body
            StarHandler,  // except* handler body (exceptions it raises are collected)
            ExcInfo,      // finally clause run by an exception (it is being handled)
        } kind;

        // the number of exceptions being handled (Frame::handling) outside of the block
        int exc_depth = 0;

        int              continue_target = -1;
        std::vector<int> breaks;
        // the bound locals at each break (the state after the loop joins them)
        std::vector<std::set<int>> break_states;

        Array<StmtNode*>* finalbody = nullptr;
        int   exit_reg  = -1;        // with: bound __exit__
        int   exc_reg   = -1;        // handler: exception being handled
        int   flag_reg  = -1;        // except* handler: set by a bare `raise`
    };

    struct FuncState {
        FuncState* parent = nullptr;
        Proto*     proto  = nullptr;
        ScopeKind  kind   = ScopeKind::Function;

        // __qualname__ of the function / class, the annotation scope of type parameters is
        // transparent, a generator expression is not a function for its children (no `.<locals>`)
        std::string qualname;
        bool        transparent = false;
        bool        genexpr     = false;
        // async def: a coroutine, an async generator when it yields
        bool        is_async    = false;
        bool        async_gen   = false;

        // inlined comprehensions being compiled: their variables renamed to temporaries of
        // this scope (innermost last), see ScopeAnalysis::comprehension_renames
        std::vector<std::map<std::string, std::string>> renames;
        // the variable (renamed) of an inlined comprehension captured by a nested function
        std::set<std::string> captured;
        // the variables of the inlined comprehensions: their position among the named
        // locals (locals() order)
        std::map<std::string, int> slots;

        std::string key(std::string const& name) const {
            for (auto it = renames.rbegin(); it != renames.rend(); ++it) {
                auto found = it->find(name);
                if (found != it->end()) {
                    return found->second;
                }
            }
            return name;
        }

        std::unordered_map<std::string, int> locals;  // named variables living in registers
        std::set<std::string>                globals;
        std::set<std::string>                nonlocals;
        std::set<std::string>                assigned;  // class body names

        // class body: register of the __class__ cell of the methods (zero argument super())
        int class_cell = -1;
        // class body: register of its namespace, seen by its annotation scopes (python's
        // __classdict__)
        int classdict = -1;
        // an annotation scope of a class body (or nested in one): the names it does not bind
        // are looked up in the class namespace first (python's LOAD_FROM_DICT_OR_DEREF /
        // LOAD_FROM_DICT_OR_GLOBALS)
        bool sees_class = false;

        // registers of the named locals that are bound on every path reaching the
        // instruction being compiled, reads of the other locals are checked (CHECKBOUND);
        // {unreachable}: no path reaches it (after return, raise, break, continue)
        std::set<int> bound;

        // locals a nested function can unbind (nonlocal x; del x): every read is checked
        std::set<std::string> unstable;

        int freereg = 0;  // first free scratch register
        int nfixed  = 0;  // registers reserved for variables

        std::vector<Block> blocks;

        // the number of exceptions being handled at the instruction being compiled: the
        // except / finally clauses run by an exception it is in (PUSHEXCINFO / POPEXCINFO)
        int exc_depth = 0;

        std::map<std::string, int> kstrings;
        std::map<int64_t, int>     kints;
        std::map<uint64_t, int>    kfloats;
        int                        knone  = -1;
        int                        ktrue  = -1;
        int                        kfalse = -1;

        // the location of the instructions being emitted: the expression or statement being
        // compiled (Proto::lines, Proto::positions)
        int line     = -1;
        int col      = -1;
        int end_line = -1;
        int end_col  = -1;
    };

    // fs's location is the one of `node` (when it has one) until the end of the scope
    struct LocationScope {
        LocationScope(FuncState* fs, CommonAttributes const& node);
        ~LocationScope();
        FuncState* fs;
        int        line, col, end_line, end_col;
    };
    void set_location(CommonAttributes const& node);

    enum class VarKind
    {
        Local,
        Upval,
        Global,
        Name,
    };

    struct Var {
        VarKind     kind;
        int         index = -1;
        std::string name;
    };

    private:
    VM&         vm;
    std::string source;
    FuncState*  fs = nullptr;

    // names assigned at module level, the intrinsics (getattr, ...) are not
    // used when the module redefines them
    std::set<std::string> module_names;

    // inlined comprehensions defined and not called yet, by function name
    std::unordered_map<std::string, FunctionDef*> inline_defs;

    // Function states
    Proto* open_function(FuncState& state, ScopeKind kind, std::string const& name, ScopeAnalysis& scope);
    void   close_function(FuncState& state);

    // __qualname__ of a function or class named `name` defined in the current scope
    std::string qualify(std::string const& name) const;
    void   allocate_variables(ScopeAnalysis& scope, std::vector<std::string> const& params);

    // Code emission
    int  emit(Instruction i);
    int  emit_ABC(OpCode op, int a, int b, int c);
    int  emit_ABx(OpCode op, int a, int bx);
    int  emit_jump(OpCode op = OpCode::JMP, int a = 0);
    void patch(int jump, int target);
    void patch_here(int jump);
    int  here() const;

    // Registers
    int  alloc_reg(int n = 1);
    void free_to(int reg);

    // Constants
    int constant(TValue value);
    int constant_str(std::string const& value);
    int constant_import(std::string const& name, TValue fromlist, ImportMode mode);
    int constant_int(int64_t value);
    int constant_float(double value);
    int constant_node(ExprNode* node);

    // Variables
    Var  resolve(std::string const& name);
    int  upvalue_index(FuncState* state, std::string const& name);
    void store_name(std::string const& name, int src);
    void load_name(std::string const& name, int target);

    // Definite assignment of the named locals
    void check_bound(Var const& var);
    void join_breaks(std::vector<std::set<int>> const& break_states);
    void mark_bound(Var const& var);
    void unbind_deleted(Array<StmtNode*> const& body);
    bool is_intrinsic(std::string const& name);

    // Statements
    void compile_body(Array<StmtNode*>& body);
    void compile_stmt(StmtNode* stmt);
    void compile_if(If* n);
    void compile_while(While* n);
    void compile_for(For* n);
    void compile_try(Try* n);
    int  compile_star_handlers(Try* n, int orig);
    void compile_with(With* n, int item);
    void compile_async_with(With* n, int item);
    void compile_async_for(For* n);
    // `await`, `async for`, `async with` (what) must be in an async function
    void check_async(const char* what);
    // R[target] = await: steps the awaitable iterator R[it] (GETAWAITABLE), its yields go up
    void compile_await_loop(int it, int target);
    // await R[exitfn](None, None, None) (leaving an async with)
    void compile_async_exit(int exitfn);
    void compile_function(FunctionDef* n);
    void compile_class(ClassDef* n);
    void compile_return(StmtNode* n, ExprNode* value);
    void compile_jump_out(bool is_break);
    void store_target(ExprNode* target, int src);

    // emit the cleanup of the blocks above `level` (POPEXCEPT, finally bodies, __exit__)
    void unwind_blocks(int level);

    // Expressions
    void compile_expr(ExprNode* expr, int target);
    // an annotation: evaluated, or its source text with `from __future__ import annotations`
    void compile_annotation(ExprNode* expr, int target);
    int  operand(ExprNode* expr);  // register holding the value of expr (may allocate)
    void compile_call(Call* call, int target, bool discard);
    int  keyword_names(Call* call);
    // the call of an inlined comprehension (see is_inlined_comprehension)
    void compile_inlined(FunctionDef* def, Call* call, int target);
    // the keywords of a call (kind 2) or a class statement (kind 1) into the dict R[dict]
    void compile_keywords(Array<Keyword>& keywords, int dict, int kind);
    bool compile_intrinsic(Call* call, int target, bool discard);
    void compile_sequence(ExprNode* expr, int target);
    void compile_dict(ExprNode* expr, int target);
    void compile_fstring(JoinedStr* str, int target);

    // emit TEST + JMP, the jump is taken when truthy(test) == jump_if
    int compile_test_jump(ExprNode* test, bool jump_if);

    // the branches of the coverage (coverage.h): the compiler records one when VM::coverage is
    // set, its two sides are filled at the end of the block (Compiler::close_branch). A branch of
    // an `if` / `elif` chain is closed when the statement is over: its test is compiled where the
    // `if` was and its jumps are patched at the end
    bool collecting_coverage = false;
    int  add_branch(int pc, int kind, bool loop, bool exit_jump = false);
    void close_branch(int test, int jump, int kind, bool loop, bool exit_jump = false);
    // the line of the instruction the jumps of a statement land on, the target of the side that
    // leaves the statement (the exit of a loop, the end of an `if`): the report prints it when
    // that side never ran (`line 3: never jumped to 5`), never an empty target
    void set_exit_lines(std::vector<int> const& jumps);
    // the kind of the TEST the compiler is making now (coverage.h): the test of an `if` / `elif`
    // / `while`, an operand of an `and` / `or` chain or the test of a conditional expression. The
    // lowering compiles the operands of a chain one after another, so the kind of each one is set
    // where its test is compiled
    int branch_kind = 0;

    [[noreturn]] void fail(std::string const& message);
};

// Compile python source into a module prototype: parse, lower (A-Normal Form) and compile.
// Returns nullptr when the source is invalid (`error`). No semantic analysis is done, the names
// are resolved at run time: the entry point of compile() / exec() / eval(), the importer and
// the hosts (compile time VMs). The prototype is not rooted: run or pin it before the next
// allocation.
//
// The module prototype is run by calling a closure of it made with the globals
// (VM::new_closure), with the namespace dict as only argument when options.namespace_scope.
Proto* compile_code(VM& vm, std::string const& code, CompileOptions const& options, SyntaxErrorInfo& error);

// The front of compile_code: parse, check (sema: the compile time errors), adapt to the mode and
// fold the constants (options.fold): the tree compile_code lowers and compiles, nullptr when the
// source is invalid (`error`)
std::unique_ptr<lython::Module>
analyse_code(VM& vm, std::string const& code, CompileOptions const& options, SyntaxErrorInfo& error);

// parse, lower and compile a module, returns nullptr on error (see error: the formatted
// diagnostic)
Proto* compile_source(VM& vm, std::string const& code, std::string const& filename, std::string& error);

}  // namespace rvm
}  // namespace lython
