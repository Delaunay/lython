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

namespace lython {
namespace rvm {

// the directory of the standard library on the disk (see above), empty when there is none;
// looked up once per process
std::string const& default_library_dir();

// a module the VM provides without a file of the program: a native module (builtins.cpp
// `__native_module_<name>`), a frozen one or one of the default library directory; sema binds
// them as modules it does not read (ImportLib::runtime_module)
bool provides_module(std::string const& name);

// the source of a module the VM provides (the frozen modules and the modules of the standard
// library on the disk), false for the native modules (C++ code) and for a module there is none.
// `file` names the module for the diagnostics of sema (the path of the file, `<frozen json>`):
// sema analyses the modules it can read the source of (ImportLib::read_source)
bool module_source(std::string const& name, std::string& code, std::string& file);

// the module is one of the native modules of the VM core
bool is_native_module(std::string const& name);

}  // namespace rvm
}  // namespace lython
