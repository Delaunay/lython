Compile time evaluation
=======================

The register VM also runs at compile time. The first use is the constant folding: the pure
expressions whose leaves are constants are evaluated when the module is compiled and replaced by
their value. Macros, code generation and Zig-like ``comptime`` code will build on the same
pieces (see `Next steps`_).

Sources: ``src/comptime/`` (``constant.h``, ``purity.h``, ``fold.h``), tests in
``tests/comptime_test.cpp``.


Where it runs
-------------

.. code-block:: text

   parse -> SEMA -> FOLD -> LOWERING (ANF) -> rvm compiler -> VM

``rvm::analyse_code`` (the front of ``compile_code``) parses, runs sema, adapts the tree to the
mode (eval / single) and folds; every module the VM compiles is folded (imports, ``exec``,
``compile``). ``lython rvm --no-fold`` turns it off (``VM::fold_constants``),
``lython rvm --folded`` prints the folded tree, ``--stats`` the folding counts and time.

The folding works on the tree sema checked, before the lowering:

* sema owns the compile time errors, the folding only sees valid programs;
* a subtree of the source tree is an expression as written: its value replaces it, its
  location is the location of the constant. After the lowering an expression is spread over
  temporaries and folding it would need a constant propagation;
* the folded tree is still python: it can be printed, parsed and checked again
  (SEMA -> FOLD -> SEMA), and it is what macros (quote / unquote) will work on;
* the values are computed by the real pipeline (lowering, compiler, VM) on the expression
  itself: the folded value is the value the program would compute, by construction.


Value <-> AST
-------------

``comptime::to_ast`` turns a VM value into an expression that makes it again when the program
runs, ``comptime::to_value`` does the opposite:

=========================================  ===================================================
value                                      tree
=========================================  ===================================================
None, bool, int, float, str, bytes, ...    ``Constant`` (int32 / int64 / BigInt, float64, ...)
complex                                    ``Constant`` of ``Imaginary`` (it has a real part)
tuple                                      ``TupleExpr`` of constants
frozenset                                  ``frozenset((...))``, when ``frozenset`` is the builtin
=========================================  ===================================================

Only the immutable builtin values convert: a list, a dict, a function, an instance of a user
subclass of int / str has no constant form (a mutable value made at compile time would be shared
by every evaluation). The constants put in the tree are limited like the ones of CPython's
optimizer: 4096 bytes for str / bytes, 4096 bits for int, 256 items for the tuples.

Identity: a folded expression is a new value each time it is evaluated, like the expression
was (python guarantees nothing about ``(1 + 1) is 2``). A *variable* is only replaced by its
value when the value has no identity of its own in the register VM (None, bool, int of 64 bits,
float, str: strings are interned, Ellipsis): ``X is X`` stays true for a tuple or a big int.


Purity
------

An expression is evaluated at compile time when all of its leaves are constants and all of its
operations are pure (``Folder::evaluable``):

* the operators: their operands are values of builtin types, no user ``__dunder__`` runs;
* tuple, list, set, dict displays, subscripts, slices, f-strings, conditional expressions;
* the calls of the pure builtins (``is_pure_builtin``: ``len``, ``abs``, ``min``, ``max``,
  ``int``, ``str``, ``tuple``, ``sorted``, ``sum``, ``isinstance``, ``range``, ...), never
  ``print``, ``input``, ``open``, ``id``, ``hash``, ``globals``, ``exec``, ...;
* the attributes and methods of the builtin values (``"a".upper()``, ``(1j).imag``), never a
  ``_`` name (``__class__``, ``__subclasses__``);
* a module level ``X: Final = <constant>`` (``typing.Final``), in the code after it;
* the calls of the pure user functions with constant arguments.

The names are resolved by ``ModuleNames``: a name bound anywhere in the module (any scope, any
kind of binding) is not the builtin; a Final or a function must be bound exactly once and its
attributes never set. A module using ``globals``, ``vars``, ``locals``, ``exec``, ``eval``,
``__builtins__``, ``__import__``, ``import builtins`` or ``from m import *`` resolves no name at
compile time.

