#include "ast_json.h"

#include <sstream>

#include "ast/ops.h"
#include "diagnostics_json.h"

namespace lython {

namespace {

// the node as the printer writes it
json::Value printed(Node const* node) {
    std::stringstream ss;
    print(node, ss);
    return json::Value(ss.str());
}

// a member: a node, an AST helper (an Arg, a Keyword, ...) or a scalar
json::Value to_json(json::Value const& value) { return value; }
json::Value to_json(Node const* node) { return ast_json(node); }
json::Value to_json(bool value) { return json::Value(value); }
json::Value to_json(int value) { return json::Value(value); }
json::Value to_json(String const& value) {
    return json::Value(std::string(value.data(), value.size()));
}
json::Value to_json(StringRef value) { return to_json(str(value)); }
json::Value to_json(Arg const& arg);
json::Value to_json(Arguments const& args);
json::Value to_json(Keyword const& keyword);
json::Value to_json(Alias const& alias);
json::Value to_json(Comprehension const& comp);
json::Value to_json(WithItem const& item);
json::Value to_json(ExceptHandler const& handler);
json::Value to_json(MatchCase const& match_case);
json::Value to_json(Decorator const& decorator);
json::Value to_json(Docstring const& docstring);
json::Value to_json(TypeParam const& param);
json::Value to_json(JoinedStr::Part const& part);

// the operators by the name operator<< gives them ("Add", "Eq", "USub", "and")
template <typename Op>
json::Value op_json(Op op) {
    std::stringstream ss;
    ss << op;
    return json::Value(ss.str());
}
json::Value to_json(BinaryOperator op) { return op_json(op); }
json::Value to_json(BoolOperator op) { return op_json(op); }
json::Value to_json(UnaryOperator op) { return op_json(op); }
json::Value to_json(CmpOperator op) { return op_json(op); }

json::Value to_json(ExprContext ctx) {
    switch (ctx) {
    case ExprContext::Load: return json::Value("Load");
    case ExprContext::Store: return json::Value("Store");
    case ExprContext::LoadStore: return json::Value("LoadStore");
    case ExprContext::Del: return json::Value("Del");
    }
    return json::Value();
}

// `!s`, `!r`, `!a`: the letter, null without a conversion
json::Value to_json(ConversionKind conversion) {
    if (conversion == ConversionKind::None) {
        return json::Value();
    }
    return json::Value(std::string(1, char(conversion)));
}

template <typename T>
json::Value to_json(Optional<T> const& value) {
    return value.has_value() ? to_json(value.value()) : json::Value();
}

template <typename T>
json::Value to_json(Array<T> const& values) {
    json::Array out;
    for (T const& value: values) {
        out.push_back(to_json(value));
    }
    return json::Value(std::move(out));
}

// the members of a node or of a helper, in the order they are added
struct Fields {
    json::Object members;

    template <typename T>
    Fields& operator()(char const* name, T const& value) {
        members.emplace_back(name, to_json(value));
        return *this;
    }

    // a helper with a location gets a "range" member before its fields
    static Fields located(CommonAttributes const& attributes) {
        Fields fields;
        fields.members.emplace_back("range", range_json(DiagnosticRange::of(&attributes)));
        return fields;
    }

