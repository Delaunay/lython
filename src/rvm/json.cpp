//
// _json: the native part of the json module (src/rvm/lib/json), python's _json on the scanner
// and the writer of src/json
//
//   encode_basestring(s), encode_basestring_ascii(s)
//   scanstring(s, end, strict=True) -> (str, end)
//   scan_once(s, idx, strict, object_hook, object_pairs_hook, parse_float, parse_int,
//             parse_constant) -> (value, end)   (StopIteration(idx) when there is no value)
//   encode(o, check_circular, default, encoder, indent, key_separator, item_separator,
//          sort_keys, skipkeys, allow_nan) -> str   (python's c_make_encoder(...)(o, 0))
//   whitespace_end(s, idx) -> the index after the JSON whitespace at idx
//
// The positions of python are character indexes, the scanner's are byte offsets in the UTF-8
// text: they are converted at the boundaries. The natives are not GC safe (nothing is collected
// while they run, the hooks included): the values being built are held in C++ vectors.
//

#include "json/json.h"
#include "json/parser.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include <cstdlib>
#include <unordered_set>

namespace lython {
namespace rvm {

namespace {

// Positions
// ---------

// the byte offset of the character index `index` of s (clamped to its size)
std::size_t byte_offset(String* s, int64_t index) {
    if (s->ascii) {
        return std::size_t(std::min<int64_t>(index, int64_t(s->data.size())));
    }
    std::string const& d     = s->data;
    std::size_t        i     = 0;
    int64_t            count = 0;
    while (i < d.size() && count < index) {
        i += std::size_t(utf8_char_size((unsigned char)d[i]));
        count += 1;
    }
    return std::min(i, d.size());
}

// the character index of the byte offset `offset` of s
int64_t char_index(String* s, std::size_t offset) {
    if (s->ascii) {
        return int64_t(offset);
    }
    int64_t count = 0;
    for (std::size_t i = 0; i < offset && i < s->data.size(); i++) {
        if (((unsigned char)s->data[i] & 0xC0) != 0x80) {
            count += 1;
        }
    }
    return count;
}

String* str_arg(VM& vm, TValue v, const char* what) {
    if (!v.is<String>()) {
        vm.raise(vm.b.TypeError, std::string(what) + " must be str, not " + vm.type_name(v));
    }
    return v.as<String>();
}

int64_t int_arg(VM& vm, TValue v, const char* what) {
    TValue p = vm.plain(v);
    if (!p.is_integral()) {
        vm.raise(vm.b.TypeError, std::string(what) + " must be int, not " + vm.type_name(v));
    }
    return p.as_int();
}

// raises json.decoder.JSONDecodeError(msg, doc, pos) (pos: a byte offset of doc)
[[noreturn]] void raise_decode_error(VM& vm, json::Error const& err, TValue doc) {
    String* s   = doc.as<String>();
    TValue  pos = TValue::integer(char_index(s, err.pos));
    if (err.recursion) {
        vm.raise(vm.b.RecursionError, err.message);
    }
    TValue  msg = vm.str(err.message);
    TValue* mod = vm.modules->table.find(vm.str("json.decoder"));
    TValue  cls;
    if (mod == nullptr || !vm.try_getattr(*mod, vm.intern("JSONDecodeError"), cls)) {
        vm.raise(vm.b.ValueError, err.message);
    }
    vm.raise_value(vm.call(cls, {msg, doc, pos}));
}

// Scanner
// -------

struct Builder {
    VM&    vm;
    TValue object_hook       = TValue::none();
    TValue object_pairs_hook = TValue::none();
    TValue parse_float       = TValue::none();
    TValue parse_int         = TValue::none();
    TValue parse_constant    = TValue::none();

    std::vector<TValue> values;  // the values being built, the keys of the objects included

    explicit Builder(VM& vm): vm(vm) {}

    void null() { values.push_back(TValue::none()); }
    void boolean(bool v) { values.push_back(TValue::boolean(v)); }
    void number(std::string_view text, bool is_float) {
        if (is_float) {
            if (parse_float.is_obj() && parse_float.o == vm.b.floating) {
                values.push_back(TValue::number(std::strtod(std::string(text).c_str(), nullptr)));
                return;
            }
            values.push_back(vm.call(parse_float, {vm.str(text)}));
            return;
        }
        if (parse_int.is_obj() && parse_int.o == vm.b.integer && text.size() <= 18) {
            values.push_back(TValue::integer(std::strtoll(std::string(text).c_str(), nullptr, 10)));
            return;
        }
        values.push_back(vm.call(parse_int, {vm.str(text)}));
    }
    void constant(std::string_view name) { values.push_back(vm.call(parse_constant, {vm.str(name)})); }
    void string(std::string&& text) { values.push_back(vm.str(text)); }
    void key(std::string&& text) { values.push_back(vm.str(text)); }

