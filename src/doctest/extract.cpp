#include "doctest/extract.h"

#include "lexer/buffer.h"
#include "lexer/lexer.h"

namespace lython {

namespace {
constexpr std::size_t npos = String::npos;
}

namespace {

// ---------------------------------------------------------------------------
// small text helpers
// ---------------------------------------------------------------------------

// the lines of `text`, split on '\n'. A trailing '\n' does end the text on an empty line: the
// lines of a block are the lines of the file, and the line of an example is counted in them
// (`"a\n"` has the lines "a" and "", as `Text.splitlines(keepends=True)` does).
Array<String> split_lines(String const& text) {
    Array<String> lines;
    String        current;
    for (char c: text) {
        if (c == '\n') {
            lines.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    lines.push_back(current);
    return lines;
}

String strip_left(String const& line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        i += 1;
    }
    return line.substr(i);
}

String strip_right(String const& line) {
    std::size_t end = line.size();
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t' || line[end - 1] == '\r')) {
        end -= 1;
    }
    return line.substr(0, end);
}

String strip(String const& line) {
    return strip_right(strip_left(line));
}

bool starts_with(String const& line, String const& prefix) {
    return line.size() >= prefix.size() && line.compare(0, prefix.size(), prefix) == 0;
}

// a `>>> ` / `...` prompt line (the prompt alone, or the prompt followed by a space)
bool is_prompt(String const& line, String const& prompt) {
    String const rest = strip_left(line);
    if (!starts_with(rest, prompt)) {
        return false;
    }
    if (rest.size() == prompt.size()) {
        return true;
    }
    return rest[prompt.size()] == ' ';
}

// the text after the prompt (`>>> ` / `... `), the prompt alone gives an empty line. The rest of
// the line is kept as written (python's doctest only strips the prompt): the indentation of a
// `...` continuation is part of the source, and a trailing `# doctest: +SKIP` is too
String after_prompt(String const& line, String const& prompt) {
    String const rest = strip_left(line);
    if (rest.size() == prompt.size()) {
        return String();
    }
    String after = rest.substr(prompt.size());
    // the prompt is followed by a space (or nothing): drop that one space
    if (!after.empty() && after[0] == ' ') {
        after = after.substr(1);
    }
    return after;
}

// the indentation of a line: the number of leading spaces / tabs
int line_indent(String const& line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        i += 1;
    }
    return int(i);
}

// the least indentation of the non-blank lines of a block: python's doctest `_min_indent`, the
// amount a text file block is dedented by before its examples are parsed
int least_indent(Array<String> const& lines) {
    int least = -1;
    for (std::size_t k = 0; k < lines.size(); k++) {
        String const& line = lines[k];
        if (strip(line).empty()) {
            continue;
        }
        int const ind = line_indent(line);
        if (least < 0 || ind < least) {
            least = ind;
        }
    }
    return least < 0 ? 0 : least;
}

// the indentation of the first non-blank line of a block: python's doctest `_indent`, the one a
// docstring that opens with a newline indents its whole body by
int first_indent(Array<String> const& lines) {
    for (std::size_t k = 0; k < lines.size(); k++) {
        String const& line = lines[k];
        if (strip(line).empty()) {
            continue;
        }
        return line_indent(line);
    }
    return 0;
}

// drop `n` leading characters from one line (a character, not a display column, like python's
// doctest: a line that is not indented at all is left as it is)
String strip_indent(String const& line, int n) {
    if (n <= 0) {
        return line;
    }
    std::size_t removed = 0;
    while (removed < line.size() && int(removed) < n &&
           (line[removed] == ' ' || line[removed] == '\t')) {
        removed += 1;
    }
    // a line with less indentation keeps what it has (python's doctest does not cut into a
    // line that is shorter than the indent)
    if (removed < line.size()) {
        return line.substr(removed);
    }
    return String();
}

// ---------------------------------------------------------------------------
// directives
// ---------------------------------------------------------------------------

// the `#` of the `# doctest:` directive of a line, npos when the line has none. A `#` inside a
// string literal is not one (python's _OPTION_DIRECTIVE_RE only matches a directive at the end
// of a line that has no quote after it), so `>>> print('# doctest: x')` keeps its whole source
std::size_t directive_at(String const& line) {
    for (std::size_t pos = 0; pos < line.size(); pos++) {
        if (line[pos] != '#') {
            continue;
        }
        // `#\s*doctest:\s*`: the `#`, then spaces / tabs, then `doctest:`, then spaces / tabs
        std::size_t i = pos + 1;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            i += 1;
        }
        if (line.compare(i, String("doctest:").size(), "doctest:") != 0) {
            continue;
        }
        i += String("doctest:").size();
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            i += 1;
        }
        // no quote after the directive: `# doctest: 'x'` is not one
        bool quoted = false;
        for (std::size_t k = i; k < line.size(); k++) {
            if (line[k] == '\'' || line[k] == '"') {
                quoted = true;
            }
        }
        if (quoted) {
            continue;
        }
        return pos;
    }
    return npos;
}

