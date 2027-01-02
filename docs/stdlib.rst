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

The event loop backends
-----------------------

``asyncio`` runs on an event loop owned by the VM (``VM::loop``, made when ``_loop`` is first
imported); nothing is global, the VMs of ``threads`` each have their own. The backend is chosen
with ``VM::loop_backend`` (``lython rvm --loop <name>``, ``lython-rvm.js --loop=<name>``); the
empty name is the default one, the first of ``rvm::loop_backends()`` (``libuv`` when lython is
built with it, else ``portable``). ``lython repl`` never sets it: the repl always runs on the
default backend. An unknown name raises ``ImportError`` listing the available ones
(``rvm/loop.h``, ``rvm/loop.cpp``, ``rvm/uvloop.cpp``).

``libuv`` (``uvloop.cpp``)
   the timers, the inbox and the TCP streams. A host name is resolved synchronously before the
   socket is used (``localhost`` is 127.0.0.1, a literal address is used as it is); the errors of
   the resolution are the ``OSError`` of their errno. No files, pipes, subprocesses or UDP.

``portable`` (``loop.cpp``)
   the timers (``std::chrono``) and the inbox only, and it **blocks its thread** while it waits:
   it has no I/O, ``asyncio.open_connection`` / ``asyncio.start_server`` and the ``_loop``
   functions of the streams raise ``NotImplementedError`` (the sockets need libuv). It is the
   backend of the builds without libuv (WebAssembly).

``host`` (``loop.cpp``, ``PortableLoop`` with ``VM::loop_host``)
   the portable timers, but the waits are done by the host of the VM (``rvm::LoopHost``) instead
   of blocking the thread: the JSPI bundle of WebAssembly (``lython-jspi.js``,
   ``src/wasm/api.cpp``) suspends the VM and returns to the JS event loop (``setTimeout``) while
   the program waits. It is listed by ``loop_backends(vm)`` for a VM that has a host, and made
   only with one. A wait of the host is ended by the host alone: a post to the inbox or a
   ``wakeup()`` from another thread does not end it (the post is seen at the next iteration).

The inbox (``LoopInbox``) is how another thread wakes a loop up: a native object a task waits on
(``threads.Channel``, ``threads.Thread``) posts the id the python loop maps to a future, from any
thread. ``_loop.threads`` is false in a build without threads: a loop whose tasks only wait for
channels or threads raises ``RuntimeError`` there (nothing can post to end the wait).

A stream nobody closed is closed by the finalizer of its ``StreamWriter`` (``lib/asyncio.py``,
``StreamWriter.__del__``; CPython also emits a ``ResourceWarning``, ignored by default). A
``Server`` nobody closes stays open until its VM is destroyed (the loop closes what is left).

The sandbox of a run
--------------------

``VM::sandbox(SandboxOptions const&)`` (``src/rvm/limits.h``) makes a VM for a program the host
does not trust: the capabilities it grants (``SandboxOptions::caps``, none by default), the hard
limits of its run (``ResourceLimits``: steps, memory, wall time, output, recursion depth, the size
of the objects the natives build), the directory its file system is scoped to
(``SandboxOptions::root``) and the native modules it refuses. A sandbox refuses ``_os`` and
``threads`` by default (they are the only natives that touch the OS besides the capability gated
ones): their factory is taken out of ``builtins``, so ``import <name>`` raises a
``ModuleNotFoundError`` like a module that is not there. A sandbox with a root keeps ``_os``: its
paths are the ones of that root.

The scope of the disk (``--root=<dir>``) and the table of every native that touches the host and
its gate are in :doc:`sandbox`.

The command line reaches it with ``lython rvm``:

* ``--sandbox``: no capability, the default denied modules
* ``--allow=<list>`` / ``--deny=<list>``: the capabilities by name (``FileRead``, ``Output``,
  ``Clock``, ...; ``file_read`` and ``File-Read`` name the same one), or ``all``. An unknown name
  is an error. ``--allow`` and ``--deny`` both imply ``--sandbox``: the names are granted to (or
  taken out of) the whole set, and the default denied modules apply
* ``--root=<dir>``: the directory ``FileRead`` / ``FileWrite`` are scoped to: every path of the
  program is resolved against it and a path that leaves it (a ``..``, an absolute path outside, a
  symbolic link inside pointing outside, in any component of the path) is a ``PermissionError``.
  The root is canonicalized, so a relative path, a ``.`` / ``..`` in it or a link to the directory
  all give the same root. Implies ``--sandbox``, and keeps ``_os`` (its paths are the ones of the
  root). ``os.fspath`` and the ``os.path`` functions are not scoped: they never touch the disk
* ``--steps``, ``--memory``, ``--time``, ``--max-output``, ``--max-depth``: the limits, ``0`` for
  "no limit"
* ``--stop-reason``: ``stopped: <reason>`` on stderr when the run did not finish

The wasm JS API keeps the snake_case spelling of the capability names it prints back
(``ly.capabilities()``, ``Session.capabilities()``: ``file_read``, ``event_loop``, ..., the names
of ``rvm::capability_js_names()``); granting takes either spelling, ``parse_capability`` ignores
the case, the ``_`` and the ``-``.

``RunResult::reason`` says why a run stopped (``StopReason``: ``finished``, ``exit``, ``exception``,
``budget``, ``memory``, ``time``, ``output``, ``depth``, ``internal``) and ``RunResult::output_bytes``
how much the program wrote (``print()`` and the prompt of ``input()``; the writes of a stream are
added by the output limit of the next part). Without ``--sandbox``, ``--allow`` and ``--deny`` the
VM keeps every capability, as before the sandbox flags existed.

The standard input of the host
------------------------------

``input()`` and ``sys.stdin`` read the standard input of the process, which needs the ``Input``
capability (``src/rvm/capabilities.h``): without it they raise a ``PermissionError``. A host
gives its own input two ways:

* ``VM::in`` (a ``std::istream``, ``std::cin`` by default with the capability): the stream a
  program reads character by character, as CPython does
* ``VM::input_host`` (a ``VMInput``, ``src/rvm/vm.h``): the host gives **one line of text at a
  time**, and may suspend the VM while it waits for it. It wins over ``VM::in``. ``sys.stdin``
  is then line based: every line comes back with its newline (``readline``, ``read``,
  ``readlines``, iterating over the stream), ``input()`` gets the line as it is; ``isatty()`` is
  false. ``false`` from the host is the end of the input (``EOFError`` for ``input()``)

The WebAssembly JS API uses the second one: ``session.setInput(fn)`` (JSPI bundle only,
``src/wasm/api.cpp``) asks the page for a line while the run is suspended; without JSPI the
handler is never called. In both bundles ``input()`` raises a ``PermissionError`` without the
``Input`` capability. With the capability but no handler the input is empty (``EOFError``): the
page never reads the process' stdin.

Tests
-----

``rvm_library_test``: every ``tests/rvm`` program runs again without the library
(``rvm_core.<name>`` ctests): it prints CPython's output or stops on the
``ModuleNotFoundError`` of a library module; a set of core programs must pass.
