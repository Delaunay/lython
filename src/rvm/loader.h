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
//
// A sandbox scopes the disk with a PathScope (below): the paths of the file system are resolved
// against its root, a symbolic link that takes a path outside it is refused, and a link that stays
// inside it is followed. The library directory (LibraryLoader) is part of the installation, like
// the frozen modules: it stays readable whatever the root is.

#include "rvm/capabilities.h"
#include "rvm/value.h"

#include <cerrno>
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

// The directory a sandboxed VM may read (rvm/os.cpp, VM::sandbox: `--root=<dir>`).
//
// An empty root is no check at all: the paths reach the host as they are (the behaviour of a VM
// the host did not scope, `lython rvm` without --sandbox). With a root, every path is resolved
// against it (a relative path is relative to the root, an absolute one is taken as is) and its
// symbolic links are walked one component at a time with files::readlink, so a link inside the
// root to a file outside it, or to a directory outside it used as a middle component of the path,
// is caught even when what it names does not exist yet. A link that stays inside the root is
// followed: the program may use a link it made, and `os.unlink` takes out the link and not what
// it names. The `..` are resolved the way the system resolves them, after the component before
// them was checked, and a chain of more than 40 links is refused instead of being handed to the
// system with one of its links still in it.
//
// The last component of a path is the path the program asked for: it is spliced in place of the
// component it is when it is a link, as the system does, so os.stat('leak.txt') reports what the
// link names and os.unlink('leak.txt') takes the file it names out. Every component but the last
// is walked, so a link outside the root cannot be reached through it.
//
// The root is canonicalized when the scope is made (PathScope::canonical): a root given as a
// relative path, with a `.` or a `..` in it, or through a symbolic link is stored as the absolute
// path of the directory it names, so the paths of the program are compared against one spelling
// of it.
//
// The refusal is python's: PermissionError, the OSError(EACCES) of VM::raise_os_error.
struct PathScope {
    std::string root;

    // empty root: no check
    PathScope() = default;
    explicit PathScope(std::string directory): root(canonical(directory)) {}
    // the root is set: every path is checked
    bool enabled() const { return !root.empty(); }

    // the absolute path of `directory` with its symbolic links resolved (files::canonical).
    // A root that is not an existing directory is returned as it was given (generic_path): the
    // check then works on the path as the host wrote it
    static std::string canonical(std::string const& directory);

    // the path resolved against the root, written to `resolved` (the path as given when there is
    // no root): the path with every symbolic link of it resolved, the one the system reaches with
    // it. False when the path leaves the root: the caller raises the PermissionError. `outside`
    // receives what the path leads to when a symbolic link of it is not below the root (the
    // second filename of the PermissionError), null to ignore it.
    bool check(std::string const& path, std::string& resolved, std::string* outside = nullptr) const;

    // whether `path` has a parent: a name (`inlink`) has none, a path (`dir/inlink`, `/inlink`)
    // has one. A name is relative to the root of the sandbox like every other path; the empty path
    // has none, and the caller raises the ENOENT of python for it (`os.stat('')` is a
    // FileNotFoundError) instead of asking for a check that has nothing to resolve
    static bool has_parent(std::string const& path);

    // check and raise: PermissionError(EACCES) through VM::raise_os_error when the path leaves
    // the root, `filename` names it in the message
    void require(VM& vm, std::string const& path, std::string& resolved, TValue filename) const;
};

struct DiskFileSystem: FileSystem {
    // the directory the paths are resolved against (empty: the real disk as it is)
    std::shared_ptr<PathScope> scope;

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
