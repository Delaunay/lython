#include "error_printer.h"

#include "ast/nodes.h"
#include "lexer/lexer.h"

namespace lython {

String        BaseErrorPrinter::indentation() { return String(indent * 2, ' '); }
std::ostream& BaseErrorPrinter::firstline() { return out; }
std::ostream& BaseErrorPrinter::newline() { return out << std::endl << indentation(); }
std::ostream& BaseErrorPrinter::errorline() { return out << std::endl; }
void          BaseErrorPrinter::end() { out << std::endl; }
std::ostream& BaseErrorPrinter::codeline() {
    return out << std::endl << indentation() << indentation() << "|";
}

// the spaces before the `^` under the byte column: a tab of the line is a tab (the terminal
// expands both lines the same way), a character is a space
String BaseErrorPrinter::padding(int32 byte_col) const {
    String pad;
    for (int32 i = 0; i < byte_col; i++) {
        if (i < int32(current_line.size()) && current_line[i] == '\t') {
            pad.push_back('\t');
        } else if (i >= int32(current_line.size()) || (current_line[i] & 0xC0) != 0x80) {
            pad.push_back(' ');
        }
    }
    return pad;
}

int32 BaseErrorPrinter::char_column(int32 byte_col) const {
    int32 col = 0;
    for (int32 i = 0; i < byte_col; i++) {
        // utf8 continuation bytes (10xxxxxx) do not start a character
        if (i >= int32(current_line.size()) || (current_line[i] & 0xC0) != 0x80) {
            col += 1;
        }
    }
    return col;
}

void BaseErrorPrinter::underline(CommonAttributes const& attr) {
    int32 begin = char_column(attr.col_offset);
    int32 size  = 1;

    if (attr.end_col_offset.has_value()) {
        size = std::max(char_column(attr.end_col_offset.value()) - begin, 1);
    }

    codeline() << padding(std::max(0, attr.col_offset)) << String(size, '^');
}

void BaseErrorPrinter::underline(DiagnosticRange const& range) {
    int32 begin = char_column(std::max(0, range.col_offset));
    int32 size  = 1;

    if (range.end_col_offset >= 0) {
        size = std::max(char_column(range.end_col_offset) - begin, 1);
    }

    codeline() << padding(std::max(0, range.col_offset)) << String(size, '^');
}

String BaseErrorPrinter::get_filename() const {
    if (lexer != nullptr) {
        return lexer->file_name();
    }
    return "<input>";
}

StmtNode* get_parent_stmt(Node* node) {
    Array<Node const*> nodes;
    Node const*        n = node;

    while (n != nullptr) {
        if (n->family() == NodeFamily::Statement) {
            return (StmtNode*)n;
        }
        if (n->family() == NodeFamily::Module) {
            return nullptr;
        }
        n = n->get_parent();

        for (auto const* prev: nodes) {
            if (prev == n) {
                kwerror(outlog(), "Circle found inside GC nodes");
                // circle should not happen
                return nullptr;
            }
        }
        nodes.push_back(n);
    }
    return nullptr;
}

void BaseErrorPrinter::underline(Token const& tok) {
    int32 begin    = char_column(tok.begin_col());
    int32 tok_size = std::max(1, char_column(tok.end_col()) - begin);
    codeline() << padding(std::max(0, tok.begin_col())) << String(tok_size, '^');
}

}  // namespace lython