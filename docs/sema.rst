Semantic analysis
=================

Sema (``src/sema``) checks a module and deduces the types of its expressions. Every program goes
SEMA -> LOWERING -> VM: the tree evaluator, the code generators and the register VM
(``rvm::compile_code``: files, imports, ``exec`` / ``eval`` / ``compile``, the wasm API).

Pipeline
--------

In front of the register VM the errors python reports when it compiles stop the compilation (a
``SyntaxError``): ``return`` / ``yield`` outside a function, ``break`` / ``continue`` outside a
loop, ``global`` / ``nonlocal`` misuse, jumps out of ``except*``. The other diagnostics
(``NameError``, ``TypeError``, ``AttributeError``, ...) are runtime errors in python: the program
still runs and raises them where they happen (a ``try`` can expect them), ``lython lint`` shows
them. The imports are not followed (each module is analysed when it is compiled) and sema does not
rewrite the calls (the keyword arguments of the tree evaluator would change the evaluation order).
The lowering does not copy the types sema puts on the names.

Types
-----

The native types are ``i8 .. i64``, ``u8 .. u64``, ``f32``, ``f64``, ``bool``, ``str``, ``bytes``,
``complex`` and the containers ``list[T]``, ``dict[K, V]``, ``set[T]``, ``tuple[A, B, ...]``.
``tuple[T, ...]`` is a tuple of any length: its elements are all ``T`` (the number of them is not
known, unpacking and indexing do not check it); it is a different type from ``tuple[T]``, which
holds one element. ``Callable[..., R]`` is a callable whose arguments are not known: a call of it is
not checked, its result is ``R``.

``int`` and ``float`` follow python:

* ``int`` is python's integer (arbitrary precision). Every fixed width integer type converts to
  ``int`` and back (it is the generic integer type: ``len(xs)`` is an ``int`` and can be stored in
  an ``i32``), ``bool`` is an integer. Integer literals are typed ``i32``, or ``int`` when they do
  not fit in 64 bits (they used to be ``bigint``). ``int`` op ``i32`` is an ``int``.
