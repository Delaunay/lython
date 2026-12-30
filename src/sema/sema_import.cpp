#if __linux__
#    define __STDC_WANT_LIB_EXT1__   1
#    define __STDC_WANT_SECURE_LIB__ 1
#endif

#include <cstdio>
#include <cstdlib>

#include <filesystem>

#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "utilities/strings.h"

#include "dependencies/formatter.h"

// getenv(name)
// setenv(name, value, override)
// unsetenv(name)

namespace lython {



// a module provided by the runtime (no source for sema): `os.path` is provided when `os` is;
// a namespace package (a directory without __init__.py)
static bool runtime_module(ImportLib* importsys, String const& name) {
    if (importsys->is_runtime_module(StringRef(name)) || importsys->is_namespace_package(StringRef(name))) {
        return true;
    }
    std::size_t dot = name.find('.');
    return dot != String::npos && importsys->is_runtime_module(StringRef(name.substr(0, dot)));
}

// the module `from . import x` names inside a package: `package.x`
static String relative_name(String const& package, String const& name) {
    if (package.empty()) {
        return name;
    }
    return name.empty() ? package : package + "." + name;
}

// a name an import binds: its value is a node of the module read (the Module, the declaration the
// name refers to), not a type of this analysis (BindingEntry::imported)
static void bind_import(Bindings& bindings, StringRef const& name, Node* value, TypeExpr* type) {
    int id = bindings.add(name, value, type);
    bindings.bindings[id].imported = true;
}

TypeExpr* SemanticAnalyser::import(Import* n, int depth) {
    // import datetime, time
    // import math as m
    for (auto& name: n->names) {
        String full     = str(name.name);
        auto*  imported = importsys->importfile(name.name);
        Module* mod     = imported != nullptr ? imported->mod : nullptr;
        // a module being imported (a cycle) exists, its content is unknown
        bool found = mod != nullptr || imported != nullptr || runtime_module(importsys, full);

        if (!found && type_checking_only == 0 && !dynamic_imports) {
            SEMA_ERROR(n, ModuleNotFoundError, name.name);
        }

        // the name is bound even when the module was not found: its uses are not reported again
        // (a module sema cannot read has an unknown content: it is not a module sema can call)
        bool missing = !found;
        if (name.asname.has_value()) {
            bind_import(bindings, name.asname.value(), mod, missing ? nullptr : lython::Module_t());
            continue;
        }

        // `import a.b` binds the package `a`
        std::size_t dot = full.find('.');
        if (dot != String::npos) {
            bind_import(bindings, StringRef(full.substr(0, dot)), nullptr, lython::Module_t());
        } else {
            bind_import(bindings, name.name, mod, missing ? nullptr : lython::Module_t());
        }
    }
    return nullptr;
}

StringRef get_name(ExprNode* target) {
    auto* name = cast<Name>(target);
    if (name == nullptr) {
        return StringRef();
    }

    return name->id;
}

StmtNode* find(Array<StmtNode*> const& body, StringRef const& name) {
    for (auto* stmt: body) {
        switch (stmt->kind) {
        case NodeKind::ClassDef: {
            auto* def = cast<ClassDef>(stmt);
            if (def->name == name) {
                return stmt;
            }
            continue;
        }
        case NodeKind::FunctionDef: {
            auto* def = cast<FunctionDef>(stmt);
            if (def->name == name) {
                return stmt;
            }
            continue;
        }
        case NodeKind::Assign: {
            auto* ass = cast<Assign>(stmt);
            if (get_name(ass->targets[0]) == name) {
                return ass;
            }
            continue;
        }
        case NodeKind::AnnAssign: {
            auto* ann = cast<AnnAssign>(stmt);
            if (get_name(ann->target) == name) {
                return ann;
            }
            continue;
        }
        default: continue;
        }
    }

    return nullptr;
}

TypeExpr* SemanticAnalyser::importfrom(ImportFrom* n, int depth) {
    for (auto& name: n->names) {
        if (str(name.name) == "*" && block_kind() != CodeBlock::Module) {
            SEMA_ERROR(n, SemaSyntaxError, "import * only allowed at module level");
        }
    }

    // relative import (from . import x, from .m import y): the module is read from the package
    // the module being analysed belongs to (`from .base import VALUE` in pkg.sub reads pkg.base)
    if (n->level.has_value() && n->level.value() > 0) {
        String package = module_package;
        // the dots above the package go up: `from ..base import x` in pkg.sub reads pkg.base
        int level = n->level.value();
        while (level > 1 && !package.empty()) {
            std::size_t dot = package.find_last_of('.');
            package         = dot != String::npos ? package.substr(0, dot) : String();
            level--;
        }
        String module = n->module.has_value() ? str(n->module.value()) : String();
        String full   = relative_name(package, module);

        if (package.empty() && type_checking_only == 0 && !dynamic_imports) {
            SEMA_ERROR(n, RelativeImportError, n->level.value());
            bind_unknown(n);
            return nullptr;
        }

        ImportLib::ImportedLib* imported = importsys->importfile(StringRef(full));
        if (imported == nullptr || imported->mod == nullptr) {
            // a module being imported (a cycle) binds its names as unknown, like python's
            // partially initialised module
            if (imported == nullptr && !runtime_module(importsys, full) && type_checking_only == 0 && !dynamic_imports) {
                SEMA_ERROR(n, ModuleNotFoundError, StringRef(full));
            }
            bind_unknown(n);
            return nullptr;
        }
        return bind_imported(imported, n);
    }

    if (!n->module.has_value()) {
        bind_unknown(n);
        return nullptr;
    }

    // from __future__ import annotations (PEP 563): the annotations are strings, never evaluated
    if (str(n->module.value()) == "__future__") {
        // the features of python 3.12
        static const char* const features[] = {"nested_scopes",
                                               "generators",
                                               "division",
                                               "absolute_import",
                                               "with_statement",
                                               "print_function",
                                               "unicode_literals",
                                               "barry_as_FLUFL",
                                               "generator_stop",
                                               "annotations"};
        if (!contains(future_imports, (StmtNode*)n)) {
            SEMA_ERROR(n, SemaSyntaxError, "from __future__ imports must occur at the beginning of the file");
        }
        for (auto& name: n->names) {
            String feature = str(name.name);
            if (feature == "braces") {
                SEMA_ERROR(n, SemaSyntaxError, "not a chance");
            } else if (std::find_if(std::begin(features), std::end(features), [&](const char* f) {
                           return feature == f;
                       }) == std::end(features)) {
                SEMA_ERROR(n, SemaSyntaxError, fmt::format("future feature {} is not defined", feature));
            }
            if (feature == "annotations") {
                lazy_annotations = true;
            }
        }
        // a directive of the compiler (the module itself may be absent)
        bind_unknown(n);
        return nullptr;
    }

    ImportLib::ImportedLib* imported = importsys->importfile(n->module.value());

    if (imported == nullptr || imported->mod == nullptr) {
        // a module being imported (a cycle) binds its names as unknown, like python's partially
        // initialised module
        if (imported == nullptr && !runtime_module(importsys, str(n->module.value())) && type_checking_only == 0 && !dynamic_imports) {
            SEMA_ERROR(n, ModuleNotFoundError, n->module.value());
        }
        bind_unknown(n);
        return nullptr;
    }

    return bind_imported(imported, n);
}

// the names of an import whose module sema does not read are bound with an unknown type
// (`from m import *` binds names sema does not know: the unknown names are not reported)
void SemanticAnalyser::bind_unknown(ImportFrom* n) {
    for (auto& name: n->names) {
        if (str(name.name) == "*") {
            dynamic_names = true;
            continue;
        }
        bind_import(bindings, name.asname.has_value() ? name.asname.value() : name.name, nullptr, nullptr);
    }
}

// the names of `from m import x` of a module sema read: every alias is bound with the value it
// names in the module and the type sema deduced for it. A name sema does not find (a submodule, a
// name bound in a branch or by an import) is unknown
TypeExpr* SemanticAnalyser::bind_imported(ImportLib::ImportedLib* imported, ImportFrom* n) {
    for (auto& name: n->names) {
        StringRef nm = name.name;
        if (str(nm) == "*") {
            // a module of the cache without an analyser: the names it binds are unknown
            if (imported->sema == nullptr) {
                bind_unknown(n);
                continue;
            }
            // from m import *: the public names of the module (the names it binds at its top
            // level, after the builtins); __all__ is not read: more names than python binds
            Bindings const& names = imported->sema->bindings;
            for (std::size_t i = builtin_stub().exported.size(); i < names.bindings.size(); i++) {
                BindingEntry const& entry = names.bindings[i];
                if (str(entry.name).rfind("_", 0) == 0) {
                    continue;
                }
                // the type of a name of the module read is a node of its AST: bind it of this
                // analysis, like the names bound below (see read_type)
                bind_import(bindings, entry.name, entry.value, read_type(entry.type));
            }
            continue;
        }

        StringRef bound = name.asname.has_value() ? name.asname.value() : nm;

        // a module sema could not read (`from missing_xyz import thing`): its names are unknown,
        // their uses are not reported again (the ModuleNotFoundError is the only error). A module
        // sema *did* analyse keeps its own errors and its names are checked here too. `Any` is
        // the marker of builtins.pyi (type_is_any), not the class of lib/typing.py
        if (imported->sema == nullptr || str(nm) == "Any") {
            bind_import(bindings, bound, nullptr, nullptr);
            continue;
        }

        // functions and classes are statements, variables are the targets of assignments;
        // a name sema does not find (a submodule, a name bound in a branch or by an import, a
        // name of a native module sema does not read) is unknown
        StmtNode* value = find(imported->mod->body, nm);
        if (value == nullptr) {
            bind_import(bindings, bound, nullptr, nullptr);
            continue;
        }

        ExprNode* type = nullptr;
        // a module of the cache has no analyser when it was not parsed and analysed here
        // (add_module gives a module the cache does not analyse): its names are unknown
        if (imported->sema != nullptr) {
            if (BindingEntry* entry = imported->sema->bindings.find(nm)) {
                type = entry->type;
            }
        }

        bind_import(bindings, bound, value, read_type(type));
    }

    return nullptr;
}

}  // namespace lython
