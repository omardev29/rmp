"""tools/codeql_report.py: what of an analyzer's report is ours, and what the log says of it."""

from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools import codeql_report as tool  # noqa: E402


def found(file: str, line: int | None = 3, rule: str = "cpp/a-rule") -> dict:
    region = {} if line is None else {"region": {"startLine": line}}
    return {"ruleId": rule, "message": {"text": f"of {file}"},
            "locations": [{"physicalLocation": {"artifactLocation": {"uri": file}, **region}}]}


class CodeqlReportTest(unittest.TestCase):

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def report(self, *results: dict, name: str = "cpp") -> tuple[int, list[str], list[dict]]:
        file = self.folder / f"{name}.sarif"
        file.write_text(json.dumps({"version": "2.1.0", "runs": [
            {"tool": {"driver": {"name": "CodeQL"}}, "results": list(results)}]}))
        code, out = self.run_it()
        after = json.loads(file.read_text())
        self.assertEqual((after["version"], after["runs"][0]["tool"]["driver"]["name"]),
                         ("2.1.0", "CodeQL"))
        return code, out, after["runs"][0]["results"]

    def run_it(self, *argv: str) -> tuple[int, list[str]]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = tool.main(list(argv) or [str(self.folder)])
        return code, out.getvalue().splitlines()

    def test_ours_stays_and_is_said(self):
        mine = [found("src/rmp/save/save.cpp", 9), found("rmp", None, "py/b")]
        code, out, left = self.report(*mine)
        self.assertEqual((code, left), (0, mine))
        self.assertEqual(out, ["  rmp:1: py/b: of rmp",
                               "  src/rmp/save/save.cpp:9: cpp/a-rule: of src/rmp/save/save.cpp",
                               "  cpp.sarif: 2 in our code"])

    def test_what_is_not_ours_goes_and_is_counted(self):
        code, out, left = self.report(
            found("thirdparty/clay/clay.h"), found("raymob/app/a.cpp"), found("ios/main.m"),
            found("tests/sanitizer_canary.cpp"), found("src/thirdparty/a.cpp"))
        self.assertEqual((code, left), (0, [found("src/thirdparty/a.cpp")]))
        self.assertEqual(out[-1], "  cpp.sarif: 1 in our code, 3 in what is vendored, "
                                  "1 wrong on purpose")

    def test_what_is_wrong_on_purpose_is_there(self):
        for file in tool.ON_PURPOSE:
            self.assertTrue((REPO / file).is_file(), file)
        canaries = {str(p.relative_to(REPO)) for folder in ("tests", "tools")
                    for p in (REPO / folder).rglob("*canar*.cpp")}
        self.assertEqual(set(tool.ON_PURPOSE), canaries)

    def test_every_report_of_the_folder_is_read(self):
        self.report(found("a.cpp"), name="one")
        code, out, _left = self.report(found("thirdparty/b.cpp"), name="two")
        self.assertEqual((code, out[-1]), (0, "  two.sarif: 0 in our code, 1 in what is vendored"))
        self.assertIn("  one.sarif: 1 in our code", out)

    def test_no_report_is_a_failure(self):
        self.assertEqual(self.run_it(), (
            1, [f"  FAIL  there is no .sarif in {self.folder}: the analyzer said nothing"]))
        for text in ("", "[]", "{}", '{"runs": [{}]}', '{"runs": [{"results": [{}]}]}'):
            with self.subTest(text=text):
                (self.folder / "a.sarif").write_text(text)
                code, out = self.run_it()
                self.assertEqual(code, 1)
                self.assertIn("  FAIL  a.sarif is not a report in SARIF: ", out[0])
                self.assertEqual((self.folder / "a.sarif").read_text(), text)

    def test_it_says_how_it_is_used(self):
        self.assertEqual(self.run_it("a", "b"), (1, ["usage: codeql_report.py FOLDER"]))


if __name__ == "__main__":
    unittest.main()
