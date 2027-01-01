#include "ast_json.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "ast/ops.h"
#include "diagnostics_json.h"
#include "lexer/literals.h"
#include "utilities/bigint.h"
#include "utilities/recursion.h"

namespace lython {

namespace {

// the greatest number of dots of a relative import the import reads: `from . import a` holds
// level 1, `from ...p import q` level 3. A document that holds more is not a program the parser
// makes, and the printer would write that many dots
constexpr int64 max_import_level = 1000;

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

// the context of a name. The parser leaves it unset on the nodes it makes in a pass (a tuple of
// an assignment target, the elements of a display): the enum has no unset value, so the node
// keeps the one it was made with (Load) and the document names it as it is. A document of
// another tool may hold null: it is read back as Load
json::Value to_json(ExprContext ctx) {
    switch (ctx) {
    case ExprContext::Load: return json::Value("Load");
    case ExprContext::Store: return json::Value("Store");
    case ExprContext::LoadStore: return json::Value("LoadStore");
    case ExprContext::Del: return json::Value("Del");
    }
    return json::Value("Load");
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
json::Value to_json(float64 value) {
    if (std::isnan(value) || std::isinf(value)) {
        String text = float_repr(value);
        return json::Value(std::string(text.data(), text.size()));
    }
    return json::Value(value);
}
json::Value to_json(float32 value) { return to_json(float64(value)); }
json::Value to_json(int64 value) { return json::Value(value); }
json::Value to_json(uint64 value) {
    // an integer above int64 is written as its digits: json::Value holds an int64
    if (value <= uint64(std::numeric_limits<int64>::max())) {
        return json::Value(int64(value));
    }
    return json::Value(std::to_string(value));
}
json::Value to_json(uint32 value) { return json::Value(int64(value)); }
json::Value to_json(uint16 value) { return json::Value(int64(value)); }
json::Value to_json(int16 value) { return json::Value(int64(value)); }
json::Value to_json(uint8 value) { return json::Value(int64(value)); }
json::Value to_json(int8 value) { return json::Value(int64(value)); }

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
    String kind = String("TypeVar");
    switch (param.kind) {
    case TypeParam::TypeVar: break;
    case TypeParam::TypeVarTuple: kind = String("TypeVarTuple"); break;
    case TypeParam::ParamSpec: kind = String("ParamSpec"); break;
    }
    return Fields()("name", param.name)("kind", kind)("bound", param.bound).value();
}

json::Value to_json(JoinedStr::Part const& part) {
    return Fields()("start", int(part.start))("fstring", part.fstring)("prefix", part.prefix)(
               "quote", part.quote)
        .value();
}

// the value of a Constant and of a MatchSingleton as JSON, and back: the encoding is the table
// of docs/ast.rst. The scalars of the helpers are read by the reader below.
json::Value value_json(Value const& value);

// the readers of the members of an object: a member is read once, a member of the document that
// is never read is an error (Reader::finish): a field the import does not read is a field the
// export writes and the import drops, and that must not go unnoticed
struct Reader;

// the value of the codec, the inverse of value_json (it reads the parts of an imaginary through
// the reader of the members of an object)
Value value_from_json(json::Value const& value, std::string const& where);

// an imaginary of the codec: the parts of one, read through the reader of the members of an object
// (a member the codec does not write is not read)
struct ImaginaryParts {
    float64 real = 0;
    float64 imag = 0;
};

ImaginaryParts read_parts(json::Value const& value, std::string const& where);

// the enums by the name the printer gives them (the inverse of op_json), the kind of a type
// parameter and the conversion of a formatted value
BinaryOperator binary_operator(std::string const& name);
BoolOperator   bool_operator(std::string const& name);
UnaryOperator  unary_operator(std::string const& name);
CmpOperator    cmp_operator(std::string const& name);
ExprContext    expr_context(std::string const& name);
ConversionKind conversion_kind(json::Value const& value);
TypeParam::Kind type_param_kind(std::string const& name);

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
void fields(Fields& f, Constant const* n) {
    f("value", value_json(n->value))("kind", n->kind)("source", n->source);
}

// the values the parser never makes and the document cannot hold: a Function, a Color, a Point,
// None, an invalid one. They are written as the printer writes them
template <typename T>
constexpr bool writes_as_text =
    std::is_same<T, Color>::value || std::is_same<T, Pointi>::value
    || std::is_same<T, Pointf>::value || std::is_same<T, Function>::value
    || std::is_same<T, _None>::value || std::is_same<T, _Invalid>::value;

// the values the parser never makes (a Function, a Color, a Point, an invalid one): the printer
// writes them, the document holds their text
json::Value value_text(Value const& value) {
    std::stringstream ss;
    ss << value;
    return json::Value(ss.str());
}

// one value of the codec: the ones the document cannot hold as text, the others by their type
template <typename T>
json::Value value_as_json(Value const& value) {
    if constexpr (writes_as_text<T>) {
        return value_text(value);
    } else {
        return json::Value(to_json(value.as<T const&>()));
    }
}

// the value of the codec, one kind per member (see docs/ast.rst): the encoding says what the
// value is, it is not guessed from the text of a bare string. A str of digits is a str and the
// hex digits of bytes are bytes, whatever their number; an integer of more than 64 bits holds
// its decimal digits; an imaginary holds its two parts; the special floats hold their text.
json::Value value_json(Value const& value) {
    // None is written as null: the reader makes it back with make_value<_None>()
    if (value.is_type<_None>()) {
        return json::Value();
    }
    // the values held in the stack by their type: a number, a bool
    switch (meta::ValueTypes(value.tag)) {
#define CASE(type, name)                                                                     \
    case meta::ValueTypes::name:                                                             \
        return value_as_json<type>(value);
        KIWI_VALUE_TYPES(CASE)
#undef CASE
    default:
        break;
    }

    if (value.is_type<String>()) {
        String const& text = value.as<String const&>();
        // the text as a quoted literal, the way the printers write it: the import reads the body
        // back (value_from_json). A str written as a bare word would be read as the digits of an
        // integer or as the hex digits of bytes
        std::string out = "\"";
        for (char c: text) {
            switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c);
            }
        }
        out += "\"";
        return json::Value(std::move(out));
    }
    if (value.is_type<Bytes>()) {
        // the bytes as the literal of the source: the prefix `b` and the body of the literal, the
        // way the printer writes them. The data holds any byte, a JSON string is UTF-8 text, so
        // the body is the escapes of a bytes literal and not the text of the bytes
        String const& data = value.as<Bytes const&>().data;
        std::string out = "b\"";
        for (char byte: data) {
            unsigned char c = unsigned(char(byte));
            switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c >= 0x7F) {
                    static char const digits[] = "0123456789abcdef";
                    out += "\\x";
                    out.push_back(digits[c >> 4]);
                    out.push_back(digits[c & 0x0F]);
                } else {
                    out.push_back(char(c));
                }
            }
        }
        out += "\"";
        return json::Value(std::move(out));
    }
    if (value.is_type<BigInt>()) {
        // the decimal digits: an integer of more than 64 bits is not a JSON number
        String digits = String(value.as<BigInt const&>().to_string(10).c_str());
        return json::Value(std::string(digits.data(), digits.size()));
    }
    if (value.is_type<Imaginary>()) {
        // the parts as numbers: the text of the printer would have to be parsed back
        Imaginary const& complex = value.as<Imaginary const&>();
        json::Object members;
        members.emplace_back("real", to_json(complex.real));
        members.emplace_back("imaginary", to_json(complex.imag));
        return json::Value(std::move(members));
    }
    if (value.is_type<_Ellipsis>()) {
        return json::Value("...");
    }
    return value_text(value);
}

// the value of the document: the inverse of value_json, one kind per member of the encoding
// (docs/ast.rst). Every value is made through the factory of its type (make_bytes, make_bigint,
// make_ellipsis, make_imaginary, make_value<T>): the factories register the destructor of the
// value and Constant::~Constant frees it through that one, a value made any other way is freed
// with the wrong one.
//
// The encoding says what the value is, it is not guessed from the text: a str of digits is a str,
// the hex digits of bytes are bytes whatever their number, an integer of more than 64 bits keeps
// its digits and its type. A bare string, a bare number and a bare boolean are read the way the
// document of a Constant holds them (null for None, a JSON number for a number, a JSON boolean
// for a bool); a document written by another tool is read the same way.
// the value of the codec, the inverse of value_json
Value value_from_json(json::Value const& value, std::string const& where) {
    if (value.is_null()) {
        return make_value<_None>();
    }
    if (value.is_bool()) {
        return make_value<bool>(value.as_bool());
    }
    if (value.is_int()) {
        int64 number = value.as_int();
        // the smallest type that holds it, as the parser makes an integer literal: int32 when it
        // fits, then int64, then uint64. A negative number above int32 is an int64, not a uint64
        if (number >= int64(std::numeric_limits<int32>::min())
            && number <= int64(std::numeric_limits<int32>::max())) {
            return make_value<int32>(int32(number));
        }
        if (number >= 0 && number <= int64(std::numeric_limits<int64>::max())) {
            return make_value<int64>(number);
        }
        if (number < 0) {
            return make_value<int64>(number);
        }
        // above int64: the digits of a document written by another tool (the export writes them
        // as a string, it holds a JSON number only up to int64)
        throw AstJsonError(fmtstr("{}: an integer above int64 is written as its digits", where));
    }
    if (value.is_float()) {
        double number = value.as_float();
        if (std::isnan(number) || std::isinf(number)) {
            throw AstJsonError(fmtstr("{}: a value cannot be NaN or infinity", where));
        }
        return make_value<float64>(number);
    }
    if (value.is_object()) {
        // the parts of an imaginary: an object of exactly `real` and `imaginary`, a member the
        // codec does not write is not read (the members of a node are read the same way,
        // Reader::finish). The parts are read here (read_parts below)
        ImaginaryParts const parts = read_parts(value, where);
        if (parts.real == 0) {
            // the parser makes an imaginary with no real part: make_imaginary leaves it at 0
            return make_imaginary(parts.imag);
        }
        return make_value<Imaginary>([&] {
            Imaginary complex;
            complex.real = parts.real;
            complex.imag = parts.imag;
            return complex;
        }());
    }
    if (!value.is_string()) {
        throw AstJsonError(fmtstr("{}: a value is a string, a number, an object or null", where));
    }

    std::string const& text = value.as_string();
    if (text == "...") {
        return make_ellipsis();
    }
    if (text == "inf" || text == "-inf" || text == "nan") {
        // the text the printer writes for the special floats
        double number = text == "inf" ? std::numeric_limits<double>::infinity()
                       : text == "-inf" ? -std::numeric_limits<double>::infinity()
                       : std::numeric_limits<double>::quiet_NaN();
        return make_value<float64>(number);
    }
    // a str of the document is the text of the str and a str of the codec is a quoted literal
    // (`"a\tb"`): the two are told apart by the quote that opens the text. A text that opens with
    // a quote is a literal of the codec and its escapes are read here; any other text is the text
    // of a str (`12` is a str of two digits and not an integer, `b"\xff"` is a str of five
    // characters and not the bytes of the codec: the codec writes the bytes with the prefix `b`)
    if (!text.empty() && (text[0] == '"' || text[0] == '\'')) {
        std::size_t body = 0;
        std::size_t end  = text.size() - 1;
        // the body of a literal of three quotes is the text between the three that open it and the
        // three that close it
        if (text.size() >= 6 && text.compare(0, 3, "\"\"\"") == 0
            && text.compare(text.size() - 3, 3, "\"\"\"") == 0) {
            body = 3;
            end  = text.size() - 3;
        }
        // a text that opens with a quote and does not close with one (`"str`) is not a literal of
        // the encoding: the import does not read one
        if (end > body && (text[body] == '\'' || text[body] == '"')) {
            std::string const body_text(text.data() + body + 1, end - body - 1);
            String           out;
            String           error;
            if (!unescape_string(String(body_text.data(), body_text.size()), out, error)) {
                throw AstJsonError(fmtstr("{}: {}", where, error));
            }
            return make_value<String>(out);
        }
    }
    // an integer written as its digits: the one of more than 64 bits (the export writes it so),
    // or the one of a document written by another tool
    String digits(text.data(), text.size());
    String error;
    Value  number;
    if (parse_int_literal(digits, number, error)) {
        return number;
    }
    // the bytes of the codec: the prefix `b` and the body of a bytes literal, the escapes of which
    // are the bytes of the bytes (`\xff` is one byte and not the two of the UTF-8 text of U+00FF)
    if (text.size() >= 3 && text[0] == 'b' && (text[1] == '"' || text[1] == '\'')
        && text.back() == text[1]) {
        std::string const body_text(text.data() + 2, text.size() - 3);
        String           out;
        if (!unescape_bytes(String(body_text.data(), body_text.size()), out, error)) {
            throw AstJsonError(fmtstr("{}: {}", where, error));
        }
        return make_bytes(out);
    }
    // the text of the printer of a value the document cannot hold as it is (a Function, a Color,
    // a Point): the import does not read one back, it names what it holds
    throw AstJsonError(fmtstr("{}: cannot read a value of {}", where, text));
}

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
// `tuple[T, ...]`: a tuple of any length, every element is types[0] (the number of elements is not
// known: unpacking and indexing do not check it)
void fields(Fields& f, TupleType const* n) {
    f("types", n->types)("variadic", n->variadic);
}
// `Callable[..., R]`: any number of arguments of any type, the arguments are not known. The
// arguments are the types of its arguments (an array of node documents, the inverse of what the
// import reads). The arguments of an arrow sema built (`names`, `defaults`, `kwonly`) are not
// written: they are the members only sema uses (docs/ast.rst)
void fields(Fields& f, Arrow const* n) {
    f("args", n->args)("returns", n->returns)("variadic", n->variadic);
}
// the definition a type belongs to, as a reference: the id of the definition and the name the
// document holds for it. The document holds the definition itself nowhere: a class type of a self
// referential class (`Node.nxt: Node`) would otherwise repeat the whole class in every type that
// names it, and the import would read a second copy of it under the tree
json::Value definition_json(ClassDef const* definition) {
    json::Object members;
    members.emplace_back("name", json::Value(std::string(str(definition->name))));
    members.emplace_back("id", json::Value(int64_t(definition->id)));
    return json::Value(std::move(members));
}
json::Value definition_json(FunctionDef const* definition) {
    json::Object members;
    members.emplace_back("name", json::Value(std::string(str(definition->name))));
    members.emplace_back("id", json::Value(int64_t(definition->id)));
    return json::Value(std::move(members));
}
json::Value definition_json(TypeAlias const* definition) {
    json::Object members;
    members.emplace_back("name", json::Value(std::string(str(definition->name))));
    members.emplace_back("id", json::Value(int64_t(definition->id)));
    return json::Value(std::move(members));
}
// the kinds a reference may name, as the error of the import writes them
std::string kinds_text(Array<NodeKind> const& kinds) {
    std::string out;
    for (NodeKind kind: kinds) {
        if (!out.empty()) {
            out += ", ";
        }
        out += str(kind).data();
    }
    return out;
}
void fields(Fields& f, ClassType const* n) {
    // the class of the type: a reference to it (its name and its id), not the class itself
    f("def", definition_json(n->def));
}
void fields(Fields& f, BuiltinType const* n) { f("name", n->name); }
// a type variable (PEP 695): sema makes it, the parser does not
// the definition the parameter belongs to: `def` is a reference to the FunctionDef / ClassDef /
// TypeAlias that declared it (its name and its id), and equal() tells two type variables of the
// same name apart by that pointer
void fields(Fields& f, TypeVarType const* n) {
    // the definition the parameter belongs to, as a reference to it: one of the three that declare
    // a type variable (a def, a class, a `type X = ...`), the kinds the reader accepts there
    switch (n->def == nullptr ? NodeKind::Invalid : n->def->kind) {
    case NodeKind::ClassDef: f("name", n->name)("def", definition_json((ClassDef*)n->def)); break;
    case NodeKind::FunctionDef:
        f("name", n->name)("def", definition_json((FunctionDef*)n->def));
        break;
    case NodeKind::TypeAlias: f("name", n->name)("def", definition_json((TypeAlias*)n->def)); break;
    default: f("name", n->name); break;
    }
}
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
void fields(Fields& f, MatchSingleton const* n) { f("value", value_json(n->value)); }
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

