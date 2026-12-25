#include "rvm/loader.h"
#include "rvm/frozen.h"

#include <algorithm>
#include <cstdio>
#include <sys/stat.h>

namespace lython {
namespace rvm {

const char* capability_name(Capability cap) {
    switch (cap) {
    case Capability::FileRead: return "file read";
    case Capability::Output: return "output";
    case Capability::Clock: return "clock";
    case Capability::Random: return "random";
    case Capability::EventLoop: return "event loop";
    case Capability::Environment: return "environment";
    case Capability::Exit: return "exit";
    case Capability::Threads: return "threads";
    case Capability::FileWrite: return "file write";
    case Capability::Input: return "input";
    case Capability::Network: return "network";
    }
    return "?";
}

// Disk
// ----

bool DiskFileSystem::read(std::string const& path, std::string& out) {
    FILE* file = fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return false;
    }
    struct stat info;
    if (fstat(fileno(file), &info) != 0 || S_ISDIR(info.st_mode)) {
        fclose(file);
        return false;
    }
    out.clear();
    char        buffer[4096];
    std::size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        out.append(buffer, n);
    }
    fclose(file);
    return true;
}

bool DiskFileSystem::is_directory(std::string const& path) {
    struct stat info;
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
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
