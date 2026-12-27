#!/usr/bin/env python3
"""Code, and the .toml, without their comments: `rmp strip`.

    python3 tools/strip.py PATH...          show it: a file here, a folder as a copy in
                                            build/strip/
    python3 tools/strip.py PATH... save     take the comments out of the files (a game's)
    python3 tools/strip.py PATH... back     put them back
    python3 tools/strip.py diff [PR]        what a branch, or a pull request, changes

A PATH is a file, a folder, `toml` (rmp.toml) or `all` (src/rmp, include/rmp and
rmp.toml).

The comments are what makes this code safe to change for whoever has not read all of
it, and what somebody who knows it reads around. So showing never writes in a file, and
`save` loses nothing: the file as it was, comments and all, goes to
thirdparty/rmp/comments/<path>.txt, and the first line of what is left says so. That
copy is the mark too: `back` puts the comments back from it, and `rmp update` knows by
it which files to compare without them.

In the framework itself `save` and `back` are refused, by this file and not only by
`rmp`: its comments are what every game and every agent starts from.

What stays, because it is not there to explain:
  - a comment that says CRITICAL or WARNING, shown or saved;
  - in a file that is saved, what a tool reads (NOLINT, clang-format off, a fall
    through...), a licence, and what a proof is about;
  - a comment in the middle of a line, or in a macro of several lines;
  - in rmp.toml, the ones the game wrote: only the framework's go, which are the ones
    of thirdparty/rmp/rmp.toml.txt.

The code is compared before anything is written, and a file whose code would not be the
same is left alone, and said.
"""

from __future__ import annotations

import difflib
import hashlib
import os
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import tomllib
from collections import Counter
from pathlib import Path
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cpp_text import blank, pieces  # noqa: E402  (the scanner the gates share)

REPO = Path(__file__).resolve().parent.parent
TOML = "rmp.toml"
# The file only the framework has: tools/rmp.py asks the same one (FRAMEWORK_MARKER).
FRAMEWORK_MARKER = "tests/configure_test.py"

# Where a saved file is kept whole, beside the framework's licence and commit: the one
# folder of a game that is about where it came from.
STORE = "thirdparty/rmp/comments/"
# The .toml as the framework ships it, every key explained: whose comments are whose.
TEMPLATE = "thirdparty/rmp/rmp.toml.txt"
# The copies `rmp strip FOLDER` makes to be read.
COPIES = "build/strip"

EVERYTHING = ("src/rmp", "include/rmp", TOML)
CODE = (".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp")
# What `save` may write in: a game's code, the framework's part of it included. What is
# vendored is pinned as it is, and what is generated is written again by the next build.
WRITABLE = ("src/", "include/", "tests/")
# The game's own among them, which `rmp fmt` formats (FMT_ROOTS and FMT_SKIP there).
NOT_FORMATTED = ("src/rmp/", "include/rmp/", "tests/smoke_test.h")

MARK = f"rmp strip: its comments are in {STORE}"

LOUD = re.compile(r"\b(CRITICAL|WARNING)\b")
# A comment a tool reads: taken away, the next check, format or build is another one.
READ = re.compile(
    r"NOLINT|cppcheck-suppress|clang-format (on|off)|IWYU pragma|RMP_COVERAGE_O(N|FF)"
    r"|LCOV_EXCL|GCOVR?_EXCL|(?i:\bfall(s|ing)?[ \t-]*thr(ough|u)\b)")
# And one that is not the author's to take away, or that tools/prove.py holds to the code.
WHOLE = re.compile(r"(?i:\bcopyright\b|SPDX-License-Identifier|\blicen[cs]ed? under\b"
                   r"|all rights reserved)|^// (PROVES|BREAKS|WITH) ", re.MULTILINE)


class Refused(Exception):
    """What it will not do, and why. Exit code 1."""


class Usage(Exception):
    """A command line it cannot run. Exit code 2."""


# ---------------------------------------------------------------------------
# A text and its comments
# ---------------------------------------------------------------------------

def kind_of(path: str) -> str | None:
    """What a file is read as: "code", "toml", or nothing this knows."""
    suffix = Path(path).suffix.lower()
    return "code" if suffix in CODE else "toml" if suffix == ".toml" else None


def toml_comments(text: str):
    """(start, end) of every comment of a .toml: from a # that is in no string."""
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == "#":
            end = text.find("\n", i)
            end = n if end < 0 else end
            yield i, end
            i = end
        elif c in "\"'":
            quote = c * 3 if text.startswith(c * 3, i) else c
            i += len(quote)
            while i < n and not text.startswith(quote, i):
                if len(quote) == 1 and text[i] == "\n":
                    break  # not a string that ends: the next line is read as one
                i += 2 if c == '"' and text[i] == "\\" else 1
            i += len(quote)
            # """two quotes at the end, and the three that close it""""" are one string.
            while len(quote) == 3 and i < n and text[i] == c:
                i += 1
        else:
            i += 1


def times_in(text: str) -> Counter[str]:
    """The comments of a .toml, each as it is written there, and how many times it is."""
    return Counter(text[a:b].rstrip() for a, b in toml_comments(text))


def said_in(text: str) -> frozenset[str]:
    return frozenset(times_in(text))


def comments_of(text: str, kind: str) -> list[tuple[int, int]]:
    if kind == "toml":
        return list(toml_comments(text))
    return [(start, end) for what, start, end in pieces(text) if what == "comment"]


class Line(NamedTuple):
    number: int  # its place in the file it is from, 0 the first
    text: str  # what is left of it
    went: bool  # a comment was here: over it, or at its end
    added: bool = False  # an empty line that is not in the file, where a comment was