// the patterns of a `match`: the export writes them and the import reads them back
// (read_pattern below). They are not in LYTHON_IMPORT_KINDS: a pattern is not read through
// import_any, it is read by the member that holds one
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

//
// The import: the document back into a tree
//

// an identifier: interned through the string database, like the ones of the parser
Identifier identifier(String const& text) { return StringDatabase::instance().string(text); }

// the value of the codec, the inverse of value_json (it reads the parts of an imaginary through
// the reader of the members of an object)
Value value_from_json(json::Value const& value, std::string const& where);

// what a member holds, by the name the errors use
bool holds(json::Value::Storage const& data, char const* what) {
    if (std::strcmp(what, "a value") == 0) {
        // the codec of a Constant holds any JSON value
        return true;
    }
    if (std::strcmp(what, "object") == 0) {
        return std::holds_alternative<json::Object>(data);
    }
    if (std::strcmp(what, "array") == 0) {
        return std::holds_alternative<json::Array>(data);
    }
    if (std::strcmp(what, "string") == 0) {
        return std::holds_alternative<std::string>(data);
    }
    if (std::strcmp(what, "integer") == 0) {
        return std::holds_alternative<int64_t>(data);
    }
    if (std::strcmp(what, "boolean") == 0) {
        return std::holds_alternative<bool>(data);
    }
    return std::holds_alternative<double>(data);
}

char const* type_name(json::Value::Storage const& data) {
    if (std::holds_alternative<std::nullptr_t>(data)) {
        return "null";
    }
    if (std::holds_alternative<bool>(data)) {
        return "a boolean";
    }
    if (std::holds_alternative<int64_t>(data)) {
        return "an integer";
    }
    if (std::holds_alternative<double>(data)) {
        return "a number";
    }
    if (std::holds_alternative<std::string>(data)) {
        return "a string";
    }
    if (std::holds_alternative<json::Array>(data)) {
        return "an array";
    }
    return "an object";
}

// the family of a node of the document, by the name the errors use. A member that holds one node
// holds one of the family of that member: a document that holds a node of another family there
// is an error, and never a node of the wrong type read into a typed slot (a static_cast of a
// Name into a StmtNode would be a type the printer and ast::equal then dereference)
char const* family_name(NodeFamily family) {
    switch (family) {
    case NodeFamily::Module: return "a module";
    case NodeFamily::Statement: return "a statement";
    case NodeFamily::Expression: return "an expression";
    case NodeFamily::Pattern: return "a pattern";
    case NodeFamily::VM: return "a node of the VM";
    }
    return "a node";
}

// the kind of a kind the import reads, by its name
NodeKind node_of_kind(std::string const& name);

// the family of the C++ type of a slot: the nodes of a slot of that type are of that family. The
// check is on the type of the slot and not on the name of the member: `body` holds statements in
// a module and an expression in a lambda, `comment` holds a comment whatever the kind of the
// statement that holds it is
template <typename T>
NodeFamily family_of();
template <typename T>
NodeFamily family_of() {
    if constexpr (std::is_base_of<ExprNode, T>::value) {
        return NodeFamily::Expression;
    } else if constexpr (std::is_base_of<StmtNode, T>::value) {
        return NodeFamily::Statement;
    } else if constexpr (std::is_base_of<ModNode, T>::value) {
        return NodeFamily::Module;
    } else if constexpr (std::is_base_of<Pattern, T>::value) {
        return NodeFamily::Pattern;
    } else {
        return NodeFamily::VM;
    }
}

// the options of the reader of a plain object (a helper, a range, the parts of an imaginary): it
// reads scalars only and makes no node, so it never numbers one
ImportOptions const& empty_options();

// the node of the document, of the kind its "kind" member names (the definition is below)
Node* import_any(Node* root, json::Value const& value, ImportOptions const& options, int depth,
                 char const* where, std::map<uint32, Node*>* definitions);

// the name of a kind, as the document writes it (the definition is below, next to
// LYTHON_IMPORT_KINDS): the name of the enumerator, `Name`, `BinOp`, `JoinedStr`
template <typename T>
char const* kind_name();

// the node of the document of a kind, made under `root` (the template of the readers, the
// definition is below)
template <typename T>
T* import_node(Node* root, json::Value const& value, ImportOptions const& options, int depth,
               char const* where, std::map<uint32, Node*>* definitions);

// the node of the document, made under `root` or read into `existing`
template <typename T>
T* import_into(Node* root, T* existing, json::Value const& value, ImportOptions const& options,
               int depth, char const* where, std::map<uint32, Node*>* definitions);

struct Reader {
    // the reader of a node: the object of the node, the tree the nodes are made under and the
    // options of the import
    Reader(Node* root, json::Value const& object, ImportOptions const& options, std::string kind,
           std::string what = "fields");

    // the reader of a plain object: a helper, the range of a node, the parts of an imaginary. No
    // root and no options (the root of the nodes it reads would be null): it reads scalars only,
    // and it reports the members it did not read under `what`
    Reader(json::Value const& object, std::string kind, std::string what = "fields");

    // the member named name, null when the document has none
    json::Value const* member(char const* name) {
        json::Value const* value = object.find(name);
        if (value != nullptr) {
            read.insert(name);
        }
        return value;
    }

    // the member, an error when the document has none or when it is not of what the field holds
    json::Value const& required(char const* name, char const* what) {
        json::Value const* value = member(name);
        if (value == nullptr) {
            throw AstJsonError(fmtstr("{}: the member `{}` is missing", kind, name));
        }
        if (!holds(value->data, what)) {
            throw AstJsonError(fmtstr("{}: the member `{}` is {} and not {}", kind, name,
                                     type_name(value->data), what));
        }
        return *value;
    }

    json::Value const& object_of(char const* name) { return required(name, "object"); }
    json::Value const& array_of(char const* name) { return required(name, "array"); }
    json::Value const& string_of(char const* name) { return required(name, "string"); }

    // a member that may be null (an optional node, an optional scalar): null when it is null
    json::Value const* optional(char const* name) {
        json::Value const* value = member(name);
        return value == nullptr || value->is_null() ? nullptr : value;
    }

    // an identifier or a string
    String text(char const* name) {
        json::Value const& value = string_of(name);
        return String(value.as_string().data(), value.as_string().size());
    }

    // an identifier: interned through the string database, like the ones of the parser
    Identifier identifier(char const* name) { return lython::identifier(text(name)); }

