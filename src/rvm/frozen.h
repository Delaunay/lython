#pragma once

// The stdlib modules written in python: their source is compiled into the binary and compiled to
// bytecode by the VM that first imports them (VM::import), each VM has its own module objects.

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

// a module the VM provides without a file: a frozen module or a native one (builtins.cpp
// `__native_module_<name>`); sema binds them as modules it cannot read (ImportLib::runtime_module)
bool provides_module(std::string const& name);

// the sources (frozen_<module>.cpp)
extern char const* const frozen_functools;
extern char const* const frozen_enum;
extern char const* const frozen_time;
extern char const* const frozen_string;
extern char const* const frozen_random;
extern char const* const frozen_dataclasses;
extern char const* const frozen_collections_abc;
extern char const* const frozen_collections;
extern char const* const frozen__collections_abc;
extern char const* const frozen_keyword;
extern char const* const frozen_weakref;
extern char const* const frozen__weakrefset;
extern char const* const frozen_bisect;
extern char const* const frozen_heapq;
extern char const* const frozen_copy;
extern char const* const frozen_operator;
extern char const* const frozen_itertools;
extern char const* const frozen_json;
extern char const* const frozen_json_decoder;
extern char const* const frozen_json_encoder;
extern char const* const frozen_json_scanner;
extern char const* const frozen_typing;
extern char const* const frozen_re;
extern char const* const frozen_re_constants;
extern char const* const frozen_os;
extern char const* const frozen_posixpath;
extern char const* const frozen_genericpath;
extern char const* const frozen_stat;
extern char const* const frozen_io;
extern char const* const frozen_codecs;
extern char const* const frozen_inspect;
extern char const* const frozen_shutil;
extern char const* const frozen_tempfile;
extern char const* const frozen_pathlib;
extern char const* const frozen_ntpath;
extern char const* const frozen_linecache;
extern char const* const frozen_pprint;
extern char const* const frozen_textwrap;
extern char const* const frozen_glob;
extern char const* const frozen_fnmatch;
extern char const* const frozen_warnings;
extern char const* const frozen_contextlib;
extern char const* const frozen___future__;

}  // namespace rvm
}  // namespace lython