    std::size_t begin_array() { return values.size(); }
    void        end_array(std::size_t mark) {
        List* list = vm.new_list(std::vector<TValue>(values.begin() + long(mark), values.end()));
        values.resize(mark);
        values.push_back(TValue::object(list));
    }
    std::size_t begin_object() { return values.size(); }
    void        end_object(std::size_t mark) {
        TValue result;
        if (!object_pairs_hook.is_none()) {
            std::vector<TValue> pairs;
            for (std::size_t i = mark; i + 1 < values.size(); i += 2) {
                pairs.push_back(TValue::object(vm.new_tuple({values[i], values[i + 1]})));
            }
            result = vm.call(object_pairs_hook, {TValue::object(vm.new_list(std::move(pairs)))});
        } else {
            Dict* dict = vm.new_dict();
            for (std::size_t i = mark; i + 1 < values.size(); i += 2) {
                dict->table.set(values[i], values[i + 1]);
            }
            result = TValue::object(dict);
            if (!object_hook.is_none()) {
                result = vm.call(object_hook, {result});
            }
        }
        values.resize(mark);
        values.push_back(result);
    }

    NativeRecursion enter(bool object) {
        return NativeRecursion(vm, object ? " while decoding a JSON object from a unicode string"
                                          : " while decoding a JSON array from a unicode string");
    }
};

TValue json_scan_once(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 8) {
        vm.raise(vm.b.TypeError, "scan_once() takes 8 arguments");
    }
    TValue  doc = args[0];
    String* s   = str_arg(vm, vm.plain(doc), "first argument");
    int64_t idx = int_arg(vm, args[1], "idx");
    if (idx < 0) {
        vm.raise(vm.b.ValueError, "idx cannot be negative");
    }
    if (idx >= s->length) {
        vm.raise_value(vm.call(TValue::object(vm.b.StopIteration), {TValue::integer(idx)}));
    }
    Builder builder(vm);
    builder.object_hook       = args[3];
    builder.object_pairs_hook = args[4];
    builder.parse_float       = args[5];
    builder.parse_int         = args[6];
    builder.parse_constant    = args[7];
    json::Parser<Builder> parser(builder, s->data, vm.truthy(args[2]));
    json::Error           err;
    std::size_t           end = 0;
    switch (parser.scan(byte_offset(s, idx), end, err)) {
    case json::ScanResult::NoValue:
        vm.raise_value(vm.call(TValue::object(vm.b.StopIteration), {TValue::integer(char_index(s, err.pos))}));
    case json::ScanResult::Failed: raise_decode_error(vm, err, TValue::object(s));
    case json::ScanResult::Ok: break;
    }
    return TValue::object(vm.new_tuple({builder.values.back(), TValue::integer(char_index(s, end))}));
}

TValue json_scanstring(VM& vm, TValue, CallArgs const& args) {
    if (args.npos < 2 || args.npos > 3) {
        vm.raise(vm.b.TypeError, "scanstring() takes 2 or 3 arguments (" + std::to_string(args.npos) + " given)");
    }
    String* s      = str_arg(vm, vm.plain(args[0]), "scanstring() argument 1");
    int64_t end    = int_arg(vm, args[1], "scanstring() argument 2");
    bool    strict = args.npos < 3 || vm.truthy(args[2]);
    if (end < 0 || end > s->length) {
        vm.raise(vm.b.ValueError, "end is out of bounds");
    }
    std::string out;
    std::size_t stop = 0;
    json::Error err;
    if (!json::scan_string(s->data, byte_offset(s, end), strict, out, stop, err)) {
        raise_decode_error(vm, err, TValue::object(s));
    }
    TValue text = vm.str(out);
    Pin    pin(vm, {text});
    return TValue::object(vm.new_tuple({text, TValue::integer(char_index(s, stop))}));
}

TValue json_whitespace_end(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "whitespace_end() takes 2 arguments");
    }
    String* s   = str_arg(vm, vm.plain(args[0]), "whitespace_end() argument 1");
    int64_t idx = int_arg(vm, args[1], "whitespace_end() argument 2");
    if (idx < 0 || idx >= s->length) {
        return TValue::integer(idx);
    }
    std::size_t start = byte_offset(s, idx);
    std::size_t end   = json::skip_whitespace(s->data, start);
    // the whitespace is ASCII: one character per byte
    return TValue::integer(idx + int64_t(end - start));
}

// Encoder
// -------

