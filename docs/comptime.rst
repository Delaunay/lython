Compile time evaluation
=======================

The register VM also runs at compile time:

* the constant folding: the pure expressions whose leaves are constants are evaluated when the
  module is compiled and replaced by their value;
* the compile time factories: a module level binding made by calling a function (``Point =
  make_record("Point", ["x", "y"])``, a decorator) is computed when the module is compiled, the
  function or class it makes becomes ordinary code of the module (`Compile time factories`_);
* the code builders: the ``comptime`` module builds code out of node objects, ``splice(code)``
  puts it in the module (`Code builders`_).

There is no macro syntax: a macro is ordinary code that runs at compile time, a function
returning a class, a function returning a function, a function returning code.

Sources: ``src/comptime/`` (``constant.h``, ``purity.h``, ``fold.h``, ``reify.h``,
``builders.h``), tests in ``tests/comptime_test.cpp`` and ``tests/rvm/comptime_*.py``.


Where it runs
-------------

.. code-block:: text

   parse -> SEMA -> FOLD -> [SEMA] -> LOWERING (ANF) -> rvm compiler -> VM

``rvm::analyse_code`` (the front of ``compile_code``) parses, runs sema, adapts the tree to the
mode (eval / single) and folds; every module the VM compiles is folded (imports, ``exec``,
``compile``). ``lython rvm --no-fold`` turns it off (``VM::fold_constants``),
``lython rvm --folded`` prints the folded tree, ``--stats`` the folding counts and time.
``--no-fold`` keeps the splices: they are part of the meaning of the program, not an
optimization. When the pass made code (a factory, a splice) sema checks the module again: the
code made is checked like the code written, an error python reports when it compiles
(``return`` outside of a function...) stops the compilation, ``--strict`` judges a module
importing ``comptime`` once its code is made.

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
steps per evaluation   100000        each safe point (call, backward jump) uses a step, and so
steps per module       2000000       does every native: a call of a native uses a step, and the
                                     ones whose work is not bounded by the size of their inputs
                                     charge ``VM::tick_native`` where they do it (``str.count``,
                                     ``str.find``, ``str.replace``, ``str.split``, ``join``,
                                     ``translate``, ``format``, ``int()``, ``int.to_bytes`` /
                                     ``from_bytes``, the digits of a big int). The charge comes
                                     off the same ``step_budget`` the interpreter counts, so a
                                     run does at most ``steps`` of work, natives included
                                     (``VM::step_limited``)
object size            1 MiB         ``VM::max_object_size``: repetition, ``**``, ``<<``,
                                     padding, format widths, ``range``, ``bytes(n)``,
                                     strings and ints made (a MemoryError)
python call depth      200           ``VM::max_depth``
constants in the tree  see above     ``ConstantLimits``
=====================  ============  ======================================================

An evaluation over a limit fails like one that raises: the expression is left to the program.
The steps are counted, not timed, so the same program always folds the same way. A native is
opaque: the dispatch loop is not running while it runs, so the natives that can run long charge
``VM::tick_native`` themselves, one step per loop iteration (a find per occurrence of
``str.count``, a shift per byte of ``int.from_bytes``) or one step per 256 bytes scanned, and the
conversion of a big int to its digits is charged from the size of the value before it runs. The
charge is in proportion to the bytes moved, so ``steps`` buy ``steps`` of native work whatever
the size of the input (a 1 MiB ``int.from_bytes`` stops after a few thousand iterations with the
default 100000 steps, in about 0.2 s). A quadratic native on inputs below the size limit is
interrupted where its work is, not only at the next safe point. The charge is nothing for a VM
without a step budget, so a program runs as before.

Testing
-------

* ``comptime_test``: the conversions, the bindings, the purity of functions and of factories, the
  limits of the VM, the folded output of small programs, the factories and decorators run at
  compile time (and the ones left to the program), the splices and their errors, the sema of the
  generated code;
* ``tests/rvm/comptime_factories.py``, ``comptime_decorators.py``: factories and decorators whose
  output matches CPython; ``comptime_builders.py``: the code builders (lython only, expected
  output written by hand);
