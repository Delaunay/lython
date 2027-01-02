#ifndef LYTHON_SEMA_ERROR_HEADER
#define LYTHON_SEMA_ERROR_HEADER

#include <ostream>

#include "ast/nodes.h"
#include "diagnostics.h"
#include "printer/error_printer.h"
#include "sema/builtin.h"

namespace lython {

struct SemaError {};

StmtNode* get_parent_stmt(Node* node);

struct SemaException: public LythonException {
    ExprNode* expr = nullptr;
    StmtNode* stmt = nullptr;

    // the stable code of the problem ("E-name-undefined"), the class sets its own default
    // (`NameError` names its node `code`, python does: it sets `SemaException::code`)
    String code;

    // the locations that explain the diagnostic ("first declared here"): the record carries
    // them, the text printer prints the message alone
    Array<RelatedLocation> related;

    // the diagnostic of an error: the code of the class, its message, the file of the lexer
    // ("<input>" without one), the range of the node it points at
    Diagnostic diagnostic(String const& file = "<input>") const;

    SemaException(ExprNode* expr): expr(expr), stmt(get_parent_stmt(expr)), cached_message("") {}

    SemaException(StmtNode* stmt, std::string const& msg): stmt(stmt), cached_message(msg) {}

    SemaException(std::string const& msg): cached_message(msg) {}

    SemaException(): cached_message("") {}

    virtual const char* what() const LY_NOEXCEPT override final {
        generate_message();
        return cached_message.c_str();
    }

    void generate_message() const {
        if (cached_message.size() > 0) {
            return;
        }

        cached_message = message();
    }

    void set_node(Node* node) {
        if (node && node->family() == NodeFamily::Expression) {
            set_expr((ExprNode*)node);
        }

        if (node && node->family() == NodeFamily::Statement) {
            set_stmt((StmtNode*)node);
        }
    }

    void set_expr(ExprNode* expression) {
        expr = expression;
        stmt = get_parent_stmt(expr);
    }

    void set_stmt(StmtNode* statement) { stmt = statement; }

    virtual std::string message() const = 0;

    mutable std::string cached_message;
};

/*
 *
 * Examples
 * --------
 * >>> class Name:
 * ...     x = 1
 * ...
 * >>> a = Name()
 * >>> a.n
 * Traceback (most recent call last):
 *   File "<stdin>", line 1, in <module>
 * AttributeError: 'Name' object has no attribute 'n'
 */
struct AttributeError: public SemaException {
    AttributeError(ClassDef* obj, StringRef attr):
        obj(obj), attr(attr)  //
    {
        code = "E-attr-undefined";
    }

    // builtin types (no ClassDef): the message is complete
    AttributeError(std::string const& msg): SemaException(msg), obj(nullptr) {
        code = "E-attr-undefined";
    }

    std::string message() const override;

    static std::string message(String const& name, String const& attr);

    ClassDef* obj;
    StringRef attr;
};

/*
 * Examples
 * --------
 * >>> x
 * Traceback (most recent call last):
 *   File "<stdin>", line 1, in <module>
 * NameError: name 'x' is not defined
 */
struct NameError: public SemaException {
    NameError(Node* node, StringRef name): code(node), name(name) {
        SemaException::code = "E-name-undefined";
    }

    std::string message() const override;

    Node*     code;
    StringRef name;
};

/*
 * Statements that are syntactically valid but not allowed where they are
 *
 * Examples
 * --------
 * >>> break
 *   File "<stdin>", line 1
 * SyntaxError: 'break' outside loop
 */
struct SemaSyntaxError: public SemaException {
    SemaSyntaxError(std::string const& msg): SemaException("SyntaxError: " + msg) {
        code = "E-syntax";
    }

    std::string message() const override { return cached_message; }
};

// the module is nested too deeply to be analysed (python fails to compile it)
struct RecursionError: public SemaException {
    RecursionError(std::string const& msg): SemaException("RecursionError: " + msg) {
        code = "E-recursion";
    }

    std::string message() const override { return cached_message; }
};

/*
 * Examples
 * --------
 * >>> a, b = 1, 2, 3
 * Traceback (most recent call last):
 *   File "<stdin>", line 1, in <module>
 * ValueError: too many values to unpack (expected 2)
 */
struct ValueError: public SemaException {
    ValueError(std::string const& msg): SemaException("ValueError: " + msg) {
        code = "E-value-unpack";
    }

    std::string message() const override { return cached_message; }
};

/*
 * Examples
 * --------
 * >>> (1, 2)[2]
 * Traceback (most recent call last):
 *   File "<stdin>", line 1, in <module>
 * IndexError: tuple index out of range
 */
struct IndexError: public SemaException {
    IndexError(std::string const& msg): SemaException("IndexError: " + msg) {
        code = "E-index-out-of-range";
    }

    std::string message() const override { return cached_message; }
};

/*
 * Examples
 * --------
 * >>> x = 1
 * >>> x(1)
 * Traceback (most recent call last):
 *  File "<stdin>", line 1, in <module>
 * TypeError: 'int' object is not callable
 *
 */
struct TypeError: public SemaException {
    // the message only: the code of the kind of type error it reports ("E-type-not-callable").
    // The code is a `std::string`: the messages are built with fmt, they are not lython Strings
    TypeError(std::string const& msg, std::string const& code = "E-type-incompatible"):
        SemaException(msg)  //
    {
        this->code = code;
    }
    TypeError(String const& msg, std::string const& code = "E-type-incompatible"):
        TypeError(std::string(msg.c_str()), code)  //
    {}
    TypeError(const char* msg, std::string const& code = "E-type-incompatible"):
        TypeError(std::string(msg), code)  //
    {}

