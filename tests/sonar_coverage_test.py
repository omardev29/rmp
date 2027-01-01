"""tools/sonar_coverage.py: what SonarQube Cloud is told the tests run."""

import contextlib
import importlib.util
import io
import os
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
import xml.etree.ElementTree as ElementTree
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools import sonar_coverage as tool  # noqa: E402

LCOV = """SF:{root}/src/rmp/a.cpp
FNDA:3,_Z1fv
DA:1,3
DA:2,0
DA:4,9
DA:6,1
BRDA:1,0,0,3
BRDA:1,0,1,0
BRDA:1,1,0,-
BRDA:2,0,0,7
end_of_record
SF:{root}/tests/a_test.cpp
DA:1,1
end_of_record
SF:/usr/include/vector
DA:1,1
end_of_record
SF:{root}/include/rmp/b.h
DA:7,0
end_of_record
SF:{root}/include/rmp/generated/config.h
DA:1,1
end_of_record
SF:{root}/src/rmp/a.cpp
DA:2,1
BRDA:1,0,1,2
end_of_record
"""


class Tree(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve() / "tree"
        self.root.mkdir()

    def write(self, files: dict[str, str]) -> None:
        for name, text in files.items():
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).write_text(text)

    def main(self, *argv: str) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out), \
                unittest.mock.patch.object(tool, "REPO", self.root):
            code = tool.main(list(argv))
        return code, out.getvalue()


class CxxTest(Tree):
    def setUp(self):
        super().setUp()
        self.write({"src/rmp/a.cpp": "1\n2\n// RMP_COVERAGE_OFF(no test has a shop)\n4\n// RMP_COVERAGE_ON\n6\n",
                    "include/rmp/b.h": "\n" * 9})

    def test_each_line_that_can_run_of_ours_and_nothing_else(self):
        text, total, ran = tool.generic(LCOV.format(root=self.root), self.root)
        self.assertEqual((total, ran), (4, 3))
        root = ElementTree.fromstring(text)
        self.assertEqual((root.tag, root.attrib), ("coverage", {"version": "1"}))
        self.assertEqual({file.get("path"): [line.attrib for line in file] for file in root}, {
            "include/rmp/b.h": [{"lineNumber": "7", "covered": "false"}],
            # A line a second program runs is one that runs, and so is a branch.
            "src/rmp/a.cpp": [
                {"lineNumber": "1", "covered": "true", "branchesToCover": "3", "coveredBranches": "2"},
                {"lineNumber": "2", "covered": "true", "branchesToCover": "1", "coveredBranches": "1"},
                {"lineNumber": "6", "covered": "true"}]})

    def test_a_line_that_did_not_run_has_no_branch_that_did(self):
        text, _total, _ran = tool.generic(
            f"SF:{self.root}/src/rmp/a.cpp\nDA:1,0\nBRDA:1,0,0,1\nend_of_record\n", self.root)
        self.assertIn('covered="false" branchesToCover="1" coveredBranches="0"', text)

    def test_what_a_promise_asks_is_no_line_to_be_tested(self):
        """It is off where the tests are measured, and no test should make one false."""
        self.write({"src/rmp/a.cpp": "f();\nRMP_INVARIANT(g(1) &&\n    h(2),\n    \"(both\");\nk();\n"
                                     "// an RMP_INVARIANTS of 0\n"})
        self.assertEqual(tool.promises((self.root / "src/rmp/a.cpp").read_text()), {2, 3, 4})
        text, total, ran = tool.generic(
            f"SF:{self.root}/src/rmp/a.cpp\n" + "".join(f"DA:{n},1\n" for n in range(1, 7))
            + "BRDA:2,0,0,0\nBRDA:2,0,1,0\nend_of_record\n", self.root)
        self.assertEqual((total, ran), (3, 3))
        self.assertNotIn("branchesToCover", text)

    def test_it_is_written_and_said(self):
        self.write({tool.LCOV: LCOV.format(root=self.root)})
        self.assertEqual(self.main("cxx"), (0, f"  3 of 4 lines of the framework run, in {tool.CXX}\n"))
        self.assertEqual(len(ElementTree.parse(self.root / tool.CXX).getroot()), 2)

    def test_a_measure_of_nothing_of_ours_is_no_measure(self):
        self.write({tool.LCOV: "SF:/usr/include/vector\nDA:1,1\nend_of_record\n"})
        code, said = self.main("cxx")
        self.assertEqual(code, 1)
        self.assertIn("has no line of src/rmp/ or include/rmp/", said)
        self.assertFalse((self.root / tool.CXX).exists())

    def test_what_is_no_command_is_said(self):
        for argv in ((), ("cxx", "a"), ("java",), ("cxx", "python")):
            with self.subTest(argv=argv):
                code, said = self.main(*argv)
                self.assertEqual(code, 2)
                self.assertIn("usage: sonar_coverage.py cxx | python", said)


