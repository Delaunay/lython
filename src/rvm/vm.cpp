#include "os/files.h"
#include "os/intrinsics.h"
#include "rvm/vm.h"
#include "comptime/fold.h"
#include "rvm/compiler.h"
#include "rvm/frozen.h"
#include "rvm/library.h"
#include "rvm/loop.h"
#include "rvm/object.h"

#include "ast/nodes.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "lowering/anf.h"
#include "parser/parser.h"
#include "sema/importlib.h"
#include "sema/sema.h"

#include <cctype>
#include <unordered_set>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <sys/stat.h>

namespace lython {
namespace rvm {

// joins the threads this thread started and has not joined yet (threads.cpp): the end of the
// program waits for the threads it started (VM::~VM)
void join_thread();
// the threads of this thread that are still running are stopped: the VM of each of them is over,
// so a thread that never finishes does not run the VM of a program that is destroyed
// (threads.cpp, stop_running_threads)
void stop_running_threads();

VM*& current_vm() {
    static thread_local VM* vm = nullptr;
    return vm;
}

namespace {
// make `vm` the current vm for the duration of a public entry point
struct ActiveVM {
    ActiveVM(VM* vm): previous(current_vm()) { current_vm() = vm; }
    ~ActiveVM() { current_vm() = previous; }
    VM* previous;
};
}  // namespace

// =============================================================================
// Opcodes
// =============================================================================

const char* opcode_name(OpCode op) {
    static const char* names[] = {
#define X(name, _) #name,
        RVM_OPCODES(X)
#undef X
    };
    return int(op) < int(OpCode::Count) ? names[int(op)] : "?";
}

OpMode opcode_mode(OpCode op) {
    static const OpMode modes[] = {
#define X(_, mode) OpMode::mode,
        RVM_OPCODES(X)
#undef X
    };
    return int(op) < int(OpCode::Count) ? modes[int(op)] : OpMode::ABC;
}

// =============================================================================
// Life cycle
// =============================================================================

// one line of the input: the host's when it gave one (VM::input_host), else the stream of the
// process (VM::in, std::cin with the Input capability). False at the end of the input
bool VM::read_input_line(std::string& line) {
    if (input_host) {
        require(Capability::Input, "input()");
        return input_host->line(*this, line);
    }
    if (in == nullptr) {
        require(Capability::Input, "input()");
        raise(b.RuntimeError, "input(): lost sys.stdin");
    }
    line.clear();
    return static_cast<bool>(std::getline(*in, line));
}

VM::VM(Capabilities caps): capabilities(caps) {
    ActiveVM active(this);
    if (allowed(Capability::Input)) {
        in = &std::cin;
    }
    if (allowed(Capability::Output)) {
        out = &std::cout;
        err = &std::cerr;
    } else {
        capture_out = std::make_unique<std::stringstream>();
        capture_err = std::make_unique<std::stringstream>();
        out         = capture_out.get();
        err         = capture_err.get();
    }

    loaders.push_back(std::make_shared<FrozenLoader>());
    if (!default_library_dir().empty()) {
        loaders.push_back(std::make_shared<LibraryLoader>(default_library_dir()));
    }
    loaders.push_back(std::make_shared<PathLoader>(std::make_shared<DiskFileSystem>()));

#define X(name) names.name = intern(#name);
    RVM_NAMES(X)
#undef X

    builtins = new_dict();
    modules  = new_dict();
    init_builtins();
    init_sys();
    init_exec();

    if (char const* stress = std::getenv("LYTHON_GC_STRESS")) {
        set_gc_stress(std::strtoull(stress, nullptr, 10));
    }
}

VM::~VM() {
    ActiveVM active(this);
    shutdown();
    // the threads the VM started end first. The threads of this thread are joined here (the end
    // of the program waits for them): a thread of this thread may be joining one of them while
    // this VM is destroyed, so the join is not held by the VM (threads.cpp, pending_joiners)
    join_thread();
    // the threads that are still running are stopped: the VM of each of them is over, so a thread
    // that never finishes does not run the VM of a program that is destroyed
    stop_running_threads();
    // the other resources the host gave the VM (the loops, the handles) end with it
    host_resources.clear();
    loop.reset();

    for (Frame* frame: frames) {
        if (frame->generator == nullptr) {
            delete frame;
        }
    }
    for (Frame* frame: frame_pool) {
        delete frame;
    }

    // the objects are deleted in any order: the memoryviews forget the exporters of the VM
    for (GCObject* obj = gc_objects; obj != nullptr; obj = obj->gcnext) {
        if (obj->kind == ObjType::MemoryView && static_cast<MemoryView*>(obj)->obj.is_obj()) {
            static_cast<MemoryView*>(obj)->view.detach();
        }
    }
    GCObject* obj = gc_objects;
    while (obj != nullptr) {
        GCObject* next = obj->gcnext;
        delete obj;
        obj = next;
    }
}

std::string VM::captured_stdout() const { return capture_out ? capture_out->str() : std::string(); }
std::string VM::captured_stderr() const { return capture_err ? capture_err->str() : std::string(); }

void VM::require(Capability cap, std::string const& what) {
    if (!allowed(cap)) {
        raise(b.PermissionError,
              what + " is not allowed: the VM has no '" + capability_name(cap) + "' capability");
    }
}

// =============================================================================
// Allocation
// =============================================================================

void VM::size_exceeded() {
    limits_hit += 1;
    // a sandbox reports the limit of the sandbox: the message of the compile time VM (the limits
    // of comptime/fold.h) is not what a host running an untrusted program ran into
    raise(b.MemoryError, memory_cap != 0 || max_object_size != 0
                             ? "the object is larger than the memory limit of this VM allows"
                             : "the object is larger than the limit of the compile time VM");
}

void VM::budget_exhausted() {
    step_budget = 0;
    // the counter the threads share is emptied too: a thread of this program spends the budget
    // of that program, it does not get one of its own once the program ran out of steps
    if (steps_left != nullptr) {
        steps_left->store(0, std::memory_order_relaxed);
    }
    limits_hit += 1;
    // a limit of the host (VM::sandbox): no python RuntimeError, the guest cannot catch it
    limits_reasons.push_back(StopReason::Budget);
    limit_hit(StopReason::Budget, "the program used its whole step budget");
}

// the message of the step budget of a program (VM::budget_exhausted throws it): the threads of a
// program share that budget, so the join of a thread that ran out of steps reports the same words
std::string const& RunResult::step_budget_message() {
    static std::string const message = "the program used its whole step budget";
    return message;
}

void VM::limit_hit(StopReason reason, std::string message) {
    limits_hit += 1;
    if (reason != StopReason::Budget) {
        limits_reasons.push_back(reason);
    }
    throw LimitError{reason, std::move(message)};
}

// the message of the step budget the threads of a program share: the join of a program whose
// thread ran out of steps reports it (RunResult::limit_message), the same words as the limit of
// the run itself
std::string step_budget_message() { return "the program used its whole step budget"; }

// the AST depth the recursive passes of this thread allow (0: the default of the VM, the
// max_ast_depth of utilities/recursion.h). VM::sandbox sets it for the thread that runs the VM
// (the passes run there); the destructor of the VM restores the previous one.
//
// thread_local, and the hook below is installed once and never taken out again: a thread of a
// program reads the hook while another thread of the same process writes it (the passes run on
// the thread of the VM that runs them), and a global would be a data race
thread_local int ast_depth_override = 0;
// the accessor the recursive passes read the limit through (utilities/recursion.h): it reads the
// override of the VM that lives on this thread
int ast_depth_accessor() { return ast_depth_override; }
// installed once, before main: no thread exists yet, so no pass reads the hook while it is
// written. It reads a thread_local, so a thread that runs no VM reads 0 and the default
[[maybe_unused]] static bool const ast_depth_hook_installed = (lython::ast_depth_limit_hook = &ast_depth_accessor, true);
struct ASTDepthReset {
    ASTDepthReset() {
        previous = ast_depth_override;
        ast_depth_override = 0;
    }
    ~ASTDepthReset() { ast_depth_override = previous; }
    // the override of the VM of this thread is cleared at the entry point of a run: the passes of
    // the run read the depth of the VM that runs it (VM::run_source sets it from VM::max_ast_depth),
    // never the one of a VM of an earlier run of the same thread. The hook itself stays installed
    // (see above)
    void release() { ast_depth_override = previous; }
    int previous = 0;
};

// the AST depth of the passes of a run of `vm`: the one of that VM (VM::max_ast_depth), 0 when it
// does not limit it. VM::run_source sets the override from it at the entry point of every run, so
// a VM that limits the depth of its program limits the nesting of its AST too and a VM that does
// not is walked with the default of utilities/recursion.h
int ast_depth_of_run(VM const& vm) { return vm.max_ast_depth; }

struct ASTDepthOverride {
    explicit ASTDepthOverride(int depth) {
        if (depth <= 0) {
            return;
        }
        previous           = ast_depth_override;
        ast_depth_override = depth;
    }
    ~ASTDepthOverride() {
        if (previous != 0 || ast_depth_override != 0) {
            ast_depth_override = previous;
        }
    }
    int previous = 0;
};

// the AST of the program is walked with the depth the VM allows (utilities/recursion.h,
// ast_depth_allowed): a sandbox that limits the depth of its program limits the nesting of its
// AST too. The passes run on the thread of the VM; `less` is the number of levels the pass holds
// above the expressions it walks (the module scope of the compiler is one)
VM::ASTDepthScope::ASTDepthScope(VM& vm, int less) {
    if (vm.max_ast_depth > 0) {
        ast_depth_override = std::max(vm.max_ast_depth - less, 1);
    }
}

// the depth of the passes of the next analysis of this thread: the one of `vm`. A VM that does not
// limit the depth of its program leaves the default of utilities/recursion.h, and the override of
// a VM of an earlier analysis is not read here
VM::ASTDepthScope::~ASTDepthScope() { ast_depth_override = 0; }

std::unique_ptr<VM::ASTDepthScope> VM::ast_depth_of(VM& vm, int less) {
    return vm.max_ast_depth > 0 ? std::make_unique<VM::ASTDepthScope>(vm, less) : nullptr;
}


// the bound of a blocking wait of a run with no wall time limit: the wall time of the run when it
// has one, else the bound of a VM with no limit at all (wait_bound_seconds)
double VM::wait_bound() const {
    return time_limit != 0 ? time_limit : wait_bound_seconds;
}

// the bound of a blocking wait of a thread a program started: the wall time of that thread, else
// the steps it has left read as seconds (a thread that spends its whole budget is over in a
// fraction of a second: the join of the program that started it ends it, and the program is not
// waited for here), else the bound of a VM with no limit
double VM::wait_bound(int64_t steps) const {
    if (time_limit != 0) {
        return time_limit;
    }
    if (steps_left != nullptr) {
        return std::max<double>(static_cast<double>(steps) / 100000.0, wait_bound_seconds / 100.0);
    }
    return wait_bound();
}

void VM::time_exceeded() {
    limit_hit(StopReason::Time, "the program used its whole wall time limit");
}

void VM::memory_exceeded() {
    limit_hit(StopReason::Memory, "the program used more memory than its limit allows");
}

void VM::step() {
    // the limits are off: a limit stopped a run and the host is done with it (VM::shutdown, the
    // end of the phase of the finalizers). The finalizers and the atexit functions of a program
    // that is over are python code of that program, and a `__del__` that loops must not throw a
    // limit out of them
    if (limits_off || !step_limited) {
        return;
    }
    // the phase of the end of the program (VM::shutdown): the finalizers and the atexit functions
    // run under a small budget and a short deadline of their own, so a `__del__` that loops for
    // ever does not hang the host. The LimitError it throws is caught there (weakref.cpp)
    if (shutdown_budget > 0) {
        if (--shutdown_budget <= 0 || std::chrono::steady_clock::now() >= shutdown_deadline) {
            limit_hit(StopReason::Budget, "the finalizers of the program did not finish");
        }
        return;
    }
    // the steps the threads of this run spent are read once at the safe point, not at every
    // step: an atomic load per instruction is what made a program of a few million steps take
    // minutes on a machine with several threads
    if (steps_left != nullptr) {
        // the steps of this run are spent from the budget of the run (run_module), not from the
        // budget of the sandbox: a VM run twice gives the budget twice (VM::steps_cache)
        if (steps_cache <= 0) {
            // the cache is empty: the steps of this run are read from the counter the threads of
            // the program share, at the safe point of the run and not at every step
            sync_steps();
            if (steps_cache <= 0) {
                budget_exhausted();
            }
        }
        steps_cache -= 1;
        steps_spent  = steps_spent.load(std::memory_order_relaxed) + 1;
        return;
    }
    if (step_budget-- <= 0) {
        budget_exhausted();
    }
}

void VM::work(int64_t n) {
    if (limits_off || !step_limited || n <= 0) {
        return;
    }
    // the phase of the end of the program is under its own budget (VM::step above)
    if (shutdown_budget > 0) {
        return;
    }
    // the natives bound their own work: the charge goes to the counter the threads share when
    // there is one. A charge the slice of this VM covers is spent from it like the steps of
    // VM::step (written back at the next sync), so a native that ticks per iteration does not
    // touch the atomic counter every time
    if (steps_left != nullptr) {
        if (steps_cache > n) {
            steps_cache -= n;
            steps_spent = steps_spent.load(std::memory_order_relaxed) + n;
            return;
        }
        sync_steps();
        steps_left->fetch_sub(n, std::memory_order_relaxed);
        sync_steps();
        if (steps_cache <= 0) {
            budget_exhausted();
        }
        return;
    }
    step_budget -= n;
    if (step_budget <= 0) {
        budget_exhausted();
    }
}

// the steps of the run are read from the counter the threads share (steps_left): what this VM
// spent since the last read is written back to it, what the other threads spent is read into
// steps_cache. Called at the safe points only (VM::step): the counter is not read per instruction
void VM::sync_steps() {
    if (steps_left == nullptr) {
        return;
    }
    int64_t spent = steps_spent.exchange(0, std::memory_order_relaxed);
    if (spent != 0) {
        steps_left->fetch_sub(spent, std::memory_order_relaxed);
    }
    // a slice of the counter, not all of it: each VM comes back to the counter every
    // `steps_slice` steps, so the threads of a run spend one budget and not one each
    constexpr int64_t steps_slice = 1024;
    steps_cache = std::clamp<int64_t>(steps_left->load(std::memory_order_relaxed), 0, steps_slice);
}

void VM::check_limits() {
    // the limits are off for the end of the program (VM::shutdown): the atexit functions and the
    // finalizers of a program that is over are not limited, and a limit that stopped its run must
    // not be thrown out of them (a `__del__` that loops would take the host down)
    if (limits_off) {
        return;
    }
    // the phase of the end of the program (VM::shutdown): the finalizers run under the budget and
    // the deadline of that phase (VM::step), not under the limits of the run that is over
    if (shutdown_budget > 0) {
        step();
        return;
    }
    step();
    // an object above the heap of the sandbox raised a python MemoryError the guest may have
    // caught: the run stops here anyway (limits.h, StopReason::Memory)
    if (memory_overflow) {
        memory_exceeded();
    }
    // the heap is measured here and not at every allocation: the containers of the objects grow
    // without allocating one (a list of 10 ** 10 items included), so the estimate is re-read at
    // the safe points and after a collect(). Only when the heap grew since it was last measured
    // (VM::heap_allocated): a full walk of the heap at every safe point is what made a sandbox
    // 50x slower than the same program without one
    if (memory_cap != 0 && heap_allocated >= memory_step) {
        check_memory();
    }
    // the clock is read last: a run without a wall time limit is never stopped by it
    if (time_limit != 0 && std::chrono::steady_clock::now() >= run_deadline) {
        time_exceeded();
    }
}

std::chrono::steady_clock::time_point VM::wait_deadline() const {
    // the wall time of the run (VM::time_limit): the wait ends at the deadline of the run that is
    // running now, the epoch (no deadline) when the VM has none
    if (time_limit == 0) {
        return {};
    }
    return waits_deadline;
}

void VM::check_deadline(std::chrono::steady_clock::time_point deadline) const {
    // the epoch is "no deadline": a wait of a run without a wall time limit is never ended by one
    if (deadline.time_since_epoch().count() != 0 && std::chrono::steady_clock::now() >= deadline) {
        const_cast<VM*>(this)->time_exceeded();
    }
}

// a wait ended without the condition it waited for (threads.cpp: join, the channels, the event
// loop): the run is over when the wall time of its run is over, the wait ends otherwise and the
// caller raises its own error (the timeout of the wait it was given)
void VM::check_wait(std::chrono::steady_clock::time_point deadline) const {
    if (time_limit != 0 && std::chrono::steady_clock::now() >= deadline) {
        const_cast<VM*>(this)->time_exceeded();
    }
}

void VM::count_output(std::size_t bytes) {
    output_written += bytes;
    if (max_output != 0 && output_written > max_output && !limits_off) {
        limit_hit(StopReason::Output, "the program wrote more than its output limit allows");
    }
}

bool VM::may_write(std::size_t bytes) const {
    // a VM without an output limit writes whatever it is asked to
    if (max_output == 0 || limits_off) {
        return true;
    }
    if (output_written + bytes > max_output) {
        // the write is refused: the run stops at the next safe point with StopReason::Output, the
        // bytes over the limit are not written
        const_cast<VM*>(this)->limit_hit(
            StopReason::Output, "the program wrote more than its output limit allows");
        return false;
    }
    return true;
}

// the steps the run has left (VM::step, VM::work): what a native charges its own work to
int64_t VM::steps_remaining() const {
    if (steps_left != nullptr) {
        return steps_left_count();
    }
    return std::max<int64_t>(step_budget, 0);
}

// the steps of the run left in the counter the threads share: the budget of the run less what
// every thread of it spent. The steps of the safe points are not written back to the counter yet
// (steps_spent), so they are read here too
int64_t VM::steps_left_count() const {
    if (steps_left == nullptr) {
        return steps_remaining();
    }
    int64_t left = steps_left->load(std::memory_order_relaxed);
    left -= steps_spent.load(std::memory_order_relaxed);
    return std::max<int64_t>(left, 0);
}

// The heap of a sandboxed VM (VM::memory_cap): sizeof(T) of every object plus the containers it
// holds. The estimate is coarse on purpose (the string table, the frames and the pins are not
// counted, the capacity of a vector is not its size): it is a wall the guest cannot grow past,
// not an accounting of the allocator.
// the bytes `obj` holds: sizeof(T) plus the containers it holds (VM::memory_used). The sizeof of
// the object itself is 64 bytes for every kind (the largest of the VM's own types, an upper
// bound of the small ones: the estimate is a wall, not an accounting)
std::size_t VM::obj_size(GCObject* obj) {
    std::size_t size = 64;
    switch (obj->kind) {
    case ObjType::String:
        size += static_cast<String*>(obj)->data.capacity();
        break;
    case ObjType::List:
        size += static_cast<List*>(obj)->items.size() * sizeof(TValue);
        break;
    case ObjType::Tuple:
        size += static_cast<Tuple*>(obj)->items.size() * sizeof(TValue);
        break;
    case ObjType::Dict:
        size += static_cast<Dict*>(obj)->table.entries.size() * sizeof(HashTable::Entry);
        break;
    case ObjType::Set:
        size += static_cast<Set*>(obj)->table.entries.size() * sizeof(HashTable::Entry);
        break;
    case ObjType::Bytes:
        size += static_cast<Bytes*>(obj)->data.capacity();
        break;
    case ObjType::Long:
        size += static_cast<Long*>(obj)->value.bit_length() / 8 + 8;
        break;
    case ObjType::Proto:
        size += static_cast<Proto*>(obj)->code.size() * sizeof(uint64_t);
        break;
    case ObjType::Instance:
        size += static_cast<Instance*>(obj)->attrs_.entries.size() * sizeof(HashTable::Entry);
        break;
    case ObjType::Iterator:
        size += static_cast<Iterator*>(obj)->subs.size() * sizeof(TValue);
        break;
    default:
        break;
    }
    return size;
}

std::size_t VM::memory_used() const {
    std::size_t total = 0;
    for (GCObject* obj = gc_objects; obj != nullptr; obj = obj->gcnext) {
        total += obj_size(obj);
    }
    return total;
}

// the heap is measured here and not at every allocation: the containers of the objects grow
// without allocating one (a list of 10 ** 10 items included), so the estimate is re-read every
// memory_check allocations and at the safe points (VM::check_limits). The heap the run may grow
// to is heap_limit (run_module), not the cap of the host alone: a VM run twice does not get the
// whole cap twice
void VM::check_memory() {
    // the limits are off for the end of the program (VM::shutdown, ~VM): the objects still alive
    // are collected there, and a program that used its whole memory is not stopped again by it
    if (limits_off || shut_down || memory_cap == 0) {
        heap_allocated = 0;
        heap_freed     = 0;
        return;
    }
    std::size_t used = memory_used();
    stats.heap_measures += 1;
    if (used > heap_limit) {
        memory_exceeded();
    }
    // the interval of the next measure scales with the heap measured here: a program that grows
    // to the cap is walked a handful of times per doubling of the heap, and a program that stays
    // small is walked at the small default (memory_step). A fixed interval made the growth of the
    // heap quadratic (a full walk of the heap every 4 KiB of it)
    memory_step = std::max<std::size_t>(64 << 10, std::max<std::size_t>(used / 8, memory_cap / 64));
    // the heap is measured now: the bytes counted since the last measure are spent
    heap_allocated = 0;
    heap_freed     = 0;
}

// the bytes a native added to `obj` in place (a list, a dict or a set that grew without
// allocating an object, VM::alloc never sees it): `before` is VM::obj_size of `obj` before the
// native grew it. Only the growth is charged, so `l.append(x)` costs its item and not the whole
// list again, and `l.extend(l)` is charged the bytes it doubled the list by
void VM::count_grown(GCObject* obj, std::size_t before) {
    if (memory_cap == 0) {
        return;
    }
    std::size_t size = obj_size(obj);
    size             = size > before ? size - before : 0;
    heap_allocated += size;
    if (size > memory_cap || heap_allocated >= memory_step) {
        check_memory();
    }
}

// the heap a sandbox may hold: the cap of the host when it set one, else the size of the largest
// object a native may build (VM::check_size). `[0] * 10 ** 10` then raises the python
// MemoryError of repeat_size, the guest may catch it, and the next safe point stops the run with
// StopReason::Memory anyway (the heap the object would have needed is above the cap).
std::size_t VM::heap_cap() const {
    if (memory_cap != 0) {
        return memory_cap;
    }
    return max_object_size;
}

// the heap of a VM the host did not bound (no memory cap, no max_object_size): a program may
// still not grow the heap without end, so the sandbox keeps a default cap of its own
constexpr std::size_t default_memory_cap = std::size_t(1) << 30;  // 1 GiB

// the native modules a sandbox refuses (VM::sandbox): their factory is taken out of `builtins`,
// `import <name>` then finds no module like one that is not there
void VM::deny_module(std::string const& name) {
    builtins->table.erase(str("__native_module_" + name));
}

// the natives a sandbox refuses when the host denied no module: `_os` and `threads`, the only
// ones that touch the OS besides the capability gated ones (_time, _loop, _random). A sandbox
// that scoped the disk keeps `_os`: its paths go through the root (PathScope), and without it
// the program could not read the directory it was scoped to
std::vector<std::string> default_denied_modules(Capabilities const& caps, bool scoped) {
    std::vector<std::string> denied;
    if (!scoped) {
        denied.push_back("_os");
    }
    if (!caps.has(Capability::Threads)) {
        denied.push_back("threads");
    }
    return denied;
}

std::unique_ptr<VM> VM::sandbox(SandboxOptions const& options) {
    std::unique_ptr<VM> vm = std::make_unique<VM>(options.caps);

    // the hard limits of the run (limits.h): every one is off by default, 0 keeps the default
    // of the VM (max_object_size and max_depth keep their compile time defaults)
    if (options.limits.steps > 0) {
        vm->step_limited      = true;
        vm->step_budget_total = options.limits.steps;
        vm->step_budget       = options.limits.steps;
        // the steps of the run are counted in a counter the threads of the program share (the
        // ThreadJob of each of them holds it), so a thread cannot outlive the budget of the
        // program that started it
        vm->steps_left = std::make_shared<std::atomic<int64_t>>(options.limits.steps);
        vm->shared_steps = true;
    }
    if (options.limits.max_object_size > 0) {
        vm->max_object_size = options.limits.max_object_size;
    }
    if (options.limits.max_depth > 0) {
        vm->max_depth     = options.limits.max_depth;
        vm->depth_limited = true;
        // the AST of the program is nested no deeper than the VM (the recursive passes read it
        // through check_recursion / RecursionScope, on the thread of this VM)
        vm->max_ast_depth = options.limits.max_depth;
        vm->ast_depth     = std::make_unique<ASTDepthOverride>(options.limits.max_depth);
    }
    if (options.limits.memory > 0) {
        vm->memory_cap = options.limits.memory;
    }
    // the heap of the sandbox is bounded even when the host set no cap: the largest object a
    // native may build (VM::check_size) is the bound of the heap, so a huge repetition stops the
    // run with StopReason::Memory at the next safe point
    if (vm->heap_cap() == 0) {
        vm->memory_cap = default_memory_cap;
    }
    if (options.limits.seconds > 0) {
        vm->time_limit = options.limits.seconds;
    }
    if (options.limits.output > 0) {
        vm->max_output = options.limits.output;
    }

    // the modules refused: `_os` and `threads` by default, the only natives that touch the OS
    // besides the capability gated ones (_time, _loop, _random). A host that grants the Threads
    // capability wants that module: it is refused only when it did not grant it. A sandbox that
    // scoped the disk keeps `_os`: its paths are the ones of the root (see the scope below)
    std::vector<std::string> denied = options.deny_modules;
    if (denied.empty()) {
        denied = default_denied_modules(options.caps, !options.root.empty());
    }
    for (std::string const& name: denied) {
        vm->deny_module(name);
    }
    // the wall time of the run starts here: a run of this VM measures its deadline from its own
    // start, never from the start of an earlier run of the same VM
    vm->run_deadline = {};

    // the disk the program may read (SandboxOptions::root, `lython rvm --root=<dir>`): every
    // path of the os natives is resolved against it and a path that leaves it is a PermissionError
    // (rvm/os.cpp). The imports of sys.path go through the same scope; the library directory is
    // outside the root by design and stays readable (loader.h)
    if (!options.root.empty()) {
        vm->scope = std::make_shared<PathScope>(options.root);
        for (auto const& loader: vm->loaders) {
            if (auto const* path = dynamic_cast<PathLoader const*>(loader.get())) {
                if (auto disk = std::dynamic_pointer_cast<DiskFileSystem>(path->fs)) {
                    disk->scope = vm->scope;
                }
            }
        }
    }
    return vm;
}

const char* stop_reason_name(StopReason reason) {
    switch (reason) {
    case StopReason::Finished: return "finished";
    case StopReason::Exception: return "exception";
    case StopReason::Exit: return "exit";
    case StopReason::Budget: return "budget";
    case StopReason::Memory: return "memory";
    case StopReason::Time: return "time";
    case StopReason::Output: return "output";
    case StopReason::Depth: return "depth";
    case StopReason::Internal: return "internal";
    }
    return "?";
}

String* VM::StringTable::find(std::string_view text, std::size_t hash) const {
    if (slots.empty()) {
        return nullptr;
    }
    std::size_t mask = slots.size() - 1;
    for (std::size_t i = hash & mask;; i = (i + 1) & mask) {
        String* str = slots[i].str;
        if (str == nullptr) {
            return nullptr;
        }
        if (str != removed() && slots[i].hash == hash && std::string_view(str->data) == text) {
            return str;
        }
    }
}

void VM::StringTable::resize(std::size_t size) {
    std::vector<Slot> old = std::move(slots);
    slots.assign(size, Slot());
    std::size_t mask = size - 1;
    for (Slot const& slot: old) {
        if (slot.str != nullptr && slot.str != removed()) {
            std::size_t i = slot.hash & mask;
            while (slots[i].str != nullptr) {
                i = (i + 1) & mask;
            }
            slots[i] = slot;
        }
    }
    used = live;
}

void VM::StringTable::insert(String* str, std::size_t hash) {
    if ((used + 1) * 4 > slots.size() * 3) {
        std::size_t size = 64;
        while (size < (live + 1) * 2) {
            size <<= 1;
        }
        resize(size);
    }
    std::size_t mask = slots.size() - 1;
    std::size_t i    = hash & mask;
    // the text is absent: the first removed slot can be reused
    while (slots[i].str != nullptr && slots[i].str != removed()) {
        i = (i + 1) & mask;
    }
    used += slots[i].str == nullptr ? 1 : 0;
    slots[i] = Slot{hash, str};
    live += 1;
}

void VM::StringTable::erase(String* str) {
    if (slots.empty()) {
        return;
    }
    std::size_t mask = slots.size() - 1;
    for (std::size_t i = std::hash<std::string_view>()(str->data) & mask; slots[i].str != nullptr; i = (i + 1) & mask) {
        if (slots[i].str == str) {
            slots[i].str = removed();
            live -= 1;
            return;
        }
    }
}

String* VM::intern(std::string_view text) {
    std::size_t text_hash = std::hash<std::string_view>()(text);
    if (String* found = strings.find(text, text_hash)) {
        return found;
    }
    check_size(text.size());

    String* s = alloc<String>();
    s->data   = std::string(text);

    int64_t length = 0;
    bool    ascii  = true;
    for (unsigned char c: s->data) {
        if (c >= 0x80) {
            ascii = false;
        }
        // count every byte that is not a continuation byte
        if ((c & 0xC0) != 0x80) {
            length += 1;
        }
    }
    s->length = length;
    s->ascii  = ascii;
    s->hash   = str_hash(s->data, ascii);

    strings.insert(s, text_hash);
    return s;
}

List* VM::new_list(std::vector<TValue> items) {
    List* list  = alloc<List>();
    list->items = std::move(items);
    return list;
}

Tuple* VM::new_tuple(std::vector<TValue> items) {
    Tuple* tuple = alloc<Tuple>();
    tuple->items = std::move(items);
    return tuple;
}

Dict* VM::new_dict() {
    Dict* dict   = alloc<Dict>();
    dict->serial = next_dict_serial++;
    return dict;
}
Set*  VM::new_set() { return alloc<Set>(); }

Native* VM::new_native(std::string const& name, NativeFn fn, TValue self) {
    Native* native = alloc<Native>();
    native->name   = name;
    native->fn     = fn;
    native->self   = self;
    return native;
}

Class* VM::new_class(std::string const& name, std::vector<Class*> bases) {
    Class* cls = alloc<Class>();
    cls->name  = name;
    if (bases.empty() && b.object != nullptr) {
        bases.push_back(b.object);
    }
    cls->bases = std::move(bases);
    build_mro(cls);
    link_subclass(cls);
    return cls;
}

std::string VM::keywords_owner(int kind, TValue fn) {
    // like python's _PyObject_FunctionStr: module.qualname() (no module for builtins)
    if (kind == 1) {
        return "__build_class__()";
    }
    if (fn.is<Native>()) {
        return fn.as<Native>()->name + "()";
    }
    TValue qualname;
    if (try_getattr(fn, intern("__qualname__"), qualname) && qualname.is<String>()) {
        TValue module;
        if (try_getattr(fn, intern("__module__"), module) && module.is<String>() &&
            module.as<String>()->data != "builtins") {
            return module.as<String>()->data + "." + qualname.as<String>()->data + "()";
        }
        return qualname.as<String>()->data + "()";
    }
    return to_str(fn);
}

void VM::set_class_qualname(Class* cls, Dict* ns) {
    TValue key = TValue::object(intern("__qualname__"));
    if (TValue* qualname = ns->table.find(key)) {
        if (!qualname->is<String>()) {
            raise(b.TypeError, "type __qualname__ must be a str, not " + type_name(*qualname));
        }
        cls->qualname = qualname->as<String>()->data;
        ns->table.erase(key);
    }
}

Module* VM::new_module(std::string const& name) {
    ActiveVM active(this);  // an entry point of the host (the dict hashes through the current VM)
    Module*  mod = alloc<Module>();
    mod->name    = name;
    mod->globals = new_dict();
    mod->globals->table.set(TValue::object(names.__name__), str(name));
    mod->globals->table.set(TValue::object(names.__doc__), TValue::none());
    return mod;
}

Closure* VM::new_closure(Proto* proto, Dict* globals) {
    Closure* cl = alloc<Closure>();
    cl->proto   = proto;
    cl->globals = globals;
    cl->upvals.resize(proto->upvals.size(), nullptr);
    return cl;
}

TValue VM::new_complex(double real, double imag) {
    Complex* c = alloc<Complex>();
    c->real    = real;
    c->imag    = imag;
    return TValue::object(c);
}

TValue VM::new_bytes(std::string data) {
    check_size(data.size());
    Bytes* bytes = alloc<Bytes>();
    bytes->data  = std::move(data);
    return TValue::object(bytes);
}

TValue VM::make_int(lython::BigInt const& value) {
    if (value.fits_int64()) {
        return TValue::integer(value.to_int64());
    }
    if (max_object_size != 0) {
        check_size((value.bit_length() + 7) / 8);
    }
    Long* l  = alloc<Long>();
    l->value = value;
    return TValue::object(l);
}

// C3 linearization
void VM::build_mro(Class* cls) {
    std::vector<std::vector<Class*>> seqs;
    for (Class* base: cls->bases) {
        seqs.push_back(base->mro);
    }
    seqs.push_back(cls->bases);

    std::vector<Class*> mro = {cls};
    for (;;) {
        seqs.erase(std::remove_if(seqs.begin(), seqs.end(), [](auto& s) { return s.empty(); }), seqs.end());
        if (seqs.empty()) {
            break;
        }

        Class* candidate = nullptr;
        for (auto& seq: seqs) {
            Class* head    = seq.front();
            bool   in_tail = false;
            for (auto& other: seqs) {
                if (std::find(other.begin() + 1, other.end(), head) != other.end()) {
                    in_tail = true;
                    break;
                }
            }
            if (!in_tail) {
                candidate = head;
                break;
            }
        }

        if (candidate == nullptr) {
            raise(b.TypeError, "Cannot create a consistent method resolution order (MRO)");
        }

        mro.push_back(candidate);
        for (auto& seq: seqs) {
            if (!seq.empty() && seq.front() == candidate) {
                seq.erase(seq.begin());
            }
        }
    }
    cls->mro = std::move(mro);
    class_changed(cls);
}

// the dunders implemented by a slot of the CPython type objects (their methods are
// wrapper_descriptors: <slot wrapper '__init__' of 'object' objects>)
static bool is_type_slot(std::string const& cls, std::string_view name) {
    static const std::unordered_set<std::string_view> slots = {
        "__getattribute__", "__getattr__", "__setattr__", "__delattr__", "__repr__", "__hash__", "__call__",
        "__str__", "__lt__", "__le__", "__eq__", "__ne__", "__gt__", "__ge__", "__iter__", "__next__",
        "__get__", "__set__", "__delete__", "__init__", "__del__", "__await__", "__aiter__", "__anext__",
        "__add__", "__radd__", "__sub__", "__rsub__", "__mul__", "__rmul__", "__mod__", "__rmod__",
        "__divmod__", "__rdivmod__", "__pow__", "__rpow__", "__neg__", "__pos__", "__abs__", "__bool__",
        "__invert__", "__lshift__", "__rlshift__", "__rshift__", "__rrshift__", "__and__", "__rand__",
        "__xor__", "__rxor__", "__or__", "__ror__", "__int__", "__float__", "__iadd__", "__isub__",
        "__imul__", "__imod__", "__ipow__", "__ilshift__", "__irshift__", "__iand__", "__ixor__", "__ior__",
        "__floordiv__", "__rfloordiv__", "__truediv__", "__rtruediv__", "__ifloordiv__", "__itruediv__",
        "__index__", "__matmul__", "__rmatmul__", "__imatmul__", "__len__", "__getitem__", "__setitem__",
        "__delitem__", "__contains__", "__buffer__", "__release_buffer__"};
    if (!slots.count(name)) {
        return false;
    }
    // defined as plain methods by these types (faster calls)
    if (name == "__getitem__") {
        return cls != "list" && cls != "dict";
    }
    if (name == "__contains__") {
        return cls != "dict" && cls != "set" && cls != "frozenset";
    }
    return true;
}

void VM::def(Class* cls, const char* name, NativeFn fn, const char* keywords) {
    Native* native   = new_native(name, fn);
    native->keywords = keywords;
    native->owner    = cls->name;
    native->kind     = is_type_slot(cls->name, name) ? Native::Kind::Slot : Native::Kind::Method;
    if (std::strcmp(name, "__new__") != 0) {
        native->owner_class = cls;
    }
    cls->dict.set(str(name), TValue::object(native));
}

void VM::check_self(Native* native, CallArgs const& args) {
    Class* cls  = native->owner_class;
    bool   slot = native->kind == Native::Kind::Slot;
    if (args.npos == 0) {
        raise(b.TypeError, slot ? "descriptor '" + native->name + "' of '" + cls->name + "' object needs an argument"
                                : "unbound method " + cls->name + "." + native->name + "() needs an argument");
    }
    TValue self = args.pos[0];
    if (class_of(self) == cls || isinstance(self, cls)) {
        return;
    }
    raise(b.TypeError, slot ? "descriptor '" + native->name + "' requires a '" + cls->name +
                                  "' object but received a '" + type_name(self) + "'"
                            : "descriptor '" + native->name + "' for '" + cls->name +
                                  "' objects doesn't apply to a '" + type_name(self) + "' object");
}

void VM::def(Dict* dict, const char* name, NativeFn fn, const char* keywords) {
    Native* native   = new_native(name, fn);
    native->keywords = keywords;
    // the functions of a native module are qualified by the module name (math.floor)
    if (dict != builtins) {
        if (TValue* module = dict->table.find(TValue::object(names.__name__)); module && module->is<String>()) {
            native->owner = module->as<String>()->data;
        }
    }
    dict->table.set(str(name), TValue::object(native));
}

// the spec of the keywords a native accepts (Native::keywords): "[shown:] [params |] keywords"
//   shown: the name of the errors (`sort: key reverse` for sorted)
//   params: python's positional-or-keyword parameters in order, `name=` has a default
//           (`base exp mod=|`): given by keyword, they are moved to their position (a missing
//           optional one before is undef, Fn::get / Params::get return their default); the
//           names before a `/` are positional-only (`iterable / start=|` for sum)
//   keywords: the keyword-only parameters the native looks up (CallArgs::keyword), `*`: any
void VM::check_keywords(const char* keywords, std::string const& owner, std::string const& name,
                        CallArgs& args, std::vector<TValue>& storage, int offset) {
    if (args.nkw <= 0 || (keywords != nullptr && std::strcmp(keywords, "*") == 0)) {
        return;
    }
    if (keywords == nullptr) {
        raise(b.TypeError, (owner.empty() ? name : owner + "." + name) + "() takes no keyword arguments");
    }
    std::string_view spec(keywords);
    std::string_view shown = name;
    if (std::size_t colon = spec.find(':'); colon != std::string_view::npos) {
        shown = spec.substr(0, colon);
        spec  = spec.substr(colon + 1);
    }
    auto words = [](std::string_view text) {
        std::vector<std::string_view> out;
        std::size_t                   pos = 0;
        while (pos < text.size()) {
            std::size_t end = text.find(' ', pos);
            if (end == std::string_view::npos) {
                end = text.size();
            }
            if (end > pos) {
                out.push_back(text.substr(pos, end - pos));
            }
            pos = end + 1;
        }
        return out;
    };
    std::vector<std::string_view> params;
    int                           posonly = 0;  // the positional-only parameters
    if (std::size_t bar = spec.find('|'); bar != std::string_view::npos) {
        params = words(spec.substr(0, bar));
        spec   = spec.substr(bar + 1);
        for (std::size_t i = 0; i < params.size(); i++) {
            if (params[i] == "/") {
                posonly = int(i);
                params.erase(params.begin() + std::ptrdiff_t(i));
                break;
            }
        }
    }
    std::vector<std::string_view> kwonly = words(spec);
    bool                          any    = kwonly.size() == 1 && kwonly[0] == "*";
    std::string                   fname  = std::string(shown) + "()";

    auto param_name = [](std::string_view p) { return p.back() == '=' ? p.substr(0, p.size() - 1) : p; };
    auto kw_index   = [&](std::string_view word) {
        for (int k = 0; k < args.nkw; k++) {
            if (args.kwnames[k].as<String>()->data == word) {
                return k;
            }
        }
        return -1;
    };

    // the positional-or-keyword parameters (python's argument clinic)
    std::vector<bool> used(std::size_t(args.nkw), false);
    if (!params.empty()) {
        int nparams = int(params.size());
        int given   = args.npos - offset;  // the positional arguments after self
        if (given + args.nkw > nparams && kwonly.empty()) {
            raise(b.TypeError, fname + " takes at most " + std::to_string(nparams) + " argument" +
                                   (nparams == 1 ? "" : "s") + " (" + std::to_string(given + args.nkw) +
                                   " given)");
        }
        int required = 0;  // the required positional-only parameters
        while (required < posonly && params[std::size_t(required)].back() != '=') {
            required++;
        }
        if (given < required) {
            raise(b.TypeError, fname + " takes at least " + std::to_string(required) + " positional argument" +
                                   (required == 1 ? "" : "s") + " (" + std::to_string(given) + " given)");
        }
        int last = -1;  // the last parameter given by keyword
        std::vector<int> found(params.size(), -1);
        for (int i = std::max(given, posonly); i < nparams; i++) {
            found[std::size_t(i)] = kw_index(param_name(params[std::size_t(i)]));
            if (found[std::size_t(i)] >= 0) {
                last = i;
            }
        }
        for (int i = given; i < nparams; i++) {
            std::string_view p = params[std::size_t(i)];
            if (found[std::size_t(i)] < 0 && p.back() != '=') {
                raise(b.TypeError, fname + " missing required argument '" + std::string(p) + "' (pos " +
                                       std::to_string(i + 1) + ")");
            }
        }
        if (last >= 0) {
            // [positional..., remaining keyword values..., remaining keyword names...]
            storage.assign(args.pos, args.pos + args.npos);
            for (int i = given; i <= last; i++) {
                int k = found[std::size_t(i)];
                storage.push_back(k >= 0 ? args.kw[k] : TValue::undef());
                if (k >= 0) {
                    used[std::size_t(k)] = true;
                }
            }
            int npos = offset + last + 1;
            for (int k = 0; k < args.nkw; k++) {
                if (!used[std::size_t(k)]) {
                    storage.push_back(args.kw[k]);
                }
            }
            for (int k = 0; k < args.nkw; k++) {
                if (!used[std::size_t(k)]) {
                    storage.push_back(args.kwnames[k]);
                }
            }
            int nkw   = int(storage.size() - std::size_t(npos)) / 2;
            args.pos  = storage.data();
            args.npos = npos;
            args.kw   = storage.data() + npos;
            args.kwnames = storage.data() + npos + nkw;
            args.nkw  = nkw;
            used.assign(std::size_t(nkw), false);
        }
    }
    if (any) {
        return;
    }
    for (int k = 0; k < args.nkw; k++) {
        std::string const& kw    = args.kwnames[k].as<String>()->data;
        bool               found = false;
        for (std::string_view word: kwonly) {
            found = found || word == kw;
        }
        if (!found) {
            for (int i = posonly; i < int(params.size()); i++) {
                if (param_name(params[std::size_t(i)]) == kw) {
                    raise(b.TypeError, "argument for " + fname + " given by name ('" + kw + "') and position (" +
                                           std::to_string(i + 1) + ")");
                }
            }
            raise(b.TypeError, "'" + kw + "' is an invalid keyword argument for " + fname);
        }
    }
}

void VM::class_created(Class* cls, Dict* ns, Dict* kwargs) {
    // like python, a plain __init_subclass__ or __class_getitem__ function becomes a classmethod
    for (String* name: {names.__init_subclass__, intern("__class_getitem__")}) {
        if (TValue* own = cls->dict.find_str(name)) {
            if (own->is<Closure>()) {
                ClassMethod* method = alloc<ClassMethod>();
                method->fn          = *own;
                *own                = TValue::object(method);
            }
        }
    }
    // and a plain __new__ function a staticmethod
    if (TValue* own = cls->dict.find_str(names.__new__)) {
        if (own->is<Closure>()) {
            StaticMethod* method = alloc<StaticMethod>();
            method->fn           = *own;
            *own                 = TValue::object(method);
        }
    }
    class_changed(cls);  // written in place

    // a class defining __eq__ without __hash__ has unhashable instances
    if (cls->dict.find_str(names.__eq__) != nullptr && cls->dict.find_str(names.__hash__) == nullptr) {
        cls->dict.set(TValue::object(names.__hash__), TValue::none());
    }

    // descriptors learn their name: value.__set_name__(cls, name)
    std::vector<std::pair<TValue, TValue>> named;
    for (auto& e: cls->dict.entries) {
        if (e.alive && e.value.is<Instance>()) {
            named.push_back({e.key, e.value});
        }
    }
    for (auto const& [key, value]: named) {
        if (TValue* set_name = lookup(value.as<Instance>()->cls, names.__set_name__)) {
            call(bind(*set_name, value, value.as<Instance>()->cls), {TValue::object(cls), key});
        }
    }

    // the parents hear about the new class: super(cls, cls).__init_subclass__(**kwargs),
    // __init_subclass__ is an implicit classmethod (object's rejects any argument)
    std::vector<TValue> keys;
    std::vector<TValue> values;
    if (kwargs != nullptr) {
        for (auto& e: kwargs->table.entries) {
            if (!e.alive) {
                continue;
            }
            if (!e.key.is<String>()) {
                raise(b.TypeError, "keywords must be strings");
            }
            keys.push_back(plain(e.key));
            values.push_back(e.value);
        }
    }
    for (std::size_t k = 1; k < cls->mro.size(); k++) {
        TValue* hook = cls->mro[k]->dict.find_str(names.__init_subclass__);
        if (hook == nullptr) {
            continue;
        }
        TValue              self = TValue::object(cls);
        TValue              fn   = hook->is<ClassMethod>() ? hook->as<ClassMethod>()->fn : *hook;
        std::vector<TValue> pos  = {self};
        if (!hook->is<ClassMethod>() && !hook->is<Closure>()) {
            fn = bind(*hook, self, cls);
            pos.clear();
        }
        Tuple*   kwnames = new_tuple(std::move(keys));
        CallArgs args;
        args.pos     = pos.data();
        args.npos    = int(pos.size());
        args.kwnames = kwnames->items.data();
        args.kw      = values.data();
        args.nkw     = int(values.size());
        call(fn, args);
        return;
    }
}

// =============================================================================
// Frames
// =============================================================================

Frame* VM::new_frame(Closure* cl) {
    Frame* frame = nullptr;
    if (!frame_pool.empty()) {
        frame = frame_pool.back();
        frame_pool.pop_back();
    } else {
        frame = new Frame();
    }

    frame->closure = cl;
    frame->proto   = cl->proto;
    // locals start unbound, reading one before its assignment raises (see CHECKBOUND)
    frame->regs.assign(std::size_t(cl->proto->maxstack), TValue::undef());
    frame->pc = 0;
    frame->handlers.clear();
    frame->handling.clear();
    frame->open_upvals = nullptr;
    frame->ns          = nullptr;
    frame->ns_mapping  = TValue::undef();
    frame->locals      = nullptr;
    frame->globals     = cl->globals;
    frame->ret_reg     = -1;
    frame->ctor_self   = TValue::undef();
    frame->generator   = nullptr;
    frame->yield_reg   = -1;
    return frame;
}

void VM::free_frame(Frame* frame) {
    if (frame_pool.size() < 256) {
        frame->closure = nullptr;
        frame->regs.clear();
        frame->handling.clear();
        frame->object = TValue::undef();
        frame_pool.push_back(frame);
    } else {
        delete frame;
    }
}

void VM::push_frame(Frame* frame) {
    recursion_depth += 1;
    if (int(frames.size()) >= max_depth) {
        if (frame->generator == nullptr) {
            free_frame(frame);
        }
        limits_hit += 1;
        // the depth the run went into: the host sees it even when the guest catches the
        // RecursionError, and the next safe point stops the run with StopReason::Depth. The
        // reasons are bounded (limits_reasons), a program that recurses until its budget runs
        // out raises one RecursionError per frame: the counter counts them all
        depth_errors += 1;
        if (depth_errors <= 64) {
            limits_reasons.push_back(StopReason::Depth);
        }
        raise(b.RecursionError, "maximum recursion depth exceeded");
    }
    frames.push_back(frame);
}

void VM::pop_frame() {
    recursion_depth -= 1;
    Frame* frame = frames.back();
    frames.pop_back();
    if (!frame->object.is_undef()) {
        detach_frame_object(frame);
    }
    close_upvals(frame, 0);
    if (frame->generator == nullptr) {
        free_frame(frame);
    }
}

// open upvalues are sorted by decreasing register
UpVal* VM::find_upval(Frame* frame, int reg) {
    UpVal** cursor = &frame->open_upvals;
    while (*cursor != nullptr && (*cursor)->reg >= reg) {
        if ((*cursor)->reg == reg) {
            return *cursor;
        }
        cursor = &(*cursor)->next_open;
    }

    UpVal* uv     = alloc<UpVal>();
    uv->reg       = reg;
    uv->v         = &frame->regs[std::size_t(reg)];
    uv->next_open = *cursor;
    *cursor       = uv;
    return uv;
}

void VM::close_upval(Frame* frame, int reg) {
    UpVal** cursor = &frame->open_upvals;
    while (*cursor != nullptr && (*cursor)->reg >= reg) {
        UpVal* uv = *cursor;
        if (uv->reg == reg) {
            uv->closed    = *uv->v;
            uv->v         = &uv->closed;
            *cursor       = uv->next_open;
            uv->next_open = nullptr;
            return;
        }
        cursor = &uv->next_open;
    }
}

void VM::close_upvals(Frame* frame, int level) {
    while (frame->open_upvals != nullptr && frame->open_upvals->reg >= level) {
        UpVal* uv          = frame->open_upvals;
        uv->closed         = *uv->v;
        uv->v              = &uv->closed;
        frame->open_upvals = uv->next_open;
        uv->next_open      = nullptr;
    }
}

// =============================================================================
// Calls
// =============================================================================

void VM::bind_args(Frame* frame, Closure* cl, CallArgs const& args) {
    Proto*  p    = cl->proto;
    TValue* regs = frame->regs.data();

    // fast path: exact positional call
    if (args.nkw == 0 && args.npos == p->nargs && !p->has_vararg && !p->has_kwarg && p->nkwonly == 0) {
        for (int i = 0; i < args.npos; i++) {
            regs[i] = args.pos[i];
        }
        return;
    }

    int nparams = p->nargs + p->nkwonly;
    for (int i = 0; i < nparams; i++) {
        regs[i] = TValue::undef();
    }

    // positional
    int npos = std::min(args.npos, p->nargs);
    for (int i = 0; i < npos; i++) {
        regs[i] = args.pos[i];
    }

    // the name of the function in the messages: its __qualname__ (it can be assigned)
    auto qualname = [&]() -> std::string {
        if (cl->qualname.is<String>()) {
            return cl->qualname.as<String>()->data;
        }
        return p->qualname;
    };

    if (p->has_vararg) {
        std::vector<TValue> extra;
        for (int i = p->nargs; i < args.npos; i++) {
            extra.push_back(args.pos[i]);
        }
        regs[p->vararg_reg] = TValue::object(new_tuple(std::move(extra)));
    }

    Dict* kwargs = nullptr;
    if (p->has_kwarg) {
        kwargs              = new_dict();
        regs[p->kwarg_reg] = TValue::object(kwargs);
    }

    // keywords (python checks them before the number of positional arguments)
    for (int k = 0; k < args.nkw; k++) {
        String* name  = args.kwnames[std::size_t(k)].as<String>();
        int     found = -1;
        for (int i = p->nposonly; i < nparams; i++) {
            if (p->params[std::size_t(i)] == name) {
                found = i;
                break;
            }
        }

        if (found < 0) {
            if (kwargs != nullptr) {
                kwargs->table.set(TValue::object(name), args.kw[k]);
                continue;
            }
            // f(a=1) for def f(a, /): all the positional-only parameters passed by keyword
            std::string posonly;
            for (int i = 0; i < p->nposonly; i++) {
                for (int j = 0; j < args.nkw; j++) {
                    if (args.kwnames[std::size_t(j)].as<String>() == p->params[std::size_t(i)]) {
                        posonly += (posonly.empty() ? "" : ", ") + p->params[std::size_t(i)]->data;
                    }
                }
            }
            if (!posonly.empty()) {
                raise(b.TypeError,
                      qualname() + "() got some positional-only arguments passed as keyword arguments: '" +
                          posonly + "'");
            }
            raise(b.TypeError, qualname() + "() got an unexpected keyword argument '" + name->data + "'");
        }
        if (!regs[found].is_undef()) {
            raise(b.TypeError, qualname() + "() got multiple values for argument '" + name->data + "'");
        }
        regs[found] = args.kw[k];
    }

    int ndefaults = int(cl->defaults.size());

    // f() takes 2 positional arguments but 3 were given
    if (args.npos > p->nargs && !p->has_vararg) {
        int kwonly_given = 0;
        for (int i = p->nargs; i < nparams; i++) {
            kwonly_given += regs[i].is_undef() ? 0 : 1;
        }
        auto plural = [](int n) { return std::string(n == 1 ? "" : "s"); };

        std::string sig = std::to_string(p->nargs) + " positional argument" + plural(p->nargs);
        if (ndefaults > 0) {
            sig = "from " + std::to_string(p->nargs - ndefaults) + " to " + std::to_string(p->nargs) +
                  " positional arguments";
        }
        std::string given = std::to_string(args.npos);
        if (kwonly_given > 0) {
            given += " positional argument" + plural(args.npos) + " (and " + std::to_string(kwonly_given) +
                     " keyword-only argument" + plural(kwonly_given) + ")";
        }
        bool was = args.npos == 1 && kwonly_given == 0;
        raise(b.TypeError, qualname() + "() takes " + sig + " but " + given + (was ? " was" : " were") + " given");
    }

    // f() missing 2 required positional arguments: 'a' and 'b'
    auto missing = [&](std::vector<std::string> const& names, char const* kind) {
        std::string list;
        std::size_t n = names.size();
        for (std::size_t i = 0; i < n; i++) {
            if (i > 0) {
                list += n == 2 ? " and " : (i + 1 == n ? ", and " : ", ");
            }
            list += "'" + names[i] + "'";
        }
        raise(b.TypeError, qualname() + "() missing " + std::to_string(n) + " required " + kind + " argument" +
                               (n == 1 ? "" : "s") + ": " + list);
    };

    // defaults
    std::vector<std::string> names;
    for (int i = 0; i < p->nargs - ndefaults; i++) {
        if (regs[i].is_undef()) {
            names.push_back(p->params[std::size_t(i)]->data);
        }
    }
    if (!names.empty()) {
        missing(names, "positional");
    }
    for (int i = std::max(p->nargs - ndefaults, 0); i < p->nargs; i++) {
        if (regs[i].is_undef()) {
            regs[i] = cl->defaults[std::size_t(i - (p->nargs - ndefaults))];
        }
    }
    for (int i = p->nargs; i < nparams; i++) {
        if (!regs[i].is_undef()) {
            continue;
        }
        String* name = p->params[std::size_t(i)];
        if (cl->kwdefaults != nullptr) {
            if (TValue* v = cl->kwdefaults->table.find_str(name)) {
                regs[i] = *v;
                continue;
            }
        }
        names.push_back(name->data);
    }
    if (!names.empty()) {
        missing(names, "keyword-only");
    }
}

static std::vector<TValue> prepend(TValue self, CallArgs const& args) {
    std::vector<TValue> values;
    values.reserve(std::size_t(args.npos) + 1);
    values.push_back(self);
    values.insert(values.end(), args.pos, args.pos + args.npos);
    return values;
}

TValue VM::new_builtin_subclass(Class* base, Class* cls, CallArgs const& args) {
    NoGC   guard(*this);
    if (base == b.weakref) {
        // a subclass never shares the plain reference
        if (args.npos < 1 || args.npos > 2 || args.nkw > 0) {
            raise(b.TypeError, "__new__ expected at most 2 arguments, got " + std::to_string(args.npos + args.nkw));
        }
        return new_weakref(cls, args[0], args.npos > 1 ? args[1] : TValue::none());
    }
    TValue value = base->ctor(*this, TValue::object(base), args);
    if (cls == base) {
        return value;
    }
    // class R(reversed): R(seq) is the __reversed__ of seq when it has one (a list_reverseiterator,
    // not an R), like python
    if (base == b.reversed &&
        !(value.is<Iterator>() && value.as<Iterator>()->iter_kind == IterKind::Reversed &&
          !value.as<Iterator>()->source.is<List>())) {
        return value;
    }
    // a new object carries the class: ints and floats are immediate values, strings are
    // interned and the constructor may return its argument (int(x), str(s), tuple(t))
    if (value.is_integral() || value.is<Long>()) {
        Long* boxed  = alloc<Long>();
        boxed->value = value.is<Long>() ? value.as<Long>()->value : BigInt(value.as_int());
        value        = TValue::object(boxed);
    } else if (value.is_float()) {
        BoxedFloat* boxed = alloc<BoxedFloat>();
        boxed->value      = value.f;
        value             = TValue::object(boxed);
    } else if (value.is<String>()) {
        String* src  = value.as<String>();
        String* copy = alloc<String>();
        copy->data   = src->data;
        copy->hash   = src->hash;
        copy->length = src->length;
        copy->ascii  = src->ascii;
        value        = TValue::object(copy);
    } else if (value.is<Bytes>()) {
        value = new_bytes(value.as<Bytes>()->data);
    } else if (value.is<Complex>()) {
        value = new_complex(value.as<Complex>()->real, value.as<Complex>()->imag);
    } else if (value.is<Tuple>()) {
        value = TValue::object(new_tuple(value.as<Tuple>()->items));
    } else if (value.is<Set>() && value.as<Set>()->frozen) {
        Set* copy    = new_set();
        copy->table  = value.as<Set>()->table;
        copy->frozen = true;
        value        = TValue::object(copy);
    }
    value.o->subclass = cls;
    return value;
}

bool VM::is_user_new(TValue const* new_) {
    if (new_ == nullptr || new_->is<Native>()) {
        return false;
    }
    return !(new_->is<StaticMethod>() && new_->as<StaticMethod>()->fn.is<Native>());
}

TValue VM::new_instance(Class* cls, CallArgs const& args) {
    Instance* inst = alloc<Instance>();
    inst->cls      = cls;
    TValue instance = TValue::object(inst);
    if (issubclass(cls, b.BaseException)) {
        set_exc_args(instance, std::vector<TValue>(args.pos, args.pos + args.npos));
    }
    return instance;
}

// cls(*args): instance = cls.__new__(cls, *args), then instance.__init__(*args) when the
// instance is a cls
Frame* VM::prepare_call(TValue fn, CallArgs const& args, TValue& result, bool& done) {
    done = false;

    if (fn.is<Closure>()) {
        Closure* cl    = fn.as<Closure>();
        Frame*   frame = new_frame(cl);
        if (cl->proto->is_class_body) {
            // the class statement passes the namespace PREPCLASS made (a dict, a dict subclass
            // or any mapping)
            frame->ns = args.npos == 1 && args[0].is<Dict>() ? args[0].as<Dict>() : new_dict();
            if (args.npos == 1 && !args[0].is<Dict>()) {
                frame->ns_mapping = args[0];
            }
            return frame;
        }
        if (cl->proto->uses_ns) {
            // exec / eval code: its namespace (the locals, a dict or a dict subclass), else
            // its globals
            frame->ns = args.npos == 1 && args[0].is<Dict>() ? args[0].as<Dict>() : cl->globals;
            return frame;
        }
        try {
            bind_args(frame, cl, args);
        } catch (...) {
            free_frame(frame);
            throw;
        }

        if (cl->proto->is_generator) {
            Generator* gen = alloc<Generator>();
            gen->frame.reset(frame);
            gen->gen_kind    = GenKind(cl->proto->gen_kind);
            frame->generator = gen;
            gen->name        = cl->name.is_undef() ? str(cl->proto->name) : cl->name;
            gen->qualname    = cl->qualname.is_undef() ? str(cl->proto->qualname) : cl->qualname;
            result           = TValue::object(gen);
            done             = true;
            return nullptr;
        }
        return frame;
    }

    if (fn.is_obj()) {
        switch (fn.o->kind) {
        case ObjType::Native: {
            Native* native = fn.as<Native>();
            // a call of a native uses a step of the budget like any other call: the natives that
            // can run long charge VM::tick_native() where their work is done (see VM::tick_native)
            step();
            if (native->owner_class != nullptr && native->self.is_undef()) {
                check_self(native, args);
            }
            if (args.nkw > 0) {
                CallArgs            call = args;
                std::vector<TValue> storage;
                // a method called unbound (str.encode(s, ...)) or a classmethod: self is pos[0]
                int self = (native->kind != Native::Kind::Function || native->class_first) && native->self.is_undef()
                               ? 1
                               : 0;
                check_keywords(native->keywords, native->owner, native->name, call, storage, self);
                NoGC guard(*this);
                result = native->fn(*this, native->self, call);
                done   = true;
                return nullptr;
            }
            NoGC    guard(*this);
            result = native->fn(*this, native->self, args);
            done   = true;
            return nullptr;
        }

        case ObjType::BoundMethod: {
            BoundMethod*        method = fn.as<BoundMethod>();
            std::vector<TValue> values = prepend(method->self, args);
            CallArgs            bound  = args;
            bound.pos                  = values.data();
            bound.npos                 = int(values.size());
            return prepare_call(method->func, bound, result, done);
        }

        case ObjType::Class: {
            Class* cls = fn.as<Class>();
            // the __call__ of a user metaclass makes the instances (singletons...)
            if (cls->subclass != nullptr) {
                if (TValue* call_ = meta_lookup(cls->subclass, names.__call__)) {
                    return prepare_call(bind(*call_, fn, cls->subclass), args, result, done);
                }
            }
            return prepare_construct(fn, args, result, done);
        }

        case ObjType::Instance: {
            TValue method;
            if (special(fn, names.__call__, method)) {
                return prepare_call(method, args, result, done);
            }
            break;
        }

        case ObjType::StaticMethod: return prepare_call(fn.as<StaticMethod>()->fn, args, result, done);

        case ObjType::WeakRef: {
            // ref(): the object, None once it was freed (a subclass may define __call__)
            if (fn.o->subclass != nullptr) {
                TValue method;
                if (user_special(fn, names.__call__, method)) {
                    return prepare_call(method, args, result, done);
                }
            }
            if (args.npos != 0 || args.nkw != 0) {
                raise(b.TypeError, "weakref() takes no arguments" );
            }
            WeakRef* ref = fn.as<WeakRef>();
            result       = ref->referent != nullptr ? TValue::object(ref->referent) : TValue::none();
            done         = true;
            return nullptr;
        }

        default: break;
        }
    }

    raise(b.TypeError, "'" + type_name(fn) + "' object is not callable");
}

TValue VM::call_native_method(Native* native, TValue self, CallArgs const& args) {
    // the bound native of VM::bind: bound to the builtin value, keywords checked as a bound call
    TValue bound = native->raw_self ? self : plain(self);
    if (args.nkw > 0) {
        CallArgs            call = args;
        std::vector<TValue> storage;
        check_keywords(native->keywords, native->owner, native->name, call, storage, 0);
        NoGC guard(*this);
        return native->fn(*this, bound, call);
    }
    NoGC guard(*this);
    return native->fn(*this, bound, args);
}

// type.__call__: the instance is made by __new__, then __init__ runs
Frame* VM::prepare_construct(TValue fn, CallArgs const& args, TValue& result, bool& done) {
    done       = false;
    Class* cls = fn.as<Class>();
    {
        {
            // builtin types (int, str, list...) have a native constructor
            for (Class* c: cls->mro) {
                if (c->ctor == nullptr) {
                    continue;
                }
                if (c == b.type && cls != b.type) {
                    break;  // a metaclass: type.__new__ then __init__ below
                }
                bool subclass = c != cls && is_subclassable(c);
                if (!subclass) {
                    CallArgs            call = args;
                    std::vector<TValue> storage;
                    check_keywords(c->ctor_keywords, "", c->name, call, storage);
                    NoGC guard(*this);
                    result = c->ctor(*this, fn, call);
                    done   = true;
                    return nullptr;
                }

                // class Stack(list): the builtin value carries the user class; a user __init__
                // receives the arguments (the mutable containers start empty, like list.__new__)
                TValue* init      = lookup(cls, names.__init__);
                bool    user_init = init != nullptr && init->is<Closure>();
                bool    mutable_  = c == b.list || c == b.dict || c == b.set || c == b.bytearray;
                TValue* new_      = lookup(cls, names.__new__);
                TValue  value;
                if (is_user_new(new_)) {
                    // class Pos(int): def __new__(cls, v): return super().__new__(cls, abs(v))
                    std::vector<TValue> values = prepend(fn, args);
                    CallArgs            a      = args;
                    a.pos                      = values.data();
                    a.npos                     = int(values.size());
                    value = call(new_->is<StaticMethod>() ? new_->as<StaticMethod>()->fn : *new_, a);
                    if (!isinstance(value, cls)) {
                        result = value;
                        done   = true;
                        return nullptr;
                    }
                    // the builtin __init__ fills the mutable containers: list.__init__(self, values)
                    if (!user_init && init != nullptr && init->is<Native>() && mutable_) {
                        std::vector<TValue> ivalues = prepend(value, args);
                        CallArgs            ia      = args;
                        ia.pos                      = ivalues.data();
                        ia.npos                     = int(ivalues.size());
                        call(*init, ia);
                    }
                } else {
                    CallArgs            call = args;
                    std::vector<TValue> storage;
                    if (!user_init) {
                        check_keywords(c->ctor_keywords, "", c->name, call, storage);
                    }
                    CallArgs none;
                    value = new_builtin_subclass(c, cls, user_init && mutable_ ? none : call);
                    if (c == b.reversed && !isinstance(value, cls)) {
                        result = value;  // the __reversed__ of the argument: no __init__
                        done   = true;
                        return nullptr;
                    }
                }
                if (!user_init) {
                    result = value;
                    done   = true;
                    return nullptr;
                }
                std::vector<TValue> values = prepend(value, args);
                CallArgs            a      = args;
                a.pos                      = values.data();
                a.npos                     = int(values.size());
                Frame* frame               = prepare_call(*init, a, result, done);
                if (frame != nullptr) {
                    frame->ctor_self = value;
                }
                return frame;
            }

            TValue  instance;
            TValue* new_     = lookup(cls, names.__new__);
            bool    user_new = is_user_new(new_);
            if (user_new) {
                std::vector<TValue> values = prepend(fn, args);
                CallArgs            a      = args;
                a.pos                      = values.data();
                a.npos                     = int(values.size());
                TValue fnew                = new_->is<StaticMethod>() ? new_->as<StaticMethod>()->fn : *new_;
                instance                   = call(fnew, a);
                if (!isinstance(instance, cls)) {
                    result = instance;
                    done   = true;
                    return nullptr;
                }
            } else if (issubclass(cls, b.BaseExceptionGroup)) {
                // checks its arguments, BaseExceptionGroup(...) may be an ExceptionGroup
                instance = new_exception_group(cls, args);
            } else if (cls == b.OSError && args.npos >= 2 && args.pos[0].is_integral() && !args.pos[0].is_bool()) {
                // OSError(errno, strerror, ...) is the subclass of errno (FileNotFoundError, ...)
                instance = new_instance(os_error_class(int(args.pos[0].as_int())), args);
            } else if (issubclass(cls, b.type)) {
                // Meta(name, bases, ns): type.__new__ makes the class
                instance = type_new(cls, args);
                if (!isinstance(instance, cls)) {
                    result = instance;
                    done   = true;
                    return nullptr;
                }
            } else {
                if (cls->is_abstract) {
                    check_abstract(cls);
                }
                instance = new_instance(cls, args);
            }

            // __new__ may return an instance of a subclass: its __init__ runs
            TValue* init = lookup(class_of(instance), names.__init__);
            if (init != nullptr && init == b.object->dict.find_str(names.__init__)) {
                init = nullptr;  // object.__init__ does nothing
                // neither __init__ nor __new__ is defined: `A(1)` (python's object.__new__)
                if ((args.npos > 0 || args.nkw > 0) && !user_new) {
                    raise(b.TypeError, cls->name + "() takes no arguments");
                }
            }
            if (init != nullptr && init->is<Closure>()) {
                std::vector<TValue> values = prepend(instance, args);
                CallArgs            a      = args;
                a.pos                      = values.data();
                a.npos                     = int(values.size());
                Frame* frame               = prepare_call(*init, a, result, done);
                if (frame != nullptr) {
                    frame->ctor_self = instance;
                }
                return frame;
            }
            if (init != nullptr) {
                // a native __init__ (exceptions): `E(x=1)` names the class
                if (init->is<Native>()) {
                    CallArgs            call = args;
                    std::vector<TValue> storage;
                    check_keywords(init->as<Native>()->keywords, "", cls->name, call, storage);
                }
                std::vector<TValue> values = prepend(instance, args);
                CallArgs            a      = args;
                a.pos                      = values.data();
                a.npos                     = int(values.size());
                call(*init, a);
            }
            result = instance;
            done   = true;
            return nullptr;
        }
    }
}

TValue VM::call(TValue fn, CallArgs const& args) {
    ActiveVM active(this);
    NoGC     guard(*this);

    TValue result;
    bool   done  = false;
    Frame* frame = prepare_call(fn, args, result, done);
    if (done) {
        return result;
    }

    frame->ret_reg = -1;
    push_frame(frame);
    return run(frames.size() - 1).value;
}

// the caller keeps fn, args and its own temporaries reachable: a collection can happen in the
// callee when no caller up to the interpreter added a NoGC level (see GCSafe)
TValue VM::call_rooted(TValue fn, CallArgs const& args) {
    ActiveVM active(this);

    TValue result;
    bool   done  = false;
    Frame* frame = prepare_call(fn, args, result, done);
    if (done) {
        return result;
    }

    frame->ret_reg = -1;
    push_frame(frame);
    return run(frames.size() - 1).value;
}

TValue VM::call_rooted(TValue fn, std::initializer_list<TValue> args) {
    std::vector<TValue> values(args);
    PinVector           pin(*this, values);
    CallArgs            a;
    a.pos  = values.data();
    a.npos = int(values.size());
    return call_rooted(fn, a);
}

TValue VM::call(TValue fn, std::initializer_list<TValue> args) {
    std::vector<TValue> values(args);
    CallArgs            a;
    a.pos  = values.data();
    a.npos = int(values.size());
    return call(fn, a);
}

// =============================================================================
// Metaclasses
// =============================================================================

// __slots__: the layout of the instances of a new class comes from its bases (the most derived
// slots, a TypeError when two bases add slots), a class without __slots__ has a __dict__
static void slots_layout(VM& vm, Class* cls) {
    Class* layout = nullptr;
    for (Class* base: cls->bases) {
        Class* other = base->slot_base;
        if (other == nullptr || other == layout) {
            continue;
        }
        if (layout == nullptr || vm.issubclass(other, layout)) {
            layout = other;
        } else if (!vm.issubclass(layout, other)) {
            vm.raise(vm.b.TypeError, "multiple bases have instance lay-out conflict");
        }
    }
    cls->slot_base = layout;
    cls->nslots    = layout != nullptr ? layout->nslots : 0;
}

// a base class gives its instances a __dict__ (the builtin types: the exceptions only)
static bool base_has_dict(VM& vm, Class* base) {
    return base->is_builtin ? vm.issubclass(base, vm.b.BaseException) : base->has_dict;
}

static bool is_identifier(std::string const& name) {
    if (name.empty() || std::isdigit((unsigned char)name[0])) {
        return false;
    }
    for (char c: name) {
        if (!(std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80)) {
            return false;
        }
    }
    return true;
}

// class C: __slots__ = ("x", "y"): a member descriptor per name (sorted, the private names are
// mangled), the instances have no __dict__ unless '__dict__' is a slot or a base has one
static void define_slots(VM& vm, Class* cls, TValue slots) {
    std::vector<TValue> items = slots.is<String>() ? std::vector<TValue>{slots} : vm.to_vector(slots);
    bool has_dict    = false;
    bool has_weakref = false;
    for (Class* base: cls->bases) {
        has_dict    = has_dict || base_has_dict(vm, base);
        has_weakref = has_weakref || (!base->is_builtin && base->has_weakref);
    }
    std::vector<std::string> names;
    for (TValue const& item: items) {
        if (!item.is<String>()) {
            vm.raise(vm.b.TypeError, "__slots__ items must be strings, not '" + vm.type_name(item) + "'");
        }
        std::string const& name = item.as<String>()->data;
        if (!is_identifier(name)) {
            vm.raise(vm.b.TypeError, "__slots__ must be identifiers");
        }
        if (name == "__dict__") {
            if (has_dict) {
                vm.raise(vm.b.TypeError, "__dict__ slot disallowed: we already got one");
            }
            has_dict = true;
            continue;
        }
        if (name == "__weakref__") {
            if (has_weakref) {
                vm.raise(vm.b.TypeError, "__weakref__ slot disallowed: we already got one");
            }
            has_weakref = true;
            continue;
        }
        // private names: __x of class C is _C__x
        std::string mangled = name;
        if (name.size() > 2 && name.compare(0, 2, "__") == 0 && name.compare(name.size() - 2, 2, "__") != 0) {
            std::size_t start = cls->name.find_first_not_of('_');
            if (start != std::string::npos) {
                mangled = "_" + cls->name.substr(start) + name;
            }
        }
        names.push_back(mangled);
    }
    cls->has_dict    = has_dict;
    cls->has_weakref = has_weakref;
    if (names.empty()) {
        return;
    }
    // the builtin types whose values have a variable size have no room for slots
    for (Class* c: cls->mro) {
        if (c == vm.b.integer || c == vm.b.tuple || c == vm.b.bytes || c == vm.b.str) {
            vm.raise(vm.b.TypeError, "nonempty __slots__ not supported for subtype of '" + c->name + "'");
        }
    }
    std::sort(names.begin(), names.end());
    for (std::string const& name: names) {
        if (cls->dict.find_str(vm.intern(name)) != nullptr) {
            vm.raise(vm.b.ValueError, "'" + name + "' in __slots__ conflicts with class variable");
        }
    }
    for (std::string const& name: names) {
        Member* m = vm.alloc<Member>();
        m->owner  = cls;
        m->name   = vm.intern(name);
        m->index  = cls->nslots++;
        cls->dict.set(TValue::object(m->name), TValue::object(m));
    }
    cls->slot_base = cls;
}

Class* VM::calculate_metaclass(Class* meta, Tuple* bases) {
    Class* winner = meta;
    for (TValue const& base: bases->items) {
        Class* type = class_of(base);
        if (issubclass(winner, type)) {
            continue;
        }
        if (issubclass(type, winner)) {
            winner = type;
            continue;
        }
        raise(b.TypeError, "metaclass conflict: the metaclass of a derived class must be a (non-strict) "
                           "subclass of the metaclasses of all its bases");
    }
    return winner;
}

TValue* VM::meta_lookup(Class* meta, String* name) {
    for (Class* c: meta->mro) {
        if (c->is_builtin) {
            return nullptr;
        }
        if (TValue* v = c->dict.find_str(name)) {
            return v;
        }
    }
    return nullptr;
}

TValue VM::type_new(Class* mcs, CallArgs const& args) {
    if (args.npos != 3) {
        raise(b.TypeError, "type.__new__() takes exactly 3 arguments (" + std::to_string(args.npos) + " given)");
    }
    TValue name  = args[0];
    TValue bases = args[1];
    TValue ns    = args[2];
    if (!name.is<String>()) {
        raise(b.TypeError, "type.__new__() argument 1 must be str, not " + type_name(name));
    }
    if (!bases.is<Tuple>()) {
        raise(b.TypeError, "type.__new__() argument 2 must be tuple, not " + type_name(bases));
    }
    if (!ns.is<Dict>()) {
        raise(b.TypeError, "type.__new__() argument 3 must be dict, not " + type_name(ns));
    }

    // the metaclass of a base may be more derived: type("X", (A,), {}) is made by type(A)
    Class* winner = calculate_metaclass(mcs, bases.as<Tuple>());
    if (winner != mcs) {
        TValue* new_ = lookup(winner, names.__new__);
        if (is_user_new(new_)) {
            std::vector<TValue> values = prepend(TValue::object(winner), args);
            CallArgs            a      = args;
            a.pos                      = values.data();
            a.npos                     = int(values.size());
            return call(new_->is<StaticMethod>() ? new_->as<StaticMethod>()->fn : *new_, a);
        }
        mcs = winner;
    }

    std::vector<Class*> parents;
    for (TValue const& base: bases.as<Tuple>()->items) {
        if (!base.is<Class>()) {
            raise(b.TypeError, "bases must be types");
        }
        Class* parent = base.as<Class>();
        if (parent->is_final) {
            // the builtin classes of a module are named with it (typing.TypeVar)
            std::string path = parent->qualname.empty() ? parent->name : parent->qualname;
            TValue*     mod  = parent->dict.find_str(names.__module__);
            if (mod != nullptr && mod->is<String>() && mod->as<String>()->data != "builtins") {
                path = mod->as<String>()->data + "." + path;
            }
            raise(b.TypeError, "type '" + path + "' is not an acceptable base type");
        }
        parents.push_back(parent);
    }
    Class* cls = new_class(name.as<String>()->data, std::move(parents));
    if (mcs != b.type) {
        cls->subclass = mcs;
    }
    slots_layout(*this, cls);

    UpVal* cell           = nullptr;
    UpVal* classdict_cell = nullptr;
    for (auto& e: ns.as<Dict>()->table.entries) {
        if (!e.alive) {
            continue;
        }
        // the __class__ cell of the methods (zero argument super()), like python it is not a
        // class attribute
        if (e.key.is<String>() && e.key.as<String>()->data == "__classcell__") {
            if (!e.value.is<UpVal>()) {
                raise(b.TypeError, "__classcell__ must be a nonlocal cell, not " + type_name(e.value));
            }
            cell = e.value.as<UpVal>();
            continue;
        }
        // the namespace seen by the annotation scopes of the class body (python's
        // __classdictcell__): the class from now on (CLASSDICTGET looks up its own attributes)
        if (e.key.is<String>() && e.key.as<String>()->data == "__classdictcell__" && e.value.is<UpVal>()) {
            classdict_cell = e.value.as<UpVal>();
            continue;
        }
        cls->dict.set(e.key, e.value);
    }
    TValue qualname_key = TValue::object(names.__qualname__);
    if (TValue* qualname = cls->dict.find(qualname_key)) {
        if (!qualname->is<String>()) {
            raise(b.TypeError, "type __qualname__ must be a str, not " + type_name(*qualname));
        }
        cls->qualname = qualname->as<String>()->data;
        cls->dict.erase(qualname_key);
    }
    // __module__: the module calling type()
    TValue module_key = TValue::object(names.__module__);
    if (cls->dict.find(module_key) == nullptr && !frames.empty() && frames.back()->globals != nullptr) {
        if (TValue* mod = frames.back()->globals->table.find_str(names.__name__)) {
            cls->dict.set(module_key, *mod);
        }
    }
    if (TValue* slots = cls->dict.find_str(names.__slots__)) {
        define_slots(*this, cls, *slots);
    }
    // no docstring: __doc__ is None (the docstring of a base class is not inherited)
    if (cls->dict.find_str(names.__doc__) == nullptr) {
        cls->dict.set(TValue::object(names.__doc__), TValue::none());
    }
    if (cell != nullptr) {
        *cell->v = TValue::object(cls);
    }
    if (classdict_cell != nullptr) {
        *classdict_cell->v = TValue::object(cls);
    }

    // type(name, bases, ns, **kwargs): the keywords go to __init_subclass__
    Dict* kwargs = nullptr;
    if (args.nkw > 0) {
        kwargs = new_dict();
        for (int i = 0; i < args.nkw; i++) {
            kwargs->table.set(args.kwnames[std::size_t(i)], args.kw[i]);
        }
    }
    update_hooks(cls);
    class_created(cls, ns.as<Dict>(), kwargs);
    return TValue::object(cls);
}

void VM::check_abstract(Class* cls) {
    if (!cls->is_abstract) {
        return;
    }
    std::vector<std::string> methods;
    if (TValue* abstracts = cls->dict.find_str(intern("__abstractmethods__"))) {
        for (TValue const& name: to_vector(*abstracts)) {
            methods.push_back(name.is<String>() ? "'" + name.as<String>()->data + "'" : repr(name));
        }
    }
    std::sort(methods.begin(), methods.end());
    std::string listed;
    for (std::string const& m: methods) {
        listed += (listed.empty() ? "" : ", ") + m;
    }
    raise(b.TypeError, "Can't instantiate abstract class " + cls->name + " without an implementation for abstract method" +
                           (methods.size() == 1 ? " " : "s ") + listed);
}

TValue VM::construct(TValue cls, CallArgs const& args) {
    ActiveVM active(this);
    NoGC     guard(*this);

    TValue result;
    bool   done  = false;
    Frame* frame = prepare_construct(cls, args, result, done);
    if (done) {
        return result;
    }
    frame->ret_reg = -1;
    push_frame(frame);
    return run(frames.size() - 1).value;
}

TValue VM::call_kwargs(TValue fn, std::vector<TValue> pos, Dict* kwargs) {
    CallArgs a;
    int      npos    = int(pos.size());
    Tuple*   kwnames = nullptr;
    if (kwargs != nullptr && kwargs->table.size() > 0) {
        std::vector<TValue> keys;
        for (auto& e: kwargs->table.entries) {
            if (!e.alive) {
                continue;
            }
            if (!e.key.is<String>()) {
                raise(b.TypeError, "keywords must be strings");
            }
            keys.push_back(plain(e.key));
            pos.push_back(e.value);
        }
        kwnames = new_tuple(std::move(keys));
    }
    a.pos     = pos.data();
    a.npos    = npos;
    a.kwnames = kwnames != nullptr ? kwnames->items.data() : nullptr;
    a.kw      = pos.data() + npos;
    a.nkw     = int(pos.size()) - npos;
    return call(fn, a);
}

bool VM::resume(Generator* gen, TValue sent, TValue& out, TValue thrown) {
    const char* kind = gen->gen_kind == GenKind::Coroutine        ? "coroutine"
                       : gen->gen_kind == GenKind::AsyncGenerator ? "async generator"
                                                                  : "generator";
    if (gen->finished) {
        if (gen->gen_kind == GenKind::Coroutine && thrown.is_undef()) {
            raise(b.RuntimeError, "cannot reuse already awaited coroutine");
        }
        return false;
    }
    if (gen->running) {
        raise(b.ValueError, std::string(kind) + " already executing");
    }

    Frame* frame = gen->frame.get();
    if (!thrown.is_undef()) {
        frame->pending_throw = thrown;
    } else if (!gen->started) {
        if (!sent.is_none()) {
            raise(b.TypeError, std::string("can't send non-None value to a just-started ") +
                                   (gen->gen_kind == GenKind::Generator ? "generator" : "coroutine"));
        }
    } else if (frame->yield_reg >= 0) {
        frame->regs[std::size_t(frame->yield_reg)] = sent;
    }

    gen->started   = true;
    gen->running   = true;
    frame->ret_reg = -1;
    push_frame(frame);

    Status status;
    try {
        status = run(frames.size() - 1);
    } catch (ScriptError& err) {
        gen->running   = false;
        gen->finished  = true;
        gen->yieldfrom = TValue::undef();
        // PEP 479: a StopIteration leaving the generator would end the caller's loop
        bool stop_async = gen->gen_kind == GenKind::AsyncGenerator && isinstance(err.exception, b.StopAsyncIteration);
        if (isinstance(err.exception, b.StopIteration) || stop_async) {
            TValue exc = make_exception(b.RuntimeError, std::string(kind) + " raised " +
                                                            (stop_async ? "StopAsyncIteration" : "StopIteration"));
            Pin    pin(*this, {exc, err.exception});
            ExcState& st       = exc_state(exc.as<Instance>());
            st.cause            = err.exception;
            st.context          = err.exception;
            st.suppress_context = true;
            raise_value(exc);
        }
        throw;
    } catch (...) {
        gen->running   = false;
        gen->finished  = true;
        gen->yieldfrom = TValue::undef();
        throw;
    }

    gen->running = false;
    if (status.yielded) {
        out = status.value;
        return true;
    }

    gen->finished = true;
    gen->retval   = status.value;
    return false;
}

// =============================================================================
// Interpreter
// =============================================================================

Traceback* VM::new_traceback(Frame* frame, TValue next) {
    Proto*     p  = frame->proto;
    int        pc = std::max(frame->pc - 1, 0);
    Traceback* tb = alloc<Traceback>();
    tb->next      = next;
    tb->proto     = p;
    tb->globals   = frame->globals;
    tb->lasti     = pc;
    tb->lineno    = pc < int(p->lines.size()) ? p->lines[std::size_t(pc)] : -1;
    return tb;
}

// the number of characters of the first `bytes` bytes of a utf-8 line (python's
// _PyPegen_byte_offset_to_character_offset)
static int char_offset(std::string const& line, int bytes) {
    int n = 0;
    for (int i = 0; i < bytes && i < int(line.size()); i++) {
        n += (static_cast<unsigned char>(line[std::size_t(i)]) & 0xc0) != 0x80;
    }
    return n;
}

static bool is_blank(char c) { return c == ' ' || c == '\t' || c == '\f'; }

// The secondary range of the carets of an expression (python 3.12's extract_anchors_from_line):
// the operator of a binary operation, the subscript of `a[i]` (byte offsets in the segment)
static bool caret_anchors(std::string const& segment, int& left, int& right) {
    StringBuffer reader(lython::String((segment + "\n").c_str()), lython::String("<segment>"));
    Lexer        lex(reader);
    Parser       parser(lex);

    std::unique_ptr<lython::Module> mod(parser.parse_module());
    if (mod == nullptr || parser.has_errors() || mod->body.size() != 1) {
        return false;
    }
    lython::Expr* stmt = cast<lython::Expr>(mod->body[0]);
    if (stmt == nullptr || stmt->value == nullptr) {
        return false;
    }
    int size = int(segment.size());
    if (BinOp* binop = cast<BinOp>(stmt->value)) {
        ExprNode* l = binop->left;
        ExprNode* r = binop->right;
        if (!l->end_col_offset.has_value()) {
            return false;
        }
        bool found = false;
        for (int i = l->end_col_offset.value(); i < r->col_offset && i < size; i++) {
            if (is_blank(segment[std::size_t(i)])) {
                continue;
            }
            left  = i;
            right = i + 1;
            found = true;
            // a two-character operator (//)
            if (i + 1 < r->col_offset && !is_blank(segment[std::size_t(i + 1)])) {
                right += 1;
            }
            // keep going after the `)` of the left operand
            if (i + 1 < r->col_offset && segment[std::size_t(i)] == ')') {
                continue;
            }
            break;
        }
        return found;
    }
    if (Subscript* sub = cast<Subscript>(stmt->value)) {
        if (!sub->value->end_col_offset.has_value() || !sub->slice->end_col_offset.has_value()) {
            return false;
        }
        left  = sub->value->end_col_offset.value();
        right = sub->slice->end_col_offset.value() + 1;
        while (left < size && segment[std::size_t(left)] != '[') {
            left += 1;
        }
        while (right < size && segment[std::size_t(right)] != ']') {
            right += 1;
        }
        if (right < size) {
            right += 1;
        }
        return true;
    }
    return false;
}

// The line of carets under the source line of a traceback entry (python 3.12's tb_displayline):
// `^^^` under the expression of the instruction, `~~~^^^~~~` with a secondary range; nothing
// when the expression spans the whole line without secondary range
static bool caret_line(std::string const& line, int lineno, Position const& pos, std::string& out) {
    constexpr int indent = 4;
    int           length = char_offset(line, int(line.size()));
    int           blanks = 0;
    while (blanks < int(line.size()) && is_blank(line[std::size_t(blanks)])) {
        blanks += 1;
    }
    int truncation = blanks - indent;
    int start      = char_offset(line, pos.col);
    int end        = char_offset(line, pos.end_col);
    int left       = -1;
    int right      = -1;

    const char* primary   = "^";
    const char* secondary = "^";
    if (pos.end_line == lineno) {
        int bleft = 0, bright = 0;
        if (pos.col < pos.end_col && pos.end_col <= int(line.size())) {
            std::string segment = line.substr(std::size_t(pos.col), std::size_t(pos.end_col - pos.col));
            if (caret_anchors(segment, bleft, bright)) {
                left      = char_offset(segment, bleft) + start;
                right     = char_offset(segment, bright) + start;
                primary   = "~";
                secondary = "^";
            }
        }
    } else {
        // a multi-line expression: up to the last character of the line
        int i = int(line.size());
        while (--i >= 0) {
            if (!std::isspace(static_cast<unsigned char>(line[std::size_t(i)]))) {
                break;
            }
        }
        end = char_offset(line, i + 1);
    }

    bool secondary_range = left != -1 || right != -1;
    if (end - start == length - truncation - indent && !secondary_range) {
        return false;
    }
    out.clear();
    for (int offset = truncation + 1; offset <= end; offset++) {
        if (offset <= start) {
            out += " ";
        } else if (secondary_range && left < offset && offset <= right) {
            out += secondary;
        } else {
            out += primary;
        }
    }
    return true;
}

std::vector<std::string> VM::format_traceback(TValue tb) {
    std::vector<std::string> entries;
    while (tb.is<Traceback>()) {
        Traceback*  t     = tb.as<Traceback>();
        std::string entry = "  File \"" + t->proto->source + "\"";
        if (t->lineno > 0) {
            entry += ", line " + std::to_string(t->lineno);
        }
        entries.push_back(entry + ", in " + t->proto->name);
        // the source line without its indentation (python keeps the trailing spaces), and the
        // carets under the failing expression
        std::string line;
        if (t->lineno > 0 && source_line(t->proto->source, t->lineno, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            std::size_t start = line.find_first_not_of(" \t\f");
            if (start != std::string::npos) {
                entries.push_back("    " + line.substr(start));
                Position    pos;
                std::string carets;
                std::size_t pc = std::size_t(t->lasti);
                if (pc < t->proto->positions.size() &&
                    Position::unpack(t->proto->positions[pc], t->lineno, pos) &&
                    caret_line(line, t->lineno, pos, carets)) {
                    entries.push_back(carets);
                }
            }
        }
        tb = t->next;
    }
    return entries;
}

static TValue exception_value(VM& vm, TValue exc) {
    // `raise ValueError` instantiates the class
    if (exc.is<Class>()) {
        exc = vm.call(exc, {});
    }
    if (!(exc.is<Instance>() && vm.isinstance(exc, vm.b.BaseException))) {
        vm.raise(vm.b.TypeError, "exceptions must derive from BaseException");
    }
    return exc;
}

// the class body namespace is a dict subclass or a mapping (made by __prepare__): name lookups
// go through its __getitem__ (del through __delitem__), false when it raises KeyError
static bool namespace_get(VM& vm, TValue ns, TValue key, TValue& out, bool del = false) {
    try {
        if (del) {
            vm.delitem(ns, key);
        } else {
            out = vm.getitem(ns, key);
        }
        return true;
    } catch (ScriptError& err) {
        if (vm.isinstance(err.exception, vm.b.KeyError)) {
            return false;
        }
        throw;
    }
}

VM::Status VM::run(std::size_t base) {
    for (;;) {
        Frame* frame = frames.back();
        try {
            // ----------------------------------------------------------------
            // Dispatch loop
            // ----------------------------------------------------------------
            Proto*             p    = frame->proto;
            Closure*           cl   = frame->closure;
            Instruction const* code = p->code.data();
            TValue*            R    = frame->regs.data();
            TValue const*      K    = p->k.data();

            // generator.throw(): the exception is raised at the suspended yield
            if (!frame->pending_throw.is_undef()) {
                TValue thrown        = frame->pending_throw;
                frame->pending_throw = TValue::undef();
                raise_value(thrown);
            }

#define RVM_LOAD_FRAME()          \
    frame = frames.back();        \
    p     = frame->proto;         \
    cl    = frame->closure;       \
    code  = p->code.data();       \
    R     = frame->regs.data();   \
    K     = p->k.data();

#define RVM_SAFEPOINT()                        \
    if (gc_requested && nogc == 0) {           \
        collect();                             \
        if (has_pending_finalizers()) {        \
            run_finalizers();                  \
            RVM_LOAD_FRAME();                  \
        }                                      \
    }                                          \
    check_limits();

            for (;;) {
                Instruction i = code[frame->pc++];
                int         a = get_A(i);
                // the coverage (coverage.h): the line of the instruction ran, marked before it
                // runs: an instruction that raises ran its line too
                if (coverage != nullptr) {
                    p->cov.mark(frame->pc - 1);
                }

                if (trace) {
                    std::cerr << p->name << ":" << (frame->pc - 1) << " " << opcode_name(get_op(i)) << " " << a
                              << " " << get_B(i) << " " << get_C(i) << "\n";
                }

                switch (get_op(i)) {
                case OpCode::MOVE: R[a] = R[get_B(i)]; break;
                case OpCode::LOADK: R[a] = K[get_Bx(i)]; break;
                case OpCode::LOADBOOL:
                    R[a] = TValue::boolean(get_B(i) != 0);
                    if (get_C(i)) {
                        frame->pc += 1;
                    }
                    break;
                case OpCode::LOADNONE:
                    for (int j = 0; j <= get_B(i); j++) {
                        R[a + j] = TValue::none();
                    }
                    break;
                case OpCode::LOADUNDEF: R[a] = TValue::undef(); break;
                case OpCode::CLOSE: close_upval(frame, a); break;
                case OpCode::CHECKBOUND:
                    if (R[a].is_undef()) {
                        std::vector<std::string> const& names = frame->proto->regnames;
                        std::string name = std::size_t(a) < names.size() ? names[std::size_t(a)] : "?";
                        raise(b.UnboundLocalError,
                              "cannot access local variable '" + name +
                                  "' where it is not associated with a value");
                    }
                    break;

                case OpCode::GETUPVAL: {
                    UpVal* up = cl->upvals[std::size_t(get_B(i))];
                    if (up->v->is_undef()) {
                        raise(b.NameError,
                              "cannot access free variable '" + cl->proto->upvals[std::size_t(get_B(i))].name +
                                  "' where it is not associated with a value in enclosing scope");
                    }
                    R[a] = *up->v;
                    break;
                }
                case OpCode::SETUPVAL: *cl->upvals[std::size_t(get_B(i))]->v = R[a]; break;

                case OpCode::GETGLOBAL: {
                    TValue     key     = K[get_Bx(i)];
                    HashTable& globals = frame->globals->table;
                    int        slot    = get_cache(i);
                    if (slot != 0) {
                        // the inline cache: the entry of the name in the globals, or in the
                        // builtins while the keys of the globals did not change
                        GlobalCache& cache = p->global_caches[std::size_t(slot - 1)];
                        if (cache.globals == frame->globals->serial) {
                            HashTable& table = cache.builtins == 0 ? globals : builtins->table;
                            if ((cache.builtins == 0 ||
                                 (cache.builtins == builtins->serial && globals.mutations == cache.version)) &&
                                cache.index < table.entries.size()) {
                                HashTable::Entry& e = table.entries[cache.index];
                                if (e.alive && e.key.type == VType::Obj && e.key.o == key.o) {
                                    R[a] = e.value;
                                    break;
                                }
                            }
                        }
                    }
                    if (long index = globals.index_of(key); index >= 0) {
                        R[a] = globals.entries[std::size_t(index)].value;
                        if (slot != 0) {
                            GlobalCache& cache = p->global_caches[std::size_t(slot - 1)];
                            cache.globals      = frame->globals->serial;
                            cache.builtins     = 0;
                            cache.index        = uint32_t(index);
                        }
                    } else if (long index = builtins->table.index_of(key); index >= 0) {
                        R[a] = builtins->table.entries[std::size_t(index)].value;
                        if (slot != 0) {
                            GlobalCache& cache = p->global_caches[std::size_t(slot - 1)];
                            cache.globals      = frame->globals->serial;
                            cache.builtins     = builtins->serial;
                            cache.version      = globals.mutations.value;
                            cache.index        = uint32_t(index);
                        }
                    } else {
                        raise(b.NameError, "name '" + key.as<String>()->data + "' is not defined");
                    }
                    break;
                }
                case OpCode::SETGLOBAL: {
                    TValue     key     = K[get_Bx(i)];
                    HashTable& globals = frame->globals->table;
                    int        slot    = get_cache(i);
                    if (slot != 0) {
                        GlobalCache& cache = p->global_caches[std::size_t(slot - 1)];
                        if (cache.globals == frame->globals->serial && cache.index < globals.entries.size()) {
                            HashTable::Entry& e = globals.entries[cache.index];
                            if (e.alive && e.key.type == VType::Obj && e.key.o == key.o) {
                                e.value = R[a];
                                break;
                            }
                        }
                    }
                    globals.set(key, R[a]);
                    if (slot != 0) {
                        if (long index = globals.index_of(key); index >= 0) {
                            GlobalCache& cache = p->global_caches[std::size_t(slot - 1)];
                            cache.globals      = frame->globals->serial;
                            cache.builtins     = 0;
                            cache.index        = uint32_t(index);
                        }
                    }
                    break;
                }
                case OpCode::DELGLOBAL: {
                    TValue key = K[get_Bx(i)];
                    if (!frame->globals->table.erase(key)) {
                        raise(b.NameError, "name '" + key.as<String>()->data + "' is not defined");
                    }
                    break;
                }

                case OpCode::GETNAME: {
                    TValue key    = K[get_Bx(i)];
                    bool   mapped = frame->ns->subclass != nullptr || !frame->ns_mapping.is_undef();
                    if (mapped) {
                        // a dict subclass or a mapping made by __prepare__: its __getitem__
                        TValue found;
                        TValue ns = frame->ns_mapping.is_undef() ? TValue::object(frame->ns) : frame->ns_mapping;
                        if (namespace_get(*this, ns, key, found)) {
                            R[a] = found;
                            break;
                        }
                    }
                    TValue* own = !mapped ? frame->ns->table.find(key) : nullptr;
                    if (own != nullptr) {
                        R[a] = *own;
                    } else if (TValue* v = frame->globals->table.find(key)) {
                        R[a] = *v;
                    } else if (TValue* v = builtins->table.find(key)) {
                        R[a] = *v;
                    } else {
                        raise(b.NameError, "name '" + key.as<String>()->data + "' is not defined");
                    }
                    break;
                }
                case OpCode::SETNAME:
                    if (!frame->ns_mapping.is_undef()) {
                        setitem(frame->ns_mapping, K[get_Bx(i)], R[a]);
                        break;
                    }
                    if (frame->ns->subclass != nullptr) {
                        setitem(TValue::object(frame->ns), K[get_Bx(i)], R[a]);  // its __setitem__
                        break;
                    }
                    frame->ns->table.set(K[get_Bx(i)], R[a]);
                    break;
                case OpCode::DELNAME: {
                    TValue key = K[get_Bx(i)];
                    if (frame->ns->subclass != nullptr || !frame->ns_mapping.is_undef()) {
                        TValue ignored;
                        TValue ns = frame->ns_mapping.is_undef() ? TValue::object(frame->ns) : frame->ns_mapping;
                        if (namespace_get(*this, ns, key, ignored, true)) {
                            break;
                        }
                        raise(b.NameError, "name '" + key.as<String>()->data + "' is not defined");
                    }
                    if (!frame->ns->table.erase(key)) {
                        raise(b.NameError, "name '" + key.as<String>()->data + "' is not defined");
                    }
                    break;
                }

                case OpCode::GETATTR: {
                    TValue  obj  = R[get_B(i)];
                    String* name = K[get_C(i)].as<String>();
                    int     slot = get_cache(i);
                    if (slot == 0 || !obj.is<Instance>()) {
                        R[a] = getattr(obj, name);
                        break;
                    }
                    // the inline cache of the instruction (AttrCache)
                    Instance*  inst  = obj.as<Instance>();
                    AttrCache& cache = p->caches[std::size_t(slot - 1)];
                    if (inst->cls == cache.cls && cache.tag == cache.cls->version_tag) {
                        switch (cache.kind) {
                        case AttrCache::Absent:
                            if (TValue* v = inst->attrs().find_str(name)) {
                                R[a] = *v;
                                goto dispatched;
                            }
                            break;
                        case AttrCache::ClassValue: {
                            TValue* v = inst->attrs().find_str(name);
                            R[a]      = v != nullptr ? *v : cache.attr;
                            goto dispatched;
                        }
                        case AttrCache::Method: {
                            if (TValue* v = inst->attrs().find_str(name)) {
                                R[a] = *v;
                                goto dispatched;
                            }
                            BoundMethod* m = alloc<BoundMethod>();
                            m->self        = obj;
                            m->func        = cache.attr;
                            R[a]           = TValue::object(m);
                            goto dispatched;
                        }
                        case AttrCache::Descriptor: R[a] = bind(cache.attr, obj, inst->cls); goto dispatched;
                        default: break;
                        }
                    }
                    TValue value = getattr(obj, name);
                    R[a]         = value;
                    fill_getattr_cache(inst, name, cache);
                    break;
                }
                case OpCode::GETATTRR: {
                    TValue name = R[get_C(i)];
                    if (!name.is<String>()) {
                        raise(b.TypeError, "attribute name must be string, not '" + type_name(name) + "'");
                    }
                    R[a] = getattr(R[get_B(i)], name.as<String>());
                    break;
                }
                case OpCode::SETATTR: {
                    TValue  obj  = R[a];
                    String* name = K[get_B(i)].as<String>();
                    int     slot = get_cache(i);
                    if (slot == 0 || !obj.is<Instance>()) {
                        setattr(obj, name, R[get_C(i)]);
                        break;
                    }
                    Instance*  inst  = obj.as<Instance>();
                    AttrCache& cache = p->caches[std::size_t(slot - 1)];
                    if (inst->cls == cache.cls && cache.tag == cache.cls->version_tag) {
                        if (cache.kind == AttrCache::Absent || cache.kind == AttrCache::ClassValue) {
                            inst->attrs().set(TValue::object(name), R[get_C(i)]);
                            goto dispatched;
                        }
                        if (cache.kind == AttrCache::Descriptor) {
                            member_set(cache.attr.as<Member>(), obj, R[get_C(i)]);
                            goto dispatched;
                        }
                    }
                    setattr(obj, name, R[get_C(i)]);
                    fill_setattr_cache(inst, name, cache);
                    break;
                }
                case OpCode::SETATTRR: {
                    TValue name = R[get_B(i)];
                    if (!name.is<String>()) {
                        raise(b.TypeError, "attribute name must be string, not '" + type_name(name) + "'");
                    }
                    setattr(R[a], name.as<String>(), R[get_C(i)]);
                    break;
                }
                case OpCode::DELATTR: {
                    TValue name = R[get_B(i)];
                    if (!name.is<String>()) {
                        raise(b.TypeError, "attribute name must be string, not '" + type_name(name) + "'");
                    }
                    delattr(R[a], name.as<String>());
                    break;
                }

                case OpCode::GETITEM: {
                    TValue obj = R[get_B(i)];
                    TValue key = R[get_C(i)];
                    // fast path: list[int]
                    if (obj.is<List>() && key.is_int() && obj.o->subclass == nullptr) {
                        auto&   items = obj.as<List>()->items;
                        int64_t idx   = key.i < 0 ? key.i + int64_t(items.size()) : key.i;
                        if (idx >= 0 && idx < int64_t(items.size())) {
                            R[a] = items[std::size_t(idx)];
                            break;
                        }
                    }
                    R[a] = getitem(obj, key);
                    break;
                }
                case OpCode::SETITEM: setitem(R[a], R[get_B(i)], R[get_C(i)]); break;
                case OpCode::DELITEM: delitem(R[a], R[get_B(i)]); break;

#define RVM_ARITH(OPC, OVERFLOW, EXPR_FLOAT)                         \
    case OpCode::OPC: {                                                \
        TValue  x = R[get_B(i)];                                       \
        TValue  y = R[get_C(i)];                                       \
        int64_t r;                                                     \
        if (x.type == VType::Int && y.type == VType::Int && !OVERFLOW(x.i, y.i, &r)) { \
            R[a] = TValue::integer(r);                                 \
        } else if (x.type == VType::Float && y.type == VType::Float) { \
            R[a] = EXPR_FLOAT;                                         \
        } else {                                                       \
            R[a] = binop(OpCode::OPC, x, y);                           \
        }                                                              \
        break;                                                         \
    }
                    RVM_ARITH(ADD, LY_ADD_OVERFLOW, TValue::number(x.f + y.f))
                    RVM_ARITH(SUB, LY_SUB_OVERFLOW, TValue::number(x.f - y.f))
                    RVM_ARITH(MUL, LY_MUL_OVERFLOW, TValue::number(x.f * y.f))
#undef RVM_ARITH

                case OpCode::DIV:
                case OpCode::IDIV:
                case OpCode::MOD:
                case OpCode::POW:
                case OpCode::MATMUL:
                case OpCode::SHL:
                case OpCode::SHR:
                case OpCode::BAND:
                case OpCode::BOR:
                case OpCode::BXOR: R[a] = binop(get_op(i), R[get_B(i)], R[get_C(i)]); break;

                case OpCode::AUG: {
                    TValue x  = R[a];
                    TValue y  = R[get_B(i)];
                    OpCode op = OpCode(get_C(i));
                    if (x.type == VType::Int && y.type == VType::Int) {
                        int64_t r;
                        if (op == OpCode::ADD && !LY_ADD_OVERFLOW(x.i, y.i, &r)) {
                            R[a] = TValue::integer(r);
                            break;
                        }
                        if (op == OpCode::SUB && !LY_SUB_OVERFLOW(x.i, y.i, &r)) {
                            R[a] = TValue::integer(r);
                            break;
                        }
                    }
                    R[a] = inplace(op, x, y);
                    break;
                }

                case OpCode::UNM:
                case OpCode::UPLUS:
                case OpCode::INVERT: R[a] = unary(get_op(i), R[get_B(i)]); break;
                case OpCode::NOT: R[a] = TValue::boolean(!truthy(R[get_B(i)])); break;

#define RVM_COMPARE(OPC, OP)                                             \
    case OpCode::OPC: {                                                  \
        TValue x = R[get_B(i)];                                          \
        TValue y = R[get_C(i)];                                          \
        if (x.type == VType::Int && y.type == VType::Int) {              \
            R[a] = TValue::boolean(x.i OP y.i);                          \
        } else if (x.type == VType::Float && y.type == VType::Float) {   \
            R[a] = TValue::boolean(x.f OP y.f);                          \
        } else {                                                         \
            R[a] = compare(OpCode::OPC, x, y);                           \
        }                                                                \
        break;                                                           \
    }
                    RVM_COMPARE(EQ, ==)
                    RVM_COMPARE(NE, !=)
                    RVM_COMPARE(LT, <)
                    RVM_COMPARE(LE, <=)
                    RVM_COMPARE(GT, >)
                    RVM_COMPARE(GE, >=)
#undef RVM_COMPARE

                case OpCode::IS: R[a] = TValue::boolean(R[get_B(i)].same(R[get_C(i)])); break;
                case OpCode::ISNOT: R[a] = TValue::boolean(!R[get_B(i)].same(R[get_C(i)])); break;
                case OpCode::IN: R[a] = TValue::boolean(contains(R[get_C(i)], R[get_B(i)])); break;
                case OpCode::NOTIN: R[a] = TValue::boolean(!contains(R[get_C(i)], R[get_B(i)])); break;

                case OpCode::JMP: {
                    int offset = get_sBx(i);
                    // the safe point is at the jump (Proto::live of pc - 1)
                    if (offset < 0) {
                        RVM_SAFEPOINT();
                    }
                    frame->pc += offset;
                    break;
                }

                case OpCode::TEST: {
                    TValue v      = R[a];
                    bool   truth  = v.type == VType::Bool ? v.b : truthy(v);
                    if (coverage != nullptr) {
                        // the side that ran (coverage.h): the jump skips the instruction after the
                        // test, the fallthrough runs it
                        if (truth != (get_C(i) != 0)) {
                            frame->pc += 1;
                            p->cov.mark_branch(frame->pc - 2, true);
                        } else {
                            p->cov.mark_branch(frame->pc - 1, false);
                        }
                    } else if (truth != (get_C(i) != 0)) {
                        frame->pc += 1;
                    }
                    break;
                }

                case OpCode::CALL:
                case OpCode::CALLKW:
                case OpCode::CALLEX: {
                    RVM_SAFEPOINT();

                    CallArgs            args;
                    std::vector<TValue> expanded;
                    std::vector<TValue> kwvalues;
                    Tuple*              kwnames = nullptr;
                    // f(*gen(), **{...}): the values are only held here (a GC safe native
                    // callee can collect)
                    PinVector pin_expanded;
                    PinVector pin_kwvalues;

                    if (get_op(i) == OpCode::CALL) {
                        args.pos  = &R[a + 1];
                        args.npos = get_B(i);
                    } else if (get_op(i) == OpCode::CALLKW) {
                        Instruction extra = code[frame->pc++];
                        args.pos          = &R[a + 1];
                        args.npos         = get_B(i);
                        args.kw           = &R[a + 1 + get_B(i)];
                        args.nkw          = get_C(i);
                        args.kwnames      = K[get_Ax(extra)].as<Tuple>()->items.data();
                    } else {
                        expanded = to_vector(R[a + 1]);
                        pin_expanded.pin(*this, expanded);
                        args.pos  = expanded.data();
                        args.npos = int(expanded.size());

                        if (get_B(i)) {
                            TValue kw = R[a + 2];
                            if (!kw.is<Dict>()) {
                                raise(b.TypeError, "argument after ** must be a mapping, not " + type_name(kw));
                            }
                            std::vector<TValue> keys;
                            for (auto& e: kw.as<Dict>()->table.entries) {
                                if (!e.alive) {
                                    continue;
                                }
                                if (!e.key.is<String>()) {
                                    raise(b.TypeError, "keywords must be strings");
                                }
                                keys.push_back(plain(e.key));  // interned: f(**{S("a"): 1})
                                kwvalues.push_back(e.value);
                            }
                            pin_kwvalues.pin(*this, kwvalues);
                            kwnames = new_tuple(std::move(keys));
                            R[a + 2] = TValue::object(kwnames);  // keep it alive
                            args.kwnames = kwnames->items.data();
                            args.kw      = kwvalues.data();
                            args.nkw     = int(kwvalues.size());
                        }
                    }

                    TValue result;
                    bool   done     = false;
                    Frame* callee   = prepare_call(R[a], args, result, done);
                    if (done) {
                        R[a] = result;
                        break;
                    }
                    callee->ret_reg = a;
                    push_frame(callee);
                    RVM_LOAD_FRAME();
                    break;
                }

                case OpCode::SELF: {
                    TValue  obj  = R[get_B(i)];
                    String* name = K[get_C(i)].as<String>();
                    int     slot = get_cache(i);
                    AttrCache* cache = slot != 0 ? &p->caches[std::size_t(slot - 1)] : nullptr;
                    // the inline cache: a function of the class of the instance (unless the
                    // instance has an attribute of its name), a native of the builtin class (the
                    // class is compared first: a cached class may be freed)
                    if (cache != nullptr && cache->kind == AttrCache::Method && obj.is<Instance>()) {
                        Instance* inst = obj.as<Instance>();
                        if (inst->cls == cache->cls && cache->tag == cache->cls->version_tag &&
                            inst->attrs().find_str(name) == nullptr) {
                            R[a]     = cache->attr;
                            R[a + 1] = obj;
                            goto dispatched;
                        }
                    } else if (cache != nullptr && cache->kind == AttrCache::Native && is_plain_builtin(obj) &&
                               class_of(obj) == cache->cls && cache->tag == cache->cls->version_tag) {
                        R[a]     = cache->attr;
                        R[a + 1] = obj;
                        goto dispatched;
                    }
                    TValue fn;
                    if (method_lookup(obj, name, fn, cache)) {
                        R[a]     = fn;
                        R[a + 1] = obj;
                    } else {
                        R[a]     = getattr(obj, name);
                        R[a + 1] = TValue::undef();
                    }
                    break;
                }

                case OpCode::CALLSELF: {
                    RVM_SAFEPOINT();

                    CallArgs args;
                    int      nargs = get_B(i);
                    if (get_C(i) > 0) {
                        Instruction extra = code[frame->pc++];
                        args.kw           = &R[a + 2 + nargs];
                        args.nkw          = get_C(i);
                        args.kwnames      = K[get_Ax(extra)].as<Tuple>()->items.data();
                    }
                    TValue self = R[a + 1];
                    if (self.is_undef()) {
                        args.pos  = &R[a + 2];
                        args.npos = nargs;
                    } else if (R[a].is<Native>()) {
                        args.pos  = &R[a + 2];
                        args.npos = nargs;
                        TValue result = call_native_method(R[a].as<Native>(), self, args);
                        R[a] = result;
                        break;
                    } else {
                        // the function of the method, self is its first argument
                        args.pos  = &R[a + 1];
                        args.npos = nargs + 1;
                    }

                    TValue result;
                    bool   done   = false;
                    Frame* callee = prepare_call(R[a], args, result, done);
                    if (done) {
                        R[a] = result;
                        break;
                    }
                    callee->ret_reg = a;
                    push_frame(callee);
                    RVM_LOAD_FRAME();
                    break;
                }

                case OpCode::RETURN: {
                    TValue value = get_B(i) ? R[a] : TValue::none();
                    if (!frame->ctor_self.is_undef()) {
                        if (!value.is_none()) {
                            raise(b.TypeError, "__init__() should return None, not '" + type_name(value) + "'");
                        }
                        value = frame->ctor_self;
                    }

                    int  ret_reg = frame->ret_reg;
                    bool at_base = frames.size() - 1 == base;
                    pop_frame();
                    if (at_base) {
                        return Status{value, false};
                    }
                    RVM_LOAD_FRAME();
                    R[ret_reg] = value;
                    break;
                }

                case OpCode::YIELD: {
                    // generator frames are always executed at the base of a run
                    frame->yield_reg = a;
                    frame->generator->async_yield = get_C(i) != 0;
                    TValue value     = R[get_B(i)];
                    frames.pop_back();
                    return Status{value, true};
                }

                case OpCode::CLOSURE: {
                    Proto*   proto = p->protos[std::size_t(get_Bx(i))];
                    Closure* fn    = new_closure(proto, frame->globals);
                    for (std::size_t u = 0; u < proto->upvals.size(); u++) {
                        UpvalDesc const& desc = proto->upvals[u];
                        fn->upvals[u] = desc.instack ? find_upval(frame, desc.index) : cl->upvals[desc.index];
                    }
                    R[a] = TValue::object(fn);
                    break;
                }

                case OpCode::DEFAULTS: {
                    Closure* fn = R[a].as<Closure>();
                    fn->defaults = R[get_B(i)].as<Tuple>()->items;
                    if (get_C(i)) {
                        fn->kwdefaults = R[get_B(i) + 1].as<Dict>();
                    }
                    break;
                }

                case OpCode::ANNOTATIONS: R[a].as<Closure>()->annotations = R[get_B(i)].as<Dict>(); break;

                case OpCode::NEWLIST: {
                    int b_ = get_B(i);
                    R[a]   = TValue::object(new_list(std::vector<TValue>(R + b_, R + b_ + get_C(i))));
                    break;
                }
                case OpCode::NEWTUPLE: {
                    int b_ = get_B(i);
                    R[a]   = TValue::object(new_tuple(std::vector<TValue>(R + b_, R + b_ + get_C(i))));
                    break;
                }
                case OpCode::NEWSET: {
                    int  b_  = get_B(i);
                    int  n   = get_C(i) & ~newset_constant;
                    Set* set = new_set();
                    if (get_C(i) & newset_constant) {
                        // python's folded frozenset merged into the new set
                        HashTable folded(true);
                        for (int j = 0; j < n; j++) {
                            folded.set(R[b_ + j], TValue::none());
                        }
                        set->table.set_merge(folded);
                    } else {
                        for (int j = 0; j < n; j++) {
                            set->table.set(R[b_ + j], TValue::none());
                        }
                    }
                    R[a] = TValue::object(set);
                    break;
                }
                case OpCode::NEWDICT: {
                    int   b_   = get_B(i);
                    int   n    = get_C(i);
                    Dict* dict = new_dict();
                    for (int j = 0; j < n; j++) {
                        dict->table.set(R[b_ + 2 * j], R[b_ + 2 * j + 1]);
                    }
                    R[a] = TValue::object(dict);
                    break;
                }
                case OpCode::LISTAPPEND: R[a].as<List>()->items.push_back(R[get_B(i)]); break;
                case OpCode::LISTEXTEND: {
                    std::vector<TValue> items = to_vector(R[get_B(i)]);
                    auto&               dest  = R[a].as<List>()->items;
                    dest.insert(dest.end(), items.begin(), items.end());
                    break;
                }
                case OpCode::LISTCONVERT: {
                    auto& items = R[get_B(i)].as<List>()->items;
                    if (get_C(i) == 0) {
                        R[a] = TValue::object(new_tuple(items));
                    } else {
                        Set* set = new_set();
                        for (TValue const& item: items) {
                            set->table.set(item, TValue::none());
                        }
                        R[a] = TValue::object(set);
                    }
                    break;
                }
                case OpCode::DICTUPDATE: {
                    // C = 0: {**src}; the keywords of a call (C = 2, the function is in R[A-2])
                    // or of a class statement (C = 1) reject the names given twice
                    TValue src = R[get_B(i)];
                    int    c   = get_C(i);
                    if (!src.is<Dict>() && !src.is<MappingProxy>()) {
                        if (c != 0) {
                            raise(b.TypeError, keywords_owner(c, R[a - 2]) +
                                                   " argument after ** must be a mapping, not " + type_name(src));
                        }
                        raise(b.TypeError, "'" + type_name(src) + "' object is not a mapping");
                    }
                    HashTable& dest  = R[a].as<Dict>()->table;
                    HashTable& table = src.is<Dict>() ? src.as<Dict>()->table : src.as<MappingProxy>()->table();
                    for (auto& e: table.entries) {
                        if (!e.alive) {
                            continue;
                        }
                        if (c != 0) {
                            if (!e.key.is<String>()) {
                                raise(b.TypeError, "keywords must be strings");
                            }
                            if (dest.find(e.key) != nullptr) {
                                raise(b.TypeError, keywords_owner(c, R[a - 2]) +
                                                       " got multiple values for keyword argument '" +
                                                       e.key.as<String>()->data + "'");
                            }
                        }
                        dest.set(e.key, e.value);
                    }
                    break;
                }

                case OpCode::GETITER: R[a] = iter(R[get_B(i)]); break;

                case OpCode::FORITER: {
                    TValue it = R[a];
                    TValue value;
                    bool   has = false;

                    if (it.is<Iterator>() && it.as<Iterator>()->iter_kind == IterKind::Range) {
                        Iterator* rit = it.as<Iterator>();
                        if (rit->step > 0 ? rit->index < rit->stop : rit->index > rit->stop) {
                            value = TValue::integer(rit->index);
                            rit->index += rit->step;
                            has = true;
                        }
                    } else if (it.is<Generator>()) {
                        // the generator runs on top of this frame, nothing is held natively
                        has = resume(it.as<Generator>(), TValue::none(), value);
                    } else {
                        // next() roots what it holds (map(f, ...) collects in f)
                        has = next(it, value);
                    }

                    if (has) {
                        R[get_B(i)] = value;
                        frame->pc += 1;  // skip the exit jump
                        if (coverage != nullptr) {
                            // the body ran: the test jumps to the exit, the fallthrough to the body
                            p->cov.mark_branch(frame->pc - 2, true);
                        }
                    } else if (coverage != nullptr) {
                        // the loop is over: the jump ran, the body never did
                        p->cov.mark_branch(frame->pc - 1, false);
                    }
                    break;
                }

                case OpCode::GETAWAITABLE: R[a] = awaitable_iter(R[get_B(i)]); break;
                case OpCode::GETAITER: R[a] = async_iter(R[get_B(i)]); break;
                case OpCode::GETANEXT: R[a] = async_next(R[get_B(i)]); break;

                case OpCode::SEND: {
                    // the sub iterator runs on top of this frame (registers are rooted)
                    TValue value;
                    bool   yielded = delegate(frame->generator, R[get_B(i)], R[get_C(i)], value);
                    R[a]           = value;
                    if (yielded) {
                        frame->pc += 1;  // skip the exit jump
                        if (coverage != nullptr) {
                            p->cov.mark_branch(frame->pc - 2, true);
                        }
                    } else if (coverage != nullptr) {
                        p->cov.mark_branch(frame->pc - 1, false);
                    }
                    break;
                }

                case OpCode::ASYNCWITH: {
                    TValue mgr = R[get_B(i)];
                    TValue enter;
                    TValue exit;
                    bool   has_enter = type_method(mgr, intern("__aenter__"), enter);
                    bool   has_exit  = type_method(mgr, intern("__aexit__"), exit);
                    if (!has_enter || !has_exit) {
                        raise(b.TypeError, "'" + type_name(mgr) +
                                               "' object does not support the asynchronous context manager protocol" +
                                               (has_enter ? " (missed __aexit__ method)" : ""));
                    }
                    R[a]     = exit;
                    R[a + 1] = enter;
                    break;
                }

                case OpCode::ENDASYNCFOR:
                    if (!isinstance(R[a], b.StopAsyncIteration)) {
                        throw ScriptError{R[a], true};
                    }
                    break;

                case OpCode::SETUPEXCEPT:
                    frame->handlers.push_back({frame->pc + get_sBx(i), a, int(frame->handling.size())});
                    break;
                case OpCode::POPEXCEPT: frame->handlers.pop_back(); break;

                case OpCode::RAISE: {
                    TValue exc = exception_value(*this, R[a]);
                    if (get_B(i)) {
                        // `raise exc from cause`: the cause is shown instead of the context
                        Pin    pin(*this, {exc});
                        TValue cause = R[get_C(i)];
                        if (cause.is<Class>() && issubclass(cause.as<Class>(), b.BaseException)) {
                            TValue made = call(cause, {});
                            if (!(made.is<Instance>() && isinstance(made, b.BaseException))) {
                                raise(b.TypeError,
                                      "calling " + repr(cause) +
                                          " should have returned an instance of BaseException, not " +
                                          type_name(made));
                            }
                            cause = made;
                        } else if (!cause.is_none() &&
                                   !(cause.is<Instance>() && isinstance(cause, b.BaseException))) {
                            raise(b.TypeError, "exception causes must derive from BaseException");
                        }
                        ExcState& st       = exc_state(exc.as<Instance>());
                        st.cause            = cause;
                        st.suppress_context = true;
                    }
                    last_exception = TValue::undef();
                    throw ScriptError{exc};
                }
                case OpCode::RERAISE:
                    if (get_B(i) == 1) {
                        // a bare `raise` outside an except block: the exception a caller
                        // handles (sys.exception())
                        TValue handled = handled_exception();
                        if (handled.is_none()) {
                            raise(b.RuntimeError, "No active exception to reraise");
                        }
                        throw ScriptError{handled, true};
                    }
                    throw ScriptError{R[a], true};

                case OpCode::PUSHEXCINFO:
                    if (int(frame->handling.size()) > get_B(i)) {
                        frame->handling.resize(std::size_t(get_B(i)));
                    }
                    frame->handling.push_back(R[a]);
                    break;
                case OpCode::POPEXCINFO:
                    if (int(frame->handling.size()) > get_B(i)) {
                        frame->handling.resize(std::size_t(get_B(i)));
                    }
                    break;

                case OpCode::EXCMATCH:
                    R[a] = TValue::boolean(isinstance_any(R[get_B(i)], R[get_C(i)]));
                    break;

                case OpCode::EGMATCH: {
                    NoGC   guard(*this);
                    TValue rest  = R[get_B(i)];
                    TValue match = TValue::none();
                    except_star_match(R[get_C(i)], rest, match);
                    R[a]        = match;
                    R[get_B(i)] = rest;
                    break;
                }

                case OpCode::EGRERAISE: {
                    NoGC guard(*this);
                    int  c = get_C(i);
                    R[a]   = except_star_reraise(R[get_B(i)], R[c].as<List>(), R[c + 1].as<List>(), R[c + 2]);
                    break;
                }

                case OpCode::PREPCLASS: {
                    // python's __build_class__ before the body: the bases that are not classes
                    // are replaced by their __mro_entries__(bases) (class L(list[int])), the
                    // metaclass is the most derived one, its __prepare__ makes the namespace
                    TValue name   = R[a];
                    TValue bases  = R[a + 1];
                    Dict*  kwargs = R[a + 2].is<Dict>() ? R[a + 2].as<Dict>() : nullptr;
                    TValue meta   = TValue::undef();
                    if (kwargs != nullptr) {
                        TValue key = TValue::object(names.metaclass);
                        if (TValue* found = kwargs->table.find(key)) {
                            meta = *found;
                            kwargs->table.erase(key);
                        }
                    }

                    std::vector<TValue> resolved;
                    bool                changed = false;
                    for (TValue const& base: bases.as<Tuple>()->items) {
                        TValue entries;
                        // a function too (typing.NamedTuple, typing.TypedDict): python looks the
                        // attribute up on the base itself
                        bool has_entries = base.is<Instance>() ? special(base, names.__mro_entries__, entries)
                                           : base.is<Closure>() && try_getattr(base, names.__mro_entries__, entries);
                        if (has_entries) {
                            entries = call(entries, {bases});
                            if (!entries.is<Tuple>()) {
                                raise(b.TypeError, "__mro_entries__ must return a tuple");
                            }
                            changed = true;
                            for (TValue const& entry: entries.as<Tuple>()->items) {
                                resolved.push_back(entry);
                            }
                            continue;
                        }
                        resolved.push_back(base);
                    }
                    R[a + 4] = changed ? TValue::object(new_tuple(std::move(resolved))) : bases;
                    Tuple* rbases = R[a + 4].as<Tuple>();

                    bool is_class = true;
                    if (meta.is_undef()) {
                        meta = TValue::object(rbases->items.empty() ? b.type : class_of(rbases->items[0]));
                    } else {
                        is_class = meta.is<Class>();
                    }
                    if (is_class) {
                        meta = TValue::object(calculate_metaclass(meta.as<Class>(), rbases));
                    }
                    R[a + 3] = meta;

                    TValue ns;
                    TValue prepare;
                    if (meta.is<Class>() && meta.as<Class>() == b.type) {
                        ns = TValue::object(new_dict());
                    } else if (try_getattr(meta, names.__prepare__, prepare)) {
                        ns = call_kwargs(prepare, {name, R[a + 4]}, kwargs);
                        if (!ns.is<Dict>()) {
                            // any mapping (python's PyMapping_Check: a __getitem__)
                            std::string owner = is_class ? meta.as<Class>()->name : "<metaclass>";
                            TValue      ignored;
                            if (!ns.is<Instance>() || !special(ns, names.__getitem__, ignored)) {
                                raise(b.TypeError,
                                      owner + ".__prepare__() must return a mapping, not " + type_name(ns));
                            }
                        }
                    } else {
                        ns = TValue::object(new_dict());
                    }
                    R[get_B(i)] = ns;
                    break;
                }

                case OpCode::BUILDCLASS: {
                    // python's __build_class__ after the body: cls = metaclass(name, bases, ns, **kwargs)
                    TValue name   = R[a];
                    TValue meta   = R[a + 3];
                    TValue bases  = R[a + 4];
                    TValue ns     = R[get_C(i)];
                    Dict*  kwargs = R[a + 2].is<Dict>() ? R[a + 2].as<Dict>() : nullptr;
                    UpVal* cell   = nullptr;
                    if (ns.is<Dict>()) {
                        Dict* table = ns.as<Dict>();
                        if (!bases.same(R[a + 1])) {
                            table->table.set(TValue::object(intern("__orig_bases__")), R[a + 1]);
                        }
                        // the __class__ cell of the methods (zero argument super()): type.__new__
                        // sets it to the class
                        if (TValue* found = table->table.find_str(names.__classcell__);
                            found != nullptr && found->is<UpVal>()) {
                            cell = found->as<UpVal>();
                        }
                    } else {
                        // a mapping made by __prepare__
                        if (!bases.same(R[a + 1])) {
                            setitem(ns, TValue::object(intern("__orig_bases__")), R[a + 1]);
                        }
                        TValue found;
                        if (namespace_get(*this, ns, TValue::object(names.__classcell__), found) && found.is<UpVal>()) {
                            cell = found.as<UpVal>();
                        }
                    }

                    TValue cls;
                    if (meta.is<Class>() && meta.as<Class>() == b.type && kwargs == nullptr) {
                        TValue   values[3] = {name, bases, ns};
                        CallArgs targs;
                        targs.pos  = values;
                        targs.npos = 3;
                        cls        = type_new(b.type, targs);
                    } else {
                        cls = call_kwargs(meta, {name, bases, ns}, kwargs);
                    }
                    if (cell != nullptr && cls.is<Class>() && !cell->v->same(cls)) {
                        if (!cell->v->is<Class>()) {
                            raise(b.RuntimeError, "__class__ not set defining " + repr(name) + " as " + repr(cls) +
                                                      ". Was __classcell__ propagated to type.__new__?");
                        }
                        raise(b.TypeError,
                              "__class__ set to " + repr(*cell->v) + " defining " + repr(name) + " as " + repr(cls));
                    }
                    R[a] = cls;
                    break;
                }

                case OpCode::LOADLOCALS:
                    R[a] = frame->ns_mapping.is_undef() ? TValue::object(frame->ns) : frame->ns_mapping;
                    break;

                case OpCode::CLASSDICTGET: {
                    TValue ns  = *cl->upvals[std::size_t(get_B(i))]->v;
                    TValue key = K[get_C(i)];
                    Dict*  own = ns.is<Dict>() ? ns.as<Dict>() : nullptr;
                    if (ns.is<Class>()) {
                        // the class is built: its own attributes
                        if (TValue* v = ns.as<Class>()->dict.find(key)) {
                            R[a] = *v;
                            frame->pc += 1;
                        }
                    } else if (own != nullptr && own->subclass == nullptr) {
                        if (TValue* v = own->table.find(key)) {
                            R[a] = *v;
                            frame->pc += 1;
                        }
                    } else {
                        TValue found;
                        if (namespace_get(*this, ns, key, found)) {
                            R[a] = found;
                            frame->pc += 1;
                        }
                    }
                    break;
                }

                case OpCode::CLASSCELL: {
                    TValue key = TValue::object(get_C(i) == 0 ? names.__classcell__ : names.__classdictcell__);
                    if (!frame->ns_mapping.is_undef()) {
                        setitem(frame->ns_mapping, key, TValue::object(find_upval(frame, a)));
                        break;
                    }
                    frame->ns->table.set(key, TValue::object(find_upval(frame, a)));
                    break;
                }

                case OpCode::SUPER: {
                    if (get_C(i) == 0) {
                        raise(b.RuntimeError, "super(): __class__ cell not found");
                    }
                    TValue owner = *cl->upvals[std::size_t(get_C(i) - 1)]->v;
                    if (!owner.is<Class>()) {
                        // python reads the cell first: super() while the class body runs
                        raise(b.NameError, "cannot access free variable '__class__' where it is not associated "
                                           "with a value in enclosing scope");
                    }
                    TValue self = R[get_B(i)];
                    if (self.is_undef()) {
                        raise(b.RuntimeError, "super(): arg[0] deleted");
                    }
                    Class* start = owner.as<Class>();
                    if (!isinstance(self, start) && !(self.is<Class>() && issubclass(self.as<Class>(), start))) {
                        raise(b.TypeError, "super(type, obj): obj must be an instance or subtype of type");
                    }
                    Super* sup = alloc<Super>();
                    sup->start = start;
                    sup->self  = self;
                    R[a]       = TValue::object(sup);
                    break;
                }

                case OpCode::CONVERT: {
                    TValue v = R[get_B(i)];
                    switch (get_C(i)) {
                    case 's': R[a] = str(to_str(v)); break;
                    case 'r': R[a] = str(repr(v)); break;
                    default: R[a] = str(ascii_escape(repr(v))); break;
                    }
                    break;
                }

                case OpCode::FORMAT: {
                    std::string spec;
                    if (get_C(i) != NO_REG) {
                        spec = to_str(R[get_C(i)]);
                    }
                    R[a] = str(format(R[get_B(i)], spec));
                    break;
                }

                case OpCode::BUILDSTRING: {
                    std::string out_;
                    int         b_ = get_B(i);
                    for (int j = 0; j < get_C(i); j++) {
                        out_ += to_str(R[b_ + j]);
                    }
                    R[a] = str(out_);
                    break;
                }

                case OpCode::IMPORT: {
                    NoGC guard(*this);
                    R[a] = import_statement(K[get_Bx(i)].as<Tuple>(), frame);
                    break;
                }

                case OpCode::IMPORTFROM: {
                    NoGC guard(*this);
                    R[a] = import_from(R[get_B(i)], K[get_C(i)].as<String>(), frame->globals);
                    break;
                }

                case OpCode::IMPORTSTAR: {
                    NoGC guard(*this);
                    import_star(R[a], frame->ns != nullptr ? frame->ns : frame->globals);
                    break;
                }

                case OpCode::EXTRAARG:
                case OpCode::NOP:
                case OpCode::Count: break;
                }
            dispatched:
                stats.instructions += 1;
            }
#undef RVM_LOAD_FRAME
#undef RVM_SAFEPOINT
        } catch (ScriptError& err) {
            // ----------------------------------------------------------------
            // Unwind to the closest handler
            // ----------------------------------------------------------------
            // the traceback has an entry per frame the exception went through, the line
            // where it went through first (a re-raise keeps the line of the first raise)
            // (python's PyTraceBack_Here: the entries are prepended to its __traceback__)
            Instance* inst = err.exception.is<Instance>() ? err.exception.as<Instance>() : nullptr;
            if (!last_exception.same(err.exception)) {
                traceback       = TValue::none();
                traceback_frame = nullptr;
                last_exception  = err.exception;
                bool known      = inst != nullptr && inst->exc && inst->exc->traceback.is<Traceback>();
                if (err.reraise) {
                    // re-raised by the frame that caught it, after other exceptions
                    if (known) {
                        traceback       = inst->exc->traceback;
                        traceback_frame = frames.back();
                    }
                } else {
                    // `raise e` of an exception that was raised before: python adds the frames
                    // to its traceback
                    if (known) {
                        traceback = inst->exc->traceback;
                    }
                    set_exception_context(err.exception);
                }
            }

            for (;;) {
                Frame* top = frames.back();
                if (traceback_frame != top) {
                    traceback       = TValue::object(new_traceback(top, traceback));
                    traceback_frame = top;
                    if (inst != nullptr) {
                        exc_state(inst).traceback = traceback;
                    }
                }

                if (!top->handlers.empty()) {
                    Handler h = top->handlers.back();
                    top->handlers.pop_back();
                    if (int(top->handling.size()) > h.depth) {
                        top->handling.resize(std::size_t(h.depth));
                    }
                    top->regs[std::size_t(h.reg)] = err.exception;
                    top->pc                       = h.pc;
                    break;
                }

                traceback_frame = nullptr;
                bool at_base = frames.size() - 1 == base;
                if (top->generator != nullptr) {
                    top->generator->finished = true;
                    top->generator->running  = false;
                }
                pop_frame();
                if (at_base) {
                    throw;
                }
            }
        } catch (std::bad_alloc const&) {
            // [0] * 10 ** 15: the allocation failed, raised as a MemoryError in the frame
            // (the next iteration raises it inside the dispatch loop so it is unwound normally)
            frames.back()->pending_throw = make_exception(b.MemoryError, "");
        } catch (std::length_error const&) {
            frames.back()->pending_throw = make_exception(b.MemoryError, "");
        }
    }
}

// =============================================================================
// Exception chaining
// =============================================================================

namespace {
// the __context__ / __cause__ of an exception, undef when there is none
TValue chained(VM& vm, TValue exc, String* name) {
    if (!exc.is<Instance>() || !exc.as<Instance>()->exc) {
        return TValue::undef();
    }
    ExcState& st    = *exc.as<Instance>()->exc;
    TValue    value = name == vm.names.__cause__ ? st.cause : st.context;
    return !value.is_none() ? value : TValue::undef();
}
}  // namespace

// python's _PyErr_SetObject: the exception being handled (the innermost one of the frames,
// a generator sees the one of its caller) becomes the context of the exception raised,
// a cycle the new context would create is broken
void VM::set_exception_context(TValue value) {
    if (!value.is<Instance>()) {
        return;
    }
    TValue handled = TValue::undef();
    for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
        if (!(*it)->handling.empty()) {
            handled = (*it)->handling.back();
            break;
        }
    }
    if (handled.is_undef() || handled.is_none() || handled.same(value)) {
        return;
    }

    // `value` already in the context chain of `handled`: cut the chain before it
    // (the slow pointer stops on a cycle that was already there)
    TValue o      = handled;
    TValue slow   = handled;
    bool   toggle = false;
    for (;;) {
        TValue context = chained(*this, o, names.__context__);
        if (context.is_undef()) {
            break;
        }
        if (context.same(value)) {
            exc_state(o.as<Instance>()).context = TValue::none();
            break;
        }
        o = context;
        if (o.same(slow)) {
            break;
        }
        if (toggle) {
            slow = chained(*this, slow, names.__context__);
        }
        toggle = !toggle;
    }
    exc_state(value.as<Instance>()).context = handled;
}

namespace {
void format_chain(VM& vm, TValue exc, std::unordered_set<GCObject*>& seen, std::string& out) {
    if (exc.is_obj()) {
        seen.insert(exc.o);
    }

    // python's print_exception_cause_and_context
    TValue cause   = chained(vm, exc, vm.names.__cause__);
    TValue context = chained(vm, exc, vm.names.__context__);
    if (!cause.is_undef()) {
        if (!(cause.is_obj() && seen.count(cause.o) > 0)) {
            format_chain(vm, cause, seen, out);
            out += "\nThe above exception was the direct cause of the following exception:\n\n";
        }
    } else if (!context.is_undef()) {
        bool suppressed = exc.as<Instance>()->exc->suppress_context;
        if (!suppressed && !(context.is_obj() && seen.count(context.o) > 0)) {
            format_chain(vm, context, seen, out);
            out += "\nDuring handling of the above exception, another exception occurred:\n\n";
        }
    }

    TValue tb = exc.is<Instance>() && exc.as<Instance>()->exc ? exc.as<Instance>()->exc->traceback
                                                              : TValue::none();
    std::vector<std::string> entries = vm.format_traceback(tb);
    if (vm.isinstance(exc, vm.b.BaseExceptionGroup)) {
        // TODO: python also prints the traceback and the chain of each sub-exception
        out += vm.format_exception_group(exc, entries);
        return;
    }
    // an exception that was never raised has no traceback
    if (!entries.empty()) {
        out += "Traceback (most recent call last):\n";
        for (std::string const& entry: entries) {
            out += entry + "\n";
        }
    }
    // a SyntaxError shows the line and the caret of the error, then its msg
    std::string syntax = vm.format_syntax_error(exc);
    out += syntax.empty() ? vm.format_exception(exc) + "\n" : syntax;
}
}  // namespace

std::string VM::format_uncaught(TValue exc) {
    std::unordered_set<GCObject*> seen;
    std::string                   out;
    format_chain(*this, exc, seen, out);
    return out;
}

// =============================================================================
// Modules
// =============================================================================

RunResult VM::run_module(Proto* proto, Module* module) {
    ActiveVM active(this);
    // the AST depth of this run: the one of this VM (VM::max_ast_depth), 0 for the passes of the
    // next program of the thread (see ASTDepthReset above)
    ASTDepthReset ast_depth;
    RunResult     result;
    // the prototypes of the run, for the coverage (coverage.h)
    result.protos = protos;

    protos.push_back(proto);
    modules->table.set(str(module->name), TValue::object(module));
    prepare_sys();

    Closure* cl = new_closure(proto, module->globals);
    Frame*   frame = new_frame(cl);
    pins.push_back(TValue::object(cl));

    std::size_t depth = frames.size();
    // the output of this run is counted from here (RunResult::output_bytes): print() and the
    // prompt of input(), the writes of the natives
    std::size_t written = output_written;
    // the wall time of this run (VM::time_limit): the deadline of the safe points and of the
    // blocking waits (time.sleep, the event loop) is measured from here
    run_deadline = time_limit != 0
                       ? std::chrono::steady_clock::now() +
                             std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                 std::chrono::duration<double>(time_limit))
                       : std::chrono::steady_clock::time_point{};
    // the deadline of the waits is the one of this run: a VM run twice does not wait until the
    // deadline of the run before it (VM::wait_deadline, loop_sleep)
    waits_deadline = run_deadline;
    // the steps of this run (VM::step): the counter of the run is read here, the steps this VM
    // spent since the run before it are written back to it, and the steps its threads spent are
    // read into the cache the safe points spend from
    if (steps_left != nullptr) {
        sync_steps();
    }
    // the heap of the run starts from what it holds now: a VM run twice does not count the heap
    // of the first run twice (VM::memory_used, VM::check_limits)
    std::size_t heap_at_start = memory_cap != 0 ? memory_used() : 0;
    // the bytes counted since the last measure of the heap are spent by this run
    heap_allocated = 0;
    heap_freed     = 0;
    // the heap the program may grow during this run (VM::check_limits): the cap of the host less
    // what the VM already holds. A cap the VM is already above is not a run that may grow at all:
    // the object a native asks for then raises the python MemoryError of check_size, the guest
    // may catch it, and the next safe point stops the run with StopReason::Memory
    // (VM::memory_overflow)
    std::size_t heap_room  = memory_cap != 0 && memory_cap > heap_at_start ? memory_cap - heap_at_start : 0;
    heap_limit      = heap_at_start + heap_room;
    memory_overflow = memory_cap != 0 && heap_room == 0;
    // the object a native asks for is measured against the heap of this run and not against the
    // cap of the host alone: a VM run twice does not get the whole cap twice
    heap_check = memory_cap != 0 ? heap_limit : 0;
    try {
        push_frame(frame);
        result.value = run(frames.size() - 1).value;
    } catch (LimitError const& limit) {
        // a limit of the host stopped the run: no traceback, the guest is not shown where it
        // was stopped, and no python `except` clause could catch it
        result.ok     = false;
        result.reason = limit.reason;
        result.limit  = limit.reason;
        result.limit_message = limit.message;
        result.error  = limit.message + "\n";
        traceback       = TValue::none();
        traceback_frame = nullptr;
        last_exception  = TValue::undef();
    } catch (ScriptError& err) {
        result.ok        = false;
        result.exception = err.exception;
        result.reason    = StopReason::Exception;

        if (isinstance(err.exception, b.SystemExit)) {
            // python's handle_system_exit: no traceback, the code is the exit status
            result.exited = true;
            result.reason = StopReason::Exit;
            TValue code   = TValue::none();
            try {
                NoGC guard(*this);
                code = getattr(err.exception, intern("code"));
                if (code.is_integral()) {
                    result.exit_code = int(code.as_int());
                } else if (!code.is_none()) {
                    result.error     = to_str(code) + "\n";
                    result.exit_code = 1;
                }
            } catch (ScriptError&) {
                result.exit_code = 1;
            }
        } else {
            result.error = format_uncaught(err.exception);
        }
        traceback       = TValue::none();
        traceback_frame = nullptr;
        last_exception  = TValue::undef();
    }