    // an integer of the range of the field it is read into
    int integer(char const* name) {
        json::Value const& value = required(name, "integer");
        int64 number = value.as_int();
        if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max()) {
            throw AstJsonError(fmtstr("{}: the member `{}` is out of range", kind, name));
        }
        return int(number);
    }

    bool boolean(char const* name) { return required(name, "boolean").as_bool(); }

    // an optional integer of a location: null is the unknown location of the parser, an integer
    // of the range of a location. A member that is not one of those is an error
    Optional<int> optional_int(char const* name) {
        json::Value const* value = optional(name);
        if (value == nullptr) {
            return Optional<int>();
        }
        if (!value->is_int()) {
            throw AstJsonError(fmtstr("{}: the member `{}` of the range is {} and not an "
                                      "integer or null",
                                      kind, name, type_name(value->data)));
        }
        int64 number = value->as_int();
        if (number < std::numeric_limits<int>::min()
            || number > std::numeric_limits<int>::max()) {
            throw AstJsonError(fmtstr("{}: the member `{}` of the range is out of range", kind,
                                      name));
        }
        return Optional<int>(int(number));
    }

    // a comment of a container or of a statement: the slot holds a Comment* and nothing else
    Comment* comment_node(char const* name) {
        json::Value const* value = optional(name);
        if (value == nullptr || value->is_null()) {
            return nullptr;
        }
        Comment* comment = node_of_kind<Comment>(name, "a comment");
        return comment;
    }

    // a node: null when the member is null. The kind of the node is the one the document names
    // (a member holds an expression, a statement, ...): import_any dispatches on it, and the
    // family of the C++ type of the slot is checked (check_family): a node of another family
    // there would be a static_cast into a typed slot the passes then dereference
    ExprNode* node(char const* name) {
        json::Value const* value = optional(name);
        if (value == nullptr) {
            return nullptr;
        }
        Node* child = import_any(root, *value, options, depth + 1, name, definitions);
        check_family(child, NodeFamily::Expression, name);
        return static_cast<ExprNode*>(child);
    }

    // the definition a type belongs to, read from the reference the export writes for it: an
    // object of the name and the id of the definition. The document holds the definition itself
    // nowhere (a class type of a self referential class would otherwise repeat the whole class in
    // every type that names it), so the import looks it up in the tree it is importing
    // (Reader::definitions) and hands back the node of that tree: two type variables of the same
    // name of the same `def f[T]` are the same pointer in the imported tree, as they are in the
    // parsed one, and equal() tells them apart by it
    StmtNode* definition_ref(char const* name, std::string const& where,
                             Array<NodeKind> const& kinds) {
        json::Value const& reference = required(name, "object");
        Reader fields(reference, kind, where);
        fields.depth = depth;
        std::string const named = std::string(fields.text("name").data());
        int const         number = fields.integer("id");
        fields.finish();
        if (number <= 0) {
            throw AstJsonError(fmtstr("{}: `{}` names a definition with no id", kind, name));
        }
        // the reader of a plain object (a helper, a range) makes no node: it has no tree to look a
        // definition up in, and the lookup below is the one that reports it
        std::map<uint32, Node*> const empty;
        std::map<uint32, Node*> const& found = definitions == nullptr ? empty : *definitions;
        auto const                     found_at = found.find(uint32(number));
        if (found_at == found.end()) {
            throw AstJsonError(fmtstr("{}: `{}` names the definition `{}`, which the document "
                                      "holds no node of",
                                      kind, name, named));
        }
        Node* definition = found_at->second;
        bool known = false;
        for (NodeKind one: kinds) {
            known = known || one == definition->kind;
        }
        if (!known) {
            throw AstJsonError(fmtstr("{}: `{}` holds {} and not {}", kind, name,
                                      str(definition->kind), kinds_text(kinds)));
        }
        // the name of the reference is checked against the name of the node it resolved to: an id
        // that is not the one of the definition the document names (a stale id, an id of another
        // tree) would otherwise resolve to whatever node holds that number, and the type would
        // silently belong to another definition
        String found_name;
        switch (definition->kind) {
        case NodeKind::ClassDef: found_name = str(((ClassDef*)definition)->name); break;
        case NodeKind::FunctionDef: found_name = str(((FunctionDef*)definition)->name); break;
        case NodeKind::TypeAlias: found_name = str(((TypeAlias*)definition)->name); break;
        default: break;
        }
        if (found_name.empty() || std::string(found_name.begin(), found_name.end()) != named) {
            throw AstJsonError(fmtstr(
                "{}: `{}` names the definition `{}` and the node with that id is `{}`",
                kind, name, named, str(definition->kind).data()));
        }
        return static_cast<StmtNode*>(definition);
    }

    // a node a slot that holds one expression requires: the export always writes it, and a node
    // that is missing or null there would be a null child the passes dereference
    ExprNode* required_node(char const* name) {
        json::Value const* value = member(name);
        if (value == nullptr) {
            throw AstJsonError(fmtstr("{}: the member `{}` is missing", kind, name));
        }
        if (value->is_null()) {
            throw AstJsonError(fmtstr("{}: the member `{}` is a node and not null", kind, name));
        }
        if (!value->is_object()) {
            throw AstJsonError(fmtstr("{}: the member `{}` is {} and not a node", kind, name,
                                      type_name(value->data)));
        }
        return node(name);
    }

    // an array of nodes of the kind the document names (the elements of an expression, of a
    // statement): the kind of each one is its own "kind" member, and the family of the member is
    // the one of the array it is read into
    Array<ExprNode*> expr_nodes(char const* name) {
        return node_list<ExprNode>(array_of(name), name);
    }
    Array<StmtNode*> stmt_nodes(char const* name) {
        return node_list<StmtNode>(array_of(name), name);
    }
    // the comments inside the brackets of a container
    Array<Comment*> comments(char const* name) { return node_list<Comment>(array_of(name), name); }
    // the comments of the `elif` tests of an `if`: the export writes one per test and one for the
    // `else` it did not find, so the array holds null
    Array<Comment*> nullable_comments(char const* name) {
        return node_list<Comment>(array_of(name), name, true);
    }

    // an array that may be missing or null: the export does not write a member whose value is
    // empty, so a document without one is an empty array
    template <typename T>
    Array<T*> optional_nodes(char const* name) {
        json::Value const* array = optional(name);
        return array == nullptr ? Array<T*>() : node_list<T>(*array, name);
    }

    // an array of nodes that may hold null: the keys of a display (`{**a, "b": 1}` has none for
    // the unpacking) and the defaults of the keyword only arguments of a lambda
    // (`lambda *c, d, e=2: a` has none for `*c`). The export writes them as null
    template <typename T>
    Array<T*> nullable_nodes(char const* name) {
        json::Value const* array = optional(name);
        return array == nullptr ? Array<T*>() : node_list<T>(*array, name, true);
    }

    // the array of the nodes of a slot of the C++ type T: the family of the slot is the family
    // of T (ExprNode* is an expression, StmtNode* a statement, Comment* a comment) whatever the
    // name of the member is
    template <typename T>
    Array<T*> node_list(json::Value const& array, char const* name, bool nullable = false) {
        Array<T*> out;
        for (json::Value const& item: array.as_array()) {
            if (item.is_null()) {
                if (!nullable) {
                    throw AstJsonError(fmtstr("{}: an element of `{}` is null", kind, name));
                }
                out.push_back(nullptr);
                continue;
            }
            // the family of the slot is checked before the node is made: a node of another family
            // there is an error, and the tree keeps no node the passes would dereference
            Node* child = import_any(root, item, options, depth + 1, name, definitions);
            check_family(child, family_of<T>(), name);
            // a slot of one kind (the comments inside brackets are Comment nodes): an expression of
            // another kind there would be read as a Comment
            if constexpr (int(NodeTrait<T>::kind) != int(NodeKind::Invalid)) {
                if (child->kind != nodekind<T>()) {
                    throw AstJsonError(fmtstr("{}: `{}` holds {} nodes, not {}", kind, name,
                                              kind_name<T>(), str(child->kind)));
                }
            }
            out.push_back(static_cast<T*>(child));
        }
        return out;
    }

    // an array of the values of the codec (a Constant holds one)
    Array<Value> values(char const* name) {
        Array<Value> out;
        for (json::Value const& item: array_of(name).as_array()) {
            out.push_back(value_from_json(item, kind));
        }
        return out;
    }

    // an array of a scalar
    template <typename T, typename Fun>
    Array<T> array(char const* name, Fun convert) {
        Array<T> out;
        for (json::Value const& item: array_of(name).as_array()) {
            out.push_back(convert(item));
        }
        return out;
    }

    // an optional node, an optional value, an optional scalar: null is empty
    Optional<ExprNode*> optional_node(char const* name) { return Optional<ExprNode*>(node(name)); }

    Optional<Value> optional_value(char const* name) {
        json::Value const* value = optional(name);
        return value == nullptr ? Optional<Value>()
                                : Optional<Value>(value_from_json(*value, kind));
    }

    Optional<String> optional_text(char const* name) {
        json::Value const* value = optional(name);
        if (value == nullptr) {
            return Optional<String>();
        }
        if (!value->is_string()) {
            throw AstJsonError(fmtstr("{}: the member `{}` is {} and not a string", kind, name,
                                      type_name(value->data)));
        }
        return Optional<String>(String(value->as_string().data(), value->as_string().size()));
    }

    Optional<Identifier> optional_identifier(char const* name) {
        json::Value const* value = optional(name);
        return value == nullptr ? Optional<Identifier>()
                                : Optional<Identifier>(lython::identifier(text(name)));
    }

    // the members that were never read: the members the export writes and the import does not
    void finish() { check_unread(object, what); }

    // the family of a node the document holds, for the slot it is read into. The family of the
    // slot is the family of the C++ type of that slot (ExprNode*, StmtNode*, Comment*,
    // JoinedStr*), never the name of the member: `body` holds statements in a module and an
    // expression in a lambda, and a name table cannot tell the two apart
    void check_family(Node* node, NodeFamily family, char const* where) const {
        if (node == nullptr) {
            return;
        }
        if (node->family() != family) {
            throw AstJsonError(
                fmtstr("{}: `{}` holds {}, not {}", kind, where, family_name(family),
                       family_name(node->family())));
        }
    }

    // the node of the document of one kind, in a slot that holds that kind only (the format spec
    // of a formatted value is a JoinedStr, the comment of a statement a Comment)
    template <typename T>
    T* node_of_kind(char const* name, char const* where) {
        json::Value const* value = optional(name);
        if (value == nullptr) {
            return nullptr;
        }
        if (!value->is_object()) {
            throw AstJsonError(fmtstr("{}: {} is {} and not a node", kind, where,
                                      type_name(value->data)));
        }
        json::Value const* kind = value->find("kind");
        std::string const  named =
            kind != nullptr && kind->is_string() ? kind->as_string() : std::string("<no kind>");
        if (named != kind_name<T>()) {
            // the message names the member, the kind it holds and the kind the document names:
            // "FormattedValue: `format_spec` holds a JoinedStr, not `Name`"
            throw AstJsonError(fmtstr("{}: `{}` holds a {}, not `{}`", std::string(this->kind),
                                      name, kind_name<T>(), named));
        }
        return import_node<T>(root, *value, options, depth + 1, where, definitions);
    }

    // the member named name was read (a member read through another reader: the range of a node)
    void mark(char const* name) { read.insert(name); }
    // whether the member named name was read
    bool marked(char const* name) const { return read.count(name) != 0; }

    private:
    void check_unread(json::Value const& object, std::string const& what) {
        Array<std::string> unread;
        for (auto const& member: object.as_object()) {
            if (read.find(member.first) == read.end()) {
                unread.push_back(member.first);
            }
        }
        if (unread.empty()) {
            return;
        }
        String names;
        for (std::string const& name: unread) {
            if (!names.empty()) {
                names += ", ";
            }
            names += "`" + name + "`";
        }
        throw AstJsonError(fmtstr("{}: the import did not read {} of {}", kind, names, what));
    }

    public:
    Node*                root;
    json::Value const&   object;
    ImportOptions const& options;
    std::string          kind;
    std::string          what;
    // the nesting of the document under the root: every node of it is one deeper than the one
    // that holds it, and check_recursion counts it (a document nested deeper than the recursion
    // limit is an AstJsonError, on every platform: WebAssembly has no measurable JS stack)
    int                  depth = 0;
    // the nodes of the tree being imported by id (Node::id): a reference to a node the export
    // writes as a name and an id (the `def` of a ClassType and of a TypeVarType) is looked up here,
    // so the imported tree holds the node of the tree and not a copy of it. Null when the import
    // numbers no node (ImportOptions::assign_ids false): a reference is then an error
    std::map<uint32, Node*>* definitions = nullptr;

  private:
    std::unordered_set<std::string> read;
};

Reader::Reader(Node* root, json::Value const& object, ImportOptions const& options,
               std::string kind, std::string what):
    root(root), object(object), options(options), kind(std::move(kind)), what(std::move(what)) {}

Reader::Reader(json::Value const& object, std::string kind, std::string what):
    root(nullptr), object(object), options(empty_options()), kind(std::move(kind)),
    what(std::move(what)) {}

// the parts of an imaginary of the codec: an object of exactly `real` and `imaginary`, read
// through the reader of the members of an object (a member the codec does not write is not read)
ImaginaryParts read_parts(json::Value const& value, std::string const& where) {
    // the kind of the reader names the object it reads (an imaginary) and `where` is the member of
    // the node that holds it: the errors of the parts name both
    Reader parts(value, "an imaginary", where);
    json::Value const& real = parts.required("real", "a number");
    json::Value const& imag = parts.required("imaginary", "a number");
    if ((!real.is_int() && !real.is_float()) || (!imag.is_int() && !imag.is_float())) {
        throw AstJsonError(fmtstr("{}: an imaginary is an object of real and imaginary", where));
    }
    ImaginaryParts out;
    out.real = real.as_float();
    out.imag = imag.as_float();
    parts.finish();
    return out;
}

// the enums by the name the printer gives them (the inverse of op_json)
BinaryOperator binary_operator(std::string const& name) {
    static std::unordered_map<std::string, BinaryOperator> const names = {
#define OP(op, _, magic) {#op, BinaryOperator::op},
        BINARY_OPERATORS(OP)
#undef OP
    };
    auto found = names.find(name);
    if (found == names.end()) {
        throw AstJsonError(fmtstr("unknown binary operator `{}`", name));
    }
    return found->second;
}

BoolOperator bool_operator(std::string const& name) {
    // the name the printer writes: `and`, `or` (the second argument of the macro), not the name
    // of the enumerator
    static std::unordered_map<std::string, BoolOperator> const names = {
#define OP(op, kw, magic) {#kw, BoolOperator::op},
        BOOL_OPERATORS(OP)
#undef OP
    };
    auto found = names.find(name);
    if (found == names.end()) {
        throw AstJsonError(fmtstr("unknown boolean operator `{}`", name));
    }
    return found->second;
}

