//
// re: python's re module compiled when it is first imported (frozen.h), on the regular
// expressions of the native _regex module (re.cpp, src/regex): CPython's functions, flags,
// caches and error, python versions of the Pattern and Match objects of _sre
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

// clang-format off
char const* const frozen_re = R"PYRE(#
# Secret Labs' Regular Expression Engine
#
# re-compatible interface for the sre matching engine
#
# Copyright (c) 1998-2001 by Secret Labs AB.  All rights reserved.
#
# This version of the SRE library can be redistributed under CNRI's
# Python 1.6 license.  For any other use, please contact Secret Labs
# AB (info@pythonware.com).
#
# Portions of this engine have been developed in cooperation with
# CNRI.  Hewlett-Packard provided funding for 1.6 integration and
# other compatibility work.
#

r"""Support for regular expressions (RE).

This module provides regular expression matching operations similar to
those found in Perl.  It supports both 8-bit and Unicode strings; both
the pattern and the strings being processed can contain null bytes and
characters outside the US ASCII range.

Regular expressions can contain both special and ordinary characters.
Most ordinary characters, like "A", "a", or "0", are the simplest
regular expressions; they simply match themselves.  You can
concatenate ordinary characters, so last matches the string 'last'.

The special characters are:
    "."      Matches any character except a newline.
    "^"      Matches the start of the string.
    "$"      Matches the end of the string or just before the newline at
             the end of the string.
    "*"      Matches 0 or more (greedy) repetitions of the preceding RE.
             Greedy means that it will match as many repetitions as possible.
    "+"      Matches 1 or more (greedy) repetitions of the preceding RE.
    "?"      Matches 0 or 1 (greedy) of the preceding RE.
    *?,+?,?? Non-greedy versions of the previous three special characters.
    {m,n}    Matches from m to n repetitions of the preceding RE.
    {m,n}?   Non-greedy version of the above.
    "\\"     Either escapes special characters or signals a special sequence.
    []       Indicates a set of characters.
             A "^" as the first character indicates a complementing set.
    "|"      A|B, creates an RE that will match either A or B.
    (...)    Matches the RE inside the parentheses.
             The contents can be retrieved or matched later in the string.
    (?aiLmsux) The letters set the corresponding flags defined below.
    (?:...)  Non-grouping version of regular parentheses.
    (?P<name>...) The substring matched by the group is accessible by name.
    (?P=name)     Matches the text matched earlier by the group named name.
    (?#...)  A comment; ignored.
    (?=...)  Matches if ... matches next, but doesn't consume the string.
    (?!...)  Matches if ... doesn't match next.
    (?<=...) Matches if preceded by ... (must be fixed length).
    (?<!...) Matches if not preceded by ... (must be fixed length).
    (?(id/name)yes|no) Matches yes pattern if the group with id/name matched,
                       the (optional) no pattern otherwise.

The special sequences consist of "\\" and a character from the list
below.  If the ordinary character is not on the list, then the
resulting RE will match the second character.
    \number  Matches the contents of the group of the same number.
    \A       Matches only at the start of the string.
    \Z       Matches only at the end of the string.
    \b       Matches the empty string, but only at the start or end of a word.
    \B       Matches the empty string, but not at the start or end of a word.
    \d       Matches any decimal digit; equivalent to the set [0-9] in
             bytes patterns or string patterns with the ASCII flag.
             In string patterns without the ASCII flag, it will match the whole
             range of Unicode digits.
    \D       Matches any non-digit character; equivalent to [^\d].
    \s       Matches any whitespace character; equivalent to [ \t\n\r\f\v] in
             bytes patterns or string patterns with the ASCII flag.
             In string patterns without the ASCII flag, it will match the whole
             range of Unicode whitespace characters.
    \S       Matches any non-whitespace character; equivalent to [^\s].
    \w       Matches any alphanumeric character; equivalent to [a-zA-Z0-9_]
             in bytes patterns or string patterns with the ASCII flag.
             In string patterns without the ASCII flag, it will match the
             range of Unicode alphanumeric characters (letters plus digits
             plus underscore).
             With LOCALE, it will match the set [0-9_] plus characters defined
             as letters for the current locale.
    \W       Matches the complement of \w.
    \\       Matches a literal backslash.

This module exports the following functions:
    match     Match a regular expression pattern to the beginning of a string.
    fullmatch Match a regular expression pattern to all of a string.
    search    Search a string for the presence of a pattern.
    sub       Substitute occurrences of a pattern found in a string.
    subn      Same as sub, but also return the number of substitutions made.
    split     Split a string by the occurrences of a pattern.
    findall   Find all occurrences of a pattern in a string.
    finditer  Return an iterator yielding a Match object for each match.
    compile   Compile a pattern into a Pattern object.
    purge     Clear the regular expression cache.
    escape    Backslash all non-alphanumerics in a string.

Each function other than purge and escape can take an optional 'flags' argument
consisting of one or more of the following module constants, joined by "|".
A, L, and U are mutually exclusive.
    A  ASCII       For string patterns, make \w, \W, \b, \B, \d, \D
                   match the corresponding ASCII character categories
                   (rather than the whole Unicode categories, which is the
                   default).
                   For bytes patterns, this flag is the only available
                   behaviour and needn't be specified.
    I  IGNORECASE  Perform case-insensitive matching.
    L  LOCALE      Make \w, \W, \b, \B, dependent on the current locale.
    M  MULTILINE   "^" matches the beginning of lines (after a newline)
                   as well as the string.
                   "$" matches the end of lines (before a newline) as well
                   as the end of the string.
    S  DOTALL      "." matches any character at all, including the newline.
    X  VERBOSE     Ignore whitespace and comments for nicer looking RE's.
    U  UNICODE     For compatibility only. Ignored for string patterns (it
                   is the default), and forbidden for bytes patterns.

This module also defines an exception 'error'.

"""

