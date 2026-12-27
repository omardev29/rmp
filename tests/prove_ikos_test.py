#!/usr/bin/env python3
"""tools/prove_ikos.py (`rmp test ikos`): what it reads off the proofs and the list, what it
makes of IKOS's results, and every way a "safe" can be of nothing -- with results written here in
place of IKOS's, so this runs anywhere. The proofs themselves run where IKOS is: the CI job
`ikos`.

    python3 -m unittest discover -s tests -p prove_ikos_test.py
"""

import contextlib
import importlib.util
import io
import json
import os
import re
import sqlite3
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock

REPO = Path(__file__).resolve().parent.parent


def load():
    spec = importlib.util.spec_from_file_location("tools.prove_ikos", REPO / "tools" / "prove_ikos.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules["tools.prove_ikos"] = module
    spec.loader.exec_module(module)
    return module


ikos = load()
prove = ikos.prove

# Checkers, by name.hpp's order, that a row has to say.
BUFFER, PROVER, SOUND, CALLS, DEAD = 0, 3, 11, 12, 13
INDEX, SUM, VARIABLE = 22, 8, 2


def results(path, rows, functions=None):
    """IKOS's own database, with these rows: (kind, checker, status, file, line, function, info)."""
    db = sqlite3.connect(path)
    db.executescript("""
        create table files(id integer primary key, path text);
        create table functions(id integer primary key, name text, demangled text, definition integer,
                               file_id integer, line integer);
        create table statements(id integer primary key, kind integer, function_id integer,
                                file_id integer, line integer, column integer);
        create table checks(id integer primary key, kind integer, checker integer, status integer,
                            statement_id integer, operands text, call_context_id integer, info text);
        """)
    files, names = {}, {}

    def file(name):
        if name not in files:
            files[name] = len(files)
            db.execute("insert into files values (?, ?)", (files[name], name))
        return files[name]

    for name, where in (functions or {}).items():
        names[name] = len(names)
        db.execute("insert into functions values (?, ?, ?, ?, ?, 1)",
                   (names[name], "_Z", name, int(where is not None), where and file(where)))
    for n, (kind, checker, status, path_, line, function, info) in enumerate(rows):
        if function not in names:
            names[function] = len(names)
            db.execute("insert into functions values (?, ?, ?, 1, ?, 1)",
                       (names[function], "_Z", function, file(path_)))
        if isinstance(info, tuple):  # a call: of whom
            info = json.dumps({"points_to": [{"id": 0, "fun_id": names[info[0]], "kind": 2}]}
                              if kind == ikos.CALL else {"fun_id": names[info[0]]})
        db.execute("insert into statements values (?, 8, ?, ?, ?, 1)",
                   (n, names[function], file(path_), line))
        db.execute("insert into checks values (?, ?, ?, ?, ?, null, 0, ?)",
                   (n, kind, checker, status, n, info))
    db.commit()
    db.close()
    return path


class Tree(unittest.TestCase):
    """A framework of one file with one function, and one proof of it that IKOS is asked for."""

    SOURCE = ("#include <x.h>\n"
              "int half(int n) {\n    if (n < 0) return 0;\n    return n / 2;\n}\n")
    PROOF = """\
        // PROVES src/rmp/app/half.cpp: half
        // BREAKS src/rmp/app/half.cpp: `if (n < 0) return 0;` -> ``
        // IKOS intervals
        void prove_a_half_is_no_less_than_nothing() {
            RMP_HOLDS(half(any<int>()) >= 0, "a half");
        }
        """
    LABEL = "half: a half is no less than nothing"

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="rmp-ikos-test-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for folder in ("src/rmp/app", "include/rmp", "tests/prove/ikos", "tools", "thirdparty"):
            (self.root / folder).mkdir(parents=True)
        self.write("src/rmp/app/half.cpp", self.SOURCE)
        self.write("tests/prove/half.cpp", textwrap.dedent(self.PROOF))
        self.write("tests/configure_test.py", "")  # what tells the framework from a game
        for name in ("tools/raylib_check.py", "thirdparty/raylib"):
            (self.root / name).symlink_to(REPO / name)
        proofs = self.root / "tests/prove"
        for module, name, value in (
                (prove, "REPO", self.root), (prove, "PROOFS", proofs), (ikos, "REPO", self.root),
                (ikos, "PROOFS", proofs), (ikos, "ALONE", proofs / "ikos"),
                (ikos, "LIST", proofs / "ikos.txt"), (ikos, "there", lambda: None),
                (ikos, "canaries", lambda domain, folder: self.canaries.get(domain, [])),
                (ikos, "compile_it", self.compile_it), (ikos, "analyse", self.analyse)):
            patch = mock.patch.object(module, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.canaries = {}
        self.compiles = None  # what clang says against it
        self.said = {}        # what IKOS says of the code as it is, and "broken" of it changed
        self.asked = []

    def write(self, path, text):
        (self.root / path).write_text(text)

    def read(self, path):
        return (self.root / path).read_text()

    def compile_it(self, source, out, bounds, first):
        code = (first or self.root) / "src/rmp/app/half.cpp"
        out.write_text("broken" if code.read_text() != self.read("src/rmp/app/half.cpp") else "whole")
        self.asked.append((source.read_text(), bounds, first))
        return self.compiles

    def whole(self, **how):
        """The rows of a proof that went well: its function asked, its claim out of reach, and the
        false claim after it found false. `how` takes one away or puts another in its place."""
        half, proof = str(self.root / "src/rmp/app/half.cpp"), str(self.root / "tests/prove/half.cpp")
        rows = {
            "first": (0, DEAD, ikos.OK, half, 3, "half(int)", None),
            "second": (0, DEAD, ikos.OK, half, 4, "half(int)", None),
            "asked": (SUM, 6, ikos.OK, half, 4, "half(int)", None),
            "claimed": (0, DEAD, ikos.OK, proof, 5, "prove_it()", None),
            "claim": (0, PROVER, ikos.NEVER, proof, 5, "prove_it()", None),
            "end": (ikos.CLAIM, PROVER, ikos.ERROR, "/tmp/asked.cpp", 4, "rmp_ikos_it()", None),
        }
        rows.update(how)
        return [r for r in rows.values() if r]

    def analyse(self, ir, entries, domain, folder):
        said = self.said.get(ir.read_text(), self.whole())
        if ir.read_text() == "broken" and "broken" not in self.said:
            half = str(self.root / "src/rmp/app/half.cpp")
            said = self.whole(asked=(SUM, 6, ikos.WARNING, half, 4, "half(int)", None))
        if isinstance(said, str):
            return None, said
        functions = {}
        if isinstance(said, dict):
            said, functions = said["rows"], said["functions"]
        return results(folder / "results.db", said, functions), ""

    def run_it(self, *argv, **env):
        out = io.StringIO()
        with mock.patch.dict(os.environ, env), contextlib.redirect_stdout(out):
            code = ikos.main(list(argv))
        return code, out.getvalue()

    def listed(self):
        """The list written, as it is when nothing is wrong."""
        code, out = self.run_it("--update")
        self.assertEqual(code, 0, out)
        self.assertIn("tests/prove/ikos.txt written", out)

    def assert_fails(self, *parts, argv=()):
        code, out = self.run_it(*argv)
        self.assertEqual(code, 1, out)
        for part in parts:
            self.assertIn(part, out)
        return out


class ListTest(Tree):
    """The list is what IKOS proves today, and it never gets shorter."""

    def test_it_is_written_and_then_it_holds(self):
        self.listed()
        text = self.read("tests/prove/ikos.txt")
        self.assertIn("# 1 proofs, 1 functions\n", text)
        self.assertIn(f"\n{self.LABEL} | intervals | asked of sums | claims 1 of 1 | sees 1\n"
                      "    src/rmp/app/half.cpp: half\n", text)
        code, out = self.run_it()
        self.assertEqual(code, 0, out)
        self.assertIn("2 question(s)", out)
        self.assertIn("not of `nothing`: src/rmp/app/half.cpp:4: may be an overflow, in half", out)
        self.assertEqual(self.read("tests/prove/ikos.txt"), text)

    def test_the_source_says_which_of_its_functions_are_proved(self):
        self.listed()
        mark = "// PROVED BY IKOS, in the framework's tests/prove/ikos.txt: half\n\n"
        self.assertEqual(self.read("src/rmp/app/half.cpp"), mark + self.SOURCE)
        for wrong in (self.SOURCE, mark.replace("half", "whole") + self.SOURCE):
            with self.subTest(wrong=wrong):
                self.write("src/rmp/app/half.cpp", wrong)
                self.assert_fails("src/rmp/app/half.cpp: its `// PROVED BY IKOS` line is not what",
                                  argv=("check",))
        self.write("src/rmp/app/other.cpp", mark + "#include <x.h>\n")
        self.write("src/rmp/app/half.cpp", mark + self.SOURCE)
        self.assert_fails("src/rmp/app/other.cpp: its `// PROVED BY IKOS`", argv=("check",))

    def test_a_mark_of_many_names_is_folded_and_read_back(self):
        names = {f"Reader::take_{i}" for i in range(20)}
        mark = ikos.mark_of(names)
        self.assertGreater(mark.count("\n"), 3)
        self.assertTrue(mark.endswith("\n\n"))
        self.assertLessEqual(max(map(len, mark.splitlines())), 100)
        self.assertEqual(ikos.MARKED.search("// One.\n" + mark + "// Another.\n#include <x>\n")[0], mark)

    def test_a_proof_that_is_no_longer_one_cannot_leave_it(self):
        self.listed()
        self.write("tests/prove/half.cpp",
                   textwrap.dedent(self.PROOF).replace("// IKOS intervals\n", ""))
        for argv in ((), ("--update",)):
            with self.subTest(argv=argv):
                self.assert_fails(f"{self.LABEL}", "never gets shorter", argv=argv)
        self.assertIn(self.LABEL, self.read("tests/prove/ikos.txt"))

    def test_what_it_said_of_a_proof_cannot_be_less(self):
        old = ikos.Entry("intervals", {"sums", "indices"}, "2 of 3", ["1", "2"], {("a.cpp", "f"): 0,
                                                                                ("a.cpp", "g"): 1})
        less = {
            "it is no longer proved": None,
            "it no longer goes through g of a.cpp": {"functions": {("a.cpp", "f"): 0}},
            "IKOS no longer gets to all it got to in f of a.cpp: 2 places out of reach, and there "
            "were 0": {"functions": {("a.cpp", "f"): 2, ("a.cpp", "g"): 1}},
            "it is no longer asked of indices": {"of": {"sums"}},
            "it no longer sees the 2 of its BREAKS": {"seen": ["1"]},
            "claims 1 of 3 proved, and they were 2 of 3": {"claims": "1 of 3"},
        }
        for says, change in less.items():
            with self.subTest(says=says):
                now = {} if change is None else {"p": ikos.Entry(**{**vars(old), **change})}
                self.assertEqual(ikos.shorter({"p": old}, now), [f"p: {says}"])
        more = {"of": {"sums", "indices", "shifts"}, "claims": "3 of 3", "seen": ["1", "2", "3"],
                "functions": {("a.cpp", "f"): 0, ("a.cpp", "g"): 0, ("a.cpp", "h"): 4}}
        self.assertEqual(ikos.shorter({"p": old}, {"p": ikos.Entry(**{**vars(old), **more})}), [])

    def test_what_it_lost_is_told_and_the_list_is_left_alone(self):
        self.listed()
        text = self.read("tests/prove/ikos.txt")
        proof = str(self.root / "tests/prove/half.cpp")
        self.said["whole"] = self.whole(claim=(ikos.CLAIM, PROVER, ikos.WARNING, proof, 5, "p()", None))
        self.assert_fails("claims 0 of 1 proved, and they were 1 of 1", argv=("--update",))
        self.assertEqual(self.read("tests/prove/ikos.txt"), text)

    def test_more_than_it_says_has_to_be_written(self):
        proof, half = str(self.root / "tests/prove/half.cpp"), str(self.root / "src/rmp/app/half.cpp")
        self.said["whole"] = self.whole(claim=(ikos.CLAIM, PROVER, ikos.WARNING, proof, 5, "p()", None))
        self.listed()
        self.assertIn("claims 0 of 1", self.read("tests/prove/ikos.txt"))
        self.said["whole"] = self.whole(more=(INDEX, BUFFER, ikos.OK, half, 4, "half(int)", None))
        self.assert_fails("IKOS proves more than tests/prove/ikos.txt says")
        self.listed()
        self.assertIn("asked of indices, sums | claims 1 of 1", self.read("tests/prove/ikos.txt"))

    def test_it_reads_back_what_it_writes(self):
        entries = {
            "b: two words": ikos.Entry("polyhedra", {"indices", "sums"}, "3 of 3", ["1", "3"], {
                ("src/rmp/a.cpp", f"Reader::a_long_name_{i}"): i % 3 for i in range(12)}),
            "a: one": ikos.Entry("intervals", {"variables"}, "0 of 0", ["2"], {
                ("include/rmp/x.h", "Callback::operator bool"): 0, ("src/rmp/a.cpp", "f lambda"): 1}),
        }
        text = ikos.write_list(entries)
        self.assertLess(text.index("\na: one"), text.index("\nb: two"))
        self.assertEqual(ikos.read_list(text), (entries, []))

    def test_a_line_written_by_hand(self):
        _, problems = ikos.read_list("half: a half | intervals | proved\n    src/rmp/a.cpp: half\n")
        self.assertEqual(problems, ["tests/prove/ikos.txt:1: not a proof as --update writes one"])

    def test_the_comments_and_the_list_agree(self):
        self.assert_fails("IKOS is asked for it, and it is not in tests/prove/ikos.txt")
        self.listed()
        self.write("tests/prove/half.cpp",
                   textwrap.dedent(self.PROOF).replace("IKOS intervals", "IKOS polyhedra"))
        self.assert_fails("`// IKOS polyhedra` above it, and the list says intervals", argv=("check",))
        self.write("tests/prove/half.cpp", textwrap.dedent(self.PROOF))
        self.write("src/rmp/app/half.cpp", self.read("src/rmp/app/half.cpp").replace("half", "halved"))
        self.assert_fails("src/rmp/app/half.cpp has no half", argv=("check",))


class SafeOfNothingTest(Tree):
    """Every way IKOS can say "safe" of a proof that proves nothing."""

    def fails(self, *parts, **how):
        self.said["whole"] = self.whole(**how)
        out = self.assert_fails(*parts, argv=("--update",))
        self.assertFalse((self.root / "tests/prove/ikos.txt").exists(), out)

    def test_it_never_got_to_the_end(self):
        """What 26 proofs of the first study were: IKOS did not get out of a constructor, and of
        the proof after it, that nobody asked anything of, it said that it was safe."""
        end = "/tmp/asked.cpp"
        for row in (None, (0, PROVER, ikos.NEVER, end, 4, "rmp_ikos_it()", None)):
            with self.subTest(row=row):
                self.fails("IKOS says safe and it is not a proof: it never got to the end", end=row)

    def test_the_end_is_the_claim_after_the_proof_and_not_the_line_of_another_file(self):
        self.fails("it never got to the end", end=(ikos.CLAIM, PROVER, ikos.ERROR, "/tmp/other.cpp", 4,
                                                 "f()", None))
        self.write("tests/prove/ikos.txt", "")
        (self.root / "tests/prove/ikos.txt").unlink()
        # That IKOS found it true would be as much of a "no": the claim is false.
        self.fails("it never got to the end", end=(ikos.CLAIM, PROVER, ikos.OK, "/tmp/asked.cpp", 4,
                                                 "rmp_ikos_it()", None))

    def test_it_never_went_through_what_the_proof_is_about(self):
        half = str(self.root / "src/rmp/app/half.cpp")
        self.fails("it is about half of src/rmp/app/half.cpp, and IKOS never went through it",
                   first=(0, DEAD, ikos.OK, half, 3, "other(int)", None),
                   second=None, asked=(SUM, 6, ikos.OK, half, 4, "other(int)", None))

    def test_it_asked_nothing_of_a_function(self):
        self.fails("it asked nothing of half (src/rmp/app/half.cpp), and calls that safe", asked=None)

    def test_a_place_nobody_got_to_is_counted(self):
        half = str(self.root / "src/rmp/app/half.cpp")
        self.said["whole"] = self.whole(second=(0, DEAD, ikos.NEVER, half, 4, "half(int)", None))
        self.listed()
        self.assertIn("src/rmp/app/half.cpp: half (1)\n", self.read("tests/prove/ikos.txt"))

    def test_a_place_that_one_call_gets_to_and_another_does_not_is_reached(self):
        half = str(self.root / "src/rmp/app/half.cpp")
        self.said["whole"] = self.whole(again=(0, DEAD, ikos.NEVER, half, 4, "half(int)", None))
        self.listed()
        self.assertIn("src/rmp/app/half.cpp: half\n", self.read("tests/prove/ikos.txt"))

    def test_what_it_ignored(self):
        """`sound` is IKOS's own word for what it left out of its sets."""
        half = str(self.root / "src/rmp/app/half.cpp")
        for kind, says in ((25, "a write it ignored"), (30, "a write of a function with no code"),
                           (32, "a function that calls itself"), (36, "a call of it does not know what")):
            with self.subTest(kind=kind):
                self.fails(f"IKOS warns: src/rmp/app/half.cpp:4: may be {says}, in half",
                           ignored=(kind, SOUND, ikos.WARNING, half, 4, "half(int)", None))

    def called(self, name, where=None):
        half = str(self.root / "src/rmp/app/half.cpp")
        rows = self.whole(call=(ikos.CALL, CALLS, ikos.OK, half, 4, "half(int)", (name,)),
                          sound=(ikos.NO_CODE, SOUND, ikos.WARNING, half, 4, "half(int)", (name,)))
        self.said["whole"] = {"rows": rows, "functions": {name: where}}

    def test_a_function_with_no_code(self):
        self.called("rmp::detail::other(int)")
        self.assert_fails("it went through other() without its code: #include it", argv=("--update",))
        self.called("getenv")
        self.assert_fails("may be what a function with no code does, in half", argv=("--update",))

    def test_those_that_only_give_a_number_and_the_few_that_are_nothing_to_a_proof(self):
        for name in ("llvm.fabs.f32", "fmodf", "powf", "tolower", "__cxa_atexit",
                     "rmp::Object::~Object()", "rmp::detail::report_once(char const*, int)"):
            with self.subTest(name=name):
                self.called(name)
                self.listed()
                (self.root / "tests/prove/ikos.txt").unlink()
        self.assertFalse([n for n in ("free", "memcpy", "fopen", "llvm.fabs.f32x", "sine", "island")
                          if ikos.JUST_A_NUMBER.match(n)])

    def test_nobody_saw_it_fail(self):
        self.said["broken"] = self.whole()
        self.assert_fails("IKOS says the same of every one of its BREAKS, so nobody has seen it fail",
                          argv=("--update",))

    def test_a_claim_that_is_lost_is_a_change_that_was_seen(self):
        proof = str(self.root / "tests/prove/half.cpp")
        self.said["broken"] = self.whole(claim=(ikos.CLAIM, PROVER, ikos.WARNING, proof, 5, "p()", None))
        code, out = self.run_it("--update")
        self.assertEqual(code, 0, out)
        self.assertIn("not of `nothing`: a claim is not so", out)

    def test_a_broken_program_that_did_not_answer_was_not_seen_to_fail(self):
        self.said["broken"] = "no answer in 300 s"
        self.assert_fails("did not answer (no answer in 300 s)", argv=("--update",))

    def test_a_canary_that_is_not_seen_is_red_whatever_the_proofs_say(self):
        self.listed()
        self.canaries["polyhedra"] = ["canaries, polyhedra: IKOS does not see an overflow"]
        self.assert_fails("FAIL  canaries, polyhedra: IKOS does not see an overflow")
        text = self.read("tests/prove/ikos.txt")
        (self.root / "tests/prove/ikos.txt").unlink()
        self.assert_fails("IKOS does not see an overflow", argv=("--update",))
        self.assertFalse((self.root / "tests/prove/ikos.txt").exists(), text)

    def test_a_warning_a_program_that_does_not_compile_and_no_answer(self):
        half = str(self.root / "src/rmp/app/half.cpp")
        self.fails("IKOS warns: src/rmp/app/half.cpp:4: is an index past an end, in half",
                   bad=(INDEX, BUFFER, ikos.ERROR, half, 4, "half(int)", None))
        self.said["whole"] = "no answer in 300 s"
        self.assert_fails(f"FAIL  {self.LABEL} [intervals] no answer in 300 s", argv=("--update",))
        self.compiles = "half.cpp:1:1: error: no such thing"
        self.assert_fails("it does not compile for IKOS: half.cpp:1:1: error: no such thing",
                          argv=("--update",))


class AskedTest(Tree):
    """What is asked, and of what."""

    def test_the_proof_is_followed_by_a_claim_that_is_false(self):
        self.listed()
        # Two threads ask, one of the code as it is and one of the broken one: either comes first.
        (source, bounds, first), other = sorted(self.asked, key=lambda asked: asked[2] is not None)
        lines = source.splitlines()
        self.assertEqual(lines[0], f'#include "{self.root}/tests/prove/half.cpp"')
        self.assertEqual(lines[2].strip(), "prove_a_half_is_no_less_than_nothing();")
        self.assertEqual(lines[3].strip(), "__ikos_assert(0);")  # the fourth, as ask() says
        self.assertEqual((bounds["TEXT"], bounds["ITEMS"], first), (1024, 256, None))
        self.assertIsNotNone(other[2])

    def test_a_size_of_its_own(self):
        self.write("tests/prove/half.cpp",
                   textwrap.dedent(self.PROOF).replace("IKOS intervals", "IKOS polyhedra ITEMS 12"))
        self.listed()
        self.assertEqual((self.asked[0][1]["TEXT"], self.asked[0][1]["ITEMS"]), (1024, 12))

    def test_a_proof_of_ikoss_alone(self):
        self.write("tests/prove/ikos/half.cpp", textwrap.dedent("""\
            // PROVES src/rmp/app/half.cpp: half
            // IKOS polyhedra
            // IKOS BREAKS src/rmp/app/half.cpp: `return n / 2;` -> `return n + n;`
            void prove_any_half() {
                RMP_HOLDS(half(any<int>()) >= 0, "a half");
            }
            """))
        proof = str(self.root / "tests/prove/ikos/half.cpp")
        with mock.patch.object(ikos, "analyse", lambda ir, entries, domain, folder: (
                results(folder / "r.db", self.whole(
                    **({"claimed": (0, DEAD, 0, proof, 5, "p()", None),
                        "claim": (0, PROVER, 3, proof, 5, "p()", None)} if "any_half" in entries[0]
                       else {}),
                    **({"bad": (SUM, 6, 1, str(self.root / "src/rmp/app/half.cpp"), 4, "half(int)", None)}
                       if ir.read_text() == "broken" else {}))), "")):
            self.listed()
        self.assertIn("half: any half | polyhedra", self.read("tests/prove/ikos.txt"))
        # and ESBMC, which has no end for it, never hears of it
        self.assertEqual([p.name for f in sorted(prove.PROOFS.glob("*.cpp"))
                          for p in prove.read_proofs(f)[0]], ["prove_a_half_is_no_less_than_nothing"])

    def test_the_lines_above_a_proof(self):
        proof = textwrap.dedent(self.PROOF)
        for wrong, says in (
                (proof.replace("IKOS intervals", "IKOS octagons"), "IKOS takes `intervals` or `polyhedra`"),
                (proof.replace("IKOS intervals", "IKOS intervals UNWIND 4"), "IKOS takes `intervals`"),
                (proof.replace("IKOS intervals", "IKOS BREAKS nothing"), "IKOS BREAKS is"),
                (proof.replace("IKOS intervals", "IKOS BREAKS src/rmp/app/half.cpp: `n / 2` -> `n`"),
                 "has IKOS BREAKS, and no `// IKOS` line"),
                (proof.replace("// IKOS intervals", "// IKOS intervals\n"
                               "// IKOS BREAKS src/rmp/app/half.cpp: `n / 3` -> `n`"),
                 "`n / 3` is there 0 times, and has to be once"),
                (proof.replace("// IKOS intervals", "// IKOS intervals\n"
                               "// IKOS BREAKS src/rmp/app/gone.cpp: `n / 3` -> `n`"),
                 "nowhere: there is no such file")):
            with self.subTest(says=says):
                self.write("tests/prove/half.cpp", wrong)
                self.assert_fails(says, argv=("check",))

    def test_a_proof_in_ikoss_folder_that_nobody_is_asked_for(self):
        self.listed()
        self.write("tests/prove/ikos/more.cpp", "// PROVES src/rmp/app/half.cpp: half\n"
                                                "void prove_more() {\n}\n")
        self.assert_fails("tests/prove/ikos/more.cpp: prove_more has no `// IKOS` line, and is nobody's",
                          argv=("check",))
        self.write("tests/prove/ikos/more.cpp", "// PROVES src/rmp/app/half.cpp: third\n"
                                                "// IKOS intervals\nvoid prove_more() {\n}\n")
        self.assert_fails("src/rmp/app/half.cpp has no third", argv=("check",))

    def test_one_of_them_by_name(self):
        self.listed()
        for name in ("half", "prove_a_half_is_no_less_than_nothing", self.LABEL):
            code, out = self.run_it(name)
            self.assertEqual(code, 0, out)
        self.assert_fails("no proof of IKOS called quarter", argv=("quarter",))

    def test_with_no_ikos_here(self):
        self.listed()
        with mock.patch.object(ikos, "there", lambda: "ikos-analyzer"):
            code, out = self.run_it(RMP_REQUIRE_IKOS="0")
            self.assertEqual(code, 0, out)
            self.assertIn("skip  no ikos-analyzer here: the build image has it", out)
            with mock.patch.dict(os.environ, {"RMP_REQUIRE_IKOS": "1"}):
                self.assert_fails("no ikos-analyzer here, and RMP_REQUIRE_IKOS=1")

    def test_what_would_be_proved_too(self):
        self.write("tests/prove/half.cpp",
                   textwrap.dedent(self.PROOF).replace("// IKOS intervals\n", ""))
        code, out = self.run_it("try")
        self.assertEqual(code, 0, out)
        self.assertIn(f"yes   {self.LABEL}: // IKOS intervals [0 s, claims 0 of 1", out)
        self.said["whole"] = self.whole(end=None)
        code, out = self.run_it("try", "half")
        self.assertIn(f"--    {self.LABEL} [intervals, 1: IKOS says safe and it is not a proof", out)


class ProgramTest(unittest.TestCase):
    """What clang wrote, written as IKOS takes it."""

    def test_the_end_of_a_range_is_asked_and_not_taken(self):
        """`it != end` tells an interval nothing. `it < end` is the same while `it <= end`, and
        that is a claim of every round: a loop that began past its end would be a warning."""
        got = ikos.for_ikos(textwrap.dedent("""\
            define void @f() {
            entry:
              br label %for.cond

            for.cond:                                         ; preds = %for.inc, %entry
              %cmp = icmp ne i32* %0, %1, !dbg !7
              br i1 %cmp, label %for.body, label %for.end, !dbg !7

            for.body:                                         ; preds = %for.cond
              %other = icmp ne i32* %0, %1, !dbg !8
              ret void
            }
            """))
        self.assertIn("  %rmp.not.past.1 = icmp ule i32* %0, %1, !dbg !7\n"
                      "  %rmp.so.1 = zext i1 %rmp.not.past.1 to i32, !dbg !7\n"
                      "  call void @__ikos_assert(i32 %rmp.so.1), !dbg !7\n"
                      "  %cmp = icmp ult i32* %0, %1, !dbg !7\n", got)
        self.assertIn("%other = icmp ne i32* %0, %1, !dbg !8", got)  # no loop's head
        self.assertEqual(got.count("declare void @__ikos_assert(i32)"), 1)

    def test_the_loops_clang_writes_for_an_array(self):
        got = ikos.for_ikos("define void @f() {\n"
                            "  %arrayctor.done = icmp eq %T* %next, %end, !dbg !7\n"
                            "  %arraydestroy.done2 = icmp eq %T* %past, %begin, !dbg !7\n"
                            "  %same = icmp eq %T* %a, %b\n}\n")
        self.assertIn("%rmp.not.past.1 = icmp ule %T* %next, %end", got)
        self.assertIn("%arrayctor.done = icmp uge %T* %next, %end", got)
        self.assertIn("%rmp.not.past.2 = icmp uge %T* %past, %begin", got)
        self.assertIn("%arraydestroy.done2 = icmp ule %T* %past, %begin", got)
        self.assertIn("%same = icmp eq %T* %a, %b", got)

    def test_minus_a_float(self):
        self.assertIn("%neg = fsub float -0.000000e+00, %0, !dbg !3",
                      ikos.for_ikos("  %neg = fneg float %0, !dbg !3"))

    BRANCH = """\
        define i32 @f() !dbg !5 {
        entry:
          %value = alloca {kind}, align 4
          %good = alloca {kind}, align 4
          store {kind} 1, {kind}* %good, align 4, !dbg !9
          br i1 %0, label %if.then, label %if.end, !dbg !9

        if.then:                                          ; preds = %entry
          store {kind} 1, {kind}* %value, align 4, !dbg !10
          br label %if.end, !dbg !10

        if.end:                                           ; preds = %if.then, %entry
          %1 = load {kind}, {kind}* %value, align 4, !dbg !11
          %2 = load {kind}, {kind}* %good, align 4, !dbg !11
          ret i32 0
        }
        """

    def test_what_may_be_read_before_it_is_written_stays_in_memory(self):
        got = ikos.for_ikos(textwrap.dedent(self.BRANCH).replace("{kind}", "i32"))
        self.assertRegex(got, r"%value = alloca i32, align 4\n"
                              r"  (%rmp\.held\.\d+) = bitcast i32\* %value to i8\*, !dbg !9\n"
                              r"  call void @__ikos_check_mem_access\(i8\* \1, i64 1\), !dbg !9\n")
        self.assertEqual(got.count("bitcast"), 1)  # %good was written on every path
        self.assertIn("declare void @__ikos_check_mem_access(i8*, i64)", got)

    def test_beside_a_float_there_is_a_byte_that_says_it(self):
        got = ikos.for_ikos(textwrap.dedent(self.BRANCH).replace("{kind}", "float"))
        held = re.search(r"(%rmp\.held\.\d+) = alloca i8, align 1\n", got)
        self.assertIsNotNone(held, got)
        self.assertIn(f"  store float 1, float* %value, align 4, !dbg !10\n"
                      f"  store i8 1, i8* {held[1]}, align 1, !dbg !9\n", got)
        self.assertRegex(got, rf"(%rmp\.was\.\d+) = load i8, i8\* {held[1]}, align 1, !dbg !11\n"
                              r"  %rmp\.so\.\d+ = add i8 \1, 0, !dbg !11\n"
                              r"  %1 = load float, float\* %value")
        self.assertEqual(got.count("store i8 1"), 1)

    def test_a_float_whose_address_was_given_to_somebody(self):
        """f(value) with a float &: it is written there, and nothing here says so."""
        given = textwrap.dedent(self.BRANCH).replace("{kind}", "float").replace(
            "store float 1, float* %value, align 4, !dbg !10", "call void @g(float* %value), !dbg !10")
        self.assertNotIn("rmp.", ikos.for_ikos(given))
        # and one whose name begins as its does is another
        other = textwrap.dedent(self.BRANCH).replace("{kind}", "float").replace(
            "ret i32 0", "call void @g(float* %value2)\n  ret i32 0")
        self.assertIn("rmp.held", ikos.for_ikos(other))

    def test_one_that_is_written_before_the_branch_or_on_both_sides_of_it(self):
        both = textwrap.dedent(self.BRANCH).replace("{kind}", "i32").replace(
            "br i1 %0, label %if.then, label %if.end", "br i1 %0, label %if.then, label %if.else")
        both = both.replace("if.end:", "if.else:                                          ; preds = %entry\n"
                                       "  store i32 2, i32* %value, align 4\n"
                                       "  br label %if.end\n\nif.end:", 1)
        self.assertNotIn("rmp.held", ikos.for_ikos(both))

    def test_a_loop_that_writes_it_the_first_time_round(self):
        """The body is gone through before the block after it, and the head by both ways."""
        loop = textwrap.dedent("""\
            define void @f() {
              %x = alloca i32, align 4
              br label %while.cond

            while.cond:                                       ; preds = %while.body, %0
              br i1 %c, label %while.body, label %while.end

            while.body:                                       ; preds = %while.cond
              store i32 1, i32* %x, align 4
              br label %while.cond

            while.end:                                        ; preds = %while.cond
              %1 = load i32, i32* %x, align 4
              ret void
            }
            """)
        self.assertIn("rmp.held", ikos.for_ikos(loop))

    def test_the_names_of_functions(self):
        for demangled, name in (
                ("rmp::animation::detail::(anonymous namespace)::Cursor::u8()", "Cursor::u8"),
                ("unsigned int rmp::detail::dialogue_number<unsigned int>(float)", "dialogue_number"),
                ("std::span<int, 18446744073709551615ul>::operator[](unsigned long) const", "operator[]"),
                ("rmp::Callback<rmp::Object&>::operator bool() const", "Callback::operator bool"),
                ("rmp::Health::~Health()", "Health::~Health"),
                ("rmp::(anonymous namespace)::clamp_to(Vector2, float)::$_0::operator()(float) const",
                 "clamp_to lambda"),
                ("rmp::f()::'lambda0'(float)::operator()(float) const", "f lambda"),
                ("rmp::ui::(anonymous namespace)::$_3::operator()() const", "a lambda")):
            with self.subTest(name=name):
                self.assertEqual(ikos.short_name(demangled), name)

    def test_whose_a_file_is(self):
        for path, name in (("/work/src/rmp/ui/at.cpp", "src/rmp/ui/at.cpp"),
                           ("/tmp/x/broken/include/rmp/object.h", "include/rmp/object.h"),
                           ("/work/src/rmp/ui/../internal.h", "src/rmp/internal.h"),
                           ("/work/tools/prove_lib/std/span", None), ("/usr/include/math.h", None),
                           (None, None)):
            with self.subTest(path=path):
                self.assertEqual(ikos.ours(path), name)


class ToolsTest(unittest.TestCase):
    """The programs that are started, and with what."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="rmp-ikos-tools-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.tool("clang++-14", 'while [ "$1" != -o ]; do shift; done; echo "  %a = fneg float %b" > "$2"')
        self.tool("ikos-pp", 'for last; do :; done; echo ready > "$last"')
        self.tool("ikos-analyzer", 'for last; do :; done; echo results > "$last"')
        patch = mock.patch.dict(os.environ, {"PATH": f"{self.root}:{os.environ['PATH']}"})
        patch.start()
        self.addCleanup(patch.stop)

    def tool(self, name, does):
        path = self.root / name
        path.write_text(f'#!/bin/sh\nprintf "%s\\n" "$@" > "$0.asked"\n{does}\n')
        path.chmod(0o755)

    def asked(self, name):
        return (self.root / f"{name}.asked").read_text().splitlines()

    def test_every_check_is_asked_and_nothing_is_taken_out_before(self):
        ir = self.root / "a.ll"
        self.assertIsNone(ikos.compile_it(self.root / "a.cpp", ir, ikos.BOUNDS, self.root / "first"))
        self.assertIn("fsub float", ir.read_text())
        clang = self.asked("clang++-14")
        self.assertIn("-D__IKOS__", clang)
        self.assertIn("-O0", clang)
        self.assertIn("-DRMP_STD_TEXT=1024", clang)
        folders = [a for a in clang if a.startswith("-I")]
        self.assertEqual(folders[0], f"-I{self.root}/first/src")
        self.assertLess(folders.index(f"-I{ikos.LIBRARY}/ikos"), folders.index(f"-I{ikos.LIBRARY}/std"))
        for domain, name in (("intervals", "interval"), ("polyhedra", "apron-polka-polyhedra")):
            with self.subTest(domain=domain):
                got, said = ikos.analyse(ir, ["one", "two"], domain, self.root)
                self.assertEqual((got, said), (self.root / "results.db", ""))
                asked = self.asked("ikos-analyzer")
                self.assertIn(f"-d={name}", asked)
                self.assertIn("-entry-points=one,two", asked)
                self.assertIn("-globals-init=none", asked)
                checks = next(a for a in asked if a.startswith("-a="))[3:].split(",")
                self.assertEqual(set(checks), {"boa", "nullity", "uva", "dbz", "sio", "shc", "poa", "dfa",
                                               "prover", "sound", "dca", "fca"})
        passes = self.asked("ikos-pp")
        self.assertIn("-opt=custom", passes)
        self.assertIn("-mem2reg", passes)
        self.assertNotIn("-dce", passes)  # it takes out a read nobody uses, and its mistake

    def test_one_that_fails_or_does_not_end(self):
        ir = self.root / "a.ll"
        ir.write_text("")
        self.tool("ikos-analyzer", "echo 'assertion failed'; exit 3")
        self.assertEqual(ikos.analyse(ir, ["f"], "intervals", self.root), (None, "assertion failed"))
        self.tool("ikos-pp", "exit 2")
        self.assertEqual(ikos.analyse(ir, ["f"], "intervals", self.root), (None, "exit 2"))
        self.tool("ikos-pp", "exec sleep 20")
        with mock.patch.object(ikos, "limit", [1]):
            self.assertEqual(ikos.analyse(ir, ["f"], "intervals", self.root), (None, "no answer in 1 s"))
        self.tool("clang++-14", "echo 'a.cpp:3:1: error: what' >&2; exit 1")
        self.assertEqual(ikos.compile_it(self.root / "a.cpp", ir, ikos.BOUNDS, None),
                         "a.cpp:3:1: error: what")

    def test_what_is_missing(self):
        self.assertIsNone(ikos.there())
        with mock.patch.dict(os.environ, {"PATH": str(self.root)}):
            (self.root / "ikos-pp").unlink()
            self.assertEqual(ikos.there(), "ikos-pp")


class CanariesTest(unittest.TestCase):
    """canaries.cpp has a mistake of each kind on a line that says so, and what IKOS has to say of
    it is held both ways."""

    def setUp(self):
        self.text = ikos.CANARIES.read_text()
        self.lines = {n: line for n, line in enumerate(self.text.splitlines(), 1)}
        self.seen = {n: m[3].split(" + ") for n, m in
                     ((n, ikos.WRONG.search(x)) for n, x in self.lines.items()) if m}
        self.array = next(n for n, x in self.lines.items() if "WRONG IN array" in x)

    def run_it(self, domain="polyhedra", but=None, more=(), ends=True):
        """What canaries() says of an IKOS that sees every mistake, but for one, and `more`."""
        def analyse(ir, entries, _domain, folder):
            mistakes = "#define RMP_MISTAKES 1" in (folder / "canaries.cpp").read_text()
            source, rows = str(folder / "canaries.cpp"), []
            for line, kinds in self.seen.items():
                if domain == "intervals" and "OF POLYHEDRA" in self.lines[line]:
                    continue
                for kind in kinds if mistakes and line != but else []:
                    where = (("/lib/ikos/array", 26) if line == self.array else (source, line))
                    rows.append((ikos.KINDS.index(kind), BUFFER, ikos.WARNING, *where, "f()", None))
            for when, line, kind in more:
                if when == mistakes:
                    rows.append((ikos.KINDS.index(kind), BUFFER, ikos.WARNING, source, line, "f()", None))
            status = ikos.ERROR if mistakes == ends else ikos.NEVER
            rows.append((ikos.CLAIM, PROVER, status, source, 9000, "ended()", None))
            return results(folder / "r.db", rows), ""
        with mock.patch.object(ikos, "compile_it", lambda *a: None), \
                mock.patch.object(ikos, "analyse", analyse), \
                tempfile.TemporaryDirectory() as tmp:
            return ikos.canaries(domain, Path(tmp))

    def test_all_seen(self):
        for domain in ikos.DOMAINS:
            self.assertEqual(self.run_it(domain), [])

    def test_there_is_one_of_each_kind_a_proof_is_told_of(self):
        kinds = {k for kinds in self.seen.values() for k in kinds}
        self.assertLessEqual({"an index past an end", "a null pointer followed", "a claim",
                              "a variable with nothing in it", "a division by zero", "an overflow",
                              "an underflow", "a shift past the width",
                              "what a function with no code does"}, kinds)
        for kind in kinds:
            self.assertIn(kind, ikos.KINDS)

    def test_one_that_is_not_seen_is_told_whichever_it_is(self):
        for line, kinds in self.seen.items():
            with self.subTest(line=line):
                said = self.run_it(but=line)
                self.assertEqual(len(said), len(kinds), said)
                self.assertIn(f"IKOS does not see {kinds[0]}", " ".join(said))

    def test_one_that_is_not_there(self):
        self.assertIn("without the mistakes, where there is none",
                      self.run_it(more=[(False, 50, "an overflow")])[0])
        self.assertIn("IKOS sees an overflow at canaries.cpp:50 with the mistakes",
                      self.run_it(more=[(True, 50, "an overflow")])[0])

    def test_what_it_is_said_not_to_see(self):
        blind = [n for n, line in self.lines.items() if "// NOT SEEN: " in line]
        self.assertEqual(len(blind), 3)
        self.assertIn("now, which tools/prove_ikos.py and the docs say it does not look at",
                      self.run_it(more=[(True, blind[1], "an index past an end")])[0])

    def test_a_loop_with_no_end(self):
        said = self.run_it(ends=False)
        self.assertEqual(len(said), 2)
        self.assertIn("does not get to the end", said[0])
        self.assertIn("gets past the loop of with_no_end(), which has no end", said[1])

    def test_an_ikos_that_does_not_answer(self):
        with mock.patch.object(ikos, "compile_it", lambda *a: "error: no"), \
                tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(ikos.canaries("intervals", Path(tmp)), ["canaries, intervals: error: no"] * 2)


class RepositoryTest(unittest.TestCase):
    """The list as it is here."""

    def test_the_reader_of_aseprite_files_is_in_it(self):
        listed, problems = ikos.read_list(ikos.LIST.read_text())
        self.assertEqual(problems, [])
        reader = listed["aseprite: any reads of any file"]
        self.assertEqual(reader.domain, "polyhedra")
        self.assertEqual(reader.claims, "3 of 3")
        self.assertLessEqual({"indices", "pointers", "shifts", "sums"}, reader.of)
        names = {name for path, name in reader.functions if path == "src/rmp/assets/aseprite.cpp"}
        self.assertLessEqual({"Cursor::take", "Cursor::u8", "Cursor::u16", "Cursor::u32", "Cursor::text",
                              "Cursor::rest", "Cursor::skip", "le16", "le32"}, names)
        self.assertEqual({n for f, n in reader.functions.items()}, {0}, "all of it is reached")

    # What the list held when each of these was written. They go up, and never down: a proof that
    # leaves the list with its line goes past every other check, and not past this one.
    PROOFS, FUNCTIONS = 37, 93

    def test_it_never_gets_shorter(self):
        listed, _ = ikos.read_list(ikos.LIST.read_text())
        self.assertGreaterEqual(len(listed), self.PROOFS)
        self.assertGreaterEqual(len({f for e in listed.values() for f in e.functions}), self.FUNCTIONS)

    def test_every_proof_of_it_was_seen_failing(self):
        listed, _ = ikos.read_list(ikos.LIST.read_text())
        self.assertEqual([label for label, e in listed.items() if not e.seen], [])


if __name__ == "__main__":
    unittest.main()