UnaryOperator unary_operator(std::string const& name) {
    static std::unordered_map<std::string, UnaryOperator> const names = {
#define OP(op, _, magic) {#op, UnaryOperator::op},
        UNARY_OPERATORS(OP)
#undef OP
    };
    auto found = names.find(name);
    if (found == names.end()) {
        throw AstJsonError(fmtstr("unknown unary operator `{}`", name));
    }
    return found->second;
}

CmpOperator cmp_operator(std::string const& name) {
    static std::unordered_map<std::string, CmpOperator> const names = {
#define OP(op, _, magic) {#op, CmpOperator::op},
        COMP_OPERATORS(OP)
#undef OP
    };
    auto found = names.find(name);
    if (found == names.end()) {
        throw AstJsonError(fmtstr("unknown comparison operator `{}`", name));
    }
    return found->second;
}

ExprContext expr_context(std::string const& name) {
    if (name == "Load") {
        return ExprContext::Load;
    }
    if (name == "Store") {
        return ExprContext::Store;
    }
    if (name == "LoadStore") {
        return ExprContext::LoadStore;
    }
    if (name == "Del") {
        return ExprContext::Del;
    }
    throw AstJsonError(fmtstr("unknown context `{}`", name));
}

// the context of a member that may be null: the parser leaves the context of a node unset when it
// makes the node in a pass (the elements of a tuple of an assignment target, the elements of a
// display), so the document of such a node may hold null. The enum has no unset value, so the
// node keeps the one it was made with (Load)
ExprContext optional_expr_context(Reader& reader, char const* name) {
    json::Value const* value = reader.optional(name);
    if (value == nullptr) {
        // the member is missing or null: read it so finish() does not report it
        reader.mark(name);
        return ExprContext::Load;
    }
    if (!value->is_string()) {
        throw AstJsonError(fmtstr("{}: the member `{}` is {} and not a string", reader.kind, name,
                                 type_name(value->data)));
    }
    return expr_context(value->as_string());
}

// `!s`, `!r`, `!a`: the letter, null without a conversion
ConversionKind conversion_kind(json::Value const& value) {
    if (value.is_null()) {
        return ConversionKind::None;
    }
    if (!value.is_string() || value.as_string().size() != 1) {
        throw AstJsonError("a conversion is a letter or null");
    }
    char letter = value.as_string()[0];
    switch (letter) {
    case 's': return ConversionKind::String;
    case 'r': return ConversionKind::Representation;
    case 'a': return ConversionKind::ASCII;
    default: throw AstJsonError(fmtstr("unknown conversion `{}!`", std::string(1, letter)));
    }
}

TypeParam::Kind type_param_kind(std::string const& name) {
    if (name == "TypeVar") {
        return TypeParam::TypeVar;
    }
    if (name == "TypeVarTuple") {
        return TypeParam::TypeVarTuple;
    }
    if (name == "ParamSpec") {
        return TypeParam::ParamSpec;
    }
    throw AstJsonError(fmtstr("unknown kind of type parameter `{}`", name));
}

// the kinds the import reads: one line per kind, the `read` of the kind next to the `fields` of
// the same kind above. Every other kind of KW_FOREACH_AST raises an AstJsonError: the kinds the VM
// makes and the patterns (LYTHON_IMPORT_PATTERNS, read by read_pattern). The type expressions sema
// makes (DictType, ArrayType, ...), the modules of an interactive session and the type variables
// are read: a tool that reads the document of an analysed module reads the tree it is given.
//
// The list is the one the readers are generated from (LYTHON_FORWARD_READ below) and the one
// import_any dispatches on: a kind that is here and not read is a kind the import drops.
#define LYTHON_IMPORT_KINDS(X)          \
    X(Module, read)                     \
    X(Expr, read)                       \
    X(Constant, read)                   \
    X(Name, read)                       \
    X(Assign, read)                     \
    X(BinOp, read)                      \
    X(UnaryOp, read)                    \
    X(Compare, read)                    \
    X(AugAssign, read)                  \
    X(Call, read)                       \
    X(Return, read)                     \
    X(Pass, read)                       \
    X(Delete, read)                     \
    X(Attribute, read)                  \
    X(Subscript, read)                  \
    X(Starred, read)                    \
    X(ListExpr, read)                   \
    X(TupleExpr, read)                  \
    X(Slice, read)                      \
    X(BoolOp, read)                     \
    X(Lambda, read)                     \
    X(IfExp, read)                      \
    X(NamedExpr, read)                  \
    X(DictExpr, read)                   \
    X(SetExpr, read)                    \
    X(ListComp, read)                   \
    X(GeneratorExp, read)               \
    X(SetComp, read)                    \
    X(DictComp, read)                   \
    X(Await, read)                      \
    X(Yield, read)                      \
    X(YieldFrom, read)                  \
    X(JoinedStr, read)                  \
    X(FormattedValue, read)             \
    X(XML, read)                        \
    X(Comment, read)                    \
    X(Placeholder, read)                \
    X(Exported, read)                   \
    X(InvalidStatement, read)           \
    X(FunctionDef, read)                \
    X(ClassDef, read)                   \
    X(AnnAssign, read)                  \
    X(For, read)                        \
    X(While, read)                      \
    X(If, read)                         \
    X(With, read)                       \
    X(Raise, read)                      \
    X(Try, read)                        \
    X(Assert, read)                     \
    X(Import, read)                     \
    X(ImportFrom, read)                 \
    X(Global, read)                     \
    X(Nonlocal, read)                   \
    X(TypeAlias, read)                  \
    X(Match, read)                      \
    X(Inline, read)                     \
    X(Break, read)                      \
    X(Continue, read)                   \
    X(DictType, read)                   \
    X(ArrayType, read)                  \
    X(SetType, read)                    \
    X(TupleType, read)                  \
    X(Arrow, read)                      \
    X(ClassType, read)                  \
    X(BuiltinType, read)                \
    X(TypeVarType, read)                \
    X(Interactive, read)                \
    X(Expression, read)                 \
    X(FunctionType, read)

// the kinds the import reads that are not in LYTHON_IMPORT_KINDS: the patterns of a `match`, read
// by the member that holds one (read_pattern). A document that holds a pattern where no pattern is
// read is an AstJsonError naming the kind (import_any)
NodeKind node_of_kind(std::string const& name) {
#define CASE(node_kind, read) \
    if (name == #node_kind) { \
        return NodeKind::node_kind; \
    }
    LYTHON_IMPORT_KINDS(CASE)
#undef CASE
    return NodeKind::Invalid;
}

// the patterns of a `match`: the eight of the patterns of a case, read by read_pattern. They are
// not in LYTHON_IMPORT_KINDS (a pattern is not read through import_any, it is read by the member
// that holds one), so the list is written here
#define LYTHON_IMPORT_PATTERNS(X)  \
    X(MatchValue)                  \
    X(MatchSingleton)              \
    X(MatchSequence)               \
    X(MatchMapping)                \
    X(MatchClass)                  \
    X(MatchStar)                   \
    X(MatchAs)                     \
    X(MatchOr)

// the helpers, read from their object: their members are at the top of that object, next to the
// "range" of the ones that have a location (they are not nodes, they have no "fields" of their
// own), so the location of a helper is read by the reader of the helper (read_location below)
Pattern*  read_pattern(Reader& reader, json::Value const& value);
Arg       read_arg(Reader& reader, json::Value const& value);
Arguments read_arguments(Reader& reader, json::Value const& value);
// the arguments of a type: the `argtypes` of a FunctionType and the `args` of an Arrow are the
// types of the arguments, an array of node documents. An argument of a type may be null: the
// argument of an arrow sema built holds the type of each parameter and none for a parameter it has
// no type of (a parameter of a generic def whose annotation is a type variable of another module)
Array<ExprNode*> read_type_arguments(Reader& reader, json::Value const& value,
                                     std::string const& kind);
Keyword   read_keyword(Reader& reader, json::Value const& value);
Alias     read_alias(Reader& reader, json::Value const& value);
Comprehension read_comprehension(Reader& reader, json::Value const& value);
WithItem  read_with_item(Reader& reader, json::Value const& value);
Decorator read_decorator(Reader& reader, json::Value const& value);
Docstring read_docstring(Reader& reader, json::Value const& value);
TypeParam read_type_param(Reader& reader, json::Value const& value);
JoinedStr::Part read_part(Reader& reader, json::Value const& value);

// the location of a helper (the definition is below, next to read_location)
void read_helper_location(CommonAttributes& attributes, Reader& reader);

// the reader of a helper: the object of the helper and the tree the nodes it holds are made under
// (the root of the reader of the node that holds it: a keyword holds an expression, an argument
// holds an annotation, so the helper reads nodes and needs the root), and the options of that
// import. The members of the helper are at the top of that object, next to the "range" of the ones
// that have a location (they are not nodes, they have no "fields" of their own), so the location of
// a helper is read by the reader of the helper (read_location below). Its own kind is the same
// `what` as the node that holds it: an unread member of a helper is an error of the fields of that
// node
Reader helper_reader(Reader& reader, json::Value const& value, std::string const& kind) {
    // a helper is an object of its members: an array or a scalar there is not a helper, and the
    // reader of the helper would read the members of an object that is none (std::bad_variant_access
    // escapes from it). The check is here, so every helper is covered by it
    if (!value.is_object()) {
        throw AstJsonError(fmtstr("{}: a {} is an object and not {}", reader.kind, kind,
                                 type_name(value.data)));
    }
    return Reader(reader.root, value, reader.options, kind, reader.what);
}

Arg read_arg(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "Arg");
    Arg arg;
    read_helper_location(arg, fields);
    arg.arg = fields.identifier("arg");
    arg.annotation = fields.optional_node("annotation");
    arg.type_comment = fields.optional_text("type_comment");
    fields.finish();
    return arg;
}

Arguments read_arguments(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "Arguments");
    Arguments args;
    for (json::Value const& item: fields.array_of("posonlyargs").as_array()) {
        args.posonlyargs.push_back(read_arg(fields, item));
    }
    for (json::Value const& item: fields.array_of("args").as_array()) {
        args.args.push_back(read_arg(fields, item));
    }
    json::Value const* vararg = fields.optional("vararg");
    if (vararg != nullptr) {
        args.vararg = Optional<Arg>(read_arg(fields, *vararg));
    }
    for (json::Value const& item: fields.array_of("kwonlyargs").as_array()) {
        args.kwonlyargs.push_back(read_arg(fields, item));
    }
    // the defaults of the keyword only arguments of a lambda hold null where the parser has
    // none (`lambda *c, d, e=2: a`: no default for `*c`)
    args.kw_defaults = fields.nullable_nodes<ExprNode>("kw_defaults");
    json::Value const* kwarg = fields.optional("kwarg");
    if (kwarg != nullptr) {
        args.kwarg = Optional<Arg>(read_arg(fields, *kwarg));
    }
    args.defaults = fields.expr_nodes("defaults");
    args.comments = fields.comments("comments");
    fields.finish();
    return args;
}

// the arguments of a type: the `argtypes` of a FunctionType and the `args` of an Arrow hold the
// types of the arguments and not the arguments themselves, so the document holds an array of node
// documents and the import reads one node per argument, exactly as the export writes them.
//
// An element may be null: sema builds an arrow whose argument is the type of a parameter and none
// for a parameter it has no type of (an unannotated parameter of a generic def, a parameter whose
// annotation is a type variable of a module that was not analysed), and the export writes that
// argument as null. The imported arrow holds a null there, as the one sema built does
Array<ExprNode*> read_type_arguments(Reader& reader, json::Value const& value,
                                     std::string const& kind) {
    Array<ExprNode*> types;
    for (json::Value const& item: value.as_array()) {
        if (item.is_null()) {
            types.push_back(nullptr);
            continue;
        }
        if (!item.is_object()) {
            throw AstJsonError(fmtstr("{}: an argument of a type is an object", kind));
        }
        // the type of an argument of a type is an expression: import_any makes the node of the
        // kind the document names and the family of the member is checked here
        Node* child = import_any(reader.root, item, reader.options, reader.depth + 1,
                                 "an argument of a type", reader.definitions);
        reader.check_family(child, NodeFamily::Expression, "an argument of a type");
        types.push_back(static_cast<ExprNode*>(child));
    }
    return types;
}

Keyword read_keyword(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "Keyword");
    Keyword keyword;
    read_helper_location(keyword, fields);
    keyword.arg = fields.identifier("arg");
    keyword.value = fields.required_node("value");
    fields.finish();
    return keyword;
}

