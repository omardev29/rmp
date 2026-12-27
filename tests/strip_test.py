#!/usr/bin/env python3
"""tools/strip.py, which is `rmp strip`: what goes from a text and what stays, a game's
files saved without their comments and given them back, and what it will not do. What
holds for any text is tests/strip_property_test.py's.

    python3 -m unittest discover -s tests -p strip_test.py
"""

import contextlib
import importlib.util
import io
import os
import stat
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock

REPO = Path(__file__).resolve().parent.parent


def load(name):
    spec = importlib.util.spec_from_file_location(f"tools.{name}", REPO / "tools" / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


strip = load("strip")


def text(code: str) -> str:
    return textwrap.dedent(code).lstrip("\n")


def left(code, kind="code", save=False, framework=None) -> str:
    return strip.without(code, kind, save, framework).text()


class WhatGoesTest(unittest.TestCase):
    """C and C++, to be read."""

    def test_a_comment_goes_and_the_code_does_not_move(self):
        for before, after in (
                ("// why\nint a;\n", "int a;\n"),
                ("int a; // why\n", "int a;\n"),
                ("int a;\t/* why */  \n", "int a;\n"),
                ("    int a;    // why\n    int b;\n", "    int a;\n    int b;\n"),
                ("/* one\n   two\n\n   four */\nint a;\n", "int a;\n"),
                ("int a; /* one\n   two */\nint b;\n", "int a;\nint b;\n"),
                ("int a; /* x */ // y\nint b;\n", "int a;\nint b;\n"),
                ("/* x */ // y\nint b;\n", "int b;\n"),
                ("int a;\n// the end", "int a;"),
                ("int a;\n// the end\n", "int a;\n"),
                ("// nothing but this\n", ""),
                ("", ""),
                ("int a;\n\n\nint b;\n", "int a;\n\n\nint b;\n")):
            with self.subTest(before=before):
                self.assertEqual(left(before), after)

    def test_a_comment_in_the_middle_of_a_line_is_part_of_it(self):
        for code in ("void _update(float /*delta*/) override;\n", "/* x */ int a;\n",
                     "f(1, /* two\n   lines */ 2);\n"):
            with self.subTest(code=code):
                self.assertEqual(left(code), code)
        self.assertEqual(left("f(/*first*/ 1); // why\n"), "f(/*first*/ 1);\n")
        self.assertEqual(left("f(1, /* a */ // b\n  2);\n"), "f(1,\n  2);\n")

    def test_what_is_in_a_string_is_not_a_comment(self):
        for code in ('auto url = "https://x.org"; f(\'"\'); auto n = 1\'000;\n',
                     'auto raw = R"(\n// no\n\n/* no */\n)";\n', "char c = '\\\\'; int d = '/';\n"):
            with self.subTest(code=code):
                self.assertEqual(left(code), code)
        self.assertEqual(left('auto url = "https://x.org"; // why\n'), 'auto url = "https://x.org";\n')

    def test_the_empty_lines_around_it_are_one_or_none(self):
        self.assertEqual(left(text("""
            // The file.

            #include <a.h>

            // Two things,

            // said apart.

            struct A {
                // The first.

                int a;

                // Nothing else.
            };

            // Bye.
            """)), text("""
            #include <a.h>

            struct A {
                int a;
            };
            """))
        # One that has nothing to do with a comment is the author's.
        self.assertEqual(left("struct A {\n\n    int a;\n\n};\n"), "struct A {\n\n    int a;\n\n};\n")

    def test_two_declarations_a_comment_alone_kept_apart_have_an_empty_line(self):
        """rmp::random's functions, one after another with a comment over each, were one block."""
        self.assertEqual(left("void a();\n// b\n// is this\nvoid b();\n"),
                         "void a();\n\nvoid b();\n")
        self.assertEqual(left("namespace x {\n// a\nvoid a() {\n    f();\n}\n/* b */\nint b = 1;\n"
                                   "// c\nstruct C;\n// end\n} // namespace x\n"),
                         "namespace x {\nvoid a() {\n    f();\n}\n\nint b = 1;\n\nstruct C;\n}\n")
        self.assertEqual(left('extern "C" {\nint a;\n// b\nint b;\n}\n'),
                         'extern "C" {\nint a;\n\nint b;\n}\n')

    def test_of_a_class_the_ones_that_are_more_than_a_field(self):
        for before, after, apart in (
                ("int a;", "int b;", False), ("int a;", "void f();", True),
                ("void f();", "int b;", True), ("int f() {\n        return 1;\n    }", "int b;", True),
                ("int a;", "struct B {\n        int c;\n    };", True),
                ("int a;", "enum class B { C };", True), ("int a;", "template <class T> T b;", True),
                ("int a;", "friend class B;", True), ("public:", "void f();", False),
                ("int a;", "structure b;", False)):
            with self.subTest(before=before, after=after):
                for head in ("struct S", "class S : public B", "template <class T>\nclass S",
                             "static const struct S", "union S"):
                    text = f"{head} {{\n    {before}\n    // c\n    {after}\n}};\n"
                    self.assertEqual(left(text), text.replace(
                        "    // c\n", "\n" if apart else ""), head)

    def test_and_nothing_where_a_line_goes_on_or_inside_a_body(self):
        for text in ("void f() {\n    a();\n    // b\n    b();\n}\n",
                     "struct A f() {\n    a();\n    // b\n    b();\n}\n",
                     "template <class T> void f() {\n    struct B {\n        void c();\n"
                     "        // d\n        void d();\n    };\n}\n",
                     "enum E {\n    A = f(1),\n    // b\n    B = f(2),\n};\n",
                     "constexpr int A[] = {\n    f(1),\n    // two\n    f(2),\n};\n",
                     "void f(int a,\n       // b\n       int b);\n",
                     "template <class T>\n// f\nvoid f();\n",
                     "#include <a>\n// b\n#include <b>\n", "int a;\n// b\n#include <b>\n",
                     "int a; // one\n       // and more\nint b;\n",
                     'const char *a = "{";\nvoid f() {\n    a();\n    // b\n    b();\n}\n'):
            with self.subTest(text=text):
                self.assertNotIn("\n\n", left(text))

    def test_what_a_macro_opens_is_not_open(self):
        text = "#define A {\n#define B(x) \\\n    { x\nvoid a();\n// b\nvoid b();\n"
        self.assertEqual(left(text), text.replace("// b\n", "\n"))
        self.assertEqual(left("}\nvoid a();\n// b\nvoid b();\n"), "}\nvoid a();\n\nvoid b();\n")

    def test_a_macro_of_several_lines_is_left_whole(self):
        macro = "#define M(a) \\\n    /* said \\\n       here */ \\\n    f(a); \\\n    // and here \\\n    g(a)\n"
        self.assertEqual(left(macro), macro)
        self.assertEqual(left("// why\n" + macro + "// why\nint a;\n"), macro + "int a;\n")
        # gcc and clang join the lines over spaces after the backslash, too.
        spaced = "#define M \\  \n    1 // why\nint a;\n"
        self.assertEqual(left(spaced), spaced)

    def test_a_backslash_is_never_left_at_the_end_of_a_line(self):
        """`#define M \\ // why` ends there; without the comment the next line is in the macro."""
        code = "#define M \\ // why\nint a; // why\n"
        self.assertEqual(left(code), "#define M \\ // why\nint a;\n")
        # And a line comment that ends in one has the line below in it.
        code = "// C:\\\nint a;\nint b; // why\n"
        self.assertEqual(left(code), "// C:\\\nint a;\nint b;\n")

    def test_the_name_of_a_header_is_code(self):
        for name in ("<foo//bar.h>", "<foo/*bar.h>", "<it's.h>"):
            code = f"#include {name}\nint a;\nint b;\n"
            with self.subTest(name=name):
                for save in (False, True):
                    self.assertEqual(left(code.replace("a;", "a; // why").replace("b;", "b; /* so */"), save=save), code)
                self.assertEqual(left(f"#include {name} // why\n"), f"#include {name}\n")

    def test_what_is_loud_stays_whole(self):
        for word in ("CRITICAL", "WARNING"):
            code = f"// {word}: the order is the contract.\n// Two lines of it.\nint a; // why\n"
            self.assertEqual(left(code), code.replace(" // why", ""))
            self.assertEqual(left(f"int a; // {word}: no\n"), f"int a; // {word}: no\n")
        for quiet in ("// a warning\nint a;\n", "// LOG_WARNING and CRITICALLY\nint a;\n"):
            self.assertEqual(left(quiet), "int a;\n")
        # Another comment beside a loud one, with a line between, is not it.
        self.assertEqual(left("// WARNING: x\n\n// why\nint a;\n"), "// WARNING: x\n\nint a;\n")

    def test_one_beside_code_goes_on_below_in_its_own_column(self):
        """Half of a comment that says CRITICAL is another comment."""
        whole = "int a;  // CRITICAL: one,\n        // and two.\nint b;\n"
        self.assertEqual(left(whole), whole)
        self.assertEqual(left(whole.replace("CRITICAL: ", "")), "int a;\nint b;\n")
        over = "// CRITICAL: one,\n    // and two.\nint b;\n"
        self.assertEqual(left(over), over)
        # Over the next line it is about the next line.
        self.assertEqual(left("int a;  // CRITICAL: one.\n// b is two.\nint b;\n"),
                         "int a;  // CRITICAL: one.\n\nint b;\n")
        self.assertEqual(left("a = 1  # WARNING: one,\n       # and two.\n# b is two.\nb = 2\n", "toml"),
                         "a = 1  # WARNING: one,\n       # and two.\nb = 2\n")

    def test_the_lines_keep_their_numbers_and_say_where_one_was(self):
        got = strip.without(text("""
            // why
            int a;
            int b; // why

            // why
            // it is

            int c;
            """), "code")
        self.assertEqual([(n + 1, line, went) for n, line, went, _added in got.lines],
                         [(2, "int a;", True), (3, "int b;", True), (4, "", False), (8, "int c;", True)])
        self.assertEqual(got.gone, 4)


class WhatStaysSavedTest(unittest.TestCase):
    """What a file keeps when its comments are taken out of it for good."""

    def test_what_a_tool_reads(self):
        for said in ("NOLINT(check): why", "NOLINTNEXTLINE(check)", "NOLINTBEGIN", "NOLINTEND",
                     "cppcheck-suppress id ; why", "clang-format off", "clang-format on",
                     "IWYU pragma: keep", "RMP_COVERAGE_OFF(no window)", "RMP_COVERAGE_ON",
                     "LCOV_EXCL_LINE", "GCOVR_EXCL_START", "GCOV_EXCL_STOP", "fall through",
                     "FALLTHRU", "fallthrough", "Falls through.", "falling-through"):
            with self.subTest(said=said):
                for code in (f"int a; // {said}\n", f"// {said}\nint a;\n", f"/* {said} */\nint a;\n"):
                    self.assertEqual(left(code, save=True), code)
                    self.assertEqual(left(code), "int a;\n")  # to be read, it is in the way

    def test_and_nothing_beside_it(self):
        self.assertEqual(left("// why\n// NOLINTNEXTLINE(x)\nint a;\n", save=True),
                         "// NOLINTNEXTLINE(x)\nint a;\n")
        self.assertEqual(left("// why\nint a;\n// clang-format off\nint b; // why\n", save=True),
                         "int a;\n// clang-format off\nint b;\n")
        for code in ("// a waterfall through the rocks\nint a;\n", "// downfall\nint a;\n"):
            self.assertEqual(left(code, save=True), "int a;\n", code)

    def test_half_a_line_is_nobodys(self):
        for code in ("/* NOLINT */ /* why */\nint a; /* why */ // NOLINT\n",
                     "/* one\n   two */ // NOLINT\nint a;\n", "/* NOLINT */ /* one\n   two */\nint a;\n",
                     "/* NOLINT\n*/ // why\nint a;\n"):
            with self.subTest(code=code):
                self.assertEqual(left(code, save=True), code)

    def test_a_licence_and_what_a_proof_is_about(self):
        for said in ("Copyright (c) 2020 Somebody", "SPDX-License-Identifier: MIT",
                     "Licensed under the zlib licence", "All rights reserved."):
            code = f"// {said}\n// And the rest of it.\nint a;\n"
            with self.subTest(said=said):
                self.assertEqual(left(code, save=True), code)
                self.assertEqual(left(code), "int a;\n")
        proof = ("// PROVES src/a.cpp: life_after\n// BREAKS src/a.cpp: `a` -> `b`\n"
                 "void prove_it() {\n    // why\n    f();\n}\n")
        self.assertEqual(left(proof, save=True), proof.replace("    // why\n", ""))
        self.assertEqual(left("// WITH a helper it is shorter\nint a;\n", save=True),
                         "// WITH a helper it is shorter\nint a;\n")
        self.assertEqual(left("// It proves nothing\nint a;\n", save=True), "int a;\n")


class TomlTest(unittest.TestCase):

    def test_a_comment_is_one_out_of_a_string(self):
        for before, after in (
                ("# why\na = 1\n", "a = 1\n"),
                ("a = 1 # why\n", "a = 1\n"),
                ('a = "#3DDC84" # why\n', 'a = "#3DDC84"\n'),
                ("a = 'C:\\' # why\n", "a = 'C:\\'\n"),
                ('a = "\\"#" # why\n', 'a = "\\"#"\n'),
                ('a = """\n# in\n\\"""# in\n""" # why\n', 'a = """\n# in\n\\"""# in\n"""\n'),
                ("a = '''\n# in\n''' # why\n", "a = '''\n# in\n'''\n"),
                ('a = """x""""" # why\nb = 1\n', 'a = """x"""""\nb = 1\n'),
                ("a = '''x'''' # why\nb = 1\n", "a = '''x''''\nb = 1\n"),
                ("a = [ # one\n  1, # two\n]\n", "a = [\n  1,\n]\n"),
                ("# x\n\n[a]\n\n# y\nb = 1\n\n# z\n", "[a]\n\nb = 1\n")):
            with self.subTest(before=before):
                self.assertEqual(left(before, "toml"), after)
                self.assertEqual(strip.code_of(before, "toml"), strip.code_of(after, "toml"))

    def test_only_the_frameworks_go_when_it_says_which_they_are(self):
        ours = frozenset(["# What it is.", "#", "# More of it.", "# true or false"])
        self.assertEqual(left(text("""
            # What it is.
            #
            # More of it.
            a = true # true or false

            # 60 for now: the boss stutters.
            #
            # Ask Ana.
            b = 60 # mine
            # What it is.
            #
            # And mine under it.
            c = 1
            """), "toml", True, ours), text("""
            a = true

            # 60 for now: the boss stutters.
            #
            # Ask Ana.
            b = 60 # mine
            # And mine under it.
            c = 1
            """))

        for before, after in (("#\n# mine\na = 1\n", "# mine\na = 1\n"),
                              ("# mine\n#\n# More of it.\na = 1\n", "# mine\na = 1\n"),
                              ("# More of it.  \na = 1 # true or false\t\n", "a = 1\n")):
            with self.subTest(before=before):
                self.assertEqual(left(before, "toml", True, ours), after)

    def test_a_key_somebody_turned_off_is_theirs(self):
        self.assertEqual(left("# Why.\n# vsync = true\nfps = 60\n", "toml", True, frozenset(["# Why."])),
                         "# vsync = true\nfps = 60\n")

    def test_one_that_does_not_parse_is_refused(self):
        with self.assertRaisesRegex(strip.Refused, "not a .toml that can be read"):
            strip.code_of("a = \n", "toml")


class SameCodeTest(unittest.TestCase):
    """The question asked before anything is written."""

    def test_what_makes_it_other_code(self):
        code = "#define M \\ // why\nint a = 1;\nauto s = \"x  y\";\n"
        self.assertEqual(strip.code_of(code, "code"), strip.code_of("// more\n\n" + code + "\n", "code"))
        for other in (code.replace("1", "2"), code.replace("x  y", "x y"), code.replace(" // why", ""),
                      code.replace(";\nauto", "; auto"), code.replace("int a", " int a")):
            with self.subTest(other=other):
                self.assertNotEqual(strip.code_of(code, "code"), strip.code_of(other, "code"))
        self.assertNotEqual(strip.code_of('a = "1"\n', "toml"), strip.code_of("a = 1\n", "toml"))
        # An empty line is nothing, but in a string of several.
        self.assertNotEqual(strip.code_of('auto s = R"(\n\n)";\n', "code"),
                            strip.code_of('auto s = R"(\n)";\n', "code"))


class PutBackTest(unittest.TestCase):
    WHOLE = text("""
        // The player.
        #include <a.h>

        // How fast, in pixels a frame.
        int speed = 3; // 4 was too much

        // Up and down.
        int jump() {
            // The ground first.
            if (!grounded)
                return 0; // no double jump
            return 12;
        }
        // The end.
        """)

    def back(self, *edits):
        now = left(self.WHOLE, save=True)
        for old, new in edits:
            self.assertEqual(now.count(old), 1, old)
            now = now.replace(old, new)
        got, near = strip.put_back(now, self.WHOLE, "code")
        self.assertEqual(strip.code_of(got, "code"), strip.code_of(now, "code"))
        return got, near

    def test_one_nobody_touched_is_the_one_it_was(self):
        self.assertEqual(self.back(), (self.WHOLE, []))

    def test_a_line_that_changed_keeps_what_was_said_of_it(self):
        self.assertEqual(self.back(("speed = 3;", "speed = 5;")),
                         (self.WHOLE.replace("speed = 3;", "speed = 5;"), [4]))

    def test_what_is_new_goes_where_it_was_put(self):
        self.assertEqual(self.back(("int jump() {\n", "int lives = 3;\nint jump() {\n")),
                         (self.WHOLE.replace("// Up", "int lives = 3;\n// Up"), []))
        self.assertEqual(self.back(("    return 12;\n", "    return 12;\n    // Mine.\n")),
                         (self.WHOLE.replace("return 12;\n", "return 12;\n    // Mine.\n"), []))

    def test_a_line_nobody_said_anything_of_is_not_said(self):
        self.assertEqual(self.back(("return 12;", "return 13;")), (self.WHOLE.replace("12", "13"), []))

    def test_a_table_of_lines_that_are_all_the_same(self):
        """difflib takes a line that comes up often for noise, unless it is told not to."""
        whole = "".join(f"0,  // {n}\n" for n in range(300))
        self.assertEqual(strip.put_back("1,\n" + "0,\n" * 300, whole, "code"), ("1,\n" + whole, []))

    def test_a_comment_whose_code_is_gone_comes_back_and_is_said(self):
        got, near = self.back(("    if (!grounded)\n        return 0;\n", ""))
        self.assertEqual(got, self.WHOLE.replace(
            "    if (!grounded)\n        return 0; // no double jump\n", "        // no double jump\n"))
        self.assertEqual(near, [9])
        self.assertEqual(got.split("\n")[near[0] - 1], "    // The ground first.")

    def test_it_goes_beside_the_line_most_like_its_own(self):
        got, near = self.back(("if (!grounded)\n        return 0;", "if (!grounded) return 0;"))
        self.assertIn("    // The ground first.\n        // no double jump\n    if (!grounded) return 0;\n", got)
        self.assertEqual(near, [9])
        got, near = self.back(("return 0;", "play();\n        return 1;\n        stop();"))
        self.assertIn("        play();\n        return 1; // no double jump\n        stop();\n", got)
        self.assertEqual(near, [11])
        self.assertEqual(strip.put_back("jump(99);\njump(11);\n", "jump(10); // up\n", "code"),
                         ("jump(99);\njump(11); // up\n", [1]))
        # As many as there were are the ones there were, whatever they look like.
        self.assertEqual(strip.put_back("int new;\nint z;\nx = beta(1);\ny = alpha(1);\n",
                                        "int z;\nx = alpha(1); // one\ny = beta(1); // two\n", "code"),
                         ("int new;\nint z;\nx = beta(1); // one\ny = alpha(1); // two\n", [3]))
        # One that is like it and is another, which nobody touched, is not where it goes.
        self.assertEqual(strip.put_back("go(1);\nint z;\nx = y;\nreturn;\n",
                                        "go(1);\nint z;\ngo(2); // two\n", "code"),
                         ("go(1);\nint z;\n// two\nx = y;\nreturn;\n", [3]))
        # Two that were beside two lines are never beside one.
        whole = "f(1); // one\nf(2); // two\n"
        self.assertEqual(strip.put_back("f(3);\n", whole, "code"), ("// two\nf(3); // one\n", [1]))

    def test_two_comments_are_never_glued_into_one(self):
        for new in ("int speed = 5; // mine", "// int speed = 3;"):
            with self.subTest(new=new):
                got, near = self.back(("int speed = 3;", new))
                self.assertIn(f"// How fast, in pixels a frame.\n// 4 was too much\n{new}\n", got)
                self.assertEqual(near, [4])

    def test_one_of_several_lines_beside_code_that_changed_stays_whole(self):
        """Half of it beside a new line, and the rest under the next, was a comment over code."""
        whole = "int a; /* one\n   two */\nint b;\n"
        for now, want in (
                ("int c;\nint d;\nint b;\n", "/* one\n   two */\nint c;\nint d;\nint b;\n"),
                ("int c;\nint b;\n", "/* one\n   two */\nint c;\nint b;\n"),
                ("int b;\n", "/* one\n   two */\nint b;\n")):
            with self.subTest(now=now):
                self.assertEqual(strip.put_back(now, whole, "code"), (want, [1]))
        self.assertEqual(strip.put_back("int a;\nint n;\nint b;\n", whole, "code"),
                         ("int a; /* one\n   two */\nint n;\nint b;\n", []))

    def test_a_comment_alone_between_two_declarations_that_changed(self):
        """The empty line `save` leaves in its place is no line of the file: what is beside
        that one was asked for, and it is the end of a comment."""
        whole = "int a;\n/* why\n   why */\nint b;\n"
        self.assertEqual(left(whole, save=True), "int a;\n\nint b;\n")
        for now, want in (("int c;\n", "/* why\n   why */\nint c;\n"),
                          ("", whole[7:-7]),
                          ("int a;\nint b;\n", "int a;\n/* why\n   why */\nint b;\n")):
            with self.subTest(now=now):
                self.assertEqual(strip.put_back(now, whole, "code")[0], want)

    def test_the_last_line_ends_as_it_did(self):
        for whole in ("int a; // why\n// more", "int a;\n// more\n", "// only\n", "// only", "\n", ""):
            with self.subTest(whole=whole):
                self.assertEqual(strip.put_back(left(whole, save=True), whole, "code"), (whole, []))

    def test_a_toml_keeps_what_the_game_wrote_since(self):
        whole = "# Ours.\na = 1 # ours too\n\n# Ours.\nb = 2\n"
        ours = frozenset(["# Ours.", "# ours too"])
        self.assertEqual(left(whole, "toml", True, ours), "a = 1\n\nb = 2\n")
        got, near = strip.put_back("a = 9\n\n# Mine.\nb = 2\nc = 3\n", whole, "toml")
        self.assertEqual((got, near), (whole.replace("a = 1", "a = 9").replace(
            "# Ours.\nb", "# Mine.\n# Ours.\nb") + "c = 3\n", [1]))
        self.assertEqual(strip.put_back("a = 9 # mine\n", "a = 1 # ours\n", "toml"),
                         ("# ours\na = 9 # mine\n", [1]))

    def test_nothing_is_said_of_a_toml_nobody_touched(self):
        """What went is worked out from what is there: a comment that stayed in one place and
        went from another, and the empty lines of a paragraph, were taken for a change."""
        ours = frozenset(["#", "# Ours.", "# CRITICAL: this."])
        for whole, saved in (
                ("# Mine.\n#\n# Mine.\n#\n#\n", "# Mine.\n#\n# Mine.\n"),
                ("# Mine.\n#\n#\n# Mine.\n\n#\nb = 2\n", "# Mine.\n#\n#\n# Mine.\n\nb = 2\n"),
                ("# Mine.\n#\n#\n# Ours.\nb = 2\n", "# Mine.\nb = 2\n"),
                ("# CRITICAL: this.\n# Ours.\na = 1\n\n# Ours.\nb = 2\n",
                 "# CRITICAL: this.\n# Ours.\na = 1\n\nb = 2\n")):
            for theirs in (ours, ours - {"#"}):
                with self.subTest(whole=whole, theirs=theirs):
                    self.assertEqual(left(whole, "toml", True, theirs), saved)
                    self.assertEqual(strip.put_back(saved, whole, "toml"), (whole, []))

    def test_where_a_line_is_after_a_formatter(self):
        before, after = "a\nb\nc\nd\n", "a\nnew\nb\nnew\n  c\nd\n"
        self.assertEqual(strip.same_lines(before, [1, 2, 3, 4], after), [1, 3, 5, 6])
        self.assertEqual(strip.same_lines("a\ngone\nb\n", [2, 3], "b\n"), [2, 1])
        many = "0,\n" * 300
        self.assertEqual(strip.same_lines(many + "x\n", [300], "y\n" + many), [301])


class Project(unittest.TestCase):
    """A small game in a folder of its own."""

    FILES = {
        "rmp.toml": "# Ours.\n[project]\n# Mine.\nname = \"x\" # ours\n",
        "thirdparty/rmp/rmp.toml.txt": "# Ours.\n[project]\nname = \"rmp\" # ours\n",
        "src/main.cpp": "// Mine.\nint main() {\n    return 0; // fine\n}\n",
        "src/rmp/app/app.cpp": "// Theirs.\nint app;\n",
        "src/rmp/app/bare.cpp": "int bare;\n",
        "include/rmp/app.h": "#pragma once\n// Theirs.\nint app();\n",
        "include/rmp/generated/config.h": "// Generated.\n#define A 1\n",
        "tests/game/main_test.cpp": "// Mine.\nint test;\n",
        "thirdparty/lib/lib.h": "// Somebody's.\nint lib;\n",
        "resources/a.txt": "// no\n",
    }

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve() / "game"
        for rel, said in self.FILES.items():
            self.write(rel, said)
        # No formatter unless a test brings one: what it does is its own test's.
        self.use(None)

    def use(self, clang_format):
        real = strip.shutil.which
        patch = mock.patch.object(strip.shutil, "which",
                                  lambda name: clang_format if name == "clang-format" else real(name))
        patch.start()
        self.addCleanup(patch.stop)

    def write(self, rel, said):
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(said if isinstance(said, bytes) else said.encode())
        return path

    def read(self, rel):
        return (self.root / rel).read_bytes().decode()

    def tree(self):
        return {path.relative_to(self.root).as_posix(): path.read_bytes()
                for path in self.root.rglob("*") if path.is_file()}

    def strip(self, *words, here=None):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = strip.main(list(words), self.root, here or self.root)
        self.said = out.getvalue()
        self.erred = err.getvalue()
        return status

    def kept(self, rel):
        return strip.store_of(self.root, rel)


class WhichFilesTest(Project):

    def files(self, *words, write=False, here=None):
        return strip.files_of(list(words), self.root, here or self.root, write)

    def test_a_file_a_folder_and_the_two_with_a_name(self):
        self.assertEqual(self.files("src/main.cpp"), (["src/main.cpp"], True))
        self.assertEqual(self.files("toml"), (["rmp.toml"], True))
        self.assertEqual(self.files("rmp.toml"), (["rmp.toml"], True))
        self.assertEqual(self.files("src/rmp"),
                         (["src/rmp/app/app.cpp", "src/rmp/app/bare.cpp"], False))
        self.assertEqual(self.files("all"), (["src/rmp/app/app.cpp", "src/rmp/app/bare.cpp",
                                              "include/rmp/app.h", "rmp.toml"], False))
        self.assertEqual(self.files("src/main.cpp", "src/main.cpp", "toml"),
                         (["src/main.cpp", "rmp.toml"], False))

    def test_a_path_is_read_from_where_it_is_typed_and_then_from_the_top(self):
        here = self.root / "src"
        self.assertEqual(self.files("main.cpp", here=here)[0], ["src/main.cpp"])
        self.assertEqual(self.files("src/main.cpp", here=here)[0], ["src/main.cpp"])
        self.assertEqual(self.files("..", here=here)[0], self.files(".")[0])

    def test_the_whole_project_is_its_code_and_nothing_vendored_or_built(self):
        self.write("build/debug/x.cpp", "// x\n")
        self.write(".cache/y.h", "// y\n")
        self.write("src/node_modules/z.h", "// z\n")
        (self.root / "src/link.cpp").symlink_to(self.root / "src/main.cpp")
        want = ["include/rmp/app.h", "rmp.toml", "src/main.cpp", "src/rmp/app/app.cpp",
                "src/rmp/app/bare.cpp", "tests/game/main_test.cpp"]
        self.assertEqual(self.files(".")[0], want)
        self.assertEqual(self.files(".", write=True)[0], want)
        # Asked for by its name it can be looked at, and not written in.
        self.assertEqual(self.files("thirdparty/lib")[0], ["thirdparty/lib/lib.h"])
        self.assertEqual(self.files("include/rmp/generated/config.h")[0], ["include/rmp/generated/config.h"])

    def test_the_ones_with_a_name_are_the_projects_wherever_it_is_typed(self):
        self.write("sub/src/rmp/other.cpp", "int other;\n")
        self.write("sub/rmp.toml", "a = 1\n")
        for word in ("all", "toml"):
            self.assertEqual(self.files(word, here=self.root / "sub"), self.files(word))
        self.assertEqual(self.files("rmp.toml", here=self.root / "sub")[0], ["sub/rmp.toml"])

    def test_what_it_refuses_says_why(self):
        outside = self.root.parent / "other.cpp"
        outside.write_text("int a;\n")
        for words, write, said in (
                (["src/none.cpp"], False, "there is no src/none.cpp here"),
                (["n" * 300], False, "there is no n{300} here"),
                (["../other.cpp"], False, "../other.cpp is outside the project"),
                (["resources"], False, "there is no C or C\\+\\+ in resources"),
                (["resources/a.txt"], False, "resources/a.txt is not C, C\\+\\+ or a .toml"),
                (["thirdparty/lib/lib.h"], True, "thirdparty/lib/lib.h is not the game's to change"),
                (["thirdparty/lib"], True, "thirdparty/lib is not the game's to change"),
                (["include/rmp/generated/config.h"], True, "not the game's to change"),
                (["include/rmp/generated"], True, "vendored, or generated")):
            with self.subTest(words=words):
                with self.assertRaisesRegex(strip.Refused, said):
                    self.files(*words, write=write)


class SaveAndBackTest(Project):

    def test_everything_and_everything_again(self):
        before = self.tree()
        self.assertEqual(self.strip("all", "save"), 0)
        self.assertEqual(self.said, text("""
              saved    3 files without comments: 4 lines of them, in thirdparty/rmp/comments/
              as is    1 file with none to take away
              note     include/rmp/ is what your editor shows over a call, and what an agent reads to know how to make one.
                       rmp strip include/rmp back puts it back
            """).replace("\n", "\n  ").rstrip(" ").replace("saved", "  saved", 1))
        self.assertEqual(self.read("src/rmp/app/app.cpp"),
                         "// rmp strip: its comments are in thirdparty/rmp/comments/\nint app;\n")
        self.assertEqual(self.read("rmp.toml"),
                         "# rmp strip: its comments are in thirdparty/rmp/comments/\n"
                         "[project]\n# Mine.\nname = \"x\"\n")
        self.assertEqual(self.read("src/rmp/app/bare.cpp"), "int bare;\n")
        self.assertFalse(self.kept("src/rmp/app/bare.cpp").exists())
        self.assertEqual(self.read("src/main.cpp"), self.FILES["src/main.cpp"])
        kept = self.read("thirdparty/rmp/comments/src/rmp/app/app.cpp.txt")
        self.assertTrue(kept.endswith("\n// Theirs.\nint app;\n"))
        self.assertIn("`rmp strip src/rmp/app/app.cpp back` puts them back", kept)
        self.assertEqual(self.strip("all", "back"), 0)
        self.assertEqual(self.said, "  back     3 files with their comments again\n"
                                    "  as is    1 file rmp strip took nothing from\n")
        self.assertEqual(self.tree(), before)
        self.assertFalse((self.root / strip.STORE).exists())
        self.assertTrue((self.root / "thirdparty/rmp/rmp.toml.txt").exists())

    def test_what_is_not_the_games_is_not_written_in(self):
        before = self.tree()
        for word in ("thirdparty/lib/lib.h", "thirdparty/lib", "include/rmp/generated/config.h"):
            for what in ("save", "back"):
                with self.subTest(word=word, what=what):
                    self.assertEqual(self.strip(word, what), 1)
                    self.assertIn(f"FAIL: {word} is not the game's to change", self.said)
        self.assertEqual(self.tree(), before)

    def test_what_a_tool_reads_is_left_in_the_file(self):
        self.write("src/a.cpp", "// Why.\nint a;  // NOLINT(x)\nint b;  // it is\n")
        self.assertEqual(self.strip("src/a.cpp", "save"), 0)
        self.assertEqual(self.read("src/a.cpp"),
                         "// rmp strip: its comments are in thirdparty/rmp/comments/\n"
                         "int a;  // NOLINT(x)\nint b;\n")
        self.assertEqual(self.strip("src/a.cpp"), 0)
        self.assertNotIn("//", self.said)  # to be read, it goes

    def test_a_file_is_one_and_its_name_is_quoted(self):
        self.write("src/a b.cpp", "// Why.\nint a;\n")
        self.assertEqual(self.strip("src/a b.cpp", "save"), 0)
        self.assertEqual(self.said, "  saved    1 file without comments: 1 line of them, in "
                                    "thirdparty/rmp/comments/\n"
                                    "  note     there is no clang-format here to leave your files as rmp fmt does\n")
        self.assertIn("`rmp strip 'src/a b.cpp' back`", self.read("thirdparty/rmp/comments/src/a b.cpp.txt"))
        self.assertEqual(self.strip("src/a b.cpp", "back"), 0)
        self.assertEqual(self.said, "  back     1 file with its comments again\n")

    def test_twice_is_once(self):
        self.strip("src", "save")
        saved = self.tree()
        self.assertEqual(self.strip("src", "save"), 0)
        self.assertEqual(self.said, "  as is    3 files with none to take away\n")
        self.assertEqual(self.tree(), saved)
        self.strip("src", "back")
        self.assertEqual(self.strip("src", "back"), 0)
        self.assertEqual(self.said, "  as is    3 files rmp strip took nothing from\n")
        self.assertEqual(self.read("src/main.cpp"), self.FILES["src/main.cpp"])

    def test_what_was_written_since_stays_and_a_second_save_takes_it_too(self):
        self.strip("src/main.cpp", "save")
        self.write("src/main.cpp", self.read("src/main.cpp").replace(
            "    return 0;", "    // New.\n    play();\n    return 1;"))
        self.assertEqual(self.strip("src/main.cpp", "save"), 0)
        self.assertEqual(self.read("src/main.cpp").split("\n", 1)[1],
                         "int main() {\n    play();\n    return 1;\n}\n")
        self.assertEqual(self.strip("src/main.cpp", "back"), 0)
        self.assertEqual(self.read("src/main.cpp"), "// Mine.\nint main() {\n    // New.\n    play();\n"
                                                    "    return 1; // fine\n}\n")

    def test_where_the_code_changed_is_said(self):
        self.strip("src", "save")
        self.write("src/main.cpp", self.read("src/main.cpp").replace("int main() {", "int start() {")
                   .replace("return 0;", "return 2;"))
        self.assertEqual(self.strip("src/main.cpp", "back"), 0)
        self.assertEqual(self.said, "  back     1 file with its comments again\n"
                                    "  look     src/main.cpp, line 1: the code changed there since, so "
                                    "read the comment beside it\n")
        self.write("src/main.cpp", self.FILES["src/main.cpp"])
        self.strip("src/main.cpp", "save")
        self.write("src/main.cpp", self.read("src/main.cpp").replace("int main() {", "int start() {\n    f();")
                   .replace("return 0;", "return 2;").replace("f();\n", "f();\n    g();\n    h();\n"))
        self.strip("src/main.cpp", "back")
        self.assertIn("src/main.cpp, line", self.said)

    def test_the_lines_end_as_they_did_and_so_does_the_file(self):
        for name, said in (("crlf.cpp", b"// Why.\r\nint a; // it is\r\n"),
                           ("bom.cpp", b"\xef\xbb\xbf// Why.\nint a;\n"),
                           ("both.cpp", b"\xef\xbb\xbfint a; // why\r\n"),
                           ("open.cpp", b"int a; // why")):
            path = self.write(f"src/{name}", said)
            path.chmod(0o755)
            with self.subTest(name=name):
                self.assertEqual(self.strip(f"src/{name}", "save"), 0)
                saved = path.read_bytes()
                self.assertNotIn(b"hy", saved)
                self.assertEqual(saved.startswith(b"\xef\xbb\xbf// rmp strip"), said.startswith(b"\xef\xbb\xbf"))
                self.assertEqual(saved.count(b"\n"), saved.count(b"\r\n") if b"\r\n" in said else saved.count(b"\n"))
                self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o755)
                copy = self.kept(f"src/{name}")
                self.assertEqual(copy.read_bytes().count(b"\r\n") > 3, b"\r\n" in said)
                self.assertEqual(stat.S_IMODE(copy.stat().st_mode), 0o644)
                self.assertEqual(self.strip(f"src/{name}", "back"), 0)
                self.assertEqual(path.read_bytes(), said)
                self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o755)

    def test_one_it_cannot_do_is_left_and_the_rest_is_done(self):
        self.write("src/latin.cpp", "// Qu\u00e9.\nint a;\n".encode("latin-1"))
        self.write("src/mixed.cpp", b"// Why.\r\nint a;\n")
        self.assertEqual(self.strip("src", "save"), 1)
        self.assertIn("  saved    2 files without comments", self.said)
        self.assertIn("  left     src/latin.cpp: it is not UTF-8\n", self.said)
        self.assertIn("  left     src/mixed.cpp: some of its lines end in CRLF", self.said)
        self.assertTrue(self.said.endswith("FAIL: 2 files left as they were, above\n"))
        self.assertEqual(self.strip("src", "back"), 1)  # latin.cpp is the first of them
        self.assertIn("  back     2 files with their comments again\n", self.said)
        self.assertTrue(self.said.endswith("FAIL: 2 files left as they were, above\n"))
        self.strip("src", "save")
        self.assertEqual(self.strip("src/latin.cpp", "save"), 1)
        self.assertTrue(self.said.endswith("FAIL: 1 file left as it was, above\n"))
        self.assertEqual(self.read("src/mixed.cpp"), "// Why.\r\nint a;\n")

    def test_a_file_whose_code_would_change_is_left(self):
        """The rules above are what makes this never happen; this is for the day one is wrong."""
        before = self.tree()
        real = strip.without
        wrong = lambda *a, **k: real(*a, **k)._replace(lines=[strip.Line(0, "int other;", True)])  # noqa: E731
        with mock.patch.object(strip, "without", wrong):
            self.assertEqual(self.strip("src/main.cpp", "save"), 1)
        self.assertIn("  left     src/main.cpp: without its comments it would be other code\n", self.said)
        self.assertEqual(self.tree(), before)
        self.strip("src/main.cpp", "save")
        self.write("src/main.cpp", self.read("src/main.cpp") + "int more;\n")
        saved = self.tree()
        with mock.patch.object(strip, "put_back", lambda *a: ("int other;\n", [])):
            self.assertEqual(self.strip("src/main.cpp", "back"), 1)
        self.assertIn("  left     src/main.cpp: putting its comments back would change its code\n", self.said)
        self.assertEqual(self.tree(), saved)

    def test_a_file_that_reads_its_own_lines_is_left(self):
        """Without its comments __LINE__ is another number: a static_assert that held does not."""
        for code, at in (("static_assert(__LINE__ == 2);", 2), ("int a;\nint b = __builtin_LINE();", 3),
                         ("auto here = std::source_location::current();", 2),
                         ("log(source_location::current());", 2), ("#if __LINE__ > 1\n#endif", 2),
                         ("#define HERE __LINE__\nint a = HERE;", 3),
                         ("#define B HERE\n#define HERE \\\n  __LINE__\nint a = \\\n  B;", 5)):
            with self.subTest(code=code):
                self.write("src/main.cpp", f"// why\n{code}\n")
                before = self.tree()
                self.assertEqual(self.strip("src/main.cpp", "save"), 1)
                self.assertIn(f"  left     src/main.cpp: its line {at} reads its own number", self.said)
                self.assertEqual(self.tree(), before)
                self.assertEqual(self.strip("src/main.cpp"), 0)  # to look at it changes nothing
                self.assertNotIn("why", self.said)

    def test_and_one_that_does_not_goes(self):
        for code in ("int a; // not __LINE__", 'log("__LINE__");', "int MY__LINE__;", "#include <source_location>",
                     "void log(std::source_location where);",
                     # The line of whoever calls it, or uses it.
                     "void log(std::source_location where = std::source_location::current());",
                     "void log(source_location a = source_location::current ( ) , int b = 1);",
                     "#define HERE __LINE__", "#define LOG(x) log(x, \\\n    __LINE__)\nint HERE_TOO;"):
            with self.subTest(code=code):
                self.write("src/main.cpp", f"// why\n{code}\n")
                self.assertEqual(self.strip("src/main.cpp", "save"), 0, self.said)
                self.assertNotIn("why", self.read("src/main.cpp"))
                self.assertEqual(self.strip("src/main.cpp", "back"), 0)
        # And with no comment to take there is nothing to refuse.
        self.write("src/main.cpp", "static_assert(__LINE__ == 1);\n")
        self.assertEqual(self.strip("src/main.cpp", "save"), 0)

    def test_stopped_half_way_nothing_is_lost(self):
        """The copy is written first: a file that kept its comments, with one, is saved again."""
        before = self.read("src/main.cpp")
        real = strip.write_file

        def stops(path, said, crlf):
            if path.name == "main.cpp":
                raise KeyboardInterrupt
            real(path, said, crlf)
        with mock.patch.object(strip, "write_file", stops), self.assertRaises(KeyboardInterrupt):
            self.strip("src/main.cpp", "save")
        self.assertEqual(self.read("src/main.cpp"), before)
        self.assertTrue(self.kept("src/main.cpp").is_file())
        self.assertEqual(self.strip("src/main.cpp", "save"), 0)
        self.assertEqual(self.strip("src/main.cpp", "back"), 0)
        self.assertEqual(self.read("src/main.cpp"), before)

    def test_a_disk_that_will_not_take_one_is_said_and_the_rest_is_done(self):
        real, before = os.replace, self.tree()

        def replace(made, path):
            if Path(path).name in ("app.cpp", "app.h.txt"):
                raise OSError(28, "No space left on device", made)
            real(made, path)
        with mock.patch.object(strip.os, "replace", replace):
            self.assertEqual(self.strip("all", "save"), 1)
        self.assertIn("  saved    1 file without comments: 2 lines of them", self.said)
        self.assertIn("  left     src/rmp/app/app.cpp: app.cpp cannot be written: No space left on device\n"
                      "  left     include/rmp/app.h: app.h.txt cannot be written: No space left on device\n"
                      "FAIL: 2 files left as they were, above\n", self.said)
        self.assertNotIn("note", self.said)  # include/rmp has its comments
        self.assertEqual(self.read("include/rmp/app.h"), self.FILES["include/rmp/app.h"])
        self.assertEqual(self.strip("all", "save"), 0)
        with mock.patch.object(strip.os, "replace", replace):
            self.assertEqual(self.strip("all", "back"), 1)
        self.assertIn("  back     2 files with their comments again\n", self.said)
        self.assertIn("  left     src/rmp/app/app.cpp: app.cpp cannot be written", self.said)
        self.assertEqual(self.strip("all", "back"), 0)
        self.assertEqual(self.tree(), before)
        with mock.patch.object(strip.os, "replace", replace):
            self.assertEqual(self.strip("src/rmp"), 1)
        self.assertEqual(self.said, "FAIL: app.cpp cannot be written: No space left on device\n")
        self.strip("src/main.cpp", "save")
        with mock.patch.object(strip.Path, "unlink", side_effect=OSError(1, "Not permitted", "it.txt")):
            self.assertEqual(self.strip("src/main.cpp", "back"), 1)
        self.assertEqual(self.said, "FAIL: Not permitted: it.txt\n")

    def test_a_file_half_written_is_not_one(self):
        path = self.write("src/x.cpp", "int a;\n")
        # The other one is beside it: from another disk it would be copied, and not moved.
        real, places = strip.tempfile.mkstemp, []
        with mock.patch.object(strip.tempfile, "mkstemp",
                               lambda **k: places.append(k["dir"]) or real(**k)):
            strip.write_file(path, "int a;\n", False)
        self.assertEqual(places, [path.parent])
        with mock.patch.object(strip.os, "replace", side_effect=OSError(28, "No space left on device")):
            with self.assertRaisesRegex(strip.Refused, "^x.cpp cannot be written: No space left on device$"):
                strip.write_file(path, "int b;\n", False)
        self.assertEqual(path.read_text(), "int a;\n")
        self.assertEqual(sorted(p.name for p in path.parent.iterdir() if p.is_file()), ["main.cpp", "x.cpp"])