import enum
import functools
import _regex
from . import _constants
from ._constants import error


# public symbols
__all__ = [
    "match", "fullmatch", "search", "sub", "subn", "split",
    "findall", "finditer", "compile", "purge", "template", "escape",
    "error", "Pattern", "Match", "A", "I", "L", "M", "S", "X", "U",
    "ASCII", "IGNORECASE", "LOCALE", "MULTILINE", "DOTALL", "VERBOSE",
    "UNICODE", "NOFLAG", "RegexFlag",
]

__version__ = "2.2.1"

@enum.global_enum
@enum._simple_enum(enum.IntFlag, boundary=enum.KEEP)
class RegexFlag:
    NOFLAG = 0
    ASCII = A = _constants.SRE_FLAG_ASCII # assume ascii "locale"
    IGNORECASE = I = _constants.SRE_FLAG_IGNORECASE # ignore case
    LOCALE = L = _constants.SRE_FLAG_LOCALE # assume current 8-bit locale
    UNICODE = U = _constants.SRE_FLAG_UNICODE # assume unicode "locale"
    MULTILINE = M = _constants.SRE_FLAG_MULTILINE # make anchors look for newline
    DOTALL = S = _constants.SRE_FLAG_DOTALL # make dot match newline
    VERBOSE = X = _constants.SRE_FLAG_VERBOSE # ignore whitespace and comments
    # sre extensions (experimental, don't rely on these)
    TEMPLATE = T = _constants.SRE_FLAG_TEMPLATE # unknown purpose, deprecated
    DEBUG = _constants.SRE_FLAG_DEBUG # dump pattern after compilation
    __str__ = object.__str__
    _numeric_repr_ = hex

# --------------------------------------------------------------------
# public interface

def match(pattern, string, flags=0):
    """Try to apply the pattern at the start of the string, returning
    a Match object, or None if no match was found."""
    return _compile(pattern, flags).match(string)

def fullmatch(pattern, string, flags=0):
    """Try to apply the pattern to all of the string, returning
    a Match object, or None if no match was found."""
    return _compile(pattern, flags).fullmatch(string)

