#pragma once

#include <cstdint>

namespace lython {
namespace rvm {

//
// Instruction encoding (64 bits, lua style with wider operands: a function can use
// thousands of registers)
//
//   iABC   [ unused:8 | C:16 | B:16 | A:16 | OP:8 ]
//   iABx   [ unused:8 |    Bx:32    | A:16 | OP:8 ]
//   iAsBx  [ unused:8 |   sBx:32    | A:16 | OP:8 ]      sBx = Bx - MAXARG_sBx
//   iAx    [ unused:24 |      Ax:32       | OP:8 ]
//
// R[x]  register x of the current frame
// K[x]  constant x of the current prototype
// U[x]  upvalue x of the current closure
// G[k]  global named k (module globals then builtins)
//
// Registers are allocated by the compiler:
//
//   [params..., named locals..., temporaries..., scratch...]
//
// clang-format off
#define RVM_OPCODES(X)                                                                         \
    X(MOVE,        ABC)   /* R[A] = R[B]                                                    */ \
    X(LOADK,       ABx)   /* R[A] = K[Bx]                                                   */ \
    X(LOADBOOL,    ABC)   /* R[A] = bool(B); if C: pc++                                     */ \
    X(LOADNONE,    ABC)   /* R[A .. A+B] = None                                             */ \
    X(LOADUNDEF,   ABC)   /* R[A] = <unbound>  (del local)                                  */ \
    X(CHECKBOUND,  ABC)   /* if R[A] is <unbound>: raise UnboundLocalError                  */ \
    X(CLOSE,       ABC)   /* close the open upvalue of R[A] (the next one is a new cell)    */ \
    X(GETUPVAL,    ABC)   /* R[A] = U[B]                                                    */ \
    X(SETUPVAL,    ABC)   /* U[B] = R[A]                                                    */ \
    X(GETGLOBAL,   ABx)   /* R[A] = G[K[Bx]]                                                */ \
    X(SETGLOBAL,   ABx)   /* G[K[Bx]] = R[A]                                                */ \
    X(DELGLOBAL,   ABx)   /* del G[K[Bx]]                                                   */ \
    X(GETNAME,     ABx)   /* R[A] = NS[K[Bx]] or G[K[Bx]]   (class body)                    */ \
    X(SETNAME,     ABx)   /* NS[K[Bx]] = R[A]                                               */ \
    X(DELNAME,     ABx)   /* del NS[K[Bx]]                                                  */ \
    X(GETATTR,     ABC)   /* R[A] = R[B].K[C]                                               */ \
    X(GETATTRR,    ABC)   /* R[A] = getattr(R[B], R[C])                                     */ \
    X(SETATTR,     ABC)   /* R[A].K[B] = R[C]                                               */ \
    X(SETATTRR,    ABC)   /* setattr(R[A], R[B], R[C])                                      */ \
    X(DELATTR,     ABC)   /* delattr(R[A], R[B])                                            */ \
    X(GETITEM,     ABC)   /* R[A] = R[B][R[C]]                                              */ \
    X(SETITEM,     ABC)   /* R[A][R[B]] = R[C]                                              */ \
    X(DELITEM,     ABC)   /* del R[A][R[B]]                                                 */ \
    X(ADD,         ABC)   /* R[A] = R[B] + R[C]                                             */ \
    X(SUB,         ABC)                                                                        \
    X(MUL,         ABC)                                                                        \
    X(DIV,         ABC)                                                                        \
    X(IDIV,        ABC)                                                                        \
    X(MOD,         ABC)                                                                        \
    X(POW,         ABC)                                                                        \
    X(MATMUL,      ABC)                                                                        \
    X(SHL,         ABC)                                                                        \
    X(SHR,         ABC)                                                                        \
    X(BAND,        ABC)                                                                        \
    X(BOR,         ABC)                                                                        \
    X(BXOR,        ABC)                                                                        \
    X(AUG,         ABC)   /* R[A] = R[A] <op C>= R[B]   (in place)                           */ \
    X(UNM,         ABC)   /* R[A] = -R[B]                                                   */ \
    X(UPLUS,       ABC)   /* R[A] = +R[B]                                                   */ \
    X(NOT,         ABC)   /* R[A] = not R[B]                                                */ \
    X(INVERT,      ABC)   /* R[A] = ~R[B]                                                   */ \
    X(EQ,          ABC)   /* R[A] = R[B] == R[C]                                            */ \
    X(NE,          ABC)                                                                        \
    X(LT,          ABC)                                                                        \
    X(LE,          ABC)                                                                        \
    X(GT,          ABC)                                                                        \
    X(GE,          ABC)                                                                        \
    X(IS,          ABC)                                                                        \
    X(ISNOT,       ABC)                                                                        \
    X(IN,          ABC)   /* R[A] = R[B] in R[C]                                            */ \
    X(NOTIN,       ABC)                                                                        \
    X(JMP,         AsBx)  /* pc += sBx                                                      */ \
    X(TEST,        ABC)   /* if truthy(R[A]) != C: pc++   (skips the following JMP)         */ \
    X(CALL,        ABC)   /* R[A] = R[A](R[A+1] .. R[A+B])                                  */ \
    X(CALLKW,      ABC)   /* R[A] = R[A](R[A+1] .. R[A+B], kw=R[A+B+1] .. R[A+B+C])         */ \
                          /*   followed by EXTRAARG Ax: K[Ax] tuple of keyword names        */ \
    X(CALLEX,      ABC)   /* R[A] = R[A](*R[A+1], **R[A+2] if B)                            */ \
    X(SELF,        ABC)   /* method call: R[A] = R[B].K[C]; R[A+1] = undef, or when it is a */ \
                          /*   method of the class of R[B]: R[A] = the function, R[A+1] = R[B] */ \
    X(CALLSELF,    ABC)   /* after SELF A: R[A] = R[A](R[A+1] if bound, R[A+2] .. R[A+B+1], */ \
                          /*   kw=R[A+B+2] .. R[A+B+C+1]), C > 0: followed by EXTRAARG (CALLKW) */ \
    X(RETURN,      ABC)   /* return R[A] if B else None                                     */ \
    X(CLOSURE,     ABx)   /* R[A] = closure(PROTO[Bx])                                      */ \
    X(DEFAULTS,    ABC)   /* R[A].defaults = R[B] (tuple); if C: R[A].kwdefaults = R[B+1]   */ \
    X(ANNOTATIONS, ABC)   /* R[A].__annotations__ = R[B] (dict)                             */ \
    X(NEWLIST,     ABC)   /* R[A] = [R[B] .. R[B+C-1]]                                      */ \
    X(NEWTUPLE,    ABC)   /* R[A] = (R[B] .. R[B+C-1])                                      */ \
    X(NEWSET,      ABC)   /* R[A] = {R[B] .. R[B+C-1]}, C & newset_constant: a constant display */ \
    X(NEWDICT,     ABC)   /* R[A] = {R[B]: R[B+1], ...} C pairs                             */ \
    X(LISTAPPEND,  ABC)   /* R[A].append(R[B])                                              */ \
    X(LISTEXTEND,  ABC)   /* R[A].extend(R[B])                                              */ \
    X(LISTCONVERT, ABC)   /* R[A] = tuple(R[B]) if C == 0 else set(R[B])                    */ \
    X(DICTUPDATE,  ABC)   /* R[A].update(R[B])  C: keywords, a duplicate is a TypeError     */ \
                          /*   (C = 1: class keywords, C = 2: call, function in R[A-2])     */ \
    X(GETITER,     ABC)   /* R[A] = iter(R[B])                                              */ \
    X(FORITER,     ABC)   /* R[B] = next(R[A]); pc++  |  exhausted: fallthrough (JMP exit)  */ \
    X(SETUPEXCEPT, AsBx)  /* push handler: on raise R[A] = exception; pc += sBx             */ \
    X(POPEXCEPT,   ABC)   /* pop handler                                                    */ \
    X(RAISE,       ABC)   /* raise R[A] (from R[C] if B)                                    */ \
    X(RERAISE,     ABC)   /* raise R[A] without touching its traceback (B=1: the handled one) */ \
    X(PUSHEXCINFO, ABC)   /* handling[B:] = [R[A]]  (R[A] is the exception being handled)    */ \
    X(POPEXCINFO,  ABC)   /* handling[B:] = []                                              */ \
    X(EXCMATCH,    ABC)   /* R[A] = isinstance(R[B], R[C])  (class or tuple of classes)     */ \
    X(EGMATCH,     ABC)   /* except* R[C]: R[A] = part of R[B] matching, R[B] = the rest    */ \
    X(EGRERAISE,   ABC)   /* R[A] = exception leaving except* (orig R[B], raised R[C],      */ \
                          /*   re-raised R[C+1], unmatched R[C+2]), None if none            */ \
    X(YIELD,       ABC)   /* yield R[B]; R[A] = sent value (C: a yield of an async generator) */ \
    X(GETAWAITABLE, ABC)  /* R[A] = the iterator `await R[B]` steps (coroutine, __await__())  */ \
    X(GETAITER,    ABC)   /* R[A] = R[B].__aiter__()  (async for)                           */ \
    X(GETANEXT,    ABC)   /* R[A] = the awaitable iterator of R[B].__anext__()              */ \
    X(SEND,        ABC)   /* step R[B] with R[C]: yielded R[A]; pc++  |  done: R[A] = result */ \
    X(ASYNCWITH,   ABC)   /* R[A] = type(R[B]).__aexit__, R[A+1] = __aenter__ (bound)       */ \
    X(ENDASYNCFOR, ABC)   /* R[A] is StopAsyncIteration: fallthrough, else raise it         */ \
    X(PREPCLASS,   ABC)   /* class R[A] name, R[A+1] bases, **R[A+2] keywords: R[A+3] = the  */ \
                          /*   metaclass, R[A+4] = the bases (__mro_entries__), R[B] = the  */ \
                          /*   namespace (__prepare__), the class body runs in it           */ \
    X(BUILDCLASS,  ABC)   /* R[A] = R[A+3](R[A] name, R[A+4] bases, R[C] ns, **R[A+2])      */ \
                          /*   (after PREPCLASS A)                                          */ \
    X(LOADLOCALS,  ABC)   /* R[A] = class body namespace                                    */ \
    X(CLASSDICTGET, ABC)  /* if K[C] in U[B] (a class namespace, or the class built from it:  */ \
                          /*   its own attributes): R[A] = U[B][K[C]]; pc++                 */ \
                          /*   (annotation scopes, the next instruction loads the name)     */ \
    X(CLASSCELL,   ABC)   /* NS["__classcell__"] = cell of R[A]  (BUILDCLASS fills it)       */ \
                          /*   C = 1: NS["__classdictcell__"] (type.__new__ sets the class)  */ \
    X(SUPER,       ABC)   /* R[A] = super(U[C-1] (__class__ cell), R[B])  (C = 0: no cell)   */ \
    X(CONVERT,     ABC)   /* R[A] = str(R[B]) | repr | ascii  (C = 's', 'r', 'a')           */ \
    X(FORMAT,      ABC)   /* R[A] = format(R[B], R[C])  (C = NO_REG: no spec)               */ \
    X(BUILDSTRING, ABC)   /* R[A] = R[B] + ... + R[B+C-1]                                   */ \
    X(IMPORT,      ABx)   /* R[A] = import K[Bx] = (name, fromlist, ImportMode)            */ \
    X(IMPORTFROM,  ABC)   /* R[A] = from R[B] import K[C]  (submodules are imported)         */ \
    X(IMPORTSTAR,  ABC)   /* from R[A] import *  (into the module globals)                  */ \
    X(EXTRAARG,    Ax)                                                                         \
    X(NOP,         ABC)
// clang-format on

enum class OpCode : uint8_t
{
#define X(name, _) name,
    RVM_OPCODES(X)
#undef X
        Count
};

// what IMPORT puts in its register (K[Bx] = (name, fromlist, mode), the leading dots of the name
// are the level of a relative import)
enum class ImportMode : int
{
    Top,   // import a.b: the value of __import__ (the top level package a)
    Leaf,  // import a.b as x: the module a.b
    From,  // from a.b import x: the module a.b, fromlist is the tuple of the names
};

enum class OpMode : uint8_t
{
    ABC,
    ABx,
    AsBx,
    Ax
};

const char* opcode_name(OpCode op);
OpMode      opcode_mode(OpCode op);

using Instruction = uint64_t;

constexpr int MAXARG_A   = 0xFFFF;
constexpr int MAXARG_B   = 0xFFFF;
constexpr int MAXARG_C   = 0xFFFF;
// NEWSET: the items are the constants of a display (python merges the frozenset it folds)
constexpr int newset_constant = 0x8000;
constexpr int MAXARG_Bx  = 0x7FFFFFFF;
constexpr int MAXARG_sBx = MAXARG_Bx >> 1;
constexpr int MAXARG_Ax  = 0x7FFFFFFF;

// registers above this are reserved (0xFFFF is used as "no register")
constexpr int MAX_REGISTERS = 0xFFF0;
constexpr int NO_REG        = 0xFFFF;

inline OpCode get_op(Instruction i) { return OpCode(i & 0xFF); }
inline int    get_A(Instruction i) { return int((i >> 8) & 0xFFFF); }
inline int    get_B(Instruction i) { return int((i >> 24) & 0xFFFF); }
inline int    get_C(Instruction i) { return int((i >> 40) & 0xFFFF); }
inline int    get_Bx(Instruction i) { return int((i >> 24) & 0xFFFFFFFF); }
inline int    get_sBx(Instruction i) { return get_Bx(i) - MAXARG_sBx; }
inline int    get_Ax(Instruction i) { return int((i >> 8) & 0xFFFFFFFF); }

inline Instruction make_ABC(OpCode op, int a, int b, int c) {
    return uint64_t(op) | (uint64_t(a) << 8) | (uint64_t(b) << 24) | (uint64_t(c) << 40);
}
inline Instruction make_ABx(OpCode op, int a, int bx) {
    return uint64_t(op) | (uint64_t(a) << 8) | (uint64_t(uint32_t(bx)) << 24);
}
inline Instruction make_AsBx(OpCode op, int a, int sbx) { return make_ABx(op, a, sbx + MAXARG_sBx); }
inline Instruction make_Ax(OpCode op, int ax) { return uint64_t(op) | (uint64_t(uint32_t(ax)) << 8); }

// the inline cache of an attribute instruction (GETATTR, SETATTR, SELF: Proto::caches) or of a
// global (GETGLOBAL, SETGLOBAL: Proto::global_caches): the 8 unused bits of the instruction, 1 + its
// index (0: none, a function has at most max_caches of each)
constexpr int max_caches = 0xFF;
inline int         get_cache(Instruction i) { return int(i >> 56); }
inline Instruction set_cache(Instruction i, int cache) { return (i & 0x00FFFFFFFFFFFFFFull) | (uint64_t(cache) << 56); }

inline Instruction set_sBx(Instruction i, int sbx) {
    return (i & 0xFFFFFF) | (uint64_t(uint32_t(sbx + MAXARG_sBx)) << 24);
}

}  // namespace rvm
}  // namespace lython