class TheCopyTest(Project):
    """The copy of a file, and the first line that names it, when somebody touched them."""

    def setUp(self):
        super().setUp()
        self.strip("src/main.cpp", "save")
        self.saved = self.read("src/main.cpp")
        self.copy = self.kept("src/main.cpp")

    def refused(self, what, *said):
        before = self.tree()
        self.assertEqual(self.strip("src/main.cpp", what), 1)
        for one in said:
            self.assertIn(one, self.said)
        self.assertEqual(self.tree(), before)

    def test_the_copy_is_gone(self):
        self.copy.unlink()
        for what in ("save", "back"):
            self.refused(what, "main.cpp.txt is not there",
                         "git checkout -- thirdparty/rmp/comments/src/main.cpp.txt")

    def test_the_first_line_is_gone(self):
        self.write("src/main.cpp", self.saved.split("\n", 1)[1])
        for what in ("save", "back"):
            self.refused(what, "it does not say on its first line", strip.mark("code"),
                         "delete thirdparty/rmp/comments/src/main.cpp.txt")

    def test_the_file_came_back_by_other_means(self):
        """git checkout of the file alone: the copy is what it was, and there is nothing to do."""
        self.write("src/main.cpp", self.FILES["src/main.cpp"])
        self.assertEqual(self.strip("src/main.cpp", "back"), 0)
        self.assertEqual(self.read("src/main.cpp"), self.FILES["src/main.cpp"])
        self.assertFalse(self.copy.exists())

    def test_the_copy_is_not_one(self):
        self.copy.write_text("// Mine.\nint main() {}\n")
        self.refused("back", "src/main.cpp.txt is not as rmp strip wrote it")

    def test_an_editor_that_adds_a_space_to_the_line_changes_nothing(self):
        self.write("src/main.cpp", self.saved.replace("\n", "  \n", 1))
        self.assertEqual(self.strip("src/main.cpp", "back"), 0)
        self.assertEqual(self.read("src/main.cpp"), self.FILES["src/main.cpp"])

    def test_one_that_cannot_be_read(self):
        with self.assertRaisesRegex(strip.Refused, "^it cannot be read: "):
            strip.read_file(self.root / "src")

    def test_a_conflict_nobody_settled_never_reaches_the_code(self):
        self.copy.write_text(self.copy.read_text() + "<<<<<<< HEAD\nint a;\n=======\n>>>>>>> x\n")
        self.refused("back", "src/main.cpp.txt has a conflict in it that nobody has settled")