class Left(NamedTuple):
    """A text without its comments."""
    lines: list[Line]
    gone: int  # how many lines of comment are not in it
    ends: bool  # the text ended in a newline

    def text(self) -> str:
        return "\n".join(line.text for line in self.lines) + ("\n" if self.ends and self.lines else "")


class Read:
    """A text cut in lines, with what of each is not a comment."""

    def __init__(self, text: str, kind: str):
        self.spans = comments_of(text, kind)
        self.lines = text.split("\n")
        self.ends = self.lines[-1] == ""
        if self.ends:
            self.lines.pop()
        code = list(text)
        for start, end in self.spans:
            for k in range(start, end):
                if code[k] != "\n":
                    code[k] = " "
        self.bare = "".join(code).split("\n")
        # Which line each comment starts and ends on, and in which column.
        self.at: list[tuple[int, int, int, int]] = []
        line, first = 0, 0
        for start, end in self.spans:
            while (after := text.find("\n", first)) >= 0 and after < start:
                line, first = line + 1, after + 1
            last, its = line, first
            while (after := text.find("\n", its)) >= 0 and after < end:
                last, its = last + 1, after + 1
            self.at.append((line, start - first, last, end - its))

    def only_comment(self, number: int) -> bool:
        return bool(self.lines[number].strip()) and not self.bare[number].strip()


def goes_on(line: str) -> bool:
    """Whether the line below is part of this one: gcc and clang read the backslash with
    spaces after it too."""
    return line.rstrip().endswith("\\")


def leaving(text: str, read: Read, kind: str, save: bool,
            framework: frozenset[str] | None) -> set[int]:
    """Which comments go: indexes in read.spans."""
    joined = [kind == "code" and goes_on(line) for line in read.lines]
    spliced = [here or before for here, before in zip(joined, [False, *joined])]
    groups: list[list[int]] = []
    until, after = -2, None  # the last line of the last group; its column, when it is beside code
    for i, (line, column, last, end) in enumerate(read.at):
        beside = bool(read.bare[line][:column].strip())
        if read.bare[last][end:].strip() or any(spliced[line:last + 1]) \
                or beside and kind == "code" and goes_on(read.bare[line]):
            # Code goes on after it, or a macro does -- or would: a backslash with a comment
            # behind it joins nothing, and alone at the end of its line it joins the next.
            continue
        if line <= until or (not beside and line == until + 1 and after in (None, column)):
            groups[-1].append(i)
        else:
            groups.append([i])
            after = column if beside else None
        until = last

    goes = set()
    for group in groups:
        said = [text[slice(*read.spans[i])] for i in group]
        whole = "\n".join(said)
        if LOUD.search(whole) or save and WHOLE.search(whole):
            continue
        stay = [save and bool(READ.search(one)) for one in said]
        if framework is not None:
            stay = [s or one.rstrip() not in framework for s, one in zip(stay, said)]
            # The empty lines of a paragraph stay when what is around them does, whoever has
            # a `#` alone in its own.
            words = [k for k, one in enumerate(said) if one.rstrip() != "#"]
            for k in set(range(len(said))) - set(words):
                before = [stay[w] for w in words if w < k]
                after = [stay[w] for w in words if w > k]
                stay[k] = bool(before and after) and before[-1] and after[0]
        # Two on one line stay or go together: half a line is nobody's.
        held = {n for i, s in zip(group, stay) if s for n in (read.at[i][0], read.at[i][2])}
        goes |= {i for i, s in zip(group, stay)
                 if not s and read.at[i][0] not in held and read.at[i][2] not in held}
    return goes


CLASS = re.compile(r"(?:template\s*<.*>\s*)?(?:(?:typedef|static|inline|constexpr|const)\s+)*"
                   r"(?:struct|class|union)\b[^()]*$", re.S)
NAMESPACE = re.compile(r"(?:inline\s+)?(?:namespace\b|extern\s*\"\")")
WHOLE_THING = re.compile(r"(?:struct|class|union|enum|template|friend)\b")


def scopes(text: str, read: Read) -> list[str]:
    """What each line begins in: "file" (a namespace too), "class" or "body", which is
    whatever else has a brace. Macros open and close nothing."""
    bare = [""] * len(read.bare)
    macro = False
    code = list("\n".join(read.bare))
    for what, a, b in pieces(text):
        if what == "literal":
            for k in range(a + 1, b - 1):
                if code[k] != "\n":
                    code[k] = " "
    for n, line in enumerate("".join(code).split("\n")):
        macro = macro or line.lstrip().startswith("#")
        if not macro:
            bare[n] = re.sub(r'"\s*"', '""', line)
        macro = macro and goes_on(read.lines[n] if n < len(read.lines) else "")
    out, inside, head = [], [], ""
    for line in bare:
        out.append("body" if "body" in inside else inside[-1] if inside else "file")
        for part in re.split(r"([{};])", line):
            if part == "{":
                said = head.strip()
                inside.append("file" if NAMESPACE.match(said) else
                              "class" if CLASS.match(said) else "body")
            elif part == "}" and inside:
                inside.pop()
            head = "" if part in ("{", "}", ";") else head + part
        head += "\n"
    return out


def kept_apart(before: str, after: str, scope: str) -> bool:
    """Whether two lines are two declarations that want an empty line between them: any two
    of a file, and of a class the ones that are more than a field."""
    before, after = before.strip(), after.strip()
    if not before.endswith((";", "}")) or after.startswith("#") or scope == "body":
        return False
    return (scope == "file" or before.endswith("}") or "(" in before + after
            or bool(WHOLE_THING.match(after)))