TValue json_encode_basestring_ascii(VM& vm, TValue, CallArgs const& args);
TValue json_encode_basestring(VM& vm, TValue, CallArgs const& args);

TValue encode_basestring(VM& vm, CallArgs const& args, bool ensure_ascii) {
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, std::string(ensure_ascii ? "encode_basestring_ascii" : "encode_basestring") +
                                     "() takes exactly one argument (" + std::to_string(args.npos) + " given)");
    }
    TValue v = vm.plain(args[0]);
    if (!v.is<String>()) {
        vm.raise(vm.b.TypeError, "first argument must be a string, not " + vm.type_name(args[0]));
    }
    return vm.str(json::encode_string(v.as<String>()->data, ensure_ascii));
}

TValue json_encode_basestring_ascii(VM& vm, TValue, CallArgs const& args) { return encode_basestring(vm, args, true); }
TValue json_encode_basestring(VM& vm, TValue, CallArgs const& args) { return encode_basestring(vm, args, false); }

struct Encoder {
    VM&          vm;
    json::Format format;
    json::Writer w{format};
    bool         check_circular = true;
    bool         skipkeys       = false;
    TValue       default_fn     = TValue::none();
    TValue       encoder        = TValue::none();  // a python function, none: the native escaping
    std::unordered_set<GCObject*> markers;

    explicit Encoder(VM& vm): vm(vm) {}

    // the escaped string (with its quotes)
    void string(TValue v) {
        if (encoder.is_none()) {
            json::encode_string(w.out, v.as<String>()->data, format.ensure_ascii);
            return;
        }
        w.out += encoded(v);
    }
    std::string encoded(TValue v) {
        if (encoder.is_none()) {
            return json::encode_string(vm.plain(v).as<String>()->data, format.ensure_ascii);
        }
        TValue r = vm.call(encoder, {v});
        if (!r.is<String>()) {
            vm.raise(vm.b.TypeError, "encoder() must return a string, not " + vm.type_name(r));
        }
        return r.as<String>()->data;
    }

    void real(TValue v, double d) {
        std::string text;
        if (!json::float_text(d, format.allow_nan, text)) {
            vm.raise(vm.b.ValueError, "Out of range float values are not JSON compliant: " + vm.repr(v));
        }
        w.out += text;
    }

    // a scalar written as it is: true when v is one
    bool scalar(TValue v) {
        switch (v.type) {
        case VType::None: w.null(); return true;
        case VType::Bool: w.boolean(v.b); return true;
        case VType::Int: w.out += std::to_string(v.i); return true;
        case VType::Float: real(v, v.f); return true;
        case VType::Undef: return false;
        case VType::Obj: break;
        }
        switch (v.o->kind) {
        case ObjType::String:
            if (v.o->subclass != nullptr) {
                string(encoder.is_none() ? vm.plain(v) : v);
            } else {
                string(v);
            }
            return true;
        case ObjType::Long: w.out += v.as<Long>()->value.to_string(); return true;
        case ObjType::BoxedFloat: real(v, v.as<BoxedFloat>()->value); return true;
        default: return false;
        }
    }

    struct Mark {
        Mark(Encoder& e, GCObject* obj): e(e), obj(obj) {
            if (!e.check_circular) {
                return;
            }
            if (!e.markers.insert(obj).second) {
                e.vm.raise(e.vm.b.ValueError, "Circular reference detected");
            }
        }
        ~Mark() {
            if (e.check_circular) {
                e.markers.erase(obj);
            }
        }
        Encoder&  e;
        GCObject* obj;
    };

    void value(TValue v) {
        if (scalar(v)) {
            return;
        }
        switch (v.o->kind) {
        case ObjType::List:
        case ObjType::Tuple: array(v); return;
        case ObjType::Dict: object(v); return;
        default: break;
        }
        Mark            mark(*this, v.o);
        TValue          replaced = vm.call(default_fn, {v});
        NativeRecursion depth(vm, " while encoding a JSON object");
        value(replaced);
    }

    void array(TValue v) {
        auto items = [&]() -> std::vector<TValue> const& {
            return v.is<List>() ? v.as<List>()->items : v.as<Tuple>()->items;
        };
        if (items().empty()) {
            w.empty('[');
            return;
        }
        Mark            mark(*this, v.o);
        NativeRecursion depth(vm, " while encoding a JSON object");
        w.begin('[');
        // the list may change while its items are encoded (default(), an encoder)
        for (std::size_t i = 0; i < items().size(); i++) {
            TValue item = items()[i];
            w.item();
            value(item);
        }
        w.end(']');
    }