class ShapeTest(Project):
    """A formatted file stays formatted. The formatter is one of the test's own, which joins
    a `return` to its `if` and sorts the includes that touch."""

    FORMATTER = """
        #!/usr/bin/env python3
        import re, sys
        text = re.sub(r"(if \\(.*\\))\\n +(return.*;)\\n", r"\\1 \\2\\n", sys.stdin.read())
        text = re.sub(r"(?m)^(.{40,}  )(// \\w+) (.*)$",
                      lambda m: f"{m[1]}{m[2]}\\n{' ' * len(m[1])}// {m[3]}", text)
        def order(found): return "".join(sorted(found.group().splitlines(True)))
        sys.stdout.write(re.sub(r"(?:#include .*\\n)+", order, text))
        """

    def setUp(self):
        super().setUp()
        tool = self.root.parent / "clang-format"
        tool.write_text(text(self.FORMATTER))
        tool.chmod(0o755)
        self.use(str(tool))
        path = mock.patch.dict(os.environ, PATH=f"{tool.parent}{os.pathsep}{os.environ['PATH']}")
        path.start()
        self.addCleanup(path.stop)

    APART = "int f() {\n    if (a) // why\n        return 1;\n    return 2;\n}\n"

    def test_what_the_comment_kept_apart_is_joined_and_comes_back(self):
        self.write("src/f.cpp", self.APART)
        self.strip("src/f.cpp", "save")
        self.assertIn("    if (a) return 1;\n", self.read("src/f.cpp"))
        self.assertNotIn("note", self.said)
        self.strip("src/f.cpp", "back")
        self.assertEqual(self.read("src/f.cpp"), self.APART)

    def test_so_it_is_after_a_change_and_the_line_said_is_where_it_ends_up(self):
        self.write("src/f.cpp", self.APART)
        self.strip("src/f.cpp", "save")
        self.write("src/f.cpp", self.read("src/f.cpp").replace("return 2;", "return 3;"))
        self.assertEqual(self.strip("src/f.cpp", "back"), 0)
        self.assertEqual(self.read("src/f.cpp"),
                         "int f() {\n    // why\n    if (a) return 1;\n    return 3;\n}\n")
        self.assertIn("src/f.cpp, line 2: ", self.said)

    def test_and_so_it_is_when_the_formatter_makes_two_lines_of_one(self):
        self.write("src/f.cpp", "int a = 1;  // one two\nint n;\nint b = 2;  // three\n")
        self.strip("src/f.cpp", "save")
        self.write("src/f.cpp", self.read("src/f.cpp").replace("a = 1;", f"a = {'1 + ' * 9}1;")
                   .replace("b = 2;", "b = 3;"))
        self.assertEqual(self.strip("src/f.cpp", "back"), 0)
        first = f"int a = {'1 + ' * 9}1;  "
        self.assertEqual(self.read("src/f.cpp"),
                         f"{first}// one\n{' ' * len(first)}// two\nint n;\nint b = 3;  // three\n")
        self.assertIn("src/f.cpp, lines 1, 4: ", self.said)

    def test_a_file_nobody_formats_is_not_formatted(self):
        loose = "int f() {\n    if (a)\n        return 1;\n    return 2; // why\n}\n"
        self.write("src/f.cpp", loose)
        self.write("src/rmp/app/app.cpp", self.APART)
        self.write("tests/smoke_test.h", self.APART)
        self.strip("src", "tests/smoke_test.h", "save")
        self.assertIn("    if (a)\n        return 1;\n", self.read("src/f.cpp"))
        self.assertIn("    if (a)\n        return 1;\n", self.read("src/rmp/app/app.cpp"))
        self.assertIn("    if (a)\n        return 1;\n", self.read("tests/smoke_test.h"))

    def test_the_order_of_the_includes_is_never_what_a_comment_kept(self):
        order = "#include <b.h>\n// b.h first: a.h needs its macro.\n#include <a.h>\n"
        self.write("src/f.cpp", order)
        self.assertEqual(self.strip("src/f.cpp", "save"), 0)
        self.assertEqual(self.read("src/f.cpp").split("\n", 1)[1], "#include <b.h>\n#include <a.h>\n")

    def test_one_that_fails_changes_nothing(self):
        self.write("src/f.cpp", self.APART)
        broken = self.root.parent / "clang-format"
        broken.write_text("#!/bin/sh\nexit 3\n")
        self.assertEqual(self.strip("src/f.cpp", "save"), 0)
        self.assertIn("    if (a)\n        return 1;\n", self.read("src/f.cpp"))


