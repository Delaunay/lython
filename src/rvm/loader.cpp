#include "rvm/loader.h"
#include "rvm/frozen.h"
#include "rvm/vm.h"

#include "os/files.h"

#include <algorithm>
#include <cerrno>

namespace lython {
namespace rvm {

// the names of the capabilities live in rvm/capabilities.cpp (capabilities.h)

// PathScope
// ---------

namespace {

// the parts of a path ('/' between them, files::generic_path makes Windows spellings that way)
std::vector<std::string> split_path(std::string const& path) {
    std::vector<std::string> parts;
    std::size_t              start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find('/', start);
        if (end == std::string::npos) {
            end = path.size();
        }
        std::string part = path.substr(start, end - start);
        if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        start = end + 1;
    }
    return parts;
}

bool is_absolute(std::string const& path) {
    return !path.empty() && (path[0] == '/' || path[0] == '\\');
}

// the path with '/' between its parts, without its trailing ones
std::string trim_trailing(std::string path) {
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) {
        path.pop_back();
    }
    return path;
}

// the path of `link` (a path inside the root) with its symbolic links walked: a link that leaves
// the root makes the whole path leave it, and a link to a file that is not there yet is followed
// too (os.symlink makes one before its target exists). `outside` receives the path of the first
// link of the chain that is not below the root, so the caller can name it in the PermissionError
// it raises
std::string resolve_links(std::string const& link, std::string const& prefix, std::string& outside) {
    std::string current = link;
    for (int depth = 0; depth < 40; depth++) {
        std::string target;
        if (files::readlink(current, target) != 0) {
            return link;  // not a link (or unreadable): the path itself
        }
        // the target of a link is absolute or relative to the directory of the link
        std::string joined = is_absolute(target) ? trim_trailing(target)
                                                 : trim_trailing(current.substr(0, current.rfind('/'))) + "/" + target;
        // the `..` of the target are resolved before the check: `root/a/../b` stays inside
        std::vector<std::string> parts;
        for (std::string const& part: split_path(joined)) {
            if (part == "..") {
                if (!parts.empty()) {
                    parts.pop_back();
                }
            } else {
                parts.push_back(part);
            }
        }
        std::string resolved_target = is_absolute(joined) ? "/" : "";
        for (std::size_t i = 0; i < parts.size(); i++) {
            resolved_target += (i > 0 ? "/" : "") + parts[i];
        }
        if (outside.empty() && resolved_target.compare(0, prefix.size(), prefix) != 0) {
            outside = resolved_target;
        }
        current = joined;
    }
    return link;  // a cycle of links: leave it to the system
}

}  // namespace