    // the prototypes of the run, whatever stopped it (the coverage snapshots them: coverage.h)
    result.protos = protos;

    // should not happen, but keep the stack consistent
    while (frames.size() > depth) {
        pop_frame();
    }
    pins.pop_back();
    result.output_bytes = output_written - written;
    return result;
}

static std::string dirname(std::string const& path) {
    std::size_t pos = path.find_last_of('/');
    if (pos == std::string::npos) {
        return ".";
    }
    return path.substr(0, pos);
}

bool VM::read_source(std::string const& file, std::string& out) {
    for (auto const& loader: loaders) {
        if ((loader->required() & ~capabilities.bits) == 0 && loader->read_source(file, out)) {
            return true;
        }
        out.clear();
    }
    return false;
}

bool VM::source_line(std::string const& file, int line, std::string& out) {
    if (file.empty() || (file.front() == '<' && file.back() == '>') || line < 1) {
        return false;
    }
    auto found = sources.find(file);
    if (found == sources.end()) {
        std::string content;
        read_source(file, content);
        found = sources.emplace(file, content).first;
    }
    std::string const& text  = found->second;
    std::size_t        start = 0;
    for (int i = 1; i < line; i++) {
        start = text.find('\n', start);
        if (start == std::string::npos) {
            return false;
        }
        start += 1;
    }
    if (start >= text.size()) {
        return false;
    }
    std::size_t end = text.find('\n', start);
    out             = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    return true;
}

// the line `line` (1-based) of `text` with its newline (SyntaxError.text)
static std::string text_line(std::string const& text, int line) {
    std::size_t start = 0;
    for (int i = 1; i < line; i++) {
        start = text.find('\n', start);
        if (start == std::string::npos) {
            return "";
        }
        start += 1;
    }
    if (start > text.size()) {
        return "";
    }
    std::size_t end = text.find('\n', start);
    return text.substr(start, end == std::string::npos ? std::string::npos : end - start + 1);
}

// the size of a line without its newline
static int line_size(std::string const& line) {
    std::size_t n = line.size();
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
        n -= 1;
    }
    return int(n);
}

