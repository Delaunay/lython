// The json functions of src/json used directly, without the VM

#include <catch2/catch_all.hpp>

#include "json/json.h"
#include "json/parser.h"

#include <cmath>

using namespace lython::json;

namespace {

Error parse_error(std::string_view text) {
    try {
        parse(text);
    } catch (ParseError const& err) {
        return err.error;
    }
    FAIL("no error");
    return {};
}

}  // namespace

TEST_CASE("Json_encode_string") {
    CHECK(encode_string("abc", true) == "\"abc\"");
    CHECK(encode_string("a\"b\\c\n\t\b\f\r", true) == "\"a\\\"b\\\\c\\n\\t\\b\\f\\r\"");
    CHECK(encode_string(std::string_view("\x01\x1f\x7f", 3), true) == "\"\\u0001\\u001f\\u007f\"");
    CHECK(encode_string(std::string_view("\x01\x7f", 2), false) == "\"\\u0001\x7f\"");
    CHECK(encode_string("\xc3\xa9", true) == "\"\\u00e9\"");
    CHECK(encode_string("\xc3\xa9", false) == "\"\xc3\xa9\"");
    // U+1F600: a surrogate pair
    CHECK(encode_string("\xf0\x9f\x98\x80", true) == "\"\\ud83d\\ude00\"");
    // a lone surrogate (WTF-8)
    CHECK(encode_string("\xed\xa0\x80", true) == "\"\\ud800\"");
}

TEST_CASE("Json_scan_string") {
    std::string out;
    std::size_t end = 0;
    Error       err;
    REQUIRE(scan_string("\"ab\\n\\u00e9\\ud83d\\ude00\" x", 1, true, out, end, err));
    CHECK(out == "ab\n\xc3\xa9\xf0\x9f\x98\x80");
    CHECK(end == 24);

    out.clear();
    CHECK(!scan_string("\"abc", 1, true, out, end, err));
    CHECK(err.message == "Unterminated string starting at");
    CHECK(err.pos == 0);
    CHECK(!scan_string("\"a\\x\"", 1, true, out, end, err));
    CHECK(err.message == "Invalid \\escape");
    CHECK(err.pos == 2);
    CHECK(!scan_string("\"\\u12\"", 1, true, out, end, err));
    CHECK(err.message == "Invalid \\uXXXX escape");
    CHECK(err.pos == 2);
    CHECK(!scan_string("\"\\u1234", 1, true, out, end, err));
    CHECK(err.pos == 2);
    CHECK(!scan_string("\"a\nb\"", 1, true, out, end, err));
    CHECK(err.message == "Invalid control character at");
    out.clear();
    CHECK(scan_string("\"a\nb\"", 1, false, out, end, err));
    CHECK(out == "a\nb");
}

TEST_CASE("Json_float_repr") {
    CHECK(float_repr(1.0) == "1.0");
    CHECK(float_repr(0.1) == "0.1");
    CHECK(float_repr(1e16) == "1e+16");
    CHECK(float_repr(1e-5) == "1e-05");
    CHECK(float_repr(123456789012345.6) == "123456789012345.6");
    CHECK(float_repr(-0.0) == "-0.0");
    std::string text;
    CHECK(float_text(NAN, true, text));
    CHECK(text == "NaN");
    CHECK(float_text(-HUGE_VAL, true, text));
    CHECK(text == "-Infinity");
    CHECK(!float_text(HUGE_VAL, false, text));
}

TEST_CASE("Json_parse") {
    Value v = parse(" {\"a\": [1, 2.5, -3e2, true, false, null], \"b\": {\"c\": \"d\"}, \"a\": 7} ");
    REQUIRE(v.is_object());
    CHECK(v.as_object().size() == 3);
    CHECK(v.find("a")->as_int() == 7);
    Array const& items = v.as_object()[0].second.as_array();
    CHECK(items[0].as_int() == 1);
    CHECK(items[1].as_float() == 2.5);
    CHECK(items[2].as_float() == -300.0);
    CHECK(items[3].as_bool());
    CHECK(items[5].is_null());
    CHECK(v.find("b")->find("c")->as_string() == "d");
    CHECK(std::isnan(parse("NaN").as_float()));
    CHECK(parse("-Infinity").as_float() == -HUGE_VAL);
    CHECK(parse("123456789012345678901234567890").is_float());
}

