"""tools/analyzers.py: that the analyzers the README names are the ones CI runs, and when the two that
need a secret may do without it."""

import contextlib
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
import unittest.mock
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools import analyzers as tool  # noqa: E402


class AnalyzersTest(unittest.TestCase):

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def tree(self) -> Path:
        """What `check` reads of the repository, to be broken."""
        for name in {f for a in tool.ANALYZERS for f, _ in a.used} | {"README.md"} | {
                str(p.relative_to(REPO)) for p in tool.scripts(REPO)}:
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(REPO / name, self.root / name)
        return self.root

    def change(self, name: str, old: str, new: str) -> list[str]:
        file = self.root / name
        text = file.read_text()
        self.assertIn(old, text, name)
        file.write_text(text.replace(old, new))
        said = tool.check(self.root)
        file.write_text(text)
        return said

    def test_the_repository_is_as_the_readme_says(self):
        self.assertEqual(tool.check(), [])
        self.assertEqual(tool.check(self.tree()), [])

    def test_a_link_that_is_cut_is_seen(self):
        self.tree()
        for name, old, new, said in (
                (tool.CI, "./rmp ci tidy", "echo", "clang-tidy: nothing in .github/workflows/ci.yml is "),
                (tool.CI, "run: ./rmp ci lint", "# run: ./rmp ci lint", "cppcheck: nothing in "),
                (tool.CI, "./rmp ci ikos", "./rmp ci iko", "IKOS: nothing in "),
                (tool.DEEP, "./rmp ci nightly tsan", "true", "ThreadSanitizer: nothing in "),
                (tool.DEEP, "./rmp ci nightly valgrind", "true", "Valgrind: nothing in "),
                ("rmp.toml", '["address", "undefined"]', '["address"]', "UndefinedBehaviorSanitizer: "),
                (".clang-tidy", "clang-analyzer-*", "clang-analyzer-core*", "clang-tidy: nothing in .clang"),
                ("tools/ci/lint.sh", "bash tools/cppcheck_check.sh", "true", "cppcheck: nothing in tools/ci"),
                ("tools/ci/pvs_studio.sh", "-t sarif", "-t html", "PVS-Studio: nothing in tools/ci"),
                (".github/workflows/pvs-studio.yml", "upload-sarif", "init", "PVS-Studio: nothing in "),
                (".github/workflows/coverity.yml", "./rmp ci coverity submit", "true", "Coverity Scan: nothing"),
                ("tools/ci/coverity.sh", "cov-build --config", "echo --config", "Coverity Scan: nothing"),
                ("tools/ci/coverity.sh", '--target "$game" >', "--target raylib >", "Coverity Scan: nothing"),
                ("tools/ci/coverity.sh", 'ci_fail "Coverity did not capture', 'echo "not captured', "Coverity Scan: nothing"),
                ("tools/ci/coverity.sh", "builds?project=rmp", "builds?project=other", "Coverity Scan: nothing"),
                ("sonar-project.properties", "\nsonar.cfamily", "\n# sonar.cfamily", "SonarQube: nothing"),
                ("sonar-project.properties", "=build/sast/coverage-cxx.xml", "=build/cxx.xml", "SonarQube: nothing"),
                ("tools/ci/sonarqube.sh", "sonar_coverage.py python", "sonar_coverage.py", "SonarQube: nothing")):
            with self.subTest(name=name, old=old):
                problems = self.change(name, old, new)
                self.assertTrue(problems and all(p.startswith(said.split(":")[0]) for p in problems)
                                and problems[0].startswith(said), problems)

    def test_a_file_that_goes_is_seen(self):
        (self.tree() / "tools/ci/sonarqube.sh").unlink()
        self.assertEqual(tool.check(self.root),
                         ["SonarQube: there is no tools/ci/sonarqube.sh, and it is how CI gets to it"])

    def test_one_that_comes_in_has_to_be_named(self):
        self.tree()
        for line, word in (("semgrep --config auto", "semgrep"), ("clang++ -fsanitize=memory a.cpp",
                                                                  "-fsanitize=memory")):
            with self.subTest(line=line):
                self.assertEqual(self.change("tools/ci/tidy.sh", "bash tools/lint.sh",
                                             f"bash tools/lint.sh\n{line}"),
                                 [f"tools/ci/tidy.sh runs `{word}`, and the README does not name it: "
                                  "add it to ANALYZERS in tools/analyzers.py"])
        self.assertEqual(self.change("tools/ci/tidy.sh", "bash tools/lint.sh",
                                     "bash tools/lint.sh\n# semgrep one day\necho mismatch smatches"), [])

    def test_the_readme_names_each_once_in_its_section(self):
        self.tree()
        text = (REPO / "README.md").read_text()
        line = next(x for x in text.splitlines() if x.startswith("- [cppcheck]("))
        valgrind = next(x for x in text.splitlines() if x.startswith("- [Valgrind]("))
        for old, new, said in (
                (line, "- ", ["README.md, `## SAST Tools`: cppcheck is missing"]),
                (line, f"{line}\n{line}", ["README.md, `## SAST Tools`: cppcheck is there twice"]),
                (line, f"{line}\n- [Infer](x) - y",
                 ["README.md, `## SAST Tools`: Infer is not one CI runs"]),
                (valgrind, f"{valgrind}\n- [IKOS](x) - y",
                 ["README.md, `## Dynamic Analysis`: IKOS is not one CI runs"]),
                ("## Dynamic Analysis", "## Something", ["README.md has no `## Dynamic Analysis`"]),
                (" - static code analyzer for", " - a static code analyzer for",
                 ["README.md: `## SAST Tools` does not begin with the line PVS-Studio's licence asks for, "
                  "word for word (PVS_LINE in tools/analyzers.py)"])):
            with self.subTest(said=said):
                self.assertEqual(self.change("README.md", old, new), said)

    def test_a_secret_that_is_there_is_used(self):
        for name in tool.NEEDS:
            code, said = tool.may_run(name, there=True, outside=False)
            self.assertEqual(code, 0)
            self.assertEqual("Take it out of NOT_YET" in said, name in tool.NOT_YET)
        with unittest.mock.patch.object(tool, "NOT_YET", {}):
            self.assertEqual(tool.may_run("SonarQube", there=True, outside=True), (0, ""))

    def test_one_that_is_not_there_is_waited_for_until_it_was(self):
        with unittest.mock.patch.object(tool, "NOT_YET", {"PVS-Studio": "its licence"}):
            code, said = tool.may_run("PVS-Studio", there=False, outside=False)
            self.assertEqual(code, tool.SKIP)
            self.assertIn("waits for its licence, the secret PVS_STUDIO_CREDENTIALS", said)
            self.assertIn("Nothing was analysed", said)
            code, said = tool.may_run("SonarQube", there=False, outside=False)
            self.assertEqual(code, 1)
            self.assertIn("the secret SONAR_TOKEN is not there, and it was", said)
            code, said = tool.may_run("SonarQube", there=False, outside=True)
            self.assertEqual(code, tool.SKIP)
            self.assertIn("from outside the repository", said)

    def test_what_waits_is_one_that_needs_a_secret(self):
        self.assertLessEqual(set(tool.NOT_YET), set(tool.NEEDS))
        self.assertLessEqual(set(tool.NEEDS), {a.name for a in tool.ANALYZERS})
        for name, workflow in (("PVS-Studio", "pvs-studio.yml"), ("SonarQube", "sonarqube.yml")):
            text = (REPO / ".github" / "workflows" / workflow).read_text()
            self.assertIn(f"{tool.NEEDS[name]}: ${{{{ secrets.{tool.NEEDS[name]} }}}}", text)

    def run_it(self, *argv: str, **env: str) -> tuple[int, str]:
        out = io.StringIO()
        keep = {k: v for k, v in os.environ.items() if k not in (*tool.NEEDS.values(), "RMP_FROM_OUTSIDE")}
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out), \
             unittest.mock.patch.dict(os.environ, {**keep, **env}, clear=True):
            code = tool.main(list(argv))
        return code, out.getvalue()

    def test_the_command_reads_the_secret_from_the_environment(self):
        with unittest.mock.patch.object(tool, "NOT_YET", {}):
            self.assertEqual(self.run_it("secret", "SonarQube", SONAR_TOKEN="x"), (0, ""))
            self.assertEqual(self.run_it("secret", "SonarQube", SONAR_TOKEN="")[0], 1)
            self.assertEqual(self.run_it("secret", "SonarQube", RMP_FROM_OUTSIDE="true")[0], tool.SKIP)
            self.assertEqual(self.run_it("secret", "SonarQube", RMP_FROM_OUTSIDE="false")[0], 1)
        code, said = self.run_it("secret", "PVS-Studio", PVS_STUDIO_CREDENTIALS="a name ABCD-KEY")
        self.assertEqual(code, 0)
        self.assertNotIn("ABCD-KEY", said)

    def test_the_database_is_ours_once_each(self):
        def entry(file: str, output: str = "a.o", directory: Path = REPO / "build" / "debug") -> dict:
            return {"directory": str(directory), "command": f"c++ {output}", "file": file}
        mine = entry(str(REPO / "src/main.cpp"), "first.o")
        found = tool.ours_alone([
            entry(str(REPO / "tests/save_test.cpp")), mine, entry(str(REPO / "src/main.cpp"), "again.o"),
            entry("../../tools/rres_pack.c"), entry(str(REPO / "thirdparty/raylib/src/rcore.c")),
            entry(str(REPO / "build/debug/generated.cpp")), entry("/usr/src/other.cpp"),
            entry(str(REPO / "tests/sanitizer_canary.cpp"))], REPO)
        self.assertEqual([(REPO / "build/debug" / e["file"]).resolve().relative_to(REPO).as_posix()
                          for e in found], ["src/main.cpp", "tests/save_test.cpp", "tools/rres_pack.c"])
        self.assertIs(found[0], mine)

        whole, ours = self.root / "all.json", self.root / "folder" / "ours.json"
        whole.write_text(json.dumps([mine]))
        code, said = self.run_it("database", str(whole), str(ours))
        self.assertEqual((code, json.loads(ours.read_text())), (0, [mine]))
        self.assertIn("1 files of ours", said)
        whole.write_text(json.dumps([entry("/usr/src/other.cpp")]))
        self.assertEqual(self.run_it("database", str(whole), str(ours)),
                         (1, f"  FAIL  {whole} compiles nothing of ours\n"))

    def test_the_check_says_what_it_found(self):
        code, said = self.run_it("check")
        self.assertEqual((code, said), (
            0, f"  ok    CI runs the {len(tool.ANALYZERS)} analyzers the README names, and no other\n"))
        with unittest.mock.patch.object(tool, "check", lambda: ["one", "two"]):
            self.assertEqual(self.run_it("check"), (1, "  FAIL  one\n  FAIL  two\n"))

    def test_it_says_how_it_is_used(self):
        for argv in ((), ("secret",), ("secret", "CodeQL"), ("database", "a"), ("check", "it")):
            with self.subTest(argv=argv):
                code, said = self.run_it(*argv)
                self.assertEqual(code, 1)
                self.assertTrue(said.startswith("usage: analyzers.py "), said)


