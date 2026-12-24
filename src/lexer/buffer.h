#pragma once

#include <string>

#include "dependencies/coz_wrap.h"
#include "dependencies/fmt.h"

#include "dtypes.h"
#include "logging/exceptions.h"

/*
 *  Buffers are special reader that keep track of current line/col and indent level
 *  they only need getc() to be defined to work properly
 *
 *  StringBuffer is made to make debugging easy (might be useful for
 *  the eval option and macro gen)
 *
 *  FileBuffer is the usual reader
 */
namespace lython {
class AbstractBuffer {
    public:
    // the next byte (0-255) or EOF; returning `char` would read a 0xFF byte as EOF
    virtual int           getc()      = 0;
    virtual const String& file_name() = 0;

    AbstractBuffer() {}

    virtual ~AbstractBuffer();

    void init() { _next_char = getc(); }

    // TODO: add a hash digest compute
    // so we can hash files with little overhead
    void consume() {
        if (_next_char == EOF)
            return;

        for (String& capture: _captures) {
            capture.push_back(char(_next_char));
        }

        _col += 1;

        if (_next_char == '\n') {
            _lines.push_back(_current_line);
            _current_line.clear();
            _line += 1;
            _col = 0;

            _indent     = 0;
            _empty_line = true;
            _next_char  = getc();
            return;
        }

        _current_line.push_back(char(_next_char));

        if (_next_char == ' ') {
            if (_empty_line)
                _indent += 1;
            _next_char = getc();
            return;
        }

        _empty_line = false;
        _next_char  = getc();
    }

    // Record the characters as they are consumed (captures can be nested)
    void   start_capture() { _captures.emplace_back(); }
    String stop_capture() {
        if (_captures.empty()) {
            return String();
        }
        String text = _captures.back();
        _captures.pop_back();
        return text;
    }

    // Used to fetch a given line for error reporting
    virtual String getline(int start_line, int end_line = -1) { return ""; }

    // The text of a line that was read (1 based), the line being read is returned as far as
    // it was read and `complete` is false
    bool source_line(int line, String& out, bool& complete) const {
        if (line >= 1 && line <= int(_lines.size())) {
            out      = _lines[line - 1];
            complete = true;
            return true;
        }
        if (line == int(_lines.size()) + 1) {
            out      = _current_line;
            complete = _next_char == EOF;
            return true;
        }
        return false;
    }

    // the next character, char(EOF) at the end of the input: use eof() to tell the end
    // from a 0xFF byte
    char  peek() { return char(_next_char); }
    bool  eof() const { return _next_char == EOF; }
    int32 line() { return _line; }
    int32 col() { return _col; }
    int32 indent() { return _indent; }
    bool  empty_line() { return _empty_line; }

    virtual void reset() {
        _next_char  = ' ';
        _line       = 1;
        _col        = 0;
        _indent     = 0;
        _empty_line = true;
        _lines.clear();
        _current_line.clear();
        init();
    }

    private:
    Array<String> _captures;
    Array<String> _lines;         // the lines read so far, for error messages
    String        _current_line;  // the line being read
    int   _next_char{' '};
    int32 _line = 1;
    int32 _col  = 0;
    int32 _indent{0};
    bool  _empty_line{true};
};

class FileError: public Exception {
    public:
    template <typename... Args>
    FileError(FmtStr fmt, const Args&... args): Exception(fmt, "FileError", args...) {}
};

String read_file(String const& name);

class FileBuffer: public AbstractBuffer {
    public:
    FileBuffer(String const& name);

    ~FileBuffer() override;

    int getc() override {
        COZ_BEGIN("T::FileBuffer::getc");

        int c = ::getc(_file);

        COZ_PROGRESS_NAMED("FileBuffer::getc");
        COZ_END("T::FileBuffer::getc");
        return c;
    }

    const String& file_name() override { return _file_name; }

    void reset() override;

    String getline(int start_line, int end_line = -1) override;

    private:
    String _file_name;
    FILE*  _file{nullptr};
};

class StringBuffer: public AbstractBuffer {
    public:
    StringBuffer(String code, String const& file = "c++ string"):
        _code(std::move(code)), _file_name(file) {
        init();
    }

    StringBuffer(std::string const& code, String const& file = "c++ string"):
        _code(std::begin(code), std::end(code)), _file_name(file) {
        init();
    }

    int getc() override {
        if (_pos >= _code.size())
            return EOF;

        _pos += 1;
        return (unsigned char)(_code[_pos - 1]);
    }

    ~StringBuffer() override;

    const String& file_name() override { return _file_name; }

    private:
    uint32       _pos{0};
    String       _code;
    const String _file_name;

    public:
    void reset() override {
        _pos = 0;
        AbstractBuffer::reset();
    }

    String getline(int start_line, int end_line = -1) override {
        uint32 old_pos = _pos;
        //--

        String result;
        result.reserve(128);
        _pos = start_line;

        int c = getc();

        while (c != '\n' && c != EOF) {
            result.push_back(char(c));
            c = getc();
        }

        // --
        _pos = old_pos;
        return result;
    }

    // helper for testing
    void read_all() {
        while (!eof()) {
            consume();
        }
    }

    void load_code(const std::string& code) {
        _code = code;
        _pos  = 0;
    }
};

// Quick solution but not satisfactorya =
class ConsoleBuffer: public AbstractBuffer {
    public:
    ConsoleBuffer(bool init_now = true): _file_name("console") {
        if (init_now)
            init();
    }

    int getc() override;

    const String& file_name() override { return _file_name; }

    ~ConsoleBuffer() override;

    void fetch_next_line();

    // returns true if the ligne should be discarded
    virtual bool filter(String const& str) {
        return false;
    }

    virtual void on_next_line() {}

    private:
    int read_size = 0;

    int          i = 0;
    bool         _eof = false;  // stdin is closed
    String       buffer;
    const String _file_name;
};

}  // namespace lython