bool PathScope::check(std::string const& path, std::string& resolved, std::string* outside) const {
    if (root.empty()) {
        resolved = path;
        return true;
    }

    // the path against the root: a relative path is relative to it, an absolute one is taken as
    // is (python's os.path.join)
    std::string joined = is_absolute(path) ? trim_trailing(path) : trim_trailing(root) + "/" + path;

    // the `..` are resolved before the check: `root/a/../b` stays inside, `root/../b` does not
    std::vector<std::string> parts;
    for (std::string const& part: split_path(joined)) {
        if (part == "..") {
            if (parts.empty()) {
                return false;  // above the root: there is no part to pop
            }
            parts.pop_back();
        } else {
            parts.push_back(part);
        }
    }

    std::string base = is_absolute(joined) ? "/" : "";
    for (std::size_t i = 0; i < parts.size(); i++) {
        base += (i > 0 ? "/" : "") + parts[i];
    }
    if (base.empty()) {
        base = "/";
    }

    // the resolved path is the root itself or a path below it (`/rooted` is not `/root`)
    std::string prefix = trim_trailing(root);
    if (prefix.empty()) {
        prefix = "/";
    }
    if (base.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    if (base.size() > prefix.size() && base[prefix.size()] != '/' && base[prefix.size()] != '\\') {
        return false;
    }

    // a link inside the root that points outside it takes the path outside it too: the path is
    // refused, and `outside` names the path the link leads to (the PermissionError names the link
    // the program asked for, as python names the path of a call that failed)
    std::string leaves;
    resolved = resolve_links(base, prefix, leaves);
    if (outside != nullptr) {
        *outside = leaves;
    }
    return leaves.empty();
}

void PathScope::require(VM& vm, std::string const& path, std::string& resolved, TValue filename) const {
    std::string outside;
    if (!check(path, resolved, &outside)) {
        vm.raise_os_error(EACCES, filename);
    }
}

// Disk
// ----

bool DiskFileSystem::read(std::string const& path, std::string& out) {
    std::string scoped;
    if (scope != nullptr && !scope->check(path, scoped)) {
        return false;  // outside the root of the sandbox: the module is not there
    }
    std::string const& file = scope != nullptr ? scoped : path;
    files::Stat info;
    if (files::stat(file, info) != 0 || files::is_directory(info.mode)) {
        return false;
    }
    return files::read_file(file, out) == 0;
}

bool DiskFileSystem::is_directory(std::string const& path) {
    std::string scoped;
    if (scope != nullptr && !scope->check(path, scoped)) {
        return false;
    }
    files::Stat info;
    return files::stat(scope != nullptr ? scoped : path, info) == 0 && files::is_directory(info.mode);
}

// Memory
// ------

std::string MemoryFileSystem::normalize(std::string const& path) {
    std::vector<std::string> parts;
    std::size_t              start = 0;
    while (start <= path.size()) {
        std::size_t end  = std::min(path.find('/', start), path.size());
        std::string part = path.substr(start, end - start);
        if (part == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        start = end + 1;
    }
    std::string result = !path.empty() && path[0] == '/' ? "/" : "";
    for (std::size_t i = 0; i < parts.size(); i++) {
        result += (i > 0 ? "/" : "") + parts[i];
    }
    return result;
}

void MemoryFileSystem::add(std::string const& path, std::string const& content) { files[normalize(path)] = content; }

bool MemoryFileSystem::read(std::string const& path, std::string& out) {
    auto found = files.find(normalize(path));
    if (found == files.end()) {
        return false;
    }
    out = found->second;
    return true;
}

bool MemoryFileSystem::is_directory(std::string const& path) {
    std::string dir = normalize(path);
    if (dir.empty() || dir == "/") {
        return true;
    }
    std::string prefix = dir + "/";
    auto        it     = files.lower_bound(prefix);
    return it != files.end() && it->first.compare(0, prefix.size(), prefix) == 0;
}

// Frozen modules
// --------------

bool FrozenLoader::find(std::string const& name, std::vector<std::string> const&, ModuleSource& out) {
    FrozenModule const* frozen = find_frozen(name);
    if (frozen == nullptr) {
        return false;
    }
    out.code       = frozen->source;
    out.file       = "<frozen " + name + ">";
    out.is_package = frozen->is_package;
    out.builtin    = true;
    return true;
}

// sys.path
// --------

static std::string dirname(std::string const& path) {
    std::size_t pos = path.find_last_of('/');
    return pos == std::string::npos ? "." : path.substr(0, pos);
}

static std::string relative_path(std::string const& name) {
    std::string relative = name;
    std::replace(relative.begin(), relative.end(), '.', '/');
    return relative;
}

bool PathLoader::find(std::string const& name, std::vector<std::string> const& path, ModuleSource& out) {
    std::string relative = relative_path(name);
    for (std::string const& dir: path) {
        for (const char* suffix: {".py", ".ly", "/__init__.py"}) {
            std::string candidate = dir + "/" + relative + suffix;
            if (fs->read(candidate, out.code)) {
                out.file       = candidate;
                out.is_package = suffix[0] == '/';
                out.builtin    = false;
                if (out.is_package) {
                    out.package_dir = dirname(candidate);
                }
                return true;
            }
        }
    }
    return false;
}

void PathLoader::namespace_portions(std::string const& name, std::vector<std::string> const& path,
                                    std::vector<std::string>& out) {
    std::string relative = relative_path(name);
    for (std::string const& dir: path) {
        std::string portion = dir + "/" + relative;
        if (std::find(out.begin(), out.end(), portion) == out.end() && fs->is_directory(portion)) {
            out.push_back(portion);
        }
    }
}

bool PathLoader::read_source(std::string const& file, std::string& out) { return fs->read(file, out); }

// The standard library
// --------------------

bool LibraryLoader::find(std::string const& name, std::vector<std::string> const&, ModuleSource& out) {
    PathLoader lookup(std::shared_ptr<FileSystem>(&disk, [](FileSystem*) {}));
    return lookup.find(name, {dir}, out);
}

void LibraryLoader::namespace_portions(std::string const& name, std::vector<std::string> const&,
                                       std::vector<std::string>& out) {
    PathLoader lookup(std::shared_ptr<FileSystem>(&disk, [](FileSystem*) {}));
    lookup.namespace_portions(name, {dir}, out);
}

bool LibraryLoader::read_source(std::string const& file, std::string& out) {
    // the files of the library only (the tracebacks through its modules)
    std::string prefix = dir + "/";
    if (file.compare(0, prefix.size(), prefix) != 0 || file.find("/../") != std::string::npos) {
        return false;
    }
    return disk.read(file, out);
}

}  // namespace rvm
}  // namespace lython
