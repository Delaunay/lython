#pragma once

//
// Register based virtual machine (lua inspired)
//
// The VM executes prototypes produced by `rvm::Compiler` from lowered code
// (see lowering/anf.h). It is dynamically typed and does not need sema.
//
//  * 32-bit instructions, register machine (see opcodes.h)
//  * Each function has a constant table, nested prototypes and upvalue descriptors
//  * Closures capture variables through upvalues, open while the defining frame
//    is alive, closed (copied) when it returns
//  * Script to script calls do not recurse on the C++ stack
//  * Generators are coroutines: the suspended frame is kept by the generator object
//  * Exceptions are C++ exceptions (`ScriptError`) caught by the dispatch loop which
//    unwinds the script frames to the closest handler (like lua's longjmp)
//  * Mark & sweep garbage collector, only runs at safe points
//
// Usage
//
//    rvm::VM vm;
//    rvm::RunResult r = vm.run_source(code);   // parse + lower + compile + run
//

#include "mode.h"
#include "rvm/capabilities.h"
#include "rvm/coverage.h"
#include "rvm/limits.h"
#include "rvm/loader.h"
#include "rvm/loop.h"
#include "rvm/opcodes.h"
#include "rvm/value.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

namespace lython {
namespace rvm {

struct SyntaxErrorInfo;  // compiler.h

struct RunResult {
    bool        ok = true;
    std::string error;  // formatted traceback if the program raised
    TValue      value;
    // the exception the program raised (undef when it did not): what a caller that reports the
    // error itself needs (its type, its message). `error` is the text, this is the value.
    TValue exception;
    // the program raised SystemExit (sys.exit): the exit status of the process, `error` is
    // the message to print (str(code) when the code is not an int or None)
    bool        exited    = false;
    int         exit_code = 0;
    // why the run stopped (limits.h): Finished when it ran to its end, Exit on a SystemExit,
    // Exception on an exception the program did not catch, and the reason of the host when a
    // limit (Budget, Memory, Time, Output, Depth) stopped it
    StopReason  reason = StopReason::Finished;
    // the bytes written to the output of the VM (stdout + stderr)
    std::size_t output_bytes = 0;
    // the limit that stopped the run (limits.h, StopReason::Budget / Memory / Time / Output /
    // Depth), Finished when none did. `reason` holds the same value; `limit` is the one a thread
    // of the program ran into when the program joined it (threads.cpp): the join throws the limit
    // of the thread, and the host sees which one it was
    StopReason  limit = StopReason::Finished;
    std::string limit_message;
    // the message of the step budget of the program (the words of VM::budget_exhausted): the
    // threads of a program share its budget, so the join of a thread that ran out of steps reports
    // it even when the thread itself was stopped by another limit (threads.cpp)
    static std::string const& step_budget_message();
    // the prototypes the run made (VM::protos holds them): the coverage snapshots them once the
    // run is over (VM::snapshot_coverage)
    std::vector<Proto*> protos;
};

// Interned names used by the runtime
#define RVM_NAMES(X)          \
    X(__init__)               \
    X(__del__)                \
    X(__new__)                \
    X(__classcell__)          \
    X(__classdictcell__)      \
    X(__call__)               \
    X(__iter__)               \
    X(__next__)               \
    X(__len__)                \
    X(__bool__)               \
    X(__str__)                \
    X(__repr__)               \
    X(__format__)             \
    X(__hash__)               \
    X(__eq__)                 \
    X(__ne__)                 \
    X(__lt__)                 \
    X(__le__)                 \
    X(__gt__)                 \
    X(__ge__)                 \
    X(__contains__)           \
    X(__getitem__)            \
    X(__setitem__)            \
    X(__delitem__)            \
    X(__getattr__)            \
    X(__enter__)              \
    X(__exit__)               \
    X(__name__)               \
    X(__get__)                \
    X(__set__)                \
    X(__delete__)             \
    X(__set_name__)           \
    X(__init_subclass__)      \
    X(__package__)            \
    X(__all__)                \
    X(__class__)              \
    X(__dict__)               \
    X(__doc__)                \
    X(__match_args__)         \
    X(__neg__)                \
    X(__pos__)                \
    X(__invert__)             \
    X(__abs__)                \
    X(__index__)              \
    X(__int__)                \
    X(__float__)              \
    X(args)                   \
    X(value)                  \
    X(__cause__)              \
    X(__context__)            \
    X(__suppress_context__)   \
    X(__main__)               \
    X(__prepare__)            \
    X(__instancecheck__)      \
    X(__subclasscheck__)      \
    X(__mro_entries__)        \
    X(__qualname__)           \
    X(__module__)             \
    X(__slots__)              \
    X(__weakref__)            \
    X(metaclass)

struct Names {
#define X(name) String* name = nullptr;
    RVM_NAMES(X)
#undef X
};

// The builtin classes, held by the VM in C++ fields. collect() marks every class of these
// lists: a builtin class must be declared here (never in a plain field) so that it can not be
// freed when nothing else references it (the internal classes are not in the builtins dict)
#define RVM_BUILTIN_TYPES(X) \
    X(object)               \
    X(type)                 \
    X(none)                 \
    X(boolean)              \
    X(integer)              \
    X(floating)             \
    X(str)                  \
    X(list)                 \
    X(tuple)                \
    X(dict)                 \
    X(set)                  \
    X(frozenset)            \
    X(function)             \
    X(native)               \
    X(method_descriptor)    \
    X(wrapper_descriptor)   \
    X(method_wrapper)       \
    X(method)               \
    X(generator)            \
    X(coroutine)            \
    X(coroutine_wrapper)    \
    X(async_generator)      \
    X(async_generator_asend)  \
    X(async_generator_athrow) \
    X(anext_awaitable)      \
    X(iterator)             \
    X(list_iterator)        \
    X(tuple_iterator)       \
    X(str_iterator)         \
    X(str_ascii_iterator)   \
    X(bytes_iterator)       \
    X(dict_keyiterator)     \
    X(dict_valueiterator)   \
    X(dict_itemiterator)    \
    X(dict_reversekeyiterator)   \
    X(dict_reversevalueiterator) \
    X(dict_reverseitemiterator)  \
    X(set_iterator)         \
    X(range_iterator)       \
    X(longrange_iterator)   \
    X(list_reverseiterator) \
    X(callable_iterator)    \
    X(reversed)             \
    X(enumerate)            \
    X(zip)                  \
    X(map)                  \
    X(filter)               \
    X(range)                \
    X(dict_keys)            \
    X(dict_values)          \
    X(dict_items)           \
    X(mappingproxy)         \
    X(member_descriptor)    \
    X(typealias)            \
    X(typevar)              \
    X(typevartuple)         \
    X(paramspec)            \
    X(genericalias)         \
    X(uniontype)            \
    X(paramspecargs)        \
    X(paramspeckwargs)      \
    X(generic)              \
    X(slice)                \
    X(module)               \
    X(property)             \
    X(staticmethod)         \
    X(classmethod)          \
    X(super)                \
    X(code)                 \
    X(cell)                 \
    X(traceback)            \
    X(frame)                \
    X(textio)               \
    X(stdio_buffer)         \
    X(quitter)              \
    X(version_info)         \
    X(simplenamespace)      \
    X(complex)              \
    X(bytes)                \
    X(bytearray)            \
    X(bytearray_iterator)   \
    X(memoryview)           \
    X(memory_iterator)      \
    X(ellipsis)             \
    X(notimplemented_type)  \
    X(weakref)

#define RVM_BUILTIN_EXCEPTIONS(X) \
    X(BaseException)        \
    X(Exception)            \
    X(ArithmeticError)      \
    X(AssertionError)       \
    X(AttributeError)       \
    X(GeneratorExit)        \
    X(SystemExit)           \
    X(ImportError)          \
    X(ModuleNotFoundError)  \
    X(IndexError)           \
    X(KeyError)             \
    X(LookupError)          \
    X(NameError)            \
    X(NotImplementedError)  \
    X(OverflowError)        \
    X(MemoryError)          \
    X(EOFError)             \
    X(RecursionError)       \
    X(RuntimeError)         \
    X(Warning)              \
    X(DeprecationWarning)   \
    X(RuntimeWarning)       \
    X(SyntaxWarning)        \
    X(StopIteration)        \
    X(StopAsyncIteration)   \
    X(TypeError)            \
    X(UnboundLocalError)    \
    X(ValueError)           \
    X(ZeroDivisionError)    \
    X(UnicodeEncodeError)   \
    X(UnicodeDecodeError)   \
    X(BaseExceptionGroup)   \
    X(ExceptionGroup)       \
    X(OSError)              \
    X(PermissionError)      \
    X(FileNotFoundError)    \
    X(FileExistsError)      \
    X(IsADirectoryError)    \
    X(NotADirectoryError)   \
    X(InterruptedError)     \
    X(BlockingIOError)      \
    X(ChildProcessError)    \
    X(ConnectionError)      \
    X(BrokenPipeError)      \
    X(ConnectionAbortedError) \
    X(ConnectionRefusedError) \
    X(ConnectionResetError) \
    X(ProcessLookupError)   \
    X(TimeoutError)         \
    X(BufferError)          \
    X(ReferenceError)       \
    X(SyntaxError)          \
    X(IndentationError)     \
    X(TabError)

struct Builtins {
#define X(name) Class* name = nullptr;
    RVM_BUILTIN_TYPES(X)
    RVM_BUILTIN_EXCEPTIONS(X)
#undef X
};

// The input of the process the host gives a VM (VM::input_host), the same way its output is
// given by VM::out / VM::err: the embedder replaces it. Unlike a stream, a host can suspend the
// VM while it waits for the host's input (WebAssembly / JSPI: the JS event loop runs meanwhile,
// src/wasm/api.cpp asks the page for a line).
//
// The input of a host is line based: one line of text at a time, without its newline. A program
// that reads sys.stdin with a host sees every line ending with '\n' (readline, read, readlines,
// iterating over sys.stdin); input() gets the line as it is.
struct VMInput {
    virtual ~VMInput() = default;

