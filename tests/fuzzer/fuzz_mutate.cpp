//
// The mutation engine of the fuzzer (see fuzz_mutate.h): one known break per program
//
#include "fuzz_mutate.h"

#include "utilities/strings.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace lython {
namespace fuzz {

namespace {

// the lines of a program, without their newline. A program that does not end with a newline
// gets one: `generate_program` guarantees it, a checked-in case may not have it
std::vector<std::string> split_lines(String const& code) {
    std::string text(code.data(), code.size());
    std::vector<std::string> lines;
    std::size_t              start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            if (start < text.size()) {
                lines.push_back(text.substr(start));
            }
            break;
        }
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    if (lines.empty()) {
        lines.push_back("");
    }
    return lines;
}

// the lines back to a program: every line followed by its newline
String join_lines(std::vector<std::string> const& lines) {
    std::stringstream ss;
    for (std::string const& line: lines) {
        ss << line << "\n";
    }
    return String(ss.str());
}

// the indentation of a line: the spaces and the tabs it starts with
std::string indent_of(std::string const& line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        i++;
    }
    return line.substr(0, i);
}

std::string trim_right(std::string line) {
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) {
        line.pop_back();
    }
    return line;
}

std::string trim_left(std::string line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
        i++;
    }
    return line.substr(i);
}

// both sides: what a piece of a line reads as when it is written back into the line
std::string trim(std::string line) {
    return trim_left(trim_right(line));
}

// the word a line starts with (`return`, `break`, `def`, `print`, and also an indented
// statement: `    return a + b` starts with the word `return`). `-1` when the line does not
// start with a word (a comment, a blank line)
std::size_t leading_word_end(std::string const& line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        i++;
    }
    if (i >= line.size() || !(isalpha(static_cast<unsigned char>(line[i])) || line[i] == '_')) {
        return std::string::npos;
    }
    std::size_t end = i;
    while (end < line.size() && (isalnum(static_cast<unsigned char>(line[end]))
                                 || line[end] == '_')) {
        end++;
    }
    return end;
}

// the keyword a line starts with (`return`, `break`, `def`, `print`): the whole word, `-1` when
// the line does not start with one. An indented line is a statement of a block, its keyword is
// the statement itself
std::string leading_word(std::string const& line) {
    std::size_t end = leading_word_end(line);
    if (end == std::string::npos) {
        return "";
    }
    return line.substr(0, end);
}

// the words a keyword is: a name the program defines is never one of them, so a definition is
// not confused with the statement that uses it
bool is_keyword(std::string const& word) {
    for (char const* keyword: {"def", "class", "return", "break", "continue", "pass", "print",
                               "for", "while", "if", "elif", "else", "import", "from", "in",
                               "range", "len", "int", "str", "float", "bool", "None", "True",
                               "False", "and", "or", "not", "lambda", "yield", "global",
                               "nonlocal", "assert", "del", "raise", "try", "except", "finally",
                               "with", "as", "is", "match", "case"}) {
        if (word == keyword) {
            return true;
        }
    }
    return false;
}

// the name a line defines: `i0: int = 1`, `i0 = 1`, `i0 += 1`, `def f0(a: int) -> int:`,
// `class C:`. Empty when the line defines nothing
std::string defined_name(std::string const& line) {
    std::string text = trim_right(line);
    // `def f0(a: int) -> int:` / `class C:`: the name is the word the keyword is followed by
    for (char const* keyword: {"def ", "class "}) {
        std::size_t size = std::string(keyword).size();
        if (text.compare(0, size, keyword) == 0) {
            std::size_t end = leading_word_end(text.substr(size));
            if (end == std::string::npos) {
                return "";
            }
            return text.substr(size, end);
        }
    }
    // an indented line is a statement, not a definition: `    i0 = 1` assigns inside a block
    if (leading_word_end(line) == std::string::npos) {
        return "";
    }
    // an assignment: the name before the first `:`, `=`, `+=`, `-=`. A keyword is not a name
    // (`return a - i2` does not define `return`)
    std::string head = leading_word(text);
    if (head.empty() || is_keyword(head)) {
        return "";
    }
    std::size_t end = text.size();
    for (std::size_t i = 0; i + 1 < text.size(); i++) {
        char const* operators[] = {": ", " = ", "+=", "-="};
        for (char const* op: operators) {
            std::size_t size = std::string(op).size();
            if (text.compare(i, size, op) == 0) {
                end = std::min(end, i);
            }
        }
    }
    std::string name = text.substr(0, end);
    for (char const& c: name) {
        if (!(isalnum(static_cast<unsigned char>(c)) || c == '_')) {
            return "";
        }
    }
    return name.empty() ? "" : name;
}