FAKES = {
    "curl": 'while [ "$1" != -o ]; do shift; done; echo "${FAKE_DEB:-a package}" > "$2"; echo "$3" >> "$SAID"',
    "file": 'exit "${FAKE_FILE_STATUS:-0}"',
    "cov-configure": """
echo "configure $*" >> "$SAID"
[ "$3" = --clang ] || { echo "Unknown compiler type $3"; exit 2; }
touch "$2"
""",
    # What the real ones print, read off Actions runs 52953683490 (0 %) and 52958307625.
    # The last lines are in its build-log.txt too, which is what the server reads.
    "cov-build": 'mkdir "$4"; printf "%b" "${FAKE_LOG-2 C/C++ compilation units (100%) are ready for analysis\\n}" '
                 '> "$4/build-log.txt"; shift 4; "$@"; printf "%b" "${FAKE_EMIT:-Emitted 2 C/C++ compilation units (100%) '
                 'successfully}\\n"; exit "${FAKE_COV_STATUS:-0}"',
    "cov-manage-emit": 'for unit in ${FAKE_UNITS:-src/rmp/a.cpp src/rmp/save/b.c}; do\n'
                       '  printf "Translation unit:\\n1 -> %s\\n" "$PWD/$unit"\ndone',
    "clang": "exit 0",
    "clang++": "exit 0",
    "dpkg": 'mkdir -p "$3/usr/bin"',
    "cmake": 'echo "cmake $*" >> "$SAID"; mkdir -p build/debug; echo \'[{"directory": "\'"$PWD"\'", "command": '
             '"c++", "file": "\'"$PWD"\'/src/a.cpp"}]\' > build/debug/compile_commands.json',
    "pvs-studio-analyzer": """
case "$1" in
  credentials) echo "credentials [$4] [$5]" >> "$SAID"; [ "$5" != BAD ] || exit 1; echo licence > "$3" ;;
  analyze) echo "secret [${PVS_STUDIO_CREDENTIALS:-}] $*" >> "$SAID"; [ -s "$5" ] || exit 9
           exit "${FAKE_STATUS:-0}" ;;
  *) echo "pvs-studio-analyzer of a test" ;;
esac""",
    "plog-converter": """
case "$3" in
  json) echo "json $*" >> "$SAID"; echo '{}' > "$7/$5.json" ;;
  sarif) echo "sarif $*" >> "$SAID"
         echo '{"runs": [{"results": [{"ruleId": "V501", "message": {"text": "ours"}, "locations":
           [{"physicalLocation": {"artifactLocation": {"uri": "src/a.cpp"}}}]}, {"ruleId": "V1", "message":
           {"text": "no"}, "locations": [{"physicalLocation": {"artifactLocation": {"uri":
           "thirdparty/b.h"}}}]}]}]}' > "$7/$5.sarif" ;;
esac""",
    "sonar-scanner": 'echo "sonar-scanner $* git=$GIT_CONFIG_VALUE_0" >> "$SAID"; exit "${FAKE_STATUS:-0}"',
}