    // reads one line of text (without its newline) into `line`; false at the end of the input
    // (input(): an EOFError, sys.stdin: the end). May suspend the VM (JSPI) and raise
    virtual bool line(VM& vm, std::string& line) = 0;
};

struct VM {
    // `caps`: what the VM may do besides computing (capabilities.h), everything by default
    explicit VM(Capabilities caps = Capabilities::all());
    ~VM();

    VM(VM const&)            = delete;
    VM& operator=(VM const&) = delete;

    // A VM made for a program the host does not trust (limits.h): the capabilities of
    // `options.caps`, the limits of `options.limits`, the native modules of `options.deny_modules`
    // refused (`import <name>`: a ModuleNotFoundError) and, when `options.root` is not empty,
    // FileRead / FileWrite scoped to that directory (PathScope, loader.h). A sandbox denies `_os`
    // and `threads` by default: they are the only natives that touch the OS besides the capability
    // gated ones. A sandbox with a root keeps `_os`: its paths are the ones of the root.
    // The VM is made here and moved into the caller (a VM is not copyable)
    static std::unique_ptr<VM> sandbox(SandboxOptions const& options);

    // Execution
    // ---------

    // parse, lower, compile and execute `code` as the module `__main__`
    RunResult run_source(std::string const& code, std::string const& filename = "<string>");

    // execute a compiled module prototype in the given module
    RunResult run_module(Proto* proto, Module* module);

    // Call any callable (reentrant)
    TValue call(TValue fn, CallArgs const& args);
    TValue call(TValue fn, std::initializer_list<TValue> args);

    // Generators
    //   returns false once the generator is exhausted
    // `thrown` (generator.throw / close) is raised where the generator is suspended
    bool resume(Generator* gen, TValue sent, TValue& out, TValue thrown = TValue::undef());
    // one step of the iterator `it` the generator `self` delegates to (yield from, await):
    // sends `sent`, returns true when `it` yields (out), false when it is done (out: its
    // return value); self->yieldfrom is `it` while it runs (self may be null)
    bool delegate(Generator* self, TValue it, TValue sent, TValue& out);

    // Coroutines (src/rvm/builtins.cpp)
    // the iterator `await v` steps: the coroutine itself, v.__await__(), ...
    TValue awaitable_iter(TValue v);
    // async for: v.__aiter__(), and the awaitable iterator of aiter.__anext__()
    TValue async_iter(TValue v);
    TValue async_next(TValue aiter);
    // the method `name` of the type of v bound to v (python's special method lookup)
    bool   type_method(TValue v, String* name, TValue& method);

    // the bytes written to the output of the VM since the last run (run_source / run_module):
    // the output of a run is counted from here, a VM whose host writes to VM::out is counted too
    std::size_t output_written = 0;
    // counts `bytes` written to the output of the VM (print(), the prompt of input(), the
    // writes of a stream) and stops the run over max_output (VM::count_output)
    void count_output(std::size_t bytes);
    // refuses the write before it happens: a sandbox with max_output gets at most max_output
    // bytes, a `print("x" * 10 ** 8)` does not write its 100 MB and then report the limit.
    // Returns false when the run must stop (StopReason::Output), true when `bytes` may be written
    bool may_write(std::size_t bytes) const;

    // Configuration
    // -------------
    // print() output: std::cout, or a buffer of the VM without the Output capability
    std::ostream*            out = nullptr;
    std::ostream*            err = nullptr;  // sys.stderr: std::cerr or a buffer
    // input(): std::cin with the Input capability, else null (a PermissionError) unless the
    // host sets it; VM::input_host below when the embedder gives one (it wins over `in`)
    std::istream*            in = nullptr;
    // the input of the process the host gives this VM (VMInput, set by the embedder before the
    // VM runs): input() and sys.stdin read through it instead of `in`. Null by default, the VM
    // then reads `in` (std::cin with the Input capability)
    std::unique_ptr<VMInput> input_host;
    // one line of the input (VM::input_host when there is one, else VM::in): false at the end
    // of the input. The errors of the missing capability are raised here
    bool read_input_line(std::string& line);
    // what was written to the buffers of a VM without the Output capability
    std::string captured_stdout() const;
    std::string captured_stderr() const;

    // the line and branch coverage of the run (coverage.h): set before the first run_source, the
    // compiler then records the branches of the prototypes it makes and the dispatch loop marks
    // the instructions they run. The reports read it once the program is over
    std::shared_ptr<Coverage> coverage;
    // the prototypes of the file `file` this VM holds (VM::protos), and the ones of the runs the
    // caller passes (`RunResult::protos`: the prototypes of a run that is over are not in
    // VM::protos any more), are snapshotted into its coverage record by line and by branch: the
    // record never keeps a Proto*, the prototypes belong to this VM and may be gone when the
    // report is printed
    void snapshot_coverage(std::string const& file, std::vector<Proto*> const& made = {});

    // Capabilities (capabilities.h): granted when the VM is made
    Capabilities const capabilities;
    bool allowed(Capability cap) const { return capabilities.has(cap); }
    // raise a PermissionError when the capability is missing: "`what` is not allowed ..."
    void require(Capability cap, std::string const& what);

