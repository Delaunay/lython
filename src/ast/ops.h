#ifndef LYTHON_OPS_HEADER
#define LYTHON_OPS_HEADER

#include "complexity.h"
#include "nodes.h"
#include <iostream>

namespace lython {

int  get_precedence(Node const* node);
void set_context(Node* n, ExprContext ctx);

// Typecheck/Equality
bool equal(Node* a, Node* b);
bool equal(ExprNode* a, ExprNode* b);
bool equal(Pattern* a, Pattern* b);
bool equal(StmtNode* a, StmtNode* b);
bool equal(ModNode* a, ModNode* b);

std::ostream& operator<<(std::ostream& out, Node const& obj);
std::ostream& operator<<(std::ostream& out, ExprNode const& obj);
std::ostream& operator<<(std::ostream& out, Pattern const& obj);
std::ostream& operator<<(std::ostream& out, StmtNode const& obj);
std::ostream& operator<<(std::ostream& out, ModNode const& obj);
std::ostream& operator<<(std::ostream& out, VMNode const& obj);

// print the code of a node; unlike operator<< (`...`) a node nested too deeply throws
// RecursionDepthError
void print(Node const* obj, std::ostream& out);
void print(ExprNode const* obj, std::ostream& out);
void print(Pattern const* obj, std::ostream& out);
void print(StmtNode const* obj, std::ostream& out);
void print(ModNode const* obj, std::ostream& out);
// print() with the string literals written like python's repr() (python's ast unparsing)
void unparse(ExprNode const* obj, std::ostream& out);


// should not need those
// String str(ExprNode const* obj);
// String str(Node const* obj);

bool has_circle(ExprNode const* obj);
bool has_circle(Pattern const* obj);
bool has_circle(StmtNode const* obj);
bool has_circle(ModNode const* obj);

// Cyclomatic (McCabe) complexity of every function of a module (src/ast/complexity.h):
// one record per FunctionDef, per nested function, per method and per lambda, with the
// qualified name, the location, the complexity, the length and the rank.
// The pass knows nothing of the CLI: `lython complexity` prints the records, a lint rule
// could turn them into a warning.

StmtNode* getattr(StmtNode* obj, String const& attr, ExprNode*& type);
bool      hasattr(StmtNode* obj, String const& attr);


}  // namespace lython

#endif