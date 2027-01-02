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
  the root: ``/etc/passwd`` with a root of ``/tmp/root`` is refused). A Windows drive path
  (``C:/dir``) and a UNC share (``//server/share``) are absolute wherever they are spelled
* the ``..`` are resolved first, so ``root/a/../b`` stays inside and ``root/../b`` does not. A
  Windows spelling (``..\..\secret.txt``) is split into its components by
  ``files::generic_path`` before the check
* every component of the path is walked (``files::readlink``), not only its last one: a link
  inside the root to a file outside it is refused, and so is a link to a *directory* outside it
  used in the middle of the path (``open('linkdir/f.txt')`` with ``linkdir`` a link to
  ``/outside``). A link to what does not exist yet is followed too (``os.symlink`` makes one
  before its target exists), and the chain of links is walked up to 40 hops. The
  ``PermissionError`` names the link and what it leads to
* the root is canonicalized when the scope is made (``PathScope::canonical``): a root given as a
  relative path, with a ``.`` or a ``..`` in it, or through a symbolic link is stored as the
  absolute path of the directory it names, so the paths of the program are compared against one
  spelling of it
* an empty root is no check at all: the paths reach the host as they are (the behaviour of a VM
  the host did not scope)

The refusal is python's: ``PermissionError``, the ``OSError(EACCES)`` of ``VM::raise_os_error``.
Every native that takes a path and reaches the disk goes through it (``check_path`` in
``src/rvm/os.cpp``): ``getcwd``, ``listdir``, ``stat``, ``lstat``, ``readlink``, ``chmod``,
``utime``, ``access``, ``symlink``, ``link``, ``mkdir``, ``rmdir``, ``unlink`` / ``remove``,
``rename`` / ``replace``, ``open``, and with them the ``open()`` builtin of ``lib/io.py`` (it
calls ``os.open``). ``os.getcwd()`` reports the root when one is set, so a program sees the
directory it works in and not the working directory of the host process.

``os.fspath`` is the one native that is *not* checked: it never touches the disk, and every
function of ``os.path`` goes through it (``lib/posixpath.py``), so refusing an outside path there
would break ``os.path.join('/etc', 'x')`` and ``os.path.basename('/etc/passwd')`` (python returns
them). The call that reaches the disk is the one that is refused.

A thread of a scoped program is scoped the same way: the ``ThreadJob`` of ``rvm/threads.cpp``
carries ``VM::scope`` to the VM of the thread, so a thread reads the root and no other, and
``os.getcwd()`` in it reports the root.

The root is a directory of the host the program runs in: a check made on the path before the
system call cannot close the race with another process that swaps a component of it for a link
between the check and the call (filed as e39dced71d9d; the fix is ``openat`` /
``RESOLVE_BENEATH``). A root a sandbox runs against must not be writable by other processes while
the run is going.

The imports of ``sys.path`` go through the same scope (``DiskFileSystem`` applies it in ``read``
and ``is_directory``), so ``import`` finds the modules of the root only. The standard library is
the exception: the library directory (``LibraryLoader``) and the frozen modules are part of the
installation, like the binary, and stay readable whatever the root is (``src/rvm/library.h``).

A sandbox with a root keeps ``_os``: its paths are the ones of the root. Without a root a sandbox
still refuses ``_os`` and ``threads`` by default (their factory is taken out of ``builtins``, so
``import <name>`` raises a ``ModuleNotFoundError`` like a module that is not there).

What touches the host, and its gate
-----------------------------------

The audit of every native that reaches outside the VM, and the gate that stops it.

.. list-table::
   :header-rows: 1
   :widths: 28 34 38

   * - native
     - gate
     - without the gate
   * - ``rvm/os.cpp`` (``getcwd``, ``listdir``, ``stat``, ``lstat``, ``readlink``, ``chmod``,
       ``utime``, ``access``, ``symlink``, ``link``, ``mkdir``, ``rmdir``, ``unlink``,
       ``rename``, ``open``)
     - ``FileRead`` to read, ``FileWrite`` to write, ``Environment`` for ``environ`` /
       ``putenv``, ``Input`` for ``read(0)``, ``Output`` for ``write(1)`` / ``write(2)``,
       plus the root above
     - ``PermissionError`` (a missing capability, a path outside the root)
   * - ``rvm/sys.cpp`` ``sys.exit``
     - ``Exit``
     - ``PermissionError``
   * - ``rvm/sys.cpp`` ``sys.argv``, ``sys.executable``
     - ``Environment``
     - ``['']`` / ``''``
   * - ``rvm/sys.cpp`` ``sys.stdin``
     - ``Input``
     - ``PermissionError``
   * - ``rvm/time.cpp`` ``_time``
     - ``Clock`` (the import is gated, ``VM::import``)
     - ``ImportError``
   * - ``rvm/random.cpp`` ``_random``
     - ``Random`` for ``urandom`` and a state seeded from the system
     - imports; the module level generator is seeded with 0, ``urandom`` is a
       ``PermissionError``
   * - ``rvm/loop.cpp``, ``rvm/uvloop.cpp`` ``_loop``, ``asyncio``
     - ``EventLoop`` (the import of ``_loop`` and ``asyncio`` is gated)
     - ``ImportError``
   * - ``rvm/loop.cpp`` ``tcp_connect``, ``tcp_listen``
     - ``Network``
     - ``PermissionError``
   * - ``rvm/threads.cpp`` ``threads.start``
     - ``Threads``
     - ``PermissionError``; the VM of a thread inherits the capabilities, the loaders, the
       limits and the root of the one that started it
   * - ``rvm/exec.cpp`` ``exec``, ``eval``, ``compile``
     - none: pure computation
     - the code it runs has the capabilities of the VM it compiles in
   * - ``rvm/library.cpp`` the library directory and the frozen modules
     - none: part of the installation
     - a sandbox may read them (their source is readable through ``importlib`` and the
       tracebacks)
   * - ``src/wasm/api.cpp`` ``__native_module__js``
     - the host registers it, never a sandbox
     - a sandbox never has the module
   * - ``src/plugin/`` a C++ visitor plugin
     - none: the VM never loads it
     - --

``RVM_sandbox_native_module_audit`` (``tests/rvm_sandbox_test.cpp``) holds the same audit as a
table of its own: every name of ``rvm::native_module_names()`` (``src/rvm/library.cpp``) has an
entry saying what it does under ``Capabilities::none()`` and no root (``Pure``: it imports and
runs; ``Import``: the import is refused; ``Denied``: the sandbox refuses the module; ``Call``: it
imports and one named call is a ``PermissionError``). A native module that is not in the table
fails the test, and so does one whose gate was taken away.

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

``rvm_sandbox_test``: the ``PathScope`` on its own (``..``, absolute paths, a drive path, trailing
slashes, an empty root, the canonicalized root), the paths of a scoped VM (``--root=<dir>``:
``open('/etc/passwd')``, ``open('../outside.txt')``, ``os.listdir('..')``, ``os.mkdir`` and
``os.rename`` outside it, a symlink inside the root pointing outside it, a link to a directory
outside it used in the middle of a path (``open('linkdir/f.txt')``, ``import linkdir``) and the
root of a thread are ``PermissionError`` or not found; a file and a module inside the root are
readable; ``os.fspath`` / ``os.path`` are not scoped), and the audit of the native modules above.
``rvm_capabilities_test`` keeps the expectations of a VM without a root: no root means no check.