Alias read_alias(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "Alias");
    Alias alias;
    read_helper_location(alias, fields);
    alias.name = fields.identifier("name");
    alias.asname = fields.optional_identifier("asname");
    fields.finish();
    return alias;
}

Comprehension read_comprehension(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "Comprehension");
    Comprehension comp;
    read_helper_location(comp, fields);
    comp.target = fields.node("target");
    comp.iter = fields.node("iter");
    comp.ifs = fields.expr_nodes("ifs");
    comp.is_async = fields.boolean("is_async") ? 1 : 0;
    fields.finish();
    return comp;
}

WithItem read_with_item(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "WithItem");
    WithItem item;
    read_helper_location(item, fields);
    item.context_expr = fields.node("context_expr");
    item.optional_vars = fields.optional_node("optional_vars");
    fields.finish();
    return item;
}

Decorator read_decorator(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "Decorator");
    Decorator decorator;
    // the parser always sets the expression of a decorator: a missing or a null one there would
    // be a decorator with no expression, which the printer and ast::equal then dereference
    decorator.expr = fields.required_node("expr");
    decorator.comment = fields.comment_node("comment");
    fields.finish();
    return decorator;
}

Docstring read_docstring(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "Docstring");
    Docstring docstring(fields.text("docstring"));
    docstring.comment = fields.comment_node("comment");
    docstring.source = fields.text("source");
    fields.finish();
    return docstring;
}

TypeParam read_type_param(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "TypeParam");
    TypeParam param;
    param.name = fields.identifier("name");
    String const kind_name = fields.text("kind");
    param.kind = type_param_kind(std::string(kind_name.data(), kind_name.size()));
    param.bound = fields.node("bound");
    fields.finish();
    return param;
}

// the type parameters of a def, of a class and of a type alias (PEP 695): the parser leaves the
// bound of the ones it makes null
Array<TypeParam> read_type_params(Reader& reader) {
    Array<TypeParam> params;
    for (json::Value const& item: reader.array_of("type_params").as_array()) {
        params.push_back(read_type_param(reader, item));
    }
    return params;
}

// the decorators of a def and of a class: an object of the expression of the decorator and of
// the comment at the end of its line
Array<Decorator> read_decorators(Reader& reader) {
    Array<Decorator> decorators;
    for (json::Value const& item: reader.array_of("decorator_list").as_array()) {
        decorators.push_back(read_decorator(reader, item));
    }
    return decorators;
}

// the docstring of a def and of a class: the parser took the literal out of the body
// (Parser::extract_docstring), so the node keeps its text and the literal it was written as
Optional<Docstring> read_docstring(Reader& reader) {
    json::Value const* docstring = reader.optional("docstring");
    if (docstring == nullptr) {
        return Optional<Docstring>();
    }
    return Optional<Docstring>(read_docstring(reader, *docstring));
}

// the handlers of a try: one object per `except` (and one per `except*` of a `try: ... except* E:`
// of PEP 654). The pattern of a case and the body of a handler are read by the reader of the
// helper (read_pattern, node_list) so that the kind of the reader names the object they are in
Array<ExceptHandler> read_handlers(Reader& reader) {
    Array<ExceptHandler> handlers;
    for (json::Value const& item: reader.array_of("handlers").as_array()) {
        if (!item.is_object()) {
            throw AstJsonError(fmtstr("{}: a handler is an object", reader.kind));
        }
        Reader fields(reader.root, item, reader.options, reader.kind, reader.what);
        ExceptHandler handler;
        read_helper_location(handler, fields);
        handler.type = fields.optional_node("type");
        handler.name = fields.optional_identifier("name");
        handler.body = fields.stmt_nodes("body");
        handler.comment = fields.comment_node("comment");
        fields.finish();
        handlers.push_back(handler);
    }
    return handlers;
}

// the cases of a match: one object per `case`, its pattern, its guard and its body
Array<MatchCase> read_cases(Reader& reader) {
    Array<MatchCase> cases;
    for (json::Value const& item: reader.array_of("cases").as_array()) {
        if (!item.is_object()) {
            throw AstJsonError(fmtstr("{}: a case is an object", reader.kind));
        }
        Reader fields(reader.root, item, reader.options, reader.kind, reader.what);
        MatchCase match_case;
        read_helper_location(match_case, fields);
        match_case.pattern = read_pattern(reader, fields.required("pattern", "object"));
        match_case.guard = fields.optional_node("guard");
        match_case.body = fields.stmt_nodes("body");
        match_case.comment = fields.comment_node("comment");
        fields.finish();
        cases.push_back(match_case);
    }
    return cases;
}

// the patterns of a `match`: a pattern is a node of the family of the patterns, made under the
// root like every node of the document. The kinds the import reads are the eight of the patterns
// (LYTHON_IMPORT_PATTERNS, above); a document that holds another kind there is an AstJsonError
Pattern* read_pattern(Reader& reader, json::Value const& value) {
    if (!value.is_object()) {
        throw AstJsonError(fmtstr("{}: a pattern is an object", reader.kind));
    }
    json::Value const* kind = value.find("kind");
    if (kind == nullptr || !kind->is_string()) {
        throw AstJsonError(fmtstr("{}: a pattern has a kind", reader.kind));
    }
    std::string const name = kind->as_string();
#define CASE(node_kind) \
    if (name == #node_kind) { \
        return import_node<node_kind>(reader.root, value, reader.options, reader.depth + 1, \
                                      reader.kind.c_str(), reader.definitions); \
    }
    LYTHON_IMPORT_PATTERNS(CASE)
#undef CASE
    throw AstJsonError(fmtstr("the import does not read the kind `{}`", name));
}

JoinedStr::Part read_part(Reader& reader, json::Value const& value) {
    Reader fields = helper_reader(reader, value, "JoinedStr::Part");
    JoinedStr::Part part;
    part.start = fields.integer("start");
    part.fstring = fields.boolean("fstring");
    part.prefix = fields.text("prefix");
    part.quote = fields.text("quote");
    fields.finish();
    return part;
}

// the generators of a comprehension: one `for` and one `if` per iterable, at least one `for`
void read_generators(Reader& reader, Array<Comprehension>& generators) {
    for (json::Value const& item: reader.array_of("generators").as_array()) {
        generators.push_back(read_comprehension(reader, item));
    }
    if (generators.empty()) {
        throw AstJsonError("a comprehension holds at least one `for`");
    }
}

// the kinds the import reads: one `read` per kind, next to the `fields` of the same kind
#define LYTHON_FORWARD_READ(node_kind, read) \
    void read(Reader& reader, node_kind* n);
LYTHON_IMPORT_KINDS(LYTHON_FORWARD_READ)
#undef LYTHON_FORWARD_READ

// the patterns of a `match`: one `read` per pattern, next to the `fields` of the same pattern
#define LYTHON_FORWARD_PATTERN(node_kind) \
    void read(Reader& reader, node_kind* n);
LYTHON_IMPORT_PATTERNS(LYTHON_FORWARD_PATTERN)
#undef LYTHON_FORWARD_PATTERN

// the `read` of the kind T: the call is a template one, so the overloads of `read` (one per
// kind) are found here
template <typename T>
void read_dispatch(Reader& reader, T* node) {
    read(reader, node);
}

void read(Reader& reader, Module* n) {
    n->body = reader.optional_nodes<StmtNode>("body");
    // the text of the docstring: the parser took it out of the body (Parser::extract_docstring),
    // the module does not keep it
    reader.optional_text("docstring");
    reader.finish();
}
void read(Reader& reader, Expr* n) {
    n->value = reader.required_node("value");
    reader.finish();
}
void read(Reader& reader, Constant* n) {
    // the prefix of the literal (`u`, `r`, `b`, ...): a string or null. It is read before the
    // codec of the value: the printer writes a string literal as it was written, prefix included
    // (`u"text"`), and the codec reads the body of such a literal
    json::Value const* kind = reader.optional("kind");
    if (kind != nullptr) {
        if (!kind->is_string()) {
            throw AstJsonError(fmtstr("the member `kind` of the literal is {} and not a string",
                                      type_name(kind->data)));
        }
        n->kind = Optional<String>(String(kind->as_string().data(), kind->as_string().size()));
    }
    json::Value const& value = reader.required("value", "a value");
    // the literal as written: the printers write it back as it was written
    n->source = reader.text("source");
    n->set_value(value_from_json(value, reader.kind));
    reader.finish();
}
void read(Reader& reader, Name* n) {
    n->id = reader.identifier("id");
    n->ctx = optional_expr_context(reader, "ctx");
    reader.finish();
}
void read(Reader& reader, Assign* n) {
    n->targets = reader.expr_nodes("targets");
    n->value = reader.required_node("value");
    n->type_comment = reader.optional_text("type_comment");
    reader.finish();
}
void read(Reader& reader, BinOp* n) {
    n->left = reader.required_node("left");
    n->op = binary_operator(reader.string_of("op").as_string());
    n->right = reader.required_node("right");
    reader.finish();
}
void read(Reader& reader, UnaryOp* n) {
    n->op = unary_operator(reader.string_of("op").as_string());
    n->operand = reader.required_node("operand");
    reader.finish();
}
void read(Reader& reader, Compare* n) {
    n->left = reader.required_node("left");
    n->ops = reader.array<CmpOperator>("ops", [](json::Value const& value) {
        if (!value.is_string()) {
            throw AstJsonError("an operator of a compare is a string");
        }
        return cmp_operator(value.as_string());
    });
    n->comparators = reader.expr_nodes("comparators");
    // a chain of n terms holds n - 1 operators and n operands after the first: the printer prints
    // one operator between two operands, a compare of another length would print an operator with
    // no operand after it
    if (n->comparators.empty() || n->ops.size() != n->comparators.size()) {
        throw AstJsonError(fmtstr("Compare: a chain of {} terms holds {} operators, the document "
                                  "holds {}",
                                  n->comparators.size() + 1, n->comparators.size(),
                                  n->ops.size()));
    }
    reader.finish();
}
void read(Reader& reader, AugAssign* n) {
    n->target = reader.required_node("target");
    n->op = binary_operator(reader.string_of("op").as_string());
    n->value = reader.required_node("value");
    reader.finish();
}
void read(Reader& reader, Call* n) {
    n->func = reader.required_node("func");
    n->args = reader.expr_nodes("args");
    n->varargs = reader.expr_nodes("varargs");
    for (json::Value const& item: reader.array_of("keywords").as_array()) {
        n->keywords.push_back(read_keyword(reader, item));
    }
    n->comments = reader.comments("comments");
    reader.finish();
}
void read(Reader& reader, Return* n) {
    n->value = reader.optional_node("value");
    reader.finish();
}
void read(Reader& reader, Pass* n) { reader.finish(); }
void read(Reader& reader, Break* n) { reader.finish(); }
void read(Reader& reader, Continue* n) { reader.finish(); }
void read(Reader& reader, Delete* n) {
    n->targets = reader.expr_nodes("targets");
    if (n->targets.empty()) {
        throw AstJsonError("Delete: a delete holds the targets it deletes");
    }
    reader.finish();
}
void read(Reader& reader, Attribute* n) {
    n->value = reader.required_node("value");
    n->attr = reader.identifier("attr");
    n->ctx = optional_expr_context(reader, "ctx");
    reader.finish();
}
void read(Reader& reader, Subscript* n) {
    n->value = reader.required_node("value");
    // the slice may be null: sema builds a subscript whose slice is the type of an argument it has
    // no type of (`Iterable[<no type>]` of an unannotated parameter of a generic def), and the
    // export writes that slice as null
    n->slice = reader.node("slice");
    n->ctx = optional_expr_context(reader, "ctx");
    reader.finish();
}
void read(Reader& reader, Starred* n) {
    n->value = reader.required_node("value");
    n->ctx = optional_expr_context(reader, "ctx");
    reader.finish();
}
void read(Reader& reader, ListExpr* n) {
    n->elts = reader.expr_nodes("elts");
    n->ctx = optional_expr_context(reader, "ctx");
    n->comments = reader.comments("comments");
    reader.finish();
}
void read(Reader& reader, TupleExpr* n) {
    n->elts = reader.expr_nodes("elts");
    n->ctx = optional_expr_context(reader, "ctx");
    n->comments = reader.comments("comments");
    reader.finish();
}
void read(Reader& reader, Slice* n) {
    n->lower = reader.optional_node("lower");
    n->upper = reader.optional_node("upper");
    n->step = reader.optional_node("step");
    reader.finish();
}
void read(Reader& reader, BoolOp* n) {
    n->op = bool_operator(reader.string_of("op").as_string());
    n->values = reader.expr_nodes("values");
    // as a BoolOp: one value per operator and one more (`a and b and c` holds two operators and
    // three values). The parser counts them (BoolOp::opcount) and the printer prints one operator
    // per value after the first
    n->opcount = int(n->values.size()) - 1;
    if (n->opcount < 0) {
        throw AstJsonError("BoolOp: a boolean operator holds one value and one more");
    }
    reader.finish();
}
void read(Reader& reader, Lambda* n) {
    n->args = read_arguments(reader, reader.object_of("args"));
    n->body = reader.required_node("body");
    reader.finish();
}
void read(Reader& reader, IfExp* n) {
    n->test = reader.required_node("test");
    n->body = reader.required_node("body");
    n->orelse = reader.required_node("orelse");
    reader.finish();
}
void read(Reader& reader, NamedExpr* n) {
    n->target = reader.required_node("target");
    n->value = reader.required_node("value");
    reader.finish();
}
void read(Reader& reader, DictExpr* n) {
    // the keys hold null where the parser has none: `{**a, "b": 1}` unpacks a mapping
    n->keys = reader.nullable_nodes<ExprNode>("keys");
    n->values = reader.expr_nodes("values");
    // one value per entry, the keys of the unpackings hold no value
    if (n->keys.size() != n->values.size()) {
        throw AstJsonError(fmtstr("DictExpr: the document holds {} keys and {} values",
                                  n->keys.size(), n->values.size()));
    }
    n->comments = reader.comments("comments");
    reader.finish();
}
void read(Reader& reader, SetExpr* n) {
    n->elts = reader.expr_nodes("elts");
    n->comments = reader.comments("comments");
    reader.finish();
}
void read(Reader& reader, ListComp* n) {
    n->elt = reader.required_node("elt");
    read_generators(reader, n->generators);
    reader.finish();
}
void read(Reader& reader, GeneratorExp* n) {
    n->elt = reader.required_node("elt");
    read_generators(reader, n->generators);
    reader.finish();
}
void read(Reader& reader, SetComp* n) {
    n->elt = reader.required_node("elt");
    read_generators(reader, n->generators);
    reader.finish();
}
void read(Reader& reader, DictComp* n) {
    n->key = reader.required_node("key");
    n->value = reader.required_node("value");
    read_generators(reader, n->generators);
    reader.finish();
}
void read(Reader& reader, Await* n) {
    n->value = reader.required_node("value");
    reader.finish();
}
void read(Reader& reader, Yield* n) {
    n->value = reader.optional_node("value");
    n->parenthesized = reader.boolean("parenthesized");
    reader.finish();
}
void read(Reader& reader, YieldFrom* n) {
    n->value = reader.required_node("value");
    n->parenthesized = reader.boolean("parenthesized");
    reader.finish();
}
void read(Reader& reader, JoinedStr* n) {
    n->values = reader.expr_nodes("values");
    n->prefix = reader.text("prefix");
    n->quote = reader.text("quote");
    for (json::Value const& item: reader.array_of("parts").as_array()) {
        n->parts.push_back(read_part(reader, item));
    }
    reader.finish();
}
void read(Reader& reader, FormattedValue* n) {
    n->value = reader.required_node("value");
    json::Value const* conversion = reader.optional("conversion");
    n->conversion = Optional<ConversionKind>(
        conversion_kind(conversion == nullptr ? json::Value() : *conversion));
    // the format spec of a formatted value is a JoinedStr or nothing: a node of another kind
    // there is an error (the slot holds a JoinedStr*)
    n->format_spec = reader.node_of_kind<JoinedStr>("format_spec", "a format spec");
    n->debug_text = reader.text("debug_text");
    n->implicit_conversion = reader.boolean("implicit_conversion");
    reader.finish();
}
void read(Reader& reader, XML* n) {
    n->tag = reader.identifier("tag");
    for (json::Value const& item: reader.array_of("attributes").as_array()) {
        n->attributes.push_back(read_keyword(reader, item));
    }
    n->children = reader.expr_nodes("children");
    n->self_closing = reader.boolean("self_closing");
    reader.finish();
}
void read(Reader& reader, Comment* n) {
    n->comment = reader.text("comment");
    n->element = reader.integer("element");
    n->own_line = reader.boolean("own_line");
    reader.finish();
}
void read(Reader& reader, Placeholder* n) {
    n->expr = reader.required_node("expr");
    reader.finish();
}
void read(Reader& reader, Exported* n) { reader.finish(); }
void read(Reader& reader, InvalidStatement* n) { reader.finish(); }

