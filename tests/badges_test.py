"""tools/badges.py: what the README says of the tests and the proofs, held to where it comes from."""

import contextlib
import io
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


class BadgesTestCase(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.readme, self.measured = root / "README.md", root / "badges.txt"
        self.proofs, self.list = root / "prove", root / "ikos.txt"
        self.proofs.mkdir()
        (self.proofs / "a.cpp").write_text(PROOF)
        self.list.write_text(LISTED)
        self.measured.write_text(badges.written(67, 40))
        self.readme.write_text(f"# RMP\n\n[one](of ours)\n{badges.BEGIN}\n{badges.END}\n\nWords.\n")
        for where, name, value in ((badges, "README", self.readme), (badges, "MEASURED", self.measured),
                                   (prove, "PROOFS", self.proofs), (prove_ikos, "LIST", self.list)):
            patched = mock.patch.object(where, name, value)
            patched.start()
            self.addCleanup(patched.stop)

    def run_it(self, *argv: str) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = badges.main(list(argv))
        return code, out.getvalue()

    def written(self) -> list[str]:
        text = self.readme.read_text()
        return text[text.index(badges.BEGIN):text.index(badges.END)].splitlines()[1:]

    def refuses(self, said: str):
        before = self.readme.read_text()
        for verb in ("check", "write"):
            code, out = self.run_it(verb)
            self.assertEqual(code, 1, out)
            self.assertIn(said, out)
        self.assertEqual(self.readme.read_text(), before)


class WriteTest(BadgesTestCase):
    def test_it_writes_the_three_and_nothing_else(self):
        self.assertEqual(self.run_it("write")[0], 0)
        base = "https://img.shields.io/badge/"
        docs = "https://omardev29.github.io/rmp-docs/framework/testing.html"
        self.assertEqual(self.written(), [
            f"[![MC/DC: 67 % of the conditions]({base}MC%2FDC-67%25-blue)]({docs}#mcdc)",
            # three functions of 40 are 7.5 %, and it is rounded down
            f"[![Proved by ESBMC: 3 functions]({base}proved%20by%20ESBMC-"
            f"7%25%20of%20the%20functions%20%283%29-blue)]({docs}#proofs)",
            f"[![Proved by IKOS: 3 functions]({base}proved%20by%20IKOS-"
            f"7%25%20of%20the%20functions%20%283%29-blue)]({docs}#any-size)"])
        text = self.readme.read_text()
        self.assertTrue(text.startswith(f"# RMP\n\n[one](of ours)\n{badges.BEGIN}\n"))
        self.assertTrue(text.endswith(f"{badges.END}\n\nWords.\n"))

    def test_written_twice_is_the_same_and_checks(self):
        self.run_it("write")
        once = self.readme.read_text()
        self.assertEqual(self.run_it("write")[0], 0)
        self.assertEqual(self.readme.read_text(), once)
        code, out = self.run_it("check")
        self.assertEqual(code, 0, out)
        self.assertIn("MC/DC 67 %, and of 40 functions 3 proved by ESBMC and 3 by IKOS", out)

    def test_a_dash_and_an_underscore_are_themselves(self):
        self.assertIn("/badge/a--b-c__d-blue", badges.badge("alt", "a-b", "c_d", "here"))


class CheckTest(BadgesTestCase):
    def setUp(self):
        super().setUp()
        self.run_it("write")

    def stale(self, said: str):
        code, out = self.run_it("check")
        self.assertEqual(code, 1, out)
        self.assertIn(said, out)
        self.assertIn("python3 tools/badges.py write", out)

    def test_each_number_that_moves_is_told(self):
        self.measured.write_text(badges.written(68, 40))
        self.stale("MC/DC 68 %")
        self.measured.write_text(badges.written(67, 30))
        self.stale("of 30 functions")
        self.measured.write_text(badges.written(67, 40))
        (self.proofs / "a.cpp").write_text(PROOF.replace("one, two", "one"))
        self.stale("2 proved by ESBMC")
        (self.proofs / "a.cpp").write_text(PROOF)
        self.list.write_text(LISTED + "    src/rmp/c.cpp: four\n")
        self.stale("4 by IKOS")

    def test_a_number_written_by_hand_is_told(self):
        text = self.readme.read_text()
        self.readme.write_text(text.replace("MC%2FDC-67%25", "MC%2FDC-99%25"))
        self.stale("MC/DC 67 %")

    def test_it_changes_nothing(self):
        self.measured.write_text(badges.written(68, 40))
        before = self.readme.read_text()
        self.run_it("check")
        self.assertEqual(self.readme.read_text(), before)


class RefusesTest(BadgesTestCase):
    def test_no_measure_or_one_that_is_not(self):
        for text, said in (("mcdc 67\n", "has no `functions`"), ("functions 40\n", "has no `mcdc`"),
                           ("mcdc 67\nfunctions many\n", ":2: not a line of it: `functions many`"),
                           ("mcdc 67\nmcdc 68\nfunctions 40\n", ":2: not a line of it: `mcdc 68`"),
                           ("lines 94\nmcdc 67\nfunctions 40\n", ":1: not a line of it: `lines 94`"),
                           ("mcdc 101\nfunctions 40\n", "`mcdc` is of 100"),
                           ("mcdc 67\nfunctions 0\n", "`functions` is not none")):
            with self.subTest(text=text):
                self.measured.write_text(text)
                self.refuses(said)
        self.measured.unlink()
        self.refuses("there is no tools/badges.txt")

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
        self.measured.write_text(badges.written(67, 2))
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