// the options of a `# doctest: +ELLIPSIS, +SKIP` directive (the leading `+` is optional, like
// python's _parse_options). An unknown name is ignored (python warns; there is nowhere to warn
// here). `text` is what follows the `# doctest:`: it may not hold a quote (that is checked by
// directive_at)
void add_directives(String const& text, DoctestDirective& out) {
    String name;
    for (std::size_t i = 0; i <= text.size(); i++) {
        if (i == text.size() || text[i] == ',') {
            String trimmed = strip(name);
            if (!trimmed.empty()) {
                if (trimmed[0] == '+') {
                    trimmed = trimmed.substr(1);
                }
                if (trimmed == "ELLIPSIS") {
                    out.ellipsis = true;
                } else if (trimmed == "NORMALIZE_WHITESPACE") {
                    out.normalize_whitespace = true;
                } else if (trimmed == "SKIP") {
                    out.skip = true;
                } else if (trimmed == "IGNORE_EXCEPTION_DETAIL") {
                    out.ignore_exception_detail = true;
                } else if (trimmed == "REPORT_UNIFIED_DIFFS") {
                    out.report_unified_diffs = true;
                }
            }
            name.clear();
        } else {
            name.push_back(text[i]);
        }
    }
}

// the `# doctest:` directive of a line (the directive of the whole line, not of a `>>>` line
// alone): its options are added to `out` and the comment is cut from the line. A `#` inside a
// string literal is not one (as CPython's _OPTION_DIRECTIVE_RE)
bool strip_directive(String& line, DoctestDirective& out) {
    std::size_t const pos = directive_at(line);
    if (pos == npos) {
        return false;
    }
    // the options are what follows the `# doctest:` (and its spaces / tabs)
    std::size_t i = pos + 1;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        i += 1;
    }
    i += String("doctest:").size();
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        i += 1;
    }
    add_directives(line.substr(i), out);
    line = strip_right(line.substr(0, pos));
    return true;
}

// ---------------------------------------------------------------------------
// the example state machine
// ---------------------------------------------------------------------------

