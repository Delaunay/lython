#include <catch2/catch_test_macros.hpp>

#include "doctest/extract.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "lexer/token.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;

static fs::path case_path(std::string const& name) {
    return fs::path(_SOURCE_DIRECTORY) / "tests" / "cases" / "doctest" / name;
}

static lython::String to_string(std::string const& s) {
    return lython::String(s.begin(), s.end());
}

static std::string read_case(std::string const& name) {
    std::ifstream in(case_path(name));
    std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return s;
}

TEST_CASE("probe_tokens") {
    std::string const text = read_case("qualname.py");
    lython::StringBuffer reader(to_string(text), to_string("qualname.py"));
    lython::Lexer lex(reader);
    int n = 0;
    lython::Token tok = lex.next_token();
    while (tok.type() != lython::tok_eof && n < 200) {
        std::string ident(tok.identifier().begin(), tok.identifier().end());
        std::string src(tok.source().begin(), tok.source().end());
        printf("PROBE t=%-12d line=%d col=%d bcol=%d ident=[%s] src=[%s]\n",
               (int)tok.type(), tok.line(), tok.col(), tok.begin_col(),
               ident.substr(0, 20).c_str(), src.substr(0, 20).c_str());
        n++;
        tok = lex.next_token();
    }
    CHECK(true);
}

TEST_CASE("probe_blocks") {
    {
        std::string const text = read_case("qualname.py");
        lython::StringBuffer reader(to_string(text), to_string("qualname.py"));
        lython::Lexer lex(reader);
        int n = 0;
        lython::Token tok = lex.next_token();
        while (tok.type() != lython::tok_eof && n < 200) {
            if (tok.type() == lython::tok_docstring) {
                std::string id(tok.identifier().begin(), tok.identifier().end());
                std::string sr(tok.source().begin(), tok.source().end());
                printf("PROBE DOC line=%d col=%d\n  id=[%s]\n  src=[%s]\n", tok.line(), tok.col(),
                       id.c_str(), sr.c_str());
            }
            n++;
            tok = lex.next_token();
        }
    }
    for (auto const& name: {"extract.py", "lines.py", "nested.py", "qualname.py", "directives.py"}) {
        auto blocks = lython::extract_python_doctests(to_string(name), to_string(read_case(name)));
        printf("PROBE FILE %s blocks=%d\n", name, (int)blocks.size());
        for (auto const& b: blocks) {
            std::string q(b.qualname.begin(), b.qualname.end());
            printf("PROBE   block q=[%s] offset=%d ex=%d md_skip=%d\n", q.c_str(), b.offset,
                   (int)b.examples.size(), (int)b.module_default.skip);
            for (auto const& e: b.examples) {
                std::string s(e.source.begin(), e.source.end());
                std::string w(e.want.begin(), e.want.end());
                printf("PROBE     line=%d indent=%d exc=%d type=[%s] msg=[%s] ell=%d skip=%d nw=%d ied=%d\n",
                       e.line, e.indent, (int)e.expect_exception,
                       std::string(e.exception_type.begin(), e.exception_type.end()).c_str(),
                       std::string(e.exception_message.begin(), e.exception_message.end()).c_str(),
                       (int)e.directive.ellipsis, (int)e.directive.skip,
                       (int)e.directive.normalize_whitespace, (int)e.directive.ignore_exception_detail);
                printf("PROBE       src=[%s]\n", s.c_str());
                printf("PROBE       want=[%s]\n", w.c_str());
            }
        }
    }
    CHECK(true);
}

TEST_CASE("probe_text") {
    auto rst = lython::extract_text_doctests(to_string("nested.rst"), to_string(read_case("nested.rst")),
                                             lython::DoctestKind::ReStructuredText);
    printf("PROBE rst blocks=%d\n", (int)rst.size());
    for (auto const& b: rst) {
        printf("PROBE   offset=%d ex=%d\n", b.offset, (int)b.examples.size());
        for (auto const& e: b.examples) {
            printf("PROBE     line=%d src=[%s] want=[%s]\n", e.line,
                   std::string(e.source.begin(), e.source.end()).c_str(),
                   std::string(e.want.begin(), e.want.end()).c_str());
        }
    }
    auto md = lython::extract_text_doctests(to_string("blocks.md"), to_string(read_case("blocks.md")),
                                            lython::DoctestKind::Markdown);
    printf("PROBE md blocks=%d\n", (int)md.size());
    for (auto const& b: md) {
        printf("PROBE   offset=%d ex=%d\n", b.offset, (int)b.examples.size());
        for (auto const& e: b.examples) {
            printf("PROBE     line=%d src=[%s] want=[%s]\n", e.line,
                   std::string(e.source.begin(), e.source.end()).c_str(),
                   std::string(e.want.begin(), e.want.end()).c_str());
        }
    }
    CHECK(true);
}