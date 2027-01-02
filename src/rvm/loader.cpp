#include "rvm/loader.h"
#include "rvm/frozen.h"
#include "rvm/vm.h"

#include "os/files.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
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

// a path that ends on a separator: `root/linkdir/` asks for the directory the link names, and the
// kernel resolves that separator through the link (the last component is walked too)
bool ends_with_separator(std::string const& path) {
    std::string const& text = generic(path);
    return !text.empty() && (text.back() == '/' || text.back() == '\\');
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

// the parts of a path with its `..` resolved the way the system resolves them: a `..` pops the
// component before it, and it does so *after* that component was checked, so a `..` of a link
// target goes through the link it follows (`A -> B/../x` with `B` a link to the root is
// `parent/x`, not `root/x`). The result keeps no `..` and no empty component
std::vector<std::string> lex_parts(std::vector<std::string> const& parts) {
    std::vector<std::string> out;
    for (std::string const& part: parts) {
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            if (!out.empty()) {
                out.pop_back();
            }
        } else {
            out.push_back(part);
        }
    }
    return out;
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

// the path with '/' between its parts and its trailing ones taken out, `..` resolved the way the
// system resolves them (lex_parts). A path that is not below the root keeps its leading `..`:
// `outside/../x` is `../x`, the parent of the root, and not `x`, a path of the root
std::string normalise(std::string const& path) {
    return join_parts(absolute_prefix(path), lex_parts(split_path(path)));
}

// whether `path` is the root or below it: the components of the path are the components of the
// root, or the root's and some more. A path with no component is the root itself
bool is_within(std::string const& path, std::string const& root) {
    if (root.empty()) {
        return true;
    }
    std::vector<std::string> parts = lex_parts(split_path(path));
    std::vector<std::string> below = lex_parts(split_path(root));
    if (parts.size() < below.size()) {
        return false;
    }
    for (std::size_t i = 0; i < below.size(); i++) {
        if (parts[i] != below[i]) {
            return false;
        }
    }
    return true;
}

// how deep the symbolic links of a path are walked before the path is refused: a chain of more
// links than this (a loop of links, or a chain of 41 links to a file outside the root) is not
// resolved, and the kernel would then follow the link the walk stopped at
constexpr int MAX_LINK_DEPTH = 40;

// the result of the walk: the path with every symbolic link of it resolved, the path the system
// would reach with it (`resolved`, the one the native hands to the system), the path the program
// asked for when a symbolic link took it outside the root (`leaves`, the filename of the
// PermissionError) or empty, and `ok` when the walk resolved the path (false: it left the root,
// or it ran out of links)
struct Resolved {
    bool                      ok = false;
    std::string               resolved;
    std::string               leaves;
    std::vector<std::string> parts;
};

// the path `path` with every component's symbolic links walked, one component at a time:
// `root/linkdir/f.txt` with `linkdir` a link to a directory outside the root is refused on its
// second component, as `root/leak.txt` (a link to a file outside) is on its last one. A link is
// spliced in place of the component it is: its target is absolute, or relative to the directory
// of the link, and the target is then walked component by component too, so a `..` of a target
// pops the component the link replaced and not the one the target is spelled under. The walk
// stops at MAX_LINK_DEPTH links: a chain of more links than that (a loop, or a chain to a file
// outside the root) is refused instead of being handed to the system with one of its links still
// in it.
//
// `leaves` is the path the program asked for when a link took it outside the root: the PermissionError
// then names the path of the call and what it leads to.
Resolved walk_links(std::string const& path, std::string const& root) {
    Resolved out;
    std::vector<std::string> parts = lex_parts(split_path(path));
    std::vector<std::string> done;  // the components resolved so far
    std::string              prefix = absolute_prefix(path);
    // the components that are walked for their links: every one but the last, which is the path
    // the caller asked for and is spliced in place when it is a link. A path with no component is
    // walked as far as it goes
    std::size_t last = parts.empty() ? 0 : parts.size() - 1;
    // the last component is walked when the path ends on a separator: `root/linkdir/` asks for the
    // directory the link names, and the kernel resolves that separator through the link
    bool walk_last = !parts.empty() && ends_with_separator(generic(path));
    int         hops = 0;
    std::size_t i    = 0;
    while (i < parts.size()) {
        std::vector<std::string> walked_parts = done;
        walked_parts.push_back(parts[i]);
        std::string component = join_parts(prefix, walked_parts);
        std::string target;
        // every component but the last is walked, and so is the last one when the path ends on a
        // separator: the last one is the path the caller asked for, which is spliced in place when
        // it is a link and left alone when it is not
        if (i >= last && !walk_last || files::readlink(component, target) != 0) {
            done.push_back(parts[i]);
            i++;
            continue;
        }
        if (++hops > MAX_LINK_DEPTH) {
            return out;  // a chain of more than MAX_LINK_DEPTH links: refused, not handed to the system
        }
        // the directory of the link: the components walked before it, joined with the prefix of
        // the path (`/root/linkdir` and not `root/linkdir`, so a relative target is resolved the
        // same way as the path itself). The link itself is not in it: the target of a link is
        // relative to the directory the link is in
        std::string dir_of_link = join_parts(prefix, std::vector<std::string>(done.begin(), done.begin() + i));
        // the target of a link is absolute, or relative to the directory of the link. It is
        // spliced in place of the component it is and its components are walked the same way the
        // components of the path are, each against the directory it is spelled under: `A -> B/x`
        // with `B` a link walks `B/x`, a chain of links inside a target is resolved, and one that
        // leaves the root is caught by the check below. A `..` of a target pops the component
        // before it, so `A -> B/../x` with `B` a link to the root is `parent/x` and not `root/x`
        std::vector<std::string> spliced = lex_parts(split_path(target));
        for (std::size_t k = 0; k < spliced.size(); k++) {
            std::string step_path = join_parts(dir_of_link, std::vector<std::string>(spliced.begin(),
                                                                                 spliced.begin() + k + 1));
            std::string next;
            if (files::readlink(step_path, next) != 0) {
                continue;  // not a link: the next component of the target
            }
            if (++hops > MAX_LINK_DEPTH) {
                return out;  // a chain of more than MAX_LINK_DEPTH links: refused
            }
            std::vector<std::string> head(spliced.begin(), spliced.begin() + k);
            std::vector<std::string> tail(spliced.begin() + k + 1, spliced.end());
            std::vector<std::string> target_parts = split_path(is_absolute(next) ? next : step_path + "/" + next);
            head.insert(head.end(), target_parts.begin(), target_parts.end());
            head.insert(head.end(), tail.begin(), tail.end());
            spliced = lex_parts(head);
            k = 0;
        }
        for (std::string const& part : spliced) {
            if (part == "..") {
                if (!done.empty()) {
                    done.pop_back();
                } else if (is_absolute(path)) {
                    // the root is at the top: there is nothing above it
                } else {
                    return out;
                }
            } else if (!part.empty() && part != ".") {
                done.push_back(part);
            }
        }
    }
    out.ok = true;
    out.resolved = join_parts(prefix, done);
    out.parts = done;
    if (!out.resolved.empty() && out.resolved.back() == '/') {
        out.resolved.pop_back();
    }
    // a path that left the root is named by the path the program asked for and by what it leads to
    if (!is_within(out.resolved, root)) {
        out.ok = false;
        out.leaves = out.resolved;
    }
    return out;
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
    // the trailing separator of a root is not part of its name: `/tmp/root/` is `/tmp/root`
    return normalise(trim_trailing(canonical.u8string()));
}

bool PathScope::check(std::string const& path, std::string& resolved, std::string* outside) const {
    if (root.empty()) {
        resolved = path;
        return true;
    }

    // the path against the root: a relative path is relative to it, an absolute one is taken as
    // is (python's os.path.join)
    std::string joined = is_absolute(path) ? path : root + "/" + path;
    Resolved walked = walk_links(joined, root);
    resolved        = walked.resolved;
    if (outside != nullptr) {
        *outside = walked.leaves;
    }
    return walked.ok;
}

bool PathScope::has_parent(std::string const& path) {
    std::string const& text = generic(path);
    return text.find('/') != std::string::npos;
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
