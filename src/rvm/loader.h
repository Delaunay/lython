#pragma once

// Module loaders: where `import name` finds the source of a module (VM::import).
//
// The VM asks its loaders in order (VM::loaders), the first one finding the module wins; the
// library loaders (Frozen, Library) are asked where the library directory is in sys.path, like
// CPython's standard library (after the script directory), the others for the directories of
// sys.path before it, then after it (VM::import):
//
//   FrozenLoader   the standard library compiled into the binary (frozen.h, LY_EMBED_STDLIB)
//   LibraryLoader  the standard library on the disk (lib/ of the source tree, share/lython/lib
//                  of an install: library.h), trusted like the binary: no capability needed
//   PathLoader     the directories of sys.path in a FileSystem: `dir/a/b.py`, `dir/a/b.ly`,
//                  `dir/a/b/__init__.py` (a package), the directories without __init__.py are
//                  namespace packages (PEP 420)
//
// with two file systems:
//
//   DiskFileSystem    the real disk (needs the FileRead capability)
//   MemoryFileSystem  files held in memory (WebAssembly, tests, compile time VMs)
//
// A loader names the capability it needs (Loader::required): the VM skips the loaders whose
// capability it was not granted, a VM made without FileRead never touches the disk.

#include "rvm/capabilities.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace lython {
namespace rvm {

// the source of a module found by a loader
struct ModuleSource {
    std::string code;
    // the file name of the tracebacks (__file__), `<frozen name>` for the frozen modules
    std::string file;
    bool        is_package = false;
    // the module has no file (__file__ is not set): the frozen modules
    bool        builtin = false;
    // the directory of a package (its __path__), empty for a builtin package
    std::string package_dir;
};

struct Loader {
    virtual ~Loader() = default;

    // the capability the loader needs (none: 0)
    virtual uint32_t required() const { return 0; }

    // the source of the module `name` (dotted), `path` are the directories of sys.path
    virtual bool find(std::string const& name, std::vector<std::string> const& path, ModuleSource& out) = 0;

    // the portions of the namespace package `name` in `path` (directories without __init__.py)
    virtual void namespace_portions(std::string const& name, std::vector<std::string> const& path,
                                    std::vector<std::string>& out) {}

    // the text of a source file (the lines of the tracebacks)
    virtual bool read_source(std::string const& file, std::string& out) { return false; }
};

struct FileSystem {
    virtual ~FileSystem() = default;

    virtual uint32_t required() const { return 0; }
    virtual bool     read(std::string const& path, std::string& out) = 0;
    virtual bool     is_directory(std::string const& path) = 0;
};

struct DiskFileSystem: FileSystem {
    uint32_t required() const override { return uint32_t(Capability::FileRead); }
    bool     read(std::string const& path, std::string& out) override;
    bool     is_directory(std::string const& path) override;
};

// Files in memory: `add("/lib/pkg/__init__.py", code)`. The paths are normalized (`./a//b` is
// `a/b`), a directory exists when a file is below it
struct MemoryFileSystem: FileSystem {
    void add(std::string const& path, std::string const& content);
    bool read(std::string const& path, std::string& out) override;
    bool is_directory(std::string const& path) override;

    static std::string normalize(std::string const& path);

    std::map<std::string, std::string> files;
};

struct FrozenLoader: Loader {
    bool find(std::string const& name, std::vector<std::string> const& path, ModuleSource& out) override;
};

struct PathLoader: Loader {
    PathLoader(std::shared_ptr<FileSystem> fs): fs(std::move(fs)) {}

    uint32_t required() const override { return fs->required(); }
    bool     find(std::string const& name, std::vector<std::string> const& path, ModuleSource& out) override;
    void     namespace_portions(std::string const& name, std::vector<std::string> const& path,
                                std::vector<std::string>& out) override;
    bool     read_source(std::string const& file, std::string& out) override;

    std::shared_ptr<FileSystem> fs;
};

// The standard library directory (library.h): the modules of `dir` only, whatever sys.path is.
// It is part of the installation, like the frozen modules: a VM without FileRead imports them
// too, but it reads no other file through this loader
struct LibraryLoader: Loader {
    LibraryLoader(std::string dir): dir(std::move(dir)) {}

    bool find(std::string const& name, std::vector<std::string> const& path, ModuleSource& out) override;
    void namespace_portions(std::string const& name, std::vector<std::string> const& path,
                            std::vector<std::string>& out) override;
    bool read_source(std::string const& file, std::string& out) override;

    std::string    dir;
    DiskFileSystem disk;
};

// a loader of the sys.path directories of a memory file system
inline std::shared_ptr<PathLoader> memory_loader(std::shared_ptr<MemoryFileSystem> fs) {
    return std::make_shared<PathLoader>(std::move(fs));
}

}  // namespace rvm
}  // namespace lython
