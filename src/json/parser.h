#pragma once

//
// Parser<Builder>: python's JSON scanner (the C scanner of the _json module) over a UTF-8 text
//
// The values are built by the Builder, in document order (the hooks of python's decoder are
// called in the same order: parse_float when a number is read, object_hook when an object ends):
//
//   void        null();
//   void        boolean(bool value);
//   void        number(std::string_view text, bool is_float);  // python's NUMBER_RE match
//   void        constant(std::string_view name);               // NaN, Infinity, -Infinity
//   void        string(std::string&& text);
//   void        key(std::string&& text);                       // the key of an object member
//   std::size_t begin_array();          // a mark (the values built until end_array are the items)
//   void        end_array(std::size_t mark);
//   std::size_t begin_object();         // the members are key(), value pairs
//   void        end_object(std::size_t mark);
//   Guard       enter(bool object);     // one per nested container (an RAII guard: the builder
//                                       // may throw when the document nests too deeply)
//
// The builder may throw (an exception of a hook): the parser holds nothing that needs cleanup.
//

#include "json/json.h"

namespace lython {
namespace json {

enum class ScanResult
{
    Ok,
    NoValue,  // there is no value at the position (python's StopIteration of scan_once)
    Failed,   // a syntax error (python's JSONDecodeError)
};

template <typename Builder>
class Parser {
  public:
    // max_depth: the nesting of containers allowed (an Error with `recursion` beyond)
    Parser(Builder& builder, std::string_view doc, bool strict, std::size_t max_depth = std::size_t(-1)):
        b(builder), doc(doc), strict(strict), max_depth(max_depth) {}

    // python's scan_once(doc, pos): the value at pos (no whitespace skipped), `end` after it
    ScanResult scan(std::size_t pos, std::size_t& end, Error& err) { return value(pos, end, err); }

  private:
    bool at(std::size_t pos, char c) const { return pos < doc.size() && doc[pos] == c; }
    bool word(std::size_t pos, std::string_view w) const { return doc.substr(pos, w.size()) == w; }
    static bool digit(char c) { return c >= '0' && c <= '9'; }

    ScanResult fail(Error& err, const char* message, std::size_t pos) {
        err.message   = message;
        err.pos       = pos;
        err.recursion = false;
        return ScanResult::Failed;
    }

    ScanResult value(std::size_t pos, std::size_t& end, Error& err) {
        if (pos >= doc.size()) {
            err.pos = pos;
            return ScanResult::NoValue;
        }
        switch (doc[pos]) {
        case '"': {
            std::string text;
            if (!scan_string(doc, pos + 1, strict, text, end, err)) {
                return ScanResult::Failed;
            }
            b.string(std::move(text));
            return ScanResult::Ok;
        }
        case '{': return object(pos + 1, end, err);
        case '[': return array(pos + 1, end, err);
        case 'n':
            if (word(pos, "null")) {
                b.null();
                end = pos + 4;
                return ScanResult::Ok;
            }
            break;
        case 't':
            if (word(pos, "true")) {
                b.boolean(true);
                end = pos + 4;
                return ScanResult::Ok;
            }
            break;
        case 'f':
            if (word(pos, "false")) {
                b.boolean(false);
                end = pos + 5;
                return ScanResult::Ok;
            }
            break;
        case 'N':
            if (word(pos, "NaN")) {
                b.constant("NaN");
                end = pos + 3;
                return ScanResult::Ok;
            }
            break;
        case 'I':
            if (word(pos, "Infinity")) {
                b.constant("Infinity");
                end = pos + 8;
                return ScanResult::Ok;
            }
            break;
        case '-':
            if (word(pos, "-Infinity")) {
                b.constant("-Infinity");
                end = pos + 9;
                return ScanResult::Ok;
            }
            return number(pos, end, err);
        default:
            if (digit(doc[pos])) {
                return number(pos, end, err);
            }
        }
        err.pos = pos;
        return ScanResult::NoValue;
    }