// the value of an annotated assignment (`i0: int = 1` -> "1", `s0: str = "a"` -> "\"a\""),
// empty when the line is not one
std::string annotated_value(std::string const& line) {
    std::size_t colon = line.find(':');
    if (colon == std::string::npos) {
        return "";
    }
    std::size_t equals = line.find('=');
    if (equals == std::string::npos || equals < colon) {
        return "";
    }
    std::string value = trim(line.substr(equals + 1));
    if (value.empty()) {
        return "";
    }
    // an annotated assignment of the typed subset only assigns a literal, a name or a call:
    // anything else is not a value the mutation can rewrite
    for (char const& c: value) {
        if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '"' || c == '('
              || c == ')' || c == '.')) {
            return "";
        }
    }
    return value;
}

// the annotation of an annotated assignment (`i0: int = 1` -> "int")
std::string annotation_of(std::string const& line) {
    std::size_t colon = line.find(':');
    if (colon == std::string::npos) {
        return "";
    }
    std::size_t equals = line.find('=');
    if (equals == std::string::npos || equals < colon) {
        return "";
    }
    std::string type = line.substr(colon + 1, equals - colon - 1);
    type             = trim(type);
    if (type.empty()) {
        return "";
    }
    for (char const& c: type) {
        if (!(isalnum(static_cast<unsigned char>(c)) || c == '_')) {
            return "";
        }
    }
    return type;
}

// the literal of the other type of an annotation: the mutation rewrites the value of
// `i0: int = 1` to `i0: int = "s"` and of `s0: str = "a"` to `s0: str = 0`
std::string other_type_literal(std::string const& annotation) {
    if (annotation == "int" || annotation == "i32" || annotation == "i64" || annotation == "float") {
        return "\"s\"";
    }
    if (annotation == "str" || annotation == "string") {
        return "0";
    }
    return "";
}

// the calls of a line to one of `names`, in the order they are written
struct CallSite {
    int begin = -1;     // the first column of the name
    int end   = -1;     // the column of the `)` that closes the call
    int arg_begin = -1;  // the first column of the first argument
    int arg_end   = -1;  // the column just after the first argument
};

std::vector<CallSite> calls_of(std::string const& line, std::vector<std::string> const& names) {
    std::vector<CallSite> sites;
    for (std::size_t i = 0; i + 1 < line.size(); i++) {
        CallSite site;
        bool known = false;
        for (std::string const& name: names) {
            if (name.empty()) {
                continue;
            }
            if (line.compare(i, name.size(), name) == 0) {
                std::size_t next = i + name.size();
                bool        word = i > 0 && (isalnum(static_cast<unsigned char>(line[i - 1]))
                                             || line[i - 1] == '_');
                if (!word && next < line.size() && line[next] == '(' && !is_keyword(name)) {
                    known = true;
                    break;
                }
            }
        }
        if (!known) {
            continue;
        }
        int  depth = 0;
        bool open  = false;
        for (std::size_t j = i; j < line.size(); j++) {
            if (line[j] == '(') {
                if (!open) {
                    // the `(` of the call: the arguments start after it
                    open  = true;
                    site.begin = static_cast<int>(i);
                    site.arg_begin = static_cast<int>(j + 1);
                }
                depth++;
            } else if (line[j] == ')') {
                depth--;
                if (depth == 0) {
                    site.end = static_cast<int>(j);
                    // the first argument: up to the first `,` or to the `)`
                    std::size_t stop = line.find(',', site.arg_begin);
                    if (stop == std::string::npos || stop > j) {
                        stop = j;
                    }
                    while (stop > site.arg_begin
                           && (line[stop - 1] == ' ' || line[stop - 1] == '\t')) {
                        stop--;
                    }
                    site.arg_end = static_cast<int>(stop);
                    sites.push_back(site);
                    break;
                }
            }
        }
    }
    return sites;
}