// the location of a parse error (python's SyntaxError attributes)
static void parse_error_info(ParsingError const& perr, std::string const& code, SyntaxErrorInfo& error) {
    error.kind = perr.error_kind.empty() ? "SyntaxError" : std::string(perr.error_kind.c_str());
    if (error.kind != "IndentationError" && error.kind != "TabError") {
        error.kind = "SyntaxError";
    }
    lython::String msg = ParsingErrorPrinter::message(perr);
    error.msg  = std::string(msg.data(), msg.size());

    // a newline / end of file token is on the line after the statement it ends (see
    // ParsingErrorPrinter::print_tok): the error is after the last character of the statement
    Token const& tok    = perr.received_token;
    bool         at_end = tok.type() == tok_newline || tok.type() == tok_eof || tok.type() == tok_desindent;
    int          line   = tok.line();
    if (at_end && (tok.type() != tok_eof || tok.col() == 0) && line > 1) {
        line -= 1;
    }
    error.lineno = line;
    error.text   = text_line(code, line);
    if (at_end || error.kind != "SyntaxError") {
        error.offset = char_offset(error.text, line_size(error.text)) + 1;
    } else {
        error.offset = char_offset(error.text, std::max(0, int(tok.begin_col()))) + 1;
    }
    error.end_lineno = error.lineno;
    error.end_offset = error.offset;
}

