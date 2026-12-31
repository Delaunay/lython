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
    String kind = "TypeVar";
    switch (param.kind) {
    case TypeParam::TypeVar: break;
    case TypeParam::TypeVarTuple: kind = "TypeVarTuple"; break;
    case TypeParam::ParamSpec: kind = "ParamSpec"; break;
    }
    return Fields()("name", param.name)("kind", String(kind))("bound", param.bound).value();
}

json::Value to_json(JoinedStr::Part const& part) {
    return Fields()("start", int(part.start))("fstring", part.fstring)("prefix", part.prefix)(
               "quote", part.quote)
        .value();
}

// the value of a Constant and of a MatchSingleton as JSON, and back: the encoding is the table
// of docs/ast.rst. The scalars of the helpers are read by the reader below.
json::Value value_json(Value const& value);
Value       value_from_json(json::Value const& value, char const* where);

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
        // the bytes as hex digits: the data holds any byte, a JSON string is UTF-8 text
        String const& data = value.as<Bytes const&>().data;
        static char const digits[] = "0123456789abcdef";
        String out;
        out.reserve(data.size() * 2);
        for (char byte: data) {
            unsigned char c = unsigned(char(byte));
            out.push_back(digits[c >> 4]);
            out.push_back(digits[c & 0x0F]);
        }
        return json::Value(std::string(out.data(), out.size()));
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

// the digits of an integer, `-` included: the text of one that does not fit in 64 bits
bool is_integer_text(std::string const& text) {
    if (text.empty()) {
        return false;
    }
    std::size_t first = text[0] == '-' || text[0] == '+' ? 1 : 0;
    if (first >= text.size()) {
        return false;
    }
    for (std::size_t i = first; i < text.size(); i++) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
    }
    return true;
}

// an even number of hex digits: the bytes of a Bytes value
bool is_hex_text(std::string const& text) {
    if (text.empty() || text.size() % 2 != 0) {
        return false;
    }
    for (char c: text) {
        bool digit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!digit) {
            return false;
        }
    }
    return true;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return c - 'A' + 10;
}

bool decode_hex(std::string const& text, String& out) {
    if (!is_hex_text(text)) {
        return false;
    }
    out = String();
    out.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        out.push_back(char(hex_value(text[i]) * 16 + hex_value(text[i + 1])));
    }
    return true;
}

// the body of the literal of one quote: the characters between the two quotes, escapes read
std::string unescape(std::string const& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); i++) {
        if (text[i] != '\\') {
            out.push_back(text[i]);
            continue;
        }
        if (i + 1 >= text.size()) {
            out.push_back('\\');
            break;
        }
        char const escaped = text[++i];
        switch (escaped) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'a': out.push_back('\a'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'v': out.push_back('\v'); break;
            case '\\': out.push_back('\\'); break;
            case '\'': out.push_back('\''); break;
            case '"': out.push_back('"'); break;
            case '\n': break;  // a backslash at the end of a line of a triple quoted literal
            case 'x': {
                if (i + 2 < text.size()) {
                    String decoded;
                    if (decode_hex(text.substr(i + 1, 2), decoded)) {
                        out.append(decoded.data(), decoded.size());
                        i += 2;
                        continue;
                    }
                }
                out.push_back('\\');
                out.push_back(escaped);
                break;
            }
            default:
                out.push_back('\\');
                out.push_back(escaped);
                break;
        }
    }
    return out;
}