// the `>>>` examples of one block. `lines` are the lines of the block, still indented: the
// block has already been dedented by the caller (the docstring by its own indentation, a text
// block by the indentation of its first `>>>`), and every example is dedented by its own
// `>>>` indentation (`indent`), as CPython's `_parse_example` does (the `want` is stripped of
// `indent`). `first_line` is the 1-based file line of `lines[0]`. `block_default` is the block
// level default (`# doctest: +NAME` on its own line before the first `>>>`); an example that
// writes no directive of its own takes it.
void parse_examples(Array<String> const& lines, int first_line, DoctestDirective const& block_default,
                    Array<DoctestExample>& out) {
    std::size_t i = 0;
    while (i < lines.size()) {
        String const& line = lines[i];

        // a `>>>` starts an example: a `...` or a `Traceback (most recent call last):` line
        // with no `>>>` before it is not the start of an example (python's doctest raises an
        // example for a stray `...`, we skip it; a prose Traceback line is not one at all)
        if (!is_prompt(line, ">>>")) {
            i += 1;
            continue;
        }

        DoctestExample example;
        // `first_line` is the 1-based file line of `lines[0]`, so the `>>>` of `lines[i]` is
        // on the line `first_line + i`
        example.line      = first_line + int(i);
        example.directive = block_default;

        // the indentation of this example: the one of its `>>>` line (CPython: `indent =
        // min_indent + len(m.group('indent'))`, on text that is already dedented by
        // `min_indent`). The example's own lines (the `>>>` and the `...` continuation) are
        // stripped of it, its expected output keeps its own indentation (an indented line is
        // the body of a traceback, not the source).
        int const indent = line_indent(line);
        example.indent   = indent;

        // the `>>>` line itself: the prompt and the indentation are dropped, then the
        // `# doctest:` directive of the line (a directive on a `...` line is one too, as in
        // CPython's _find_options)
        String source = after_prompt(line, ">>>");
        strip_directive(source, example.directive);

        // the `...` continuation lines: only a `...` prompt line continues the source (as in
        // CPython's _EXAMPLE_RE). An indented line is the expected output, not the source.
        // A blank line ends the example (python's doctest does the same: the source is the
        // lines up to the first blank one)
        std::size_t j = i + 1;
        while (j < lines.size()) {
            String const& next = lines[j];
            if (strip(next).empty()) {
                break;
            }
            if (is_prompt(next, "...")) {
                String cont = after_prompt(next, "...");
                strip_directive(cont, example.directive);
                source += '\n';
                source += cont;
                j += 1;
                continue;
            }
            break;
        }
        example.source = source;

        // the expected output: every following line until a blank line, a `>>>`/`...` line,
        // or the end of the block. `<BLANKLINE>` is kept verbatim (the runner translates it).
        // An indented `...` is the body of a traceback, not a `...` prompt: it is the expected
        // output, so it does not end the example. Every line is stripped of the example's own
        // indentation (CPython's `_parse_example`: `wl[indent:]`).
        Array<String> want_lines;
        while (j < lines.size()) {
            String const& want_line = lines[j];
            String const  trimmed   = strip(want_line);
            // a blank line ends the example
            if (trimmed.empty()) {
                break;
            }
            bool const indented = !want_line.empty() &&
                                  (want_line[0] == ' ' || want_line[0] == '\t');
            if (is_prompt(want_line, ">>>") ||
                (is_prompt(want_line, "...") && !indented)) {
                break;
            }
            want_lines.push_back(strip_indent(want_line, indent));
            j += 1;
        }

        // the expected output of a traceback is what follows its `Traceback` prefix: the body
        // and the exception line, not the prefix itself. The traceback is detected from the
        // first expected-output line (which may come after `...` continuation lines).
        bool traceback = !want_lines.empty() &&
                         strip(want_lines[0]) == "Traceback (most recent call last):";
        if (traceback) {
            example.expect_exception = true;
            want_lines.erase(want_lines.begin());
        }

        // join without a trailing newline
        for (std::size_t k = 0; k < want_lines.size(); k++) {
            if (k > 0) {
                example.want += '\n';
            }
            example.want += want_lines[k];
        }

        if (traceback) {
            // the exception is the last line of the expected output that is neither blank nor
            // indented (python's doctest finds it the same way)
            String exc_line;
            for (std::size_t k = 0; k < want_lines.size(); k++) {
                String const& wl = want_lines[k];
                if (strip(wl).empty()) {
                    continue;
                }
                if (wl[0] == ' ' || wl[0] == '\t') {
                    continue;
                }
                exc_line = wl;
            }

            if (!exc_line.empty()) {
                std::size_t colon = exc_line.find(": ");
                if (colon != npos) {
                    example.exception_type    = exc_line.substr(0, colon);
                    example.exception_message = exc_line.substr(colon + 2);
                } else {
                    example.exception_type = exc_line;
                    // no message: any message is accepted
                }
            }
        }

        out.push_back(example);
        i = j;
    }
}

// ---------------------------------------------------------------------------
// the python token walk
// ---------------------------------------------------------------------------

struct Frame {
    // the column of the block: the one of its header (`def`, `class`, `async def`), like the
    // indentation the lexer records. `tok.col()` is the column *after* the keyword, so a frame
    // opened by a keyword is recorded at `tok.begin_col()`
    int32  col;
    String qualname;
    String name;  // the prefix of a string token (`<prefix>` marks such a frame)
};

// the qualname of a docstring: the names of the blocks it is inside of, "<module>" at the
// top level. A frame deeper than the docstring is a block it is not inside of, and a frame
// deeper than the docstring's *column* is one the lexer has not closed yet.
String qualname_of(Array<Frame> const& frames, int32 doc_col) {
    String qualname;
    for (std::size_t k = 0; k < frames.size(); k++) {
        if (frames[k].col >= doc_col) {
            break;
        }
        // an indent frame carries no name, only the blocks a keyword opens do
        if (frames[k].qualname.empty() || frames[k].qualname == "<prefix>") {
            continue;
        }
        if (!qualname.empty()) {
            qualname += '.';
        }
        qualname += frames[k].qualname;
    }
    if (qualname.empty()) {
        qualname = "<module>";
    }
    return qualname;
}

