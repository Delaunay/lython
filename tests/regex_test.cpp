// The regular expression engine of src/regex used directly, without the VM

#include <catch2/catch_all.hpp>

#include "regex/regex.h"

using namespace lython::regex;

namespace {

// the text of the match (and groups) of pattern in text, "<none>" when there is none
std::string find(std::string_view pattern, std::string_view text, int group = 0, uint32_t flags = 0) {
    Regex        re(pattern, flags);
    Regex::Match m;
    if (!re.search(text, m)) {
        return "<none>";
    }
    return m.matched(group) ? m[group] : "<unset>";
}

Error error_of(std::string_view pattern, uint32_t flags = 0) {
    try {
        Regex re(pattern, flags);
    } catch (Error const& err) {
        return err;
    }
    FAIL("no error");
    return Error(ErrorKind::Pattern, "");
}

}  // namespace

TEST_CASE("Regex_basics") {
    CHECK(find("b+", "abbbc") == "bbb");
    CHECK(find("b+?", "abbbc") == "b");
    CHECK(find("a.c", "xabcx") == "abc");
    CHECK(find("a.c", "a\nc") == "<none>");
    CHECK(find("a.c", "a\nc", 0, DOTALL) == "a\nc");
    CHECK(find("[a-c]+", "xxcabz") == "cab");
    CHECK(find("[^a-c]+", "abxyzc") == "xyz");
    CHECK(find("\\d+", "ab 123 c") == "123");
    CHECK(find("\\w+", "  héllo  ") == "héllo");
    CHECK(find("\\s+", "a \t\nb") == " \t\n");
    CHECK(find("colou?r", "the color") == "color");
    CHECK(find("a{2,3}", "aaaa") == "aaa");
    CHECK(find("a{2,3}?", "aaaa") == "aa");
    CHECK(find("(?:ab){2}", "abababab") == "abab");
    CHECK(find("cat|dog", "hotdog") == "dog");
    CHECK(find("HELLO", "say hello", 0, IGNORECASE) == "hello");
    CHECK(find("É", "é", 0, IGNORECASE) == "é");
}

TEST_CASE("Regex_groups") {
    CHECK(find("(a)(b)?", "ac", 1) == "a");
    CHECK(find("(a)(b)?", "ac", 2) == "<unset>");
    CHECK(find("(?P<word>\\w+) (?P=word)", "say hello hello", 1) == "hello");
    CHECK(find("(\\w)\\1", "abccd") == "cc");
    CHECK(find("(a|b)*c", "ababc", 1) == "b");
    Regex        re("(?P<x>a)(?P<y>b)");
    Regex::Match m;
    REQUIRE(re.search("zab", m));
    CHECK(re.groups() == 2);
    CHECK(re.group_index("y") == 2);
    CHECK(m.start() == 1);
    CHECK(m.end(2) == 3);
    CHECK(m.lastindex == 2);
    REQUIRE(Regex("((a)b)").search("ab", m));
    CHECK(m.lastindex == 1);
}

TEST_CASE("Regex_lookaround") {
    CHECK(find("foo(?=bar)", "foobaz foobar") == "foo");
    CHECK(find("foo(?!bar)\\w+", "foobar foobaz") == "foobaz");
    CHECK(find("(?<=\\$)\\d+", "cost: $42") == "42");
    CHECK(find("(?<!\\$)\\b\\d+", "$42 17") == "17");
    CHECK(find("(?>a+)b", "aaab") == "aaab");
    CHECK(find("(?>a+)a", "aaaa") == "<none>");
    CHECK(find("a++a", "aaaa") == "<none>");
    CHECK(find("(a)?(?(1)b|c)", "c") == "c");
    CHECK(find("(a)?(?(1)b|c)", "ab") == "ab");
}

