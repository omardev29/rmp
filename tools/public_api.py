#!/usr/bin/env python3
"""Everything a game can name of the framework, one line each: tools/public_api.txt.

    python3 tools/public_api.py            the list against the headers and the .toml's keys
    python3 tools/public_api.py update     writes it

Every function, type, method, field, value of an enum, alias, variable and macro of
include/rmp/, with the text of its declaration -- what it returns, its parameters, their
names and their defaults -- and every key of rmp.toml with its default. A value of an enum
has its number too (`LETTERBOX -> 1`): one put before it moves it, and a save that wrote the
number reads another value, with not a letter of the declaration changed. Not in it: a
`detail` namespace but what an alias shows of it, what is private, the body of a function, a comment. A protected member
is in it, because a game's own scene can use it.

clang reads which declarations there are, and the text is the header's own. The list is
what tools/api_change.py compares, so a pull request shows each line it moves. One that no
longer says what the headers say fails, and `rmp test api-update` writes it again.
"""

from __future__ import annotations

import ast
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pointer_check import (DEFINES, FUNCTIONS, INCLUDES, RECORDS, Walker,  # noqa: E402
                           documents, write_the_config)

REPO = Path(__file__).resolve().parent.parent
LIST = "tools/public_api.txt"
CONFIGURE = "tools/configure.py"
TOML = "rmp.toml"
# configure.py's deep_merge() passes these tables through as the game wrote
# them, so a key in one is the game's, not the framework's.
FREE_FORM = ("ios.settings", "lang.fonts")
# What RMP_ENTRY_POINT and RMP_GAME are made of, and a value of the .toml's with a fallback.
INSIDE = ("RMP_DECLARE_ENTRY_POINT_ONCE", "RMP_IOS_FUNCS", "RMP_WEB_FUNCS", "RMP_DESKTOP_FUNCS",
          "RMP_UI_FONT_SIZE")
# Used by a game under another name -- rmp::Texture, a widget's `.size` -- so it is the API.
EXPOSED = ("rmp::detail::Resource", "rmp::ui::detail::Sizing")
# A behavior keeps what only the framework touches in an unnamed struct of this name.
STATE = "ours"
KINDS = {"FieldDecl": "field", "VarDecl": "variable", "TypeAliasDecl": "alias",
         "TypedefDecl": "alias", "ConceptDecl": "concept"}
HEAD = """# Everything a game can name of the framework: `header: kind name: declaration`, and
# every key of rmp.toml with its default. `-> 1` is the number of a value of an enum.
# Written by `rmp test api-update`, never by hand.
# Adding a line is free. One that changes or goes breaks games: tools/api_change.py
# says so on the pull request, which has to give a very good reason.
"""


NUMBER = re.compile(r" -> (-?\d+)$")


class Unsure(Exception):
    """A question that could not be answered. Never read as a pass."""


class Entry(NamedTuple):
    header: str
    kind: str
    name: str
    text: str

    def __str__(self) -> str:
        return f"{self.header}: {self.kind} {self.name}: {self.text}"


def parse(text: str) -> list[Entry]:
    out = []
    for number, line in enumerate(text.splitlines(), 1):
        if not line or line.startswith("#"):
            continue
        header, _, rest = line.partition(": ")
        kind, _, rest = rest.partition(" ")
        name, colon, text = rest.partition(": ")
        if not (header and kind and name and colon):
            raise Unsure(f"{LIST}:{number} is not `header: kind name: declaration`: {line}")
        out.append(Entry(header, kind, name, text))
    return out


def numbered(entries: list[Entry]) -> bool:
    """Whether every value of an enum says its number: a list written before they did cannot
    be compared with one that does."""
    return all(NUMBER.search(entry.text) for entry in entries if entry.kind == "value")