* ``float`` is ``f64`` (python's float is a C double): ``x: float`` is the same type as
  ``x: f64``. An integer can be used where a float is expected; ``f64`` does not convert to
  ``f32`` implicitly.

The fixed width types keep their meaning: they are what the code generators use, ``int`` is what
python code uses.

Ownership of the nodes
----------------------

Every AST node is a ``GCObject`` owned by its parent: deleting a module frees its tree. The types
sema builds for a module belong to that module, so a module can be freed without leaving a type of
another module pointing into it:

* an object made while an analysis runs (``GCObject::shared_owner`` is the module being analysed)
  is parented to that module when it is made from a shared node (``GCObject::new_object``);
* the declarations of ``builtins.pyi`` and every module ``ImportLib`` publishes are shared (they
  are read by every analysis of the process, from any thread): ``share_recursively`` marks them
  and their tree when they are published (``builtin_stub.cpp``, ``ImportLib::importfile``,
  ``ImportLib::add_module``);
* the cache publishes a module but never takes a module it did not parse over: the AST of a
  module of ``add_module`` or ``newmodule`` stays owned by its caller (a native module: the
  ``ImportLib`` that made it, ``ImportLib::newmodule``). ``ImportLib::remove_module`` frees the
  analyser of the module and the AST of the modules it parsed itself (``owns_mod``), and
  ``~ImportLib`` frees only those too;
* a module the cache parses is analysed under a guard: when its analysis does not finish
  (``RecursionDepthError``) it is not published, it is dropped with its analyser instead - a
  module a reader holds is a module whose types can dangle;
* sema never writes into a shared class: an attribute of a shared class is not changed
  (``attribute_assign``) and its constructor type is not cached on it (``ClassDef::ctor_t``). The
  class is read by several modules, a cache entry would be a type of one of them pointing into the
  AST of another one;
* a type sema takes from the AST of a module it does not own is *copied* of the analysis that
  reads it (``SemanticAnalyser::own_type``): the names an import binds (``from m import x``,
  ``from m import *``, ``SemanticAnalyser::read_type``), the type of a name of the program
  (``SemanticAnalyser::name``) and the type sema returns from a call, an attribute or a property
  (``SemanticAnalyser::read_result``). The copy is structural - the nodes of the type are made
  again under the module of the analysis and their references are copied too - so ``equal()``
  still holds between a type of the analysis and the type of the module read, and no type of the
  analysis points into the AST of another module. A copy is parented to the module of the analysis
  whatever kind of node it copies (a node sema does not know as a type is not copied, the
  reference to it is kept).

``SemanticAnalyser::audit_ownership`` walks the references of an analysis (the tree of the module,
the types and the values of its bindings, the maps of the analyser) and reports every object whose
tree is neither the module being audited nor a tree that lives as long as the process: the
declarations of ``builtins.pyi`` (``builtin_stub().module``) and the static builtin types and
constants of ``src/sema/builtin.cpp``. Being shared does not exempt a module: the modules the cache
parsed, published (``add_module``) or made (``newmodule``) are shared but can be freed while a
reader holds its types, so a type that points into one of them is reported. Only the value of a
name an import bound (``BindingEntry::imported``: the ``Module`` of ``import m``, the ``ClassDef``,
``FunctionDef`` or ``AnnAssign`` of ``from m import x``) is skipped: it is a reference to that
module, not a type. The value of any other binding is walked, and a ``ClassType`` of the analysis
whose ``def`` is a class of another module is reported (it dangles once that module is freed). The
walk follows every other reference a node holds: the annotations of a subscript (``list[int]``,
``dict[str, int]``, ``Iterable[T]``) and their parameter, the arguments and the defaults of an
arrow, the attributes of a class. The ownership is checked by ``SEMA_Ownership``,
``SEMA_Ownership_Star_Import``, ``SEMA_Ownership_Deleted_Module``, ``SEMA_Ownership_Cache_Module``
and ``SEMA_Ownership_Published_Module`` (``tests/sema_test.cpp``) and by
``NativeModule_Ownership`` (``tests/vm_test.cpp``). The last four free the module the program read
- the cache frees the AST of the one it parsed (``remove_module``), the test frees the one it
published, the native module is freed with the ``ImportLib`` that made it - and then ``str()`` the
types of the program's bindings and check they belong to the program, before the program and its
analyser are freed. ``SEMA_Ownership_Audit_Reports`` checks the audit itself: it plants foreign
nodes into an analysis (a ``Name`` or an ``Arrow`` of the module read as a binding type, as the
``returns`` of an arrow of the analysis, as the value of an assignment, a ``ClassType`` whose
``def`` is a class of the module read) and checks each of them is reported.

Builtins
--------

The builtin functions, the exception classes and the methods of the builtin types are declared in
``src/sema/builtins.pyi``, a stub in python syntax:

.. code-block:: python

   def len(obj: Sized, /) -> int: ...

   @overload
   def range(stop: int, /) -> range: ...
   @overload
   def range(start: int, stop: int, step: int = 1, /) -> range: ...

   class list[T]:
       def append(self, object: T, /) -> None: ...

   class ValueError(Exception): ...

The file is part of the core (it describes the builtins the VM implements, not the optional python
library): ``scripts/embed_python.py symbol`` compiles it into the binary at build time, so sema
works without a file system (wasm, embedding), and it is analysed once, by the first
``SemanticAnalyser`` of the process (``builtin_stub.cpp``). It costs what analysing an 800 line module costs (about 0.2 s in an
unoptimized debug build) and only the commands that run sema pay for it, the register VM never
does; generating C++ from the stub at build time would need an AST serializer and a second loader
to keep in sync with the parser.

Calls are checked against the declarations: the number of arguments, the keywords, the types of
the arguments (the type parameters, ``T`` above, are bound by the arguments). With ``@overload``
the first declaration that accepts the arguments gives the type of the call. The classes deriving
from ``Protocol`` (``Iterable[T]``, ``Iterator[T]``, ``Sized``) describe arguments: a value
satisfies a protocol when its type has the methods of the protocol. ``Any`` is not checked.

The calls of the functions and classes of the program go through the same matching (python's
messages: ``f() missing 1 required positional argument: 'a'``).

Imports
-------

The imports are followed: the module an ``import`` names is read and analysed (once, the analysers
are kept), so ``from m import x`` binds ``x`` with the value and the type ``m`` gives it, and
``import m`` binds the module ``m`` (its attributes are checked when ``m`` is read). The modules
are looked up in this order: the modules the embedding added (the native modules of the VM, a test
module), the modules already imported under this name, the source of the host (``read_source``: the
standard library of the register VM, its frozen modules), the directories of the import paths
(``sys.path``). What none of them finds is a module sema does not read: the embedding says whether
it exists (``runtime_module``) and, when it does, the names it binds are unknown (a native module:
``import math`` then ``math.sqrt(4)`` is not checked).

The module being analysed knows its own name (``Module::name``, the file the parser read it from,
the name the host gives a module it provides) and its package (``Module::package``): the relative
imports resolve against them (``from .base import VALUE`` in ``pkg.sub`` reads ``pkg.base``,
``from ..base import x`` goes up one package) and a relative import outside a package is an
``ImportError`` (``attempted relative import with no known parent package``). The errors of an
imported module are its own: the module importing it is not blamed for them.

A module that is being imported binds its names as unknown (python's partially initialised
module): ``lib/`` has import cycles (``enum`` and ``inspect`` read each other) and a module may
import itself, and the entry of a module is reserved in the cache under its lock before its source
is read, so two threads importing it at once do not both parse it (the second one binds its
names as unknown). A module that could not be read or analysed is not left reserved. The source of the modules the
host provides (``read_source``) is turned off by ``read_host_source``, the files of the import
paths by ``read_files``: the compile time sema of the register VM turns both off (every module is
analysed when it is compiled).

``lython lint`` brings its own ``ImportLib``: it sets the hooks of the embedding it is (the modules
of the register VM, ``provides_module`` / ``module_source``) for the analysis it runs and ends, so
the hooks another embedding set on the process wide cache are not read by it, and the modules it
analysed are not left in that cache for a later analysis.

The logs of the compiler (the tokens the parser traces, the imports sema reads, the modules of
``lib/`` it analyses) go to stdout, where ``lython lint`` prints its diagnostics: they are not
mixed unless ``lython lint --verbose`` (``lython rvm`` does the same: its logs are off unless
``--verbose``). ``lython lint --no-logs`` keeps them off even with ``--verbose``: a lint of a
program importing the standard library logs far more than it reports.

``Callable[[A, B], R]`` is an arrow: a call through such a value (a parameter, a variable bound to
a function, a lambda) is checked by name — the number of positional arguments, the keyword ones
(a name that is not one of them goes to ``**kwargs``, ``f() got an unexpected keyword argument
'k'``), the keyword only arguments without a default (``f() missing 1 required keyword-only
argument: 'step'``) and the types of the arguments. ``Callable[..., R]`` takes any arguments and
gives the return type. A value used where such an arrow is expected is compared with it: the
arguments and the return type; the defaulted arguments of the value are optional for the call the
type describes, and a value with a required keyword only argument is not one of them (the call
the type describes gives its arguments by position).

Decorators
----------

``@a @b def f`` is ``f = a(b(f))``: each decorator is applied to the value it decorates. A
decorator sema does not know (a name it cannot resolve, a class, a callable object) makes the
decorated value unknown: its calls are not checked. A decorator called with arguments
(``@deco(...)``, ``@dataclass(order=True)``, ``@lru_cache(maxsize=None)``) is a factory: sema does
not check the call and takes the result as an unknown type, so the decorated value is unknown too
(the modules of ``lib/`` are analysed by sema and their decorators take more than the value).
A decorator that is a function with no required argument besides the one it decorates
(``def deco(cls=None)``) is a factory as well: its result is unknown. The decorators that keep
the function as it is (``staticmethod``, ``classmethod``, ``property``, ``cached_property``, ``abstractmethod``,
``overload``, ``override``, ``final``, ``setter`` / ``getter`` / ``deleter``, ``wraps``) are a
fixed list of names (``transparent_decorators`` in ``src/sema/sema.cpp``), not declarations of
``builtins.pyi``: the name keeps the arrow of the function it decorates. A decorator that is a
function of the program taking the decorated value is checked against it: its argument is a
``Callable[[A], R]``, so its arguments and its return type are compared
(``TypeError: decorator deco expects (i32) -> i32, got (str) -> str``).

Threads
-------

The analyses of a process run on their own: each one has its ``SemanticAnalyser``, its bindings
and its module. The register VM never shares them (``rvm::compile_code`` makes an ``ImportLib``
per module and does not read the imports from the disk), ``lython lint`` makes one for the analysis
it runs, the wasm API and the tree evaluator use the process wide cache of ``ImportLib::instance()``.

That cache is guarded by a mutex: the first thread importing a module reserves it, parses and
analyses it, a thread importing it meanwhile binds its names as unknown (see Imports). The module
that is published is marked shared: the types the other analyses make from its nodes belong to their own module. The types and
the declarations of ``builtins.pyi`` are shared by every analysis and are read only: sema never
writes into them (the type it caches on a class, ``ctor_t``, belongs to the module being analysed).
A class of an imported module is shared too, so a store on it (``c.x = 1``, on the class or on one
of its instances) is accepted but its type is not recorded on the class: ``c.x`` keeps the type
the class declares, unknown when the class does not declare it.

The functions
-------------

The type of a function is its arrow. An annotated function is checked against it: a path of the
body that reaches the end without returning is ``TypeError: missing return statement in f
(declared to return `i32`)``. A path ends when it returns, raises, loops forever, or calls a
function that never returns (``exit(1)``, ``quit()``: the calls of the builtins, ``sys.exit`` is
not known because the native modules of the register VM are bound with unknown content).

An unannotated function deduces its return type from the values it returns: the first type
returned, or a base class of the types returned when they are not the same. ``None`` added by a
path that reaches the end of the body is one of the values returned. When the returns do not agree
(``return 1`` and ``return None``) the type is unknown rather than a union: sema does not narrow
(``if x is not None``), the members of an inferred ``int | None`` would be reported at every use.
A function whose returns do not agree has no type: ``f(1)`` is an unknown value, an annotation it
is assigned to is not checked against it.

Generators
----------

A function whose body has a ``yield`` is a generator function, and its annotation says what it
*yields*: ``def gen() -> i32`` yields ``i32`` (python writes ``-> Iterator[i32]``, lython keeps the
element type). Every ``yield v`` is checked against it, and so are the elements of a
``yield from it``. A generator is not "missing a return statement" and it has no inferred return
type: the value of a ``return`` is the value of the ``StopIteration``, the annotation says nothing
about it and it is not checked (``yield from`` gives that value back).

The call of a generator function is ``generator[T]``, ``T`` the type it yields, once the body of
the function was analysed; before that (a call at module level, before the body of the function is
analysed) it is ``T`` itself, so ``for x in gen()`` knows the elements. A generator expression is
``generator[T]`` too, ``T`` the type of its element; an asynchronous generator expression is of
unknown type (sema does not model the async iterators). A ``yield`` inside an annotation of a
function body still makes the function a generator (python's compiler sees it), the value is never
yielded and not checked.

A lambda is a function: a lambda whose body yields is a generator function and a call of it is
``generator[Any]`` (a lambda has no annotation, the elements it yields are unknown), whether it is
called directly, ``(lambda: (yield 1))()``, or through the name it was bound to,
``f = lambda: (yield 1); f()``. Its arguments are checked like the ones of any function value
(arity, keyword arguments, the types). An ``async def``
function is a coroutine function: a call of it is ``coroutine[R]``, ``R`` what it returns, and
``await`` of a ``coroutine[T]`` is ``T``. A lambda that does not yield, called directly,
``(lambda x: x)(1)``, is a function value like any other: its arguments are checked and the call
gives the type of its body.

Forward references
------------------

The names a module binds with a ``def`` or a ``class`` are bound before its body is analysed: a
function or a method can use a class or a function defined after it. A class is a type, so the
forward reference to it is typed (its instances, its methods); the attributes it records in its
body are not: a body analysed before the class (an unannotated function is analysed where it is
defined) sees ``Later().v`` as an unknown type, ``Later().v + "s"`` is not a ``TypeError`` until
the class comes first. The type of a function is its arrow, known when its signature is analysed
(the bodies of the module level functions are analysed at the end of the module, once every name
is bound, so a call to one of them is checked against its arguments and its return annotation).
The forward references are seen from the bodies: at module level a name used before its definition
is a ``NameError``, like python (``x = Later()`` before ``class Later``). The names a function or
a class binds inside its body (a nested function, a method) are not names of the module:
``helper()`` in another function of the module is a ``NameError`` too. A nested function using a
local of the enclosing function bound after it is a ``NameError``: python accepts it (the closure
cell is filled before the call), lython reports a ``NameError``.

The names a ``global`` statement of a function declares are module variables of the module even
when no statement at module level binds them: they are bound before the module body is analysed,
like the forward references, so every function of the module sees the same binding. The type of
one of them is the type of its first binding (the first function that assigns it), the other
functions use that type (``global counter`` + ``counter = 0`` in one function makes ``counter`` an
``i32`` in the others), and the "one name, one type" rule reports a later binding of another type
where that binding is. A name the module binds with a ``def`` or a ``class`` keeps that binding.
A module level assignment of one of them is a binding like any other: the first binding in
analysis order gives the name its type (the bodies of the functions are analysed after the module
body, so a function that assigns it first types it) and a later binding of another type is
reported where it is (``def k(): global x; x = 1`` then a module level ``x = "s"`` reports the
module level one). The variable of a comprehension is its own name: ``[x for x in ...]`` inside a
function that declares ``global x`` binds the comprehension variable, not the module one.

The objects python creates without a name for their class (``range``, ``generator[T]``,
``coroutine[T]``, ``dict_keys[T]`` / ``dict_values[T]`` / ``dict_items[T]``, ``ellipsis``) are
declared as classes of the stub too, but are not bound as names: they type the values
(``len(range(3))``, ``iter(d.keys())``, ``await coro``) and report the attributes they lack.
Their names are types in the annotations (``def f() -> range``, ``g: generator[int]``,
``d: dict[str, dict_keys[int]]``) even when the name is bound to something else (``range`` is the
function of the stub). The classes of the stub inherit the methods of ``object`` (unless the
class declares the attribute, ``__hash__: None``).

A class of a native module (``NativeModuleBuilder``, ``src/sema/native_module.h``) is a ``ClassDef``
over a C++ class: its attributes are the members of the metadata of that class (``meta::
ReflectionTrait<T>::register_members``, the ``register_member<&T::x>`` of the fields, and the
methods the builder declares with ``.def<&T::m>``, which the builder registers as members too, so a
native object answers them through ``getattr`` as well). The type of an attribute is the sema name of
the C++ type of the member (``i32``, ``f64``, ``bool``, ...), so ``p.x + 1`` is checked; a member of
a type sema does not know (a struct of the program, a ``str``) is of unknown type, and an attribute
the class does not have is an ``AttributeError`` (a C++ class has a fixed set of members).
``.attribute<T>("x")`` of the builder declares a member it knows: the declaration is ignored, the
layout of the C++ class wins (a member the class does not declare is a warning of the log, not a
diagnostic, and sema answers it with an ``AttributeError``).

The classes sema does not model (``type``, ``super``, ``property``, ``staticmethod``,
``classmethod``, ``bytearray``, ``memoryview``, ``slice``) answer every attribute: their
attributes are of unknown type, not an ``AttributeError``.

Soundness
---------

Sema never reports an error on code python runs: when it cannot know, the type is unknown (``Any``).

* the native modules of the register VM (``rvm::is_native_module``: math, ...) and the optional
  python library are bound with unknown content; the modules of its standard library (``lib/``,
  the frozen modules) are read through ``read_source`` and analysed like any other module. They
  are python, not lython: a program reads the annotations of their functions only (a parameter
  without annotation takes any value, the return type of a function without annotation is
  unknown), the values the body of a class with a metaclass binds are unknown (``R = auto()`` in
  an ``Enum``), an annotation ``C[X]`` of a class defining ``__class_getitem__`` is unknown
  (``InitVar[int]``), a ``__new__`` that does not say it returns its class gives an unknown value
  (the classes of ``lib/itertools.py``) and ``from typing import Any`` is the marker ``Any``
* an attribute stored on a class of the module (``C.x = v``, ``setattr(C, "x", v)``, where an
  undecorated ``class C:`` statement is the only binding of ``C`` in the module: no parameter,
  local, lambda, walrus or comprehension variable named ``C``) exists on the classes related to
  ``C`` by inheritance (its subclasses, and the bases it may be read through), not on the other
  classes of the module; any other store (``self.x = v``, ``o.x = v``, ``setattr(o, "x", v)``)
  may exist on any object; ``__dict__``, ``vars(o)``, a non literal setattr or a ``__getattr__``
  assigned later make every attribute possible; a class with ``__getattr__`` / ``__getattribute__`` has every attribute
* ``exec``, ``globals()``, ``vars()``, ``builtins.x = v`` or ``from m import *`` of an unknown
  module make every name possible; the names of a class body with a ``metaclass=`` too
  (``__prepare__``). They stay module wide: the code ``exec`` runs may bind a name another
  function of the module reads
* ``sys.modules``, ``sys.meta_path``, ``sys.path`` or ``builtins.__import__ = hook`` make every
  import possible; so does ``if TYPE_CHECKING:``
* the type parameters (``def f[T]``, ``class C[T]``) are type variables (``TypeVarType``): the
  annotation ``x: T`` resolves to the variable of the parameter, one node per definition (the
  ``T`` of ``def f[T]`` and the ``T`` of ``def g[T]`` are two types). Their content is not known
  where they are written (it is bound at the call): any value is compatible with one, an operation
  on one is not checked. The call of a generic function binds them from its arguments
  (``f(1, 2)`` for ``def f[T](x: T, y: T)`` binds ``T`` to ``i32``) and the result is the return
  type with those bindings (``f(1)`` is an ``i32``); the call of a generic class binds them from
  the arguments of its subscript (``Box[int](1)``), from the arguments of the call when the class
  is called by its bare name (``Box(1)``), and its constructor is checked against them
  (``Box[int]("a")`` is an error). One name, one type: the first argument that binds a type
  parameter fixes it, a later argument of another type is reported against that binding
  (``P(1, "a")`` for ``class P[T]`` with ``def __init__(self, a: T, b: T)`` is
  ``argument 'b' must be 'i32', got 'str'``). The parameters of the stubs (``list[T]``,
  ``dict[K, V]``) are a different case: a parameter bound to values of unrelated types is unknown
  (``Any``) there, and the call is shown against the arrow it would need
* a subscript of a generic class of the program keeps its arguments in an annotation
  (``b: Box[int]``) and in a call (``Box[int](1)``); read as a value it is the class. Its
  arguments are not checked: ``Box(1)`` is a ``Box``, compatible with ``Box[int]``
* an unknown operand gives an unknown result
* ``f.__defaults__ = ()``, ``f.__kwdefaults__ = {...}`` or ``f.__code__ = ...``, where an
  undecorated ``def f`` is the only binding of ``f`` in the module, relax the checks of the
  missing arguments for ``f`` only: the other functions of the module keep them. A store through
  another value (``g = f``, ``def set(fn): fn.__defaults__ = ()``, ``C.m.__defaults__ = ()``)
  relaxes them for every user function of the module, and so does a call sema could not resolve

Differences from python
-----------------------

One name, one type
~~~~~~~~~~~~~~~~~~

A variable has exactly one type in its scope: the type of its *first* binding fixes it, a later
binding of another type is an error. This is stricter than python, which rebinds a name freely.

.. code-block:: python

   x: int = 1
   x: str = "s"   # TypeError: 'x' redeclared as str, was int at line 1
   x = "s"        # TypeError: 'x' is i32, it cannot be a str; annotate it Any to allow both
   y = 1
   y = "s"        # TypeError: 'y' is i32, it cannot be a str; annotate it Any to allow both

* an unannotated name takes the type of its first binding in its scope (module, function, class
  body); the second one is checked against it like any other assignment
* a binding whose type sema does not know does not fix the name: the parameter of a function
  without an annotation (the value of the call is not known where the signature is analysed),
  the target of a ``for`` (the loop binds it again at every step) and the temporaries of the
  lowering pass. Such a name stays open: every binding of it is accepted until one carries a type
  sema knows, and that binding is its first one (``def f(a): a = 1`` then ``a = "s"`` is an error,
  ``a = 1`` is not)
* a name declared with an annotation keeps that annotation: another annotation of a different type
  is a redeclaration of the name (``E-type-redeclared``) and reports the line of the first
  declaration (the report's related location is the name of the first binding in the scope, not
  its value). A plain assignment is not a redeclaration: it is a value of another type assigned
  to the name (``E-type-incompatible``), whatever the annotation of the name is, and a value the
  name accepts is not reported at all (``x: int = 0`` then ``x = 2``)
* ``Any`` (``Any``, ``typing.Any``, a union holding one of them) opts out of the rule: the name
  holds values of several types and every later binding is accepted. ``Any`` is a marker of
  ``builtins.pyi``: it is written in an annotation, it is not a name of a program

   .. code-block:: python

      from typing import Any
      x: Any = 1
      x = "s"        # ok

* the branches do not join: a name bound twice in the same scope with two types is the error above,
  there is no implicit union of the two bindings. ``if c: x = 1 else: x = "s"`` binds ``x`` twice
  in the scope of the module (or of the function) and the second binding is checked against the
  first; a name bound before the ``if`` and again in one of its branches is reported the same way
  (the condition is not a constant, both branches are analysed)
* the attributes of a class body and the attributes a method binds on ``self`` are the names of
  the class: the first binding of the name fixes its type, a later one of another type is an
  error. ``self.x`` of a method and the ``x`` of the class body are two names of the class,
  checked apart; the attributes a subclass redefines are its own names
* every statement of a class body binds its names as attributes of the class, not only the
  assignments: the target of a ``for``, the ``as`` name of a ``with``, the elements of an
  unpacking (``a, b = 1, "s"``), the names an ``import`` or a ``from ... import`` binds and the
  captures of a ``match``. An attribute keeps the type its binding carries (the value of an
  assignment, what ``__enter__`` returns, the type of an imported name) and a later binding of
  another type is the error above; a binding that carries no type sema knows (the target of a
  ``for``, a module sema does not read) leaves the attribute unknown, and so does the body of a
  class with a metaclass. The name is deleted at the end of an ``except`` handler (python does
  it), so it is not an attribute of the class, and ``del`` unbinds the attribute of the name at
  any depth of the body (python has no block scope): the next binding of it is its first one
  sema knows

  .. code-block:: python

     class Ctx:
         def __enter__(self):
             return 5

         def __exit__(self, *args):
             return False

     class D:
         with Ctx() as cm:
             pass
         cm = "s"       # TypeError: 'cm' is i32, it cannot be a str
         for i in range(3):
             pass
         i = "s"        # ok: the target of a `for` does not fix the type of `i`
         import math
         math = 1       # TypeError: 'math' is Module, it cannot be a i32

     The rule holds in the other order too: the attribute keeps the type of its *first* binding,
     so ``cm = 1`` then ``with Ctx() as cm`` (what ``__enter__`` returns is a str) is the same
     error. A ``def`` or a ``class`` of a block of the body is a member of the class (the
     conditional method definition), not a name of the body

* the report is the only diagnostic of the name: the uses of it after the second binding are not
  reported again. A name is reported once per scope: the same name of two functions is two names
  of the rule. A binding that reads the name keeps the rule: ``seed = 0`` then
  ``seed = seed * 3`` keeps the type and is accepted, ``n = 1`` then ``n = str(n)`` is a retype and
  is reported, and an accumulator that changes type (``t = ()`` then ``t = (t, i)``) is declared
  ``t: Any`` (see ``tests/rvm/deep_hash.py``)
* two instances of classes of the program (``p = P(3)`` then ``p = Pos(-5)``) are not reported:
  sema does not know the whole of a class the program defines (an attribute can be stored
  anywhere) and a subclass relation is not always visible. A class and a type sema does know
  (``p = P()`` then ``p = 1``) is a retype of the name and is reported

An annotation is checked against the value written with it (``x: f32 = 2.0`` is an error), as a type
checker would (python ignores them). The element type of an annotated container is still checked
(``xs: list[i32]`` then ``xs[0] = "a"`` or ``xs.append("a")``), and so are the parameter defaults
and the return type of a function.

A class whose only constructor is ``object``'s
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The annotated fields of a class body do not build an instance: a class with fields and no
``__init__`` of its own takes no argument, as python says and as the register VM raises
(``VM::prepare_construct``). Sema reports the arguments of such a call (``E-type-arity``), the
instance type of the class is unchanged, so ``p.x`` keeps the type of the field.

.. code-block:: python

   class Point:
       x: i32
       y: i32

   a = Point()            # ok, an instance of Point with no value in its fields
   b = Point(0, 1)        # TypeError: Point() takes no arguments
   c = Point(x=0, y=1)    # TypeError: Point() takes no arguments

* the fields of the body, the fields of a base class, a field written with a value
  (``y: str = "s"``), ``__slots__`` and ``ClassVar`` change nothing: the call takes no argument
  either way
* the classes sema does not model (a decorator, a metaclass, ``__getattr__``, a base it does not
  know, a ``splice()`` of the ``comptime`` module in the body: the members of such a class are
  made at compile time) and the classes of ``builtins.pyi`` keep python's own rule: the arguments
  of their constructors are checked against the declarations of the stub
* a constructor set from outside the class body is not seen by sema, the report is skipped: the
  name ``__init__`` or ``__new__`` is stored somewhere in the module (``C.__init__ = init``,
  ``setattr(C, "__init__", init)``, an ``__init_subclass__`` of a base, a dynamic
  ``setattr(C, name, init)``), or the module stores attributes anywhere (``__dict__``, ``getattr``,
  ``vars``, ...). ``C(1)`` is then accepted, as python and the register VM run it
* the name of the class is bound more than once in the scope of the call (a class of an ``if`` /
  ``else``, a redefinition): the class the call builds is not necessarily the one sema checked,
  the report is skipped

The errors do not cascade: the uses of a value of unknown type are not reported again. A name sema
could not resolve (``undefined_name``: a ``NameError``; a module name of ``if TYPE_CHECKING:`` is
not reported and is unknown too) gives an unknown type: ``undefined_name.foo``,
``undefined_name[0]``, ``undefined_name(1)``, ``undefined_name.f(1)`` and ``f(undefined_name)``
report their ``NameError`` only, and a union of an unknown type and a known one is unknown too
(``r: undefined_name | None`` then ``f(r, 1)`` or ``len(r)``: only the ``NameError``). The name of a
module sema cannot read is unknown too: ``import missing_xyz`` then ``missing_xyz(1)``,
``x: int = missing_xyz``, ``import missing_abc as ma`` then ``f(ma)``, ``from missing_xyz import
thing`` then ``thing.a`` report their ``ModuleNotFoundError`` only. The modules of the standard
library sema does not read are unknown too, nothing is reported for them and their attributes and
calls are not checked (``os.path.nope`` is silent). The names of a module sema *read* keep their
type even when its own analysis reported errors: ``from m import f`` then ``f("wrong")`` is
reported in the importer.

A value of a **wrong** type is reported where it is used: the annotation is checked against the
value written with it and the variable keeps the annotated type, so ``x: i32 = "a"`` reports a
``TypeError`` and ``y: str = x + 1`` reports another one; ``p: i32 = P()`` then ``p.x`` reports the
``AttributeError`` of the ``int``.

``lython rvm --strict`` (``VM::strict_sema``) stops the program when sema reports an error in one of
its files (not in the standard library, nor in the code given to exec / eval / compile). An import
of a module the VM cannot import is such an error (``ModuleNotFoundError``,
``E-import-module-not-found``) even though the content of the module it does find stays unknown:
the VM answers the imports with what its own loaders can load (the modules already in ``sys.modules``,
the native modules, the frozen ones, the library directory and the loaders of the directories of
``sys.path`` -- ``VM::search_path``, the list ``prepare_sys`` builds: ``VM::path``, ``LYTHONPATH``,
the library directory and ``"."``), so the modules of the program are found and the rest is
reported. Sema reads ``sys.path`` once the program filled it: a module the program imports at run
time is compiled after it ran, so its own imports are judged against the list the program built
(a ``sys.path.append`` of the program, then a module of that directory, then an import inside it).
The directories ``VM::path`` holds before the
first run are not on ``sys.path`` yet, so a module only they have is reported. A program that
touches ``sys.path`` / ``sys.modules`` / ``__import__`` makes every import possible and is not
reported (the soundness rule above).

Measuring
---------

``sema.<name>`` (the ``sema_programs`` ctest label) runs sema over every ``tests/rvm/<name>.py``
program: they are valid python that the register VM runs. The programs sema still reports errors
for are listed in ``tests/sema/rvm_failures.txt``; a program that is not listed must have no
error and a listed program sema accepts fails its test (remove it from the list). The length of
the list is the metric of the progress of sema. It only lists the programs that raise the
errors on purpose (they catch them) and those that violate their annotations; every other program
runs under ``--strict``.

Diagnostics
-----------

The parser and sema emit the same record (``src/diagnostics.h``): a stable ``code``, a
``severity`` (``error``, ``warning``, ``info``, ``hint``), the ``message``, the ``file``, the
``range`` of the node it points at (python's four location attributes: ``lineno``,
``col_offset``, ``end_lineno``, ``end_col_offset``, ``-1`` when the node has none) and the
related locations that explain it.

``SemanticAnalyser::diagnostics(lexer)`` and ``Parser::diagnostics()`` return the records of a
module without printing them; ``diagnostics_to_json`` (``src/diagnostics_json.h``) serializes them
through ``src/json`` for the language server, the MCP server and the wasm bundle
(``lython lint --json`` prints them, ``ly.sema(code).diagnostics`` in the playground returns the
document of the module). ``diagnostics_array`` (the same header) is the one that serializes a list
of records: ``lython mcp`` ships it through its ``diagnostics`` tool, the language server through
its ``textDocument/publishDiagnostics`` notification and the wasm bundle through
``ly.sema(code).diagnostics``. The related locations of a record (the line of the first declaration
of a name the "one name, one type" rule reports, ``"first declared here"``) are in the JSON record
only: the text printers print the message, which carries that line too.
``SemaErrorPrinter`` and ``ParsingErrorPrinter`` print the records,
``lython lint`` and ``lython rvm --strict`` fail on the errors only (``is_blocking`` /
``has_blocking``): a warning is reported and does not stop the program (``lython lint --strict``
fails on the warnings too, nothing emits one yet).

The codes of the errors of sema are the ones of their class (the ones of a ``TypeError`` are the
ones of what it reports):

Every code has a **level** (``src/diagnostic_codes.h``, `mode <mode.html>`_): ``core`` is what
python also reports, ``type`` the type diagnostics python's type checker also has, ``lython-only``
the rules that are lython's own. The level is what the dial filters on.

=========================================== =============================== =================
error                                       code                              level
=========================================== =============================== =================
``NameError``                               ``E-name-undefined``              core
``AttributeError``                          ``E-attr-undefined``              core
``TypeError``                               ``E-type-incompatible``           type
``TypeError`` (name redeclared by an
annotation)                                 ``E-lython-redeclared``           lython-only
``TypeError`` (a name of another type is
assigned to it)                             ``E-type-redeclared``             type
``TypeError`` (not callable)                ``E-type-not-callable``           type
``TypeError`` (wrong number of arguments)   ``E-type-arity``                  type
``UnsupportedOperand``                      ``E-type-unsupported-operand``    type
``ModuleNotFoundError``                     ``E-import-module-not-found``     core
``ImportError``                             ``E-import-name-not-found``       core
``ValueError``                              ``E-value-unpack``                type
``IndexError``                              ``E-index-out-of-range``          type
``SemaSyntaxError``                         ``E-syntax``                      core
``RecursionError``                          ``E-recursion``                   core
``RecursiveDefinition``                     ``E-definition-recursive``        type
=========================================== =============================== =================

The codes of the rules that are lython's own are the ``E-lython-*`` ones: ``E-lython-redeclared``
(the "one name, one type" rule), ``E-lython-generator-arrow`` (``-> T`` meaning "yields T"),
``E-lython-fixed-width`` (the fixed width literal types).

The codes of the parser are the ones of its error kinds: ``E-syntax`` (``SyntaxError``),
``E-indentation`` (``IndentationError``), ``E-tab`` (``TabError``), ``E-recursion``.

The codes are stable: a consumer (an LSP quickfix, an MCP tool, TIDE) keys its behaviour on them,
never on the message. One code per message is left to do (``TODO``): the ~40 messages of
``SemaSyntaxError`` share ``E-syntax``.