// the value of the document: the inverse of value_json. Every value is made through the factory
// of its type (make_bytes, make_bigint, make_ellipsis, make_imaginary, make_value<T>): the
// factories register the destructor of the value and Constant::~Constant frees it through that
// one, a value made any other way is freed with the wrong one
Value value_from_json(json::Value const& value, std::string const& where) {
    if (value.is_null()) {
        return make_value<_None>();
    }
    if (value.is_bool()) {
        return make_value<bool>(value.as_bool());
    }
    if (value.is_int()) {
        int64 number = value.as_int();
        if (number >= int64(std::numeric_limits<int32>::min())
            && number <= int64(std::numeric_limits<int32>::max())) {
            return make_value<int32>(int32(number));
        }
        if (number >= 0) {
            return make_value<uint64>(uint64(number));
        }
        return make_value<int64>(number);
    }
    if (value.is_float()) {
        double number = value.as_float();
        if (std::isnan(number) || std::isinf(number)) {
            throw AstJsonError(fmtstr("{}: a value cannot be NaN or infinity", where));
        }
        return make_value<float64>(number);
    }
    if (value.is_object()) {
        // the parts of an imaginary
        json::Value const* real = value.find("real");
        json::Value const* imag = value.find("imaginary");
        if (real == nullptr || imag == nullptr || (!real->is_int() && !real->is_float())
            || (!imag->is_int() && !imag->is_float())) {
            throw AstJsonError(fmtstr("{}: an imaginary is an object of real and imaginary", where));
        }
        float64 real_part = real->as_float();
        float64 imag_part = imag->as_float();
        if (real_part == 0) {
            // the parser makes an imaginary with no real part: make_imaginary leaves it at 0
            return make_imaginary(imag_part);
        }
        return make_complex(real_part, imag_part);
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
    // the printer writes a str as a quoted literal: `"a\tb"`, `'text'`, `"""a"""`, and the
    // prefix of the source when the source had one (`u"text"`, `r'raw'`). A literal of three
    // quotes keeps its body as it is (its escapes are the ones of the document), a literal of one
    // quote is unescaped. It comes first: a str of hex digits or of digits would be read as bytes
    // or as an integer written as text
    if (text.size() >= 6 && text.compare(0, 3, "\"\"\"") == 0
        && text.compare(text.size() - 3, 3, "\"\"\"") == 0) {
        return make_value<String>(String(text.data() + 3, text.size() - 6));
    }
    if (text.size() >= 2) {
        // the first quote of the literal: the prefix of the source is before it
        std::size_t open = 0;
        while (open + 1 < text.size() && text[open] != '\'' && text[open] != '"') {
            open++;
        }
        if (open + 1 < text.size() && text.back() == text[open]) {
            // the escapes of the literal are read here: the body is the text between the quotes
            std::string const body(text.data() + open + 1, text.size() - open - 2);
            std::string const out = unescape(body);
            return make_value<String>(String(out.data(), out.size()));
        }
    }
    // the bytes as hex digits: the data holds any byte, a JSON string is UTF-8 text
    if (is_hex_text(text)) {
        String data;
        if (decode_hex(text, data)) {
            return make_bytes(data);
        }
    }
    // an integer written as text: the digits of one that does not fit in 64 bits, or the one of
    // a document written by another tool
    if (is_integer_text(text)) {
        String digits(text.data(), text.size());
        String error;
        Value  number;
        if (parse_int_literal(digits, number, error)) {
            return number;
        }
    }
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
void fields(Fields& f, TupleType const* n) { f("types", n->types); }
void fields(Fields& f, Arrow const* n) { f("args", n->args)("returns", n->returns); }
void fields(Fields& f, ClassType const* n) {
    f("name", n->def != nullptr ? n->def->name : StringRef());
}
void fields(Fields& f, BuiltinType const* n) { f("name", n->name); }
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

// the readers of the members of an object: a member is read once, a member of the document that
// is never read is an error (Reader::finish): a field the import does not read is a field the
// export writes and the import drops, and that must not go unnoticed
struct Reader;

// the node of the document, of the kind its "kind" member names (the definition is below)
Node* import_any(Node* root, json::Value const& value, ImportOptions const& options, int depth);

// the node of the document of a kind, made under `root` (the template of the readers, the
// definition is below)
template <typename T>
T* import_node(Node* root, json::Value const& value, ImportOptions const& options, int depth);

// the node of the document, made under `root` or read into `existing`
template <typename T>
T* import_into(Node* root, T* existing, json::Value const& value, ImportOptions const& options,
               int depth);

struct Reader {
    Reader(Node* root, json::Value const& object, ImportOptions const& options, std::string kind,
           std::string what = "fields"):
        root(root), object(object), options(options), kind(kind), what(std::move(what)) {}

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

    // an optional integer of a location: null is the unknown location of the parser
    Optional<int> optional_int(char const* name) {
        json::Value const* value = optional(name);
        if (value == nullptr || !value->is_int()) {
            return Optional<int>();
        }
        return Optional<int>(int(value->as_int()));
    }

    // a comment of a container or of a statement
    Comment* comment_node(char const* name) {
        json::Value const* value = optional(name);
        return value == nullptr ? nullptr
                                : static_cast<Comment*>(import_any(root, *value, options, 0));
    }

    // a node: null when the member is null. The kind of the node is the one the document names
    // (a member holds an expression, a statement, ...): import_any dispatches on it
    ExprNode* node(char const* name) {
        json::Value const* value = optional(name);
        return value == nullptr ? nullptr
                                : static_cast<ExprNode*>(import_any(root, *value, options, 0));
    }

    // an array of nodes of the kind the document names (the elements of an expression, of a
    // statement): the kind of each one is its own "kind" member
    Array<ExprNode*> expr_nodes(char const* name) { return node_list<ExprNode>(array_of(name)); }
    Array<StmtNode*> stmt_nodes(char const* name) { return node_list<StmtNode>(array_of(name)); }
    // the comments inside the brackets of a container
    Array<Comment*> comments(char const* name) { return node_list<Comment>(array_of(name)); }

    // an array that may be missing or null: the export does not write a member whose value is
    // empty, so a document without one is an empty array
    template <typename T>
    Array<T*> optional_nodes(char const* name) {
        json::Value const* array = optional(name);
        return array == nullptr ? Array<T*>() : node_list<T>(*array);
    }

    template <typename T>
    Array<T*> node_list(json::Value const& array) {
        Array<T*> out;
        for (json::Value const& item: array.as_array()) {
            out.push_back(static_cast<T*>(import_any(root, item, options, 0)));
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
        return value == nullptr ? Optional<String>()
                                : Optional<String>(String(value->as_string().data(),
                                                          value->as_string().size()));
    }

    Optional<Identifier> optional_identifier(char const* name) {
        json::Value const* value = optional(name);
        return value == nullptr ? Optional<Identifier>()
                                : Optional<Identifier>(lython::identifier(text(name)));
    }

    // the members that were never read: the members the export writes and the import does not
    void finish() { check_unread(object, what); }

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

    private:
    std::unordered_set<std::string> read;
};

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
    static std::unordered_map<std::string, BoolOperator> const names = {
#define OP(op, _, magic) {#op, BoolOperator::op},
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
    return expr_context(std::string(value->as_string()));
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
// the same kind above and the family of the node the kind is. Every other kind of
// KW_FOREACH_AST raises an AstJsonError (the import of the kinds that are not here is part 2 of
// the ticket).
//
// The list is the one the readers are generated from (LYTHON_FORWARD_READ below) and the one
// import_any dispatches on: a kind that is here and not read is a kind the import drops.
#define LYTHON_IMPORT_KINDS(X)          \
    X(Module, read, Module)             \
    X(Expr, read, Statement)            \
    X(Constant, read, Expression)       \
    X(Name, read, Expression)           \
    X(Assign, read, Statement)          \
    X(BinOp, read, Expression)          \
    X(UnaryOp, read, Expression)        \
    X(Compare, read, Expression)        \
    X(AugAssign, read, Statement)       \
    X(Call, read, Expression)           \
    X(Return, read, Statement)          \
    X(Pass, read, Statement)            \
    X(Delete, read, Statement)          \
    X(Attribute, read, Expression)      \
    X(Subscript, read, Expression)      \
    X(Starred, read, Expression)        \
    X(ListExpr, read, Expression)       \
    X(TupleExpr, read, Expression)      \
    X(Slice, read, Expression)          \
    X(BoolOp, read, Expression)         \
    X(Lambda, read, Expression)         \
    X(IfExp, read, Expression)          \
    X(NamedExpr, read, Expression)      \
    X(DictExpr, read, Expression)       \
    X(SetExpr, read, Expression)        \
    X(ListComp, read, Expression)       \
    X(GeneratorExp, read, Expression)   \
    X(SetComp, read, Expression)        \
    X(DictComp, read, Expression)       \
    X(Await, read, Expression)          \
    X(Yield, read, Expression)          \
    X(YieldFrom, read, Expression)      \
    X(JoinedStr, read, Expression)      \
    X(FormattedValue, read, Expression) \
    X(XML, read, Expression)            \
    X(Comment, read, Expression)        \
    X(Placeholder, read, Expression)    \
    X(Exported, read, Expression)       \
    X(InvalidStatement, read, Statement)

// the kinds the import does not read: the statements with a body, the patterns, the type
// expressions sema makes and the modules of an interactive session (docs/ast.rst)
NodeKind node_of_kind(std::string const& name) {
#define CASE(node_kind, _, family) \
    if (name == #node_kind) { \
        return NodeKind::node_kind; \
    }
    LYTHON_IMPORT_KINDS(CASE)
#undef CASE
    return NodeKind::Invalid;
}

// the helpers, read from their object: their members are at the top of that object, next to the
// "range" of the ones that have a location (they are not nodes, they have no "fields" of their
// own), so the location of a helper is read by the reader of the helper (read_location below)
Arg       read_arg(Reader& reader, json::Value const& value);
Arguments read_arguments(Reader& reader, json::Value const& value);
Keyword   read_keyword(Reader& reader, json::Value const& value);
Alias     read_alias(Reader& reader, json::Value const& value);
Comprehension read_comprehension(Reader& reader, json::Value const& value);
WithItem  read_with_item(Reader& reader, json::Value const& value);
Decorator read_decorator(Reader& reader, json::Value const& value);
Docstring read_docstring(Reader& reader, json::Value const& value);
TypeParam read_type_param(Reader& reader, json::Value const& value);
JoinedStr::Part read_part(Reader& reader, json::Value const& value);

// the location of a helper (the definition is below, next to read_location)
void read_helper_location(CommonAttributes& attributes, Node* root, Reader& reader);

Arg read_arg(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "Arg");
    Arg arg;
    read_helper_location(arg, reader.root, fields);
    arg.arg = fields.identifier("arg");
    arg.annotation = fields.optional_node("annotation");
    arg.type_comment = fields.optional_text("type_comment");
    fields.finish();
    return arg;
}

Arguments read_arguments(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "Arguments");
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
    args.kw_defaults = fields.expr_nodes("kw_defaults");
    json::Value const* kwarg = fields.optional("kwarg");
    if (kwarg != nullptr) {
        args.kwarg = Optional<Arg>(read_arg(fields, *kwarg));
    }
    args.defaults = fields.expr_nodes("defaults");
    args.comments = fields.comments("comments");
    fields.finish();
    return args;
}

Keyword read_keyword(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "Keyword");
    Keyword keyword;
    read_helper_location(keyword, reader.root, fields);
    keyword.arg = fields.identifier("arg");
    keyword.value = fields.node("value");
    fields.finish();
    return keyword;
}

Alias read_alias(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "Alias");
    Alias alias;
    read_helper_location(alias, reader.root, fields);
    alias.name = fields.identifier("name");
    alias.asname = fields.optional_identifier("asname");
    fields.finish();
    return alias;
}

