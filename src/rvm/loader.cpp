#include "rvm/loader.h"
#include "rvm/frozen.h"
#include "rvm/vm.h"

#include "os/files.h"

#include <algorithm>
#include <cerrno>
#include <filesystem>

namespace lython {
namespace rvm {

// the names of the capabilities live in rvm/capabilities.cpp (capabilities.h)

// PathScope
// ---------

namespace {

// the path with '/' between its parts. files::generic_path is the identity on POSIX ('\\' is a
// character of a name there) and turns '\\' into '/' on Windows, so a Windows spelling
// (`..\..\secret.txt`, `sub\\..\\x`) is split into its parts here too instead of passing the
// check as one component the system then resolves outside the root
std::string generic(std::string const& path) {
    return files::generic_path(path);
}

// the parts of a path ('/' between them, files::generic_path makes Windows spellings that way)
std::vector<std::string> split_path(std::string const& path) {
    std::vector<std::string> parts;
    std::size_t              start = 0;
    std::string const& text = generic(path);
    while (start <= text.size()) {
        std::size_t end = text.find('/', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string part = text.substr(start, end - start);
        if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        start = end + 1;
    }
    return parts;
}

// the parts of a path without the ones that are empty or '.' ('..' stays: a link target may hold
// one, and the `..` are resolved where the path is walked)
std::vector<std::string> split_parts(std::string const& path) {
    std::vector<std::string> parts;
    for (std::string const& part: split_path(path)) {
        if (part != "..") {
            parts.push_back(part);
        }
    }
    return parts;
}

// an absolute path: '/' (or '\\' on Windows), a UNC share ('//server/share'), a Windows drive
// ('C:/dir', 'C:\\dir'). The drive and the share are absolute wherever the path is spelled, so a
// relative path of a sandbox cannot hide one
bool is_absolute(std::string const& path) {
    std::string const& text = generic(path);
    if (text.empty()) {
        return false;
    }
    if (text[0] == '/' || text[0] == '\\') {
        return true;
    }
    return text.size() >= 3 && ((text[0] >= 'A' && text[0] <= 'Z') || (text[0] >= 'a' && text[0] <= 'z')) &&
           text[1] == ':' && (text[2] == '/' || text[2] == '\\');
}

// the separator that starts an absolute path: '' for a relative one, '/' for an absolute POSIX
// one, the drive of a Windows path ('C:/dir' -> 'C:')
std::string absolute_prefix(std::string const& path) {
    std::string const& text = generic(path);
    if (text.empty() || (text[0] != '/' && text[0] != '\\')) {
        return "";
    }
    if (text.size() >= 3 && text[1] == ':') {
        return text.substr(0, 2);  // 'C:'
    }
    return "/";
}

// the path with '/' between its parts, without its trailing ones
std::string trim_trailing(std::string path) {
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) {
        path.pop_back();
    }
    return path;
}

// does `path` start with the directory `prefix` (a component boundary: `/rooted` is not `/root`)?
bool below(std::string const& path, std::string const& prefix) {
    if (path.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    return path.size() == prefix.size() || path[prefix.size()] == '/';
}

// the path with '/' between its parts and its trailing ones taken out
std::string normalise(std::string const& path) {
    return trim_trailing(generic(path));
}

// `parts` joined with '/', under `prefix` when it is not empty ('/': an absolute path, 'C:': the
// drive of a Windows one)
std::string join_parts(std::string const& prefix, std::vector<std::string> const& parts) {
    std::string joined = prefix;
    for (std::size_t i = 0; i < parts.size(); i++) {
        joined += (joined.empty() || joined.back() == '/' ? "" : "/") + parts[i];
    }
    if (joined.empty()) {
        joined = prefix;
    }
    if (!prefix.empty() && joined.size() == prefix.size()) {
        joined += "/";
    }
    return joined;
}

// `path` with the `..` of its parts resolved, lexically (the disk is not read): `root/a/../b`
// stays inside, `root/../b` leaves it. An empty path is '.'; a relative path with a `..` that
// leaves it comes back empty (the caller refuses it)
std::string collapse(std::string const& path) {
    std::string prefix = absolute_prefix(path);
    std::vector<std::string> parts;
    for (std::string const& part: split_path(path)) {
        if (part == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
        } else {
            parts.push_back(part);
        }
    }
    if (prefix.empty() && parts.empty() && split_path(path).size() != 0) {
        return "";  // a relative path whose `..` left its start
    }
    return join_parts(prefix, parts);
}

// the directory of `path` ('' for a path with no parent)
std::string parent_dir(std::string const& path) {
    std::size_t at = path.rfind('/');
    if (at == std::string::npos) {
        return "";
    }
    if (at == 0) {
        return "/";
    }
    return path.substr(0, at);
}

// the path of `link` (a path inside the root) with every component's symbolic links walked: a
// link that leaves the root takes the whole path outside it, and a link to what is not there yet
// is followed too (os.symlink makes one before its target exists).
//
// The path is walked one component at a time: `root/linkdir/f.txt` with `linkdir` a link to a
// directory outside the root is refused on its second component, as `root/leak.txt` (a link to a
// file outside) is on its last one. A link is spliced in place of the component it is: its
// target is absolute, or relative to the directory of the link, and the `..` of the result are
// resolved before the next component is read. The walk stops at 40 hops (a cycle of links is left
// to the system) and at the first component that is not a link.
//
// `outside` receives the path of the first component whose link leaves the root: the link itself
// when the link is inside the root and its target is not (the PermissionError then names the link
// the program asked for and what it leads to), the target when the link is outside the root.
// The filename of the error stays the path the program gave, as python names the path of a call
// that failed.
std::string resolve_links(std::string const& path, std::string const& root, std::string& outside) {
    std::string current = path;
    for (int depth = 0; depth < 40; depth++) {
        std::vector<std::string> parts = split_parts(current);
        std::string prefix            = absolute_prefix(current);
        bool        escaped           = false;
        bool        walked            = false;
        for (std::size_t i = 0; i < parts.size(); i++) {
            std::string component = join_parts(prefix, std::vector<std::string>(parts.begin(), parts.begin() + i + 1));
            std::string target;
            if (files::readlink(component, target) != 0) {
                continue;  // not a link (or unreadable): the next component
            }
            walked = true;
            // the target of a link is absolute or relative to the directory of the link
            std::string joined = is_absolute(target) ? collapse(target)
                                                     : collapse(parent_dir(component) + "/" + target);
            if (!below(joined, root)) {
                escaped = true;
                if (outside.empty()) {
                    outside = joined;
                }
                break;
            }
            // the link is inside the root and its target is not: the path the program asked for
            // names the link, so the PermissionError names it too (`leak.txt` -> `/outside/x`,
            // not `linkdir/f.txt` -> `/outside/f.txt`)
            if (outside.empty() && joined != component) {
                outside = component;
            }
            // the link is spliced in place of its component and the rest of the path goes on after
            // it: `linkdir/f.txt` with `linkdir` -> `/outside/dir` is `/outside/dir/f.txt`
            std::vector<std::string> spliced = split_parts(joined);
            spliced.insert(spliced.end(), parts.begin() + i + 1, parts.end());
            prefix = absolute_prefix(joined);
            parts  = spliced;
            i      = static_cast<int>(spliced.size()) - 1;  // the rest is walked again
        }
        if (escaped) {
            break;
        }
        if (!walked) {
            break;  // no link in the path: the lexical one is the real one
        }
        current = join_parts(prefix, parts);
    }
    return current;
}

}  // namespace

std::string PathScope::canonical(std::string const& directory) {
    if (directory.empty()) {
        return directory;
    }
    // the absolute path of the directory with its symbolic links resolved: a root given through a
    // link, as a relative path or with a `.` or a `..` in it is stored as the one path the
    // program's paths are compared against
    std::error_code error;
    std::filesystem::path canonical = std::filesystem::canonical(directory, error);
    if (error) {
        return normalise(directory);  // not a directory that exists: the path as the host wrote it
    }
    return normalise(canonical.u8string());
}

bool PathScope::check(std::string const& path, std::string& resolved, std::string* outside) const {
    if (root.empty()) {
        resolved = path;
        return true;
    }

    // the path against the root: a relative path is relative to it, an absolute one is taken as
    // is (python's os.path.join)
    std::string joined = is_absolute(path) ? normalise(path) : normalise(root + "/" + path);

    // the `..` are resolved before the check: `root/a/../b` stays inside, `root/../b` does not
    std::string base = collapse(joined);
    if (base.empty()) {
        return false;  // above the root: there is no part to pop
    }

    // the resolved path is the root itself or a path below it (`/rooted` is not `/root`)
    if (!below(base, root)) {
        return false;
    }

    // a link inside the root that points outside it takes the path outside it too: the path is
    // refused, and `outside` names the path the link leads to (the PermissionError names the link
    // the program asked for, as python names the path of a call that failed)
    std::string leaves;
    resolved = resolve_links(base, root, leaves);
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