// replace the expression statements of the module body (outside of its functions and classes)
// by __builtin_print_expr(value): compile(mode='single') shows their values
static void print_expressions(lython::Module* mod, Array<StmtNode*>& body) {
    for (StmtNode*& stmt: body) {
        switch (stmt->kind) {
        case NodeKind::Expr: {
            Expr* expr = cast<Expr>(stmt);
            if (expr->value == nullptr || expr->value->kind == NodeKind::Comment) {
                break;
            }
            Name* fn = mod->new_object<Name>();
            fn->id   = StringRef("__builtin_print_expr");
            fn->ctx  = ExprContext::Load;
            fn->lineno     = expr->value->lineno;
            fn->col_offset = expr->value->col_offset;
            Call* call = mod->new_object<Call>();
            call->func = fn;
            call->args.push_back(expr->value);
            call->lineno         = expr->value->lineno;
            call->col_offset     = expr->value->col_offset;
            call->end_lineno     = expr->value->end_lineno;
            call->end_col_offset = expr->value->end_col_offset;
            expr->value = call;
            break;
        }
        case NodeKind::If:
            print_expressions(mod, cast<If>(stmt)->body);
            for (Array<StmtNode*>& branch: cast<If>(stmt)->bodies) {
                print_expressions(mod, branch);
            }
            print_expressions(mod, cast<If>(stmt)->orelse);
            break;
        case NodeKind::For:
            print_expressions(mod, cast<For>(stmt)->body);
            print_expressions(mod, cast<For>(stmt)->orelse);
            break;
        case NodeKind::While:
            print_expressions(mod, cast<While>(stmt)->body);
            print_expressions(mod, cast<While>(stmt)->orelse);
            break;
        case NodeKind::With: print_expressions(mod, cast<With>(stmt)->body); break;
        case NodeKind::Try: {
            Try* n = cast<Try>(stmt);
            print_expressions(mod, n->body);
            for (ExceptHandler& handler: n->handlers) {
                print_expressions(mod, handler.body);
            }
            print_expressions(mod, n->orelse);
            print_expressions(mod, n->finalbody);
            break;
        }
        case NodeKind::Match:
            for (MatchCase& branch: cast<Match>(stmt)->cases) {
                print_expressions(mod, branch.body);
            }
            break;
        case NodeKind::Inline: print_expressions(mod, cast<Inline>(stmt)->body); break;
        default: break;
        }
    }
}