// the names the program defines with a `def` (the calls `call_arity` drops an argument of)
std::vector<std::string> defined_functions(std::vector<std::string> const& lines) {
    std::vector<std::string> names;
    for (std::string const& line: lines) {
        std::string name = defined_name(line);
        if (!name.empty() && line.compare(0, 4, "def ") == 0) {
            names.push_back(name);
        }
    }
    return names;
}

}  // namespace

char const* mutation_name(Mutation mutation) {
    switch (mutation) {
    case Mutation::DeleteDefinition: return "delete_definition";
    case Mutation::AnnotationType: return "annotation_type";
    case Mutation::CallArity: return "call_arity";
    case Mutation::DropBracket: return "drop_bracket";
    case Mutation::BadIndent: return "bad_indent";
    case Mutation::ReturnOutside: return "return_outside";
    case Mutation::BreakOutside: return "break_outside";
    case Mutation::Count: return "";
    }
    return "";
}

bool parser_record(String const& code) {
    return code == String("E-syntax") || code == String("E-indentation")
           || code == String("E-tab") || code == String("E-eof");
}

namespace {

// the words a line uses as a value: every word of the line (`return a - i2` uses `a` and `i2`,
// `print(f1(i1))` uses `print`, `f1` and `i1`)
std::vector<std::string> used_words(std::string const& line) {
    std::vector<std::string> words;
    std::size_t              i = 0;
    while (i < line.size()) {
        if (!(isalnum(static_cast<unsigned char>(line[i])) || line[i] == '_')) {
            i++;
            continue;
        }
        std::size_t start = i;
        while (i < line.size() && (isalnum(static_cast<unsigned char>(line[i]))
                                   || line[i] == '_')) {
            i++;
        }
        words.push_back(line.substr(start, i - start));
    }
    return words;
}

// does the line use `name` as a word (`print(i2)` uses `i2`, `return a - i2` uses `a` and `i2`)
bool uses_word(std::string const& line, std::string const& name) {
    for (std::string const& word: used_words(line)) {
        if (word == name) {
            return true;
        }
    }
    return false;
}

// is `name` one of the parameters of `head`, a `def` / `class` line? The parameters are the
// words between its `(` and its `)`, without the annotation and the default of each
// (`def f0(a: int, b=1) -> int:` binds `a` and `b`)
bool declares_parameter(std::string const& head, std::string const& name) {
    std::size_t open  = head.find('(');
    std::size_t close = head.find(')');
    if (open == std::string::npos || close == std::string::npos || close < open) {
        return false;
    }
    std::string text = head.substr(open + 1, close - open - 1);
    for (std::string const& word: used_words(text)) {
        if (word == name) {
            return true;
        }
    }
    return false;
}

// a mutant that was not made: the program has no line of the shape the mutation needs
Mutant skipped(Mutation mutation, std::vector<std::string> const& lines, int source_line) {
    Mutant mutant;
    mutant.mutation    = mutation;
    mutant.kind        = String(mutation_name(mutation));
    mutant.source_line = source_line;
    if (source_line > 0 && source_line <= int(lines.size())) {
        mutant.source_text = String(trim_right(lines[source_line - 1]).c_str());
    }
    return mutant;
}

// a mutant that was made: `line` is the line the mutation touched in the mutated program
Mutant made(Mutation mutation,
            std::vector<std::string> const& lines,
            int                             source_line,
            int                             line,
            char const* code_expected,
            String const& fragment = String(""),
            String const& name = String("")) {
    Mutant mutant;
    mutant.mutation      = mutation;
    mutant.kind          = String(mutation_name(mutation));
    mutant.applied       = true;
    mutant.line          = line;
    mutant.source_line   = source_line;
    mutant.code_expected = String(code_expected);
    mutant.fragment      = fragment;
    mutant.name          = name;
    if (source_line > 0 && source_line <= int(lines.size())) {
        mutant.source_text = String(trim_right(lines[source_line - 1]).c_str());
    }
    return mutant;
}

// the program with one of its lines replaced
std::vector<std::string> replace_line(std::vector<std::string> lines, int line, std::string text) {
    lines[line - 1] = text;
    return lines;
}

// does the block that holds `line` assign `name` (`i0: int = 10`, `i0 = 0`, `i0 += 1` of a
// block)? An indented line is a statement of that block, and the block runs before the module
// reads the name below it
bool assigns_in_block(std::vector<std::string> const& lines, int line, std::string const& name) {
    std::size_t depth = indent_of(lines[line]).size();
    // the first line of the block: the first indented line above it, at the same indentation
    int begin = line;
    while (begin > 0 && !lines[begin - 1].empty()
           && indent_of(lines[begin - 1]).size() >= depth) {
        begin--;
    }
    // the block ends where the indentation comes back to its own level or below
    int end = line;
    while (end + 1 < int(lines.size()) && !lines[end + 1].empty()
           && indent_of(lines[end + 1]).size() >= depth) {
        end++;
    }
    for (int k = begin; k <= end; k++) {
        if (indent_of(lines[k]).empty()) {
            continue;
        }
        if (defined_name(lines[k]) == name) {
            return true;
        }
    }
    return false;
}

// is `name` a parameter of a definition whose block holds `line`? (`def f0(a: int) -> int:`
// binds `a` for its body, and a use in that body is not an undefined name). The parameters are
// the words between the `(` and the `)` of the `def` / `class` lines above `line` whose block
// reaches it
bool bound_in_a_block(std::vector<std::string> const& lines, int line, std::string const& name) {
    for (int i = 0; i < line; i++) {
        std::string head = leading_word(lines[i]);
        if (head != "def" && head != "class") {
            continue;
        }
        // the block of the definition reaches `line`: no line of the module or of a shallower
        // block between the two
        bool holds = i + 1 < line;
        for (int k = i + 1; k < line; k++) {
            if (!lines[k].empty()
                && indent_of(lines[k]).size() <= indent_of(lines[i]).size()) {
                holds = false;
                break;
            }
        }
        if (!holds) {
            continue;
        }
        if (declares_parameter(lines[i], name)) {
            return true;
        }
    }
    return false;
}

// `delete_definition`: drop the line that defines a name and keep a use of it. The name is
// used by a later line (the uses of the typed subset are the annotated assignments, the
// augmented assignments and the print), so the name is undefined when the program runs
Mutant delete_definition(std::vector<std::string> const& lines) {
    // the definition line is dropped and a use of the name is kept, so the name is undefined
    // where it is read. The record of a `NameError` is the use, not the definition that is gone,
    // and the use the analysis reports first is the first use of the program that is not bound
    // by anything else -- which the text cannot say: a name a later line of the module rebinds
    // is defined where the analysis reads it, and a parameter of a definition whose block holds
    // the use binds it there. So the target is picked by shape (the first module level definition
    // whose name a later line uses) and `line` is `-1`: the line of the record is taken from the
    // record itself, never predicted from the text
    //
    // the definition is kept only when the name is read before anything else binds it: a later
    // module level line that assigns the name again (`i0 = 0` of the module), a parameter of a
    // definition whose block holds the use, or a block that assigns the name before the use of
    // it (`i0: int = 10` of a block, then `print(i0)` of the module) bind the name where the
    // use reads it, so dropping the definition breaks nothing. The typed programs of the fuzzer
    // are of that shape most of the time (`i0..i2`, `s0..s1` are assigned again by their own
    // statements), which is why this mutation is a skip on most of them
    std::string name;
    int         target = -1;
    for (int i = 0; i < int(lines.size()); i++) {
        std::string candidate = defined_name(lines[i]);
        if (candidate.empty()) {
            continue;
        }
        // the first use of the name after the definition that nothing binds before it: the use
        // the record of the `NameError` is on
        int use = -1;
        for (int j = i + 1; j < int(lines.size()); j++) {
            if (!uses_word(lines[j], candidate)) {
                continue;
            }
            // a module level line that assigns the name again binds it for the rest of the module
            if (indent_of(lines[j]).empty() && defined_name(lines[j]) == candidate) {
                break;
            }
            // the parameters of a definition whose block holds the use bind the name there
            if (bound_in_a_block(lines, j, candidate)) {
                break;
            }
            // a use of a block is read when the block runs, and the block may have assigned the
            // name itself before it: the use is read on the name the block bound
            if (!indent_of(lines[j]).empty() && assigns_in_block(lines, j, candidate)) {
                break;
            }
            use = j;
            break;
        }
        if (use < 0) {
            continue;
        }
        name   = candidate;
        target = i;
        break;
    }
    if (target < 0) {
        // no definition of the program has a use nothing binds before it: dropping one breaks
        // nothing
        return skipped(Mutation::DeleteDefinition, lines, -1);
    }
    std::vector<std::string> mutated = lines;
    mutated.erase(mutated.begin() + target);
    // the line is not known from the text: it is the line of the use the analysis reports first,
    // which is a line of the mutant and not the line of the definition that is dropped
    Mutant mutant = made(Mutation::DeleteDefinition, lines, target + 1, -1,
                         "E-name-undefined", String(""), String(name.c_str()));
    mutant.code = join_lines(mutated);
    return mutant;
}

// `annotation_type`: the value of an annotated assignment, a literal of the other type
// (`i0: int = 1` becomes `i0: int = "s"`). The first annotated assignment whose annotation the
// mutation knows how to contradict
Mutant annotation_type(std::vector<std::string> const& lines) {
    for (int i = 0; i < int(lines.size()); i++) {
        // an annotated assignment of the program is at the module level: an indented line is a
        // statement of a block, and `def f0(a: int) -> int:` is a definition, not an assignment
        if (!indent_of(lines[i]).empty() || leading_word(lines[i]) == "def"
            || leading_word(lines[i]) == "class") {
            continue;
        }
        std::string type = annotation_of(lines[i]);
        if (type.empty()) {
            continue;
        }
        std::string value = annotated_value(lines[i]);
        if (value.empty()) {
            continue;
        }
        std::string other = other_type_literal(type);
        if (other.empty()) {
            continue;
        }
        std::string name = defined_name(lines[i]);
        std::size_t equals = lines[i].find('=');
        std::string head = lines[i].substr(0, equals + 1);
        std::vector<std::string> mutated =
            replace_line(lines, i + 1, head + " " + other);
        Mutant mutant = made(Mutation::AnnotationType, lines, i + 1, i + 1,
                             "E-type-incompatible", String(""), String(name.c_str()));
        mutant.code = join_lines(mutated);
        return mutant;
    }
    return skipped(Mutation::AnnotationType, lines, -1);
}

// the arguments of a call, as `[begin, end)` ranges of the line: split at the commas of the top
// level, so a nested call is one argument and not two
std::vector<std::pair<int, int>> arguments_of(std::string const& line, CallSite const& site) {
    std::vector<std::pair<int, int>> arguments;
    int depth = 0;
    int start = site.arg_begin;
    for (int j = site.arg_begin; j < site.end; j++) {
        if (line[j] == '(' || line[j] == '[' || line[j] == '{') {
            depth++;
        } else if (line[j] == ')' || line[j] == ']' || line[j] == '}') {
            depth--;
        } else if (depth == 0 && line[j] == ',') {
            arguments.push_back({start, j});
            start = j + 1;
        }
    }
    arguments.push_back({start, site.end});
    // the empty arguments (`f1()`) are not arguments
    std::vector<std::pair<int, int>> kept;
    for (auto const& argument: arguments) {
        std::string text = trim_right(line.substr(argument.first, argument.second - argument.first));
        if (!text.empty()) {
            kept.push_back(argument);
        }
    }
    return kept;
}

// `call_arity`: the last argument of a call to a user function is dropped, together with the
// comma before it (`print(f1(i1, i0))` becomes `print(f1(i1))`), which is a missing positional
// argument. The call must have two arguments or more: dropping the only one of a call is the
// same break, but the call of a function of one argument reads `f1()` and the message names it,
// while a call that keeps one argument names the one it lost. The last line with such a call.
// A program that never calls a user function with two arguments has no line of this shape and
// the mutation is skipped on it (`tests/fuzz/cases/mutation_base.py` is one such program)
Mutant call_arity(std::vector<std::string> const& lines, std::vector<std::string> const& functions) {
    if (functions.empty()) {
        return skipped(Mutation::CallArity, lines, -1);
    }
    for (int i = int(lines.size()) - 1; i >= 0; i--) {
        for (CallSite const& site: calls_of(lines[i], functions)) {
            std::vector<std::pair<int, int>> arguments = arguments_of(lines[i], site);
            if (arguments.size() < 2) {
                continue;
            }
            // the last argument and the comma before it: `f1(i1, i0)` -> `f1(i1)`
            auto const& argument = arguments[arguments.size() - 1];
            std::string line = lines[i];
            int         cut  = argument.first;
            while (cut > 0 && (line[cut - 1] == ' ' || line[cut - 1] == '\t')) {
                cut--;
            }
            if (cut == 0 || line[cut - 1] != ',') {
                continue;
            }
            std::string mutated_line = line.substr(0, cut) + line.substr(argument.second);
            std::vector<std::string> mutated = replace_line(lines, i + 1, mutated_line);
            Mutant mutant = made(Mutation::CallArity, lines, i + 1, i + 1, "E-type-arity");
            mutant.code   = join_lines(mutated);
            mutant.source_text = String(trim_right(line).c_str());
            mutant.name   = String(trim_right(line.substr(argument.first,
                                                        argument.second - argument.first)).c_str());
            return mutant;
        }
    }
    return skipped(Mutation::CallArity, lines, -1);
}

// `drop_bracket`: one closing bracket of a call or of a display is deleted, the parser reads
// the rest of the file and stops on an unexpected end of file. The last closing bracket of the
// last line that has one (the `)` of the `print` of the typed programs)
Mutant drop_bracket(std::vector<std::string> const& lines) {
    for (int i = int(lines.size()) - 1; i >= 0; i--) {
        std::size_t close = lines[i].find_last_of(")]}");
        if (close == std::string::npos) {
            continue;
        }
        std::string mutated_line = lines[i].substr(0, close) + lines[i].substr(close + 1);
        std::vector<std::string> mutated = replace_line(lines, i + 1, mutated_line);
        Mutant mutant = made(Mutation::DropBracket, lines, i + 1, i + 1, "E-syntax");
        mutant.code   = join_lines(mutated);
        return mutant;
    }
    return skipped(Mutation::DropBracket, lines, -1);
}

// `bad_indent`: one statement of a block is re-indented, one space too much (an unexpected
// indent) or with a tab (a tab error). The statement is the last one of a block that has a
// statement before it:
//  - the line after it is less indented (or the program ends), so the block closes there and
//    the re-indented statement is read as the start of a statement of its own -- an unexpected
//    indent. A statement that is not the last one of its block would leave the block reading the
//    line after it as part of it, which is a valid block;
//  - a statement of the block comes before it. The first statement of a block *sets* the
//    indentation of the block, so re-indenting it re-indents the whole block and the parser
//    reads a block that is valid (measured: `def f(a: int) -> int:` / `     return a` parses)
// A typed program whose every block holds a single statement has no line of that shape: the
// module is a block too, so the fallback below re-indents a module-level statement that has a
// module-level statement before it (measured: `i0: int = 0` / ` i2: int = 2` is an unexpected
// indent, a space-indented `print(i2)` after a `def` is an unindent that does not match, a
// tab-indented one is a tab error)
Mutant bad_indent(std::vector<std::string> const& lines, bool tab) {
    for (int i = 0; i < int(lines.size()); i++) {
        std::string indent = indent_of(lines[i]);
        if (indent.empty() || lines[i].empty()) {
            continue;
        }
        // the statement is the last one of its block: the next line that is not blank is less
        // indented, or there is none. A blank line is nothing, it is not read as part of a block
        int next = i + 1;
        while (next < int(lines.size()) && trim(lines[next]).empty()) {
            next++;
        }
        if (next < int(lines.size()) && indent_of(lines[next]).size() >= indent.size()) {
            continue;
        }
        // and a statement of the same block comes before it, so it is not the statement that
        // opens the block
        int previous = i - 1;
        while (previous >= 0 && trim(lines[previous]).empty()) {
            previous--;
        }
        if (previous < 0 || indent_of(lines[previous]).size() != indent.size()) {
            continue;
        }
        std::string mutated_line;
        if (tab) {
            mutated_line = "\t" + indent + lines[i].substr(indent.size());
        } else {
            mutated_line = indent + " " + lines[i].substr(indent.size());
        }
        std::vector<std::string> mutated = replace_line(lines, i + 1, mutated_line);
        Mutant mutant = made(Mutation::BadIndent, lines, i + 1, i + 1,
                             tab ? "E-tab" : "E-indentation");
        mutant.code   = join_lines(mutated);
        return mutant;
    }
    // no indented block with two statements: the module is a block too, and a module-level
    // statement with a module-level statement before it is the same shape
    for (int i = 1; i < int(lines.size()); i++) {
        if (lines[i].empty() || lines[i - 1].empty()) {
            continue;
        }
        if (!indent_of(lines[i]).empty() || !indent_of(lines[i - 1]).empty()) {
            continue;
        }
        std::string mutated_line = (tab ? std::string("\t") : std::string(" ")) + lines[i];
        std::vector<std::string> mutated = replace_line(lines, i + 1, mutated_line);
        Mutant mutant = made(Mutation::BadIndent, lines, i + 1, i + 1,
                             tab ? "E-tab" : "E-indentation");
        mutant.code   = join_lines(mutated);
        return mutant;
    }
    return skipped(Mutation::BadIndent, lines, -1);
}

// `return_outside` / `break_outside`: the statement is moved out of the block it is in, to the
// module level. The line keeps its text and loses its indentation, and the block it leaves is
// never emptied: a line of it stays behind, so the parser reads the block and then the statement
// at the module level, which is the `E-syntax` the mutation names
Mutant move_out(std::vector<std::string> const& lines, Mutation mutation, char const* keyword) {
    for (int i = 0; i < int(lines.size()); i++) {
        std::string line = lines[i];
        std::string indent = indent_of(line);
        if (indent.empty() || leading_word(line) != keyword) {
            continue;
        }
        // the statement is in a block: the line before it opens one
        if (i == 0 || indent_of(lines[i - 1]).size() >= indent.size()) {
            continue;
        }
        std::vector<std::string> mutated;
        for (int j = 0; j < int(lines.size()); j++) {
            if (j == i) {
                mutated.push_back(line.substr(indent.size()));
            } else {
                mutated.push_back(lines[j]);
            }
        }
        Mutant mutant = made(mutation, lines, i + 1, i + 1, "E-syntax",
                             String(std::string("'") + keyword + "' outside "
                                    + (mutation == Mutation::ReturnOutside ? "function" : "loop")
                                    + ".")
                                 .c_str());
        mutant.code   = join_lines(mutated);
        mutant.name   = String(keyword);
        return mutant;
    }
    return skipped(mutation, lines, -1);
}

}  // namespace