    void object(TValue v) {
        Dict* dict = v.as<Dict>();
        if (dict->table.size() == 0) {
            w.empty('{');
            return;
        }
        Mark            mark(*this, v.o);
        NativeRecursion depth(vm, " while encoding a JSON object");
        // python's PyMapping_Items: a list of the items (dict.items() of a subclass)
        std::vector<TValue> pairs;  // key, value, key, value...
        if (v.o->subclass == nullptr) {
            for (auto const& entry: dict->table.entries) {
                if (entry.alive) {
                    pairs.push_back(entry.key);
                    pairs.push_back(entry.value);
                }
            }
        } else {
            TValue it = vm.iter(vm.call(vm.getattr(v, vm.intern("items")), {}));
            TValue item;
            while (vm.next(it, item)) {
                TValue p = vm.plain(item);
                if (!p.is<Tuple>() || p.as<Tuple>()->items.size() != 2) {
                    vm.raise(vm.b.ValueError, "items must return tuples of 2 items");
                }
                pairs.push_back(p.as<Tuple>()->items[0]);
                pairs.push_back(p.as<Tuple>()->items[1]);
            }
        }
        if (format.sort_keys) {
            std::vector<TValue> tuples;
            for (std::size_t i = 0; i < pairs.size(); i += 2) {
                tuples.push_back(TValue::object(vm.new_tuple({pairs[i], pairs[i + 1]})));
            }
            TValue list   = TValue::object(vm.new_list(std::move(tuples)));
            TValue sorted = *vm.builtins->table.find(vm.str("sorted"));
            TValue result = vm.call(sorted, {list});
            pairs.clear();
            for (TValue t: result.as<List>()->items) {
                pairs.push_back(t.as<Tuple>()->items[0]);
                pairs.push_back(t.as<Tuple>()->items[1]);
            }
        }
        w.begin('{');
        for (std::size_t i = 0; i < pairs.size(); i += 2) {
            TValue      key = pairs[i];
            std::string text;
            if (key.is<String>()) {
                text = encoded(key);
            } else if (key.is_float() || key.is<BoxedFloat>()) {
                double      d = key.is_float() ? key.f : key.as<BoxedFloat>()->value;
                std::string ftext;
                if (!json::float_text(d, format.allow_nan, ftext)) {
                    vm.raise(vm.b.ValueError, "Out of range float values are not JSON compliant: " + vm.repr(key));
                }
                text = encoded(vm.str(ftext));
            } else if (key.is_bool() || key.is_none()) {
                text = encoded(vm.str(key.is_none() ? "null" : key.b ? "true" : "false"));
            } else if (key.is_int() || key.is<Long>()) {
                text = encoded(vm.str(key.is_int() ? std::to_string(key.i) : key.as<Long>()->value.to_string()));
            } else if (skipkeys) {
                continue;
            } else {
                vm.raise(vm.b.TypeError,
                         "keys must be str, int, float, bool or None, not " + vm.type_name(key));
            }
            w.key_raw(text);
            value(pairs[i + 1]);
        }
        w.end('}');
    }
};

TValue json_encode(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 10) {
        vm.raise(vm.b.TypeError, "encode() takes 10 arguments");
    }
    Encoder e(vm);
    e.check_circular = vm.truthy(args[1]);
    e.default_fn     = args[2];
    TValue encoder   = args[3];
    if (encoder.is<Native>() && encoder.as<Native>()->fn == json_encode_basestring_ascii) {
        e.format.ensure_ascii = true;
    } else if (encoder.is<Native>() && encoder.as<Native>()->fn == json_encode_basestring) {
        e.format.ensure_ascii = false;
    } else {
        e.encoder = encoder;
    }
    if (!args[4].is_none()) {
        e.format.pretty = true;
        e.format.indent = str_arg(vm, vm.plain(args[4]), "indent")->data;
    }
    e.format.key_separator  = str_arg(vm, vm.plain(args[5]), "make_encoder() argument 6")->data;
    e.format.item_separator = str_arg(vm, vm.plain(args[6]), "make_encoder() argument 7")->data;
    e.format.sort_keys      = vm.truthy(args[7]);
    e.skipkeys              = vm.truthy(args[8]);
    e.format.allow_nan      = vm.truthy(args[9]);
    e.value(args[0]);
    return vm.str(e.w.out);
}

}  // namespace

TValue module_json_native(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("_json");
    Pin     pin(vm, {TValue::object(mod)});
    auto    def = [&](const char* name, NativeFn fn) { vm.def(mod->globals, name, fn); };
    def("encode_basestring_ascii", json_encode_basestring_ascii);
    def("encode_basestring", json_encode_basestring);
    def("scanstring", json_scanstring);
    def("scan_once", json_scan_once);
    def("encode", json_encode);
    def("whitespace_end", json_whitespace_end);
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