def number_of(constant: dict, before: int) -> int:
    """The number of an enum's value, as the compiler has it: what clang worked out of its
    initialiser, whatever that is made of, or one more than the value before it."""
    node = next((c for c in constant.get("inner", []) if not c.get("kind", "").endswith("Comment")
                 and not c.get("kind", "").endswith("Attr")), None)
    if node is None:
        return before + 1
    while node.get("kind") != "ConstantExpr" and node.get("inner"):
        node = node["inner"][0]
    said = str(node.get("value", "")) if node.get("kind") == "ConstantExpr" else ""
    said = {"false": "0", "true": "1"}.get(said, said)
    if not re.fullmatch(r"-?\d+", said):
        raise Unsure(f"clang does not say what number {constant.get('name')} is ({said or 'nothing'})")
    return int(said)


# ---------------------------------------------------------------------------
# The keys of the .toml
# ---------------------------------------------------------------------------

def defaults_of(source: str, where: str) -> dict:
    """DEFAULTS, as configure.py's source assigns it: the literal, never the module run."""
    try:
        tree = ast.parse(source)
    except SyntaxError as e:
        raise Unsure(f"{where} does not parse: {e}") from None
    for node in tree.body:
        targets = [node.target] if isinstance(node, ast.AnnAssign) else getattr(node, "targets", [])
        if [getattr(t, "id", None) for t in targets] != ["DEFAULTS"] or node.value is None:
            continue
        try:
            value = ast.literal_eval(node.value)
        except ValueError:
            raise Unsure(f"DEFAULTS in {where} is not a literal, so its keys cannot be read "
                         "without running it") from None
        if not isinstance(value, dict):
            raise Unsure(f"DEFAULTS in {where} is not a table")
        return value
    raise Unsure(f"{where} assigns no DEFAULTS: the keys of the .toml are not where they are read")


def leaves(table: dict, prefix: str = "") -> dict:
    """{"window.fps": 0, ...}: every key that holds a value, by its path. An
    empty table and a free-form one are values themselves."""
    out = {}
    for key, value in table.items():
        path = f"{prefix}.{key}" if prefix else str(key)
        if isinstance(value, dict) and value and path not in FREE_FORM:
            out.update(leaves(value, path))
        else:
            out[path] = value
    return out


def keys(root: Path) -> list[Entry]:
    table = leaves(defaults_of((root / CONFIGURE).read_text(encoding="utf-8"), CONFIGURE))
    return [Entry(TOML, "key", f"[{key}]", json.dumps(table[key], ensure_ascii=False))
            for key in sorted(table)]


# ---------------------------------------------------------------------------
# The headers
# ---------------------------------------------------------------------------