    json::Value value() { return json::Value(std::move(members)); }
};

json::Value to_json(Arg const& arg) {
    return Fields::located(arg)("arg", arg.arg)("annotation", arg.annotation)(
                                   "type_comment", arg.type_comment)
        .value();
}

json::Value to_json(Arguments const& args) {
    return Fields()("posonlyargs", args.posonlyargs)("args", args.args)("vararg", args.vararg)(
               "kwonlyargs", args.kwonlyargs)("kw_defaults", args.kw_defaults)("kwarg", args.kwarg)(
               "defaults", args.defaults)("comments", args.comments)
        .value();
}

json::Value to_json(Keyword const& keyword) {
    return Fields::located(keyword)("arg", keyword.arg)("value", keyword.value).value();
}

json::Value to_json(Alias const& alias) {
    return Fields::located(alias)("name", alias.name)("asname", alias.asname).value();
}

json::Value to_json(Comprehension const& comp) {
    return Fields::located(comp)("target", comp.target)("iter", comp.iter)("ifs", comp.ifs)(
                                    "is_async", comp.is_async != 0)
        .value();
}

json::Value to_json(WithItem const& item) {
    return Fields::located(item)("context_expr", item.context_expr)("optional_vars",
                                                                    item.optional_vars)
        .value();
}

json::Value to_json(ExceptHandler const& handler) {
    return Fields::located(handler)("type", handler.type)("name", handler.name)(
                                       "body", handler.body)("comment", handler.comment)
        .value();
}

json::Value to_json(MatchCase const& match_case) {
    return Fields::located(match_case)("pattern", match_case.pattern)("guard", match_case.guard)(
                                          "body", match_case.body)("comment", match_case.comment)
        .value();
}

json::Value to_json(Decorator const& decorator) {
    return Fields()("expr", decorator.expr)("comment", decorator.comment).value();
}

json::Value to_json(Docstring const& docstring) {
    return Fields()("docstring", docstring.docstring)("source", docstring.source)(
               "comment", docstring.comment)
        .value();
}

json::Value to_json(TypeParam const& param) {
    char const* kind = "TypeVar";
    switch (param.kind) {
    case TypeParam::TypeVar: break;
    case TypeParam::TypeVarTuple: kind = "TypeVarTuple"; break;
    case TypeParam::ParamSpec: kind = "ParamSpec"; break;
    }
    return Fields()("name", param.name)("kind", String(kind))("bound", param.bound).value();
}

json::Value to_json(JoinedStr::Part const& part) {
    return Fields()("fstring", part.fstring)("prefix", part.prefix)("quote", part.quote).value();
}

// the fields of each kind of node: the members the parser fills, by their C++ name (python's ast
// names where there is one). The members of sema and of the lowering are not written.
void fields(Fields& f, Module const* n) { f("body", n->body)("docstring", n->docstring); }
void fields(Fields& f, Interactive const* n) { f("body", n->body); }
void fields(Fields& f, Expression const* n) { f("body", n->body); }
void fields(Fields& f, FunctionType const* n) { f("argtypes", n->argtypes)("returns", n->returns); }

void fields(Fields& f, BoolOp const* n) { f("op", n->op)("values", n->values); }
void fields(Fields& f, NamedExpr const* n) { f("target", n->target)("value", n->value); }
void fields(Fields& f, BinOp const* n) { f("left", n->left)("op", n->op)("right", n->right); }
void fields(Fields& f, UnaryOp const* n) { f("op", n->op)("operand", n->operand); }
void fields(Fields& f, Lambda const* n) { f("args", n->args)("body", n->body); }
void fields(Fields& f, IfExp const* n) { f("test", n->test)("body", n->body)("orelse", n->orelse); }
void fields(Fields& f, DictExpr const* n) {
    f("keys", n->keys)("values", n->values)("comments", n->comments);
}
void fields(Fields& f, SetExpr const* n) { f("elts", n->elts)("comments", n->comments); }
void fields(Fields& f, ListComp const* n) { f("elt", n->elt)("generators", n->generators); }
void fields(Fields& f, GeneratorExp const* n) { f("elt", n->elt)("generators", n->generators); }
void fields(Fields& f, SetComp const* n) { f("elt", n->elt)("generators", n->generators); }
void fields(Fields& f, DictComp const* n) {
    f("key", n->key)("value", n->value)("generators", n->generators);
}
void fields(Fields& f, Await const* n) { f("value", n->value); }
void fields(Fields& f, Yield const* n) { f("value", n->value)("parenthesized", n->parenthesized); }
void fields(Fields& f, YieldFrom const* n) {
    f("value", n->value)("parenthesized", n->parenthesized);
}
void fields(Fields& f, Compare const* n) {
    f("left", n->left)("ops", n->ops)("comparators", n->comparators);
}
void fields(Fields& f, Call const* n) {
    f("func", n->func)("args", n->args)("varargs", n->varargs)("keywords", n->keywords)(
        "comments", n->comments);
}
void fields(Fields& f, JoinedStr const* n) {
    f("values", n->values)("prefix", n->prefix)("quote", n->quote)("parts", n->parts);
}
void fields(Fields& f, FormattedValue const* n) {
    f("value", n->value)("conversion", n->conversion)("format_spec", n->format_spec)(
        "debug_text", n->debug_text)("implicit_conversion", n->implicit_conversion);
}
// the literal as written (Constant::source), or as the printer writes it when it was not parsed
void fields(Fields& f, Constant const* n) { f("value", printed(n))("kind", n->kind); }
void fields(Fields& f, Placeholder const* n) { f("expr", n->expr); }
void fields(Fields& f, Attribute const* n) {
    f("value", n->value)("attr", n->attr)("ctx", n->ctx);
}
void fields(Fields& f, Subscript const* n) {
    f("value", n->value)("slice", n->slice)("ctx", n->ctx);
}
void fields(Fields& f, Starred const* n) { f("value", n->value)("ctx", n->ctx); }
void fields(Fields& f, Name const* n) { f("id", n->id)("ctx", n->ctx); }
void fields(Fields& f, ListExpr const* n) {
    f("elts", n->elts)("ctx", n->ctx)("comments", n->comments);
}
void fields(Fields& f, TupleExpr const* n) {
    f("elts", n->elts)("ctx", n->ctx)("comments", n->comments);
}
void fields(Fields& f, Slice const* n) {
    f("lower", n->lower)("upper", n->upper)("step", n->step);
}
void fields(Fields& f, Comment const* n) {
    f("comment", n->comment)("element", int(n->element))("own_line", n->own_line);
}
void fields(Fields& f, XML const* n) {
    f("tag", n->tag)("attributes", n->attributes)("children", n->children)(
        "self_closing", n->self_closing);
}
// the type expressions: sema makes them, the parser does not
void fields(Fields& f, DictType const* n) { f("key", n->key)("value", n->value); }
void fields(Fields& f, ArrayType const* n) { f("value", n->value); }
void fields(Fields& f, SetType const* n) { f("value", n->value); }
void fields(Fields& f, TupleType const* n) { f("types", n->types); }
void fields(Fields& f, Arrow const* n) { f("args", n->args)("returns", n->returns); }
void fields(Fields& f, ClassType const* n) {
    f("name", n->def != nullptr ? n->def->name : StringRef());
}
void fields(Fields& f, BuiltinType const* n) { f("name", n->name); }
// a type variable (PEP 695): sema makes it, the parser does not
void fields(Fields& f, TypeVarType const* n) { f("name", n->name); }
void fields(Fields&, Exported const*) {}

void fields(Fields&, InvalidStatement const*) {}
void fields(Fields& f, FunctionDef const* n) {
    f("name", n->name)("type_params", n->type_params)("args", n->args)("body", n->body)(
        "decorator_list", n->decorator_list)("returns", n->returns)("type_comment",
                                                                    n->type_comment)(
        "docstring", n->docstring)("async", n->async);
}
void fields(Fields& f, ClassDef const* n) {
    f("name", n->name)("type_params", n->type_params)("bases", n->bases)("keywords",
                                                                         n->keywords)(
        "comments", n->comments)("body", n->body)("decorator_list", n->decorator_list)(
        "docstring", n->docstring);
}
void fields(Fields& f, Return const* n) { f("value", n->value); }
void fields(Fields& f, Delete const* n) { f("targets", n->targets); }
void fields(Fields& f, Assign const* n) {
    f("targets", n->targets)("value", n->value)("type_comment", n->type_comment);
}
void fields(Fields& f, AugAssign const* n) {
    f("target", n->target)("op", n->op)("value", n->value);
}
void fields(Fields& f, AnnAssign const* n) {
    f("target", n->target)("annotation", n->annotation)("value", n->value)("simple", n->simple);
}
void fields(Fields& f, For const* n) {
    f("target", n->target)("iter", n->iter)("body", n->body)("orelse", n->orelse)(
        "type_comment", n->type_comment)("async", n->async)("else_comment", n->else_comment);
}
void fields(Fields& f, While const* n) {
    f("test", n->test)("body", n->body)("orelse", n->orelse)("else_comment", n->else_comment);
}
// `if a: ... elif b: ... else: ...`: test / body, then one entry per elif in tests / bodies
void fields(Fields& f, If const* n) {
    f("test", n->test)("body", n->body)("tests", n->tests)("bodies", n->bodies)(
        "tests_comment", n->tests_comment)("orelse", n->orelse)("else_comment", n->else_comment);
}
void fields(Fields& f, With const* n) {
    f("items", n->items)("body", n->body)("type_comment", n->type_comment)("async", n->async);
}
void fields(Fields& f, Raise const* n) { f("exc", n->exc)("cause", n->cause); }
void fields(Fields& f, Try const* n) {
    f("body", n->body)("handlers", n->handlers)("orelse", n->orelse)("finalbody", n->finalbody)(
        "is_star", n->is_star)("else_comment", n->else_comment)("finally_comment",
                                                                 n->finally_comment);
}
void fields(Fields& f, Assert const* n) { f("test", n->test)("msg", n->msg); }
void fields(Fields& f, Import const* n) { f("names", n->names); }
void fields(Fields& f, ImportFrom const* n) {
    f("module", n->module)("names", n->names)("comments", n->comments)("level", n->level);
}
void fields(Fields& f, Global const* n) { f("names", n->names); }
void fields(Fields& f, Nonlocal const* n) { f("names", n->names); }
void fields(Fields& f, Expr const* n) { f("value", n->value); }
void fields(Fields&, Pass const*) {}
void fields(Fields&, Break const*) {}
void fields(Fields&, Continue const*) {}
void fields(Fields& f, Match const* n) { f("subject", n->subject)("cases", n->cases); }
void fields(Fields& f, Inline const* n) { f("body", n->body); }
void fields(Fields& f, TypeAlias const* n) {
    f("name", n->name)("type_params", n->type_params)("value", n->value);
}

void fields(Fields& f, MatchValue const* n) { f("value", n->value); }
void fields(Fields& f, MatchSingleton const* n) { f("value", printed(n)); }
void fields(Fields& f, MatchSequence const* n) {
    f("patterns", n->patterns)("open", String(1, n->open));
}
void fields(Fields& f, MatchMapping const* n) {
    f("keys", n->keys)("patterns", n->patterns)("rest", n->rest);
}
void fields(Fields& f, MatchClass const* n) {
    f("cls", n->cls)("patterns", n->patterns)("kwd_attrs", n->kwd_attrs)("kwd_patterns",
                                                                        n->kwd_patterns);
}
void fields(Fields& f, MatchStar const* n) { f("name", n->name); }
void fields(Fields& f, MatchAs const* n) { f("pattern", n->pattern)("name", n->name); }
void fields(Fields& f, MatchOr const* n) { f("patterns", n->patterns); }

// the type sema gave the node, when it has one
ExprNode const* sema_type(Node const* node) {
    if (Name const* name = cast<Name>(node)) {
        return name->type;
    }
    if (FunctionDef const* def = cast<FunctionDef>(node)) {
        return def->type;
    }
    if (ClassDef const* cls = cast<ClassDef>(node)) {
        // sema caches the type of the constructor of a class of the module it analysed
        return cls->ctor_t;
    }
    if (TupleExpr const* tuple = cast<TupleExpr>(node)) {
        return tuple->type;
    }
    return nullptr;
}

}  // namespace

json::Value ast_json(Node const* node) {
    if (node == nullptr) {
        return json::Value();
    }
    json::Object members;
    members.emplace_back("id", json::Value(int64_t(node->id)));
    members.emplace_back("kind", json::Value(std::string(str(node->kind).c_str())));
    members.emplace_back("range", range_json(DiagnosticRange::of(node)));
    if (ExprNode const* type = sema_type(node)) {
        members.emplace_back("type", printed(type));
    }

    Fields f;
    switch (node->kind) {
#define CASE(name, _) \
    case NodeKind::name: fields(f, static_cast<name const*>(node)); break;
        KW_FOREACH_AST(CASE)
#undef CASE
    default: break;
    }
    // the comment at the end of the line of a statement
    if (node->family() == NodeFamily::Statement) {
        f("comment", static_cast<StmtNode const*>(node)->comment);
    }
    members.emplace_back("fields", f.value());
    return json::Value(std::move(members));
}

std::string ast_to_json(Node const* node, json::Format const& format) {
    return json::dump(ast_json(node), format);
}

}  // namespace lython
