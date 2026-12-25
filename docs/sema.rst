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

Builtins
--------

The builtin functions, the exception classes and the methods of the builtin types are declared in
``src/sema/builtins.pyi``, a stub in python syntax:

.. code-block:: python

   def len(obj: Sized, /) -> int: ...

   @overload
   def range(stop: int, /) -> list[int]: ...
   @overload
   def range(start: int, stop: int, step: int = 1, /) -> list[int]: ...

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

Measuring
---------

``sema.<name>`` (the ``sema_programs`` ctest label) runs sema over every ``tests/rvm/<name>.py``
program: they are valid python that the register VM runs. The programs sema still reports errors
for are listed in ``tests/sema/rvm_failures.txt``; a program that is not listed must have no
error and a listed program sema accepts fails its test (remove it from the list). The length of
the list is the metric of the progress of sema.
