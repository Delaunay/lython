// The positions of the language server protocol: LSP counts lines from 0 and columns in UTF-16
// code units, lython counts lines from 1 and columns in bytes (the four location attributes of
// the AST nodes). The conversion is done here and nowhere else, and it is tested with non ASCII
// identifiers and strings (src/lsp/lsp_test.cpp).

#include "lsp/lsp.h"

#include <cstddef>

namespace lython {

namespace {

// the length of `text` in UTF-16 code units, from `begin` to `end` (a byte range of the UTF-8
// text). A character outside the BMP is four bytes and two code units (a surrogate pair); a lone
// surrogate (WTF-8, how the VM stores '\ud800') counts as one code unit, like a character of two
// or three bytes
std::size_t utf16_length(std::string_view text, std::size_t begin, std::size_t end) {
    std::size_t units = 0;
    std::size_t i     = begin;
    while (i < end) {
        unsigned char lead = static_cast<unsigned char>(text[i]);
        std::size_t width;
        if (lead < 0x80) {
            i += 1;
            units += 1;
        } else if (lead < 0xe0) {
            i += 2;
            units += 1;
        } else if (lead < 0xf0) {
            i += 3;
            units += 1;
        } else {
            i += 4;
            // a character outside the BMP: a surrogate pair, two code units
            units += 2;
        }
        if (i > end) {
            i = end;
        }
    }
    return units;
}

// the UTF-8 bytes of the first `units` UTF-16 code units of `text`, from `begin`. A surrogate
// pair is two code units and four bytes: it is never split, the whole character is skipped when
// it does not fit
std::size_t utf16_offset(std::string_view text, std::size_t begin, std::size_t units) {
    std::size_t i     = begin;
    std::size_t seen  = 0;
    while (seen < units && i < text.size()) {
        unsigned char lead = static_cast<unsigned char>(text[i]);
        std::size_t  width = lead < 0x80 ? 1 : (lead < 0xe0 ? 2 : (lead < 0xf0 ? 3 : 4));
        std::size_t  count = width == 4 ? 2 : 1;  // a surrogate pair is two code units
        // a pair that does not fit is skipped whole: the position is the byte after it
        if (seen + count > units) {
            i += width;
            seen += count;
            continue;
        }
        if (i + width > text.size()) {
            width = text.size() - i;
        }
        i += width;
        seen += count;
    }
    return i;
}

}  // namespace

Lines split_lines(std::string_view text) {
    Lines lines;
    lines.starts.push_back(0);
    std::size_t start = 0;
    for (std::size_t i = 0; i < text.size(); i++) {
        if (text[i] == '\n') {
            lines.terminated.push_back(true);
            start = i + 1;
            lines.starts.push_back(start);
        }
    }
    lines.terminated.push_back(false);
    return lines;
}

std::size_t line_of(Lines const& lines, std::size_t offset) {
    std::size_t low = 0;
    std::size_t high = lines.starts.size();
    while (low + 1 < high) {
        std::size_t mid = (low + high) / 2;
        if (lines.starts[mid] <= offset) {
            low = mid;
        } else {
            high = mid;
        }
    }
    return low;
}

std::string line_text(Lines const& lines, std::string_view text, std::size_t line) {
    if (line >= lines.starts.size()) {
        return std::string();
    }
    std::size_t const begin = lines.starts[line];
    std::size_t const stop  = line + 1 < lines.starts.size() ? lines.starts[line + 1] : text.size();
    return std::string(text.substr(begin, stop - begin));
}

namespace {

// the last byte of a line (the newline is not part of it): the end of the line, and the offset a
// column past its end is clamped to
std::size_t line_end(Lines const& lines, std::size_t line, std::string_view text) {
    std::size_t end = line + 1 < lines.starts.size() ? lines.starts[line + 1] : text.size();
    if (lines.terminated[line]) {
        end -= 1;
    }
    return end;
}

}  // namespace

bool lsp_position(LythonPosition const& position, std::string const& text, LspPosition& out) {
    return lsp_position(position, text, split_lines(text), out);
}

bool lsp_position(LythonPosition const& position, std::string const& text, Lines const& lines,
                  LspPosition& out) {
    if (position.line < 1) {
        return false;
    }
    if (std::size_t(position.line) > lines.starts.size()) {
        return false;
    }
    std::size_t  const line  = std::size_t(position.line) - 1;
    std::size_t  const start = lines.starts[line];
    // a column past the end of its line is the end of that line: it does not spill onto the next
    // ones (an out of range position of a client is not a position of the next line)
    std::size_t  const end   = line_end(lines, line, text);
    std::size_t        offset = start + std::size_t(std::max(position.col, 0));
    if (offset > end) {
        offset = end;
    }
    out.line      = int(line);
    out.character = int(utf16_length(text, start, offset));
    return true;
}

bool lsp_range(DiagnosticRange const& range, std::string const& text, LspRange& out) {
    return lsp_range(range, text, split_lines(text), out);
}

bool lsp_range(DiagnosticRange const& range, std::string const& text, Lines const& lines,
               LspRange& out) {
    if (!lsp_position({range.lineno, range.col_offset}, text, lines, out.start)) {
        return false;
    }
    // an unknown end is the start (an empty range)
    if (range.end_col_offset < 0) {
        out.end = out.start;
        return true;
    }
    // a range of a token (DiagnosticRange::of(lineno, col, end_col), the parse errors) has an end
    // column but no end line: it ends on its own line
    int const end_line = range.end_lineno >= 1 ? range.end_lineno : range.lineno;
    return lsp_position({end_line, range.end_col_offset}, text, lines, out.end);
}

bool lython_position(LspPosition const& position, std::string const& text, LythonPosition& out) {
    if (position.line < 0) {
        return false;
    }
    Lines const lines = split_lines(text);
    if (std::size_t(position.line) >= lines.starts.size()) {
        return false;
    }
    std::size_t const start  = lines.starts[std::size_t(position.line)];
    // a column past the end of its line is the end of the line (the newline is not part of it)
    std::size_t const end    = line_end(lines, std::size_t(position.line), text);
    std::size_t       offset = utf16_offset(text, start, std::size_t(std::max(position.character, 0)));
    if (offset > end) {
        offset = end;
    }
    out.line = int(position.line) + 1;
    out.col  = int(offset - start);
    return true;
}

jsonrpc::Value position_json(LspPosition const& position) {
    jsonrpc::Object members;
    members.emplace_back("line", jsonrpc::Value(position.line));
    members.emplace_back("character", jsonrpc::Value(position.character));
    return jsonrpc::Value(std::move(members));
}

jsonrpc::Value range_json(DiagnosticRange const& range, std::string const& text) {
    return range_json(range, text, split_lines(text));
}

jsonrpc::Value range_json(DiagnosticRange const& range, std::string const& text,
                          Lines const& lines) {
    LspRange lsp;
    if (!lsp_range(range, text, lines, lsp)) {
        return jsonrpc::Value();
    }
    jsonrpc::Object members;
    members.emplace_back("start", position_json(lsp.start));
    members.emplace_back("end", position_json(lsp.end));
    return jsonrpc::Value(std::move(members));
}

}  // namespace lython