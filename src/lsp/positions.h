#pragma once

//
// The positions of the language server protocol, and the lines of a document.
//
// LSP counts lines from 0 and columns in UTF-16 code units, lython counts lines from 1 and
// columns in bytes (the four location attributes of the AST nodes). The conversion is done here
// and nowhere else (src/lsp/positions.cpp), and the language methods read the lines of a
// document through `split_lines` / `line_of` / `line_text`.
//

#include <cstddef>
#include <string>
#include <string_view>

#include "dtypes.h"

namespace lython {

// the lines of a document: the offset of the first byte of every line, and whether the line ends
// with a newline. A document ends with a newline or not, the LSP client counts the same
struct Lines {
    Array<std::size_t> starts;
    Array<bool>        terminated;
};

// the lines of `text`
Lines split_lines(std::string_view text);

// the line `offset` is on (0 based)
std::size_t line_of(Lines const& lines, std::size_t offset);

// the text of the line `line` is on (0 based), without its newline
std::string line_text(Lines const& lines, std::string_view text, std::size_t line);

}  // namespace lython