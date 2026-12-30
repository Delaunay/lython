#include "lexer/buffer.h"

#if __linux__
#define __STDC_WANT_LIB_EXT1__   1
#define __STDC_WANT_SECURE_LIB__ 1
#endif

#include <cstdio>
#include <cstdlib>
#include <iostream>

namespace lython {

FILE* internal_fopen(String filename) {
    FILE* file;

#if (defined __STDC_LIB_EXT1__) || BUILD_WINDOWS
    auto err = fopen_s(&file, filename.c_str(), "rb");
    if (err != 0) {
        throw FileError("{}: File `{}` does not exist", filename);
    }
#else
    file = fopen(filename.c_str(), "rb");

    if (!file) {
        throw FileError("{}: File `{}` does not exist", filename);
    }
#endif

    return file;
}

String universal_newlines(String code) {
    if (code.find('\r') == String::npos) {
        return code;
    }
    String out;
    out.reserve(code.size());
    for (std::size_t i = 0; i < code.size(); ++i) {
        if (!(code[i] == '\r' && i + 1 < code.size() && code[i + 1] == '\n')) {
            out.push_back(code[i]);
        }
    }
    return out;
}

AbstractBuffer::~AbstractBuffer() {}

FileBuffer::FileBuffer(String const& name): _file_name(name) {
    FILE* file = internal_fopen(_file_name);
    char  chunk[65536];
    std::size_t n = 0;
    while ((n = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        _code.append(chunk, n);
    }
    fclose(file);
    _code = universal_newlines(std::move(_code));

    init();
}

FileBuffer::~FileBuffer() {}

void FileBuffer::reset() {
    _pos = 0;
    AbstractBuffer::reset();
}

String FileBuffer::getline(int start_line, int end_line) {
    String result;
    result.reserve(128);
    for (std::size_t i = std::size_t(start_line); i < _code.size() && _code[i] != '\n'; ++i) {
        result.push_back(_code[i]);
    }
    return result;
}

StringBuffer::~StringBuffer() {}

ConsoleBuffer::~ConsoleBuffer() {}

int ConsoleBuffer::getc() {
    if (i < buffer.size()) {
        int o = i;
        i += 1;
        return (unsigned char)(buffer[o]);
    }
    if (_eof) {
        return EOF;
    }
    on_next_line();
    fetch_next_line();
    return getc();
}

void ConsoleBuffer::fetch_next_line() {
    buffer.clear();
    i = 0;
    buffer.reserve(128);

    int c;
    while (true) {
        c = std::getchar();
        if (c == EOF) {
            _eof = true;
            break;
        }
        buffer.push_back(char(c));
        if (c == '\n') {
            break;
        }
    }
    if (c == EOF) {
        // end the last line
        buffer.push_back('\n');
    }

    if (filter(buffer)) {
        buffer.clear();
        return;
    }
}

String read_file(String const& name) {
    FILE* file = internal_fopen(name);

    if (!file)
        throw FileError("{}: File `{}` does not exist", name);

    Array<String> data;

    size_t const buffer_size = 8192;
    size_t       read        = 0;
    size_t       total       = 0;

    do {
        data.emplace_back(buffer_size, ' ');
        auto& buffer = *(data.end() - 1);

        read = fread(&buffer[0], 1, buffer_size, file);

        total += read;
    } while (read == buffer_size);

    String aggregated(total, ' ');

    ptrdiff_t start = 0;
    for (auto& segment: data) {
        std::copy(std::begin(segment), std::end(segment), std::begin(aggregated) + start);

        start += segment.size();
    }

    kwdebug(outlog(), "read {}", aggregated);
    return aggregated;
}

}  // namespace lython
