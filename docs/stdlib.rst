Standard library
================

The register VM has a small core and an **optional** standard library.

Core (``src/rvm``, always in the binary)
   the builtins, ``sys``, ``builtins``, and the native modules: ``math``, ``types``,
   ``errno``, ``gc``, ``atexit``, ``_weakref``, ``importlib``, ``threads``, and the native
   halves of library modules (``_loop``, ``_os``, ``_json``, ``_regex``, ``_random``,
   ``_time``, ``_typing``), plus ``comptime`` (a lython only module, docs/comptime.rst).
   A program that imports nothing else runs without the library.

   ``rvm/library.cpp`` is the single list of their names (``is_native_module``,
   ``native_module_names``); the VM registers each one as ``__native_module_<name>``
   (``builtins.cpp``, ``weakref.cpp``; the ``comptime`` factory is defined in
   ``comptime/builders.cpp``). ``rvm_library_test`` checks the two against each other and imports
   every name of the list without the library.

Library (``lib/``, python files)
   CPython stdlib ports written in python: ``abc``, ``asyncio``, ``typing``, ``io``, ``os``,
   ``pathlib``, ``json``, ``re``, ``collections``, ``functools``, ``dataclasses``, ``enum``,
   ``inspect``, ``warnings``, ``weakref``, ... Python code always lives in ``lib/`` (or the
   ``.py`` files of a host, like ``src/wasm/js.py``), never in C++ strings.

Without the library, ``import json`` raises ``ModuleNotFoundError: No module named 'json'``.

Where the VM finds it
---------------------

1. compiled into the binary: CMake option ``LY_EMBED_STDLIB`` (``OFF`` natively, ``ON`` for
   WebAssembly which has no disk); ``scripts/embed_python.py`` makes the table (``rvm/frozen.h``)
2. on the disk, the first directory that exists of

   * ``$LYTHONHOME/lib`` or ``$LYTHONHOME/share/lython/lib`` (when ``LYTHONHOME`` is set,
     nothing else is tried)
   * ``<directory of the executable>/lib``: an unpacked release archive (``lython``, ``lib/``)
   * ``<directory of the executable>/../share/lython/lib``: ``cmake --install`` (the install
     rules copy ``lib/`` there)
   * ``<source tree>/lib``: a build tree runs without installing

The library is part of the installation: its modules are imported by the VMs without the
``FileRead`` capability too (``LibraryLoader``, ``rvm/loader.h``). It is searched where
CPython searches its standard library: its directory is in ``sys.path`` after the directory of
the script and ``LYTHONPATH`` (like ``PYTHONPATH``), so a ``random.py`` next to the script
shadows the library one; the frozen library (or a ``sys.path`` without the library directory)
comes after ``sys.path``.

Hosts choose with ``VM::set_library(dir)`` (an empty ``dir``: no library);
``lython rvm --stdlib <dir>`` and ``lython rvm --no-stdlib`` (and the same options of
``lython repl``) do the same.

What the core does without the library
--------------------------------------

A few features of the core are written in python and need the library; without it they fail
with a ``ModuleNotFoundError`` naming the feature (``VM::import_library``):

* ``open()`` is ``io.open``
* generic classes (``class C[T]``, ``Generic[T]``), the unions and substitutions of type
  parameters (``T | None``, ``C[int]``, ``*Ts``) use ``typing`` (generic functions and
  ``type`` aliases do not)
* the awaitable methods of ``threads`` (``recv_async``, ``join_async``...) use ``asyncio``

The warnings of the VM (``VM::warn``) go through ``warnings.warn``; without the library they
are printed on ``sys.stderr`` as ``file:line: Category: message`` (CPython's fallback).

Tests
-----

``rvm_library_test``: every ``tests/rvm`` program runs again without the library
(``rvm_core.<name>`` ctests): it prints CPython's output or stops on the
``ModuleNotFoundError`` of a library module; a set of core programs must pass.
