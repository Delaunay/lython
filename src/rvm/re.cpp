//
// _regex: the native part of the re module (lib/re), the engine of src/regex
//
//   compile(pattern, flags, error) -> (code, flags, groups, ((name, index), ...))
//   match(code, string, pos, endpos, mode, must_advance) -> None | (spans, lastindex, pos, endpos)
//   scan(code, string, pos, endpos, limit) -> [(spans, lastindex, pos, endpos), ...]  (finditer)
//   findall(code, string, pos, endpos) -> list
//   split(code, string, maxsplit) -> list
//   sub(code, string, template, count) -> (result, n)
//   template(code, repl, error) -> (literal or group index, ...)
//
// `code` is the bytes of the compiled program (checked: only the programs of compile() run).
// mode: 0 match, 1 search, 2 fullmatch. The positions are character indexes: a str is matched
// as its bytes when it is ASCII, as its code points otherwise (the code points of the last long
// subject are kept by the natives: a tokenizer matching at increasing positions of the same
// string decodes it once). The natives are not GC safe (no callback: nothing is collected
// while they run).
//

#include "regex/regex.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include <algorithm>
#include <cstring>

namespace lython {
namespace rvm {

namespace {

regex::Unicode const vm_unicode = {unicode_isalnum, unicode_isdecimal, unicode_isspace, unicode_lower, unicode_upper};

// the subjects shorter than this are decoded at each call
constexpr int64_t cached_length = 64;

struct Subject {
    bool            is_text = true;
    uint8_t const*  narrow  = nullptr;
    char32_t const* wide    = nullptr;
    std::size_t     size    = 0;
    std::u32string  own_wide;
    std::string     own_bytes;

    bool run(regex::ProgramView program, std::size_t pos, std::size_t end, regex::Mode mode, bool must_advance,
             regex::Captures& out) const {
        return run(program, pos, end, mode, must_advance, out, nullptr);
    }

    // the same under the work budget of the run (VM::step: a catastrophic pattern explores more
    // paths than there are atoms in the universe, and the matcher has no safe point of its own)
    bool run(regex::ProgramView program, std::size_t pos, std::size_t end, regex::Mode mode, bool must_advance,
             regex::Captures& out, regex::Budget* budget) const {
        if (budget != nullptr && budget->steps > 0) {
            if (wide != nullptr) {
                return regex::match(program, wide, end, pos, mode, must_advance, out, vm_unicode, *budget);
            }
            return regex::match(program, narrow, end, pos, mode, must_advance, out, vm_unicode, *budget);
        }
        if (wide != nullptr) {
            return regex::match(program, wide, end, pos, mode, must_advance, out, vm_unicode);
        }
        return regex::match(program, narrow, end, pos, mode, must_advance, out, vm_unicode);
    }