    TypeError(ExprNode*           lhs,
              TypeExpr*           lhs_t,
              ExprNode*           rhs,
              TypeExpr*           rhs_t,
              CodeLocation const& loc): lhs_v(lhs), lhs_t(lhs_t), rhs_v(rhs), rhs_t(rhs_t) {
        code = "E-type-incompatible";
    }

    std::string message() const override;

    static std::string
    message(String const& lhs_v, String const& lhs_t, String const& rhs_v, String const& rhs_t);

    // Source code info
    ExprNode* lhs_v = nullptr;
    TypeExpr* lhs_t = nullptr;
    ExprNode* rhs_v = nullptr;
    TypeExpr* rhs_t = nullptr;
};

/*
 * A name has one type in its scope: the first binding fixes it, a later binding of another
 * type is an error (`Any` opts out).
 *
 * Examples
 * --------
 * >>> x: int = 1
 * >>> x: str = "s"
 * TypeError: 'x' redeclared as str, was int at line 1
 *
 * >>> x = 1
 * >>> x = "s"
 * TypeError: 'x' is int, it cannot be a str; annotate it Any to allow both
 */
struct RedeclaredName: public SemaException {
    // `annotated`: the new binding is an annotation of its own (`x: str`), the name is
    // *redeclared*; otherwise a value of another type is assigned to it
    RedeclaredName(StringRef    name,
                   TypeExpr*    old_t,
                   TypeExpr*    new_t,
                   Node*        first,
                   bool         annotated):
        name(name), old_t(old_t), new_t(new_t), first(first), annotated(annotated) {
        // the code of the report: the "one name, one type" rule is lython's own (level
        // LythonOnly, docs/mode.rst), so an annotation that redeclares a name is
        // `E-lython-redeclared`; the other type diagnostics keep their own code
        code = annotated ? "E-lython-redeclared" : "E-type-incompatible";
        // the first declaration of the name (`x` of `x: i32 = 1`): the node sema bound for its
        // first binding. A node that has no location of its own (a value sema built, the target
        // of a binding it rewrote) is not a location a reader can be pointed at
        if (first != nullptr && DiagnosticRange::attributes(first) != nullptr &&
            DiagnosticRange::of(first).lineno > 0) {
            related.push_back({"first declared here", DiagnosticRange::of(first)});
        }
    }

    std::string message() const override;

    static std::string
    message(String const& name, String const& old_t, String const& new_t, int lineno, bool annotated);

    StringRef name;
    TypeExpr* old_t     = nullptr;
    TypeExpr* new_t     = nullptr;
    // the first binding of the name in its scope: the declaration the message points at
    Node*     first     = nullptr;
    bool      annotated = false;
};

struct UnsupportedOperand: public SemaException {
    UnsupportedOperand(String const& str, TypeExpr* lhs_t, TypeExpr* rhs_t):
        operand(str), lhs_t(lhs_t), rhs_t(rhs_t)  //
    {
        code = "E-type-unsupported-operand";
    }

    std::string message() const override;

    static std::string message(String const& op, String const& lhs_t, String const& rhs_t);

    String    operand;
    TypeExpr* lhs_t = nullptr;
    TypeExpr* rhs_t = nullptr;
};

struct RecursiveDefinition: public SemaException {
    RecursiveDefinition(String const& str, ExprNode* fun, ClassDef* cls):
        msg(str), fun(fun), cls(cls)  //
    {
        code = "E-definition-recursive";
    }

    std::string message() const override;

    static std::string message(ExprNode const* lhs_t, ClassDef const* rhs_t);

    String    msg;
    ExprNode* fun = nullptr;
    ClassDef* cls = nullptr;
};

struct ModuleNotFoundError: public SemaException {
    ModuleNotFoundError(StringRef const& mod): module(mod) { code = "E-import-module-not-found"; }

    std::string message() const override;

    static std::string message(String const& module);

    StringRef module;
};

struct ImportError: public SemaException {
    ImportError(StringRef const& mod, StringRef const& name):
        module(mod), name(name)  //
    {
        code = "E-import-name-not-found";
    }

    std::string message() const override;

    static std::string message(String const& module, String const& name);

    StringRef module;
    StringRef name;
};

// a relative import outside a package (`from .m import x` in a script)
struct RelativeImportError: public SemaException {
    RelativeImportError(int level): level(level) {}

    std::string message() const override {
        return "ImportError: attempted relative import with no known parent package";
    }

    int level;
};

struct SemaErrorPrinter: public BaseErrorPrinter {
    SemaErrorPrinter(std::ostream& out, AbstractLexer* lexer = nullptr):
        BaseErrorPrinter(out, lexer)  //
    {}

    // the file of the diagnostic of an error: the name of the lexer, "<input>" without one
    static String filename(AbstractLexer* lexer);

    void print(Diagnostic const& diag);

    void print(SemaException const& err);
};

}  // namespace lython

#endif