    // Module loaders (loader.h) asked in order by the importer, in CPython's order: sys.path on
    // the disk (with FileRead) and the hosts' loaders (a MemoryFileSystem: wasm, tests) for the
    // directories of sys.path before the standard library, then the library (frozen in the
    // binary, then its directory on the disk: library.h; no capability needed), then the
    // directories after it (the library directory is in sys.path: prepare_sys)
    std::vector<std::shared_ptr<Loader>> loaders;
    // the directory the disk is scoped to (PathScope, loader.h): empty when the host did not
    // scope it (`--root=<dir>`), every path then reaches the disk as it is. The sandbox scopes
    // its DiskFileSystem (the imports of sys.path) and its os natives (rvm/os.cpp) with it, and a
    // thread of the program gets it back (ThreadJob, threads.cpp); the library directory is
    // outside the root by design and stays readable
    std::shared_ptr<PathScope> scope;
    // the standard library of the VM is the directory `dir` (instead of the frozen modules and
    // the default directory); empty: no library, the VM core only (`lython rvm --no-stdlib`)
    void set_library(std::string const& dir);
    // the directory of the standard library on the disk (its LibraryLoader), empty when none
    std::string const& library_dir() const;
    static bool        is_library_loader(Loader const& loader);
    // the initial sys.path (the importer then uses sys.path), run_source adds the directory
    // of the script; "." is added after them
    std::vector<std::string> path;
    // the directories the importer searches, in order: the live sys.path once prepare_sys filled
    // it (the program may have changed it), else the list prepare_sys will build (VM::path,
    // LYTHONPATH with the Environment capability, the library directory, ".")
    std::vector<std::string> search_path();
    // sys.argv, run_source makes it [filename] when it is empty
    std::vector<std::string> argv;
    // the source and the file of the main module (the first run_source): the threads (threads.cpp)
    // run the functions of __main__ in a new VM, which imports this code as __mp_main__
    std::string              main_source;
    std::string              main_file;
    // released first when the VM is destroyed: the resources the host gave the VM (the loops, the
    // handles). The threads of the program are not here: they are joined when the thread that
    // started them is over (threads.cpp, join_pending_threads), the VM of a thread may be
    // destroyed while one of its threads joins one of them
    std::vector<std::shared_ptr<void>> host_resources;
    // the file descriptors opened by os.open (rvm/os.cpp): closed with the VM
    std::shared_ptr<struct OpenFiles> open_files;
    int                      max_depth = 1000;
    // the AST depth the sandbox allows (0: the default of utilities/recursion.h, max_ast_depth);
    // VM::sandbox sets it on the thread of the VM, the recursive passes read it
    // (check_recursion / RecursionScope)
    int                      max_ast_depth = 0;
    // holds the thread_local override of the AST depth above, while the sandbox VM lives
    // (vm.cpp): null when the VM does not limit the depth
    std::unique_ptr<struct ASTDepthOverride> ast_depth;
    // the AST of the program is walked with the depth the VM allows (utilities/recursion.h,
    // ast_depth_allowed): a sandbox that limits the depth of its program limits the nesting of
    // its AST too, so a program of 200 nested parentheses does not compile under `--max-depth=3`
    // and run. The passes run on the thread of this VM; `less` is the number of levels the pass
    // holds above the expressions it walks (the module scope of the compiler is one)
    struct ASTDepthScope {
        ASTDepthScope(VM& vm, int less = 0);
        ~ASTDepthScope();
    };
    // the scope above, made for `vm`: null when the VM does not limit the depth of its AST
    static std::unique_ptr<ASTDepthScope> ast_depth_of(VM& vm, int less = 0);
    // Limits of the compile time VMs (comptime/fold.h), off by default
    //  max_object_size  the largest str / bytes (bytes), tuple / list (items), int (bits / 8) or
    //                   range (items) a native builds: a MemoryError above it (0: no limit).
    //                   Checked before the allocation where the size is known (repetition, int
    //                   `**` and `<<`, padding, range) and after it otherwise (intern, make_int)
    //  step_limited     every safe point (call, backward jump) uses one step of step_budget, a
    //                   RuntimeError once it is exhausted (raised again at every safe point
    //                   after that): the evaluation is bounded and deterministic
    //                   the natives too: a call of a native uses a step and the ones whose work
    //                   is not bounded by the size of their inputs (a quadratic search, the
    //                   decimal digits of a big int) charge VM::tick_native in their loop. The
    //                   charge comes off the same budget, so a run does at most step_budget of
    //                   work, natives included
    // fold the constants of the code it compiles (comptime/fold.h), `lython rvm --no-fold`
    bool                     fold_constants  = true;
    // the optimize level of the code it compiles (python's -O): 0 the default, 1 strips the
    // asserts and makes __debug__ false (`lython rvm -O`), 2 leaves room for -OO (the docstrings
    // are not dropped yet). See VM::set_optimize and ANormalForm::optimize
    int                      optimize         = 0;
    // the diagnostics of sema (NameError, TypeError, ... that python raises at runtime) stop
    // the compilation of the modules of the program, `lython rvm --strict`
    bool                     strict_sema     = false;
    // the dial of the analysis (docs/mode.rst): the mode the sema of the code this VM compiles
    // runs under. The default is the mode of a `.ly` file, the behaviour the VM has always had
    lython::Mode             analysis_mode   = lython::Mode::Lython;
    // the VM of the constant folding (Capabilities::comptime()), made when first needed
    std::unique_ptr<VM>      comptime_vm;
    std::size_t              max_object_size = 0;
    // the warnings of the VM (VM::warn) are raised as exceptions, whatever the filters of the
    // warnings module: an evaluation at compile time that warns is left to the program
    bool                     warnings_raise  = false;
    bool                     step_limited    = false;
    // the budget of the sandbox (SandboxOptions::limits.steps): the steps of a run are spent from
    // here (run_module), so a VM run twice does not get the budget twice
    int64_t                  step_budget_total = 0;
    // the budget of the sandbox is counted in the counter the threads of the program share
    // (steps_left, VM::steps_left): the budget is the one of the program, so a thread of it
    // spends the steps the program has left and not a budget of its own. The VM of a sandbox
    // holds it (VM::sandbox): the counter is the one of that program, and the runs of that VM
    // spend the budget of the sandbox, not a budget of their own
    bool                     shared_steps = false;
    // the steps left: the budget of the run (run_module), less the work the natives did. A thread
    // of the program starts from the steps its VM had left (ThreadJob), so the threads of a
    // program share the budget of the program that started them
    int64_t                  step_budget     = 0;
    // the limits the evaluation ran into (the step budget, max_object_size, max_depth): counted
    // even when the evaluated code catches the exception, the evaluation is not used then
    int64_t                  limits_hit      = 0;
    // a MemoryError when `size` is above max_object_size
    void check_size(std::size_t size) {
        if (max_object_size != 0 && size > max_object_size) {
            size_exceeded();
        }
        // the heap of a sandbox is bounded too: an object that would need more than the heap of
        // the run is a python MemoryError the guest may catch, and the run is marked so the next
        // safe point stops it with StopReason::Memory (VM::check_limits, VM::memory_overflow)
        if (heap_check != 0 && size > heap_check) {
            memory_overflow = true;
            size_exceeded();
        }
    }
    [[noreturn]] void size_exceeded();
    [[noreturn]] void budget_exhausted();
    // A native is opaque: once it is entered the dispatch loop is not running, so the interpreter
    // stops a loop that runs over step_budget only at its safe points. A quadratic native
    // (`s.count(t)`, the decimal digits of a big int, `int.from_bytes`) would run to the end
    // whatever the budget, as long as its inputs stay under max_object_size. The natives that can
    // run long charge VM::tick_native() where their work is done; the charge comes off the same
    // step_budget the interpreter counts, so the budget bounds a whole run (natives included, not
    // only the work between two safe points). The charge is nothing for a VM without a step
    // budget (one predictable branch), so a program runs as before.
    // charge `n` units of native work against step_budget. The natives call it once per loop
    // iteration (n == 1) or once per `n` bytes scanned: one step per 256 bytes, and never less
    // than one step (a shift alone would round a per iteration tick to zero, letting the loop run
    // to the end)
    void tick_native(std::size_t n = 1) {
        if (step_limited) {
            int64_t units = int64_t(n) >> native_work_shift;
            // VM::work: the counter the threads of a sandbox share, else step_budget
            work(units == 0 ? 1 : units);
        }
    }
    // one step per 256 bytes of input: the charge of a native whose cost is proportional to its
    // input, so that the budget bounds the bytes scanned without making the small inputs of a
    // folded program cost anything
    std::size_t native_work_shift = 8;
    // The natives that build the digits of a big int (repr, str, format) convert the value with
    // BigInt::to_string, which divides the magnitude again and again: its cost is quadratic in
    // the number of limbs, and the digits it returns are only known once it ran. Charge the
    // conversion from the size of the value it is given, before it runs.
    void tick_big_int(lython::BigInt const& value, int base = 10) {
        std::size_t limbs = value.limb_count();
        if (limbs < 2) {
            return;
        }
        // digits of the result: the bits of the value over the bits of one digit of `base`
        double digits = double(value.bit_length()) / (log2(double(base)) + 0.5);
        // the divisions of to_string: the limbs of the work value, divided by the limbs of one
        // chunk of `base` digits, each one costing the whole work value
        double chunks = double(limbs) / (log2(double(base)) / 32.0 + 0.5);
        tick_native(std::size_t(1.0 + limbs * chunks + digits));
    }
    // a limit of the host stopped the run (limits.h): a LimitError, a C++ exception carrying no
    // TValue, that no python `except` clause can catch. The unwinder passes it through every
    // frame; run_module records its `reason` and returns ok = false with one line of error
    [[noreturn]] void limit_hit(StopReason reason, std::string message);