// the statements with a body and the patterns of a `match`
void read(Reader& reader, FunctionDef* n) {
    n->name = reader.identifier("name");
    n->type_params = read_type_params(reader);
    n->args = read_arguments(reader, reader.object_of("args"));
    n->body = reader.stmt_nodes("body");
    n->decorator_list = read_decorators(reader);
    n->returns = reader.optional_node("returns");
    // the type comment of a def is a string and not an optional one (the parser leaves it empty)
    n->type_comment = reader.text("type_comment");
    n->docstring = read_docstring(reader);
    n->async = reader.boolean("async");
    reader.finish();
}
void read(Reader& reader, ClassDef* n) {
    n->name = reader.identifier("name");
    n->type_params = read_type_params(reader);
    n->bases = reader.expr_nodes("bases");
    for (json::Value const& item: reader.array_of("keywords").as_array()) {
        n->keywords.push_back(read_keyword(reader, item));
    }
    // the comments inside the parentheses of the bases and of the keywords
    n->comments = reader.comments("comments");
    n->body = reader.stmt_nodes("body");
    n->decorator_list = read_decorators(reader);
    n->docstring = read_docstring(reader);
    reader.finish();
}
void read(Reader& reader, AnnAssign* n) {
    n->target = reader.required_node("target");
    n->annotation = reader.required_node("annotation");
    n->value = reader.optional_node("value");
    n->simple = reader.integer("simple");
    reader.finish();
}
void read(Reader& reader, For* n) {
    n->target = reader.required_node("target");
    n->iter = reader.required_node("iter");
    n->body = reader.stmt_nodes("body");
    n->orelse = reader.stmt_nodes("orelse");
    // the type comment of a `for`: the parser leaves it empty, a document written by another tool
    // may hold null
    n->type_comment = reader.optional_text("type_comment");
    n->async = reader.boolean("async");
    n->else_comment = reader.comment_node("else_comment");
    reader.finish();
}
void read(Reader& reader, While* n) {
    n->test = reader.required_node("test");
    n->body = reader.stmt_nodes("body");
    n->orelse = reader.stmt_nodes("orelse");
    n->else_comment = reader.comment_node("else_comment");
    reader.finish();
}
void read(Reader& reader, If* n) {
    n->test = reader.required_node("test");
    n->body = reader.stmt_nodes("body");
    // the alternative representation of the elifs: one test and one body per `elif`, in the order
    // of the document. The parser keeps both representations, so both are read here
    n->tests = reader.expr_nodes("tests");
    Array<Array<StmtNode*>> bodies;
    for (json::Value const& item: reader.array_of("bodies").as_array()) {
        if (!item.is_array()) {
            throw AstJsonError(fmtstr("{}: the body of an `elif` is an array of statements",
                                      reader.kind));
        }
        bodies.push_back(reader.node_list<StmtNode>(item, "bodies"));
    }
    n->bodies = bodies;
    if (n->tests.size() != n->bodies.size()) {
        throw AstJsonError(fmtstr("If: the document holds {} tests and {} bodies",
                                  n->tests.size(), n->bodies.size()));
    }
    // one comment per `elif`, and null for the one the parser pushed back when it found no `else`
    n->tests_comment = reader.nullable_comments("tests_comment");
    if (n->tests_comment.size() != n->tests.size()) {
        throw AstJsonError(fmtstr("If: the document holds {} tests and {} comments",
                                  n->tests.size(), n->tests_comment.size()));
    }
    n->orelse = reader.stmt_nodes("orelse");
    n->else_comment = reader.comment_node("else_comment");
    reader.finish();
}
void read(Reader& reader, With* n) {
    Array<WithItem> items;
    for (json::Value const& item: reader.array_of("items").as_array()) {
        items.push_back(read_with_item(reader, item));
    }
    n->items = items;
    n->body = reader.stmt_nodes("body");
    n->type_comment = reader.optional_text("type_comment");
    n->async = reader.boolean("async");
    reader.finish();
}
void read(Reader& reader, Raise* n) {
    n->exc = reader.optional_node("exc");
    n->cause = reader.optional_node("cause");
    reader.finish();
}
void read(Reader& reader, Try* n) {
    n->body = reader.stmt_nodes("body");
    n->handlers = read_handlers(reader);
    n->orelse = reader.stmt_nodes("orelse");
    n->finalbody = reader.stmt_nodes("finalbody");
    n->is_star = reader.boolean("is_star");
    n->else_comment = reader.comment_node("else_comment");
    n->finally_comment = reader.comment_node("finally_comment");
    reader.finish();
}
void read(Reader& reader, Assert* n) {
    n->test = reader.required_node("test");
    n->msg = reader.optional_node("msg");
    reader.finish();
}
void read(Reader& reader, Import* n) {
    Array<Alias> names;
    for (json::Value const& item: reader.array_of("names").as_array()) {
        names.push_back(read_alias(reader, item));
    }
    n->names = names;
    reader.finish();
}
void read(Reader& reader, ImportFrom* n) {
    n->module = reader.optional_identifier("module");
    Array<Alias> names;
    for (json::Value const& item: reader.array_of("names").as_array()) {
        names.push_back(read_alias(reader, item));
    }
    n->names = names;
    // the comments inside the parentheses of the names
    n->comments = reader.comments("comments");
    // the level of a relative import: null for `from a import b`, an integer for `from . import a`
    json::Value const* level = reader.optional("level");
    if (level != nullptr) {
        if (!level->is_int()) {
            throw AstJsonError(fmtstr("{}: the member `level` is {} and not an integer",
                                      reader.kind, type_name(level->data)));
        }
        int64 number = level->as_int();
        // a relative import holds the number of its dots: a negative level is not one, and a
        // huge one would make the printer write that many dots
        if (number < 0 || number > max_import_level) {
            throw AstJsonError(fmtstr("{}: the member `level` is {} and not a level of an "
                                      "import between 0 and {}",
                                      reader.kind, number, max_import_level));
        }
        n->level = Optional<int>(int(number));
    }
    reader.finish();
}
void read(Reader& reader, Global* n) {
    n->names = reader.array<Identifier>("names", [](json::Value const& value) {
        if (!value.is_string()) {
            throw AstJsonError("a name of a global is a string");
        }
        return lython::identifier(String(value.as_string().data(), value.as_string().size()));
    });
    reader.finish();
}
void read(Reader& reader, Nonlocal* n) {
    n->names = reader.array<Identifier>("names", [](json::Value const& value) {
        if (!value.is_string()) {
            throw AstJsonError("a name of a nonlocal is a string");
        }
        return lython::identifier(String(value.as_string().data(), value.as_string().size()));
    });
    reader.finish();
}
void read(Reader& reader, TypeAlias* n) {
    n->name = reader.identifier("name");
    n->type_params = read_type_params(reader);
    n->value = reader.required_node("value");
    reader.finish();
}
void read(Reader& reader, Match* n) {
    n->subject = reader.required_node("subject");
    n->cases = read_cases(reader);
    reader.finish();
}
void read(Reader& reader, Inline* n) {
    n->body = reader.stmt_nodes("body");
    reader.finish();
}
void read(Reader& reader, FunctionType* n) {
    // the arguments of a type: the types of its arguments, an array of node documents
    n->argtypes = read_type_arguments(reader, reader.array_of("argtypes"), "FunctionType");
    n->returns = reader.node("returns");
    reader.finish();
}