// the modules the VM can import (the same sources as VM::import): the modules already in
// sys.modules, the native modules, the frozen ones, the loaders of the standard library and the
// loaders of the directories the importer searches (VM::search_path: sys.path once prepare_sys
// filled it, else the list prepare_sys builds -- VM::path, LYTHONPATH, the library, "."). Sema
// asks it through ImportLib::runtime_module to know which imports name a module whose content it
// does not read: an import of a module none of them provides is a ModuleNotFoundError, reported by
// `lython rvm --strict` like any other diagnostic. The dotted names (`os.path`) and the namespace
// packages are handled by sema itself (sema_import.cpp `runtime_module`).
static bool vm_provides_module(VM& vm, std::string const& name) {
    // a module already imported is there whatever the loaders say (VM::import checks it first)
    if (vm.modules != nullptr && vm.modules->table.find(vm.str(name)) != nullptr) {
        return true;
    }
    // the native modules: the factory of the module in the builtins dict, like VM::import (a host
    // can add one that is not in rvm::native_module_names)
    if (vm.builtins != nullptr && vm.builtins->table.find(vm.str("__native_module_" + name)) != nullptr) {
        return true;
    }
    if (find_frozen(name) != nullptr) {
        return true;
    }
    // the loaders whose capability the VM was not granted never run (VM::import)
    auto usable = [&](Loader const& loader) { return (loader.required() & ~vm.capabilities.bits) == 0; };
    std::vector<std::string> dirs = vm.search_path();
    ModuleSource             source;
    for (auto const& loader: vm.loaders) {
        if (!usable(*loader)) {
            continue;
        }
        // the library loaders (FrozenLoader, LibraryLoader) are asked whatever the search path is
        if (VM::is_library_loader(*loader)) {
            if (loader->find(name, {}, source)) {
                return true;
            }
            continue;
        }
        if (loader->find(name, dirs, source)) {
            return true;
        }
        // a namespace package (PEP 420): a directory without __init__.py is a module too
        std::vector<std::string> portions;
        loader->namespace_portions(name, dirs, portions);
        if (!portions.empty()) {
            return true;
        }
    }
    return false;
}