TEST_CASE("Json_parse_errors") {
    CHECK(parse_error("").message == "Expecting value");
    CHECK(parse_error("[1,]").message == "Expecting value");
    CHECK(parse_error("[1,]").pos == 3);
    CHECK(parse_error("[1 2]").message == "Expecting ',' delimiter");
    CHECK(parse_error("{\"a\" 1}").message == "Expecting ':' delimiter");
    CHECK(parse_error("{\"a\":1,}").message == "Expecting property name enclosed in double quotes");
    CHECK(parse_error("{\"a\":1,}").pos == 7);
    CHECK(parse_error("1 2").message == "Extra data");
    CHECK(parse_error("01").pos == 1);
    CHECK(parse_error("-").message == "Expecting value");
    CHECK(parse_error(std::string(20000, '[')).recursion);
    try {
        parse("[1,\n  x]");
        FAIL("no error");
    } catch (ParseError const& err) {
        CHECK(err.lineno == 2);
        CHECK(err.colno == 3);
    }
}

TEST_CASE("Json_dump") {
    Value v = Object{{"b", Array{1, 2.5, "x"}}, {"a", Object{}}, {"c", Array{}}, {"d", nullptr}};
    CHECK(dump(v) == "{\"b\": [1, 2.5, \"x\"], \"a\": {}, \"c\": [], \"d\": null}");
    Format sorted;
    sorted.sort_keys      = true;
    sorted.item_separator = ",";
    sorted.key_separator  = ":";
    CHECK(dump(v, sorted) == "{\"a\":{},\"b\":[1,2.5,\"x\"],\"c\":[],\"d\":null}");
    CHECK(dump(v, Format::indented("  ")) ==
          "{\n  \"b\": [\n    1,\n    2.5,\n    \"x\"\n  ],\n  \"a\": {},\n  \"c\": [],\n  \"d\": null\n}");
    CHECK(dump(Value(NAN)) == "NaN");
    Format strict;
    strict.allow_nan = false;
    CHECK_THROWS_AS(dump(Value(HUGE_VAL), strict), std::invalid_argument);
    // round trip
    std::string text = "[{\"k\": \"\\u00e9\\n\"}, 1e+100, -0.0]";
    CHECK(dump(parse(text)) == text);
}

namespace {

// a builder counting the events of the parser
struct Counter {
    struct Guard {};
    int         values = 0;
    int         keys   = 0;
    void        null() { values++; }
    void        boolean(bool) { values++; }
    void        number(std::string_view, bool) { values++; }
    void        constant(std::string_view) { values++; }
    void        string(std::string&&) { values++; }
    void        key(std::string&&) { keys++; }
    std::size_t begin_array() { return 0; }
    void        end_array(std::size_t) { values++; }
    std::size_t begin_object() { return 0; }
    void        end_object(std::size_t) { values++; }
    Guard       enter(bool) { return Guard(); }
};

}  // namespace

TEST_CASE("Json_parser_builder") {
    Counter          counter;
    std::string_view doc = "[1, {\"a\": [null, \"s\"]}, NaN] tail";
    Parser<Counter>  parser(counter, doc, true);
    Error            err;
    std::size_t      end = 0;
    REQUIRE(parser.scan(0, end, err) == ScanResult::Ok);
    CHECK(end == 28);
    CHECK(counter.values == 7);
    CHECK(counter.keys == 1);
    CHECK(parser.scan(29, end, err) == ScanResult::NoValue);
    CHECK(err.pos == 29);
}