// the type expressions: sema makes them and the parser does not, so a document of a module that
// was only parsed holds none of them. They are read here all the same: a tool that reads the
// document of an analysed module (a hover over an annotation, a definition that crosses a module)
// reads the tree it is given, and a kind the import refuses there is a kind it drops.
//
// The slots below are read as the ones sema fills: a type of an element of a container is null for
// an empty literal (`x = []` is an ArrayType with no value, `{}` a DictType with no key and no
// value), the tuple type of an empty tuple holds no element, and an argument of an arrow is null
// for a parameter sema has no type of. The import reads those as null, as the tree sema made them
void read(Reader& reader, DictType* n) {
    n->key = reader.node("key");
    n->value = reader.node("value");
    reader.finish();
}
void read(Reader& reader, ArrayType* n) {
    n->value = reader.node("value");
    reader.finish();
}
void read(Reader& reader, SetType* n) {
    n->value = reader.node("value");
    reader.finish();
}
void read(Reader& reader, TupleType* n) {
    // the types of the elements: null for an element of a type sema does not know, and no element
    // at all for the type of an empty tuple (`()`), which is a tuple type of no element
    n->types = reader.nullable_nodes<ExprNode>("types");
    n->variadic = reader.boolean("variadic");
    reader.finish();
}
void read(Reader& reader, Arrow* n) {
    // the arguments of a type are the types of its arguments (the arguments of an arrow sema built
    // -- names, defaults, kwonly -- are not in the document). An argument is null for a parameter
    // sema has no type of
    n->args = read_type_arguments(reader, reader.array_of("args"), "Arrow");
    n->returns = reader.node("returns");
    n->variadic = reader.boolean("variadic");
    reader.finish();
}
void read(Reader& reader, ClassType* n) {
    // the class of the type: a reference to it (its name and its id), looked up in the tree the
    // import is making, so the type holds the class of that tree and not a copy of it
    n->def = (ClassDef*)reader.definition_ref("def", "the definition of a class type",
                                             {NodeKind::ClassDef});
    reader.finish();
}
void read(Reader& reader, BuiltinType* n) {
    n->name = reader.identifier("name");
    // the native macro of a builtin type is a function pointer: the document holds the name of the
    // type and nothing else, so the imported type is the lookup of that name and not the one sema
    // built (docs/ast.rst)
    reader.finish();
}
void read(Reader& reader, TypeVarType* n) {
    n->name = reader.identifier("name");
    // the definition the parameter belongs to: two `def f[T]` hold two different T, and equal()
    // tells them apart by that pointer. It is a reference to the definition, looked up in the tree
    // the import is making, and only a definition declares a type variable.
    //
    // Null when the document holds none: sema copies a type across modules without its def
    // (LY_COPY_TYPE, src/sema/sema.cpp), so a type variable of a definition of another module has
    // no def and the export writes no `def` for it. The imported type variable holds none too
    // (docs/ast.rst)
    json::Value const* reference = reader.optional("def");
    if (reference != nullptr && !reference->is_null()) {
        n->def = reader.definition_ref("def", "the definition of a type variable",
                                       {NodeKind::FunctionDef, NodeKind::ClassDef,
                                        NodeKind::TypeAlias});
    }
    reader.finish();
}

// the modules of an interactive session and of a compile: the parser makes them (parse_interactive,
// parse_expression) and a tool that reads the document of one of them reads it here
void read(Reader& reader, Interactive* n) {
    n->body = reader.stmt_nodes("body");
    reader.finish();
}
void read(Reader& reader, Expression* n) {
    n->body = reader.required_node("body");
    reader.finish();
}

// the patterns of a `match`: one `read` per pattern, next to the `fields` of the same pattern
void read(Reader& reader, MatchValue* n) {
    n->value = reader.required_node("value");
    reader.finish();
}
void read(Reader& reader, MatchSingleton* n) {
    // the parser makes a MatchSingleton for None, True and False only (Parser::parse_pattern_1):
    // the value is a value of the stack, never an allocated one. MatchSingleton frees its value
    // through its own `deleter`, which the parser never sets, so an allocated value read here
    // (a str, a bytes, a BigInt) would never be freed: the three the parser makes are the only
    // ones the import reads
    json::Value const& value = reader.required("value", "a value");
    if (!value.is_null() && !value.is_bool()) {
        throw AstJsonError(fmtstr(
            "{}: the member `value` is {} and not None, True or False", reader.kind,
            type_name(value.data)));
    }
    n->value = value.is_null() ? make_value<_None>() : make_value<bool>(value.as_bool());
    reader.finish();
}
void read(Reader& reader, MatchSequence* n) {
    n->patterns = reader.array<Pattern*>("patterns", [&](json::Value const& value) {
        return read_pattern(reader, value);
    });
    // as written: `[a, b]`, `(a, b)` or `a, b` (case a, b:). The export writes one character
    json::Value const& open = reader.required("open", "string");
    if (!open.is_string() || open.as_string().size() != 1) {
        throw AstJsonError(fmtstr("{}: the member `open` is {} and not a character", reader.kind,
                                  type_name(open.data)));
    }
    char const bracket = open.as_string()[0];
    if (bracket != '[' && bracket != '(') {
        throw AstJsonError(fmtstr("{}: the member `open` is `{}`", reader.kind,
                                  std::string(1, bracket)));
    }
    n->open = bracket;
    reader.finish();
}
void read(Reader& reader, MatchMapping* n) {
    n->keys = reader.expr_nodes("keys");
    n->patterns = reader.array<Pattern*>("patterns", [&](json::Value const& value) {
        return read_pattern(reader, value);
    });
    if (n->keys.size() != n->patterns.size()) {
        throw AstJsonError(fmtstr("MatchMapping: the document holds {} keys and {} patterns",
                                  n->keys.size(), n->patterns.size()));
    }
    n->rest = reader.optional_identifier("rest");
    reader.finish();
}
void read(Reader& reader, MatchClass* n) {
    n->cls = reader.required_node("cls");
    n->patterns = reader.array<Pattern*>("patterns", [&](json::Value const& value) {
        return read_pattern(reader, value);
    });
    n->kwd_attrs = reader.array<Identifier>("kwd_attrs", [](json::Value const& value) {
        if (!value.is_string()) {
            throw AstJsonError("an attribute of a class pattern is a string");
        }
        return lython::identifier(String(value.as_string().data(), value.as_string().size()));
    });
    n->kwd_patterns = reader.array<Pattern*>("kwd_patterns", [&](json::Value const& value) {
        return read_pattern(reader, value);
    });
    if (n->kwd_attrs.size() != n->kwd_patterns.size()) {
        throw AstJsonError(fmtstr("MatchClass: the document holds {} attributes and {} patterns",
                                  n->kwd_attrs.size(), n->kwd_patterns.size()));
    }
    reader.finish();
}
void read(Reader& reader, MatchStar* n) {
    n->name = reader.optional_identifier("name");
    reader.finish();
}
void read(Reader& reader, MatchAs* n) {
    // `case a as b`: the pattern is null for a bare `case b`
    json::Value const* pattern = reader.optional("pattern");
    if (pattern != nullptr && !pattern->is_null()) {
        n->pattern = Optional<Pattern*>(read_pattern(reader, *pattern));
    }
    n->name = reader.optional_identifier("name");
    reader.finish();
}
void read(Reader& reader, MatchOr* n) {
    n->patterns = reader.array<Pattern*>("patterns", [&](json::Value const& value) {
        return read_pattern(reader, value);
    });
    if (n->patterns.empty()) {
        throw AstJsonError("MatchOr: a pattern of an `or` holds one pattern and one more");
    }
    reader.finish();
}

// the kinds the import does not read: the kinds the VM makes (see docs/ast.rst)
[[noreturn]] void import_unsupported(json::Value const& value) {
    json::Value const* kind = value.find("kind");
    throw AstJsonError(fmtstr("the import does not read the kind `{}`",
                             kind != nullptr && kind->is_string() ? kind->as_string()
                                                                  : std::string("<unknown>")));
}

// the location a node keeps: a Statement and an Expression both hold a CommonAttributes, a
// Module holds none
CommonAttributes* location_of(Node* node) {
    switch (node->family()) {
    case NodeFamily::Expression: return (CommonAttributes*)(ExprNode*)node;
    case NodeFamily::Statement: return (CommonAttributes*)(StmtNode*)node;
    case NodeFamily::Pattern: return (CommonAttributes*)(Pattern*)node;
    default: return nullptr;
    }
}

// the location of a helper: the members of its range, the unknown ones left at the default of the
// AST (-2, an empty Optional). The range is a member of the object of the helper, read through
// its reader
void read_helper_location(CommonAttributes& attributes, Reader& reader) {
    json::Value const* range = reader.optional("range");
    if (range == nullptr) {
        return;
    }
    if (!range->is_object()) {
        throw AstJsonError(fmtstr("{}: the member `range` is {} and not an object", reader.kind,
                                 type_name(range->data)));
    }
    Reader fields(*range, reader.kind, "range");
    attributes.lineno = fields.optional_int("lineno").fold(-2);
    attributes.col_offset = fields.optional_int("col_offset").fold(-2);
    attributes.end_lineno = fields.optional_int("end_lineno");
    attributes.end_col_offset = fields.optional_int("end_col_offset");
    // a member the import does not read of the range is an error of the range
    fields.finish();
}

// the location of a node: the members of its range, the unknown ones left at the default of the
// AST (-2, an empty Optional). The range is read through the reader of the node, so a member the
// import does not read of it is an error of the node.
//
// The range is the first member of the document of a node, so the reader of the node reads it
// before its fields: a member the import does not read of the range is an error of the range, and
// the reader of the fields never sees it
template <typename T>
void read_location(T* node, Reader& reader) {
    json::Value const* range = reader.optional("range");
    if (range == nullptr) {
        return;
    }
    if (!range->is_object()) {
        throw AstJsonError(fmtstr("{}: the member `range` is {} and not an object", reader.kind,
                                 type_name(range->data)));
    }
    CommonAttributes* attributes = location_of(node);
    if (attributes == nullptr) {
        return;
    }
    Reader fields(*range, reader.kind, "range");
    attributes->lineno = fields.optional_int("lineno").fold(-2);
    attributes->col_offset = fields.optional_int("col_offset").fold(-2);
    attributes->end_lineno = fields.optional_int("end_lineno");
    attributes->end_col_offset = fields.optional_int("end_col_offset");
    // a member the import does not read of the range is an error of the range
    fields.finish();
}

// the `type` member of a node: a Name node holding the printed type (ImportOptions::import_types).
// Lossy: a printed type is not a type expression, the sema types of the imported tree are not
// filled in, and only the type of a Name can hold one (the type of a FunctionDef is an Arrow and
// the type of a ClassDef a ClassType: the text of the type of a def is read back nowhere)
void read_type(Node* node, Reader& reader) {
    json::Value const* type = reader.optional("type");
    if (!reader.options.import_types || type == nullptr || !type->is_string()) {
        return;
    }
    String const printed(type->as_string().data(), type->as_string().size());
    // an empty printed type is no type: a Name of no name would print as `0`
    if (printed.empty()) {
        return;
    }
    if (Name* name_node = cast<Name>(node)) {
        // the type of a Name is a Name holding the printed text: the node is made under the tree
        // (new_object), like every node of the import, and it holds the text as its name
        Name* text = node->new_object<Name>();
        text->id = lython::identifier(printed);
        name_node->type = text;
    }
}

