"""tools/badges.py: what the README says of the tests and the proofs, held to where it comes from."""

import contextlib
import io
import re
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from tools import badges, prove, prove_ikos

PROOF = """\
// PROVES src/rmp/a.cpp: one, two
// PROVES include/rmp/a.h: one
// BREAKS src/rmp/a.cpp: `x` -> `y`
void prove_a_thing_holds() {}
"""
LISTED = """\
# a comment
a: a thing holds | intervals | asked of sums | claims 1 of 1 | sees 1
    src/rmp/a.cpp: one, three (2)
    src/rmp/b.cpp: one
"""


MEASURED = {"lines": 94, "mcdc": 67, "functions": 40}
BUDGET = "linux-x64-glibc  elf  1501880  494999  # measured at 87458da\nmacos macho 9 -\n"
CPP_TESTS = """\
#include <doctest.h>
    TEST_CASE("one") {}
TEST_CASE_FIXTURE(Fixture, "two") {}
// TEST_CASE("not this one") {}
const char *text = "TEST_CASE(";
"""
CODE = """\
// a comment
#pragma once

/* and one
   of two lines */ int a = 1; // beside it
const char *b = "// not a comment";
"""


class BadgesTestCase(unittest.TestCase):
    """A repository in small: five tests of the framework, six lines of code, two examples
    and a budget."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = root = Path(tmp.name)
        self.readme, self.measured = root / "README.md", root / "tools" / "badges.txt"
        self.pictures = root / ".github" / "img" / "badges"
        self.proofs, self.list = root / "tests" / "prove", root / "tests" / "prove" / "ikos.txt"
        self.budget = root / "tools" / "size_budget.txt"
        for file, text in (
                ("tests/prove/a.cpp", PROOF), ("tests/prove/ikos.txt", LISTED),
                ("tests/a_test.cpp", CPP_TESTS), ("tests/fixtures/deep/b.cpp", CPP_TESTS),
                ("tests/e2e/games/pong.e2e", ""), ("tests/fuzz/value.cpp", ""),
                ("tests/fuzz/replay_main.cpp", ""), ("tests/a_test.py", "def test_a(): pass\n"),
                ("src/rmp/a.cpp", CODE), ("include/rmp/a.h", CODE),
                ("include/rmp/generated/config.h", CODE), ("src/main.cpp", CODE),
                ("examples/games/01_pong/src/main.cpp", CODE),
                ("examples/games/01_pong/src/scenes/a.cpp", CODE),
                ("examples/scenes/01_stack/src/main.cpp", CODE), ("tools/size_budget.txt", BUDGET)):
            (root / file).parent.mkdir(parents=True, exist_ok=True)
            (root / file).write_text(text)
        self.has()
        self.readme.write_text("# RMP \U0001f4d6\n\n[one](of ours)\n"
                               f"{badges.BEGIN}\n{badges.END}\n\nWords.\n",
                               encoding="utf-8")
        for where, name, value in ((badges, "REPO", root), (badges, "README", self.readme),
                                   (badges, "MEASURED", self.measured),
                                   (badges, "PICTURES", self.pictures),
                                   (prove, "PROOFS", self.proofs), (prove_ikos, "LIST", self.list)):
            patched = mock.patch.object(where, name, value)
            patched.start()
            self.addCleanup(patched.stop)

    def has(self, **numbers: int):
        """What tools/badges.txt says: today's, but for these."""
        self.measured.write_text(badges.written(
            MEASURED | {"tests": 5, "code": 6} | numbers))

    def run_it(self, *argv: str) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = badges.main(list(argv))
        return code, out.getvalue()

    def written(self) -> list[str]:
        text = self.readme.read_text(encoding="utf-8")
        return text[text.index(badges.BEGIN):text.index(badges.END)].splitlines()[1:]

    def refuses(self, said: str):
        before = self.readme.read_text(), self.measured.is_file() and self.measured.read_text()
        for verb in ("check", "write"):
            code, out = self.run_it(verb)
            self.assertEqual(code, 1, out)
            self.assertIn(said, out)
        self.assertEqual((self.readme.read_text(),
                          self.measured.is_file() and self.measured.read_text()), before)