    TValue slice(VM& vm, int64_t a, int64_t b) const {
        if (!is_text) {
            return vm.new_bytes(std::string(reinterpret_cast<char const*>(narrow) + a, std::size_t(b - a)));
        }
        if (wide != nullptr) {
            return vm.str(regex::utf8_encode(std::u32string_view(wide + a, std::size_t(b - a))));
        }
        return vm.str(std::string_view(reinterpret_cast<char const*>(narrow) + a, std::size_t(b - a)));
    }
    TValue empty(VM& vm) const { return is_text ? vm.str("") : vm.new_bytes(""); }
};

// the program of the code bytes
struct Code {
    regex::ProgramView   view;
    std::vector<int32_t> copy;
};

void load_code(VM& vm, TValue v, Code& out) {
    if (!v.is<Bytes>()) {
        vm.raise(vm.b.TypeError, "invalid regular expression program");
    }
    std::string const& data = v.as<Bytes>()->data;
    if (data.size() % 4 != 0) {
        vm.raise(vm.b.TypeError, "invalid regular expression program");
    }
    int32_t const* words = reinterpret_cast<int32_t const*>(data.data());
    if (reinterpret_cast<uintptr_t>(words) % alignof(int32_t) != 0) {
        out.copy.resize(data.size() / 4);
        std::memcpy(out.copy.data(), data.data(), data.size());
        words = out.copy.data();
    }
    if (!regex::Program::check(words, data.size() / 4)) {
        vm.raise(vm.b.TypeError, "invalid regular expression program");
    }
    out.view = regex::ProgramView{words, data.size() / 4};
}

bool program_is_text(regex::ProgramView program) { return program.words[4] != 0; }  // H_TEXT

// the subject of a match; `cache`: the list [str, bytes of its code points] of the last long
// non ASCII subject
void load_subject(VM& vm, TValue cache, TValue v, bool pattern_text, Subject& out) {
    if (v.is<String>()) {
        if (!pattern_text) {
            vm.raise(vm.b.TypeError, "cannot use a bytes pattern on a string-like object");
        }
        String* s   = v.as<String>();
        out.is_text = true;
        if (s->ascii) {
            out.narrow = reinterpret_cast<uint8_t const*>(s->data.data());
            out.size   = s->data.size();
            return;
        }
        out.size = std::size_t(s->length);
        if (s->length >= cached_length && cache.is<List>()) {
            std::vector<TValue>& slot = cache.as<List>()->items;
            if (slot[0].is_obj() && slot[0].o == s && slot[1].is<Bytes>()) {
                std::string const& data = slot[1].as<Bytes>()->data;
                if (reinterpret_cast<uintptr_t>(data.data()) % alignof(char32_t) == 0) {
                    out.wide = reinterpret_cast<char32_t const*>(data.data());
                    return;
                }
            }
            std::u32string wide = regex::utf8_decode(s->data);
            std::string    data(reinterpret_cast<char const*>(wide.data()), wide.size() * sizeof(char32_t));
            TValue         bytes = vm.new_bytes(std::move(data));
            slot[0]              = v;
            slot[1]              = bytes;
            std::string const& stored = bytes.as<Bytes>()->data;
            if (reinterpret_cast<uintptr_t>(stored.data()) % alignof(char32_t) == 0) {
                out.wide = reinterpret_cast<char32_t const*>(stored.data());
                return;
            }
        }
        out.own_wide = regex::utf8_decode(s->data);
        out.wide     = out.own_wide.data();
        return;
    }
    buffer::MemoryView view;
    if (v.is<Bytes>()) {
        out.narrow = reinterpret_cast<uint8_t const*>(v.as<Bytes>()->data.data());
        out.size   = v.as<Bytes>()->data.size();
    } else if (vm.get_buffer(v, view)) {
        out.own_bytes = view.tobytes();
        out.narrow    = reinterpret_cast<uint8_t const*>(out.own_bytes.data());
        out.size      = out.own_bytes.size();
    } else {
        vm.raise(vm.b.TypeError, "expected string or bytes-like object, got '" + vm.type_name(v) + "'");
    }
    if (pattern_text) {
        vm.raise(vm.b.TypeError, "cannot use a string pattern on a bytes-like object");
    }
    out.is_text = false;
}

int64_t int_arg(VM& vm, TValue v) {
    TValue p = vm.plain(v);
    if (p.is_integral()) {
        return p.as_int();
    }
    if (p.is<Long>()) {
        return p.as<Long>()->value.negative() ? INT64_MIN : INT64_MAX;
    }
    vm.raise(vm.b.TypeError, "'" + vm.type_name(v) + "' object cannot be interpreted as an integer");
}

// python's pos / endpos: clamped to the string
void bounds(VM& vm, TValue pos, TValue endpos, std::size_t size, std::size_t& start, std::size_t& end) {
    int64_t n = int64_t(size);
    int64_t s = std::clamp<int64_t>(int_arg(vm, pos), 0, n);
    int64_t e = std::clamp<int64_t>(int_arg(vm, endpos), 0, n);
    start     = std::size_t(s);
    end       = std::size_t(e);
}

// (spans, lastindex, pos, endpos): the state of a python Match object
TValue captures_value(VM& vm, regex::Captures const& caps, std::size_t pos, std::size_t end) {
    std::vector<TValue> spans;
    spans.reserve(caps.spans.size());
    for (int64_t v: caps.spans) {
        spans.push_back(TValue::integer(v));
    }
    TValue t = TValue::object(vm.new_tuple(std::move(spans)));
    return TValue::object(
        vm.new_tuple({t, TValue::integer(caps.lastindex), TValue::integer(int64_t(pos)), TValue::integer(int64_t(end))}));
}

std::u32string code_points(VM& vm, TValue v, bool& is_text) {
    if (v.is<String>()) {
        is_text = true;
        return regex::utf8_decode(v.as<String>()->data);
    }
    buffer::MemoryView view;
    std::string        bytes;
    if (v.is<Bytes>()) {
        bytes = v.as<Bytes>()->data;
    } else if (vm.get_buffer(v, view)) {
        bytes = view.tobytes();
    } else {
        vm.raise(vm.b.TypeError, "first argument must be string or compiled pattern");
    }
    is_text = false;
    std::u32string out;
    for (char c: bytes) {
        out += char32_t((unsigned char)c);
    }
    return out;
}

[[noreturn]] void raise_error(VM& vm, regex::Error const& err, TValue error_cls, TValue source) {
    switch (err.kind) {
    case regex::ErrorKind::Overflow: vm.raise(vm.b.OverflowError, err.message);
    case regex::ErrorKind::Value: vm.raise(vm.b.ValueError, err.message);
    case regex::ErrorKind::Index: vm.raise(vm.b.IndexError, err.message);
    case regex::ErrorKind::Recursion: vm.raise(vm.b.RecursionError, err.message);
    case regex::ErrorKind::Pattern: break;
    }
    TValue msg = vm.str(err.message);
    Pin    pin(vm, {msg});
    if (err.pos < 0) {
        vm.raise_value(vm.call(error_cls, {msg}));
    }
    vm.raise_value(vm.call(error_cls, {msg, source, TValue::integer(err.pos)}));
}

void count_args(VM& vm, CallArgs const& args, int n, const char* name) {
    if (args.npos != n) {
        vm.raise(vm.b.TypeError, std::string(name) + "() takes " + std::to_string(n) + " arguments (" +
                                     std::to_string(args.npos) + " given)");
    }
}

TValue re_compile(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, 3, "compile");
    bool           is_text = true;
    std::u32string pattern = code_points(vm, args[0], is_text);
    int64_t        flags   = int_arg(vm, args[1]);
    regex::Compiled compiled;
    try {
        compiled = regex::compile(pattern, uint32_t(flags), is_text, vm_unicode);
    } catch (regex::Error const& err) {
        raise_error(vm, err, args[2], args[0]);
    }
    std::vector<int32_t> const& words = compiled.program.words;
    TValue code = vm.new_bytes(std::string(reinterpret_cast<char const*>(words.data()), words.size() * sizeof(int32_t)));
    Pin    pin(vm, {code});
    std::vector<TValue> names;
    for (auto const& [name, index]: compiled.names) {
        TValue key = vm.str(regex::utf8_encode(name));
        pin.add(key);
        names.push_back(TValue::object(vm.new_tuple({key, TValue::integer(index)})));
        pin.add(names.back());
    }
    TValue name_tuple = TValue::object(vm.new_tuple(std::move(names)));
    pin.add(name_tuple);
    return TValue::object(vm.new_tuple({code, TValue::integer(int64_t(compiled.flags)),
                                        TValue::integer(compiled.groups), name_tuple}));
}

// the work the match may take: the steps the budget of the run still has (VM::step). The matcher
// spends them itself (rvm/regex.h), so the run is not charged again. A run with no budget of its
// own gets a bound of its own (regex_default_steps): a catastrophic pattern is bounded by it too,
// the match then does not match and the run goes on
constexpr int64_t regex_default_steps = 1000000;

// the work the match may take, and whether the run is charged for it: a run with a budget of its
// own spends it (the matcher stops at 0 and the run stops at its next safe point), a run without
// one gets the bound above and goes on with the match that did not match.
//
// The wall time of the run (VM::time_limit) is the deadline of the match too: a catastrophic
// pattern reads the clock every 64 instructions (regex::Budget::deadline) and stops at it, so
// `re.match("(a+)+b", "a" * 40)` under `--time=1` stops at its deadline and not after minutes of
// backtracking. A run with no wall time limit keeps the bound above
regex::Budget match_budget(VM& vm, bool& charged) {
    if (vm.step_limited) {
        charged = true;
        regex::Budget budget{vm.steps_remaining(), false};
        budget.deadline = vm.wait_deadline();
        return budget;
    }
    charged = false;
    regex::Budget budget{regex_default_steps, false};
    budget.deadline = vm.wait_deadline();
    return budget;
}

TValue re_match(VM& vm, TValue cache, CallArgs const& args) {
    count_args(vm, args, 6, "match");
    Code code;
    load_code(vm, args[0], code);
    Subject subject;
    load_subject(vm, cache, args[1], program_is_text(code.view), subject);
    std::size_t pos = 0, end = 0;
    bounds(vm, args[2], args[3], subject.size, pos, end);
    int64_t     mode = int_arg(vm, args[4]);
    regex::Mode m    = mode == 0 ? regex::Mode::Match : mode == 1 ? regex::Mode::Search : regex::Mode::FullMatch;
    regex::Captures caps;
    bool            charged = false;
    regex::Budget   budget  = match_budget(vm, charged);
    if (!subject.run(code.view, pos, end, m, vm.truthy(args[5]), caps, &budget)) {
        // the wall time of the run is over: the match stopped at the deadline, the run stops here
        // (LimitError{StopReason::Time}, the guest cannot catch it)
        if (budget.timed_out) {
            vm.time_exceeded();
        }
        if (budget.exhausted && charged) {
            vm.work(budget.work);  // the run stops at its next safe point (VM::step)
        }
        return TValue::none();
    }
    return captures_value(vm, caps, pos, end);
}

// the iteration of findall / finditer / sub / split: fn(captures) for each match (false: stop)
template <typename Fn>
void each_match(VM& vm, Subject const& subject, regex::ProgramView program, std::size_t pos, std::size_t end,
                Fn fn) {
    bool            must_advance = false;
    regex::Captures caps;
    bool            charged = false;
    regex::Budget   budget  = match_budget(vm, charged);
    while (pos <= end) {
        // a match is one step of the budget: a scan of a long subject does not return to a safe
        // point (VM::step), and a catastrophic pattern is bounded by the budget
        vm.step();
        if (!subject.run(program, pos, end, regex::Mode::Search, must_advance, caps, &budget)) {
            // the wall time of the run is over: the match stopped at the deadline
            if (budget.timed_out) {
                vm.time_exceeded();
            }
            // the work of the match is over: the instructions it ran are charged to the budget of
            // the run (a match that spent it stops the run at its next safe point, a match that
            // spent the bound of a VM without budget simply does not match)
            if (charged) {
                vm.work(budget.work);
            }
            return;
        }
        if (!fn(caps)) {
            return;
        }
        must_advance = caps.spans[1] == caps.spans[0];
        pos          = std::size_t(caps.spans[1]);
    }
}

TValue re_scan(VM& vm, TValue cache, CallArgs const& args) {
    count_args(vm, args, 5, "scan");
    Code code;
    load_code(vm, args[0], code);
    Subject subject;
    load_subject(vm, cache, args[1], program_is_text(code.view), subject);
    std::size_t pos = 0, end = 0;
    bounds(vm, args[2], args[3], subject.size, pos, end);
    int64_t             limit = int_arg(vm, args[4]);
    std::vector<TValue> out;
    each_match(vm, subject, code.view, pos, end, [&](regex::Captures const& caps) {
        out.push_back(captures_value(vm, caps, pos, end));
        return limit <= 0 || int64_t(out.size()) < limit;
    });
    return TValue::object(vm.new_list(std::move(out)));
}

TValue re_findall(VM& vm, TValue cache, CallArgs const& args) {
    count_args(vm, args, 4, "findall");
    Code code;
    load_code(vm, args[0], code);
    Subject subject;
    load_subject(vm, cache, args[1], program_is_text(code.view), subject);
    std::size_t pos = 0, end = 0;
    bounds(vm, args[2], args[3], subject.size, pos, end);
    int                 groups = code.view.groups();
    std::vector<TValue> out;
    auto group = [&](regex::Captures const& caps, int g) {
        int64_t a = caps.spans[std::size_t(2 * g)];
        return a < 0 ? subject.empty(vm) : subject.slice(vm, a, caps.spans[std::size_t(2 * g + 1)]);
    };
    each_match(vm, subject, code.view, pos, end, [&](regex::Captures const& caps) {
        if (groups == 0) {
            out.push_back(group(caps, 0));
        } else if (groups == 1) {
            out.push_back(group(caps, 1));
        } else {
            std::vector<TValue> items;
            for (int g = 1; g <= groups; g++) {
                items.push_back(group(caps, g));
            }
            out.push_back(TValue::object(vm.new_tuple(std::move(items))));
        }
        return true;
    });
    return TValue::object(vm.new_list(std::move(out)));
}

TValue re_split(VM& vm, TValue cache, CallArgs const& args) {
    count_args(vm, args, 3, "split");
    Code code;
    load_code(vm, args[0], code);
    Subject subject;
    load_subject(vm, cache, args[1], program_is_text(code.view), subject);
    int64_t             maxsplit = int_arg(vm, args[2]);
    int                 groups   = code.view.groups();
    std::vector<TValue> out;
    int64_t             last = 0;
    int64_t             n    = 0;
    if (maxsplit >= 0) {
        each_match(vm, subject, code.view, 0, subject.size, [&](regex::Captures const& caps) {
            if (maxsplit != 0 && n >= maxsplit) {
                return false;
            }
            out.push_back(subject.slice(vm, last, caps.spans[0]));
            for (int g = 1; g <= groups; g++) {
                int64_t a = caps.spans[std::size_t(2 * g)];
                out.push_back(a < 0 ? TValue::none() : subject.slice(vm, a, caps.spans[std::size_t(2 * g + 1)]));
            }
            n += 1;
            last = caps.spans[1];
            return maxsplit == 0 || n < maxsplit;
        });
    }
    out.push_back(subject.slice(vm, last, int64_t(subject.size)));
    return TValue::object(vm.new_list(std::move(out)));
}

TValue re_sub(VM& vm, TValue cache, CallArgs const& args) {
    count_args(vm, args, 4, "sub");
    Code code;
    load_code(vm, args[0], code);
    Subject subject;
    load_subject(vm, cache, args[1], program_is_text(code.view), subject);
    if (!args[2].is<Tuple>()) {
        vm.raise(vm.b.TypeError, "sub() template must be a tuple");
    }
    std::vector<TValue> const& items = args[2].as<Tuple>()->items;
    int64_t                    count = int_arg(vm, args[3]);
    int                        groups = code.view.groups();
    for (TValue item: items) {
        if (item.is_int() && (item.i < 0 || item.i > groups)) {
            vm.raise(vm.b.IndexError, "invalid group reference");
        }
    }
    // the result: UTF-8 text, the bytes of a bytes subject, or the code points
    std::string    out;
    std::u32string wide_out;
    auto append = [&](int64_t a, int64_t b) {
        if (subject.wide != nullptr) {
            wide_out.append(subject.wide + a, std::size_t(b - a));
        } else {
            out.append(reinterpret_cast<char const*>(subject.narrow) + a, std::size_t(b - a));
        }
    };
    auto append_literal = [&](TValue item) {
        std::string const& data = item.is<String>() ? item.as<String>()->data : item.as<Bytes>()->data;
        if (subject.wide != nullptr) {
            wide_out += regex::utf8_decode(data);
        } else {
            out += data;
        }
    };
    int64_t last = 0;
    int64_t n    = 0;
    if (count >= 0) {
        each_match(vm, subject, code.view, 0, subject.size, [&](regex::Captures const& caps) {
            append(last, caps.spans[0]);
            for (TValue item: items) {
                if (item.is_int()) {
                    int64_t a = caps.spans[std::size_t(2 * item.i)];
                    if (a >= 0) {
                        append(a, caps.spans[std::size_t(2 * item.i + 1)]);
                    }
                } else {
                    append_literal(item);
                }
            }
            last = caps.spans[1];
            n += 1;
            return count == 0 || n < count;
        });
    }
    append(last, int64_t(subject.size));
    TValue result;
    if (!subject.is_text) {
        result = vm.new_bytes(std::move(out));
    } else if (subject.wide != nullptr) {
        result = vm.str(regex::utf8_encode(wide_out));
    } else {
        result = vm.str(out);
    }
    Pin pin(vm, {result});
    return TValue::object(vm.new_tuple({result, TValue::integer(n)}));
}

TValue re_template(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, 3, "template");
    Code code;
    load_code(vm, args[0], code);
    bool           is_text = true;
    std::u32string repl;
    if (args[1].is<String>()) {
        repl = regex::utf8_decode(args[1].as<String>()->data);
    } else {
        buffer::MemoryView view;
        std::string        bytes;
        if (args[1].is<Bytes>()) {
            bytes = args[1].as<Bytes>()->data;
        } else if (vm.get_buffer(args[1], view)) {
            bytes = view.tobytes();
        } else {
            vm.raise(vm.b.TypeError, "decoding to str: need a bytes-like object, " + vm.type_name(args[1]) + " found");
        }
        is_text = false;
        for (char c: bytes) {
            repl += char32_t((unsigned char)c);
        }
    }
    // the names of the groups are not in the program: they are given by the caller
    std::vector<std::pair<std::u32string, int>> names;
    if (args[2].is<Tuple>() && args[2].as<Tuple>()->items.size() == 2) {
        TValue index = args[2].as<Tuple>()->items[1];
        if (index.is<Dict>()) {
            for (auto const& entry: index.as<Dict>()->table.entries) {
                if (entry.alive && entry.key.is<String>() && entry.value.is_int()) {
                    names.emplace_back(regex::utf8_decode(entry.key.as<String>()->data), int(entry.value.i));
                }
            }
        }
    }
    TValue error_cls = args[2].is<Tuple>() ? args[2].as<Tuple>()->items[0] : args[2];
    std::vector<regex::TemplateItem> items;
    try {
        items = regex::parse_template(repl, is_text, code.view.groups(), names, vm_unicode);
    } catch (regex::Error const& err) {
        raise_error(vm, err, error_cls, args[1]);
    }
    std::vector<TValue> out;
    Pin                 pin(vm, {});
    for (regex::TemplateItem const& item: items) {
        if (item.group >= 0) {
            out.push_back(TValue::integer(item.group));
        } else if (is_text) {
            out.push_back(vm.str(regex::utf8_encode(item.literal)));
        } else {
            std::string bytes;
            for (char32_t c: item.literal) {
                bytes += char(uint8_t(c));
            }
            out.push_back(vm.new_bytes(std::move(bytes)));
        }
        pin.add(out.back());
    }
    return TValue::object(vm.new_tuple(std::move(out)));
}

}  // namespace

TValue module_regex_native(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("_regex");
    Pin     pin(vm, {TValue::object(mod)});
    // the decoded subject kept between the calls (bound as the receiver of the natives)
    TValue cache = TValue::object(vm.new_list({TValue::none(), TValue::none()}));
    pin.add(cache);
    auto def = [&](const char* name, NativeFn fn) {
        Native* native = vm.new_native(name, fn, cache);
        native->owner  = "_regex";
        mod->globals->table.set(vm.str(name), TValue::object(native));
    };
    def("compile", re_compile);
    def("match", re_match);
    def("scan", re_scan);
    def("findall", re_findall);
    def("split", re_split);
    def("sub", re_sub);
    def("template", re_template);
    mod->globals->table.set(vm.str("MAXREPEAT"), TValue::integer(int64_t(regex::MAXREPEAT)));
    mod->globals->table.set(vm.str("MAXGROUPS"), TValue::integer(int64_t(regex::MAXGROUPS)));
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