def search(pattern, string, flags=0):
    """Scan through string looking for a match to the pattern, returning
    a Match object, or None if no match was found."""
    return _compile(pattern, flags).search(string)

def sub(pattern, repl, string, count=0, flags=0):
    """Return the string obtained by replacing the leftmost
    non-overlapping occurrences of the pattern in string by the
    replacement repl.  repl can be either a string or a callable;
    if a string, backslash escapes in it are processed.  If it is
    a callable, it's passed the Match object and must return
    a replacement string to be used."""
    return _compile(pattern, flags).sub(repl, string, count)

def subn(pattern, repl, string, count=0, flags=0):
    """Return a 2-tuple containing (new_string, number).
    new_string is the string obtained by replacing the leftmost
    non-overlapping occurrences of the pattern in the source
    string by the replacement repl.  number is the number of
    substitutions that were made. repl can be either a string or a
    callable; if a string, backslash escapes in it are processed.
    If it is a callable, it's passed the Match object and must
    return a replacement string to be used."""
    return _compile(pattern, flags).subn(repl, string, count)

def split(pattern, string, maxsplit=0, flags=0):
    """Split the source string by the occurrences of the pattern,
    returning a list containing the resulting substrings.  If
    capturing parentheses are used in pattern, then the text of all
    groups in the pattern are also returned as part of the resulting
    list.  If maxsplit is nonzero, at most maxsplit splits occur,
    and the remainder of the string is returned as the final element
    of the list."""
    return _compile(pattern, flags).split(string, maxsplit)

def findall(pattern, string, flags=0):
    """Return a list of all non-overlapping matches in the string.

    If one or more capturing groups are present in the pattern, return
    a list of groups; this will be a list of tuples if the pattern
    has more than one group.

    Empty matches are included in the result."""
    return _compile(pattern, flags).findall(string)

def finditer(pattern, string, flags=0):
    """Return an iterator over all non-overlapping matches in the
    string.  For each match, the iterator returns a Match object.

    Empty matches are included in the result."""
    return _compile(pattern, flags).finditer(string)

def compile(pattern, flags=0):
    "Compile a regular expression pattern, returning a Pattern object."
    return _compile(pattern, flags)

def purge():
    "Clear the regular expression caches"
    _cache.clear()
    _cache2.clear()
    _compile_template.cache_clear()

def template(pattern, flags=0):
    "Compile a template pattern, returning a Pattern object, deprecated"
    import warnings
    warnings.warn("The re.template() function is deprecated "
                  "as it is an undocumented function "
                  "without an obvious purpose. "
                  "Use re.compile() instead.",
                  DeprecationWarning)
    return _compile(pattern, flags|T)

# SPECIAL_CHARS
# closing ')', '}' and ']'
# '-' (a range in character set)
# '&', '~', (extended character set operations)
# '#' (comment) and WHITESPACE (ignored) in verbose mode
_special_chars_map = {i: '\\' + chr(i) for i in b'()[]{}?*+-|^$\\.&~# \t\n\r\v\f'}

def escape(pattern):
    """
    Escape special characters in a string.
    """
    if isinstance(pattern, str):
        return pattern.translate(_special_chars_map)
    else:
        pattern = str(pattern, 'latin1')
        return pattern.translate(_special_chars_map).encode('latin1')

# --------------------------------------------------------------------
# Pattern and Match (python's _sre objects, on the engine of the native _regex)

_MAXSIZE = 9223372036854775807

_FLAG_NAMES = (
    ("re.TEMPLATE", _constants.SRE_FLAG_TEMPLATE),
    ("re.IGNORECASE", _constants.SRE_FLAG_IGNORECASE),
    ("re.LOCALE", _constants.SRE_FLAG_LOCALE),
    ("re.MULTILINE", _constants.SRE_FLAG_MULTILINE),
    ("re.DOTALL", _constants.SRE_FLAG_DOTALL),
    ("re.UNICODE", _constants.SRE_FLAG_UNICODE),
    ("re.VERBOSE", _constants.SRE_FLAG_VERBOSE),
    ("re.DEBUG", _constants.SRE_FLAG_DEBUG),
    ("re.ASCII", _constants.SRE_FLAG_ASCII),
)