TEST_CASE("Regex_anchors") {
    CHECK(find("^b", "a\nb") == "<none>");
    CHECK(find("^b", "a\nb", 0, MULTILINE) == "b");
    CHECK(find("a$", "a\n") == "a");
    CHECK(find("a\\Z", "a\n") == "<none>");
    CHECK(find("\\bis\\b", "this is") == "is");
    CHECK(find("\\Bis", "this is") == "is");
    Regex        re("x*");
    Regex::Match m;
    REQUIRE(re.fullmatch("xxx", m));
    CHECK_FALSE(Regex("x").fullmatch("xx", m));
    CHECK(Regex("a|ab").fullmatch("ab", m));
}

TEST_CASE("Regex_sub_split") {
    CHECK(Regex("x*").sub("-", "abxd") == "-a-b--d-");
    CHECK(Regex("(\\w+) (\\w+)").sub("\\2 \\1", "hello world") == "world hello");
    CHECK(Regex("(?P<a>\\d)").sub("<\\g<a>>", "a1b2") == "a<1>b<2>");
    CHECK(Regex("a").sub("b", "aaa", 2) == "bba");
    auto parts = Regex(",\\s*").split("a, b,c");
    REQUIRE(parts.size() == 3);
    CHECK(parts[2] == "c");
    auto with_groups = Regex("(-)").split("a-b");
    CHECK(with_groups == std::vector<std::string>{"a", "-", "b"});
    CHECK(Regex("\\d").find_all("a1b22").size() == 3);
}

TEST_CASE("Regex_errors") {
    Error e = error_of("a(b");
    CHECK(e.kind == ErrorKind::Pattern);
    CHECK(e.message == "missing ), unterminated subpattern");
    CHECK(e.pos == 1);
    CHECK(error_of("*a").message == "nothing to repeat");
    CHECK(error_of("a**").message == "multiple repeat");
    CHECK(error_of("[a").message == "unterminated character set");
    CHECK(error_of("[z-a]").message == "bad character range z-a");
    CHECK(error_of("\\q").message == "bad escape \\q");
    CHECK(error_of("(?<=a+)b").message == "look-behind requires fixed-width pattern");
    CHECK(error_of("(?<=a+)b").pos == -1);
    CHECK(error_of("(?P<1>a)").message == "bad character in group name '1'");
    CHECK(error_of("(a)\\2").message == "invalid group reference 2");
    CHECK(error_of("a)").message == "unbalanced parenthesis");
    CHECK(error_of("a{3,2}").message == "min repeat greater than max repeat");
    CHECK(error_of("a{99999999999}").kind == ErrorKind::Overflow);
    CHECK(error_of("(?L)a").message == "bad inline flags: cannot use 'L' flag with a str pattern");
    CHECK(error_of("a(?i)").message == "global flags not at the start of the expression");
}

TEST_CASE("Regex_program") {
    Compiled c = compile(U"(a)(?P<n>b)", 0, true);
    CHECK(c.groups == 2);
    CHECK(c.flags == UNICODE);
    CHECK(c.names.size() == 1);
    CHECK(Program::check(c.program.words.data(), c.program.words.size()));
    std::vector<int32_t> tampered = c.program.words;
    tampered.back() ^= 1;
    CHECK_FALSE(Program::check(tampered.data(), tampered.size()));
    // bytes
    Compiled b = compile(U"\\w+", 0, false);
    CHECK(b.flags == 0);
    Captures       caps;
    std::string    text = "  ab\xe9 ";
    CHECK(match(b.program.view(), reinterpret_cast<uint8_t const*>(text.data()), text.size(), 0, Mode::Search, false,
                caps));
    CHECK(caps.spans[0] == 2);
    CHECK(caps.spans[1] == 4);  // \xe9 is not a word byte
}

TEST_CASE("Regex_long_text") {
    // no recursion on the text: long matches do not overflow the C stack
    std::string text(200000, 'a');
    CHECK(find("(?:a|b)*", text).size() == text.size());
    CHECK(find("(a)*", text, 1) == "a");
    CHECK(find(".*", text).size() == text.size());
}
