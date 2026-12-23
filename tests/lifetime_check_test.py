#!/usr/bin/env python3
"""tools/lifetime_check.py and the flags it reads the samples with, each seen
failing on what it is for: an attribute that is not there, one that is on the
wrong thing, a mark that lies, a sample that does not compile.

    python3 -m unittest discover -s tests -p lifetime_check_test.py
"""

import importlib.util
import io
import os
import re
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

REPO = Path(__file__).resolve().parent.parent
CONFIG = "include/rmp/config.h"


def load(name: str):
    spec = importlib.util.spec_from_file_location(name, REPO / "tools" / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


lint_debt = load("lint_debt")
check = load("lifetime_check")
CLANG = os.environ.get("CLANG", "clang++")


class FlagsByVersionTest(unittest.TestCase):
    """The compiler's version is read first, and it is asked only about what a
    compiler of that version has (Omar, 2026-12-22)."""

    def test_each_version_gets_its_own_flags(self):
        self.assertEqual(lint_debt.lifetime_flags(0), [])
        self.assertEqual(lint_debt.lifetime_flags(21), [])
        self.assertEqual(lint_debt.lifetime_flags(22),
                         ["-Xclang", "-fexperimental-lifetime-safety",
                          "-Wexperimental-lifetime-safety"])
        for later in (23, 24, 30):
            with self.subTest(clang=later):
                self.assertEqual(lint_debt.lifetime_flags(later),
                                 ["-Wlifetime-safety", "-Wno-lifetime-safety-invalidation"])

    def test_the_build_asks_for_the_same(self):
        """CMakeLists.txt has the flags a second time, in CMake's own words."""
        text = (REPO / "CMakeLists.txt").read_text()
        block = text[text.index("# Lifetimes (Omar"):text.index("function(rmp_apply_warnings")]
        for major in (22, 23):
            with self.subTest(clang=major):
                self.assertRegex(
                    block, rf"(?s)VERSION_GREATER_EQUAL {major}\)\s+set\(_analysis "
                    + re.escape(" ".join(lint_debt.lifetime_flags(major))) + r"\)")


@unittest.skipIf(shutil.which(CLANG) is None, "no clang++: the build image has one, and CI runs this")
class SamplesTest(unittest.TestCase):
    """The check run on a copy of the framework's headers with one thing wrong
    in them. With the clang++ on PATH alone: clang-tidy reads the same files in
    the same way, and every copy would be read twice."""

    @classmethod
    def setUpClass(cls):
        cls.major = check.clang_major(CLANG)
        check.pointer_check.write_the_config()  # what the copies below are copied from

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory(prefix="rmp-lifetimes-")
        self.addCleanup(self._tmp.cleanup)
        self.include = Path(self._tmp.name) / "include"
        shutil.copytree(REPO / "include", self.include)

    def edit(self, header: str, old: str, new: str, count: int = 1):
        path = self.include / "rmp" / header
        text = path.read_text()
        self.assertEqual(text.count(old), count, f"{header}: {old!r}")
        path.write_text(text.replace(old, new))

    def run_check(self, env=None, which=None):
        find = shutil.which
        which = which or (lambda name: None if name == "clang-tidy" else find(name))
        out = io.StringIO()
        env = {"RMP_REQUIRE_CLANG": "0", **(env or {})}
        with mock.patch.dict(os.environ, env), redirect_stdout(out), \
                mock.patch.object(check.shutil, "which", which):
            code = check.main(["--include", str(self.include)])
        return code, out.getvalue()

    def line_of(self, function: str) -> int:
        """The line of mistakes.cpp marked in that function."""
        lines = (check.SAMPLES / "mistakes.cpp").read_text().splitlines()
        start = next(i for i, text in enumerate(lines) if f" {function}(" in text or
                     f"&{function}(" in text)
        return next(i for i in range(start, len(lines)) if check.MARK.search(lines[i])) + 1

    def test_the_headers_as_they_are_pass(self):
        code, out = self.run_check()
        self.assertEqual(code, 0, out)
        self.assertRegex(out, r"ok    clang\+\+ \d+: \d+ mistake\(s\) reported")

    def test_with_no_attribute_nothing_is_seen(self):
        """The state of the framework before 2026-12-22, which this is for."""
        self.edit("config.h", "#if __has_cpp_attribute(clang::lifetimebound)", "#if 0")
        code, out = self.run_check()
        self.assertEqual(code, 1, out)
        for function in ("the_name_of_a_texture_nobody_holds", "a_key_of_a_save_that_is_gone",
                         "the_path_of_a_local_walker"):
            with self.subTest(function=function):
                self.assertIn(f"mistakes.cpp:{self.line_of(function)}: not reported", out)
        self.assertNotIn("right.cpp", out)

    def test_one_attribute_left_off_is_one_mistake_not_seen(self):
        self.edit("save.h", "std::string_view key(int index) const RMP_LIFETIMEBOUND;",
                  "std::string_view key(int index) const;")
        code, out = self.run_check()
        self.assertEqual(code, 1, out)
        self.assertIn(f"mistakes.cpp:{self.line_of('a_key_of_a_save_that_is_gone')}: not reported",
                      out)
        self.assertNotIn(f"mistakes.cpp:{self.line_of('a_text_of_a_save_that_is_gone')}:", out)

    def test_an_attribute_on_the_wrong_thing_is_a_false_alarm(self):
        """What a Value::Ref reads points into the save, not into the Ref, and
        save.h says so: the attribute there calls correct code wrong."""
        self.edit("save.h",
                  'as_string(std::string_view fallback RMP_LIFETIMEBOUND_VIEW = "") const {',
                  'as_string(std::string_view fallback RMP_LIFETIMEBOUND_VIEW = "") const '
                  "RMP_LIFETIMEBOUND {")
        code, out = self.run_check()
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"right\.cpp:\d+: a false alarm, ")

    def test_a_header_that_does_not_compile_is_not_a_pass(self):
        """An error leaves part of the analysis out."""
        self.edit("text.h", "#pragma once", "#pragma once\nint broken(")
        code, out = self.run_check()
        self.assertEqual(code, 1, out)
        self.assertIn("a sample does not compile, so it was not analysed", out)

    def test_a_mistake_reported_against_its_mark_fails(self):
        """The file stays true: the day a Clang sees an UNSEEN one, or an older
        one than its mark says, the mark is corrected."""
        text = (check.SAMPLES / "mistakes.cpp").read_text()
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("mistakes.cpp", "right.cpp"):
                shutil.copy2(check.SAMPLES / name, tmp)
            Path(tmp, "mistakes.cpp").write_text(
                re.sub(r"(load_game\(\)\.key\(0\);) // SEEN \d+", r"\1 // UNSEEN nobody", text))
            with mock.patch.object(check, "SAMPLES", Path(tmp)):
                code, out = self.run_check()
        self.assertEqual(code, 1, out)
        self.assertIn("reported, and its mark says it is not", out)

    def test_without_clang_it_says_so_and_ci_fails(self):
        def nothing(name):
            return None

        code, out = self.run_check(which=nothing)
        self.assertEqual(code, 0, out)
        self.assertIn("  skip  no ", out)
        code, out = self.run_check({"RMP_REQUIRE_CLANG": "1"}, nothing)
        self.assertEqual(code, 1, out)

    def test_ci_needs_clang_tidy_too(self):
        """In the image it is the one with the newest Clang inside."""
        code, out = self.run_check({"RMP_REQUIRE_CLANG": "1"})
        self.assertEqual(code, 1, out)
        self.assertIn("no clang-tidy, and RMP_REQUIRE_CLANG=1", out)


class MarksTest(unittest.TestCase):
    def test_a_mark_is_seen_n_or_unseen_why(self):
        found, problems = check.marks("a(); // SEEN 18\nb(); // UNSEEN it is through a proxy\n"
                                      "// SEEN n in a comment is no mark\nc();\n")
        self.assertEqual(found, {1: 18, 2: None})
        self.assertEqual(problems, [])

    def test_any_other_is_a_problem(self):
        for line in ("a(); // SEEN", "a(); // UNSEEN", "a(); // SEEN soon", "a(); // seen? SEEN"):
            with self.subTest(line=line):
                found, problems = check.marks(line + "\n")
                self.assertEqual(found, {})
                self.assertEqual(len(problems), 1)

    def test_a_file_with_no_mark_asked_for_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("mistakes.cpp", "right.cpp"):
                Path(tmp, name).write_text("int f() { return 0; }\n")
            with mock.patch.object(check, "SAMPLES", Path(tmp)):
                failures = check.judge("stand-in", 99, lambda f, i: ["true"], REPO / "include")
        self.assertEqual(len(failures), 1)
        self.assertIn("has no mark", failures[0])


if __name__ == "__main__":
    unittest.main()
