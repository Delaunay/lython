#pragma once

// The standard library: the modules written in python (lib/ of the source tree, CPython stdlib
// ports: typing, json, re, os, io, asyncio, dataclasses...) are optional. The VM core (the
// builtins, sys and the native modules: math, types, gc, _weakref, _loop, threads...) runs the
// programs that do not import them; `import json` without the library is a ModuleNotFoundError.
//
// The VM finds the library (VM::VM, LibraryLoader):
//
//   1. compiled into the binary (LY_EMBED_STDLIB=ON, the default of WebAssembly: frozen.h)
//   2. on the disk, the first directory that exists of
//        $LYTHONHOME/lib, $LYTHONHOME/share/lython/lib   (LYTHONHOME set: nothing else)
//        <dir of the executable>/lib                     (an unpacked release archive)
//        <dir of the executable>/../share/lython/lib     (an install: cmake --install)
//        <source tree>/lib                               (a build tree, LY_LIBRARY_DIR)
//
// Hosts choose another directory, or none, with VM::set_library (`lython rvm --stdlib <dir>`,
// `--no-stdlib`).

#include <string>
#include <vector>

namespace lython {
namespace rvm {

// the directory of the standard library on the disk (see above), empty when there is none;
// looked up once per process
std::string const& default_library_dir();

// a module the VM provides without a file of the program: a native module (builtins.cpp
// `__native_module_<name>`), a frozen one or one of the default library directory; sema binds
// them as modules it does not read (ImportLib::runtime_module)
bool provides_module(std::string const& name);

// the module is one of the native modules of the VM core
bool is_native_module(std::string const& name);

// the names of the native modules of the VM core, in the order of library.cpp (the single list:
// the factories registered as `__native_module_<name>` in builtins.cpp / weakref.cpp, the ones
// of the comptime builders). `comptime` is among them: a lython only module (docs/comptime.rst)
// the VM registers for its own compile time code, not a module of the python standard library.
// The tests check the list against the factories the VM registers (tests/rvm_library_test.cpp).
std::vector<std::string> const& native_module_names();

}  // namespace rvm
}  // namespace lython