def without(text: str, kind: str, save: bool = False,
            framework: frozenset[str] | None = None) -> Left:
    """The text less its comments. `save` keeps what a tool, a lawyer or a proof reads;
    `framework`, when it is given, is the comments that may go, and any other stays."""
    read = Read(text, kind)
    goes = leaving(text, read, kind, save, framework)
    dropped, cut = set(), {}
    for i in goes:
        line, column, last, _end = read.at[i]
        first = line
        if read.bare[line].strip():
            cut[line] = read.lines[line][:len(read.bare[line].rstrip())]
            first += 1
        dropped.update(range(first, last + 1))

    where = scopes(text, read) if kind == "code" and dropped else []
    out: list[Line] = []
    blanks: list[int] = []
    went = False  # a comment went since the last line that is left
    for number, line in enumerate(read.lines):
        if number in dropped:
            went = True
            continue
        if not line.strip():
            blanks.append(number)
            continue
        if went:
            # One empty line where there was a comment with some around it, and none
            # where the block it was in begins or ends.
            opens = not out or kind == "code" and out[-1].text.rstrip().endswith("{")
            closes = kind == "code" and line.lstrip().startswith("}")
            blanks = [] if opens or closes else blanks[:1]
            if where and out and not blanks and not closes and out[-1].number not in cut \
                    and kept_apart(read.bare[out[-1].number], read.bare[number], where[number]):
                # And one where the comment was all there was between two declarations. It
                # has the number of the line above, where the comment ended.
                out.append(Line(number - 1, "", False, True))
        out += [Line(n, read.lines[n], False) for n in blanks]
        out.append(Line(number, cut.get(number, line), went or number in cut))
        blanks, went = [], False
    if not went:
        out += [Line(n, read.lines[n], False) for n in blanks]
    return Left(out, len([n for n in dropped if read.lines[n].strip()]) + len(cut), read.ends)


def code_of(text: str, kind: str) -> list:
    """What is not a comment, as whatever reads the file does: its lines with something
    on them, and every literal whole. Two texts with the same are the same program."""
    read = Read(text, kind)
    lines = [(bare.rstrip(), goes_on(line)) for bare, line in zip(read.bare, read.lines)
             if bare.strip()]
    if kind == "toml":
        try:
            return [lines, tomllib.loads(text)]
        except tomllib.TOMLDecodeError as error:
            raise Refused(f"it is not a .toml that can be read: {error}") from None
    return [lines, [text[a:b].rstrip("\n") for what, a, b in pieces(text) if what == "literal"]]


def words_of(text: str) -> list[str]:
    """The same, for what a formatter has been through: where a line ends is not in it."""
    return " ".join(Read(text, "code").bare).split()


# ---------------------------------------------------------------------------
# A saved file, and its comments put back
# ---------------------------------------------------------------------------

BOM = "\ufeff"


def mark(kind: str) -> str:
    return ("# " if kind == "toml" else "// ") + MARK


def is_marked(text: str, kind: str) -> bool:
    return text.removeprefix(BOM).split("\n", 1)[0].rstrip() == mark(kind)


def marked(text: str, kind: str) -> str:
    start = BOM if text.startswith(BOM) else ""
    return f"{start}{mark(kind)}\n{text.removeprefix(BOM)}"


def unmarked(text: str) -> str:
    start = BOM if text.startswith(BOM) else ""
    return start + text.removeprefix(BOM).partition("\n")[2]