TOKEN = re.compile(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\s+|\w+|::|.""", re.S)


def declaration(source: str, begin: int, kind: str, constructor: bool = False) -> str:
    """The text of the declaration that starts there, on one line: no comment, no body of a
    function, no member of a type. `source` is the file's bytes, one character each."""
    # clang starts a declaration after its attributes: [[nodiscard]] is a game's to know.
    while (before := source[:begin].rstrip()).endswith("]]"):
        begin = before.rindex("[[")
    out: list[str] = []
    depth = 0
    for match in TOKEN.finditer(source, begin):
        token = match.group()
        if token.startswith(("//", "/*")) or token.isspace():
            if out and out[-1] != " ":
                out.append(" ")
            continue
        if depth == 0:
            if token in ";}" or (token == "," and kind == "value"):
                break
            if token == "{" and kind in ("function", "type"):
                break
            if token == ":" and constructor:
                break
        depth += (token in "([{") - (token in ")]}")
        out.append(token)
    text = "".join(out).strip()
    text = re.sub(r"(?<=[(\[<]) | (?=[)\],;])", "", text)
    return text.encode("latin-1").decode("utf-8")


class Reader(Walker):
    """Every declaration of the headers that a game can name, in their order. Where each one
    is comes from pointer_check's Walker, which reads clang's locations."""

    def __init__(self, include: Path):
        super().__init__(include, {})
        self.found: dict[tuple[str, str, str], Entry] = {}
        self.sources: dict[str, str] = {}

    def place(self, node) -> tuple[str, int]:
        """(the header, where in it the declaration starts); ("", 0) outside include/rmp/."""
        header = ""
        for key, value in node.items():
            if key == "loc":
                self.location(value)
                if self.ours():
                    header = self.file
            elif key != "inner":
                self.track(value)
        begin = node.get("range", {}).get("begin", {})
        return header, begin.get("expansionLoc", begin).get("offset", 0)

    def add(self, at: tuple[str, int], kind: str, name: str, constructor: bool = False,
            number: int | None = None) -> None:
        header, begin = at
        if not header:
            return
        path = Path(header)
        path = path if path.is_absolute() else self.root.parent / path
        shown = path.resolve().relative_to(self.root).as_posix()
        if shown.startswith("rmp/generated/"):
            return
        if shown not in self.sources:
            self.sources[shown] = path.read_bytes().decode("latin-1")
        text = declaration(self.sources[shown], begin, kind, constructor)
        if number is not None:
            text += f" -> {number}"
        if "::operator " in name and (spelled := re.search(r"\boperator ([^(]+)\(", text)):
            # `operator const T &`: clang's own word for T differs from one release to another.
            name = f"{name.partition('::operator ')[0]}::operator {spelled[1].strip()}"
        self.found.setdefault((kind, name, text), Entry(shown, kind, name, text))

    def visit(self, node, scope: list[str], public: bool, head: tuple[str, int] | None = None):
        """`head`: where the `template <...>` this is the pattern of starts."""
        if not isinstance(node, dict):
            return
        at = self.place(node)
        at = head or at
        kind, name, inner = node.get("kind", ""), node.get("name", ""), node.get("inner", [])
        if not name.startswith("operator"):
            name = re.sub(r"<.*>$", "", name)  # a class template's constructor
        outside = self.contexts.get(node.get("parentDeclContextId", ""))
        if outside is not None:
            scope = outside[0].split("::") if outside[0] else []
            if (kind in FUNCTIONS or kind == "FunctionTemplateDecl") and outside[2]:
                self.track(inner)  # a member defined outside its class: read there
                return
            public = public and outside[1]
        qualified = "::".join([*scope, name] if name else scope)
        shown = public and not node.get("isImplicit", False)

        if kind == "NamespaceDecl":
            inside = public and name not in ("detail", "")
            self.contexts[node.get("id", "")] = (qualified, inside, False)
            for child in inner:
                self.visit(child, [*scope, name or "(anonymous)"], inside)
        elif kind in ("LinkageSpecDecl", "ExportDecl"):
            for child in inner:
                self.visit(child, scope, public)
        elif kind in RECORDS and not node.get("isImplicit", False):
            self.record(node, inner, [*scope, name or "(anonymous)"], public and bool(name), at)
        elif kind == "EnumDecl":
            if shown and name:
                self.add(at, "type", qualified)
            number = -1
            for child in inner:
                where = self.place(child)
                if child.get("kind") == "EnumConstantDecl" and shown:
                    number = number_of(child, number)
                    self.add(where, "value", f"{qualified}::{child.get('name', '')}", number=number)
                self.track(child.get("inner", []))
        elif kind in ("ClassTemplateDecl", "FunctionTemplateDecl", "TypeAliasTemplateDecl",
                      "VarTemplateDecl"):
            # The pattern comes first; what follows it is instantiations.
            seen = False
            for child in inner:
                if not seen and child.get("kind") in FUNCTIONS | RECORDS | set(KINDS):
                    self.visit(child, scope, public, at)
                    seen = True
                else:
                    self.track(child)
        else:
            if shown and kind in FUNCTIONS and "previousDecl" not in node:
                self.add(at, "function", qualified, kind == "CXXConstructorDecl")
            elif shown and kind in KINDS and name != STATE:
                self.add(at, KINDS[kind], qualified)
            self.track(inner)  # the parameters, the body, the initialiser

    def record(self, node, inner, scope: list[str], public: bool, at: tuple[str, int]) -> None:
        qualified = "::".join(scope)
        if public or qualified in EXPOSED:
            public = self.declared_public.setdefault(qualified, True)
        self.contexts[node.get("id", "")] = (qualified, public, True)
        if public and node.get("completeDefinition", False):
            self.add(at, "type", qualified)
        access = "private" if node.get("tagUsed") == "class" else "public"
        for child in inner:
            if child.get("kind") == "AccessSpecDecl":
                self.track(child)
                access = child.get("access", access)
            elif child.get("kind") == "FriendDecl":
                # A friend function declared in a class is callable by anyone.
                self.place(child)
                for friend in child.get("inner", []):
                    self.visit(friend, scope[:-1], public)
            else:
                self.visit(child, scope, public and access != "private")


def macros(include: Path) -> list[Entry]:
    out: dict[str, Entry] = {}
    for header in sorted(include.glob("rmp/*.h")):
        for name, arguments in re.findall(r"^[ \t]*#[ \t]*define[ \t]+(RMP_\w+)(\([^)]*\))?",
                                          header.read_text(encoding="utf-8"), re.M):
            if name not in INSIDE:
                out.setdefault(name, Entry(f"rmp/{header.name}", "macro", name,
                                           name + re.sub(r"\s+", " ", arguments)))
    return list(out.values())


def clang() -> str | None:
    return os.environ.get("RMP_CLANGXX") or shutil.which("clang++")


def flags(root: Path) -> list[str]:
    """How a header is read: root's own include/, and our copies of the libraries."""
    return ["-std=c++20", f"-I{root / 'include'}", *[f"-I{REPO / i}" for i in INCLUDES[1:]],
            *DEFINES]


def read(root: Path, cxx: str) -> list[Entry]:
    """What the headers and the keys under `root` say."""
    include = (root / "include").resolve()
    headers = sorted(include.glob("rmp/*.h"))
    if not headers:
        raise Unsure(f"no headers under {include}/rmp")
    with tempfile.TemporaryDirectory() as tmp:
        unit = Path(tmp) / "api.cpp"
        unit.write_text("".join(f"#include <rmp/{h.name}>\n" for h in headers))
        got = subprocess.run([cxx, "-fsyntax-only", "-Xclang", "-ast-dump=json", "-Xclang",
                              "-ast-dump-filter=rmp", *flags(root), str(unit)],
                             capture_output=True, text=True, cwd=include.parent)
    if got.returncode != 0:
        raise Unsure(f"{cxx} could not read the public headers:\n{got.stderr[:2000]}")
    reader = Reader(include)
    for doc in documents(got.stdout):
        reader.visit(doc, [], True)
    found = [*reader.found.values(), *macros(include)]
    order = {f"rmp/{header.name}": i for i, header in enumerate(headers)}
    return [*sorted(found, key=lambda entry: order[entry.header]), *keys(root)]


def written(entries: list[Entry]) -> str:
    return HEAD + "".join(f"{entry}\n" for entry in entries)


def main(argv: list[str]) -> int:
    if argv not in ([], ["update"]):
        print("usage: python3 tools/public_api.py [update]")
        return 2
    cxx = clang()
    if cxx is None:
        if argv or os.environ.get("RMP_REQUIRE_CLANG") == "1":
            print("FAIL: no clang++ to read the public headers with")
            return 1
        print("  skip  no clang++ on PATH: the list of the API was not compared")
        return 0
    write_the_config()
    path = REPO / LIST
    try:
        now = written(read(REPO, cxx))
    except Unsure as e:
        print(f"FAIL: {e}")
        return 2
    before = path.read_text(encoding="utf-8") if path.is_file() else ""
    if argv:
        path.write_text(now, encoding="utf-8")
        print(f"  ok    {LIST}: {'as it was' if now == before else 'written'}")
        return 0
    if now != before:
        old, new = set(before.splitlines()), set(now.splitlines())
        for line in [f"- {line}" for line in before.splitlines() if line not in new] + [
                f"+ {line}" for line in now.splitlines() if line not in old]:
            print(f"  {line}")
        print(f"FAIL: {LIST} is not what the headers and the .toml's keys say (- it says, + they "
              "say). Write it with: rmp test api-update")
        return 1
    print(f"  ok    {LIST}: {len(now.splitlines()) - HEAD.count(chr(10))} things a game can name")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