    // The hard limits of a sandboxed run (VM::sandbox, rvm/limits.h): every one is off by
    // default (0 / false). The first four stop the run with a LimitError the guest cannot catch;
    // max_object_size and max_depth keep raising the python MemoryError / RecursionError, which
    // the guest may catch, and are recorded in limits_hit (and in the reasons below) anyway.
    //
    //  time_limit    the wall time of the run in seconds; checked at the safe points, in
    //                VM::step() and in the blocking waits (time.sleep, the event loop)
    //  memory_cap    the bytes of the VM heap (VM::memory_used, estimated); the heap is measured
    //                at the safe points and by collect()
    //  max_output    the bytes written to the output of the VM (VM::count_output)
    double     time_limit = 0;
    std::size_t memory_cap = 0;
    std::size_t max_output = 0;

    // the deadline of the run (VM::time_exceeded), 0 when there is no time limit: the wall time
    // the run started at plus time_limit. Set by run_module (the entry point of a run)
    std::chrono::steady_clock::time_point run_deadline;
    // the steps of the run (step_budget), shared with the threads it started (ThreadJob): the
    // threads of a program spend the budget of that program, they do not get one of their own.
    // The counter is made by VM::sandbox and by the threads of a program (ThreadJob), never by
    // the VM of the constant folding (comptime/fold.cpp), whose steps are its own
    std::shared_ptr<std::atomic<int64_t>> steps_left;
    // the steps of the run left in the counter above, kept here between the safe points: the
    // counter is written by the threads too, so reading it at every step would cost an atomic
    // load on a machine with several threads. Spent from the safe points only (VM::step), the
    // natives charge the counter directly (VM::work)
    int64_t steps_cache     = 0;
    // the steps the run spent since the counter was last read into steps_cache
    std::atomic<int64_t> steps_spent{0};
    // the steps left, read through the counter above (VM::steps_remaining): the natives that
    // bound their own work (the regex matcher, rvm/re.cpp) charge it to the budget
    int64_t steps_remaining() const;
    // the steps of the run left in the counter the threads share (VM::steps_left): the budget of
    // the run less what every thread of it spent. The steps of the safe points are read from
    // steps_cache, not from here: they are written back to the counter at the next sync (VM::step)
    int64_t steps_left_count() const;
    // the deadline of the blocking waits: the deadline of the run that is running now. A VM run
    // twice does not wait until the deadline of the run before it (VM::wait_deadline)
    std::chrono::steady_clock::time_point waits_deadline;
    // the bound of a blocking wait of a run with no wall time limit (VM::wait_bound): a thread
    // that never finishes does not hang the program that waits for it (threads.cpp, join)
    static constexpr double wait_bound_seconds = 30;
    // the bound of a blocking wait of a run with no wall time limit: the wall time of the run
    // when it has one, else the bound above (wait_bound_seconds). The wait is never unbounded,
    // a thread that never finishes does not hang the program that joins it
    double wait_bound() const;
    // the bound of a blocking wait of a thread a program started (threads.cpp): the wall time of
    // that thread, else the steps it has left (VM::steps_left_count) read as seconds, else
    // VM::wait_bound. A thread that spends its whole budget is joined by its program, and the
    // join of the program is not the only way that thread ends
    double wait_bound(int64_t steps) const;
    // true when max_depth was set by a limit (VM::sandbox): its RecursionError is then also
    // recorded as StopReason::Depth, the host sees it even when the guest catches it
    bool     depth_limited = false;
    // the reasons of the limits this VM ran into (Budget, Memory, Time, Output, Depth): counted
    // even when the guest caught the exception, so the host can see them (VM::limits_hit). The
    // vector is bounded: the first 64 reasons, then only the counter
    std::vector<StopReason> limits_reasons;
    // the RecursionErrors of the run (the depth of the frames): counted in limits_reasons while
    // it stays below the bound above
    std::size_t             depth_errors = 0;

    // the wall time is over: LimitError{StopReason::Time}
    [[noreturn]] void time_exceeded();
    // the heap is over memory_cap: LimitError{StopReason::Memory}
    [[noreturn]] void memory_exceeded();
    // one step of the budget, without the clock: the natives that do not return to a safe point
    // (sorted, str.join, the repetition, the BigInt paths, re) call it from their loops
    void step();
    // the steps of the run are read from the counter the threads share (steps_left) when it was
    // made: VM::step spends from steps_cache and writes the difference back, so a thread of the
    // program sees the steps its parent spent and the parent sees the ones the thread spent
    void sync_steps();
    // `n` steps at once: the natives whose work is not a loop of operations (the BigInt `**` and
    // `<<`, a regex match) estimate it (bits / 8, n) and charge it to the budget
    void work(int64_t n);
    // the checks of the safe points and of VM::step: the step budget and the wall time
    void check_limits();
    // the deadline of a wait (the blocking waits: time.sleep, the event loop): the deadline of
    // the run when the VM has a wall time limit, the epoch (no deadline) otherwise
    std::chrono::steady_clock::time_point wait_deadline() const;
    // the deadline passed (a wait ended after it): LimitError{StopReason::Time}
    void check_deadline(std::chrono::steady_clock::time_point deadline) const;
    // a wait of `deadline` ended without the condition it waited for: the run is over when the
    // wall time of its run is over (LimitError{StopReason::Time}), the wait ends otherwise
    // (the caller raises its own error)
    void check_wait(std::chrono::steady_clock::time_point deadline) const;
    // the bytes the VM holds now (VM::memory_used): the objects of the heap, sizeof(T) plus the
    // containers they hold, estimated (the string table, the frames and the pins are not counted)
    std::size_t memory_used() const;
    // the bytes `obj` holds: sizeof(T) plus the containers it holds (VM::memory_used)
    static std::size_t obj_size(GCObject* obj);
    // the bytes a native added to `obj` in place since it measured `before` = obj_size(obj)
    // (VM::count_grown): a list, a dict or a set grows without allocating an object, so
    // VM::alloc never sees it. The heap is measured again when it grew by memory_step
    void count_grown(GCObject* obj, std::size_t before);
    // re-estimates the heap and stops the run over memory_cap
    void check_memory();
    // the heap is measured every `memory_check` bytes (VM::memory_cap: the containers of the
    // objects grow without allocating one, a list of 10 ** 10 items included). The interval
    // scales with the heap measured last (VM::memory_step), so the walk of the heap is a handful
    // of times per doubling of the heap and not once per 4 KiB of it (that was O(heap^2))
    std::size_t memory_step = 1 << 16;
    // the heap a sandbox may hold (VM::heap_cap): the cap of the host, else max_object_size
    std::size_t heap_cap() const;
    // the heap the run may grow to (run_module: what the VM holds when the run starts, plus the
    // room the cap leaves): VM::check_limits stops the run above it
    std::size_t heap_limit = 0;
    // the heap a native may build an object in (VM::check_size): heap_limit of the run when the
    // host set a cap, 0 when it did not (then only max_object_size bounds the object)
    std::size_t heap_check = 0;
    // the bytes the objects allocated since the heap was last measured (VM::alloc): the heap is
    // measured again when it grew by memory_check, not at every allocation and not at every safe
    // point (a full walk of the heap at a safe point is what made a sandbox 50x slower). Reset by
    // VM::check_memory, so a program that only allocates small objects is never walked
    std::size_t heap_allocated = 0;
    // the bytes the collector freed since the heap was last measured (VM::collect): the heap is
    // measured again when it shrank by that much, so a program that frees its objects is measured
    std::size_t heap_freed = 0;
    // a limit stopped the run and the host is done with it (VM::shutdown, ~VM): the finalizers
    // and the atexit functions of a program that used its whole budget are not limited
    bool limits_off = false;
    // the phase of the end of the program (VM::shutdown): the atexit functions and the finalizers
    // run under a small budget and a short deadline of their own, so a `__del__` that loops for
    // ever does not hang the host. 0 when the phase is not running (or when the VM has no step
    // limit at all, then the finalizers are the python of a program that ran to its end)
    int64_t shutdown_budget = 0;
    std::chrono::steady_clock::time_point shutdown_deadline;
    // the steps the finalizers of a program may take, and the seconds they may take (VM::shutdown)
    static constexpr int64_t finalizer_steps  = 100000;
    static constexpr double  finalizer_seconds = 2.0;
    // an object above the heap of the sandbox asked for more than the cap allows: the python
    // MemoryError it raised may be caught by the guest, the next safe point stops the run anyway
    // (VM::check_limits)
    bool memory_overflow = false;
    // the nesting of the recursive natives (NativeRecursion)
    int                      native_depth = 0;
    // the recursion depth of this thread (the frames of the run and the natives that call back
    // into python): the RecursionError of push_frame counts it, so the vector of the reasons
    // above stays bounded
    int                      recursion_depth = 0;
    bool                     trace     = false;  // print executed instructions
    // > 0: collect at the first safe point after every `gc_stress` allocations (1: as often as
    // possible), to find the objects that are not rooted. Set from the LYTHON_GC_STRESS
    // environment variable when it holds a number
    std::size_t              gc_stress = 0;
    void set_gc_stress(std::size_t every) {
        gc_stress    = every;
        gc_threshold = every > 0 ? gc_count + every : std::max<std::size_t>(1 << 16, gc_count * 2);
    }
    // the optimize level of the code this VM compiles (python's -O / -OO): the asserts are
    // stripped by the lowering (ANormalForm::optimize) and __debug__ is false, so the
    // `if __debug__:` blocks go away too. Sets the level, the builtins `__debug__` and the
    // `debug` / `optimize` fields of sys.flags; call it before the first compilation
    void set_optimize(int level);