Comprehension read_comprehension(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "Comprehension");
    Comprehension comp;
    read_helper_location(comp, reader.root, fields);
    comp.target = fields.node("target");
    comp.iter = fields.node("iter");
    comp.ifs = fields.expr_nodes("ifs");
    comp.is_async = fields.boolean("is_async") ? 1 : 0;
    fields.finish();
    return comp;
}

WithItem read_with_item(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "WithItem");
    WithItem item;
    read_helper_location(item, reader.root, fields);
    item.context_expr = fields.node("context_expr");
    item.optional_vars = fields.optional_node("optional_vars");
    fields.finish();
    return item;
}

Decorator read_decorator(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "Decorator");
    Decorator decorator;
    decorator.expr = fields.node("expr");
    decorator.comment = fields.comment_node("comment");
    fields.finish();
    return decorator;
}

Docstring read_docstring(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "Docstring");
    Docstring docstring(fields.text("docstring"));
    docstring.comment = fields.comment_node("comment");
    docstring.source = fields.text("source");
    fields.finish();
    return docstring;
}

TypeParam read_type_param(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "TypeParam");
    TypeParam param;
    param.name = fields.identifier("name");
    String const kind_name = fields.text("kind");
    param.kind = type_param_kind(std::string(kind_name.data(), kind_name.size()));
    param.bound = fields.node("bound");
    fields.finish();
    return param;
}