class TheTomlsCommentsTest(Project):

    def test_with_nothing_to_say_whose_they_are_it_is_left(self):
        (self.root / strip.TEMPLATE).unlink()
        self.assertEqual(self.strip("toml", "save"), 1)
        self.assertIn("thirdparty/rmp/rmp.toml.txt is not here", self.said)
        self.assertEqual(self.read("rmp.toml"), self.FILES["rmp.toml"])
        self.assertEqual(self.strip("toml"), 0)
        self.assertNotIn("#", self.said)  # to be read, every one goes

    def test_one_that_does_not_parse_is_left(self):
        self.write("rmp.toml", "# Ours.\nname = \n")
        self.assertEqual(self.strip("toml", "save"), 1)
        self.assertIn("  left     rmp.toml: it is not a .toml that can be read", self.said)

    def test_one_that_changed_since_has_each_comment_once(self):
        self.strip("toml", "save")
        self.write("rmp.toml", self.read("rmp.toml").replace('"x"', '"y"'))
        now = self.tree()
        self.assertEqual(self.strip("toml", "save"), 0)
        self.assertEqual(self.read("rmp.toml"), now["rmp.toml"].decode())
        self.assertEqual(self.strip("toml", "back"), 0)
        self.assertEqual(self.read("rmp.toml"), self.FILES["rmp.toml"].replace('"x"', '"y"'))

    def test_what_went_once_goes_again_whatever_a_newer_framework_says(self):
        """rmp update brings the new .toml.txt: the words of the old one were nobody's then,
        and a second save wrote them in the file as if the game had."""
        self.strip("toml", "save")
        saved = self.read("rmp.toml")
        self.write(strip.TEMPLATE, "# Said better.\n[project]\nname = \"rmp\"\n")
        self.assertEqual(self.strip("toml", "save"), 0)
        self.assertEqual(self.said, "  as is    1 file with none to take away\n")
        self.assertEqual(self.read("rmp.toml"), saved)
        self.write("rmp.toml", saved.replace('"x"', '"y"'))
        self.assertEqual(self.strip("toml", "save"), 0)
        self.assertEqual(self.read("rmp.toml"), saved.replace('"x"', '"y"'))
        self.assertEqual(self.strip("toml", "back"), 0)
        self.assertEqual(self.said, "  back     1 file with its comments again\n"
                                    "  look     rmp.toml, line 4: the code changed there since, so "
                                    "read the comment beside it\n")
        self.assertEqual(self.read("rmp.toml"), self.FILES["rmp.toml"].replace('"x"', '"y"'))

    def test_a_newer_framework_that_says_it_otherwise_loses_none(self):
        self.strip("toml", "save")
        self.write(strip.TEMPLATE, "# Said better.\n[project]\nname = \"rmp\"\n")
        self.assertEqual(self.strip("toml", "back"), 0)
        self.assertEqual(self.read("rmp.toml"), self.FILES["rmp.toml"])
        self.strip("toml", "save")
        self.write("rmp.toml", self.read("rmp.toml").replace('"x"', '"y"'))
        self.assertEqual(self.strip("toml", "back"), 0)
        self.assertEqual(self.read("rmp.toml"), self.FILES["rmp.toml"].replace('"x"', '"y"'))


