#pragma once

// The standard library compiled into the binary (CMake option LY_EMBED_STDLIB, ON for
// WebAssembly which has no disk): the files of lib/ embedded at build time (scripts/embed_python.py
// generates the table, empty without the option) and compiled to bytecode by the VM that first
// imports them (VM::import, FrozenLoader), each VM has its own module objects.
// Python code goes in lib/ as real .py files, never in C++ strings. See library.h for the
// library on the disk.

#include "rvm/library.h"  // provides_module

#include <cstddef>
#include <string>

namespace lython {
namespace rvm {

struct FrozenModule {
    char const* name;
    char const* source;
    bool        is_package;
};

// the frozen module `name` (a dotted name for a submodule), null when there is none
FrozenModule const* find_frozen(std::string const& name);

// the table generated from lib/ (frozen_modules.cpp in the build directory)
extern FrozenModule const frozen_modules[];
extern std::size_t const  frozen_module_count;

}  // namespace rvm
}  // namespace lython