std::unique_ptr<lython::Module>
analyse_code(VM& vm, std::string const& code, CompileOptions const& options, SyntaxErrorInfo& error) {
    std::string const& filename = options.filename;
    error.filename              = filename;

    // the source lines of the tracebacks
    if (options.register_source && !filename.empty() && !(filename.front() == '<' && filename.back() == '>')) {
        vm.sources[filename] = code;
    }
    // the depth of the passes of this analysis is the one of the VM that analyses: a VM that does
    // not limit the depth of its program is walked with the default of utilities/recursion.h, and
    // the override of a VM of an earlier analysis of this thread is not read here (run_source sets
    // it from VM::max_ast_depth at the entry point of every run, and the VM of the constant
    // folding has no depth of its own)
    struct ASTDepthRun {
        ASTDepthRun(VM& vm) {
            previous           = ast_depth_override;
            ast_depth_override = ast_depth_of_run(vm);
        }
        ~ASTDepthRun() { ast_depth_override = previous; }
        int previous = 0;
    } ast_depth_run(vm);
    StringBuffer reader(lython::String(code.c_str()), lython::String(filename.c_str()));
    Lexer        lex(reader);
    Parser       parser(lex);
    // the dial of the analysis (docs/mode.rst): the parser reads the `# lython:` pragma of the
    // code into the options, the sema of the code below runs under them
    parser.options = options.analysis;

    std::unique_ptr<lython::Module> mod(parser.parse_module());
    // a copy: the options are the caller's, the pragma of the code is read into this one
    AnalysisOptions analysis = parser.options;
    if (parser.has_errors()) {
        StringStream ss;
        parser.show_diagnostics(ss);
        error.formatted = std::string("SyntaxError: ") + ss.str().c_str();
        parse_error_info(parser.get_errors()[0], code, error);
        return nullptr;
    }

    // a source error found after parsing: at the line of `node`
    auto invalid = [&](std::string const& msg, CommonAttributes const* node) {
        error.kind = "SyntaxError";
        error.msg  = msg;
        if (node != nullptr && node->lineno > 0) {
            error.lineno     = node->lineno;
            error.text       = text_line(code, node->lineno);
            error.offset     = char_offset(error.text, node->col_offset) + 1;
            error.end_lineno = error.lineno;
            error.end_offset = error.offset;
        }
        error.formatted = "SyntaxError: " + msg;
        return nullptr;
    };

    // too deeply nested for sema, the lowering or the compiler (python fails in its compiler too)
    auto too_deep = [&]() {
        error.kind      = "RecursionError";
        error.msg       = "maximum recursion depth exceeded during compilation";
        error.formatted = "RecursionError: " + error.msg;
    };

    // the coverage (coverage.h): the branches of the source and the `# pragma: no cover` ranges
    // are read before the constant folding, the branches the folding removes are then known (they
    // are reported as folded, never as missed). The scan itself runs at the end of the compilation
    // (compile_code), when the compiled branches are known
    if (vm.coverage != nullptr) {
        rvm::CoverageSource source;
        rvm::scan_coverage_source(vm, filename, mod.get(), source);
        vm.coverage_sources[filename] = std::move(source);
    }

    // `lython rvm --strict`: the diagnostics of sema stop the compilation of the program
    // files (not the standard library, whose modules are dynamic on purpose, nor the code
    // given to exec / eval / compile, whose namespace sema does not know). A module importing
    // the comptime module is judged once its code is made (after the folding)
    bool library           = !vm.library_dir().empty() && filename.rfind(vm.library_dir(), 0) == 0;
    bool source            = !filename.empty() && filename.front() == '<' && filename.back() == '>';
    bool strict            = vm.strict_sema && !library && !source;
    bool strict_after_fold = false;
    if (strict) {
        for (StmtNode* stmt: mod->body) {
            if (Import* imp = cast<Import>(stmt)) {
                for (Alias& alias: imp->names) {
                    strict_after_fold = strict_after_fold || alias.name == StringRef("comptime");
                }
            }
            if (ImportFrom* imp = cast<ImportFrom>(stmt)) {
                strict_after_fold = strict_after_fold || (imp->module.has_value() && imp->module.value() == StringRef("comptime"));
            }
        }
    }
    auto report_strict = [&](auto& errors) {
        // the diagnostics of the errors of the module: an error stops the program, a warning is
        // reported and does not (nothing emits one yet)
        Array<Diagnostic> diagnostics;
        for (auto& err: errors) {
            diagnostics.push_back(err.get()->diagnostic(lython::String(filename.c_str())));
        }

        std::string all;
        for (std::size_t i = 0; i < diagnostics.size(); i++) {
            Diagnostic const& diagnostic = diagnostics[i];
            all += filename;
            if (diagnostic.range.lineno > 0) {
                all += ":" + std::to_string(diagnostic.range.lineno);
            }
            all += ": " + std::string(diagnostic.message.data(), diagnostic.message.size()) + "\n";
        }

        // the location of the first error: the node it points at, the statement that holds it
        // when the node has no line of its own
        Diagnostic const&     first = diagnostics[0];
        SemaException const*  err   = errors[0].get();
        CommonAttributes const* where =
            first.anchor == nullptr ? nullptr : DiagnosticRange::attributes(first.anchor);
        if (where == nullptr || where->lineno <= 0) {
            where = err->stmt;
        }
        invalid("strict mode: " + std::string(first.message.data(), first.message.size()), where);
        error.formatted = all + std::to_string(count_blocking(diagnostics)) + " error(s) (--strict)";
    };

    // SEMA -> LOWERING -> VM. The errors python reports when it compiles (`return` outside a
    // function, `break` outside a loop, global / nonlocal misuse, ...) stop the compilation:
    // sema is the only pass that checks them, the lowering and the compiler assume valid code.
    // The other diagnostics (NameError, TypeError, AttributeError, ...) are runtime errors in
    // python, the program still runs (a `try` can expect them): `lython lint` shows them.
    // The imports are not followed: every module is analysed when it is compiled. Sema still
    // knows which of them name a module the VM cannot import at all (vm_provides_module), so that
    // `--strict` reports the missing ones.
    {
        ImportLib imports;
        imports.read_files     = false;
        imports.read_host_source = false;
        imports.runtime_module = [&](lython::String const& name) {
            return vm_provides_module(vm, std::string(name.data(), name.size()));
        };

        // what sema makes from the shared builtin types belongs to this module
        lython::GCObject* previous_owner = lython::GCObject::shared_owner();
        lython::GCObject::shared_owner() = mod.get();
        struct Restore {
            lython::GCObject* owner;
            ~Restore() { lython::GCObject::shared_owner() = owner; }
        } restore{previous_owner};

        SemanticAnalyser sema(&imports);
        // the dial of the analysis (docs/mode.rst): the mode the caller gave the compiler, and
        // the pragma of the code
        sema.options = analysis;
        sema.rewrite_calls = false;
        try {
            sema.exec(mod.get(), 0);
        } catch (RecursionDepthError const&) {
            too_deep();
            return nullptr;
        }
        for (auto& err: sema.errors) {
            // a module too deep for sema was not checked entirely
            if (dynamic_cast<RecursionError const*>(err.get()) != nullptr) {
                too_deep();
                return nullptr;
            }
        }
        for (auto& err: sema.errors) {
            SemaSyntaxError const* syntax = dynamic_cast<SemaSyntaxError const*>(err.get());
            if (syntax == nullptr) {
                continue;
            }
            std::string message = err->what();
            if (message.rfind("SyntaxError: ", 0) == 0) {
                message = message.substr(13);
            }
            // python reports the expression it rejects, or the statement
            CommonAttributes const* where = err->expr;
            if (where == nullptr || where->lineno <= 0) {
                where = err->stmt;
            }
            invalid(message, where);
            // the format of the errors of the compiler (Compiler::fail)
            if (error.lineno > 0) {
                error.formatted += " (line " + std::to_string(error.lineno) + ")";
            }
            return nullptr;
        }

        if (strict && !strict_after_fold && !sema.errors.empty()) {
            report_strict(sema.errors);
            return nullptr;
        }
    }
    // eval: a single expression, the module returns its value
    if (options.mode == CompileMode::Eval) {
        StmtNode* expr = nullptr;
        for (StmtNode* stmt: mod->body) {
            Expr* e = cast<Expr>(stmt);
            if (e != nullptr && e->value != nullptr && e->value->kind == NodeKind::Comment) {
                continue;
            }
            if (expr != nullptr || e == nullptr || e->value == nullptr) {
                return invalid("invalid syntax", stmt);
            }
            expr = stmt;
        }
        if (expr == nullptr) {
            error.lineno = 1;
            error.offset = 1;
            return invalid("invalid syntax", nullptr);
        }
        // the depth of the passes of this analysis is the one of the VM that analyses (see above):
        // a VM that does not limit the depth of its program walks its AST with the default
        struct ASTDepthRun {
            ASTDepthRun(VM& vm) {
                previous           = ast_depth_override;
                ast_depth_override = ast_depth_of_run(vm);
            }
            ~ASTDepthRun() { ast_depth_override = previous; }
            int previous = 0;
        } ast_depth_run(vm);
        Return* ret     = mod->new_object<Return>();
        ret->value      = cast<Expr>(expr)->value;
        ret->lineno     = expr->lineno;
        ret->col_offset = expr->col_offset;
        mod->body.clear();
        mod->body.push_back(ret);
    } else if (options.mode == CompileMode::Single) {
        // a single statement (simple statements on one line, or a compound statement)
        StmtNode* first = nullptr;
        for (StmtNode* stmt: mod->body) {
            Expr* e = cast<Expr>(stmt);
            if (e != nullptr && e->value != nullptr && e->value->kind == NodeKind::Comment) {
                continue;
            }
            if (first != nullptr) {
                return invalid("multiple statements found while compiling a single statement", first);
            }
            first = stmt;
        }
        print_expressions(mod.get(), mod->body);
    }

    // SEMA -> FOLD -> LOWERING: the pure expressions of constants are evaluated, the module level
    // bindings made by factories become definitions, the splices of the comptime module are
    // expanded (even without the folding: they are not an optimization)
    if (options.fold) {
        comptime::FoldOptions fold_options;
        fold_options.names          = options.fold_names;
        fold_options.constants      = vm.fold_constants;
        fold_options.factories      = vm.fold_constants;
        // the coverage (coverage.h): the calls of the pure user functions are **not** evaluated at
        // compile time while the VM measures the coverage. The evaluation replaces the call by a
        // constant and its body is never compiled: the lines and the branches of that body would
        // be reported as missed although the program runs them. The other foldings stay on: a
        // branch whose test is a constant is gone from the code and is reported as folded, not as
        // missed
        fold_options.user_functions = vm.coverage == nullptr;
        comptime::FoldStats folding = comptime::fold_module(mod.get(), fold_options, &vm);
        vm.stats.folded += std::size_t(folding.folded);
        vm.stats.fold_evaluations += std::size_t(folding.evaluations);
        vm.stats.fold_vms += folding.vm ? 1 : 0;
        vm.stats.fold_seconds += folding.seconds;
        if (!folding.errors.empty()) {
            invalid(folding.errors[0].message, folding.errors[0].where);
            if (error.lineno > 0) {
                error.formatted += " (line " + std::to_string(error.lineno) + ")";
            }
            return nullptr;
        }
        // FOLD -> SEMA: the code made at compile time is checked like the code written (the
        // errors python reports when it compiles stop the compilation)
        if ((folding.generated() || strict_after_fold) && options.mode != CompileMode::Eval) {
            ImportLib imports;
            imports.read_files     = false;
            imports.read_host_source = false;
            imports.runtime_module = [&](lython::String const& name) {
                return vm_provides_module(vm, std::string(name.data(), name.size()));
            };

            lython::GCObject* previous_owner = lython::GCObject::shared_owner();
            lython::GCObject::shared_owner() = mod.get();
            struct Restore {
                lython::GCObject* owner;
                ~Restore() { lython::GCObject::shared_owner() = owner; }
            } restore{previous_owner};

            SemanticAnalyser sema(&imports);
            // the dial of the analysis (docs/mode.rst): the mode the caller gave the compiler,
            // and the pragma of the code
            sema.options = analysis;
            sema.rewrite_calls = false;
            try {
                sema.exec(mod.get(), 0);
            } catch (RecursionDepthError const&) {
                too_deep();
                return nullptr;
            }
            for (auto& err: sema.errors) {
                SemaSyntaxError const* syntax = dynamic_cast<SemaSyntaxError const*>(err.get());
                if (syntax == nullptr) {
                    continue;
                }
                std::string message = err->what();
                if (message.rfind("SyntaxError: ", 0) == 0) {
                    message = message.substr(13);
                }
                CommonAttributes const* where = err->expr;
                if (where == nullptr || where->lineno <= 0) {
                    where = err->stmt;
                }
                invalid("in the code made at compile time: " + message, where);
                if (error.lineno > 0) {
                    error.formatted += " (line " + std::to_string(error.lineno) + ")";
                }
                return nullptr;
            }
            if (strict_after_fold && !sema.errors.empty()) {
                report_strict(sema.errors);
                return nullptr;
            }
        }
    }
    return mod;
}