class ToBeReadTest(Project):

    def test_a_file_is_printed_with_its_numbers(self):
        before = self.tree()
        self.assertEqual(self.strip("src/main.cpp"), 0)
        self.assertEqual(self.said, "    2 \u00b7 int main() {\n    3 \u00b7     return 0;\n    4   }\n")
        self.assertEqual(self.strip("toml"), 0)
        self.assertEqual(self.said, "    2 \u00b7 [project]\n    3   # Mine.\n    4 \u00b7 name = \"x\"\n")
        self.assertEqual(self.tree(), before)

    def test_a_folder_is_a_copy_nobody_can_write_in(self):
        before = self.tree()
        self.assertEqual(self.strip("all"), 0)
        self.assertEqual(self.said, "  made     build/strip/: 4 files without 4 lines of comments, "
                                    "to be read in an editor\n")
        made = {rel: said for rel, said in self.tree().items() if rel not in before}
        self.assertEqual(made, {"build/strip/src/rmp/app/app.cpp": b"int app;\n",
                                "build/strip/src/rmp/app/bare.cpp": b"int bare;\n",
                                "build/strip/include/rmp/app.h": b"#pragma once\nint app();\n",
                                "build/strip/rmp.toml": b"[project]\n# Mine.\nname = \"x\"\n"})
        mode = (self.root / "build/strip/src/rmp/app/app.cpp").stat().st_mode
        self.assertEqual(stat.S_IMODE(mode), 0o444)
        # The next one is alone there: two files are a copy too.
        self.assertEqual(self.strip("src/main.cpp", "toml"), 0)
        self.assertEqual(sorted(rel for rel in self.tree() if rel.startswith("build/")),
                         ["build/strip/rmp.toml", "build/strip/src/main.cpp"])
        # And so is a folder with one file in it, whose lines end as they do there.
        self.write("tests/game/main_test.cpp", "// Mine.\r\nint test;\r\n")
        self.assertEqual(self.strip("tests"), 0)
        self.assertEqual({rel: said for rel, said in self.tree().items() if rel.startswith("build/")},
                         {"build/strip/tests/game/main_test.cpp": b"int test;\r\n"})

    def test_the_last_copy_goes_where_a_read_only_file_is_not_to_be_deleted(self):
        """Windows: the file is given its permission back first."""
        self.strip("src")
        real = os.unlink

        def unlink(path, *, dir_fd=None):
            if not os.stat(path, dir_fd=dir_fd).st_mode & stat.S_IWRITE:
                raise PermissionError(13, "Access is denied", path)
            real(path, dir_fd=dir_fd)
        with mock.patch.object(os, "unlink", unlink):
            self.assertEqual(self.strip("tests"), 0)
        self.assertEqual([rel for rel in self.tree() if rel.startswith("build/")],
                         ["build/strip/tests/game/main_test.cpp"])

    def test_one_that_cannot_be_read_is_said(self):
        self.write("src/latin.cpp", "// Qu\u00e9.\n".encode("latin-1"))
        self.assertEqual(self.strip("src"), 1)
        self.assertIn("  made     build/strip/: 3 files", self.said)
        self.assertIn("  left     src/latin.cpp: it is not UTF-8", self.said)
        self.assertEqual(self.strip("src/latin.cpp"), 1)
        self.assertEqual(self.said, "FAIL: it is not UTF-8\n")


