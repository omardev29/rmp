"""C and C++ read as text, for the gates that must see every #if branch.

clang-tidy parses the one branch of every #if that the machine running it
compiles: the web, iOS, Android and Windows code is invisible to a lint run on
Linux. tools/naming_check.sh and tools/style_check.sh restate their rules over
the text instead, and both need the same first step: the comments, strings and
character literals turned into spaces, so that a comment may say what is
forbidden and a string may hold it.
"""

from __future__ import annotations

import pathlib
import re
from itertools import chain

# What there is of a line before the < of a header's name.
BEFORE_A_HEADER = re.compile(r"\s*#\s*(?:include|include_next|import|embed)\s*"
                             r"|\s*(?:export\s+)?import\s*"
                             r"|\s*#.*\b__has_(?:include|include_next|embed)\s*\(\s*", re.DOTALL)


A_NAME = re.compile(r"<[^>\n]*>")
# Not after a backslash, which joins the next one to it, with spaces behind it or not.
A_LINE_ENDS = re.compile(r"(?<![\\ \t])[ \t]*\n")


def header_end(text: str, at: int, comments: list[tuple[int, int]]) -> int:
    """Where the header's name that begins with the < at `at` ends, and 0 when it is no
    header's: a comparison, a template, a shift. `comments` are the ones before it."""
    name = A_NAME.match(text, at)
    if not name:
        return 0
    # What is on its line before it: a comment is a space there, however long.
    before, stop = "", at
    for start, end in chain(reversed(comments), [(0, 0)]):
        gap = text[end:stop]
        lines = A_LINE_ENDS.split(gap)
        before = lines[-1] + before
        if len(lines) > 1:
            break
        before, stop = " " + before, start
    return name.end() if BEFORE_A_HEADER.fullmatch(re.sub(r"\\[ \t]*\n", " ", before)) else 0


def pieces(text: str):
    """(kind, start, end) of every "comment", every "literal" -- a string or a
    character -- and every "header" -- the name in `#include <name>` -- of the
    text, in order.

    A scanner and not a regex, because the cases interleave: a `//` inside a
    string is not a comment, a quote inside a comment is not a string, a raw
    string R"x( ... )x" may hold both, `1'000` is a digit separator rather
    than the start of a character literal, and in <a//b.h> there is neither."""
    n = len(text)
    i = 0
    comments: list[tuple[int, int]] = []
    while i < n:
        c = text[i]
        if c == "<" and (end := header_end(text, i, comments)):
            yield "header", i, end
            i = end
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            yield "comment", i, j
            comments.append((i, j))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            yield "comment", i, j
            comments.append((i, j))
            i = j
        elif c == '"':
            # A raw string: R"delim( ... )delim", with an optional prefix.
            if i > 0 and text[i - 1] == "R" and (i < 2 or not (text[i - 2].isalnum() or text[i - 2] == "_")
                                                 or text[i - 2:i] in ("8R", "LR", "uR", "UR")):
                paren = text.find("(", i)
                delim = text[i + 1:paren]
                end = text.find(")" + delim + '"', paren)
                j = n if end < 0 else end + len(delim) + 2
                yield "literal", i, j
                i = j
                continue
            j = i + 1
            while j < n and text[j] != '"' and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            yield "literal", i, min(j + 1, n)
            i = j + 1
        elif c == "'":
            # A digit separator when the token before it is a number, which may have
            # others in it already: the second of 0xF'F'F is no character's quote.
            k = i - 1
            while k >= 0 and (text[k].isalnum() or text[k] in "_.'"):
                k -= 1
            token = text[k + 1:i]
            if token[:1].isdigit():
                i += 1
                continue
            j = i + 1
            while j < n and text[j] != "'" and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            yield "literal", i, min(j + 1, n)
            i = j + 1
        else:
            i += 1


def blank(text: str, comments: bool = True, strings: bool = True) -> str:
    """The text with comments (when `comments`) and string and character
    literals (when `strings`) turned into spaces, newlines kept, so every
    offset and line number still holds. What is not blanked is still scanned
    (pieces()), so a kept comment still hides the quotes inside it. A header's
    name stays: some of the gates ask which are included."""
    out = list(text)
    for kind, start, end in pieces(text):
        if comments if kind == "comment" else strings and kind == "literal":
            for k in range(start, end):
                if out[k] != "\n":
                    out[k] = " "
    return "".join(out)


class Lines:
    """Offset -> 1-based line number, for a text whose newlines blank() kept."""

    def __init__(self, text: str):
        self.starts = [0]
        for k, ch in enumerate(text):
            if ch == "\n":
                self.starts.append(k + 1)

    def of(self, offset: int) -> int:
        lo, hi = 0, len(self.starts)
        while lo + 1 < hi:
            mid = (lo + hi) // 2
            if self.starts[mid] <= offset:
                lo = mid
            else:
                hi = mid
        return lo + 1


SOURCE_SUFFIXES = {".h", ".hpp", ".c", ".cpp"}


def tree(roots=("include", "src", "tests", "examples", "tools/prove_lib")) -> list[pathlib.Path]:
    """Our C and C++ under `roots`, minus generated headers and tests/fixtures/
    (third-party-shaped files kept for the licence tests)."""
    files = []
    for root in roots:
        for path in sorted(pathlib.Path(root).rglob("*")):
            if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
                continue
            posix = path.as_posix()
            if "/generated/" in posix or posix.startswith("tests/fixtures/"):
                continue
            files.append(path)
    return files