JoinedStr::Part read_part(Reader& reader, json::Value const& value) {
    Reader fields(reader.root, value, reader.options, "JoinedStr::Part");
    JoinedStr::Part part;
    part.start = fields.integer("start");
    part.fstring = fields.boolean("fstring");
    part.prefix = fields.text("prefix");
    part.quote = fields.text("quote");
    fields.finish();
    return part;
}

// the kinds the import reads: one `read` per kind, next to the `fields` of the same kind
#define LYTHON_FORWARD_READ(node_kind, read, family) \
    void read(Reader& reader, node_kind* n);
LYTHON_IMPORT_KINDS(LYTHON_FORWARD_READ)
#undef LYTHON_FORWARD_READ

// the kinds the import reads that are statements: their fields hold the comment of the line of
// the statement (`StmtNode::comment`), the one the export writes for every statement whatever its
// kind is
#define LYTHON_STMT_KINDS(X)            \
    X(Expr)                             \
    X(Assign)                           \
    X(AugAssign)                        \
    X(Return)                           \
    X(Pass)                             \
    X(Delete)                           \
    X(InvalidStatement)

bool is_statement(NodeKind kind) {
#define CASE(node_kind) \
    if (kind == NodeKind::node_kind) { \
        return true; \
    }
    LYTHON_STMT_KINDS(CASE)
#undef CASE
    return false;
}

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
    n->value = reader.node("value");
    reader.finish();
}
void read(Reader& reader, Constant* n) {
    // the prefix of the literal (`u`, `r`, `b`, ...): a string or null. It is read before the
    // codec of the value: the printer writes a string literal as it was written, prefix included
    // (`u"text"`), and the codec reads the body of such a literal
    json::Value const* kind = reader.optional("kind");
    if (kind != nullptr) {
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
    n->value = reader.node("value");
    n->type_comment = reader.optional_text("type_comment");
    reader.finish();
}
void read(Reader& reader, BinOp* n) {
    n->left = reader.node("left");
    n->op = binary_operator(reader.string_of("op").as_string());
    n->right = reader.node("right");
    reader.finish();
}
void read(Reader& reader, UnaryOp* n) {
    n->op = unary_operator(reader.string_of("op").as_string());
    n->operand = reader.node("operand");
    reader.finish();
}
void read(Reader& reader, Compare* n) {
    n->left = reader.node("left");
    n->ops = reader.array<CmpOperator>("ops", [](json::Value const& value) {
        return cmp_operator(value.as_string());
    });
    n->comparators = reader.expr_nodes("comparators");
    reader.finish();
}
void read(Reader& reader, AugAssign* n) {
    n->target = reader.node("target");
    n->op = binary_operator(reader.string_of("op").as_string());
    n->value = reader.node("value");
    reader.finish();
}
void read(Reader& reader, Call* n) {
    n->func = reader.node("func");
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
void read(Reader& reader, Delete* n) {
    n->targets = reader.expr_nodes("targets");
    reader.finish();
}
void read(Reader& reader, Attribute* n) {
    n->value = reader.node("value");
    n->attr = reader.identifier("attr");
    n->ctx = optional_expr_context(reader, "ctx");
    reader.finish();
}
void read(Reader& reader, Subscript* n) {
    n->value = reader.node("value");
    n->slice = reader.node("slice");
    n->ctx = optional_expr_context(reader, "ctx");
    reader.finish();
}
void read(Reader& reader, Starred* n) {
    n->value = reader.node("value");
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
    reader.finish();
}
void read(Reader& reader, Lambda* n) {
    n->args = read_arguments(reader, reader.object_of("args"));
    n->body = reader.node("body");
    reader.finish();
}
void read(Reader& reader, IfExp* n) {
    n->test = reader.node("test");
    n->body = reader.node("body");
    n->orelse = reader.node("orelse");
    reader.finish();
}
void read(Reader& reader, NamedExpr* n) {
    n->target = reader.node("target");
    n->value = reader.node("value");
    reader.finish();
}
void read(Reader& reader, DictExpr* n) {
    n->keys = reader.expr_nodes("keys");
    n->values = reader.expr_nodes("values");
    n->comments = reader.comments("comments");
    reader.finish();
}
void read(Reader& reader, SetExpr* n) {
    n->elts = reader.expr_nodes("elts");
    n->comments = reader.comments("comments");
    reader.finish();
}
void read(Reader& reader, ListComp* n) {
    n->elt = reader.node("elt");
    for (json::Value const& item: reader.array_of("generators").as_array()) {
        n->generators.push_back(read_comprehension(reader, item));
    }
    reader.finish();
}
void read(Reader& reader, GeneratorExp* n) {
    n->elt = reader.node("elt");
    for (json::Value const& item: reader.array_of("generators").as_array()) {
        n->generators.push_back(read_comprehension(reader, item));
    }
    reader.finish();
}
void read(Reader& reader, SetComp* n) {
    n->elt = reader.node("elt");
    for (json::Value const& item: reader.array_of("generators").as_array()) {
        n->generators.push_back(read_comprehension(reader, item));
    }
    reader.finish();
}
void read(Reader& reader, DictComp* n) {
    n->key = reader.node("key");
    n->value = reader.node("value");
    for (json::Value const& item: reader.array_of("generators").as_array()) {
        n->generators.push_back(read_comprehension(reader, item));
    }
    reader.finish();
}
void read(Reader& reader, Await* n) {
    n->value = reader.node("value");
    reader.finish();
}
void read(Reader& reader, Yield* n) {
    n->value = reader.optional_node("value");
    n->parenthesized = reader.boolean("parenthesized");
    reader.finish();
}
void read(Reader& reader, YieldFrom* n) {
    n->value = reader.node("value");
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
    n->value = reader.node("value");
    json::Value const* conversion = reader.optional("conversion");
    n->conversion = Optional<ConversionKind>(
        conversion_kind(conversion == nullptr ? json::Value() : *conversion));
    n->format_spec = static_cast<JoinedStr*>(reader.node("format_spec"));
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
    n->expr = reader.node("expr");
    reader.finish();
}
void read(Reader& reader, Exported* n) { reader.finish(); }
void read(Reader& reader, InvalidStatement* n) { reader.finish(); }

// the kinds the import does not read: the statements with a body, the patterns, the type
// expressions sema makes, the modules of an interactive session (see docs/ast.rst)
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
void read_helper_location(CommonAttributes& attributes, Node* root, Reader& reader) {
    json::Value const* range = reader.optional("range");
    if (range == nullptr || !range->is_object()) {
        return;
    }
    Reader fields(root, *range, reader.options, reader.kind, "range");
    attributes.lineno = fields.optional_int("lineno").fold(-2);
    attributes.col_offset = fields.optional_int("col_offset").fold(-2);
    attributes.end_lineno = fields.optional_int("end_lineno");
    attributes.end_col_offset = fields.optional_int("end_col_offset");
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
    if (range == nullptr || !range->is_object()) {
        return;
    }
    CommonAttributes* attributes = location_of(node);
    if (attributes == nullptr) {
        return;
    }
    Reader fields(node, *range, reader.options, reader.kind, "range");
    attributes->lineno = fields.optional_int("lineno").fold(-2);
    attributes->col_offset = fields.optional_int("col_offset").fold(-2);
    attributes->end_lineno = fields.optional_int("end_lineno");
    attributes->end_col_offset = fields.optional_int("end_col_offset");
}

// the `type` member of a node: a Name node holding the printed type (ImportOptions::import_types).
// Lossy: a printed type is not a type expression, the sema types of the imported tree are not
// filled in, and only the type of a Name can hold one (a FunctionDef holds an Arrow)
void read_type(Node* node, Reader& reader) {
    json::Value const* type = reader.optional("type");
    if (!reader.options.import_types || type == nullptr || !type->is_string()) {
        return;
    }
    if (Name* name_node = cast<Name>(node)) {
        String printed(type->as_string().data(), type->as_string().size());
        // the type of a Name is a Name holding the printed text: the node is made under the tree
        // (new_object), like every node of the import, and it holds the text as its name
        Name* text = node->new_object<Name>();
        text->id = lython::identifier(printed);
        name_node->type = text;
    }
}

// the name of a kind, as the document writes it
std::string kind_name(NodeKind kind) { return std::string(str(kind)); }

// the node of the document, made under `root`: the kind of the document is the kind of the node
// (import_any dispatches on it), the readers are the `read` of LYTHON_IMPORT_KINDS
template <typename T>
T* import_node(Node* root, json::Value const& value, ImportOptions const& options, int depth) {
    return import_into<T>(root, static_cast<T*>(nullptr), value, options, depth);
}

// the node of the document of a kind. `existing` is null: the node is made under `root`
// (new_object). `existing` is a node of the same kind: the document is read into it and it is
// not made a second time -- the module of import_module is of that kind, and a module made under
// the module would hold the body of the document while the module the caller gets keeps none
template <typename T>
T* import_into(Node* root, T* existing, json::Value const& value, ImportOptions const& options,
               int depth) {
    check_recursion(depth);
    if (!value.is_object()) {
        throw AstJsonError("a node is an object");
    }
    Reader reader(root, value, options, "the node");
    json::Value const* kind = reader.optional("kind");
    if (kind == nullptr || !kind->is_string()) {
        throw AstJsonError("a node has a kind");
    }
    std::string const name = kind->as_string();
    reader.kind = name;
    std::string const expected = kind_name(nodekind<T>());
    if (name != expected) {
        throw AstJsonError(fmtstr("the document says `{}`, not `{}`", name, expected));
    }

    // the node is made under `root` (new_object), or it is the one the caller holds, and its id
    // is the one the document names: the export writes the id of a node before the ones of its
    // children, so the ids of the document are not the ones NodeIds::next() hands the nodes of an
    // import that reads them in the order of the document. The member is read here (a member of a
    // node is read once)
    T* node = existing == nullptr ? root->new_object<T>() : existing;
    // the id is read whether the import numbers the nodes or not: a document with `assign_ids`
    // false holds no id (the export writes them and the reader gives them back), so the member is
    // still read here and a node of such a document keeps id 0
    json::Value const* id = reader.optional("id");
    if (options.assign_ids && id != nullptr && id->is_int() && id->as_int() > 0) {
        node->Node::id = uint32(id->as_int());
    }
    read_location(node, reader);
    read_type(node, reader);
    // the members of the node: the reader of the kind reads them, the members it never read are
    // an error (Reader::finish)
    Reader fields(root, reader.object_of("fields"), options, name);
    // the comment at the end of the line of a statement: the export writes it as a member of the
    // fields of every statement, so the reader of the fields reads it whatever the kind is. It is
    // read before read_dispatch so that the finish() inside each read() does not report it as
    // unread. The kind says the node is a statement (LYTHON_STMT_KINDS), so it is a StmtNode and
    // the cast is a C one: T is one of those kinds here
    if (is_statement(nodekind<T>())) {
        json::Value const* comment = fields.optional("comment");
        if (comment != nullptr) {
            ((StmtNode*)node)->comment =
                static_cast<Comment*>(import_any(root, *comment, options, depth + 1));
        }
        fields.mark("comment");
    }
    read_dispatch<T>(fields, node);
    // the members of the document the readers of the fields did not see: the range (read_location),
    // the type (read_type) and the id, each read once by the reader of the node
    reader.finish();
    return node;
}

// the node of the document, of the kind it names: the entry point of the readers, the one
// import_node and import_module use
Node* import_any(Node* root, json::Value const& value, ImportOptions const& options, int depth) {
    check_recursion(depth);
    if (!value.is_object()) {
        throw AstJsonError("a node is an object");
    }
    Reader reader(root, value, options, "the node");
    json::Value const* kind = reader.optional("kind");
    if (kind == nullptr || !kind->is_string()) {
        throw AstJsonError("a node has a kind");
    }
    std::string const name = kind->as_string();
    reader.kind = name;
    switch (node_of_kind(name)) {
#define CASE(node_kind, read, family) \
    case NodeKind::node_kind: return import_node<node_kind>(root, value, options, depth);
        LYTHON_IMPORT_KINDS(CASE)
#undef CASE
    default: break;
    }
    import_unsupported(value);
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

Node* import_node(Node* root, json::Value const& value, ImportOptions const& options) {
    if (root == nullptr) {
        throw AstJsonError("the import needs the node the tree belongs to");
    }
    return import_any(root, value, options, 0);
}

Module* import_module(json::Value const& value, ImportOptions const& options) {
    // the module is made with `new`, like the one of Parser::parse_module: the caller owns it
    if (options.assign_ids) {
        NodeIds::begin();
    }
    struct CloseIds {
        bool        opened;
        ~CloseIds() {
            if (opened) {
                NodeIds::end();
            }
        }
    } close_ids{options.assign_ids};

    uint32 id = 0;
    if (options.assign_ids) {
        json::Value const* member = value.find("id");
        id = member != nullptr && member->is_int() && member->as_int() > 0 ? uint32(member->as_int())
                                                                           : NodeIds::next();
    }
    Module* module = new Module(id);
    module->class_id = meta::type_id<Module>();

    // the module is the root and the node the document is read into: every other node of the
    // document is made under it, and no second module is made under it (a module under the module
    // would hold the body of the document while this one keeps none)
    import_into<Module>(module, module, value, options, 0);
    return module;
}

Node* import_json(Node* root, std::string_view text, ImportOptions const& options) {
    return import_node(root, json::parse(text), options);
}

Module* import_module_json(std::string_view text, ImportOptions const& options) {
    return import_module(json::parse(text), options);
}

}  // namespace lython
