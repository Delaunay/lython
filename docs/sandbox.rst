The sandbox of a run
====================

``VM::sandbox(SandboxOptions const&)`` (``src/rvm/limits.h``) makes a VM for a program the host
does not trust. It grants the capabilities it names (``SandboxOptions::caps``, none by default),
bounds the run (``ResourceLimits``: steps, memory, wall time, output, recursion depth, the size of
the objects the natives build), scopes the disk to a directory (``SandboxOptions::root``) and
refuses native modules (``SandboxOptions::deny_modules``). ``lython rvm`` reaches all of it:

* ``--sandbox``: no capability, the default denied modules
* ``--allow=<list>`` / ``--deny=<list>``: the capabilities by name (``FileRead``, ``Output``,
  ``Clock``, ...; ``file_read`` and ``File-Read`` name the same one), or ``all``. An unknown name
  is an error. Both imply ``--sandbox``
* ``--root=<dir>``: the directory the file system is scoped to (below)
* ``--steps``, ``--memory``, ``--time``, ``--max-output``, ``--max-depth``: the limits, ``0`` for
  "no limit"
* ``--stop-reason``: ``stopped: <reason>`` on stderr when the run did not finish

Without any of them the VM keeps every capability, as before the sandbox flags existed.

The disk a sandbox may read
---------------------------

``SandboxOptions::root`` (``--root=<dir>``) is a ``PathScope`` (``src/rvm/loader.h``): every path
of the program is resolved against it and a path that leaves it is refused before the system call
is made.

* a relative path is relative to the root, an absolute one is taken as it is (and must be below
  the root: ``/etc/passwd`` with a root of ``/tmp/root`` is refused)
* the ``..`` are resolved first, so ``root/a/../b`` stays inside and ``root/../b`` does not
* a symbolic link that leaves the root takes the path outside it too: the links of the path are
  walked (``files::readlink``), so a link inside the root to a file outside it is refused even
  when the file it names does not exist yet. The ``PermissionError`` names the link and what it
  leads to
* an empty root is no check at all: the paths reach the host as they are (the behaviour of a VM
  the host did not scope)

The refusal is python's: ``PermissionError``, the ``OSError(EACCES)`` of ``VM::raise_os_error``.
Every native that takes a path goes through it (``check_path`` in ``src/rvm/os.cpp``):
``getcwd``, ``listdir``, ``stat``, ``lstat``, ``readlink``, ``chmod``, ``utime``, ``access``,
``symlink``, ``link``, ``mkdir``, ``rmdir``, ``unlink`` / ``remove``, ``rename`` / ``replace``,
``open``, ``fspath``, and with them the ``open()`` builtin of ``lib/io.py`` (it calls ``os.open``).
``os.getcwd()`` reports the root when one is set, so a program sees the directory it works in and
not the working directory of the host process.

The imports of ``sys.path`` go through the same scope (``DiskFileSystem`` applies it in ``read``
and ``is_directory``), so ``import`` finds the modules of the root only. The standard library is
the exception: the library directory (``LibraryLoader``) and the frozen modules are part of the
installation, like the binary, and stay readable whatever the root is (``src/rvm/library.h``).

A sandbox with a root keeps ``_os``: its paths are the ones of the root. Without a root a sandbox
still refuses ``_os`` and ``threads`` by default (their factory is taken out of ``builtins``, so
``import <name>`` raises a ``ModuleNotFoundError`` like a module that is not there).

What touches the host, and its gate
-----------------------------------

The audit of every native that reaches outside the VM, and the gate that stops it. A native
module that forgets its gate fails ``RVM_sandbox_native_module_audit``
(``tests/rvm_sandbox_test.cpp``): it imports every name of ``rvm::native_module_names()``
(``src/rvm/library.cpp``) under ``Capabilities::none()`` and asserts that it either imports and
does nothing to the host, or raises ``PermissionError`` / ``ImportError``.

==========================  ==================================  ===========================
native                      gate                                  without the gate
==========================  ==================================  ===========================
``rvm/os.cpp``              ``FileRead`` / ``FileWrite`` /        ``PermissionError``
                           ``Environment`` / ``Input`` /
                           ``Output``, plus the root above
``rvm/sys.cpp`` ``sys.exit``  ``Exit``                            ``PermissionError``
``rvm/sys.cpp`` ``sys.argv``, ``Environment``                     ``['']`` / ``''``
``sys.executable``
``rvm/sys.cpp`` ``sys.stdin``  ``Input``                          ``PermissionError``
``rvm/time.cpp`` ``_time``  ``Clock`` (the import is gated)       ``ImportError``
``rvm/random.cpp`` ``_random``  ``Random`` for ``urandom`` and    imports; the module level
                           a state seeded from the system          generator is seeded with 0
``rvm/loop.cpp``, ``rvm/uvloop.cpp`` ``EventLoop`` (the import    ``ImportError``
``_loop``, ``asyncio``     of ``_loop`` and ``asyncio`` is
                           gated)
``rvm/loop.cpp`` ``tcp_connect``, ``Network``                     ``PermissionError``
``tcp_listen``
``rvm/threads.cpp`` ``threads.start``  ``Threads``                ``PermissionError``; the VM
                           of a thread inherits the capabilities,
                           the loaders and the limits of the one
                           that started it
``rvm/exec.cpp`` ``exec``, ``eval``,  none: pure computation      --
``compile``
``rvm/library.cpp`` the library directory and  none: part of the  --
the frozen modules             installation
``src/wasm/api.cpp`` ``__native_module__js`` the host registers   --
                           it, never a sandbox
``src/plugin/`` a C++ visitor plugin  none: the VM never loads    --
                           it
==========================  ==================================  ===========================

``exec`` / ``eval`` / ``compile`` compile in the same VM: the code they run has the capabilities
of that VM and no others, so a sandboxed program cannot widen what it may do by compiling.

The library directory and the frozen modules are trusted: they are part of the binary, they are
not gated, and a sandbox may read them (their source is readable through ``importlib`` and the
tracebacks). ``src/plugin/`` is a C++ visitor plugin used by the host at build time: the VM never
loads it, and there is no ``dlopen`` anywhere in ``src/rvm`` (the only ones in the tree are the
Vulkan loaders of ``src/tide/dependencies``, a third party dependency of the graphics code).

``os.environ`` stays gated by ``Environment`` whatever the root is: an empty dict without it,
which the program may fill (``os.environ`` then changes in the VM only).

Tests
-----

``rvm_sandbox_test``: the ``PathScope`` on its own (``..``, absolute paths, trailing slashes, an
empty root), the paths of a scoped VM (``--root=<dir>``: ``open('/etc/passwd')``,
``open('../outside.txt')``, ``os.listdir('..')`` and a symlink inside the root pointing outside
it are ``PermissionError``; a file and a module inside the root are readable), and the audit of
the native modules above. ``rvm_capabilities_test`` keeps the expectations of a VM without a
root: no root means no check.