    // -?(0|[1-9]\d*)(\.\d+)?([eE][-+]?\d+)?
    ScanResult number(std::size_t start, std::size_t& end, Error& err) {
        std::size_t i = start;
        if (at(i, '-')) {
            i += 1;
        }
        if (at(i, '0')) {
            i += 1;
        } else if (i < doc.size() && digit(doc[i])) {
            while (i < doc.size() && digit(doc[i])) {
                i += 1;
            }
        } else {
            err.pos = start;
            return ScanResult::NoValue;
        }
        bool is_float = false;
        if (at(i, '.') && i + 1 < doc.size() && digit(doc[i + 1])) {
            i += 2;
            while (i < doc.size() && digit(doc[i])) {
                i += 1;
            }
            is_float = true;
        }
        if (at(i, 'e') || at(i, 'E')) {
            std::size_t j = i + 1;
            if (at(j, '-') || at(j, '+')) {
                j += 1;
            }
            if (j < doc.size() && digit(doc[j])) {
                while (j < doc.size() && digit(doc[j])) {
                    j += 1;
                }
                i        = j;
                is_float = true;
            }
        }
        b.number(doc.substr(start, i - start), is_float);
        end = i;
        return ScanResult::Ok;
    }

    // a value inside a container: no value is "Expecting value"
    ScanResult item(std::size_t pos, std::size_t& end, Error& err) {
        ScanResult r = value(pos, end, err);
        if (r == ScanResult::NoValue) {
            return fail(err, "Expecting value", err.pos);
        }
        return r;
    }

    bool too_deep(Error& err, std::size_t pos, bool object) {
        if (depth < max_depth && !stack_exhausted()) {
            return false;
        }
        err.message   = object ? "maximum recursion depth exceeded while decoding a JSON object from a unicode string"
                               : "maximum recursion depth exceeded while decoding a JSON array from a unicode string";
        err.pos       = pos;
        err.recursion = true;
        return true;
    }

    struct Depth {
        Depth(std::size_t& d): d(d) { d += 1; }
        ~Depth() { d -= 1; }
        std::size_t& d;
    };

    // pos: after '['
    ScanResult array(std::size_t pos, std::size_t& end, Error& err) {
        if (too_deep(err, pos, false)) {
            return ScanResult::Failed;
        }
        Depth       level(depth);
        auto        guard = b.enter(false);
        std::size_t mark  = b.begin_array();
        pos               = skip_whitespace(doc, pos);
        if (at(pos, ']')) {
            b.end_array(mark);
            end = pos + 1;
            return ScanResult::Ok;
        }
        for (;;) {
            ScanResult r = item(pos, pos, err);
            if (r != ScanResult::Ok) {
                return r;
            }
            pos = skip_whitespace(doc, pos);
            if (at(pos, ']')) {
                b.end_array(mark);
                end = pos + 1;
                return ScanResult::Ok;
            }
            if (!at(pos, ',')) {
                return fail(err, "Expecting ',' delimiter", pos);
            }
            pos = skip_whitespace(doc, pos + 1);
        }
    }

    // pos: after '{'
    ScanResult object(std::size_t pos, std::size_t& end, Error& err) {
        if (too_deep(err, pos, true)) {
            return ScanResult::Failed;
        }
        Depth       level(depth);
        auto        guard = b.enter(true);
        std::size_t mark  = b.begin_object();
        pos               = skip_whitespace(doc, pos);
        if (at(pos, '}')) {
            b.end_object(mark);
            end = pos + 1;
            return ScanResult::Ok;
        }
        for (;;) {
            if (!at(pos, '"')) {
                return fail(err, "Expecting property name enclosed in double quotes", pos);
            }
            std::string key;
            if (!scan_string(doc, pos + 1, strict, key, pos, err)) {
                return ScanResult::Failed;
            }
            b.key(std::move(key));
            pos = skip_whitespace(doc, pos);
            if (!at(pos, ':')) {
                return fail(err, "Expecting ':' delimiter", pos);
            }
            pos          = skip_whitespace(doc, pos + 1);
            ScanResult r = item(pos, pos, err);
            if (r != ScanResult::Ok) {
                return r;
            }
            pos = skip_whitespace(doc, pos);
            if (at(pos, '}')) {
                b.end_object(mark);
                end = pos + 1;
                return ScanResult::Ok;
            }
            if (!at(pos, ',')) {
                return fail(err, "Expecting ',' delimiter", pos);
            }
            pos = skip_whitespace(doc, pos + 1);
        }
    }

    Builder&         b;
    std::string_view doc;
    bool             strict;
    std::size_t      max_depth;
    std::size_t      depth = 0;
};

}  // namespace json
}  // namespace lython