class OnATerminalTest(unittest.TestCase):

    class Terminal(io.StringIO):
        def isatty(self):
            return True

    def say(self, said, lines=10, pager=None, colour=""):
        env = {"NO_COLOR": colour, **({"PAGER": pager} if pager is not None else {})}
        ran = []
        with mock.patch.dict(os.environ, env), mock.patch.object(strip.sys, "stdout", self.Terminal()) as out, \
                mock.patch.object(strip.shutil, "get_terminal_size", lambda: os.terminal_size((80, lines))), \
                mock.patch.object(strip.subprocess, "run", lambda argv, **k: ran.append((argv, k))):
            if pager is None:
                os.environ.pop("PAGER", None)
            os.environ.pop("LESS", None)
            strip.say(said)
            painted = strip.paint("x", "31")
        return out.getvalue(), ran, painted

    def test_what_fits_is_printed_and_what_does_not_is_paged(self):
        self.assertEqual(self.say("a\n" * 9)[:2], ("a\n" * 9, []))
        with mock.patch.object(strip.shutil, "which", lambda name: f"/bin/{name}"):
            out, ran, _ = self.say("a\n" * 10)
            self.assertEqual((out, ran[0][0], ran[0][1]["input"], ran[0][1]["env"]["LESS"]),
                             ("", ["less"], "a\n" * 10, "FRX"))
            self.assertEqual(self.say("a\n" * 10, pager="most -s")[1][0][0], ["most", "-s"])
        with mock.patch.object(strip.shutil, "which", lambda name: None):
            self.assertEqual(self.say("a\n" * 10)[:2], ("a\n" * 10, []))

    def test_colours_are_a_terminals_and_can_be_refused(self):
        self.assertEqual(self.say("")[2], "\033[31mx\033[0m")
        self.assertEqual(self.say("", colour="1")[2], "x")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(strip.paint("x", "31"), "x")


class CommandLineTest(Project):

    def test_what_it_cannot_run_says_the_forms(self):
        for words in ([], ["save"], ["back"], ["--all"], ["src", "--save", "save"]):
            with self.subTest(words=words):
                self.assertEqual(self.strip(*words), 2)
                self.assertIn("rmp strip: a file, a folder, toml or all", self.erred)
        for words in (["diff", "x"], ["diff", "1", "2"], ["diff", "save"], ["diff", "-1"]):
            with self.subTest(words=words):
                self.assertEqual(self.strip(*words), 2)
                self.assertIn("rmp strip diff 168 for a pull request", self.erred)

    def test_a_refusal_is_a_sentence_and_one(self):
        self.assertEqual(self.strip("src/none.cpp", "save"), 1)
        self.assertEqual(self.said, "FAIL: there is no src/none.cpp here\n")

    def test_as_a_program(self):
        """Started as rmp starts it, from a folder of the project."""
        got = subprocess.run([sys.executable, str(REPO / "tools" / "strip.py"), "nothing.cpp"],
                             cwd=REPO / "tools", capture_output=True, text=True)
        self.assertEqual((got.returncode, got.stdout), (1, "FAIL: there is no nothing.cpp here\n"))
        got = subprocess.run([sys.executable, str(REPO / "tools" / "strip.py"), "strip_probe", "save"],
                             cwd=REPO / "tools", capture_output=True, text=True)
        self.assertEqual(got.returncode, 1)
        self.assertIn("this is the framework", got.stdout)