// the name of a kind, as the document writes it: the name of the enumerator (the document holds
// the C++ name of the kind, `Expr`, `Assign`, `AugAssign`, ...). `str(kind)` is the name of the
// printer, which spells some of them differently (`exprstmt`, `assign`, `augassign`): the kinds
// are named here by LYTHON_IMPORT_KINDS and by LYTHON_IMPORT_PATTERNS, so the macros do it
template <typename T>
char const* kind_name() {
#define LYTHON_KIND_OF(node_kind, read) \
    if constexpr (std::is_same<T, node_kind>::value) { return #node_kind; }
    LYTHON_IMPORT_KINDS(LYTHON_KIND_OF)
#undef LYTHON_KIND_OF
#define LYTHON_PATTERN_OF(node_kind) \
    if constexpr (std::is_same<T, node_kind>::value) { return #node_kind; }
    LYTHON_IMPORT_PATTERNS(LYTHON_PATTERN_OF)
#undef LYTHON_PATTERN_OF
    return "";
}

// the node of the document, made under `root`: the kind of the document is the kind of the node
// (import_any dispatches on it), the readers are the `read` of LYTHON_IMPORT_KINDS
template <typename T>
T* import_node(Node* root, json::Value const& value, ImportOptions const& options, int depth,
               char const* where, std::map<uint32, Node*>* definitions) {
    return import_into<T>(root, static_cast<T*>(nullptr), value, options, depth, where,
                          definitions);
}

// the node of the document of a kind. `existing` is null: the node is made under `root`
// (new_object). `existing` is a node of the same kind: the document is read into it and it is
// not made a second time -- the module of import_module is of that kind, and a module made under
// the module would hold the body of the document while the module the caller gets keeps none
template <typename T>
T* import_into(Node* root, T* existing, json::Value const& value, ImportOptions const& options,
                int depth, char const* where, std::map<uint32, Node*>* definitions) {
    check_recursion(depth);
    if (!value.is_object()) {
        throw AstJsonError(fmtstr("a node is an object ({} of {} holds {})",
                                  where != nullptr && std::strcmp(where, "") != 0 ? where
                                                                                  : "<none>",
                                  kind_name<T>(), type_name(value.data)));
    }
    Reader reader(root, value, options, "the node");
    reader.depth = depth;
    reader.definitions = definitions;
    json::Value const* kind = reader.optional("kind");
    if (kind == nullptr || !kind->is_string()) {
        throw AstJsonError("a node has a kind");
    }
    std::string const name = kind->as_string();
    reader.kind = name;
    std::string const expected = kind_name<T>();
    if (name != expected) {
        throw AstJsonError(fmtstr("{}: the document says `{}`, not `{}`", where, name, expected));
    }

    T* node = existing == nullptr ? root->new_object<T>() : existing;
    // the id is read whether the import numbers the nodes or not: a document with `assign_ids`
    // false holds no id (the export writes them and the reader gives them back), so the member is
    // still read here and a node of such a document keeps id 0
    json::Value const* id = reader.optional("id");
    if (options.assign_ids && id != nullptr) {
        if (!id->is_int()) {
            throw AstJsonError(fmtstr("{}: the member `id` is {} and not an integer", name,
                                      type_name(id->data)));
        }
        int64 number = id->as_int();
        if (number < 0 || number > int64(std::numeric_limits<uint32>::max())) {
            throw AstJsonError(fmtstr("{}: the member `id` is out of range", name));
        }
        if (number > 0) {
            node->Node::id = uint32(number);
            // the node is in the tree by the id the document names: a reference the document holds
            // for another node (the `def` of a ClassType) is looked up in this table
            if (reader.definitions != nullptr) {
                (*reader.definitions)[node->Node::id] = node;
            }
        }
    }
    read_location(node, reader);
    read_type(node, reader);
    // the members of the node: the reader of the kind reads them, the members it never read are
    // an error (Reader::finish)
    Reader fields(root, reader.object_of("fields"), options, name, name);
    fields.depth = depth;
    // the table of the nodes of the tree by id: the fields reader is the one the readers of the
    // members are made with, and a member that holds a reference to a node of that tree (the `def`
    // of a ClassType) looks it up in it
    fields.definitions = reader.definitions;
    // the comment at the end of the line of a statement: the export writes it as a member of the
    // fields of every statement, so the reader of the fields reads it whatever the kind is. It is
    // read before read_dispatch so that the finish() inside each read() does not report it as
    // unread. A comment is a Comment node whatever the kind of the statement that holds it is
    // (the export writes one for every statement), so it is read here and not by the reader of a
    // member: the member of a statement holds one node, and that node is a Comment
    json::Value const* comment = fields.optional("comment");
    if (comment != nullptr && !comment->is_null() && node->Node::kind != NodeKind::Comment) {
        // the export writes the comment of a statement as a member of its fields whatever the kind
        // of the statement is, and the import reads it whatever the kind is too. A comment the
        // document holds as null is no comment (the export writes the ones a statement has not as
        // null), and a statement of another family (an expression of the body of a module) holds
        // no comment
        Comment* text = fields.node_of_kind<Comment>("comment", "a comment");
        if (node->family() == NodeFamily::Statement) {
            ((StmtNode*)node)->comment = text;
        } else {
            // a node of another family (a Comment is an expression): the member is read and the
            // node keeps no comment of its own
            (void)text;
        }
    }
    fields.mark("comment");
    read_dispatch<T>(fields, node);
    // the members of the document the readers of the fields did not see: the range (read_location),
    // the type (read_type) and the id, each read once by the reader of the node
    reader.finish();
    return node;
}

// the node of the document, of the kind it names: the entry point of the readers, the one
// import_node and import_module use
Node* import_any(Node* root, json::Value const& value, ImportOptions const& options, int depth,
                 char const* where, std::map<uint32, Node*>* definitions) {
    check_recursion(depth);
    if (!value.is_object()) {
        throw AstJsonError("a node is an object");
    }
    Reader reader(root, value, options, "the node");
    reader.depth = depth;
    reader.definitions = definitions;
    json::Value const* kind = reader.optional("kind");
    if (kind == nullptr || !kind->is_string()) {
        throw AstJsonError("a node has a kind");
    }
    std::string const name = kind->as_string();
    reader.kind = name;
    NodeKind const found = node_of_kind(name);
    // the kinds the import does not read: the kinds the VM makes (docs/ast.rst). They are not in
    // LYTHON_IMPORT_KINDS and not in LYTHON_IMPORT_PATTERNS, so the message names the kind
    if (found == NodeKind::Invalid) {
        throw AstJsonError(fmtstr("the import does not read the kind `{}`", name));
    }
#define CASE(node_kind, read) \
    if (found == NodeKind::node_kind) { \
        return import_node<node_kind>(root, value, options, depth, where, definitions); \
    }
    LYTHON_IMPORT_KINDS(CASE)
#undef CASE
    // a kind that is a pattern: the patterns are read by the member that holds one
    // (read_pattern), and a document that holds one where no pattern is read is an error
    throw AstJsonError(fmtstr("the import does not read the kind `{}`", name));
}

// the options of the reader of a plain object: it makes no node, so it never numbers one
ImportOptions const& empty_options() {
    static ImportOptions const options;
    return options;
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

// the nesting of a document is counted by check_recursion at every entry (the depth is carried
// through the readers); the error it throws is turned into an AstJsonError here, so a tool that
// reads a document catches one kind of error whatever the platform (WebAssembly has no
// measurable JS stack, and the limit there is a fixed depth)
template <typename Fun>
auto import_guarded(Fun&& fun) -> decltype(fun()) {
    try {
        return fun();
    } catch (RecursionDepthError const&) {
        throw AstJsonError("the document nests deeper than the recursion limit");
    }
}

// every node of the tree under `root`, in the order the tree walk visits them: the nodes of a
// tree the import reads a document into, so a reference the document holds for a definition of
// that tree (the `def` of a ClassType and of a TypeVarType) is looked up by its id
Array<Node*> tree_nodes(Node* root) {
    Array<Node*> nodes;
    if (root == nullptr) {
        return nodes;
    }
    nodes.push_back(root);
    for (size_t index = 0; index < nodes.size(); ++index) {
        Node* node = nodes[index];
        for (GCObject* child: node->get_children()) {
            if (Node* sub = dynamic_cast<Node*>(child)) {
                nodes.push_back(sub);
            }
        }
    }
    return nodes;
}

Node* import_node(Node* root, json::Value const& value, ImportOptions const& options, Node* into) {
    if (root == nullptr) {
        throw AstJsonError("the import needs the node the tree belongs to");
    }
    // the nodes the document numbers are looked up by id when a reference names one (the `def` of a
    // ClassType and of a TypeVarType): the nodes of the tree the document is read into, or an empty
    // table when the document is read on its own -- a document of a fragment holds no definition to
    // refer to, so a reference there is an error
    std::map<uint32, Node*> definitions;
    if (into != nullptr) {
        for (Node* node: tree_nodes(into)) {
            if (node->id != 0) {
                definitions[node->id] = node;
            }
        }
    }
    return import_guarded(
        [&] { return import_any(root, value, options, 0, "", &definitions); });
}

// the nodes of the tree `root`, by the id the document gives them: a reference the document holds
// for a definition of that tree (the `def` of a ClassType and of a TypeVarType) is looked up by
// that number
std::map<uint32, Node*> definition_ids(Node* root) {
    std::map<uint32, Node*> definitions;
    for (Node* node: tree_nodes(root)) {
        if (node->id != 0) {
            definitions[node->id] = node;
        }
    }
    return definitions;
}

// the ids of the document are the ids of the nodes: the sequence of NodeIds is opened for the time
// the document is read (as Parser::parse_module does) and closed when it is read
struct IdsOfTheDocument {
    bool opened;
    IdsOfTheDocument(ImportOptions const& options): opened(options.assign_ids) {
        if (opened) {
            NodeIds::begin();
        }
    }
    ~IdsOfTheDocument() {
        if (opened) {
            NodeIds::end();
        }
    }
};

// the module of the document, made under `root` and read into it. The nodes of the document are
// made under `root` (Node::new_object), the reference the document holds for a definition of that
// tree is looked up in it, and the module is not owned by the import: the caller owns the tree and
// deletes it. Null: the module of the document is made with `new`, like the one of
// Parser::parse_module, and the caller owns that module
Module* import_into_module(Module* root, json::Value const& value,
                           ImportOptions const& options) {
    IdsOfTheDocument const ids(options);
    // the nodes of the tree by the id the document gives them: a reference the document holds for
    // a definition of that tree is looked up here, so the type holds the definition of that tree
    // and not a copy of it
    std::map<uint32, Node*> definitions = definition_ids(root);
    import_guarded(
        [&] { import_into<Module>(root, root, value, options, 0, "", &definitions); });
    return root;
}

// the module of the document, made with `new` like the module of Parser::parse_module: the caller
// owns it and deletes it. `into` is a module of the tree the document is read into: the document
// is read into that module and the caller owns it and deletes it, as it owns every tree
std::unique_ptr<Module> import_module(json::Value const& value, ImportOptions const& options,
                                     Module* into) {
    if (into != nullptr) {
        return std::unique_ptr<Module>(import_into_module(into, value, options));
    }

    // the module is made with `new`, like the one of Parser::parse_module: the caller owns it
    IdsOfTheDocument const ids(options);

    uint32 id = 0;
    if (options.assign_ids) {
        json::Value const* member = value.find("id");
        id = member != nullptr && member->is_int() && member->as_int() > 0 ? uint32(member->as_int())
                                                                           : NodeIds::next();
    }
    // the module is owned by the caller only once the document is read: a document the import
    // does not read throws, and the module it made with the partial tree under it is freed here
    std::unique_ptr<Module> module(new Module(id));
    module->class_id = meta::type_id<Module>();

    // the nodes the document numbers, by the id the document gives them: a reference the document
    // holds for a definition (the `def` of a ClassType and of a TypeVarType) is looked up here, so
    // the imported tree holds the definition of that tree and not a copy of it
    std::map<uint32, Node*> definitions;
    if (options.assign_ids) {
        definitions[module->Node::id] = module.get();
    }

    // the module is the root and the node the document is read into: every other node of the
    // document is made under it, and no second module is made under it (a module under the module
    // would hold the body of the document while this one keeps none)
    import_guarded(
        [&] { import_into<Module>(module.get(), module.get(), value, options, 0, "", &definitions); });
    return module;
}

Node* import_json(Node* root, std::string_view text, ImportOptions const& options) {
    return import_node(root, json::parse(text), options);
}

std::unique_ptr<Module> import_module_json(std::string_view text, ImportOptions const& options,
                                           Module* into) {
    return import_module(json::parse(text), options, into);
}

}  // namespace lython

// the node of the document of a kind the caller names: the definition of the template above (it
// is out of the anonymous namespace of the file, so a tool that reads a fragment of a document --
// a pattern, a type expression -- can name the kind it reads)
namespace lython {

template <typename T>
T* import_node(Node* root, json::Value const& value, ImportOptions const& options, Node* into) {
    // the nodes of the tree the document is read into, by the id the document gives them: a
    // reference the document holds for a definition of that tree (the `def` of a ClassType and of
    // a TypeVarType) is looked up here. Null: the table is empty, a document of a fragment holds
    // no definition to refer to, so a reference the document holds is an error
    std::map<uint32, Node*> definitions;
    if (into != nullptr) {
        for (Node* node: tree_nodes(into)) {
            if (node->id != 0) {
                definitions[node->id] = node;
            }
        }
    }
    return import_node<T>(root, value, options, 0, "", &definitions);
}

// every kind the import reads is instantiated here, so a tool that names one of them links: the
// header says a tool names the kind it reads (import_node<MatchSequence>), and a kind that is
// declared and not instantiated would be a link error. The two lists are the ones the readers are
// generated from, so the kinds of the two lists are exactly the ones the import reads
#define LYTHON_INSTANTIATE(node_kind, _) \
    template node_kind* import_node<node_kind>(Node*, json::Value const&, ImportOptions const&, \
                                              Node*);
LYTHON_IMPORT_KINDS(LYTHON_INSTANTIATE)
#undef LYTHON_INSTANTIATE
#define LYTHON_INSTANTIATE_PATTERN(node_kind) \
    template node_kind* import_node<node_kind>(Node*, json::Value const&, ImportOptions const&, \
                                              Node*);
LYTHON_IMPORT_PATTERNS(LYTHON_INSTANTIATE_PATTERN)
#undef LYTHON_INSTANTIATE_PATTERN

}  // namespace lython