class CountTest(BadgesTestCase):
    def test_what_is_a_test_of_the_framework(self):
        # Two TEST_CASEs, a proof, a game played from a script and a fuzz target.
        self.assertEqual(badges.tests(), 5)
        (self.root / "tests/property").mkdir()
        (self.root / "tests/property/a_prop.cpp").write_text('TEST_CASE("three") {}\n')
        (self.root / "tests/a.h").write_text('TEST_CASE("four") {}\n')
        self.assertEqual(badges.tests(), 7)

    def test_what_is_a_line_of_code(self):
        self.assertEqual(badges.code_lines(CODE), 3)
        self.assertEqual(badges.code_lines(""), 0)
        self.assertEqual(badges.code_lines("a\n  // b\n\t\nc // d\n/* e */\nf"), 3)
        self.assertEqual(badges.code_lines('R"(\n// in a text\n)";\n'), 3)
        self.assertEqual(badges.code(), 6)  # src/rmp and include/rmp, and nothing generated

    def test_an_example_is_a_folder_with_a_main(self):
        self.assertEqual(badges.examples(), 2)


class WriteTest(BadgesTestCase):
    def test_it_writes_them_and_nothing_else(self):
        self.assertEqual(self.run_it("write")[0], 0)
        base = ".github/img/badges/"
        site = "https://omardev29.github.io/rmp-docs/"
        docs = site + "framework/testing.html"
        self.assertEqual(self.written(), [
            f"[![5 framework tests]({base}framework-tests.svg)]({docs}#at-a-glance)",
            f"[![Lines the tests run: 94 %]({base}line-coverage.svg)]({docs}#coverage)",
            f"[![MC/DC: 67 % of the conditions]({base}mc-dc.svg)]({docs}#mcdc)",
            "", *[b if isinstance(b, str) else b.markdown() for b in badges.analysis()],
            f"[![Proved by ESBMC: 3 functions]({base}proved-by-esbmc.svg)]({docs}#proofs)",
            f"[![Proved by IKOS: 3 functions]({base}proved-by-ikos.svg)]({docs}#any-size)",
            "",
            f"[![0.0k lines of code, with no comment and no empty line]({base}lines-of-code.svg)](src/rmp)",
            f"[![The demo game packed for Linux x64: 494 KB]({base}demo-game-linux-x64.svg)]"
            f"({site}framework/security.html#sizes)",
            f"[![2 examples]({base}examples.svg)]({site}examples/index.html)"])
        said = {p.name: re.search("<title>(.*)</title>", p.read_text())[1] for p in self.pictures.iterdir()}
        self.assertEqual(said, {
            "licence.svg": "licence: MIT", "framework-tests.svg": "framework tests: 5",
            "line-coverage.svg": "line coverage: 94%", "mc-dc.svg": "MC/DC: 67%",
            # three functions of 40 are 7.5 %, and it is rounded down
            "proved-by-esbmc.svg": "proved by ESBMC: 7% of the functions (3)",
            "proved-by-ikos.svg": "proved by IKOS: 7% of the functions (3)",
            "lines-of-code.svg": "lines of code: 0.0k", "examples.svg": "examples: 2",
            "demo-game-linux-x64.svg": "demo game, Linux x64: 494 KB",
            **{b.file: f"{b.label}: {b.message}" for b in badges.analysis() if isinstance(b, badges.Badge)}})
        text = self.readme.read_text(encoding="utf-8")
        self.assertTrue(text.startswith(f"# RMP \U0001f4d6\n\n[one](of ours)\n{badges.BEGIN}\n"))
        self.assertTrue(text.endswith(f"{badges.END}\n\nWords.\n"))

    def test_an_analyzer_that_waits_says_so_and_then_how_it_went(self):
        page = "https://github.com/omardev29/rmp/actions/workflows/pvs-studio.yml?query=branch%3Amain"
        with mock.patch.object(badges.analyzers, "NOT_YET", {"PVS-Studio": "its licence"}):
            said = badges.analysis()
        self.assertEqual(len(said), 5)
        self.assertEqual(said[2], ("PVS-Studio waits for its licence", "PVS-Studio", "waits for its licence",
                                   page, "lightgrey"))
        workflow = "https://github.com/omardev29/rmp/actions/workflows/sonarqube.yml"
        self.assertEqual(said[3], f"[![SonarQube]({workflow}/badge.svg?branch=main)]"
                                  f"({workflow}?query=branch%3Amain)")
        self.assertEqual(said[4].message, "ASan, UBSan, TSan, Valgrind, GWP-ASan")

    def test_big_numbers(self):
        numbers = MEASURED | {"tests": 1798, "code": 30399}
        said = {b.label: b.message for b in badges.lines(numbers, 3, 3, 500_000, 7) if not isinstance(b, str)}
        for label, message in (("framework tests", "1,798"), ("lines of code", "30.3k"),
                               ("demo game, Linux x64", "500 KB"), ("examples", "7")):
            self.assertEqual(said[label], message)

    def test_it_counts_what_can_be_counted_here(self):
        """The measured ones stay: only the coverage job has those."""
        self.has(tests=77, code=99)
        self.assertEqual(self.run_it("write")[0], 0)
        now = badges.read_numbers(self.measured.read_text())
        self.assertEqual(now, (MEASURED | {"tests": 5, "code": 6}, []))
        self.measured.write_text(badges.written(MEASURED))  # as a first --update leaves it
        self.assertEqual(self.run_it("write")[0], 0)
        self.assertEqual(badges.read_numbers(self.measured.read_text()), now)

    def test_written_twice_is_the_same_and_checks(self):
        self.assertEqual(self.run_it("check")[0], 1)
        self.assertIn("wrote", self.run_it("write")[1])
        once = self.readme.read_text(), self.measured.read_text()
        self.assertEqual(self.run_it("write"), (0, "  ok    the README's badges\n"))
        self.assertEqual((self.readme.read_text(), self.measured.read_text()), once)
        self.assertEqual(self.run_it("check"), (0, "  ok    the README's badges\n"))

    def test_a_picture(self):
        """Whole: what it says, twice, for the shadow, and to whoever does not see it."""
        self.assertEqual(badges.Badge("alt", "a & b", "9%", "here", "lightgrey").svg(), """\
<svg xmlns="http://www.w3.org/2000/svg" width="67" height="20" role="img" aria-label="a &amp; b: 9%">\
<title>a &amp; b: 9%</title>
<clipPath id="r"><rect width="67" height="20" rx="3"/></clipPath>
<g clip-path="url(#r)"><rect width="39" height="20" fill="#555"/>\
<rect x="39" width="28" height="20" fill="#9f9f9f"/></g>
<g text-anchor="middle" font-family="Verdana,DejaVu Sans,sans-serif" font-size="11">\
<text x="19.5" y="15" fill="#010101" fill-opacity=".3" textLength="29">a &amp; b</text>\
<text x="19.5" y="14" fill="#fff" textLength="29">a &amp; b</text>\
<text x="53.0" y="15" fill="#010101" fill-opacity=".3" textLength="18">9%</text>\
<text x="53.0" y="14" fill="#fff" textLength="18">9%</text></g></svg>
""")

    def test_how_long_a_text_is(self):
        """Verdana's and DejaVu Sans's, the widest letters and the thinnest: within a pixel of theirs."""
        for text, long in (("framework tests", 90), ("1,826", 32), ("8% of the functions (168)", 141),
                           ("ASan, UBSan, TSan, Valgrind", 158), ("", 0), ("W", 11), ("i", 3), ("\u00e9", 7)):
            with self.subTest(text=text):
                self.assertEqual(badges.width(text), long)

    def test_a_picture_nobody_asks_for_any_more_goes(self):
        self.assertEqual(self.run_it("write")[0], 0)
        (self.pictures / "old.svg").write_text("<svg/>")
        self.assertEqual(self.run_it("check")[0], 1)
        self.assertIn("wrote", self.run_it("write")[1])
        self.assertFalse((self.pictures / "old.svg").exists())
        self.assertEqual(self.run_it("check")[0], 0)