TOOL = """import sys


def twice(n):
    if n < 0:
        return 0
    return 2 * n


if __name__ == "__main__":
    print(twice(int(sys.argv[1])))
"""
SUITE = """import subprocess, sys, unittest


class T(unittest.TestCase):
    def test(self):
        ran = subprocess.run([sys.executable, "tools/a.py", "4"], capture_output=True, text=True)
        self.assertEqual(ran.stdout, "8\\n")
"""


class PythonTest(Tree):
    """The other half, on a repository of three files: the real one takes minutes."""

    def setUp(self):
        super().setUp()
        if importlib.util.find_spec("coverage") is None:
            if os.path.exists("/etc/rmp-image-build.json"):
                self.fail("the build image has coverage.py, and it is not here")
            self.skipTest("coverage.py is not installed")
        self.write({"tools/a.py": TOOL, "tools/b.py": "x = 1\n", "tools/configure.py": "",
                    "tests/a_test.py": SUITE, "tests/a_property_test.py": "raise SystemExit(1)\n"})

    def commit(self) -> None:
        git = ["git", "-C", str(self.root), "-c", "user.name=a", "-c", "user.email=a@b"]
        for argv in (["init", "-q"], ["add", "-A"], ["commit", "-q", "-m", "a"]):
            subprocess.run([*git, *argv], check=True, stdin=subprocess.DEVNULL)

    def test_what_a_program_a_test_starts_runs_is_measured(self):
        self.commit()
        code, said = self.main("python")
        self.assertEqual(code, 0, said)
        self.assertIn("  ok    a_test.py\n", said)
        got = {file.get("filename"): {int(line.get("number")): line.get("hits") for line in file.iter("line")}
               for file in ElementTree.parse(self.root / tool.PYTHON).getroot().iter("class")}
        self.assertEqual(got["tools/a.py"], {1: "1", 4: "1", 5: "1", 6: "0", 7: "1", 10: "1", 11: "1"})
        self.assertEqual(got["tools/b.py"], {1: "0"}, "a file no test reaches is there, and runs nothing")

    def test_a_suite_that_fails_measures_nothing(self):
        self.write({"tests/a_test.py": SUITE.replace("8", "9")})
        self.commit()
        code, said = self.main("python")
        self.assertEqual(code, 1)
        self.assertIn("FAIL: 1 suite(s) did not pass", said)
        self.assertIn("AssertionError", said)
        self.assertFalse((self.root / tool.PYTHON).exists())

    def test_the_longest_first_and_no_property(self):
        self.write({"tests/long_test.py": "#" * 900 + "\n"})
        self.assertEqual(tool.suites(self.root), ["long_test.py", "a_test.py"])


class ItsPlaceTest(unittest.TestCase):
    def test_what_is_left_out_is_there_and_is_not_what_is_measured(self):
        text = (REPO / "sonar-project.properties").read_text()
        left_out = next(line for line in text.splitlines() if line.startswith("sonar.coverage.exclusions="))
        for pattern in left_out.partition("=")[2].split(","):
            with self.subTest(pattern=pattern):
                self.assertTrue(list(REPO.glob(pattern if not pattern.endswith("**") else pattern + "/*")), pattern)
                self.assertFalse(pattern.startswith(tool.OURS) or pattern.endswith((".py", ".sh")))


if __name__ == "__main__":
    unittest.main()