// a docstring must be a plain str: reject bytes (b) and f-strings (f)
bool is_docstring_prefix(String const& prefix) {
    if (prefix.empty()) {
        return true;
    }
    for (char c: prefix) {
        char lower = char(::std::tolower((unsigned char)c));
        if (lower == 'b' || lower == 'f') {
            return false;
        }
    }
    return true;
}

// the docstring of the source text: `Token::identifier()` is the decoded value of the literal,
// exactly python's `__doc__`. The token's `source()` is the literal as written (quotes and
// escapes included): it is not the text of the docstring.
String docstring_text(Token const& tok) {
    return tok.identifier();
}

int count_newlines(String const& text) {
    int n = 0;
    for (char c: text) {
        if (c == '\n') {
            n += 1;
        }
    }
    return n;
}

// the file line of the first line of the docstring text. The token's line is the line the
// lexer stopped reading on (the closing quotes); the text starts `newlines` lines above it.
// NOTE: an escaped \n or a \-newline in a non-raw docstring shifts block.offset by one,
// because the decoded text has a different newline count from the source. Lines after the
// escape stay correct.
int docstring_offset(Token const& tok) {
    String const doc = docstring_text(tok);
    return tok.line() - count_newlines(doc);
}

// the name of the block a keyword opens: only def/class/struct name a frame; other
// keywords (if, for, while, with, try, except, finally, case) open a frame but carry no
// name, so their following identifier is not taken as a qualname component
bool names_block(int8 type) {
    return type == tok_def || type == tok_class || type == tok_struct;
}

// the token that opens a block: `async def` opens it at the `async` (the frame is recorded
// where the statement starts, not at the end of the keyword), the other keywords at themselves
bool opens_frame(int8 type) {
    switch (type) {
    case tok_def:
    case tok_class:
    case tok_struct:
    case tok_if:
    case tok_elif:
    case tok_else:
    case tok_for:
    case tok_while:
    case tok_with:
    case tok_try:
    case tok_except:
    case tok_finally:
    case tok_case:
    case tok_async:
        return true;
    default:
        return false;
    }
}

// the name of the block a keyword opens: the identifier that follows it and the `.` of an
// attribute. Anything else (the `(` of the parameters, a `:`, a `,`) ends the name.
bool name_part(int8 type) {
    return type == tok_identifier || type == tok_dot;
}

}  // namespace

// ---------------------------------------------------------------------------
// extract_python_doctests
// ---------------------------------------------------------------------------