class CheckTest(BadgesTestCase):
    def setUp(self):
        super().setUp()
        self.run_it("write")

    def stale(self, said: str = "the README's badges are not today's numbers"):
        before = self.readme.read_text(), self.measured.read_text()
        code, out = self.run_it("check")
        self.assertEqual(code, 1, out)
        self.assertIn(said, out)
        self.assertIn("python3 tools/badges.py write", out)
        self.assertEqual((self.readme.read_text(), self.measured.read_text()), before)

    def test_each_number_that_moves_is_told(self):
        for number in ({"lines": 95}, {"mcdc": 68}, {"functions": 30}):
            with self.subTest(number=number):
                self.has(**number)
                self.stale()
        self.has()
        for file, text in ((self.proofs / "a.cpp", PROOF.replace("one, two", "one")),
                           (self.list, LISTED + "    src/rmp/c.cpp: four\n"),
                           (self.budget, BUDGET.replace("494999", "495000")),
                           (self.root / "examples/ui/01_menu/src/main.cpp", "")):
            with self.subTest(file=file):
                was = file.read_text() if file.is_file() else None
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text(text)
                self.stale()
                file.unlink() if was is None else file.write_text(was)
                self.assertEqual(self.run_it("check")[0], 0)

    def test_a_number_written_by_hand_is_told(self):
        for file, said, other in ((self.pictures / "mc-dc.svg", "67%", "99%"),
                                  (self.readme, "MC/DC: 67 %", "MC/DC: 99 %")):
            with self.subTest(file=file.name):
                text = file.read_text(encoding="utf-8")
                self.assertIn(said, text)
                file.write_text(text.replace(said, other), encoding="utf-8")
                self.stale()
                file.write_text(text, encoding="utf-8")
        (self.pictures / "mc-dc.svg").unlink()
        self.stale()

    def test_a_count_may_be_a_little_behind_and_never_ahead(self):
        """Or a test in one pull request would touch the README's line of every other."""
        now = {"tests": 100, "code": 100}
        with mock.patch.object(badges, "COUNT", {key: lambda n=n: n for key, n in now.items()}):
            for key, says in (("tests", "tests of the framework"), ("code", "lines of code")):
                with self.subTest(key=key):
                    self.has(**now | {key: 99})
                    self.assertNotIn("tools/badges.txt", self.run_it("check")[1])
                    self.has(**now | {key: 98})
                    self.stale(f"tools/badges.txt says 98 {says}, and there are 100\n")
                    self.has(**now | {key: 101})
                    if key == "code":  # more is not better
                        self.assertNotIn("tools/badges.txt", self.run_it("check")[1])
                        self.has(**now | {key: 102})
                        self.stale("tools/badges.txt says 102 lines of code, and there are 100\n")
                    else:
                        self.stale(f"tools/badges.txt says 101 {says}, and there are 100: the README "
                                   "would say more than there is")

    def test_a_count_that_is_not_there(self):
        self.measured.write_text(badges.written(MEASURED | {"code": 6}))
        self.stale("tools/badges.txt has no `tests`")