    // Allocation
    // ----------
    template <typename T>
    T* alloc() {
        T* obj      = new T();
        obj->gcnext = gc_objects;
        gc_objects  = obj;
        gc_count += 1;
        // the heap of a sandboxed VM is capped: the estimate is the one of VM::memory_used. The
        // bytes of the new object are charged to the heap, and the heap is measured again only
        // when it grew by memory_check (a container grows without allocating an object: a list of
        // 10 ** 10 items included, so the size of the object asked for is charged at once)
        if (memory_cap != 0) {
            std::size_t size = obj_size(obj);
            heap_allocated += size;
            if (size > memory_cap || heap_allocated >= memory_step) {
                check_memory();
            }
        }
        if (gc_count >= gc_threshold && gc_enabled) {
            gc_requested = true;
        }
        return obj;
    }

    String*  intern(std::string_view text);
    TValue   str(std::string_view text) { return TValue::object(intern(text)); }
    List*    new_list(std::vector<TValue> items = {});
    Tuple*   new_tuple(std::vector<TValue> items = {});
    Dict*    new_dict();
    Set*     new_set();
    Native*  new_native(std::string const& name, NativeFn fn, TValue self = TValue::undef());
    Class*   new_class(std::string const& name, std::vector<Class*> bases);
    // class statement / type(name, bases, ns): __qualname__ is taken out of the namespace
    void     set_class_qualname(Class* cls, Dict* ns);
    // name of the callee in the errors of DICTUPDATE (C = kind): `f()`, `__build_class__()`
    std::string keywords_owner(int kind, TValue fn);
    // Metaclasses: the metaclass of a class is `type` or its user metaclass (a subclass of type
    // held in GCObject::subclass, like the user subclasses of the builtin types)
    Class* metaclass_of(Class* cls) const { return cls->subclass != nullptr ? cls->subclass : b.type; }
    // the most derived metaclass of meta and of the classes of the bases (python's
    // _PyType_CalculateMetaclass), a TypeError on a conflict
    Class*  calculate_metaclass(Class* meta, Tuple* bases);
    // type.__new__(mcs, name, bases, ns, **kwargs): a new class of the metaclass mcs
    TValue  type_new(Class* mcs, CallArgs const& args);
    // an attribute defined by a user metaclass (the classes of its mro before type)
    TValue* meta_lookup(Class* meta, String* name);
    // type.__call__(cls, *args, **kwargs): __new__ then __init__ (the class call without the
    // __call__ of its metaclass)
    TValue  construct(TValue cls, CallArgs const& args);
    Frame*  prepare_construct(TValue fn, CallArgs const& args, TValue& result, bool& done);
    // __slots__: the value of the slot `m` of obj (AttributeError when it is not set), set it
    // (undef: delete it)
    TValue  member_get(Member* m, TValue obj);
    void    member_set(Member* m, TValue obj, TValue value);
    // the TypeError of an abstract class (abc): "Can't instantiate abstract class C ..."
    void    check_abstract(Class* cls);
    // fn(*pos, **kwargs) (kwargs may be null)
    TValue  call_kwargs(TValue fn, std::vector<TValue> pos, Dict* kwargs);
    // a new class is complete: __set_name__ of its descriptors, then
    // super(cls, cls).__init_subclass__(**kwargs) (kwargs may be null)
    void     class_created(Class* cls, Dict* ns, Dict* kwargs);
    // the builtin `base` (list, dict, set, tuple, int) value of an instance of its user subclass
    // `cls`, made from args
    TValue   new_builtin_subclass(Class* base, Class* cls, CallArgs const& args);
    // a __new__ defined in python (not object's or a builtin's)
    bool     is_user_new(TValue const* new_);
    // the builtin types whose values can carry a user subclass (class S(str))
    bool is_subclassable(Class* c) const {
        return c == b.list || c == b.dict || c == b.set || c == b.tuple || c == b.integer || c == b.str ||
               c == b.bytes || c == b.floating || c == b.complex || c == b.frozenset || c == b.bytearray ||
               c == b.weakref || c == b.enumerate || c == b.zip || c == b.map || c == b.filter ||
               c == b.reversed;
    }
    // an exception instance has its args, like BaseException.__new__
    TValue   new_instance(Class* cls, CallArgs const& args);
    Module*  new_module(std::string const& name);
    Closure* new_closure(Proto* proto, Dict* globals);
    TValue   new_complex(double real, double imag);
    // range(start, stop, step) (fast path when the values allow it, see Range)
    Range*   new_range(lython::BigInt const& start, lython::BigInt const& stop, lython::BigInt const& step);
    BigRange range_values(Range* r);  // the values of both representations
    // position of the int `item` in r: 1 found (index set), 0 not in r, -1 not an int
    int      range_find(Range* r, TValue item, lython::BigInt& index);
    TValue   new_bytes(std::string data);
    // Buffers (bytes.cpp): a bytearray of the buffer::ByteArray (an external one views memory of
    // the host), a memoryview of a view of `obj` (None: memory of the host kept alive by the
    // view's keepalive)
    TValue   new_bytearray(buffer::ByteArray data);
    TValue   new_memoryview(buffer::MemoryView view, TValue obj = TValue::none());
    // the buffer of a bytes-like object (bytes, bytearray, memoryview, an object with a
    // buffer_exporter): false when it has none
    bool     get_buffer(TValue v, buffer::MemoryView& out);
    // a bytearray can not be resized while views of it are held: the memoryviews nothing
    // references anymore (python frees them, a collection has not run yet) release their
    // export. Marks the reachable objects without sweeping
    void     release_unreachable_views(GCObject* exporter);
    // int from an arbitrary precision value (TValue::integer when it fits in int64)
    TValue   make_int(lython::BigInt const& value);
    // an object the VM keeps for its whole life (rooted by `permanent`, see collect())
    template <typename T>
    T* alloc_permanent() {
        T* obj = alloc<T>();
        permanent.push_back(obj);
        return obj;
    }
    TValue   ellipsis = TValue::none();  // the `...` singleton (permanent)
    TValue   not_implemented = TValue::none();  // NotImplemented (permanent)

    bool is_not_implemented(TValue const& v) const { return v.is_obj() && v.same(not_implemented); }

    // Object protocol (object.cpp)
    // ---------------
    Class* class_of(TValue v);
    bool   isinstance(TValue v, Class* cls);
    bool   issubclass(Class* cls, Class* base);
    bool   isinstance_any(TValue v, TValue classinfo);  // class, tuple of classes or union
    bool   issubclass_any(Class* cls, TValue classinfo);

    // Generic aliases and unions (builtins.cpp)
    // list[int]: a types.GenericAlias of origin and args (a tuple or a single value)
    // starred: *tuple[int] (an unpacked alias, __unpacked__)
    TValue new_generic_alias(TValue origin, TValue args, bool starred = false);
    // a | b of types: a types.UnionType (or the single type when a and b are the same),
    // undef when a or b can not be part of a union
    TValue type_or(TValue a, TValue b);

    bool        truthy(TValue v);
    std::string repr(TValue v);
    std::string to_str(TValue v);
    std::string format(TValue v, std::string const& spec);
    // object.__repr__, BaseException.__repr__ / __str__ (without the user overrides)
    // <module.Class object at 0x...> (a class: <class 'name'>, unless as_instance)
    std::string default_repr(TValue v, bool as_instance = false);
    std::string exception_repr(TValue v);
    std::string exception_str(TValue v);
    std::string type_name(TValue v);
    Class*      iterator_class(Iterator* it);  // list_iterator, dict_keyiterator, zip, ...

