#pragma once

//
// The AST as a JSON document (python's json module through src/json), for the tools that refer
// to nodes across calls: TIDE, the MCP server, the wasm bundle. See docs/ast.rst.
//
// One object per node:
//
//   {"id": 3, "kind": "Name",
//    "range": {"lineno": 1, "col_offset": 0, "end_lineno": 1, "end_col_offset": 1},
//    "type": "int",
//    "fields": {"id": "x", "ctx": "Store"}}
//
// `id` is the stable id of the node (Node::id, 0 for a node made after the parse), `kind` the
// NodeKind name, `range` its location (null members when unknown), `type` the type sema gave it
// (a Name, a FunctionDef: written only when it has one) and `fields` its members by name: a node,
// an array, a scalar or an object for the members that are not nodes (an Arg, a Keyword, ...).
// The members only the passes use (sema, lowering) are not written.
//
// The import reads that document back into a tree (import_node, import_module, import_json,
// import_module_json below): every node it makes belongs to the root it was given.
//
// The kinds the import reads are the kinds a program of one module holds: the expressions, every
// statement the parser makes (a def, a class, a loop, a `with`, a `try`, an `import`, a `match`,
// an inline `a; b`, a `type X[T] = ...`), the patterns of a `match`, the helpers (an Arg, a
// Keyword, an Alias, a WithItem, an ExceptHandler, a MatchCase, a Decorator, a Docstring, a
// TypeParam), the type expressions sema makes (a DictType, an ArrayType, a SetType, a TupleType,
// an Arrow, a ClassType, a BuiltinType, a TypeVarType) and the modules of an interactive session
// (Interactive, Expression, FunctionType). The kinds that are left raise an AstJsonError naming
// the kind: the kinds the VM makes.
//
// The patterns are read by the member that holds one (read_pattern): a document that holds a
// pattern where no pattern is read is an AstJsonError naming the kind. import_node<T> makes the
// node of the document of a kind the caller names (import_node<MatchSequence>), which is how a
// tool reads a fragment of a document.
//
// A member that holds one node holds one of the family of that member (an expression, a
// statement, a comment): a document that holds a node of another family there is an AstJsonError
// naming the member and its kind, never a node of the wrong type read into the tree.
//

#include <memory>
#include <stdexcept>
#include <string>

#include "ast/nodes.h"
#include "json/json.h"

namespace lython {

// the node and everything under it as a JSON object (null for nullptr)
json::Value ast_json(Node const* node);

// the JSON text of the node and everything under it
std::string ast_to_json(Node const* node, json::Format const& format = json::Format());

// the import
// ----------

// What the import cannot read: a kind it does not know, a member of the wrong type, a value it
// has no encoding for, a member it never read. The message names the kind and the member.
//
// Not `ImportError`: sema has one of that name (a `from x import y` that names nothing), and a
// tool that reads a document and analyses a module includes both headers.
struct AstJsonError: public std::runtime_error {
    explicit AstJsonError(std::string message): std::runtime_error(std::move(message)) {}
    // the messages are built with fmtstr, which returns a lython::String
    explicit AstJsonError(String const& message): std::runtime_error(text(message)) {}
    // a message written by hand
    explicit AstJsonError(char const* message): std::runtime_error(std::string(message)) {}

  private:
    static std::string text(String const& message) {
        return std::string(message.data(), message.size());
    }
};

// What the import does with the document.
struct ImportOptions {
    // the ids of the document are the ids of the nodes: the import opens the sequence of
    // NodeIds (as Parser::parse_module does) and gives every node the id the document holds.
    // false: no node is numbered, they keep id 0 (a node made outside of a parse), and the
    // sequence of the thread is left alone.
    bool assign_ids = true;
    // the `type` member of a node (the type sema gave it, printed text) is read back as a Name
    // node holding that text. Lossy: a printed type is not a type expression, and the sema types
    // of the imported tree are not filled in. false: the member is ignored.
    bool import_types = false;
};

// the node of the document, made under `root` (every node of the tree is a child of `root`, the
// document is a tree: the export never writes a node twice). The nodes are owned by the GC tree
// of `root`, they live as long as it does.
//
// The template above is the node of a kind the caller names (`import_node<MatchSequence>`): a
// pattern is not read through the entry point below (a pattern is read by the member that holds
// one, read_pattern), so a tool that reads a fragment of a document names the kind it reads
//
// `into` is the tree the document is read into, for the documents that hold a reference to a node
// of a tree (the `def` of a ClassType and of a TypeVarType is the name and the id of the
// definition the type belongs to): the import looks the definition up in the tree of `into`, so
// the type holds the definition of that tree and not a copy of it. Null: a reference the document
// holds is an AstJsonError, a fragment of a document holds no definition to refer to
template <typename T>
T* import_node(Node* root, json::Value const& value, ImportOptions const& options = {},
               Node* into = nullptr);

Node* import_node(Node* root, json::Value const& value, ImportOptions const& options = {},
                  Node* into = nullptr);

// the module of the document, made with `new` like the module of Parser::parse_module: the caller
// owns it and deletes it (its children go with it). A document the import does not read throws and
// the module it made is freed with the partial tree under it: nothing leaks
//
// The module is made under the root the import owns, so the unique_ptr is the module itself and
// deleting it frees the tree. To read a document into a module the caller already owns, use
// import_module_into below: that one returns no unique_ptr
std::unique_ptr<Module> import_module(json::Value const& value,
                                     ImportOptions const& options = {});

// the same, the document is read into a module of the tree the caller already owns: the module
// `into` is the module of the document (its `body` is the body of the document) and the import
// takes no ownership of it -- the caller keeps owning that module and deletes it, as it owns every
// tree. The nodes the document makes are read into it, so the old body of `into` goes with the
// tree when the caller deletes it.
//
// It is for the documents that hold a reference to a node of a tree (the `def` of a ClassType and
// of a TypeVarType is the name and the id of the definition the type belongs to): the import looks
// the definition up in the tree of `into`, so the type holds the definition of that tree and not a
// copy of it. The pointer the function returns is `into`: it is not owned by the import and no
// unique_ptr is handed back, so there is nothing to release and nothing to delete twice
Module* import_module_into(json::Value const& value, Module* into,
                           ImportOptions const& options = {});

// the same, the document is the JSON text of it
Node*                   import_json(Node* root, std::string_view text,
                                    ImportOptions const& options = {});
std::unique_ptr<Module> import_module_json(std::string_view text,
                                           ImportOptions const& options = {});
Module*                 import_module_into_json(std::string_view text, Module* into,
                                                ImportOptions const& options = {});

}  // namespace lython