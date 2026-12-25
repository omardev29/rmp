"""tools/strip.py for ANY text: taking the comments out changes no code, putting them back
gives the text it was, and one that was edited in between keeps both the edit and every
comment. The cases with a name are tests/strip_test.py's."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hypothesis_profiles  # noqa: E402,F401  (first: the profile, or the skip)
from hypothesis import given, strategies as st  # noqa: E402

# As `tools.strip`, the name mutmut records hits under (see cpp_text_property_test.py).
_spec = importlib.util.spec_from_file_location(
    "tools.strip", hypothesis_profiles.REPO / "tools" / "strip.py")
strip = importlib.util.module_from_spec(_spec)
sys.modules[_spec.name] = strip
_spec.loader.exec_module(strip)

WORDS = st.sampled_from(["why", "a // b", "it's", '"', "CRITICAL", "WARNING", "NOLINT", "x = 1;",
                         "fall through", "Copyright", "", "  two", "*", "/* no", "#", "e\u0301"])
INDENT = st.sampled_from(["", "    ", "\t"])

# A line of C++, or a few: code, comments, both, and what looks like the other one.
CODE = st.sampled_from(["int a = 1;", "if (a) {", "}", "} else {", 'say("// no");', "return;",
                        "f(/*first*/ 1, 2);", "#include <x.h>", "#define M(a) \\", "    a + 1",
                        "auto c = '\"';", "1'000;", 'R"(', ')";', "int b; \\"])
LINE = st.builds(lambda i, w: f"{i}// {w}", INDENT, WORDS)
BLOCK = st.builds(lambda i, ws: i + "/* " + "\n   ".join(ws).replace("*/", "") + " */", INDENT,
                  st.lists(WORDS.filter(lambda w: w != "*"), min_size=1, max_size=3))
BESIDE = st.builds(lambda i, c, sp, w: f"{i}{c}{sp}// {w}", INDENT, CODE, st.sampled_from([" ", "", "   "]),
                   WORDS)
AFTER = st.builds(lambda c, b, tail: f"{c} {b.strip()}{tail}", CODE, BLOCK, st.sampled_from(["", " int z;"]))
CPP = st.lists(st.one_of(CODE, LINE, LINE, BLOCK, BESIDE, AFTER, st.just(""), st.just("  ")),
               max_size=14).map("\n".join)
SOURCE = st.tuples(CPP, st.sampled_from(["\n", ""])).map("".join)

KEY = st.builds(lambda k, v: f"{k} = {v}", st.sampled_from("abcdefgh"),
                st.sampled_from(["1", '"a # b"', "'c # d'", '["x", # one\n  "y"]', '"""\n# in\n"""',
                                 "'''\n# in too\n'''", '"\\"#"', "true"]))
COMMENT = st.sampled_from(["# ours", "# mine", "#", "# also ours", "# ours, and more", "# CRITICAL: so"])


@st.composite
def toml(draw):
    """A .toml that can be read: every key once."""
    out, used = [], set()
    for piece in draw(st.lists(st.one_of(KEY, COMMENT, st.just("")), max_size=12)):
        if " = " in piece:
            if piece[0] in used:
                continue
            used.add(piece[0])
            if draw(st.booleans()):
                piece += "  " + draw(COMMENT)
        out.append(piece)
    return "\n".join(out) + draw(st.sampled_from(["\n", ""]))


OURS = frozenset(["# ours", "#", "# also ours"])


def comment_lines(text: str, kind: str = "code") -> Counter:
    """Every comment of a text, by its lines, wherever each is."""
    return Counter(line.strip() for start, end in strip.comments_of(text, kind)
                   for line in text[start:end].split("\n") if line.strip())