Mutant mutate(MutationSource const& source, Mutation which) {
    std::vector<std::string> lines     = split_lines(source.code);
    // the names the program defines with a `def`: the calls `call_arity` drops an argument of.
    // A name that is also a statement of the typed subset (`print`, `range`, ...) is not one of
    // them: dropping an argument of `print(...)` is not a missing positional argument
    std::vector<std::string> functions;
    for (std::string const& name: defined_functions(lines)) {
        if (!is_keyword(name)) {
            functions.push_back(name);
        }
    }

    switch (which) {
    case Mutation::DeleteDefinition: return delete_definition(lines);
    case Mutation::AnnotationType: return annotation_type(lines);
    case Mutation::CallArity: return call_arity(lines, functions);
    case Mutation::DropBracket: return drop_bracket(lines);
    case Mutation::BadIndent: return bad_indent(lines, false);
    case Mutation::ReturnOutside: return move_out(lines, Mutation::ReturnOutside, "return");
    case Mutation::BreakOutside: return move_out(lines, Mutation::BreakOutside, "break");
    case Mutation::Count: break;
    }
    return skipped(which, lines, -1);
}

Array<Mutant> mutate(Program const& program) {
    MutationSource source;
    source.code      = program.code;
    source.path      = program.path;
    source.rule      = program.rule;
    source.seed      = program.seed;
    source.max_depth = program.max_depth;
    source.budget    = program.budget;
    return mutate(source);
}

Mutant mutate(Program const& program, Mutation which) {
    MutationSource source;
    source.code      = program.code;
    source.path      = program.path;
    source.rule      = program.rule;
    source.seed      = program.seed;
    source.max_depth = program.max_depth;
    source.budget    = program.budget;
    return mutate(source, which);
}

Array<Mutant> mutate(MutationSource const& source) {
    Array<Mutant> mutants;
    for (int i = 0; i < int(Mutation::Count); i++) {
        mutants.push_back(mutate(source, Mutation(i)));
    }
    return mutants;
}

// the mutation of a checked-in case (tests/fuzz/cases/<name>.py): the program of the file and
// the header `save_failure` / `read_program` read back (rule, seed, limits, path)
MutationSource read_case(String const& file) {
    Program program = read_program(file);
    MutationSource source;
    source.code      = program.code;
    source.path      = program.path;
    source.rule      = program.rule;
    source.seed      = program.seed;
    source.max_depth = program.max_depth;
    source.budget    = program.budget;
    return source;
}

}  // namespace fuzz
}  // namespace lython