    // python hashes are 64 bits (Py_hash_t), size_t is 32 bits in wasm32
    uint64_t hash(TValue v);
    uint64_t user_hash(TValue method);  // calls a python __hash__, checks its result
    bool        equal(TValue a, TValue b);
    bool        less(TValue a, TValue b);

    // inplace: the operation of a *= b (its error messages say *=)
    TValue binop(OpCode op, TValue a, TValue b, bool inplace = false);
    TValue inplace(OpCode op, TValue a, TValue b);
    TValue unary(OpCode op, TValue a);
    TValue compare(OpCode op, TValue a, TValue b);
    bool   contains(TValue container, TValue item);

    TValue getattr(TValue obj, String* name);
    bool   try_getattr(TValue obj, String* name, TValue& out);
    // obj.name(...) (SELF): true when obj.name is a method of the class of obj that getattr would
    // bind to obj (a user function, a native method of a builtin value), `fn` is the function;
    // fills the inline cache of the instruction (null: none)
    bool   method_lookup(TValue obj, String* name, TValue& fn, AttrCache* cache);
    // Inline caches (AttrCache): what getattr / setattr found for an attribute of an instance
    void   fill_getattr_cache(Instance* inst, String* name, AttrCache& cache);
    void   fill_setattr_cache(Instance* inst, String* name, AttrCache& cache);
    // the version tag of a class (Class::version_tag), the classes of its mro get one
    uint64_t class_tag(Class* cls);
    uint64_t next_class_tag = 1;
    uint64_t next_dict_serial = 1;  // Dict::serial
    // the call of the native method `fn` bound to self (VM::bind) without the bound native
    TValue call_native_method(Native* fn, TValue self, CallArgs const& args);
    void   setattr(TValue obj, String* name, TValue value);
    void   delattr(TValue obj, String* name);
    // the attribute access without the user __getattribute__ / __setattr__ / __delattr__
    // (object.__getattribute__, ...); fallback: call __getattr__ when the attribute is missing
    bool   generic_getattr(TValue obj, String* name, TValue& out, bool fallback);
    void   generic_setattr(TValue obj, String* name, TValue value);
    void   generic_delattr(TValue obj, String* name);
    void   set_instance_class(TValue obj, TValue value);  // obj.__class__ = value
    [[noreturn]] void raise_no_attribute(TValue obj, String* name);
    // Class::hooks of a user class (after its namespace changed), class_hook_assigned updates
    // every user class when `name` is one of the hooks
    void   update_hooks(Class* cls);
    void   class_hook_assigned(String* name);
    bool   set_function_attr(Closure* fn, String* name, TValue value, bool del);
    void   set_generator_name(Generator* gen, String* name, TValue value);
    bool   hasattr(TValue obj, String* name);

    // lookup an attribute on the class hierarchy (no binding)
    TValue* lookup(Class* cls, String* name);
    bool    user_special(TValue v, String* name, TValue& method);
    bool    user_compare(OpCode op, TValue a, TValue b, TValue& result);
    // the builtin value of a str, bytes, int, float or complex subclass instance
    TValue  plain(TValue v);
    bool    builtin_equal(TValue a, TValue b);  // equal() without the user __eq__ of subclasses
    TValue  builtin_compare(OpCode op, TValue a, TValue b);
    TValue  builtin_binop(OpCode op, TValue a, TValue b, bool inplace = false);
    bool    builtin_comparable(TValue self, TValue other);

    // object whose user overrides are ignored while its builtin dunder runs
    // (super().__getitem__(i) from an overridden __getitem__)
    GCObject* builtin_dunder_of = nullptr;
    // lookup a special method on the type of `v`, bound to `v`
    bool special(TValue v, String* name, TValue& method);

    TValue  getitem(TValue obj, TValue key);
    void    setitem(TValue obj, TValue key, TValue value);
    void    delitem(TValue obj, TValue key);
    int64_t len(TValue v);

    TValue iter(TValue v);
    bool   next(TValue it, TValue& out);
    // collect an iterable into a vector
    std::vector<TValue> to_vector(TValue iterable);
    Set*                to_set(TValue iterable);  // a new set of the items
    // python's set algorithms (Objects/setobject.c: the order of the slots follows python's),
    // the new sets are of the kind of `so` (set or frozenset)
    Set* copy_set(Set* so);
    void update_set(Set* so, TValue other);  // set_update_internal: a set, a dict, an iterable
    Set* intersect_sets(Set* so, TValue other);
    Set* subtract_sets(Set* so, TValue other);
    void subtract_from_set(Set* so, TValue other);
    Set* xor_sets(Set* so, TValue other);
    void xor_into_set(Set* so, TValue other);

    // Exceptions
    // ----------
    TValue              make_exception(Class* cls, std::string const& message);
    [[noreturn]] void   raise(Class* cls, std::string const& message);
    [[noreturn]] void   raise_value(TValue exception);
    // OSError(err, os.strerror(err)[, filename[, None, filename2]]): the subclass of the errno
    // value (FileNotFoundError for ENOENT, ...), the filenames when they are not undef
    [[noreturn]] void   raise_os_error(int err, TValue filename = TValue::undef(), TValue filename2 = TValue::undef());
    // the OSError subclass of an errno value (OSError itself when it has none)
    Class*              os_error_class(int err);
    std::string         format_exception(TValue exc);
    // an exception raised while another one is being handled gets it as its __context__
    void                set_exception_context(TValue exc);
    // the text printed for an uncaught exception: the chain of its causes / contexts, then
    // its traceback and the exception
    std::string         format_uncaught(TValue exc);
    // the lines of a traceback, the outermost entry first: `  File "f.py", line 1, in f`
    // followed by the source line when it is known (`    f()`)
    std::vector<std::string> format_traceback(TValue tb);
    // the text of a line of a source file (python's linecache): the code compiled by
    // compile_source, else the file read from the disk; none for `<stdin>`, `<string>`...
    bool source_line(std::string const& file, int line, std::string& out);
    // the text of a source file read by the loaders the VM may use (capabilities): the disk
    // with FileRead, the memory file systems...
    bool read_source(std::string const& file, std::string& out);
    std::unordered_map<std::string, std::string> sources;
    // the coverage of the source of each file read before the constant folding (coverage.h):
    // its branches and the ranges of its `# pragma: no cover` comments, recorded once the code is
    // compiled (the branches the folding removed are then known) and erased: the source of a file
    // is read once, a second compilation of it does not add the same branches twice
    std::unordered_map<std::string, rvm::CoverageSource> coverage_sources;
    // the attributes of an exception that are not in its __dict__ (made when first used)
    ExcState&           exc_state(Instance* exc);
    // exc.args (a tuple) of an exception instance
    TValue              exc_args(TValue exc);
    void                set_exc_args(TValue exc, std::vector<TValue> args);

    // Exception groups (exception_group.cpp)
    // BaseExceptionGroup(message, exceptions) of class cls (args: message, exceptions)
    TValue new_exception_group(Class* cls, CallArgs const& args);
    // except* type: match is the part of rest matching type (None if nothing), rest the remainder
    void   except_star_match(TValue type, TValue& rest, TValue& match);
    // the exception leaving a try with except* handlers (None if none)
    TValue except_star_reraise(TValue orig, List* raised, List* reraised, TValue rest);
    // the traceback of an uncaught group: `entries` are its traceback (format_traceback)
    std::string format_exception_group(TValue exc, std::vector<std::string> const& entries);
    void   init_exception_groups();

    // Builtins
    // --------
    Builtins b;
    Names    names;
    Dict*    builtins = nullptr;
    // the native modules refused by the sandbox (VM::sandbox): their factory is taken out of
    // `builtins`, so `import <name>` raises a ModuleNotFoundError like a module that is not there
    void deny_module(std::string const& name);

    Dict*    modules  = nullptr;  // sys.modules
    // the event loop of this VM (rvm/loop.h, null until _loop is imported) and the name of its
    // backend ("libuv", "portable", "host"; "": the default one), chosen before the first import;
    // the host that does its waits (rvm/loop.h LoopHost, set by the embedder; own to this VM)
    std::unique_ptr<LoopBackend>        loop;
    std::string                         loop_backend;
    VMLoopHost                          loop_host;