class FrameworkTest(Project):
    """In the framework it shows, and never writes."""

    def setUp(self):
        super().setUp()
        self.write(strip.FRAMEWORK_MARKER, "")
        (self.root / strip.TEMPLATE).unlink()

    def test_save_and_back_are_refused_whatever_they_are_asked_for(self):
        before = self.tree()
        for what in ("save", "back"):
            for words in (["all"], ["toml"], ["src/rmp"], ["src/main.cpp"], ["include"], ["."], ["none"]):
                with self.subTest(words=words, what=what):
                    self.assertEqual(self.strip(*words, what), 1)
                    self.assertIn(f"this is the framework, and rmp strip {what} is a game's", self.said)
        self.assertEqual(self.tree(), before)

    def test_and_it_shows(self):
        self.assertEqual(self.strip("src/main.cpp"), 0)
        self.assertNotIn("Mine", self.said)
        # Its .toml is the one every game starts from: there, all it says is the framework's.
        self.assertEqual(self.strip("toml"), 0)
        self.assertNotIn("#", self.said)

    def test_the_words_it_shares_with_rmp(self):
        rmp = load("rmp")
        self.assertEqual(strip.FRAMEWORK_MARKER, rmp.FRAMEWORK_MARKER)
        self.assertEqual(strip.TOML, rmp.TOML)
        self.assertEqual(strip.TEMPLATE, rmp.SHIPPED_TOML)
        self.assertEqual(strip.STORE, rmp.COMMENTS)
        self.assertEqual(strip.NOT_FORMATTED, rmp.FMT_SKIP)
        self.assertEqual(strip.COPIES, "build/strip")
        self.assertIn("strip", rmp.BUILD_DIRS)
        for tool in ("tools/strip.py", "tools/cpp_text.py"):
            self.assertEqual(rmp.classify(tool)[0], "include")

    def test_every_file_of_ours_goes_and_comes_back(self):
        ours = strip.framework_comments(REPO)
        files, _one = strip.files_of(["all", "src"], REPO, REPO, False)
        self.assertGreater(len(files), 90)
        taken = 0
        for rel in files:
            with self.subTest(file=rel):
                whole, kind = strip.read_file(REPO / rel).text, strip.kind_of(rel)
                framework = ours if kind == "toml" else None
                saved = strip.without(whole, kind, True, framework)
                self.assertEqual(strip.code_of(saved.text(), kind), strip.code_of(whole, kind))
                self.assertEqual(strip.put_back(saved.text(), whole, kind), (whole, []))
                taken += saved.gone
        self.assertGreater(taken, 10000)