Array<DoctestBlock> extract_python_doctests(String const& filename, String const& text) {
    Array<DoctestBlock> blocks;

    StringBuffer reader(text, filename);
    Lexer        lex(reader);

    Array<Frame> frames;
    bool         in_name = false;
    // a docstring can only be the first statement of a module or of the body of a
    // `def` / `class` / `struct` (python's DocTestFinder reads `__doc__`, so the string of
    // `s = """..."""` and the one of an `if` body are not docstrings): `docstring_ok` is true
    // exactly at those two places
    bool docstring_ok = true;
    // a `def` / `class` / `struct` header whose `:` has not been read yet
    bool pending = false;
    // the depth of the open ( [ { brackets: the `:` of a parameter annotation (`def f(x: int)`) is
    // inside brackets, only the `:` at depth 0 ends the header
    int32 depth = 0;
    // the column where the statement being read starts (the `async` of an `async def`, the
    // keyword of a `class` / `def`): the frame of the block is recorded there, not at the end
    // of the keyword (the lexer reports the column after the keyword)
    int32 frame_col = -1;
    // the statement being read is an `async def` (its frame opens at the `async`)
    bool  async_def = false;

    Token tok = lex.next_token();
    while (tok.type() != tok_eof) {
        int8 type = tok.type();

        // the name of the block a `def` / `class` keyword opens: the identifier that follows
        // it, and the `.` of an attribute (`class A.B:`)
        if (in_name) {
            if (name_part(type)) {
                frames.back().qualname += tok.identifier();
            } else {
                in_name = false;
            }
        }

        // the brackets of the statement being read: the `:` of a parameter annotation is inside
        // them, only the `:` at depth 0 ends the header
        if (type == tok_parens || type == tok_square || type == tok_curly) {
            depth += 1;
        } else if (type == tok_parens + 1 || type == tok_square + 1 || type == tok_curly + 1) {
            if (depth > 0) {
                depth -= 1;
            }
        }

        if (type == tok_indent) {
            frames.push_back(Frame{tok.col(), String()});
        } else if (type == tok_desindent) {
            // one tok_desindent can close several blocks (the lexer emits the others as
            // pending desindents), so a frame is closed by the column it opened on, not by
            // one token per frame
            while (!frames.empty() && frames.back().col >= tok.col()) {
                frames.pop_back();
            }
        } else if (type == tok_docstring) {
            // the prefix of a prefixed string is a tok_formatstr token before it
            String prefix;
            if (!frames.empty() && frames.back().qualname == "<prefix>") {
                prefix = frames.back().name;
                frames.pop_back();
            }
            // a triple-quoted string is a docstring only where one can be: the first statement
            // of a module or of the body of a `def` / `class` / `struct` (python's
            // DocTestFinder reads `__doc__`, so `s = """..."""` is not one)
            if (is_docstring_prefix(prefix) && docstring_ok) {
                docstring_ok = false;
                String doc = docstring_text(tok);
                // the qualname of the docstring: the blocks it is inside of
                String qualname = qualname_of(frames, tok.col());

                DoctestBlock block;
                block.filename = filename;
                block.offset   = docstring_offset(tok);
                block.qualname = qualname;

                Array<String> lines = split_lines(doc);
                // the block default: a `# doctest: +NAME` on its own line before the first
                // `>>>`. It is read here (and not in parse_examples) because a docstring whose
                // text starts with a newline has its body on the line after the token, so the
                // 1-based line of `lines[0]` is `block.offset` and not `tok.line()`.
                for (std::size_t k = 0; k < lines.size(); k++) {
                    String const& line    = lines[k];
                    String const  trimmed = strip(line);
                    if (is_prompt(line, ">>>")) {
                        break;
                    }
                    if (directive_at(trimmed) != npos) {
                        strip_directive(lines[k], block.module_default);
                    }
                }
                // the body of a docstring that opens with a newline is indented as a whole:
                // it is dedented by the indentation of its first non-blank line (python's
                // doctest `_indent`), so an example's `indent` is the indentation of its `>>>`
                // relative to the docstring itself and not the one in the file
                int const block_indent = first_indent(lines);
                if (block_indent > 0) {
                    for (std::size_t k = 0; k < lines.size(); k++) {
                        lines[k] = strip_indent(lines[k], block_indent);
                    }
                }

                // every example is dedented by its own `>>>` indentation (parse_examples)
                parse_examples(lines, block.offset, block.module_default, block.examples);

                if (!block.examples.empty()) {
                    blocks.push_back(block);
                }
            }

            // a string literal is a statement of its own: the place a docstring could be ends
            // here, whatever its prefix was (the tokens that carry no statement -- a newline,
            // a comment, an indentation -- do not)
            docstring_ok = false;
        } else if (type == tok_async) {
            // `async def` / `async for` / `async with`: the statement starts at the `async`,
            // the frame opens there. Only an `async def` names a block (an `async for` /
            // `async with` is a loop / a `with`, like their plain form)
            frame_col = tok.begin_col();
            async_def = (lex.peek_token().type() == tok_def);
        } else if (opens_frame(type)) {
            // a frame opens where its statement starts: the `async` of an `async def`, the
            // keyword otherwise (`tok.begin_col()` is the column of the keyword, `col()` is the
            // one after it)
            frame_col  = async_def ? frame_col : tok.begin_col();
            async_def  = false;
            frames.push_back(Frame{frame_col, String()});
            in_name = names_block(type) || (type == tok_async);
            // only a `def` / `class` / `struct` header opens a body whose first statement is
            // a docstring (an `if` / `for` / `try` body has none)
            pending = names_block(type) || (type == tok_async);
        } else if (type == ':' && pending && depth == 0) {
            // the `:` that ends the header opens its body: the first statement of that body
            // is a docstring. The `:` of a parameter annotation (`def f(x: int)`) is inside
            // brackets, and a `:` in the header is not the one that ends it
            docstring_ok = true;
            pending      = false;
        } else if (type == tok_formatstr) {
            // the prefix of the string that follows it: a marker frame, dropped when the
            // string token is read
            frames.push_back(Frame{tok.col(), "<prefix>"});
            frames.back().name = tok.identifier();
        }

        // any other token ends the place a docstring could be (`s = """..."""`, an `if` body);
        // the tokens that do not: the ones that carry no statement (a newline, a comment, an
        // indentation) and the `:` that just opened a body. A string literal always ends it,
        // whatever its prefix was (the tok_docstring branch of the walk above does not)
        if (type != ':' && type != tok_newline && type != tok_comment &&
            type != tok_indent && type != tok_desindent && type != tok_formatstr) {
            docstring_ok = false;
        }

        // the header ends with the token that follows it: the `:` at depth 0, or the newline of
        // a header written on one line (`def f(x: int): """..."""`). Both open the place a
        // docstring could be, and both are read before the header is closed
        if (pending && ((type == ':' && depth == 0) || type == tok_newline)) {
            docstring_ok = true;
            pending      = false;
        }

        tok = lex.next_token();
    }

    return blocks;
}