class ScriptsTest(unittest.TestCase):
    """The analyzer scripts run in a small tree with stand-ins for what they start:
    the real PVS-Studio does nothing without a licence, and the real SonarQube without a token."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve() / "tree"
        for name in ("tools/ci/coverity.sh", "tools/ci/pvs_studio.sh", "tools/ci/sonarqube.sh", "tools/ci/sast.sh", "tools/ci/lib.sh",
                     "tools/analyzers.py", "tools/codeql_report.py", "thirdparty/FROZEN_VERSIONS.md"):
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(REPO / name, self.root / name)
        (self.root / "src").mkdir()
        (self.root / "src/a.cpp").write_text("int a;\n")
        # The two that measure for SonarQube: minutes of tests, and a suite of their own.
        (self.root / "tools/coverage_check.sh").write_text('echo "coverage $*" >> "$SAID"; exit "${FAKE_TESTS:-0}"\n')
        (self.root / "tools/sonar_coverage.py").write_text(
            "import os, sys\nprint('told', *sys.argv[1:], file=open(os.environ['SAID'], 'a'))\n")
        self.said = self.root / "said"
        self.bin = self.root / "bin"
        self.bin.mkdir()
        for name, text in FAKES.items():
            (self.bin / name).write_text(f"#!/usr/bin/env bash\n{text}\n")
            (self.bin / name).chmod(0o755)
        # The package the stand-in "downloads" is the one that is pinned.
        frozen = self.root / "thirdparty/FROZEN_VERSIONS.md"
        frozen.write_text(re.sub(r"(?m)^(pvs_studio_sha256\s+)\S+", r"\g<1>" + hashlib.sha256(
            b"a package\n").hexdigest(), frozen.read_text()))

    def waiting(self, *names: str) -> None:
        file = self.root / "tools/analyzers.py"
        file.write_text(re.sub(r"(?ms)^NOT_YET = \{.*?\}$", "NOT_YET = " + repr(
            {name: "its secret" for name in names}), file.read_text()))

    def job(self, name: str, *args: str, **env: str) -> tuple[int, str, str]:
        self.said.unlink(missing_ok=True)
        base = {k: v for k, v in os.environ.items()
                if not k.startswith(("GITHUB_", "GIT_CONFIG", "CI_", "GITLAB")) and k not in tool.NEEDS.values()}
        # By the shell its first line names, as `rmp ci` starts it.
        shell = "sh" if (self.root / f"tools/ci/{name}.sh").read_text().startswith("#!/bin/sh\n") else "bash"
        run = subprocess.run([shell, f"tools/ci/{name}.sh", *args], cwd=self.root, capture_output=True, text=True,
                             timeout=60, env={**base, "SAID": str(self.said), **env,
                                              "PATH": f"{self.bin}:{os.environ['PATH']}"})
        return run.returncode, run.stdout + run.stderr, self.said.read_text() if self.said.exists() else ""

    def test_coverity_checks_file_before_building(self):
        code, out, said = self.job("coverity", FAKE_FILE_STATUS="127")
        self.assertNotEqual(code, 0)
        self.assertIn("Install the file utility required by cov-build", out)
        self.assertEqual(said, "")

    def small_framework(self) -> Path:
        """Two files of src/rmp, one of them C, and the game's name."""
        (self.root / "tools/configure.py").write_text("print('demo')\n")
        for name in ("src/rmp/a.cpp", "src/rmp/save/b.c", "src/rmp/a.h"):
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).write_text("")
        return self.root / "build/coverity/rmp.tgz"

    def test_coverity_captures_the_game_and_the_framework_with_clang(self):
        archive = self.small_framework()
        code, out, said = self.job("coverity")
        self.assertEqual(code, 0, out)
        self.assertIn("Captured 2 files of src/rmp", out)
        release = [line for line in said.splitlines() if line.startswith("cmake")]
        self.assertEqual(len(release), 3, said)
        for option in ("-DCMAKE_BUILD_TYPE=Release", "-DPRODUCTION_BUILD=ON", "-DCCACHE_PROGRAM= ", "-DRMP_PCH=OFF"):
            self.assertIn(option, release[0])
        self.assertTrue(release[1].endswith("--target raylib") and release[2].endswith("--target demo"), said)
        self.assertRegex(said, r"(?m)^configure --config \S+ --clang$")
        with tarfile.open(archive) as capture:
            self.assertEqual(sorted(capture.getnames()), ["cov-int", "cov-int/build-log.txt"])
        self.assertIn("build-log.txt says: 2 C/C++ compilation units (100%) are ready for analysis", out)
        self.assertEqual([p.name for p in archive.parent.iterdir()], ["rmp.tgz"], "what it built is taken away")

    def test_coverity_is_red_when_a_file_of_ours_is_not_captured(self):
        """The job was green having captured none: cov-build ends with 0, and lists what it could not read."""
        archive = self.small_framework()
        whole = "Emitted 2 C/C++ compilation units (100%) successfully"
        for env, said in (
                (dict(FAKE_EMIT="[WARNING] Emitted 0 C/C++ compilation units (0%) successfully"), "could not read every"),
                (dict(FAKE_EMIT="Emitted 1 C/C++ compilation units (50%) successfully"), "could not read every"),
                (dict(FAKE_EMIT="Emitted 0 C/C++ compilation units (100%) successfully"), "could not read every"),
                (dict(FAKE_EMIT="No files were emitted"), "could not read every"),
                (dict(FAKE_EMIT=whole + "\\n[WARNING] Recoverable errors were encountered during 1 of these C/C++ "
                                "compilation units."), "read a file with errors"),
                (dict(FAKE_UNITS="src/rmp/a.cpp"), "did not capture src/rmp/save/b.c"),
                (dict(FAKE_UNITS="other/src/rmp/a.cpp.old src/rmp/save/b.c"), "did not capture src/rmp/a.cpp"),
                (dict(FAKE_UNITS="thirdparty/raylib/example.cpp"), "did not capture src/rmp"),
                # The server goes by the archive's own log, whatever was printed.
                (dict(FAKE_LOG="0 C/C++ compilation units (0%) are ready for analysis"), "would refuse this capture"),
                (dict(FAKE_LOG="0 C/C++ compilation units (100%) are ready for analysis"), "would refuse this capture"),
                (dict(FAKE_LOG="[STATUS] 0 C/C++ compilation units (100%) are ready for analysis"),
                 "would refuse this capture"),
                (dict(FAKE_LOG="9 C/C++ compilation units (85%) are ready for analysis"), "would refuse this capture"),
                (dict(FAKE_LOG="2 C/C++ compilation units (100%) are ready for analysis\\n"
                               "1 C/C++ compilation units (50%) are ready for analysis\\n"), "would refuse this capture"),
                (dict(FAKE_LOG=""), "nothing of what is ready"),
                (dict(FAKE_COV_STATUS="3"), "cov-build failed")):
            with self.subTest(env=env):
                archive.parent.mkdir(parents=True, exist_ok=True)
                archive.write_bytes(b"of another day")
                code, out, _ = self.job("coverity", **env)
                self.assertNotEqual(code, 0, out)
                self.assertRegex(out, rf"FAIL in .*{said}")
                self.assertFalse(archive.exists(), "an old capture is not there to be sent")

    def test_coverity_is_posix_sh_from_its_first_line(self):
        script = REPO / "tools/ci/coverity.sh"
        self.assertTrue(script.read_text().startswith("#!/bin/sh\n"))
        for shell in filter(shutil.which, ("dash", "busybox", "bash")):
            command = [shell, "sh"] if shell == "busybox" else [shell]
            for name in (script, REPO / "tools/ci/lib.sh"):
                got = subprocess.run([*command, "-n", str(name)], capture_output=True, text=True)
                self.assertEqual(got.returncode, 0, f"{shell} {name.name}: {got.stderr}")
        self.assertNotIn("shell: bash", (REPO / ".github/workflows/coverity.yml").read_text())

    def test_coverity_is_sent_nothing_it_would_refuse(self):
        for log in ("0 C/C++ compilation units (0%) are ready for analysis\n", "", None):
            with self.subTest(log=log):
                code, out, said = self.submitted("Build successfully submitted.", "200", log=log)
                self.assertNotEqual(code, 0, out)
                self.assertIn("would refuse this capture", out)
                self.assertEqual(said, "", "curl was started")

    def submitted(self, answer: str, status: str, exits: int = 0,
                  log: str | None = "65 C/C++ compilation units (100%) are ready for analysis\n") -> tuple[int, str, str]:
        archive = self.root / "build/coverity/rmp.tgz"
        archive.parent.mkdir(parents=True, exist_ok=True)
        with tarfile.open(archive, "w:gz") as capture:
            if log is not None:
                entry = tarfile.TarInfo("cov-int/build-log.txt")
                entry.size = len(log.encode())
                capture.addfile(entry, io.BytesIO(log.encode()))
        # The words, and then what -w asks for: the real one's order.
        (self.bin / "curl").write_text('#!/bin/bash\necho "$*" > "$SAID"\n'
                                       'printf "%s\\n%s" "$ANSWER" "$STATUS"\nexit "$EXITS"\n')
        return self.job("coverity", "submit", ANSWER=answer, STATUS=status, EXITS=str(exits),
                        COVERITY_SCAN_TOKEN="the-token", COVERITY_SCAN_EMAIL="test@example.org", CI_COMMIT_SHA="abc")

    def test_coverity_submit_uses_the_gitlab_revision(self):
        for status in ("200", "201"):
            code, out, said = self.submitted("Build successfully submitted.", status)
            self.assertEqual(code, 0, out)
            self.assertIn("version=abc", said)
            self.assertIn("file=@build/coverity/rmp.tgz", said)
            self.assertNotIn("the-token", out)

    def test_coverity_submit_is_red_unless_coverity_says_it_took_the_build(self):
        taken = "Build successfully submitted."
        for answer, status, exits, said in (
                ("The build submission quota for this project has been reached.", "200", 0, "did not say that it took"),
                ("", "200", 0, "did not say that it took"),
                ("Build was not successfully submitted", "201", 0, "did not say that it took"),
                ("Access denied", "401", 0, "Unexpected response from Coverity: 401"),
                (taken, "302", 0, "Unexpected response from Coverity: 302"),
                (taken, "500", 0, "Unexpected response from Coverity: 500"),
                (taken, "200", 28, "the upload to Coverity did not end")):
            with self.subTest(answer=answer, status=status, exits=exits):
                code, out, _ = self.submitted(answer, status, exits)
                self.assertNotEqual(code, 0, out)
                self.assertIn(said, out)
                if not exits:
                    self.assertIn(answer, out, "its own words are in the log")
                self.assertNotIn("Submitted abc", out)

    def test_without_its_secret_nothing_is_started(self):
        for name, whose in (("pvs_studio", "PVS-Studio"), ("sonarqube", "SonarQube")):
            with self.subTest(job=name):
                self.waiting("PVS-Studio", "SonarQube")
                code, out, started = self.job(name)
                self.assertEqual((code, started), (0, ""), out)
                self.assertIn(f"{whose}: waits for its secret, the secret {tool.NEEDS[whose]}", out)
                self.waiting()
                code, out, started = self.job(name)
                self.assertEqual((code, started), (1, ""), out)
                self.assertIn("is not there, and it was", out)
                code, out, started = self.job(name, RMP_FROM_OUTSIDE="true")
                self.assertEqual((code, started), (0, ""), out)
        self.assertFalse((self.root / "build/ci/outputs.env").exists())

    def test_pvs_studio_from_its_package_to_its_report(self):
        self.waiting()
        code, out, started = self.job("pvs_studio", PVS_STUDIO_CREDENTIALS="A Long Name AAAA-BBBB")
        self.assertEqual(code, 0, out)
        self.assertNotIn("AAAA-BBBB", out)
        version = re.search(r"(?m)^pvs_studio\s+(\S+)", (REPO / "thirdparty/FROZEN_VERSIONS.md").read_text())[1]
        download, licence, configure, analysis, relative, sarif = started.splitlines()
        self.assertEqual(download, "https://files.pvs-studio.com/deb/pool/pvs-studio/p/pvs-studio/"
                                   f"pvs-studio-{version}-amd64.deb")
        self.assertEqual(licence, "credentials [A Long Name] [AAAA-BBBB]")
        self.assertIn("-DBUILD_TESTS=ON -DRMP_BUILD_EXAMPLES=ON -DRMP_SANITIZE=OFF -DCCACHE_PROGRAM=", configure)
        self.assertTrue(analysis.startswith("secret [] analyze -f build/sast/compile_commands.json "), analysis)
        for folder in ("thirdparty", "raymob", "ios"):
            self.assertIn(f"-e {self.root}/{folder}", analysis)
        self.assertIn(f"-R toRelative -r {self.root}", relative)
        self.assertTrue(sarif.endswith("-r file://"), sarif)
        self.assertIn("src/a.cpp:1: V501: ours", out)
        self.assertIn("1 in our code, 1 in what is vendored", out)
        self.assertNotIn("thirdparty/b.h", (self.root / "build/pvs-studio/sarif/pvs-studio.sarif").read_text())
        self.assertEqual((self.root / "build/ci/outputs.env").read_text(), "report=true\n")
        self.assertFalse((self.root / "build/pvs-studio/licence").exists())

    def test_what_pvs_studio_ends_with_is_said(self):
        self.waiting()
        for env, code, said in (
                ({"FAKE_STATUS": "2"}, 0, "its licence ends in less than a month"),
                ({"FAKE_STATUS": "1"}, 1, "PVS-Studio failed (status 1)"),
                ({"FAKE_STATUS": "3"}, 1, "could not analyse some of the files"),
                ({"FAKE_STATUS": "5"}, 1, "licence has ended"),
                ({"FAKE_STATUS": "7"}, 1, "found nothing to analyse"),
                ({"FAKE_DEB": "another"}, 1, "is not the PVS-Studio that thirdparty/FROZEN_VERSIONS.md pins"),
                ({"PVS_STUDIO_CREDENTIALS": "name BAD"}, 1, "does not take the licence")):
            with self.subTest(env=env):
                shutil.rmtree(self.root / "build", ignore_errors=True)
                got, out, _ = self.job("pvs_studio", **{"PVS_STUDIO_CREDENTIALS": "name KEY", **env})
                self.assertEqual(got, code, out)
                self.assertIn(said, out)
                self.assertEqual((self.root / "build/ci/outputs.env").exists(), code == 0)

    def test_sonarqube_is_sent_the_code(self):
        self.waiting()
        code, out, started = self.job("sonarqube", SONAR_TOKEN="a-token")
        self.assertEqual(code, 0, out)
        self.assertNotIn("a-token", out)
        self.assertEqual(started.splitlines()[-4:], [
            "coverage --measure",
            "told cxx", "told python",
            f"sonar-scanner -Dsonar.scanner.javaExePath=/opt/sonar-scanner/jre/bin/java git={self.root}"])
        self.assertTrue((self.root / "build/sast/compile_commands.json").is_file())
        code, out, _ = self.job("sonarqube", SONAR_TOKEN="a-token", FAKE_STATUS="2")
        self.assertEqual(code, 1)
        self.assertIn("Administration, Analysis Method", out)
        # Tests that fail measure nothing, and a coverage of nothing is not sent.
        code, out, started = self.job("sonarqube", SONAR_TOKEN="a-token", FAKE_TESTS="1")
        self.assertEqual(code, 1, out)
        self.assertNotIn("sonar-scanner", started)

    def test_a_secret_that_was_waited_for_is_said_to_be_here(self):
        self.waiting("SonarQube")
        code, out, _ = self.job("sonarqube", SONAR_TOKEN="a-token")
        self.assertEqual(code, 0, out)
        self.assertIn("Take it out of NOT_YET in tools/analyzers.py", out)


if __name__ == "__main__":
    unittest.main()