class Pattern:
    """Compiled regular expression object."""

    __slots__ = ('_code', '_pattern', '_flags', '_groups', '_groupindex', '_names')

    def __init__(self, *args, **kwargs):
        raise TypeError("cannot create 're.Pattern' instances")

    @classmethod
    def _make(cls, pattern, flags):
        self = object.__new__(cls)
        code, flags, groups, names = _regex.compile(pattern, flags, error)
        self._code = code
        self._pattern = pattern
        self._flags = flags
        self._groups = groups
        self._groupindex = dict(names)
        self._names = {index: name for name, index in names}
        return self

    @property
    def pattern(self):
        """The pattern string from which the RE object was compiled."""
        return self._pattern

    @property
    def flags(self):
        """The regex matching flags."""
        return self._flags

    @property
    def groups(self):
        """The number of capturing groups in the pattern."""
        return self._groups

    @property
    def groupindex(self):
        """A dictionary mapping group names to group numbers."""
        return dict(self._groupindex)

    def _match(self, string, pos, endpos, mode, must_advance=False):
        r = _regex.match(self._code, string, pos, endpos, mode, must_advance)
        if r is None:
            return None
        return _new_match(self, string, r)

    def match(self, string, pos=0, endpos=_MAXSIZE):
        """Matches zero or more characters at the beginning of the string."""
        r = _regex.match(self._code, string, pos, endpos, 0, False)
        if r is None:
            return None
        return _new_match(self, string, r)

    def fullmatch(self, string, pos=0, endpos=_MAXSIZE):
        """Matches against all of the string."""
        r = _regex.match(self._code, string, pos, endpos, 2, False)
        if r is None:
            return None
        return _new_match(self, string, r)

    def search(self, string, pos=0, endpos=_MAXSIZE):
        """Scan through string looking for a match, and return a corresponding match object instance.

        Return None if no position in the string matches."""
        r = _regex.match(self._code, string, pos, endpos, 1, False)
        if r is None:
            return None
        return _new_match(self, string, r)

    def findall(self, string, pos=0, endpos=_MAXSIZE):
        """Return a list of all non-overlapping matches of pattern in string."""
        return _regex.findall(self._code, string, pos, endpos)

    def finditer(self, string, pos=0, endpos=_MAXSIZE):
        """Return an iterator over all non-overlapping matches for the RE pattern in string.

        For each match, the iterator returns a match object."""
        return self._finditer(string, pos, endpos, _regex.scan(self._code, string, pos, endpos, 0))

    def _finditer(self, string, pos, endpos, found):
        for r in found:
            yield _new_match(self, string, r)

    def split(self, string, maxsplit=0):
        """Split string by the occurrences of pattern."""
        return _regex.split(self._code, string, maxsplit)

    def _subx(self, repl, string, count):
        if callable(repl):
            found = _regex.scan(self._code, string, 0, _MAXSIZE, count) if count >= 0 else []
            pieces = []
            last = 0
            isbytes = not isinstance(string, str)
            for r in found:
                spans = r[0]
                b = spans[0]
                if last < b:
                    pieces.append(_slice(string, last, b, isbytes))
                item = repl(_new_match(self, string, r))
                if item is not None:
                    pieces.append(item)
                last = spans[1]
            n = len(string)
            if last < n:
                pieces.append(_slice(string, last, n, isbytes))
            if isbytes:
                return b''.join(pieces), len(found)
            return ''.join(pieces), len(found)
        template = _compile_template(self, repl)
        return _regex.sub(self._code, string, template, count)

    def sub(self, repl, string, count=0):
        """Return the string obtained by replacing the leftmost non-overlapping occurrences of pattern in string by the replacement repl."""
        return self._subx(repl, string, count)[0]

    def subn(self, repl, string, count=0):
        """Return the tuple (new_string, number_of_subs_made) found by replacing the leftmost non-overlapping occurrences of pattern with the replacement repl."""
        return self._subx(repl, string, count)

    def scanner(self, string, pos=0, endpos=_MAXSIZE):
        return SREScanner(self, string, pos, endpos)

    def __repr__(self):
        flags = self._flags
        if isinstance(self._pattern, str) and (
                flags & (_constants.SRE_FLAG_LOCALE | _constants.SRE_FLAG_UNICODE | _constants.SRE_FLAG_ASCII)
                == _constants.SRE_FLAG_UNICODE):
            flags &= ~_constants.SRE_FLAG_UNICODE
        text = 're.compile(' + repr(self._pattern)[:200]
        if flags:
            names = []
            for name, value in _FLAG_NAMES:
                if flags & value:
                    names.append(name)
                    flags &= ~value
            if flags:
                names.append(hex(flags))
            text += ', ' + '|'.join(names)
        return text + ')'

    def __eq__(self, other):
        if not isinstance(other, Pattern):
            return NotImplemented
        return (self is other or (self._flags == other._flags and type(self._pattern) is type(other._pattern)
                                  and self._pattern == other._pattern))

    def __hash__(self):
        return hash((self._pattern, self._flags))

    def __copy__(self):
        return self

    def __deepcopy__(self, memo):
        return self

    def __reduce__(self):
        return _compile, (self._pattern, self._flags)

    @classmethod
    def __class_getitem__(cls, item):
        import types
        return types.GenericAlias(cls, item)