    // The sys module (sys.cpp), made with the VM (permanent, like the objects below)
    Module*  sys_module      = nullptr;
    Module*  builtins_module = nullptr;  // `import builtins`: the module of the builtins dict
    TValue   sys_stdout      = TValue::none();  // sys.__stdout__ / sys.__stderr__
    TValue   sys_stderr      = TValue::none();
    TValue   sys_stdin       = TValue::none();  // sys.__stdin__ (reads VM::in)
    bool     sys_ready       = false;  // sys.path and sys.argv were filled from path / argv
    void     init_sys();
    // compile / exec / eval, SyntaxError, sys.displayhook (exec.cpp)
    void     init_exec();
    // what python prints for an uncaught SyntaxError: the file, line and caret of the error,
    // then `SyntaxError: msg`; empty for the other exceptions
    std::string format_syntax_error(TValue exc);
    // raise the SyntaxError (IndentationError, ...) of a source that does not compile
    [[noreturn]] void raise_syntax_error(SyntaxErrorInfo const& error);
    // fills sys.path and sys.argv from `path` and `argv` (once, before the first module runs)
    void     prepare_sys();
    // the current value of sys.<name> (undef when it was deleted)
    TValue   sys_attr(const char* name);
    // writes `text` to a file object: sys.__stdout__ / sys.__stderr__ directly, else through
    // its write method
    void     write_to(TValue file, std::string const& text);
    // the frame object of frames[index] (sys._getframe), made once per frame
    TValue   frame_object(std::size_t index);
    // a frame with a frame object returns: the object keeps its last line, locals and f_back
    void     detach_frame_object(Frame* frame);
    // the exception being handled (sys.exception()), None when there is none
    TValue   handled_exception();
    // the globals of a module made from a source file: __file__, __builtins__, ...
    void     set_module_file(Module* module, std::string const& file);

    // keywords: the keyword arguments the native accepts (see Native::keywords)
    void def(Class* cls, const char* name, NativeFn fn, const char* keywords = nullptr);
    void def(Dict* dict, const char* name, NativeFn fn, const char* keywords = nullptr);
    void def(const char* name, NativeFn fn, const char* keywords = nullptr) { def(builtins, name, fn, keywords); }

    // raise the TypeError of a call to `name` (qualified: `owner.name`) with keyword arguments
    // it does not accept; the keywords naming positional parameters of the spec are moved to
    // their position: `args` then points into `storage` (see VM::check_keywords)
    // the unbound call of a method of a builtin class: self (args[0]) is an instance of it
    void check_self(Native* native, CallArgs const& args);
    void check_keywords(const char* keywords, std::string const& owner, std::string const& name,
                        CallArgs& args, std::vector<TValue>& storage, int offset = 0);

    // Module import
    TValue import(std::string const& name, Dict* globals);
    // import a module of the standard library the VM core uses (open(): io, the generic classes:
    // typing): without the library, a ModuleNotFoundError naming what needed it (`feature`)
    TValue import_library(std::string const& name, const char* feature);
    // the exception is the ModuleNotFoundError of the module `name`
    bool   missing_module(TValue exception, std::string const& name);
    // warnings.warn(message, category, stacklevel) for the warnings of the VM (the frozen
    // warnings module is imported on first use)
    void warn(Class* category, std::string const& message, int stacklevel = 1);
    // the import statement (IMPORT, spec = (name, fromlist, ImportMode)): the VM's importer while
    // builtins.__import__ is the original one, else a call to the replacement like python
    TValue import_statement(Tuple* spec, Frame* frame);
    TValue import_native = TValue::none();  // the original builtins.__import__ (permanent)
    // raise an ImportError (or subclass) with its name / path attributes
    [[noreturn]] void raise_import(Class* cls, std::string const& message, std::string const& name,
                                   TValue path = TValue::none());
    // builtins.__import__(name, globals, locals, fromlist, level)
    TValue import_builtin(std::string const& name, Dict* globals, TValue fromlist, int level);
    TValue import_from(TValue module, String* name, Dict* globals);
    void   import_star(TValue module, Dict* target);
    std::string resolve_relative(std::string const& name, Dict* globals);

    // Garbage collector
    // -----------------
    void collect();
    // Roots: the builtins and modules dicts, the builtin classes (RVM_BUILTIN_TYPES,
    // RVM_BUILTIN_EXCEPTIONS), the interned names (RVM_NAMES), `permanent`, `protos`, `pins`,
    // the frames, `last_exception` and `traceback`. Any other heap object stored in a C++ field must be
    // reachable from one of them.
    std::vector<GCObject*> permanent;  // objects held by the VM for its whole life
    // values protected from the collector (native code holding references), see Pin
    std::vector<TValue> pins;
    // vectors of values held by native code, see PinVector
    std::vector<std::vector<TValue> const*> pinned_vectors;

    // Collection while native code is on the stack
    // ---------------------------------------------
    // The collector runs at the safe points of the interpreter, when `nogc` is 0. A native is
    // called with one NoGC level (prepare_call, new_builtin_subclass) and VM::call adds one: by
    // default nothing is collected while native code is on the stack, since it may hold values
    // in C++ variables the collector does not see.
    //
    // GC safe native code keeps every value it holds across a call back into the VM reachable
    // (its arguments are rooted by its caller, its temporaries by Pin / PinVector) and calls back
    // through call_rooted(), which adds no NoGC level. A GC safe native removes its own level
    // with a GCSafe guard (its first statement): the collection then happens inside its
    // callbacks (sorted(key=f), list(map(f, ...)), "".join(generator)).
    //
    // next(), to_vector() and resume() are GC transparent: they collect when the caller allows
    // it (nogc == 0) and root what they hold themselves.
    TValue call_rooted(TValue fn, CallArgs const& args);
    TValue call_rooted(TValue fn, std::initializer_list<TValue> args);  // the args are pinned

    // The dunder calls of the object protocol (equal, hash, compare: a user __eq__, __hash__,
    // __lt__) collect only inside a DunderGC scope, opened by GC safe native code whose
    // values (the compared ones, the container being built) are all pinned: the C++ code of
    // the interpreter that calls these helpers is not audited (it holds new containers).
    // `dunder_gc_depth` is frames.size() when the scope was opened: a nested interpreter (a
    // callback) does not collect in its own calls to the helpers
    std::size_t dunder_gc_depth = std::size_t(-1);
    TValue      call_dunder(TValue fn, std::initializer_list<TValue> args) {
        if (nogc == 0 && dunder_gc_depth == frames.size()) {
            return call_rooted(fn, args);
        }
        return call(fn, args);
    }

    // Weak references and finalizers (weakref.cpp)
    // -------------------------------------------
    // The collector does not run python code: after marking, the unreachable objects with a
    // finalizer (Class::has_del, a suspended generator) are queued in `finalize_queue` and
    // resurrected with what they reach (freed by a later collection if the finalizer did not
    // make them reachable again; GCObject::finalized: a finalizer runs once, PEP 442), then the
    // weak references to the objects that stay unreachable are cleared and their callbacks
    // queued in `weak_callbacks`. run_finalizers() calls them at the next safe point
    // (RVM_SAFEPOINT, gc.collect(), shutdown()), on the thread of the VM.
    std::unordered_map<GCObject*, std::vector<WeakRef*>> weakrefs;  // referent -> its references
    std::vector<TValue> finalize_queue;  // rooted
    std::vector<TValue> weak_callbacks;  // (callback, reference) pairs, rooted
    bool                finalizing = false;  // run_finalizers() is running
    uint32_t            del_epoch  = 1;      // Class::del_epoch: bumped when a __del__ changes
    bool                gc_enabled = true;   // gc.disable(): no automatic collection
    std::size_t         gc_alive   = 0;      // the objects left by the last collection
    int64_t             gc_thresholds[3] = {700, 10, 10};  // gc.set_threshold (not used)
    int64_t             gc_debug   = 0;
    void                init_weakref();  // weakref.cpp: weakref.ref, _weakref, gc, atexit
    // the functions registered with atexit (tuples (func, args, kwargs)), run by shutdown()
    List*               atexit_handlers = nullptr;  // permanent
    bool                shut_down = false;