// ---------------------------------------------------------------------------
// extract_text_doctests
// ---------------------------------------------------------------------------

Array<DoctestBlock> extract_text_doctests(String const& filename, String const& text,
                                          DoctestKind kind) {
    Array<DoctestBlock> blocks;
    Array<String>       lines = split_lines(text);
    bool                fence = false;  // inside a markdown fenced block

    std::size_t i = 0;
    while (i < lines.size()) {
        String const& line = lines[i];

        // a ```lython / ``` fence opens a markdown block, its closing fence ends it (the
        // closing fence is skipped by the block collection below)
        if (kind == DoctestKind::Markdown && !fence) {
            String const trimmed = strip(line);
            if (trimmed.size() >= 3 &&
                (starts_with(trimmed, "```") || starts_with(trimmed, "~~~"))) {
                fence = true;
            }
        }

        // a `>>>` starts a block
        if (!is_prompt(line, ">>>")) {
            i += 1;
            continue;
        }

        DoctestBlock block;
        block.filename = filename;
        block.offset   = int(i) + 1;  // 1-based file line
        block.qualname = "";          // a text file has no qualname

        // collect the lines of the block: `>>>`, `...`, blank, indented, and the expected
        // output of an example. A fenced markdown block ends at its closing fence, otherwise a
        // line at column 0 that is neither a prompt, nor a blank line, nor indented ends it --
        // but only when it follows a blank line (prose between two blocks): a column-0 line
        // that directly follows a prompt or an output line is the expected output of the
        // example, not prose (python's doctest.testfile). An indented line is part of the
        // block only while no example has started yet (the fence of an indented block, or the
        // indentation of a `>>>`): once an example is running, an indented line is the body
        // of a traceback or the output of the example, and a column-0 line after it ends the
        // block (an indented block that ends at its fence would otherwise swallow the prose
        // that follows it)
        Array<String> block_lines;
        std::size_t   j            = i;
        bool          after_blank  = true;  // the line before the block is not part of it
        bool          example_seen = false;  // a `>>>` line has been read
        while (j < lines.size()) {
            String const& bl      = lines[j];
            String const  trimmed = strip(bl);
            bool const    prompt     = is_prompt(bl, ">>>") || is_prompt(bl, "...");
            bool const    indented   = !bl.empty() && (bl[0] == ' ' || bl[0] == '\t');
            bool const    fence_line = trimmed.size() >= 3 &&
                                       (starts_with(trimmed, "```") || starts_with(trimmed, "~~~"));
            if (prompt) {
                block_lines.push_back(bl);
                after_blank = false;
            } else if (indented && !example_seen) {
                block_lines.push_back(bl);
                after_blank = false;
            } else if (trimmed.empty()) {
                block_lines.push_back(bl);
                after_blank = true;
            } else if (fence && fence_line) {
                // the closing fence is not part of the block
                fence = false;
                break;
            } else if (after_blank) {
                // a column-0 line after a blank line is prose: it ends the block
                break;
            } else {
                // a column-0 line right after a prompt or an output line is the expected
                // output of the example
                block_lines.push_back(bl);
                after_blank = false;
            }
            if (is_prompt(bl, ">>>")) {
                example_seen = true;
            }
            j += 1;
        }

        // the block is dedented by the indentation of its first non-blank line (python's
        // `_min_indent`), as the docstring path does
        int const block_indent = least_indent(block_lines);
        if (block_indent > 0) {
            for (std::size_t k = 0; k < block_lines.size(); k++) {
                block_lines[k] = strip_indent(block_lines[k], block_indent);
            }
        }

        // every example is dedented by its own `>>>` indentation (parse_examples)
        parse_examples(block_lines, block.offset, block.module_default, block.examples);

        if (!block.examples.empty()) {
            blocks.push_back(block);
        }

        i = j;
    }

    return blocks;
}

}  // namespace lython