Proto* compile_code(VM& vm, std::string const& code, CompileOptions const& options, SyntaxErrorInfo& error) {
    std::string const&              filename = options.filename;
    std::unique_ptr<lython::Module> mod      = analyse_code(vm, code, options, error);
    if (mod == nullptr) {
        return nullptr;
    }

    // too deeply nested for the lowering or the compiler (python fails in its compiler too)
    auto too_deep = [&]() {
        error.kind      = "RecursionError";
        error.msg       = "maximum recursion depth exceeded during compilation";
        error.formatted = "RecursionError: " + error.msg;
    };

    ANormalForm                     anf;
    // the optimize level of the code: CompileOptions::optimize, the level of the VM when it is
    // -1 (the default). The asserts are stripped and `__debug__` is false at this level
    // (ANormalForm::optimize)
    anf.optimize = options.optimize >= 0 ? options.optimize : vm.optimize;
    std::unique_ptr<lython::Module> lowered;
    try {
        lowered.reset(cast<lython::Module>(anf.module(mod.get(), 0)));
    } catch (RecursionDepthError const&) {
        too_deep();
        return nullptr;
    }

    Compiler compiler(vm, filename);
    compiler.temp_prefix     = anf.temp_prefix.c_str();
    compiler.mode            = options.mode;
    compiler.namespace_scope = options.namespace_scope;
    Proto* proto             = compiler.compile_module(lowered.get());
    if (proto == nullptr) {
        if (compiler.too_deep) {
            too_deep();
        } else {
            error.kind      = "SyntaxError";
            error.msg       = compiler.error_message;
            error.formatted = "SyntaxError: " + compiler.error;
            if (compiler.error_line > 0) {
                // python reads the text of the errors found by its compiler from the file (none
                // for `<string>`): the offset is the start of the statement
                std::string line = text_line(code, compiler.error_line);
                error.lineno     = compiler.error_line;
                error.offset     = 1;
                std::size_t lead = line.find_first_not_of(" \t\f");
                if (lead != std::string::npos) {
                    error.offset = char_offset(line, int(lead)) + 1;
                }
                error.end_lineno = error.lineno;
                error.end_offset = error.offset;
            }
        }
    }
    // the branches of the source of the file the folding removed are recorded now, the compiled
    // code is over: the snapshot of the run folds the ones the compiled code has none of into the
    // record (coverage.h). The entry is erased: the source of a file is read once, a second
    // compilation of it does not add the same branches twice
    if (vm.coverage != nullptr) {
        auto found = vm.coverage_sources.find(filename);
        if (found != vm.coverage_sources.end()) {
            rvm::record_coverage_source(vm, filename, found->second);
            vm.coverage_sources.erase(found);
        }
    }
    return proto;
}

Proto* compile_source(VM& vm, std::string const& code, std::string const& filename, std::string& error) {
    CompileOptions options;
    options.filename = filename;
    // the dial of the analysis (docs/mode.rst): the mode of the VM, the one its caller set
    options.analysis.mode = vm.analysis_mode;
    SyntaxErrorInfo info;
    Proto*          proto = compile_code(vm, code, options, info);
    if (proto == nullptr) {
        error = info.formatted;
    }
    return proto;
}

RunResult VM::run_source(std::string const& code, std::string const& given_filename) {
    ActiveVM active(this);
    // the AST depth of this run: the one of this VM (VM::max_ast_depth), 0 when it does not limit
    // it. The override is set only when this VM limits the depth: a VM that does not leaves the
    // override of the sandbox above it (VM::sandbox installs it on the thread of the VM), and the
    // passes of the program below are the ones that walk it with that depth
    if (max_ast_depth > 0) {
        ast_depth_override = max_ast_depth;
    }

    // lython writes every path with '/' (a path given with '\\' on Windows)
    std::string const filename = given_filename == "<string>" ? given_filename : files::generic_path(given_filename);

    if (filename != "<string>" && path.empty()) {
        path.push_back(dirname(filename));
    }

    // the steps of this run: the budget of the sandbox (step_budget_total, what the VM had when
    // it was made: a thread of the program runs under the steps its VM had left). The steps are
    // spent here and not in VM::sandbox, so a VM run twice does not get the budget twice. A VM
    // whose steps were set by hand (the comptime VM, comptime/fold.cpp) keeps its own
    if (step_limited) {
        step_budget = step_budget_total != 0 ? step_budget_total : std::max<int64_t>(step_budget, 0);
    }
    // the counter the threads of the program share is refilled with the budget of the sandbox,
    // whatever the steps this VM spent since the run before it: the budget is the one of the
    // program, not of the VM that runs it (a VM run twice gives the budget twice, and the thread
    // of a program that ran before this one is not spent out of the budget of this one). A VM
    // without the counter (the comptime VM, a VM whose steps were set by hand) keeps the line above
    if (steps_left != nullptr && step_budget_total != 0) {
        steps_spent = 0;
        steps_left->store(step_budget_total, std::memory_order_relaxed);
        // the budget of this run is spent from the cache, and the counter is read from it at the
        // first safe point (VM::step): the steps of the run before this one are not spent twice
        steps_cache = step_budget_total;
    }
    // the main module is in sys.modules before its source is compiled (python does the same):
    // the sema of `--strict` asks the VM what it can import (vm_provides_module) while the
    // source is compiled, so `import __main__` finds it in the table already
    Module* module = new_module("__main__");
    modules->table.set(str("__main__"), TValue::object(module));

    std::string error;
    Proto*      proto = compile_source(*this, code, filename, error);
    if (proto == nullptr) {
        RunResult result;
        result.ok     = false;
        result.error  = error + "\n";
        result.reason = StopReason::Exception;
        // the program is nested deeper than this VM allows: the host sees the depth of the run
        // even when the program never ran (the passes stopped it, limits.h StopReason::Depth)
        if (depth_limited && error.find("maximum recursion depth exceeded") != std::string::npos) {
            limits_hit += 1;
            limits_reasons.push_back(StopReason::Depth);
            result.reason = StopReason::Depth;
        }
        return result;
    }

    if (argv.empty()) {
        argv.push_back(filename == "<string>" ? "" : filename);
    }
    // the main module of the program: the source and the file of the first run of this VM, which
    // the threads of the program run as __mp_main__ (threads.cpp, MainLoader). The bootstrap of a
    // thread is not the main module of the program that started it: the VM of that thread is made
    // from the job of the program (VM::main_source below), and the bootstrap it runs would
    // replace it with "import threads / threads._run_thread()"
    if (main_file.empty() && given_filename != "<thread>") {
        main_source = code;
        main_file   = filename;
    }

    // the globals of python's __main__ (__loader__ is None, python's is a SourceFileLoader)
    pins.push_back(TValue::object(module));
    Dict* g = module->globals;
    g->table.set(TValue::object(names.__package__), TValue::none());
    g->table.set(str("__loader__"), TValue::none());
    g->table.set(str("__spec__"), TValue::none());
    g->table.set(str("__annotations__"), TValue::object(new_dict()));
    g->table.set(str("__builtins__"), TValue::object(builtins_module));
    if (filename != "<string>") {
        g->table.set(str("__file__"), str(filename));
    }
    g->table.set(str("__cached__"), TValue::none());
    RunResult result = run_module(proto, module);
    pins.pop_back();
    return result;
}

TValue VM::import_statement(Tuple* spec, Frame* frame) {
    std::string const& requested = spec->items[0].as<String>()->data;
    TValue             fromlist  = spec->items[1];
    ImportMode         mode      = ImportMode(spec->items[2].as_int());
    Dict*              globals   = frame->globals;

    TValue* hook = builtins->table.find(TValue::object(intern("__import__")));
    if (hook == nullptr) {
        raise(b.ImportError, "__import__ not found");
    }

    // the original __import__: the importer, without the arguments
    if (hook->same(import_native)) {
        if (mode != ImportMode::Top) {
            return import(requested, globals);
        }
        TValue      module = import(requested, globals);
        std::size_t dot    = requested.find('.');
        return dot == std::string::npos ? module : import(requested.substr(0, dot), globals);
    }

    // __import__(name, globals, locals, fromlist, level), locals is None in a function
    std::size_t level = 0;
    while (level < requested.size() && requested[level] == '.') {
        level += 1;
    }
    std::string name   = requested.substr(level);
    TValue      locals = TValue::none();
    if (!frame->ns_mapping.is_undef()) {
        locals = frame->ns_mapping;
    } else if (frame->ns != nullptr) {
        locals = TValue::object(frame->ns);
    } else if (frame->proto != nullptr && frame->proto->is_module && globals != nullptr) {
        locals = TValue::object(globals);
    }
    TValue hook_fn = *hook;
    Pin    pin(*this, {hook_fn});
    TValue module  = call(hook_fn,
                          {str(name),
                           globals != nullptr ? TValue::object(globals) : TValue::none(),
                           locals,
                           fromlist,
                           TValue::integer(int64_t(level))});
    if (mode != ImportMode::Leaf) {
        return module;
    }

    // import a.b.c as x: x is __import__(...).b.c (or sys.modules['a.b.c'])
    std::size_t start = name.find('.');
    while (start != std::string::npos) {
        std::size_t end  = name.find('.', start + 1);
        std::string attr = name.substr(start + 1, end == std::string::npos ? std::string::npos : end - start - 1);
        Pin         hold(*this, {module});
        module = import_from(module, intern(attr), globals);
        start  = end;
    }
    return module;
}

void VM::raise_import(Class* cls, std::string const& message, std::string const& name, TValue path) {
    TValue    exc  = make_exception(cls, message);
    Pin       pin(*this, {exc});
    Instance* inst = exc.as<Instance>();
    inst->attrs().set(str("name"), str(name));
    inst->attrs().set(str("path"), path);
    raise_value(exc);
}

// from module import name: the attribute, or the submodule module.name
TValue VM::import_from(TValue module, String* name, Dict* globals) {
    if (!module.is<Module>()) {
        // whatever a replaced __import__ returned: its attribute, or sys.modules['<__name__>.name']
        Pin pin(*this, {module});
        try {
            return getattr(module, name);
        } catch (ScriptError& err) {
            if (!isinstance(err.exception, b.AttributeError)) {
                throw;
            }
        }
        TValue pkgname = TValue::undef();
        try {
            pkgname = getattr(module, names.__name__);
        } catch (ScriptError& err) {
            if (!isinstance(err.exception, b.AttributeError)) {
                throw;
            }
        }
        if (pkgname.is<String>()) {
            if (TValue* mod = modules->table.find(str(pkgname.as<String>()->data + "." + name->data))) {
                return *mod;
            }
            raise_import(b.ImportError,
                         "cannot import name '" + name->data + "' from '" + pkgname.as<String>()->data +
                             "' (unknown location)",
                         pkgname.as<String>()->data);
        }
        TValue exc = make_exception(b.ImportError, "cannot import name '" + name->data +
                                                       "' from '<unknown module name>' (unknown location)");
        raise_value(exc);
    }
    Module* mod = module.as<Module>();
    if (TValue* value = mod->globals->table.find(TValue::object(name))) {
        return *value;
    }
    try {
        return import(mod->name + "." + name->data, globals);
    } catch (ScriptError& err) {
        if (!isinstance(err.exception, b.ModuleNotFoundError)) {
            throw;
        }
    }
    // python names the file of the module
    TValue* file = mod->globals->table.find(str("__file__"));
    bool    has  = file != nullptr && file->is<String>();
    raise_import(b.ImportError,
                 "cannot import name '" + name->data + "' from '" + mod->name + "' (" +
                     (has ? file->as<String>()->data : std::string("unknown location")) + ")",
                 mod->name, has ? *file : TValue::none());
}

// from module import *: the names of __all__, or the names not starting with `_`
void VM::import_star(TValue module, Dict* target) {
    if (!module.is<Module>() || target == nullptr) {
        raise(b.TypeError, "import * expects a module");
    }
    Dict* globals = module.as<Module>()->globals;
    if (TValue* all = globals->table.find(TValue::object(names.__all__))) {
        for (TValue const& item: to_vector(*all)) {
            if (!item.is<String>()) {
                raise(b.TypeError, "Item in " + module.as<Module>()->name + ".__all__ must be str");
            }
            TValue* value = globals->table.find(item);
            if (value == nullptr) {
                raise(b.AttributeError, "module '" + module.as<Module>()->name + "' has no attribute '" +
                                            item.as<String>()->data + "'");
            }
            target->table.set(item, *value);
        }
        return;
    }
    for (auto& e: globals->table.entries) {
        if (e.alive && e.key.is<String>() && !e.key.as<String>()->data.empty() &&
            e.key.as<String>()->data[0] != '_') {
            target->table.set(e.key, e.value);
        }
    }
}

// .mod / ..pkg.mod relative to the package of the importing module
std::string VM::resolve_relative(std::string const& name, Dict* globals) {
    std::size_t level = 0;
    while (level < name.size() && name[level] == '.') {
        level += 1;
    }
    std::string rest = name.substr(level);

    TValue* package = globals != nullptr ? globals->table.find(TValue::object(names.__package__)) : nullptr;
    if (package == nullptr || !package->is<String>() || package->as<String>()->data.empty()) {
        raise(b.ImportError, "attempted relative import with no known parent package");
    }
    std::string base = package->as<String>()->data;
    for (std::size_t i = 1; i < level; i++) {
        std::size_t dot = base.rfind('.');
        if (dot == std::string::npos) {
            raise(b.ImportError, "attempted relative import beyond top-level package");
        }
        base = base.substr(0, dot);
    }
    return rest.empty() ? base : base + "." + rest;
}