def digest(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8", "surrogateescape")).hexdigest()


def kept(path: str, whole: str, saved: str) -> str:
    """The copy of a file that was saved: three lines about it, and the file as it was."""
    return (f"{path} with its comments, which rmp strip took out of it.\n"
            f"`rmp strip {shlex.quote(path)} back` puts them back, and rmp update keeps them "
            "up to date: not for editing.\n"
            f"sha256 of the file without them: {digest(saved)}\n{whole}")


class Kept(NamedTuple):
    head: str  # the three lines
    digest: str  # of the file as `save` left it
    whole: str  # the file as it was


def read_kept(text: str) -> Kept | None:
    found = re.match(r"[^\n]*\n[^\n]*\nsha256 of the file without them: ([0-9a-f]{64})\n", text)
    return Kept(found[0], found[1], text[found.end():]) if found else None


def put_back(now: str, whole: str, kind: str) -> tuple[str, list[int]]:
    """The comments of `whole` put back in `now`, which is that text without them, changed
    or not since; and the lines where the code beside one is not the code it was
    written for. Every comment comes back, the ones of code that is gone too: what to do
    with those is the reader's to say."""
    read = Read(whole, kind)
    # In a .toml some stayed. The ones that are there fewer times are the ones that went,
    # whatever the framework says in its own by now.
    went = frozenset(times_in(whole) - times_in(now)) if kind == "toml" else None
    was = without(whole, kind, save=True, framework=went).lines
    lines = now.split("\n")
    ends = lines[-1] == ""
    if ends:
        lines.pop()
    if not now:
        ends = read.ends  # nothing but comments was in it
    here = Read(now, kind)
    out: list[str] = []
    changed: list[int] = []
    until = {line: last for line, _column, last, _end in read.at}
    told: set[int] = set()  # lines already said, before their turn

    def beside(line: Line) -> list[str]:
        """What was at the end of a line, and in the ones below when it goes on there."""
        end = read.lines[line.number][len(line.text):]
        rest = range(line.number + 1, until[line.number] + 1) if end else ()
        told.update(rest)
        return [end, *(read.lines[n] for n in rest)]

    def over(i: int) -> list[int]:
        """What went between the line `i` of what was left and the one before it."""
        return [n for n in range(was[i - 1].number + 1 if i else 0,
                                 was[i].number if i < len(was) else len(read.lines))
                if n not in told]

    matcher = difflib.SequenceMatcher(None, [line.text for line in was], lines, autojunk=False)
    for what, i1, i2, j1, j2 in matcher.get_opcodes():
        if what == "equal":
            for i, j in zip(range(i1, i2), range(j1, j2)):
                out += [read.lines[n] for n in over(i)]
                if was[i].added:
                    out.append(read.lines[was[i].number])
                    continue
                end, *rest = beside(was[i])
                out += [lines[j] + end, *rest]
            continue
        # The code is another now: the comments over it go over what there is instead.
        said: list[str] = []
        moved = False
        # A line of code with nothing said of it can have what was beside another.
        free = {j: lines[j].strip() for j in range(j1, j2) if lines[j].strip() and here.bare[j] == lines[j]}
        for i in range(i1, i2):
            said += [read.lines[n] for n in (*over(i), was[i].number) if read.only_comment(n)]
            if was[i].added:
                continue  # that one is a comment whole, and has no code for anything to be beside
            code, (end, *rest) = was[i].text, beside(was[i])
            if not end:
                continue
            moved = True
            # The one in its place, or the one most like it; over them all with neither, or
            # when it goes on in the lines below.
            j = j1 + i - i1 if i2 - i1 == j2 - j1 else None
            if j not in free:
                like = difflib.get_close_matches(code.strip(), free.values(), n=1)
                j = next((k for k, one in free.items() if [one] == like), None)
            if j is None or rest:
                said += [code[:len(code) - len(code.lstrip())] + end.strip(), *rest]
            else:
                del free[j]
                lines[j] += end
        if said or moved:
            changed.append(len(out) + 1)
        out += [*said, *lines[j1:j2]]
    out += [read.lines[n] for n in over(len(was))]
    return "\n".join(out) + ("\n" if ends and out else ""), changed


# ---------------------------------------------------------------------------
# The files of the project
# ---------------------------------------------------------------------------

class File(NamedTuple):
    """A file's text, its lines ending in \\n whatever they end in there."""
    text: str
    crlf: bool


def read_file(path: Path) -> File:
    try:
        text = path.read_bytes().decode("utf-8")
    except UnicodeDecodeError:
        raise Refused("it is not UTF-8") from None
    except OSError as error:
        raise Refused(f"it cannot be read: {error.strerror}") from None
    pairs = text.count("\r\n")
    if pairs and pairs != text.count("\n"):
        raise Refused("some of its lines end in CRLF and some do not, and it would not come "
                      "back as it was")
    return File(text.replace("\r\n", "\n"), pairs > 0)


def write_file(path: Path, text: str, crlf: bool) -> None:
    """Whole or not at all: a file half written has lost the other half."""
    data = (text.replace("\n", "\r\n") if crlf else text).encode("utf-8")
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        handle, name = tempfile.mkstemp(prefix=path.name, dir=path.parent)
        try:
            with os.fdopen(handle, "wb") as f:
                f.write(data)
            if path.exists():
                shutil.copymode(path, name)
            else:
                # Whoever may read the folder may read what is new in it.
                os.chmod(name, path.parent.stat().st_mode & 0o666)
            os.replace(name, path)
        except BaseException:
            Path(name).unlink(missing_ok=True)
            raise
    except OSError as error:
        raise Refused(f"{path.name} cannot be written: {error.strerror}") from None


def is_framework(root: Path) -> bool:
    return (root / FRAMEWORK_MARKER).is_file()


def store_of(root: Path, rel: str) -> Path:
    return root / STORE / f"{rel}.txt"


def writable(rel: str) -> bool:
    return rel == TOML or (kind_of(rel) == "code" and rel.startswith(WRITABLE)
                           and "generated" not in rel.split("/"))


def under(folder: Path, root: Path) -> list[str]:
    """The code of a folder, and the project's .toml when the folder is the project. Not
    what a build made, what git keeps, or what is vendored -- unless that is the folder."""
    found = []
    for path in sorted(folder.rglob("*")):
        inside = path.relative_to(folder).parts
        if path.is_symlink() or not path.is_file() or kind_of(path.name) is None:
            continue
        if any(part.startswith(".") or part in ("generated", "build", "thirdparty", "node_modules")
               for part in inside[:-1]):
            continue
        rel = path.relative_to(root).as_posix()
        if kind_of(rel) == "code" or rel == TOML:
            found.append(rel)
    return found


def files_of(words: list[str], root: Path, here: Path, write: bool) -> tuple[list[str], bool]:
    """The files the words name, from the top of the project, and whether they are more
    than one file by its name. A path is read from where it is typed, and from the top
    of the project when it is not there."""
    found: list[str] = []
    one = len(words) == 1
    for word in words:
        for name in EVERYTHING if word == "all" else (TOML if word == "toml" else word,):
            named = word not in ("all", "toml")
            # os.path's: a word no file could have as its name is one there is no file of.
            path = next((p for p in ((here / name, root / name) if named else (root / name,))
                         if os.path.exists(p)), None)
            if path is None:
                raise Refused(f"there is no {name} here")
            path = path.resolve()
            if path != root and root not in path.parents:
                raise Refused(f"{word} is outside the project ({root})")
            if path.is_dir():
                one = False
                inside = under(path, root)
                mine = [rel for rel in inside if writable(rel)] if write else inside
                if not mine:
                    raise Refused(f"there is no C or C++ in {name}" if not inside else
                                  f"{name} is not the game's to change: it is vendored, or "
                                  "generated from the .toml")
                found += mine
                continue
            rel = path.relative_to(root).as_posix()
            if kind_of(rel) is None:
                raise Refused(f"{rel} is not C, C++ or a .toml, which is all rmp strip reads")
            if write and not writable(rel):
                raise Refused(f"{rel} is not the game's to change: rmp strip writes in src/, "
                              f"include/, tests/ and {TOML}, and not in what is vendored or "
                              "generated")
            found.append(rel)
    return list(dict.fromkeys(found)), one


def framework_comments(root: Path) -> frozenset[str] | None:
    """What the framework says in the .toml it ships, comment by comment."""
    path = root / (TOML if is_framework(root) else TEMPLATE)
    if not path.is_file():
        return None
    return said_in(read_file(path).text)


def formatted(root: Path, rel: str, text: str) -> str | None:
    """The text as `rmp fmt` leaves it, or None: not a file it formats, or no
    clang-format to ask."""
    if kind_of(rel) != "code" or rel.startswith(NOT_FORMATTED) \
            or shutil.which("clang-format") is None:
        return None
    got = subprocess.run(["clang-format", f"--assume-filename={root / rel}"], input=text,
                         cwd=root, capture_output=True, encoding="utf-8")
    return got.stdout if got.returncode == 0 else None


def shaped(root: Path, rel: str, before: str, after: str) -> str:
    """`after`, formatted when `before` was: with its comments gone clang-format joins
    lines they kept apart, and the next `rmp fmt` would be a change nobody made. Not when
    that would be other code: the comment between two includes is what kept their order."""
    if formatted(root, rel, before) != before:
        return after
    clean = formatted(root, rel, after)
    return clean if clean is not None and words_of(clean) == words_of(after) else after


# ---------------------------------------------------------------------------
# save and back
# ---------------------------------------------------------------------------

def kept_file(root: Path, rel: str) -> Kept | None:
    path = store_of(root, rel)
    if not path.is_file():
        return None
    found = read_kept(read_file(path).text)
    if found is None:
        raise Refused(f"{STORE}{rel}.txt is not as rmp strip wrote it")
    if re.search(r"(?m)^(<{7}|>{7}) ", found.whole):
        raise Refused(f"{STORE}{rel}.txt has a conflict in it that nobody has settled")
    return found


def same_lines(before: str, numbers: list[int], after: str) -> list[int]:
    """Where those lines of a text are once a formatter has been through it."""
    old = [line.strip() for line in before.split("\n")]
    new = [line.strip() for line in after.split("\n")]
    moved = {}
    for i, j, size in difflib.SequenceMatcher(None, old, new, autojunk=False).get_matching_blocks():
        moved.update((i + k + 1, j + k + 1) for k in range(size))
    return [moved.get(number, number) for number in numbers]


def whole_of(root: Path, rel: str, text: str) -> tuple[str, list[int]]:
    """A file with its comments, wherever they are; and the lines to look at, when it
    changed while it had none."""
    kind = kind_of(rel)
    copy = kept_file(root, rel)
    if not is_marked(text, kind):
        if copy is not None and copy.whole != text:
            raise Refused(f"it does not say on its first line that its comments are in {STORE}, "
                          "and there is a copy of it there that is not the same. If that line "
                          f"was taken away, put it back:\n             {mark(kind)}\n"
                          "           If the file has its comments, the copy is an old one: "
                          f"delete {STORE}{rel}.txt")
        return text, []
    if copy is None:
        raise Refused(f"its first line says that its comments are in {STORE}, and {rel}.txt is "
                      f"not there. git may have it: git checkout -- {shlex.quote(STORE + rel)}.txt")
    if digest(text) == copy.digest:
        return copy.whole, []
    whole, near = put_back(unmarked(text), copy.whole, kind)
    if code_of(whole, kind) != code_of(text, kind):
        raise Refused("putting its comments back would change its code")
    clean = shaped(root, rel, text, whole)
    return clean, near if clean == whole else same_lines(whole, near, clean)


# What gives the number of the line it is on; and where it is the default of a parameter, which
# gives the one of whoever calls.
ITS_LINE = r"\b__LINE__\b|\b__builtin_LINE\b|\bsource_location\s*::\s*current\b"
THE_CALLERS = re.compile(r"=\s*(?:std\s*::\s*)?source_location\s*::\s*current\s*\(\s*\)(?=\s*[,)])")
DEFINE = re.compile(r"\s*#\s*define\s+(\w+)(.*)", re.DOTALL)


def reads_its_line(text: str) -> int:
    """The first line of some code that reads its own number, and 0 when none does. A macro
    reads the one of the line it is used on, so its definition is not one: it is, in this
    file, every use of it. The macros of another file -- assert, a log -- are not looked for:
    they say the line the file has now, which is what they are for."""
    names = ITS_LINE
    lines = THE_CALLERS.sub(lambda m: "\n" * m[0].count("\n"), blank(text)).split("\n")
    whole: list[tuple[int, str]] = []  # with the ones a backslash joins in one
    for number, line in enumerate(lines, 1):
        if whole and goes_on(whole[-1][1]):
            whole[-1] = (whole[-1][0], whole[-1][1] + "\n" + line)
        else:
            whole.append((number, line))
    macros = [m for _, line in whole if (m := DEFINE.fullmatch(line))]
    found = [""]
    while found:
        found = [m[1] for m in macros if re.search(names, m[2]) and not re.search(names, m[1])]
        names = "|".join([names, *(rf"\b{name}\b" for name in found)])
    return next((number for number, line in whole
                 if not DEFINE.fullmatch(line) and re.search(names, line)), 0)


def without_them(root: Path, rel: str, whole: str,
                 framework: frozenset[str] | None) -> tuple[str, int]:
    """What `save` leaves of a file, and how many lines of comment it takes: the file as it
    is, and 0, when there is none to take."""
    kind = kind_of(rel)
    left = without(whole, kind, save=True, framework=framework)
    if not left.gone:
        return whole, 0
    bare = left.text()
    if code_of(bare, kind) != code_of(whole, kind):
        raise Refused("without its comments it would be other code")
    if kind == "code" and (line := reads_its_line(whole)):
        raise Refused(f"its line {line} reads its own number (__LINE__ or the like), and without "
                      "the comments it would be another")
    return shaped(root, rel, whole, marked(bare, kind)), left.gone


def many(count: int, what: str) -> str:
    return f"{count} {what}{'' if count == 1 else 's'}"


def left_alone(problems: list[tuple[str, str]]) -> int:
    for rel, why in problems:
        print(f"  left     {rel}: {why}")
    if not problems:
        return 0
    print(f"FAIL: {many(len(problems), 'file')} left as {'it was' if len(problems) == 1 else 'they were'}, above")
    return 1


def save(root: Path, files: list[str]) -> int:
    framework = framework_comments(root) if TOML in files else None
    if TOML in files and framework is None:
        raise Refused(f"{TEMPLATE} is not here, and it is what says which comments of {TOML} "
                      "are the framework's and which are yours. rmp update brings it")
    problems, work, already = [], [], 0
    for rel in files:
        try:
            file = read_file(root / rel)
            whole, _near = whole_of(root, rel, file.text)
            # What went once goes again: an update may have brought a framework that says it
            # otherwise, and then it is not one of its comments any more.
            goes = framework | (said_in(whole) - said_in(file.text)) if rel == TOML else None
            new, gone = without_them(root, rel, whole, goes)
        except Refused as error:
            problems.append((rel, str(error)))
            continue
        if new == file.text:
            already += 1
        else:
            work.append((rel, file, whole, new, gone))
    saved = {}
    for rel, file, whole, new, gone in work:
        try:
            # The copy first: stopped between the two, nothing is lost.
            write_file(store_of(root, rel), kept(rel, whole, new), file.crlf)
            write_file(root / rel, new, file.crlf)
            saved[rel] = gone
        except Refused as error:
            problems.append((rel, str(error)))
    if saved:
        print(f"  saved    {many(len(saved), 'file')} without comments: "
              f"{many(sum(saved.values()), 'line')} of them, in {STORE}")
    if already:
        print(f"  as is    {many(already, 'file')} with none to take away")
    if any(rel.startswith("include/rmp/") for rel in saved):
        print("  note     include/rmp/ is what your editor shows over a call, and what an agent "
              "reads to know how to make one.\n           rmp strip include/rmp back puts it back")
    if any(kind_of(rel) == "code" and not rel.startswith(NOT_FORMATTED) for rel in saved) \
            and shutil.which("clang-format") is None:
        print("  note     there is no clang-format here to leave your files as rmp fmt does")
    return left_alone(problems)


def back(root: Path, files: list[str]) -> int:
    problems, look, count, already = [], [], 0, 0
    for rel in files:
        try:
            file = read_file(root / rel)
            whole, near = whole_of(root, rel, file.text)
            copy = store_of(root, rel)
            if not copy.is_file():
                already += 1
                continue
            if whole != file.text:
                write_file(root / rel, whole, file.crlf)
        except Refused as error:
            problems.append((rel, str(error)))
            continue
        copy.unlink()
        for folder in copy.parents:
            if folder == root / STORE.split("/")[0] or any(folder.iterdir()):
                break
            folder.rmdir()
        count += 1
        if near:
            look.append(f"  look     {rel}, {'line' if len(near) == 1 else 'lines'} "
                        f"{', '.join(map(str, near))}: the code changed there since, so read the "
                        "comment beside it")
    if count:
        print(f"  back     {many(count, 'file')} with {'its' if count == 1 else 'their'} comments again")
    if already:
        print(f"  as is    {many(already, 'file')} rmp strip took nothing from")
    print("\n".join(look) + "\n" if look else "", end="")
    return left_alone(problems)


# ---------------------------------------------------------------------------
# To be read: a file, a folder, a pull request
# ---------------------------------------------------------------------------

def colours_on() -> bool:
    return sys.stdout.isatty() and not os.environ.get("NO_COLOR")


def paint(text: str, code: str) -> str:
    return f"\033[{code}m{text}\033[0m" if colours_on() else text


def say(text: str) -> None:
    """On a terminal, what does not fit in it through a pager, as git does."""
    pager = shlex.split(os.environ.get("PAGER") or "less")
    if sys.stdout.isatty() and text.count("\n") >= shutil.get_terminal_size().lines \
            and pager and shutil.which(pager[0]):
        env = {"LESS": "FRX", **os.environ}
        subprocess.run(pager, input=text, encoding="utf-8", errors="backslashreplace", env=env,
                       check=False)
        return
    sys.stdout.write(text)


def shown(line: Line) -> str:
    return f"{line.number + 1:>5} {'\N{MIDDLE DOT}' if line.went else ' '} {line.text}".rstrip()


def show(root: Path, rel: str) -> int:
    text = read_file(root / rel).text
    kind = kind_of(rel)
    left = without(text, kind, framework=framework_comments(root) if rel == TOML else None)
    say("".join(shown(line) + "\n" for line in left.lines))
    return 0


def remove_copies(folder: Path) -> None:
    def writable_again(call, path, _error):
        os.chmod(path, stat.S_IWRITE | stat.S_IREAD)
        call(path)

    if folder.is_dir():
        # onerror until Python 3.12 took onexc for it.
        shutil.rmtree(folder, **{"onexc" if sys.version_info >= (3, 12) else "onerror":
                                 writable_again})


def copies(root: Path, files: list[str]) -> int:
    """What was asked for, to be opened in an editor: read-only, so that nobody writes in
    the copy what was meant for the file."""
    problems, lines = [], 0
    remove_copies(root / COPIES)
    framework = framework_comments(root) if TOML in files else None
    for rel in files:
        try:
            file = read_file(root / rel)
            kind = kind_of(rel)
            left = without(file.text, kind, framework=framework if rel == TOML else None)
        except Refused as error:
            problems.append((rel, str(error)))
            continue
        copy = root / COPIES / rel
        write_file(copy, left.text(), file.crlf)
        copy.chmod(stat.S_IMODE(copy.stat().st_mode) & ~0o222)
        lines += left.gone
    made = len(files) - len(problems)
    print(f"  made     {COPIES}/: {many(made, 'file')} without {many(lines, 'line')} of comments, "
          "to be read in an editor")
    return left_alone(problems)


class Change(NamedTuple):
    path: str
    note: str  # what became of the file: new, gone, it had another name
    old: bytes
    new: bytes


def git(root: Path, *argv: str) -> bytes:
    got = subprocess.run(["git", "-C", str(root), *argv], capture_output=True,
                         stdin=subprocess.DEVNULL, env=dict(os.environ, GIT_TERMINAL_PROMPT="0"))
    if got.returncode != 0:
        raise Refused(f"git {argv[0]} failed:\n{got.stderr.decode(errors='replace').strip()}")
    return got.stdout


def git_word(root: Path, *argv: str) -> str | None:
    """git's one-line answer, or None when it has none."""
    try:
        return git(root, *argv).decode(errors="replace").strip() or None
    except Refused:
        return None


def git_does(root: Path, *argv: str) -> bool:
    try:
        git(root, *argv)
        return True
    except Refused:
        return False


def main_branch(root: Path) -> str:
    for ref in (git_word(root, "symbolic-ref", "--quiet", "--short", "refs/remotes/origin/HEAD"),
                "origin/main", "origin/master", "main", "master"):
        if ref and git_word(root, "rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}"):
            return ref
    raise Refused("there is no main or master, here or in origin, to compare with")


def fetched(root: Path, ref: str) -> str | None:
    if not git_does(root, "fetch", "--quiet", "--no-tags", "origin", ref):
        return None
    return git_word(root, "rev-parse", "FETCH_HEAD")


def ends_of(root: Path, pull: str | None) -> tuple[str, str | None]:
    """The commit a change starts from, and the one it ends in: None is the files as they
    are here, which is what a branch with work in it is."""
    if pull is None:
        base = git_word(root, "merge-base", main_branch(root), "HEAD")
        if base is None:
            raise Refused(f"this branch and {main_branch(root)} have no commit in common")
        return base, None
    head = fetched(root, f"refs/pull/{pull}/head") or fetched(root, f"refs/merge-requests/{pull}/head")
    if head is None:
        raise Refused(f"origin has no pull request {pull}, or git may not read it")
    name = main_branch(root)
    main = (fetched(root, f"refs/heads/{name.removeprefix('origin/')}") if name.startswith("origin/")
            else None) or name
    # One that is merged already is in main: what it was compared with is what the merge
    # that took it in was made on, in main or in the branch it went through.
    for line in (git_word(root, "rev-list", "--parents", f"{head}..{main}") or "").splitlines():
        merge = line.split()  # and its parents: what it was made on, and what it took in
        if head in merge[2:]:
            main = merge[1]
    base = git_word(root, "merge-base", main, head)
    if base is None:
        raise Refused(f"pull request {pull} and {name} have no commit in common")
    if base == head:
        raise Refused(f"pull request {pull} is in {name} already, and no merge says which "
                      "commits were its own")
    return base, head


NOT_READ = "git answered what rmp strip cannot read"


def changes_of(root: Path, base: str, head: str | None) -> list[Change]:
    ends = [base] if head is None else [base, head]
    words = git(root, "diff", "--raw", "-z", "-M", *ends, "--").decode(errors="surrogateescape")
    top = Path(os.fsdecode(git(root, "rev-parse", "--show-toplevel").strip()))

    def inside(commit: str | None, path: str) -> bytes:
        if commit is None:
            here = top / path
            try:
                return b"" if here.is_dir() or here.is_symlink() else here.read_bytes()
            except OSError as error:
                raise Refused(f"{path} cannot be read: {error.strerror}") from None
        got = subprocess.run(["git", "-C", str(root), "cat-file", "blob", f"{commit}:{path}"],
                             capture_output=True, stdin=subprocess.DEVNULL)
        return got.stdout if got.returncode == 0 else b""  # a submodule is a commit, not a file

    out = []
    left = iter(words.split("\0"))
    for said in left:
        if not said:
            continue
        what = re.fullmatch(r":(\d+) (\d+) \w+ \w+ ([A-Z])\d*", said)
        was = path = next(left, None)
        if what and what[3] in "RC":
            path = next(left, None)
        if what is None or not path:
            raise Refused(NOT_READ)
        note = {"A": "new", "D": "gone", "R": f"was {was}", "C": f"was {was}"}.get(what[3], "")
        old = b"" if what[3] == "A" else inside(base, was)
        new = b"" if what[3] == "D" else inside(head, path)
        if old == new and not note:
            note = "a submodule, at another commit" if "160000" in what.groups() else "only its mode"
        out.append(Change(path, note, old, new))
    if head is None:
        for path in git(root, "ls-files", "--others", "--exclude-standard", "-z", "--full-name", ":/") \
                .decode(errors="surrogateescape").split("\0"):
            if path:
                out.append(Change(path, "new, and not in git yet", b"", inside(None, path)))
    return sorted(out)


def to_compare(path: str, data: bytes) -> list[Line] | None:
    """A file's lines with their numbers, less the comments and the empty ones when it is
    code; None for what is not text."""
    if b"\0" in data[:8000]:
        return None
    text = data.decode("utf-8", "backslashreplace").replace("\r\n", "\n")
    kind = kind_of(path)
    if kind is not None:
        return [line for line in without(text, kind).lines if line.text.strip()]
    lines = text.split("\n")
    return [Line(n, line, False) for n, line in enumerate(lines[:-1] if lines[-1] == "" else lines)]


def side_by_side(old: list[Line], new: list[Line]) -> list[str]:
    """What changed from one to the other, git's way, with each line's number in its file."""
    with tempfile.TemporaryDirectory(prefix="rmp-strip-") as folder:
        for name, lines in (("old", old), ("new", new)):
            (Path(folder) / name).write_bytes(
                b"".join(line.text.encode("utf-8", "surrogateescape") + b"\n" for line in lines))
        # An empty line has its space whatever this machine's git is told: it is counted.
        got = subprocess.run(["git", "-c", "diff.suppressBlankEmpty=false", "diff", "--no-index",
                              "--text", "--no-color", "--no-ext-diff", "--no-textconv", "-U3", "--",
                              "old", "new"], cwd=folder, capture_output=True,
                             stdin=subprocess.DEVNULL).stdout
    out: list[str] = []
    a = b = 0
    for raw in got.decode("utf-8", "surrogateescape").split("\n")[4:]:
        hunk = re.match(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", raw)
        if hunk:
            # With no line on a side, git names the one before.
            a = int(hunk[1]) - (hunk[2] != "0")
            b = int(hunk[3]) - (hunk[4] != "0")
            if out:
                out.append("      ...")
        elif raw[:1] in ("-", "+", " "):
            if a >= len(old) and raw[0] == "-" or b >= len(new) and raw[0] != "-":
                raise Refused(NOT_READ)
            line = old[a] if raw[0] == "-" else new[b]
            a += raw[0] != "+"
            b += raw[0] != "-"
            text = f"{line.number + 1:>5} {raw[0]} {line.text}".rstrip()
            out.append(paint(text, "31" if raw[0] == "-" else "32") if raw[0] != " " else text)
    return out


def diff(root: Path, words: list[str]) -> int:
    pull = words[0].removeprefix("#") if words else None
    if len(words) > 1 or pull is not None and not pull.isdigit():
        raise Usage("rmp strip diff, or rmp strip diff 168 for a pull request")
    if git_word(root, "rev-parse", "--verify", "--quiet", "HEAD") is None:
        raise Refused("this is not a git repository with a commit in it")
    out, only_comments, copies_changed = [], [], 0
    for change in changes_of(root, *ends_of(root, pull)):
        if f"/{STORE}" in f"/{change.path}":
            copies_changed += 1
            continue
        title = paint(f"== {change.path}" + (f" ({change.note})" if change.note else ""), "1")
        old, new = to_compare(change.path, change.old), to_compare(change.path, change.new)
        if old is None or new is None:
            out += [title, "      not text", ""]
            continue
        lines = side_by_side(old, new)
        if lines or change.note:
            out += [title, *lines, ""]
        else:
            only_comments.append(change.path)
    if only_comments:
        out += [f"only comments, empty lines or line ends changed in {many(len(only_comments), 'file')}:",
                *(f"  {path}" for path in only_comments), ""]
    if copies_changed:
        out += [f"and {many(copies_changed, 'file')} of {STORE}", ""]
    say("\n".join(out) + "\n" if out else "nothing changed\n")
    return 0


# ---------------------------------------------------------------------------

def run(argv: list[str], root: Path, here: Path) -> int:
    if argv[:1] == ["diff"]:
        return diff(root, argv[1:])
    what = argv[-1] if argv and argv[-1] in ("save", "back") else ""
    words = argv[:-1] if what else argv
    if not words or any(word.startswith("-") for word in words):
        raise Usage("a file, a folder, toml or all -- then save or back, or neither to look -- "
                    "or diff, with a pull request's number or without. rmp help strip")
    if what and is_framework(root):
        raise Refused(f"this is the framework, and rmp strip {what} is a game's: these comments are "
                      "what every game, and every agent that works on this, starts from. Without "
                      f"{what} it shows the same with none of them and writes in no file.")
    files, one = files_of(words, root, here, write=bool(what))
    if what:
        return (save if what == "save" else back)(root, files)
    return show(root, files[0]) if one and len(files) == 1 else copies(root, files)


def main(argv: list[str], root: Path = REPO, here: Path | None = None) -> int:
    try:
        return run(argv, root.resolve(), (here or Path.cwd()).resolve())
    except Usage as error:
        print(f"rmp strip: {error}", file=sys.stderr)
        return 2
    except Refused as error:
        print(f"FAIL: {error}")
        return 1
    except OSError as error:
        print(f"FAIL: {error.strerror}: {error.filename}")
        return 1


if __name__ == "__main__":
    sys.stdout.reconfigure(line_buffering=True, errors="backslashreplace")
    try:
        sys.exit(main(sys.argv[1:]))
    except KeyboardInterrupt:
        sys.exit(130)
    except BrokenPipeError:
        with open(os.devnull, "w") as nobody:
            os.dup2(nobody.fileno(), sys.stdout.fileno())
        sys.exit(0)