class WithoutTest(unittest.TestCase):

    def holds(self, text, kind, save, framework=None):
        left = strip.without(text, kind, save, framework)
        self.assertEqual(strip.code_of(left.text(), kind), strip.code_of(text, kind))
        lines = text.split("\n")
        numbers = [line.number for line in left.lines]
        self.assertEqual(numbers, sorted(set(numbers)))
        for line in left.lines:
            self.assertTrue(lines[line.number].startswith(line.text))
        if left.gone == 0:
            self.assertEqual(left.text(), text)
        return left

    @given(SOURCE, st.booleans())
    def test_the_code_is_the_same_and_every_line_is_where_it_says(self, text, save):
        self.holds(text, "code", save)

    @given(toml(), st.sampled_from([None, OURS]))
    def test_so_is_a_toml(self, text, framework):
        self.holds(text, "toml", True, framework)

    @given(SOURCE)
    def test_what_is_left_has_nothing_more_to_take(self, text):
        once = strip.without(text, "code", save=True)
        self.assertEqual(strip.without(once.text(), "code", save=True).gone, 0)

    @given(SOURCE)
    def test_saving_keeps_what_showing_does_and_more(self, text):
        shown = strip.without(text, "code").text()
        saved = strip.without(text, "code", save=True).text()
        self.assertLessEqual(comment_lines(shown), comment_lines(saved))


# What somebody does to a file: each a place in it, and what is done there.
EDITS = st.lists(st.tuples(st.integers(0, 30), st.sampled_from(["add", "drop", "change"]),
                           st.sampled_from(["int n = 9;", "g();", "// mine", "}", ""])), max_size=4)


def edited(text: str, edits) -> str:
    lines = text.split("\n")
    for at, what, line in edits:
        at %= len(lines) + 1
        if what == "add":
            lines.insert(at, line)
        elif at < len(lines):
            lines[at:at + 1] = [line] if what == "change" else []
        if not lines:
            lines = [""]
    return "\n".join(lines)


class PutBackTest(unittest.TestCase):

    @given(SOURCE)
    def test_a_file_comes_back_as_it_was(self, text):
        left = strip.without(text, "code", save=True).text()
        self.assertEqual(strip.put_back(left, text, "code"), (text, []))

    @given(toml(), st.sampled_from([None, OURS]))
    def test_so_does_a_toml(self, text, framework):
        left = strip.without(text, "toml", save=True, framework=framework).text()
        self.assertEqual(strip.put_back(left, text, "toml"), (text, []))

    @given(SOURCE, EDITS)
    def test_an_edit_is_kept_and_so_is_every_comment(self, text, edits):
        left = strip.without(text, "code", save=True)
        now = edited(left.text(), edits)
        got, near = strip.put_back(now, text, "code")
        if strip.code_of(got, "code") != strip.code_of(now, "code"):
            # An edit may open a string or a comment over the lines below it: `rmp strip`
            # refuses that file, and says so.
            return
        for line, times in (comment_lines(text) - comment_lines(left.text())).items():
            self.assertGreaterEqual(got.count(line), times, line)
        self.assertTrue(all(1 <= line <= got.count("\n") + 1 for line in near))


class EditedTomlTest(unittest.TestCase):

    @given(toml(), st.sampled_from([None, OURS]), st.sets(st.sampled_from("abcdefgh")))
    def test_each_comment_is_there_as_often_as_it_was(self, text, framework, turned):
        """The ones that stayed and the ones that went, in a file with other values now."""
        left = strip.without(text, "toml", save=True, framework=framework).text()
        now = "\n".join(line.replace(" = true", " = false") if line[:1] in turned else line
                        for line in left.split("\n"))
        got, near = strip.put_back(now, text, "toml")
        self.assertEqual(comment_lines(got, "toml"), comment_lines(text, "toml"))
        self.assertEqual(strip.code_of(got, "toml"), strip.code_of(now, "toml"))
        self.assertLessEqual(len(near), now.count("false"))


class KeptTest(unittest.TestCase):

    @given(st.text(), st.text())
    def test_the_copy_reads_back_whole(self, whole, saved):
        text = strip.kept("src/a file.cpp", whole, saved)
        got = strip.read_kept(text)
        self.assertEqual((got.whole, got.digest), (whole, strip.digest(saved)))
        self.assertEqual(got.head + got.whole, text)

    @given(SOURCE, st.sampled_from(["code", "toml"]), st.booleans())
    def test_the_first_line_comes_off_as_it_went_on(self, text, kind, bom):
        text = ("\ufeff" if bom else "") + text
        marked = strip.marked(text, kind)
        self.assertTrue(strip.is_marked(marked, kind))
        self.assertEqual(strip.unmarked(marked), text)


if __name__ == "__main__":
    unittest.main()