Pattern.__module__ = 're'


def _slice(string, a, b, isbytes):
    if isbytes and not isinstance(string, bytes):
        return bytes(string[a:b])
    return string[a:b]


class Match:
    """The result of re.match() and re.search().
    Match objects always have a boolean value of True."""

    __slots__ = ('_pattern', '_string', '_pos', '_endpos', '_spans', '_lastindex')

    def __init__(self, *args, **kwargs):
        raise TypeError("cannot create 're.Match' instances")


    @property
    def re(self):
        """The regular expression object."""
        return self._pattern

    @property
    def string(self):
        """The string passed to match() or search()."""
        return self._string

    @property
    def pos(self):
        """The index into the string at which the RE engine started looking for a match."""
        return self._pos

    @property
    def endpos(self):
        """The index into the string beyond which the RE engine will not go."""
        return self._endpos

    @property
    def lastindex(self):
        """The integer index of the last matched capturing group."""
        return None if self._lastindex < 0 else self._lastindex

    @property
    def lastgroup(self):
        """The name of the last matched capturing group."""
        if self._lastindex < 0:
            return None
        return self._pattern._names.get(self._lastindex)

    @property
    def regs(self):
        spans = self._spans
        return tuple((spans[2 * i], spans[2 * i + 1]) for i in range(len(spans) // 2))

    def _index(self, group):
        if group.__class__ is int:
            if 0 <= group <= self._pattern._groups:
                return group
        elif isinstance(group, int):
            if 0 <= group <= self._pattern._groups:
                return group
        elif hasattr(group, '__index__') and not isinstance(group, str):
            g = group.__index__()
            if 0 <= g <= self._pattern._groups:
                return g
        else:
            try:
                return self._pattern._groupindex[group]
            except (KeyError, TypeError):
                pass
        raise IndexError("no such group")

    def _get(self, index, default):
        a = self._spans[2 * index]
        if a < 0:
            return default
        string = self._string
        return _slice(string, a, self._spans[2 * index + 1], not isinstance(string, str))

    def group(self, *args):
        """group([group1, ...]) -> str or tuple.
    Return subgroup(s) of the match by indices or names.
    For 0 returns the entire match."""
        if not args:
            return self._get(0, None)
        if len(args) == 1:
            return self._get(self._index(args[0]), None)
        return tuple(self._get(self._index(g), None) for g in args)

    def __getitem__(self, group):
        return self._get(self._index(group), None)

    def groups(self, default=None):
        """Return a tuple containing all the subgroups of the match, from 1.

  default
    Is used for groups that did not participate in the match."""
        return tuple(self._get(i, default) for i in range(1, self._pattern._groups + 1))

    def groupdict(self, default=None):
        """Return a dictionary containing all the named subgroups of the match, keyed by the subgroup name.

  default
    Is used for groups that did not participate in the match."""
        return {name: self._get(index, default) for name, index in self._pattern._groupindex.items()}

    def start(self, group=0):
        """Return index of the start of the substring matched by group."""
        return self._spans[2 * self._index(group)]

    def end(self, group=0):
        """Return index of the end of the substring matched by group."""
        return self._spans[2 * self._index(group) + 1]

    def span(self, group=0):
        """For match object m, return the 2-tuple (m.start(group), m.end(group))."""
        index = self._index(group)
        return (self._spans[2 * index], self._spans[2 * index + 1])

    def expand(self, template):
        """Return the string obtained by doing backslash substitution on the string template, as done by the sub() method."""
        items = _compile_template(self._pattern, template)
        isbytes = not isinstance(self._string, str)
        empty = b'' if isbytes else ''
        pieces = []
        for item in items:
            if isinstance(item, int):
                pieces.append(self._get(item, empty))
            else:
                pieces.append(item)
        return empty.join(pieces)

    def __repr__(self):
        return '<re.Match object; span=(%d, %d), match=%r>' % (self._spans[0], self._spans[1], self.group(0))

    def __bool__(self):
        return True

    def __copy__(self):
        return self

    def __deepcopy__(self, memo):
        return self

    @classmethod
    def __class_getitem__(cls, item):
        import types
        return types.GenericAlias(cls, item)


Match.__module__ = 're'


def _new_match(pattern, string, r, _new=object.__new__, _Match=Match):
    # r: (spans, lastindex, pos, endpos) of the native match
    self = _new(_Match)
    self._pattern = pattern
    self._string = string
    self._spans, self._lastindex, self._pos, self._endpos = r
    return self


class SREScanner:
    """The scanner of Pattern.scanner(): consecutive matches."""

    def __init__(self, pattern, string, pos, endpos):
        self.pattern = pattern
        self._string = string
        n = len(string)
        self._pos = min(max(pos, 0), n)
        self._endpos = min(max(endpos, 0), n)
        self._must_advance = False
        self._done = False

    def _next(self, mode):
        if self._done:
            return None
        m = self.pattern._match(self._string, self._pos, self._endpos, mode, self._must_advance)
        if m is None:
            self._done = True
            return None
        self._must_advance = m.end() == m.start()
        self._pos = m.end()
        return m

    def match(self):
        return self._next(0)

    def search(self):
        return self._next(1)


# --------------------------------------------------------------------
# internals

# Use the fact that dict keeps the insertion order.
# _cache2 uses the simple FIFO policy which has better latency.
# _cache uses the LRU policy which has better hit rate.
_cache = {}  # LRU
_cache2 = {}  # FIFO
_MAXCACHE = 512
_MAXCACHE2 = 256
assert _MAXCACHE2 < _MAXCACHE

def _compile(pattern, flags):
    # internal: compile pattern
    if isinstance(flags, RegexFlag):
        flags = flags.value
    try:
        return _cache2[type(pattern), pattern, flags]
    except KeyError:
        pass

    key = (type(pattern), pattern, flags)
    # Item in _cache should be moved to the end if found.
    p = _cache.pop(key, None)
    if p is None:
        if isinstance(pattern, Pattern):
            if flags:
                raise ValueError(
                    "cannot process flags argument with a compiled pattern")
            return pattern
        if not isinstance(pattern, (str, bytes)):
            raise TypeError("first argument must be string or compiled pattern")
        if flags & T:
            import warnings
            warnings.warn("The re.TEMPLATE/re.T flag is deprecated "
                    "as it is an undocumented flag "
                    "without an obvious purpose. "
                    "Don't use it.",
                    DeprecationWarning)
        p = Pattern._make(pattern, flags)
        if flags & DEBUG:
            return p
        if len(_cache) >= _MAXCACHE:
            # Drop the least recently used item.
            # next(iter(_cache)) is known to have linear amortized time,
            # but it is used here to avoid a dependency from using OrderedDict.
            # For the small _MAXCACHE value it doesn't make much of a difference.
            try:
                del _cache[next(iter(_cache))]
            except (StopIteration, RuntimeError, KeyError):
                pass
    # Append to the end.
    _cache[key] = p

    if len(_cache2) >= _MAXCACHE2:
        # Drop the oldest item.
        try:
            del _cache2[next(iter(_cache2))]
        except (StopIteration, RuntimeError, KeyError):
            pass
    _cache2[key] = p
    return p

@functools.lru_cache(_MAXCACHE)
def _compile_template(pattern, repl):
    # internal: compile replacement pattern
    return _regex.template(pattern._code, repl, (error, pattern._groupindex))

# --------------------------------------------------------------------
# experimental stuff (see python-dev discussions for details)

class Scanner:
    def __init__(self, lexicon, flags=0):
        if isinstance(flags, RegexFlag):
            flags = flags.value
        self.lexicon = lexicon
        # combine phrases into a compound pattern: one group per phrase
        groups = []
        parts = []
        index = 1
        for phrase, action in lexicon:
            groups.append(index)
            parts.append('(' + phrase + ')')
            index += 1 + _compile(phrase, flags).groups
        self._groups = {g: i for i, g in enumerate(groups)}
        self.scanner = _compile('|'.join(parts), flags)
    def scan(self, string):
        result = []
        append = result.append
        match = self.scanner.scanner(string).match
        i = 0
        while True:
            m = match()
            if not m:
                break
            j = m.end()
            if i == j:
                break
            action = self.lexicon[self._groups[m.lastindex]][1]
            if callable(action):
                self.match = m
                action = action(self, m.group())
            if action is not None:
                append(action)
            i = j
        return result, string[i:]
)PYRE";

char const* const frozen_re_constants = R"PYRE("""Internal support module for sre"""

from _regex import MAXREPEAT, MAXGROUPS

class error(Exception):
    """Exception raised for invalid regular expressions.

    Attributes:

        msg: The unformatted error message
        pattern: The regular expression pattern
        pos: The index in the pattern where compilation failed (may be None)
        lineno: The line corresponding to pos (may be None)
        colno: The column corresponding to pos (may be None)
    """

    __module__ = 're'

    def __init__(self, msg, pattern=None, pos=None):
        self.msg = msg
        self.pattern = pattern
        self.pos = pos
        if pattern is not None and pos is not None:
            msg = '%s at position %d' % (msg, pos)
            if isinstance(pattern, str):
                newline = '\n'
            else:
                newline = b'\n'
            self.lineno = pattern.count(newline, 0, pos) + 1
            self.colno = pos - pattern.rfind(newline, 0, pos)
            if newline in pattern:
                msg = '%s (line %d, column %d)' % (msg, self.lineno, self.colno)
        else:
            self.lineno = self.colno = None
        super().__init__(msg)


SRE_FLAG_TEMPLATE = 1 # template mode (unknown purpose, deprecated)
SRE_FLAG_IGNORECASE = 2 # case insensitive
SRE_FLAG_LOCALE = 4 # honour system locale
SRE_FLAG_MULTILINE = 8 # treat target as multiline string
SRE_FLAG_DOTALL = 16 # treat target as a single string
SRE_FLAG_UNICODE = 32 # use unicode "locale"
SRE_FLAG_VERBOSE = 64 # ignore whitespace and comments
SRE_FLAG_DEBUG = 128 # debugging
SRE_FLAG_ASCII = 256 # use ascii "locale"
)PYRE";
// clang-format on

}  // namespace rvm
}  // namespace lython
