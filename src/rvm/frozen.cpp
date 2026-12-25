//
// The registry of the stdlib modules written in python (frozen.h)
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

// immutable data: shared by every VM
static FrozenModule const frozen_modules[] = {
    {"functools", frozen_functools, false},
    {"enum", frozen_enum, false},
    {"time", frozen_time, false},
    {"string", frozen_string, false},
    {"random", frozen_random, false},
    {"dataclasses", frozen_dataclasses, false},
    {"collections.abc", frozen_collections_abc, false},
    {"collections", frozen_collections, true},
    {"_collections_abc", frozen__collections_abc, false},
    {"keyword", frozen_keyword, false},
    {"weakref", frozen_weakref, false},
    {"_weakrefset", frozen__weakrefset, false},
    {"bisect", frozen_bisect, false},
    {"heapq", frozen_heapq, false},
    {"copy", frozen_copy, false},
    {"operator", frozen_operator, false},
    {"itertools", frozen_itertools, false},
    {"json", frozen_json, true},
    {"json.decoder", frozen_json_decoder, false},
    {"json.encoder", frozen_json_encoder, false},
    {"json.scanner", frozen_json_scanner, false},
    {"typing", frozen_typing, false},
    {"re", frozen_re, true},
    {"re._constants", frozen_re_constants, false},
    {"os", frozen_os, false},
    {"posixpath", frozen_posixpath, false},
    {"genericpath", frozen_genericpath, false},
    {"stat", frozen_stat, false},
    {"io", frozen_io, false},
    {"codecs", frozen_codecs, false},
    {"inspect", frozen_inspect, false},
    {"shutil", frozen_shutil, false},
    {"tempfile", frozen_tempfile, false},
    {"pathlib", frozen_pathlib, false},
    {"ntpath", frozen_ntpath, false},
    {"linecache", frozen_linecache, false},
    {"pprint", frozen_pprint, false},
    {"textwrap", frozen_textwrap, false},
    {"glob", frozen_glob, false},
    {"fnmatch", frozen_fnmatch, false},
    {"warnings", frozen_warnings, false},
    {"contextlib", frozen_contextlib, false},
    {"__future__", frozen___future__, false},
};

FrozenModule const* find_frozen(std::string const& name) {
    for (FrozenModule const& mod: frozen_modules) {
        if (name == mod.name) {
            return &mod;
        }
    }
    return nullptr;
}

// the factories registered as `__native_module_<name>` in builtins.cpp
static const char* const native_modules[] = {
    "math",  "types", "abc",   "asyncio", "_loop",   "_random",   "_time",   "_os",
    "errno", "_json", "_typing", "_regex", "threads", "importlib", "sys", "builtins",
    "_weakref", "gc", "atexit",
};

bool provides_module(std::string const& name) {
    for (const char* native: native_modules) {
        if (name == native) {
            return true;
        }
    }
    return find_frozen(name) != nullptr;
}

}  // namespace rvm
}  // namespace lython