* ``rvm.<program>``: every ``tests/rvm`` program is folded and must print what CPython prints;
  ``rvm_no_fold.<program>`` runs it without the folding;
* ``sema.<program>``: the folded program printed and parsed again has no sema error
  (SEMA -> FOLD -> SEMA), the lowered folded program neither (SEMA -> FOLD -> LOWERING -> SEMA);
  a program importing ``comptime`` is checked after its splices are expanded.


Compile time factories
----------------------

A module level binding whose value is made by a call of a function of the module runs the call
at compile time; the value becomes the definitions that make it again when the module runs:

.. code-block:: python

   def make_adder(n):
       def add(x):
           return x + n
       return add

   def make_record(name, fields):
       def __init__(self, *args):
           for f, a in zip(fields, args):
               setattr(self, f, a)
       def __repr__(self):
           return name + "(" + ", ".join(f + "=" + repr(getattr(self, f)) for f in fields) + ")"
       return type(name, (), {"__init__": __init__, "__repr__": __repr__})

   add3 = make_adder(3)
   Point = make_record("Point", ["x", "y"])

is compiled as (``lython rvm --folded``):

.. code-block:: python

   def add3(x):
       return x + 3

   add3.__name__ = "add"
   add3.__qualname__ = "make_adder.<locals>.add"

   _ct_fields = ["x", "y"]

   class Point:
       def __init__(self, *args):
           for f, a in zip(_ct_fields, args):
               setattr(self, f, a)

       __init__.__qualname__ = "make_record.<locals>.__init__"

       def __repr__(self):
           return "Point(" + ", ".join(f + "=" + repr(getattr(self, f)) for f in _ct_fields) + ")"

       __repr__.__qualname__ = "make_record.<locals>.__repr__"

The program is the same: CPython runs ``make_record`` when the module runs, lython when it
compiles it, the output is the same. What the code made gets in return: it is plain code, sema
checks it, the folding sees through it (``add3(4)`` is folded to ``7``: ``add3`` is now a pure
function), the compiler compiles it like the rest.

The statements that run at compile time (``expand_definition`` in ``fold.cpp``):

* ``X = f(...)``, ``X: T = f(...)``, ``a, b = f(...)`` at module level, ``f`` a function of the
  module that can run at compile time (below), its arguments evaluable (constants, Final names,
  the functions of the module, ...). A constant value is folded as before; another value
  becomes definitions; ``a, b = ...`` unpacks a tuple or a list;
* a module level ``def`` / ``class`` with decorators, one of them calling a function of the
  module: the definition (without its decorators) and the decorators run in the compile time VM
  (``@memoize def fib``, ``@record class Vec``). The body of the class runs, the functions are
  only defined (unless a decorator calls them).

The functions that can run (``FunctionPurity`` and ``FactoryPurity`` in ``purity.h``): the pure
functions (see `Purity`_), and the *factories*: a module level ``def`` without decorators, not
async, not a generator, bound once, with constant defaults, whose own body follows the rules of
the pure functions plus: it defines nested functions, lambdas and classes, sets attributes and
items, uses ``try``, reads ``_`` attributes, calls ``setattr``, ``getattr``, ``hasattr``,
``delattr``, ``staticmethod``, ``classmethod``, ``property``, ``super``. The functions it makes
run when they are called (by the factory at compile time, else by the program): they may read
any name, but nowhere in a factory a ``global`` / ``nonlocal`` statement (a captured value must
not change after the call) nor a name whose value is not given by the program text: ``id``,
``hash``, ``globals``, ``vars``, ``locals``, ``exec``, ``eval``, ``compile``, ``__import__``,
``input``, ``open``, ``breakpoint``.

The compile time VM has no capability (no file, clock, randomness, output...): what runs is
sandboxed, the rules above only keep out what would make the result depend on more than the
program. The evaluation is not used (the statement runs when the program runs, as before) when:

* it raises, prints or warns, or runs into a limit of the VM (steps, object size, depth), even
  when the code catches the exception (``VM::limits_hit``);
* it changed a value the next evaluations share (the attributes of a function of the module, the
  namespace of the ``comptime`` module...): the namespace is compared before and after
  (``Snapshot``), the compile time module is then made again;
* the value has no source form (below), or its definitions are larger than
  ``FoldOptions::max_definition_nodes`` (20000 nodes): a large table is computed when the
  program runs.

Value -> source (``reify.h``):

=============================  ==============================================================
value                          code
=============================  ==============================================================
constant                       the constant (`Value <-> AST`_), inline
builtin (``len``, ``int``)     its name, when the module does not rebind it
pure function of the module    its name
function made at compile time  the ``def`` of its source (the def / lambda that made it, found
                               by its qualname and first line), the values of its free
                               variables substituted, its defaults and annotations the
                               expressions of their values (the annotations as written when
                               the value has no source form and the def is at module level)
class made at compile time     a ``class`` statement: bases, the entries of its namespace in
                               order (functions as nested defs, staticmethod / classmethod as
                               decorators, property as a call, other values assigned), its
                               annotations (``x: int`` merged with the entries), its doc
list, dict, set                a display of their items
staticmethod, classmethod,     a call of the builtin
property
``list[int]``                  ``origin[args]``
=============================  ==============================================================

Anything else (an instance of a user class, a module, a native function of a module, a
generator, a function made by another module, a class with a metaclass or type parameters, a
function binding the variable it captured) has no source form: the statement runs when the
program runs.

Hygiene and identity:

* the free variables of a function are substituted by the expressions of their values: the
  constants inline, the other values by the name of their definition. A function binding one of
  them (or one of the names substituted) is not converted;
* a value that is not a constant is defined once, at module level, under a hidden name
  (``_ct_<name>``, ``_ct_<name>_1``...: none of the names the module uses), before the statement
  it comes from: two references to the same object are the same name, a list captured by two
  functions is still one list, a function referring to itself or to a function defined later
  refers to it by its name;
* the code of a function is the code of its source, its location is the source: a traceback
  shows the lines of the factory, like python;
* what python shows that the definition does not make is assigned after it: ``__name__``,
  ``__qualname__`` (``make_adder.<locals>.add``), ``__doc__``, ``__module__``, the attributes
  of the function (``wrapper.cache = _ct_cache``);
* the hidden names are module globals: ``dir(module)`` shows them (they start with ``_``, ``from
  m import *`` does not import them). A module using ``globals()``, ``vars()``, ``exec``...
  (``ModuleNames::dynamic``) runs nothing at compile time.

What is not seen (as for the folding): a module patching the functions or the builtins another
module uses at compile time.


Code builders
-------------

The ``comptime`` module (``builders.h``, a native module) builds code: its node classes make
objects holding their fields, ``splice(code)`` puts the code in the module when it is compiled.
The code is made by ordinary functions of the module, run by the compile time VM:

.. code-block:: python

   import comptime as ct
   from comptime import splice, Name, Return, Attribute, FunctionDef, BinOp

   def getter(field):
       return FunctionDef("get_" + field, ["self"], [Return(Attribute(Name("self"), field))])

   def power(n):
       body = Name("x")
       for i in range(n - 1):
           body = BinOp(body, "*", Name("x"))
       return ct.Lambda(["x"], body)

   class P:
       def __init__(self, x):
           self.x = x
       splice(getter("x"))           # a statement: def get_x(self): return self.x

   cube = splice(power(3))           # an expression: lambda x: x * x * x

The nodes (``_fields`` lists their fields, ``x=`` a field with a default):