class DiffTest(unittest.TestCase):
    """rmp strip diff, over a repository of its own with an origin."""

    BEFORE = {"src/a.cpp": "// Why.\nint a = 1;\n// More.\nint b = 2; // it is\nint c = 3;\n",
              "src/said.cpp": "// Old.\nint s;\n", "src/gone.cpp": "// Why.\nint gone;\n",
              "src/old_name.cpp": "// Why.\nint moved = 1;\nint with = 2;\nint a_body = 3;\n",
              "notes.md": "# Notes\n\nOne.\n", "art.bin": b"\0\1"}

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.origin = Path(folder.name).resolve() / "origin.git"
        self.root = Path(folder.name).resolve() / "game"
        self.env = dict(os.environ, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_SYSTEM=os.devnull,
                        GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t", GIT_COMMITTER_NAME="t",
                        GIT_COMMITTER_EMAIL="t@t")
        patch = mock.patch.dict(os.environ, self.env)
        patch.start()
        self.addCleanup(patch.stop)
        subprocess.run(["git", "init", "-q", "--bare", "-b", "main", str(self.origin)], check=True)
        subprocess.run(["git", "init", "-q", "-b", "main", str(self.root)], check=True)
        self.git("remote", "add", "origin", str(self.origin))
        self.commit("before", **{})
        self.git("push", "-q", "origin", "main")
        self.git("fetch", "-q", "origin")

    def git(self, *argv):
        got = subprocess.run(["git", "-C", str(self.root), *argv], capture_output=True, text=True)
        self.assertEqual(got.returncode, 0, got.stderr)
        return got.stdout.strip()

    def commit(self, message, files=None):
        for rel, said in (self.BEFORE if files is None else files).items():
            path = self.root / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            if said is None:
                path.unlink()
            else:
                path.write_bytes(said if isinstance(said, bytes) else said.encode())
        self.git("add", "-A")
        self.git("commit", "-q", "-m", message)
        return self.git("rev-parse", "HEAD")

    def diff(self, *words, status=0):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            self.assertEqual(strip.main(["diff", *words], self.root, self.root), status, out.getvalue())
        return out.getvalue()

    CHANGE = {"src/a.cpp": "// Why it is.\nint a = 1;\n// More.\nint b = 5; // it is\nint c = 3;\nint d; // new\n",
              "src/said.cpp": "// New.\n\nint s;\n", "src/gone.cpp": None,
              "src/new.cpp": "// Why.\n\nint n;\n", "notes.md": "# Notes\n\nTwo.\n", "art.bin": b"\0\2",
              "src/old_name.cpp": None,
              "src/new_name.cpp": "// Why.\nint moved = 1;\nint with = 2;\nint a_body = 4;\n"}
    WANT = text("""
        == art.bin
              not text

        == notes.md
            1   # Notes
            2
            3 - One.
            3 + Two.

        == src/a.cpp
            2   int a = 1;
            4 - int b = 2;
            4 + int b = 5;
            5   int c = 3;
            6 + int d;

        == src/gone.cpp (gone)
            2 - int gone;

        == src/new.cpp (new)
            3 + int n;

        == src/new_name.cpp (was src/old_name.cpp)
            2   int moved = 1;
            3   int with = 2;
            4 - int a_body = 3;
            4 + int a_body = 4;

        only comments, empty lines or line ends changed in 1 file:
          src/said.cpp

        """)

    def test_a_branch_committed_or_not(self):
        self.assertEqual(self.diff(), "nothing changed\n")
        self.git("checkout", "-q", "-b", "work")
        self.commit("change", self.CHANGE)
        self.assertEqual(self.diff(), self.WANT)
        # What main got since is not this branch's.
        self.git("checkout", "-q", "main")
        self.commit("main goes on", {"src/other.cpp": "int o;\n"})
        self.git("push", "-q", "origin", "main")
        self.git("checkout", "-q", "work")
        self.git("fetch", "-q", "origin")
        self.assertEqual(self.diff(), self.WANT)
        (self.root / "src/loose.cpp").write_text("// Why.\nint loose;\n")
        (self.root / "src/a.cpp").write_text(self.CHANGE["src/a.cpp"].replace("int c = 3;", "int c = 4;"))
        got = self.diff()
        self.assertIn("== src/loose.cpp (new, and not in git yet)\n    2 + int loose;\n", got)
        self.assertIn("    5 + int c = 4;\n", got)

    def pull(self, number, files):
        self.git("checkout", "-q", "-b", f"pull-{number}", "main")
        head = self.commit("change", files)
        self.git("push", "-q", "origin", f"{head}:refs/pull/{number}/head")
        self.git("checkout", "-q", "main")
        return head

    def test_a_pull_request_open_merged_or_squashed(self):
        head = self.pull(7, self.CHANGE)
        self.git("branch", "-q", "-D", "pull-7")
        self.assertEqual(self.diff("7"), self.WANT)
        self.assertEqual(self.diff("#7"), self.WANT)
        self.commit("main goes on", {"src/other.cpp": "int o;\n"})
        self.git("push", "-q", "origin", "main")
        self.assertEqual(self.diff("7"), self.WANT)
        self.git("merge", "-q", "--no-ff", "-m", "Merge pull request #7", head)
        self.commit("and on", {"src/other.cpp": "int o2;\n"})
        self.git("push", "-q", "origin", "main")
        self.assertEqual(self.diff("7"), self.WANT)
        # This checkout does not have to know: an old main, on another branch.
        self.git("update-ref", "refs/remotes/origin/main", "HEAD~2")
        self.git("checkout", "-q", "--detach", "HEAD~2")
        self.assertEqual(self.diff("7"), self.WANT)

    def test_what_this_checkout_does_not_know_of_main_is_not_the_pull_requests(self):
        self.commit("main goes on", {"src/other.cpp": "int o;\n"})
        self.git("push", "-q", "origin", "main")
        self.pull(14, {"src/a.cpp": self.CHANGE["src/a.cpp"]})
        self.git("update-ref", "refs/remotes/origin/main", "HEAD~1")
        self.git("checkout", "-q", "--detach", "HEAD~1")
        got = self.diff("14")
        self.assertIn("== src/a.cpp\n", got)
        self.assertNotIn("other.cpp", got)

    def test_one_that_came_in_through_another(self):
        """It was merged in the branch of a second one, and that one in main."""
        first = self.pull(11, {"src/a.cpp": self.CHANGE["src/a.cpp"]})
        self.git("checkout", "-q", "-b", "second", "main")
        self.commit("its own", {"src/other.cpp": "int o;\n"})
        self.git("merge", "-q", "--no-ff", "-m", "Merge pull request #11", first)
        second = self.commit("more of its own", {"src/other.cpp": "int o2;\n"})
        self.git("push", "-q", "origin", f"{second}:refs/pull/12/head")
        self.git("checkout", "-q", "main")
        self.git("merge", "-q", "--no-ff", "-m", "Merge pull request #12", second)
        self.git("push", "-q", "origin", "main")
        got = self.diff("11")
        self.assertIn("    4 + int b = 5;\n", got)
        self.assertNotIn("other.cpp", got)
        got = self.diff("12")
        self.assertIn("    4 + int b = 5;\n", got)
        self.assertIn("    1 + int o2;\n", got)

    def test_one_that_main_simply_moved_to(self):
        """Nothing in git says where it began, and that is not that it changed nothing."""
        head = self.pull(13, {"src/a.cpp": self.CHANGE["src/a.cpp"]})
        self.git("merge", "-q", "--ff-only", head)
        self.git("push", "-q", "origin", "main")
        self.assertEqual(self.diff("13", status=1),
                         "FAIL: pull request 13 is in origin/main already, and no merge says which "
                         "commits were its own\n")

    def test_a_squashed_one_and_gitlabs(self):
        head = self.pull(8, {"src/a.cpp": self.CHANGE["src/a.cpp"]})
        self.git("merge", "-q", "--squash", head)
        self.git("commit", "-q", "-m", "Squashed (#8)")
        self.git("push", "-q", "origin", "main", f"{head}:refs/merge-requests/9/head")
        for number in ("8", "9"):
            self.assertIn("    4 - int b = 2;\n    4 + int b = 5;\n", self.diff(number))

    def test_what_strip_itself_did_is_a_line(self):
        self.git("checkout", "-q", "-b", "work")
        self.commit("strip", {"src/a.cpp": left(self.BEFORE["src/a.cpp"], save=True),
                              f"{strip.STORE}src/a.cpp.txt": "x\n", f"{strip.STORE}src/b.cpp.txt": "y\n"})
        self.assertEqual(self.diff(), text("""
            only comments, empty lines or line ends changed in 1 file:
              src/a.cpp

            and 2 files of thirdparty/rmp/comments/

            """))

    def test_two_places_of_a_file_are_apart(self):
        lines = [f"int v{n};" for n in range(30)]
        self.commit("long", {"src/long.cpp": "\n".join(lines) + "\n"})
        self.git("push", "-q", "origin", "main")
        self.git("fetch", "-q", "origin")
        lines[2], lines[25] = "int first;", "int second;"
        (self.root / "src/long.cpp").write_text("\n".join(lines) + "\n")
        got = self.diff()
        self.assertEqual(got.count("      ...\n"), 1)
        self.assertIn("    3 - int v2;\n    3 + int first;\n", got)
        self.assertIn("   26 - int v25;\n   26 + int second;\n", got)

    def test_whatever_this_machines_git_is_told(self):
        told = {"diff.renames": "false", "diff.suppressBlankEmpty": "true", "diff.noprefix": "true",
                "diff.context": "0", "diff.external": "false", "color.ui": "always",
                "core.quotePath": "true", "status.relativePaths": "true"}
        env = {"GIT_CONFIG_COUNT": str(len(told))}
        for n, (key, value) in enumerate(told.items()):
            env |= {f"GIT_CONFIG_KEY_{n}": key, f"GIT_CONFIG_VALUE_{n}": value}
        self.git("checkout", "-q", "-b", "work")
        self.commit("change", self.CHANGE)
        with mock.patch.dict(os.environ, env):
            self.assertEqual(self.diff(), self.WANT)

    def test_a_game_inside_a_bigger_repository(self):
        self.commit("a game in it", {"games/one/src/x.cpp": "// Why.\nint x;\n", ".gitignore": "build/\n"})
        self.git("push", "-q", "origin", "main")
        self.git("fetch", "-q", "origin")
        self.root /= "games/one"
        for rel, said in (("src/x.cpp", "// Why.\nint x2;\n"), ("src/y \u00e9.cpp", "// Why.\nint y;\n"),
                          ("build/z.cpp", "int z;\n")):
            (self.root / rel).parent.mkdir(exist_ok=True)
            (self.root / rel).write_text(said)
        self.assertEqual(self.diff(), text("""
            == games/one/src/x.cpp
                2 - int x;
                2 + int x2;

            == games/one/src/y \u00e9.cpp (new, and not in git yet)
                2 + int y;

            """))

    def test_what_is_not_text_and_what_changes_but_its_text(self):
        self.git("checkout", "-q", "-b", "work")
        self.git("config", "core.autocrlf", "false")
        (self.root / "src/gone.cpp").chmod(0o755)
        self.commit("change", {"art.bin": "now it is\n", "notes.md": b"\0", "src/said.cpp": "// Old.\r\nint s;\r\n",
                               "src/a.cpp": self.CHANGE["src/a.cpp"].replace("\n", "\r\n")})
        self.assertEqual(self.diff(), text("""
            == art.bin
                  not text

            == notes.md
                  not text

            == src/a.cpp
                2   int a = 1;
                4 - int b = 2;
                4 + int b = 5;
                5   int c = 3;
                6 + int d;

            == src/gone.cpp (only its mode)

            only comments, empty lines or line ends changed in 1 file:
              src/said.cpp

            """))

    def test_colours(self):
        self.git("checkout", "-q", "-b", "work")
        self.commit("change", {"src/a.cpp": self.CHANGE["src/a.cpp"], "art.bin": b"\0\2"})
        with mock.patch.object(strip, "colours_on", lambda: True):
            self.assertEqual(self.diff(), text("""
                \033[1m== art.bin\033[0m
                      not text

                \033[1m== src/a.cpp\033[0m
                    2   int a = 1;
                \033[31m    4 - int b = 2;\033[0m
                \033[32m    4 + int b = 5;\033[0m
                    5   int c = 3;
                \033[32m    6 + int d;\033[0m

                """))

    def test_an_answer_of_git_nobody_knows_is_a_sentence(self):
        self.git("checkout", "-q", "-b", "work")
        self.commit("change", {"src/a.cpp": self.CHANGE["src/a.cpp"]})
        real, answers = subprocess.run, {}

        def run(argv, **k):
            got = next((said for word, said in answers.items() if word in argv), None)
            return real(argv, **k) if got is None else subprocess.CompletedProcess(argv, 0, got, b"")
        with mock.patch.object(strip.subprocess, "run", run):
            for word, said in (("--raw", b"M src/a.cpp"), ("--raw", b"M\0src/a.cpp\0"),
                               ("--raw", b":100644 100644 a b M\0"), ("--raw", b":100644 100644 a b R\0src/a.cpp\0"),
                               ("--no-index", b"\n\n\n\n@@ -9 +1 @@\n-x\n"), ("--no-index", b"\n\n\n\n@@ -1 +9 @@\n+x\n"),
                               ("--no-index", b"\n\n\n\n@@ -1 +9 @@\n x\n")):
                with self.subTest(word=word, said=said):
                    answers.clear()
                    answers[word] = said if said.endswith(b"\n") or said.endswith(b"\0") else said + b"\0"
                    self.assertEqual(self.diff(status=1), "FAIL: git answered what rmp strip cannot read\n")
            answers.clear()
            answers["--raw"] = b":100644 100644 a b M\0src/none.cpp\0"
            self.assertEqual(self.diff(status=1),
                             "FAIL: src/none.cpp cannot be read: No such file or directory\n")

    def test_git_is_never_waited_for_and_what_it_says_is_said(self):
        with self.assertRaisesRegex(strip.Refused, "^git nothing failed:\ngit: 'nothing' is not a git command"):
            strip.git(self.root, "nothing", "here")
        asked = {}

        def run(argv, **said):
            asked.update(said)
            return subprocess.CompletedProcess(argv, 0, b"", b"")
        with mock.patch.object(strip.subprocess, "run", run):
            strip.git(self.root, "fetch")
        self.assertEqual((asked["env"], asked["stdin"]),
                         (dict(os.environ, GIT_TERMINAL_PROMPT="0"), subprocess.DEVNULL))

    def test_which_branch_is_main(self):
        self.assertEqual(strip.main_branch(self.root), "origin/main")
        self.git("push", "-q", "origin", "main:trunk")
        self.git("symbolic-ref", "refs/remotes/origin/HEAD", "refs/remotes/origin/trunk")
        self.git("fetch", "-q", "origin")
        self.assertEqual(strip.main_branch(self.root), "origin/trunk")
        self.git("symbolic-ref", "-d", "refs/remotes/origin/HEAD")
        for ref in ("main", "trunk"):
            self.git("update-ref", "-d", f"refs/remotes/origin/{ref}")
        self.assertEqual(strip.main_branch(self.root), "main")
        self.git("branch", "-q", "-m", "main", "mine")
        self.assertIn("FAIL: there is no main or master", self.diff(status=1))
        self.git("branch", "-q", "master")
        self.assertEqual(strip.main_branch(self.root), "master")
        self.git("update-ref", "refs/remotes/origin/master", "HEAD")
        self.assertEqual(strip.main_branch(self.root), "origin/master")

    def test_what_it_cannot_compare(self):
        self.pull(3, {"src/a.cpp": self.CHANGE["src/a.cpp"]})
        self.assertIn("int b = 5;", self.diff("3"))
        # What an earlier one fetched is not the answer to another.
        self.assertIn("FAIL: origin has no pull request 99", self.diff("99", status=1))
        self.git("checkout", "-q", "--orphan", "alone")
        self.git("commit", "-q", "-m", "alone")
        self.assertIn("FAIL: this branch and origin/main have no commit in common", self.diff(status=1))
        self.git("push", "-q", "origin", "HEAD:refs/pull/5/head")
        self.assertIn("FAIL: pull request 5 and origin/main have no commit in common",
                      self.diff("5", status=1))
        nowhere = self.root.parent / "empty"
        nowhere.mkdir()
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(strip.main(["diff"], nowhere, nowhere), 1)
        self.assertEqual(out.getvalue(), "FAIL: this is not a git repository with a commit in it\n")

    def test_a_link_and_a_submodule_are_not_read_as_files(self):
        self.git("checkout", "-q", "-b", "work")
        (self.root / "link.cpp").symlink_to("src/a.cpp")
        self.git("update-index", "--add", "--cacheinfo", f"160000,{self.git('rev-parse', 'HEAD')},vendored")
        (self.root / "vendored").mkdir()
        self.git("add", "link.cpp")
        self.git("commit", "-q", "-m", "two")
        self.assertEqual(self.diff(), "== link.cpp (new)\n\n== vendored (new)\n\n")
        self.git("branch", "-q", "-f", "main", "work")
        self.git("push", "-q", "origin", "main")
        self.git("fetch", "-q", "origin")
        self.git("update-index", "--cacheinfo", f"160000,{self.git('rev-parse', 'HEAD')},vendored")
        self.git("commit", "-q", "-m", "it moves")
        self.assertEqual(self.diff(), "== vendored (a submodule, at another commit)\n\n")


if __name__ == "__main__":
    unittest.main()