class RefusesTest(BadgesTestCase):
    def test_no_measure_or_one_that_is_not(self):
        good = badges.written(MEASURED)
        for text, said in ((good.replace("functions        40", ""), "has no `functions`"),
                           (good.replace("mcdc             67", ""), "has no `mcdc`"),
                           (good.replace("lines            94", ""), "has no `lines`"),
                           ("mcdc 67\nfunctions many\n", ":2: not a line of it: `functions many`"),
                           ("mcdc 67\nmcdc 68\nfunctions 40\n", ":2: not a line of it: `mcdc 68`"),
                           ("stars 94\nmcdc 67\n", ":1: not a line of it: `stars 94`"),
                           (good.replace("67", "101"), "`mcdc` is of 100"),
                           (good.replace("94", "101"), "`lines` is of 100"),
                           (good.replace("40", "0"), "`functions` is not none")):
            with self.subTest(text=text[-90:]):
                self.measured.write_text(text)
                self.refuses(said)
        self.measured.unlink()
        self.refuses("there is no tools/badges.txt")

    def test_a_budget_with_no_size_of_it(self):
        for text, said in (("macos macho 9 -\n", "has no packed size of linux-x64-glibc"),
                           (BUDGET.replace("494999", "-"), "has no packed size of linux-x64-glibc"),
                           ("three words here\n", "tools/size_budget.txt cannot be read")):
            with self.subTest(text=text):
                self.budget.write_text(text)
                self.refuses(said)
        self.budget.unlink()
        self.refuses("tools/size_budget.txt cannot be read")

    def test_a_proof_or_a_list_that_cannot_be_read(self):
        (self.proofs / "a.cpp").write_text(PROOF.replace("// BREAKS ", "// "))
        self.refuses("prove_a_thing_holds has no BREAKS line")
        (self.proofs / "a.cpp").write_text(PROOF)
        self.list.write_text("not a line of it\n")
        self.refuses("ikos.txt")

    def test_a_readme_without_its_place(self):
        whole = self.readme.read_text()
        for text in (whole.replace(badges.BEGIN, ""), whole.replace(badges.END, ""),
                     whole + badges.BEGIN, f"{badges.END}\n{badges.BEGIN}\n"):
            with self.subTest(text=text):
                self.readme.write_text(text)
                self.refuses("README.md has not one")

    def test_more_proved_than_there_are(self):
        self.has(functions=2)
        self.refuses("3 functions are proved and tools/badges.txt says that there are 2")

    def test_a_list_that_is_not_one(self):
        self.list.write_text("a proof with no columns\n")
        self.refuses("not a proof as --update writes one")

    def test_any_other_word(self):
        for argv in ((), ("update",), ("check", "write")):
            code, out = self.run_it(*argv)
            self.assertEqual(code, 1)
            self.assertIn("usage: badges.py check | write", out)


class ThisRepositoryTest(unittest.TestCase):
    def test_the_readme_says_todays_numbers(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = badges.main(["check"])
        self.assertEqual(code, 0, out.getvalue())


if __name__ == "__main__":
    unittest.main()