TValue VM::import(std::string const& requested, Dict* globals) {
    std::string name = !requested.empty() && requested[0] == '.' ? resolve_relative(requested, globals)
                                                                 : requested;
    if (TValue* mod = modules->table.find(str(name))) {
        if (mod->is_none()) {
            raise_import(b.ModuleNotFoundError, "import of " + name + " halted; None in sys.modules", name);
        }
        return *mod;
    }

    // the modules giving access to the host need a capability (capabilities.h): the native
    // ones, asyncio of the standard library (on top of _loop)
    static const std::pair<const char*, Capability> gated[] = {
        {"_time", Capability::Clock},
        {"_loop", Capability::EventLoop},
        {"asyncio", Capability::EventLoop},
    };
    for (auto const& [module, cap]: gated) {
        if (name == module && !allowed(cap)) {
            raise_import(b.ImportError,
                         "import of '" + name + "' is not allowed: the VM has no '" +
                             capability_name(cap) + "' capability",
                         name);
        }
    }

    // native modules
    if (TValue* factory = builtins->table.find(str("__native_module_" + name))) {
        TValue mod = call(*factory, {});
        modules->table.set(str(name), mod);
        return mod;
    }

    // `import a.b` imports the package `a` first: python names the first missing package
    // ("No module named 'a'")
    std::size_t parent_dot = name.rfind('.');
    if (parent_dot != std::string::npos) {
        std::string parent_name = name.substr(0, parent_dot);
        TValue      parent      = import(parent_name, globals);
        // the package may have imported its submodule
        if (TValue* mod = modules->table.find(str(name))) {
            return *mod;
        }
        bool is_package = false;
        if (parent.is<Module>()) {
            TValue* package = parent.as<Module>()->globals->table.find(TValue::object(names.__package__));
            is_package      = package != nullptr && package->is<String>() &&
                         package->as<String>()->data == parent_name;
        }
        if (!is_package) {
            raise_import(b.ModuleNotFoundError,
                         "No module named '" + name + "'; '" + parent_name + "' is not a package", name);
        }
    }

    // sys.path, the str items (python ignores the others too); the frozen modules do not need it
    std::vector<std::string> search;
    TValue                   sys_path = sys_attr("path");
    bool                     bad_path = !sys_path.is<List>();
    if (!bad_path) {
        for (TValue const& dir: sys_path.as<List>()->items) {
            if (dir.is<String>()) {
                std::string const& text = dir.as<String>()->data;
                search.push_back(text.empty() ? "." : text);  // '' is the current directory
            }
        }
        // a sandbox that scoped the disk (PathScope, loader.h) imports from the root only: every
        // directory of sys.path is resolved against it, the '.' of a program that replaced
        // sys.path included, and a directory that leaves the root is dropped (the module is not
        // there). The library directory is outside the root by design and stays readable
        // (loader.h)
        std::string const library = library_dir();
        if (scope != nullptr) {
            std::vector<std::string> scoped;
            for (std::string const& dir: search) {
                std::string resolved;
                if (dir == library || scope->check(dir, resolved)) {
                    if (std::find(scoped.begin(), scoped.end(), dir) == scoped.end()) {
                        scoped.push_back(dir);
                    }
                }
            }
            search = scoped;
        }
    }

    // the loaders (loader.h): sys.path on the disk and the hosts' ones, the standard library;
    // the loaders needing a capability the VM does not have are skipped
    auto usable = [&](Loader const& loader) { return (loader.required() & ~capabilities.bits) == 0; };

    // CPython's order: the directories of sys.path before the standard library (sys.path[0] is
    // the directory of the script, a `random.py` there shadows the library one), the library
    // where its directory is in sys.path (prepare_sys puts it after LYTHONPATH), after all of
    // them when it is not there (the frozen library, a sys.path replaced by the program)
    std::string const&       library = library_dir();
    auto                     split   = library.empty() ? search.end() : std::find(search.begin(), search.end(), library);
    std::vector<std::string> before(search.begin(), split);
    std::vector<std::string> after(split == search.end() ? split : split + 1, search.end());

    ModuleSource source;
    bool         found = false;
    auto         find  = [&](bool library_loaders, std::vector<std::string> const& dirs) {
        for (auto const& loader: loaders) {
            if (is_library_loader(*loader) == library_loaders && usable(*loader) &&
                loader->find(name, dirs, source)) {
                return true;
            }
        }
        return false;
    };
    found = find(false, before) || find(true, {}) || (!after.empty() && find(false, after));

    if (!found && bad_path) {
        raise(b.ImportError, "sys.path must be a list of directory names");
    }

    if (found) {
        // the SyntaxError of the module source, like python
        CompileOptions options;
        options.filename = source.file;
        // the dial of the analysis (docs/mode.rst): the mode of the VM
        options.analysis.mode = analysis_mode;
        SyntaxErrorInfo error;
        Proto*          proto = compile_code(*this, source.code, options, error);
        if (proto == nullptr) {
            raise_syntax_error(error);
        }
        protos.push_back(proto);

        Module* module = new_module(name);
        TValue  result = TValue::object(module);
        modules->table.set(str(name), result);

        // the package relative imports resolve against
        std::size_t last_dot = name.rfind('.');
        std::string package  = source.is_package ? name : (last_dot == std::string::npos ? "" : name.substr(0, last_dot));
        module->globals->table.set(TValue::object(names.__package__), str(package));
        // the file of the module and the directory of a package, resolved against the root of a
        // sandbox like every other path of the VM: a module imported through a symbolic link is
        // the module of the directory the link names, so its __path__ and the tracebacks of its
        // submodules name a path of the root (a VM with no scope keeps the paths as they are)
        std::string module_file = source.file;
        std::string module_dir  = source.package_dir;
        if (scope != nullptr) {
            std::string resolved;
            if (!module_file.empty() && scope->check(module_file, resolved)) {
                module_file = resolved;
            }
            if (!module_dir.empty() && scope->check(module_dir, resolved)) {
                module_dir = resolved;
            }
        }
        if (source.is_package) {
            std::vector<TValue> dirs;
            if (!module_dir.empty()) {
                dirs.push_back(str(module_dir));
            }
            module->globals->table.set(str("__path__"), TValue::object(new_list(std::move(dirs))));
        }
        if (!source.builtin) {
            set_module_file(module, module_file);
        }

        // run the module body
        try {
            call(TValue::object(new_closure(proto, module->globals)), {});
        } catch (...) {
            if (source.builtin) {
                modules->table.erase(str(name));
            }
            throw;
        }

        // bind the submodule on its parent package
        if (last_dot != std::string::npos) {
            TValue parent = import(name.substr(0, last_dot), globals);
            setattr(parent, intern(name.substr(last_dot + 1)), result);
        }
        return result;
    }

    // namespace package (PEP 420): the directories without __init__.py, when no module or regular
    // package is found on the whole path; its __path__ lists them all
    std::vector<std::string> portion_dirs;  // the script directory is often `.` too
    for (auto const& loader: loaders) {
        if (usable(*loader)) {
            loader->namespace_portions(name, search, portion_dirs);
        }
    }
    if (!portion_dirs.empty()) {
        std::vector<TValue> portions;
        for (std::string const& dir: portion_dirs) {
            portions.push_back(str(dir));
        }
        Module* module = new_module(name);
        TValue  result = TValue::object(module);
        modules->table.set(str(name), result);
        module->globals->table.set(TValue::object(names.__package__), str(name));
        module->globals->table.set(str("__file__"), TValue::none());
        module->globals->table.set(str("__path__"), TValue::object(new_list(std::move(portions))));

        std::size_t dot = name.rfind('.');
        if (dot != std::string::npos) {
            TValue parent = import(name.substr(0, dot), globals);
            setattr(parent, intern(name.substr(dot + 1)), result);
        }
        return result;
    }

    raise_import(b.ModuleNotFoundError, "No module named '" + name + "'", name);
}

bool VM::is_library_loader(Loader const& loader) {
    return dynamic_cast<FrozenLoader const*>(&loader) != nullptr ||
           dynamic_cast<LibraryLoader const*>(&loader) != nullptr;
}

std::string const& VM::library_dir() const {
    static std::string const none;
    for (auto const& loader: loaders) {
        if (auto const* library = dynamic_cast<LibraryLoader const*>(loader.get())) {
            return library->dir;
        }
    }
    return none;
}

void VM::set_library(std::string const& dir) {
    loaders.erase(std::remove_if(loaders.begin(), loaders.end(),
                                 [](std::shared_ptr<Loader> const& loader) { return is_library_loader(*loader); }),
                  loaders.end());
    if (!dir.empty()) {
        loaders.insert(loaders.begin(), std::make_shared<LibraryLoader>(dir));
    }
}

bool VM::missing_module(TValue exception, std::string const& name) {
    if (!isinstance(exception, b.ModuleNotFoundError) || !exception.is<Instance>()) {
        return false;
    }
    TValue* missing = exception.as<Instance>()->attrs().find(str("name"));
    return missing != nullptr && missing->is<String>() && missing->as<String>()->data == name;
}

TValue VM::import_library(std::string const& name, const char* feature) {
    try {
        return import(name, nullptr);
    } catch (ScriptError& err) {
        if (!missing_module(err.exception, name)) {
            throw;
        }
    }
    raise_import(b.ModuleNotFoundError,
                 "No module named '" + name + "' (used by " + feature + "): the standard library is not available",
                 name);
}

// =============================================================================
// Garbage collector
// =============================================================================

void VM::mark_object(GCObject* obj, std::vector<GCObject*>& gray) {
    if (obj == nullptr || obj->marked) {
        return;
    }
    obj->marked = true;
    gray.push_back(obj);
}

void VM::mark_value(TValue const& v, std::vector<GCObject*>& gray) {
    if (v.type == VType::Obj) {
        mark_object(v.o, gray);
    }
}

void VM::mark_table(HashTable& table, std::vector<GCObject*>& gray) {
    for (auto& e: table.entries) {
        if (e.alive) {
            mark_value(e.key, gray);
            mark_value(e.value, gray);
        }
    }
}

void VM::mark_frame(Frame* frame, std::vector<GCObject*>& gray) {
    mark_object(frame->closure, gray);
    mark_object(frame->proto, gray);
    // the live registers at the instruction of the frame (a call, a yield, a safe point: pc - 1):
    // the scratch registers below Proto::live, the temporaries of Proto::temp_live, the named
    // variables. The dead ones are cleared (their objects may be freed)
    Proto*      proto = frame->proto;
    std::size_t nregs = frame->regs.size();
    std::size_t limit = nregs;
    std::size_t at    = std::size_t(frame->pc) - 1;
    bool        known = frame->pc > 0 && proto != nullptr && at < proto->live.size();
    if (known) {
        limit = std::min<std::size_t>(nregs, proto->live[at]);
    }
    std::size_t     tbase = known ? std::size_t(proto->temp_base) : 0;
    std::size_t     tend  = known && !proto->temp_live.empty() ? tbase + std::size_t(proto->temp_count) : 0;
    std::size_t     words = known ? std::size_t(proto->temp_count + 63) / 64 : 0;
    uint64_t const* tlive = tend > 0 ? &proto->temp_live[at * words] : nullptr;
    for (std::size_t r = 0; r < nregs; r++) {
        bool live = r < limit;
        if (live && r >= tbase && r < tend) {
            std::size_t t = r - tbase;
            live          = (tlive[t / 64] >> (t % 64)) & 1;
        }
        if (live) {
            mark_value(frame->regs[r], gray);
        } else {
            frame->regs[r] = TValue::undef();
        }
    }
    mark_object(frame->ns, gray);
    mark_value(frame->ns_mapping, gray);
    mark_object(frame->locals, gray);
    mark_object(frame->globals, gray);
    mark_value(frame->ctor_self, gray);
    mark_value(frame->pending_throw, gray);
    mark_value(frame->object, gray);
    for (TValue const& v: frame->handling) {
        mark_value(v, gray);
    }
    mark_object(frame->generator, gray);
    for (UpVal* uv = frame->open_upvals; uv != nullptr; uv = uv->next_open) {
        mark_object(uv, gray);
    }
}

void VM::traverse(GCObject* obj, std::vector<GCObject*>& gray) {
    mark_object(obj->subclass, gray);
    mark_object(obj->subclass_attrs, gray);
    switch (obj->kind) {
    case ObjType::String:
    case ObjType::Range:
    case ObjType::Complex:
    case ObjType::Bytes:
    case ObjType::ByteArray:
    case ObjType::Long:
    case ObjType::BoxedFloat:
    case ObjType::Ellipsis: break;
    case ObjType::List:
        for (TValue const& v: static_cast<List*>(obj)->items) {
            mark_value(v, gray);
        }
        break;
    case ObjType::Tuple:
        for (TValue const& v: static_cast<Tuple*>(obj)->items) {
            mark_value(v, gray);
        }
        break;
    case ObjType::Dict: mark_table(static_cast<Dict*>(obj)->table, gray); break;
    case ObjType::DictView: mark_object(static_cast<DictView*>(obj)->dict, gray); break;
    case ObjType::MemoryView: mark_value(static_cast<MemoryView*>(obj)->obj, gray); break;
    case ObjType::MappingProxy:
        mark_object(static_cast<MappingProxy*>(obj)->cls, gray);
        mark_object(static_cast<MappingProxy*>(obj)->dict, gray);
        break;
    case ObjType::Set: mark_table(static_cast<Set*>(obj)->table, gray); break;
    case ObjType::Proto: {
        Proto* p = static_cast<Proto*>(obj);
        for (TValue const& v: p->k) {
            mark_value(v, gray);
        }
        for (Proto* child: p->protos) {
            mark_object(child, gray);
        }
        for (String* name: p->params) {
            mark_object(name, gray);
        }
        break;
    }
    case ObjType::Closure: {
        Closure* cl = static_cast<Closure*>(obj);
        mark_object(cl->proto, gray);
        for (UpVal* uv: cl->upvals) {
            mark_object(uv, gray);
        }
        for (TValue const& v: cl->defaults) {
            mark_value(v, gray);
        }
        mark_object(cl->kwdefaults, gray);
        mark_object(cl->annotations, gray);
        mark_object(cl->globals, gray);
        mark_object(cl->dict, gray);
        mark_value(cl->name, gray);
        mark_value(cl->qualname, gray);
        mark_value(cl->doc, gray);
        mark_value(cl->module, gray);
        mark_value(cl->type_params, gray);
        break;
    }
    case ObjType::UpVal: mark_value(*static_cast<UpVal*>(obj)->v, gray); break;
    case ObjType::Native: mark_value(static_cast<Native*>(obj)->self, gray); break;
    case ObjType::BoundMethod: {
        BoundMethod* m = static_cast<BoundMethod*>(obj);
        mark_value(m->self, gray);
        mark_value(m->func, gray);
        break;
    }
    case ObjType::Class: {
        Class* cls = static_cast<Class*>(obj);
        for (Class* base: cls->bases) {
            mark_object(base, gray);
        }
        for (Class* base: cls->mro) {
            mark_object(base, gray);
        }
        mark_table(cls->dict, gray);
        break;
    }
    case ObjType::Instance: {
        Instance* inst = static_cast<Instance*>(obj);
        mark_object(inst->cls, gray);
        mark_table(inst->attrs_, gray);
        mark_object(inst->dict, gray);
        for (uint32_t k = 0; k < inst->nslots; k++) {
            mark_value(inst->slots[k], gray);
        }
        if (inst->exc) {
            ExcState& st = *inst->exc;
            mark_value(st.args, gray);
            mark_value(st.cause, gray);
            mark_value(st.context, gray);
            mark_value(st.traceback, gray);
            mark_value(st.message, gray);
            mark_value(st.exceptions, gray);
        }
        break;
    }
    case ObjType::Member:
        mark_object(static_cast<Member*>(obj)->owner, gray);
        mark_object(static_cast<Member*>(obj)->name, gray);
        break;
    case ObjType::Traceback: {
        Traceback* tb = static_cast<Traceback*>(obj);
        mark_value(tb->next, gray);
        mark_object(tb->proto, gray);
        mark_object(tb->globals, gray);
        mark_value(tb->frame, gray);
        break;
    }
    case ObjType::Generator: {
        Generator* gen = static_cast<Generator*>(obj);
        if (gen->frame) {
            mark_frame(gen->frame.get(), gray);
        }
        mark_value(gen->retval, gray);
        mark_value(gen->yieldfrom, gray);
        mark_value(gen->name, gray);
        mark_value(gen->qualname, gray);
        break;
    }
    case ObjType::Iterator: {
        Iterator* it = static_cast<Iterator*>(obj);
        mark_value(it->source, gray);
        mark_value(it->fn, gray);
        for (TValue const& v: it->subs) {
            mark_value(v, gray);
        }
        break;
    }
    case ObjType::Slice: {
        Slice* s = static_cast<Slice*>(obj);
        mark_value(s->start, gray);
        mark_value(s->stop, gray);
        mark_value(s->step, gray);
        break;
    }
    case ObjType::Module: mark_object(static_cast<Module*>(obj)->globals, gray); break;
    case ObjType::Property: {
        Property* prop = static_cast<Property*>(obj);
        mark_value(prop->fget, gray);
        mark_value(prop->fset, gray);
        mark_value(prop->fdel, gray);
        mark_value(prop->doc, gray);
        break;
    }
    case ObjType::StaticMethod: mark_value(static_cast<StaticMethod*>(obj)->fn, gray); break;
    case ObjType::ClassMethod: mark_value(static_cast<ClassMethod*>(obj)->fn, gray); break;
    case ObjType::Super: {
        Super* sup = static_cast<Super*>(obj);
        mark_object(sup->start, gray);
        mark_value(sup->self, gray);
        break;
    }
    // the referent is not traced (see collect)
    case ObjType::WeakRef: mark_value(static_cast<WeakRef*>(obj)->callback, gray); break;
    }
}

void VM::mark_reachable() {
    std::vector<GCObject*> gray;

    // Roots
    mark_object(builtins, gray);
    mark_object(modules, gray);
    for (Proto* proto: protos) {
        mark_object(proto, gray);
    }
    for (TValue const& v: pins) {
        mark_value(v, gray);
    }
    for (std::vector<TValue> const* values: pinned_vectors) {
        for (TValue const& v: *values) {
            mark_value(v, gray);
        }
    }
    for (Frame* frame: frames) {
        mark_frame(frame, gray);
    }
    mark_value(last_exception, gray);
    mark_value(traceback, gray);

#define X(name) mark_object(names.name, gray);
    RVM_NAMES(X)
#undef X

#define X(name) mark_object(b.name, gray);
    RVM_BUILTIN_TYPES(X)
    RVM_BUILTIN_EXCEPTIONS(X)
#undef X

    for (GCObject* obj: permanent) {
        mark_object(obj, gray);
    }
    for (TValue const& v: finalize_queue) {
        mark_value(v, gray);
    }
    for (TValue const& v: weak_callbacks) {
        mark_value(v, gray);
    }

    // Propagate
    while (!gray.empty()) {
        GCObject* obj = gray.back();
        gray.pop_back();
        traverse(obj, gray);
    }
}

void VM::release_unreachable_views(GCObject* exporter) {
    mark_reachable();
    for (GCObject* obj = gc_objects; obj != nullptr; obj = obj->gcnext) {
        if (!obj->marked && obj->kind == ObjType::MemoryView) {
            MemoryView* mv = static_cast<MemoryView*>(obj);
            if (mv->obj.is_obj() && mv->obj.o == exporter && !mv->view.released()) {
                mv->view.release();
            }
        }
    }
    for (GCObject* obj = gc_objects; obj != nullptr; obj = obj->gcnext) {
        obj->marked = false;
    }
}

void VM::collect() {
    mark_reachable();

    // Finalizers: the unreachable objects whose finalizer did not run are queued (run at the
    // next safe point) and survive this collection with everything they reference. The objects
    // no other one of them references first (python's reference counting finalizes an object
    // before the objects it owns), then by age (the cycles: like python's collector)
    // the unreachable objects the sweep must look at first (generators, memory views, classes),
    // found by the same walk of the objects
    std::vector<GCObject*> unreachable_special;
    {
        std::vector<GCObject*> found;
        for (GCObject* obj = gc_objects; obj != nullptr; obj = obj->gcnext) {
            if (obj->marked) {
                continue;
            }
            if (!obj->finalized && needs_finalizer(obj)) {
                found.push_back(obj);
            }
            ObjType kind = obj->kind;
            if (kind == ObjType::Generator || kind == ObjType::MemoryView || kind == ObjType::Class) {
                unreachable_special.push_back(obj);
            }
        }
        if (!found.empty()) {
            std::reverse(found.begin(), found.end());
            std::vector<GCObject*> gray;
            for (GCObject* obj: found) {
                traverse(obj, gray);
            }
            while (!gray.empty()) {
                GCObject* obj = gray.back();
                gray.pop_back();
                traverse(obj, gray);
            }
            for (int owned = 0; owned < 2; owned++) {
                for (GCObject* obj: found) {
                    if (obj->finalized || obj->marked != (owned == 1)) {
                        continue;
                    }
                    obj->finalized = true;
                    finalize_queue.push_back(TValue::object(obj));
                }
            }
            for (GCObject* obj: found) {
                obj->marked = true;
            }
        }
    }

    // Weak references: the references to the objects freed now are cleared, the callbacks of
    // the references that stay alive are queued; the references freed now are forgotten
    for (auto it = weakrefs.begin(); it != weakrefs.end();) {
        std::vector<WeakRef*>& refs = it->second;
        if (!it->first->marked) {
            for (WeakRef* ref: refs) {
                ref->referent = nullptr;
                if (ref->marked && !ref->callback.is_none()) {
                    weak_callbacks.push_back(ref->callback);
                    weak_callbacks.push_back(TValue::object(ref));
                }
                ref->callback = TValue::none();
            }
            it = weakrefs.erase(it);
            continue;
        }
        refs.erase(std::remove_if(refs.begin(), refs.end(), [](WeakRef* ref) { return !ref->marked; }),
                   refs.end());
        if (refs.empty()) {
            it = weakrefs.erase(it);
        } else {
            ++it;
        }
    }

    // (the finalizers made some of them reachable again)
    for (GCObject* obj: unreachable_special) {
        if (obj->marked) {
            continue;
        }
        switch (obj->kind) {
        case ObjType::Generator: {
            // close the upvalues still referenced by live closures
            Generator* gen = static_cast<Generator*>(obj);
            if (!gen->frame) {
                break;
            }
            for (UpVal* uv = gen->frame->open_upvals; uv != nullptr; uv = uv->next_open) {
                if (uv->marked) {
                    uv->closed = *uv->v;
                    uv->v      = &uv->closed;
                }
            }
            gen->frame->open_upvals = nullptr;
            break;
        }
        case ObjType::MemoryView: {
            // a view of an unreachable object: the exporter is freed with it (in any order),
            // forget it; the views of a live object release their export when they are deleted
            MemoryView* mv = static_cast<MemoryView*>(obj);
            if (mv->obj.is_obj() && !mv->obj.o->marked) {
                mv->view.detach();
            }
            break;
        }
        case ObjType::Class: {
            // the live bases forget their freed subclass (__subclasses__)
            Class* cls = static_cast<Class*>(obj);
            for (Class* base: cls->bases) {
                if (base->marked) {
                    auto& subs = base->subclasses;
                    subs.erase(std::remove(subs.begin(), subs.end(), cls), subs.end());
                }
            }
            break;
        }
        default: break;
        }
    }

    // Sweep (the string table is weak: the freed strings leave it)
    std::size_t alive  = 0;
    GCObject**  cursor = &gc_objects;
    while (*cursor != nullptr) {
        GCObject* obj = *cursor;
        if (obj->marked) {
            obj->marked = false;
            cursor      = &obj->gcnext;
            alive += 1;
        } else {
            *cursor = obj->gcnext;
            if (obj->kind == ObjType::String && obj->subclass == nullptr) {
                strings.erase(static_cast<String*>(obj));
            }
            delete obj;
            stats.freed += 1;
        }
    }

    gc_count     = alive;
    gc_alive     = alive;
    gc_threshold = gc_stress > 0 ? alive + gc_stress : std::max<std::size_t>(1 << 16, alive * 2);
    gc_requested = false;
    stats.collections += 1;

    // the heap of a sandboxed VM is measured again after the sweep (VM::memory_cap): the bytes
    // the collector freed are charged, so a program that frees its objects is measured again
    heap_freed     = stats.freed > 0 ? heap_freed + stats.freed * 64 : heap_freed;
    if (heap_freed >= memory_step) {
        check_memory();
    }
}

// =============================================================================
// Disassembler
// =============================================================================

void VM::disassemble(Proto* proto, std::ostream& os, int depth) {
    std::string indent(std::size_t(depth) * 4, ' ');

    os << indent << "function <" << proto->name << "> params=" << proto->nargs << " kwonly=" << proto->nkwonly
       << (proto->has_vararg ? " *args" : "") << (proto->has_kwarg ? " **kwargs" : "")
       << " registers=" << proto->maxstack << " upvalues=" << proto->upvals.size()
       << (proto->is_generator ? " generator" : "") << (proto->is_class_body ? " class" : "") << "\n";

    for (std::size_t r = 0; r < proto->regnames.size(); r++) {
        if (!proto->regnames[r].empty()) {
            os << indent << "  r" << r << " = " << proto->regnames[r] << "\n";
        }
    }
    for (std::size_t u = 0; u < proto->upvals.size(); u++) {
        UpvalDesc const& desc = proto->upvals[u];
        os << indent << "  u" << u << " = " << desc.name << (desc.instack ? " (register " : " (upvalue ")
           << int(desc.index) << ")\n";
    }

    for (std::size_t pc = 0; pc < proto->code.size(); pc++) {
        Instruction i  = proto->code[pc];
        OpCode      op = get_op(i);

        char buf[128];
        switch (opcode_mode(op)) {
        case OpMode::ABC: snprintf(buf, sizeof(buf), "%-12s %3d %3d %3d", opcode_name(op), get_A(i), get_B(i), get_C(i)); break;
        case OpMode::ABx: snprintf(buf, sizeof(buf), "%-12s %3d %7d", opcode_name(op), get_A(i), get_Bx(i)); break;
        case OpMode::AsBx: snprintf(buf, sizeof(buf), "%-12s %3d %7d", opcode_name(op), get_A(i), get_sBx(i)); break;
        case OpMode::Ax: snprintf(buf, sizeof(buf), "%-12s %11d", opcode_name(op), get_Ax(i)); break;
        }

        int line = pc < proto->lines.size() ? proto->lines[pc] : -1;
        os << indent << "  " << std::to_string(pc);
        os << std::string(pc < 10 ? 4 : pc < 100 ? 3 : 2, ' ') << "[" << (line > 0 ? std::to_string(line) : "-")
           << "]\t" << buf;

        // comments
        switch (op) {
        case OpCode::LOADK:
        case OpCode::GETGLOBAL:
        case OpCode::SETGLOBAL:
        case OpCode::DELGLOBAL:
        case OpCode::GETNAME:
        case OpCode::SETNAME:
        case OpCode::DELNAME:
        case OpCode::IMPORT: os << "\t; " << repr(proto->k[std::size_t(get_Bx(i))]); break;
        case OpCode::IMPORTFROM: os << "\t; " << repr(proto->k[std::size_t(get_C(i))]); break;
        case OpCode::GETATTR:
        case OpCode::SELF:
        case OpCode::CLASSDICTGET: os << "\t; " << proto->k[std::size_t(get_C(i))].as<String>()->data; break;
        case OpCode::SETATTR: os << "\t; " << proto->k[std::size_t(get_B(i))].as<String>()->data; break;
        case OpCode::JMP:
        case OpCode::SETUPEXCEPT: os << "\t; to " << (int(pc) + 1 + get_sBx(i)); break;
        case OpCode::CLOSURE: os << "\t; " << proto->protos[std::size_t(get_Bx(i))]->name; break;
        case OpCode::EXTRAARG: os << "\t; " << repr(proto->k[std::size_t(get_Ax(i))]); break;
        case OpCode::AUG: os << "\t; " << opcode_name(OpCode(get_C(i))); break;
        default: break;
        }
        os << "\n";
    }

    for (Proto* child: proto->protos) {
        os << "\n";
        disassemble(child, os, depth + 1);
    }
}

}  // namespace rvm
}  // namespace lython