A user function is pure (``FunctionPurity``) when it is a module level ``def`` without decorator,
not async, not a generator, with constant defaults, whose body only assigns its locals (and the
items of the values they hold), uses ``if``, ``while``, ``for``, ``break``, ``continue``,
``return``, ``assert``, ``raise`` and pure expressions, and reads only its locals, the pure
builtins, the Final constants and the pure functions defined before it (itself included). No
``try`` / ``with``: an exception of the limits must not be caught by the evaluated code. The
values it sees are all builtin values made by the evaluation or constants: it can not reach
anything outside of it.

What the program can change behind the compiler's back is not seen (python allows it, the
folding assumes it does not happen): the builtins patched by another module
(``builtins.len = ...``), a Final or a pure function rebound from another module
(``m.X = 4``, ``m.f.__code__ = ...``), a recursion that would only overflow because of the
depth of the stack of the caller.


Errors and effects
------------------

The semantics of the program do not change, the folding is not observable:

* an evaluation that raises (``1 / 0``, ``int("z")``, a ``RecursionError``) is not folded: the
  expression stays and raises when the program runs, at its place, with its traceback;
* the compile time VM raises its warnings (``VM::warnings_raise``) and the folding checks that
  nothing was printed: ``bool(NotImplemented)`` warns when the program runs;
* only pure expressions are evaluated: the evaluation order of the side effects is the one of
  the program;
* ``a if C else b``, ``a and b``, ``a or b`` with a constant ``C`` / ``a`` drop the branch that
  is never evaluated, unless it binds a name (``:=``) or makes the function a generator.


Limits and determinism
----------------------

Each module gets the VM of its host (``VM::comptime_vm``, made when first needed) with a fresh
module namespace holding its Final constants and pure functions. The VM has no capability
(``Capabilities::comptime()``: no file, clock, randomness, environment, threads, network,
output), so an evaluation only depends on the program text. The limits:

=====================  ============  ======================================================
limit                  default       checked by
=====================  ============  ======================================================
steps per evaluation   100000        each safe point (call, backward jump) uses a step:
steps per module       2000000       ``VM::step_limited`` / ``step_budget``, deterministic
object size            1 MiB         ``VM::max_object_size``: repetition, ``**``, ``<<``,
                                     padding, format widths, ``range``, ``bytes(n)``,
                                     strings and ints made (a MemoryError)
python call depth      200           ``VM::max_depth``
constants in the tree  see above     ``ConstantLimits``
=====================  ============  ======================================================

An evaluation over a limit fails like one that raises: the expression is left to the program.
The steps are counted, not timed, so the same program always folds the same way. The natives
are not interrupted, their work is bounded by the size of their inputs.


Testing
-------

* ``comptime_test``: the conversions, the bindings, the purity of functions, the limits of the
  VM, the folded output of small programs;
* ``rvm.<program>``: every ``tests/rvm`` program is folded and must print what CPython prints;
  ``rvm_no_fold.<program>`` runs it without the folding;
* ``sema.<program>``: the folded program printed and parsed again has no sema error
  (SEMA -> FOLD -> SEMA), the lowered folded program neither (SEMA -> FOLD -> LOWERING -> SEMA).


Next steps
----------

* **quote / unquote**: the AST as values of the VM (a node type, its fields as attributes),
  ``to_ast`` / ``to_value`` generalised from constants to any node. A macro is a pure function
  from trees to a tree;
* **macros**: a pass between sema and the folding expands the calls of the functions marked as
  macros (``@macro``), runs sema again on the expansion;
* **code generation**: ``comptime`` blocks / functions run in the compile time VM with the
  declarations of the module as values (classes, functions), their result spliced in the tree;
* **more folding**: the locals assigned once, the non-Final module constants when the module
  cannot be patched, the pure functions of the imported modules, dead branches of ``if``
  statements (keeping the names they bind local), ``in`` over a constant set as a frozenset.