=================  =====================================================================
expressions        ``Name(id)``, ``Constant(value)``, ``Attribute(value, attr)``,
                   ``Subscript(value, slice)``, ``Call(func, args=[], keywords={})``,
                   ``BinOp(left, op, right)`` (``"+"``, ``"//"``, ``"**"``...),
                   ``UnaryOp(op, operand)`` (``"-"``, ``"+"``, ``"~"``, ``"not"``),
                   ``BoolOp(op, values)`` (``"and"``, ``"or"``), ``Compare(left, op, right)``
                   (``"=="``, ``"is not"``, ``"in"``...), ``IfExp(test, body, orelse)``,
                   ``Tuple(elts)``, ``List(elts)``, ``Set(elts)``, ``Dict(keys, values)``,
                   ``Lambda(args, body, defaults=[])``, ``Starred(value)``
statements         ``Expr(value)``, ``Assign(target, value)``, ``AugAssign(target, op,
                   value)``, ``AnnAssign(target, annotation, value=None)``,
                   ``Return(value=None)``, ``Pass()``, ``Break()``, ``Continue()``,
                   ``If(test, body, orelse=[])``, ``While(test, body, orelse=[])``,
                   ``For(target, iter, body, orelse=[])``, ``Raise(exc=None, cause=None)``,
                   ``Assert(test, msg=None)``, ``Delete(targets)``,
                   ``FunctionDef(name, args, body, decorators=[], defaults=[],
                   returns=None)``, ``ClassDef(name, bases=[], body=[], decorators=[])``
=================  =====================================================================

The parameters (``args``) are strings: ``"x"``, ``"/"`` (the ones before are positional only),
``"*"`` (the ones after are keyword only), ``"*args"``, ``"**kwargs"``; ``defaults`` are the
defaults of the last positional parameters. A value that is not a node in the place of an
expression is a constant (``BinOp(Name("x"), "+", 1)``); a str is a str constant, a name is
``Name("x")``; a value without constant form (a function, a list) is defined as for the
factories (`Compile time factories`_) and referred to by its hidden name: ``Constant(f)`` is
the way to use a value made at compile time in the code, captured by value.

Where the code goes:

* ``splice(code)`` as a statement (in the module, a class, a function, any body): replaced by
  the statements of ``code``, a statement node, an expression node (an expression statement) or
  a list of them (none: ``pass``);
* ``splice(code)`` anywhere else: replaced by the expression node ``code``;
* the code made is folded and its splices expanded (``FoldOptions::max_expansions``: 1000 per
  module).

The argument of ``splice`` must be computed at compile time: the names it reads are constants,
the functions of the module that can run (pure functions, factories), the names imported from
``comptime``. When it is not, or the evaluation fails, or the value is not code, the module does
not compile (a ``SyntaxError`` at the splice, with the reason); ``splice`` itself is never
called (``late = [ct.splice]; late[0](x)`` raises a ``RuntimeError``). The names of the
``comptime`` module are recognized by the imports at module level, bound once (``import
comptime``, ``import comptime as ct``, ``from comptime import splice``). Sema reads the same
imports to know that a class body holding a ``splice`` gets members it does not see
(``SemanticAnalyser::open_class``): a ``splice`` the program defines itself is not one.

Hygiene: the names of the code are the names of the place it goes (``Name("self")`` is the
``self`` of the method it is spliced in), like the code written there. ``gensym(prefix)`` makes
a name no code of the module uses (``_ct_<prefix>_g<n>``) for the variables the code adds; a
value is captured by value with ``Constant``. The code made is checked by sema (FOLD -> SEMA):
a ``return`` outside of a function is a compile error.

A program using ``comptime`` is lython only (CPython has no ``comptime`` module); the factories
are plain python.


Next steps
----------

* **reading code**: the builders of the code of a function of the module (``ct.source(f)``):
  a decorator rewriting the body of the function it decorates;
* **more values**: the values made by a factory used by the next ones (``Y = extend(X)``: the
  classes made at compile time are mutable, their attributes can not be folded), the instances
  of user classes (``copyreg``-like reconstruction), the native functions of the modules;
* **more folding**: the locals assigned once, the non-Final module constants when the module
  cannot be patched, the pure functions of the imported modules, dead branches of ``if``
  statements (keeping the names they bind local), ``in`` over a constant set as a frozenset.
