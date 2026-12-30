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

        if (mod == nullptr && !runtime_module(importsys, full) && type_checking_only == 0 && !dynamic_imports) {
            SEMA_ERROR(n, ModuleNotFoundError, name.name);
        }

        // the name is bound even when the module was not found: its uses are not reported again
        // (a module sema cannot read has an unknown content: it is not a module sema can call)
        bool missing = mod == nullptr && !runtime_module(importsys, full);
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

    // the names of a module sema cannot read are bound with an unknown type
    // (`from m import *` binds names sema does not know: the unknown names are not reported)
    auto bind_unknown = [&]() {
        for (auto& name: n->names) {
            if (str(name.name) == "*") {
                dynamic_names = true;
                continue;
            }
            bind_import(bindings,
                        name.asname.has_value() ? name.asname.value() : name.name,
                        nullptr,
                        nullptr);
        }
    };

    // relative import (from . import x, from .m import y)
    // TODO: sema does not know the package of the module, the names are not resolved
    if (n->level.has_value() && n->level.value() > 0) {
        bind_unknown();
        return nullptr;
    }

    if (!n->module.has_value()) {
        bind_unknown();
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
        bind_unknown();
        return nullptr;
    }

    ImportLib::ImportedLib* imported = importsys->importfile(n->module.value());

    if (imported == nullptr || imported->mod == nullptr) {
        if (!runtime_module(importsys, str(n->module.value())) && type_checking_only == 0 && !dynamic_imports) {
            SEMA_ERROR(n, ModuleNotFoundError, n->module.value());
        }
        bind_unknown();
        return nullptr;
    }

    for (auto& name: n->names) {
        StringRef nm = name.name;
        if (str(nm) == "*") {
            // a module of the cache without an analyser: the names it binds are unknown
            if (imported->sema == nullptr) {
                bind_unknown();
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
        // sema *did* analyse keeps its own errors and its names are checked here too
        if (imported->sema == nullptr) {
            bind_import(bindings, bound, nullptr, nullptr);
            continue;
        }

        // functions and classes are statements, variables are the targets of assignments;
        // a name sema does not find (a submodule, a name bound in a branch or by an import)
        // is unknown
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
