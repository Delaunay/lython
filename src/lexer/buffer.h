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

    void init() { _next_char = fetch(); }

    // Look ahead: `mark` records the state of the reader, `rewind` brings it back, the
    // characters read in between are read again (soft keywords: `match (f"{x}"):` is a
    // match statement, the lexer reads the f-string ahead of the parser)
    void mark() {
        _marking         = true;
        _mark.next_char  = _next_char;
        _mark.line       = _line;
        _mark.col        = _col;
        _mark.indent     = _indent;
        _mark.empty_line = _empty_line;
        _mark.lines      = _lines.size();
        _mark.current    = _current_line;
        _mark.captures.clear();
        for (String const& capture: _captures) {
            _mark.captures.push_back(capture.size());
        }
        _recorded.clear();
    }

    void rewind() {
        _marking    = false;
        _next_char  = _mark.next_char;
        _line       = _mark.line;
        _col        = _mark.col;
        _indent     = _mark.indent;
        _empty_line = _mark.empty_line;
        _lines.resize(_mark.lines);
        _current_line = _mark.current;
        _captures.resize(_mark.captures.size());
        for (std::size_t k = 0; k < _captures.size(); k++) {
            _captures[k].resize(_mark.captures[k]);
        }
        // the bytes fetched since the mark come before the ones not replayed yet
        for (std::size_t k = _replay_pos; k < _replay.size(); k++) {
            _recorded.push_back(_replay[k]);
        }
        _replay     = _recorded;
        _replay_pos = 0;
        _recorded.clear();
    }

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
            _next_char  = fetch();
            return;
        }

        _current_line.push_back(char(_next_char));

        if (_next_char == ' ') {
            if (_empty_line)
                _indent += 1;
            _next_char = fetch();
            return;
        }

        _empty_line = false;
        _next_char  = fetch();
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
        _replay.clear();
        _replay_pos = 0;
        _recorded.clear();
        _marking = false;
        init();
    }

    private:
    // the next byte: replayed after a rewind, read with getc otherwise
    int fetch() {
        int c;
        if (_replay_pos < _replay.size()) {
            c = _replay[_replay_pos];
            _replay_pos += 1;
            if (_replay_pos == _replay.size()) {
                _replay.clear();
                _replay_pos = 0;
            }
        } else {
            c = getc();
        }
        if (_marking) {
            _recorded.push_back(c);
        }
        return c;
    }

    struct Mark {
        int                 next_char  = ' ';
        int32               line       = 1;
        int32               col        = 0;
        int32               indent     = 0;
        bool                empty_line = true;
        std::size_t         lines      = 0;
        String              current;
        Array<std::size_t>  captures;
    };

    bool          _marking = false;
    Mark          _mark;
    Array<int>    _recorded;    // the bytes fetched since the mark
    Array<int>    _replay;      // the bytes to fetch again after a rewind
    std::size_t   _replay_pos = 0;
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

// python reads a source with universal newlines: \r\n is \n on every system (a file checked out
// on Windows, a string of the host)
String universal_newlines(String code);

// The file is read whole when the buffer is made (in binary: the newlines are converted the same way
// on every system), no file stays open
class FileBuffer: public AbstractBuffer {
    public:
    FileBuffer(String const& name);

    ~FileBuffer() override;

    int getc() override {
        if (_pos >= _code.size())
            return EOF;

        _pos += 1;
        return (unsigned char)(_code[_pos - 1]);
    }

    const String& file_name() override { return _file_name; }

    void reset() override;

    String getline(int start_line, int end_line = -1) override;

    private:
    String _file_name;
    String _code;
    uint32 _pos{0};
};

class StringBuffer: public AbstractBuffer {
    public:
    StringBuffer(String code, String const& file = "c++ string"):
        _code(universal_newlines(std::move(code))), _file_name(file) {
        init();
    }

    StringBuffer(std::string const& code, String const& file = "c++ string"):
        _code(universal_newlines(String(std::begin(code), std::end(code)))), _file_name(file) {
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
