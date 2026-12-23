#!/usr/bin/env python3
"""tools/prove.py (`rmp test prove`): what it reads off the proofs, what it makes of an
answer, and every way a proof can be no proof -- with a stand-in for ESBMC, so this runs
anywhere. The proofs themselves run where ESBMC is: the CI job `prove`.

    python3 -m unittest discover -s tests -p prove_test.py
"""

import contextlib
import importlib.util
import io
import os
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock

REPO = Path(__file__).resolve().parent.parent


def load():
    spec = importlib.util.spec_from_file_location("tools.prove", REPO / "tools" / "prove.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules["tools.prove"] = module
    spec.loader.exec_module(module)
    return module


prove = load()


class Tree(unittest.TestCase):
    """A framework of one file with one function, and one proof of it."""

    SOURCE = "int half(int n) {\n    if (n < 0) return 0;\n    return n / 2;\n}\n"
    PROOF = """\
        // PROVES src/rmp/app/half.cpp: half
        // WITH TEXT 4 UNWIND 6
        // BREAKS src/rmp/app/half.cpp: `if (n < 0) return 0;` -> ``
        void prove_a_half_is_no_less_than_nothing() {
            RMP_HOLDS(half(any<int>()) >= 0, "a half");
        }
        """

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="rmp-prove-test-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for folder in ("src/rmp/app", "include/rmp", "tests/prove", "tools", "thirdparty"):
            (self.root / folder).mkdir(parents=True)
        self.write("src/rmp/app/half.cpp", self.SOURCE)
        self.write("tests/prove/half.cpp", textwrap.dedent(self.PROOF))
        self.write("tests/prove/not_proved.txt", "# none\n")
        # The raylib of the proofs is written by the real tool from the real header.
        for name in ("tools/raylib_check.py", "thirdparty/raylib"):
            (self.root / name).symlink_to(REPO / name)
        self.esbmc = self.root / "esbmc"
        for name, value in (("REPO", self.root), ("PROOFS", self.root / "tests/prove"),
                            ("NOT_PROVED", self.root / "tests/prove/not_proved.txt"), ("LIMIT", 20)):
            patch = mock.patch.object(prove, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.answers('if grep -q "n < 0" "$source"; then proved; else refuted; fi')

    def write(self, path, text):
        (self.root / path).write_text(text)

    def answers(self, how):
        """An esbmc that finds the half.cpp its -I leads to first, as a compiler would."""
        self.esbmc.write_text(textwrap.dedent("""\
            #!/bin/bash
            printf '%s\\n' "$@" >> "$0.asked"
            source=; next=
            for a in "$@"; do
                [ "$next" = -I ] && [ -z "$source" ] && [ -f "$a/rmp/app/half.cpp" ] && source="$a/rmp/app/half.cpp"
                next=$a
            done
            proved() { echo "VERIFICATION SUCCESSFUL"; exit 0; }
            refuted() { echo "  FAILED       [half.assertion.1]   line 5  a half"; echo "VERIFICATION FAILED"; exit 1; }
            """) + how + "\n")
        self.esbmc.chmod(0o755)

    def run_it(self, *argv, **env):
        out = io.StringIO()
        with mock.patch.dict(os.environ, {"ESBMC": str(self.esbmc), **env}), \
                contextlib.redirect_stdout(out):
            code = prove.main(list(argv))
        return code, out.getvalue()

    def assert_fails(self, *parts, argv=()):
        code, out = self.run_it(*argv)
        self.assertEqual(code, 1, out)
        for part in parts:
            self.assertIn(part, out)


class AnswersTest(Tree):
    def test_a_proof_holds_on_both_widths_and_not_of_broken_code(self):
        code, out = self.run_it()
        self.assertEqual(code, 0, out)
        self.assertIn("1 proof(s) about 1 function(s) of 1 file(s)", out)
        self.assertIn("half: a half is no less than nothing [64 bits", out)
        self.assertIn("[32 bits", out)
        self.assertIn("not of `nothing`", out)
        self.assertIn("3 question(s)", out)
        asked = (self.root / "esbmc.asked").read_text()
        self.assertIn("--32", asked)
        self.assertIn("RMP_STD_TEXT=4", asked)
        self.assertIn("--unwind\n6\n", asked)
        self.assertIn("--overflow-check", asked)

    def test_a_counterexample_fails_and_is_shown(self):
        self.answers("refuted")
        self.assert_fails("is not so: FAILED [half.assertion.1] line 5 a half")

    def test_a_proof_that_holds_of_broken_code_says_nothing(self):
        """Its RMP_GIVEN()s contradict each other, or it claims what is always so."""
        self.answers("proved")
        self.assert_fails("holds of broken code too: src/rmp/app/half.cpp with `` for `if (n < 0) return 0;`")

    def test_a_header_is_broken_where_the_code_beside_it_looks(self):
        """half.cpp's #include "half_internal.h" is the one next to half.cpp, whatever -I says:
        with the broken header alone in a folder of its own, half.cpp read the good one, and
        two proofs said they held of broken code that nobody had compiled."""
        self.write("src/rmp/app/half_internal.h", self.SOURCE.replace("half", "halved"))
        self.write("src/rmp/app/half.cpp",
                   '#include "half_internal.h"\nint half(int n) {\n    return halved(n);\n}\n')
        self.write("tests/prove/half.cpp", textwrap.dedent(self.PROOF).replace(
            "// PROVES src/rmp/app/half.cpp: half",
            "// PROVES src/rmp/app/half.cpp: half\n// PROVES src/rmp/app/half_internal.h: halved").replace(
            "BREAKS src/rmp/app/half.cpp", "BREAKS src/rmp/app/half_internal.h"))
        self.answers('if grep -q "n < 0" "$(dirname "$source")/half_internal.h"; '
                     'then proved; else refuted; fi')
        code, out = self.run_it()
        self.assertEqual(code, 0, out)
        self.assertIn("not of `nothing`", out)

    def test_no_answer_is_not_a_proof(self):
        for how, said in (("echo 'ERROR: PARSING ERROR'; exit 6", "PARSING ERROR"),
                          ("echo 'VERIFICATION UNKNOWN'; exit 0", "was not proved"),
                          ("echo 'VERIFICATION SUCCESSFUL'; exit 1", "was not proved"),
                          ("kill -9 $$", "was not proved")):
            with self.subTest(how=how):
                self.answers(how)
                self.assert_fails(said)

    def test_an_answer_that_never_comes(self):
        self.answers("exec sleep 30")
        with mock.patch.object(prove, "LIMIT", 0.2):
            self.assert_fails("no answer in 0.2 s")

    def test_code_a_proof_does_not_see(self):
        """To ESBMC a function with no body does nothing, and says so in a warning."""
        self.answers("echo 'WARNING: no body for function rmp::save_it#*1C.#'; "
                     'if grep -q "n < 0" "$source"; then proved; else refuted; fi')
        self.assert_fails("it went through rmp::save_it() without its code")
        self.answers("echo 'WARNING: no body for function report_once#*1v#'; "
                     'if grep -q "n < 0" "$source"; then proved; else refuted; fi')
        self.assertEqual(self.run_it()[0], 0)

    def test_no_esbmc_here(self):
        self.esbmc.unlink()
        code, out = self.run_it()
        self.assertEqual(code, 0, out)
        self.assertIn("skip  no ", out)
        code, out = self.run_it(RMP_REQUIRE_ESBMC="1")
        self.assertEqual(code, 1, out)

    def test_one_part_of_the_questions(self):
        seen = []
        for i in range(2):
            code, out = self.run_it("--shard", f"{i}/2")
            self.assertEqual(code, 0, out)
            seen += [line for line in out.splitlines() if " bits, " in line]
        self.assertEqual(len(seen), 3, seen)
        self.assert_fails("--shard 2/2", argv=("--shard", "2/2"))

    def test_one_by_its_name(self):
        self.assertEqual(self.run_it("half")[0], 0)
        self.assertEqual(self.run_it("prove_a_half_is_no_less_than_nothing")[0], 0)
        # As a line of it names one, which is what is there to copy.
        self.assertEqual(self.run_it("half: a half is no less than nothing")[0], 0)
        self.assert_fails("no proof called whole", argv=("whole",))


class ListTest(Tree):
    """The comments and the list are held to the code, with no ESBMC."""

    def says(self, *parts):
        self.assert_fails(*parts, argv=("check",))

    def test_a_file_no_proof_is_about(self):
        self.write("src/rmp/app/other.cpp", "int other() { return 1; }\n")
        self.says("src/rmp/app/other.cpp: no proof is about it, and tests/prove/not_proved.txt")
        self.write("tests/prove/not_proved.txt", "src/rmp/app/other.cpp -- there is one of it\n")
        self.assertEqual(self.run_it("check")[0], 0)

    def test_a_file_of_declarations_needs_none(self):
        self.write("include/rmp/half.h", "// half() { } is in half.cpp\nint half(int n);\nstruct Half { int n; };\n")
        self.assertEqual(self.run_it("check")[0], 0)

    def test_the_list_only_shrinks(self):
        self.write("tests/prove/not_proved.txt", "src/rmp/app/half.cpp -- too hard\n")
        self.says("src/rmp/app/half.cpp has a proof now: its line goes")
        self.write("tests/prove/not_proved.txt", "src/rmp/app/gone.cpp -- too hard\n")
        self.says("src/rmp/app/gone.cpp is not a file of the framework")
        self.write("tests/prove/not_proved.txt", "src/rmp/app/half.cpp\n")
        self.says("`file -- why`")

    def test_a_refactor_that_leaves_a_proof_behind(self):
        self.write("src/rmp/app/half.cpp", self.SOURCE.replace("half(", "halved("))
        self.says("src/rmp/app/half.cpp has no half")
        self.write("src/rmp/app/half.cpp", self.SOURCE.replace("n < 0", "0 > n"))
        self.says("`if (n < 0) return 0;` is there 0 times")
        self.write("src/rmp/app/half.cpp", self.SOURCE + "// if (n < 0) return 0;\n")
        self.says("is there 2 times")
        (self.root / "src/rmp/app/half.cpp").unlink()
        self.says("PROVES src/rmp/app/half.cpp, which is not there")

    def test_a_proof_that_does_not_say(self):
        for gone, said in (("// BREAKS", "has no BREAKS line: a proof nobody has seen fail"),
                           ("// PROVES", "has no PROVES line above it")):
            with self.subTest(gone=gone):
                kept = [x for x in textwrap.dedent(self.PROOF).splitlines() if not x.startswith(gone)]
                self.write("tests/prove/half.cpp", "\n".join(kept) + "\n")
                self.says(said)
        for line in ("// WITH TEXT", "// WITH SIZE 4", "// WITH TEXT four"):
            with self.subTest(line=line):
                self.write("tests/prove/half.cpp",
                           textwrap.dedent(self.PROOF).replace("// WITH TEXT 4 UNWIND 6", line))
                self.says("WITH takes TEXT, ITEMS and UNWIND, each with a number")
        self.write("tests/prove/half.cpp", textwrap.dedent(self.PROOF).replace("` -> ``", ""))
        self.says("BREAKS is `// BREAKS file: `old` -> `new``")
        self.write("tests/prove/half.cpp", "int nothing;\n")
        self.says("no `void prove_...() {` in it")


class RealProofsTest(unittest.TestCase):
    def test_the_comments_and_the_list_are_true(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(prove.main(["check"]), 0, out.getvalue())

    def test_every_check_esbmc_has_for_what_is_undefined_is_on(self):
        for option in ("--overflow-check", "--ub-shift-check"):
            self.assertIn(option, prove.OPTIONS)
        for option in ("--no-bounds-check", "--no-pointer-check", "--no-div-by-zero-check",
                       "--no-unwinding-assertions", "--no-assertions"):
            self.assertNotIn(option, prove.OPTIONS)


if __name__ == "__main__":
    unittest.main()