    bool has_pending_finalizers() const { return !finalize_queue.empty() || !weak_callbacks.empty(); }
    // calls the queued finalizers and weak reference callbacks (nothing when nogc > 0 or when
    // they are already running): their exceptions are printed like CPython's unraisable ones
    void run_finalizers();
    // gc.collect(): collections until the finalizers queued by a collection ran and the objects
    // they did not resurrect were freed; the number of objects freed
    std::size_t full_collect();
    // the end of the program (python's Py_FinalizeEx): the atexit functions (last registered
    // first), the garbage, then the finalizers of the objects still alive (the referrers before
    // the objects they reference). Called by the hosts after the main module (and after printing
    // its error), else by ~VM; once
    void shutdown();
    // "Exception ignored in: <repr of obj>" and the traceback of exc on sys.stderr (python's
    // PyErr_WriteUnraisable); `where` replaces the default "Exception ignored in" prefix
    void write_unraisable(TValue exc, TValue obj, std::string const& where = "Exception ignored in");
    // the class whose __del__ applies to obj: an instance's class, the user subclass of a builtin
    // value, the metaclass of a class (null when there is none)
    Class* finalizer_class(GCObject* obj);
    bool   class_has_del(Class* cls);
    // the object needs its finalizer called before it is freed
    bool   needs_finalizer(GCObject* obj);
    // weakref.ref(obj) is allowed (else the TypeError "cannot create weak reference to 'X' object")
    bool   weakrefable(TValue obj);
    // weakref.ref(obj, callback) of class `cls` (weakref or a subclass): the plain reference
    // without callback is shared
    TValue new_weakref(Class* cls, TValue obj, TValue callback);
    // the direct subclasses of a class are kept up to date (Class::subclasses)
    void   link_subclass(Class* cls);
    void   unlink_subclass(Class* cls);

    struct Stats {
        std::size_t collections = 0;
        std::size_t freed       = 0;
        std::size_t instructions = 0;
        // the constant folding of the modules compiled by this VM (comptime/fold.h)
        std::size_t folded           = 0;  // expressions replaced by their constant
        std::size_t fold_evaluations = 0;  // evaluations in a compile time VM
        std::size_t fold_vms         = 0;  // compile time VMs made
        double      fold_seconds     = 0;
        std::size_t heap_measures    = 0;  // the walks of the heap of a sandbox (VM::check_memory)
    } stats;

    std::size_t object_count() const { return gc_count; }

    // Disassembler
    void disassemble(Proto* proto, std::ostream& out, int depth = 0);

    // Internals
    // ---------
    struct Status {
        TValue value;
        bool   yielded = false;
    };

    Status run(std::size_t base);

    Frame* new_frame(Closure* cl);
    void   free_frame(Frame* frame);
    void   push_frame(Frame* frame);
    void   pop_frame();
    void   close_upvals(Frame* frame, int level);
    void   close_upval(Frame* frame, int reg);  // the open upvalue of one register
    UpVal* find_upval(Frame* frame, int reg);

    void bind_args(Frame* frame, Closure* cl, CallArgs const& args);
    // prepare a frame for a script call; returns nullptr if `fn` is not a script callable
    Frame* prepare_call(TValue fn, CallArgs const& args, TValue& result, bool& done);

    void   build_mro(Class* cls);
    void   set_bases(Class* cls, TValue bases);
    TValue bind(TValue attr, TValue self, Class* cls);

    // the traceback entry of a frame, prepended to `next`
    Traceback* new_traceback(Frame* frame, TValue next);

    std::vector<Frame*>      frames;
    std::vector<Frame*>      frame_pool;
    // the containers whose repr is being made (recursive containers print `[...]`), not
    // rooted: they are on the C++ stack of the repr calls
    std::vector<GCObject*>   repr_stack;
    // the buffers of print() / sys.stderr without the Output capability
    std::unique_ptr<std::stringstream> capture_out;
    std::unique_ptr<std::stringstream> capture_err;
    // the traceback of `last_exception` (its __traceback__ as it is unwound, rooted)
    TValue                   traceback       = TValue::none();
    Frame*                   traceback_frame = nullptr;  // the frame of the first entry of `traceback`
    TValue                   last_exception = TValue::undef();
    std::vector<Proto*>      protos;  // compiled prototypes (rooted)
    // the interned strings by their text, weak: the collector removes the strings it frees
    struct StringTable {
        String* find(std::string_view text, std::size_t hash) const;
        void    insert(String* str, std::size_t hash);
        void    erase(String* str);  // when it is the interned string of its text

    private:
        struct Slot {
            std::size_t hash = 0;
            String*     str  = nullptr;  // null: empty, removed(): an erased string
        };
        static String* removed() { return reinterpret_cast<String*>(uintptr_t(1)); }
        void           resize(std::size_t size);

        std::vector<Slot> slots;
        std::size_t       live = 0;
        std::size_t       used = 0;  // live + removed
    };
    StringTable strings;

    GCObject*   gc_objects   = nullptr;
    std::size_t gc_count     = 0;
    std::size_t gc_threshold = 1 << 16;
    bool        gc_requested = false;
    int         nogc         = 0;  // > 0 when native code might hold unrooted values

    void mark_value(TValue const& v, std::vector<GCObject*>& gray);
    void mark_object(GCObject* obj, std::vector<GCObject*>& gray);
    void mark_table(HashTable& table, std::vector<GCObject*>& gray);
    void mark_frame(Frame* frame, std::vector<GCObject*>& gray);
    void traverse(GCObject* obj, std::vector<GCObject*>& gray);

    void init_builtins();  // builtins.cpp
    void init_bytes();     // bytes.cpp: the methods of bytes, bytearray and memoryview
    // the roots and the objects they reach are marked (collect, release_unreachable_views)
    void mark_reachable();
};

// VM being executed by the current thread, used by the hash table key functions
VM*& current_vm();

struct NoGC {
    NoGC(VM& vm): vm(vm) { vm.nogc += 1; }
    ~NoGC() { vm.nogc -= 1; }
    VM& vm;
};

// The first statement of a GC safe native: removes the NoGC level its caller added for it,
// see VM::call_rooted
struct GCSafe {
    GCSafe(VM& vm): vm(vm) {
        assert(vm.nogc > 0 && "GCSafe outside of a native");
        vm.nogc -= 1;
    }
    ~GCSafe() { vm.nogc += 1; }
    VM& vm;
};

// The dunder calls of equal / hash / compare can collect (see VM::dunder_gc_depth)
struct DunderGC {
    DunderGC(VM& vm): vm(vm), saved(vm.dunder_gc_depth) { vm.dunder_gc_depth = vm.frames.size(); }
    ~DunderGC() { vm.dunder_gc_depth = saved; }
    VM&         vm;
    std::size_t saved;
};

// The recursive natives (repr / str, ==, <, hash of nested containers) hold one per level: a
// container nested too deeply raises python's RecursionError ("maximum recursion depth exceeded
// `where`") instead of overflowing the C stack (the stack left is checked, and the nesting is
// limited like CPython's C recursion limit: wasm cannot measure the JS stack its frames use)
#if defined(__EMSCRIPTEN__)
constexpr int max_native_depth = 1000;
#else
constexpr int max_native_depth = 8000;
#endif
struct NativeRecursion {
    NativeRecursion(VM& vm, char const* where);
    ~NativeRecursion() { vm.native_depth -= 1; }

    NativeRecursion(NativeRecursion const&)            = delete;
    NativeRecursion& operator=(NativeRecursion const&) = delete;

    VM& vm;
};

// Values kept reachable until the end of the scope
struct Pin {
    Pin(VM& vm, std::initializer_list<TValue> values): vm(vm), base(vm.pins.size()) {
        vm.pins.insert(vm.pins.end(), values.begin(), values.end());
    }
    ~Pin() { vm.pins.resize(base); }

    void add(TValue v) { vm.pins.push_back(v); }

    // the i-th pinned value (the slots can be updated)
    TValue& operator[](std::size_t i) { return vm.pins[base + i]; }

    Pin(Pin const&)            = delete;
    Pin& operator=(Pin const&) = delete;

    VM&         vm;
    std::size_t base;
};

// The values of a vector kept reachable until the end of the scope (the vector must outlive
// the PinVector, it can grow). Default constructed, it pins nothing until pin()
struct PinVector {
    PinVector() = default;
    PinVector(VM& vm, std::vector<TValue> const& values) { pin(vm, values); }
    ~PinVector() {
        if (vm != nullptr) {
            assert(vm->pinned_vectors.back() == values);
            vm->pinned_vectors.pop_back();
        }
    }
    void pin(VM& v, std::vector<TValue> const& vec) {
        assert(vm == nullptr);
        vm     = &v;
        values = &vec;
        vm->pinned_vectors.push_back(values);
    }

    PinVector(PinVector const&)            = delete;
    PinVector& operator=(PinVector const&) = delete;

    VM*                        vm     = nullptr;
    std::vector<TValue> const* values = nullptr;
};

}  // namespace rvm

}  // namespace lython
