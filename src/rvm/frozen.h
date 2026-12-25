#pragma once

// The stdlib modules written in python: the files of src/rvm/lib, embedded into the binary at
// build time (scripts/embed_python.py generates the table) and compiled to bytecode by the VM
// that first imports them (VM::import), each VM has its own module objects.
// Python code goes in src/rvm/lib as real .py files, never in C++ strings.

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

// the source of the frozen module `name` (a native module built on python code: abc, asyncio)
char const* frozen_source(std::string const& name);

// a module the VM provides without a file: a frozen module or a native one (builtins.cpp
// `__native_module_<name>`); sema binds them as modules it cannot read (ImportLib::runtime_module)
bool provides_module(std::string const& name);

// the table generated from src/rvm/lib (frozen_modules.cpp in the build directory)
extern FrozenModule const frozen_modules[];
extern std::size_t const  frozen_module_count;

}  // namespace rvm
}  // namespace lython
