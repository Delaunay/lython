# textwrap: CPython's module
import textwrap

text = ("The quick brown fox jumps over the lazy dog. Lorem ipsum dolor sit amet, consectetur "
        "adipiscing elit, sed do eiusmod tempor incididunt ut labore et dolore magna aliqua.")
print(textwrap.wrap(text, width=30))
print(textwrap.fill(text, width=40))
print(textwrap.fill(text, width=25, initial_indent="* ", subsequent_indent="  "))
print(textwrap.shorten(text, width=50))
print(textwrap.shorten("Hello  world!", width=12))
print(textwrap.shorten("Hello world!", width=11, placeholder="..."))
print(textwrap.wrap("averyveryverylongwordthatdoesnotfit and more", width=10))
print(textwrap.wrap("averyveryverylongwordthatdoesnotfit and more", width=10, break_long_words=False))
print(textwrap.wrap("well-known hyphenated-words here", width=12))
print(textwrap.wrap("well-known hyphenated-words here", width=12, break_on_hyphens=False))
print(textwrap.wrap("tabs\there\tand there", width=20, expand_tabs=True, tabsize=4))
print(textwrap.wrap("Sentence one.  Sentence two. Three", width=80, fix_sentence_endings=True))
print(textwrap.wrap("line one\nline two", width=80, replace_whitespace=True))
print(textwrap.wrap("a b c d e f g h i j", width=5, max_lines=2))
print(textwrap.wrap("", width=10), textwrap.fill("   ", width=10))
print(repr(textwrap.dedent("""
    def f():
        return 1
      # comment
""")))
print(repr(textwrap.dedent("  a\n\t b\n")))
print(repr(textwrap.indent("one\ntwo\n\nthree\n", "> ")))
print(repr(textwrap.indent("one\n\n two\n", "+ ", lambda line: True)))
w = textwrap.TextWrapper(width=20, drop_whitespace=False)
print(w.wrap("  leading and trailing spaces  "))
try:
    textwrap.wrap("x", width=0)
except ValueError as e:
    print(e)
