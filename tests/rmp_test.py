"""Tests for the `rmp` command: tools/rmp.py and its three launchers.

Run with:  python3 -m unittest discover -s tests -p rmp_test.py

Most of these run tools/rmp.py's own functions with the one door every command
goes through -- Ctx.run -- replaced by a recorder, so what a command WOULD run is
asserted without a compiler. `push` and `deploy` run against a real git, in a
temporary repository with a bare one as its origin, and a fake `gh` on PATH.
"""

from __future__ import annotations

import ast
import base64
import concurrent.futures
import contextlib
import copy
import hashlib
import importlib.util
import io
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import textwrap
import time
import tokenize
import types
import unittest
import unittest.mock
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
RMP_PY = REPO / "tools" / "rmp.py"

# As `tools.rmp`: the name mutmut gives the file (tools/mutation.sh).
spec = importlib.util.spec_from_file_location("tools.rmp", RMP_PY)
rmp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rmp)

IN_BUILD_IMAGE = Path("/etc/rmp-image-build.json").is_file()


def quiet():
    return contextlib.redirect_stdout(io.StringIO())


def call(argv, cwd=REPO):
    """main(), with what it printed."""
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = rmp.main(argv, cwd=Path(cwd))
    return code, out.getvalue(), err.getvalue()


class Recorder:
    """Stands in for Ctx.run: records the argv, answers with what it is told. As strict as
    the real one: a failure nobody said to let by is a refusal, and what a program prints
    is given only to who asked for it."""

    def __init__(self, answers=None):
        self.calls = []
        self.cwds = []
        self.answers = answers or {}

    def __call__(self, ctx, argv, cwd=None, env=None, check=True, capture=False):
        argv = [str(a) for a in argv]
        self.calls.append((argv, env))
        self.cwds.append(Path(cwd or ctx.root))
        code, out = 0, ""
        for needle, answer in self.answers.items():
            if needle in " ".join(argv):
                # An answer is (status, output), or what gives one from the
                # environment the program was started with.
                code, out = answer(env or {}) if callable(answer) else answer
                break
        if check and code != 0:
            if capture:
                sys.stdout.write(out)
            raise rmp.Refused(f"`{' '.join(argv)}` failed (exit {code})")
        return subprocess.CompletedProcess(argv, code, out if capture else None, None)


@contextlib.contextmanager
def recording(answers=None, remembers=False):
    """Every program rmp would start, written down instead. Unless `remembers`, no build
    folder is taken for configured nor said to be: cwd may be this repository, whose
    build/debug is a real one."""
    rec = Recorder(answers)
    original = rmp.Ctx.run, rmp.configured_name, rmp.remember_configured
    rmp.Ctx.run = lambda self, *a, **k: rec(self, *a, **k)
    if not remembers:
        rmp.configured_name = lambda ctx, folder: None
        rmp.remember_configured = lambda ctx, folder, name: None
    try:
        yield rec
    finally:
        rmp.Ctx.run, rmp.configured_name, rmp.remember_configured = original


@contextlib.contextmanager
def windows(yes=True):
    original = rmp.on_windows
    rmp.on_windows = lambda: yes
    try:
        yield
    finally:
        rmp.on_windows = original


def fake_project(root: Path, framework=False, name="demo"):
    root.mkdir(parents=True, exist_ok=True)
    (root / rmp.TOML).write_text(f'[project]\nname = "{name}"\n')
    (root / "tools").mkdir(exist_ok=True)
    if framework:
        (root / "tests").mkdir(exist_ok=True)
        (root / rmp.FRAMEWORK_MARKER).write_text("")
    return root


class WebServeTest(unittest.TestCase):
    """tools/web_serve.py serves a web build cross-origin isolated -- the two
    headers without which a threaded page has no SharedArrayBuffer -- and the
    module as application/wasm, on 127.0.0.1."""

    @classmethod
    def setUpClass(cls):
        spec = importlib.util.spec_from_file_location("tools.web_serve",
                                                      REPO / "tools" / "web_serve.py")
        cls.tool = importlib.util.module_from_spec(spec)
        sys.modules["tools.web_serve"] = cls.tool
        spec.loader.exec_module(cls.tool)

    def test_every_file_is_served_isolated_and_the_module_as_wasm(self):
        import threading
        import urllib.request
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "demo.html").write_text("<html></html>")
            (Path(tmp) / "demo.wasm").write_bytes(b"\0asm\x01\0\0\0")
            (Path(tmp) / "demo.worker.js").write_text("// w")
            httpd = self.tool.server(Path(tmp), 0)
            thread = threading.Thread(target=httpd.serve_forever, daemon=True)
            thread.start()
            try:
                self.assertEqual(httpd.server_address[0], "127.0.0.1")
                port = httpd.server_address[1]
                for name, kind in (("demo.html", "text/html"), ("demo.wasm", "application/wasm"),
                                   ("demo.worker.js", "text/javascript")):
                    with self.subTest(file=name):
                        with urllib.request.urlopen(f"http://127.0.0.1:{port}/{name}") as got:
                            self.assertEqual(got.headers["Cross-Origin-Opener-Policy"], "same-origin")
                            self.assertEqual(got.headers["Cross-Origin-Embedder-Policy"],
                                             "require-corp")
                            self.assertEqual(got.headers["Content-Type"].split(";")[0], kind)
                            self.assertEqual(got.headers["Cache-Control"], "no-store")
            finally:
                httpd.shutdown()
                httpd.server_close()

    def test_a_folder_that_is_not_there_is_said(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(self.tool.main(["/nonexistent/build/web"]), 1)
        self.assertIn("build the web first", err.getvalue())

    def test_a_game_gets_it(self):
        self.assertEqual(rmp.classify("tools/web_serve.py")[0], "include")


class HelpTest(unittest.TestCase):
    """Every command has a page, and every page is true."""

    def test_every_command_has_a_page_and_a_handler(self):
        for name, c in rmp.COMMANDS.items():
            with self.subTest(command=name):
                self.assertTrue(c.summary and c.sentence)
                self.assertTrue(2 <= len(c.examples) <= 4, c.examples)
                self.assertTrue(callable(c.handler))
                self.assertTrue(c.usage.split()[0] == name)

    def test_every_example_is_a_command_line_rmp_accepts(self):
        """A page that shows `rmp tset` would be a page that lies."""
        for name, c in rmp.COMMANDS.items():
            for cmdline, _ in c.examples:
                if not cmdline.startswith("rmp "):
                    continue
                words = cmdline.split()[1:]
                with self.subTest(example=cmdline):
                    self.assertIn(words[0], rmp.COMMANDS)
                    if words[0] == "test" and len(words) > 1:
                        self.assertIn(words[1], [s.name for s in rmp.STAGES])

    def test_help_is_ascii_and_fits_78_columns(self):
        for mode in ("framework", "game"):
            texts = [rmp.usage_text(mode)] + [rmp.page(n, mode) for n in rmp.COMMANDS]
            for text in texts:
                for line in text.splitlines():
                    with self.subTest(mode=mode, line=line):
                        self.assertTrue(line.isascii())
                        self.assertLessEqual(len(line), 78)

    def test_the_four_spellings_of_help_are_one(self):
        outs = {call(argv)[1] for argv in ([], ["-h"], ["--help"], ["help"])}
        self.assertEqual(len(outs), 1)
        self.assertTrue(next(iter(outs)).startswith("usage: rmp"))
        self.assertEqual(call(["-h"])[0], 0)

    def test_a_page_three_ways(self):
        pages = {call(argv)[1] for argv in (["help", "deploy"], ["deploy", "-h"],
                                            ["deploy", "--help"])}
        self.assertEqual(len(pages), 1)
        self.assertIn("rmp deploy 1.2.0", next(iter(pages)))

    def test_maintainer_commands_are_listed_in_the_framework_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            _, out, _ = call(["help"], cwd=game)
            self.assertNotIn("lint", out)
            self.assertNotIn("framework only", out)
        _, out, _ = call(["help"])
        self.assertIn("framework only:", out)
        self.assertIn("lint [fix]", out)

    def test_help_test_names_the_stages_of_the_project(self):
        _, out, _ = call(["help", "test"])
        for stage in rmp.stages_for("framework"):
            self.assertIn(stage.name, out)
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            _, out, _ = call(["help", "test"], cwd=game)
            self.assertIn("smoke", out)
            self.assertNotIn("naming", out)

    def test_help_for_nothing_is_a_usage_error(self):
        self.assertEqual(call(["help", "nosuch"])[0], 2)

    def test_no_page_says_ci_runs_what_a_games_ci_does_not(self):
        """`rmp help fmt` called `rmp fmt check` "what CI runs"; a game's CI
        does not check formatting -- the fmt stage is the framework's."""
        stages = {s.name: s for s in rmp.STAGES}
        self.assertEqual(stages["fmt"].scope, "framework")
        self.assertNotIn("CI", rmp.page("fmt", "game"))


class AnalyzeTest(unittest.TestCase):
    """`rmp analyze` is a game's and reads the player's code alone: here,
    which part is run and what is made of it, with stand-ins for the parts. What each reads
    is tests/analyze_test.py's and CppcheckCheckTest's."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.ran = []
        self.status = {}

    def analyze(self, *args, installed=("clang-tidy", "cppcheck")):
        for name in ("clang-tidy", "cppcheck"):
            path = self.bin / name
            if name in installed:
                path.write_text("#!/bin/sh\n")
                path.chmod(0o755)
            elif path.exists():
                path.unlink()

        def run(argv, **kwargs):
            part = "cppcheck" if "cppcheck_check.sh" in argv[-1] else " ".join(argv[1:]) \
                if {"tools/prove.py", "tools/configure.py"} & set(argv) else argv[-1]
            self.ran.append(part)
            return subprocess.CompletedProcess(argv, self.status.get(part, 0))
        ctx = types.SimpleNamespace(root=self.root, python=sys.executable, bash=lambda: "bash", run=run)
        out = io.StringIO()
        self.ran = []
        with unittest.mock.patch.dict(os.environ, {"PATH": str(self.bin)}), contextlib.redirect_stdout(out):
            return rmp.cmd_analyze(ctx, list(args)), out.getvalue()

    def test_all_of_it_or_one_part(self):
        for args, ran in (((), ["cppcheck", "tidy"]), (("all",), ["cppcheck", "tidy"]),
                          (("tidy",), ["tidy"]), (("csa",), ["csa"]), (("cppcheck",), ["cppcheck"])):
            with self.subTest(args=args):
                code, out = self.analyze(*args)
                self.assertEqual((code, self.ran), (0, ran), out)
                self.assertEqual(re.findall(r"^== (\w+) ==$", out, re.M), ran)
        for args in (("fix",), ("tidy", "csa"), ("tidy", "esbmc"), ("all", "damage")):
            with self.subTest(args=args), self.assertRaises(rmp.Usage):
                self.analyze(*args)

    def test_esbmc_is_asked_for_by_its_name(self):
        """It proves what the author claims, so it is in no `all`, and
        what follows it is the proofs that are asked for."""
        for args, asked in ((("esbmc",), "tools/prove.py"),
                            (("esbmc", "damage", "bag"), "tools/prove.py damage bag")):
            with self.subTest(args=args):
                code, out = self.analyze(*args)
                self.assertEqual((code, self.ran), (0, ["tools/configure.py", asked]), out)
        self.status = {"tools/prove.py": 1}
        with self.assertRaisesRegex(rmp.Refused, "^not everything in tests/prove/ is proved"):
            self.analyze("esbmc")

    def test_every_part_is_run_whatever_the_first_found(self):
        self.status = {"cppcheck": 1}
        with self.assertRaisesRegex(rmp.Refused, "^cppcheck found something in your code"):
            self.analyze()
        self.assertEqual(self.ran, ["cppcheck", "tidy"])
        self.status = {"cppcheck": 1, "tidy": 1}
        with self.assertRaisesRegex(rmp.Refused, "^cppcheck and tidy found something"):
            self.analyze()

    def test_with_nothing_to_read_it_with_it_did_not_pass(self):
        """One is enough, and the part that lacks its own says so; none is a failure."""
        self.assertEqual(self.analyze(installed=("clang-tidy",))[0], 0)
        self.assertEqual(self.ran, ["cppcheck", "tidy"])
        with self.assertRaisesRegex(rmp.Refused, "cppcheck and clang-tidy are not installed, so "
                                                 "nothing read your code. `rmp doctor`"):
            self.analyze(installed=())
        self.assertEqual(self.ran, [])
        with self.assertRaisesRegex(rmp.Refused, "^clang-tidy is not installed"):
            self.analyze("csa", installed=("cppcheck",))

    def test_it_is_a_games_and_lint_the_frameworks(self):
        """Each refuses the other's project, and says what is asked there."""
        code, out, err = call(["analyze"])
        self.assertEqual(code, 2, out)
        self.assertIn("rmp: analyze is a game's command; this is the framework", err)
        self.assertIn("`rmp lint`, `rmp test cppcheck` and `rmp test prove`", err)
        self.assertNotIn("analyze", rmp.usage_text("framework"))
        self.assertIn("analyze [all|tidy|csa|cppcheck|esbmc]", rmp.usage_text("game"))
        said = json.loads(call(["help", "--json"])[1])["commands"]
        self.assertEqual([c["name"] for c in said if c["game_only"]], ["analyze"])

    def test_cppcheck_is_not_asked_twice_of_a_game(self):
        """A game's `rmp test` says whether it works; what is wrong in its code, analyze."""
        self.assertNotIn("cppcheck", [s.name for s in rmp.stages_for("game")])
        self.assertIn("cppcheck", [s.name for s in rmp.stages_for("framework") if s.in_all])

    def test_a_games_ci_asks_for_both_and_the_frameworks_does_not(self):
        lint = (REPO / "tools" / "ci" / "lint.sh").read_text()
        scopes = {name: (scope, body) for scope, name, body in script_stages(lint)}
        self.assertEqual(scopes["cppcheck"][0], "framework")
        self.assertEqual(scopes["analyze"][0], "game")
        self.assertIn("RMP_REQUIRE_CPPCHECK=1 RMP_REQUIRE_CLANG_TIDY=1", scopes["analyze"][1])
        self.assertIn("python3 tools/rmp.py analyze", scopes["analyze"][1])
        self.assertEqual(scopes["prove"][0], "game")
        self.assertIn("RMP_REQUIRE_ESBMC=1 python3 tools/rmp.py analyze esbmc", scopes["prove"][1])

    def test_a_games_ci_proves_what_the_game_claims_when_it_claims_something(self):
        """Most games have no tests/prove/, and their CI says so and goes on."""
        (self.root / "tools" / "ci").mkdir(parents=True)
        for name in ("lib.sh", "stages.sh", "lint.sh"):
            shutil.copy(REPO / "tools" / "ci" / name, self.root / "tools" / "ci" / name)
        (self.root / "tools" / "rmp.py").write_text(
            "import os, sys\n"
            "print('game' if sys.argv[1:] == ['--mode'] else\n"
            "      f\"ran {' '.join(sys.argv[1:])} {os.environ.get('RMP_REQUIRE_ESBMC')}\")\n")

        def stage():
            return subprocess.run(["bash", "tools/ci/lint.sh", "prove"], cwd=self.root,
                                  capture_output=True, text=True, stdin=subprocess.DEVNULL)
        got = stage()
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertIn("skip  no tests/prove/*.cpp", got.stdout)
        self.assertNotIn("ran ", got.stdout)
        (self.root / "tests" / "prove").mkdir(parents=True)
        (self.root / "tests" / "prove" / "damage.cpp").write_text("void prove_it() {\n}\n")
        got = stage()
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertIn("ran analyze esbmc 1", got.stdout)


class DoctorTest(unittest.TestCase):
    """`rmp doctor`: what a build needs and what some commands need, each one
    asked of the tool itself, green when it is here and, when it is not, with
    what it is for and the command that gets it on this system -- the same
    names install.sh prints. It fails only when a build cannot run. Run here
    against stand-in tools on a PATH of their own."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.cwd = self.root / "nowhere"
        self.cwd.mkdir()
        env = {"PATH": str(self.bin), "DISPLAY": ":0", "NO_COLOR": "1"}
        for name in ("RMP_DRM", "EMSDK", "ANDROID_HOME", "ANDROID_SDK_ROOT", "JAVA_HOME",
                     "SUDO_USER", "SSH_CONNECTION", "SSH_CLIENT", "SSH_TTY", "WAYLAND_DISPLAY"):
            os.environ.pop(name, None)
        patcher = unittest.mock.patch.dict(os.environ, env)
        patcher.start()
        self.addCleanup(patcher.stop)
        for target, value in (("system_name", lambda: "Linux"), ("terminal_name", lambda: None)):
            p = unittest.mock.patch.object(rmp, target, value)
            p.start()
            self.addCleanup(p.stop)

    def tool(self, name: str, says: str = "", code: int = 0):
        path = self.bin / name
        path.write_text(f"#!/bin/sh\nprintf '%s\\n' '{says}'\nexit {code}\n")
        path.chmod(0o755)

    def a_machine_that_builds(self):
        self.tool("git", "git version 2.47.0")
        self.tool("cmake", "cmake version 3.31.2")
        self.tool("ninja", "1.12.1")
        self.tool("c++", "c++ (GCC) 14.2.0")
        self.tool("pkg-config")
        self.tool("apt-get")
        self.tool("sudo")

    def doctor(self, cwd=None):
        return call(["doctor"], cwd=cwd or self.cwd)

    def test_a_machine_with_what_a_build_needs_passes(self):
        self.a_machine_that_builds()
        code, out, _ = self.doctor()
        self.assertEqual(code, rmp.OK, out)
        for line in ("ok      git  (git version 2.47.0)", "ok      CMake 3.30+  (cmake version 3.31.2)",
                     "ok      X11 headers", "Everything a build needs is here."):
            self.assertIn(line, out)
        self.assertNotIn("MISSING", out)
        # What the optional half lacks says what it is for and how to get it.
        self.assertIn("--      ccache  -- rebuilds that compile only what changed", out)
        self.assertIn("get it: sudo apt install ccache", out)
        self.assertIn("get it: https://emscripten.org/", out)

    def test_a_compiler_that_is_too_old_is_missing_and_says_which_is_not(self):
        for said, wrong in (
                ("c++ (GCC) 9.5.0", "GCC 10"),
                ("c++ (Debian 9.3.0-10) 9.3.0", "GCC 10"),
                ("c++ (Ubuntu 10.5.0-1ubuntu1) 10.5.0", ""),
                ("x86_64-w64-mingw32-g++ (GCC) 12-posix", ""),
                ("Ubuntu clang version 14.0.0-1ubuntu1.1", "Clang 16"),
                ("clang version 16.0.6 (https://example.com/llvm 1.2.3)", ""),
                ("Apple clang version 14.0.3 (clang-1403.0.22.14.1)", "Xcode 16"),
                ("Apple clang version 21.0.0 (clang-2100.0.1)", ""),
                ("a compiler nobody has heard of", "")):
            with self.subTest(said=said):
                self.a_machine_that_builds()
                self.tool("c++", said)
                code, out, _ = self.doctor()
                self.assertEqual(code, rmp.FAILED if wrong else rmp.OK, out)
                self.assertIn(said, out)
                if wrong:
                    self.assertIn("MISSING a C++ compiler", out)
                    self.assertIn(f"too old for C++20, which needs {wrong}", out)
        for said, name, version in (
                ("Microsoft (R) C/C++ Optimizing Compiler Version 19.44.35207 for x64", "MSVC", [19, 44, 35207]),
                ("g++ (Ubuntu 13.3.0-6ubuntu2~24.04) 13.3.0", "GCC", [13, 3, 0]),
                ("g++-10 (Ubuntu 10.5.0-4ubuntu2) 10.5.0", "GCC", [10, 5, 0])):
            self.assertEqual(rmp.compiler_and_version(said), (name, version))

    def test_what_a_project_is_in_decides_the_compiler(self):
        project = self.root / "game"
        project.mkdir()
        for text, wanted in (("[project]\ncpp_version = 23\n", 23), ("[project]\ncpp_version = 20\n", 20),
                             ("[project]\nname = 'x'\n", 20), ("", 20), ("[project]\ncpp_version = '23'\n", 20),
                             ("[project]\ncpp_version = 99\n", 20), ("project = 3\n", 20), ("[", 20)):
            with self.subTest(toml=text):
                (project / "rmp.toml").write_text(text)
                self.assertEqual(rmp.project_cpp_version(project), wanted)
        self.assertEqual(rmp.project_cpp_version(None), 20)
        self.assertEqual(rmp.project_cpp_version(self.root / "nothing"), 20)
        self.assertEqual(rmp.compiler_too_old("g++ (GCC) 11.4.0", 20), "")
        self.assertIn("needs GCC 12", rmp.compiler_too_old("g++ (GCC) 11.4.0", 23))
        self.assertEqual(rmp.compiler_too_old("g++ (GCC) 12.0.0", 23), "")
        self.assertEqual(rmp.compiler_too_old(None, 23), "")

    def test_what_is_there_is_said_with_its_version_and_where_it_is(self):
        self.a_machine_that_builds()
        names = {"podman": "podman or docker", "ccache": "ccache", "mold": "mold", "ld.lld": "lld", "tcc": "tcc",
                 "emcc": "emsdk (Emscripten)", "x86_64-w64-mingw32-g++": "MinGW-w64", "wine": "Wine", "upx": "UPX",
                 "clang-cl": "clang-cl and lld-link", "gh": "GitHub CLI", "clangd": "clangd", "esbmc": "ESBMC",
                 "clang-format": "clang-format", "clang-tidy": "clang-tidy", "cppcheck": "cppcheck"}
        for tool in names:
            self.tool(tool, f"{tool} 1.2")
        for tool in ("rsync", "ssh"):
            self.tool(tool, f"{tool} 3.4")
        self.tool("java", 'openjdk version "17.0.1"')
        (self.root / "sdk" / "ndk" / "28.2").mkdir(parents=True)
        (self.root / "sdk" / "ndk" / "27.1").mkdir()
        with unittest.mock.patch.dict(os.environ, EMSDK="x", ANDROID_HOME=str(self.root / "sdk")), \
                unittest.mock.patch.object(rmp.platform, "machine", lambda: "x86_64"):
            code, out, _ = self.doctor()
        self.assertEqual(code, rmp.OK, out)
        version = ".".join(str(n) for n in sys.version_info[:3])
        for said in (f"Python 3.11+  ({version}, {sys.executable})", f"Ninja  (1.12.1, {self.bin / 'ninja'})",
                     f"a C++ compiler  (c++ (GCC) 14.2.0, {self.bin / 'c++'})",
                     *(f"{name}  ({tool} 1.2, {self.bin / tool})" for tool, name in names.items()),
                     f"Android SDK and NDK  ({self.root / 'sdk'}, NDK 28.2)", "rsync and ssh  (rsync 3.4)",
                     f'JDK 17+  (openjdk version "17.0.1", {self.bin / "java"})'):
            self.assertIn(f"  ok      {said}\n", out)
        self.assertEqual(re.findall(r"^  --      (.*?)  -- ", out, re.M), ["valgrind", "rr"])
        self.assertTrue(out.startswith("rmp doctor: Linux, the desktop, apt-get\n\nRequired, to build and run a game "
                                        "here\n"), out)

    def test_too_old_is_not_there_and_says_what_it_is(self):
        self.a_machine_that_builds()
        for said, enough in (("cmake version 3.30.0", True), ("cmake version 3.29.9", False),
                             ("cmake version 4.0.0", True), ("cmake version 3.4", False)):
            self.tool("cmake", said)
            code, out, _ = self.doctor()
            with self.subTest(said=said):
                self.assertIn(f"  ok      CMake 3.30+  ({said})\n" if enough else
                              f"  MISSING CMake 3.30+\n           {said}: older than 3.30\n", out)
                self.assertEqual(code, rmp.OK if enough else rmp.FAILED)
                self.assertTrue(out.endswith("Everything a build needs is here.\n" if enough else
                                             "A build here still needs: CMake 3.30+.\n"), out)
        for said, row in (("openjdk 16.0.2", f"openjdk 16.0.2: older than 17, {self.bin / 'java'}"),
                          ("", f"?: older than 17, {self.bin / 'java'}")):
            self.tool("java", said)
            self.assertIn(f"  --      JDK 17+  -- Gradle, for rmp android\n           {row}\n", self.doctor()[1])
        for name in ("sdk", "none"):
            (self.root / "sdk").mkdir(exist_ok=True)
            with unittest.mock.patch.dict(os.environ, ANDROID_HOME=str(self.root / name)):
                self.assertIn("  --      Android SDK and NDK  -- rmp android and rmp package android\n"
                              f"           {self.root / name}, no NDK in it\n", self.doctor()[1])
        self.assertIn("           ANDROID_HOME is not set\n", self.doctor()[1])
        # A tool that says nothing of itself is there all the same.
        self.tool("ninja", "", code=1)
        self.assertIn(f"  ok      Ninja  (?, {self.bin / 'ninja'})\n", self.doctor()[1])

    def test_in_colour_on_a_terminal_that_takes_it(self):
        for system, environ, tty, yes in (
                ("posix", {}, True, True), ("posix", {}, False, False), ("posix", {"TERM": "xterm"}, True, True),
                ("posix", {"TERM": "dumb"}, True, False), ("posix", {"NO_COLOR": "1"}, True, False),
                ("nt", {}, True, False), ("nt", {"WT_SESSION": "x"}, True, True), ("nt", {"TERM": "xterm"}, True, True),
                ("nt", {"WT_SESSION": "x"}, False, False), ("nt", {"NO_COLOR": "1", "TERM": "xterm"}, True, False)):
            with self.subTest(system=system, environ=environ, tty=tty), environment(
                    **{"TERM": None, "NO_COLOR": None, "WT_SESSION": None, **environ}), \
                    unittest.mock.patch.object(rmp.os, "name", system):
                self.assertIs(rmp.colours_on(types.SimpleNamespace(isatty=lambda: tty)), yes)
        self.a_machine_that_builds()
        with unittest.mock.patch.object(rmp, "colours_on", lambda stream: stream is sys.stdout):
            ready = self.doctor()[1]
            self.tool("cmake", "cmake version 3.1")
            lacking = self.doctor()[1]
        self.assertIn("\n  \033[32mok\033[0m      git  (git version 2.47.0)\n", ready)
        self.assertIn("\n  \033[33m--\033[0m      ccache  -- ", ready)
        self.assertTrue(ready.endswith("\033[32mEverything a build needs is here.\033[0m\n"), ready)
        self.assertIn("\n  \033[31mMISSING\033[0m CMake 3.30+\n", lacking)
        self.assertTrue(lacking.endswith("\033[31mA build here still needs: CMake 3.30+.\033[0m\n"), lacking)
        # The columns stay where they are without colour.
        self.assertEqual(re.sub(r"\033\[\d+m", "", lacking), self.doctor()[1])

    def test_how_to_get_it_is_said_as_it_is_typed_here(self):
        for manager, tools, hint in (("apt-get", ("sudo", "doas"), "sudo apt install ccache"),
                                     ("apt-get", (), "apt install ccache"), ("pkg_add", ("doas",), "doas pkg_add ccache"),
                                     ("brew", ("sudo",), "brew install ccache")):
            with self.subTest(manager=manager, tools=tools), \
                    unittest.mock.patch.object(rmp.shutil, "which", lambda name: name if name in tools else None):
                self.assertEqual(rmp.install_hint("ccache", manager), hint)
        self.assertEqual(rmp.install_hint("nothing anybody packs", None), "")

    def test_headers_are_looked_for_where_nothing_says_where_they_are(self):
        """OpenBSD's X11 is in no pkg-config that a fresh system has."""
        roots = [str(self.root / "usr"), str(self.root / "local")]
        with unittest.mock.patch.object(rmp, "HEADER_ROOTS", roots):
            for path, there in (("usr/X11/Xlib.h", False), ("local/GL/gl.h", True)):
                (self.root / path).parent.mkdir(parents=True)
                (self.root / path).write_text("")
                self.assertIs(rmp.headers_present(["x11", "gl"], ["X11/Xlib.h", "GL/gl.h"]), there)
            # And pkg-config is believed where there is one, whatever is in those folders.
            for code in (0, 1):
                self.tool("pkg-config", "", code)
                self.assertIs(rmp.headers_present(["x11", "gl"], ["X11/Xlib.h", "none.h"]), code == 0)

    def test_valgrind_and_rr_are_offered_where_they_run(self):
        """valgrind, for [dev] sanitize = ["valgrind"], on Linux and FreeBSD;
        rr, to record a run and replay it, on Linux only, and never in the
        image. Each found is green with its version."""
        self.a_machine_that_builds()
        code, out, _ = self.doctor()
        self.assertEqual(code, rmp.OK, out)
        self.assertIn('--      valgrind  -- [dev] sanitize = ["valgrind"]', out)
        self.assertIn("get it: sudo apt install valgrind", out)
        self.assertIn("--      rr  -- record a run and replay it in gdb, backwards too", out)
        self.assertIn("get it: sudo apt install rr", out)
        self.tool("valgrind", "valgrind-3.22.0")
        self.tool("rr", "rr version 5.8.0")
        code, out, _ = self.doctor()
        self.assertIn("ok      valgrind  (valgrind-3.22.0", out)
        self.assertIn("ok      rr  (rr version 5.8.0", out)
        for system in ("Darwin", "Windows"):
            with self.subTest(system=system), \
                    unittest.mock.patch.object(rmp, "system_name", lambda s=system: s):
                code, out, _ = self.doctor()
                self.assertNotIn("valgrind", out)
                self.assertNotIn("  rr  ", out)
        with unittest.mock.patch.object(rmp, "system_name", lambda: "FreeBSD"):
            code, out, _ = self.doctor()
            self.assertIn("valgrind", out)
            self.assertNotIn("  rr  ", out)

    def test_an_old_cmake_is_missing_and_said_with_its_version(self):
        self.a_machine_that_builds()
        self.tool("cmake", "cmake version 3.28.3")
        code, out, _ = self.doctor()
        self.assertEqual(code, rmp.FAILED, out)
        self.assertIn("MISSING CMake 3.30+", out)
        self.assertIn("cmake version 3.28.3: older than 3.30", out)
        self.assertIn("get it: sudo apt install cmake", out)
        self.assertIn("A build here still needs: CMake 3.30+.", out)

    def test_each_missing_need_gets_this_systems_command(self):
        self.tool("pkg-config", code=1)
        self.tool("apt-get")
        code, out, _ = self.doctor()
        self.assertEqual(code, rmp.FAILED, out)
        for name, line in (("git", "apt install git"), ("Ninja", "apt install ninja-build"),
                           ("a C++ compiler", "apt install g++"),
                           ("X11 headers", "apt install libx11-dev libxrandr-dev")):
            with self.subTest(name=name):
                self.assertIn(f"MISSING {name}", out)
                self.assertIn(line, out)
        # No sudo and no doas here: the command is said without one.
        self.assertIn("get it: apt install git", out)

    def test_a_console_asks_for_drm_and_not_for_x11(self):
        self.a_machine_that_builds()
        os.environ["RMP_DRM"] = "1"
        os.environ.pop("DISPLAY")
        _, out, _ = self.doctor()
        self.assertIn("DRM/KMS headers", out)
        self.assertNotIn("X11 headers", out)

    def test_a_project_on_wayland_alone_asks_for_wayland_and_not_for_x11(self):
        self.a_machine_that_builds()
        game = fake_project(self.root / "game")
        (game / rmp.TOML).write_text('[project]\nname = "demo"\n[linux]\nprotocol = ["wayland"]\n')
        _, out, _ = self.doctor(cwd=game)
        self.assertIn("MISSING Wayland headers and wayland-scanner", out)
        self.assertNotIn("X11 headers", out)
        self.tool("wayland-scanner", "wayland-scanner 1.23.0")
        _, out, _ = self.doctor(cwd=game)
        self.assertIn("ok      Wayland headers and wayland-scanner", out)

    def test_emsdk_and_the_android_sdk_are_read_from_their_variables(self):
        self.a_machine_that_builds()
        self.tool("emcc", "emcc (Emscripten gcc/clang-like replacement) 4.0.9")
        sdk = self.root / "sdk"
        (sdk / "ndk" / "28.0.13004108").mkdir(parents=True)
        os.environ.update(EMSDK=str(self.root), ANDROID_HOME=str(sdk))
        _, out, _ = self.doctor()
        self.assertIn("ok      emsdk (Emscripten)", out)
        self.assertIn(f"ok      Android SDK and NDK  ({sdk}, NDK 28.0.13004108)", out)

    def test_a_jdk_older_than_17_is_not_enough(self):
        self.a_machine_that_builds()
        self.tool("java", 'openjdk version "11.0.24" 2024-07-16')
        _, out, _ = self.doctor()
        self.assertIn("--      JDK 17+", out)
        self.assertIn("older than 17", out)
        self.tool("java", 'openjdk version "17.0.13" 2024-10-15')
        _, out, _ = self.doctor()
        self.assertIn('ok      JDK 17+  (openjdk version "17.0.13" 2024-10-15', out)

    def test_windows_gets_winget_and_takes_cl(self):
        self.tool("git", "git version 2.47.0.windows.1")
        self.tool("cl", "Microsoft (R) C/C++ Optimizing Compiler Version 19.44.35207 for x64", code=2)
        with unittest.mock.patch.object(rmp, "system_name", lambda: "Windows"):
            code, out, _ = self.doctor()
        self.assertEqual(code, rmp.FAILED, out)
        self.assertIn("ok      a C++ compiler  (Microsoft (R) C/C++ Optimizing Compiler", out)
        self.assertIn("get it: winget install -e --id Kitware.CMake", out)
        self.assertIn("get it: winget install -e --id Ninja-build.Ninja", out)
        self.assertNotIn("X11", out)

    def test_colours_only_on_a_terminal_that_wants_them(self):
        self.a_machine_that_builds()
        _, out, _ = self.doctor()
        self.assertNotIn("\033[", out)
        os.environ.pop("NO_COLOR")
        with unittest.mock.patch.object(rmp, "colours_on", lambda stream: True):
            _, out, _ = self.doctor()
        self.assertIn("\033[32mok\033[0m", out)
        self.assertIn("\033[33m--\033[0m", out)
        tty = unittest.mock.Mock(isatty=lambda: True)
        os.environ["NO_COLOR"] = "1"
        self.assertFalse(rmp.colours_on(tty))
        os.environ.pop("NO_COLOR")
        self.assertFalse(rmp.colours_on(unittest.mock.Mock(isatty=lambda: False)))

    def test_cmakes_floor_is_cmakelists(self):
        floor = re.search(r"^cmake_minimum_required\(VERSION (\d+)\.(\d+)\)",
                          (REPO / "CMakeLists.txt").read_text(), re.M)
        self.assertEqual(tuple(int(n) for n in floor.groups()), rmp.CMAKE_FLOOR)

    def test_its_package_names_are_install_shs(self):
        """install.sh prints the same command before rmp exists; the two
        tables are one table written twice, and this reads both."""
        text = (REPO / "tools" / "install.sh").read_text().replace("\\\n", " ")
        rows = re.findall(r"^\s+([a-z_-]+:[a-z-]+(?: \| [a-z_-]+:[a-z-]+)*)\) say (.+?) ;;$",
                          text, re.M)
        compared = 0
        for label, names in rows:
            names = " ".join(names.split())
            for pair in label.split(" | "):
                manager, need = pair.split(":")
                if need.startswith("python"):
                    continue
                with self.subTest(manager=manager, need=need):
                    self.assertEqual(rmp.PACKAGES.get(need, {}).get(manager, need), names)
                    compared += 1
        for manager, command in re.findall(r"^\s+([a-z_-]+)\) say \"\$\{root\}(.+?)\" ;;$",
                                           text, re.M):
            with self.subTest(manager=manager):
                self.assertEqual(rmp.INSTALLERS[manager], command)
        brew = re.search(r'^\s+brew\) say "(.+?)" ;;$', text, re.M).group(1)
        self.assertEqual(rmp.INSTALLERS["brew"], brew)
        # Every pair install.sh names but its Python ones (14 today).
        self.assertGreaterEqual(compared, 14)

    def test_its_winget_ids_are_install_ps1s(self):
        text = (REPO / "tools" / "install.ps1").read_text()
        ids = set(re.findall(r"winget install --id ([\w.-]+) -e", text))
        for need in ("git", "cmake", "ninja", "cxx"):
            with self.subTest(need=need):
                self.assertIn(rmp.PACKAGES[need]["winget"], ids)


class WindowsFromLinuxTest(unittest.TestCase):
    """`rmp build windows [clang-cl]`, `rmp run windows`: the preset each
    toolchain builds with, Microsoft's files fetched only once their licence
    is accepted, and Wine asked for by name."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.game = fake_project(Path(self.tmp.name) / "g")
        self.name = rmp.Ctx(self.game).name()
        self.xwin = Path(self.tmp.name) / "xwin"
        env = unittest.mock.patch.dict(os.environ, {"XWIN_DIR": str(self.xwin)})
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop("RMP_ACCEPT_MICROSOFT_LICENSE", None)

    def tearDown(self):
        self.tmp.cleanup()

    def which(self, **found):
        return unittest.mock.patch.object(rmp.shutil, "which",
                                          side_effect=lambda name: found.get(name))

    def full_xwin(self):
        for rel in ("crt/include/yvals_core.h", "crt/lib/x86_64/libcmtd.lib",
                    "sdk/include/um/windows.h"):
            (self.xwin / rel).parent.mkdir(parents=True, exist_ok=True)
            (self.xwin / rel).write_text("")

    def test_mingw_is_the_default_and_builds_the_game_with_its_preset(self):
        with recording() as rec:
            code, _, err = call(["build", "windows"], cwd=self.game)
        self.assertEqual(code, rmp.OK, err)
        builds = [a for a, _ in rec.calls if a[:2] == ["cmake", "--build"]]
        self.assertEqual(builds, [["cmake", "--build", "--preset", "windows", "--target", self.name]])

    def test_clang_cl_builds_with_its_own_preset_once_the_files_are_there(self):
        self.full_xwin()
        with recording() as rec:
            code, _, err = call(["build", "windows", "clang-cl"], cwd=self.game)
        self.assertEqual(code, rmp.OK, err)
        self.assertIn(["cmake", "--build", "--preset", "windows-clang-cl", "--target", self.name],
                      [a for a, _ in rec.calls])
        self.assertFalse(any("xwin" in a[0] for a, _ in rec.calls))  # nothing downloaded

    def test_a_toolchain_that_is_not_one_is_refused_by_name(self):
        for args in (["windows", "msvc"], ["windows", "clang-cl", "x"]):
            with self.subTest(args=args), recording() as rec:
                code, _, err = call(["build", *args], cwd=self.game)
                self.assertEqual(code, rmp.USAGE)
                self.assertIn("windows clang-cl", err)
                self.assertEqual(rec.calls, [])

    def test_on_windows_it_points_at_the_native_build(self):
        with windows(), recording() as rec:
            code, out, _ = call(["build", "windows"], cwd=self.game)
        self.assertEqual(code, rmp.FAILED)
        self.assertIn("rmp build release", out)
        self.assertEqual(rec.calls, [])

    def test_a_part_of_microsofts_files_is_not_all_of_them(self):
        """A download that was cut short would fail in the middle of a build, naming a
        header nobody here wrote."""
        self.full_xwin()
        for rel in ("crt/include/yvals_core.h", "crt/lib/x86_64/libcmtd.lib", "sdk/include/um/windows.h"):
            with self.subTest(missing=rel), self.which(), recording():
                (self.xwin / rel).unlink()
                self.assertIn("xwin is not installed", call(["build", "windows", "clang-cl"], cwd=self.game)[1])
                (self.xwin / rel).write_text("")

    def test_what_is_asked_before_the_download_and_only_yes_is_yes(self):
        for answer, code in ((" Yes\n", rmp.OK), ("y", rmp.FAILED), ("", rmp.FAILED)):
            with self.subTest(answer=answer), self.which(xwin="/usr/bin/xwin"), recording() as rec, \
                    unittest.mock.patch.object(rmp, "clang_cl_major", return_value=23), \
                    unittest.mock.patch.object(rmp.sys.stdin, "isatty", return_value=True), \
                    unittest.mock.patch("builtins.input", return_value=answer) as asked:
                got, out, _ = call(["build", "windows", "clang-cl"], cwd=self.game)
                self.assertEqual(got, code, out)
                self.assertEqual("/usr/bin/xwin" in [a[0] for a, _ in rec.calls], code == rmp.OK)
                self.assertEqual(asked.call_args.args,
                                 ("  Accept Microsoft's licence and download? Type yes: ",))
                self.assertIn(
                    "  clang-cl builds against Microsoft's C runtime and the Windows SDK, which\n"
                    f"  xwin downloads from Microsoft into {self.xwin} (about 800 MB). That\n"
                    "  is accepting Microsoft's licence for them, the one of Visual Studio's Build\n"
                    "  Tools: https://go.microsoft.com/fwlink/?LinkId=2086102\n", out)

    def test_without_xwin_it_says_where_to_get_it(self):
        with self.which(), recording() as rec:
            code, out, _ = call(["build", "windows", "clang-cl"], cwd=self.game)
        self.assertEqual(code, rmp.FAILED)
        self.assertIn("xwin is not installed", out)
        self.assertEqual(rec.calls, [])

    def test_the_licence_is_never_accepted_in_silence(self):
        with self.which(xwin="/usr/bin/xwin"), recording() as rec, \
                unittest.mock.patch.object(rmp.sys.stdin, "isatty", return_value=False):
            code, out, _ = call(["build", "windows", "clang-cl"], cwd=self.game)
        self.assertEqual(code, rmp.FAILED)
        self.assertIn("RMP_ACCEPT_MICROSOFT_LICENSE=1", out)
        self.assertIn("licence", out)
        self.assertEqual(rec.calls, [])

    def test_a_no_on_the_terminal_downloads_nothing(self):
        with self.which(xwin="/usr/bin/xwin"), recording() as rec, \
                unittest.mock.patch.object(rmp.sys.stdin, "isatty", return_value=True), \
                unittest.mock.patch("builtins.input", return_value="no"):
            code, out, _ = call(["build", "windows", "clang-cl"], cwd=self.game)
        self.assertEqual(code, rmp.FAILED)
        self.assertIn("nothing was downloaded", out)
        self.assertEqual(rec.calls, [])

    def test_accepted_it_fetches_the_crt_this_clang_cl_can_compile(self):
        for major, crt in ((16, "14.39.17.9"), (17, "14.42.17.12"), (18, "14.43.17.13"),
                           (19, None)):
            with self.subTest(clang=major), self.which(xwin="/usr/bin/xwin"), \
                    recording() as rec, \
                    unittest.mock.patch.object(rmp, "clang_cl_major", return_value=major), \
                    unittest.mock.patch.dict(os.environ, {"RMP_ACCEPT_MICROSOFT_LICENSE": "1"}):
                call(["build", "windows", "clang-cl"], cwd=self.game)
                fetch = [a for a, _ in rec.calls if a[0] == "/usr/bin/xwin"]
                self.assertEqual(len(fetch), 1, rec.calls)
                self.assertIn("--accept-license", fetch[0])
                self.assertEqual(fetch[0][-2:], ["--output", str(self.xwin)])
                if crt:
                    self.assertEqual(fetch[0][fetch[0].index("--crt-version") + 1], crt)
                else:
                    self.assertNotIn("--crt-version", fetch[0])

    def test_run_windows_starts_the_exe_under_wine_or_says_it_cannot(self):
        with self.which(wine64="/usr/local/bin/wine64"), recording() as rec:
            code, _, err = call(["run", "windows"], cwd=self.game)
        self.assertEqual(code, rmp.OK, err)
        started = [(a, e) for a, e in rec.calls if a[0] == "/usr/local/bin/wine64"]
        self.assertEqual(len(started), 1)
        self.assertEqual(Path(started[0][0][1]), self.game / f"build/windows/{self.name}.exe")
        self.assertEqual(started[0][1], {"WINEDEBUG": "-all"})
        # How the game ended is how this ends; and a machine may have it as `wine` alone.
        with self.which(wine="/usr/bin/wine"), recording({"/usr/bin/wine ": (3, "")}):
            self.assertEqual(call(["run", "windows"], cwd=self.game)[0], 3)
        with self.which(), recording():
            code, out, _ = call(["run", "windows"], cwd=self.game)
        self.assertEqual(code, rmp.FAILED)
        self.assertIn("Wine is not installed", out)


class PackageTest(unittest.TestCase):
    """`rmp package`: the archive a release ships, made here."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.game = fake_project(Path(self.tmp.name) / "g")

    def tearDown(self):
        self.tmp.cleanup()

    def test_a_target_that_is_not_one_is_refused(self):
        for args in (["nope"], ["web", "x"], ["desktop", "y"]):
            with self.subTest(args=args), recording() as rec:
                code, _, _ = call(["package", *args], cwd=self.game)
                self.assertEqual(code, rmp.USAGE)
                self.assertEqual(rec.calls, [])

    def test_android_names_every_signing_variable_it_lacks(self):
        clean = {k: v for k, v in os.environ.items() if k not in rmp.ANDROID_SIGNING}
        with unittest.mock.patch.dict(os.environ, clean, clear=True), recording() as rec:
            code, out, _ = call(["package", "android"], cwd=self.game)
        self.assertEqual(code, rmp.FAILED)
        for name in rmp.ANDROID_SIGNING:
            self.assertIn(name, out)
        self.assertEqual(rec.calls, [])
        partial = dict(clean, ANDROID_KEYSTORE_FILE="k.jks", ANDROID_KEY_ALIAS="a")
        with unittest.mock.patch.dict(os.environ, partial, clear=True), recording():
            code, out, _ = call(["package", "android"], cwd=self.game)
        self.assertIn("ANDROID_KEYSTORE_PASSWORD, ANDROID_KEY_PASSWORD are not set", out)
        with unittest.mock.patch.dict(os.environ, {**partial, "ANDROID_KEYSTORE_PASSWORD": "p"}, clear=True), \
                recording():
            code, out, _ = call(["package", "android"], cwd=self.game)
        self.assertEqual(out, (
            "FAIL: a release for Android is signed with your upload key, and ANDROID_KEY_PASSWORD is not "
            "set: ANDROID_KEYSTORE_FILE is the .jks or .keystore file, and the other three its passwords "
            "and alias. `rmp android` builds a debug APK without them\n"))

    def test_android_refuses_a_keystore_that_is_not_there(self):
        env = {name: "x" for name in rmp.ANDROID_SIGNING}
        env["ANDROID_KEYSTORE_FILE"] = str(Path(self.tmp.name) / "missing.jks")
        with unittest.mock.patch.dict(os.environ, env), recording() as rec:
            code, out, _ = call(["package", "android"], cwd=self.game)
        self.assertEqual(code, rmp.FAILED)
        self.assertIn("no such file", out)
        self.assertEqual(rec.calls, [])

    def test_android_signs_both_and_copies_both(self):
        keystore = Path(self.tmp.name) / "upload.jks"
        keystore.write_text("")
        out_dir = self.game / "raymob/app/build/outputs"
        env = {name: "x" for name in rmp.ANDROID_SIGNING}
        env["ANDROID_KEYSTORE_FILE"] = str(keystore)
        for kind, ext in (("bundle", "aab"), ("apk", "apk")):
            (out_dir / kind / "release").mkdir(parents=True)
            (out_dir / kind / "release" / f"app-release.{ext}").write_text(ext)
        env["GRADLE_USER_HOME"] = ""
        for again in (False, True):  # the second over what the first left
            with self.subTest(again=again), unittest.mock.patch.dict(os.environ, env), \
                    recording({"--print-name": (0, "demo\n")}) as rec:
                code, out, err = call(["package", "android"], cwd=self.game)
                self.assertEqual(code, rmp.OK, out + err)
                self.assertIn("  packed build/package/demo-android.aab\n"
                              "  packed build/package/demo-android.apk\n", out)
                gradle = [(a, e, d) for (a, e), d in zip(rec.calls, rec.cwds) if "bundleRelease" in a]
                command = ([str(self.game / "raymob" / "gradlew.bat")] if os.name == "nt"
                           else ["sh", "./gradlew"])
                self.assertEqual(gradle, [([*command, "bundleRelease", "assembleRelease"],
                                           {"ANDROID_KEYSTORE_FILE": str(keystore.resolve())},
                                           self.game / "raymob")])
                for ext in ("aab", "apk"):
                    self.assertEqual((self.game / f"build/package/demo-android.{ext}").read_text(), ext)

    def test_android_without_both_files_is_a_failure(self):
        keystore = Path(self.tmp.name) / "upload.jks"
        keystore.write_text("")
        env = {name: "x" for name in rmp.ANDROID_SIGNING}
        env["ANDROID_KEYSTORE_FILE"] = str(keystore)
        for made in (None, "bundle", "apk"):
            if made:
                shutil.rmtree(self.game / "raymob/app/build", ignore_errors=True)
                folder = self.game / "raymob/app/build/outputs" / made / "release"
                folder.mkdir(parents=True)
                (folder / ("a.aab" if made == "bundle" else "a.apk")).write_text("")
            with self.subTest(made=made), unittest.mock.patch.dict(os.environ, env), recording():
                code, out, _ = call(["package", "android"], cwd=self.game)
                self.assertEqual(code, rmp.FAILED)
                self.assertIn("FAIL: Gradle finished without both the release .aab and .apk\n", out)

    def desktop(self, system: str, machine: str, upx: str, bash=True):
        """`rmp package` on a machine of that kind, whose build "wrote" the
        game: the commands it ran, and what it said."""
        release = self.game / rmp.RELEASE_DIR
        release.mkdir(parents=True, exist_ok=True)
        (release / "demo").write_text("binary")
        real_which = shutil.which
        with recording({"--print-name": (0, "demo"), "--print-upx": (0, upx)}) as rec, \
                unittest.mock.patch.object(rmp, "system_name", return_value=system), \
                unittest.mock.patch.object(rmp.platform, "machine", return_value=machine), \
                unittest.mock.patch.object(
                    rmp.shutil, "which",
                    side_effect=lambda n: (real_which(n) or "/bin/bash" if bash else None)
                    if n == "bash" else real_which(n)), \
                unittest.mock.patch.dict(os.environ, {"RMP_DRM": "0"}):
            code, out, err = call(["package"], cwd=self.game)
        return rec, code, out + err

    def test_a_bsd_without_bash_packages_when_upx_is_not_asked_of_it(self):
        """FreeBSD, OpenBSD and NetBSD ship no bash, and [upx] enabled names
        none of them by default: tools/upx_pack.sh was started all the same,
        to say so, and `rmp package` died on "bash" not being there."""
        for system, machine, target in (("FreeBSD", "amd64", "freebsd-x64"),
                                        ("OpenBSD", "arm64", "openbsd-arm64"),
                                        ("NetBSD", "amd64", "netbsd-x64")):
            with self.subTest(system=system):
                rec, code, said = self.desktop(system, machine, '["linux-x64-glibc"]', bash=False)
                self.assertEqual(code, rmp.OK, said)
                self.assertFalse([a for a, _ in rec.calls if "tools/upx_pack.sh" in a])
                self.assertTrue((self.game / f"build/package/demo-{target}.zip").is_file())

    def test_upx_packs_the_copy_that_ships_where_it_is_asked(self):
        rec, code, said = self.desktop("Linux", "x86_64", '["linux-x64-glibc"]')
        self.assertEqual(code, rmp.OK, said)
        packed = [a for a, _ in rec.calls if "tools/upx_pack.sh" in a]
        self.assertEqual(len(packed), 1)
        self.assertEqual(packed[0][2:], ["linux-x64-glibc",
                                         str(self.game / "build/package/demo")])
        # ...and where it is asked with no bash to run it, that is what is said.
        rec, code, said = self.desktop("Linux", "x86_64", '["linux-x64-glibc"]', bash=False)
        self.assertEqual(code, rmp.FAILED)
        self.assertIn("needs bash", said)
        self.assertIn("linux-x64-glibc", said)

    def test_an_archive_made_on_musl_says_musl(self):
        """Alpine's binary does not start on Debian, nor Debian's on Alpine:
        `rmp package` on Alpine called its archive linux-x64-glibc."""
        with unittest.mock.patch.object(rmp, "linux_libc", return_value="musl"):
            rec, code, said = self.desktop("Linux", "x86_64", "[]")
        self.assertEqual(code, rmp.OK, said)
        self.assertTrue((self.game / "build/package/demo-linux-x64-musl.zip").is_file())
        self.assertFalse((self.game / "build/package/demo-linux-x64-glibc.zip").exists())
        # ...and the name is a target of the framework's, the one [upx] knows.
        self.assertRegex((REPO / "tools" / "configure.py").read_text(),
                         r'(?m)^    "linux-x64-musl":')

    @unittest.skipUnless(sys.platform.startswith("linux"), "asks this Linux for its C library")
    def test_this_machines_c_library_is_the_one_python_was_built_against(self):
        import platform
        expected = "glibc" if platform.libc_ver()[0] == "glibc" else "musl"
        self.assertEqual(rmp.linux_libc(), expected)

    def test_a_list_that_cannot_be_read_is_not_taken_for_an_empty_one(self):
        rec, code, said = self.desktop("Linux", "x86_64", "not json")
        self.assertEqual(code, rmp.FAILED)
        self.assertIn("--print-upx", said)

    def test_a_mac_packages_one_binary_for_both_kinds_of_mac(self):
        """The macos job configures its release for arm64 and x86_64; `rmp
        package` on a Mac built for the one it ran on, under the same name."""
        rec, code, said = self.desktop("Darwin", "arm64", "[]")
        self.assertEqual(code, rmp.OK, said)
        configures = [a for a, _ in rec.calls if a[:2] == ["cmake", "--preset"]]
        self.assertEqual(configures, [["cmake", "--preset", "release", rmp.MACOS_UNIVERSAL]])
        self.assertTrue((self.game / "build/package/demo-macos.zip").is_file())
        # Nobody else is handed it.
        rec, _, _ = self.desktop("Linux", "x86_64", "[]")
        self.assertEqual([a for a, _ in rec.calls if a[:2] == ["cmake", "--preset"]],
                         [["cmake", "--preset", "release"]])

    def test_the_macos_job_is_handed_the_same_architectures(self):
        steps = load_workflow(self, "_apple.yml")["jobs"]["build"]["steps"]
        self.assertIn("./rmp ci apple macos", [str(s.get("run", "")).strip() for s in steps])
        workflow = (REPO / "tools/ci/apple.sh").read_text()
        said = re.search(r'cmake --preset release (-DCMAKE_OSX_ARCHITECTURES="[^"]+")', workflow)
        self.assertIsNotNone(said, "the macos job no longer configures a universal release")
        self.assertEqual(said.group(1).replace('"', ""), rmp.MACOS_UNIVERSAL)

    def test_a_staged_archive_holds_the_files_and_the_licences(self):
        ctx = rmp.Ctx(self.game)
        exe = self.game / "demo.exe"
        exe.write_text("binary")
        licences = self.game / "LICENSES.txt"
        licences.write_text("credits")
        with recording():
            archive = rmp.stage_and_zip(ctx, "windows-x64", [exe], licences,
                                        ship_resources=False)
        self.assertEqual(archive, self.game / f"build/package/{ctx.name()}-windows-x64.zip")
        import zipfile
        with zipfile.ZipFile(archive) as z:
            self.assertEqual(sorted(z.namelist()), ["LICENSES.txt", "demo.exe"])
            self.assertEqual(z.read("demo.exe"), b"binary")
        with self.assertRaisesRegex(rmp.Refused, "^nothing.wasm is not there: the build wrote no such file$"):
            rmp.stage_and_zip(ctx, "web", [self.game / "nothing.wasm"], licences,
                              ship_resources=False)

    def test_what_goes_into_the_windows_and_the_web_archive(self):
        """Each with its own notices: the web's credit what the web links."""
        licences, web = self.game / "cmake/generated/LICENSES.txt", self.game / "build/web"
        page = [web / f"demo.{kind}" for kind in ("html", "js", "wasm", "data")]
        (self.game / "src/rmp").mkdir(parents=True)
        for argv, threads, shipped in (
                (["windows"], False, ("windows-x64", [self.game / "build/windows/demo.exe"], licences)),
                (["windows", "clang-cl"], False,
                 ("windows-x64-clang-cl", [self.game / "build/windows-clang-cl/demo.exe"], licences)),
                (["web"], False, ("web", page, self.game / "cmake/generated/web/LICENSES.txt", False)),
                (["web"], True, ("web", [*page, web / "demo.worker.js"],
                                 self.game / "cmake/generated/web/LICENSES.txt", False))):
            made, packed = [], []

            def stage(ctx, *args, **how):
                made.append((*args, *how.values()))
            with self.subTest(argv=argv, threads=threads), windows(False), \
                    recording({"--print-name": (0, "demo\n")}), \
                    unittest.mock.patch.multiple(
                        rmp, stage_and_zip=stage, cmd_web=lambda ctx, args: packed.append("web"),
                        cmd_pack=lambda ctx, args: packed.append("resources"),
                        web_threads=lambda root: threads, ensure_xwin=lambda ctx: None):
                self.assertEqual(call(["package", *argv], cwd=self.game)[0], 0)
                self.assertEqual(made, [shipped])
                self.assertEqual(packed, ["web" if argv == ["web"] else "resources"])

    def test_a_debug_apk_is_named_and_says_when_it_is_new(self):
        new, old = (self.game / "raymob/app/build" / name for name in ("a/new.apk", "b/old.apk"))
        for apk in (new, old):
            apk.parent.mkdir(parents=True)
            apk.write_text("")
        later = time.time() + 3600  # however long this machine takes to get there
        os.utime(new, (later, later))
        os.utime(old, (1, 1))
        with recording() as rec, environment(GRADLE_USER_HOME=None):
            self.assertEqual(call(["android"], cwd=self.game), (
                0, "  new  raymob/app/build/a/new.apk\n       raymob/app/build/b/old.apk\n", ""))
        self.assertEqual(rec.calls[0][0][1:], ["tools/configure.py"])
        command = [str(self.game / "raymob" / "gradlew.bat")] if os.name == "nt" else ["sh", "./gradlew"]
        self.assertEqual((rec.calls[1][0], rec.cwds[1]), ([*command, "assembleDebug"], self.game / "raymob"))
        for apk in (new, old):
            apk.unlink()
        with recording():
            self.assertEqual(call(["android"], cwd=self.game)[:2], (1, "FAIL: Gradle finished and wrote no APK\n"))
            self.assertEqual(call(["android", "x"], cwd=self.game)[0], rmp.USAGE)

    def test_a_staged_archive_holds_nothing_of_the_one_before_it(self):
        """A file the last release shipped and this one does not would reach the players."""
        ctx, stage = rmp.Ctx(self.game), self.game / "build/package/demo-web"
        stage.mkdir(parents=True)
        (stage / "old.wasm").write_text("")
        (self.game / "new.wasm").write_text("")
        out = io.StringIO()
        with recording({"--print-name": (0, "demo\n")}) as rec, contextlib.redirect_stdout(out):
            archive = rmp.stage_and_zip(ctx, "web", [self.game / "new.wasm"], self.game / "none.txt")
        import zipfile
        with zipfile.ZipFile(archive) as z:
            self.assertEqual(z.namelist(), ["new.wasm"])
        self.assertEqual(out.getvalue(), "  packed build/package/demo-web.zip\n")
        # The game's resources go in too, unless it is said that they do not.
        self.assertEqual(rec.calls[-1][0], ["sh", "tools/ship_resources.sh", str(stage)])

    def test_a_machine_is_named_as_the_release_jobs_name_it(self):
        for system, machine, drm, target in (
                ("Linux", "x86_64", "0", "linux-x64-musl"), ("Linux", "aarch64", "0", "linux-arm64-musl"),
                ("Linux", "riscv64", "0", "linux-riscv64-musl"), ("Linux", "x86_64", "1", "linux-x64-musl-drm"),
                ("Linux", "Loong64", "0", "linux-loong64-musl"), ("Darwin", "arm64", None, "macos"),
                ("Windows", "AMD64", None, "windows-x64"), ("Windows", "ARM64", None, "windows-arm64"),
                ("FreeBSD", "amd64", None, "freebsd-x64"), ("OpenBSD", "arm64", None, "openbsd-arm64")):
            with self.subTest(target=target), console(drm=drm, system=system), quiet(), \
                    unittest.mock.patch.object(rmp, "linux_libc", lambda: "musl"), \
                    unittest.mock.patch.object(rmp.platform, "machine", lambda: machine):
                self.assertEqual(rmp.host_target(rmp.Ctx(self.game)), target)


class GradleOfflineTest(unittest.TestCase):
    """Gradle runs --offline only inside the build image, whose Gradle home
    is warmed, and only when [android] gradle_offline says so."""

    def flags(self, home, props):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            if props is not None:
                (root / "raymob").mkdir()
                (root / "raymob/generated.properties").write_text(props)
            env = {k: v for k, v in os.environ.items() if k != "GRADLE_USER_HOME"}
            if home:
                env["GRADLE_USER_HOME"] = home
            with unittest.mock.patch.dict(os.environ, env, clear=True):
                return rmp.gradle_flags(rmp.Ctx(root))

    def test_each_case(self):
        self.assertEqual(self.flags("/opt/gradle-home", "gradle.offline=true\n"), ["--offline"])
        self.assertEqual(self.flags("/opt/gradle-home", "gradle.offline=false\n"), [])
        self.assertEqual(self.flags("/opt/gradle-home", "x=1\ngradle.offline=truest\n"), [])
        self.assertEqual(self.flags("/opt/gradle-home", None), [])
        self.assertEqual(self.flags("", "gradle.offline=true\n"), [])


class DispatchTest(unittest.TestCase):
    def test_where_it_is_and_what_can_be_asked_there(self):
        with tempfile.TemporaryDirectory() as tmp, environment(RMP_NO_DELEGATE="1"):
            nowhere, game = Path(tmp).resolve() / "x", fake_project(Path(tmp).resolve() / "g")
            nowhere.mkdir()
            for where, mode in ((REPO, "framework"), (REPO / "tests", "framework"), (game, "game")):
                self.assertEqual(call(["--mode"], cwd=where), (0, f"{mode}\n", ""))
            outside = f"rmp: not inside a project (no rmp.toml here or above {nowhere})"
            self.assertEqual(call(["--mode"], cwd=nowhere), (rmp.USAGE, "", f"{outside}\n"))
            self.assertEqual(call(["build"], cwd=nowhere), (
                rmp.USAGE, "", f"{outside}. `rmp new DIR` makes one.\n"))
            code, out, err = call(["lint"], cwd=game)
            self.assertEqual((code, out), (rmp.USAGE, ""))
            self.assertTrue(err.startswith(f"rmp: lint is a framework command; this is a game ({game})."), err)
            for typed, hint in (("tset", " (did you mean test or text?)"), ("xyzzy", ""), ("biuld", " (did you mean build?)")):
                self.assertEqual(call([typed], cwd=nowhere), (
                    rmp.USAGE, "", f"rmp: unknown command {typed!r}{hint}. Run rmp help.\n"))

    def test_a_projects_own_rmp_is_the_one_that_answers(self):
        """Handed over once: the copy that is started does not look for another."""
        ran = subprocess.CompletedProcess([], 7)
        with tempfile.TemporaryDirectory() as tmp, environment(RMP_DELEGATED=None, RMP_NO_DELEGATE=None), \
                unittest.mock.patch.object(rmp.subprocess, "run", return_value=ran) as run:
            game = fake_project(Path(tmp).resolve() / "g")
            self.assertIsNone(rmp.delegate(game, ["build"]))  # it has none
            theirs = game / "tools" / "rmp.py"
            theirs.write_text("")
            self.assertEqual(call(["run", "perf"], cwd=game)[0], 7)
            self.assertEqual(run.call_args.args, ([sys.executable, str(theirs), "run", "perf"],))
            self.assertEqual(run.call_args.kwargs, {"env": {**os.environ, "RMP_DELEGATED": "1"}})
            run.reset_mock()
            for name in ("RMP_DELEGATED", "RMP_NO_DELEGATE"):
                with environment(**{name: "1"}):
                    self.assertIsNone(rmp.delegate(game, ["build"]))
            run.assert_not_called()

    def test_an_unknown_command_suggests_the_near_one(self):
        code, _, err = call(["tset"])
        self.assertEqual(code, 2)
        self.assertIn("did you mean test", err)

    def test_a_framework_command_in_a_game_says_so(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            code, _, err = call(["lint"], cwd=game)
            self.assertEqual(code, 2)
            self.assertIn("lint is a framework command; this is a game", err)
            self.assertIn("`rmp analyze` reads your game's code.", err)

    def test_bad_arguments_run_nothing(self):
        """`rmp test all`, `rmp build debug`, `rmp fmt write` and `rmp lint
        check` were accepted and listed nowhere -- and `rmp help --json` is
        what the docs site checks command lines against. They are refused now,
        one spelling per thing; SourceTest holds the rest of it."""
        for argv in (["build", "debug2"], ["push", "now"], ["deploy"], ["test", "nosuch"],
                     ["clean", "everything"], ["fmt", "all"], ["test", "unit", "smoke"],
                     ["test", "all"], ["build", "debug"], ["fmt", "write"], ["lint", "check"]):
            with self.subTest(argv=argv), recording() as rec:
                code, _, err = call(argv)
                self.assertEqual(code, 2, err)
                self.assertEqual(rec.calls, [])

    def test_outside_a_project_only_help_works(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(call(["help"], cwd=tmp)[0], 0)
            code, _, err = call(["build"], cwd=tmp)
            self.assertEqual(code, 2)
            self.assertIn("not inside a project", err)


class CiTest(unittest.TestCase):
    """`rmp ci JOB`: one of CI's jobs, run here by the script GitHub and GitLab
    call (tools/ci/JOB.sh), its arguments handed on and its status returned."""

    def project(self, tmp: str) -> Path:
        game = fake_project(Path(tmp) / "g")
        ci = game / "tools" / "ci"
        ci.mkdir(parents=True)
        (ci / "lib.sh").write_text("# shared\n")
        (ci / "lib.ps1").write_text("# shared, in PowerShell\n")
        (ci / "bsd_vm.sh").write_text("# runs in the VM\n")
        (ci / "windows_native.ps1").write_text("exit 4\n")
        (ci / "linux.sh").write_text('echo "linux $*"; exit 3\n')
        (ci / "bsd.sh").write_text('echo "bsd $*"\n')
        return game

    def test_the_jobs_are_the_scripts_but_what_they_share_and_the_vms(self):
        with tempfile.TemporaryDirectory() as tmp:
            code, out, _ = call(["ci"], cwd=self.project(tmp))
        self.assertEqual(code, 0)
        self.assertEqual(out.split(), ["bsd", "linux", "windows_native"])

    def test_the_frameworks_jobs(self):
        code, out, _ = call(["ci", "list"])
        self.assertEqual(code, 0)
        self.assertIn("bsd", out.split())
        self.assertNotIn("lib", out.split())

    def test_a_job_gets_its_arguments_and_gives_its_status(self):
        if sys.platform == "win32":
            self.skipTest("the stand-in jobs are sh")
        with tempfile.TemporaryDirectory() as tmp:
            game = self.project(tmp)
            got = subprocess.run([sys.executable, str(REPO / "tools" / "rmp.py"), "ci", "linux",
                                  "linux-x64-glibc", "two words"], cwd=game, capture_output=True,
                                 text=True)
        self.assertEqual(got.returncode, 3, got.stdout + got.stderr)
        self.assertIn("linux linux-x64-glibc two words", got.stdout)

    def test_a_powershell_job_runs_under_pwsh_with_its_arguments(self):
        with tempfile.TemporaryDirectory() as tmp, recording({"pwsh": (4, "")}) as rec, \
                unittest.mock.patch.object(rmp.shutil, "which",
                                           lambda name, *a, **k: f"/opt/{name}" if name == "pwsh"
                                           else None):
            code, _, _ = call(["ci", "windows_native", "x64", "two words"], cwd=self.project(tmp))
        self.assertEqual(code, 4)
        self.assertEqual([argv for argv, _ in rec.calls],
                         [["/opt/pwsh", "-NoProfile", "-NonInteractive", "-File",
                           "tools/ci/windows_native.ps1", "x64", "two words"]])

    def test_a_powershell_job_without_pwsh_says_where_to_get_it(self):
        """Windows PowerShell 5.1 is not a stand-in: under it a native
        command's stderr, piped, stops a script that stops on errors."""
        with tempfile.TemporaryDirectory() as tmp, recording() as rec, \
                unittest.mock.patch.object(rmp.shutil, "which", lambda *a, **k: None):
            code, out, err = call(["ci", "windows_native", "x64"], cwd=self.project(tmp))
        self.assertEqual(code, 1)
        self.assertIn("written for PowerShell 7, and pwsh is not on PATH", out + err)
        self.assertEqual(rec.calls, [])

    def test_an_unknown_job_is_refused_with_the_list(self):
        with tempfile.TemporaryDirectory() as tmp, recording() as rec:
            code, out, err = call(["ci", "lnux"], cwd=self.project(tmp))
        self.assertEqual(code, 1)
        self.assertIn("no CI job called 'lnux'", out + err)
        self.assertIn("  bsd\n  linux\n  windows_native", out + err)
        self.assertEqual(rec.calls, [])


class RootTest(unittest.TestCase):
    def test_found_from_a_folder_deep_inside(self):
        self.assertEqual(rmp.find_root(REPO / "examples" / "games"), REPO)

    def test_the_nearest_project_wins(self):
        with tempfile.TemporaryDirectory() as tmp:
            outer = fake_project(Path(tmp) / "outer")
            inner = fake_project(outer / "sub" / "inner")
            self.assertEqual(rmp.find_root(inner / "deeper" if (inner / "deeper").mkdir() is None
                                           else inner), inner.resolve())
            self.assertEqual(rmp.find_root(outer / "sub"), outer.resolve())

    def test_nothing_above_is_none(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertIsNone(rmp.find_root(Path(tmp)))


class DelegationTest(unittest.TestCase):
    """Inside a game, a framework rmp on PATH runs the game's own copy."""

    def game_with_recording_rmp(self, tmp):
        game = fake_project(Path(tmp) / "g")
        (game / "tools" / "rmp.py").write_text(
            "import json, os, sys\n"
            "print(json.dumps({'argv': sys.argv[1:], 'delegated': os.environ.get('RMP_DELEGATED')}))\n"
            "sys.exit(7)\n")
        return game

    def run_in(self, cwd, *argv, env=None):
        return subprocess.run([sys.executable, str(RMP_PY), *argv], cwd=cwd,
                              capture_output=True, text=True,
                              env=dict(os.environ, **(env or {})))

    def test_it_runs_the_projects_own_copy_with_every_argument(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = self.game_with_recording_rmp(tmp)
            got = self.run_in(game, "build", "release", "a b", "*")
            self.assertEqual(got.returncode, 7)
            said = json.loads(got.stdout)
            self.assertEqual(said["argv"], ["build", "release", "a b", "*"])
            self.assertEqual(said["delegated"], "1")

    def test_new_is_never_delegated(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = self.game_with_recording_rmp(tmp)
            got = self.run_in(game, "new", "--help")
            self.assertNotIn('"argv"', got.stdout)

    def test_the_guard_and_the_escape(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = self.game_with_recording_rmp(tmp)
            for env in ({"RMP_DELEGATED": "1"}, {"RMP_NO_DELEGATE": "1"}):
                with self.subTest(env=env):
                    got = self.run_in(game, "help", env=env)
                    self.assertTrue(got.stdout.startswith("usage: rmp"), got.stdout)

    def test_the_same_file_is_not_delegated_to(self):
        self.assertIsNone(rmp.delegate(REPO, ["help"]))


class CiShellTest(unittest.TestCase):
    """`rmp ci` starts a job with the shell its first line names: it was bash for all."""

    def test_each_by_its_first_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = fake_project(Path(tmp) / "g")
            (root / "tools/ci").mkdir()
            for name, first in (("posix", "#!/bin/sh"), ("bashed", "#!/usr/bin/env bash"),
                                ("neither", "# no first line of that kind"), ("empty", "")):
                (root / f"tools/ci/{name}.sh").write_text(first + "\n")
            for name, shell in (("posix", "/x/sh"), ("bashed", "/x/bash"), ("neither", "/x/bash"),
                                ("empty", "/x/bash")):
                with self.subTest(name=name), windows(False), recording() as rec, quiet(), \
                        unittest.mock.patch("shutil.which", lambda program, *a, **k: f"/x/{program}"):
                    self.assertEqual(rmp.main(["ci", name, "one"], cwd=root), 0)
                    self.assertEqual(rec.calls[-1][0], [shell, f"tools/ci/{name}.sh", "one"])
            # Git's bash on Windows is all there may be, and it reads sh.
            with windows(False), recording() as rec, quiet(), unittest.mock.patch(
                    "shutil.which", lambda program, *a, **k: None if program == "sh" else f"/x/{program}"):
                rmp.main(["ci", "posix"], cwd=root)
                self.assertEqual(rec.calls[-1][0][0], "/x/bash")


def base_4():
    return ["base 0", "base 1", "base 2", "base 3"]


class BuildsOnlyWhatChangedTest(unittest.TestCase):
    """`rmp run` starts the game when nothing changed: a folder configured from what
    there is now is not configured again, and ninja has nothing to do. It configured
    each time, and what a configure wrote again was linked again."""

    CONFIGURE = ["cmake", "--preset", "debug"]
    BUILD = ["cmake", "--build", "--preset", "debug", "--target", "demo"]

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = fake_project(Path(self.tmp.name) / "g")
        for name in ("CMakePresets.json", "game.cmake", "tools/configure.py", "icon.png",
                     "resources/a.png", "include/rmp/generated/size.h",
                     "cmake/generated/project.cmake", "build/debug/build.ninja",
                     "build/debug/CMakeCache.txt", "build/debug/rmp-degraded.txt"):
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).write_text("")
        (self.root / rmp.TOML).write_text('[project]\nname = "demo"\n[icon]\nsource = "icon.png"\n')
        self.programs = {"cmake": "/usr/bin/cmake"}
        env = unittest.mock.patch.dict(os.environ)
        which = unittest.mock.patch("shutil.which", lambda name, *a, **k: self.programs.get(name))
        for patch in (env, which):
            patch.start()
            self.addCleanup(patch.stop)
        os.environ.pop("CXX", None)

    def calls(self, *argv, answers=None):
        said = {"tools/configure.py --print-name": (0, "demo\n"), **(answers or {})}
        with windows(False), recording(said, remembers=True) as rec, quiet():
            self.code = rmp.main(list(argv or ("build",)), cwd=self.root)
        return [c for c, _ in rec.calls]

    def assertConfigures(self, *argv):
        self.assertIn(self.CONFIGURE, self.calls(*argv))
        self.assertEqual(self.calls(*argv), [self.BUILD], "and only once")

    def test_the_second_time_only_ninja_is_asked(self):
        first = self.calls()
        self.assertEqual((first[0], first[-1]), (self.CONFIGURE, self.BUILD))
        # Not even the game's name: configure.py is not started.
        self.assertEqual(self.calls(), [self.BUILD])
        self.assertEqual(self.calls(), [self.BUILD])

    def test_whatever_a_configure_reads_configures_again(self):
        def write(name, text="x"):
            return lambda: (self.root / name).write_text(text)
        changes = {
            "the .toml": write(rmp.TOML, '[project]\nname = "demo"\n[icon]\nsource = "icon.png"\n#\n'),
            "game.cmake": write("game.cmake"), "a preset": write("CMakePresets.json"),
            "the generator": write("tools/configure.py"), "the icon": write("icon.png"),
            "a new resource": write("resources/b.mp3"),
            "a resource gone": (self.root / "resources/a.png").unlink,
            "a header gone": (self.root / "include/rmp/generated/size.h").unlink,
            "a program installed": lambda: self.programs.update(ccache="/usr/bin/ccache"),
            "another one of that name": lambda: self.programs.update(cmake="/opt/cmake"),
            "a compiler asked for": lambda: os.environ.update(CXX="clang++"),
            "no build.ninja": (self.root / "build/debug/build.ninja").unlink,
        }
        self.calls()
        for what, change in changes.items():
            with self.subTest(what=what):
                self.assertEqual(self.calls(), [self.BUILD])
                change()
                self.assertIn(self.CONFIGURE, self.calls())
                if what == "no build.ninja":
                    write("build/debug/build.ninja")()
                self.assertEqual(self.calls(), [self.BUILD])

    def test_what_ninja_sees_by_itself_does_not(self):
        self.calls()
        (self.root / "resources/a.png").write_text("another picture")
        (self.root / "src").mkdir()
        (self.root / "src/new.cpp").write_text("")
        self.assertEqual(self.calls(), [self.BUILD])

    def test_a_build_that_left_something_out_looks_for_it_again(self):
        self.calls()
        (self.root / "build/debug/rmp-degraded.txt").write_text("debug: wayland: not here\n")
        installed = self.root / "packages"
        installed.write_text("a")
        with unittest.mock.patch.object(rmp, "PACKAGE_LISTS", (str(installed), "/no/such")):
            self.assertConfigures()
            os.utime(installed, ns=(1, 1))  # a package more: it may be the one
            self.assertConfigures()
        # A system whose packages nobody lists: each time.
        with unittest.mock.patch.object(rmp, "PACKAGE_LISTS", ("/no/such",)):
            for _ in range(2):
                self.assertIn(self.CONFIGURE, self.calls())

    def test_a_build_that_failed_is_not_remembered(self):
        for _ in range(2):
            self.assertIn(self.CONFIGURE, self.calls("build", answers={"--build": (1, "")}))
            self.assertEqual(self.code, 1)
        self.assertConfigures()

    def test_what_is_written_there_is_read_with_care(self):
        self.calls()
        for text in ("", "{", "[]", "null", '{"name": "demo"}', '{"from": 1, "name": "demo"}',
                     '{"from": "", "name": ""}', '{"from": "x", "name": ["demo"]}'):
            with self.subTest(text=text):
                (self.root / "build/debug" / rmp.CONFIGURED).write_text(text)
                self.assertIn(self.CONFIGURE, self.calls())

    def test_each_folder_is_its_own(self):
        self.calls()
        self.assertIn(["cmake", "--preset", "release"], self.calls("build", "release"))
        self.assertEqual(self.calls(), [self.BUILD])

    def test_a_game_moved_to_another_folder_is_configured_there(self):
        self.calls()
        self.root = self.root.rename(self.root.with_name("moved"))
        self.assertIn(self.CONFIGURE, self.calls())

    def test_what_is_shipped_is_always_configured(self):
        for name in ("build.ninja", "CMakeCache.txt"):
            (self.root / "build/release").mkdir(exist_ok=True)
            (self.root / "build/release" / name).write_text("")
        ctx = rmp.Ctx(self.root)
        with windows(False), recording({"--print-name": (0, "demo\n")}, remembers=True) as rec, \
                quiet():
            rmp.build(ctx, release=True)
            rmp.build(ctx, release=True)
            rmp.build(ctx, release=True, fresh=True)
            rmp.build(ctx, release=True, extra=("-DX=1",))
        self.assertEqual([c for c, _ in rec.calls if c[:2] == ["cmake", "--preset"]],
                         [["cmake", "--preset", "release"], ["cmake", "--preset", "release"],
                          ["cmake", "--preset", "release", "-DX=1"]])


class CommandSequenceTest(unittest.TestCase):
    """What each command runs, exactly, on POSIX and on Windows."""

    NAME = {"tools/configure.py --print-name": (0, "demo\n")}

    def run_cmd(self, argv, win=False, answers=None, cwd=REPO):
        with windows(win), recording(dict(self.NAME, **(answers or {}))) as rec, quiet():
            code = rmp.main(argv, cwd=cwd)
        return code, [c for c, _ in rec.calls if "--print-name" not in " ".join(c)]

    def test_build_and_release_each_in_its_own_folder(self):
        """Seen red when both went to build/: the release configured over the
        debug tree and inherited its [dev] compiler."""
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            with windows(False), recording(self.NAME) as rec, quiet() as out:
                code = rmp.main(["build"], cwd=game)
            self.assertEqual(code, 0)
            self.assertEqual([c for c, _ in rec.calls if "--print-name" not in " ".join(c)],
                             [["cmake", "--preset", "debug"],
                              ["cmake", "--build", "--preset", "debug", "--target", "demo"]])
            self.assertIn("built  build/debug/demo", out.getvalue())
            with windows(False), recording(self.NAME) as rec, quiet() as out:
                rmp.main(["build", "release"], cwd=game)
            self.assertEqual([c for c, _ in rec.calls if "--print-name" not in " ".join(c)],
                             [["cmake", "--preset", "release"],
                              ["cmake", "--build", "--preset", "release", "--target", "demo"]])
            self.assertIn("built  build/release/demo", out.getvalue())

    def test_strip_is_its_own_tool_and_reads_a_path_from_where_it_is_typed(self):
        """A verdict of it, a refusal or a wrong word, is rmp's too."""
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp).resolve() / "g")
            (game / "src").mkdir(exist_ok=True)
            (game / "src/one.cpp").write_text("// Why.\nint one;\n")
            with contextlib.chdir(game / "src"):
                self.assertEqual(call(["strip", "one.cpp"], game / "src")[:2], (0, "    2 \u00b7 int one;\n"))
                code, out, _ = call(["strip", "one.cpp", "save"], game / "src")
                self.assertEqual(code, 0, out)
                self.assertEqual((game / "src/one.cpp").read_text(),
                                 "// rmp strip: its comments are in thirdparty/rmp/comments/\nint one;\n")
                self.assertEqual(call(["strip", "two.cpp"], game / "src")[:2], (1, "FAIL: there is no two.cpp here\n"))
                code, out, err = call(["strip"], game / "src")
                self.assertEqual((code, out), (2, ""))
                self.assertIn("rmp strip: a file, a folder, toml or all", err)

    def push(self, *argv, gh="gh", **answers):
        """`rmp push` in a repository that answers this: its status, what it says, what it
        pushed, and whether it asked GitHub for the runs that live there."""
        said = {"--print-ci": (0, "targets=[]\non_push=true\n"), "diff --quiet HEAD": (0, ""),
                "gh run list": (0, "[]"), "symbolic-ref": (0, "main\n"),
                "config branch.main.merge": (0, "refs/heads/main\n"), "git remote": (0, "origin\n")}
        said.update({{"runs": "gh run list", "ci": "--print-ci", "diff": "diff --quiet HEAD",
                      "head": "symbolic-ref", "upstream": "config branch.main.merge",
                      "remotes": "git remote"}[name]: answer for name, answer in answers.items()})
        with recording(said) as rec, unittest.mock.patch.object(rmp.shutil, "which", lambda name: gh):
            code, out, _ = call(["push", *argv])
        calls = [c for c, _ in rec.calls]
        return code, out, [c for c in calls if c[:2] == ["git", "push"]], any(c[0] == "gh" for c in calls)

    def test_push_never_ends_a_run_that_nobody_meant_to_end(self):
        live = json.dumps([{"databaseId": 7, "status": "queued", "event": "push"},
                           {"databaseId": 6, "status": "completed", "event": "push"},
                           {"databaseId": 5, "status": "in_progress", "event": "pull_request"}])
        self.assertEqual(self.push(runs=(0, live)), (rmp.FAILED, (
            "a CI run is in flight, and pushing cancels it:\n  7  queued  push\n  5  in_progress  pull_request\n\n"
            "  gh run watch 7\n  rmp push force     # if killing it is what you meant\n"), [], True))
        pushed = [["git", "push"]]
        self.assertEqual(self.push("force", runs=(0, live)), (rmp.OK, "", pushed, False))
        self.assertEqual(self.push(), (rmp.OK, "", pushed, True))
        self.assertEqual(self.push("harder")[0], rmp.USAGE)
        # Where a push starts no run there is none to end, unless the ci.yml that says so is
        # not the one being pushed.
        off = (0, "on_push=false\n")
        self.assertEqual(self.push(ci=off, runs=(0, live)), (rmp.OK, (
            "  [ci] on_push = false: a push starts no CI run, so none is checked.\n"
            "  gh workflow run ci.yml     # runs the fast lane, when you want it\n"), pushed, False))
        code, out, pushes, asked = self.push(ci=off, diff=(1, ""), runs=(0, live))
        self.assertEqual((code, pushes, asked), (rmp.FAILED, [], True))
        self.assertTrue(out.startswith(
            "  note: .github/workflows/ci.yml has changes that are not committed, and the\n"
            "        commit being pushed may still run CI on a push: checking for a run\n"), out)
        self.assertEqual(self.push(ci=(1, "rmp.toml:3: what?\n")), (rmp.FAILED, (
            "rmp.toml:3: what?\nFAIL: tools/configure.py refused the project, and CI's first step would too\n"),
            [], False))
        for answers, says in (
                ({"gh": None}, "  note: gh is not installed, so a running CI could not be checked\n"),
                ({"runs": (4, "")}, "  warning: gh could not list the CI runs; pushing without checking\n"),
                ({"runs": (0, "<html>")}, "  warning: gh answered something that is not JSON; pushing without checking\n"),
                *(({"runs": (0, odd)}, "  warning: gh answered something that is not a list of runs; pushing without "
                                       "checking\n") for odd in ("{}", "[1]"))):
            with self.subTest(answers=answers):
                self.assertEqual(self.push(**answers)[:3], (rmp.OK, says, pushed))

    def test_the_first_push_of_a_branch_ties_it_to_origin(self):
        new = {"upstream": (1, "")}
        self.assertEqual(self.push(**new)[2], [["git", "push", "-u", "origin", "main"]])
        self.assertEqual(self.push(remotes=(0, "mine\n"), **new)[2], [["git", "push"]])
        self.assertEqual(self.push(head=(1, ""))[2], [["git", "push"]])  # on no branch: git's to say
        self.assertEqual(self.push(remotes=(0, ""), **new)[:3], (rmp.FAILED, (
            "FAIL: there is no remote to push to. Make the repository on GitHub, then:\n"
            "  git remote add origin https://github.com/YOU/GAME.git\n  rmp push\n"), []))

    def test_an_example_is_found_by_its_name_built_and_played(self):
        every = ["games/01_pong", "ui/01_menu", "input/01_menu"]
        folder = rmp.EXAMPLES_DIR
        with unittest.mock.patch.object(rmp, "examples", lambda ctx: every), console(drm="0"), windows(False):
            for argv in ([], ["list"]):
                self.assertEqual(call(["example", *argv])[:2], (rmp.OK, "\n".join(every) + "\n"))
            self.assertEqual(call(["example", "a", "b"])[::2], (rmp.USAGE, "rmp example: one example at a time\n"))
            for name in ("nope", "01_menu", "pong"):
                self.assertEqual(call(["example", name])[:2], (rmp.FAILED, (
                    f"FAIL: no single example called {name!r}. These exist:\n  " + "\n  ".join(every) + "\n")))
            for name in ("01_pong", "games/01_pong", "examples/games/01_pong/"):
                with self.subTest(name=name), recording({"/example_games_01_pong": (3, "")}) as rec:
                    self.assertEqual(call(["example", name])[:2], (3, f"  built  {folder}/example_games_01_pong\n"))
                self.assertEqual([c for c, _ in rec.calls], [
                    ["cmake", "-S", ".", "-B", folder, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Debug",
                     "-DPRODUCTION_BUILD=OFF", "-DRMP_BUILD_EXAMPLES=ON"],
                    ["cmake", "--build", folder, "--target", "example_games_01_pong"],
                    [str(REPO / folder / "example_games_01_pong")]])

    def test_the_dialogues_are_checked_by_the_games_own_compiler(self):
        tool = str(REPO / "tools" / "yarn_tool.py")
        with console(drm="0"):
            self.assertEqual(self.run_cmd(["yarn", "check", "a.yarn", "b.yarn"]), (rmp.OK, [
                ["cmake", "--preset", "debug"], ["cmake", "--build", "--preset", "debug", "--target", "rmp_yarnc"],
                [sys.executable, tool, "check", "--yarnc", str(REPO / "build/debug/rmp_yarnc"), "a.yarn", "b.yarn"]]))
            self.assertEqual(self.run_cmd(["yarn", "ysls"]), (rmp.OK, [[sys.executable, tool, "ysls"]]))
        for argv in ([], ["chek"], ["ysls", "x"]):
            self.assertEqual(call(["yarn", *argv])[::2], (
                rmp.USAGE, "rmp yarn: rmp yarn takes check [FILE.yarn ...] or ysls\n"))

    def test_a_stage_takes_what_follows_it_and_says_its_name(self):
        for argv, last in ((["test", "perf"], []), (["test", "perf", "0", "3"], ["0", "3"])):
            with recording(self.NAME) as rec, quiet() as out:
                self.assertEqual(rmp.main(argv, cwd=REPO), 0)
            self.assertEqual([c for c, _ in rec.calls],
                             [[sys.executable, "tools/perf_check.py", "report", *last]])
            self.assertEqual(out.getvalue(), "== perf ==\nPASS\n")
        for argv, says in ((["test", "nope"], "no stage called 'nope'; `rmp help test` names them"),
                           (["test", "unit", "smoke"], "one stage at a time; `rmp help test` names them")):
            self.assertEqual(call(argv)[::2], (rmp.USAGE, f"rmp test: {says}\n"))

    def test_run_builds_debug_and_runs_it_and_the_exe_on_windows(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            _, calls = self.run_cmd(["run"], cwd=game)
            self.assertEqual(calls, [["cmake", "--preset", "debug"],
                                     ["cmake", "--build", "--preset", "debug", "--target", "demo"],
                                     [str(game.resolve() / "build" / "debug" / "demo")]])
            _, calls = self.run_cmd(["run"], win=True, cwd=game)
            self.assertEqual(calls[-1], [str(game.resolve() / "build" / "debug" / "demo.exe")])

    def test_pack_builds_the_packer_in_the_debug_folder(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            _, calls = self.run_cmd(["pack"], cwd=game)
            self.assertEqual(calls, [["cmake", "--preset", "debug"],
                                     ["cmake", "--build", "--preset", "debug", "--target",
                                      "pack_resources"]])

    def test_web_configures_and_builds_its_preset(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            saved = os.environ.get("EMSDK")
            os.environ["EMSDK"] = tmp
            try:
                with windows(False), recording(self.NAME) as rec, quiet() as out:
                    code = rmp.main(["web"], cwd=game)
            finally:
                if saved is None:
                    os.environ.pop("EMSDK", None)
                else:
                    os.environ["EMSDK"] = saved
            self.assertEqual(code, 0)
            self.assertEqual([c for c, _ in rec.calls if "--print-name" not in " ".join(c)],
                             [["cmake", "--preset", "web"], ["cmake", "--build", "--preset", "web"]])
            self.assertIn("build/web/demo.html", out.getvalue())

    def test_web_says_how_to_serve_it_and_what_threads_need(self):
        for threads in (False, True):
            with tempfile.TemporaryDirectory() as tmp:
                game = fake_project(Path(tmp) / "g")
                if threads:
                    with open(game / rmp.TOML, "a") as f:
                        f.write("\n[web]\nthreads = true\n")
                saved = os.environ.get("EMSDK")
                os.environ["EMSDK"] = tmp
                try:
                    with windows(False), recording(self.NAME), quiet() as out:
                        self.assertEqual(rmp.main(["web"], cwd=game), 0)
                finally:
                    if saved is None:
                        os.environ.pop("EMSDK", None)
                    else:
                        os.environ["EMSDK"] = saved
                with self.subTest(threads=threads):
                    self.assertIn("tools/web_serve.py build/web", out.getvalue())
                    self.assertNotIn("http.server", out.getvalue())
                    self.assertEqual("cross-origin isolated" in out.getvalue(), threads)
                    self.assertIs(rmp.web_threads(game), threads)

    def test_a_threaded_web_build_ships_the_workers_script(self):
        for toml, kinds in (("", ["html", "js", "wasm", "data"]),
                            ("\n[web]\nthreads = false\n", ["html", "js", "wasm", "data"]),
                            ("\n[web]\nthreads = true\n", ["html", "js", "wasm", "data", "worker.js"]),
                            ('\n[web]\nthreads = "yes"\n', ["html", "js", "wasm", "data"])):
            with tempfile.TemporaryDirectory() as tmp:
                game = fake_project(Path(tmp) / "g")
                with open(game / rmp.TOML, "a") as f:
                    f.write(toml)
                ctx = unittest.mock.Mock(root=game, name=lambda: "demo")
                ctx.name = lambda: "demo"
                with self.subTest(toml=toml):
                    self.assertEqual([p.name for p in rmp.web_files(ctx)],
                                     [f"demo.{k}" for k in kinds])

    def test_example_builds_in_its_own_folder(self):
        _, calls = self.run_cmd(["example", "games/01_pong"])
        self.assertEqual(calls[0][:5], ["cmake", "-S", ".", "-B", "build/examples"])
        self.assertEqual(calls[1], ["cmake", "--build", "build/examples", "--target",
                                    "example_games_01_pong"])
        self.assertEqual(calls[2], [str(REPO / "build" / "examples" / "example_games_01_pong")])

    def test_the_test_stages_build_and_run_in_the_debug_folder(self):
        debug = REPO / "build" / "debug"
        for stage, want in (
                ("unit", [["cmake", "--preset", "debug", "-DBUILD_TESTS=ON", "-DRMP_WERROR=ON"],
                          ["cmake", "--build", "--preset", "debug", "--target", "unit_test"],
                          ["bash", "tools/test_locales.sh", "build/test-locales"],
                          [str(debug / "unit_test")],
                          [str(debug / "unit_test"), "--order-by=rand", "--rand-seed=1337",
                           "--test-suite-exclude=audio: device"],
                          ["cmake", "--build", "--preset", "debug", "--target", "game_test"],
                          [str(debug / "game_test")]]),
                ("layout", [["cmake", "--preset", "debug", "-DBUILD_UI_TESTS=ON"],
                            ["cmake", "--build", "--preset", "debug", "--target",
                             "ui_layout_test"],
                            [str(debug / "ui_layout_test")]])):
            with self.subTest(stage=stage):
                with windows(False), recording(self.NAME) as rec, quiet(), \
                        unittest.mock.patch.object(rmp, "find_bash", lambda: "bash"):
                    self.assertEqual(rmp.main(["test", stage], cwd=REPO), 0)
                self.assertEqual([c for c, _ in rec.calls], want)
                envs = [e for c, e in rec.calls if c[0].endswith("unit_test")]
                for env in envs:
                    self.assertEqual(env, {"LOCPATH": "build/test-locales"})

    def test_web_refuses_without_the_emsdk_before_running_anything(self):
        env = dict(os.environ)
        env.pop("EMSDK", None)
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            saved = os.environ.pop("EMSDK", None)
            try:
                code, calls = self.run_cmd(["web"], cwd=game)
            finally:
                if saved is not None:
                    os.environ["EMSDK"] = saved
            self.assertEqual(code, 1)
            self.assertEqual(calls, [])

    def test_android_on_both(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            apk = game / "raymob" / "app" / "build" / "x.apk"
            apk.parent.mkdir(parents=True)
            apk.write_text("")
            _, calls = self.run_cmd(["android"], cwd=game)
            self.assertEqual(calls[-1], ["sh", "./gradlew", "assembleDebug"])

    def test_unpack_with_and_without_a_pack(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            pack = game / "resources" / "resources.rres"
            pack.parent.mkdir()
            pack.write_text("x")
            self.assertEqual(self.run_cmd(["unpack"], cwd=game)[0], 0)
            self.assertFalse(pack.exists())
            self.assertEqual(self.run_cmd(["unpack"], cwd=game)[0], 0)



class SmokeStepTest(unittest.TestCase):
    """`rmp test smoke` boots the game and reads what it printed -- and, now,
    how it ended. The markers come out before the process ends, and a Debug
    build's LeakSanitizer reports at exit, after them, with a status the step
    used to ignore: a game that leaked passed."""

    BOOTED = ("INFO: RAY_TEST_BOOT_OK assets_failed=0 assets_requested=1\n"
              "INFO: RAY_TEST_RENDER_OK frame=5 hash=1\nINFO: RAY_TEST_DONE_FRAMES rendered=10\n"
              "INFO: RAY_TEST_REPORTS=0\n")
    # What src/rmp/app/app.cpp says when InitWindow() opened nothing.
    NO_SCREEN = ("WARNING: GLFW: Failed to initialize GLFW\n"
                 "WARNING: SYSTEM: Failed to initialize platform\n"
                 "ERROR: RAY_TEST_BOOT_FAIL no window: InitWindow() did not initialise the "
                 "platform.\n")

    def smoke(self, code, out, no_screen=(1, NO_SCREEN), system="Linux"):
        """A game that says that. Started with an empty DISPLAY and WAYLAND_DISPLAY,
        it answers `no_screen`."""
        def game_run(env):
            return no_screen if env.get("DISPLAY") == "" else (code, out)

        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            answers = {"tools/configure.py --print-name": (0, "demo\n"),
                       str(Path("build") / "debug" / "demo"): game_run}
            original = rmp.system_name
            rmp.system_name = lambda: system
            try:
                with windows(False), recording(answers) as rec, quiet() as printed:
                    code = rmp.main(["test", "smoke"], cwd=game)
            finally:
                rmp.system_name = original
            self.runs = [env for argv, env in rec.calls if argv[0].endswith("demo")]
            return code, printed.getvalue()

    def test_with_no_screen_the_game_says_so_and_ends_with_1(self):
        """raylib's CloseWindow() after a failed InitWindow() called OpenGL
        through pointers nobody loaded: SIGSEGV on the way out, or ASan's SEGV
        report in a Debug build (seen 2026-12-11 with a driver that refused).
        The smoke starts the game a second time with no screen, and holds it to
        the failure it should be: RAY_TEST_BOOT_FAIL and 1."""
        code, out = self.smoke(0, self.BOOTED)
        self.assertEqual(code, 0, out)
        self.assertIn("with no screen to open a window on, it said so and ended with 1", out)
        self.assertEqual(self.runs[1], {"RAY_TEST_MAX_FRAMES": "10", "DISPLAY": "",
                                        "WAYLAND_DISPLAY": ""})
        segv = ("==9==ERROR: AddressSanitizer: SEGV on unknown address 0xfffffffffffffff8\n"
                "    #0 0x5 in rlUnloadRenderBatch thirdparty/raylib/src/rlgl.h:2915:5\n")
        for answer, says in (((1, self.NO_SCREEN + segv), "a sanitizer reported the run above"),
                             ((-11, self.NO_SCREEN), "the game ended with -11"),
                             ((0, self.NO_SCREEN), "the game ended with 0"),
                             ((1, "WARNING: something else\n"), "it must say RAY_TEST_BOOT_FAIL"),
                             ((0, self.BOOTED), "the game ended with 0")):
            with self.subTest(answer=answer):
                code, out = self.smoke(0, self.BOOTED, no_screen=answer)
                self.assertEqual(code, 1, out)
                self.assertIn("with no screen to open a window on", out)
                self.assertIn(says, out)

    def test_only_linux_has_a_run_with_no_screen(self):
        for system in ("Darwin", "Windows", "FreeBSD"):
            with self.subTest(system=system):
                code, out = self.smoke(0, self.BOOTED, no_screen=(-11, ""), system=system)
                self.assertEqual(code, 0, out)
                self.assertNotIn("no screen", out)
                self.assertEqual(len(self.runs), 1)

    def test_a_mistake_the_framework_reported_fails_the_smoke(self):
        """RAY_TEST_REPORTS=<n> is how many of the game's mistakes the
        framework said once (RMP_REPORT_ONCE), printed after the last frame.
        In a game as in the framework, 0 or a failure --
        and a run that printed no count proves nothing, so it fails too."""
        clean = self.BOOTED.replace("INFO: RAY_TEST_REPORTS=0\n", "")
        warning = 'WARNING: UI: rmp::ui::button("Pause") outside begin()/end()\n'
        for count in ("1", "10", "2 "):
            with self.subTest(count=count):
                code, out = self.smoke(0, clean + warning + f"INFO: RAY_TEST_REPORTS={count}\n")
                self.assertEqual(code, 1, out)
                self.assertIn("the framework reported a mistake in the game", out)
                self.assertIn(warning.strip(), out)
        code, out = self.smoke(0, clean)
        self.assertEqual(code, 1, out)
        self.assertIn("no RAY_TEST_REPORTS line", out)
        code, out = self.smoke(0, clean + "INFO: RAY_TEST_REPORTS=0\n")
        self.assertEqual(code, 0, out)
        self.assertIn("the framework reported no mistake in it", out)

    def test_a_clean_run_passes(self):
        code, out = self.smoke(0, self.BOOTED)
        self.assertEqual(code, 0, out)
        self.assertIn("booted and rendered", out)

    def test_an_exit_status_is_a_failure_even_after_every_marker(self):
        """Seen red with a game that exits 23 -- LeakSanitizer's own status."""
        code, out = self.smoke(23, self.BOOTED)
        self.assertEqual(code, 1, out)
        self.assertIn("the game exited with status 23", out)

    def test_a_sanitizer_report_is_a_failure_whatever_the_status(self):
        for report in ("==7==ERROR: LeakSanitizer: detected memory leaks\n",
                       "==7==ERROR: AddressSanitizer: heap-use-after-free on address\n",
                       "src/rmp/x.cpp:3:5: runtime error: signed integer overflow\n"):
            for status in (0, 1):
                with self.subTest(report=report, status=status):
                    code, out = self.smoke(status, self.BOOTED + report)
                    self.assertEqual(code, 1, out)
                    self.assertIn("a sanitizer reported the run above", out)
                    self.assertIn(report.strip(), out)

    def test_the_report_is_what_gets_printed(self):
        text = "a\nb\n==1==ERROR: AddressSanitizer: x\n" + "".join(f"#{i}\n" for i in range(60))
        report = rmp.sanitizer_report(text)
        self.assertTrue(report.startswith("==1==ERROR: AddressSanitizer: x"))
        self.assertEqual(len(report.splitlines()), 40)
        self.assertEqual(rmp.sanitizer_report(self.BOOTED), "")

class RunRrTest(unittest.TestCase):
    """`rmp run [rr] [release]`: debug by default, the
    release a player gets with `release`, and with `rr` the run recorded by
    rr into build/rr/ -- an optional tool of the developer's, never in the
    image or CI, so these stand in for it."""

    def run_it(self, args, which="/usr/bin/rr", system="Linux", sanitize=None,
               trace=True, code=0):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            if sanitize is not None:
                with open(game / rmp.TOML, "a") as f:
                    f.write(f"[dev]\nsanitize = {json.dumps(sanitize)}\n")

            def played(env):
                if trace and env.get("_RR_TRACE_DIR"):
                    folder = Path(env["_RR_TRACE_DIR"])
                    (folder / "demo-0").mkdir(parents=True)
                    (folder / "latest-trace").symlink_to("demo-0")
                return code, ""

            answers = {"tools/configure.py --print-name": (0, "demo\n"), "/demo": played}
            real_which = shutil.which
            with windows(False), console(drm="0"), recording(answers) as rec, \
                    quiet() as printed, contextlib.redirect_stderr(printed), \
                    unittest.mock.patch.object(rmp, "system_name", lambda: system), \
                    unittest.mock.patch.object(rmp.shutil, "which",
                                               lambda n, *a, **k: which if n == "rr"
                                               else real_which(n, *a, **k)):
                try:
                    status = rmp.main(args, cwd=game)
                except SystemExit as stop:
                    status = stop.code
            self.calls = rec.calls
            self.game = game
            return status, printed.getvalue()

    def started(self):
        return [(argv, env) for argv, env in self.calls if argv[-1].endswith("/demo")]

    def test_run_is_debug_and_release_is_the_release(self):
        status, out = self.run_it(["run"])
        self.assertEqual(status, 0, out)
        self.assertIn(["cmake", "--preset", "debug"], [argv for argv, _ in self.calls])
        self.assertTrue(self.started()[0][0][-1].endswith(str(Path("build/debug/demo"))))
        status, out = self.run_it(["run", "release"])
        self.assertEqual(status, 0, out)
        self.assertIn(["cmake", "--preset", "release"], [argv for argv, _ in self.calls])
        self.assertTrue(self.started()[0][0][-1].endswith(str(Path("build/release/demo"))))

    def test_rr_keeps_what_the_sanitizers_were_told_already(self):
        for told, wants in (("", "detect_leaks=0"), ("verbosity=1", "verbosity=1:detect_leaks=0")):
            with self.subTest(told=told), unittest.mock.patch.dict(os.environ, ASAN_OPTIONS=told):
                self.assertEqual(self.run_it(["run", "rr"])[0], 0)
                self.assertEqual(self.started()[0][1]["ASAN_OPTIONS"], wants)

    def test_rr_records_into_build_rr_and_says_how_to_replay(self):
        for args, preset in ((["run", "rr"], "debug"), (["run", "rr", "release"], "release"),
                             (["run", "release", "rr"], "release")):
            with self.subTest(args=args):
                status, out = self.run_it(args, code=3)
                self.assertEqual(status, 3, out)  # the game's own exit code
                argv, env = self.started()[0]
                self.assertEqual(argv[:2], ["rr", "record"])
                self.assertTrue(argv[-1].endswith(str(Path(f"build/{preset}/demo"))), argv)
                self.assertEqual(env["_RR_TRACE_DIR"], str(self.game / "build" / "rr"))
                self.assertIn("detect_leaks=0", env["ASAN_OPTIONS"])
                self.assertIn("replay    rr replay build/rr/latest-trace", out)

    def test_a_recording_rr_could_not_make_is_said(self):
        status, out = self.run_it(["run", "rr"], trace=False, code=1)
        self.assertEqual(status, 1, out)
        self.assertIn("nothing recorded: rr needs the processor's performance counters", out)

    def test_what_rr_cannot_do_is_refused_before_a_build(self):
        for args, kw, says in (
                (["run", "rr"], {"which": None}, "rr is not installed: `rmp doctor` says how"),
                (["run", "rr"], {"system": "Darwin"}, "rr records on Linux only, and this is Darwin"),
                (["run", "rr", "sudo"], {}, "sudo or rr, not both"),
                (["run", "rr", "rr"], {}, "each word once"),
                (["run", "fast"], {},
                 "rmp run takes perf, rr, release, sudo, --verbose or windows, not 'fast'"),
                (["run", "rr"], {"sanitize": ["valgrind"]}, "valgrind and rr cannot both run")):
            with self.subTest(args=args, kw=kw):
                status, out = self.run_it(args, **kw)
                self.assertNotEqual(status, 0, out)
                self.assertIn(says, out)
                self.assertEqual(self.started(), [])
                if "valgrind" not in says:
                    self.assertNotIn(["cmake", "--preset", "debug"],
                                     [argv for argv, _ in self.calls])


class RunPerfTest(unittest.TestCase):
    """`rmp run perf`: the game's release, played as the
    .toml says, and how long its frames took when it ends -- from the file
    the framework's frame record writes (RMP_PERF_FRAMES) and the renderer
    raylib names in the log."""

    # A record as src/rmp/app/clock.cpp writes it; a test names what differs.
    HEAD = {"refresh": 60, "vsync": 1, "fps": 0, "capped": 0, "dpi": "1.00",
            "batch": "8192 1 256", "textures": "0 0", "largest": "0 0 0 ",
            "render_textures": "0 0", "fonts": "0 0", "shaders": 0, "sounds": "0 0",
            "music": 0, "images": "0 0", "stack": "35328 8388608", "heap": "0 0 0"}

    @classmethod
    def record(cls, frames, samples=None, **head):
        values = {**cls.HEAD, **head}
        samples = samples or [(0, 0, 0, 0, 0, 0)] * len(frames)
        lines = ["rmp-perf 3", *(f"{k} {values[k]}" for k in cls.HEAD), f"frames {len(frames)}"]
        lines += [f"{f:.4f} " + " ".join(str(c) for c in s) for f, s in zip(frames, samples)]
        return "\n".join(lines) + "\n"

    def summary(self, frames, renderer="NVIDIA GeForce RTX 3060/PCIe/SSE2", **head):
        return "\n".join(rmp.perf_summary("demo", rmp.read_frame_record(
            self.record(frames, **head)), renderer))

    def test_a_record_reads_back(self):
        r = rmp.read_frame_record(self.record([16.6667, 17.0], refresh=144, capped=144))
        self.assertEqual((r.refresh, r.vsync, r.fps, r.capped), (144, True, 0, 144))
        self.assertEqual(r.frames, [16.6667, 17.0])

    def test_a_record_that_is_not_one_is_refused_with_what_is_wrong(self):
        good = self.record([1.0, 2.0])
        for bad, says in ((good.replace("rmp-perf 3", "rmp-perf 2"), "rmp-perf 3"),
                          (good.replace("refresh 60", "refresh sixty"), "refresh sixty"),
                          (good.replace("capped 0", "cap 0"), "where capped goes"),
                          (good.replace("dpi 1.00", "dpi one"), "dpi one"),
                          (good.replace("batch 8192 1 256", "batch 8192 1"), "batch 8192 1"),
                          (good.replace("batch 8192 1 256", "batch 8192 1 256 9"), "256 9"),
                          (good.replace("textures 0 0", "textures 0 -1"), "textures 0 -1"),
                          (good.replace("frames 2", "frames 3"), "says 3 frames and holds 2"),
                          (good.replace("2.0000 0 0 0 0 0 0", "two 0 0 0 0 0 0"), "not a number"),
                          (good.replace("2.0000 0 0 0 0 0 0", "2.0000 0 0 0 0 0"), "holds 6 numbers"),
                          ("rmp-perf 3\nrefresh 60\n", "ends after"), ("", "rmp-perf 3")):
            with self.subTest(says=says):
                with self.assertRaises(rmp.Refused) as caught:
                    rmp.read_frame_record(bad)
                self.assertIn(says, str(caught.exception))

    def test_it_reads_what_the_framework_writes(self):
        # The record tests/clock_test.cpp holds src/rmp/app/clock.cpp to: one
        # writer, one reader, and the two cannot drift.
        test = (REPO / "tests" / "clock_test.cpp").read_text()
        start = test.index('"rmp-perf 3')
        literal = test[start:test.index(");", start)]
        written = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', literal))
        r = rmp.read_frame_record(written.encode().decode("unicode_escape"))
        self.assertEqual((r.refresh, r.vsync, r.capped, r.dpi), (144, True, 144, 1.5))
        self.assertEqual(r.head["batch"], [8192, 1, 256])
        self.assertEqual(r.frames, [12.5, 12.5])
        self.assertEqual(r.samples, [(3, 300, 1, 30, 1, 0), (4, 400, 1, 40, 1, 0)])
        self.assertEqual(r.largest_name, "")

    def test_the_header_keys_are_the_writers_in_its_order(self):
        source = (REPO / "src" / "rmp" / "app" / "clock.cpp").read_text()
        start = source.index('"rmp-perf 3')
        literals = source[start:source.index("h.refresh", start)]
        fmt = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', literals))
        keys = [line.split(" ")[0] for line in fmt.split("\\n")[1:] if line]
        self.assertEqual(keys, list(rmp.RECORD_KEYS))
        for key, count in rmp.RECORD_KEYS.items():
            line = next(line for line in fmt.split("\\n") if line.startswith(key + " "))
            self.assertEqual(line.count("%") - line.count("%s"), max(1, count), line)

    def test_a_share_of_an_ordered_list(self):
        for share, value in ((0.0, 1), (0.25, 1), (0.5, 2), (0.75, 3), (1.0, 4), (1.5, 4)):
            with self.subTest(share=share):
                self.assertEqual(rmp.percentile([1, 2, 3, 4], share), value)
        self.assertEqual(rmp.percentile([7], 0.99), 7)

    def test_one_space_and_no_more_is_between_two_numbers(self):
        good = self.record([1.0, 2.0], textures="3 4")
        for bad in (good.replace("textures 3 4", "textures 3  4"), good.replace("2.0000 0 0", "2.0000  0")):
            with self.subTest(bad=bad), self.assertRaises(rmp.Refused):
                rmp.read_frame_record(bad)
        # The heaviest texture has no name when there is none.
        self.assertEqual(rmp.read_frame_record(self.record([1.0], largest="0 0 0")).largest_name, "")

    def test_a_name_with_spaces_is_the_rest_of_its_line(self):
        r = rmp.read_frame_record(self.record([1.0], largest="64 64 16384 sprites/big atlas.png"))
        self.assertEqual(r.head["largest"], [64, 64, 16384])
        self.assertEqual(r.largest_name, "sprites/big atlas.png")

    def test_the_numbers_leave_the_start_out(self):
        # The start (loading, the first textures), then a steady game with a
        # few slow frames at the end.
        frames = [100.0] * rmp.PERF_WARMUP + [10.0] * 97 + [20.0, 30.0, 40.0]
        out = self.summary(frames)
        self.assertIn(f"{len(frames)} frames", out)
        self.assertIn(f"the first {rmp.PERF_WARMUP} left out", out)
        self.assertIn("median 10.00 ms", out)
        self.assertIn("worst 40.00", out)
        self.assertIn("p95 10.00", out)
        self.assertIn("p99 30.00", out)
        self.assertIn("median 100.0", out)  # frames a second
        self.assertIn("1 % low 25.0", out)  # the slowest frame of 100: 40 ms
        self.assertIn("renderer NVIDIA GeForce RTX 3060/PCIe/SSE2", out)
        self.assertNotIn("limit", out)

    def test_a_short_run_keeps_every_frame(self):
        out = self.summary([10.0] * 20)
        self.assertNotIn("left out", out)
        self.assertIn("median 10.00 ms", out)
        self.assertIn("no frame was drawn", "\n".join(rmp.perf_summary(
            "demo", rmp.read_frame_record(self.record([])), None)))

    def test_the_whole_summary_of_a_minute(self):
        # The slowest 1 % of 5,700 frames are 57: the 56 slow ones, and one that was not.
        frames = [102.0] * rmp.PERF_WARMUP + [10.0] * 5644 + [50.0] * 56
        self.assertEqual(self.summary(frames), (
            "  perf     demo, the release: 5730 frames in 62.3 s (the first 30 left out: the start)\n"
            "  renderer NVIDIA GeForce RTX 3060/PCIe/SSE2\n"
            "  frame    median 10.00 ms   mean 10.39   p95 10.00   p99 10.00   worst 50.00\n"
            "  FPS      mean 96.2   median 100.0   1 % low 20.3 (the slowest 1 % of frames)"))
        self.assertIn("  FPS      mean 2000.0   median 2000.0   1 % low 2000.0 ", self.summary([0.5] * 10))
        self.assertIn("  FPS      mean -   median -   1 % low - ", self.summary([0.0] * 10))

    def test_where_the_start_ends_and_how_near_a_limit_is(self):
        for count, left in ((2 * rmp.PERF_WARMUP, False), (2 * rmp.PERF_WARMUP + 1, True)):
            with self.subTest(count=count):
                self.assertEqual("the first 30 left out" in self.summary([10.0] * count), left)
        # Within 5 % of what may hold it, on either side, and no farther.
        for median, near in ((10.5, True), (9.5, True), (10.5004, False), (9.4996, False)):
            for limit in ({"fps": 100, "vsync": 0}, {"refresh": 100, "vsync": 1}):
                with self.subTest(median=median, limit=limit):
                    self.assertEqual("  limit " in self.summary([median] * 10, **limit), near)
        self.assertIn("[window] fps = 1 caps the game", self.summary([1000.0] * 10, fps=1))
        self.assertNotIn("  limit ", self.summary([50.0] * 10, fps=30, vsync=0))
        # A screen whose rate nobody knows is not one that holds a game back.
        self.assertNotIn("  limit ", self.summary([10.0] * 10, refresh=0, vsync=1))

    def test_it_says_what_held_the_game_back(self):
        self.assertIn("vsync: the frames come at the screen's 60 Hz",
                      self.summary([16.6667] * 100, refresh=60, vsync=1))
        self.assertIn("[window] fps = 30 caps the game",
                      self.summary([33.3333] * 100, vsync=0, fps=30))
        self.assertIn("capped at 144 FPS", self.summary([6.9444] * 100, refresh=144, capped=144))
        self.assertNotIn("limit", self.summary([5.0] * 100, refresh=60, vsync=1))

    def test_the_renderer_says_when_it_is_software(self):
        self.assertIn("software: drawn on the processor",
                      self.summary([5.0] * 10, renderer="llvmpipe (LLVM 19.1.7, 256 bits)"))
        self.assertIn("not named", self.summary([5.0] * 10, renderer=None))
        # One list of the OpenGL that draw in software, here and in the report.
        sys.path.insert(0, str(REPO))
        from tools import perf_check
        self.assertEqual(rmp.SOFTWARE_GL.pattern, perf_check.SOFTWARE_GL.pattern)

    def run_it(self, args, wrote=True, code=0, use=None):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            started = []

            def tee(ctx, argv, env, path):
                started.append((argv, env, path))
                if wrote:
                    Path(env["RMP_PERF_FRAMES"]).write_text(
                        self.record([12.5] * 100, [(2, 8, 1, 3, 1, 0)] * 100))
                path.write_text("INFO:     > Renderer: AMD Radeon RX 7600 (radeonsi)\n")
                done = subprocess.CompletedProcess(argv, code)
                done.use = use
                return done

            answers = {"tools/configure.py --print-name": (0, "demo\n")}
            with windows(False), console(drm="0"), recording(answers) as rec, \
                    quiet() as printed, contextlib.redirect_stderr(printed), \
                    unittest.mock.patch.object(rmp, "tee_run", side_effect=tee):
                try:
                    status = rmp.main(args, cwd=game)
                except SystemExit as stop:
                    status = stop.code
            self.calls, self.started, self.game = rec.calls, started, game
            return status, printed.getvalue()

    def test_perf_plays_the_release_and_prints_the_numbers(self):
        for args in (["run", "perf"], ["run", "perf", "release"], ["run", "release", "perf"]):
            with self.subTest(args=args):
                status, out = self.run_it(args)
                self.assertEqual(status, 0, out)
                self.assertIn(["cmake", "--preset", "release"], [a for a, _ in self.calls])
                argv, env, log = self.started[0]
                self.assertTrue(str(argv[-1]).endswith(str(Path("build/release/demo"))), argv)
                frames = Path(env["RMP_PERF_FRAMES"])
                self.assertTrue(frames.is_absolute())  # a release changes into its folder
                self.assertEqual(frames.parent, (self.game / rmp.PERF_RUN_DIR).resolve())
                self.assertIn("renderer AMD Radeon RX 7600 (radeonsi)", out)
                self.assertIn("median 12.50 ms", out)
                self.assertIn("mean 80.0", out)

    LOG = ("INFO: GL: OpenGL device information:\n"
           "INFO:     > Vendor:   AMD\n"
           "INFO:     > Renderer: AMD Radeon RX 7600 (radeonsi)\n"
           "INFO:     > Version:  4.6 (Core Profile) Mesa 24.0.5\n"
           "INFO:     > GLSL:     4.60\n"
           "INFO: PLATFORM: DESKTOP (GLFW - X11): Initialized successfully\n"
           "INFO:     > Display size: 2560 x 1440\n"
           "INFO:     > Screen size:  1280 x 720\n"
           "INFO:     > Render size:  2560 x 1440\n")

    def details(self, samples=None, use=None, unmeasured="", log=LOG, **head):
        frames = [16.0] * len(samples or [(0, 0, 0, 0, 0, 0)] * 10)
        record = rmp.read_frame_record(self.record(frames, samples, **head))
        return "\n".join(rmp.perf_details(record, log, use, unmeasured))

    def test_the_whole_of_verbose_when_there_is_one_of_each(self):
        one = self.details([(1, 1, 2, 1, 2, 1)] * 10, rmp.ProcessUse(cpu=1.0, peak=150 << 20, wall=0.5),
                           refresh=144, dpi="2.00", batch="16384 1 512", textures=f"1 {4 << 20}",
                           largest=f"1024 1024 {4 << 20} ", music=1, heap="1 1572864 2048")
        self.assertEqual(one, (
            "  OpenGL   4.6 (Core Profile) Mesa 24.0.5, GLSL 4.60, by AMD\n"
            "  window   DESKTOP (GLFW - X11); 1280x720, drawn at 2560x1440; DPI scale 2.00; "
            "the display 2560x1440 at 144 Hz\n"
            "  draws    a frame: 1 draw call (most 1), 1 vertex (most 1), 2 batches drawn (most 2)\n"
            "  batch    16,384 quads, 1 buffer, 512 draw calls before it is drawn ([raylib.batch])\n"
            "           it filled up within a frame: a bigger [raylib.batch] quads draws the same "
            "frame in fewer calls\n"
            "  textures 1 at most, 4.0 MiB on the GPU; the heaviest 1024x1024, 4.0 MiB\n"
            "  audio    0 sounds at most, 0.0 MiB; 1 music stream\n"
            "  objects  1 object (most 1) a frame, in 2 scenes (most 2)\n"
            "  stack    34.5 KB at most, of the 8.0 MB this system gives\n"
            "  heap     1.5 MB at most, 2.0 KB as it ended: what the game asked for, not the "
            "graphics driver\n"
            "           1 allocation (most 1) a frame\n"
            "  memory   150.0 MiB at most (what the process held in RAM)\n"
            "  CPU      1.0 s in 0.5 s of play: 200 % of one core (every thread)"))

    def test_verbose_leaves_out_what_the_log_does_not_name(self):
        log = "".join(line + "\n" for line in self.LOG.splitlines()
                      if "Vendor" not in line and "GLSL" not in line and "Render size" not in line)
        lines = self.details(log=log, refresh=0, dpi="0.00",
                             use=rmp.ProcessUse(cpu=1.0, peak=1 << 20, wall=0.0)).splitlines()
        self.assertEqual(lines[:2], [
            "  OpenGL   4.6 (Core Profile) Mesa 24.0.5",
            "  window   DESKTOP (GLFW - X11); 1280x720; the display 2560x1440"])
        self.assertEqual(lines[-1], "  CPU      1.0 s in 0.0 s of play: 0 % of one core (every thread)")
        # The start is left out of these numbers where it is left out of the summary's.
        for steady, most in ((rmp.PERF_WARMUP, 999), (rmp.PERF_WARMUP + 1, 12)):
            with self.subTest(steady=steady):
                self.assertIn(f"(most {most})", self.details(
                    [(999, 0, 0, 0, 1, 0)] * rmp.PERF_WARMUP + [(12, 0, 0, 0, 1, 0)] * steady))

    def test_verbose_names_the_opengl_and_the_window(self):
        out = self.details(refresh=144, dpi="2.00")
        self.assertIn("OpenGL   4.6 (Core Profile) Mesa 24.0.5, GLSL 4.60, by AMD", out)
        self.assertIn("window   DESKTOP (GLFW - X11); 1280x720, drawn at 2560x1440; "
                      "DPI scale 2.00; the display 2560x1440 at 144 Hz", out)
        # A log that names nothing: no line made up.
        record = rmp.read_frame_record(self.record([16.0]))
        self.assertNotIn("OpenGL", "\n".join(rmp.perf_details(record, "", None)))

    def test_verbose_says_what_a_frame_drew_past_the_start(self):
        start = [(999, 99999, 9, 0, 1, 70)] * rmp.PERF_WARMUP
        steady = [(12, 4800, 1, 100, 1, 0)] * 60 + [(40, 20000, 3, 150, 2, 7)]
        out = self.details(start + steady, heap="1 900 800")
        self.assertIn("           0 allocations (most 7) a frame", out)
        self.assertIn("draws    a frame: 12 draw calls (most 40), 4,800 vertices (most 20,000), "
                      "1 batch drawn (most 3)", out)
        self.assertIn("objects  100 objects (most 150) a frame, in 1 scene (most 2)", out)
        self.assertIn("batch    8,192 quads, 1 buffer, 256 draw calls before it is drawn "
                      "([raylib.batch])", out)
        self.assertNotIn("filled up", out)

    def test_verbose_says_when_the_batch_fills_up(self):
        out = self.details([(3, 40000, 3, 10, 1, 0)] * 10, batch="16384 2 512")
        self.assertIn("16,384 quads, 2 buffers, 512 draw calls", out)
        self.assertIn("a bigger [raylib.batch] quads draws the same frame in fewer calls", out)

    def test_verbose_says_when_nothing_was_counted(self):
        out = self.details([(0, 0, 0, 5, 1, 0)] * 10, batch="0 0 0")
        self.assertIn("not counted: this renderer draws without raylib's batch", out)
        self.assertNotIn("batch    ", out)

    def test_verbose_lists_the_resources_at_their_most(self):
        out = self.details(textures=f"14 {22 << 20}",
                           largest=f"2048 2048 {16 << 20} sprites/big atlas.png",
                           render_textures=f"2 {8 << 20}", fonts=f"3 {1 << 20}", shaders=1,
                           sounds=f"9 {4 << 20}", music=2, images=f"1 {1 << 20}")
        self.assertIn("textures 14 at most, 22.0 MiB on the GPU; the heaviest 2048x2048, "
                      "16.0 MiB: sprites/big atlas.png", out)
        self.assertIn("targets  2 render textures at most, 8.0 MiB", out)
        self.assertIn("fonts    3 fonts at most, their atlases 1.0 MiB", out)
        self.assertIn("images   1 images at most, 1.0 MiB in memory", out)
        self.assertIn("shaders  1 at most", out)
        self.assertIn("audio    9 sounds at most, 4.0 MiB; 2 music streams", out)
        quiet = self.details()
        self.assertIn("textures none through rmp::assets", quiet)
        for absent in ("targets", "fonts", "images", "shaders", "audio"):
            self.assertNotIn(absent + " ", quiet.replace("textures none", ""))

    def test_verbose_says_what_the_process_used(self):
        out = self.details(use=rmp.ProcessUse(cpu=12.0, peak=150 << 20, wall=60.0))
        self.assertIn("memory   150.0 MiB at most (what the process held in RAM)", out)
        self.assertIn("CPU      12.0 s in 60.0 s of play: 20 % of one core", out)
        out = self.details(unmeasured="the game ran under sudo")
        self.assertIn("memory   not measured: the game ran under sudo", out)
        self.assertNotIn("CPU", out)

    def test_waited_counts_a_real_program(self):
        if not hasattr(os, "wait4"):
            self.skipTest("Windows: os.wait4 does not exist, and waited() says None")
        code = "x = bytearray(64 << 20); import sys; sys.exit(3)"
        proc = subprocess.Popen([sys.executable, "-c", code])
        status, use = rmp.waited(proc, time.monotonic())
        self.assertEqual(status, 3)
        self.assertEqual(proc.returncode, 3)
        self.assertGreaterEqual(use.peak, 64 << 20)
        # Bytes, and not a thousand times that. Until it starts its program a child counts
        # its parent's memory as its own, and this parent is 2 GB in mutation testing.
        import resource
        parent = (resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
                  * (1 if sys.platform == "darwin" else 1024))
        self.assertLess(use.peak, max(1 << 30, 2 * parent))
        self.assertGreater(use.cpu, 0)
        self.assertGreater(use.wall, 0)
        self.assertLess(use.wall, 600)
        # The system counts it in bytes on macOS, and in KiB everywhere else.
        for platform, unit in (("darwin", 1), ("linux", 1024), ("freebsd14", 1024)):
            used = types.SimpleNamespace(ru_utime=1.0, ru_stime=0.5, ru_maxrss=3)
            with self.subTest(platform=platform), unittest.mock.patch.object(rmp.sys, "platform", platform), \
                    unittest.mock.patch.object(rmp.os, "wait4", lambda pid, how: (pid, 0, used)):
                _, use = rmp.waited(types.SimpleNamespace(pid=1), time.monotonic())
                self.assertEqual((use.peak, use.cpu), (3 * unit, 1.5))
        proc = subprocess.Popen([sys.executable, "-c", "import os, signal; "
                                 "os.kill(os.getpid(), signal.SIGTERM)"])
        status, _ = rmp.waited(proc, time.monotonic())
        self.assertEqual(status, -15)

    def test_without_wait4_the_status_and_no_use(self):
        proc = subprocess.Popen([sys.executable, "-c", "import sys; sys.exit(4)"])
        with unittest.mock.patch.object(rmp.os, "wait4", None, create=True):
            status, use = rmp.waited(proc, time.monotonic())
        self.assertEqual((status, use), (4, None))

    def test_perf_verbose_prints_the_details_and_plain_perf_does_not(self):
        use = rmp.ProcessUse(cpu=2.0, peak=80 << 20, wall=4.0)
        status, out = self.run_it(["run", "perf", "--verbose"], use=use)
        self.assertEqual(status, 0, out)
        self.assertIn("median 12.50 ms", out)
        self.assertIn("memory   80.0 MiB at most", out)
        self.assertIn("draws    a frame:", out)
        status, out = self.run_it(["run", "perf"], use=use)
        self.assertEqual(status, 0, out)
        self.assertNotIn("memory", out)
        self.assertNotIn("draws ", out)

    def test_under_sudo_the_use_is_not_the_games(self):
        # The program rmp starts is sudo; what the system counts is sudo's.
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            ctx = rmp.Ctx(game)

            def start(ctx, exe, env=None, sudo=None, debug=None, tee=None, **_):
                started.append((exe, sudo, debug, tee))
                Path(env["RMP_PERF_FRAMES"]).write_text(self.record([10.0] * 10))
                # A driver's name with a byte that is no character is no reason to stop.
                tee.write_bytes(b"INFO:     > Renderer: Caf\xe9\n")
                done = subprocess.CompletedProcess([str(exe)], 0)
                if counted:
                    done.use = rmp.ProcessUse(cpu=0.01, peak=4 << 20, wall=5.0)
                return done

            for sudo, counted, says in (
                    (True, True, "  memory   not measured: the game ran under sudo, and the system "
                                 "counts sudo's own use\n"),
                    (False, True, "  memory   4.0 MiB at most (what the process held in RAM)\n"),
                    (False, False, "  memory   not measured: this system does not say what a program "
                                   "used (Windows)\n")):
                started = []
                with self.subTest(sudo=sudo, counted=counted), quiet() as printed, \
                        unittest.mock.patch.object(rmp, "start_game", side_effect=start):
                    self.assertEqual(rmp.run_perf(ctx, game / "demo.bin", sudo, True), 0)
                    out = printed.getvalue()
                    self.assertIn(says, out)
                    self.assertTrue(out.startswith(
                        "  perf     demo.bin, the release: play it, and close it for the numbers\n\n"
                        "  perf     demo, the release: 10 frames in 0.1 s\n  renderer Caf\ufffd\n"), out)
                    # The release, whatever a debug run would have asked of it.
                    self.assertEqual(started, [(game / "demo.bin", sudo, False,
                                                game / rmp.PERF_RUN_DIR / "log.txt")])

    def test_verbose_says_how_much_stack(self):
        for stack, says in (("0 8388608", None), ("1024 0", "  stack    1.0 KB at most\n"),
                            (f"{rmp.STACK_PAINTED - 8} 1048576",
                             "  stack    512.0 KB at most, of the 1.0 MB this system gives\n"),
                            (f"{rmp.STACK_PAINTED} 1048576",
                             "  stack    512.0 KB or more, of the 1.0 MB this system gives\n")):
            with self.subTest(stack=stack):
                out = self.details(stack=stack)
                if says is None:
                    self.assertNotIn("stack ", out)
                else:
                    self.assertIn(says, out)
        header = (REPO / "src" / "rmp" / "app" / "stack.h").read_text()
        self.assertIn("STACK_LIMIT = std::size_t{ 256 } * 1024;", header)
        self.assertIn("STACK_PAINTED = 2 * STACK_LIMIT;", header)
        self.assertEqual(rmp.STACK_PAINTED, 2 * 256 * 1024)

    def test_verbose_says_why_the_heap_was_not_counted(self):
        self.assertIn("  heap     not counted: the game did not find the counter", self.details())
        record = rmp.read_frame_record(self.record([16.0]))
        self.assertIn("  heap     not counted: no compiler",
                      "\n".join(rmp.perf_details(record, "", None, "", "no compiler")))

    def test_only_verbose_puts_a_counter_in_front(self):
        for args, counted in ((["run", "perf"], False), (["run", "perf", "--verbose"], True)):
            with self.subTest(args=args), unittest.mock.patch.object(
                    rmp, "heap_counter", return_value=({"LD_PRELOAD": "/x.so"}, "")) as asked:
                status, out = self.run_it(args)
                self.assertEqual(status, 0, out)
                self.assertEqual(asked.called, counted)
                self.assertEqual(self.started[0][1].get("LD_PRELOAD"), "/x.so" if counted else None)

    def test_verbose_goes_with_perf_alone(self):
        for args in (["run", "--verbose"], ["run", "release", "--verbose"]):
            with self.subTest(args=args):
                status, out = self.run_it(args)
                self.assertEqual(status, rmp.USAGE, out)
                self.assertIn("goes with perf", out)
                self.assertEqual(self.started, [])

    def test_perf_and_rr_are_one_or_the_other(self):
        status, out = self.run_it(["run", "perf", "rr"])
        self.assertEqual(status, rmp.USAGE, out)
        self.assertIn("perf or rr", out)
        self.assertEqual(self.started, [])

    def test_a_game_that_wrote_no_frames_says_so_with_its_status(self):
        status, out = self.run_it(["run", "perf"], wrote=False, code=3)
        self.assertEqual(status, 3, out)
        self.assertIn("wrote no frames", out)
        status, out = self.run_it(["run", "perf"], wrote=False, code=0)
        self.assertEqual(status, rmp.FAILED, out)


# A program of the game's side: what it asks of the heap, and what the counter says.
HEAP_PROGRAM = """
#include <dlfcn.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>
using Count = void (*)(int, std::uint64_t *);
Count count;
std::uint64_t n[3];
void show(const char *what) {
    const std::uint64_t before = n[0];
    count(1, n);
    std::printf("%s %d %d %d\\n", what, (int)(n[0] - before), (int)n[1], (int)n[2]);
}
struct alignas(64) Wide { char bytes[128]; };
int main() {
    count = reinterpret_cast<Count>(dlsym(RTLD_DEFAULT, "rmp_heap_count"));
    if (count == nullptr) { std::puts("no counter"); return 2; }
    setvbuf(stdout, nullptr, _IONBF, 0);
    count(1, n);
    show("start");
    void *volatile a = std::malloc(100);
    show("malloc");
    a = std::realloc(a, 300);
    show("realloc");
    std::free(a);
    show("free");
    a = std::calloc(10, 7);
    std::free(a);
    show("calloc");
    { std::vector<int> v(1000); show("vector"); }
    { std::string s; s.append(100, 'x'); show("string"); }
    { auto wide = std::make_unique<Wide>(); show("wide"); }
    a = ::operator new(40, std::align_val_t{ 1 });
    ::operator delete(a, std::align_val_t{ 1 });
    show("narrow");
    std::free(nullptr);
    std::FILE *file = std::fopen("/dev/null", "r");
    std::fclose(file);
    show("libc");
    count(0, n);
    a = std::malloc(5000);
    show("off");
    std::free(a);
    show("its-free");
    {
        std::vector<std::thread> threads;
        threads.reserve(4);
        for (int t = 0; t < 4; ++t)
            threads.emplace_back([] {
                std::vector<void *> all;
                all.reserve(40000);
                for (int i = 0; i < 40000; ++i) all.push_back(std::malloc(16));
                for (void *one : all) std::free(one);
            });
        for (auto &t : threads) t.join();
    }
    show("threads");
}
"""


@unittest.skipIf(rmp.on_windows(), "nothing can be put in front of a program's malloc() on Windows")
class HeapCounterTest(unittest.TestCase):
    """tools/heap_count.c, built as `rmp run perf --verbose` builds it and in
    front of a real program: every number it says is that program's own."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.folder = Path(cls.tmp.name)
        cls.compiler = next((c for c in ("c++", "g++", "clang++") if shutil.which(c)), None)
        if cls.compiler is None:
            raise unittest.SkipTest("no C++ compiler")
        (cls.folder / "program.cpp").write_text(HEAP_PROGRAM)
        # -O0: what nobody reads, Clang does not ask the heap for at all.
        subprocess.run([cls.compiler, "-std=c++20", "-O0", "-o", str(cls.folder / "program"),
                        str(cls.folder / "program.cpp"), "-pthread",
                        *(["-ldl"] if sys.platform.startswith("linux") else [])], check=True)
        env = {k: v for k, v in os.environ.items() if k not in ("LD_PRELOAD", "CC")}
        with unittest.mock.patch.dict(os.environ, env, clear=True):
            cls.env, cls.why = rmp.heap_counter(rmp.Ctx(REPO), cls.folder)

    def test_every_number_is_the_programs(self):
        self.assertEqual(self.why, "")
        ran = subprocess.run([str(self.folder / "program")], env={**os.environ, **self.env},
                             stdout=subprocess.PIPE, text=True, check=False)
        self.assertEqual(ran.returncode, 0, ran.stdout)
        said = {w: (int(a), int(b), int(c)) for w, a, b, c in
                (line.split() for line in ran.stdout.splitlines())}
        base = said["start"][1]
        for what, asked, more in (
                ("malloc", 1, 100), ("realloc", 1, 300), ("free", 0, 0), ("calloc", 1, 0),
                ("vector", 1, 4000), ("wide", 1, 128), ("narrow", 1, 0), ("libc", 0, 0), ("off", 0, 0),
                ("its-free", 0, 0)):
            with self.subTest(what=what):
                self.assertEqual(said[what][:2], (asked, base + more))
        self.assertEqual(said["string"][0], 1)
        self.assertGreaterEqual(said["string"][1], base + 100)
        self.assertEqual(said["vector"][2], base + 4000)
        self.assertGreaterEqual(said["threads"][0], 4 * 40001)
        self.assertEqual(said["threads"][1], base)
        self.assertGreaterEqual(said["threads"][2], base + 40000 * (16 + 8))

    def test_a_program_that_knows_nothing_of_it_runs_the_same(self):
        ran = subprocess.run([sys.executable, "-I", "-c", "print(sum(len(str(i)) for i in range(10**4)))"],
                             env={**os.environ, **self.env}, stdout=subprocess.PIPE, text=True,
                             check=False)
        self.assertEqual((ran.returncode, ran.stdout), (0, "38890\n"))

    def test_a_mac_runs_this(self):
        text = (REPO / "tools" / "ci" / "apple.sh").read_text()
        self.assertIn("  python3 -m unittest -v tests.rmp_test.HeapCounterTest\n", text)
        self.assertIn("\n  heap_counter\n", text)

    def test_it_says_why_there_is_none(self):
        ctx = rmp.Ctx(REPO)
        with unittest.mock.patch.object(rmp, "on_windows", return_value=True):
            self.assertIn("Windows", rmp.heap_counter(ctx, self.folder)[1])
        with unittest.mock.patch.dict(os.environ, {rmp.IN_FRONT.get(sys.platform, "LD_PRELOAD"): "/a.so"}):
            self.assertIn("another library is in front", rmp.heap_counter(ctx, self.folder)[1])
        with unittest.mock.patch.dict(os.environ, clear=True), \
                unittest.mock.patch.object(rmp.shutil, "which", return_value=None):
            self.assertIn("no C compiler", rmp.heap_counter(ctx, self.folder)[1])
        with unittest.mock.patch.dict(os.environ, {"CC": f"{sys.executable} -c 1/0"}):
            os.environ.pop("LD_PRELOAD", None)
            env, why = rmp.heap_counter(ctx, self.folder)
            self.assertEqual(env, {})
            self.assertIn("did not build tools/heap_count.c", why)


class ValgrindRunTest(unittest.TestCase):
    """[dev] sanitize = ["valgrind"]: every Debug program
    rmp starts -- the game, the smoke run, the unit tests -- goes under
    memcheck, and a leak or a bad read or write is its exit status, 99."""

    BOOTED = SmokeStepTest.BOOTED
    LEAK = ("==9== 448 bytes in 2 blocks are definitely lost in loss record 3 of 4\n"
            "==9==    at 0x4846828: malloc (vgpreload_memcheck-amd64-linux.so)\n"
            "==9==    by 0x10A: make_one (src/rmp/x.cpp:12)\n")

    def smoke(self, sanitize, which="/usr/bin/valgrind", system="Linux", env=None,
              out=None, code=0):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            (game / "src" / "rmp").mkdir(parents=True)
            with open(game / rmp.TOML, "a") as f:
                f.write(f"[dev]\nsanitize = {json.dumps(sanitize)}\n")
            answers = {"tools/configure.py --print-name": (0, "demo\n"),
                       str(Path("build") / "debug" / "demo"):
                           lambda e: SmokeStepTest.NO_SCREEN and (1, SmokeStepTest.NO_SCREEN)
                           if e.get("DISPLAY") == "" else (code, out or self.BOOTED)}
            real_which = shutil.which
            with windows(False), recording(answers) as rec, quiet() as printed, \
                    unittest.mock.patch.object(rmp, "system_name", lambda: system), \
                    unittest.mock.patch.object(rmp.shutil, "which",
                                               lambda n, *a, **k: which if n == "valgrind"
                                               else real_which(n, *a, **k)), \
                    unittest.mock.patch.dict(os.environ, env or {}):
                rmp.said_without_valgrind.clear()
                status = rmp.main(["test", "smoke"], cwd=game)
            self.games = [argv for argv, _ in rec.calls if argv[-1].endswith("demo")]
            return status, printed.getvalue()

    def test_the_game_starts_under_memcheck_when_the_toml_says_so(self):
        status, out = self.smoke(["valgrind"])
        self.assertEqual(status, rmp.OK, out)
        self.assertEqual(len(self.games), 2)  # the boot, and the boot with no screen
        for argv in self.games:
            self.assertEqual(argv[:len(rmp.VALGRIND)], list(rmp.VALGRIND))
            self.assertIn("--error-exitcode=99", argv)
            self.assertIn("--errors-for-leak-kinds=definite,indirect", argv)
        status, out = self.smoke(["address", "undefined"])
        self.assertEqual(status, rmp.OK, out)
        self.assertTrue(all(argv[0].endswith("demo") for argv in self.games), self.games)

    def test_a_leak_memcheck_reports_fails_the_smoke(self):
        status, out = self.smoke(["valgrind", "undefined"], out=self.BOOTED + self.LEAK, code=99)
        self.assertEqual(status, 1, out)
        self.assertIn("a sanitizer reported the run above (exit 99)", out)
        self.assertIn("are definitely lost in loss record 3 of 4", out)
        self.assertIn("make_one (src/rmp/x.cpp:12)", out)

    def test_without_valgrind_it_is_said_once_and_the_game_starts_as_it_is(self):
        status, out = self.smoke(["valgrind"], which=None)
        self.assertEqual(status, rmp.OK, out)
        self.assertEqual(out.count("[dev] sanitize lists valgrind, which is not installed"), 1)
        self.assertTrue(all(argv[0].endswith("demo") for argv in self.games), self.games)

    def test_without_valgrind_a_ci_run_is_refused(self):
        status, out = self.smoke(["valgrind"], which=None,
                                 env={"RMP_REQUIRE_SANITIZERS": "1"})
        self.assertEqual(status, 1, out)
        self.assertIn("RMP_REQUIRE_SANITIZERS=1 refuses a run without it", out)

    def test_not_where_valgrind_does_not_run(self):
        for system in ("Darwin", "Windows"):
            with self.subTest(system=system):
                status, out = self.smoke(["valgrind"], system=system)
                self.assertEqual(status, rmp.OK, out)
                self.assertTrue(all(argv[0].endswith("demo") for argv in self.games))

    def test_the_examples_boot_under_the_same_options(self):
        """tools/examples_build.sh says the options again, in bash: they are
        held to tools/rmp.py's, so an example and the game meet one memcheck."""
        text = (REPO / "tools" / "examples_build.sh").read_text()
        found = re.search(r"UNDER=\((valgrind[^)]*)\)", text)
        self.assertIsNotNone(found, "examples_build.sh no longer starts the examples under valgrind")
        self.assertEqual(tuple(shlex.split(found.group(1))), rmp.VALGRIND)
        self.assertIn('${UNDER[@]+"${UNDER[@]}"} "$exe"', text)
        self.assertIn("--print-sanitize", text)

    def test_the_unit_tests_run_under_it_too(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            with open(game / rmp.TOML, "a") as f:
                f.write('[dev]\nsanitize = ["valgrind"]\n')
            ctx = rmp.Ctx(game)
            with windows(False), recording() as rec, quiet(), \
                    unittest.mock.patch.object(rmp, "system_name", lambda: "Linux"), \
                    unittest.mock.patch.object(rmp.shutil, "which",
                                               lambda n, *a, **k: "/usr/bin/" + n):
                rmp.run_step(ctx, ("run", [rmp.DEBUG_DIR + "/game_test", "-ts=x"]))
                rmp.run_step(ctx, ("run", ["{python}", "tools/x.py"]))
            built, script = rec.calls[0][0], rec.calls[1][0]
            self.assertEqual(built[:len(rmp.VALGRIND)], list(rmp.VALGRIND))
            self.assertTrue(built[len(rmp.VALGRIND)].endswith("game_test"))
            self.assertEqual(built[-1], "-ts=x")
            self.assertNotIn("valgrind", script)


class DoctorReportTest(unittest.TestCase):
    """`rmp doctor report`: one run of the game's debug
    build, written to one file with what explains how it went -- for a machine
    nobody here can reach, a classroom's WSL where the leaks and the flicker
    were seen together."""

    LOG = ("INFO: Platform backend: DESKTOP (GLFW)\n"
           "INFO: GL: Renderer: D3D12 (Intel(R) UHD Graphics)\n"
           "INFO: GL: Version: 4.6 (Core Profile) Mesa 25.2.8\n"
           "INFO: RAY_TEST_BOOT_OK assets_failed=0 assets_requested=1\n"
           "INFO: RAY_TEST_DONE_FRAMES rendered=600\n")
    LEAK = ("==1==ERROR: LeakSanitizer: detected memory leaks\n\n"
            "Direct leak of 448 byte(s) in 2 object(s) allocated from:\n"
            "    #0 0x5 in calloc\n    #1 0x7 (/lib/x86_64-linux-gnu/libGLX_mesa.so.0+0x4152e)\n"
            + "".join(f"    #{i} 0x9 in frame_{i}\n" for i in range(2, 60)))

    def report(self, code=0, out=LOG, project=True, toml="", twice=False, took=10.0):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g") if project else Path(tmp)
            if toml:
                with open(game / rmp.TOML, "a", encoding="utf-8") as f:
                    f.write(toml)
            answers = {"tools/configure.py --print-name": (0, "demo\n"),
                       str(Path("build") / "debug" / "demo"): (code, out),
                       str(Path("build") / "debug-drm" / "demo"): (code, out)}
            ticks = iter((100.0, 100.0 + took) * 2)
            env = {"GALLIUM_DRIVER": "d3d12", "WSL_DISTRO_NAME": "Ubuntu",
                   "GH_TOKEN": "ghp_not_to_be_written", "DISPLAY": ":0"}
            with windows(False), recording(answers) as rec, quiet() as printed, \
                    unittest.mock.patch.dict(os.environ, env), \
                    unittest.mock.patch.object(rmp, "monotonic", lambda: next(ticks)):
                for _ in range(1 + twice):
                    status = rmp.main(["doctor", "report"], cwd=game)
            written = self.where = game / "build" / "report" / "report.txt"
            text = written.read_text() if written.is_file() else ""
            self.calls = rec.calls
            return status, printed.getvalue(), text

    def test_one_run_written_with_what_explains_it(self):
        status, out, text = self.report()
        self.assertEqual(status, rmp.OK, out)
        self.assertIn("wrote", out)
        for section in ("== the machine ==", "== the environment ==", "== the GL stack ==",
                        "== the game ==", "== what a sanitizer said ==", "== the whole log =="):
            self.assertIn(section, text)
        self.assertIn("60.0 frames a second (600 in 10.00 s", text)
        self.assertIn("GALLIUM_DRIVER=d3d12", text)
        self.assertIn("WSL_DISTRO_NAME=Ubuntu", text)
        self.assertIn("vblank_mode (not set)", text)
        self.assertIn("GL: Renderer: D3D12", text)
        self.assertIn("nothing: no sanitizer reported this run", text)
        game_runs = [env for argv, env in self.calls if argv[0].endswith("demo")]
        self.assertEqual(len(game_runs), 1)
        self.assertEqual(game_runs[0]["RAY_TEST_MAX_FRAMES"], str(rmp.REPORT_FRAMES))
        self.assertIn("fast_unwind_on_malloc=0", game_runs[0]["ASAN_OPTIONS"])

    def test_the_whole_report(self):
        """Every line of it, on a machine made up here: what is asked of it, and in what
        order the answers are written."""
        asked = []

        def output(argv):
            asked.append(argv)
            return "(glxinfo is not installed)" if argv[0] == "glxinfo" else "libx11-6:amd64 2:1.8\n"

        with unittest.mock.patch.object(rmp, "command_output", output), \
                unittest.mock.patch.object(rmp, "os_release", lambda: "Ubuntu 26.04"), \
                unittest.mock.patch.object(rmp, "first_line_of", lambda path: f"what {path} says"), \
                unittest.mock.patch.object(rmp, "REPORT_ENV", ("DISPLAY", "vblank_mode")), \
                unittest.mock.patch.object(rmp.platform, "platform", lambda: "Linux-6.6-WSL2"), \
                unittest.mock.patch.object(rmp.platform, "python_version", lambda: "3.14.2"), \
                unittest.mock.patch.object(rmp.time, "strftime", lambda how: f"<{how}>"), \
                unittest.mock.patch.object(rmp.shutil, "which", lambda name: name), console(drm="0"):
            for toml, vsync, fps, sanitize in (
                    ("", True, 0, []),
                    ('[window]\nvsync = false\nfps = 30\n[dev]\nsanitize = ["address"]\n', False, 30,
                     ["address"])):
                asked.clear()
                status, out, text = self.report(code=1, out=self.LOG + self.LEAK, toml=toml)
                self.assertEqual(status, rmp.OK, out)
                self.assertEqual(text, (
                    "Made by `rmp doctor report` on <%Y-%m-%d %H:%M:%S %Z>.\n"
                    "Paste it, or attach the file, where you were asked for it.\n\n"
                    "== the machine ==\nsystem    Linux-6.6-WSL2\nkernel    what /proc/version says\n"
                    "os        Ubuntu 26.04\npython    3.14.2\nsession   desktop\n\n"
                    "== the environment ==\nDISPLAY=:0\nvblank_mode (not set)\n\n"
                    "== the GL stack ==\n(glxinfo is not installed: mesa-utils has it)\n\n"
                    "== its packages ==\nlibx11-6:amd64 2:1.8\n\n"
                    f"== the game ==\nname      demo\nvsync     {vsync}  fps {fps}\nsanitize  {sanitize}\n"
                    "exit      1\nspeed     60.0 frames a second (600 in 10.00 s, the start included)\n\n"
                    f"== what a sanitizer said ==\n{self.LEAK}\n== the whole log ==\n{self.LOG}{self.LEAK}\n"))
                self.assertEqual(asked, [["glxinfo", "-B"], ["dpkg-query", "-W",
                                                             "-f=${Package}:${Architecture} ${Version}\n",
                                                             *rmp.REPORT_PACKAGES]])
                self.assertIn("  run      demo, 600 frames, its log and its sanitizers' whole stacks\n", out)
                self.assertIn("  ok       60.0 frames a second (600 in 10.00 s, the start included); exit 1; "
                              f"a sanitizer reported\n  wrote    {self.where}\n", out)
        # On a console, and with no dpkg: nothing is asked of a program that is not there.
        with console(drm="1"), unittest.mock.patch.object(rmp.shutil, "which", lambda name: None):
            _, out, text = self.report(twice=True)
        self.assertIn("\nsession   DRM/KMS\n", text)
        self.assertNotIn("its packages", text)
        self.assertIn("(600 in 10.00 s, the start included); exit 0\n", out)
        self.assertIn("1200.0 frames a second (600 in 0.50 s,", self.report(took=0.5)[2])

    def test_nothing_outside_the_list_is_written(self):
        _, _, text = self.report()
        self.assertNotIn("GH_TOKEN", text)
        self.assertNotIn("ghp_not_to_be_written", text)

    def test_a_leak_is_written_whole_not_cut_to_forty_lines(self):
        status, out, text = self.report(code=1, out=self.LOG + self.LEAK)
        self.assertEqual(status, rmp.OK, out)
        self.assertIn("a sanitizer reported", out)
        self.assertIn("libGLX_mesa.so.0", text)
        self.assertIn("#59 0x9 in frame_59", text)
        self.assertIn("exit      1", text)

    def test_a_game_that_drew_nothing_says_so(self):
        _, _, text = self.report(code=1, out="WARNING: GLFW: Failed to initialize GLFW\n")
        self.assertIn("no frame was drawn", text)

    def test_outside_a_project_it_is_refused_and_other_words_are_not_known(self):
        status, out, _ = self.report(project=False)
        self.assertEqual(status, 1, out)
        self.assertIn("rmp doctor report runs this project's game", out)
        code, out, err = call(["doctor", "reprot"])
        self.assertNotEqual(code, rmp.OK, out)
        self.assertIn("unexpected: reprot", out + err)


class RetireOldBuildTest(unittest.TestCase):
    """build/ was the debug and the release build at once before each had a
    folder. What a checkout from then left at the top of build/ -- a
    CMakeCache.txt, the game, the test binaries -- is read by nothing now, and
    CMakeLists.txt refuses to configure there. The first rmp command that
    configures removes it, says so once, and keeps every folder that is a build
    of its own. It replaced reconfigure(), which deleted all of build/ whenever
    debug and release took turns in it."""

    OLD = ("CMakeCache.txt", "CMakeFiles/cmake.check_cache", "build.ninja", ".ninja_log",
           "demo", "unit_test", "compile_commands.json", "thirdparty/raylib/libraylib.a",
           "sanitize.build.log", "mystuff/notes.txt")
    KEPT = ("debug/CMakeCache.txt", "release/demo", "web/demo.html", "lint/CMakeCache.txt",
            "examples-check/screenshots/a.png", "test-locales/de_DE/LC_NUMERIC", "memory/demo")

    def old_tree(self, root):
        for rel in self.OLD + self.KEPT:
            path = root / "build" / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("x")
        os.chmod(root / "build" / "unit_test", 0o400)

    def run_cmd(self, argv, cwd, answers=None):
        """What ran, and whether the old cache was still there when each
        command started -- so `removed before the first configure` is seen."""
        rec_answers = {"--print-name": (0, "demo\n"), **(answers or {})}
        seen = []
        with windows(False), recording(rec_answers) as rec, quiet() as out:
            original = rec.__call__

            def spy(ctx, argv, **kw):
                seen.append((ctx.root / "build" / "CMakeCache.txt").exists())
                return original(ctx, argv, **kw)
            rmp.Ctx.run = lambda self, *a, **k: spy(self, *a, **k)
            code = rmp.main(argv, cwd=cwd)
        return code, [c for c, _ in rec.calls], seen, out.getvalue()

    def test_the_old_tree_goes_once_and_says_so(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = fake_project(Path(tmp) / "g")
            self.old_tree(root)
            code, calls, seen, out = self.run_cmd(["build"], root)
            self.assertEqual(code, 0)
            self.assertEqual(calls[0], ["cmake", "--preset", "debug"])
            self.assertEqual(set(seen), {False}, "a command ran with the old cache still there")
            self.assertIn("build/ is a build from before debug and release", out)
            for rel in self.OLD:
                self.assertFalse((root / "build" / rel).exists(), rel)
            for rel in self.KEPT:
                self.assertTrue((root / "build" / rel).exists(), rel)
            _, _, _, again = self.run_cmd(["build"], root)
            self.assertNotIn("build/ is a build from", again)

    def test_every_command_that_configures_retires_it_first(self):
        emsdk = os.environ.get("EMSDK")
        for argv, cwd_framework in ((["build"], False), (["build", "release"], False),
                                    (["run"], False), (["pack"], False),
                                    (["test", "unit"], False), (["test", "smoke"], False),
                                    (["web"], False), (["example", "games/01_pong"], True)):
            with self.subTest(argv=argv), tempfile.TemporaryDirectory() as tmp:
                if cwd_framework:
                    # rmp example lists the framework's own examples: a copy of
                    # the tree is too much, so the old build is put in the
                    # checkout's build/ and the recorder runs nothing.
                    root = Path(tmp) / "fw"
                    shutil.copytree(REPO / "examples", root / "examples")
                    fake_project(root, framework=True)
                else:
                    root = fake_project(Path(tmp) / "g")
                    (root / "tests" / "game").mkdir(parents=True)
                    (root / "tests" / "game" / "a_test.cpp").write_text("")
                self.old_tree(root)
                os.environ["EMSDK"] = tmp
                try:
                    _, calls, seen, out = self.run_cmd(
                        argv, root, {str(Path("build") / "debug" / "demo"): (0, SmokeStepTest.BOOTED)})
                finally:
                    if emsdk is None:
                        os.environ.pop("EMSDK", None)
                    else:
                        os.environ["EMSDK"] = emsdk
                self.assertTrue(calls, "nothing ran")
                self.assertEqual(set(seen), {False})
                self.assertIn("build/ is a build from before debug and release", out)
                self.assertFalse((root / "build" / "CMakeCache.txt").exists())
                self.assertTrue((root / "build" / "debug" / "CMakeCache.txt").exists())

    def test_without_one_nothing_is_said_or_touched(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = fake_project(Path(tmp) / "g")
            _, _, _, out = self.run_cmd(["build"], root)
            self.assertNotIn("build/ is a build from", out)
            self.assertFalse((root / "build").exists())
            for rel in self.KEPT + ("stray.log",):
                (root / "build" / rel).parent.mkdir(parents=True, exist_ok=True)
                (root / "build" / rel).write_text("x")
            _, _, _, out = self.run_cmd(["build", "release"], root)
            self.assertNotIn("build/ is a build from", out)
            for rel in self.KEPT + ("stray.log",):
                self.assertTrue((root / "build" / rel).exists(), rel)

    def test_a_cache_in_a_folder_of_its_own_is_not_the_old_tree(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = fake_project(Path(tmp) / "g")
            (root / "build" / "release").mkdir(parents=True)
            (root / "build" / "release" / "CMakeCache.txt").write_text("x")
            (root / "build" / "game_notes.txt").write_text("x")
            _, _, _, out = self.run_cmd(["run"], root)
            self.assertNotIn("build/ is a build from", out)
            self.assertTrue((root / "build" / "game_notes.txt").exists())

    def test_a_symlink_in_the_old_tree_is_removed_and_not_followed(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = fake_project(Path(tmp) / "g")
            self.old_tree(root)
            outside = Path(tmp) / "outside"
            outside.mkdir()
            (outside / "keep.txt").write_text("x")
            (root / "build" / "linked").symlink_to(outside, target_is_directory=True)
            self.run_cmd(["build"], root)
            self.assertFalse((root / "build" / "linked").exists())
            self.assertTrue((outside / "keep.txt").exists())


class PresetsTest(unittest.TestCase):
    """CMakePresets.json says where each build goes, and rmp runs what it
    built from the same folders. debug and release shared build/ until the
    release configure inherited the debug one's [dev] compiler."""

    def presets(self):
        return json.loads((REPO / "CMakePresets.json").read_text())

    def test_debug_and_release_are_rmps_folders(self):
        """Seen red with both at ${sourceDir}/build."""
        dirs = {p["name"]: p.get("binaryDir") for p in self.presets()["configurePresets"]}
        self.assertEqual(dirs["debug"], "${sourceDir}/" + rmp.DEBUG_DIR)
        self.assertEqual(dirs["release"], "${sourceDir}/" + rmp.RELEASE_DIR)
        self.assertEqual(rmp.DEBUG_DIR, f"{rmp.BUILD_ROOT}/debug")
        self.assertEqual(rmp.RELEASE_DIR, f"{rmp.BUILD_ROOT}/release")

    def test_every_preset_has_a_folder_of_its_own_inside_build(self):
        seen = {}
        for preset in self.presets()["configurePresets"]:
            if preset.get("hidden"):
                self.assertNotIn("binaryDir", preset, "a hidden preset hands its folder down")
                continue
            folder = preset.get("binaryDir", "")
            with self.subTest(preset=preset["name"]):
                self.assertRegex(folder, r"^\$\{sourceDir\}/build/[\w-]+$")
                self.assertIn(folder.rsplit("/", 1)[1], rmp.BUILD_DIRS)
                self.assertNotIn(folder, seen, f"{preset['name']} shares {folder} with "
                                 f"{seen.get(folder)}")
                seen[folder] = preset["name"]

    def test_the_drm_presets_are_debug_and_release_for_drm_in_folders_of_their_own(self):
        """A console and a desktop on one machine never share a cache: seen red
        with debug-drm's binaryDir left to the debug preset it inherits."""
        presets = {p["name"]: p for p in self.presets()["configurePresets"]}
        for name, base, folder in (("debug-drm", "debug", rmp.DEBUG_DRM_DIR),
                                   ("release-drm", "release", rmp.RELEASE_DRM_DIR)):
            with self.subTest(preset=name):
                preset = presets[name]
                self.assertEqual(preset["inherits"], base)
                self.assertEqual(preset["binaryDir"], "${sourceDir}/" + folder)
                self.assertEqual(preset["cacheVariables"], {"RMP_TARGET_DRM": "ON"})
                self.assertNotIn("RMP_TARGET_DRM", presets[base].get("cacheVariables", {}))
        self.assertEqual((rmp.DEBUG_DRM_DIR, rmp.RELEASE_DRM_DIR, rmp.EXAMPLES_DRM_DIR),
                         ("build/debug-drm", "build/release-drm", "build/examples-drm"))
        for folder in ("debug-drm", "release-drm", "examples-drm"):
            self.assertIn(folder, rmp.BUILD_DIRS)
        # Nothing else asks for DRM/KMS: the other presets are the desktop's.
        others = [n for n, p in presets.items()
                  if "RMP_TARGET_DRM" in p.get("cacheVariables", {}) and not n.endswith("-drm")]
        self.assertEqual(others, [])

    def test_the_build_presets_name_their_configure_preset(self):
        configure = {p["name"] for p in self.presets()["configurePresets"]}
        build = {p["name"]: p["configurePreset"] for p in self.presets()["buildPresets"]}
        for name in ("debug", "release", "debug-drm", "release-drm", "web"):
            self.assertEqual(build.get(name), name, "rmp builds with --build --preset " + name)
        self.assertLessEqual(set(build.values()), configure)

    def test_rmp_clean_removes_the_root_and_git_ignores_it(self):
        self.assertIn(rmp.BUILD_ROOT, rmp.CLEAN_PATHS)
        self.assertRegex((REPO / ".gitignore").read_text(), r"(?m)^/?build/$")


class BuildFoldersInCMakeTest(unittest.TestCase):
    """The layout, configured for real in a copy of the tree: build/ itself is
    refused before anything else runs, a CMakeCache.txt left at its top is
    never reused, and a release configured after a debug one gets the platform
    default compiler while the debug tree keeps [dev] compiler. Each half was
    seen red: build/ configured without a word before the guard, and the
    release preset configured over the debug cache when both were build/."""

    @classmethod
    def setUpClass(cls):
        cls.skip = None
        if shutil.which("cmake") is None or shutil.which("ninja") is None:
            if IN_BUILD_IMAGE:
                raise AssertionError("the build image has cmake and ninja; this cannot skip there")
            cls.skip = "cmake or ninja is not installed"
            return
        cls._tmp = tempfile.TemporaryDirectory()
        cls.src = Path(cls._tmp.name) / "src"
        # Not .claude/: on a laptop it holds the agents' worktrees, whole checkouts.
        shutil.copytree(REPO, cls.src, symlinks=True, ignore=shutil.ignore_patterns(
            ".git", ".claude", "build", ".zig-*", "generated", "project.yml", "__pycache__"))
        # What a checkout from before the split leaves: a configured build/.
        # Made by configuring it while the guard is not there yet.
        lists = cls.src / "CMakeLists.txt"
        guarded = lists.read_text()
        top, end = guarded.find("file(REAL_PATH"), guarded.find("unset(_rmp_binary_dir)\n")
        unguarded = guarded[:top] + guarded[end + 23:] if 0 <= top < end else guarded
        lists.write_text(unguarded)
        cls.old = cls.cmake("-S", ".", "-B", "build", "-G", "Ninja")
        lists.write_text(guarded)
        cls.again = cls.cmake("-S", ".", "-B", "build")
        cls.fresh = cls.cmake("-S", ".", "-B", "fresh")  # control: not build/, configures
        # The refused configure writes the cache too; from here nothing may.
        cls.old_cache = (cls.src / "build" / "CMakeCache.txt").read_bytes()
        cls.debug = cls.cmake("--preset", "debug")
        cls.release = cls.cmake("--preset", "release")
        cls.debug_cache = cls.cache("debug")
        cls.release_cache = cls.cache("release")
        # And by hand: a release configured into the debug folder.
        cls.by_hand = cls.cmake("-S", ".", "-B", "build/debug", "-DCMAKE_BUILD_TYPE=Release",
                                "-DPRODUCTION_BUILD=ON")
        # A Linux console's two, with X11 made impossible to find: a configure
        # that asks for it fails. The desktop's debug build in a folder of its
        # own is the control -- it asks for X11, and must fail the same way.
        cls.drm_skip = None
        if platform_system() != "Linux":
            cls.drm_skip = "DRM/KMS is Linux's"
        elif subprocess.run(["pkg-config", "--exists", "libdrm", "gbm", "egl", "glesv2"],
                            capture_output=True).returncode != 0 if shutil.which("pkg-config") \
                else True:
            if IN_BUILD_IMAGE:
                raise AssertionError("the build image has libdrm, gbm, EGL and GLES")
            cls.drm_skip = "libdrm, gbm, EGL or GLES is not installed here"
        if cls.drm_skip is None:
            no_x11 = "-DCMAKE_DISABLE_FIND_PACKAGE_X11=ON"
            cls.debug_drm = cls.cmake("--preset", "debug-drm", no_x11)
            cls.release_drm = cls.cmake("--preset", "release-drm", no_x11)
            cls.x11_control = cls.cmake("-S", ".", "-B", "build/x11-control", "-G", "Ninja",
                                        "-DCMAKE_BUILD_TYPE=Debug", "-DPRODUCTION_BUILD=OFF",
                                        no_x11)

    @classmethod
    def cmake(cls, *argv):
        # Not the CI step's sanitizer requirement: this is about folders, and
        # the image's clang has no sanitizer runtime.
        env = {k: v for k, v in os.environ.items() if k != "RMP_REQUIRE_SANITIZERS"}
        got = subprocess.run(["cmake", *argv], cwd=cls.src, capture_output=True, text=True,
                             stdin=subprocess.DEVNULL, env=env)
        return got.returncode, got.stdout + got.stderr

    @classmethod
    def cache(cls, folder):
        path = cls.src / "build" / folder / "CMakeCache.txt"
        if not path.is_file():
            return {}
        out = {}
        for line in path.read_text().splitlines():
            m = re.match(r"^([\w-]+):[A-Z]+=(.*)$", line)
            if m:
                out[m.group(1)] = m.group(2)
        return out

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "_tmp", None) is not None:
            cls._tmp.cleanup()

    def setUp(self):
        if self.skip:
            self.skipTest(self.skip)

    def test_the_copy_was_a_build_before_the_guard(self):
        self.assertEqual(self.old[0], 0, self.old[1][-2000:])
        self.assertEqual(self.fresh[0], 0, self.fresh[1][-2000:])

    def test_build_itself_is_refused_before_anything_runs(self):
        code, out = self.again
        self.assertNotEqual(code, 0)
        self.assertIn("build/ holds one folder per build and is not a build itself", out)
        self.assertIn("cmake --preset release    ->  build/release", out)
        self.assertNotIn("-- configure:", out, "configure.py ran before the refusal")
        self.assertNotIn("compiler identification", out, "project() ran before the refusal")

    def test_the_old_cache_is_not_reused(self):
        self.assertEqual(self.debug[0], 0, self.debug[1][-2000:])
        self.assertEqual((self.src / "build" / "CMakeCache.txt").read_bytes(), self.old_cache)
        self.assertEqual(self.debug_cache.get("CMAKE_CACHEFILE_DIR"),
                         (self.src / "build" / "debug").as_posix())

    def test_release_after_debug_gets_the_platform_default(self):
        """The bug the split exists for: `rmp test`, then `rmp build release`."""
        self.assertEqual(self.release[0], 0, self.release[1][-2000:])
        self.assertEqual(self.release_cache.get("CMAKE_CACHEFILE_DIR"),
                         (self.src / "build" / "release").as_posix())
        self.assertEqual(self.release_cache.get("CMAKE_BUILD_TYPE"), "Release")
        self.assertEqual(self.release_cache.get("PRODUCTION_BUILD"), "ON")
        self.assertNotIn("RMP_DEV_COMPILER", self.release_cache)
        # The debug tree is whole, and still the debug tree.
        self.assertEqual(self.debug_cache.get("CMAKE_BUILD_TYPE"), "Debug")
        if "requested but not found" not in self.debug[1] and "RMP_DEV_COMPILER" in \
                self.debug_cache:
            dev = self.debug_cache["RMP_DEV_COMPILER"]
            self.assertEqual(self.debug_cache["CMAKE_C_COMPILER"], dev)
            self.assertNotEqual(self.release_cache.get("CMAKE_C_COMPILER"), dev,
                                "the release took the [dev] compiler")

    def test_a_console_build_never_asks_for_x11(self):
        """Stage G: on a console X11 is not asked for, by CMake either. Seen red
        with the desktop's configure, which needs it (the control below)."""
        if self.drm_skip:
            self.skipTest(self.drm_skip)
        code, out = self.x11_control
        self.assertNotEqual(code, 0, "the control configured without X11: the probe proves nothing")
        self.assertIn("X11", out)
        for name, (code, out), release in (("debug-drm", self.debug_drm, False),
                                           ("release-drm", self.release_drm, True)):
            with self.subTest(preset=name):
                self.assertEqual(code, 0, out[-3000:])
                self.assertIn("=== PLATFORM: DRM/KMS, no X11 and no Wayland ===", out)
                cache = self.cache(name)
                self.assertEqual(cache.get("CMAKE_CACHEFILE_DIR"),
                                 (self.src / "build" / name).as_posix())
                self.assertEqual(cache.get("PLATFORM"), "DRM")
                self.assertEqual(cache.get("RMP_TARGET_DRM"), "ON")
                self.assertEqual(cache.get("PRODUCTION_BUILD"), "ON" if release else "OFF")
                self.assertFalse([k for k in cache if k.startswith("X11_")], "X11 was looked for")
        # And the desktop's caches never learned of it.
        self.assertNotEqual(self.debug_cache.get("RMP_TARGET_DRM"), "ON")
        self.assertNotEqual(self.release_cache.get("RMP_TARGET_DRM"), "ON")

    def test_a_release_configured_by_hand_into_the_debug_folder_is_refused(self):
        if "RMP_DEV_COMPILER" not in self.debug_cache:
            self.skipTest("[dev] compiler was not found here, so nothing was pinned")
        code, out = self.by_hand
        self.assertNotEqual(code, 0)
        self.assertIn("was configured with [dev] compiler", out)
        self.assertIn("`cmake --preset release`", out)


class CleanTest(unittest.TestCase):
    def test_it_removes_exactly_what_is_generated(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = fake_project(Path(tmp) / "g")
            for rel in rmp.CLEAN_PATHS:
                (root / rel).parent.mkdir(parents=True, exist_ok=True)
                (root / rel).write_text("x")
            (root / "src").mkdir()
            (root / "src" / "main.cpp").write_text("x")
            with quiet():
                self.assertEqual(rmp.main(["clean"], cwd=root), 0)
            for rel in rmp.CLEAN_PATHS:
                self.assertFalse((root / rel).exists(), rel)
            self.assertTrue((root / "src" / "main.cpp").exists())

    def test_it_is_the_generated_block_of_gitignore(self):
        text = (REPO / ".gitignore").read_text()
        for rel in rmp.CLEAN_PATHS:
            with self.subTest(path=rel):
                self.assertRegex(text, rf"(?m)^/?{re.escape(rel)}/?$")


# ---------------------------------------------------------------------------
# build/ holds one folder per build, and is never a build itself
# ---------------------------------------------------------------------------
#
# The debug and release presets shared build/, and both wrote the game, the
# tests and the cache straight into it: build/<name>, build/unit_test,
# build/CMakeCache.txt. Each has a folder of its own now, and a workflow, a
# tool or a page still naming the old spot runs a binary that is not there --
# or, worse, a stale one that is. The gate reads everything that runs a build
# or says how to.
#
# Why a grep cannot be fooled by a path assembled in pieces: a path is either
# spelled whole, build/<folder>, and then its first folder has to be one of
# rmp.BUILD_DIRS; or it is assembled from the root on its own -- `build`,
# `"build"`, `$ROOT/build`, a Python constant "build", `{}/build` from an
# f-string, `cmake --build build` -- and the root on its own is refused
# everywhere but the two places that act on it whole (ALLOWED_ROOTS). In
# tools/rmp.py the one constant that names it, BUILD_ROOT, may be read only
# where those two places say. What is left is spelling the word itself in
# pieces, "bu" + "ild", which is not a mistake anybody makes.

_ROOT_PREFIX = (r"(?:\.[/\\]|\$\w+[/\\]|\$\{[^{}\s]+\}[/\\]|\$\{\{[^}]*\}\}[/\\]"
                r"|\$\([^()]*\)[/\\]|\{\}[/\\])?")
# The root on its own, as a word in code: what follows must not continue the
# word or the path, and what precedes must not be a longer word or a path.
# Group 1 is a prefix (./, $ROOT/) and group 2 a trailing separator: with
# either it is a path wherever it stands; without both it is also a verb --
# `rmp build`, `gradle build` -- and is a path only when assigned or quoted.
BARE_ROOT = re.compile(r"(?<![\w./\\$}{-])(" + _ROOT_PREFIX + r")build([/\\]?)(?![\w./\\$<{*-])")
# The root handed to something that takes a build directory -- in a comment or
# a page as much as in code: a usage line in a comment is copied and run.
ROOT_AS_DIR = re.compile(r"(?:^|\s)(?:-B|--build|(?<!mkdir )-p|--test-dir|--directory|-C|cd"
                         r"|pushd|Set-Location|CompilationDatabase:)\s+[\"']?(" + _ROOT_PREFIX
                         + r")build[/\\]?[\"']?(?=$|[\s;)&|`])")
# build/<first folder>. After a word character or a dash it is another name
# (ninja-build/, linux-x64-glibc-build/); a backslash is a separator only
# before a name ("build\.ninja" is a regex).
IN_ROOT = re.compile(r"(?<![\w-])build(?:/|\\(?=[\w$<{]))")
SEGMENT = re.compile(r"[^\s/\\\"'`)\],;:|]*")

# The root on its own is allowed exactly this often, where it is acted on
# whole: rmp clean and the old tree's retirement read BUILD_ROOT, and
# CMakeLists.txt refuses to configure in it.
ALLOWED_ROOTS = {"tools/rmp.py": 1, "CMakeLists.txt": 1}
# Where tools/rmp.py may read BUILD_ROOT: the top-level statement each use is in.
BUILD_ROOT_READERS = {"CLEAN_PATHS", "retire_old_build"}


def _ours(text: str, at: int) -> bool:
    """Whether the build/ at `at` is this project's: at the start of a path,
    after ./, or after a variable. raymob/app/build/ is Gradle's and
    $ANDROID_NDK/build/ the NDK's."""
    before = text[:at]
    if not before or before[-1] not in "/\\":
        return True
    head = re.search(r"[^\s\"'`=(,\[]*$", before[:-1]).group(0)
    if "ndk" in head.lower():
        return False
    return head in ("", ".") or bool(
        re.fullmatch(r"\$\w+|\$\{[^{}]*\}|.*\}\}|\$\([^()]*\)|%\w+%|\{\}", head))


def _misplaced(text: str):
    """(offset, finding) for every build/<x> whose x is not a folder of
    rmp.BUILD_DIRS, and every root handed over as a build directory."""
    for m in IN_ROOT.finditer(text):
        if not _ours(text, m.start()):
            continue
        seg = SEGMENT.match(text, m.end()).group(0).rstrip(".")
        if seg and seg not in rmp.BUILD_DIRS:
            yield m.start(), f"build/{seg}: not a folder of rmp.BUILD_DIRS"
    for m in ROOT_AS_DIR.finditer(text):
        if "ndk" not in m.group(1).lower():
            yield m.start(), f"{m.group(0).strip()!r}: build/ itself as a build directory"


def _open_quote(line: str, at: int) -> str:
    quote, i = "", 0
    while i < at:
        c = line[i]
        if c == "\\" and quote != "'":
            i += 2
            continue
        if quote and c == quote:
            quote = ""
        elif not quote and c in "\"'":
            quote = c
        i += 1
    return quote


def _bare_roots(line: str):
    """The root on its own in a line of code. Inside quotes only when it is
    all of the quoted string: "the build failed" is a sentence."""
    for m in BARE_ROOT.finditer(line):
        if "ndk" in m.group(1).lower():
            continue
        quote = _open_quote(line, m.start())
        whole = bool(quote) and line[m.start() - 1:m.start()] == quote == line[m.end():m.end() + 1]
        if quote and not whole:
            continue
        if not (m.group(1) or m.group(2) or whole or line[:m.start()].endswith("=")):
            continue
        yield m.start(), f"{m.group(0)!r}: the root on its own"


def _strip_comment(line: str) -> str:
    """A line without its # comment: sh, PowerShell, CMake, YAML and TOML."""
    if line.lstrip().startswith("#"):
        return ""
    for i, c in enumerate(line):
        if c == "#" and i and line[i - 1] in " \t" and not _open_quote(line, i):
            return line[:i]
    return line


def _yaml_code(text: str):
    """The lines of a workflow that are commands: run: blocks, and the values of
    path: and working-directory:. A step's name is prose."""
    block = None
    for n, line in enumerate(text.splitlines(), 1):
        indent = len(line) - len(line.lstrip())
        if block is not None:
            if not line.strip() or indent > block:
                yield n, _strip_comment(line)
                continue
            block = None
        m = re.match(r"^(\s*)(?:- )?(run|path|working-directory):\s*(.*)$", line)
        if m:
            if m.group(3).strip() in ("|", ">", "|-", ">-"):
                block = len(m.group(1))
            else:
                yield n, _strip_comment(m.group(3))


def _markdown_code(text: str):
    fenced = False
    for n, line in enumerate(text.splitlines(), 1):
        if re.fullmatch(r"\s*```[\w+-]*\s*", line):
            fenced = not fenced
        elif fenced:
            yield n, _strip_comment(line)
        else:
            # A span with a space in it is a command; `build/` alone is a name.
            for span in re.findall(r"`([^`]+)`", line):
                if re.search(r"\s", span.strip()):
                    yield n, span


# A Python string "build" is the root where it is used as a path: joined,
# added, passed, assigned, or handed to a flag that takes a directory. As a
# step's kind, a command's name or in a comparison it is the verb.
DIR_FLAGS = ("-B", "--build", "-p", "--test-dir", "--directory", "-C")


def _python_path_use(node, parent) -> bool:
    if isinstance(parent, (ast.BinOp, ast.Call, ast.Assign, ast.AnnAssign, ast.keyword)):
        return True
    if isinstance(parent, (ast.List, ast.Tuple)):
        at = next(i for i, e in enumerate(parent.elts) if e is node)
        before = parent.elts[at - 1] if at else None
        return isinstance(before, ast.Constant) and before.value in DIR_FLAGS
    return False


def _python(rel: str, text: str):
    tree = ast.parse(text)
    parts = {id(v) for n in ast.walk(tree) if isinstance(n, ast.JoinedStr) for v in n.values}
    parents = {id(c): n for n in ast.walk(tree) for c in ast.iter_child_nodes(n)}
    for node in ast.walk(tree):
        if isinstance(node, ast.JoinedStr):
            s = "".join(v.value if isinstance(v, ast.Constant) else "{}" for v in node.values)
        elif (isinstance(node, ast.Constant) and isinstance(node.value, str)
              and id(node) not in parts):
            s = node.value
        else:
            continue
        for off, what in _misplaced(s):
            yield node.lineno + s[:off].count("\n"), what
        if re.fullmatch(r"(?:\.?[/\\]|\{\}[/\\]|\$\w+[/\\]|\$\{[^{}]*\}[/\\])?build[/\\]?", s) and (
                s != "build" or _python_path_use(node, parents.get(id(node)))):
            yield node.lineno, f"{s!r}: the root on its own"
    for tok in tokenize.generate_tokens(io.StringIO(text).readline):
        if tok.type == tokenize.COMMENT:
            for _, what in _misplaced(tok.string):
                yield tok.start[0], what
    if rel == "tools/rmp.py":
        for stmt in tree.body:
            owner = getattr(stmt, "name", None) or next(
                (t.id for t in getattr(stmt, "targets", []) if isinstance(t, ast.Name)), None)
            for n in ast.walk(stmt):
                if (isinstance(n, ast.Name) and n.id == "BUILD_ROOT"
                        and isinstance(n.ctx, ast.Load) and owner not in BUILD_ROOT_READERS):
                    yield n.lineno, f"BUILD_ROOT read in {owner}, not in {sorted(BUILD_ROOT_READERS)}"


def layout_findings(rel: str, text: str) -> list[tuple[int, str]]:
    """Every (line, finding) of the layout gate in one file. `rel` decides how
    it is read: its suffix, or its name."""
    name = rel.rsplit("/", 1)[-1]
    suffix = name.rsplit(".", 1)[-1] if "." in name.lstrip(".") else ""
    if suffix == "py":
        return sorted(set(_python(rel, text)))
    found = set()
    for n, line in enumerate(text.splitlines(), 1):
        for _, what in _misplaced(line):
            found.add((n, what))
    if suffix in ("yml", "yaml"):
        code = _yaml_code(text)
    elif suffix == "md":
        code = _markdown_code(text)
    elif suffix == "cmd":
        code = ((n, "" if re.match(r"\s*(?i:rem\b|::)", line) else line)
                for n, line in enumerate(text.splitlines(), 1))
    elif suffix == "json":
        code = enumerate(text.splitlines(), 1)
    elif suffix in ("sh", "ps1", "cmake", "toml") or name in ("rmp", "CMakeLists.txt", ".clangd"):
        code = ((n, _strip_comment(line)) for n, line in enumerate(text.splitlines(), 1))
    else:
        code = ()
    for n, line in code:
        for _, what in _bare_roots(line):
            found.add((n, what))
    return sorted(found)


def layout_sources():
    """What the gate reads: everything that runs a build or says how to. In
    tests/ and examples/, the C and C++ sources, whose usage comments say how
    to run them -- tests/game/main_menu_test.cpp ships in every game and is
    on the docs' Testing page. Not tests/fixtures/, nor the tests' Python,
    whose fixtures name the old layout on purpose."""
    for top in ("tests", "examples"):
        for folder, dirs, files in os.walk(REPO / top):
            dirs[:] = sorted(d for d in dirs if d not in ("fixtures", "__pycache__"))
            for name in sorted(files):
                if name.endswith((".c", ".cpp", ".h", ".hpp")):
                    yield Path(folder) / name
    for top in (".github", "tools", "cmake", ".claude"):
        for folder, dirs, files in os.walk(REPO / top):
            # .claude/worktrees/ holds the agents' checkouts, not this one.
            dirs[:] = sorted(d for d in dirs if d != "__pycache__" and
                             not (Path(folder) == REPO / ".claude" and d == "worktrees"))
            for name in sorted(files):
                if not name.endswith((".png", ".pyc")):
                    yield Path(folder) / name
    for path in sorted(REPO.iterdir()):
        if path.is_file() and path.name not in ("LICENSE", "package-lock.json"):
            yield path


class BuildLayoutGateTest(unittest.TestCase):
    """No workflow, tool or page names a build where the old layout put it."""

    def found(self, rel, text):
        return [what for _, what in layout_findings(rel, text)]

    FOUND = [
        ("x.sh", "./build/unit_test"),
        ("x.sh", 'BIN="build/$NAME"'),
        ("x.sh", 'export LOCPATH="$PWD/build/test-locale"'),
        ("x.sh", "cmake --build build --target unit_test"),
        ("x.sh", 'cmake -S . -B "build" -G Ninja'),
        ("x.sh", "B=build"),
        ("x.sh", "cd build && ./game"),
        ("x.sh", 'rm -rf "${ROOT}/build"'),
        ("x.sh", "test -f build/CMakeCache.txt"),
        ("x.yml", "    steps:\n      - run: ./build/game_test\n"),
        ("x.yml", "      - run: |\n          cmake -B build -G Ninja\n"),
        ("x.yml", "        with:\n          path: build/${{ inputs.project_name }}\n"),
        ("x.yml", "      - run: ${{ github.workspace }}/build/game\n"),
        ("x.ps1", "Copy-Item mesa/x64/opengl32.dll build/"),
        ("x.ps1", '$exe = "build\\game.exe"'),
        ("x.ps1", "Join-Path $root 'build'"),
        ("x.py", 'exe = ctx.root / "build" / name\n'),
        ("x.py", 'exe = f"build/{name}"\n'),
        ("x.py", 'exe = os.path.join("build", "game")\n'),
        ("x.py", 'exe = str(root) + "/build"\n'),
        ("x.py", 'argv = "cmake --build build".split()\n'),
        ("x.py", 'def f():\n    """Run build/<name> from the project folder."""\n'),
        ("x.py", "x = 1  # then ./build/ray_test\n"),
        ("x.md", "Then `cmake --build build` builds it."),
        ("x.md", "```sh\n./build/ray_test\n```\n"),
        ("x.md", "run build/<name> from the project folder"),
        ("CMakePresets.json", '{"binaryDir": "${sourceDir}/build",\n'),
        ("x.cmake", "#   cmake --build build --target unit_test\n"),
        ("CMakeLists.txt", "#   ./build/unit_test -ts=random\n"),
        (".clangd", "CompileFlags:\n  CompilationDatabase: build\n"),
        ("x.cmd", 'set "EXE=build\\game.exe"\n'),
    ]

    NOT_FOUND = [
        ("x.yml", "          path: raymob/app/build/outputs/apk/debug/*.apk\n"),
        ("x.sh", '-D CMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake"'),
        ("x.ps1", '-D CMAKE_TOOLCHAIN_FILE="$AndroidNdk\\build\\cmake\\android.toolchain.cmake"'),
        ("x.json", '"toolchainFile": "${env.ANDROID_NDK}/build/cmake/android.ninja.cmake"'),
        ("x.py", 'URL = "https://github.com/ninja-build/ninja/releases"\n'),
        ("x.yml", "            linux-x64-glibc-build/linux-x64-glibc-build.zip\n"),
        ("x.sh", "./build/debug/unit_test"),
        ("x.sh", 'cmake --build build/release --target pack_resources'),
        ("x.yml", "      - run: ./build/release/${{ inputs.project_name }}\n"),
        ("x.sh", "cmake --build --preset release"),
        ("x.sh", 'echo "FAIL: the build failed"'),
        ("x.yml", "      - name: Configure + build\n        run: cmake --preset release\n"),
        ("x.sh", "(^|/)build\\.ninja$"),
        ("x.sh", "# build-memory/ was an older name"),
        ("x.md", "Delete build/ and every file generated from the .toml."),
        ("x.md", "`rmp clean` deletes build/ and starts again"),
        ("x.sh", 'cmake --build "$BUILD" --target unit_test'),
        ("x.sh", "build_image: x"),
        ("x.sh", "export LOCPATH=\"$PWD/build/test-locales\""),
        ("CMakePresets.json", '{"binaryDir": "${sourceDir}/build/debug",\n'),
        ("x.py", 'DEBUG_DIR = "build/debug"\n'),
        ("x.py", 'page = f"build/web/{name}.html"\n'),
    ]

    def test_it_finds_every_spelling_of_the_old_layout(self):
        """Seen red, each of them, before the rules that find them existed."""
        for rel, text in self.FOUND:
            with self.subTest(rel=rel, text=text):
                self.assertTrue(self.found(rel, text), "the gate missed it")

    def test_it_leaves_other_peoples_build_folders_and_the_new_layout_alone(self):
        for rel, text in self.NOT_FOUND:
            with self.subTest(rel=rel, text=text):
                self.assertEqual(self.found(rel, text), [])

    def test_build_root_is_read_only_where_the_root_is_acted_on_whole(self):
        text = 'BUILD_ROOT = "build"\nCLEAN_PATHS = (BUILD_ROOT,)\n' \
               'def retire_old_build(ctx):\n    return ctx.root / BUILD_ROOT\n'
        self.assertEqual(self.found("tools/rmp.py", text), ["'build': the root on its own"])
        sneaky = text + 'def run(ctx):\n    return ctx.root / BUILD_ROOT / "game"\n'
        self.assertIn("BUILD_ROOT read in run, not in ['CLEAN_PATHS', 'retire_old_build']",
                      self.found("tools/rmp.py", sneaky))

    def test_no_workflow_tool_or_page_names_the_old_layout(self):
        files = refs = 0
        bad = []
        roots = {}
        for path in layout_sources():
            rel = path.relative_to(REPO).as_posix()
            try:
                text = path.read_text(encoding="utf-8")
            except UnicodeDecodeError:
                continue
            files += 1
            refs += len(IN_ROOT.findall(text))
            for line, what in layout_findings(rel, text):
                if what.endswith("the root on its own") and rel in ALLOWED_ROOTS:
                    roots.setdefault(rel, []).append(f"{rel}:{line}: {what}")
                else:
                    bad.append(f"{rel}:{line}: {what}")
        for rel, allowed in ALLOWED_ROOTS.items():
            got = roots.get(rel, [])
            if len(got) != allowed:
                bad += got or [f"{rel}: the root on its own {allowed} time(s), found none"]
        self.assertEqual(bad, [], "\n" + "\n".join(bad))
        # A scan that reads nothing passes everything.
        self.assertGreater(files, 60, "the layout gate read almost no files")
        self.assertGreater(refs, 60, "the layout gate saw almost no build/ paths")


class GitRepo:
    """A git repository in a temp folder, with a bare one as its origin.
    `pushed=False` is a game straight out of `rmp new` with `git remote add
    origin` run on it: a branch with no upstream, and an empty origin."""

    def __init__(self, tmp: Path, pushed: bool = True):
        self.env = dict(os.environ, GIT_CONFIG_GLOBAL=str(tmp / "gitconfig"),
                        GIT_CONFIG_NOSYSTEM="1", GIT_TERMINAL_PROMPT="0",
                        GIT_ALLOW_PROTOCOL="file", RMP_NO_DELEGATE="1",
                        GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t",
                        GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@t")
        (tmp / "gitconfig").write_text("[init]\n\tdefaultBranch = main\n")
        self.origin = tmp / "origin.git"
        self.root = fake_project(tmp / "work", name="demo")
        self.git("init", "-q", "--bare", str(self.origin), cwd=tmp)
        self.git("init", "-q")
        self.git("remote", "add", "origin", str(self.origin))
        # A stand-in configure.py: records what deploy asked of it.
        (self.root / "tools" / "configure.py").write_text(
            "import os, sys, json\n"
            "log = os.path.join(os.path.dirname(__file__), 'calls.json')\n"
            "open(log, 'a').write(json.dumps({'argv': sys.argv[1:], "
            "'ref': os.environ.get('GITHUB_REF_NAME'), "
            "'type': os.environ.get('GITHUB_REF_TYPE')}) + '\\n')\n"
            "if '--print-name' in sys.argv: print('demo')\n"
            "if '--print-config' in sys.argv: print(json.dumps({'config': {'deploy': "
            "{'destinations': json.loads(os.environ.get('FAKE_DESTINATIONS', '[\"github\"]')), "
            "'local_targets': ['machine'], 'ssh': {'host': ''}}, 'linux': {}}, "
            "'targets': []}))\n"
            "if '--print-ci' in sys.argv: "
            "print('on_push=' + os.environ.get('FAKE_ON_PUSH', 'true'))\n"
            "if '--print-ci' in sys.argv and os.environ.get('FAKE_RISCV64'): "
            "print('riscv64=' + os.environ['FAKE_RISCV64'])\n"
            "sys.exit(int(os.environ.get('FAKE_CONFIGURE_EXIT', '0')))\n")
        (self.root / ".gitignore").write_text("tools/calls.json\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "first")
        if pushed:
            self.git("push", "-q", "-u", "origin", "main")

    def git(self, *argv, cwd=None):
        return subprocess.run(["git", *argv], cwd=cwd or self.root, env=self.env,
                              capture_output=True, text=True, check=True)

    def rmp(self, *argv, env=None):
        return subprocess.run([sys.executable, str(RMP_PY), *argv], cwd=self.root,
                              env=dict(self.env, **(env or {})), capture_output=True, text=True)


class BuiltAsCiTest(unittest.TestCase):
    """What `rmp deploy --local` ships for this machine's Linux is what CI would: built by
    tools/linux_build.sh against [linux] glibc. It was `rmp package`'s, against this machine's
    glibc, and did not start on Debian 12. `rmp package` itself stays this machine's own."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.game = fake_project(Path(self.tmp.name) / "g")
        self.tools = {"bash", "cmake", "ninja", "zig"}
        self.floor = "2.28"
        self.writes = True          # the build leaves an executable
        self.fails = ""             # a script that fails
        self.calls = []

    def run_(self, ctx, argv, cwd=None, env=None, check=True, capture=False):
        argv = [str(a) for a in argv]
        self.calls.append((argv, env))
        if self.fails and self.fails in argv:
            raise rmp.Refused(f"`{' '.join(argv)}` failed (exit 1)")
        for folder in ([argv[2]] if "tools/linux_build.sh" in argv else
                       [rmp.RELEASE_DIR] if argv[:2] == ["cmake", "--build"] else []):
            self.found = sorted(p.name for p in (self.game / folder).glob("*"))
            (self.game / folder).mkdir(parents=True, exist_ok=True)
            if self.writes:
                (self.game / folder / "demo").write_text(folder)
        out = {"--print-name": "demo", "--print-glibc": f"{self.floor}\n", "--print-upx": "[]"}.get(argv[-1], "")
        return subprocess.CompletedProcess(argv, 0, out if capture else None, "")

    def package(self, target="linux-x64-glibc", how=lambda ctx: rmp.package_desktop(ctx, as_ci=True)):
        with unittest.mock.patch.object(rmp.Ctx, "run", lambda c, *a, **k: self.run_(c, *a, **k)), \
                unittest.mock.patch.object(rmp, "host_target", lambda ctx: target), \
                unittest.mock.patch.object(rmp, "system_name", lambda: "Linux"), \
                unittest.mock.patch.object(rmp, "find_bash", lambda: "bash"), \
                unittest.mock.patch.object(rmp.shutil, "which",
                                           lambda name, *a, **k: f"/usr/bin/{name}" if name in self.tools else None), \
                unittest.mock.patch.dict(os.environ, {"RMP_DRM": "0", "RMP_LIBC": "nonsense"}), \
                contextlib.redirect_stdout(io.StringIO()):
            how(rmp.Ctx(self.game))
        return self.shipped(target)

    def shipped(self, target):
        import zipfile
        with zipfile.ZipFile(self.game / f"build/package/demo-{target}.zip") as z:
            return z.read("demo").decode()

    def scripts(self):
        return [(argv[1:], env) for argv, env in self.calls if argv[0] == "bash"]

    def test_the_build_is_cis_and_its_glibc_is_read(self):
        for target in ("linux-x64-glibc", "linux-arm64-glibc"):
            with self.subTest(target=target):
                self.calls.clear()
                self.assertEqual(self.package(target), "build/release-deploy")
                self.assertEqual(self.scripts(), [
                    (["tools/linux_build.sh", "build/release-deploy"],
                     {"RMP_LIBC": "glibc", "RMP_BUILD_TARGETS": "demo"}),
                    (["tools/glibc_check.sh", "build/release-deploy/demo"], None)])
                self.assertFalse([a for a, _ in self.calls if a[0] == "cmake"])

    def test_on_alpine_it_is_musls(self):
        self.assertEqual(self.package("linux-x64-musl"), "build/release-deploy")
        self.assertEqual(self.scripts(), [(["tools/linux_build.sh", "build/release-deploy"],
                                           {"RMP_LIBC": "musl", "RMP_BUILD_TARGETS": "demo"})])

    def test_it_starts_from_an_empty_folder(self):
        """The compiler of a CMake folder is in its cache: one [linux] glibc ago is another."""
        stale = self.game / "build/release-deploy/CMakeCache.txt"
        stale.parent.mkdir(parents=True)
        stale.write_text("CMAKE_CXX_COMPILER=another")
        self.package()
        self.assertEqual(self.found, [])

    def test_what_ci_builds_with_the_machines_compiler_is_built_so_here(self):
        for target in ("linux-x64-glibc-drm", "linux-riscv64-glibc", "freebsd-x64"):
            with self.subTest(target=target):
                self.calls.clear()
                self.assertEqual(self.package(target), rmp.RELEASE_DIR)
                self.assertEqual(self.scripts(), [])

    def test_rmp_package_is_this_machines_as_ever(self):
        for target in rmp.BY_ZIG:
            with self.subTest(target=target):
                self.calls.clear()
                self.assertEqual(self.package(target, lambda ctx: rmp.cmd_package(ctx, [])), rmp.RELEASE_DIR)
                self.assertEqual(self.scripts(), [])
                self.assertIn(["cmake", "--preset", "release"], [a for a, _ in self.calls])

    def test_what_is_missing_is_said_before_anything_is_built(self):
        for has, lacks in (({"bash", "cmake", "ninja"}, "curl, tar, xz, sha256sum"),
                           ({"bash", "cmake", "zig"}, "ninja"),
                           ({"bash", "ninja", "zig"}, "cmake"),
                           ({"bash", "cmake", "ninja", "curl", "tar", "sha256sum"}, "xz")):
            with self.subTest(lacks=lacks):
                self.tools = has
                self.calls.clear()
                with self.assertRaisesRegex(rmp.Refused, f"^linux-x64-glibc is built here as CI builds it .* "
                                            f"needs {lacks}, not installed here$"):
                    self.package()
                self.assertEqual(self.scripts(), [])

    def test_nothing_is_asked_of_a_download_that_will_not_be(self):
        self.tools = {"bash", "cmake", "ninja"}
        zig = self.game / ".zig-0.15.0-x86_64/zig"
        zig.parent.mkdir()
        zig.write_text("")
        self.package()              # downloaded once already
        zig.unlink()
        self.floor = ""
        self.package()              # [linux] glibc = "": this machine's own compiler
        with self.assertRaisesRegex(rmp.Refused, "needs curl"):
            self.package("linux-x64-musl")   # which that key says nothing of

    def test_a_build_or_a_check_that_fails_ships_nothing(self):
        for script in ("tools/linux_build.sh", "tools/glibc_check.sh"):
            with self.subTest(script=script):
                self.fails = script
                with self.assertRaisesRegex(rmp.Refused, script):
                    self.package()
        self.fails, self.writes = "", False
        with self.assertRaisesRegex(rmp.Refused, "build/release-deploy/demo is not there"):
            self.package()
        self.assertFalse((self.game / "build/package").exists())

    def test_the_targets_are_the_ones_cis_script_gives_zig(self):
        script = (REPO / "tools/ci/linux.sh").read_text()
        build = script[script.index("\nbuild() {"):script.index("\nglibc_floor() {")]
        by_zig = {}
        for case in re.finditer(r"(?ms)^    ([\w|-]+)\)\n(.*?);;$", build):
            if "tools/linux_build.sh build/release" in re.sub(r"(?m)^\s*#.*$", "", case[2]):
                libc = "musl" if "RMP_LIBC=musl" in case[2] else "glibc"
                by_zig.update(dict.fromkeys(case[1].split("|"), libc))
        self.assertEqual(by_zig, rmp.BY_ZIG)


class DeployHereTest(unittest.TestCase):
    """`rmp deploy VERSION --local` and `--ssh`: every
    package this machine can make, a SHA256SUMS beside them, a reason for each
    one it cannot make, a tag here and nothing pushed -- and with --ssh, the
    folder copied to the game's own server first, with a key that is never
    printed and a host key that is never trusted on sight. Run in-process: Ctx.run
    is recorded, `rmp package` writes stand-in archives, and the SSH tools
    answer what each case needs. No server is involved; what reaches ssh, rsync
    and sftp is read off their command lines."""

    KEY = ("-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAAc2VjcmV0LWtleS1ieXRlcw==\n"
           "-----END OPENSSH PRIVATE KEY-----\n")
    PIN = "SHA256:" + "Q" * 43

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.game = fake_project(Path(self._tmp.name) / "game")
        self.targets = ["linux-x64-glibc", "windows-x64", "web", "android", "macos", "ios"]
        self.ssh = {"host": "", "user": "deploy", "port": 22, "path": "", "host_key": "",
                    "method": "rsync"}
        self.tag_exists = False
        self.destinations = ["github"]
        self.local_targets = ["machine", "windows", "web", "android"]
        self.remote_tag = False     # ls-remote finds the tag on origin
        self.fail_run = ""          # a substring of the argv that fails
        self.packaged = []
        self.as_ci = []             # how each desktop package was asked for
        self.failing_package = ""
        self.calls = []
        self.seen_files = {}        # path -> (mode, text) when a command ran
        self.tools = {"x86_64-w64-mingw32-g++", "ssh", "rsync", "sftp", "ssh-keyscan",
                      "ssh-keygen", "java"}
        self.keyscan = ""
        self.fingerprints = {}
        self.asked = []             # what ssh-keyscan and ssh-keygen were started with
        for name in ("RMP_DEPLOY_SSH_KEY", "RMP_DEPLOY_SSH_KEY_FILE", "RMP_DEPLOY_SIGNING_KEY",
                     "EMSDK", "ANDROID_HOME", "ANDROID_SDK_ROOT", *rmp.ANDROID_SIGNING):
            patcher = unittest.mock.patch.dict(os.environ, {name: ""})
            patcher.start()
            self.addCleanup(patcher.stop)

    # --- stand-ins ---------------------------------------------------------
    def fake_run(self, ctx, argv, cwd=None, env=None, check=True, capture=False):
        argv = [str(a) for a in argv]
        self.calls.append(argv)
        for word in argv:
            for path in re.findall(r"(/\S*rmp-deploy-[^/\s']+/[^\s']+)", word):
                p = Path(path)
                if p.exists():
                    self.seen_files[path] = (p.stat().st_mode & 0o777, p.read_text())
        line = " ".join(argv)
        code, out = 0, ""
        if "rev-parse" in argv and "-q" in argv:
            code = 0 if self.tag_exists or "--verify" in argv and argv[-1].startswith("origin/") \
                else 1
        elif "ls-remote" in argv:
            code = 0 if self.remote_tag else 2
        elif argv[:3] == ["git", "rev-parse", "--abbrev-ref"]:
            out = "main"
        elif argv[:2] == ["git", "rev-parse"]:
            out = "abc123"
        elif "--print-config" in argv:
            out = json.dumps({"config": {"deploy": {"ssh": self.ssh,
                                                    "destinations": self.destinations,
                                                    "local_targets": self.local_targets},
                                         "linux": {"glibc": "2.28"}},
                              "targets": self.targets})
        elif "--print-name" in argv:
            out = "demo"
        if self.fail_run and self.fail_run in line:
            code = 1
        if check and code != 0 and "rev-parse" not in argv:
            raise rmp.Refused(f"`{line}` failed (exit {code})")
        return subprocess.CompletedProcess(argv, code, out if capture else None, None)

    def desktop(self, ctx, as_ci=False):
        self.as_ci.append(as_ci)
        self.package(ctx, ["desktop"])

    def package(self, ctx, args):
        kind = args[0]
        self.packaged.append(kind)
        if kind == self.failing_package:
            raise rmp.Refused(f"the {kind} build broke")
        out = ctx.root / "build/package"
        out.mkdir(parents=True, exist_ok=True)
        names = {"android": ["demo-android.aab", "demo-android.apk"]}.get(
            kind, [f"demo-{ {'desktop': 'linux-x64-glibc', 'windows': 'windows-x64'}.get(kind, kind)}.zip"])
        for name in names:
            (out / name).write_bytes(f"{kind}:{name}".encode())

    def which(self, name, *a, **k):
        return f"/usr/bin/{name}" if name in self.tools else None

    def capture(self, argv, stdin=""):
        self.asked.append((argv, stdin))
        if argv[0] == "ssh-keyscan":
            return subprocess.CompletedProcess(argv, 0, self.keyscan, "")
        return subprocess.CompletedProcess(
            argv, 0, f"256 {self.fingerprints.get(stdin.strip(), 'SHA256:other')} h (ED25519)\n",
            "")

    def deploy(self, *argv):
        with unittest.mock.patch.object(rmp.Ctx, "run", lambda c, *a, **k: self.fake_run(c, *a, **k)), \
                unittest.mock.patch.object(rmp, "cmd_package", self.package), \
                unittest.mock.patch.object(rmp, "package_desktop", self.desktop), \
                unittest.mock.patch.object(rmp, "host_target",
                                           lambda ctx: {self.game: "linux-x64-glibc"}[ctx.root]), \
                unittest.mock.patch.object(rmp, "on_windows", lambda: False), \
                unittest.mock.patch.object(rmp, "capture", self.capture), \
                unittest.mock.patch.object(rmp.shutil, "which", self.which):
            return call(["deploy", *argv], cwd=self.game)

    def release(self, tag="v1.0.0"):
        return self.game / "build/deploy" / tag

    def tagged(self):
        return [c for c in self.calls if c[:3] == ["git", "tag", "-a"]]

    def everything_said(self, code, out, err):
        return out + err + "\n".join(" ".join(c) for c in self.calls)

    # --- the command line ----------------------------------------------------
    def test_the_command_line(self):
        for argv, words in ((["1.0.0", "--local", "--ssh"], "not both"),
                            (["1.0.0", "--remote"], "not --remote"),
                            # The nightly search's `rmp deploy --`: an option, not a version.
                            (["--"], "rmp deploy knows --local and --ssh, not --"),
                            (["--local"], "rmp deploy VERSION [--local|--ssh]")):
            with self.subTest(argv=argv):
                code, out, err = self.deploy(*argv)
                self.assertEqual(code, 2, out + err)
                self.assertIn(words, out + err)
                self.assertEqual(self.packaged, [])

    def test_the_flag_goes_anywhere(self):
        code, out, err = self.deploy("--local", "1.0.0")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(len(self.tagged()), 1)

    # --- --local ---------------------------------------------------------------
    def test_local_makes_what_it_can_and_says_why_not_the_rest(self):
        code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(self.packaged, ["desktop", "windows"])
        self.assertEqual(self.as_ci, [True])
        self.assertIn("== linux-x64-glibc: rmp package desktop (built as CI builds it) ==\n", out)
        self.assertIn("== windows-x64: rmp package windows ==\n", out)
        self.assertIn("          linux-x64-glibc starts where glibc is 2.28 or newer ([linux] glibc)\n", out)
        self.assertRegex(out, r"made +linux-x64-glibc +demo-linux-x64-glibc\.zip")
        self.assertRegex(out, r"made +windows-x64 +demo-windows-x64\.zip")
        self.assertRegex(out, r"skipped web +no emsdk")
        self.assertRegex(out, r"skipped android +no Android SDK")
        self.assertIn("not here macos, ios", out)
        self.assertEqual(sorted(f.name for f in self.release().iterdir()),
                         ["SHA256SUMS", "demo-linux-x64-glibc.zip", "demo-windows-x64.zip"])
        self.assertIn("is not signed", out)
        self.assertIn("== checking v1.0.0 the way CI will ==\n  ok    v1.0.0 is release-ready, for local\n", out)
        self.assertTrue(out.endswith(
            "\ntagged v1.0.0. The release made here is in build/deploy/v1.0.0/.\n"
            "  sha256sum -c SHA256SUMS            # in that folder: every file is what was made\n"
            "nothing was pushed; `git push origin v1.0.0` when CI should build the rest too.\n"), out)
        # Tagged here, annotated, and nothing pushed.
        self.assertEqual(self.tagged(), [["git", "tag", "-a", "v1.0.0", "-m",
                                          "Release v1.0.0, made here by rmp deploy (local)"]])
        self.assertFalse([c for c in self.calls if c[:2] == ["git", "push"]])
        with unittest.mock.patch.object(rmp, "glibc_note", lambda target, _: f"about {target}"):
            code, out, err = self.deploy("1.0.1", "--local")
        self.assertIn(
            "\n== v1.0.1, made here ==\n"
            "  made    linux-x64-glibc        demo-linux-x64-glibc.zip\n          about linux-x64-glibc\n"
            "  made    windows-x64            demo-windows-x64.zip\n          about windows-x64\n"
            "  skipped web                    no emsdk: activate it first (source emsdk_env.sh), so EMSDK "
            "is set\n"
            "  skipped android                no Android SDK: set ANDROID_HOME to it (Android Studio "
            "installs one)\n"
            "  not here macos, ios: another machine or CI makes them\n"
            "  ok    build/deploy/v1.0.1/SHA256SUMS\n", out)
        # Checked the way CI checks a tag, strictly, as a game.
        self.assertTrue([c for c in self.calls if "--print-config" in c and "--strict-release" in c])

    def test_the_sums_are_what_sha256sum_reads(self):
        self.deploy("1.0.0", "--local")
        lines = (self.release() / "SHA256SUMS").read_text().splitlines()
        self.assertEqual(len(lines), 2)
        for line in lines:
            digest, name = line.split("  ")
            self.assertEqual(digest, hashlib.sha256((self.release() / name).read_bytes()).hexdigest())

    def test_each_kind_says_what_it_lacks(self):
        self.tools.discard("x86_64-w64-mingw32-g++")
        sdk = Path(self._tmp.name) / "sdk"
        sdk.mkdir()
        with unittest.mock.patch.dict(os.environ, {"ANDROID_HOME": str(sdk),
                                                   "EMSDK": str(sdk)}):
            code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 0, out + err)
        self.assertRegex(out, r"skipped windows-x64 +no MinGW-w64 cross compiler")
        self.assertRegex(out, r"skipped android +the upload key is not set: ANDROID_KEYSTORE_FILE")
        self.assertRegex(out, r"made +web")

    def test_every_package_is_tried_whatever_the_first_one_did(self):
        self.failing_package = "desktop"
        code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual((code, self.packaged), (1, ["desktop", "windows"]), out + err)
        self.assertIn("== linux-x64-glibc: rmp package desktop (built as CI builds it) ==\n== windows-x64: rmp package windows ==\n", out)
        self.assertIn("  failed  linux-x64-glibc        the desktop build broke\n"
                      "  made    windows-x64            demo-windows-x64.zip\n", out)
        # One that ended well and left nothing to ship is no package either.
        self.failing_package, self.packaged = "", []
        with unittest.mock.patch.object(rmp, "package_files", lambda ctx: {}):
            code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual((code, self.packaged), (1, ["desktop", "windows"]), out + err)
        self.assertIn("  failed  linux-x64-glibc        rmp package finished and wrote no archive\n"
                      "  failed  windows-x64            rmp package finished and wrote no archive\n", out)
        self.assertIn("2 package(s) failed, above, so v1.0.0 was not tagged", out + err)
        self.assertEqual(self.tagged(), [])

    def test_a_package_that_fails_tags_nothing(self):
        self.failing_package = "windows"
        code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 1, out + err)
        self.assertRegex(out, r"failed +windows-x64 +the windows build broke")
        self.assertIn("was not tagged", out + err)
        self.assertEqual(self.tagged(), [])
        self.assertFalse((self.release() / "SHA256SUMS").exists())

    def test_nothing_made_is_no_release(self):
        self.targets = ["ios", "macos"]
        code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 1, out + err)
        self.assertIn("nothing could be made here", out + err)
        self.assertEqual(self.tagged(), [])

    def test_a_tag_that_exists_stops_it_before_anything_is_built(self):
        self.tag_exists = True
        code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 1)
        self.assertIn("already exists here", out + err)
        self.assertEqual(self.packaged, [])

    def test_the_sums_are_signed_with_a_key_from_the_environment(self):
        with unittest.mock.patch.dict(os.environ, {"RMP_DEPLOY_SIGNING_KEY": self.KEY}):
            code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 0, out + err)
        sign = [c for c in self.calls if c[:4] == ["ssh-keygen", "-q", "-Y", "sign"]]
        self.assertEqual(len(sign), 1)
        self.assertEqual(sign[0][-3:], ["-n", "rmp-release", str(self.release() / "SHA256SUMS")])
        key = sign[0][sign[0].index("-f") + 1]
        self.assertEqual(self.seen_files[key], (0o600, self.KEY))
        self.assertFalse(Path(key).exists(), "the key outlived the run")
        self.assertNotIn("c2VjcmV0", self.everything_said(code, out, err))

    def test_the_sums_are_signed_with_the_key_in_a_file_where_it_is(self):
        mine = Path(self._tmp.name) / "id_release"
        mine.write_text(self.KEY)
        with unittest.mock.patch.dict(os.environ, RMP_DEPLOY_SIGNING_KEY=str(mine)):
            code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 0, out + err)
        self.assertIn(["ssh-keygen", "-q", "-Y", "sign", "-f", str(mine), "-n", "rmp-release",
                       str(self.release() / "SHA256SUMS")], self.calls)
        self.assertIn("  ok    build/deploy/v1.0.0/SHA256SUMS.sig\n", out)
        self.assertIn("  ssh-keygen -Y verify -f allowed_signers -I <you> -n rmp-release -s SHA256SUMS.sig < "
                      "SHA256SUMS\n", out)
        self.assertNotIn("is not signed", out)
        self.assertTrue(mine.exists(), "the author's own key was removed")
        self.calls = []
        self.tools.discard("ssh-keygen")
        with unittest.mock.patch.dict(os.environ, RMP_DEPLOY_SIGNING_KEY=str(mine)):
            code, out, err = self.deploy("1.0.1", "--local")
        self.assertEqual(code, 1)
        self.assertIn("RMP_DEPLOY_SIGNING_KEY is set, and ssh-keygen, which signs with it, is not installed (it "
                      "comes with OpenSSH)", out + err)
        self.assertEqual(self.tagged(), [])

    def test_only_what_names_a_file_is_one(self):
        there = Path(self._tmp.name) / "a key"
        there.write_text("")
        for value, path in ((str(there), there), (f" {there} ", there), (f"{there}x", None), ("", None),
                            (self._tmp.name, None), (self.KEY, None), ("A" * 5000, None), ("a\0b", None)):
            with self.subTest(value=value[:40]):
                self.assertEqual(rmp.names_a_file(value), path)

    def test_the_sums_are_of_the_files_and_not_of_themselves(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            (out / "folder").mkdir()
            for name in ("b.zip", "a.zip", "SHA256SUMS.sig"):
                (out / name).write_bytes(name.encode())
            sums = rmp.write_sums(out)
            self.assertEqual(sums, out / "SHA256SUMS")
            self.assertEqual(sums.read_bytes(), "".join(
                f"{hashlib.sha256(name.encode()).hexdigest()}  {name}\n" for name in ("a.zip", "b.zip")).encode())

    def test_where_a_release_goes_on_the_server(self):
        for path, folder in ((".", "v1"), ("./", "v1"), ("/", "/v1"), ("/srv/r", "/srv/r/v1"),
                             ("/srv/r//", "/srv/r/v1"), ("releases", "releases/v1")):
            with self.subTest(path=path):
                self.assertEqual(rmp.remote_folder(path, "v1"), folder)

    # --- [deploy] destinations and local_targets -----------------------------
    def pushed(self):
        return [c for c in self.calls if c[:2] == ["git", "push"]]

    def test_github_alone_makes_nothing_here_and_pushes(self):
        code, out, err = self.deploy("1.0.0")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(self.packaged, [])
        self.assertTrue([c for c in self.calls if "ls-remote" in c])
        self.assertEqual(self.pushed(), [["git", "push", "origin", "v1.0.0"]])
        self.assertEqual(self.tagged()[0][-1], "Release v1.0.0")
        self.assertTrue(out.endswith(
            "\npushed v1.0.0. CI builds every target and attaches them to the release.\n  gh run watch\n\n"
            "to undo, if you were quick enough:\n  git push --delete origin v1.0.0 && git tag -d v1.0.0\n"), out)

    def test_github_and_local_in_one_run(self):
        self.destinations = ["github", "local"]
        code, out, err = self.deploy("1.0.0")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(self.packaged, ["desktop", "windows"])
        self.assertEqual(self.tagged()[0][-1],
                         "Release v1.0.0, made here by rmp deploy (github, local)")
        self.assertGreater(self.calls.index(self.pushed()[0]), self.calls.index(self.tagged()[0]))
        self.assertIn("for github, local", out)
        self.assertIn("CI builds every target", out)

    def test_local_and_ssh_from_the_toml_with_no_ci(self):
        self.destinations = ["local", "ssh"]
        self.ssh.update({"host": "h.example", "path": "/srv/releases"})
        code, out, err = self.deploy("1.0.0")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(len([c for c in self.calls if c[0] == "rsync"]), 2)
        self.assertFalse([c for c in self.calls if "ls-remote" in c])
        self.assertEqual(self.pushed(), [])
        self.assertIn("nothing was pushed", out)

    def test_a_flag_is_the_one_destination_of_this_run(self):
        self.destinations = ["github", "ssh"]
        code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(self.pushed(), [])
        self.assertFalse([c for c in self.calls if c[0] in ("rsync", "sftp", "ssh-keyscan")])
        self.assertIn("for local", out)

    def test_github_is_checked_before_anything_is_built(self):
        self.destinations = ["github", "local"]
        self.remote_tag = True
        code, out, err = self.deploy("1.0.0")
        self.assertEqual(code, 1)
        self.assertIn("already on the remote", out + err)
        self.assertEqual(self.packaged, [])
        self.assertEqual(self.tagged(), [])

    def test_local_targets_say_what_is_made_here(self):
        self.local_targets = ["machine"]
        sdk = Path(self._tmp.name) / "sdk"
        sdk.mkdir()
        with unittest.mock.patch.dict(os.environ, {"EMSDK": str(sdk)}):
            code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(self.packaged, ["desktop"])
        for target, kind in (("windows-x64", "windows"), ("web", "web"), ("android", "android")):
            with self.subTest(target=target):
                self.assertRegex(out, rf'skipped {target} +not asked: \[deploy\] local_targets '
                                      rf'has no "{kind}"')

    def test_all_four_are_made_where_all_four_can_be(self):
        with unittest.mock.patch.dict(os.environ, EMSDK=self._tmp.name), \
                unittest.mock.patch.object(rmp, "android_missing", lambda: ""):
            code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(self.packaged, ["desktop", "windows", "web", "android"])
        self.assertIn("  made    web                    demo-web.zip\n"
                      "  made    android                demo-android.aab, demo-android.apk\n", out)

    def test_without_machine_only_the_others_are_made(self):
        self.local_targets = ["windows"]
        code, out, err = self.deploy("1.0.0", "--local")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(self.packaged, ["windows"])
        self.assertIn('  skipped linux-x64-glibc        not asked: [deploy] local_targets has no "machine"\n', out)

    def test_on_windows_windows_is_the_machine(self):
        self.local_targets = ["windows"]
        with unittest.mock.patch.object(rmp, "on_windows", lambda: True), \
                unittest.mock.patch.object(rmp, "host_target", lambda ctx: "windows-x64"):
            items, _ = rmp.local_plan(rmp.Ctx(self.game), ["windows-x64"], ["windows"])
        self.assertEqual([(i.target, i.args) for i in items], [("windows-x64", ["desktop"])])

    # --- --ssh -----------------------------------------------------------------
    # What every connection is opened with, word for word: ssh stops at an option it does
    # not know, and of one that is gone it says nothing, and trusts more than it should.
    OPTIONS = ("-o BatchMode=yes -o ConnectTimeout=20 -o ServerAliveInterval=15 -o ForwardAgent=no "
               "-o ForwardX11=no -o ClearAllForwardings=yes -o PasswordAuthentication=no "
               "-o KbdInteractiveAuthentication=no -o StrictHostKeyChecking=yes")

    def setUp_ssh(self, **values):
        self.ssh.update({"host": "h.example", "path": "/srv/releases", **values})

    def shell(self) -> str:
        """The ssh that the first rsync is told to open its connection with."""
        first = next(c for c in self.calls if c[0] == "rsync")
        return first[first.index("-e") + 1]

    def test_the_options_are_ones_ssh_takes_and_reads_as_they_are_meant(self):
        """Read by ssh itself, where there is one: -G prints what it would connect with."""
        if shutil.which("ssh") is None:
            self.skipTest("no ssh")
        with tempfile.TemporaryDirectory() as tmp:
            key, known = Path(tmp) / "key", Path(tmp) / "known"
            key.write_text("")
            got = subprocess.run(
                ["ssh", "-G", "-F", "none", *self.OPTIONS.split(), *self.with_key(key).split(),
                 *self.with_pin(known).split(), "deploy@h.example"], capture_output=True, text=True)
            self.assertEqual(got.returncode, 0, got.stderr)
            read = dict(line.split(" ", 1) for line in got.stdout.splitlines() if " " in line)
            self.assertLessEqual({
                "batchmode": "yes", "connecttimeout": "20", "serveraliveinterval": "15",
                "forwardagent": "no", "forwardx11": "no", "clearallforwardings": "yes",
                "passwordauthentication": "no", "kbdinteractiveauthentication": "no",
                "stricthostkeychecking": "true", "identityfile": str(key), "identitiesonly": "yes",
                "identityagent": "none", "userknownhostsfile": str(known),
                "globalknownhostsfile": str(known)}.items(), read.items())

    def with_key(self, key) -> str:
        return f"-i {key} -o IdentitiesOnly=yes -o IdentityAgent=none"

    def with_pin(self, known) -> str:
        return f"-o UserKnownHostsFile={known} -o GlobalKnownHostsFile={known}"

    def test_ssh_needs_a_host_before_anything_is_built(self):
        code, out, err = self.deploy("1.0.0", "--ssh")
        self.assertEqual(code, 1)
        self.assertIn("[deploy.ssh] host, and it is empty", out + err)
        self.assertEqual(self.packaged, [])

    def test_ssh_needs_its_tools_before_anything_is_built(self):
        self.setUp_ssh()
        self.tools.discard("rsync")
        code, out, err = self.deploy("1.0.0", "--ssh")
        self.assertEqual(code, 1)
        self.assertIn("needs rsync", out + err)
        self.assertEqual(self.packaged, [])

    def test_rsync_copies_the_files_then_the_sums_then_tags(self):
        self.setUp_ssh(port=2222)
        code, out, err = self.deploy("1.0.0", "--ssh")
        self.assertEqual(code, 0, out + err)
        rsync = [i for i, c in enumerate(self.calls) if c[0] == "rsync"]
        there = "deploy@h.example:/srv/releases/v1.0.0/"
        shell = f"ssh -p 2222 {self.OPTIONS}"
        self.assertEqual([self.calls[i] for i in rsync], [
            ["rsync", "-rt", "--chmod=D755,F644", "--delay-updates", "-e", shell,
             "--exclude=SHA256SUMS", "--", f"{self.release()}/", there],
            ["rsync", "-t", "--chmod=F644", "-e", shell, "--",
             str(self.release() / "SHA256SUMS"), there]])
        self.assertIn("== copying v1.0.0 to h.example ==\n"
                      "  note  [deploy.ssh] host_key is empty: the server has to be in your known_hosts "
                      "already. Pin it for a machine that has never connected (CI).\n"
                      f"  ok    {there}\n", out)
        self.assertGreater(self.calls.index(self.tagged()[0]), rsync[1], "tagged before it arrived")

    def test_the_key_from_the_environment_is_private_used_alone_and_gone(self):
        self.setUp_ssh()
        for value in (self.KEY, base64.b64encode(self.KEY.encode()).decode()):
            with self.subTest(base64=value != self.KEY):
                self.calls, self.seen_files = [], {}
                with unittest.mock.patch.dict(os.environ, {"RMP_DEPLOY_SSH_KEY": value}):
                    code, out, err = self.deploy(f"1.0.{len(value)}", "--ssh")
                self.assertEqual(code, 0, out + err)
                key = re.search(r"-i (\S+)", self.shell()).group(1)
                self.assertEqual(self.shell(), f"ssh -p 22 {self.OPTIONS} {self.with_key(key)}")
                self.assertEqual(self.seen_files[key], (0o600, self.KEY))
                self.assertFalse(Path(key).exists())
                self.assertNotIn("c2VjcmV0", self.everything_said(code, out, err))

    def test_a_key_file_is_used_where_it_is_and_the_key_itself_comes_first(self):
        self.setUp_ssh()
        mine = Path(self._tmp.name) / "id_deploy"
        with unittest.mock.patch.dict(os.environ, {"RMP_DEPLOY_SSH_KEY_FILE": str(mine)}):
            code, out, err = self.deploy("1.0.0", "--ssh")
            self.assertEqual(code, 1)
            self.assertIn(f"RMP_DEPLOY_SSH_KEY_FILE is {mine}, and there is no such file", out + err)
            self.assertFalse([c for c in self.calls if c[0] == "rsync"])
            mine.write_text(self.KEY)
            code, out, err = self.deploy("1.0.0", "--ssh")
            self.assertEqual(code, 0, out + err)
            self.assertEqual(self.shell(), f"ssh -p 22 {self.OPTIONS} {self.with_key(mine)}")
            self.assertTrue(mine.exists(), "the author's own key was removed")
            self.calls = []
            with unittest.mock.patch.dict(os.environ, {"RMP_DEPLOY_SSH_KEY": self.KEY}):
                code, out, err = self.deploy("1.0.1", "--ssh")
            self.assertEqual(code, 0, out + err)
            self.assertNotIn(str(mine), self.shell())
            self.assertEqual(self.shell().count("-i "), 1)

    def test_a_key_that_is_not_one_is_refused_without_its_value(self):
        self.setUp_ssh()
        with unittest.mock.patch.dict(os.environ, {"RMP_DEPLOY_SSH_KEY": "hunter2-not-a-key"}):
            code, out, err = self.deploy("1.0.0", "--ssh")
        self.assertEqual(code, 1)
        self.assertIn("neither a private key nor base64 of one", out + err)
        self.assertNotIn("hunter2", self.everything_said(code, out, err))
        self.assertEqual(self.tagged(), [])
        self.assertFalse([c for c in self.calls if c[0] == "rsync"])

    def test_the_pinned_host_key_is_the_only_one_trusted(self):
        self.setUp_ssh(host_key=self.PIN)
        good, other = "h.example ssh-ed25519 AAAAgood", "h.example ssh-rsa AAAAother"
        self.keyscan = f"# h.example:22 SSH-2.0\n{other}\n{good}\n"
        self.fingerprints = {good: self.PIN}
        code, out, err = self.deploy("1.0.0", "--ssh")
        self.assertEqual(code, 0, out + err)
        known = re.search(r"UserKnownHostsFile=(\S+)", self.shell()).group(1)
        self.assertEqual(self.shell(), f"ssh -p 22 {self.OPTIONS} {self.with_pin(known)}")
        self.assertEqual(self.seen_files[known][1], good + "\n")
        # Asked of the server at its port, with no name of it read as an option, and each
        # key it answers with weighed on its own.
        self.assertEqual(self.asked, [
            (["ssh-keyscan", "-T", "15", "-p", "22", "--", "h.example"], ""),
            (["ssh-keygen", "-l", "-f", "-"], other + "\n"), (["ssh-keygen", "-l", "-f", "-"], good + "\n")])
        self.assertNotIn("host_key is empty", out)
        # An address of IPv6 is in brackets for rsync and sftp, and in none for ssh-keyscan.
        self.setUp_ssh(host="[2001:db8::1]", host_key=self.PIN)
        self.asked = []
        code, out, err = self.deploy("1.0.1", "--ssh")
        self.assertEqual(code, 0, out + err)
        self.assertEqual(self.asked[0][0][-2:], ["--", "2001:db8::1"])

    def test_a_server_with_another_key_gets_nothing(self):
        self.setUp_ssh(host_key=self.PIN)
        self.keyscan = "h.example ssh-ed25519 AAAAimpostor\n"
        code, out, err = self.deploy("1.0.0", "--ssh")
        self.assertEqual(code, 1)
        self.assertIn(f"h.example did not answer with the key [deploy.ssh] host_key pins ({self.PIN}), so "
                      "nothing was sent: the server's key changed, or something stands between this machine "
                      "and it. Ask the server itself:\n  ssh-keyscan -p 22 h.example | ssh-keygen -lf -",
                      out + err)
        self.assertFalse([c for c in self.calls if c[0] in ("rsync", "sftp")])
        self.assertEqual(self.tagged(), [])

    def test_an_upload_that_fails_tags_nothing_and_leaves_no_key(self):
        self.setUp_ssh()
        self.fail_run = "rsync"
        with unittest.mock.patch.dict(os.environ, {"RMP_DEPLOY_SSH_KEY": self.KEY}):
            code, out, err = self.deploy("1.0.0", "--ssh")
        self.assertEqual(code, 1)
        self.assertEqual(self.tagged(), [])
        for path in self.seen_files:
            self.assertFalse(Path(path).exists(), path)

    def test_sftp_puts_each_file_under_a_part_name_and_the_sums_last(self):
        self.setUp_ssh(method="sftp", path=".", port=2200)
        code, out, err = self.deploy("1.0.0", "--ssh")
        self.assertEqual(code, 0, out + err)
        (sftp,) = [c for c in self.calls if c[0] == "sftp"]
        script = sftp[2]
        self.assertEqual(sftp, ["sftp", "-b", script, "-P", "2200", *self.OPTIONS.split(),
                                "deploy@h.example"])
        names = sorted(f.name for f in self.release().iterdir() if f.name != "SHA256SUMS")
        self.assertGreater(len(names), 1)
        self.assertEqual(self.seen_files[script][1].splitlines(), [
            f'lcd "{self.release()}"', "-mkdir v1.0.0",
            *(line for name in (*names, "SHA256SUMS") for line in (
                f"put {name} v1.0.0/{name}.part", f"-rm v1.0.0/{name}",
                f"rename v1.0.0/{name}.part v1.0.0/{name}"))])


class RiseOnPrivateRepoTest(unittest.TestCase):
    """[ci] riscv64 = "rise" on a private repository is said at `rmp deploy`,
    never refused: RISE lends its boards to open source, and
    a private game's job may wait a day before the cross build ships."""

    def test_a_github_remote_is_read_in_every_spelling_git_takes(self):
        for url, want in (
            ("https://github.com/omar/game.git", ("omar", "game")),
            ("https://github.com/omar/game", ("omar", "game")),
            ("https://github.com/omar/game/", ("omar", "game")),
            ("http://github.com/omar/game.git", ("omar", "game")),
            ("https://token@github.com/omar/game.git", ("omar", "game")),
            ("git@github.com:omar/game.git", ("omar", "game")),
            ("ssh://git@github.com/omar/my.game.git", ("omar", "my.game")),
            ("  https://github.com/omar/game.git\n", ("omar", "game")),
        ):
            with self.subTest(url=url):
                self.assertEqual(rmp.github_repo_of(url), want)
        for url in ("", "/tmp/origin.git", "file:///tmp/o.git", "https://gitlab.com/omar/game",
                    "https://github.com/omar", "https://github.com.evil/omar/game",
                    "git@gitlab.com:omar/game.git", "https://github.com/omar/game/tree/main"):
            with self.subTest(url=url):
                self.assertIsNone(rmp.github_repo_of(url))

    def fake_gh(self, tmp: Path, out: str, code: int = 0) -> str:
        gh = tmp / "gh"
        gh.write_text(f"#!/bin/sh\nprintf '%s\\n' '{out}'\nexit {code}\n")
        gh.chmod(0o755)
        return str(gh)

    def test_gh_says_first_when_it_can(self):
        never = lambda url: self.fail("asked the network although gh answered")
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(rmp.repo_visibility("o", "r", gh=self.fake_gh(Path(tmp), "true"),
                                                 fetch=never), "private")
            self.assertEqual(rmp.repo_visibility("o", "r", gh=self.fake_gh(Path(tmp), "false"),
                                                 fetch=never), "public")

    def test_a_gh_that_cannot_answer_falls_back_to_the_public_api(self):
        asked = []
        def fetch(url):
            asked.append(url)
            return 200, '{"private": false}'
        with tempfile.TemporaryDirectory() as tmp:
            for gh in (self.fake_gh(Path(tmp), "", 1), self.fake_gh(Path(tmp), "maybe"),
                       str(Path(tmp) / "no-such-gh"), ""):
                with self.subTest(gh=gh):
                    self.assertEqual(rmp.repo_visibility("o", "r", gh=gh, fetch=fetch), "public")
        self.assertEqual(asked[-1], "https://api.github.com/repos/o/r")

    def test_the_public_api_answers_or_nothing_is_said(self):
        for answer, want in (
            ((200, '{"private": false}'), "public"),
            ((200, '{"private": true}'), "private"),
            ((404, ""), "private"),
            ((403, ""), None),   # a rate limit says nothing about the repository
            ((500, ""), None),
            ((None, ""), None),  # no network
            ((200, "not json"), None),
            ((200, "[]"), None),
        ):
            with self.subTest(answer=answer):
                self.assertEqual(rmp.repo_visibility("o", "r", gh="", fetch=lambda u: answer),
                                 want)

    def test_only_rise_is_said_and_only_when_it_may_wait(self):
        for riscv64 in ("cross", "cloud-v", ""):
            for visibility in ("private", "public", None):
                with self.subTest(riscv64=riscv64, visibility=visibility):
                    self.assertIsNone(rmp.rise_on_private_warning(riscv64, visibility))
        self.assertIsNone(rmp.rise_on_private_warning("rise", "public"))
        self.assertEqual(rmp.rise_on_private_warning("rise", "private"), (
            '[ci] riscv64 = "rise", and this repository is private. RISE lends its\n'
            "  RISC-V boards to open source; its job may wait up to a day in GitHub's queue\n"
            "  before the cross build ships linux-riscv64-glibc instead. For a private game,\n"
            '  [ci] riscv64 = "cloud-v" (with Cloud-V\'s GitHub App) or "cross".'))
        self.assertEqual(rmp.rise_on_private_warning("rise", None), (
            '[ci] riscv64 = "rise", and whether this repository is public could not be\n'
            "  told (no gh, no network, or not GitHub). RISE lends its boards to open\n"
            '  source; a private game takes "cloud-v" or "cross".'))

    def test_deploy_asks_whose_repository_it_is_only_when_rise_is_asked_for(self):
        for board, origin, asked, visibility, said in (
                ("cross", "git@github.com:me/game.git", [], None, ""),
                ("rise", "git@github.com:me/game.git", [("me", "game")], "public", ""),
                ("rise", "git@github.com:me/game.git", [("me", "game")], "private", "private"),
                ("rise", "/srv/git/game.git", [], None, "could not be"), ("rise", "", [], None, "could not be")):
            looked, out = [], io.StringIO()
            answers = {"--print-ci": (0, f"targets=[]\nriscv64={board}\nriscv64_image=x\n"),
                       "remote get-url origin": (0, f"{origin}\n")}
            with self.subTest(board=board, origin=origin), recording(answers) as rec, \
                    unittest.mock.patch.object(rmp, "repo_visibility",
                                               lambda *who: looked.append(who) or visibility), \
                    contextlib.redirect_stdout(out):
                ctx = rmp.Ctx(REPO)
                rmp.deploy_riscv64_note(ctx)
                self.assertEqual(looked, asked)
                self.assertEqual([argv for argv, _ in rec.calls],
                                 [[ctx.python, "tools/configure.py", "--print-ci"]]
                                 + [["git", "remote", "get-url", "origin"]] * (board == "rise"))
                warning = rmp.rise_on_private_warning(board, visibility)
                self.assertEqual(out.getvalue(), f"  warning: {warning}\n" if said else "")
                self.assertIn(said, out.getvalue())
        # A project that cannot answer is not one that asked for a board.
        with recording({"--print-ci": (1, "")}) as rec, contextlib.redirect_stdout(io.StringIO()) as out:
            rmp.deploy_riscv64_note(rmp.Ctx(REPO))
        self.assertEqual((len(rec.calls), out.getvalue()), (1, ""))


class DeployAsksFirstTest(unittest.TestCase):
    """What `rmp deploy` makes sure of before it builds or tags anything, each question by
    itself: what it asks, and every answer that stops it, in the words it stops with."""

    def refusal(self, call, *args) -> str:
        with self.assertRaises(rmp.Refused) as caught:
            call(*args)
        return str(caught.exception)

    def test_the_tag_is_new_and_the_commit_is_already_on_origin(self):
        good = {"ls-remote": (2, ""), "--abbrev-ref": (0, "trunk\n"), "--verify": (0, "abc\n"),
                "rev-parse HEAD": (0, "abc\n"), "rev-parse origin/trunk": (0, "abc\n")}
        ctx = rmp.Ctx(REPO)
        with recording(good) as rec:
            self.assertIsNone(rmp.github_preflight(ctx, "v1.2.0"))
        self.assertEqual([argv for argv, _ in rec.calls], [
            ["git", "ls-remote", "--exit-code", "--tags", "origin", "v1.2.0"],
            ["git", "rev-parse", "--abbrev-ref", "HEAD"],
            ["git", "rev-parse", "-q", "--verify", "origin/trunk"],
            ["git", "rev-parse", "HEAD"], ["git", "rev-parse", "origin/trunk"]])
        for answer, says in (
                ({"ls-remote": (0, "abc refs/tags/v1.2.0")},
                 "v1.2.0 is already on the remote. Releases are not re-cut; bump the version."),
                ({"ls-remote": (128, " no route to host \n")},
                 "could not ask origin whether the tag exists:\nno route to host"),
                ({"--verify": (1, "")},
                 "origin/trunk does not exist. Push the branch first:\n  rmp push"),
                ({"rev-parse HEAD": (0, "def\n")},
                 "HEAD is not what origin/trunk points at (as of your last fetch).\n"
                 "  rmp push     # then try again")):
            with self.subTest(answer=answer), recording({**good, **answer}):
                self.assertEqual(self.refusal(rmp.github_preflight, ctx, "v1.2.0"), says)

    def test_the_tools_of_an_upload(self):
        for method, host_key, there, says in (
                ("rsync", "", "ssh rsync", None), ("sftp", "", "ssh sftp", None),
                ("rsync", "SHA256:x", "ssh rsync ssh-keyscan ssh-keygen", None),
                ("rsync", "", "ssh sftp", "rsync, which is"), ("sftp", "", "ssh rsync", "sftp, which is"),
                ("rsync", "SHA256:x", "rsync", "ssh, ssh-keyscan, ssh-keygen, which are")):
            with self.subTest(method=method, there=there), \
                    unittest.mock.patch.object(rmp.shutil, "which",
                                               lambda tool: tool if tool in there.split() else None):
                ssh = {"method": method, "host_key": host_key}
                if says is None:
                    self.assertIsNone(rmp.ssh_tools(ssh))
                else:
                    self.assertEqual(self.refusal(rmp.ssh_tools, ssh),
                                     f"rmp deploy --ssh needs {says} not installed: OpenSSH (and rsync, for "
                                     'method = "rsync"); on Windows, method = "sftp"')

    def test_a_key_is_written_as_ssh_reads_it_or_refused(self):
        key = "-----BEGIN OPENSSH PRIVATE KEY-----\nAAAA\n-----END OPENSSH PRIVATE KEY-----"
        encoded = base64.b64encode(f"{key}\n".encode()).decode()
        refused = ("RMP_X is set, and it holds neither a private key nor base64 of one: it has to be the "
                   "whole key file, from -----BEGIN to -----END. (Its value is not printed.)")
        for value, holds in ((key, key), (f"\n{key}\n\n", key), (key.replace("\n", "\r\n"), key),
                             (encoded, key), (f" {encoded[:20]}\n {encoded[20:]}\n", key), ("", None), (" \n", None),
                             (f"{encoded[:20]}!{encoded[20:]}", refused),
                             ("ssh-ed25519 AAAA me@here", refused), (encoded[:-3], refused),
                             (base64.b64encode(b"\xff\xfe").decode(), refused),
                             (key.replace("PRIVATE", "PUBLIC"), refused)):
            with self.subTest(value=value), tempfile.TemporaryDirectory() as tmp, \
                    unittest.mock.patch.dict(os.environ, RMP_X=value):
                folder = Path(tmp)
                if holds == refused:
                    self.assertEqual(self.refusal(rmp.key_from_environment, "RMP_X", folder), refused)
                elif holds is None:
                    self.assertIsNone(rmp.key_from_environment("RMP_X", folder))
                else:
                    path = rmp.key_from_environment("RMP_X", folder)
                    self.assertEqual(path, folder / "rmp_x")
                    self.assertEqual(path.read_bytes(), f"{key}\n".encode())
                    if os.name != "nt":
                        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
                    continue
                self.assertEqual(list(folder.iterdir()), [])

    def test_what_an_android_release_lacks_here(self):
        sdk = "no Android SDK: set ANDROID_HOME to it (Android Studio installs one)"
        java = "no Java: Gradle needs a JDK, 17 or newer"
        there = {name: "x" for name in rmp.ANDROID_SIGNING}
        first, second, *_ = rmp.ANDROID_SIGNING
        with tempfile.TemporaryDirectory() as tmp:
            for environ, on_path, says in (
                    ({}, "java", sdk), ({"ANDROID_HOME": f"{tmp}/gone"}, "java", sdk),
                    ({"ANDROID_HOME": tmp, **there}, "", java),
                    ({"ANDROID_HOME": tmp, "JAVA_HOME": "/jdk", **there}, "", ""),
                    ({"ANDROID_SDK_ROOT": tmp, **there}, "java", ""),
                    ({"ANDROID_HOME": tmp, **there, first: "", second: ""}, "java",
                     f"the upload key is not set: {first}, {second} (the four ANDROID_KEY* variables "
                     "`rmp package android` signs with)")):
                with self.subTest(environ=environ, on_path=on_path), \
                        unittest.mock.patch.dict(os.environ, environ, clear=True), \
                        unittest.mock.patch.object(rmp.shutil, "which",
                                                   lambda tool: tool if tool == on_path else None):
                    self.assertEqual(rmp.android_missing(), says)

    def test_upx_packs_what_the_toml_names(self):
        ctx, target = rmp.Ctx(REPO), "linux-x64-glibc"
        for answer, wanted in (((0, f'["web", "{target}"]\n'), True), ((0, '["web"]'), False), ((0, ""), False)):
            with self.subTest(answer=answer), recording({"--print-upx": answer}) as rec:
                self.assertIs(rmp.upx_wanted(ctx, target), wanted)
                self.assertEqual([argv for argv, _ in rec.calls],
                                 [[ctx.python, "tools/configure.py", "--print-upx"]])
        with recording({"--print-upx": (1, " [upx] enabled: what? \n")}):
            self.assertEqual(self.refusal(rmp.upx_wanted, ctx, target),
                             "tools/configure.py --print-upx failed, so [upx] enabled could not be read:\n"
                             "[upx] enabled: what?")
        with recording({"--print-upx": (0, "{")}):
            self.assertTrue(self.refusal(rmp.upx_wanted, ctx, target).startswith(
                "tools/configure.py --print-upx did not print a list: Expecting property name"))


class OnWindowsAloneTest(unittest.TestCase):
    """What rmp asks of Windows itself -- Git's bash, and the registry, where the user's PATH
    is -- with each stood in for, so that it is held to it from anywhere. A mistake in these
    would cost somebody their PATH."""

    def refusal(self, call, *args) -> str:
        with self.assertRaises(rmp.Refused) as caught:
            call(*args)
        return str(caught.exception)

    def test_the_bash_is_gits_and_never_the_wsl_launcher(self):
        with tempfile.TemporaryDirectory() as tmp:
            git = Path(tmp).resolve() / "Git"
            said = subprocess.CompletedProcess([], 0, f"{git / 'mingw64/libexec/git-core'}\n", "")
            for there, on_path, bash in (
                    (("usr/bin", "bin"), "C:\\msys64\\bash.exe", git / "bin" / "bash.exe"),
                    (("usr/bin",), "C:\\msys64\\bash.exe", git / "usr" / "bin" / "bash.exe"),
                    ((), "C:\\msys64\\bash.exe", "C:\\msys64\\bash.exe"),
                    ((), "C:\\Windows\\System32\\bash.exe", None), ((), None, None)):
                shutil.rmtree(git, ignore_errors=True)
                for folder in there:
                    (git / folder).mkdir(parents=True)
                    (git / folder / "bash.exe").write_text("")
                with self.subTest(there=there, on_path=on_path), windows(), \
                        unittest.mock.patch.object(rmp, "Path", type(git)), \
                        unittest.mock.patch.object(rmp.os, "name", "nt"), \
                        unittest.mock.patch.object(rmp.subprocess, "run", return_value=said) as run, \
                        unittest.mock.patch.object(rmp.shutil, "which",
                                                   {"git": "git.exe", "bash": on_path}.get):
                    if bash:
                        self.assertEqual(rmp.find_bash(), str(bash))
                    else:
                        self.assertEqual(self.refusal(rmp.find_bash),
                                         "this needs bash: install Git for Windows, which brings one")
                    run.assert_called_once_with(["git.exe", "--exec-path"], capture_output=True, text=True)
            # Without Git, the one on PATH; and off Windows, that one or its name.
            with windows(), unittest.mock.patch.object(rmp.os, "name", "nt"), \
                    unittest.mock.patch.object(rmp.shutil, "which", {"bash": "D:\\bash.exe"}.get):
                self.assertEqual(rmp.find_bash(), "D:\\bash.exe")
        for on_path in ("/bin/bash", None):
            with windows(False), unittest.mock.patch.object(rmp.shutil, "which", {"bash": on_path}.get):
                self.assertEqual(rmp.find_bash(), on_path or "bash")

    def test_msys2_and_cygwin_are_windows_too(self):
        """Their Python says it is another system, and what is built there is an .exe."""
        for system, yes in (("MSYS_NT-10.0-22631", True), ("MINGW64_NT-10.0-22631", True),
                            ("CYGWIN_NT-10.0-22631", True), ("Linux", False), ("Darwin", False)):
            with self.subTest(system=system), unittest.mock.patch.object(rmp.os, "name", "posix"), \
                    unittest.mock.patch.object(rmp.platform, "system", lambda: system):
                self.assertIs(rmp.on_windows(), yes)
        with unittest.mock.patch.object(rmp.os, "name", "nt"), \
                unittest.mock.patch.object(rmp.platform, "system", lambda: "Windows"):
            self.assertIs(rmp.on_windows(), True)

    def test_the_users_path_is_read_and_written_where_windows_keeps_it(self):
        winreg = unittest.mock.MagicMock(HKEY_CURRENT_USER="HKCU", KEY_SET_VALUE="write", REG_EXPAND_SZ=2)
        winreg.OpenKey.return_value.__enter__.return_value = "the key"
        with unittest.mock.patch.object(rmp, "windows_registry", lambda: winreg):
            winreg.QueryValueEx.return_value = ("%USERPROFILE%\\bin", 1)
            self.assertEqual(rmp.user_path_read(), ("%USERPROFILE%\\bin", 1))
            winreg.OpenKey.assert_called_once_with("HKCU", "Environment")
            winreg.QueryValueEx.assert_called_once_with("the key", "Path")
            winreg.SetValueEx.assert_not_called()
            # A user with no PATH of their own yet: one whose %VARIABLES% are read.
            winreg.QueryValueEx.side_effect = FileNotFoundError
            self.assertEqual(rmp.user_path_read(), ("", 2))
            winreg.OpenKey.reset_mock()
            rmp.user_path_write("C:\\a;C:\\b", 2)
            winreg.OpenKey.assert_called_once_with("HKCU", "Environment", 0, "write")
            winreg.SetValueEx.assert_called_once_with("the key", "Path", 0, 2, "C:\\a;C:\\b")
            winreg.OpenKey.side_effect = PermissionError("denied")
            self.assertEqual(self.refusal(rmp.user_path_read),
                             "could not read the user PATH from the registry: denied")
            self.assertEqual(self.refusal(rmp.user_path_write, "C:\\a", 2),
                             "could not write the user PATH to the registry: denied")
        if os.name != "nt":
            self.assertEqual(self.refusal(rmp.windows_registry), (
                "this Python cannot reach the Windows registry -- it is MSYS2's or Cygwin's. Run rmp.cmd "
                "install from PowerShell or cmd, with a Windows Python (py -3)."))

    def test_every_window_is_told_that_the_environment_changed(self):
        import ctypes
        with unittest.mock.patch.object(ctypes, "windll", create=True) as windll, \
                unittest.mock.patch.object(ctypes, "byref", lambda result: ("by", type(result))):
            rmp.broadcast_environment()
        # HWND_BROADCAST, WM_SETTINGCHANGE, SMTO_ABORTIFHUNG, and five seconds at most.
        windll.user32.SendMessageTimeoutW.assert_called_once_with(
            0xFFFF, 0x001A, 0, "Environment", 0x0002, 5000, ("by", ctypes.c_size_t))


@unittest.skipIf(os.name == "nt", "the programs it makes up are a line of sh")
class OtherProgramsTest(unittest.TestCase):
    """What rmp asks of other programs, and of GitHub, each question by itself and of one
    made up here: what it does with the answer, and what it says when there is no such
    program, when it does not answer, and when it answers nothing."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.tools = self.root / "bin"
        self.tools.mkdir()
        path = unittest.mock.patch.dict(os.environ, PATH=f"{self.tools}{os.pathsep}{os.environ['PATH']}")
        path.start()
        self.addCleanup(path.stop)

    def program(self, name: str, body: str) -> str:
        path = self.tools / name
        path.write_text(f"#!/bin/sh\n{body}\n")
        path.chmod(0o755)
        return str(path)

    def refusal(self, call, *args) -> str:
        with self.assertRaises(rmp.Refused) as caught:
            call(*args)
        return str(caught.exception)

    def test_the_one_door_every_program_is_started_through(self):
        """Every other test here stands in for it, and this one goes through it."""
        says = self.program("says", 'echo "$PWD, $1, $RMP_X"; echo err >&2; exit "${2:-0}"')
        self.program("mute", 'exit "${1:-0}"')
        ctx, inside = rmp.Ctx(self.root), self.root / "in"
        inside.mkdir()
        done = ctx.run([Path(says), 1], env={"RMP_X": "set"}, capture=True)
        self.assertEqual((done.returncode, done.stdout, done.stderr), (0, f"{self.root}, 1, set\n", "err\n"))
        self.assertEqual(ctx.run(["says", "a"], cwd=inside, capture="log").stdout, f"{inside}, a, \nerr\n")
        self.assertIsNone(ctx.run(["mute"]).stdout)  # it went to the terminal
        # A failure is let by where somebody said so, and stops everything anywhere else.
        self.assertEqual(ctx.run(["mute", "3"], check=False).returncode, 3)
        self.assertEqual(self.refusal(ctx.run, ["mute", "1"]), "`mute 1` failed (exit 1)")
        with contextlib.redirect_stdout(io.StringIO()) as out, self.assertRaises(rmp.Refused) as caught:
            ctx.run(["says", "a", "2"], capture=True)
        self.assertEqual(str(caught.exception), "`says a 2` failed (exit 2)")
        self.assertEqual(out.getvalue(), f"{self.root}, a, \nerr\n")
        self.assertEqual(self.refusal(ctx.run, ["rmp-no-such", "x"]),
                         "rmp-no-such is not installed, or not on PATH")

    def test_the_first_thing_a_tool_says_of_itself(self):
        for name, body, said in (
                ("gcc", "echo; echo '  gcc 15.1  '; echo more", "gcc 15.1"), ("mute", ":", None),
                ("java", "echo 'Picked up JAVA_TOOL_OPTIONS: -x' >&2; echo openjdk 21 >&2", "openjdk 21"),
                ("broken", "echo nope; exit 1", None), ("cl", "echo Compiler 19 >&2; exit 2", "Compiler 19"),
                ("fits", f"echo {'a' * 72}", "a" * 72), ("long", f"echo {'a' * 73}", "a" * 69 + "..."),
                ("reads", "cat; echo it did not wait", "it did not wait"), ("bytes", "printf 'v\\3771\\n'", "v\ufffd1")):
            with self.subTest(name=name):
                self.assertEqual(rmp.tool_version([self.program(name, body)]), said)
        self.assertIsNone(rmp.tool_version(["rmp-no-such"]))
        with unittest.mock.patch.object(rmp.subprocess, "run",
                                        side_effect=subprocess.TimeoutExpired("slow", 20)) as run:
            self.assertIsNone(rmp.tool_version(["slow"]))
            self.assertEqual(run.call_args.kwargs["timeout"], 20)

    def test_fmt_writes_and_fmt_check_only_says(self):
        """Told apart by what is in the files afterwards: a check that wrote would pass."""
        self.program("clang-format", 'if [ "$1" = -i ]; then shift; echo "$#" >> asked; for f in "$@"; do '
                                     'echo formatted > "$f"; done; else echo formatted; fi')
        ctx, files = rmp.Ctx(self.root), [self.root / f"{n:03}.cpp" for n in range(101)]
        for n, path in enumerate(files):
            path.write_text("by hand\n" if n in (3, 100) else "formatted\n")
        with unittest.mock.patch.object(rmp, "our_sources", lambda _: files):
            for check in (lambda: rmp.fmt(ctx, check=True), lambda: rmp.run_step(ctx, ("fmt-check",))):
                with contextlib.redirect_stdout(io.StringIO()) as out:
                    self.assertEqual(self.refusal(check), "run `rmp fmt` and commit the result")
                self.assertEqual(out.getvalue(), "  unformatted  003.cpp\n  unformatted  100.cpp\n")
                self.assertEqual(files[3].read_text(), "by hand\n")
            with contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(rmp.fmt(ctx, check=False), rmp.OK)
                self.assertEqual(rmp.fmt(ctx, check=True), rmp.OK)
            self.assertEqual(out.getvalue(), "formatted 101 files\n  ok    every file is formatted\n")
            # A hundred at a time: a command line has an end, and Windows' is near.
            self.assertEqual((self.root / "asked").read_text(), "100\n1\n")
            with unittest.mock.patch.object(rmp.shutil, "which", lambda name: None):
                self.assertEqual(self.refusal(rmp.fmt, ctx, True), "clang-format is not installed (the version "
                                 "pinned in thirdparty/FROZEN_VERSIONS.md)")

    def test_what_a_tool_says_for_the_report_or_why_it_says_nothing(self):
        self.program("says", "echo out; echo err >&2; exit 3")
        self.program("mute", ":")
        self.program("reads", "cat")
        self.assertEqual(rmp.command_output(["says"]), "out\nerr")
        self.assertEqual(rmp.command_output(["mute"]), "(mute printed nothing)")
        # Nothing to read: not what somebody types at the terminal.
        self.assertEqual(rmp.command_output(["reads"]), "(reads printed nothing)")
        self.assertEqual(rmp.command_output(["rmp-no-such"]), "(rmp-no-such is not installed)")
        self.program("bytes", "printf 'v\\3771\\n'")
        self.assertEqual(rmp.command_output(["bytes"]), "v\ufffd1")
        release = self.root / "os-release"
        for text, named in (('ID=x\nPRETTY_NAME="Arch = \u00e1rbol"\n', "Arch = \u00e1rbol"), ("ID=x\n", None),
                            (None, None)):
            with self.subTest(text=text), unittest.mock.patch.object(
                    rmp, "Path", lambda path: {"/etc/os-release": release}[path]):
                release.unlink(missing_ok=True)
                if text is not None:
                    release.write_text(text, encoding="utf-8")
                self.assertEqual(rmp.os_release(), named or "(no /etc/os-release)")
        for error in (subprocess.TimeoutExpired("says", 30), OSError("no more processes")):
            with unittest.mock.patch.object(rmp.subprocess, "run", side_effect=error) as run:
                self.assertEqual(rmp.command_output(["says"]), f"(says did not answer: {error})")
                self.assertEqual(run.call_args.kwargs["timeout"], 30)

    def test_what_deploy_reads_of_a_tool_and_a_refusal_without_it(self):
        self.program("upper", "tr a-z A-Z; exit 4")
        got = rmp.capture(["upper"], stdin="a key\n")
        self.assertEqual((got.returncode, got.stdout), (4, "A KEY\n"))
        self.assertEqual(rmp.capture(["upper"]).stdout, "")
        self.assertEqual(self.refusal(rmp.capture, ["rmp-no-such"]),
                         "rmp-no-such is not installed, or not on PATH")
        with unittest.mock.patch.object(rmp.subprocess, "run",
                                        side_effect=subprocess.TimeoutExpired("x", 60)) as run:
            self.assertEqual(self.refusal(rmp.capture, ["ssh-keyscan", "h"]),
                             "ssh-keyscan did not answer in a minute")
            self.assertEqual(run.call_args.kwargs["timeout"], 60)

    def test_a_game_is_shown_as_it_talks_and_kept(self):
        game = self.program("game", 'printf "one\\n\\377two\\n"; echo err >&2; echo "$1, $RMP_X, $(pwd)"; exit 5')
        ctx, kept, out = rmp.Ctx(self.root), self.root / "build" / "perf" / "log.txt", io.StringIO()
        with contextlib.redirect_stdout(out):
            done = rmp.tee_run(ctx, [Path(game), "arg"], {"RMP_X": "set"}, kept)
        said = f"one\n\ufffdtwo\nerr\narg, set, {self.root}\n"
        self.assertEqual(out.getvalue(), said)
        self.assertEqual(kept.read_text(encoding="utf-8"), said)
        self.assertEqual(done.returncode, 5)
        self.assertEqual(done.use is not None, hasattr(os, "wait4"))
        self.assertEqual(self.refusal(rmp.tee_run, ctx, ["/no/such"], None, kept),
                         "/no/such is not installed, or not on PATH")

    def test_github_is_asked_with_no_token_and_no_answer_is_said_as_one(self):
        import urllib.error
        where = "https://api.github.com/repos/o/r"
        answer = unittest.mock.MagicMock(status=200)
        answer.__enter__.return_value = answer
        answer.read.return_value = b'{"a": "\xff"}'
        with unittest.mock.patch("urllib.request.urlopen", return_value=answer) as asked:
            self.assertEqual(rmp._github_status(where), (200, '{"a": "\ufffd"}'))
            (request,), how = asked.call_args
            self.assertEqual((request.full_url, dict(request.header_items()), how), (
                where, {"Accept": "application/vnd.github+json", "User-agent": "rmp"}, {"timeout": 10}))
        for error, want in ((urllib.error.HTTPError(where, 404, "Not Found", {}, None), (404, "")),
                            (urllib.error.URLError("no network"), (None, "")),
                            (TimeoutError(), (None, "")), (ValueError("not a URL"), (None, ""))):
            with self.subTest(error=error), \
                    unittest.mock.patch("urllib.request.urlopen", side_effect=error):
                self.assertEqual(rmp._github_status(where), want)

    def test_whose_repository_it_is_is_asked_of_gh_and_then_of_anybody(self):
        def asked_of_all(url):
            asked.append(url)
            return 200, '{"private": false}'

        for says, answer, others in (
                ('test "$*" = "api repos/me/game --jq .private" && echo true', "private", 0),
                ("echo false", "public", 0), ("echo true; exit 1", "public", 1), ("echo null", "public", 1),
                ("cat; echo true", "private", 0)):
            asked = []
            self.program("gh", says)
            with self.subTest(says=says), unittest.mock.patch.object(rmp, "_github_status", asked_of_all):
                self.assertEqual(rmp.repo_visibility("me", "game"), answer)
                self.assertEqual(asked, ["https://api.github.com/repos/me/game"] * others)
        asked = []
        with unittest.mock.patch.object(rmp, "_github_status", asked_of_all), \
                unittest.mock.patch.object(rmp.subprocess, "run",
                                           side_effect=subprocess.TimeoutExpired("gh", 15)) as run:
            self.assertEqual(rmp.repo_visibility("me", "game"), "public")
            self.assertEqual((run.call_args.kwargs["timeout"], len(asked)), (15, 1))

    def test_the_clang_cl_on_path_or_the_newest_there_is(self):
        self.program("clang-cl", 'echo "Ubuntu clang version 23.1.8 (1ubuntu1)"; echo "Target: 7"')
        self.assertEqual(rmp.clang_cl_major(), 23)
        self.program("clang-cl", "echo a fork, version 12")
        self.assertEqual(rmp.clang_cl_major(), 0)
        there = [Path(f"/usr/lib/llvm-{n}/bin/clang-cl") for n in (9, 21, 18)]
        answered = subprocess.CompletedProcess([], 0, "clang version 21.1.0\n", "")
        with unittest.mock.patch.object(rmp.shutil, "which", lambda name: None), \
                unittest.mock.patch.object(rmp.Path, "glob", autospec=True,
                                           side_effect=lambda where, what: list(there)) as looked, \
                unittest.mock.patch.object(rmp.subprocess, "run", return_value=answered) as run:
            self.assertEqual(rmp.clang_cl_major(), 21)
            self.assertEqual(looked.call_args.args, (Path("/usr/lib"), "llvm-*/bin/clang-cl"))
            self.assertEqual(run.call_args.args, (["/usr/lib/llvm-21/bin/clang-cl", "--version"],))
            there.clear()
            self.assertEqual(self.refusal(rmp.clang_cl_major),
                             "clang-cl is not installed: it comes with LLVM (Debian and Ubuntu: the clang "
                             "and lld packages); the build image has it")

    def test_a_ci_job_is_its_script_with_what_follows_it(self):
        fake_project(self.root / "p", framework=True)
        folder = self.root / "p" / "tools" / "ci"
        folder.mkdir()
        for name in ("lint.sh", "native.ps1", "lib.sh", "lib.ps1", "stages.sh", "bsd_vm.sh", "notes.txt"):
            (folder / name).write_text("")
        for argv in (["ci"], ["ci", "list"]):
            self.assertEqual(call(argv, cwd=self.root / "p")[:2], (0, "lint\nnative\n"))
        self.program("pwsh", ":")
        for argv, ran in ((["lint", "unit", "a b"], ["tools/ci/lint.sh", "unit", "a b"]),
                          (["native", "x64"], [str(self.tools / "pwsh"), "-NoProfile", "-NonInteractive",
                                               "-File", "tools/ci/native.ps1", "x64"])):
            with self.subTest(argv=argv), recording({"tools/ci/": (6, "")}) as rec:
                self.assertEqual(call(["ci", *argv], cwd=self.root / "p")[0], 6)
                self.assertEqual([c[-len(ran):] for c, _ in rec.calls], [ran])
        code, out, _ = call(["ci", "nope"], cwd=self.root / "p")
        self.assertEqual((code, out), (1, "FAIL: no CI job called 'nope'. These exist:\n  lint\n  native\n"))

    def test_the_frameworks_own_configure_is_the_one_loaded(self):
        tools = self.root / "tools"
        tools.mkdir()
        (tools / "beside.py").write_text("WHAT = 'the one beside it'\n")
        (tools / "configure.py").write_text("import beside\nWHAT = beside.WHAT\n")
        before = list(sys.path)
        self.addCleanup(sys.modules.pop, "beside", None)
        self.assertEqual(rmp.load_configure(self.root).WHAT, "the one beside it")
        self.assertEqual(sys.path, before)
        (tools / "configure.py").write_text("raise ValueError('broken')\n")
        with self.assertRaisesRegex(ValueError, "broken"):
            rmp.load_configure(self.root)
        self.assertEqual(sys.path, before)

    def test_a_package_made_here_says_which_glibc_it_asks_for(self):
        def note(target, have="glibc 2.41", floor="2.28"):
            answer = {"side_effect": have} if isinstance(have, Exception) else {"return_value": have}
            with unittest.mock.patch.object(rmp.os, "confstr", create=True, **answer) as asked:
                said = rmp.glibc_note(target, {"config": {"linux": {"glibc": floor}}})
                for asking in asked.call_args_list:
                    self.assertEqual(asking.args, ("CS_GNU_LIBC_VERSION",))
            return said
        for target in ("linux-x64-glibc", "linux-arm64-glibc"):
            self.assertEqual(note(target), f"{target} starts where glibc is 2.28 or newer ([linux] glibc)")
        # What no floor reaches: DRM's and RISC-V's compiler, and the .toml that asks for none.
        for target, floor in (("linux-x64-glibc-drm", "2.28"), ("linux-riscv64-glibc", "2.28"),
                              ("linux-x64-glibc", "")):
            self.assertEqual(note(target, floor=floor), f"{target} was built against this machine's glibc "
                             "2.41: it starts where glibc is 2.41 or newer")
        for quiet in (note("linux-x64-musl"), note("windows-x64"), note("linux-x64-glibc", "", ""),
                      note("linux-x64-glibc", ValueError(), ""), note("linux-x64-glibc-drm", OSError())):
            self.assertEqual(quiet, "")


class DeployTest(unittest.TestCase):
    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("git not installed")
        self._tmp = tempfile.TemporaryDirectory()
        self.repo = GitRepo(Path(self._tmp.name))

    def tearDown(self):
        self._tmp.cleanup()

    def tags(self):
        return self.repo.git("tag").stdout.split()

    def test_the_happy_path_tags_pushes_and_asks_configure_first(self):
        got = self.repo.rmp("deploy", "1.2.0")
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertEqual(self.tags(), ["v1.2.0"])
        self.assertEqual(self.repo.git("cat-file", "-t", "v1.2.0").stdout.strip(), "tag")
        self.assertIn("Release v1.2.0", self.repo.git("tag", "-n1").stdout)
        remote = subprocess.run(["git", "ls-remote", "--tags", str(self.repo.origin)],
                                capture_output=True, text=True).stdout
        self.assertIn("refs/tags/v1.2.0", remote)
        calls = [json.loads(l) for l in (self.repo.root / "tools" / "calls.json")
                 .read_text().splitlines()]
        gate = [c for c in calls if "--strict-release" in c["argv"]]
        self.assertEqual(len(gate), 1)
        self.assertEqual((gate[0]["type"], gate[0]["ref"]), ("tag", "v1.2.0"))

    def test_a_board_that_may_never_come_is_said_and_it_still_ships(self):
        # A local origin: not GitHub, so nothing can be told (RiseOnPrivateRepoTest)
        # and it is said.
        got = self.repo.rmp("deploy", "1.0.0", env={"FAKE_RISCV64": "rise"})
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertIn('warning: [ci] riscv64 = "rise", and whether this repository is '
                      "public could not be", got.stdout)
        self.assertEqual(self.tags(), ["v1.0.0"])
        got = self.repo.rmp("deploy", "1.0.1", env={"FAKE_RISCV64": "cross"})
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertNotIn("riscv64", got.stdout)

    def test_the_framework_tags_its_demo_without_the_placeholder_check(self):
        (self.repo.root / rmp.FRAMEWORK_MARKER).parent.mkdir(exist_ok=True)
        (self.repo.root / rmp.FRAMEWORK_MARKER).write_text("")
        self.repo.git("add", "-A")
        self.repo.git("commit", "-q", "-m", "the framework")
        self.repo.git("push", "-q")
        got = self.repo.rmp("deploy", "1.3.0")
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        calls = [json.loads(l) for l in (self.repo.root / "tools" / "calls.json")
                 .read_text().splitlines()]
        gate = [c for c in calls if "--print-config" in c["argv"]]
        self.assertEqual(len(gate), 1)
        self.assertNotIn("--strict-release", gate[0]["argv"])
        self.assertEqual((gate[0]["type"], gate[0]["ref"]), ("tag", "v1.3.0"))

    def test_a_leading_v_is_the_same_version(self):
        self.assertEqual(self.repo.rmp("deploy", "v1.2.0").returncode, 0)
        self.assertEqual(self.tags(), ["v1.2.0"])

    def test_uncommitted_changes_are_refused(self):
        (self.repo.root / rmp.TOML).write_text("[project]\nname = \"changed\"\n")
        got = self.repo.rmp("deploy", "1.0.0")
        self.assertEqual(got.returncode, 1)
        self.assertIn("uncommitted", got.stdout)
        self.assertEqual(self.tags(), [])
        self.repo.git("add", "-A")
        got = self.repo.rmp("deploy", "1.0.0")   # staged counts too
        self.assertEqual(got.returncode, 1)
        self.assertEqual(self.tags(), [])

    def test_an_untracked_file_is_allowed(self):
        (self.repo.root / "notes.txt").write_text("x")
        self.assertEqual(self.repo.rmp("deploy", "1.0.0").returncode, 0)

    def test_a_version_typed_in_bytes_that_are_not_utf8_is_said_not_a_traceback(self):
        """Found by tests/rmp_property_test.py: Python reads a byte that is not
        UTF-8 in argv as a lone surrogate, and stdout on a UTF-8 terminal
        (en_US.UTF-8, es_ES.UTF-8: not C.UTF-8, where Python picks
        surrogateescape) is strict -- so the FAIL that named the tag raised
        UnicodeEncodeError instead. PYTHONIOENCODING makes that terminal here,
        on any machine. The byte is said back as an escape, and the exit is 1."""
        tag = b"v\xff1.0"
        subprocess.run(["git", "tag", tag], cwd=self.repo.root, env=self.repo.env, check=True)
        got = subprocess.run([sys.executable, str(RMP_PY), "deploy", b"\xff1.0"],
                             cwd=self.repo.root,
                             env=dict(self.repo.env, PYTHONIOENCODING="utf-8:strict"),
                             capture_output=True)
        self.assertNotIn(b"Traceback", got.stderr, got.stderr.decode(errors="replace"))
        self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
        self.assertIn(b"FAIL: the tag v\\udcff1.0 already exists here", got.stdout)

    def test_a_tag_that_exists_here_or_there_is_refused(self):
        self.repo.git("tag", "v2.0.0")
        got = self.repo.rmp("deploy", "2.0.0")
        self.assertEqual(got.returncode, 1)
        self.assertIn("already exists here", got.stdout)
        self.repo.git("push", "-q", "origin", "v2.0.0")
        self.repo.git("tag", "-d", "v2.0.0")
        got = self.repo.rmp("deploy", "2.0.0")
        self.assertEqual(got.returncode, 1)
        self.assertIn("already on the remote", got.stdout)

    def test_an_unreachable_origin_is_refused_not_ignored(self):
        self.repo.git("remote", "set-url", "origin", str(self.repo.root / "nowhere.git"))
        got = self.repo.rmp("deploy", "1.0.0")
        self.assertEqual(got.returncode, 1)
        self.assertIn("could not ask origin", got.stdout)
        self.assertEqual(self.tags(), [])

    def test_head_ahead_of_origin_is_refused(self):
        (self.repo.root / "x.txt").write_text("x")
        self.repo.git("add", "-A")
        self.repo.git("commit", "-q", "-m", "local only")
        got = self.repo.rmp("deploy", "1.0.0")
        self.assertEqual(got.returncode, 1)
        self.assertIn("HEAD is not what origin/main points at", got.stdout)

    def test_a_branch_never_pushed_is_refused(self):
        self.repo.git("checkout", "-q", "-b", "feature")
        got = self.repo.rmp("deploy", "1.0.0")
        self.assertEqual(got.returncode, 1)
        self.assertIn("origin/feature does not exist", got.stdout)

    def test_a_failing_gate_makes_no_tag(self):
        got = self.repo.rmp("deploy", "1.0.0", env={"FAKE_CONFIGURE_EXIT": "1"})
        self.assertEqual(got.returncode, 1)
        self.assertEqual(self.tags(), [])


class PushTest(unittest.TestCase):
    """Refused while any CI run is live, because pushing cancels it."""

    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("git not installed")
        self._tmp = tempfile.TemporaryDirectory()
        tmp = Path(self._tmp.name)
        self.repo = GitRepo(tmp)
        self.bin = tmp / "bin"
        self.bin.mkdir()
        (self.repo.root / "x.txt").write_text("x")
        self.repo.git("add", "-A")
        self.repo.git("commit", "-q", "-m", "second")

    def tearDown(self):
        self._tmp.cleanup()

    def fake_gh(self, runs=None, exit_code=0):
        log = self.bin / "gh.log"
        script = self.bin / "gh"
        script.write_text("#!/bin/sh\n"
                          f"echo \"$@\" >> '{log}'\n"
                          f"cat <<'JSON'\n{json.dumps(runs or [])}\nJSON\n"
                          f"exit {exit_code}\n")
        script.chmod(0o755)
        return log

    def push(self, *args, gh=True):
        if gh:
            # The fake first, so it shadows a real gh.
            path = str(self.bin) + os.pathsep + os.environ["PATH"]
        else:
            # Only git, so there is no gh to find at all.
            only_git = self.bin.parent / "only_git"
            only_git.mkdir(exist_ok=True)
            if not (only_git / "git").exists():
                (only_git / "git").symlink_to(shutil.which("git"))
            path = str(only_git)
        return self.repo.rmp("push", *args, env={"PATH": path})

    def pushed(self):
        local = self.repo.git("rev-parse", "HEAD").stdout.strip()
        remote = subprocess.run(["git", "--git-dir", str(self.repo.origin), "rev-parse", "main"],
                                capture_output=True, text=True).stdout.strip()
        return local == remote

    def test_every_live_status_refuses(self):
        for status in ("queued", "in_progress", "waiting", "pending", "requested"):
            with self.subTest(status=status):
                self.fake_gh([{"databaseId": 42, "status": status, "event": "push"}])
                got = self.push()
                self.assertEqual(got.returncode, 1)
                self.assertIn("42", got.stdout)
                self.assertIn("rmp push force", got.stdout)
                self.assertFalse(self.pushed())

    def test_completed_runs_push(self):
        log = self.fake_gh([{"databaseId": 1, "status": "completed", "event": "push"}])
        got = self.push()
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertTrue(self.pushed())
        self.assertIn("--workflow ci.yml", log.read_text())

    def test_force_never_asks(self):
        log = self.fake_gh([{"databaseId": 1, "status": "in_progress", "event": "push"}])
        self.assertEqual(self.push("force").returncode, 0)
        self.assertTrue(self.pushed())
        self.assertFalse(log.exists())

    def test_without_gh_it_pushes_and_says_so(self):
        got = self.push(gh=False)
        self.assertEqual(got.returncode, 0)
        self.assertIn("gh is not installed", got.stdout)
        self.assertTrue(self.pushed())

    def test_gh_answering_json_that_is_no_list_of_runs_pushes_with_a_warning(self):
        """Found by tests/rmp_property_test.py: an answer that IS JSON but not
        a list of runs -- a number in it, an object -- was an AttributeError
        out of `r.get`. It is the same case as an answer that is not JSON:
        nothing could be checked, and that is said."""
        for answer in ([1], {"runs": []}, ["in_progress"]):
            with self.subTest(answer=answer):
                self.fake_gh(answer)
                got = self.push()
                self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
                self.assertIn("warning: gh answered something that is not a list of runs",
                              got.stdout)
                self.assertNotIn("Traceback", got.stderr)

    def test_a_failing_gh_pushes_with_a_warning(self):
        self.fake_gh(exit_code=1)
        got = self.push()
        self.assertEqual(got.returncode, 0)
        self.assertIn("warning", got.stdout)

    def test_on_push_false_starts_no_run_so_it_asks_no_one(self):
        """[ci] on_push = false: a push starts no run, and a run is only ever
        cancelled by another one starting -- a run in flight is no reason to
        refuse, and is not even looked for."""
        log = self.fake_gh([{"databaseId": 42, "status": "in_progress", "event": "push"}])
        got = self.repo.rmp("push", env={"PATH": str(self.bin) + os.pathsep + os.environ["PATH"],
                                         "FAKE_ON_PUSH": "false"})
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertTrue(self.pushed())
        self.assertFalse(log.exists(), "gh was asked about runs a push cannot cancel")
        self.assertIn("gh workflow run ci.yml", got.stdout)
        self.assertIn("on_push = false", got.stdout)

    def test_a_ci_yml_not_committed_yet_is_checked_anyway(self):
        """The run follows the ci.yml that is committed: one rewritten for
        on_push = false and not committed still runs on this push."""
        ci = self.repo.root / ".github" / "workflows" / "ci.yml"
        ci.parent.mkdir(parents=True)
        ci.write_text("on: push\n")
        self.repo.git("add", "-A")
        self.repo.git("commit", "-q", "-m", "ci")
        ci.write_text("on: workflow_dispatch\n")
        log = self.fake_gh([{"databaseId": 42, "status": "in_progress", "event": "push"}])
        got = self.repo.rmp("push", env={"PATH": str(self.bin) + os.pathsep + os.environ["PATH"],
                                         "FAKE_ON_PUSH": "false"})
        self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
        self.assertIn("not committed", got.stdout)
        self.assertIn("--workflow ci.yml", log.read_text())
        self.assertFalse(self.pushed())

    def test_a_project_configure_refuses_is_not_pushed(self):
        """CI's first step would stop the run: an invalid .toml, or a ci.yml
        whose triggers are not the ones [ci] on_push writes."""
        log = self.fake_gh([])
        got = self.repo.rmp("push", env={"PATH": str(self.bin) + os.pathsep + os.environ["PATH"],
                                         "FAKE_CONFIGURE_EXIT": "1"})
        self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
        self.assertIn("configure.py refused", got.stdout)
        self.assertFalse(self.pushed())
        self.assertFalse(log.exists())


class FirstPushTest(unittest.TestCase):
    """The first push of a branch sets its upstream. A game made with `rmp
    new` has `main` and, after `git remote add origin URL`, a remote -- and a
    bare `git push` there fails with "has no upstream branch"."""

    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("git not installed")
        self._tmp = tempfile.TemporaryDirectory()
        tmp = Path(self._tmp.name)
        self.repo = GitRepo(tmp, pushed=False)
        self.bin = tmp / "bin"
        self.bin.mkdir()

    def tearDown(self):
        self._tmp.cleanup()

    def push(self, *args, runs=()):
        script = self.bin / "gh"
        script.write_text(f"#!/bin/sh\ncat <<'JSON'\n{json.dumps(list(runs))}\nJSON\n")
        script.chmod(0o755)
        return self.repo.rmp("push", *args,
                             env={"PATH": str(self.bin) + os.pathsep + os.environ["PATH"]})

    def upstream(self, branch):
        got = subprocess.run(["git", "rev-parse", "--abbrev-ref", f"{branch}@{{upstream}}"],
                             cwd=self.repo.root, env=self.repo.env, capture_output=True,
                             text=True)
        return got.stdout.strip() if got.returncode == 0 else None

    def on_origin(self, branch):
        return subprocess.run(["git", "--git-dir", str(self.repo.origin), "rev-parse", "-q",
                               "--verify", f"refs/heads/{branch}"],
                              capture_output=True, text=True).stdout.strip()

    def head(self):
        return self.repo.git("rev-parse", "HEAD").stdout.strip()

    def test_a_game_from_rmp_new_pushes_the_first_time(self):
        self.assertIsNone(self.upstream("main"))
        got = self.push()
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertEqual(self.on_origin("main"), self.head())
        self.assertEqual(self.upstream("main"), "origin/main")
        # And from then on it is a plain push to that upstream.
        (self.repo.root / "x.txt").write_text("x")
        self.repo.git("add", "-A")
        self.repo.git("commit", "-q", "-m", "second")
        got = self.push()
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertEqual(self.on_origin("main"), self.head())

    def test_a_new_branch_is_pushed_under_its_own_name(self):
        self.repo.git("checkout", "-q", "-b", "feature")
        self.assertEqual(self.push().returncode, 0)
        self.assertEqual(self.on_origin("feature"), self.head())
        self.assertEqual(self.upstream("feature"), "origin/feature")
        self.assertEqual(self.on_origin("main"), "")

    def test_force_sets_the_upstream_too(self):
        got = self.push("force", runs=[{"databaseId": 7, "status": "queued", "event": "push"}])
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertEqual(self.upstream("main"), "origin/main")

    def test_a_live_run_still_refuses_the_first_push(self):
        got = self.push(runs=[{"databaseId": 7, "status": "queued", "event": "push"}])
        self.assertEqual(got.returncode, 1)
        self.assertIn("rmp push force", got.stdout)
        self.assertEqual(self.on_origin("main"), "")
        self.assertIsNone(self.upstream("main"))

    def test_without_a_remote_it_says_how_to_add_one(self):
        self.repo.git("remote", "remove", "origin")
        got = self.push()
        self.assertEqual(got.returncode, 1)
        self.assertIn("git remote add origin", got.stdout + got.stderr)


WORKFLOWS = REPO / ".github" / "workflows"


def require_yaml(case):
    """PyYAML: a skip on a laptop, a failure inside the build image -- where
    the lint job runs this file, and a skip would read as a pass."""
    try:
        import yaml
    except ImportError:
        if IN_BUILD_IMAGE:
            case.fail("PyYAML is missing inside the build image")
        raise unittest.SkipTest("PyYAML not installed (it ships in the build image)") from None
    return yaml


def load_workflow(case, name: str) -> dict:
    return require_yaml(case).safe_load((WORKFLOWS / name).read_text())


def load_script(path: Path):
    """A script that is not a package's module, loaded as one."""
    spec = importlib.util.spec_from_file_location(path.stem, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def cfg_module():
    """tools/configure.py, for the sets of values it accepts."""
    return load_script(REPO / "tools" / "configure.py")


class FrameworkNameAgreesTest(unittest.TestCase):
    """The framework's repository is named in a few places that must agree --
    FRAMEWORK_URL, the installers' clone URL, the README's badge and every
    workflow guard that keeps a job to this repository. When the repository
    was renamed from raylib_multiplatform to rmp, a guard
    left on the old name would have made the canary and the nightly campaign
    skip, every week, in silence."""

    def setUp(self):
        found = re.fullmatch(r"https://github\.com/([^/]+/[^/]+)", rmp.FRAMEWORK_URL)
        self.assertIsNotNone(found, rmp.FRAMEWORK_URL)
        self.repository = found.group(1)

    def test_every_guard_names_this_repository(self):
        guards = 0
        for workflow in sorted(WORKFLOWS.glob("*.yml")):
            for named in re.findall(r"github\.repository == '([^']+)'", workflow.read_text()):
                guards += 1
                with self.subTest(workflow=workflow.name):
                    self.assertEqual(named, self.repository)
        # canary.yml twice and deep.yml once: a scan that finds none passes nothing.
        self.assertGreaterEqual(guards, 3)

    def test_the_installers_clone_this_repository(self):
        for path in ("tools/install.sh", "tools/install.ps1"):
            text = (REPO / path).read_text(encoding="utf-8")
            named = set(re.findall(r"github\.com/([\w.-]+/[\w.-]+?)(?:\.git)?(?=[/'\")\s]|$)", text))
            with self.subTest(path=path):
                self.assertEqual(named, {self.repository})

    def test_the_readmes_badge_is_this_repositorys_ci(self):
        text = (REPO / "README.md").read_text(encoding="utf-8")
        badges = re.findall(r"github\.com/([\w.-]+/[\w.-]+)/actions/workflows/ci\.yml", text)
        self.assertTrue(badges)
        self.assertEqual(set(badges), {self.repository})

    def test_the_old_name_is_said_only_as_what_was_renamed(self):
        listed = subprocess.run(["git", "grep", "-n", "-i", "raylib.multiplatform"],
                                cwd=REPO, capture_output=True, text=True)
        if listed.returncode == 128:
            self.skipTest("not a git checkout")
        named = [line for line in listed.stdout.splitlines()
                 if not line.startswith("tests/rmp_test.py:") and "renamed from" not in line]
        self.assertEqual(named, [])


class CanaryTriageTest(unittest.TestCase):
    """.github/scripts/canary_triage.py names where a red job stopped: with
    every job one step, `rmp ci <job>`, the step says nothing, and the key
    that dedupes a breakage across weeks would name the job instead of the
    stage -- "apple/xcode-99.9/rmp-ci-apple-ios" for a missing Xcode."""

    LOG = ("##[group]Run ./rmp ci apple ios\n./rmp ci apple ios\n##[endgroup]\n"
           "##[group]Select Xcode\nAvailable:\n  /Applications/Xcode_26.6.app\n"
           "FAIL: Xcode 99.9 is not installed on this machine.\n##[endgroup]\n"
           'FAIL in "Select Xcode": Xcode 99.9 is not installed on this machine.\n'
           "##[error]Xcode 99.9 is not installed on this machine.\n"
           "##[error]Process completed with exit code 1.\n")

    def setUp(self):
        self.tool = load_script(REPO / ".github" / "scripts" / "canary_triage.py")

    def test_the_stage_the_script_names_is_where_it_failed(self):
        step = {"name": "rmp ci apple ios", "conclusion": "failure"}
        self.assertEqual(self.tool.failing_stage(self.LOG, step), "Select Xcode")
        self.assertEqual(self.tool.slug(self.tool.failing_stage(self.LOG, step)), "select-xcode")
        # A step that is not one of ours: the step, as before.
        self.assertEqual(self.tool.failing_stage("##[error]boom\n", step), "rmp ci apple ios")
        self.assertIsNone(self.tool.failing_stage("##[error]boom\n", None))

    def test_the_lines_start_at_the_failing_stage(self):
        lines = self.tool.error_slice(self.LOG)
        self.assertEqual(lines[0], "##[group]Select Xcode")
        self.assertIn("FAIL: Xcode 99.9 is not installed on this machine.", lines)


class FutureCanaryTest(unittest.TestCase):
    """canary.yml's future jobs: the framework built each
    week with the newest toolchains -- the newest distributions' compilers,
    the newest Windows and macOS runners with Visual Studio, LLVM, MSYS2 and
    Xcode, the newest emsdk, the newest CMake, the newest Python with every
    deprecation an error -- in the configurations a developer may write, the
    edges included, behind the canary's own guard, so they never run in a
    game's repository."""

    JOBS = ("future", "future-windows", "future-macos", "future-web")

    def setUp(self):
        self.canary = load_workflow(self, "canary.yml")
        self.job = self.canary["jobs"]["future"]
        self.script = self.code("future")

    def code(self, job: str) -> str:
        """A job's steps and the tools/ci/ scripts they run."""
        runs = "\n".join(str(s.get("run", "")) for s in self.canary["jobs"][job]["steps"])
        return runs + "\n" + ci_scripts_code(runs)

    @staticmethod
    def function(name: str) -> str:
        """A function of tools/ci/future.sh."""
        code = (REPO / "tools" / "ci" / "future.sh").read_text()
        found = re.search(rf"(?ms)^{name}\(\) \{{\n(.*?)^\}}$", code)
        assert found, f"tools/ci/future.sh has no {name}()"
        return found.group(1)

    def entries(self, job: str) -> list[dict]:
        return self.canary["jobs"][job]["strategy"]["matrix"]["include"]

    def settings(self, job: str) -> list[dict[str, str]]:
        """Each entry's configuration, {"section.key": "VALUE"}."""
        return [dict(item.split("=", 1) for item in str(e["toml"]).split())
                for e in self.entries(job)]

    def test_they_run_behind_the_guard(self):
        self.assertEqual(self.canary["jobs"]["config"]["if"],
                         "github.repository == 'omardev29/rmp'")
        for job in self.JOBS:
            with self.subTest(job=job):
                self.assertEqual(self.canary["jobs"][job]["needs"], "config")

    def test_every_distribution_has_its_packages_and_both_protocols(self):
        # Before the second checkout: the first one is the tarball, and the
        # container has no git until the setup gives it one.
        steps = [str(s.get("uses", "")) or str(s.get("run", "")) for s in self.job["steps"]]
        self.assertTrue(steps[0].startswith("actions/checkout@"), steps)
        self.assertEqual(steps[1], 'bash tools/ci/future.sh setup "$DISTRO"')
        self.assertTrue(steps[2].startswith("actions/checkout@"), steps)
        install = self.function("setup")
        for entry in self.entries("future"):
            with self.subTest(distro=entry["distro"]):
                pattern = entry["distro"].split("-")[0] + ("-*)" if "-" in entry["distro"] else ")")
                self.assertIn(pattern, install)
        for package in ("wayland", "xkbcommon", "libx", "clang"):
            self.assertGreaterEqual(install.lower().count(package), 3, package)
        self.assertIn("export RMP_REQUIRE_PROTOCOLS=1", self.function("linux"))
        for entry in self.entries("future"):
            if entry["name"] == entry["distro"]:
                with self.subTest(distro=entry["distro"]):
                    self.assertEqual(entry["toml"], 'linux.protocol=["x11","wayland"]')

    def test_the_linux_edges(self):
        seen: dict[str, set[str]] = {}
        for settings in self.settings("future"):
            for key, value in settings.items():
                seen.setdefault(key, set()).add(json.loads(value) if not value.startswith("[")
                                                else value)
        self.assertIn('["wayland"]', seen["linux.protocol"])
        self.assertEqual(seen["linux.backend"] | {"glfw"}, cfg_module().LINUX_BACKENDS)
        self.assertEqual(seen["dev.linker"], {"mold", "lld"})
        self.assertEqual(seen["dev.compiler"], {"gcc", "clang"})
        self.assertIn("tcc", seen["dev.c_compiler"])
        install = self.function("setup")
        self.assertIn("mold tcc", install)

    def test_windows_has_every_compiler_and_every_backend(self):
        job = self.canary["jobs"]["future-windows"]
        self.assertEqual(job["runs-on"], "windows-latest")
        settings = self.settings("future-windows")
        compilers = {json.loads(s["dev.compiler"]) for s in settings}
        self.assertEqual(compilers, {"msvc", "clang-cl", "clang", "mingw"})
        self.assertEqual({json.loads(s["windows.backend"]) for s in settings},
                         cfg_module().WINDOWS_BACKENDS)
        for entry, s in zip(self.entries("future-windows"), settings):
            self.assertEqual(entry["compiler"], json.loads(s["dev.compiler"]))
        # msvc has no UBSan, and configure.py refuses it: the entry asks for ASan.
        msvc = next(s for s in settings if s["dev.compiler"] == '"msvc"')
        self.assertEqual(msvc["dev.sanitize"], '["address"]')
        script = self.code("future-windows")
        for words in ("pip install --quiet --disable-pip-version-check --upgrade cmake ninja",
                      "choco upgrade llvm",
                      "vcvarsall.bat", "pacman -Syuu", "mingw-w64-ucrt-x86_64-gcc",
                      "-W error::DeprecationWarning tools/configure.py",
                      "python tools/rmp.py build", "python tools/rmp.py build release",
                      "./rmp.ps1 new"):
            with self.subTest(words=words):
                self.assertIn(words, script)

    def test_macos_has_the_newest_xcode_and_two_clangs(self):
        job = self.canary["jobs"]["future-macos"]
        self.assertEqual(job["runs-on"], "macos-latest")
        script = self.code("future-macos")
        self.assertIn("sort -V | tail -n 1", script)
        # The newest Xcode for this job alone, as tools/ci/apple.sh chooses one.
        self.assertIn('DEVELOPER_DIR="$newest/Contents/Developer"', script)
        self.assertNotIn("xcode-select -s", script)
        self.assertEqual({e["llvm"] for e in self.entries("future-macos")}, {"", "brew"})
        self.assertEqual({json.loads(s.get("macos.backend", '"glfw"')) for s in self.settings("future-macos")},
                         cfg_module().MACOS_BACKENDS)
        self.assertIn("./build/debug/game_test", script)

    def test_the_web_has_the_newest_emsdk_and_every_backend(self):
        script = self.code("future-web")
        self.assertIn("emsdk\" install latest", script)
        self.assertIn("tools/rmp.py web", script)
        self.assertEqual({json.loads(s["web.backend"]) for s in self.settings("future-web")},
                         cfg_module().WEB_BACKENDS)

    def test_what_it_holds_the_framework_to(self):
        for words in ("install --quiet --disable-pip-version-check cmake",
                      "python3 -W error::DeprecationWarning "
                      "tools/configure.py", "python3 -W error::DeprecationWarning tools/rmp.py",
                      "cmake --preset debug", "./build/debug/game_test",
                      "tools/rmp.py build release", "tools/rmp.py new",
                      ".github/scripts/future_config.py"):
            with self.subTest(words=words):
                self.assertIn(words, self.script)
        self.assertEqual(self.job["container"]["options"], "--init")

    def test_every_configuration_is_one_the_toml_takes(self):
        """Applied to a copy of the framework's .toml, each entry reads back and
        passes configure.py: a configuration it refuses would test nothing."""
        tool = load_script(REPO / ".github" / "scripts" / "future_config.py")
        for job in self.JOBS:
            for entry in self.entries(job):
                with self.subTest(job=job, entry=entry["name"]), \
                        tempfile.TemporaryDirectory() as tmp:
                    toml = Path(tmp) / "rmp.toml"
                    shutil.copy(REPO / "rmp.toml", toml)
                    with contextlib.redirect_stdout(io.StringIO()):
                        self.assertEqual(tool.main(["--toml", str(toml),
                                                    *str(entry["toml"]).split()]), 0)
                    # Read as the runner the job runs on reads it: [dev] compiler
                    # = "msvc" is refused anywhere but Windows, and rightly.
                    system = {"future-windows": "Windows", "future-macos": "Darwin"}.get(
                        job, "Linux")
                    got = subprocess.run(
                        [sys.executable, "-c",
                         "import platform, runpy, sys\n"
                         f"platform.system = lambda: {system!r}\n"
                         "sys.argv = ['configure.py', '--config', sys.argv[1], '--print-config']\n"
                         "runpy.run_path('tools/configure.py', run_name='__main__')\n", str(toml)],
                        capture_output=True, text=True, cwd=REPO)
                    self.assertEqual(got.returncode, 0, got.stdout + got.stderr)

    def test_triage_does_not_wait_for_them(self):
        """Advisory: a distribution's bad week must not hold the canary's
        triage of the pinned jobs."""
        for job in (*self.JOBS, "future-python"):
            self.assertNotIn(job, self.canary["jobs"]["triage"]["needs"])

    def test_python_from_rmps_floor_to_the_next_one(self):
        """future-python: the Python suites on every CPython
        from the one `rmp` refuses below to the next one in pre-release, in the
        pinned image -- and every stage of `rmp test` that is Python through
        and through, so a new one is not left on 3.12 alone."""
        job = self.canary["jobs"]["future-python"]
        self.assertEqual(job["needs"], "config")
        versions = [str(v) for v in job["strategy"]["matrix"]["python"]]
        floor = re.search(r"^if sys\.version_info < \((\d+), (\d+)\):$",
                          (REPO / "tools" / "rmp.py").read_text(), re.M)
        self.assertIsNotNone(floor)
        self.assertIn(f"{floor.group(1)}.{floor.group(2)}", versions)
        self.assertEqual(versions[-1], "next")
        image = str(job["container"]["image"])
        self.assertTrue(image.startswith("ghcr.io/omardev29/rmp-image-build@sha256:"), image)
        script = (REPO / "tools" / "ci" / "future.sh").read_text()
        listed = re.search(r'^PYTHON_STAGES="([^"]+)"$', script, re.M)
        self.assertIsNotNone(listed)
        # A stage whose Python tool builds C++ and starts it is not a Python
        # suite, whatever its steps start with; each with why.
        builds = {"perf": "perf_check.py builds a release and measures it under "
                          "valgrind: the framework's speed, not Python's",
                  "prove": "prove.py runs ESBMC over the framework, minutes of it",
                  "ikos": "prove_ikos.py runs IKOS over it, minutes too",
                  "api-update": "it writes the API's list, and tests nothing"}
        pythonic = {s.name for s in rmp.STAGES
                    if s.steps and s.name not in builds
                    and all(step[0] == "run" and step[1][0] == "{python}"
                            for step in s.steps)}
        self.assertEqual(set(listed.group(1).split()), pythonic | {"config"})
        for words in ('"$venv/bin/python" tools/rmp.py test "$stage"',
                      "-p campaign_test.py", "-p '*_property_test.py'",
                      "export RMP_REQUIRE_HYPOTHESIS=1", "error::DeprecationWarning"):
            with self.subTest(words=words):
                self.assertIn(words, self.function("python_suites"))
        # Its suites run git in a checkout of another user's, as the container's root.
        steps = [str(step.get("run", "")) for step in job["steps"]]
        self.assertLess(next(i for i, run in enumerate(steps) if "safe.directory" in run),
                        next(i for i, run in enumerate(steps) if "rmp ci future python" in run))


class WhatAProgramAnswersTest(unittest.TestCase):
    """What a program prints for rmp to use is its stdout and nothing else. rmp read what it
    warned about too, as part of the value: a game that set `[window] wait` could not be built
    for release ("ninja: unknown target 'configure: warning: ...'"), and one line of git's or
    gh's on stderr changed a branch's name or broke a list of runs."""

    NOISE = "warning: something nobody asked for\nand a second line of it\n"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve()
        (self.root / "tools").mkdir()
        self.bin = self.root / "bin"
        self.bin.mkdir()
        path = unittest.mock.patch.dict(os.environ, {
            "PATH": f"{self.bin}{os.pathsep}{os.environ['PATH']}", "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t",
            "GIT_COMMITTER_EMAIL": "t@t"})
        path.start()
        self.addCleanup(path.stop)

    def configure(self, said: str, code: int = 0, warned: str = NOISE) -> object:
        """A project whose configure.py answers that, and warns."""
        (self.root / "tools" / "configure.py").write_text(
            f"import sys\nsys.stderr.write({warned!r})\nsys.stderr.flush()\n"
            f"sys.stdout.write({said!r})\nsys.exit({code})\n")
        return rmp.Ctx(self.root)

    def noisy(self, name: str, answer: str | None = None) -> None:
        """That program on PATH, which warns and then answers: with `answer`, or as itself."""
        real = shutil.which(name)
        then = f"printf '%s' {shlex.quote(answer)}" if answer is not None else f'exec {real} "$@"'
        (self.bin / name).write_text(f"#!/bin/sh\nprintf '%s' {shlex.quote(self.NOISE)} >&2\n{then}\n")
        (self.bin / name).chmod(0o755)

    def test_the_answer_and_the_warning_come_apart(self):
        ctx = self.configure("the answer\n")
        asked = [sys.executable, "tools/configure.py"]
        got = ctx.run(asked, capture=True)
        self.assertEqual((got.stdout, got.stderr), ("the answer\n", self.NOISE))
        got = ctx.run(asked, capture="log")
        self.assertEqual((got.stdout, got.stderr), (self.NOISE + "the answer\n", None))

    def test_a_failure_shows_both(self):
        ctx = self.configure("half an answer\n", code=3)
        for capture in (True, "log"):
            out = io.StringIO()
            with self.subTest(capture=capture), contextlib.redirect_stdout(out), \
                    self.assertRaisesRegex(rmp.Refused, "exit 3"):
                ctx.run([sys.executable, "tools/configure.py"], capture=capture)
            self.assertIn("half an answer", out.getvalue())
            self.assertIn("something nobody asked for", out.getvalue())

    def test_each_thing_rmp_asks_of_configure(self):
        self.assertEqual(self.configure("demo\n").name(), "demo")
        ctx = self.configure(json.dumps(["linux-x64-glibc"]))
        self.assertTrue(rmp.upx_wanted(ctx, "linux-x64-glibc"))
        self.assertFalse(rmp.upx_wanted(ctx, "web"))
        self.assertTrue(rmp.push_starts_a_run(self.configure("on_push=true\nriscv64=cross\n")))

    def test_what_configure_refuses_is_still_said(self):
        refused = "configure: error: line 7 is wrong\n"
        with self.assertRaisesRegex(rmp.Refused, "line 7 is wrong"):
            rmp.upx_wanted(self.configure("", 1, refused), "web")
        out = io.StringIO()
        with contextlib.redirect_stdout(out), self.assertRaises(rmp.Refused):
            rmp.push_starts_a_run(self.configure("", 1, refused))
        self.assertIn("line 7 is wrong", out.getvalue())

    @unittest.skipIf(rmp.on_windows(), "the programs that warn are shell scripts")
    def test_git_and_gh(self):
        ctx = self.configure("demo\n")
        run = {"cwd": self.root, "check": True, "capture_output": True}
        subprocess.run(["git", "init", "-q", "-b", "a-branch"], **run)
        subprocess.run(["git", "commit", "-q", "--allow-empty", "-m", "x"], **run)
        head = subprocess.run(["git", "rev-parse", "HEAD"], text=True, **run).stdout
        self.noisy("git")
        self.assertEqual(rmp.git_out(ctx, "rev-parse", "HEAD").stdout, head)
        self.assertEqual(rmp.git_out(ctx, "symbolic-ref", "-q", "--short", "HEAD").stdout, "a-branch\n")
        self.assertEqual(rmp.git_out(ctx, "status", "--short", "tools").stdout, "?? tools/\n")
        self.noisy("gh", json.dumps([{"databaseId": 7, "status": "in_progress", "event": "push"},
                                     {"databaseId": 6, "status": "completed", "event": "push"}]))
        self.assertEqual([r["databaseId"] for r in rmp.live_runs(ctx)], [7])
        with self.assertRaisesRegex(rmp.Refused, "something nobody asked for"):
            rmp.github_preflight(ctx, "v1.0.0")  # no origin: git's own words are the reason

    @unittest.skipIf(rmp.on_windows(), "the programs that warn are shell scripts")
    def test_push_deploy_and_upgrade_with_a_git_that_warns(self):
        """Their whole suites again, with a git that says something on stderr at every call: a
        line of git's own had broken twenty-one of these tests, and so the commands."""
        self.noisy("git")
        suites = [f"rmp_test.{name}" for name in ("PushTest", "FirstPushTest", "GameOnPushTest", "DeployTest",
                                                  "WithASmallFrameworkTest")]
        # With git's own configuration, which this class hides: in CI it says that the checkout,
        # another user's, is safe.
        env = {key: value for key, value in os.environ.items() if not key.startswith("GIT_CONFIG_")}
        got = subprocess.run([sys.executable, "-m", "unittest", *suites], cwd=REPO / "tests", env=env,
                             capture_output=True, text=True, stdin=subprocess.DEVNULL)
        self.assertEqual(got.returncode, 0, got.stderr[-6000:])
        self.assertGreater(int(re.search(r"Ran (\d+) tests", got.stderr)[1]), 35)

    def test_a_log_is_asked_for_only_to_be_shown_or_searched(self):
        """Whoever mixes the two says so, and is here with what it does with them. A new one is
        a value read out of a log until somebody looks."""
        logs = {"run_step": "a build's or a boot's: shown when it fails, searched for the markers",
                "boot_without_a_screen": "a boot's, searched for the markers",
                "cmd_example": "a configure's, shown when it fails",
                "doctor_report": "a boot's, searched for its frames"}
        mixed = {"run": "Ctx.run itself", "tee_run": "a game's, shown as it comes",
                 "heap_counter": "a compiler's, whose first line is said when it fails"}
        source = ast.parse((REPO / "tools" / "rmp.py").read_text(encoding="utf-8"))
        asks, merges = set(), set()
        for function in ast.walk(source):
            if not isinstance(function, ast.FunctionDef):
                continue
            for node in ast.walk(function):
                if not isinstance(node, ast.Call):
                    continue
                for word in node.keywords:
                    text = ast.unparse(word.value)
                    if word.arg == "capture" and text == "'log'":
                        asks.add(function.name)
                    if word.arg == "stderr" and "STDOUT" in text:
                        merges.add(function.name)
        self.assertEqual(asks, set(logs))
        self.assertEqual(merges, set(mixed))

    def test_no_script_reads_a_value_with_its_warnings(self):
        """`$(... --print-name 2>&1)`, in every script and workflow there is."""
        files = [p for folder in ("tools", ".github", "raymob", "ios") for p in (REPO / folder).rglob("*")
                 if p.is_file() and p.suffix in (".sh", ".yml", ".ps1", ".cmd")] + [REPO / "rmp"]
        self.assertGreater(len(files), 60)
        for path in files:
            for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                self.assertNotRegex(line, r"--print-[a-z-]+[^|;)]*(2>&1|&>)",
                                    f"{path.relative_to(REPO)}:{number}")


class EveryWarningIsApartTest(unittest.TestCase):
    """Each warning configure.py has, set off in a game `rmp new` made, and each value it prints
    asked for: the value is the one it gives with no warning, and rmp reads it right."""

    # What its text has, and what sets it off: keys of the .toml, and files.
    CASES = {
        "[upx] enabled names": {"upx.enabled": '["linux-riscv64-glibc"]'},
        "will not load: [raylib.formats]": {"/resources/a.jpg": "x"},
        "[ci] gitlab_paid_runners = true": {"ci.gitlab_paid_runners": "true"},
        ": no effect on iOS, which links the prebuilt": {"window.wait": '"sleep"', "raylib.gestures": "false"},
        ": not on iOS, whose raylib.xcframework": {"raylib.formats.audio": '["wav", "ogg", "flac"]'},
        "[raylib] disabled_modules has no effect on iOS": {"raylib.disabled_modules": '["rmodels"]'},
        ", which promises a shader": {"raylib.shaders.textures": "12"},
        "[raylib.batch] has no effect on iOS": {"raylib.batch.quads": "4096"},
        "game.cmake has commands": {"/game.cmake": "message(STATUS mine)\n"},
    }
    # Not said while a value is asked for, each with why.
    ELSEWHERE = {
        "rmp.toml not found": "with no .toml rmp takes the folder for no project of its own",
        '[dev] sanitize lists "thread"': "on a system that is none of Linux, macOS and FreeBSD",
        '[dev] sanitize lists "valgrind"': "on a system that is neither Linux nor FreeBSD",
        "does not start with 'v'": "on a tag that is no release",
        "[icon] source =": "when the icons are written", "; the App Store requires exactly": "the same",
        "1024x1024 is recommended": "the same", "Skipping": "the same, with no Pillow",
        "No iOS notice was written": "when the licences are written",
    }

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.game = Path(cls.tmp.name).resolve() / "a_game"
        made = subprocess.run([sys.executable, str(RMP_PY), "new", str(cls.game)], capture_output=True, text=True)
        assert made.returncode == 0, made.stdout + made.stderr
        source = (REPO / "tools" / "configure.py").read_text(encoding="utf-8")
        cls.source = source
        cls.flags = [[flag, "linux"] if flag == "--print-matrix" else [flag]
                     for flag in re.findall(r'add_argument\("(--print-[a-z-]+)"', source)]
        cls.plain = cls.all_values(cls.game)

    @staticmethod
    def value(game: Path, flag: list[str]) -> subprocess.CompletedProcess:
        return subprocess.run([sys.executable, "tools/configure.py", *flag], cwd=game,
                              capture_output=True, text=True, stdin=subprocess.DEVNULL)

    @classmethod
    def all_values(cls, game: Path) -> dict[str, subprocess.CompletedProcess]:
        with concurrent.futures.ThreadPoolExecutor() as pool:
            return dict(zip([flag[0] for flag in cls.flags],
                            pool.map(lambda flag: cls.value(game, flag), cls.flags)))

    def edited(self, changes: dict[str, str]) -> Path:
        game = Path(self.tmp.name).resolve() / f"case{self.id().rpartition('.')[2]}{len(os.listdir(self.tmp.name))}"
        shutil.copytree(self.game, game, symlinks=True, ignore=shutil.ignore_patterns(".git", "build"))
        toml = game / "rmp.toml"
        text = toml.read_text(encoding="utf-8")
        for where, value in changes.items():
            if where.startswith("/"):
                (game / where[1:]).parent.mkdir(parents=True, exist_ok=True)
                (game / where[1:]).write_text(value, encoding="utf-8")
                continue
            section, _, key = where.rpartition(".")
            head = re.search(rf"(?m)^\[{re.escape(section)}\]$", text)
            self.assertIsNotNone(head, where)
            rest, times = re.subn(rf"(?m)^{key}\s*=.*$", lambda _: f"{key} = {value}", text[head.end():], count=1)
            self.assertEqual(times, 1, where)
            text = text[:head.end()] + rest
        toml.write_text(text, encoding="utf-8")
        return game

    def test_every_warning_there_is_has_its_case(self):
        said = []
        for node in ast.walk(ast.parse(self.source)):
            if isinstance(node, ast.Call) and getattr(node.func, "id", "") == "warn":
                said.append("".join(part.value for part in ast.walk(node.args[0])
                                    if isinstance(part, ast.Constant) and isinstance(part.value, str)))
        self.assertGreaterEqual(len(said), 17)
        known = [*self.CASES, *self.ELSEWHERE]
        for text in said:
            self.assertEqual(len([one for one in known if one in text]), 1,
                             f"a warning with no case here, or with two: {text[:120]}")
        for one in known:
            self.assertTrue(any(one in text for text in said), f"nothing warns of this any more: {one}")

    def check(self, changes: dict[str, str], warned: list[str]) -> None:
        game = self.edited(changes)
        for flag, got in self.all_values(game).items():
            plain = self.plain[flag]
            with self.subTest(flag=flag):
                self.assertEqual(got.returncode, plain.returncode, got.stderr)
                self.assertNotIn("configure: warning", got.stdout)
                self.assertEqual(len(got.stdout.splitlines()) > 0, len(plain.stdout.splitlines()) > 0)
                if plain.stdout.lstrip().startswith(("[", "{")):
                    json.loads(got.stdout)
        for text in warned:
            self.assertIn(text, self.value(game, ["--print-config"]).stderr)
        ctx = rmp.Ctx(game)
        self.assertEqual(ctx.name(), "a_game")
        self.assertIsInstance(rmp.upx_wanted(ctx, "linux-x64-glibc"), bool)
        self.assertTrue(rmp.push_starts_a_run(ctx))

    def test_each_warning_alone(self):
        for text, changes in self.CASES.items():
            with self.subTest(warning=text):
                self.check(changes, [text])

    def test_all_of_them_at_once(self):
        together = {where: value for changes in self.CASES.values() for where, value in changes.items()}
        self.check(together, list(self.CASES))


class FutureConfigTest(unittest.TestCase):
    """.github/scripts/future_config.py: a key of the .toml set to a TOML
    value, read back, or refused with the reason -- never a build of the
    default passing for a configuration that did not take."""

    TOML = ("[dev]\r\ncompiler = \"clang\"  # a comment\r\nlinker = \"auto\"\r\n\r\n"
            "[linux]\r\nbackend = \"glfw\"\r\nprotocol = [\"x11\"]\r\n\r\n"
            "[deploy.ssh]\r\nhost = \"\"\r\n")

    def setUp(self):
        self.tool = load_script(REPO / ".github" / "scripts" / "future_config.py")
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.toml = Path(self._tmp.name) / "x.toml"
        self.toml.write_bytes(self.TOML.encode())

    def run_tool(self, *assignments):
        err = io.StringIO()
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            code = self.tool.main(["--toml", str(self.toml), *assignments])
        return code, err.getvalue()

    def test_it_sets_and_keeps_the_rest(self):
        code, err = self.run_tool('dev.compiler="gcc"', 'linux.protocol=["x11","wayland"]',
                                  'deploy.ssh.host="example.org"')
        self.assertEqual(code, 0, err)
        data = self.toml.read_bytes().decode()
        self.assertIn('compiler = "gcc"\r\n', data)
        self.assertIn('protocol = ["x11","wayland"]\r\n', data)
        self.assertIn('host = "example.org"\r\n', data)
        self.assertIn('linker = "auto"\r\n', data)
        self.assertNotIn("\n\n\n", data.replace("\r", ""))

    def test_what_it_refuses(self):
        before = self.toml.read_bytes()
        for args, said in ((['dev.nope="x"'], "[dev] has no nope"),
                           (['nowhere.key="x"'], "there is no [nowhere]"),
                           (["dev.compiler=gcc"], "the value is not TOML"),
                           (["compiler=\"gcc\""], "is not section.key=VALUE"),
                           (["dev.compiler="], "is not section.key=VALUE"),
                           (['dev.compiler="gcc"', "dev.linker=["], "the value is not TOML")):
            with self.subTest(args=args):
                code, err = self.run_tool(*args)
                self.assertEqual(code, 1)
                self.assertIn(said, err)
                self.assertEqual(self.toml.read_bytes(), before, "a refusal wrote the file")


# The two spellings of "only in the framework's own repository". Exact, so
# that a condition which merely mentions the mode is not taken for the gate.
FRAMEWORK_GATES = ("needs.config.outputs.framework == 'true'", "inputs.framework")


def gated(condition) -> bool:
    return " ".join(str(condition or "").split()) in FRAMEWORK_GATES


def code_lines(script: str) -> str:
    """A run: block without its comment lines (sh and pwsh both use #)."""
    return "\n".join(line for line in script.splitlines()
                     if not line.lstrip().startswith("#"))


STAGES_LIST = re.compile(r"(?ms)^STAGES=\(\n(.*?)^\)$")


def script_stages(text: str) -> list[tuple[str, str, str]] | None:
    """(scope, name, body) for each stage of a script built like
    tools/ci/lint.sh -- a STAGES list of "all NAME", "framework NAME" and "game
    NAME", each run by a function <prefix>_NAME -- in the list's order; None for a script
    of another shape. A stage the list names and no function runs is a
    mistake of the script's, and so is a function no stage names."""
    listed = STAGES_LIST.search(text)
    if listed is None:
        return None
    entries = re.findall(r'^\s*"(all|framework|game) (\w+)"\s*$', listed.group(1), re.M)
    if len(entries) != len([l for l in listed.group(1).splitlines() if l.strip()]):
        raise AssertionError("a STAGES entry that is not \"all NAME\", \"framework NAME\" or "
                             "\"game NAME\"")
    out = []
    for scope, name in entries:
        found = re.findall(rf"(?ms)^[a-z0-9]+_{name}\(\) \{{\n(.*?)^\}}$", text)
        if len(found) != 1:
            raise AssertionError(f"STAGES names {name}, and {len(found)} functions run it")
        out.append((scope, name, found[0]))
    defined = set(re.findall(r"(?m)^([a-z0-9]+)_(\w+)\(\) \{$", text))
    prefixes = {p for p, n in defined if n in {name for _, name in entries}}
    stray = sorted(n for p, n in defined if p in prefixes and n not in {e[1] for e in entries})
    if stray:
        raise AssertionError(f"functions no stage of STAGES runs: {stray}")
    return out


# A job's function that is the framework's from some point on says so there,
# in PowerShell or in bash, and the rest of the function is what a game skips.
PS1_FRAMEWORK_ONLY = re.compile(
    r"(?ms)^(\s*(?:if \(-not \(is_framework\)\) \{[^\n}]*\breturn \}"
    r"|is_framework \|\| return 0)\n).*?(?=^\})")


def game_view(text: str) -> str:
    """What a game's CI runs of a script: all of it, but the functions of the
    stages STAGES gives the framework alone -- and what follows `if (-not
    (is_framework)) { ... return }` (PowerShell) or `is_framework || return 0`
    (bash) to its function's end."""
    for scope, name, body in script_stages(text) or []:
        if scope == "framework":
            text = re.sub(rf"(?ms)^[a-z0-9]+_{name}\(\) \{{\n.*?^\}}$\n?", "", text, count=1)
    return PS1_FRAMEWORK_ONLY.sub(r"\1", text)


def ps1_job_body(job: str) -> str:
    """The function of tools/ci/windows_native.ps1 that `rmp ci
    windows_native JOB` runs: its last switch names one for each job."""
    code = (REPO / "tools" / "ci" / "windows_native.ps1").read_text()
    runs = re.search(rf'^\s*"{re.escape(job)}" \{{ ([a-z0-9_]+) \}}', code, re.M)
    if not runs:
        raise AssertionError(f"windows_native.ps1 takes no job {job!r}")
    found = re.search(rf"(?ms)^function {runs.group(1)} \{{\n(.*?)^\}}", code)
    if not found:
        raise AssertionError(f"windows_native.ps1 has no function {runs.group(1)!r}")
    return found.group(1)


def ci_script_rel(name: str) -> str | None:
    """tools/ci/<name>.sh or .ps1, whichever is there -- what `rmp ci` runs."""
    for suffix in (".sh", ".ps1"):
        rel = f"tools/ci/{name}{suffix}"
        if (REPO / rel).is_file():
            return rel
    return None


def ci_scripts_code(code: str, replaced: dict | None = None, game: bool = False) -> str:
    """The code of every tools/ci/ script `code` runs -- as `rmp ci <job>` or
    by its path -- and of the ones they run, each once: a step's logic that
    moved out of the workflow is still the step's. `replaced` stands a text in
    for a script, by its path. `game`: only what a game's CI reaches of each
    (game_view)."""
    seen, out, todo = set(), [], [code]
    while todo:
        text = code_lines(todo.pop())
        for name in re.findall(r"\brmp(?:\.ps1|\.cmd)? ci ([a-z0-9_]+)", text) + \
                re.findall(r"tools/ci/([a-z0-9_]+)\.(?:sh|ps1)", text):
            rel = ci_script_rel(name)
            if rel is None or rel in seen:
                continue
            seen.add(rel)
            body = (replaced or {}).get(rel) or (REPO / rel).read_text()
            if game:
                body = game_view(body)
            out.append(code_lines(body))
            todo.append(body)
    return "\n".join(out)


def job_steps(jobs: dict, name: str, scripts: dict | None = None):
    """(gated, code) for each step of one job of ci.yml. A job gated on the
    framework gates every step in it. A step that runs a script built of
    stages (script_stages: tools/ci/lint.sh) is each of its stages too, gated
    where the step is or where STAGES gives the stage to the framework alone;
    a script of another shape (tools/ci/nightly.sh) is one more code, whole.
    `scripts` stands a text in for a script, by its path."""
    job = jobs[name]
    whole = gated(job.get("if"))
    out = []
    for step in job["steps"]:
        is_gated = whole or gated(step.get("if"))
        code = code_lines(str(step.get("run", "")) + " " + str(step.get("uses", "")))
        out.append((is_gated, code))
        called = re.findall(r"\brmp(?:\.ps1|\.cmd)? ci ([a-z0-9_]+)", code) + \
            re.findall(r"tools/ci/([a-z0-9_]+)\.(?:sh|ps1)", code)
        for script in dict.fromkeys(called):
            rel = ci_script_rel(script)
            if rel is None:
                continue
            text = (scripts or {}).get(rel) or (REPO / rel).read_text()
            stages = script_stages(text)
            if stages is None:
                # A script of another shape is the step's code, all of it.
                out.append((is_gated, code_lines(text)))
            for scope, _name, body in stages or []:
                out.append((is_gated or scope == "framework", code_lines(body)))
    return out


def lint_steps(case):
    """(gated, code) for each step of ci.yml's lint job, and each stage of
    the script it runs."""
    jobs = load_workflow(case, "ci.yml")["jobs"]
    case.assertFalse(gated(jobs["lint"].get("if")), "the lint job itself is framework-only")
    return job_steps(jobs, "lint")


class StagesAgreeWithLintTest(unittest.TestCase):
    """Every stage of `rmp test` runs in CI too: a stage that exists in one
    place and not the other is how the UI layout test ran on laptops only, for
    four phases. In the lint job, unless JOBS names the job of its own that
    runs it -- and then in THAT job, not merely somewhere in ci.yml. And a
    stage a game runs has to run in a game's CI: its step may not be gated to
    the framework."""

    COVERED_BY = {"fmt-check": "clang-format", "smoke": "render_check.sh"}

    # The stages a job of their own runs, each with why it is not the lint job.
    # "<workflow>/<job>" is a job of another workflow than ci.yml.
    JOBS = {
        "examples": "examples",  # every example built and booted: its own runner
        "coverage": "coverage",  # a second build of every test, instrumented
        # The deep test campaign's short runs: a second instrumented tree
        # (build/fuzz), RapidCheck, Hypothesis, and the gcc build that was 70 s
        # of the lint job.
        "sanitize": "deep",
        "property": "deep",
        "fuzz": "deep",
        # A tree of its own, of 32-bit programs, and ESBMC's minutes: a job each.
        "bits32": "bits32",
        "variants": "variants",  # two more trees, one of them with link-time optimisation
        "prove": "prove",
        "ikos": "ikos",  # and IKOS's, which are its own
        # Hours of Mull and mutmut: every Sunday, one job a module.
        "mutation": "deep.yml/mutation",
    }
    # The steps of a stage that run in a job other than the stage's own, each
    # with why. A step is named by its token: the script and the words after it.
    STEP_JOBS = {
        # the examples played from tests/e2e/, beside the examples job: the
        # platformer's script alone was most of that job's fourteen minutes
        "tools/examples_build.sh e2e": "e2e",
    }
    # A step CI runs in shards: once for everything here, once a shard there.
    # `mutation.sh all` is every module `mutation.sh run` takes, one job each
    # (deep.yml lists them with `mutation.sh modules`).
    SHARDED = {"tools/mutation.sh all": "tools/mutation.sh run"}
    # The stages no CI job runs, each with why.
    NOT_A_CHECK = {"render-update": "a recording of the golden hash, not a check",
                   "e2e-update": "a recording of the e2e goldens, not a check",
                   "api-update": "a writing of the API's list, not a check",
                   # This machine's frame times, on its GPU
                   # when it has one -- a report, not a check. The budget is
                   # the perf job's, `rmp ci perf GROUP` (tools/ci/perf.sh),
                   # eight runners on the software renderer.
                   "perf": "a report of this machine's frame times, not a check"}

    def tokens(self, stage):
        out = []
        for step in stage.steps:
            if step[0] == "run":
                argv = step[1]
                for i, a in enumerate(argv):
                    if a.startswith(("tools/", "build/")) or a.endswith("_test.py"):
                        # Whole: the lint job has to run build/debug/unit_test from
                        # that folder, not merely build a target of that name --
                        # which is all a bare `unit_test` asked of it. And a
                        # script with the words that say what part of it runs:
                        # `examples_build.sh boot` is not `examples_build.sh e2e`.
                        words = []
                        for w in argv[i + 1:]:
                            if w.startswith("-") or w == "{args}":
                                break
                            words.append(w)
                        out.append(" ".join([a, *words]) if a.startswith("tools/") else a)
            elif step[0] == "build" and step[1]:
                out.append(step[1])
            elif step[0] in self.COVERED_BY:
                out.append(self.COVERED_BY[step[0]])
            elif step[0] == "render":
                out.append("render_check.sh")
        return out

    def gaps(self, jobs: dict, stages, others: dict | None = None,
             scripts: dict | None = None) -> list[str]:
        """What a stage runs and its job does not, one sentence each. `jobs`
        is ci.yml's; `others` the jobs of each other workflow JOBS names,
        read from disk when not given; `scripts` a text for a script the jobs
        run, by its path."""
        out = []
        for stage in stages:
            if stage.name in self.NOT_A_CHECK:
                continue
            for token in self.tokens(stage):
                name = self.STEP_JOBS.get(token, self.JOBS.get(stage.name, "lint"))
                workflow, here = "ci.yml", jobs
                if "/" in name:
                    workflow, name = name.split("/")
                    here = (others or {}).get(workflow)
                    if here is None:
                        here = load_workflow(self, workflow)["jobs"]
                if name not in here:
                    gap = (f"`rmp test {stage.name}` belongs to the CI job `{name}`, "
                           f"and {workflow} has none")
                    if gap not in out:
                        out.append(gap)
                    continue
                # A stage the game runs too needs a step the game's CI runs.
                usable = [code for is_gated, code in job_steps(here, name, scripts)
                          if not is_gated or stage.scope == "framework"]
                if not any(self.SHARDED.get(token, token) in code for code in usable):
                    out.append(f"`rmp test {stage.name}` runs {token} and the CI job "
                               f"`{name}` does not" +
                               ("" if stage.scope == "framework" else " in a game"))
        return out

    def test_every_stage_has_its_step_in_its_job(self):
        jobs = load_workflow(self, "ci.yml")["jobs"]
        self.assertTrue(any("actionlint" in code for _, code in lint_steps(self)),
                        "the lint job did not parse")
        self.assertFalse(gated(jobs["lint"].get("if")), "the lint job itself is framework-only")
        self.assertEqual(self.gaps(jobs, rmp.STAGES), [])

    def test_the_map_names_stages_that_exist(self):
        names = {s.name for s in rmp.STAGES}
        self.assertEqual(set(self.JOBS) - names, set())
        self.assertEqual(set(self.NOT_A_CHECK) - names, set())
        steps = {token for s in rmp.STAGES if s.name not in self.NOT_A_CHECK
                 for token in self.tokens(s)}
        self.assertEqual(set(self.STEP_JOBS) - steps, set(),
                         "STEP_JOBS names a step no stage of `rmp test` runs")
        self.assertEqual(set(self.SHARDED) - steps, set(),
                         "SHARDED names a step no stage of `rmp test` runs")

    def test_the_examples_stage_is_its_two_halves_in_their_two_jobs(self):
        """`rmp test examples` plays everything; CI splits it over two jobs, and
        neither may do the other's half too -- the boot run does not play the
        scripts, and the e2e job does not boot the examples a second time."""
        jobs = load_workflow(self, "ci.yml")["jobs"]
        stage = next(s for s in rmp.STAGES if s.name == "examples")
        self.assertEqual([t for t in self.tokens(stage) if "examples_build" in t],
                         ["tools/examples_build.sh boot", "tools/examples_build.sh e2e"])
        def runs(job):
            return [code for _, code in job_steps(jobs, job) if "examples_build.sh" in code]
        self.assertEqual(len(runs("examples")), 1)
        self.assertEqual(len(runs("e2e")), 1)
        self.assertRegex(runs("examples")[0], r"tools/examples_build\.sh boot\s*$")
        self.assertRegex(runs("e2e")[0], r"tools/examples_build\.sh e2e\s*$")

    def test_a_stage_whose_step_left_its_job_is_a_gap(self):
        """Seen red, each way it can go wrong: the coverage step taken out of
        the coverage job, the report's tests moved to the lint job (somewhere
        in ci.yml, and not in the job the map says), the job deleted, and the
        same for a stage of the lint job."""
        # A job's steps are its script's now (tools/ci/<job>.sh): a step
        # taken out is a line taken out there.
        def without(job, *needles):
            rel = f"tools/ci/{job}.sh"
            text = (REPO / rel).read_text()
            kept = [line for line in text.splitlines(keepends=True)
                    if not any(n in line for n in needles)]
            self.assertLess(len(kept), len(text.splitlines()), f"{rel} has no {needles}")
            return {rel: "".join(kept)}

        jobs = copy.deepcopy(load_workflow(self, "ci.yml")["jobs"])
        self.assertEqual(self.gaps(jobs, rmp.STAGES,
                                   scripts=without("coverage", "tools/coverage_check.sh")),
                         ["`rmp test coverage` runs tools/coverage_check.sh and the CI job "
                          "`coverage` does not"])

        jobs["lint"]["steps"].append({"run": "python3 -m unittest discover -s tests -p "
                                             "'coverage_report_test.py'"})
        self.assertEqual(self.gaps(jobs, rmp.STAGES,
                                   scripts=without("coverage", "coverage_report_test.py")),
                         ["`rmp test coverage` runs coverage_report_test.py and the CI job "
                          "`coverage` does not"])

        jobs = copy.deepcopy(load_workflow(self, "ci.yml")["jobs"])
        del jobs["coverage"]
        self.assertEqual(self.gaps(jobs, rmp.STAGES),
                         ["`rmp test coverage` belongs to the CI job `coverage`, and ci.yml "
                          "has none"])

        # A stage of the lint job is a stage of tools/ci/lint.sh: its line
        # taken out there, and its function left with nothing to run.
        lint_sh = (REPO / "tools/ci/lint.sh").read_text()
        self.assertEqual(lint_sh.count("  bash tools/seam_check.sh\n"), 1)
        jobs = copy.deepcopy(load_workflow(self, "ci.yml")["jobs"])
        self.assertEqual(self.gaps(jobs, rmp.STAGES, scripts={
            "tools/ci/lint.sh": lint_sh.replace("  bash tools/seam_check.sh\n", "")}),
                         ["`rmp test seam` runs tools/seam_check.sh and the CI job `lint` "
                          "does not"])
        # And the job that no longer runs the script at all.
        jobs["lint"]["steps"] = [st for st in jobs["lint"]["steps"]
                                 if "rmp ci lint" not in str(st.get("run", ""))]
        self.assertIn("`rmp test seam` runs tools/seam_check.sh and the CI job `lint` "
                      "does not", self.gaps(jobs, rmp.STAGES))

        # A step the map sends to a job of its own: the e2e half, gone from
        # its job, moved into the examples job's, and its job deleted.
        jobs = copy.deepcopy(load_workflow(self, "ci.yml")["jobs"])
        no_e2e = without("e2e", "tools/examples_build.sh e2e")
        self.assertEqual(self.gaps(jobs, rmp.STAGES, scripts=no_e2e),
                         ["`rmp test examples` runs tools/examples_build.sh e2e and the CI "
                          "job `e2e` does not"])
        jobs["examples"]["steps"].append({"run": "bash tools/examples_build.sh e2e"})
        self.assertEqual(self.gaps(jobs, rmp.STAGES, scripts=no_e2e),
                         ["`rmp test examples` runs tools/examples_build.sh e2e and the CI "
                          "job `e2e` does not"])
        jobs = copy.deepcopy(load_workflow(self, "ci.yml")["jobs"])
        del jobs["e2e"]
        self.assertEqual(self.gaps(jobs, rmp.STAGES),
                         ["`rmp test examples` belongs to the CI job `e2e`, and ci.yml has "
                          "none"])

        # The examples job back to the whole script: it would play the scripts
        # as well, and it no longer runs the half the map gives it.
        jobs = copy.deepcopy(load_workflow(self, "ci.yml")["jobs"])
        examples_sh = (REPO / "tools/ci/examples.sh").read_text()
        self.assertEqual(examples_sh.count("bash tools/examples_build.sh boot\n"), 1)
        self.assertEqual(self.gaps(jobs, rmp.STAGES, scripts={
            "tools/ci/examples.sh": examples_sh.replace("bash tools/examples_build.sh boot\n",
                                                        "bash tools/examples_build.sh\n")}),
                         ["`rmp test examples` runs tools/examples_build.sh boot and the CI "
                          "job `examples` does not"])

        # The deep job's: the gcc build of the unit tests, back in lint and not
        # in deep, is a gap of the deep job's -- and a job of another workflow.
        jobs = copy.deepcopy(load_workflow(self, "ci.yml")["jobs"])
        jobs["lint"]["steps"].append({"run": "bash tools/test_locales.sh build/test-locales\n"
                                             "bash tools/sanitize_check.sh"})
        self.assertEqual(self.gaps(jobs, rmp.STAGES, scripts=without(
            "deep", "tools/sanitize_check.sh", "build/test-locales")),
                         [f"`rmp test sanitize` runs {token} and the CI job `deep` does not"
                          for token in ("tools/test_locales.sh build/test-locales",
                                        "build/test-locales", "tools/sanitize_check.sh")])
        deep = copy.deepcopy(load_workflow(self, "deep.yml")["jobs"])
        deep["mutation"]["steps"] = [st for st in deep["mutation"]["steps"]
                                     if "rmp ci nightly mutation" not in str(st.get("run", ""))]
        self.assertEqual(self.gaps(load_workflow(self, "ci.yml")["jobs"], rmp.STAGES,
                                   {"deep.yml": deep}),
                         ["`rmp test mutation` runs tools/mutation.sh all and the CI job "
                          "`mutation` does not"])
        del deep["mutation"]
        self.assertEqual(self.gaps(load_workflow(self, "ci.yml")["jobs"], rmp.STAGES,
                                   {"deep.yml": deep}),
                         ["`rmp test mutation` belongs to the CI job `mutation`, and deep.yml "
                          "has none"])

        # A stage a game runs, whose step only the framework runs: in the
        # script's STAGES, and the step that runs the script gated in YAML.
        self.assertEqual(lint_sh.count('"all licences"'), 1)
        self.assertEqual(self.gaps(load_workflow(self, "ci.yml")["jobs"], rmp.STAGES, scripts={
            "tools/ci/lint.sh": lint_sh.replace('"all licences"', '"framework licences"')}),
                         ["`rmp test config` runs tools/license_db.py and the CI job `lint` "
                          "does not in a game"])
        jobs = copy.deepcopy(load_workflow(self, "ci.yml")["jobs"])
        for step in jobs["lint"]["steps"]:
            if "rmp ci lint" in str(step.get("run", "")):
                step["if"] = "needs.config.outputs.framework == 'true'"
        self.assertIn("`rmp test config` runs tools/license_db.py and the CI job `lint` "
                      "does not in a game", self.gaps(jobs, rmp.STAGES))


class EveryTestModuleRunsTest(unittest.TestCase):
    """A file of tests that no stage runs is tests that never run: it passes
    in silence, everywhere, for good -- the 105-test suite that quietly ran
    72, one file at a time. Every tests/*_test.py is found by the discover
    pattern of a stage of `rmp test`, and StagesAgreeWithLintTest holds that
    stage to its CI job. Seen red on tests/gates_red_test.py, which had no
    stage the day it was written."""

    @staticmethod
    def patterns() -> list[str]:
        out = []
        for stage in rmp.STAGES:
            for step in stage.steps:
                argv = step[1] if step[0] == "run" else []
                if "discover" in argv and "-p" in argv:
                    out.append(argv[argv.index("-p") + 1])
        return out

    def test_every_test_module_is_some_stages(self):
        import fnmatch
        patterns = self.patterns()
        self.assertIn("rmp_test.py", patterns, "the scan found no stage's pattern")
        modules = sorted(p.name for p in (REPO / "tests").glob("*_test.py"))
        self.assertEqual([m for m in modules
                          if not any(fnmatch.fnmatch(m, p) for p in patterns)], [])


class PropertyStageTest(unittest.TestCase):
    """`rmp test property` reads the public headers with clang -- the
    resilience list of tests/campaign_test.py -- and they include
    rmp/generated/config.h, which only a configure writes. Run alone on a
    fresh checkout, the stage failed on its first step until the configure
    came first."""

    def test_the_configure_comes_before_the_campaign_gates(self):
        steps = next(s for s in rmp.STAGES if s.name == "property").steps
        configure = [i for i, step in enumerate(steps) if step[0] == "configure"]
        campaign = [i for i, step in enumerate(steps)
                    if step[0] == "run" and "campaign_test.py" in step[1]]
        self.assertTrue(configure and campaign, steps)
        self.assertLess(configure[0], campaign[0], steps)


class CiModeTest(unittest.TestCase):
    """One ci.yml for the framework and for every game: what a game does not
    have is skipped by the mode, and nothing a game's CI runs is missing from
    the game."""

    # Named by an ungated step and absent from a game, on purpose: each is
    # only ever probed for, with these words, and the reason says what happens
    # without it.
    OPTIONAL = {
        "tests/fixtures/render_hash.txt": (
            "-f tests/fixtures/render_hash.txt",
            "the framework's golden frame: compared only where it exists"),
        "tests/prove": (
            "compgen -G 'tests/prove/*.cpp'",
            "a game's own proofs: proved where its author wrote some"),
        **dict.fromkeys(("tests/stack_canary.cpp", "tools/stack_check.sh"), (
            ("-f tests/stack_canary.cpp", 'Test-Path "tests/stack_canary.cpp"'),
            "the framework's canary of the stack running out, and what reads it")),
    }

    PATH_RE = re.compile(r"(?<![\w.$/-])((?:tools|tests|cmake|examples|\.github/scripts)"
                         r"[/\\][\w./\\-]*\w)")

    CONFIG_SH = REPO / "tools" / "ci" / "config.sh"

    def config_step(self):
        """The config job's step: tools/ci/config.sh, handed the run's facts
        through its environment -- each named here, or the script would read
        an empty one and quietly take the branch for "not asked"."""
        config = load_workflow(self, "ci.yml")["jobs"]["config"]
        step = next(s for s in config["steps"] if s.get("id") == "o")
        self.assertEqual(step["run"].strip(), "./rmp ci config")
        self.assertEqual(step["env"]["RMP_CI_REF_TYPE"], "${{ github.ref_type }}")
        self.assertEqual(step["env"]["RMP_CI_FULL"], "${{ inputs.full }}")
        self.assertEqual(step["env"]["RMP_CI_ONLY"], "${{ inputs.targets }}")
        self.assertEqual(step["env"]["RMP_CI_IMAGE"], "${{ inputs.image_digest }}")
        self.assertEqual(config["outputs"]["framework"], "${{ steps.o.outputs.framework }}")
        return step

    def mode_block(self):
        self.config_step()
        script = self.CONFIG_SH.read_text()
        self.assertIn("set -euo pipefail", script)
        m = re.search(r"(?ms)^MODE=\$\(python3 tools/rmp\.py --mode\)\n.*?^esac\n", script)
        self.assertIsNotNone(m, "tools/ci/config.sh does not read tools/rmp.py --mode")
        return m.group(0)

    def run_mode(self, said: str, code: int = 0):
        with tempfile.TemporaryDirectory() as tmp:
            stub = Path(tmp) / "python3"
            stub.write_text(f"#!/bin/sh\nprintf '%s\\n' '{said}'\nexit {code}\n")
            stub.chmod(0o755)
            out = Path(tmp) / "out"
            out.write_text("")
            lib = REPO / "tools" / "ci" / "lib.sh"
            got = subprocess.run(["bash", "-c", f"set -euo pipefail\n. '{lib}'\n" +
                                  self.mode_block()],
                                 capture_output=True, text=True,
                                 env=dict(os.environ, PATH=f"{tmp}:{os.environ['PATH']}",
                                          GITHUB_ACTIONS="true", GITHUB_OUTPUT=str(out),
                                          RMP_CI_DIR=str(Path(tmp) / "ci")))
            return got.returncode, out.read_text()

    def test_the_mode_is_one_of_two_words_or_the_run_stops(self):
        self.assertEqual(self.run_mode("framework"), (0, "framework=true\n"))
        self.assertEqual(self.run_mode("game"), (0, "framework=false\n"))
        for said, code in (("", 0), ("Framework", 0), ("game framework", 0),
                           ("framework", 1), ("game", 2)):
            with self.subTest(said=said, code=code):
                status, out = self.run_mode(said, code)
                self.assertNotEqual(status, 0)
                self.assertEqual(out, "")

    def run_tag_gate(self, ref_type, mode):
        """The config job's tag check, run with a python3 that refuses
        --strict-release the way configure.py does on a placeholder id."""
        self.config_step()
        lines = self.CONFIG_SH.read_text().splitlines()
        at = [i for i, line in enumerate(lines) if "--strict-release" in line]
        self.assertEqual(len(at), 1, "tools/ci/config.sh does not check a tag's ids")
        self.assertEqual(lines[at[0]].strip(), "python3 tools/configure.py --check --strict-release")
        start = max(i for i in range(at[0]) if lines[i].lstrip().startswith("if "))
        end = next(i for i in range(at[0], len(lines)) if lines[i].strip() == "fi")
        block = "\n".join(lines[start:end + 1])
        with tempfile.TemporaryDirectory() as tmp:
            stub = Path(tmp) / "python3"
            stub.write_text('#!/bin/sh\necho "$*" >> "$(dirname "$0")/calls"\n'
                            'case "$*" in *--strict-release*) exit 1 ;; esac\n')
            stub.chmod(0o755)
            got = subprocess.run(["bash", "-c", "set -euo pipefail\n" + block],
                                 env=dict(os.environ, PATH=f"{tmp}:{os.environ['PATH']}",
                                          MODE=mode, RMP_CI_REF_TYPE=ref_type),
                                 capture_output=True, text=True)
            calls = (Path(tmp) / "calls").read_text() if (Path(tmp) / "calls").exists() else ""
        return got.returncode, calls

    def test_a_games_tag_refuses_placeholder_ids(self):
        """The README says a tag build refuses com.example.* ids. Only
        `rmp deploy` did; a tag pushed by hand went through."""
        self.assertEqual(self.run_tag_gate("tag", "game"),
                         (1, "tools/configure.py --check --strict-release\n"))
        self.assertEqual(self.run_tag_gate("tag", "framework"), (0, ""))
        self.assertEqual(self.run_tag_gate("branch", "game"), (0, ""))
        readme = " ".join((REPO / "README.md").read_text().split())
        self.assertIn("the build is refused while your application id is still `com.example.*`",
                      readme)

    def test_the_framework_jobs_are_gated_and_release_tells_skipped_apart(self):
        jobs = load_workflow(self, "ci.yml")["jobs"]
        release = " ".join(jobs["release"]["if"].split())
        # Every job of the framework's own, read off the file: a new one that
        # the release does not wait for is a check a tag can skip.
        own = sorted(name for name, job in jobs.items() if gated(job.get("if")))
        self.assertEqual(own, ["bits32", "coverage", "deep", "docs", "e2e", "examples", "ikos",
                               "perf", "prove", "rmp_new", "tidy", "variants"])
        for name in own:
            with self.subTest(job=name):
                self.assertTrue(gated(jobs[name].get("if")))
                self.assertIn(name, jobs["release"]["needs"])
                self.assertIn(f"(needs.{name}.result == 'success' || "
                              f"(needs.config.outputs.framework == 'false' && "
                              f"needs.{name}.result == 'skipped'))", release)
        self.assertIn("needs.lint.result == 'success'", release)

    def test_windows_is_told_which_it_is(self):
        windows = load_workflow(self, "_windows.yml")
        on = windows.get("on", windows.get(True))   # YAML 1.1 reads `on` as True
        spec = on["workflow_call"]["inputs"]["framework"]
        self.assertEqual((spec["type"], spec["required"], "default" in spec),
                         ("boolean", True, False))
        ci = load_workflow(self, "ci.yml")["jobs"]["windows"]["with"]["framework"]
        self.assertEqual(ci, "${{ needs.config.outputs.framework == 'true' }}")
        canary = load_workflow(self, "canary.yml")["jobs"]["windows"]["with"]["framework"]
        self.assertIs(canary, True)

    def offences(self, tracked, replaced=None):
        """What a game's CI would reach for and not find. `replaced` stands a
        text in for a workflow file, for the test that sees this go red."""
        yaml = require_yaml(self)
        found = []
        for wf in sorted(WORKFLOWS.glob("*.yml")):
            rel = wf.relative_to(REPO).as_posix()
            if rmp.classify(rel)[0] != "include":
                continue
            data = yaml.safe_load((replaced or {}).get(wf.name) or wf.read_text())
            for job_name, job in (data.get("jobs") or {}).items():
                if gated(job.get("if")):
                    continue
                uses = str(job.get("uses", ""))
                if uses.startswith("./") and rmp.classify(uses[2:])[0] != "include":
                    found.append(f"{rel}: job {job_name} calls {uses}")
                for step in job.get("steps") or []:
                    if gated(step.get("if")):
                        continue
                    code = code_lines(str(step.get("run", "")))
                    code += " " + " ".join(str(v) for v in (step.get("with") or {}).values())
                    code += "\n" + ci_scripts_code(code, replaced, game=True)
                    where = f"{rel}: {job_name} / {step.get('name', step.get('uses'))}"
                    # `rmp ci JOB` is tools/ci/JOB.sh, and a game without it
                    # is told there is no such job.
                    for named in dict.fromkeys(re.findall(r"\brmp(?:\.ps1|\.cmd)? ci ([a-z0-9_]+)",
                                                          code)):
                        script = ci_script_rel(named) or f"tools/ci/{named}.sh"
                        if rmp.classify(script) and rmp.classify(script)[0] != "include":
                            found.append(f"{where} runs {script}, which a game does not get")
                    if re.search(r"(?<![\w/.-])examples(?![\w/-])", code):
                        found.append(f"{where} uses examples/")
                    for path in self.PATH_RE.findall(code):
                        path = path.replace("\\", "/").rstrip("/")
                        if path in self.OPTIONAL:
                            asks = self.OPTIONAL[path][0]
                            if not any(a in code for a in ([asks] if isinstance(asks, str) else asks)):
                                found.append(f"{where} reads {path} without asking if it is there")
                            continue
                        under = [t for t in tracked if t == path or t.startswith(path + "/")]
                        if not under:
                            continue    # generated, or build output
                        if not any(rmp.classify(t)[0] in ("include", "rename") for t in under):
                            found.append(f"{where} uses {path}, which a game does not get")
        return found

    def test_a_game_gets_every_file_its_ci_uses(self):
        tracked = [p for _, _, p in rmp.tracked(REPO)]
        self.assertEqual(self.offences(tracked), [])

    def test_the_check_sees_each_kind_of_mistake(self):
        """Seen red: the same check with one gate or guard taken away."""
        tracked = [p for _, _, p in rmp.tracked(REPO)]
        # (file, before, after, what is said, how many jobs say it: a
        # script's mistake is in every job that runs it).
        cases = [
            ("tools/ci/lint.sh", '"framework seam"', '"all seam"',
             "ci.yml: lint / rmp ci lint uses tools/seam_check.sh, "
             "which a game does not get", 1),
            ("ci.yml", "  rmp_new:\n    needs: config\n"
                       "    if: needs.config.outputs.framework == 'true'\n",
             "  rmp_new:\n    needs: config\n",
             "ci.yml: rmp_new / rmp ci rmp_new runs tools/ci/rmp_new.sh, "
             "which a game does not get", 1),
            ("tools/ci/windows_native.ps1",
             '    if (-not (is_framework)) { Write-Host "  skip: a game has no examples/"; return }\n',
             "",
             "_windows.yml: x64 / rmp ci windows_native x64 uses examples/", 1),
            ("tools/ci/apple.sh", "install_sh() {\n  is_framework || return 0\n", "install_sh() {\n",
             "_apple.yml: build / rmp ci apple macos uses tools/install.sh, "
             "which a game does not get", 1),
            ("tools/ci/lint.sh", "if ! compgen -G 'tests/prove/*.cpp' > /dev/null; then",
             "if false; then",
             "lint / rmp ci lint reads tests/prove without asking if it is there", 2),
            ("tools/ci/alpine.sh", "if [ -f tests/fixtures/render_hash.txt ]; then",
             "if true; then",
             "reads tests/fixtures/render_hash.txt without asking if it is there", 9),
        ]
        for name, before, after, says, jobs in cases:
            with self.subTest(file=name, says=says):
                path = (REPO / name) if "/" in name else (WORKFLOWS / name)
                original = path.read_text()
                self.assertEqual(original.count(before), 1)
                found = self.offences(tracked, {name: original.replace(before, after)})
                self.assertEqual(len([f for f in found if says in f]), jobs, found)


class MachineReadableTest(unittest.TestCase):
    """What the docs site reads from rmp: every command and stage as JSON, and
    the list of what a new game gets."""

    def test_help_json_is_every_command_and_stage(self):
        code, out, _ = call(["help", "--json"])
        self.assertEqual(code, 0)
        data = json.loads(out)
        self.assertEqual([c["name"] for c in data["commands"]], list(rmp.COMMANDS))
        self.assertEqual([s["name"] for s in data["stages"]], [s.name for s in rmp.STAGES])
        for c in data["commands"]:
            with self.subTest(command=c["name"]):
                self.assertTrue(c["examples"])
                self.assertEqual(c["framework_only"], rmp.COMMANDS[c["name"]].framework_only)

    def test_new_list_is_the_manifest(self):
        code, out, _ = call(["new", "--list"])
        self.assertEqual(code, 0)
        listed = out.split()
        self.assertEqual(listed, rmp.new_game_paths(rmp.tracked(REPO)))
        self.assertIn("README.md", listed)
        self.assertIn("thirdparty/rmp/LICENSE", listed)
        self.assertNotIn("LICENSE", listed)
        self.assertNotIn("tests/configure_test.py", listed)

    def test_new_list_refuses_a_file_nobody_classified(self):
        """Found by tests/rmp_property_test.py: `rmp new --list` with a tracked
        file the manifest does not classify -- the moment a framework
        developer adds one, and asks what a game would get -- was a TypeError.
        It refuses as `rmp new` does, naming the file."""
        listed = [("100644", "0" * 40, "CMakeLists.txt"), ("100644", "0" * 40, "notes.txt")]
        with unittest.mock.patch.object(rmp, "tracked", lambda framework: listed):
            code, out, err = call(["new", "--list"])
        self.assertEqual(code, rmp.FAILED, out + err)
        self.assertIn("notes.txt is not in rmp new's manifest. This is a bug in the framework.",
                      out)
        self.assertNotIn("CMakeLists.txt\n", out)

    def test_a_closed_pipe_is_not_a_traceback(self):
        got = subprocess.run(f"{sys.executable} {RMP_PY} new --list | head -1", shell=True,
                             cwd=REPO, capture_output=True, text=True)
        self.assertEqual(got.stderr, "")
        self.assertEqual(len(got.stdout.splitlines()), 1)


class DocsTest(unittest.TestCase):
    """What the files say about the command is true. `just` is gone, and
    every `rmp ...` a document, a comment or a workflow shows is a command
    that exists, with an argument it takes: a stage for `rmp test`, an example
    for `rmp example`. A help page that names a command it does not have is
    the kind of lie nobody finds until they type it."""

    # The two words that may still be written down: this file names them to
    # forbid them.
    JUST = re.compile(r"\bjust (run|test|dev|rel|fmt|lint|example|push|deploy|clean|pack|"
                      r"unpack|web|android)\b|\bJustfile\b")

    def texts(self):
        for path in rmp_tracked_files():
            # thirdparty/ is other people's text -- except the notes there that
            # are ours: FROZEN_VERSIONS.md and the PATCHES.md files. Skipping
            # the whole folder is how `just fmt check` survived in one of them.
            ours = path == "thirdparty/FROZEN_VERSIONS.md" or path.endswith("/PATCHES.md")
            if (path.startswith("thirdparty/") and not ours) or path == "tests/rmp_test.py":
                continue
            try:
                yield path, (REPO / path).read_text(encoding="utf-8")
            except (UnicodeDecodeError, IsADirectoryError, FileNotFoundError):
                continue

    def test_no_just_is_left(self):
        found = [f"{path}:{text.count(chr(10), 0, m.start()) + 1}: {m.group(0)}"
                 for path, text in self.texts() for m in self.JUST.finditer(text)]
        self.assertEqual(found, [])

    def shown(self, path, text):
        """(line, words) for every rmp command line the text shows."""
        out = []
        lines = text.splitlines()
        fenced = False
        for n, line in enumerate(lines, 1):
            if line.lstrip().startswith("```"):
                fenced = not fenced
                continue
            for m in re.finditer(r"`\.?/?rmp ([^`]+)`", line):
                out.append((n, m.group(1).split()))
            if path.endswith(".md") and fenced:
                m = re.match(r"\s*\.?/?rmp ((?:[^\s#]+ ?)+)", line)
                if m:
                    out.append((n, m.group(1).split()))
            # A command listing in a comment: `#   rmp fmt check    what CI runs`.
            m = re.match(r"\s*(?:#|//)\s+rmp ([a-z-]+(?: [^\s]+)?)\s{2,}\S", line)
            if m:
                out.append((n, m.group(1).split()))
            # And in a workflow's run: block, a line that runs it.
            m = re.match(r"\s*\.?/?rmp ([a-z-]+(?: [^\s;|&>]+)*)", line)
            if m and path.startswith(".github/workflows/"):
                out.append((n, m.group(1).split()))
        return out

    def problem(self, words, examples):
        # A bare `rmp deploy` in prose names the command; only what is given
        # to it can be wrong.
        words = [w.rstrip("\\") for w in words]
        command, rest = words[0], words[1:]
        if command not in rmp.COMMANDS:
            return f"there is no `rmp {command}`"
        usage = rmp.COMMANDS[command].usage.split()[1:]
        if not rest:
            return None
        arg = rest[0]
        if arg.startswith(("<", "[")) or arg.isupper() or not usage:
            return None if usage else f"`rmp {command}` takes no argument"
        slot = usage[0].strip("[]")
        if slot == "stage":
            ok = arg in {s.name for s in rmp.STAGES}
        elif slot == "name":
            ok = arg in examples or arg.removeprefix("examples/") in examples \
                or any(e.endswith("/" + arg) for e in examples)
        elif slot == "command":
            ok = arg in rmp.COMMANDS
        elif slot.isupper():
            ok = True
        else:
            ok = arg in slot.split("|")  # [release|windows]: either word
        return None if ok else f"`rmp {command}` does not take {arg!r}"

    def test_every_command_shown_exists(self):
        examples = set(rmp.examples(rmp.Ctx(REPO)))
        self.assertIn("games/01_pong", examples)
        checked, wrong = 0, []
        for path, text in self.texts():
            for n, words in self.shown(path, text):
                checked += 1
                why = self.problem(words, examples)
                if why:
                    wrong.append(f"{path}:{n}: rmp {' '.join(words)} -- {why}")
        self.assertEqual(wrong, [])
        self.assertGreater(checked, 60, "the scan found almost nothing; did it stop matching?")

    def test_the_check_sees_a_wrong_command(self):
        examples = {"games/01_pong"}
        for words in (["tset"], ["test", "unit-tests"], ["build", "relase"],
                      ["example", "02_pong"], ["help", "nope"], ["clean", "all"]):
            with self.subTest(words=words):
                self.assertIsNotNone(self.problem(words, examples))
        for words in (["test"], ["test", "smoke"], ["build", "release"], ["example", "01_pong"],
                      ["deploy", "1.2.0"], ["new", "my_game"], ["help", "deploy"]):
            with self.subTest(words=words):
                self.assertIsNone(self.problem(words, examples))
        text = "Run it: `rmp exampel 01_pong`.\n```bash\nrmp tset\n```\n#   rmp fmt chek    x\n"
        self.assertEqual([w for _, w in self.shown("x.md", text)],
                         [["exampel", "01_pong"], ["tset"], ["fmt", "chek"]])


def rmp_tracked_files():
    got = subprocess.run(["git", "-c", "safe.directory=*", "ls-files", "-z"], cwd=REPO,
                         capture_output=True, text=True, check=True)
    return [p for p in got.stdout.split("\0") if p]


class ClangdConfigTest(unittest.TestCase):
    """.clangd keeps clangd quiet in the framework's code and nowhere else: a
    game's own files are diagnosed, include/rmp/, src/rmp/ and what is
    vendored are not."""

    TEXT = (REPO / ".clangd").read_text(encoding="utf-8")

    def quiet_patterns(self):
        """The PathMatch regexes of the fragment that suppresses everything."""
        for fragment in self.TEXT.split("\n---\n"):
            if re.search(r'^\s+Suppress:\s*"\*"', fragment, re.M):
                block = re.search(r"PathMatch:\n((?:\s+- .+\n)+)", fragment)
                self.assertIsNotNone(block, "the quiet fragment names no PathMatch")
                return [re.compile(line.strip()[2:]) for line in block.group(1).splitlines()]
        self.fail(".clangd has no fragment that suppresses every diagnostic")

    def quiet(self, path):
        return any(p.fullmatch(path) for p in self.quiet_patterns())

    def test_every_quiet_pattern_names_a_tracked_file(self):
        files = rmp_tracked_files()
        for pattern in self.quiet_patterns():
            with self.subTest(pattern=pattern.pattern):
                self.assertTrue(any(pattern.fullmatch(f) for f in files),
                                f"{pattern.pattern} matches nothing the repository tracks")

    def test_the_framework_is_quiet(self):
        for path in ("include/rmp/ui.h", "src/rmp/scene/collision.cpp", "src/rmp/internal.h",
                     "thirdparty/raylib/src/rcore.c", "raymob/app/src/main/cpp/main.c",
                     "tests/smoke_test.h"):
            with self.subTest(path=path):
                self.assertTrue(self.quiet(path))

    def test_the_games_code_is_diagnosed(self):
        # What `rmp new` gives a game to write in, and the framework's own
        # examples and tests, which nobody vendors.
        for path in ("src/main.cpp", "src/scenes/main_menu.cpp", "src/scenes/main_menu.h",
                     "src/objects/player.cpp", "include/player.h", "tests/game/game_test.cpp",
                     "examples/games/01_pong/src/main.cpp", "tests/collision_test.cpp",
                     "src/rmpx/x.cpp", "my_include/rmp/x.h"):
            with self.subTest(path=path):
                self.assertFalse(self.quiet(path))

    def test_the_quiet_fragment_indexes_nothing_and_tidies_nothing(self):
        fragment = next(f for f in self.TEXT.split("\n---\n") if "PathMatch" in f)
        for line in ('ClangTidy:\n    Remove: "*"', "Background: Skip",
                     "UnusedIncludes: None", "MissingIncludes: None"):
            with self.subTest(line=line):
                self.assertIn(line, fragment)

    def test_the_editor_tolerates_what_the_compiler_does_not_decide(self):
        # A Visual Studio STL newer than clangd, and -Werror: neither is an
        # error in the editor.
        self.assertIn("-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH", self.TEXT)
        self.assertRegex(self.TEXT, r'Remove:\n(?:\s+(?:#.*|- .+)\n)*\s+- "-Werror"\n')

    def test_the_editor_follows_lifetimes(self):
        """What a Debug build with clang 23 asks for (CMakeLists.txt), in the editor whatever
        compiler builds the game. On tests/fixtures/lifetimes/mistakes.cpp clangd 23 says 19 more
        with them, and 22 the same 15 as without: a flag it does not know is not an error."""
        flags = ("-Wlifetime-safety", "-Wno-lifetime-safety-invalidation")
        added = re.search(r"\n  Add:\n((?:    .+\n)+)", self.TEXT)
        self.assertIsNotNone(added)
        cmake = (REPO / "CMakeLists.txt").read_text()
        for flag in (*flags, "-Wno-unknown-warning-option"):
            with self.subTest(flag=flag):
                self.assertIn(f'- "{flag}"\n', added[1])
        self.assertIn(" ".join(flags), " ".join(cmake.split()))

    def test_the_editor_finds_what_a_proof_is_written_with(self):
        """No build compiles tests/prove/, so clangd takes the flags of the file it is most
        like, and said "'prove.h' file not found" and every name after it. Its folders are
        written from build/debug, where the commands are run (seen with clangd 23 on a game
        made by `rmp new`: 7 errors, then none)."""
        fragment = next(f for f in self.TEXT.split("\n---\n") if "PathMatch: tests/prove/.*" in f)
        folders = re.findall(r'- "-I(\S+)"', fragment)
        self.assertEqual(folders, ["../../src", "../../tools/prove_lib"])
        for folder in folders:
            with self.subTest(folder=folder):
                self.assertTrue((REPO / "build" / "debug" / folder).resolve().is_dir())
        self.assertIn("CompilationDatabase: build/debug", self.TEXT)
        self.assertTrue((REPO / "tools" / "prove_lib" / "prove.h").is_file())
        # A proof includes a .cpp on purpose, and is the author's: nothing else is hushed.
        self.assertIn("Remove: bugprone-suspicious-include", fragment)
        self.assertNotIn("Suppress", fragment)
        self.assertFalse(self.quiet("tests/prove/damage.cpp"))

    def ignored_headers(self):
        """IgnoreHeader's regexes, as clangd uses them: a match at the end of
        the header's path, its slashes forward."""
        block = re.search(r"IgnoreHeader:\n((?:\s+- .+\n)+)", self.TEXT)
        self.assertIsNotNone(block, ".clangd tells the include cleaner to ignore no header")
        return [re.compile("(" + line.strip()[2:] + ")$") for line in block.group(1).splitlines()]

    def ignored(self, path):
        return any(p.search(path) for p in self.ignored_headers())

    def test_the_include_cleaner_is_quiet_about_the_framework(self):
        # Seen with clangd 18 and 22 on a game made by `rmp new`: a file that
        # includes rmp/object.h for DrawCircleV() alone was told "Included
        # header object.h is not used directly", and with MissingIncludes on,
        # "No header providing Vector2 is directly included" on every raylib
        # call -- and raylib.h is a header a game never includes.
        fragment = self.TEXT.split("\n---\n")[0]
        self.assertIn("IgnoreHeader:", fragment, "the game's files are the first fragment's")
        for path in ("/home/me/game/include/rmp/object.h", "C:/game/include/rmp/ui.h",
                     "/g/include/rmp/generated/config.h", "/g/thirdparty/raylib/src/raylib.h",
                     "/g/thirdparty/raylib/src/raymath.h", "/g/thirdparty/raylib-cpp/Vector2.hpp"):
            with self.subTest(path=path):
                self.assertTrue(self.ignored(path))

    def test_the_include_cleaner_still_reads_the_games_headers(self):
        for path in ("/home/me/game/include/player.h", "/g/src/scenes/main_menu.h",
                     "/g/src/objects/rmp/x.h", "/g/include/rmpx/x.h", "/usr/include/c++/13/vector",
                     "/g/tests/game/helpers.h", "/g/my_thirdparty/x.h"):
            with self.subTest(path=path):
                self.assertFalse(self.ignored(path))

    def test_every_ignored_header_pattern_names_a_tracked_header(self):
        headers = ["/x/" + f for f in rmp_tracked_files()
                   if f.endswith((".h", ".hpp")) and not f.startswith("tests/")]
        for pattern in self.ignored_headers():
            with self.subTest(pattern=pattern.pattern):
                self.assertTrue(any(pattern.search(h) for h in headers),
                                f"{pattern.pattern} matches no header the repository tracks")

    def test_the_games_tests_are_in_the_database_without_build_tests(self):
        """cmake/game_tests.cmake defines game_test in a tree configured
        without BUILD_TESTS, out of `all`: tests/game/*.cpp are in
        compile_commands.json from the first `rmp build`, so clangd reads them
        with doctest's include path ("'doctest.h' file not found" until the
        first `rmp test`, seen with clangd 18 and 22), and nothing builds them
        unless asked. Seen red with the target under `if(BUILD_TESTS ...)`."""
        if shutil.which("cmake") is None or shutil.which("ninja") is None:
            if IN_BUILD_IMAGE:
                self.fail("the build image has cmake and ninja; this cannot skip there")
            self.skipTest("cmake or ninja is not installed")
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "src"
            for name, text in (("tests/game/menu_test.cpp", "int menu_test;\n"),
                               ("src/main.cpp", "int main() { return 0; }\n"),
                               ("src/scenes/menu.cpp", "int menu;\n"),
                               ("src/rmp/app/app.cpp", "int app;\n"),
                               ("thirdparty/doctest/doctest.h", "\n")):
                (src / name).parent.mkdir(parents=True, exist_ok=True)
                (src / name).write_text(text)
            shutil.copy(REPO / "cmake" / "game_tests.cmake", src / "game_tests.cmake")
            (src / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.20)\nproject(probe CXX)\n"
                "option(BUILD_TESTS \"\" OFF)\nadd_library(rmp INTERFACE)\n"
                "function(rmp_apply_compile_flags t)\nendfunction()\n"
                "function(rmp_apply_warnings t)\nendfunction()\n"
                "function(rmp_check_raylib t)\nendfunction()\n"
                "function(rmp_game_speed t)\nendfunction()\n"
                "include(game_tests.cmake)\n")
            for tests, in_all in (("OFF", False), ("ON", True)):
                with self.subTest(BUILD_TESTS=tests):
                    build = Path(tmp) / f"build-{tests}"
                    got = subprocess.run(["cmake", "-S", str(src), "-B", str(build), "-G", "Ninja",
                                          f"-DBUILD_TESTS={tests}",
                                          "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"],
                                         capture_output=True, text=True)
                    self.assertEqual(got.returncode, 0, got.stderr)
                    # No target at all, and CMake writes no database.
                    db = build / "compile_commands.json"
                    files = {Path(e["file"]).as_posix()
                             for e in (json.loads(db.read_text()) if db.is_file() else [])}
                    self.assertTrue(any(f.endswith("tests/game/menu_test.cpp") for f in files),
                                    sorted(files))
                    self.assertFalse(any(f.endswith("src/main.cpp") for f in files),
                                     "game_test compiled the game's main()")
                    # What building `all` runs, without running it (`-n` stops
                    # at the re-check of CONFIGURE_DEPENDS's globs).
                    plan = subprocess.run(["ninja", "-C", str(build), "-t", "commands", "all"],
                                          capture_output=True, text=True)
                    self.assertEqual(plan.returncode, 0, plan.stderr)
                    self.assertEqual("menu_test.cpp" in plan.stdout, in_all, plan.stdout)

    def test_no_script_rewrites_it(self):
        # The Android database and the scripts that pointed clangd at it are
        # gone: one .clangd, the desktop build's.
        for name in ("generate_android_commands.sh", "generate_android_commands.ps1",
                     "update_clangd.sh", "update_clangd.ps1"):
            with self.subTest(name=name):
                self.assertFalse((REPO / name).exists())


class LauncherTest(unittest.TestCase):
    """The three launchers find a Python 3.11+ and hand it every argument."""

    SH = REPO / "rmp"

    def test_they_are_ascii_and_the_sh_one_is_lf_and_executable(self):
        for name in ("rmp", "rmp.ps1", "rmp.cmd"):
            data = (REPO / name).read_bytes()
            with self.subTest(launcher=name):
                self.assertTrue(data.isascii())
                self.assertFalse(data.startswith(b"\xef\xbb\xbf"))
        self.assertTrue(self.SH.read_text().startswith("#!/bin/sh\n"))
        self.assertNotIn(b"\r", self.SH.read_bytes())
        # safe.directory: in a CI container the checkout belongs to another
        # user, and git then answers nothing at all -- which read as a launcher
        # with no eol rule.
        git = ["git", "-c", "safe.directory=*"]
        mode = subprocess.run([*git, "ls-files", "-s", "rmp"], cwd=REPO,
                              capture_output=True, text=True).stdout.split()[:1]
        if mode:   # tracked
            self.assertEqual(mode[0], "100755")
        eol = subprocess.run([*git, "check-attr", "eol", "--", "rmp"], cwd=REPO,
                             capture_output=True, text=True)
        self.assertEqual(eol.returncode, 0, eol.stderr)
        self.assertIn("eol: lf", eol.stdout)

    def shells(self):
        found = [s for s in ("sh", "bash", "dash", "zsh", "ksh", "mksh") if shutil.which(s)]
        if IN_BUILD_IMAGE:
            self.assertIn("dash", found, "the build image has no dash")
        return found

    def test_every_shell_parses_it(self):
        for shell in self.shells():
            with self.subTest(shell=shell):
                got = subprocess.run([shell, "-n", str(self.SH)], capture_output=True, text=True)
                self.assertEqual(got.returncode, 0, got.stderr)

    def test_shellcheck_reads_it_as_posix_sh(self):
        if shutil.which("shellcheck") is None:
            if IN_BUILD_IMAGE:
                self.fail("shellcheck is missing inside the build image")
            self.skipTest("shellcheck not installed")
        got = subprocess.run(["shellcheck", "-s", "sh", str(self.SH)], capture_output=True, text=True)
        self.assertEqual(got.returncode, 0, got.stdout)

    def test_every_shell_runs_help_from_anywhere(self):
        with tempfile.TemporaryDirectory() as tmp:
            want = subprocess.run([sys.executable, str(RMP_PY), "help"], cwd=tmp,
                                  capture_output=True, text=True).stdout
            self.assertTrue(want.startswith("usage: rmp"))
            for shell in self.shells():
                with self.subTest(shell=shell):
                    got = subprocess.run([shell, str(self.SH), "help"], cwd=tmp,
                                         capture_output=True, text=True)
                    self.assertEqual(got.stdout, want, got.stderr)

    def test_through_a_symlink_and_a_symlink_loop(self):
        with tempfile.TemporaryDirectory() as tmp:
            link = Path(tmp) / "rmp"
            link.symlink_to(self.SH)
            got = subprocess.run([str(link), "--mode"], cwd=REPO, capture_output=True, text=True)
            self.assertEqual(got.stdout, "framework\n")
            a, b = Path(tmp) / "a", Path(tmp) / "b"
            a.symlink_to(b)
            b.symlink_to(a)
            got = subprocess.run(["sh", str(a), "help"], cwd=tmp, capture_output=True,
                                 text=True, timeout=20)
            self.assertNotEqual(got.returncode, 0)

    def fake_bin(self, tmp, python3_works):
        bin_dir = Path(tmp) / "bin"
        bin_dir.mkdir()
        stub = bin_dir / "python3"
        if python3_works:
            stub.symlink_to(sys.executable)
        else:
            stub.write_text("#!/bin/sh\necho WRONG\nexit 1\n")
            stub.chmod(0o755)
        return bin_dir

    def test_a_python3_that_is_too_old_is_passed_over(self):
        with tempfile.TemporaryDirectory() as tmp:
            bin_dir = self.fake_bin(tmp, python3_works=False)
            (bin_dir / "python3.12").symlink_to(sys.executable)
            got = subprocess.run(["/bin/sh", str(self.SH), "--mode"], cwd=REPO,
                                 capture_output=True, text=True,
                                 env=dict(os.environ, PATH=str(bin_dir)))
            self.assertEqual(got.stdout, "framework\n", got.stderr)

    def test_no_python_is_127_and_one_clear_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            bin_dir = self.fake_bin(tmp, python3_works=False)
            got = subprocess.run(["/bin/sh", str(self.SH), "help"], cwd=REPO,
                                 capture_output=True, text=True,
                                 env=dict(os.environ, PATH=str(bin_dir)))
            self.assertEqual(got.returncode, 127)
            self.assertEqual(got.stdout, "")
            self.assertIn("needs Python 3.11 or newer", got.stderr)

    def test_arguments_arrive_intact(self):
        with tempfile.TemporaryDirectory() as tmp:
            proj = fake_project(Path(tmp) / "p")
            shutil.copy(self.SH, proj / "rmp")
            (proj / "tools" / "rmp.py").write_text(
                "import json, sys\nprint(json.dumps(sys.argv[1:]))\n")
            got = subprocess.run(["sh", str(proj / "rmp"), "a b", "", "*", "$HOME"],
                                 cwd=tmp, capture_output=True, text=True)
            self.assertEqual(json.loads(got.stdout), ["a b", "", "*", "$HOME"])

    def test_the_names_agree_with_cmake(self):
        sh_names = re.search(r"for py in ([^;]+);", self.SH.read_text()).group(1).split()
        cmake = (REPO / "cmake" / "find_python.cmake").read_text()
        cmake_names = re.search(r"foreach\(_tpl_name ([^)]+)\)", cmake).group(1).split()
        self.assertEqual(sh_names, [n for n in cmake_names if n != "py"])
        ps1 = re.findall(r"'([^']+)'", re.search(r"foreach \(\$candidate in ([^)]+)\)",
                                                   (REPO / "rmp.ps1").read_text()).group(1))
        cmd = re.findall(r'"([^"]+)"', re.search(r"for %%P in \(([^)]+)\)",
                                                   (REPO / "rmp.cmd").read_text()).group(1))
        self.assertEqual(ps1, cmd)

    def test_pwsh_parses_and_runs_it_when_there(self):
        pwsh = shutil.which("pwsh")
        if pwsh is None:
            self.skipTest("pwsh not installed; the Windows job runs it for real")
        got = subprocess.run([pwsh, "-NoProfile", "-File", str(REPO / "rmp.ps1"), "help"],
                             cwd=REPO, capture_output=True, text=True)
        self.assertTrue(got.stdout.startswith("usage: rmp"), got.stderr)


class WindowsCheckoutTest(unittest.TestCase):
    """On Windows a checkout has CRLF endings -- .gitattributes says
    `eol=native` for everything but the shell scripts -- and `rmp test config`
    has to say there what it says here. versions_check.sh read a CRLF
    FROZEN_VERSIONS.md as having no versions block at all."""

    # What versions_check.sh reads. Running the LF copy must print what the
    # real tree prints, which is what says this list is complete.
    READS = ("thirdparty/FROZEN_VERSIONS.md", "raymob/app/build.gradle",
             "raymob/build.gradle", "raymob/gradle/wrapper/gradle-wrapper.properties",
             "raymob/generated.properties", rmp.TOML, "tools/configure.py",
             "tools/license_db.py", rmp.FRAMEWORK_MARKER)

    def copy(self, root: Path, crlf: bool) -> Path:
        script = root / "tools" / "versions_check.sh"
        script.parent.mkdir(parents=True)
        shutil.copy(REPO / "tools" / "versions_check.sh", script)   # *.sh stays LF
        files = [Path(p) for p in self.READS if (REPO / p).is_file()]
        files += [p.relative_to(REPO) for p in (REPO / ".github" / "workflows").glob("*.yml")]
        for rel in files:
            data = (REPO / rel).read_bytes()
            if crlf:
                data = data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            (root / rel).write_bytes(data)
        return script

    def run_check(self, script: Path):
        got = subprocess.run([rmp.find_bash(), str(script)], capture_output=True, text=True)
        return got.returncode, got.stdout

    def test_a_crlf_checkout_says_what_an_lf_one_says(self):
        real = self.run_check(REPO / "tools" / "versions_check.sh")
        with tempfile.TemporaryDirectory() as lf, tempfile.TemporaryDirectory() as crlf:
            self.assertEqual(self.run_check(self.copy(Path(lf), crlf=False)), real,
                             "the LF copy is missing a file versions_check.sh reads")
            self.assertEqual(self.run_check(self.copy(Path(crlf), crlf=True)), real)


class ManifestTest(unittest.TestCase):
    """Every file the framework tracks is in rmp new's manifest, one way or
    the other -- so a new file forces the question of whether games get it --
    and no pattern in it is dead."""

    def entries(self):
        return rmp.tracked(REPO)

    def test_of_what_a_new_game_gets_a_few_are_templates_of_its_own(self):
        self.assertEqual({p.split("/")[0] for p in rmp.new_game_paths(self.entries()) if rmp.is_yours(p)},
                         {"README.md", rmp.TOML, "game.cmake", "src", "resources", "branding",
                          "tests"})

    def test_every_tracked_path_is_classified(self):
        unclassified = [p for _, _, p in self.entries() if rmp.classify(p) is None]
        self.assertEqual(unclassified, [])

    def test_every_test_target_a_game_lacks_is_guarded(self):
        """CMakePresets.json goes into every game, and its `lint` preset turns
        on BUILD_TESTS, BUILD_UI_TESTS and RMP_BUILD_EXAMPLES. In a game made
        with rmp new -- tests/ holds smoke_test.h and nothing else -- that
        configure stopped at "No SOURCES given to target" for unit_test,
        ui_layout_test and input_play. Every executable built from a file a
        game does not get is defined only when that file is there."""
        lines = (REPO / "CMakeLists.txt").read_text().splitlines()
        stack = []
        found = 0
        for line in lines:
            code = line.split("#", 1)[0].strip()
            if re.match(r"if\s*\(", code):
                stack.append(code)
            elif re.match(r"endif\s*\(", code) and stack:
                stack.pop()
            match = re.match(r"add_executable\((\w+)", code)
            if not match:
                continue
            target = match.group(1)
            if target not in ("unit_test", "ui_layout_test", "input_play", "platformer_play"):
                continue
            found += 1
            with self.subTest(target=target):
                self.assertTrue(any("EXISTS" in cond or "UNIT_TEST_SOURCES" in cond
                                    for cond in stack),
                                f"{target} is not guarded by the file it is built from")
        self.assertEqual(found, 4)

    def test_every_tool_and_workflow_speaks_english(self):
        """Code, comments and messages are English --
        and a game's author reads these. `rmp`, render_check.sh and the
        workflows a game runs printed the Spanish for "FAIL:", and once those
        spoke English the framework's own gates and workflows still did:
        header_check.sh, lint.sh, examples_build.sh, web-backends.yml and nine
        more. Every tool and workflow is read, a game's and the framework's
        alike, and the tests that run them -- a test expecting the old word
        keeps it alive. The word is spelt in two halves here, so that this
        test is not the one place left that says it."""
        old = "FAL" + "LA"
        scanned = game = 0
        for _, _, path in self.entries():
            if not path.startswith(("tools/", ".github/", "tests/")) and \
                    path not in ("rmp", "rmp.ps1", "rmp.cmd"):
                continue
            if path.startswith("tests/fixtures/"):
                continue
            scanned += 1
            if rmp.classify(path)[0] in ("include", "rename"):
                game += 1
            text = (REPO / path).read_text(errors="replace")
            for lineno, line in enumerate(text.splitlines(), 1):
                if re.search(rf"\b{old}\b", line):
                    with self.subTest(at=f"{path}:{lineno}"):
                        self.fail(f"{path}:{lineno} says {old}: {line.strip()}")
        self.assertGreater(game, 15)
        self.assertGreater(scanned, game + 40)

    def test_every_pattern_matches_something(self):
        used = {rmp.classify(p)[1] for _, _, p in self.entries()}
        every = set(rmp.INCLUDE) | set(rmp.RENAME) | set(rmp.GITLINKS) | set(rmp.FRAMEWORK_ONLY)
        self.assertEqual(sorted(every - used), [])

    def test_every_gitlink_is_listed(self):
        links = [p for m, _, p in self.entries() if m == "160000"]
        self.assertEqual(sorted(links), sorted(rmp.GITLINKS))

    def test_the_framework_marker_never_reaches_a_game(self):
        self.assertEqual(rmp.classify(rmp.FRAMEWORK_MARKER)[0], "framework")

    def test_every_framework_only_entry_says_why(self):
        for pattern, reason in rmp.FRAMEWORK_ONLY.items():
            with self.subTest(pattern=pattern):
                self.assertGreater(len(reason), 10)

    def test_no_symlink_is_copied(self):
        for mode, _, path in self.entries():
            if rmp.classify(path)[0] in ("include", "rename"):
                with self.subTest(path=path):
                    self.assertNotEqual(mode, "120000")


class NewTest(unittest.TestCase):
    """rmp new, end to end: the tree it writes, and the game's own checks."""

    @classmethod
    def setUpClass(cls):
        if shutil.which("git") is None:
            raise unittest.SkipTest("git not installed")
        cls._tmp = tempfile.TemporaryDirectory()
        cls.parent = Path(cls._tmp.name)
        cls.got = subprocess.run([sys.executable, str(RMP_PY), "new", "space-rocks"],
                                 cwd=cls.parent, capture_output=True, text=True)
        cls.game = cls.parent / "space-rocks"

    @classmethod
    def tearDownClass(cls):
        cls._tmp.cleanup()

    def git(self, *argv):
        return subprocess.run(["git", "-c", "safe.directory=*", *argv], cwd=self.game,
                              capture_output=True, text=True).stdout

    def test_it_succeeds_and_says_what_next(self):
        self.assertEqual(self.got.returncode, 0, self.got.stdout + self.got.stderr)
        for line in ("created space-rocks/", "com.example.space_rocks", "com.example.space-rocks",
                     "rmp run", "git submodule update --init", "a Google Play id is"):
            self.assertIn(line, self.got.stdout)

    def test_the_tree_is_the_manifest_and_nothing_else(self):
        entries = rmp.tracked(REPO)
        want = {rmp.RENAME.get(p, p) for _, _, p in entries
                if rmp.classify(p)[0] in ("include", "rename")}
        want |= {"README.md", "thirdparty/rmp/COMMIT", "thirdparty/rmp/rmp.toml.txt",
                 "thirdparty/raylib-ios"}
        have = set(self.git("ls-files").split())
        self.assertEqual(have, want)

    def test_a_game_does_not_keep_the_frameworks_clang_pin(self):
        """A Windows runner ships clang-format 20, and the game's rmp test
        config failed on it. The pin is the framework's; in a game it is a skip,
        and in the framework it is still a DRIFT -- both seen here."""
        with tempfile.TemporaryDirectory() as tmp:
            bin_dir = Path(tmp)
            for tool in ("clang-format", "clang-tidy"):
                stub = bin_dir / tool
                stub.write_text("#!/bin/sh\necho 'Ubuntu clang-format version 20.1.8'\n")
                stub.chmod(0o755)
            env = dict(os.environ, PATH=f"{bin_dir}:{os.environ['PATH']}")
            game = subprocess.run(["bash", "tools/versions_check.sh"], cwd=self.game,
                                  capture_output=True, text=True, env=env)
            self.assertIn("a game formats with the clang-format it has", game.stdout)
            self.assertNotIn("DRIFT clang", game.stdout)
            framework = subprocess.run(["bash", "tools/versions_check.sh"], cwd=REPO,
                                       capture_output=True, text=True, env=env)
            self.assertIn("DRIFT clang-format", framework.stdout)
            self.assertNotEqual(framework.returncode, 0)

    def test_new_list_said_so_beforehand(self):
        listed = subprocess.run([sys.executable, str(RMP_PY), "new", "--list"], cwd=REPO,
                                capture_output=True, text=True).stdout.split()
        self.assertEqual(sorted(listed), sorted(self.git("ls-files").split()))

    def test_none_of_the_framework_comes_along(self):
        have = self.git("ls-files")
        for forbidden in ("CLAUDE.md", ".claude/", "examples/", "TECHNICAL.md",
                          "tools/game.clang-tidy", "tests/configure_test.py", "tests/rmp_test.py", "tests/unit_test.cpp",
                          "tests/fixtures", "canary.yml",
                          "tools/naming_check.sh",
                          # The deep test campaign is the framework's alone.
                          "tests/deep.cmake", "tests/fuzz/", "tests/property/",
                          "tests/mutation/", "tests/campaign_test.py",
                          "tests/hypothesis_profiles.py", "_property_test.py",
                          "thirdparty/rapidcheck", "deep.yml", "tools/fuzz.sh",
                          "tools/mutation.sh", "tools/mutation_report.py",
                          "tools/finding.py"):
            with self.subTest(forbidden=forbidden):
                self.assertNotIn(forbidden, have)
        # Its clang-tidy asks what a game is asked, and not what the framework is.
        self.assertEqual((self.game / ".clang-tidy").read_text(),
                         (REPO / "tools" / "game.clang-tidy").read_text())
        self.assertFalse((self.game / "LICENSE").exists(), "a root LICENSE makes GitHub call it MIT")
        self.assertTrue((self.game / "tests" / "smoke_test.h").is_file())
        # Of tests/, the CI hook and the game's own tests, and nothing else.
        self.assertEqual(sorted(p for p in have.split() if p.startswith("tests/")),
                         ["tests/game/main_menu_test.cpp", "tests/perf.cmake",
                          "tests/perf/perf_raylib.c", "tests/perf/perf_rmp.cpp",
                          "tests/perf/resources/bunny.png",
                          "tests/perf/resources/tiles.json",
                          "tests/perf/resources/tiles.png", "tests/smoke_test.h"])

    def test_it_brings_its_own_tests_and_what_builds_them(self):
        """tests/game/ is the game's: doctest comes with it, and the CMake
        that builds it into game_test."""
        have = self.git("ls-files").split()
        for needed in ("tests/game/main_menu_test.cpp", "thirdparty/doctest/doctest.h",
                       "thirdparty/doctest/LICENSE", "cmake/game_tests.cmake"):
            with self.subTest(needed=needed):
                self.assertIn(needed, have)
        self.assertIn('include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/game_tests.cmake")',
                      (self.game / "CMakeLists.txt").read_text())
        got = subprocess.run([sys.executable, "tools/rmp.py", "help", "test"], cwd=self.game,
                             capture_output=True, text=True,
                             env=dict(os.environ, RMP_NO_DELEGATE="1"))
        self.assertRegex(got.stdout, r"(?m)^  unit +your tests in tests/game/")

    def test_untransformed_files_are_byte_for_byte_the_frameworks(self):
        # The .toml and the two licence records: rmp new writes them, the
        # records without the FRAMEWORK_ONLY components (StripComponentsTest).
        changed = {rmp.TOML, "THIRD_PARTY_LICENSES.md", "thirdparty/FROZEN_VERSIONS.md"}
        for _, _, path in rmp.tracked(REPO):
            kind = rmp.classify(path)[0]
            if kind not in ("include", "rename") or path in changed:
                continue
            dest = self.game / rmp.RENAME.get(path, path)
            with self.subTest(path=path):
                self.assertEqual(dest.read_bytes(), (REPO / path).read_bytes())

    def test_the_toml_is_this_game_and_otherwise_the_frameworks(self):
        import tomllib
        mine = tomllib.loads((self.game / rmp.TOML).read_text())
        base = tomllib.loads((REPO / rmp.TOML).read_text())
        self.assertEqual(mine["project"]["name"], "space-rocks")
        self.assertEqual(mine["window"]["title"], "space-rocks")
        self.assertEqual(mine["android"]["application_id"], "com.example.space_rocks")
        self.assertEqual(mine["ios"]["bundle_id"], "com.example.space-rocks")
        self.assertNotEqual(mine["resources"]["rres_password"], base["resources"]["rres_password"])
        # Ads are opt-in: the framework keeps them on so its Android job builds
        # the ads path, and a game starts without the SDK, AD_ID and INTERNET.
        self.assertIs(base["android"]["admob"]["enabled"], True)
        self.assertIs(mine["android"]["admob"]["enabled"], False)
        # ES 2.0 for a game; the framework compiles the ES 3.0 path in its CI.
        self.assertEqual(base["android"]["gl_version"], "ES30")
        self.assertEqual(mine["android"]["gl_version"], "ES20")
        # Sanitizers are the framework's always and a game's when it asks.
        self.assertEqual(base["dev"]["sanitize"], ["address", "undefined"])
        self.assertEqual(mine["dev"]["sanitize"], [])
        # tcc for a game's Debug C where it can work; the framework keeps its own.
        self.assertEqual(base["dev"]["c_compiler"], "same")
        self.assertEqual(mine["dev"]["c_compiler"], "auto")
        # The headers of a game's Debug build are precompiled; the framework keeps to ccache.
        self.assertIs(base["dev"]["pch"], False)
        self.assertIs(mine["dev"]["pch"], True)
        # raylib's rules, asked of every call: on in the framework, a game's choice.
        self.assertIs(base["dev"]["check_raylib"], True)
        self.assertIs(mine["dev"]["check_raylib"], False)
        # RISE needs its GitHub App on the repository; a game starts on the
        # cross build, the framework on RISE.
        self.assertEqual(base["ci"]["riscv64"], "rise")
        self.assertEqual(mine["ci"]["riscv64"], "cross")
        # A new game letterboxes, like the framework.
        self.assertEqual(base["window"]["stretch"], "letterbox")
        self.assertEqual(mine["window"]["stretch"], "letterbox")
        for table in ("project", "window", "android", "ios", "resources", "dev", "ci"):
            mine[table] = dict(mine[table])
        mine["android"]["admob"] = dict(mine["android"]["admob"], enabled=True)
        mine["android"]["gl_version"] = base["android"]["gl_version"]
        mine["dev"]["sanitize"] = base["dev"]["sanitize"]
        mine["dev"]["c_compiler"] = base["dev"]["c_compiler"]
        mine["dev"]["check_raylib"] = base["dev"]["check_raylib"]
        mine["dev"]["pch"] = base["dev"]["pch"]
        mine["ci"]["riscv64"] = base["ci"]["riscv64"]
        for key in ("name",):
            mine["project"][key] = base["project"][key]
        mine["window"]["title"] = base["window"]["title"]
        mine["android"]["application_id"] = base["android"]["application_id"]
        mine["ios"]["bundle_id"] = base["ios"]["bundle_id"]
        mine["resources"]["rres_password"] = base["resources"]["rres_password"]
        self.assertEqual(mine, base)
        self.assertEqual(len((self.game / rmp.TOML).read_text().splitlines()),
                         len((REPO / rmp.TOML).read_text().splitlines()))

    def test_the_readme_describes_the_game_it_is_in(self):
        """It said "Your game is src/main.cpp", and src/main.cpp is one line
        naming the first scene: the game is in src/scenes/. Every path it names
        is in the game, and every part of the game a person edits is named."""
        readme = (self.game / "README.md").read_text()
        self.assertNotIn("Your game is `src/main.cpp`", readme)
        named = set(re.findall(r"`([^`\s]+/?)`", readme))
        for path in sorted(named):
            if "/" in path or path.endswith((".toml", ".png", ".cpp")):
                with self.subTest(named=path):
                    self.assertTrue((self.game / path).exists(), f"{path} is not in the game")
        for part in ("src/main.cpp", "src/scenes/", "resources/", "branding/icon.png",
                     "include/", rmp.TOML, "src/rmp/", "include/rmp/"):
            with self.subTest(part=part):
                self.assertIn(f"`{part}`", readme)
        self.assertIn("RMP_GAME", readme)

    def test_the_games_own_checks_pass(self):
        for check in (["tools/configure.py", "--check"], ["tools/license_db.py", "--check"]):
            got = subprocess.run([sys.executable, *check], cwd=self.game, capture_output=True,
                                 text=True)
            with self.subTest(check=check):
                self.assertEqual(got.returncode, 0, got.stdout + got.stderr)

    def test_a_tag_build_refuses_its_placeholder_ids(self):
        got = subprocess.run([sys.executable, "tools/configure.py", "--print-config",
                              "--strict-release"], cwd=self.game, capture_output=True, text=True,
                             env=dict(os.environ, GITHUB_REF_TYPE="tag", GITHUB_REF_NAME="v1.0.0"))
        self.assertNotEqual(got.returncode, 0)
        self.assertIn("placeholder identifiers", got.stdout + got.stderr)

    def test_rapidcheck_leaves_no_trace(self):
        """thirdparty/ goes to a game whole, so rapidcheck is taken out by
        FRAMEWORK_ONLY -- and with it its row, its paragraph and its pin, or
        the game's own license_db.py --check fails on a row with no files."""
        self.assertFalse((self.game / "thirdparty" / "rapidcheck").exists())
        self.assertTrue((REPO / "thirdparty" / "rapidcheck" / "include" / "rapidcheck.h").is_file())
        for rel in ("THIRD_PARTY_LICENSES.md", "thirdparty/FROZEN_VERSIONS.md"):
            with self.subTest(file=rel):
                self.assertIn("rapidcheck", (REPO / rel).read_text())
                self.assertNotIn("rapidcheck", (self.game / rel).read_text().lower())
        # The one line that brings the deep tests in is there, and is nothing.
        self.assertIn('include("${CMAKE_CURRENT_SOURCE_DIR}/tests/deep.cmake" OPTIONAL)',
                      (self.game / "CMakeLists.txt").read_text())
        self.assertFalse((self.game / "tests" / "deep.cmake").exists())

    def test_the_licences_credit_the_framework_and_keep_doctest_unshipped(self):
        """doctest is the game's now -- tests/game/ is built with it -- so its
        row and its pin stay, and it is linked into nothing that ships."""
        lic = (self.game / "THIRD_PARTY_LICENSES.md").read_text()
        self.assertRegex(lic, r"(?m)^rmp +thirdparty/rmp +MIT")
        self.assertTrue((self.game / "thirdparty" / "rmp" / "LICENSE").is_file())
        self.assertRegex(lic, r"(?m)^doctest +thirdparty/doctest +MIT +- +no +none +file$")
        self.assertIn("- **doctest**", lic)
        frozen = (self.game / "thirdparty" / "FROZEN_VERSIONS.md").read_text()
        self.assertRegex(frozen, r"(?m)^sha256_doctest +[0-9a-f]{64}$")

    def test_the_gitlink_and_the_exec_bits(self):
        pin = next(s for m, s, p in rmp.tracked(REPO) if p == "thirdparty/raylib-ios")
        self.assertIn(f"160000 {pin} 0\tthirdparty/raylib-ios",
                      self.git("ls-files", "-s", "thirdparty/raylib-ios"))
        self.assertTrue((self.game / "thirdparty" / "raylib-ios").is_dir())
        for path in ("rmp", "raymob/gradlew", "tools/render_check.sh"):
            with self.subTest(path=path):
                self.assertTrue(self.git("ls-files", "-s", path).startswith("100755"))
        status = self.git("status", "--porcelain")
        self.assertNotIn("?? ", status.replace("?? tools/__pycache__/", ""))
        self.assertNotIn(" D ", status)
        self.assertFalse((self.game / ".git" / "modules").exists())

    def test_it_is_a_game_and_its_rmp_knows(self):
        got = subprocess.run([sys.executable, "tools/rmp.py", "--mode"], cwd=self.game,
                             capture_output=True, text=True)
        self.assertEqual(got.stdout, "game\n")
        got = subprocess.run([sys.executable, "tools/rmp.py", "help"], cwd=self.game,
                             capture_output=True, text=True)
        self.assertNotIn("framework only", got.stdout)
        got = subprocess.run([sys.executable, str(self.game / "tools" / "rmp.py"), "new", "y"],
                             cwd=self.parent, capture_output=True, text=True)
        self.assertEqual(got.returncode, 1)
        self.assertIn("belongs to the game", got.stdout)


class NewRefusesTest(unittest.TestCase):
    def new(self, cwd, *argv):
        return subprocess.run([sys.executable, str(RMP_PY), "new", *argv], cwd=cwd,
                              capture_output=True, text=True)

    def test_a_folder_that_is_not_empty(self):
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "full").mkdir()
            (Path(tmp) / "full" / ".hidden").write_text("x")
            got = self.new(tmp, "full")
            self.assertEqual(got.returncode, 1)
            self.assertIn("not empty", got.stdout)
            self.assertEqual(os.listdir(Path(tmp) / "full"), [".hidden"])

    def test_names_that_cannot_build(self):
        # "game\n": configure's NAME_RE ended in `$`, which matches before a
        # trailing newline, so the newline went into the executable's name.
        # It ends in \Z now. Seen red with `$` put back.
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("2048", "my game", "rmp", "con", "unit_test", "game\n"):
                with self.subTest(name=name):
                    got = self.new(tmp, name)
                    self.assertEqual(got.returncode, 2, got.stdout + got.stderr)
                    self.assertFalse((Path(tmp) / name).exists())

    def test_inside_the_framework(self):
        got = self.new(REPO / "examples", "nested_game")
        self.assertEqual(got.returncode, 1)
        self.assertIn("inside the framework", got.stdout)
        self.assertFalse((REPO / "examples" / "nested_game").exists())

    def test_a_failure_halfway_leaves_nothing_behind(self):
        with tempfile.TemporaryDirectory() as tmp:
            bin_dir = Path(tmp) / "bin"
            bin_dir.mkdir()
            real_git = shutil.which("git")
            (bin_dir / "git").write_text(
                "#!/bin/sh\n"
                'case "$*" in *update-index*) echo boom >&2; exit 1 ;; esac\n'
                f'exec "{real_git}" "$@"\n')
            (bin_dir / "git").chmod(0o755)
            env = dict(os.environ, PATH=f"{bin_dir}{os.pathsep}{os.environ['PATH']}")
            for existed in (False, True):
                with self.subTest(existed=existed):
                    target = Path(tmp) / f"g{int(existed)}"
                    if existed:
                        target.mkdir()
                    got = subprocess.run([sys.executable, str(RMP_PY), "new", target.name],
                                         cwd=tmp, capture_output=True, text=True, env=env)
                    self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
                    if existed:
                        self.assertEqual(os.listdir(target), [])
                    else:
                        self.assertFalse(target.exists())


class CopyManifestTest(unittest.TestCase):
    """copy_manifest(), the part of `rmp new` that copies the framework's
    files into the game."""

    def test_two_files_for_one_place_in_the_game_are_refused(self):
        """Found by tests/rmp_property_test.py: LICENSE goes to
        thirdparty/rmp/LICENSE (RENAME), and a framework that
        also tracked a file there gave the game whichever was copied last, in
        silence. Refused, naming both."""
        with tempfile.TemporaryDirectory() as tmp:
            source, target = Path(tmp) / "framework", Path(tmp) / "game"
            renamed = rmp.RENAME["LICENSE"]
            for path in ("LICENSE", renamed):
                (source / path).parent.mkdir(parents=True, exist_ok=True)
                (source / path).write_text(path)
            target.mkdir()
            entries = [("100644", "0" * 40, "LICENSE"), ("100644", "0" * 40, renamed)]
            with self.assertRaises(rmp.Refused) as said:
                rmp.copy_manifest(source, target, entries)
            self.assertIn(f"LICENSE and {renamed} would both be {renamed} in the game",
                          str(said.exception))


class MakeGameInProcessTest(unittest.TestCase):
    """make_game() itself, called in-process on a framework made here: the
    real .toml and licence records, a few files of each kind, and stand-ins
    for the two checks a new game must pass. NewTest makes a game from this
    framework with the real rmp as a program; this is the same promise where
    a test can see each line of make_game() run -- mutmut follows calls
    in-process, and found 242 of its mutants that no test reached."""

    FILES = {"src/main.cpp": "100644", "src/scenes/main_menu.cpp": "100644",
             "rmp": "100755", "tools/rmp.py": "100755", "LICENSE": "100644",
             "README.md": "100644", "tests/configure_test.py": "100644",
             "thirdparty/rapidcheck/LICENSE.md": "100644", "examples/a/src/main.cpp": "100644",
             "tools/fuzz.sh": "100755"}
    RECORDS = (rmp.TOML, "THIRD_PARTY_LICENSES.md", "thirdparty/FROZEN_VERSIONS.md")

    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("make_game makes a git repository")
        tmp = Path(tempfile.mkdtemp(prefix="rmp-make-game-"))
        self.addCleanup(shutil.rmtree, tmp)
        self.framework, self.game = tmp / "framework", tmp / "space_rocks"
        for rel in (*self.FILES, *self.RECORDS):
            (self.framework / rel).parent.mkdir(parents=True, exist_ok=True)
            source = REPO / rel
            (self.framework / rel).write_bytes(source.read_bytes() if source.is_file()
                                               else f"{rel}\n".encode())
        # The two checks make_game runs on the game it made, as stand-ins.
        for check in ("tools/configure.py", "tools/license_db.py"):
            (self.framework / check).write_text("import sys\nsys.exit(0)\n")
        self.entries = [(mode, "0" * 40, rel) for rel, mode in self.FILES.items()]
        self.entries += [("100644", "0" * 40, rel) for rel in self.RECORDS]
        self.entries += [("100644", "0" * 40, c) for c in ("tools/configure.py",
                                                           "tools/license_db.py")]
        self.entries.append(("160000", "a" * 40, rmp.GITLINKS[0]))
        self.game.mkdir()
        env = {"GIT_CONFIG_GLOBAL": str(tmp / "none"), "GIT_CONFIG_NOSYSTEM": "1",
               "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
               "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
        with environment(**env), quiet():
            # A game records the commit it is made from, so the framework has one.
            for argv in (["init", "-q"], ["commit", "-q", "--allow-empty", "-m", "framework"]):
                subprocess.run(["git", "-C", str(self.framework), *argv], check=True)
            self.commit = subprocess.run(["git", "-C", str(self.framework), "rev-parse", "HEAD"],
                                         capture_output=True, text=True, check=True).stdout.strip()
            rmp.make_game(self.framework, self.game, "space_rocks", "com.example.space_rocks",
                          "com.example.space-rocks", self.entries)
        self.index = subprocess.run(["git", "-C", str(self.game), "ls-files", "-s"],
                                    capture_output=True, text=True, check=True).stdout

    def text(self, rel):
        return (self.game / rel).read_text(encoding="utf-8")

    def test_the_commit_it_was_made_from_is_recorded(self):
        self.assertEqual(self.text(rmp.MADE_FROM).splitlines()[-1], self.commit)
        self.assertIn(rmp.MADE_FROM, self.index)

    def test_the_toml_as_it_ships_is_beside_it(self):
        """The game's is edited above, and is the game's from then on: no update writes in it."""
        self.assertEqual((self.game / rmp.SHIPPED_TOML).read_bytes(), (REPO / rmp.TOML).read_bytes())
        self.assertIn(rmp.SHIPPED_TOML, self.index)
        self.assertFalse(rmp.is_yours(rmp.SHIPPED_TOML))
        self.assertFalse(rmp.is_yours(rmp.COMMENTS + "src/rmp/a.cpp.txt"))

    def test_the_index_is_the_manifest_with_its_modes(self):
        paths = sorted(line.split("\t", 1)[1] for line in self.index.splitlines())
        self.assertEqual(paths, rmp.new_game_paths(self.entries))
        modes = {line.split("\t", 1)[1]: line.split()[0] for line in self.index.splitlines()}
        self.assertEqual(modes["rmp"], "100755")
        self.assertEqual(modes["tools/rmp.py"], "100755")
        self.assertEqual(modes["src/main.cpp"], "100644")
        self.assertEqual(modes[rmp.GITLINKS[0]], "160000")
        self.assertTrue((self.game / rmp.GITLINKS[0]).is_dir())
        for gone in ("tests/configure_test.py", "tools/fuzz.sh",
                     "thirdparty/rapidcheck/LICENSE.md", "examples/a/src/main.cpp"):
            self.assertFalse((self.game / gone).exists(), gone)
        self.assertEqual((self.game / "thirdparty/rmp/LICENSE").read_bytes(),
                         (REPO / "LICENSE").read_bytes())

    def test_the_toml_is_this_game(self):
        toml = self.text(rmp.TOML)
        framework = (REPO / rmp.TOML).read_text(encoding="utf-8")
        for key, value in (("name", '"space_rocks"'), ("title", '"space_rocks"'),
                           ("application_id", '"com.example.space_rocks"'),
                           ("bundle_id", '"com.example.space-rocks"')):
            with self.subTest(key=key):
                self.assertRegex(toml, rf"(?m)^{key}\s*= {re.escape(value)}")
        password = re.search(r'(?m)^rres_password\s*= "([^"]*)"', toml).group(1)
        self.assertNotEqual(password, re.search(r'(?m)^rres_password\s*= "([^"]*)"',
                                                framework).group(1))
        self.assertGreaterEqual(len(password), 20)
        self.assertRegex(toml.split("[android.admob]")[1].split("\n[")[0],
                         r"(?m)^enabled\s*= false")
        self.assertRegex(toml.split("\n[android]")[1].split("\n[")[0],
                         r'(?m)^gl_version\s*= "ES20"')
        self.assertRegex(toml.split("\n[dev]")[1].split("\n[")[0], r"(?m)^sanitize\s*= \[\]")
        self.assertRegex(toml.split("\n[dev]")[1].split("\n[")[0],
                         r'(?m)^c_compiler\s*= "auto"')
        self.assertRegex(toml.split("\n[ci]")[1].split("\n[")[0],
                         r'(?m)^riscv64\s*= "cross"')
        # Nothing else moved: every other line is the framework's.
        changed = [a for a, b in zip(framework.splitlines(), toml.splitlines()) if a != b]
        self.assertEqual(len(framework.splitlines()), len(toml.splitlines()))
        self.assertRegex(toml.split("\n[dev]")[1].split("\n[")[0],
                         r"(?m)^check_raylib\s*= false")
        self.assertRegex(toml.split("\n[dev]")[1].split("\n[")[0], r"(?m)^pch\s*= true")
        self.assertEqual(len(changed), 12, changed)

    def test_the_licence_records_credit_the_framework_and_forget_rapidcheck(self):
        licences = self.text("THIRD_PARTY_LICENSES.md")
        self.assertRegex(licences, r"(?m)^rmp\s+thirdparty/rmp")
        self.assertNotIn("thirdparty/rapidcheck", licences)
        # Its paragraph, every line of it: the bullet and the lines under it.
        framework = (REPO / "THIRD_PARTY_LICENSES.md").read_text(encoding="utf-8").splitlines()
        first = next(i for i, line in enumerate(framework) if line.startswith("- **rapidcheck**"))
        paragraph = [framework[first]]
        for line in framework[first + 1:]:
            if not line.startswith("  "):
                break
            paragraph.append(line)
        self.assertGreater(len(paragraph), 1, "the paragraph is one line: this checks less")
        for line in paragraph:
            self.assertNotIn(line, licences.splitlines())
        self.assertEqual(len(framework) - len(licences.splitlines()), len(paragraph) + 1)
        frozen = self.text("thirdparty/FROZEN_VERSIONS.md")
        self.assertNotIn("sha256_rapidcheck", frozen)
        self.assertNotIn("| rapidcheck |", frozen)
        self.assertIn("rapidcheck", (REPO / "thirdparty/FROZEN_VERSIONS.md").read_text())

    def test_the_readme_is_the_games(self):
        self.assertEqual(self.text("README.md"), rmp.game_readme("space_rocks"))

    def test_a_check_the_game_fails_is_refused(self):
        (self.framework / "tools" / "license_db.py").write_text(
            "print('a licence row with no files')\nraise SystemExit(1)\n")
        again = self.game.parent / "again"
        again.mkdir()
        with self.assertRaises(rmp.Refused) as said, quiet():
            rmp.make_game(self.framework, again, "again", "com.example.again",
                          "com.example.again", self.entries)
        self.assertIn("the new game failed tools/license_db.py --check", str(said.exception))
        self.assertIn("a licence row with no files", str(said.exception))


class StripComponentsTest(unittest.TestCase):
    """What FRAMEWORK_ONLY keeps under thirdparty/ leaves no record in a game:
    a licence row whose files are not there, or a pin with no row, fails the
    game's own license_db.py --check. rapidcheck is kept back -- only the
    framework's property tests build it -- and doctest ships, for tests/game/.
    The strip is run here on a copy of the two records."""

    def copy(self, root: Path) -> Path:
        (root / "thirdparty").mkdir(parents=True)
        shutil.copy(REPO / "THIRD_PARTY_LICENSES.md", root / "THIRD_PARTY_LICENSES.md")
        shutil.copy(REPO / "thirdparty" / "FROZEN_VERSIONS.md",
                    root / "thirdparty" / "FROZEN_VERSIONS.md")
        return root

    def test_every_trace_goes_and_nothing_else(self):
        for component, word in (("thirdparty/rapidcheck", "rapidcheck"),
                                ("thirdparty/doctest", "doctest")):
            with tempfile.TemporaryDirectory() as tmp:
                root = self.copy(Path(tmp))
                rmp.strip_components(root, [component])
                for rel in ("THIRD_PARTY_LICENSES.md", "thirdparty/FROZEN_VERSIONS.md"):
                    with self.subTest(component=component, file=rel):
                        after = (root / rel).read_text().splitlines()
                        before = (REPO / rel).read_text().splitlines()
                        self.assertIn(word, "\n".join(before))
                        self.assertNotIn(f"**{word}**", "\n".join(after))
                        self.assertNotIn(f"sha256_{word}", "\n".join(after))
                        self.assertFalse(any(line.split()[:2] == [word, component]
                                             for line in after if line.split()))
                        # Lines taken out, none changed or added.
                        gone = [line for line in before if line not in after]
                        self.assertEqual(len(before) - len(after), len(gone))
                        self.assertTrue(all(word in line or line.startswith("  ")
                                            for line in gone), gone)

    def test_a_record_that_is_not_there_is_a_bug_said_so(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = self.copy(Path(tmp))
            with self.assertRaises(rmp.Refused) as caught:
                rmp.strip_components(root, ["thirdparty/nothing_here"])
            self.assertIn("bug in the framework", str(caught.exception))
            rmp.strip_components(root, ["thirdparty/rapidcheck"])
            with self.assertRaises(rmp.Refused):
                rmp.strip_components(root, ["thirdparty/rapidcheck"])

    def test_the_components_are_read_from_framework_only(self):
        self.assertEqual(rmp.framework_only_components(), ["thirdparty/rapidcheck"])
        saved = dict(rmp.FRAMEWORK_ONLY)
        try:
            del rmp.FRAMEWORK_ONLY["thirdparty/rapidcheck/"]
            self.assertEqual(rmp.framework_only_components(), [])
            rmp.FRAMEWORK_ONLY["thirdparty/other_test_lib/"] = "a test-only library"
            self.assertEqual(rmp.framework_only_components(), ["thirdparty/other_test_lib"])
        finally:
            rmp.FRAMEWORK_ONLY.clear()
            rmp.FRAMEWORK_ONLY.update(saved)


class GameUnitStageTest(unittest.TestCase):
    """`rmp test unit` in a game builds tests/game/ into game_test and runs it;
    with no test there it says so and runs nothing. In the framework the unit
    stage runs the demo game's copy too, so the scaffold every game gets is
    tested on every `rmp test`."""

    def run_cmd(self, argv, cwd):
        out = io.StringIO()
        with recording({"--print-name": (0, "demo\n")}) as rec, \
                contextlib.redirect_stdout(out):
            code = rmp.main(argv, cwd=cwd)
        return code, [c for c, _ in rec.calls], out.getvalue()

    def test_with_a_test_it_builds_and_runs_game_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            (game / "tests" / "game").mkdir(parents=True)
            (game / "tests" / "game" / "rules_test.cpp").write_text("")
            code, calls, _ = self.run_cmd(["test", "unit"], game)
            self.assertEqual(code, 0)
            self.assertEqual(calls, [["cmake", "--preset", "debug", "-DBUILD_TESTS=ON"],
                                     ["cmake", "--build", "--preset", "debug", "--target",
                                      "game_test"],
                                     [str(game.resolve() / "build" / "debug" / "game_test")]])

    def test_without_one_it_says_so_and_runs_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            (game / "tests" / "game").mkdir(parents=True)
            (game / "tests" / "game" / "notes.txt").write_text("")
            code, calls, out = self.run_cmd(["test", "unit"], game)
            self.assertEqual(code, 0)
            self.assertEqual(calls, [])
            self.assertIn("skip  nothing matches tests/game/*.cpp", out)

    def test_the_framework_runs_the_demo_games_copy(self):
        stage = next(s for s in rmp.stages_for("framework") if s.name == "unit")
        self.assertIn(("build", "game_test"), stage.steps)
        self.assertIn(("run", ["build/debug/game_test"]), stage.steps)
        self.assertIsNone(stage.when)
        self.assertTrue(any((REPO / "tests" / "game").glob("*.cpp")))
        names = [s.name for s in rmp.stages_for("game")]
        self.assertEqual(len(names), len(set(names)), "two stages of one name in a game")
        names = [s.name for s in rmp.stages_for("framework")]
        self.assertEqual(len(names), len(set(names)), "two stages of one name here")

    def test_a_game_formats_its_tests_and_not_the_frameworks_hook(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            for rel in ("tests/game/rules_test.cpp", "tests/smoke_test.h", "src/main.cpp",
                        "src/rmp/app/app.cpp"):
                (game / rel).parent.mkdir(parents=True, exist_ok=True)
                (game / rel).write_text("")
            got = sorted(p.relative_to(game).as_posix() for p in rmp.our_sources(rmp.Ctx(game)))
            self.assertEqual(got, ["src/main.cpp", "tests/game/rules_test.cpp"])


class GameOnPushTest(unittest.TestCase):
    """[ci] on_push = false in a game made with rmp new, end to end and with
    nothing stood in for: the game's own configure.py writes ci.yml, the file
    differs from the framework's between the markers and nowhere else, its
    workflows still lint, --check refuses a ci.yml left behind, and its rmp
    push starts no run and asks about none. The rmp_new CI job does the same
    to the game it makes from every commit."""

    @classmethod
    def setUpClass(cls):
        if shutil.which("git") is None:
            raise unittest.SkipTest("git not installed")
        cls._tmp = tempfile.TemporaryDirectory()
        cls.parent = Path(cls._tmp.name)
        made = subprocess.run([sys.executable, str(RMP_PY), "new", "quiet_game"], cwd=cls.parent,
                              capture_output=True, text=True)
        assert made.returncode == 0, made.stdout + made.stderr
        cls.game = cls.parent / "quiet_game"
        cls.env = dict(os.environ, RMP_NO_DELEGATE="1", GIT_TERMINAL_PROMPT="0",
                       GIT_CONFIG_GLOBAL=str(cls.parent / "gitconfig"), GIT_CONFIG_NOSYSTEM="1",
                       GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t", GIT_COMMITTER_NAME="t",
                       GIT_COMMITTER_EMAIL="t@t", GIT_ALLOW_PROTOCOL="file")
        # Generating writes ci.yml on a machine; inside GitHub Actions or
        # GitLab CI every run only compares, and this suite runs in both.
        cls.env.pop("GITHUB_ACTIONS", None)
        cls.env.pop("GITLAB_CI", None)
        toml = cls.game / rmp.TOML
        text = toml.read_text()
        assert text.count("\non_push = true\n") == 1
        toml.write_text(text.replace("\non_push = true\n", "\non_push = false\n"))
        cls.generated = cls.configure()

    @classmethod
    def tearDownClass(cls):
        cls._tmp.cleanup()

    @classmethod
    def configure(cls, *argv):
        return subprocess.run([sys.executable, "tools/configure.py", *argv], cwd=cls.game,
                              capture_output=True, text=True, env=cls.env)

    def git(self, *argv):
        return subprocess.run(["git", "-c", "safe.directory=*", *argv], cwd=self.game,
                              capture_output=True, text=True, env=self.env)

    def ci(self) -> Path:
        return self.game / ".github" / "workflows" / "ci.yml"

    def test_generating_rewrote_ci_yml_and_said_so(self):
        self.assertEqual(self.generated.returncode, 0,
                         self.generated.stdout + self.generated.stderr)
        self.assertIn("rewrote the triggers of .github/workflows/ci.yml", self.generated.stdout)
        again = self.configure()
        self.assertEqual(again.returncode, 0, again.stdout + again.stderr)
        self.assertNotIn("rewrote", again.stdout, "a second run rewrote it again")

    def test_only_the_toml_and_the_two_pipelines_changed(self):
        """[ci] on_push writes ci.yml's triggers and .gitlab-ci.yml's rules."""
        changed = self.git("diff", "--name-only").stdout.split()
        self.assertEqual(sorted(changed), [".github/workflows/ci.yml", ".gitlab-ci.yml", rmp.TOML])
        self.assertIn("rewrote the rules of .gitlab-ci.yml", self.generated.stdout)

    def test_ci_yml_is_the_frameworks_outside_the_markers(self):
        mine = self.ci().read_text().splitlines()
        theirs = (REPO / ".github" / "workflows" / "ci.yml").read_text().splitlines()
        begin = next(i for i, line in enumerate(theirs) if "# BEGIN generated" in line)
        end = next(i for i, line in enumerate(theirs) if "# END generated" in line)
        my_end = next(i for i, line in enumerate(mine) if "# END generated" in line)
        self.assertEqual(mine[:begin + 1], theirs[:begin + 1])
        self.assertEqual(mine[my_end:], theirs[end:])
        self.assertNotEqual(mine, theirs)
        inside = "\n".join(mine[begin:my_end])
        self.assertNotIn("branches:", inside)
        self.assertNotIn("pull_request", inside)
        self.assertIn("tags: ['v*']", inside)

    def test_the_workflows_still_lint(self):
        if shutil.which("actionlint") is None:
            if IN_BUILD_IMAGE:
                self.fail("actionlint is missing inside the build image")
            self.skipTest("actionlint not installed (it ships in the build image)")
        got = subprocess.run(["actionlint"], cwd=self.game, capture_output=True, text=True)
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        got = subprocess.run([rmp.find_bash(), str(REPO / "tools" / "workflow_check.sh"),
                              str(self.game)], capture_output=True, text=True)
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)

    def test_check_passes_and_a_ci_yml_left_behind_is_red(self):
        got = self.configure("--check")
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        mine = self.ci().read_bytes()
        try:
            self.ci().write_bytes((REPO / ".github" / "workflows" / "ci.yml").read_bytes())
            got = self.configure("--check")
            self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
            self.assertIn("on_push = false", got.stderr)   # the .toml line, quoted
            self.assertIn(".github/workflows/ci.yml", got.stderr)
            got = self.configure("--print-name")
            self.assertEqual(got.returncode, 1)
        finally:
            self.ci().write_bytes(mine)

    def test_its_push_starts_no_run_and_asks_about_none(self):
        work = self.parent / "pushed"
        if work.exists():
            shutil.rmtree(work)
        shutil.copytree(self.game, work, symlinks=True)
        origin = self.parent / "origin.git"
        subprocess.run(["git", "init", "-q", "--bare", str(origin)], check=True, env=self.env)
        for argv in (["add", "-A"], ["commit", "-q", "-m", "New game"],
                     ["remote", "add", "origin", str(origin)]):
            subprocess.run(["git", *argv], cwd=work, check=True, env=self.env,
                           capture_output=True)
        bin_dir = self.parent / "bin"
        bin_dir.mkdir(exist_ok=True)
        log = bin_dir / "gh.log"
        (bin_dir / "gh").write_text(f"#!/bin/sh\necho \"$@\" >> '{log}'\n"
                                    "echo '[{\"databaseId\": 9, \"status\": \"queued\"}]'\n")
        (bin_dir / "gh").chmod(0o755)
        got = subprocess.run([sys.executable, "tools/rmp.py", "push"], cwd=work,
                             capture_output=True, text=True,
                             env=dict(self.env, PATH=f"{bin_dir}{os.pathsep}{os.environ['PATH']}"))
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertIn("gh workflow run ci.yml", got.stdout)
        self.assertFalse(log.exists(), "gh was asked about runs this push cannot cancel")
        remote = subprocess.run(["git", "--git-dir", str(origin), "rev-parse", "main"],
                                capture_output=True, text=True).stdout.strip()
        self.assertEqual(remote, subprocess.run(["git", "rev-parse", "HEAD"], cwd=work,
                                                capture_output=True, text=True).stdout.strip())


class SourceTest(unittest.TestCase):
    """What rmp.py's own text says. In mutation testing's copy that text holds every
    mutant, a hundred times what it is here, so tests/mutation/floors/rmp.txt lists nothing
    of this class: a test that reads the text goes here, not beside one that calls it."""

    def test_every_word_a_command_accepts_is_in_its_usage(self):
        """Every word a handler's one_of() takes is in the usage line it is listed under."""
        tree = ast.parse(RMP_PY.read_text())
        handlers = {fn.name: fn for fn in tree.body if isinstance(fn, ast.FunctionDef)}
        checked = 0
        for name, command in rmp.COMMANDS.items():
            fn = handlers[command.handler.__name__]
            for node in ast.walk(fn):
                if isinstance(node, ast.Call) and getattr(node.func, "id", "") == "one_of":
                    for word in ast.literal_eval(node.args[1]):
                        checked += 1
                        with self.subTest(command=name, word=word):
                            self.assertRegex(command.usage, rf"\b{re.escape(word)}\b")
        self.assertGreater(checked, 3)

    def test_it_parses_as_python_3_8_so_old_pythons_get_the_sentence(self):
        ast.parse(RMP_PY.read_text(), feature_version=(3, 8))

    def test_it_is_ascii(self):
        self.assertTrue(RMP_PY.read_bytes().isascii())

    def test_an_old_python_is_told_which_one_it_is(self):
        text = RMP_PY.read_text()
        first_import = text.index("\nimport ")
        self.assertLess(text.index("sys.version_info < (3, 11)"), text.index("\nimport difflib"))
        self.assertGreater(first_import, 0)


class ModeTest(unittest.TestCase):
    def test_the_framework_and_a_game(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(rmp.mode_of(fake_project(Path(tmp) / "f", framework=True)),
                             "framework")
            self.assertEqual(rmp.mode_of(fake_project(Path(tmp) / "g")), "game")
        self.assertEqual(rmp.mode_of(REPO), "framework")

    def test_mode_prints_exactly_one_word(self):
        got = subprocess.run([sys.executable, str(RMP_PY), "--mode"], cwd=REPO,
                             capture_output=True, text=True)
        self.assertEqual(got.stdout, "framework\n")
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            got = subprocess.run([sys.executable, str(RMP_PY), "--mode"], cwd=game,
                                 capture_output=True, text=True,
                                 env=dict(os.environ, RMP_NO_DELEGATE="1"))
            self.assertEqual(got.stdout, "game\n")


# ---------------------------------------------------------------------------
# The installers -- tools/install.sh, tools/install.ps1 -- and the two commands
# they run, `rmp install` and `rmp upgrade`.
# ---------------------------------------------------------------------------

INSTALL_SH = REPO / "tools" / "install.sh"
INSTALL_PS1 = REPO / "tools" / "install.ps1"

# What a framework is, as far as installing it goes: the launchers, rmp.py and
# the installers AS THEY ARE IN THIS WORKING TREE (a clone of REPO would test
# the last commit), plus the marker and a .toml.
INSTALLED_FILES = ("rmp", "rmp.ps1", "rmp.cmd", "tools/rmp.py", "tools/install.sh",
                   "tools/install.ps1")

# install.sh may run these and nothing else: InstallTest's PATH is one folder
# holding exactly them and a python3.
INSTALL_TOOLS = ("git", "uname", "mkdir", "rmdir")


def git_identity(tmp: Path) -> dict:
    (tmp / "gitconfig").write_text("[init]\n\tdefaultBranch = main\n")
    return {"GIT_CONFIG_GLOBAL": str(tmp / "gitconfig"), "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_TERMINAL_PROMPT": "0", "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
            "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}


def git_in(where: Path, env: dict, *argv) -> str:
    got = subprocess.run(["git", "-C", str(where), *argv], capture_output=True, text=True,
                         env=dict(os.environ, **env))
    if got.returncode != 0:
        raise AssertionError(f"git {' '.join(argv)}: {got.stderr}")
    return got.stdout.strip()


def make_framework_source(src: Path, env: dict) -> Path:
    for rel in INSTALLED_FILES:
        (src / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(REPO / rel, src / rel)
    (src / rmp.FRAMEWORK_MARKER).parent.mkdir(parents=True, exist_ok=True)
    (src / rmp.FRAMEWORK_MARKER).write_text("")
    (src / rmp.TOML).write_text('[project]\nname = "demo"\n')
    git_in(src, env, "init", "-q", "-b", "main")
    git_in(src, env, "add", "-A")
    git_in(src, env, "commit", "-q", "-m", "framework")
    return src


def tool_folder(where: Path, drain=False, without=(), stubs=None, python=None) -> Path:
    """One folder to be the whole PATH. `drain`: every tool is a stand-in that
    reads ALL of its stdin before it does its job -- what raylib's headless
    getchar() did to the BSD jobs' script. `stubs`: {name: sh script}."""
    where.mkdir(parents=True)
    real = {name: shutil.which(name) for name in INSTALL_TOOLS}
    real["python3"] = python or sys.executable
    cat = shutil.which("cat")
    for name, target in real.items():
        if name in without:
            continue
        if drain:
            (where / name).write_text(f'#!/bin/sh\n"{cat}" > /dev/null\nexec "{target}" "$@"\n')
            (where / name).chmod(0o755)
        else:
            (where / name).symlink_to(target)
    for name, text in (stubs or {}).items():
        (where / name).write_text(text)
        (where / name).chmod(0o755)
    return where


def home_snapshot(home: Path) -> dict:
    """Everything under HOME, except what any git fetch rewrites."""
    out = {}
    for path in sorted(home.rglob("*")):
        rel = path.relative_to(home).as_posix()
        if rel.startswith(".local/share/rmp/.git/") or "__pycache__" in rel:
            continue
        if path.is_symlink():
            out[rel] = "-> " + os.readlink(path)
        elif path.is_file():
            out[rel] = path.read_bytes()
        else:
            out[rel] = "folder"
    return out


class InstallFixture(unittest.TestCase):
    """A framework to install from, made once per class: a git repository on
    main holding what installing needs, from this working tree."""

    @classmethod
    def setUpClass(cls):
        if os.name == "nt":
            raise unittest.SkipTest("install.sh is POSIX; the Windows job runs install.ps1")
        if shutil.which("git") is None:
            raise unittest.SkipTest("git not installed")
        cls._tmp = tempfile.TemporaryDirectory()
        cls.tmp = Path(cls._tmp.name)
        cls.git_env = git_identity(cls.tmp)
        cls.src = make_framework_source(cls.tmp / "src", cls.git_env)
        cls.bin = tool_folder(cls.tmp / "bin")
        cls.count = 0

    @classmethod
    def tearDownClass(cls):
        cls._tmp.cleanup()

    def fresh(self, name="home") -> Path:
        type(self).count += 1
        home = self.tmp / f"{name}{self.count}"
        home.mkdir()
        return home

    def env_for(self, home: Path, path=None, **extra) -> dict:
        env = dict(self.git_env, HOME=str(home), PATH=str(path or self.bin), SHELL="/bin/bash",
                   LANG="C", RMP_INSTALL_SOURCE=str(self.src))
        env.update({k: v for k, v in extra.items() if v is not None})
        return env

    def install(self, home: Path, shell="sh", path=None, script=None, piped=False, cwd=None,
                **extra) -> subprocess.CompletedProcess:
        """install.sh read from stdin: `sh -s < file`, or (piped) through a
        pipe, which is what `curl | sh` hands the shell."""
        data = (script or INSTALL_SH).read_bytes()
        argv = [shutil.which(shell) or shell, "-s"]
        env = self.env_for(home, path, **extra)
        if piped:
            return subprocess.run(argv, input=data, capture_output=True, env=env,
                                  cwd=cwd or self.tmp, timeout=120)
        with open(script or INSTALL_SH, "rb") as stdin:
            return subprocess.run(argv, stdin=stdin, capture_output=True, env=env,
                                  cwd=cwd or self.tmp, timeout=120)

    @staticmethod
    def said(got) -> str:
        return got.stdout.decode(errors="replace") + got.stderr.decode(errors="replace")

    def clone_of(self, home: Path) -> Path:
        return home / ".local" / "share" / "rmp"


class InstallTest(InstallFixture):
    """`curl -fsSL .../install.sh | sh`, end to end, into a temporary HOME."""

    shells = LauncherTest.shells

    def test_it_clones_links_and_puts_it_on_path_under_every_shell(self):
        for shell in self.shells():
            with self.subTest(shell=shell):
                home = self.fresh()
                got = self.install(home, shell=shell)
                self.assertEqual(got.returncode, 0, self.said(got))
                clone = self.clone_of(home)
                self.assertEqual(git_in(clone, self.git_env, "rev-parse", "HEAD"),
                                 git_in(self.src, self.git_env, "rev-parse", "HEAD"))
                link = home / ".local" / "bin" / "rmp"
                self.assertTrue(link.is_symlink())
                self.assertEqual(Path(os.readlink(link)), clone.resolve() / "rmp")
                ran = subprocess.run([str(link), "help"], cwd=home, capture_output=True,
                                     text=True, env=dict(os.environ, HOME=str(home)))
                self.assertTrue(ran.stdout.startswith("usage: rmp"), ran.stderr)
                rc, _ = rmp.rc_file(home, {"SHELL": "/bin/bash"}, platform_system())
                self.assertEqual(rc.read_text().count(rmp.RC_BEGIN), 1)
                self.assertIn("linked", self.said(got))

    def test_a_second_run_changes_nothing(self):
        home = self.fresh()
        self.assertEqual(self.install(home).returncode, 0)
        before = home_snapshot(home)
        again = self.install(home)
        self.assertEqual(again.returncode, 0, self.said(again))
        self.assertEqual(home_snapshot(home), before)
        self.assertIn("up to date", self.said(again))
        self.assertIn("already adds", self.said(again))

    def test_with_local_bin_on_path_no_startup_file_is_touched(self):
        home = self.fresh()
        got = self.install(home, path=f"{home}/.local/bin{os.pathsep}{self.bin}")
        self.assertEqual(got.returncode, 0, self.said(got))
        self.assertEqual(sorted(p.name for p in home.iterdir()), [".local"])
        self.assertIn("is on PATH", self.said(got))

    def test_each_login_shell_gets_the_file_it_reads(self):
        cases = [
            ("/bin/bash", {}, None, ".bashrc" if platform_system() != "Darwin"
             else ".bash_profile", "sh"),
            ("/usr/bin/zsh", {}, None, ".zshrc", "sh"),
            ("/usr/bin/zsh", {"ZDOTDIR": "{home}/zdot"}, None, "zdot/.zshrc", "sh"),
            ("/usr/bin/fish", {}, None, ".config/fish/conf.d/rmp.fish", "fish"),
            ("/usr/bin/fish", {"XDG_CONFIG_HOME": "{home}/cfg"}, None,
             "cfg/fish/conf.d/rmp.fish", "fish"),
            ("/bin/csh", {}, None, ".cshrc", "csh"),
            ("/bin/tcsh", {}, None, ".cshrc", "csh"),
            ("/bin/tcsh", {}, ".tcshrc", ".tcshrc", "csh"),
            ("/bin/ksh", {}, None, ".profile", "sh"),
            ("/bin/mksh", {"ENV": "$HOME/.mkshrc"}, None, ".mkshrc", "sh"),
            ("/bin/dash", {}, None, ".profile", "sh"),
            ("/bin/sh", {}, None, ".profile", "sh"),
            (None, {}, None, ".profile", "sh"),
        ]
        for shell, extra, existing, want, flavour in cases:
            with self.subTest(shell=shell, extra=extra, existing=existing):
                home = self.fresh()
                if existing:
                    (home / existing).write_text("# mine\n")
                extra = {k: v.replace("{home}", str(home)) for k, v in extra.items()}
                env = dict(extra, SHELL=shell or "")
                got = self.install(home, **env)
                self.assertEqual(got.returncode, 0, self.said(got))
                rc = home / want
                text = rc.read_text()
                self.assertEqual(text.count(rmp.RC_BEGIN), 1)
                self.assertIn(f"{rmp.RC_BEGIN}\n{rmp.RC_LINES[flavour]}\n{rmp.RC_END}\n", text)
                if existing:
                    self.assertTrue(text.startswith("# mine\n"))
                written = [p for p in home.rglob("*") if p.is_file()
                           and ".local" not in p.relative_to(home).parts]
                self.assertEqual(written, [rc])

    def test_the_line_puts_rmp_on_path_once_however_often_it_is_read(self):
        home = self.fresh()
        self.assertEqual(self.install(home, SHELL="/bin/sh").returncode, 0)
        rc = home / ".profile"
        for shell in self.shells():
            with self.subTest(shell=shell):
                got = subprocess.run([shutil.which(shell), "-c",
                                      '. "$1"; . "$1"; command -v rmp; echo "$PATH"', "sh",
                                      str(rc)], capture_output=True, text=True,
                                     env={"HOME": str(home), "PATH": str(self.bin)})
                found, path = got.stdout.splitlines()
                self.assertEqual(found, f"{home}/.local/bin/rmp")
                self.assertEqual(path.split(":").count(f"{home}/.local/bin"), 1)
        for shell, line in (("fish", rmp.RC_LINES["fish"]), ("tcsh", rmp.RC_LINES["csh"]),
                            ("csh", rmp.RC_LINES["csh"])):
            if shutil.which(shell) is None:
                continue
            with self.subTest(shell=shell):
                # Read twice, as a shell started from a shell reads it again:
                # the folder is on PATH once.
                got = subprocess.run([shutil.which(shell), "-c", f"{line}\n{line}\necho $PATH"],
                                     capture_output=True,
                                     text=True, env={"HOME": str(home), "PATH": str(self.bin)})
                self.assertTrue(got.stdout.startswith(f"{home}/.local/bin"), got.stdout)
                self.assertEqual(got.stdout.strip().split(":").count(f"{home}/.local/bin"), 1,
                                 got.stdout)

    def test_from_inside_a_game_it_installs_and_nothing_is_delegated(self):
        home = self.fresh()
        game = DelegationTest.game_with_recording_rmp(self, str(self.tmp / f"g{self.count}"))
        got = self.install(home, cwd=game)
        self.assertEqual(got.returncode, 0, self.said(got))
        self.assertNotIn('"argv"', self.said(got))
        again = subprocess.run([str(self.clone_of(home) / "rmp"), "install"], cwd=game,
                               capture_output=True, text=True, env=self.env_for(home))
        self.assertEqual(again.returncode, 0, again.stdout + again.stderr)
        self.assertNotIn('"argv"', again.stdout)
        self.assertIn("is this framework's rmp", again.stdout)

    def assert_refused_and_nothing_installed(self, home, got, *says):
        self.assertEqual(got.returncode, 1, self.said(got))
        for text in says:
            self.assertIn(text, self.said(got))
        self.assertFalse(self.clone_of(home).exists(), "it cloned anyway")
        self.assertEqual(list(home.iterdir()), [], "it wrote into HOME anyway")

    def test_without_git_it_says_how_to_get_it_and_clones_nothing(self):
        bare = tool_folder(self.tmp / f"nogit{self.count}", without=("git",))
        home = self.fresh()
        self.assert_refused_and_nothing_installed(home, self.install(home, path=bare),
                                                  "rmp needs git")
        apt = tool_folder(self.tmp / f"nogit-apt{self.count}", without=("git",),
                          stubs={"apt-get": "#!/bin/sh\nexit 0\n", "sudo": "#!/bin/sh\nexit 0\n"})
        home = self.fresh()
        self.assert_refused_and_nothing_installed(home, self.install(home, path=apt),
                                                  "  sudo apt install git\n")

    def test_an_old_python_is_refused_by_name_and_nothing_is_cloned(self):
        # The real Python, told it is 3.9: it answers whatever it is asked the
        # way a 3.9 would, so a script that stopped asking would be let in.
        old = ("#!/bin/sh\n"
               'if [ "$1" = -c ]; then\n'
               f'    exec "{sys.executable}" -c \'import sys; code = sys.argv.pop(1); '
               'sys.version_info = (3, 9, 6, "final", 0); exec(code)\' "$2"\n'
               "fi\n"
               f'exec "{sys.executable}" "$@"\n')
        folder = tool_folder(self.tmp / f"py39-{self.count}", without=("python3",),
                             stubs={"python3": old, "dnf": "#!/bin/sh\nexit 0\n"})
        home = self.fresh()
        self.assert_refused_and_nothing_installed(
            home, self.install(home, path=folder), "Python 3.11 or newer",
            "python3 (3.9) is older", "Install it, as root, with:\n  dnf install python3.11\n")
        nothing = tool_folder(self.tmp / f"nopy-{self.count}", without=("python3",))
        home = self.fresh()
        self.assert_refused_and_nothing_installed(home, self.install(home, path=nothing),
                                                  "there is none on PATH")

    def test_a_windows_shell_is_sent_to_install_ps1(self):
        for system in ("MINGW64_NT-10.0-19045", "MSYS_NT-10.0-19045", "CYGWIN_NT-10.0"):
            with self.subTest(system=system):
                folder = tool_folder(self.tmp / f"win{self.count}", without=("uname",),
                                     stubs={"uname": f"#!/bin/sh\necho {system}\n"})
                home = self.fresh()
                self.assert_refused_and_nothing_installed(
                    home, self.install(home, path=folder),
                    "irm https://omardev29.github.io/rmp-docs/install.ps1 | iex")

    @staticmethod
    def rmp_refuses(env: dict, system: str) -> str:
        """What rmp says of this RMP_DRM: session_of()'s own words."""
        try:
            rmp.session_of(env, system, None)
        except rmp.Usage as e:
            return str(e)
        raise AssertionError(f"rmp takes {env} on {system}")

    def test_an_rmp_drm_rmp_refuses_is_refused_in_its_words_and_nothing_is_cloned(self):
        """session_of() refuses an RMP_DRM that is not 1 or 0, by its value,
        and RMP_DRM=1 where there is no DRM/KMS; install.sh read the first as
        unset -- the X11 headers on a console whose rmp then refused every
        build -- and the second as nothing. Seen red: both installed, and
        said nothing of it."""
        for value in ("2", "yes", "true", "on", "01", " 1", "1 ", "-1"):
            with self.subTest(value=value):
                home = self.fresh()
                says = self.rmp_refuses({rmp.DRM_ENV: value}, "Linux")
                self.assert_refused_and_nothing_installed(
                    home, self.install(home, RMP_DRM=value), f"FAIL: {says}\n",
                    "Nothing was installed.")
        folder = tool_folder(self.tmp / f"bsd-drm{self.count}", without=("uname",),
                             stubs={"uname": "#!/bin/sh\necho FreeBSD\n"})
        home = self.fresh()
        says = self.rmp_refuses({rmp.DRM_ENV: "1"}, "FreeBSD")
        self.assert_refused_and_nothing_installed(
            home, self.install(home, path=folder, RMP_DRM="1"), f"FAIL: {says}\n")
        # What rmp takes, it takes too: 0 anywhere, and empty is unset.
        for system, value in (("FreeBSD", "0"), ("FreeBSD", ""), (platform_system(), "")):
            with self.subTest(system=system, value=value):
                self.assertEqual(rmp.session_of({rmp.DRM_ENV: value}, system, None).drm, False)
                folder = tool_folder(self.tmp / f"drm-ok{self.count}", without=("uname",),
                                     stubs={"uname": f"#!/bin/sh\necho {system}\n"})
                type(self).count += 1
                home = self.fresh()
                got = self.install(home, path=folder, RMP_DRM=value)
                self.assertEqual(got.returncode, 0, self.said(got))
                self.assertNotIn("RMP_DRM", self.said(got).replace("(RMP_DRM=0 builds", ""))

    def strip_dev_null(self) -> Path:
        text = INSTALL_SH.read_text()
        stripped, count = re.subn(r"[ \t]*<[ \t]*/dev/null", "", text)
        self.assertGreaterEqual(count, 8, "the script stopped redirecting its commands' stdin")
        copy = self.tmp / f"stripped{self.count}.sh"
        copy.write_text(stripped + "echo RMP_INSTALL_TAIL\n")
        return copy

    def test_a_line_after_the_script_still_runs(self):
        """In `curl | sh` the script is the shell's stdin, and a command that
        reads stdin eats the rest of it. Every tool here reads ALL of its
        stdin, so the line appended after `main "$@"` prints only if each of
        them was handed /dev/null. Seen red: the same script without its
        redirections, under bash, which leaves the rest of a script on stdin
        for whoever reads it next (dash reads ahead into its own buffer and
        hides the mistake, which is why bash is the shell that must fail)."""
        drained = tool_folder(self.tmp / f"drain{self.count}", drain=True)
        copy = self.tmp / f"tail{self.count}.sh"
        copy.write_text(INSTALL_SH.read_text() + "echo RMP_INSTALL_TAIL\n")
        for shell in self.shells():
            for piped in (False, True):
                with self.subTest(shell=shell, piped=piped):
                    home = self.fresh()
                    got = self.install(home, shell=shell, path=drained, script=copy, piped=piped)
                    self.assertEqual(got.returncode, 0, self.said(got))
                    self.assertTrue(got.stdout.decode().endswith("RMP_INSTALL_TAIL\n"),
                                    self.said(got))
                    self.assertTrue((home / ".local" / "bin" / "rmp").is_symlink())
        red = self.strip_dev_null()
        for piped in (False, True):
            with self.subTest(red="bash", piped=piped):
                home = self.fresh()
                got = self.install(home, shell="bash", path=drained, script=red, piped=piped)
                self.assertNotIn("RMP_INSTALL_TAIL", self.said(got))

    def test_an_existing_clone_is_updated_and_not_cloned_again(self):
        home = self.fresh()
        self.assertEqual(self.install(home).returncode, 0)
        before = git_in(self.clone_of(home), self.git_env, "rev-parse", "--short", "HEAD")
        (self.src / "NEWS").write_text("one more\n")
        git_in(self.src, self.git_env, "add", "NEWS")
        git_in(self.src, self.git_env, "commit", "-q", "-m", "news")
        try:
            got = self.install(home)
            self.assertEqual(got.returncode, 0, self.said(got))
            after = git_in(self.clone_of(home), self.git_env, "rev-parse", "--short", "HEAD")
            self.assertEqual(git_in(self.clone_of(home), self.git_env, "rev-parse", "HEAD"),
                             git_in(self.src, self.git_env, "rev-parse", "HEAD"))
            self.assertIn(f"upgraded {before} -> {after}, 1 commit(s)", self.said(got))
            self.assertNotIn("cloning", self.said(got))
        finally:
            git_in(self.src, self.git_env, "reset", "-q", "--hard", "HEAD~1")

    def test_a_clone_from_before_rmp_upgrade_is_updated_by_its_old_name(self):
        """The script comes from the docs site and the clone is the user's: one
        cloned before 2026-12-21 knows `rmp update`, which moved the framework
        then, and no `rmp upgrade`. Run inside a game too, whose own rmp would
        answer for the clone's."""
        home = self.fresh()
        self.assertEqual(self.install(home).returncode, 0)
        old = self.clone_of(home) / "tools" / "rmp.py"
        text = old.read_text()
        # The names it had: upgrade is unknown, update is what upgrade is now.
        for new, was in (('"upgrade": Command(', '"update": Command('),
                         ('GLOBAL_COMMANDS = ("new", "install", "upgrade", "update")',
                          'GLOBAL_COMMANDS = ("new", "install", "update")')):
            self.assertEqual(text.count(new), 1, new)
            text = text.replace(new, was)
        cut = text.index('    "update": Command(\n        "update [force]"')
        text = text[:cut] + text[text.index('    "doctor": Command('):]
        old.write_text(text)
        git_in(self.clone_of(home), self.git_env, "commit", "-qam", "as it was")
        was_src = git_in(self.src, self.git_env, "rev-parse", "HEAD")
        git_in(self.src, self.git_env, "pull", "-q", str(self.clone_of(home)), "main")
        (self.src / "NEWS").write_text("one more\n")
        git_in(self.src, self.git_env, "add", "NEWS")
        git_in(self.src, self.git_env, "commit", "-q", "-m", "news")
        game = fake_project(self.tmp / f"game{self.count}")
        shutil.copy2(RMP_PY, game / "tools" / "rmp.py")
        before = home_snapshot(game)
        try:
            got = self.install(home, cwd=game)
            self.assertEqual(got.returncode, 0, self.said(got))
            self.assertIn("1 commit(s)", self.said(got))
            self.assertEqual(git_in(self.clone_of(home), self.git_env, "rev-parse", "HEAD"),
                             git_in(self.src, self.git_env, "rev-parse", "HEAD"))
            self.assertEqual(home_snapshot(game), before)
        finally:
            git_in(self.src, self.git_env, "reset", "-q", "--hard", was_src)

    def test_a_folder_in_the_way_is_left_alone(self):
        home = self.fresh()
        dest = self.clone_of(home)
        dest.mkdir(parents=True)
        (dest / "mine.txt").write_text("keep me\n")
        got = self.install(home)
        self.assertEqual(got.returncode, 1, self.said(got))
        self.assertIn("is not a clone of the framework", self.said(got))
        self.assertEqual(os.listdir(dest), ["mine.txt"])
        self.assertFalse((home / ".local" / "bin").exists())
        (dest / "mine.txt").unlink()   # an empty folder is no obstacle
        got = self.install(home)
        self.assertEqual(got.returncode, 0, self.said(got))

    def test_what_a_build_still_needs_is_named_with_this_systems_command(self):
        yes, no = "#!/bin/sh\nexit 0\n", "#!/bin/sh\nexit 1\n"
        cases = [
            ({"apt-get": yes, "sudo": yes, "pkg-config": no},
             "this machine still needs: CMake, Ninja, a C++ compiler, the X11 development "
             "headers.\nInstall them with:\n  sudo apt install cmake ninja-build g++ libx11-dev "
             "libxrandr-dev libxi-dev libxcursor-dev libxinerama-dev libgl1-mesa-dev\n"),
            ({"pacman": yes, "doas": yes, "pkg-config": yes, "c++": yes},
             "still needs: CMake, Ninja.\nInstall them with:\n  doas pacman -S --needed cmake "
             "ninja\n"),
            ({"zypper": yes, "cmake": yes, "ninja": yes, "g++": yes, "pkg-config": no},
             "still needs: the X11 development headers.\nInstall them, as root, with:\n"
             "  zypper install libX11-devel libXrandr-devel libXi-devel libXcursor-devel "
             "libXinerama-devel Mesa-libGL-devel\n"),
            ({"apk": yes, "doas": yes, "pkg-config": no},
             "still needs: CMake, Ninja, a C++ compiler, the X11 development headers.\n"
             "Install them with:\n  doas apk add cmake samurai build-base libx11-dev "
             "libxrandr-dev libxi-dev libxcursor-dev libxinerama-dev mesa-dev linux-headers\n"),
            ({"apk": yes, "cmake": yes, "samu": yes, "c++": yes, "pkg-config": no},
             "still needs: the X11 development headers.\nInstall them, as root, with:\n"
             "  apk add libx11-dev libxrandr-dev libxi-dev libxcursor-dev libxinerama-dev "
             "mesa-dev linux-headers\n"),
            ({"uname": "#!/bin/sh\necho FreeBSD\n", "pkg-config": no, "cmake": yes},
             "still needs: Ninja, a C++ compiler, the X11 development headers.\nInstall them, "
             "as root, with:\n  pkg install ninja libX11 libXrandr libXi libXcursor "
             "libXinerama libglvnd mesa-libs\n"),
            ({"pkg-config": no}, "still needs: CMake, Ninja, a C++ compiler, the X11 "
             "development headers.\nInstall them with your system's package manager.\n"),
            ({"cmake": yes, "ninja-build": yes, "clang++": yes, "pkg-config": yes},
             "\nEverything a build needs is here: CMake, Ninja and a C++ compiler.\n"),
        ]
        for stubs, says in cases:
            with self.subTest(stubs=sorted(stubs)):
                folder = tool_folder(self.tmp / f"needs{self.count}",
                                     without=("uname",) if "uname" in stubs else (), stubs=stubs)
                type(self).count += 1
                home = self.fresh()
                got = self.install(home, path=folder)
                self.assertEqual(got.returncode, 0, self.said(got))
                self.assertTrue(got.stdout.decode().endswith(says), self.said(got))


    def test_on_a_linux_console_it_names_the_drm_headers_and_never_x11(self):
        """Stage G: on a console with no desktop rmp builds for DRM/KMS, so what
        a build needs there is libdrm, gbm, EGL and GLES, per system, and no
        X11. Decided the way session_of() decides it. Seen red with the
        console branch taken out: every case below named the X11 headers."""
        if platform_system() != "Linux":
            self.skipTest("uname says Linux here only on Linux")
        yes, no = "#!/bin/sh\nexit 0\n", "#!/bin/sh\nexit 1\n"

        def ps(tty):
            # Only the question install.sh asks: the controlling terminal of $$.
            return (f'#!/bin/sh\n[ "$1 $2 $3" = "-o tty= -p" ] && [ -n "$4" ] || exit 9\n'
                    f'echo "{tty}"\n')
        note = ("This is a Linux console with no desktop: rmp builds games for DRM/KMS here,\n"
                "straight to the screen and with no X11 (RMP_DRM=0 builds for a desktop).\n")
        apt_drm = "libdrm-dev libgbm-dev libegl1-mesa-dev libgles2-mesa-dev"
        apt_x11 = ("libx11-dev libxrandr-dev libxi-dev libxcursor-dev libxinerama-dev "
                   "libgl1-mesa-dev")
        cases = [
            ("logind's tty", {"apt-get": yes, "sudo": yes, "pkg-config": no},
             {"XDG_SESSION_TYPE": "tty"},
             note + "To build a game, this machine still needs: CMake, Ninja, a C++ compiler, "
             "the DRM/KMS development headers.\nInstall them with:\n  sudo apt install cmake "
             f"ninja-build g++ {apt_drm}\n"),
            ("a virtual console, no logind", {"dnf": yes, "pkg-config": no, "ps": ps("tty3")},
             {}, note + "To build a game, this machine still needs: CMake, Ninja, a C++ "
             "compiler, the DRM/KMS development headers.\nInstall them, as root, with:\n"
             "  dnf install cmake ninja-build gcc-c++ libdrm-devel mesa-libgbm-devel "
             "mesa-libEGL-devel mesa-libGLES-devel\n"),
            ("tty12, as ps pads it", {"pacman": yes, "doas": yes, "pkg-config": no,
                                      "cmake": yes, "ninja": yes, "c++": yes,
                                      "ps": ps("tty12   ")},
             {}, note + "To build a game, this machine still needs: the DRM/KMS development "
             "headers.\nInstall them with:\n  doas pacman -S --needed libdrm mesa libglvnd\n"),
            ("Alpine on a console", {"apk": yes, "doas": yes, "pkg-config": no,
                                     "cmake": yes, "samu": yes, "g++": yes},
             {"XDG_SESSION_TYPE": "tty"},
             note + "To build a game, this machine still needs: the DRM/KMS development "
             "headers.\nInstall them with:\n  doas apk add libdrm-dev mesa-dev linux-headers\n"),
            ("RMP_DRM=1 on a desktop", {"zypper": yes, "pkg-config": no, "cmake": yes,
                                        "ninja": yes, "g++": yes},
             {"RMP_DRM": "1", "DISPLAY": ":0"},
             note + "To build a game, this machine still needs: the DRM/KMS development "
             "headers.\nInstall them, as root, with:\n  zypper install libdrm-devel "
             "libgbm-devel Mesa-libEGL-devel Mesa-libGLESv2-devel\n"),
            ("everything there", {"pkg-config": yes, "cmake": yes, "ninja": yes, "g++": yes},
             {"XDG_SESSION_TYPE": "tty"},
             "\n" + note + "Everything a build needs is here: CMake, Ninja and a C++ compiler.\n"),
            # And the desktop, as before, whatever the console's word says.
            ("a display", {"apt-get": yes, "sudo": yes, "pkg-config": no},
             {"XDG_SESSION_TYPE": "tty", "DISPLAY": ":0"},
             "\nTo build a game, this machine still needs: CMake, Ninja, a C++ compiler, the "
             "X11 development headers.\nInstall them with:\n  sudo apt install cmake "
             f"ninja-build g++ {apt_x11}\n"),
            ("a Wayland display", {"apt-get": yes, "sudo": yes, "pkg-config": no, "ps": ps("tty2")},
             {"WAYLAND_DISPLAY": "wayland-0"}, f"g++ {apt_x11}\n"),
            ("SSH", {"apt-get": yes, "sudo": yes, "pkg-config": no, "ps": ps("tty2")},
             {"XDG_SESSION_TYPE": "tty", "SSH_CONNECTION": "10.0.0.2 1 10.0.0.1 22"},
             f"g++ {apt_x11}\n"),
            ("RMP_DRM=0", {"apt-get": yes, "sudo": yes, "pkg-config": no, "ps": ps("tty2")},
             {"XDG_SESSION_TYPE": "tty", "RMP_DRM": "0"}, f"g++ {apt_x11}\n"),
            ("a pts", {"apt-get": yes, "sudo": yes, "pkg-config": no, "ps": ps("pts/0")},
             {}, f"g++ {apt_x11}\n"),
            ("a serial line", {"apt-get": yes, "sudo": yes, "pkg-config": no,
                               "ps": ps("ttyS0")}, {}, f"g++ {apt_x11}\n"),
            ("no terminal", {"apt-get": yes, "sudo": yes, "pkg-config": no, "ps": ps("?")},
             {}, f"g++ {apt_x11}\n"),
            ("FreeBSD's tty", {"uname": "#!/bin/sh\necho FreeBSD\n", "pkg-config": no,
                               "cmake": yes, "ps": ps("ttyv0")},
             {"XDG_SESSION_TYPE": "tty"}, "libXinerama libglvnd mesa-libs\n"),
        ]
        for name, stubs, env, says in cases:
            with self.subTest(case=name):
                folder = tool_folder(self.tmp / f"console{self.count}",
                                     without=("uname",) if "uname" in stubs else (), stubs=stubs)
                type(self).count += 1
                home = self.fresh()
                got = self.install(home, path=folder, **env)
                self.assertEqual(got.returncode, 0, self.said(got))
                out = got.stdout.decode()
                self.assertTrue(out.endswith(says), self.said(got))
                if "DRM/KMS" in says:
                    self.assertNotIn("X11 development", out)
                    self.assertNotIn("libx11", out.lower())
                else:
                    self.assertNotIn("DRM/KMS", out)


def platform_system() -> str:
    import platform
    return platform.system()


class InstallerContractTest(unittest.TestCase):
    """The installers are served from the docs site at FRAMEWORK_REF, and the
    clone they make tracks main: what they ask of rmp has to keep working on
    both sides of that gap. And what they say is checked like the launchers."""

    def calls(self, pattern, text):
        return {m.group(1) for m in re.finditer(pattern, text)}

    def test_they_run_rmp_for_install_and_upgrade_and_nothing_else(self):
        sh = self.calls(r'"\$dest/rmp" ([a-z-]+)', INSTALL_SH.read_text())
        ps1 = self.calls(r"& \$rmp ([a-z-]+)", INSTALL_PS1.read_text())
        self.assertEqual(sh, {"install", "upgrade"})
        self.assertEqual(ps1, {"install", "upgrade"})
        # And, by a variable, upgrade or -- for a clone older than that name --
        # update, never one without asking first.
        self.assertEqual(self.calls(r"(?m)^\s*verb=(\w+)$", INSTALL_SH.read_text()),
                         {"upgrade", "update"})
        self.assertEqual(self.calls(r"\$verb = '(\w+)'", INSTALL_PS1.read_text()),
                         {"upgrade", "update"})
        for name in sh:
            with self.subTest(command=name):
                spec = rmp.COMMANDS[name]
                self.assertFalse(spec.needs_project)
                self.assertFalse(spec.framework_only)
                self.assertTrue(all(w.startswith("[") for w in spec.usage.split()[1:]),
                                f"`rmp {name}` grew a required argument the installers do "
                                "not pass")
                self.assertIn(name, rmp.GLOBAL_COMMANDS)

    def test_the_default_source_is_the_frameworks_url_and_main(self):
        sh = INSTALL_SH.read_text()
        ps1 = INSTALL_PS1.read_text()
        self.assertEqual(re.search(r"(?m)^    url=(\S+)$", sh).group(1), rmp.FRAMEWORK_URL)
        self.assertIn("branch=${RMP_INSTALL_BRANCH:-main}", sh)
        self.assertIn("source=${RMP_INSTALL_SOURCE:-$url}", sh)
        self.assertEqual(re.search(r"\$url = '([^']+)'", ps1).group(1), rmp.FRAMEWORK_URL)
        self.assertIn("else { 'main' }", ps1)

    def test_they_look_for_python_like_the_launchers(self):
        launcher = re.search(r"for py in ([^;]+);", (REPO / "rmp").read_text()).group(1)
        self.assertEqual(re.search(r"for py in ([^;]+);", INSTALL_SH.read_text()).group(1),
                         launcher)
        pattern = r"foreach \(\$candidate in ([^)]+)\)"
        self.assertEqual(re.search(pattern, INSTALL_PS1.read_text()).group(1),
                         re.search(pattern, (REPO / "rmp.ps1").read_text()).group(1))

    def test_install_sh_is_ascii_lf_posix_and_one_function(self):
        data = INSTALL_SH.read_bytes()
        self.assertTrue(data.isascii())
        self.assertNotIn(b"\r", data)
        self.assertTrue(data.startswith(b"#!/bin/sh\n"))
        eol = subprocess.run(["git", "-c", "safe.directory=*", "check-attr", "eol", "--",
                              "tools/install.sh"], cwd=REPO, capture_output=True, text=True)
        self.assertIn("eol: lf", eol.stdout)
        # Nothing runs before the last line has arrived: outside main() there
        # are comments, and the one call at the very end.
        lines = data.decode().splitlines()
        start = lines.index("main() {")
        end = lines.index("}", start)
        outside = [line for line in lines[:start] + lines[end + 1:]
                   if line.strip() and not line.startswith("#")]
        self.assertEqual(outside, ['main "$@"'])
        self.assertEqual(lines[-1], 'main "$@"')
        self.assertTrue(all(line == "" or line.startswith("    ") for line in lines[start + 1:end]),
                        "a line inside main() is not indented: is main() closed early?")

    def test_the_drm_probe_asks_for_what_raylib_builds_drm_against(self):
        """install.sh decides "the DRM/KMS headers are here" by pkg-config, or
        by headers without it, and either way must ask for every library
        raylib's PLATFORM=DRM links (find_library in its CMake) and a header
        of each that raylib includes -- or it says "everything is here" to a
        console that cannot build. Seen red with glesv2 left out of the
        pkg-config list, and with GLES2/gl2.h left out of the headers."""
        cmake = (REPO / "thirdparty" / "raylib" / "cmake" /
                 "LibraryConfigurations.cmake").read_text()
        branch = cmake[cmake.index('elseif ("${PLATFORM}" STREQUAL "DRM")'):]
        branch = branch[:branch.index("elseif", 10)]
        libraries = set(re.findall(r"find_library\(\w+ (\w+)\)", branch))
        # Each library raylib links, as pkg-config and a header name it.
        known = {"drm": ("libdrm", "xf86drm.h"), "gbm": ("gbm", "gbm.h"),
                 "EGL": ("egl", "EGL/egl.h"), "GLESv2": ("glesv2", "GLES2/gl2.h")}
        self.assertEqual(libraries, set(known), "raylib's DRM build links another library: "
                                                "name it here and in install.sh's probe")
        text = INSTALL_SH.read_text()
        probe = re.search(r"pkg-config --exists (libdrm[^<]*?) <", text)
        self.assertIsNotNone(probe, "install.sh has no pkg-config probe for the DRM headers")
        self.assertEqual(set(probe.group(1).split()), {pc for pc, _ in known.values()})
        headers = re.search(r"for h in (xf86drm\.h[^;]*); do", text)
        self.assertIsNotNone(headers, "install.sh has no header probe for the DRM headers")
        self.assertEqual(set(headers.group(1).split()), {h for _, h in known.values()})
        included = ((REPO / "thirdparty" / "raylib" / "src" / "platforms" / "rcore_drm.c")
                    .read_text() + (REPO / "thirdparty" / "raylib" / "src" / "rlgl.h").read_text())
        for _, header in known.values():
            self.assertRegex(included, rf'#include [<"]{re.escape(header)}[>"]',
                             f"raylib does not include {header}")

    def test_the_readme_and_install_sh_name_the_same_apt_packages(self):
        """The README shows the apt lines a person copies, install.sh prints the
        same lists: X11's for a desktop, DRM/KMS's on a console. Seen red with
        one package changed in either file."""
        readme = re.findall(r"(?m)^sudo apt install (.+)$", (REPO / "README.md").read_text())
        text = INSTALL_SH.read_text().replace("\\\n", " ")
        lists = {}
        for need in ("x11", "drm"):
            m = re.search(rf"apt-get:{need}\) say ([^;]+);;", text)
            self.assertIsNotNone(m, f"install.sh has no apt-get:{need} list")
            lists[need] = " ".join(m.group(1).split())
        self.assertEqual([" ".join(line.split()) for line in readme],
                         [lists["x11"], lists["drm"]])
        for package in ("libdrm-dev", "libgbm-dev", "libegl1-mesa-dev", "libgles2-mesa-dev"):
            self.assertIn(package, lists["drm"].split())
        self.assertNotIn("x11", lists["drm"].lower())

    def test_every_shell_parses_install_sh(self):
        for shell in LauncherTest.shells(self):
            with self.subTest(shell=shell):
                got = subprocess.run([shell, "-n", str(INSTALL_SH)], capture_output=True,
                                     text=True)
                self.assertEqual(got.returncode, 0, got.stderr)

    def test_shellcheck_reads_install_sh_as_posix_sh(self):
        if shutil.which("shellcheck") is None:
            if IN_BUILD_IMAGE:
                self.fail("shellcheck is missing inside the build image")
            self.skipTest("shellcheck not installed")
        got = subprocess.run(["shellcheck", "-s", "sh", str(INSTALL_SH)], capture_output=True,
                             text=True)
        self.assertEqual(got.returncode, 0, got.stdout)

    def test_install_ps1_is_ascii_crlf_and_never_exits(self):
        """Under `irm | iex` an exit closes the window the user typed into."""
        data = INSTALL_PS1.read_bytes()
        self.assertTrue(data.isascii())
        self.assertFalse(data.startswith(b"\xef\xbb\xbf"))
        eol = subprocess.run(["git", "-c", "safe.directory=*", "check-attr", "eol", "--",
                              "tools/install.ps1"], cwd=REPO, capture_output=True, text=True)
        self.assertIn("eol: crlf", eol.stdout)
        if b"\r\n" in data:   # a checkout made with the attribute
            self.assertEqual(data.count(b"\n"), data.count(b"\r\n"))
        code = [line for line in data.decode().splitlines()
                if line.strip() and not line.lstrip().startswith("#")]
        # The statement, not Python's sys.exit( inside the probe's string.
        exits = [line for line in code if re.search(r"(?i)(?<![\w.$-])exit\b(?!\s*\()", line)]
        self.assertEqual(exits, [])
        self.assertEqual((code[0].strip(), code[-1].strip()), ("& {", "}"),
                         "all of it is one script block, so iex leaves no variable behind")
        self.assertGreaterEqual(sum("throw " in line for line in code), 4)

    def test_pwsh_parses_install_ps1_when_there(self):
        pwsh = shutil.which("pwsh")
        if pwsh is None:
            self.skipTest("pwsh not installed; the Windows job runs it for real")
        got = subprocess.run([pwsh, "-NoProfile", "-NonInteractive", "-Command",
                              "$t = $null; $e = $null; [void][System.Management.Automation."
                              f"Language.Parser]::ParseFile('{INSTALL_PS1}', [ref]$t, [ref]$e); "
                              "$e.Count"], capture_output=True, text=True)
        self.assertEqual(got.stdout.strip(), "0", got.stdout + got.stderr)


class InstallPs1UnderIexTest(InstallFixture):
    """install.ps1 the way `irm | iex` runs it, where a pwsh is at hand. On
    Linux a stand-in rmp.cmd (an executable sh script) records what it was
    asked; the Windows job runs the real one, the registry and cmd.exe."""

    @classmethod
    def setUpClass(cls):
        if shutil.which("pwsh") is None:
            raise unittest.SkipTest("pwsh not installed; the Windows job runs install.ps1")
        super().setUpClass()
        fake = cls.src / "rmp.cmd"
        fake.write_text('#!/bin/sh\necho "rmp.cmd $*" >> "$LOCALAPPDATA/calls.txt"\n')
        fake.chmod(0o755)
        git_in(cls.src, cls.git_env, "add", "-A")
        git_in(cls.src, cls.git_env, "commit", "-q", "-m", "a stand-in rmp.cmd")

    def iex(self, local: Path, path=None):
        env = dict(os.environ, **self.git_env, LOCALAPPDATA=str(local),
                   RMP_INSTALL_SOURCE=str(self.src))
        if path:
            env["PATH"] = path
        return subprocess.run([shutil.which("pwsh"), "-NoProfile", "-NonInteractive", "-Command",
                               f"Get-Content -Raw '{INSTALL_PS1}' | Invoke-Expression; "
                               "'RMP_AFTER_IEX'"], capture_output=True, text=True, env=env,
                              timeout=180)

    def test_it_returns_to_its_caller_and_runs_install_then_upgrade(self):
        local = self.fresh("local")
        got = self.iex(local)
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertTrue(got.stdout.rstrip().endswith("RMP_AFTER_IEX"), got.stdout)
        self.assertTrue((local / "rmp" / ".git").is_dir())
        self.assertEqual((local / "calls.txt").read_text(), "rmp.cmd install\n")
        again = self.iex(local)
        self.assertTrue(again.stdout.rstrip().endswith("RMP_AFTER_IEX"), again.stdout)
        self.assertEqual((local / "calls.txt").read_text(),
                         "rmp.cmd install\nrmp.cmd upgrade --help\nrmp.cmd upgrade\n"
                         "rmp.cmd install\n")

    def test_without_git_it_throws_and_clones_nothing(self):
        local = self.fresh("local")
        folder = tool_folder(self.tmp / f"ps-nogit{self.count}", without=("git",))
        got = self.iex(local, path=f"{folder}{os.pathsep}{Path(shutil.which('pwsh')).parent}")
        self.assertNotEqual(got.returncode, 0)
        self.assertNotIn("RMP_AFTER_IEX", got.stdout)
        self.assertIn("winget install --id Git.Git -e", got.stdout)
        self.assertFalse((local / "rmp").exists())


class UpgradeTest(unittest.TestCase):
    """`rmp upgrade`, on a clone made by git: main moves forward to origin's,
    or nothing moves and it says why."""

    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("git not installed")
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)
        self.env = git_identity(self.tmp)
        self.src = make_framework_source(self.tmp / "src", self.env)
        git_in(self.tmp, self.env, "clone", "-q", str(self.src), "clone")
        self.clone = self.tmp / "clone"

    def tearDown(self):
        self._tmp.cleanup()

    def upgrade(self, clone=None):
        return subprocess.run([sys.executable, str((clone or self.clone) / "tools" / "rmp.py"),
                               "upgrade"], cwd=self.tmp, capture_output=True, text=True,
                              env=dict(os.environ, **self.env), stdin=subprocess.DEVNULL)

    def head(self, where=None):
        return git_in(where or self.clone, self.env, "rev-parse", "HEAD")

    def commit_in(self, where, name="NEWS"):
        (where / name).write_text("more\n")
        git_in(where, self.env, "add", name)
        git_in(where, self.env, "commit", "-q", "-m", name)

    def refused(self, *says):
        before = self.head()
        got = self.upgrade()
        self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
        for text in says:
            self.assertIn(text, got.stdout)
        self.assertEqual(self.head(), before, "it moved anyway")

    def test_up_to_date_says_so(self):
        got = self.upgrade()
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        short = git_in(self.clone, self.env, "rev-parse", "--short", "HEAD")
        self.assertIn(f"up to date at {short}", got.stdout)

    def test_a_new_commit_on_origin_is_a_fast_forward_and_says_from_what_to_what(self):
        before = git_in(self.clone, self.env, "rev-parse", "--short", "HEAD")
        self.commit_in(self.src)
        self.commit_in(self.src, "MORE")
        got = self.upgrade()
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertEqual(self.head(), self.head(self.src))
        after = git_in(self.clone, self.env, "rev-parse", "--short", "HEAD")
        self.assertIn(f"upgraded {before} -> {after}, 2 commit(s)", got.stdout)
        self.assertEqual(len(git_in(self.clone, self.env, "log", "--merges", "--oneline")), 0)

    def test_changes_of_its_own_are_refused(self):
        self.commit_in(self.src)
        (self.clone / "rmp.cmd").write_text("changed\n")
        self.refused("changes of its own", "rmp.cmd", "stash")

    def test_an_untracked_file_is_no_change(self):
        self.commit_in(self.src)
        (self.clone / "notes.txt").write_text("mine\n")
        got = self.upgrade()
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        self.assertEqual(self.head(), self.head(self.src))

    def test_another_branch_or_no_branch_is_refused(self):
        self.commit_in(self.src)
        git_in(self.clone, self.env, "switch", "-q", "-c", "topic")
        self.refused("is on topic", "only moves main", "switch main")
        git_in(self.clone, self.env, "switch", "-q", "--detach", "main")
        self.refused("a detached HEAD")

    def test_no_origin_is_refused(self):
        git_in(self.clone, self.env, "remote", "remove", "origin")
        self.refused("no origin", f"remote add origin {rmp.FRAMEWORK_URL}")

    def test_commits_origin_does_not_have_are_never_merged(self):
        self.commit_in(self.clone, "LOCAL")
        self.refused("1 commit(s) that origin's main does not", "never merges")
        self.commit_in(self.src)    # diverged, not only ahead
        self.refused("never merges")

    def test_an_unreachable_origin_is_refused(self):
        git_in(self.clone, self.env, "remote", "set-url", "origin", str(self.tmp / "gone"))
        self.refused("could not fetch main from origin")

    def test_a_copy_that_is_not_a_clone_is_refused(self):
        copy = self.tmp / "copy"
        shutil.copytree(self.clone, copy, ignore=shutil.ignore_patterns(".git"))
        got = self.upgrade(copy)
        self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
        self.assertIn("is not a git clone", got.stdout)

    def test_a_games_copy_refuses_install_upgrade_and_update(self):
        """A game's own tools/rmp.py is not the framework: it has no clone to
        move, nothing newer to bring the game to, and never puts itself on
        PATH."""
        game = fake_project(self.tmp / "game")
        shutil.copy2(RMP_PY, game / "tools" / "rmp.py")
        for command in ("upgrade", "update", "install"):
            with self.subTest(command=command):
                got = subprocess.run([sys.executable, str(game / "tools" / "rmp.py"), command],
                                     cwd=game, capture_output=True, text=True,
                                     env=dict(os.environ, HOME=str(self.tmp / "home")))
                self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
                self.assertIn("belongs to the game", got.stdout)
                self.assertFalse((self.tmp / "home").exists())


# A framework in miniature for UpdateTest: the files rmp update asks for, and a
# tools/rmp.py whose `new` gives a game what the real one does -- every tracked
# file but the marker, LICENSE under its new name, a README, the submodule's
# pin, all of it in a new repository's index.
SMALL_NEW = '''\
import pathlib, shutil, subprocess, sys
here, game = pathlib.Path(__file__).resolve().parents[1], pathlib.Path(sys.argv[2])
git = lambda where, *a: subprocess.run(["git", "-C", str(where), *a], check=True,
                                       capture_output=True, text=True).stdout
game.mkdir()
git(game, "init", "-q")
for entry in git(here, "ls-files", "-s").splitlines():
    meta, path = entry.split("\\t")
    if path == "tests/configure_test.py":
        continue
    if meta.startswith("160000"):
        pin = meta.split()[1]
        continue
    to = game / ("thirdparty/rmp/LICENSE" if path == "LICENSE" else path)
    to.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(here / path, to)
(game / "README.md").write_text("a game\\n")
git(game, "add", "-A")
git(game, "update-index", "--add", "--cacheinfo", f"160000,{pin},thirdparty/raylib-ios")
'''

# configure.py's half: it refuses a key the framework dropped, and writes the
# CI's file from the .toml.
SMALL_CONFIGURE = '''\
import pathlib, sys
if "old_key" in pathlib.Path("rmp.toml").read_text():
    sys.exit("rmp.toml:2: old_key is new_key now")
ci = pathlib.Path(".gitlab-ci.yml")
if "sync = true" in ci.read_text():
    ci.write_text(ci.read_text().replace("sync = true", "synced"))
'''


def numbered(name: str, **lines: str | None) -> str:
    """Thirty lines of text, some of them given: l7="..." is line 7, and
    l7=None is no line there."""
    given = (lines.get(f"l{i}", f"{name} line {i}") for i in range(1, 31))
    return "".join(line + "\n" for line in given if line is not None)


class WithASmallFrameworkTest(unittest.TestCase):
    """`rmp new`, `rmp upgrade` and what `rmp deploy` asks of git first, in this process: a
    framework of a few files, and git itself. NewTest and UpgradeTest do it whole, with the
    real one and rmp started as a program; here is each answer and each refusal, in its words."""

    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("git not installed")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name).resolve()
        # Its words in English, on a machine in any language: some of them are compared.
        self.env = {**git_identity(self.tmp), "HOME": str(self.tmp), "USERPROFILE": str(self.tmp),
                    "LC_ALL": "C", "LANGUAGE": ""}
        self.fw = self.tmp / "framework"
        for path in (rmp.FRAMEWORK_MARKER, "LICENSE", rmp.TOML, "src/main.cpp", "tools/rmp.py"):
            (self.fw / path).parent.mkdir(parents=True, exist_ok=True)
            (self.fw / path).write_text(f"{path}\n")
        (self.fw / rmp.GITLINKS[0]).mkdir(parents=True)
        self.git("init", "-q", "-b", "main")
        self.git("add", "-A")
        self.git("update-index", "--add", "--cacheinfo", f"160000,{'1a' * 20},{rmp.GITLINKS[0]}")
        self.git("commit", "-q", "-m", "one")

    def git(self, *argv, where=None):
        return git_in(where or self.fw, self.env, *argv)

    def call(self, *argv, framework=None, code=0, **patches):
        """What rmp says, run by that framework's own copy and from the folder above it."""
        patches = {"__file__": str((framework or self.fw) / "tools" / "rmp.py"), **patches}
        with unittest.mock.patch.multiple(rmp, **patches), environment(**self.env), \
                contextlib.chdir(self.tmp):
            got, out, err = call(list(argv), cwd=self.tmp)
        self.assertEqual(got, code, out + err)
        return err if code == rmp.USAGE else out

    # --- rmp new ---------------------------------------------------------------
    def new(self, *argv, code=0, fails=None, **patches):
        def make_game(*made):
            self.made = made
            (made[1] / ".git").mkdir()
            (made[1] / ".git" / "HEAD").write_text("")
            (made[1] / "main.cpp").write_text("")
            if fails:
                raise fails
        self.made = None
        configure = rmp.load_configure(REPO)
        return self.call("new", *argv, code=code, make_game=make_game, load_configure=lambda fw: configure,
                         **patches)

    def test_new_says_what_it_made_and_what_is_still_to_choose(self):
        self.assertEqual(self.new("My-game_2"), """\
created My-game_2/ from rmp (1 files; raylib-iOS pinned at 1a1a1a1a)

  [project] name     My-game_2    the executable, save folder and store names
  android id         com.example.my_game_2
  ios bundle id      com.example.my-game-2

  Those ids are placeholders, and a tag build refuses them. Set real ones in
  rmp.toml before your first release: a Google Play id is
  permanent.

next:
  cd My-game_2
  rmp run
  git commit -m "New game"
  git submodule update --init      only to build for iOS

The game has no licence of its own; choosing one is yours. The framework's
MIT notice ships with every build, in LICENSES.txt.
""")
        framework, target, *names, entries = self.made
        self.assertEqual((framework, target, names), (self.fw, self.tmp / "My-game_2", [
            "My-game_2", "com.example.my_game_2", "com.example.my-game-2"]))
        self.assertEqual({path for _, _, path in entries}, {
            rmp.FRAMEWORK_MARKER, "LICENSE", rmp.TOML, "src/main.cpp", "tools/rmp.py", rmp.GITLINKS[0]})
        self.assertEqual(self.new("--list").splitlines(), sorted([
            "README.md", rmp.MADE_FROM, rmp.GITLINKS[0], rmp.SHIPPED_TOML, rmp.TOML, "src/main.cpp",
            "tools/rmp.py", "thirdparty/rmp/LICENSE"]))
        self.assertIsNone(self.made)

    def test_new_refuses_a_name_that_is_not_a_programs_and_says_one_that_is(self):
        for name, instead in (("2048", "game_2048"), ("my game", "my_game"), ("ni\u00f1o!", "ni\u00f1o_"),
                              ("rmp", "rmp"), ("Con", "Con"), ("_x", "game__x")):
            with self.subTest(name=name):
                self.assertEqual(self.new(name, code=rmp.USAGE), (
                    f"rmp new: {name!r} cannot be a game's name -- it becomes the executable on five operating "
                    f"systems. Letters, digits, _ and -, starting with a letter; for instance {instead!r}.\n"))
        for argv in ((), ("a", "b")):
            self.assertEqual(self.new(*argv, code=rmp.USAGE), "rmp new: rmp new DIR, for example: rmp new my_game\n")
        self.assertIsNone(self.made)

    def test_new_makes_nothing_over_anything(self):
        (self.tmp / "file").write_text("")
        (self.tmp / "full").mkdir()
        (self.tmp / "full" / "work.txt").write_text("")
        for where, says in (("framework", f"{self.fw} is inside the framework; make the game somewhere else"),
                            ("framework/x", f"{self.fw / 'x'} is inside the framework; make the game somewhere else"),
                            ("file", f"{self.tmp / 'file'} exists and is not a folder"),
                            ("full", f"{self.tmp / 'full'} is not empty")):
            with self.subTest(where=where):
                self.assertEqual(self.new(where, code=1), f"FAIL: {says}\n")
                self.assertIsNone(self.made)
        # And what it could not finish leaves nothing behind it.
        (self.tmp / "empty").mkdir()
        for where in ("empty", "fresh"):
            with self.subTest(where=where):
                self.assertEqual(self.new(where, code=1, fails=rmp.Refused("no luck")), "FAIL: no luck\n")
                self.assertIsNotNone(self.made)
        self.assertEqual(sorted(p.name for p in self.tmp.iterdir()),
                         ["empty", "file", "framework", "full", "gitconfig"])
        self.assertEqual(list((self.tmp / "empty").iterdir()), [])

    def test_new_is_a_clone_of_the_frameworks_to_do(self):
        self.assertEqual(self.new("g", code=1, shutil=types.SimpleNamespace(which=lambda tool: None)),
                         "FAIL: rmp new needs git\n")
        copy = self.tmp / "copy"
        shutil.copytree(self.fw, copy, ignore=shutil.ignore_patterns(".git"))
        says = f"FAIL: rmp new needs a git clone of the framework, and {copy} is not one\n"
        self.assertEqual(self.new("g", framework=copy, code=1), says)
        self.git("init", "-q", where=self.tmp)  # a repository, and not the framework's own
        self.assertEqual(self.new("g", framework=copy, code=1), says)
        (copy / rmp.FRAMEWORK_MARKER).unlink()
        self.assertEqual(self.new("g", framework=copy, code=1), (
            f"FAIL: this rmp belongs to the game in {copy}; `rmp new` needs the framework's rmp on PATH\n"))
        self.assertIsNone(self.made)

    # --- rmp upgrade -------------------------------------------------------------
    def installed(self) -> Path:
        """A clone of the framework, as install.sh leaves one."""
        self.git("clone", "-q", str(self.fw), str(self.tmp / "installed"))
        return self.tmp / "installed"

    def release(self, path="news.txt") -> str:
        (self.fw / path).write_text("news\n")
        self.git("add", path)
        self.git("commit", "-q", "-m", path)
        return self.git("rev-parse", "--short", "HEAD")

    def test_upgrade_moves_main_and_says_how_far(self):
        copy = self.installed()
        before = self.git("rev-parse", "--short", "HEAD")
        self.assertEqual(self.call("upgrade", framework=copy), f"  ok       up to date at {before}  (~/installed)\n")
        self.release("a.txt")
        after = self.release("b.txt")
        self.assertEqual(self.call("upgrade", framework=copy), (
            f"  upgraded {before} -> {after}, 2 commit(s)  (~/installed)\n"
            "rmp update, inside a game, brings the game to it\n"))
        self.assertTrue((copy / "b.txt").is_file())

    def test_upgrade_never_mixes_anything_and_says_what_is_in_the_way(self):
        copy = self.installed()

        def says(text, **more):
            self.assertEqual(self.call("upgrade", framework=copy, code=1, **more), f"FAIL: {text}\n")
        says("rmp upgrade needs git", shutil=types.SimpleNamespace(which=lambda tool: None))
        here = self.git("rev-parse", "HEAD")
        self.release()
        (copy / "LICENSE").write_text("mine\n")
        says(f"{copy} has changes of its own, and an upgrade would have to mix them in:\n M LICENSE\n"
             f"  git -C {copy} stash     # to set them aside")
        self.git("checkout", "-q", "LICENSE", where=copy)
        for argv, on in ((("switch", "-q", "-c", "mine"), "mine"), (("switch", "-q", "--detach"), "a detached HEAD")):
            self.git(*argv, where=copy)
            says(f"{copy} is on {on}, and rmp upgrade only moves main:\n  git -C {copy} switch main")
        self.git("switch", "-q", "main", where=copy)
        # A file git does not track, where the upgrade brings one: git refuses, in its own words.
        (copy / "news.txt").write_text("mine\n")
        said = self.call("upgrade", framework=copy, code=1)
        self.assertTrue(said.startswith("FAIL: git merge --ff-only failed:\n"), said)
        self.assertIn("\nerror: The following untracked", said)
        self.assertEqual((copy / "news.txt").read_text(), "mine\n")
        (copy / "news.txt").unlink()
        self.git("commit", "-q", "--allow-empty", "-m", "mine", where=copy)
        says(f"main in {copy} has 1 commit(s) that origin's main does not, and rmp upgrade never merges. Push "
             "them, or move them to a branch.")
        self.git("reset", "-q", "--hard", "HEAD^", where=copy)
        self.fw.rename(self.tmp / "gone")
        said = self.call("upgrade", framework=copy, code=1)
        self.assertTrue(said.startswith("FAIL: could not fetch main from origin:\n"), said)
        self.assertIn("\nfatal: ", said)
        self.git("remote", "rename", "origin", "upstream", where=copy)
        says(f"{copy} has no origin to update from:\n  git -C {copy} remote add origin {rmp.FRAMEWORK_URL}")
        self.assertEqual(self.git("rev-parse", "HEAD", where=copy), here)
        rmp.remove_tree(copy / ".git")
        for around in (False, True):  # no repository at all, and somebody else's around it
            if around:
                self.git("init", "-q", where=self.tmp)
            says(f"{copy} is not a git clone, so there is nothing to update it from. Update it the way you got it.")

    # --- rmp deploy --------------------------------------------------------------
    def test_a_deploy_starts_from_what_is_committed_and_a_new_tag(self):
        ctx = rmp.Ctx(self.fw)

        def ask(tag="v1.0.0"):
            with environment(**self.env), contextlib.redirect_stdout(io.StringIO()) as out:
                try:
                    return rmp.deploy_preflight(ctx, tag), out.getvalue()
                except rmp.Refused as e:
                    return str(e), out.getvalue()
        (self.fw / "untracked.txt").write_text("")  # it is in no commit, and changes none
        self.assertEqual(ask(), (None, ""))
        dirty = "uncommitted changes. Commit or stash them first."
        (self.fw / "LICENSE").write_text("changed\n")
        self.assertEqual(ask(), (dirty, " M LICENSE\n?? untracked.txt\n"))
        self.git("add", "LICENSE")
        self.assertEqual(ask(), (dirty, "M  LICENSE\n?? untracked.txt\n"))
        self.git("commit", "-q", "-m", "changed")
        self.git("tag", "v1.0.0")
        self.git("branch", "v2.0.0")  # a branch of that name is no tag
        self.assertEqual(ask(), ("the tag v1.0.0 already exists here.\n"
                                 "  git tag -d v1.0.0     # if it was never pushed", ""))
        self.assertEqual(ask("v2.0.0"), (None, ""))


class TreeOfTest(unittest.TestCase):
    def test_what_git_says_of_a_commit(self):
        sha, other = "a" * 40, "b" * 64
        for said, want in (
                ("", {}), (f"100644 blob {sha}\ta b.txt\0", {"a b.txt": ("100644", sha)}),
                (f"100755 blob {sha}\tx/\ta\nb\0" f"160000 commit {other}\tios\0",
                 {"x/\ta\nb": ("100755", sha), "ios": ("160000", other)})):
            with unittest.mock.patch.object(rmp, "git_must", return_value=said):
                self.assertEqual(rmp.tree_of(Path("g")), want)

    def test_what_is_no_file_of_a_commit_is_said_and_not_thrown(self):
        for said in ("0", "100644 blob\ta", f"100644 blob {'a' * 40}", f"100644 blob {'a' * 40}\t",
                     "x blob aa\ta"):
            with self.subTest(said=said), unittest.mock.patch.object(rmp, "git_must", return_value=said + "\0"):
                with self.assertRaises(rmp.Refused) as refused:
                    rmp.tree_of(Path("g"))
                self.assertIn("which is no file of a commit", str(refused.exception))


class UpdateTest(unittest.TestCase):
    """`rmp update`: the framework's part of a game moves to the framework's
    commit, git merging what the game changed in it; what is the game's is not
    read; and whatever cannot be merged is named, or undone."""

    PIN, NEXT_PIN = "1" * 40, "2" * 40

    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("git not installed")
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.tmp = Path(self._tmp.name).resolve()
        self.env = git_identity(self.tmp)
        self.fw = self.tmp / "framework"
        self.fw.mkdir()
        git_in(self.fw, self.env, "init", "-q", "-b", "main")
        git_in(self.fw, self.env, "update-index", "--add", "--cacheinfo",
               f"160000,{self.PIN},thirdparty/raylib-ios")
        (self.fw / "thirdparty" / "raylib-ios").mkdir(parents=True)
        self.v1 = self.release({
            rmp.FRAMEWORK_MARKER: "", "LICENSE": "MIT\n", "tools/rmp.py": SMALL_NEW,
            "tools/configure.py": SMALL_CONFIGURE, ".gitlab-ci.yml": "jobs\n",
            "CMakeLists.txt": numbered("cmake"), "cmake/degraded.cmake": numbered("degraded"),
            "cmake/tcc.cmake": numbered("tcc"), "include/rmp/app.h": numbered("app.h"),
            "src/rmp/app/app.cpp": numbered("app.cpp"), "src/rmp/app/clock.cpp": numbered("clock"),
            "raymob/build.gradle": numbered("gradle"), "raymob/app/x.java": numbered("java"),
            "thirdparty/raylib/logo.bin": b"\0one\0", "game.cmake": "# yours\n",
            rmp.TOML: '[project]\nname = "demo"\n', "src/main.cpp": "// template\n",
            "src/scenes/main_menu.cpp": "// template\n", "resources/logo.png": b"\0logo"})

    def release(self, files: dict, pin: str | None = None) -> str:
        """A commit of the framework: {path: text, bytes, or None to remove}."""
        for path, text in files.items():
            where = self.fw / path
            if text is None:
                where.unlink()
                continue
            where.parent.mkdir(parents=True, exist_ok=True)
            where.write_bytes(text if isinstance(text, bytes) else text.encode())
        git_in(self.fw, self.env, "add", "-A", "--", *(files or ["LICENSE"]))
        if pin:
            git_in(self.fw, self.env, "update-index", "--cacheinfo",
                   f"160000,{pin},thirdparty/raylib-ios")
        git_in(self.fw, self.env, "commit", "-q", "-m", "a release")
        return git_in(self.fw, self.env, "rev-parse", "HEAD")

    def game(self, name="game", at: str | None = "HEAD") -> Path:
        """A game made by the framework as it is now, committed, with the
        record of `at` in it (None: a game from before there was one)."""
        game = self.tmp / name
        subprocess.run([sys.executable, str(self.fw / "tools" / "rmp.py"), "new", str(game)],
                       check=True, env=dict(os.environ, **self.env))
        (game / "thirdparty" / "raylib-ios").mkdir(parents=True)
        if at is not None:
            commit = git_in(self.fw, self.env, "rev-parse", at)
            (game / rmp.MADE_FROM).write_text(rmp.made_from_text(commit))
            git_in(game, self.env, "add", rmp.MADE_FROM)
        git_in(game, self.env, "commit", "-q", "-m", "New game")
        return game

    def change(self, game: Path, files: dict) -> None:
        """The game's own work, committed."""
        for path, text in files.items():
            where = game / path
            if text is None:
                rmp.remove_tree(where)
                continue
            where.parent.mkdir(parents=True, exist_ok=True)
            where.write_bytes(text if isinstance(text, bytes) else text.encode())
        git_in(game, self.env, "add", "-A", "--", *files)
        git_in(game, self.env, "commit", "-q", "-m", "mine")

    def update(self, game: Path, *args, code=0) -> str:
        with unittest.mock.patch.object(rmp, "this_framework", lambda command: self.fw), \
                environment(**self.env):
            got, out, err = call(["update", *args], cwd=game)
        self.assertEqual(got, code, out + err)
        # However it ended: no checkout and no change left in the framework.
        self.assertEqual(git_in(self.fw, self.env, "worktree", "list").count("\n"), 0)
        self.assertEqual(git_in(self.fw, self.env, "status", "--porcelain"), "")
        return out + err

    def status(self, game: Path) -> dict:
        out = {}
        for line in git_in(game, self.env, "status", "--porcelain", "--no-renames").split("\n"):
            if line.strip():
                out[line.strip().split(" ", 1)[1].strip()] = line[:2].strip()
        return out

    def assertUntouched(self, game: Path):
        self.assertEqual(git_in(game, self.env, "status", "--porcelain"), "")

    # --- what moves, and what does not --------------------------------------

    def test_the_frameworks_part_moves_and_nothing_of_the_games_does(self):
        game = self.game()
        self.change(game, {"src/main.cpp": "// my game\n", "src/objects/ship.cpp": "// a ship\n",
                           "resources/logo.png": None})
        head = git_in(game, self.env, "rev-parse", "HEAD")
        v2 = self.release({
            "src/rmp/app/app.cpp": numbered("app.cpp", l3="a fix"), "include/rmp/ecs.h": "new\n",
            "cmake/tcc.cmake": None, "LICENSE": "MIT, 2027\n",
            # And in the framework's own demo game, which a game's part is not.
            "src/main.cpp": "// another template\n", "src/scenes/main_menu.cpp": "// another\n",
            "src/scenes/credits.cpp": "// more\n", rmp.TOML: '[project]\nname = "demo2"\n',
            "resources/logo.png": b"\0another", "game.cmake": "# yours, reworded\n"})
        out = self.update(game)
        self.assertEqual(self.status(game), {
            "src/rmp/app/app.cpp": "M", "include/rmp/ecs.h": "A", "cmake/tcc.cmake": "D",
            "thirdparty/rmp/LICENSE": "M", rmp.MADE_FROM: "M"})
        self.assertIn(f"updated  rmp {self.v1[:7]} -> {v2[:7]}: 5 file(s)", out)
        self.assertIn(f'git commit -m "Update rmp to {v2[:7]}"', out)
        self.assertEqual((game / "src/rmp/app/app.cpp").read_text(), numbered("app.cpp", l3="a fix"))
        self.assertEqual((game / "src/main.cpp").read_text(), "// my game\n")
        self.assertFalse((game / "src/scenes/credits.cpp").exists())
        self.assertEqual(rmp.recorded_commit(game), v2)
        # Staged, and not committed: the game looks at it first.
        self.assertEqual(git_in(game, self.env, "rev-parse", "HEAD"), head)
        git_in(game, self.env, "commit", "-q", "-m", "Update rmp")
        self.assertIn(f"up to date with rmp {v2[:7]}", self.update(game))
        self.assertUntouched(game)

    def test_changes_in_other_places_are_merged(self):
        game = self.game()
        self.change(game, {"CMakeLists.txt": numbered("cmake", l28="mine"),
                           "cmake/degraded.cmake": numbered("degraded", l2="mine")})
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        self.update(game)
        self.assertEqual((game / "CMakeLists.txt").read_text(),
                         numbered("cmake", l2="theirs", l28="mine"))
        self.assertEqual((game / "cmake/degraded.cmake").read_text(),
                         numbered("degraded", l2="mine"))

    def test_the_submodules_pin_moves_with_it(self):
        game = self.game()
        self.release({}, pin=self.NEXT_PIN)
        self.update(game)
        self.assertIn(self.NEXT_PIN, git_in(game, self.env, "ls-files", "-s",
                                            "thirdparty/raylib-ios"))

    def test_what_configure_writes_for_the_ci_is_staged_too(self):
        game = self.game()
        self.release({".gitlab-ci.yml": "jobs\nsync = true\n"})
        self.update(game)
        self.assertEqual(git_in(game, self.env, "diff", "--name-only"), "")
        self.assertIn("synced", git_in(game, self.env, "show", ":.gitlab-ci.yml"))

    def test_a_game_in_a_folder_of_a_bigger_repository(self):
        made = self.game()
        shop = self.tmp / "shop"
        shop.mkdir()
        rmp.remove_tree(made / ".git")
        (made / "thirdparty" / "raylib-ios").rmdir()
        shutil.move(str(made), str(shop / "game"))
        (shop / "CMakeLists.txt").write_text("the shop's\n")
        git_in(shop, self.env, "init", "-q")
        git_in(shop, self.env, "add", "-A")
        git_in(shop, self.env, "commit", "-q", "-m", "all of it")
        self.change(shop / "game", {"CMakeLists.txt": numbered("cmake", l28="mine")})
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs"),
                      "raymob/build.gradle": numbered("gradle", l5="theirs")})
        self.update(shop / "game")
        self.assertEqual((shop / "game" / "CMakeLists.txt").read_text(),
                         numbered("cmake", l2="theirs", l28="mine"))
        self.assertEqual((shop / "CMakeLists.txt").read_text(), "the shop's\n")
        self.assertEqual(sorted(self.status(shop)), [
            "game/CMakeLists.txt", "game/raymob/build.gradle", f"game/{rmp.MADE_FROM}"])

    def test_game_cmake_is_given_once(self):
        self.release({"game.cmake": None})
        old, had = self.game("old"), None
        self.release({"game.cmake": "# yours\n"})
        had = self.game("had")
        self.change(had, {"game.cmake": None})
        self.release({"game.cmake": "# reworded\n", "CMakeLists.txt": numbered("cmake", l2="x")})
        self.update(old)
        self.assertEqual((old / "game.cmake").read_text(), "# reworded\n")
        self.update(had)     # it had one, and threw it away
        self.assertFalse((had / "game.cmake").exists())

    # --- a game whose framework has no comments (rmp strip) -------------------

    CODE = textwrap.dedent("""\
        // The file.
        #include <a.h>

        // One.
        int one() {
            return 1; // of them
        }

        // Two.
        int two() {
            // Inside.
            return 2;
        }
        """)
    BETTER = CODE.replace("// One.", "// One, said better.\n// In two lines.").replace("return 1;", "return 11;")

    def strip(self, game, *words, code=0) -> str:
        with quiet() as out:
            self.assertEqual(rmp.load_tool(REPO, "strip").main(list(words), game, game), code, out.getvalue())
        return out.getvalue()

    def stripped(self, *words, before=None, after=None) -> Path:
        """A game of a framework with comments in it, saved without them and committed;
        what it changed in it before, and since."""
        if "int clock;" not in (self.fw / "src/rmp/app/clock.cpp").read_text():
            self.release({"src/rmp/app/app.cpp": self.CODE, "include/rmp/app.h": "// App.\nint app();\n",
                          "src/rmp/app/clock.cpp": "// Clock.\nint clock;\n",
                          "src/scenes/main_menu.cpp": "// Mine.\nint menu;\n"})
        game = self.game()
        if before:
            self.change(game, before)
        self.strip(game, *(words or ("src/rmp", "include/rmp")), "save")
        for path, (old, new) in (after or {}).items():
            text = (game / path).read_text()
            self.assertEqual(text.count(old), 1)
            (game / path).write_text(text.replace(old, new))
        git_in(game, self.env, "add", "-A")
        git_in(game, self.env, "commit", "-q", "-m", "no comments")
        return game

    def read(self, game, path):
        return (game / path).read_text()

    def test_what_was_stripped_moves_with_no_comments_and_they_are_the_new_ones(self):
        game = self.stripped()
        self.release({"src/rmp/app/app.cpp": self.BETTER, "include/rmp/app.h": "// The app.\nint app();\n",
                      "CMakeLists.txt": numbered("cmake", l2="theirs")})
        out = self.update(game)
        self.assertIn("  stripped 3 file(s) of the framework, still without their comments\n", out)
        self.assertEqual(self.read(game, "src/rmp/app/app.cpp"), (
            f"// rmp strip: its comments are in {rmp.COMMENTS}\n#include <a.h>\n\nint one() {{\n    return 11;\n"
            "}\n\nint two() {\n    return 2;\n}\n"))
        copy = rmp.COMMENTS + "src/rmp/app/app.cpp.txt"
        self.assertEqual(self.status(game), {
            "src/rmp/app/app.cpp": "M", copy: "M", rmp.COMMENTS + "include/rmp/app.h.txt": "M",
            "CMakeLists.txt": "M", rmp.MADE_FROM: "M"})
        # The copy is the new file's: nobody changed it since, and it says so.
        strip = rmp.load_tool(REPO, "strip")
        self.assertEqual(strip.read_kept(self.read(game, copy)).digest,
                         strip.digest(self.read(game, "src/rmp/app/app.cpp")))
        self.strip(game, "src/rmp", "include/rmp", "back")
        for path in ("src/rmp/app/app.cpp", "include/rmp/app.h", "src/rmp/app/clock.cpp"):
            self.assertEqual(self.read(game, path), (self.fw / path).read_text())
        self.assertFalse((game / rmp.COMMENTS).exists())

    def test_nothing_is_said_of_it_when_nothing_was(self):
        game = self.game()
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        self.assertNotIn("stripped", self.update(game))

    def test_what_the_game_changed_in_it_is_merged(self):
        """Before it was stripped, and since."""
        for when in ("before", "after"):
            with self.subTest(when=when):
                edit = {"before": {"src/rmp/app/app.cpp": self.CODE.replace("return 2;", "return 22;")}} \
                    if when == "before" else {"after": {"src/rmp/app/app.cpp": ("return 2;", "return 22;")}}
                game = self.stripped(**edit)
                self.release({"src/rmp/app/app.cpp": self.BETTER})
                self.update(game)
                got = self.read(game, "src/rmp/app/app.cpp")
                self.assertIn("return 11;", got)
                self.assertIn("return 22;", got)
                self.assertEqual(got.count("//"), 1)
                self.strip(game, "src/rmp", "back")
                self.assertEqual(self.read(game, "src/rmp/app/app.cpp"),
                                 self.BETTER.replace("return 2;", "return 22;"))
                self.release({"src/rmp/app/app.cpp": self.CODE})
                shutil.rmtree(game)

    def test_a_conflict_in_it_is_one_place_and_not_one_for_each_comment(self):
        game = self.stripped(after={"src/rmp/app/app.cpp": ("return 1;", "return 10;")})
        self.release({"src/rmp/app/app.cpp": self.BETTER})
        out = self.update(game, code=rmp.FAILED)
        self.assertIn("  conflict src/rmp/app/app.cpp\n             both changed it\n"
                      "             your line 5, the framework's line 5\n", out)
        self.assertEqual(out.count("  conflict "), 1)
        self.assertUntouched(game)

    def test_a_comment_both_changed_is_a_conflict_in_its_copy_and_never_in_the_code(self):
        copy = rmp.COMMENTS + "src/rmp/app/app.cpp.txt"
        game = self.stripped(before={"src/rmp/app/app.cpp": self.CODE.replace("// One.", "// Uno.")})
        self.release({"src/rmp/app/app.cpp": self.BETTER})
        out = self.update(game, code=rmp.FAILED)
        self.assertIn(f"  conflict {copy}\n", out)
        self.assertEqual(out.count("  conflict "), 1)
        self.assertUntouched(game)
        self.update(game, "force", code=rmp.FAILED)
        self.assertIn("return 11;", self.read(game, "src/rmp/app/app.cpp"))
        self.assertIn("app.cpp.txt has a conflict in it that nobody has settled",
                      self.strip(game, "src/rmp/app/app.cpp", "back", code=1))

    def test_a_new_file_is_as_the_folder_it_comes_to(self):
        new = {"src/rmp/app/new.cpp": "// New.\nint fresh;\n", "include/rmp/bare.h": "int bare;\n"}
        for words, has in (((), False), (("src/rmp/app/app.cpp",), True)):
            with self.subTest(words=words):
                game = self.stripped(*words)
                self.release(new)
                self.update(game)
                self.assertEqual("// New." in self.read(game, "src/rmp/app/new.cpp"), has)
                self.assertEqual((game / (rmp.COMMENTS + "src/rmp/app/new.cpp.txt")).exists(), not has)
                self.assertEqual(self.read(game, "include/rmp/bare.h"), "int bare;\n")
                self.assertFalse((game / (rmp.COMMENTS + "include/rmp/bare.h.txt")).exists())
                self.release({path: None for path in new})
                shutil.rmtree(game)

    def test_one_the_framework_removed_or_has_nothing_to_say_of_leaves_no_copy(self):
        game = self.stripped()
        self.release({"src/rmp/app/clock.cpp": None, "include/rmp/app.h": "int app(int);\n"})
        self.update(game)
        self.assertFalse((game / "src/rmp/app/clock.cpp").exists())
        self.assertEqual(self.read(game, "include/rmp/app.h"), "int app(int);\n")
        self.assertEqual([p.name for p in (game / rmp.COMMENTS).rglob("*.txt")], ["app.cpp.txt"])

    def test_one_an_older_rmp_strip_left_otherwise_is_not_a_conflict(self):
        """What its author never touched is taken for that, whatever today's makes of it."""
        game = self.stripped()
        path, copy = game / "src/rmp/app/app.cpp", game / (rmp.COMMENTS + "src/rmp/app/app.cpp.txt")
        strip = rmp.load_tool(REPO, "strip")
        was = path.read_text()
        older = was.replace("int one() {\n", "int one() {\n\n").replace("return 1;", "return 1; // of them")
        path.write_text(older)
        copy.write_text(copy.read_text().replace(strip.digest(was), strip.digest(older)))
        git_in(game, self.env, "commit", "-q", "-a", "-m", "as an older one left it")
        self.release({"src/rmp/app/app.cpp": self.BETTER})
        self.update(game)
        self.strip(game, "src/rmp/app/app.cpp", "back")
        self.assertEqual(path.read_text(), self.BETTER)

    def test_the_games_own_are_not_the_updates(self):
        game = self.stripped("src/scenes")
        self.release({"src/rmp/app/app.cpp": self.BETTER, "src/scenes/main_menu.cpp": "// Theirs.\nint menu;\n"})
        self.assertNotIn("stripped", self.update(game))
        self.assertEqual(self.status(game), {"src/rmp/app/app.cpp": "M", rmp.MADE_FROM: "M"})
        self.assertEqual(self.read(game, "src/rmp/app/app.cpp"), self.BETTER)

    # --- conflicts ------------------------------------------------------------

    def test_one_conflict_and_nothing_is_updated(self):
        """The file is named, with the lines of each side."""
        game = self.game()
        self.change(game, {"CMakeLists.txt": numbered("cmake", l5="mine", l6="mine too",
                                                      l25="mine")})
        self.release({"CMakeLists.txt": numbered("cmake", l2="fine", l5="theirs", l6="t\nt\nt",
                                                 l25="theirs"),
                      "src/rmp/app/app.cpp": numbered("app.cpp", l3="a fix"),
                      "include/rmp/ecs.h": "new\n"})
        out = self.update(game, code=1)
        self.assertIn("  conflict CMakeLists.txt\n"
                      "             both changed it\n"
                      "             your lines 5-6, the framework's lines 5-8\n"
                      "             your line 25, the framework's line 27\n", out)
        self.assertIn("conflict in 1 file(s), above. Nothing was updated: the game is as it was", out)
        self.assertIn("rmp update force", out)
        self.assertIn("rmp new ../new_game", out)
        for mine in rmp.YOURS:
            self.assertIn(mine, out)
        self.assertUntouched(game)
        self.assertEqual(rmp.recorded_commit(game), self.v1)
        self.assertFalse((game / "include/rmp/ecs.h").exists())
        self.assertEqual((game / "src/rmp/app/app.cpp").read_text(), numbered("app.cpp"))

    def test_forced_a_conflict_is_marked_and_the_rest_is_updated(self):
        for word in ("force", "--force"):
            with self.subTest(word=word):
                game = self.game(f"forced{word}", at=self.v1)
                self.change(game, {"CMakeLists.txt": numbered("cmake", l5="mine", l25="mine")})
                v2 = self.release({"CMakeLists.txt": numbered("cmake", l5="theirs", l25="theirs"),
                                   "src/rmp/app/app.cpp": numbered("app.cpp", l3="a fix")})
                out = self.update(game, word, code=1)
                self.assertIn("  conflict CMakeLists.txt\n"
                              "             both changed it\n"
                              "             marked in lines 5-9: your line 5, the framework's line 5\n"
                              "             marked in lines 29-33: your line 25, the framework's "
                              "line 25\n", out)
                self.assertIn("1 file(s) conflict", out)
                self.assertIn("git reset --hard", out)
                self.assertEqual(self.status(game)["CMakeLists.txt"], "UU")
                text = (game / "CMakeLists.txt").read_text()
                for at, mark in ((5, "<<<<<<< HEAD"), (9, ">>>>>>> "), (29, "<<<<<<< HEAD"),
                                 (33, ">>>>>>> ")):
                    self.assertTrue(text.split("\n")[at - 1].startswith(mark), (at, mark))
                self.assertIn(f"(Update rmp to {v2[:7]})", text)
                self.assertEqual((game / "src/rmp/app/app.cpp").read_text(),
                                 numbered("app.cpp", l3="a fix"))
                self.assertEqual(rmp.recorded_commit(game), v2)
                # Settled, it commits like any merge, and the next update starts there.
                (game / "CMakeLists.txt").write_text(numbered("cmake", l5="both", l25="both"))
                git_in(game, self.env, "commit", "-q", "-a", "-m", "Update rmp")
                self.assertIn("up to date", self.update(game))
                self.release({"CMakeLists.txt": numbered("cmake"),
                              "src/rmp/app/app.cpp": numbered("app.cpp")})
                self.v1 = git_in(self.fw, self.env, "rev-parse", "HEAD")

    def test_forced_with_no_conflict_is_an_update(self):
        game = self.game()
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        self.assertIn("updated  rmp", self.update(game, "force"))
        self.assertEqual((game / "CMakeLists.txt").read_text(), numbered("cmake", l2="theirs"))

    def test_the_other_ways_two_changes_meet_are_each_said(self):
        game = self.game()
        self.change(game, {"cmake/tcc.cmake": numbered("tcc", l5="mine", l9="mine", l10="mine"),
                           "include/rmp/ecs.h": "same\nmine\n",
                           "thirdparty/raylib/logo.bin": b"\0mine\0",
                           "CMakeLists.txt": numbered("cmake", l5=None),
                           "cmake/degraded.cmake": numbered("degraded", l7="mine")})
        self.release({"cmake/tcc.cmake": None, "include/rmp/ecs.h": "same\ntheirs\nand more\n",
                      "thirdparty/raylib/logo.bin": b"\0theirs\0",
                      "CMakeLists.txt": numbered("cmake", l5="theirs"),
                      "cmake/degraded.cmake": numbered("degraded", l7=None)})
        said = (r"conflict CMakeLists\.txt\n +both changed it\n +(marked in lines \d+-\d+: )?"
                r"what you removed after your line 4, the framework's line 5\n",
                r"conflict cmake/degraded\.cmake\n +both changed it\n +(marked in lines \d+-\d+: )?"
                r"your line 7, which the framework removed\n",
                r"conflict cmake/tcc\.cmake\n +you changed it, and the framework no longer has it\n"
                r" +your line 5\n +your lines 9-10\n",
                r"conflict include/rmp/ecs\.h\n +both have it now, and they differ\n"
                r" +(marked in lines \d+-\d+: )?your line 2, the framework's lines 2-3\n",
                r"conflict thirdparty/raylib/logo\.bin\n +both changed it, and it is not text to "
                r"merge(: yours is there)?\n")
        out = self.update(game, code=1)
        for line in said:
            self.assertRegex(out, line)
        self.assertNotIn("marked in lines", out)
        self.assertUntouched(game)
        out = self.update(game, "force", code=1)
        for line in said:
            self.assertRegex(out, line)
        self.assertEqual(out.count("marked in lines"), 3)
        self.assertIn("not text to merge: yours is there", out)
        self.assertEqual((game / "cmake/tcc.cmake").read_text(),
                         numbered("tcc", l5="mine", l9="mine", l10="mine"))
        self.assertEqual((game / "thirdparty/raylib/logo.bin").read_bytes(), b"\0mine\0")
        git_in(game, self.env, "reset", "-q", "--hard")
        self.assertUntouched(game)
        self.assertEqual((game / "include/rmp/ecs.h").read_text(), "same\nmine\n")

    def test_the_lines_are_the_files_own_whatever_is_in_them(self):
        """A heading underlined with the mark git puts between two sides, Windows'
        line ends, bytes that are no UTF-8, and a user's own way of marking."""
        base = [b"Title", b"=======", b"text"] + [b"}"] * 20 + [b"last"]
        mine, theirs = list(base), list(base)
        mine[0:3] = [b"Mine", b"=======", b"my text \xff"]
        theirs[0:3] = [b"Theirs", b"=======", b"their text", b"more"]
        mine[12], theirs[13] = b"  mine();", b"  theirs();"     # among braces all alike
        self.release({"cmake/notes.md": b"\r\n".join(base) + b"\r\n"})
        for style in ("merge", "diff3"):
            with self.subTest(style=style):
                game = self.game(style)
                self.change(game, {"cmake/notes.md": b"\r\n".join(mine) + b"\r\n"})
                git_in(game, self.env, "config", "merge.conflictStyle", style)
                before = git_in(self.fw, self.env, "rev-parse", "HEAD")
                self.release({"cmake/notes.md": b"\r\n".join(theirs) + b"\r\n"})
                out = self.update(game, code=1)
                self.assertRegex(out, r"both changed it\n +your lines? 1(-3)?, the framework's line")
                for at, until in re.findall(r"your lines? (\d+)(?:-(\d+))?, the", out):
                    self.assertLessEqual(int(until or at), len(mine))
                git_in(self.fw, self.env, "reset", "-q", "--hard", before)

    def test_a_place_that_reads_like_another_is_not_taken_for_it(self):
        def places(yours, base, theirs, *style):
            with tempfile.TemporaryDirectory() as tmp:
                for name, lines in (("yours", yours), ("base", base), ("theirs", theirs)):
                    (Path(tmp) / name).write_text("".join(f"{line}\n" for line in lines))
                marked = subprocess.run(
                    ["git", "merge-file", "-p", *style, "-L", "HEAD", "-L", "old", "-L",
                     "abc1234 (Update rmp to x)", "yours", "base", "theirs"], cwd=tmp,
                    capture_output=True).stdout
            yours, theirs = ([line.encode() for line in side] for side in (yours, theirs))
            return [(mine, its) for _at, _until, mine, its in
                    rmp.marked_places(yours, theirs, rmp.text_lines(marked))]

        base = [f"line {i}" for i in range(1, 31)]
        # Your line 5 reads like your line 15, and ten lines the framework put
        # above it move the marks to line 15.
        yours, theirs = list(base), ["new"] * 10 + base
        yours[4] = yours[14] = "}"
        theirs[14] = "theirs"
        self.assertEqual(places(yours, base, theirs), [((5, 1), (15, 1))])
        # A line of = of your own beside the one git writes between the two.
        self.assertEqual(places([*base, "======="], base, ["=======", "}", *base, "}"]),
                         [((31, 1), (33, 1))])
        # Two places of the framework's that read the same, an empty line each,
        # around a line of = (issue #172): the second is after the first.
        self.assertEqual(
            places(["a", "mine", "=======", "b", "mine too", "c"], ["a", "=======", "b", "c"],
                   ["a", "", "=======", "", "c"], "--diff3"),
            [((2, 1), (2, 1)), ((4, 2), (4, 1))])
        # Yours has nothing of its own in the first place, and its } and its empty
        # line are both sides' all around: they were taken for later ones, and the
        # second place was then nowhere (issue #259).
        ends = ["base 10", "base 11", "base 12", "base 13"]
        self.assertEqual(
            places([*base_4(), "base 4", "}", "", "=======", "base 8", "}", *ends],
                   [*base_4(), "base 4", "", "}", "=======", "base 8", "}", *ends],
                   [*base_4(), "}", "", "theirs 4.2", "base 4", "", "theirs 6.0", "}",
                    "theirs 6.2", "=======", *ends], "--diff3"),
            [((6, 0), (9, 2)), ((7, 1), (12, 1))])

    def test_the_mark_git_writes_is_told_from_the_ones_of_the_text(self):
        """Both sides of both places have a line of = of their own."""
        yours = ["top", "mine", "=======", "mine too", "mid", "=======", "my end"]
        theirs = ["top", "its", "=======", "its too", "mid", "its end", "======="]
        marked = ["top", "<<<<<<< HEAD", "mine", "=======", "mine too", "=======", "its",
                  "=======", "its too", ">>>>>>> abc1234 (Update rmp to x)", "mid",
                  "<<<<<<< HEAD", "=======", "my end", "=======", "its end", "=======",
                  ">>>>>>> abc1234 (Update rmp to x)"]
        self.assertEqual(rmp.marked_places(*([x.encode() for x in side]
                                             for side in (yours, theirs, marked))),
                         [(2, 10, (2, 3), (2, 3)), (12, 18, (6, 2), (6, 2))])

    def test_a_place_that_is_in_neither_file_is_not_made_up(self):
        marked = [b"<<<<<<< HEAD", b"nowhere", b"=======", b"its",
                  b">>>>>>> abc1234 (Update rmp to x)"]
        self.assertEqual(rmp.marked_places([b"mine"], [b"its"], marked), [])

    def test_what_the_game_removed_stays_removed(self):
        game = self.game()
        self.change(game, {"raymob": None, "cmake/tcc.cmake": None})
        self.release({"raymob/build.gradle": numbered("gradle", l5="theirs"),
                      "raymob/app/new.java": "new\n", "cmake/tcc.cmake": numbered("tcc", l5="x"),
                      "cmake/degraded.cmake": numbered("degraded", l5="x")})
        out = self.update(game)
        self.assertIn("left out raymob/, which this game removed", out)
        self.assertIn("left out cmake/tcc.cmake, which this game removed", out)
        self.assertFalse((game / "raymob").exists())
        self.assertFalse((game / "cmake/tcc.cmake").exists())
        self.assertEqual(sorted(self.status(game)), ["cmake/degraded.cmake", rmp.MADE_FROM])

    # --- what git does not track ----------------------------------------------

    def hidden(self, game: Path, files: dict, *ignored: str) -> None:
        """Files of the game's folder that its git does not track, and ignores."""
        for path, text in files.items():
            (game / path).parent.mkdir(parents=True, exist_ok=True)
            (game / path).write_text(text)
        (game / ".git" / "info" / "exclude").write_text("\n".join(ignored) + "\n")

    def assertInTheWay(self, game: Path, files: dict, *says: str) -> None:
        """Refused, forced or not, and undone: not a byte of `files` moves."""
        for args in ((), ("force",)):
            with self.subTest(args=args):
                out = self.update(game, *args, code=1)
                for text in says:
                    self.assertIn(text, out)
                self.assertIn("Nothing was updated: the game is as it was", out)
                self.assertIn("never written over, not even with force", out)
                self.assertUntouched(game)
                git_in(game, self.env, "reset", "-q", "--hard")     # as the user would
                for path, text in files.items():
                    self.assertEqual((game / path).read_text(), text)

    def test_an_ignored_file_where_the_framework_adds_one(self):
        """git takes an ignored file for nobody's: the cherry-pick wrote over it,
        the update said 0, and git reset --hard removed what was left."""
        game = self.game()
        mine = {"include/rmp/ecs.h": "one\nmine\nthree\n"}
        self.hidden(game, mine, "include/rmp/ecs.h")
        self.release({"include/rmp/ecs.h": "one\ntheirs\nand theirs\nthree\n",
                      "CMakeLists.txt": numbered("cmake", l2="x")})
        self.assertInTheWay(game, mine, "  conflict include/rmp/ecs.h\n"
                            "             git does not track it, and the framework has one of its "
                            "own\n             your line 2, the framework's lines 2-3\n")
        # Moved away, the update is one like any other.
        (game / "include/rmp/ecs.h").unlink()
        self.update(game)
        self.assertIn("theirs", (game / "include/rmp/ecs.h").read_text())

    def test_a_file_in_the_way_that_is_not_ignored_is_the_same(self):
        game = self.game()
        mine = {"include/rmp/ecs.h": "mine, and never added\n"}
        (game / "include/rmp/ecs.h").write_text(mine["include/rmp/ecs.h"])
        self.release({"include/rmp/ecs.h": "theirs\n", "CMakeLists.txt": numbered("cmake", l2="x")})
        for args in ((), ("force",)):
            out = self.update(game, *args, code=1)
            self.assertIn("your line 1, the framework's line 1", out)
            self.assertEqual(self.status(game), {"include/rmp/ecs.h": "??"})
            self.assertEqual((game / "include/rmp/ecs.h").read_text(), mine["include/rmp/ecs.h"])

    def test_a_file_the_game_took_out_of_git_and_kept(self):
        """It was gone after the update itself: written over, and then removed
        with what the game had removed."""
        game = self.game()
        self.change(game, {"cmake/tcc.cmake": None})
        mine = {"cmake/tcc.cmake": numbered("tcc", l7="mine")}
        self.hidden(game, mine, "tcc.cmake")
        self.release({"cmake/tcc.cmake": numbered("tcc", l5="theirs")})
        self.assertInTheWay(game, mine, "conflict cmake/tcc.cmake", "your line 5, the framework's "
                            "line 5\n             your line 7, the framework's line 7\n")

    def test_a_folder_where_a_file_comes_and_a_file_where_a_folder_does(self):
        game = self.game()
        mine = {"tools/extra/deep/notes": "mine\n", "tools/more": "mine\n"}
        self.hidden(game, mine, "/tools/extra/", "/tools/more")
        self.release({"tools/extra": "a file\n", "tools/more/x.py": "x\n", "tools/more/y.py": "y\n"})
        self.assertInTheWay(game, mine, "  conflict tools/extra\n             a folder with files git "
                            "does not track, where the framework has a file\n",
                            "  conflict tools/more\n             git does not track it, and the "
                            "framework has a folder there, for tools/more/x.py\n", "in 2 file(s)")

    def test_a_folder_the_framework_turns_into_a_file(self):
        game = self.game()
        mine = {"cmake/kept/notes": "mine\n"}
        self.release({"cmake/kept/a.cmake": "a\n"})
        self.update(game)
        git_in(game, self.env, "commit", "-q", "-m", "Update rmp")
        self.hidden(game, mine, "notes")
        self.release({"cmake/kept/a.cmake": None})
        (self.fw / "cmake/kept").rmdir()
        self.release({"cmake/kept": "a file now\n"})
        self.assertInTheWay(game, mine, "conflict cmake/kept\n")

    def test_an_ignored_file_where_the_record_goes(self):
        game = self.game(at=None)
        mine = {rmp.MADE_FROM: "my notes\n"}
        self.hidden(game, mine, "/" + rmp.MADE_FROM)
        self.release({"CMakeLists.txt": numbered("cmake", l5="theirs")})
        self.assertInTheWay(game, mine, f"conflict {rmp.MADE_FROM}", "rmp update writes it")

    @unittest.skipIf(os.name == "nt", "a link needs a right Windows does not give")
    def test_a_link_is_not_followed(self):
        game = self.game()
        (self.tmp / "elsewhere.h").write_text("mine\n")
        self.hidden(game, {}, "ecs.h")
        (game / "include/rmp/ecs.h").symlink_to(self.tmp / "elsewhere.h")
        self.release({"include/rmp/ecs.h": "theirs\n"})
        self.assertInTheWay(game, {"include/rmp/ecs.h": "mine\n"}, "a link git does not track")
        self.assertTrue((game / "include/rmp/ecs.h").is_symlink())

    def test_what_is_in_nobodys_way_stops_nothing(self):
        """A build, its caches, notes, and a file the framework removes too."""
        game = self.game()
        mine = {"build/debug/CMakeCache.txt": "cache\n", "tools/__pycache__/rmp.pyc": "cache\n",
                "include/rmp/notes.txt": "mine\n", "cmake/tcc.cmake": "mine, out of git\n"}
        self.change(game, {"cmake/tcc.cmake": None})
        self.hidden(game, mine, "build/", "__pycache__/", "notes.txt", "tcc.cmake")
        self.release({"include/rmp/ecs.h": "new\n", "cmake/tcc.cmake": None,
                      "tools/configure.py": SMALL_CONFIGURE + "# a fix\n"})
        self.assertIn("updated  rmp", self.update(game))
        git_in(game, self.env, "reset", "-q", "--hard")
        for path, text in mine.items():
            self.assertEqual((game / path).read_text(), text)

    def test_both_kinds_are_named_at_once(self):
        game = self.game()
        self.change(game, {"CMakeLists.txt": numbered("cmake", l5="mine")})
        mine = {"include/rmp/ecs.h": "mine\n"}
        self.hidden(game, mine, "ecs.h")
        self.release({"CMakeLists.txt": numbered("cmake", l5="theirs"),
                      "include/rmp/ecs.h": "theirs\n"})
        self.assertInTheWay(game, mine, "conflict CMakeLists.txt", "your line 5, the framework's "
                            "line 5", "conflict include/rmp/ecs.h", "in 2 file(s)")

    def test_every_word_of_an_update(self):
        """What it says when it is done, when there is nothing to do and when it will not:
        whole, since what comes next is typed from it."""
        self.env.update(HOME=str(self.tmp), USERPROFILE=str(self.tmp))
        game, gone = self.game(), "src/rmp/app/clock.cpp"
        one = self.v1[:7]
        self.assertEqual(self.update(game), f"  ok       up to date with rmp {one}  (~/framework)\n"
                                            "rmp upgrade fetches a newer one, when there is\n")
        self.change(game, {gone: None})
        two = self.release({"src/rmp/app/app.cpp": numbered("app.cpp", l3="a fix"), "include/rmp/ecs.h": "new\n",
                            gone: numbered("clock", l5="later")})[:7]
        undo = "  git reset --hard       undoes the whole update\n"
        self.assertEqual(self.update(game), (
            f"  updated  rmp {one} -> {two}: 3 file(s)\n  left out {gone}, which this game removed\n"
            "next, once you have looked at it (git diff --cached):\n"
            f"  rmp test\n  git commit -m \"Update rmp to {two}\"\n{undo}"))
        git_in(game, self.env, "commit", "-q", "-m", "updated")
        ahead = self.v1
        with unittest.mock.patch.object(rmp, "this_framework", lambda command: self.asked.append(command) or self.fw):
            self.asked = []
            git_in(self.fw, self.env, "checkout", "-q", ahead)
            with environment(**self.env):
                got = call(["update"], cwd=game)
            git_in(self.fw, self.env, "checkout", "-q", "main")
        self.assertEqual((got[:2], self.asked), ((1, (
            f"FAIL: this game has rmp {two}, newer than {one} in ~/framework. rmp upgrade first.\n")), ["rmp update"]))
        # Both changed the third line of one file, and the game has a file of its own where
        # the framework puts one.
        self.change(game, {"src/rmp/app/app.cpp": numbered("app.cpp", l3="mine")})
        (game / "include/rmp/new.h").write_text("mine\n")
        three = self.release({"src/rmp/app/app.cpp": numbered("app.cpp", l3="theirs"), "include/rmp/new.h": "theirs\n"})[:7]
        said = self.update(game, code=1)
        self.assertIn("  conflict include/rmp/new.h\n", said)
        self.assertIn("  conflict src/rmp/app/app.cpp\n             ", said)
        self.assertTrue(said.endswith(
            f"FAIL: rmp {two} -> {three} and this game conflict in 2 file(s), above. Nothing was updated: the game is "
            "as it was.\nWhat git does not track is never written over, not even with force: nothing could bring it "
            "back.\nMove it away, or git add -f it and commit, and update again.\nTo settle the conflicts in this "
            f"game, each marked in its file:\n  rmp update force\nToo many of them? {rmp.by_hand()}\n"), said)
        (game / "include/rmp/new.h").unlink()
        said = self.update(game, "--force", code=1)
        self.assertTrue(said.startswith(f"  updated  rmp {two} -> {three}: 3 file(s)\n  conflict src/rmp/app/app.cpp\n"),
                        said)
        self.assertTrue(said.endswith(
            "FAIL: 1 file(s) conflict, above; the rest is updated. Settle each one and git add it, or git rm it, "
            f"then:\n  rmp test\n  git commit -m \"Update rmp to {three}\"\n{undo}"), said)
        with unittest.mock.patch.object(rmp.shutil, "which", lambda tool: None):
            self.assertEqual(self.update(game, code=1), "FAIL: rmp update needs git\n")
        self.assertEqual(self.update(game, "harder", code=rmp.USAGE)[:12], "rmp update: ")

    def test_a_game_is_put_back_when_git_itself_fails_half_way(self):
        game = self.game()
        self.release({"src/rmp/app/app.cpp": numbered("app.cpp", l3="a fix")})
        git_run = rmp.git_run

        def no_space(folder, *argv, **more):
            got = git_run(folder, *argv, **more)
            if "cherry-pick" in argv:
                self.assertNotEqual(git_in(game, self.env, "status", "--porcelain"), "", "it was not half way")
                got.returncode, got.stdout, got.stderr = 128, "", "fatal: no space left on device\n"
            return got
        with unittest.mock.patch.object(rmp, "git_run", no_space):
            out = self.update(game, code=1)
        self.assertIn("FAIL: git could not put the update on the game, which is as it was:\n"
                      "fatal: no space left on device\n", out)
        self.assertUntouched(game)
        self.assertEqual((game / "src/rmp/app/app.cpp").read_text(), numbered("app.cpp"))

    def test_the_line_of_the_old_text_that_a_line_of_the_new_one_is(self):
        # Two lines that became three, one taken out, and two put after the tenth: as git's
        # `@@ -a,b +c,d @@` says each.
        changes = [(3, 2, 3, 3), (8, 1, 8, 0), (10, 0, 11, 2)]
        self.assertEqual([rmp.old_line(changes, line) for line in range(1, 15)],
                         [1, 2, 3, 3, 3, 5, 6, 7, 9, 10, 11, 11, 11, 12])
        self.assertEqual(rmp.old_line([], 7), 7)

    def test_a_read_only_file_goes_with_its_folder(self):
        """Git's objects are read-only, and Windows removes none of those."""
        folder, file = self.tmp / "folder", self.tmp / "folder" / "object"
        for version, handler in (((3, 11, 9), "onerror"), ((3, 12, 0), "onexc"), ((3, 14, 0), "onexc")):
            with self.subTest(version=version), unittest.mock.patch.object(rmp.sys, "version_info", version), \
                    unittest.mock.patch.object(rmp.shutil, "rmtree") as rmtree:
                folder.mkdir(exist_ok=True)
                file.write_text("")
                rmp.remove_tree(folder)
                (path,), how = rmtree.call_args
                self.assertEqual((path, list(how)), (folder, [handler]))
                file.chmod(0o400)
                removed = []
                how[handler](removed.append, file, None)
                self.assertEqual(removed, [file])
                self.assertTrue(file.stat().st_mode & 0o200)
                if os.name != "nt":
                    self.assertEqual(file.stat().st_mode & 0o777, 0o700)
        link = self.tmp / "link"
        link.symlink_to(folder)
        rmp.remove_tree(link)  # the link, and nothing of what it points at
        self.assertEqual((link.is_symlink(), file.is_file()), (False, True))
        for gone in (file, folder, self.tmp / "never"):
            rmp.remove_tree(gone)
            self.assertFalse(gone.exists())

    def test_changes_git_was_told_not_to_look_at_are_not_undone(self):
        for flag in ("--assume-unchanged", "--skip-worktree"):
            with self.subTest(flag=flag):
                game = self.game(flag)
                self.change(game, {"CMakeLists.txt": numbered("cmake", l5="mine")})
                self.release({"CMakeLists.txt": numbered("cmake", l5=f"theirs {flag}")})
                git_in(game, self.env, "update-index", flag, "src/main.cpp", "game.cmake")
                self.assertIn("your line 5", self.update(game, code=1))    # neither changed
                (game / "src/main.cpp").write_text("my hidden change\n")
                out = self.update(game, code=1)
                self.assertIn("told not to look at", out)
                self.assertIn("  src/main.cpp\n", out)
                self.assertNotIn("game.cmake", out)
                self.assertEqual((game / "src/main.cpp").read_text(), "my hidden change\n")

    # --- refused, with nothing changed --------------------------------------

    def refused(self, game: Path, *says: str) -> None:
        before = git_in(game, self.env, "status", "--porcelain")
        out = self.update(game, code=1)
        for text in says:
            self.assertIn(text, out)
        self.assertEqual(git_in(game, self.env, "status", "--porcelain"), before)

    def test_a_game_laid_out_another_way_is_updated_by_hand(self):
        game = self.game()
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        git_in(game, self.env, "mv", "src/rmp", "engine")
        git_in(game, self.env, "commit", "-q", "-m", "my own layout")
        self.refused(game, "not laid out as rmp makes one -- no src/rmp/", "rmp new ../new_game")

    def test_changes_not_committed_are_refused(self):
        game = self.game()
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        (game / "src/main.cpp").write_text("// half done\n")
        self.refused(game, "not committed", "src/main.cpp")
        self.assertEqual((game / "src/main.cpp").read_text(), "// half done\n")

    def test_a_game_with_nothing_to_go_back_to_is_refused(self):
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        game = self.game()
        rmp.remove_tree(game / ".git")
        self.assertIn("no commit to update", self.update(game, code=1))
        git_in(game, self.env, "init", "-q")
        self.assertIn("no commit to update", self.update(game, code=1))

    def test_outside_a_game_it_names_rmp_upgrade(self):
        self.assertIn("rmp upgrade", self.update(self.tmp, code=1))
        self.assertIn("rmp upgrade", self.update(self.fw, code=1))

    def test_a_game_newer_than_the_framework_is_refused(self):
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        game = self.game()
        git_in(self.fw, self.env, "reset", "-q", "--hard", self.v1)
        self.refused(game, f"newer than {self.v1[:7]}", "rmp upgrade first")

    def test_a_setting_the_framework_dropped_is_the_games_to_change(self):
        game = self.game()
        self.change(game, {rmp.TOML: "[project]\nold_key = 1\n"})
        v2 = self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        out = self.update(game, code=1)
        self.assertIn("old_key is new_key now", out)
        self.assertIn(f"this game's {rmp.TOML} is not one the new framework takes", out)
        self.assertEqual(rmp.recorded_commit(game), v2)
        self.assertEqual(self.status(game)["CMakeLists.txt"], "M")

    def test_a_framework_whose_new_makes_no_game_is_said(self):
        game = self.game()
        self.release({"tools/rmp.py": "import sys; sys.exit('no game today')\n"})
        self.refused(game, "made no game to compare with", "no game today")

    # --- a game that does not say where it came from ------------------------

    def test_a_game_with_no_record_is_placed_by_its_files(self):
        v2 = self.release({"CMakeLists.txt": numbered("cmake", l2="v2"),
                           "src/rmp/app/clock.cpp": numbered("clock", l2="v2")})
        game = self.game(at=None)
        self.change(game, {"src/rmp/app/app.cpp": numbered("app.cpp", l20="mine")})
        self.release({"CMakeLists.txt": numbered("cmake", l2="v3")})
        v4 = self.release({"src/rmp/app/app.cpp": numbered("app.cpp", l3="v4")})
        out = self.update(game)
        self.assertIn(f"closest to rmp {v2[:7]}", out)
        self.assertEqual((game / "CMakeLists.txt").read_text(), numbered("cmake", l2="v3"))
        self.assertEqual((game / "src/rmp/app/app.cpp").read_text(),
                         numbered("app.cpp", l3="v4", l20="mine"))
        self.assertEqual(rmp.recorded_commit(game), v4)

    def test_of_two_commits_as_close_the_older_is_the_base(self):
        """Game made at v2, which differs from v1 in the one file the game
        changed too: both are as close. From v1 git sees both sides make v2's
        change; from a commit too new it would take that change for one the
        game undid."""
        self.release({"CMakeLists.txt": numbered("cmake", l2="v2")})
        game = self.game(at=None)
        self.change(game, {"CMakeLists.txt": numbered("cmake", l2="v2", l28="mine")})
        self.release({"CMakeLists.txt": numbered("cmake", l2="v2", l15="v3")})
        self.assertIn(f"closest to rmp {self.v1[:7]}", self.update(game))
        self.assertEqual((game / "CMakeLists.txt").read_text(),
                         numbered("cmake", l2="v2", l15="v3", l28="mine"))

    def test_a_record_the_framework_does_not_have_is_not_trusted(self):
        game = self.game()
        (game / rmp.MADE_FROM).write_text(rmp.made_from_text("a" * 40))
        git_in(game, self.env, "commit", "-q", "-a", "-m", "from a fork")
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        out = self.update(game)
        self.assertIn("names aaaaaaa, which this framework does not have", out)
        self.assertIn(f"closest to rmp {self.v1[:7]}", out)

    def test_a_game_like_no_commit_is_updated_by_hand(self):
        game = self.game(at=None)
        given = [p for p in git_in(game, self.env, "ls-files").split()
                 if not rmp.is_yours(p) and p != "thirdparty/raylib-ios"]
        self.change(game, {path: "all mine\n" for path in given[:len(given) * 3 // 4]})
        self.release({"CMakeLists.txt": numbered("cmake", l2="theirs")})
        self.refused(game, "no commit of this framework looks like", "rmp new ../new_game")

    # --- whose is what ------------------------------------------------------

    def test_yours_is_what_the_games_readme_says_is_yours(self):
        said = re.findall(r"(?m)^    (\S+)  ", rmp.game_readme("demo").split("What is yours:")[1])
        self.assertGreater(len(said), 5)
        for path in said:
            with self.subTest(path=path):
                self.assertTrue(rmp.is_yours(path + ("x" if path.endswith("/") else "")))
        for path in ("src/rmp/app/app.cpp", "include/rmp/app.h", "tests/perf/perf_rmp.cpp",
                     "CMakeLists.txt", "tools/rmp.py", "src", "game.cmake.txt", "resource/x"):
            with self.subTest(path=path):
                self.assertFalse(rmp.is_yours(path))


class UpdateRealGameTest(unittest.TestCase):
    """The same with the framework itself: a game its own `rmp new` made, two
    releases ago, updated by its own `rmp update` -- and it is then the game
    `rmp new` makes today, in all that is not the game's own."""

    def test_an_updated_game_is_a_new_one(self):
        if shutil.which("git") is None:
            self.skipTest("git not installed")
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            env = git_identity(tmp)
            fw = tmp / "framework"
            entries = rmp.tracked(REPO)
            for mode, _sha, path in entries:      # this working tree, not the last commit
                if mode != "160000" and (REPO / path).is_file():
                    (fw / path).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(REPO / path, fw / path)
            pin = next(sha for _m, sha, path in entries if path == rmp.GITLINKS[0])
            (fw / rmp.GITLINKS[0]).mkdir(parents=True, exist_ok=True)
            git_in(fw, env, "init", "-q", "-b", "main")
            git_in(fw, env, "add", "-A")
            git_in(fw, env, "update-index", "--add", "--cacheinfo",
                   f"160000,{pin},{rmp.GITLINKS[0]}")
            git_in(fw, env, "commit", "-q", "-m", "one")

            def run(where, *argv):
                got = subprocess.run([sys.executable, str(fw / "tools" / "rmp.py"), *argv],
                                     cwd=where, capture_output=True, text=True,
                                     env=dict(os.environ, **env))
                self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
                return got.stdout

            def append(path, text):
                path.write_text(path.read_text() + text)

            run(tmp, "new", "old")
            git_in(tmp / "old", env, "commit", "-q", "-m", "New game")
            # And one with no comments in it, which gets no conflict for that.
            run(tmp, "new", "bare")
            self.assertIn("  saved    ", run(tmp / "bare", "strip", "all", "save"))
            git_in(tmp / "bare", env, "add", "-A")
            git_in(tmp / "bare", env, "commit", "-q", "-m", "New game, no comments")
            self.assertEqual(rmp.recorded_commit(tmp / "old"), git_in(fw, env, "rev-parse", "HEAD"))
            append(fw / "include/rmp/audio.h", "// louder\n")
            append(fw / "LICENSE", "\nmore\n")
            (fw / "src/rmp/audio/new.cpp").write_text("// new\n")
            (fw / "cmake/degraded.cmake").rename(fw / "cmake/tcc_degraded.cmake")
            text = (fw / "tools/rmp.py").read_text()
            (fw / "tools/rmp.py").write_text(text.replace('"cmake/degraded.cmake"',
                                                          '"cmake/tcc_degraded.cmake"'))
            append(fw / "src/main.cpp", "// the demo game moves on\n")
            git_in(fw, env, "add", "-A", "--", "include", "LICENSE", "src", "cmake", "tools")
            git_in(fw, env, "commit", "-q", "-m", "two")

            out = run(tmp / "old", "update")
            self.assertIn("updated  rmp ", out)
            run(tmp, "new", "today")
            index = {name: {path: (mode, sha) for mode, sha, path in rmp.tracked(tmp / name)
                            if not rmp.is_yours(path)} for name in ("old", "today")}
            self.assertEqual(index["old"], index["today"])
            self.assertIn("still without their comments", run(tmp / "bare", "update"))
            run(tmp / "bare", "strip", "all", "back")
            git_in(tmp / "bare", env, "add", "-A")
            self.assertEqual({path: (mode, sha) for mode, sha, path in rmp.tracked(tmp / "bare")
                              if not rmp.is_yours(path)}, index["today"])
            self.assertNotIn("moves on", (tmp / "old/src/main.cpp").read_text())


class GlobalCommandsTest(unittest.TestCase):
    """new, install, upgrade and update are run by the rmp they are typed into,
    never handed to the game's copy that a framework rmp hands everything else
    to."""

    def test_they_are_four_and_need_no_project(self):
        self.assertEqual(rmp.GLOBAL_COMMANDS, ("new", "install", "upgrade", "update"))
        for name in rmp.GLOBAL_COMMANDS:
            with self.subTest(command=name):
                self.assertFalse(rmp.COMMANDS[name].needs_project)
                self.assertFalse(rmp.COMMANDS[name].framework_only)

    def test_none_of_them_is_delegated_inside_a_game(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = DelegationTest.game_with_recording_rmp(self, tmp)
            for name in rmp.GLOBAL_COMMANDS:
                with self.subTest(command=name):
                    got = DelegationTest.run_in(self, game, name, "--help")
                    self.assertNotIn('"argv"', got.stdout)
                    self.assertTrue(got.stdout.startswith(f"rmp {rmp.COMMANDS[name].usage}"),
                                    got.stdout + got.stderr)
            got = DelegationTest.run_in(self, game, "build", "--help")
            self.assertIn('"argv"', got.stdout, "and everything else still is")


@contextlib.contextmanager
def environment(**values):
    """os.environ with these set (None: removed), for an in-process main()."""
    saved = dict(os.environ)
    try:
        for key, value in values.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
        yield
    finally:
        os.environ.clear()
        os.environ.update(saved)


class InstallCommandTest(unittest.TestCase):
    """`rmp install` in-process, run by this framework: the POSIX link and the
    rc file, and the Windows shim and User PATH with the registry stood in."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)
        self.home = self.tmp / "home"
        self.home.mkdir()
        self.link = self.home / ".local" / "bin" / "rmp"

    def tearDown(self):
        self._tmp.cleanup()

    def run_install(self, *args, path=None, shell="/bin/zsh"):
        with environment(HOME=str(self.home), PATH=path or "/usr/bin:/bin", SHELL=shell,
                         ZDOTDIR=None, ENV=None, XDG_CONFIG_HOME=None):
            return call(["install", *args])

    def test_it_links_this_frameworks_launcher(self):
        code, out, err = self.run_install()
        self.assertEqual(code, 0, out + err)
        self.assertEqual(Path(os.readlink(self.link)), REPO / "rmp")
        self.assertIn("linked   ~/.local/bin/rmp ->", out)
        self.assertEqual((self.home / ".zshrc").read_text().count(rmp.RC_BEGIN), 1)
        self.assertIn("open a new terminal", out)

    def test_something_else_in_the_way_is_refused_and_force_replaces_it(self):
        self.link.parent.mkdir(parents=True)
        for kind in ("file", "link", "dangling", "loop"):
            with self.subTest(kind=kind):
                if self.link.is_symlink() or self.link.exists():
                    self.link.unlink()
                if kind == "file":
                    self.link.write_text("#!/bin/sh\necho mine\n")
                elif kind == "link":
                    self.link.symlink_to(self.tmp / "other")
                    (self.tmp / "other").write_text("x")
                elif kind == "dangling":
                    self.link.symlink_to(self.tmp / "gone")
                else:   # Python 3.12's resolve() raises on it
                    self.link.symlink_to(self.tmp / "loop")
                    (self.tmp / "loop").symlink_to(self.link)
                code, out, _ = self.run_install()
                self.assertEqual(code, 1, out)
                self.assertIn("install force", out)
                self.assertNotEqual(os.readlink(self.link) if self.link.is_symlink() else "",
                                    str(REPO / "rmp"))
                code, out, _ = self.run_install("force")
                self.assertEqual(code, 0, out)
                self.assertEqual(Path(os.readlink(self.link)), REPO / "rmp")

    def test_a_link_that_ends_at_this_launcher_is_already_installed(self):
        self.link.parent.mkdir(parents=True)
        hop = self.tmp / "hop"
        hop.symlink_to(REPO / "rmp")
        self.link.symlink_to(hop)
        code, out, _ = self.run_install()
        self.assertEqual(code, 0, out)
        self.assertIn("is this framework's rmp", out)
        self.assertEqual(os.readlink(self.link), str(hop))

    def test_on_path_already_it_writes_no_rc_file_and_names_a_shadowing_rmp(self):
        other = self.tmp / "first"
        other.mkdir()
        (other / "rmp").write_text("#!/bin/sh\n")
        (other / "rmp").chmod(0o755)
        bin_dir = self.home / ".local" / "bin"
        loop = self.tmp / "loop"    # a PATH entry Python 3.12 cannot resolve
        loop.symlink_to(loop)
        code, out, _ = self.run_install(path=f"{loop}{os.pathsep}{other}{os.pathsep}{bin_dir}/")
        self.assertEqual(code, 0, out)
        self.assertEqual([p.name for p in self.home.iterdir()], [".local"])
        self.assertIn(f"another rmp comes first on PATH: {other / 'rmp'}", out)
        code, out, _ = self.run_install(path=str(bin_dir))
        self.assertNotIn("another rmp", out)
        self.assertIn("rmp is ready", out)

    def test_the_rc_block_goes_in_once_and_after_what_is_there(self):
        rc = self.tmp / "rc"
        rc.write_text("alias x=y")     # no newline at the end
        self.assertTrue(rmp.add_rc_block(rc, "sh"))
        self.assertFalse(rmp.add_rc_block(rc, "sh"))
        self.assertEqual(rc.read_text(), f"alias x=y\n\n{rmp.RC_BEGIN}\n{rmp.RC_LINES['sh']}\n"
                                         f"{rmp.RC_END}\n")
        real = self.tmp / "dotfiles" / "zshrc"
        real.parent.mkdir()
        real.write_text("# mine\n")
        linked = self.tmp / ".zshrc"
        linked.symlink_to(real)
        self.assertTrue(rmp.add_rc_block(linked, "sh"))
        self.assertTrue(linked.is_symlink(), "the dotfiles link was replaced by a file")
        self.assertIn(rmp.RC_BEGIN, real.read_text())
        # Whatever is there stays byte for byte, in whatever encoding somebody wrote it.
        block = f"{rmp.RC_BEGIN}\n{rmp.RC_LINES['fish']}\n{rmp.RC_END}\n".encode()
        for there, after in ((None, block), (b"", block), (b"# caf\xe9\r\n", b"# caf\xe9\r\n\n" + block)):
            rc = self.tmp / "deep" / "er" / f"rc{len(there or b'-')}"
            with self.subTest(there=there):
                if there is not None:
                    rc.write_bytes(there)
                self.assertTrue(rmp.add_rc_block(rc, "fish"))
                self.assertEqual(rc.read_bytes(), after)
        with self.assertRaisesRegex(rmp.Refused, "^could not add ~/.local/bin to PATH in .*rc/x: "):
            rmp.add_rc_block(self.tmp / "rc" / "x", "sh")

    def test_a_bash_on_a_mac_keeps_the_file_its_login_already_reads(self):
        home = self.tmp / "mac"
        home.mkdir()
        self.assertEqual(rmp.rc_file(home, {"SHELL": "/bin/bash"}, "Darwin")[0],
                         home / ".bash_profile")
        for name in (".profile", ".bash_login", ".bash_profile"):
            (home / name).write_text("")
            with self.subTest(exists=name):
                self.assertEqual(rmp.rc_file(home, {"SHELL": "/bin/bash"}, "Darwin")[0],
                                 home / name)
        self.assertEqual(rmp.rc_file(home, {"SHELL": "/usr/local/bin/bash"}, "Linux")[0],
                         home / ".bashrc")
        self.assertEqual(rmp.rc_file(home, {"SHELL": "/bin/ksh", "ENV": "relative"}, "OpenBSD"),
                         (home / ".profile", "sh"))
        self.assertEqual(rmp.rc_file(home, {"SHELL": "/bin/ksh", "ENV": "~/.kshrc"}, "OpenBSD"),
                         (home / ".kshrc", "sh"))

    @contextlib.contextmanager
    def registry(self, value="", kind=2):
        state = {"value": value, "kind": kind, "writes": [], "broadcasts": 0}
        saved = (rmp.user_path_read, rmp.user_path_write, rmp.broadcast_environment,
                 rmp.on_windows)

        def write(new, new_kind):
            state["writes"].append((new, new_kind))
            state["value"], state["kind"] = new, new_kind

        def broadcast():
            state["broadcasts"] += 1
        rmp.user_path_read = lambda: (state["value"], state["kind"])
        rmp.user_path_write = write
        rmp.broadcast_environment = broadcast
        rmp.on_windows = lambda: True
        try:
            yield state
        finally:
            (rmp.user_path_read, rmp.user_path_write, rmp.broadcast_environment,
             rmp.on_windows) = saved

    def run_windows(self, *args, local=None):
        local = local or str(self.tmp / "Local")
        with environment(LOCALAPPDATA=local, HOME=str(self.home)):
            return call(["install", *args])

    def test_windows_writes_a_cmd_shim_and_appends_its_folder_to_the_user_path(self):
        folder = self.tmp / "Local" / "Programs" / "rmp"
        for kind in (2, 1):   # REG_EXPAND_SZ, REG_SZ: kept as they were
            with self.subTest(kind=kind), self.registry(r"%USERPROFILE%\bin;C:\tools", kind) as reg:
                code, out, _ = self.run_windows()
                self.assertEqual(code, 0, out)
                self.assertEqual(reg["writes"], [(rf"%USERPROFILE%\bin;C:\tools;{folder}", kind)])
                self.assertEqual(reg["broadcasts"], 1)
                shim = (folder / "rmp.cmd").read_bytes()
                self.assertEqual(shim, rmp.shim_text(REPO).encode("ascii"))
                self.assertIn(f'call "{REPO / "rmp.cmd"}" %*\r\n'.encode(), shim)
                self.assertTrue(shim.endswith(b"exit /b %ERRORLEVEL%\r\n"))
                self.assertNotIn(b"\n", shim.replace(b"\r\n", b""))
                self.assertFalse(self.link.exists(), "the POSIX link on Windows")
                code, out, _ = self.run_windows()
                self.assertEqual(len(reg["writes"]), 1, "a second run wrote the PATH again")
                self.assertEqual(reg["broadcasts"], 1)
                self.assertIn("is on your user PATH", out)
            (folder / "rmp.cmd").unlink()

    def test_windows_adds_one_folder_and_changes_nothing_else_of_the_path(self):
        folder = self.tmp / "Local" / "Programs" / "rmp"
        for before, after in (("C:\\a;", f"C:\\a;{folder}"), (";C:\\a", f";C:\\a;{folder}"),
                              ("C:\\a;;C:\\b", f"C:\\a;;C:\\b;{folder}"), (";", str(folder)),
                              ("%NOT_SET_HERE%;C:\\a", f"%NOT_SET_HERE%;C:\\a;{folder}")):
            with self.subTest(before=before), self.registry(before) as reg:
                code, out, _ = self.run_windows("force")
                self.assertEqual((code, reg["writes"]), (0, [(after, 2)]))
                self.assertTrue(out.endswith(f"  added    {folder} to your user PATH\n"
                                             "open a new terminal, then: rmp help\n"), out)
        (folder / "rmp.cmd").write_bytes("@echo caf\u00e9\r\n".encode("cp1252"))
        with self.registry(str(folder)):
            self.assertIn("it does not run this framework's rmp", self.run_windows()[1])
            self.assertIn(f"  wrote    {folder / 'rmp.cmd'}\n", self.run_windows("force")[1])
            self.assertEqual(self.run_windows()[1], (
                f"  ok       {folder / 'rmp.cmd'} runs this framework's rmp\n"
                f"  ok       {folder} is on your user PATH\nopen a new terminal, then: rmp help\n"))

    def test_windows_knows_its_folder_however_the_path_spells_it(self):
        local = str(self.tmp / "Local")
        folder = f"{local}/Programs/rmp"
        for spelling in (folder.upper(), folder + "\\", folder.replace("/", "\\"),
                         "%LOCALAPPDATA%/Programs/rmp", f'"{folder}"'):
            with self.subTest(spelling=spelling), self.registry(f"C:\\x;{spelling};") as reg:
                code, out, _ = self.run_windows(local=local)
                self.assertEqual(code, 0, out)
                self.assertEqual(reg["writes"], [])
        with self.registry("") as reg:
            self.run_windows(local=local)
            self.assertEqual(reg["writes"], [(str(Path(folder)), 2)])

    def test_windows_refuses_another_shim_without_force_and_a_missing_localappdata(self):
        folder = self.tmp / "Local" / "Programs" / "rmp"
        folder.mkdir(parents=True)
        (folder / "rmp.cmd").write_text("@echo off\r\necho mine\r\n")
        with self.registry() as reg:
            code, out, _ = self.run_windows()
            self.assertEqual(code, 1, out)
            self.assertIn("install force", out)
            self.assertEqual(reg["writes"], [])
            code, out, _ = self.run_windows("force")
            self.assertEqual(code, 0, out)
            self.assertEqual((folder / "rmp.cmd").read_bytes().decode("ascii"),
                             rmp.shim_text(REPO))
        with self.registry() as reg, environment(LOCALAPPDATA=None):
            code, out, _ = call(["install"])
            self.assertEqual(code, 1)
            self.assertIn("LOCALAPPDATA is not set", out)

    def test_a_shim_names_its_folder_by_variable_and_refuses_what_cmd_cannot_read(self):
        """cmd.exe reads a .cmd in the console's code page: an accented user
        name has to reach it through %LOCALAPPDATA%, not spelled out."""
        user = "/x/Jos\u00e9"
        with environment(LOCALAPPDATA=f"{user}/Local", USERPROFILE=user):
            text = rmp.shim_text(Path(f"{user}/Local/rmp"))
            self.assertIn('call "%LOCALAPPDATA%/rmp/rmp.cmd" %*', text)
            self.assertTrue(text.isascii())
            self.assertIn('call "%USERPROFILE%/src/rmp/rmp.cmd" %*',
                          rmp.shim_text(Path(f"{user}/src/rmp")))
            with self.assertRaises(rmp.Refused):
                rmp.shim_text(Path("/elsewhere/Jos\u00e9/rmp"))
        with environment(LOCALAPPDATA="/x/Local", USERPROFILE=None):
            # A name that only starts like the folder is another folder.
            self.assertIn('call "/x/LocalOther/rmp/rmp.cmd" %*',
                          rmp.shim_text(Path("/x/LocalOther/rmp")))


class InstallerCiTest(unittest.TestCase):
    """The installers run for real where they are meant to: install.ps1 under
    iex in the Windows job, install.sh under /bin/sh and zsh on the Mac. Both
    steps are the framework's: a game has no installer of its own."""

    def step(self, workflow, job, needle):
        steps = load_workflow(self, workflow)["jobs"][job]["steps"]
        found = [s for s in steps if needle in str(s.get("run", ""))]
        self.assertEqual(len(found), 1, f"{workflow}: {job} has no step running {needle}")
        self.assertTrue(gated(found[0].get("if")), f"{workflow}: the {needle} step is not gated")
        return code_lines(found[0]["run"])

    def test_apple_is_told_which_it_is(self):
        apple = load_workflow(self, "_apple.yml")
        on = apple.get("on", apple.get(True))
        spec = on["workflow_call"]["inputs"]["framework"]
        self.assertEqual((spec["type"], spec["required"], "default" in spec),
                         ("boolean", True, False))
        ci = load_workflow(self, "ci.yml")["jobs"]["apple"]["with"]["framework"]
        self.assertEqual(ci, "${{ needs.config.outputs.framework == 'true' }}")
        canary = load_workflow(self, "canary.yml")["jobs"]["apple"]["with"]["framework"]
        self.assertIs(canary, True)

    def test_the_mac_runs_install_sh_under_sh_and_zsh_from_stdin(self):
        steps = load_workflow(self, "_apple.yml")["jobs"]["build"]["steps"]
        self.assertEqual([s["run"].strip() for s in steps if "rmp ci" in str(s.get("run"))],
                         ["./rmp ci apple macos", "./rmp ci apple ios"])
        code = (REPO / "tools" / "ci" / "apple.sh").read_text()
        body = re.search(r"(?ms)^install_sh\(\) \{\n.*?^\}\n", code).group(0)
        run = code_lines(body)
        # The framework's alone: a game's CI does not reach it.
        self.assertIn("tools/install.sh", run)
        self.assertNotIn("tools/install.sh", code_lines(game_view(body)))
        for needle in ("/bin/sh", "zsh", "RMP_INSTALL_TAIL", "RMP_INSTALL_SOURCE", "HOME=",
                       "git archive", ".bash_profile", ".zshrc", "help"):
            with self.subTest(needle=needle):
                self.assertIn(needle, run)

    def test_windows_runs_install_ps1_under_iex_in_both_powershells(self):
        steps = load_workflow(self, "_windows.yml")["jobs"]["rmp"]["steps"]
        self.assertEqual([s["run"].strip() for s in steps if "rmp.ps1 ci" in str(s.get("run"))],
                         ["./rmp.ps1 ci windows_native rmp"])
        body = ps1_job_body("rmp")
        run = code_lines(body)
        # The framework's alone: a game's CI does not reach it.
        self.assertIn("install.ps1", run)
        self.assertNotIn("install.ps1", code_lines(game_view(body + "}\n")))
        for needle in ("Invoke-Expression", "RMP_AFTER_IEX", "'powershell', 'pwsh'",
                       "LOCALAPPDATA", "RMP_INSTALL_SOURCE", "git archive",
                       "HKCU:\\Environment", "GetValueKind", "cmd /c rmp help", "where rmp"):
            with self.subTest(needle=needle):
                self.assertIn(needle, run)


# ---------------------------------------------------------------------------
# A Linux console with no desktop: DRM/KMS instead of a window
# ---------------------------------------------------------------------------

def setUpModule():
    """Every test that builds decides desktop or DRM/KMS for itself. Without
    this they would follow the session they run in, and `rmp test` started
    from a console would expect build/debug-drm everywhere a test says
    build/debug."""
    global _DRM_BEFORE
    _DRM_BEFORE = os.environ.get(rmp.DRM_ENV)
    os.environ[rmp.DRM_ENV] = "0"


def tearDownModule():
    if _DRM_BEFORE is None:
        os.environ.pop(rmp.DRM_ENV, None)
    else:
        os.environ[rmp.DRM_ENV] = _DRM_BEFORE


_DRM_BEFORE = None


@contextlib.contextmanager
def console(drm="1", system="Linux", euid=1000, dev=None, master=lambda card: True,
            access=lambda path, mode: True, terminal=None, stdin=None,
            resources=lambda card: True):
    """main() on a Linux console: RMP_DRM decides (None: unset, and then
    `terminal` and the environment do), with a /dev of the test's making and
    the doors to the real one stood in for."""
    with tempfile.TemporaryDirectory() as tmp, environment(**{rmp.DRM_ENV: drm}), \
            unittest.mock.patch.object(rmp, "system_name", lambda: system), \
            unittest.mock.patch.object(rmp, "effective_uid", lambda: euid), \
            unittest.mock.patch.object(rmp, "terminal_name", lambda: terminal), \
            unittest.mock.patch.object(rmp, "drm_master", master), \
            unittest.mock.patch.object(rmp, "drm_resources", resources), \
            unittest.mock.patch.object(rmp, "node_access", access), \
            unittest.mock.patch.object(rmp, "GAME_STDIN", -1 if stdin is None else stdin):
        root = Path(tmp) / "dev"
        if dev is None:
            dev = fake_dev(root)
        with unittest.mock.patch.object(rmp, "DEV", dev):
            yield dev


def fake_dev(root: Path, cards=("card0", "card1"), events=12) -> Path:
    """A /dev with the nodes a DRM/KMS game opens, as plain files: the cards,
    a render node and by-path links that are not cards, and event devices
    beside the mouse0 and js0 that are not events."""
    (root / "dri" / "by-path").mkdir(parents=True)
    (root / "input" / "by-id").mkdir(parents=True)
    for name in (*cards, "renderD128"):
        (root / "dri" / name).write_text("")
    if cards:
        (root / "dri" / "by-path" / "pci-0000:00:02.0-card").symlink_to(root / "dri" / cards[0])
    for n in range(events):
        (root / "input" / f"event{n}").write_text("")
    (root / "input" / "mouse0").write_text("")
    (root / "input" / "js0").write_text("")
    return root


class SessionTest(unittest.TestCase):
    """Desktop or DRM/KMS: a console when
    XDG_SESSION_TYPE=tty, or with no DISPLAY and no WAYLAND_DISPLAY on a
    virtual console; never over SSH; RMP_DRM=1 or 0 whatever else is true --
    over every combination of what decides it. Seen red with each rule taken
    out of session_of() in turn: SSH, the display before XDG_SESSION_TYPE,
    the empty values, the VT names, the system."""

    VALUES = {
        "DISPLAY": (None, "", ":0", "localhost:10.0"),
        "WAYLAND_DISPLAY": (None, "", "wayland-0"),
        "XDG_SESSION_TYPE": (None, "", "tty", "x11", "wayland", "TTY", "unspecified"),
        "SSH": (None, "SSH_CONNECTION", "SSH_CLIENT", "SSH_TTY"),
        rmp.DRM_ENV: (None, "", "0", "1"),
    }
    # Every terminal name a session can have, and the three that are a virtual
    # console -- written out, not a pattern, so the test is not the code again.
    TERMINALS = (None, "", "/dev/tty1", "/dev/tty2", "/dev/tty63", "/dev/pts/0",
                 "/dev/pts/12", "/dev/ttyS0", "/dev/ttyUSB0", "/dev/ttyAMA0", "/dev/console",
                 "/dev/tty", "/dev/tty1x", "/dev/vc/1", "tty2")
    VIRTUAL = {"/dev/tty1", "/dev/tty2", "/dev/tty63"}
    SYSTEMS = ("Linux", "Darwin", "FreeBSD", "Windows")

    def expected(self, env, system, terminal):
        """The rule, as the plan states it: True for DRM/KMS, False for the
        desktop, "usage" for a refusal."""
        forced = env.get(rmp.DRM_ENV) or ""
        if forced == "1":
            return True if system == "Linux" else "usage"
        if forced == "0":
            return False
        if system != "Linux":
            return False
        if env.get("DISPLAY") or env.get("WAYLAND_DISPLAY"):
            return False
        if env.get("SSH_CONNECTION") or env.get("SSH_CLIENT") or env.get("SSH_TTY"):
            return False
        if env.get("XDG_SESSION_TYPE") == "tty":
            return True
        return terminal in self.VIRTUAL

    def test_every_combination(self):
        import itertools
        keys = list(self.VALUES)
        cases = wrong = 0
        report = []
        for values in itertools.product(*self.VALUES.values()):
            env = {}
            for key, value in zip(keys, values):
                if key == "SSH":
                    if value:
                        env[value] = "10.0.0.2 51000 10.0.0.1 22"
                elif value is not None:
                    env[key] = value
            for system in self.SYSTEMS:
                for terminal in self.TERMINALS:
                    cases += 1
                    want = self.expected(env, system, terminal)
                    try:
                        got = rmp.session_of(env, system, terminal)
                    except rmp.Usage:
                        got = None
                    ok = (got is None) if want == "usage" else (
                        got is not None and got.drm is want)
                    # What decided it is said when it is DRM/KMS; and SSH with no
                    # display is said too, because it may surprise.
                    if ok and got is not None and got.drm:
                        ok = bool(got.why)
                    if ok and got is not None and want is False and system == "Linux" and \
                            not env.get(rmp.DRM_ENV) and not env.get("DISPLAY") and \
                            not env.get("WAYLAND_DISPLAY") and \
                            any(env.get(v) for v in rmp.SSH_VARS):
                        ok = "SSH" in got.note and f"{rmp.DRM_ENV}=1" in got.note
                    if not ok:
                        wrong += 1
                        if len(report) < 10:
                            report.append(f"{env} {system} {terminal!r}: want {want}, got {got}")
        self.assertEqual(wrong, 0, "\n".join(report))
        self.assertEqual(cases, 4 * 3 * 7 * 4 * 4 * len(self.SYSTEMS) * len(self.TERMINALS))

    def test_the_sessions_people_have(self):
        S = rmp.session_of
        tty = {"XDG_SESSION_TYPE": "tty"}
        # Somebody at Ctrl+Alt+F3, logged in by logind.
        got = S(dict(tty, TERM="linux"), "Linux", "/dev/tty3")
        self.assertTrue(got.drm)
        self.assertEqual(got.why, "XDG_SESSION_TYPE=tty")
        # A console with no logind: a getty of its own, a minimal system.
        got = S({}, "Linux", "/dev/tty2")
        self.assertTrue(got.drm)
        self.assertIn("/dev/tty2 is a virtual console", got.why)
        # tmux started on that console: a pts, and logind's word still says tty.
        self.assertTrue(S(dict(tty, TMUX="/tmp/tmux-1000/default,1,0"), "Linux",
                          "/dev/pts/4").drm)
        # A terminal on a Wayland or X11 desktop.
        for env in ({"XDG_SESSION_TYPE": "wayland", "WAYLAND_DISPLAY": "wayland-1",
                     "DISPLAY": ":1"}, {"XDG_SESSION_TYPE": "x11", "DISPLAY": ":0"}):
            got = S(env, "Linux", "/dev/pts/2")
            self.assertFalse(got.drm)
            self.assertEqual(got.note, "")
        # startx from a console keeps XDG_SESSION_TYPE=tty inside X.
        self.assertFalse(S(dict(tty, DISPLAY=":0"), "Linux", "/dev/pts/0").drm)
        # SSH: logind says tty for it too, and it is not a console.
        got = S(dict(tty, SSH_CONNECTION="10.0.0.2 51000 10.0.0.1 22",
                     SSH_TTY="/dev/pts/0"), "Linux", "/dev/pts/0")
        self.assertFalse(got.drm)
        self.assertIn("logged in over SSH (SSH_CONNECTION is set), with no display", got.note)
        self.assertIn("RMP_DRM=1", got.note)
        # SSH with X forwarding has a display, and says nothing.
        got = S(dict(tty, SSH_CONNECTION="x", DISPLAY="localhost:10.0"), "Linux", "/dev/pts/0")
        self.assertFalse(got.drm)
        self.assertEqual(got.note, "")
        # CI: no terminal, no display, nothing to say.
        got = S({}, "Linux", None)
        self.assertFalse(got.drm)
        self.assertEqual(got.note, "")
        # A container started with -t: a pts and no display.
        got = S({}, "Linux", "/dev/pts/0")
        self.assertFalse(got.drm)
        self.assertIn("/dev/pts/0 is not a virtual console", got.note)
        # The override, both ways, and for CI.
        got = S({rmp.DRM_ENV: "1"}, "Linux", None)
        self.assertTrue(got.drm)
        self.assertEqual(got.why, "RMP_DRM=1")
        self.assertTrue(S(dict(tty, SSH_TTY="x", DISPLAY=":0", RMP_DRM="1"), "Linux", None).drm)
        self.assertFalse(S(dict(tty, RMP_DRM="0"), "Linux", "/dev/tty1").drm)
        self.assertFalse(S({rmp.DRM_ENV: "0"}, "Darwin", None).drm)
        self.assertFalse(S({rmp.DRM_ENV: ""}, "Linux", "/dev/pts/1").drm)

    def test_an_override_that_is_neither_is_refused_by_value(self):
        for value in ("yes", "true", "on", "2", " 1", "1 ", "drm", "-1", "01"):
            with self.subTest(value=value):
                with self.assertRaises(rmp.Usage) as caught:
                    rmp.session_of({rmp.DRM_ENV: value}, "Linux", "/dev/tty1")
                self.assertIn(repr(value), str(caught.exception))
                self.assertIn("1 builds for DRM/KMS", str(caught.exception))
        with self.assertRaises(rmp.Usage) as caught:
            rmp.session_of({rmp.DRM_ENV: "1"}, "Darwin", None)
        self.assertIn("DRM/KMS is a Linux backend, and this is Darwin", str(caught.exception))
        # Through main(): exit 2, said once, and nothing built.
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            with console(drm="maybe"), recording() as rec, quiet():
                err = io.StringIO()
                with contextlib.redirect_stderr(err):
                    code = rmp.main(["build"], cwd=game)
            self.assertEqual(code, 2)
            self.assertIn("RMP_DRM='maybe'", err.getvalue())
            self.assertEqual(rec.calls, [])

    def test_only_linux_is_asked_for_its_terminal(self):
        """Windows has no os.ttyname(): asking it there was an AttributeError out
        of every `rmp build`. Seen red with the terminal asked before the system."""
        def no_terminal():
            raise AssertionError("the terminal was asked on a system that is not Linux")
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            for system in ("Windows", "Darwin", "FreeBSD"):
                with self.subTest(system=system), console(drm=None, system=system), \
                        unittest.mock.patch.object(rmp, "terminal_name", no_terminal), \
                        recording(CommandSequenceTest.NAME) as rec, quiet():
                    self.assertEqual(rmp.main(["build"], cwd=game), 0)
                    self.assertEqual(rec.calls[0][0], ["cmake", "--preset", "debug"])
        with unittest.mock.patch.object(rmp.os, "ttyname", None, create=True):
            del rmp.os.ttyname
            self.assertIsNone(rmp.terminal_name())

    def test_the_decision_is_said_once_and_only_when_it_is_news(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            with console(drm=None, terminal="/dev/tty2"), environment(
                    DISPLAY=None, WAYLAND_DISPLAY=None, XDG_SESSION_TYPE="tty",
                    SSH_CONNECTION=None, SSH_CLIENT=None, SSH_TTY=None), \
                    recording(CommandSequenceTest.NAME), quiet() as out:
                self.assertEqual(rmp.main(["run"], cwd=game), 0)
            said = out.getvalue()
            self.assertEqual(said.count("  console  "), 1, said)
            self.assertIn("XDG_SESSION_TYPE=tty: building for DRM/KMS, in build/debug-drm and "
                          "build/release-drm (RMP_DRM=0 for the desktop)", said)
            with console(drm=None, terminal="/dev/pts/1"), environment(
                    DISPLAY=":0", XDG_SESSION_TYPE="x11"), \
                    recording(CommandSequenceTest.NAME), quiet() as out:
                self.assertEqual(rmp.main(["build"], cwd=game), 0)
            self.assertNotIn("console", out.getvalue())
            self.assertNotIn("note", out.getvalue())


class TerminalNameTest(unittest.TestCase):
    """The terminal rmp was started from, read off a real pseudo-terminal: a
    pts here, since nothing in a test may be a virtual console."""

    SCRIPT = ("import importlib.util, sys\n"
              "spec = importlib.util.spec_from_file_location('r', sys.argv[1])\n"
              "r = importlib.util.module_from_spec(spec); spec.loader.exec_module(r)\n"
              "print(repr(r.terminal_name()))\n")

    def ask(self, stdin, controlling=None):
        def setup():
            os.setsid()
            if controlling is not None:
                # The first terminal a session leader opens is its controlling one.
                os.close(os.open(controlling, os.O_RDWR))
        got = subprocess.run([sys.executable, "-c", self.SCRIPT, str(RMP_PY)], stdin=stdin,
                             capture_output=True, text=True, preexec_fn=setup, timeout=30)
        self.assertEqual(got.returncode, 0, got.stderr)
        return got.stdout.strip()

    def setUp(self):
        if os.name == "nt":
            self.skipTest("no terminals of this kind on Windows")

    def test_stdin_first_then_the_controlling_terminal_then_none(self):
        main, sub = os.openpty()
        try:
            name = os.ttyname(sub)
            self.assertEqual(self.ask(sub), repr(name))
            with open(os.devnull, "rb") as null:
                self.assertEqual(self.ask(null), "None")
                # `rmp run < /dev/null` on a console still has the console.
                self.assertEqual(self.ask(null, controlling=name), repr(name))
        finally:
            os.close(main)
            os.close(sub)


    def test_the_controlling_terminal_is_named_from_its_device_number(self):
        """/proc/self/stat's tty_nr, the seventh field -- after a name that may
        hold spaces and parentheses of its own."""
        cases = ((os.makedev(4, 3), "/dev/tty3"), (os.makedev(4, 63), "/dev/tty63"),
                 (os.makedev(4, 64), "/dev/char/4:64"),  # ttyS0: a serial line, not a VT
                 (os.makedev(136, 5), "/dev/pts/5"), (os.makedev(137, 2), "/dev/pts/258"),
                 (os.makedev(5, 1), "/dev/char/5:1"), (0, None))
        with tempfile.TemporaryDirectory() as tmp:
            stat = Path(tmp) / "stat"
            for number, want in cases:
                with self.subTest(want=want):
                    stat.write_text(f"4242 (my game) (x)) S 1 4242 4242 {number} 4242 4194560 0\n")
                    self.assertEqual(rmp.controlling_terminal(stat), want)
            for text in ("", "4242 (rmp", "4242 (rmp) S 1 2 3\n", "4242 (rmp) S 1 2 3 x 5\n"):
                with self.subTest(text=text):
                    stat.write_text(text)
                    self.assertIsNone(rmp.controlling_terminal(stat))
            self.assertIsNone(rmp.controlling_terminal(Path(tmp) / "nothing"))
        for number, want in cases:
            if want and want.startswith("/dev/tty"):
                self.assertTrue(rmp.is_virtual_console(want), want)
            elif want:
                self.assertFalse(rmp.is_virtual_console(want), want)


class ConsoleFoldersTest(unittest.TestCase):
    """On a console every debug and release build is the -drm one: its preset,
    its folder, the programs it made. Seen red with build() still asking for
    the debug preset, and with run_step's build/debug/ not rewritten."""

    def run_cmd(self, argv, drm="1", cwd=REPO, **kw):
        with console(drm=drm, **kw), windows(False), \
                recording(CommandSequenceTest.NAME) as rec, quiet() as out, \
                unittest.mock.patch.object(rmp, "find_bash", lambda: "bash"):
            code = rmp.main(argv, cwd=cwd)
        return code, [c for c, _ in rec.calls if "--print-name" not in " ".join(c)], \
            out.getvalue()

    def test_build_run_pack_and_release_each_in_its_drm_folder(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            code, calls, out = self.run_cmd(["build"], cwd=game)
            self.assertEqual(code, 0, out)
            self.assertEqual(calls, [["cmake", "--preset", "debug-drm"],
                                     ["cmake", "--build", "--preset", "debug-drm", "--target",
                                      "demo"]])
            self.assertIn("built  build/debug-drm/demo", out)
            _, calls, out = self.run_cmd(["build", "release"], cwd=game)
            self.assertEqual(calls, [["cmake", "--preset", "release-drm"],
                                     ["cmake", "--build", "--preset", "release-drm", "--target",
                                      "demo"]])
            self.assertIn("built  build/release-drm/demo", out)
            _, calls, _ = self.run_cmd(["run"], cwd=game)
            self.assertEqual(calls, [["cmake", "--preset", "debug-drm"],
                                     ["cmake", "--build", "--preset", "debug-drm", "--target",
                                      "demo"],
                                     [str(game.resolve() / "build" / "debug-drm" / "demo")]])
            _, calls, _ = self.run_cmd(["pack"], cwd=game)
            self.assertEqual(calls, [["cmake", "--preset", "debug-drm"],
                                     ["cmake", "--build", "--preset", "debug-drm", "--target",
                                      "pack_resources"]])
            # And the desktop's, with the override the other way.
            _, calls, out = self.run_cmd(["build"], drm="0", cwd=game)
            self.assertEqual(calls[0], ["cmake", "--preset", "debug"])
            self.assertNotIn("drm", out)

    def test_the_test_stages_build_and_run_in_the_drm_folder(self):
        debug = REPO / "build" / "debug-drm"
        code, calls, out = self.run_cmd(["test", "layout"])
        self.assertEqual(code, 0, out)
        self.assertEqual(calls, [["cmake", "--preset", "debug-drm", "-DBUILD_UI_TESTS=ON"],
                                 ["cmake", "--build", "--preset", "debug-drm", "--target",
                                  "ui_layout_test"],
                                 [str(debug / "ui_layout_test")]])
        _, calls, _ = self.run_cmd(["test", "unit"])
        self.assertIn([str(debug / "unit_test")], calls)
        self.assertIn([str(debug / "game_test")], calls)
        self.assertFalse([c for c in calls if any("build/debug/" in a or a.endswith("build/debug")
                                                  for a in c)], calls)

    def test_an_example_has_a_drm_folder_too(self):
        code, calls, out = self.run_cmd(["example", "games/01_pong"])
        self.assertEqual(calls[0][:5], ["cmake", "-S", ".", "-B", "build/examples-drm"])
        self.assertIn("-DRMP_TARGET_DRM=ON", calls[0])
        self.assertEqual(calls[1], ["cmake", "--build", "build/examples-drm", "--target",
                                    "example_games_01_pong"])
        self.assertEqual(calls[2], [str(REPO / "build" / "examples-drm" /
                                        "example_games_01_pong")])
        _, calls, _ = self.run_cmd(["example", "games/01_pong"], drm="0")
        self.assertEqual(calls[0][:5], ["cmake", "-S", ".", "-B", "build/examples"])
        self.assertNotIn("-DRMP_TARGET_DRM=ON", calls[0])

    def test_the_smoke_boots_from_the_drm_folder_after_the_same_check(self):
        booted = SmokeStepTest.BOOTED
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            answers = {"tools/configure.py --print-name": (0, "demo\n"),
                       str(Path("build") / "debug-drm" / "demo"): (0, booted)}
            with console(), windows(False), recording(answers) as rec, quiet() as out:
                self.assertEqual(rmp.main(["test", "smoke"], cwd=game), 0, )
            self.assertIn("booted and rendered", out.getvalue())
            self.assertEqual(rec.calls[-1], ([str(game.resolve() / "build" / "debug-drm" / "demo")],
                                             {"RAY_TEST_MAX_FRAMES": "10"}))
            with tempfile.TemporaryDirectory() as empty:
                with console(dev=Path(empty)), windows(False), recording(answers) as rec, \
                        quiet() as out:
                    self.assertEqual(rmp.main(["test", "smoke"], cwd=game), 1)
            self.assertIn("there is no", out.getvalue())
            self.assertFalse([c for c, _ in rec.calls if c[0].endswith("demo")])


class ConsoleDevicesTest(unittest.TestCase):
    """`rmp run` on a console asks /dev before it starts the game, and when the
    game would start blind it is refused, saying how to get it to start --
    sudo this once, or the video and input groups for good. Every refusal seen
    red with its check taken out: the game was started, and its screen went
    black on a real console."""

    def run_game(self, **kw):
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            with console(**kw), windows(False), environment(USER="omar"), \
                    recording(CommandSequenceTest.NAME) as rec, quiet() as out:
                code = rmp.main(["run"], cwd=game)
            started = [c for c, _ in rec.calls if c[-1].endswith("/demo")]
            return code, out.getvalue(), started, game.resolve() / "build" / "debug-drm" / "demo"

    def test_everything_within_reach_starts_it(self):
        code, out, started, exe = self.run_game()
        self.assertEqual(code, 0, out)
        self.assertEqual(started, [[str(exe)]])
        self.assertNotIn("FAIL", out)

    def test_a_run_that_is_kept_or_recorded_starts_the_same_there(self):
        """`rmp run perf` and `rmp run rr`, on a console as on a desktop: what is started, how
        it ended handed back whatever that is, and what is said of a recording."""
        teed, said = [], []
        with tempfile.TemporaryDirectory() as tmp:
            ctx, log = rmp.Ctx(fake_project(Path(tmp) / "g")), Path(tmp) / "log.txt"
            exe = ctx.root / "demo"
            for drm in ("1", "0"):
                with self.subTest(drm=drm), console(drm=drm), quiet(), windows(False), \
                        recording({"/demo": (3, "a word\n")}) as rec, unittest.mock.patch.multiple(
                            rmp, tee_run=lambda *args: teed.append(args) or "teed",
                            rr_record=lambda ctx: (["rr", "record"], {"RR": "on"}),
                            said_how_to_replay=lambda *args: said.append(args)):
                    self.assertEqual(rmp.start_game(ctx, exe, env={"A": "b"}, debug=False, tee=log), "teed")
                    self.assertEqual([[str(w) for w in argv] for _, argv, _, _ in teed], [[str(exe)]])
                    self.assertEqual([(c, env, path) for c, _, env, path in teed], [(ctx, {"A": "b"}, log)])
                    self.assertEqual(said, [])
                    self.assertEqual(rmp.start_game(ctx, exe, debug=False, capture=True).stdout, "a word\n")
                    self.assertIsNone(rmp.start_game(ctx, exe, debug=False).stdout)
                    done = rmp.start_game(ctx, exe, env={"A": "b"}, debug=False, record=True)
                    self.assertEqual((done.returncode, said), (3, [(ctx, 3)]))
                    self.assertEqual(rec.calls[-1], (["rr", "record", str(exe)], {"A": "b", "RR": "on"}))
                    teed.clear()
                    said.clear()

    def test_cards_nobody_can_open_are_refused_with_both_ways_out(self):
        def access(path, mode):
            return "dri" not in str(path)
        code, out, started, exe = self.run_game(access=access)
        self.assertEqual(code, 1)
        self.assertEqual(started, [], "the game was started anyway")
        self.assertIn("the game could not reach the screen and the keyboard from here", out)
        self.assertIn("/dri/card0  ", out)
        self.assertIn("/dri/card1  ", out)
        self.assertIn("you cannot open it to draw", out)
        self.assertNotIn("renderD128", out)
        self.assertIn(f"  sudo {exe}\n", out)
        self.assertIn("`rmp run sudo`", out)
        self.assertIn("  sudo usermod -aG video,input omar", out)
        self.assertIn("log out\nand in again", out)

    def test_one_card_within_reach_is_enough(self):
        def access(path, mode):
            return Path(path).name != "card0"
        code, out, started, _ = self.run_game(access=access)
        self.assertEqual(code, 0, out)
        self.assertTrue(started)

    def test_input_nobody_can_read_is_refused_and_counted(self):
        def access(path, mode):
            return Path(path).name not in ("event3", "event7", "event10")
        code, out, started, _ = self.run_game(access=access)
        self.assertEqual(code, 1)
        self.assertEqual(started, [])
        self.assertIn("/input/event3  ", out)
        self.assertIn("you cannot read it, and 2 more -- the keyboard, the mouse and the gamepads",
                      out)
        self.assertNotIn("event7  ", out)
        self.assertNotIn("card", out.split("FAIL:", 1)[1].split("Start it")[0])

    def test_no_card_at_all_is_refused_and_says_why(self):
        with tempfile.TemporaryDirectory() as tmp:
            dev = fake_dev(Path(tmp) / "dev", cards=())
            code, out, started, _ = self.run_game(dev=dev)
        self.assertEqual(code, 1)
        self.assertEqual(started, [])
        self.assertIn("/dri/card0, card1 or card2, so no screen a game can draw on", out)
        self.assertIn("--device /dev/dri", out)
        self.assertNotIn("usermod", out, "no group gives a card that is not there")

    def test_a_screen_something_else_holds_is_refused_and_sudo_is_not_offered(self):
        code, out, started, _ = self.run_game(master=lambda card: False)
        self.assertEqual(code, 1)
        self.assertEqual(started, [])
        self.assertIn("something else draws on the screen: it is the DRM master of", out)
        self.assertIn("/dri/card1,", out, "card1 is the one raylib takes first")
        self.assertIn("sudo does not help", out)
        self.assertIn("RMP_DRM=0", out)
        self.assertNotIn("usermod", out)

    def test_the_card_raylib_takes_is_the_one_that_counts(self):
        """card1 before card0, as raylib opens them: a free card0 beside a held
        card1 is a game that fails to set a mode -- a Raspberry Pi's card0 is
        its 3D engine, with no screen."""
        asked = []

        def master(card, answers):
            asked.append(card.name)
            return answers.get(card.name)
        for answers, starts in (({"card1": True, "card0": False}, True),
                                ({"card1": None, "card0": False}, True),
                                ({"card1": False, "card0": True}, False)):
            with self.subTest(answers=answers):
                asked.clear()
                code, out, started, _ = self.run_game(master=lambda c, a=answers: master(c, a))
                self.assertEqual(code, 0 if starts else 1, out)
                self.assertEqual(bool(started), starts)
                self.assertEqual(asked, ["card1"])
        # A card1 this user cannot open: card0 is the one raylib gets.
        asked.clear()
        code, out, started, _ = self.run_game(
            access=lambda path, mode: Path(path).name != "card1",
            master=lambda c: master(c, {"card0": False}))
        self.assertEqual(code, 1)
        self.assertEqual(asked, ["card0"])

    def test_a_card_with_no_display_is_passed_over_as_raylib_passes_it(self):
        """raylib takes the first card it can open that answers
        drmModeGetResources(), and only that one: a card1 with no display (a
        Raspberry Pi's 3D engine, a render-only GPU) is passed over for card0.
        The check asked card1, the first this user could open, whether it
        had a display or not -- and vouched for a screen raylib never takes,
        or refused one it does. Seen red: the master was asked of card1."""
        asked = []

        def resources(card, answers):
            asked.append(("resources", card.name))
            return answers.get(card.name, True)

        def master(card, held):
            asked.append(("master", card.name))
            return card.name not in held
        cases = (
            # card1 has no display, card0 has one nobody holds: card0, and it starts.
            ({"card1": False}, (), True, "card0",
             [("resources", "card1"), ("resources", "card0"), ("master", "card0")]),
            # ... and something holds card0: refused, naming card0, not card1.
            ({"card1": False}, ("card0",), False, None,
             [("resources", "card1"), ("resources", "card0"), ("master", "card0")]),
            # card1 has one: card0 is never asked, held or not.
            ({}, ("card0",), True, "card1", [("resources", "card1"), ("master", "card1")]),
            # It cannot be told (another ioctl encoding): taken, as before.
            ({"card1": None}, (), True, "card1", [("resources", "card1"), ("master", "card1")]),
        )
        for answers, held, starts, card, order in cases:
            with self.subTest(answers=answers, held=held):
                asked.clear()
                code, out, started, _ = self.run_game(
                    resources=lambda c, a=answers: resources(c, a),
                    master=lambda c, h=held: master(c, h))
                self.assertEqual(code, 0 if starts else 1, out)
                self.assertEqual(bool(started), starts)
                if order is not None:
                    self.assertEqual(asked, order)
                if card:
                    self.assertIn(f"/dri/{card}, the first card raylib tries that it can "
                                  "open and that has a display", out)
                if not starts:
                    self.assertIn("/dri/card0,", out.split("FAIL:", 1)[1])
                if answers.get("card1") is False and starts:
                    self.assertIn("passed over: ", out)
                    self.assertIn("/dri/card1 has no display: it answers no "
                                  "drmModeGetResources()", out)

    def test_no_card_with_a_display_is_refused_and_sudo_is_not_offered(self):
        """Every card raylib tries opens and none has a display: no screen,
        for root too -- a GPU with no display engine, or nomodeset."""
        code, out, started, _ = self.run_game(resources=lambda card: False)
        self.assertEqual(code, 1, out)
        self.assertEqual(started, [])
        self.assertIn("no card raylib tries has a display: ", out)
        self.assertIn("/dri/card1, ", out)
        self.assertIn("/dri/card0 answered no drmModeGetResources()", out)
        self.assertIn("nomodeset", out)
        self.assertNotIn("usermod", out, "no group gives a card a display")
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            with console(resources=lambda card: False), windows(False), \
                    recording(CommandSequenceTest.NAME) as rec, quiet() as out:
                code = rmp.main(["run", "sudo"], cwd=game)
        self.assertEqual(code, 1, out.getvalue())
        self.assertEqual([c for c, _ in rec.calls if "sudo" in c], [],
                         "sudo was asked for a card it cannot give a display")

    def test_the_display_on_a_card_you_cannot_open_is_roots_to_find(self):
        """card1 shut to this user, card0 open with no display: raylib finds
        nothing as this user, and root may open card1 and find it there. So
        the refusal names card1 and offers both ways out; card0, which no
        group changes, is not among what to fix."""
        code, out, started, exe = self.run_game(
            access=lambda path, mode: Path(path).name != "card1",
            resources=lambda card: card.name != "card0")
        self.assertEqual(code, 1, out)
        self.assertEqual(started, [])
        refusal = out.split("FAIL:", 1)[1]
        self.assertIn("/dri/card1  ", refusal)
        self.assertNotIn("/dri/card0  ", refusal)
        self.assertIn(f"  sudo {exe}\n", refusal)
        self.assertIn("  sudo usermod -aG video,input omar", refusal)
        # With a display on card0 as well, as this user the game takes card0,
        # and says what it passed over.
        code, out, started, _ = self.run_game(
            access=lambda path, mode: Path(path).name != "card1")
        self.assertEqual(code, 0, out)
        self.assertIn("/dri/card0, the first card raylib tries", out)
        self.assertIn("passed over: you cannot open ", out)
        self.assertIn("/dri/card1 -- as root, the game may draw there instead", out)

    def test_the_cards_are_the_ones_raylib_opens_in_its_order(self):
        """RAYLIB_CARDS is read back out of raylib's InitPlatform: a card it
        stops trying would otherwise be one rmp still vouches for."""
        source = (REPO / "thirdparty" / "raylib" / "src" / "platforms" / "rcore_drm.c").read_text()
        body = source[source.index("int InitPlatform(void)"):]
        body = body[:body.index("if (platform.fd == -1)\n")]
        opened = re.findall(r'open\("/dev/(dri/[\w/-]+)", O_RDWR\)', body)
        self.assertEqual(tuple(opened), rmp.RAYLIB_CARDS)
        with tempfile.TemporaryDirectory() as tmp:
            dev = fake_dev(Path(tmp) / "dev", cards=("card3", "card4"))
            found = rmp.device_access(dev)
            self.assertIn("there is no", found.missing)
            self.assertIn("(this machine has card3, card4, which raylib never tries)",
                          found.missing)
            # A by-path link to card1 and card1 are one card, asked about once.
            dev = fake_dev(Path(tmp) / "dev2", cards=("card1",))
            (dev / "dri" / "by-path" / "platform-gpu-card").symlink_to(dev / "dri" / "card1")
            with unittest.mock.patch.object(rmp, "node_access", lambda p, m: False):
                found = rmp.device_access(dev)
            self.assertEqual(len([b for b in found.blocked if "draw" in b]), 1, found.blocked)

    def test_no_input_at_all_starts_it_and_says_what_it_reads(self):
        with tempfile.TemporaryDirectory() as tmp:
            dev = fake_dev(Path(tmp) / "dev", events=0)
            code, out, started, _ = self.run_game(dev=dev)
        self.assertEqual(code, 0, out)
        self.assertTrue(started)
        self.assertIn("/input/event*: the game reads the keys of the terminal it runs on", out)

    def test_events_in_numeric_order_and_nothing_else(self):
        with tempfile.TemporaryDirectory() as tmp:
            dev = fake_dev(Path(tmp) / "dev", cards=("card10", "card2", "card0"))
            self.assertEqual([p.name for p in rmp.numbered(dev / "dri", "card")],
                             ["card0", "card2", "card10"])
            self.assertEqual([p.name for p in rmp.numbered(dev / "input", "event")],
                             [f"event{n}" for n in range(12)])
            self.assertEqual(rmp.numbered(dev / "nothing", "card"), [])

    def test_a_node_is_described_as_ls_would(self):
        with tempfile.TemporaryDirectory() as tmp:
            node = Path(tmp) / "card0"
            node.write_text("")
            node.chmod(0o660)
            said = rmp.describe_node(node)
            self.assertTrue(said.startswith("-rw-rw---- "), said)
            self.assertEqual(said.count(":"), 1)
            self.assertIn("No such file", rmp.describe_node(Path(tmp) / "nothing"))

    def test_the_resources_probe_reads_what_the_kernel_answers(self):
        """drm_resources() against a stand-in for the ioctl: an answer is a
        display, any error none -- drmModeGetResources() returns NULL on
        every one and raylib goes on -- and it cannot be told for a card that
        does not open or another ioctl encoding. The number and the buffer
        are DRM_IOCTL_MODE_GETRESOURCES's."""
        import errno
        asked = []
        with tempfile.TemporaryDirectory() as tmp:
            card = Path(tmp) / "card0"
            card.write_text("")

            def answers(fd, request, arg):
                asked.append((request, bytes(arg)))
                return 0
            with unittest.mock.patch("fcntl.ioctl", answers), \
                    unittest.mock.patch.object(rmp.platform, "machine", lambda: "aarch64"):
                self.assertIs(rmp.drm_resources(card), True)
            for err in (errno.EOPNOTSUPP, errno.EINVAL, errno.ENOTTY, errno.EIO):
                def refuses(fd, request, arg, err=err):
                    raise OSError(err, os.strerror(err))
                with self.subTest(errno=errno.errorcode[err]), \
                        unittest.mock.patch("fcntl.ioctl", refuses), \
                        unittest.mock.patch.object(rmp.platform, "machine", lambda: "x86_64"):
                    self.assertIs(rmp.drm_resources(card), False)
            with unittest.mock.patch.object(rmp.platform, "machine", lambda: "ppc64le"):
                self.assertIsNone(rmp.drm_resources(card), "another ioctl encoding")
            self.assertIsNone(rmp.drm_resources(Path(tmp) / "nothing"))
        # _IOWR('d', 0xA0, struct drm_mode_card_res): read and write, 64 bytes
        # (four __u64 pointers, eight __u32), type 'd', number 0xA0 -- and
        # every byte 0, so the kernel writes the counts through no pointer.
        self.assertEqual(rmp.DRM_IOCTL_MODE_GETRESOURCES,
                         (3 << 30) | (64 << 16) | (ord("d") << 8) | 0xA0)
        self.assertEqual(asked, [(rmp.DRM_IOCTL_MODE_GETRESOURCES, bytes(64))])

    def test_the_master_probe_reads_what_the_kernel_answers(self):
        """drm_master() against a stand-in for the ioctl: EINVAL is the master,
        EACCES is not, anything else cannot be told; and the number it asks is
        DRM_IOCTL_AUTH_MAGIC's."""
        import errno
        asked = []
        with tempfile.TemporaryDirectory() as tmp:
            card = Path(tmp) / "card0"
            card.write_text("")
            for err, want in ((errno.EINVAL, True), (errno.EACCES, False),
                              (errno.ENOTTY, None), (errno.EIO, None)):
                def ioctl(fd, request, arg, err=err):
                    asked.append((request, bytes(arg)))
                    raise OSError(err, os.strerror(err))
                with self.subTest(errno=errno.errorcode[err]), \
                        unittest.mock.patch("fcntl.ioctl", ioctl), \
                        unittest.mock.patch.object(rmp.platform, "machine", lambda: "x86_64"):
                    self.assertIs(rmp.drm_master(card), want)
            with unittest.mock.patch("fcntl.ioctl", lambda *a: 0), \
                    unittest.mock.patch.object(rmp.platform, "machine", lambda: "x86_64"):
                self.assertIsNone(rmp.drm_master(card), "an answer that is not an error")
            with unittest.mock.patch.object(rmp.platform, "machine", lambda: "ppc64le"):
                self.assertIsNone(rmp.drm_master(card), "another ioctl encoding")
            self.assertIsNone(rmp.drm_master(Path(tmp) / "nothing"))
        # _IOW('d', 0x11, 4 bytes): write, size 4, type 'd', number 0x11.
        self.assertEqual(rmp.DRM_IOCTL_AUTH_MAGIC, (1 << 30) | (4 << 16) | (ord("d") << 8) | 0x11)
        self.assertEqual(asked[0], (rmp.DRM_IOCTL_AUTH_MAGIC, b"\0\0\0\0"))


class ConsoleSudoTest(unittest.TestCase):
    """`rmp run sudo`: the build as you, the game alone as root, the command
    said before it runs. rmp never asks for sudo by itself, never on a
    desktop, and never builds as root."""

    def run_cmd(self, argv, euid=1000, sudo="/usr/bin/sudo", drm="1", env=None, cwd=None, **kw):
        with tempfile.TemporaryDirectory() as tmp:
            game = cwd or fake_project(Path(tmp) / "g")
            which = shutil.which

            def fake_which(name, *a, **k):
                return sudo if name == "sudo" else which(name, *a, **k)
            with console(drm=drm, euid=euid, **kw), windows(False), \
                    environment(**(env or {})), \
                    unittest.mock.patch.object(rmp.shutil, "which", fake_which), \
                    recording(CommandSequenceTest.NAME) as rec, quiet() as out:
                err = io.StringIO()
                with contextlib.redirect_stderr(err):
                    code = rmp.main(argv, cwd=game)
            calls = [c for c, _ in rec.calls if "--print-name" not in " ".join(c)]
            return code, calls, out.getvalue() + err.getvalue(), \
                game.resolve() / "build" / "debug-drm" / "demo"

    def test_the_game_alone_goes_through_sudo_and_the_build_does_not(self):
        # A /dev this user can open nothing of: sudo is how the game gets
        # there, so what only root can open is not asked about.
        code, calls, out, exe = self.run_cmd(["run", "sudo"], access=lambda path, mode: False)
        self.assertEqual(code, 0, out)
        self.assertNotIn("FAIL", out)
        self.assertEqual(calls, [["cmake", "--preset", "debug-drm"],
                                 ["cmake", "--build", "--preset", "debug-drm", "--target",
                                  "demo"],
                                 ["sudo", "--", str(exe)]])
        self.assertIn(f"sudo -- {exe}", out)
        self.assertIn("the game, and only the game, as root", out)
        self.assertIn("root's home folder", out)

    def test_what_sudo_cannot_fix_is_refused_before_sudo_asks_for_a_password(self):
        """No card, or a card something else is the master of: root cannot
        start that game either. Seen red with `rmp run sudo` checking nothing:
        sudo asked for a password and the game died without a screen."""
        with tempfile.TemporaryDirectory() as tmp:
            code, calls, out, _ = self.run_cmd(["run", "sudo"],
                                               dev=fake_dev(Path(tmp) / "dev", cards=()))
        self.assertEqual(code, 1, out)
        self.assertEqual(calls[-1][:2], ["cmake", "--build"], "sudo ran")
        self.assertIn("/dri/card0, card1 or card2, so no screen a game can draw on", out)
        self.assertNotIn("sudo -- ", out)
        code, calls, out, _ = self.run_cmd(["run", "sudo"], master=lambda card: False)
        self.assertEqual(code, 1, out)
        self.assertEqual(calls[-1][:2], ["cmake", "--build"], "sudo ran")
        self.assertIn("something else draws on the screen", out)
        self.assertIn("sudo does not help", out)
        # And what is true and stops nothing is still said.
        with tempfile.TemporaryDirectory() as tmp:
            code, calls, out, exe = self.run_cmd(["run", "sudo"],
                                                 dev=fake_dev(Path(tmp) / "dev", events=0))
        self.assertEqual(code, 0, out)
        self.assertEqual(calls[-1], ["sudo", "--", str(exe)])
        self.assertIn("/input/event*: the game reads the keys of the terminal it runs on", out)

    def test_on_a_desktop_it_is_refused_before_anything_is_built(self):
        code, calls, out, _ = self.run_cmd(["run", "sudo"], drm="0")
        self.assertEqual(code, 2)
        self.assertEqual(calls, [])
        self.assertIn("a window needs no root", out)

    def test_root_already_needs_no_sudo_and_no_sudo_is_said(self):
        code, calls, out, exe = self.run_cmd(["run", "sudo"], euid=0)
        self.assertEqual(code, 0, out)
        self.assertEqual(calls[-1], [str(exe)])
        self.assertIn("rmp is root already", out)
        code, calls, out, exe = self.run_cmd(["run", "sudo"], sudo=None)
        self.assertEqual(code, 1)
        self.assertEqual(calls[-1][:2], ["cmake", "--build"], "the game was started")
        self.assertIn(f"there is no sudo here. Start the game as root some other way:\n  {exe}",
                      out)

    def test_run_takes_sudo_and_nothing_else(self):
        code, calls, _, _ = self.run_cmd(["run", "root"])
        self.assertEqual(code, 2)
        self.assertEqual(calls, [])

    def test_rmp_under_sudo_never_builds(self):
        """Seen red: `sudo rmp build` configured and built build/ as root; and,
        refused only where it configures, `sudo rmp test` wrote the generated
        files as root in its config stage and `sudo rmp test examples` built
        every example as root."""
        for argv in (["build"], ["build", "release"], ["run"], ["run", "sudo"], ["pack"],
                     ["test", "smoke"], ["test"], ["test", "config"], ["test", "examples"],
                     ["lint"], ["fmt"], ["web"], ["android"]):
            with self.subTest(argv=argv):
                code, calls, out, _ = self.run_cmd(argv, euid=0, env={"SUDO_USER": "omar"})
                self.assertEqual(code, 1, out)
                self.assertEqual(calls, [])
                self.assertIn("rmp is running as root through sudo, and would build as root", out)
                self.assertIn("`sudo rmp clean` removes what an earlier one left as root", out)
        # Every command but the two that write nothing of the project as root.
        self.assertEqual(set(rmp.ROOT_COMMANDS), {"help", "clean"})
        for name in rmp.COMMANDS:
            with self.subTest(command=name), tempfile.TemporaryDirectory() as tmp:
                code, calls, out, _ = self.run_cmd([name, str(Path(tmp) / "x")], euid=0,
                                                   env={"SUDO_USER": "omar"})
                if name in rmp.ROOT_COMMANDS:
                    self.assertNotIn("would build as root", out)
                else:
                    self.assertEqual((code, calls), (1, []), out)
                    self.assertIn("would build as root", out)
        # What sudo still may: clean away what root left, and read a page.
        with tempfile.TemporaryDirectory() as tmp:
            game = fake_project(Path(tmp) / "g")
            (game / "build" / "debug").mkdir(parents=True)
            code, _, out, _ = self.run_cmd(["clean"], euid=0, env={"SUDO_USER": "omar"}, cwd=game)
            self.assertEqual(code, 0, out)
            self.assertFalse((game / "build").exists())
        for argv in (["help"], ["help", "run"], ["build", "--help"]):
            with self.subTest(argv=argv):
                code, calls, out, _ = self.run_cmd(argv, euid=0, env={"SUDO_USER": "omar"})
                self.assertEqual((code, calls), (0, []), out)
        code, calls, out, _ = self.run_cmd(["example", "01_pong"], euid=0,
                                           env={"SUDO_USER": "omar"}, cwd=REPO)
        self.assertEqual(code, 1, out)
        self.assertIn("would build as root", out)
        self.assertNotIn("cmake", " ".join(" ".join(c) for c in calls))
        # Root with nobody behind it -- a container, CI -- builds; so does a
        # user who came through sudo as themselves.
        for euid, env in ((0, {"SUDO_USER": None}), (0, {"SUDO_USER": "root"}),
                          (1000, {"SUDO_USER": "omar"})):
            with self.subTest(euid=euid, env=env):
                code, calls, out, _ = self.run_cmd(["build"], euid=euid, env=env)
                self.assertEqual(code, 0, out)
                self.assertEqual(calls[0], ["cmake", "--preset", "debug-drm"])


class TerminalRestoreTest(unittest.TestCase):
    """What raylib's DRM backend does to the terminal, done to a real
    pseudo-terminal, and put back. Seen red with restore() a no-op: the
    terminal stayed with no echo, no line editing, no Ctrl+C and O_NONBLOCK."""

    def setUp(self):
        if os.name == "nt":
            self.skipTest("POSIX terminals")
        import termios
        self.termios = termios
        self.main, self.sub = os.openpty()

    def tearDown(self):
        os.close(self.main)
        os.close(self.sub)

    def break_it(self, fd):
        """InitKeyboard in rcore_drm.c: ICANON, ECHO and ISIG off, O_NONBLOCK on."""
        import fcntl
        t = self.termios
        attrs = t.tcgetattr(fd)
        attrs[3] &= ~(t.ICANON | t.ECHO | t.ISIG)
        t.tcsetattr(fd, t.TCSANOW, attrs)
        fcntl.fcntl(fd, fcntl.F_SETFL, fcntl.fcntl(fd, fcntl.F_GETFL) | os.O_NONBLOCK)

    def test_what_the_game_changed_comes_back(self):
        import fcntl
        before = (self.termios.tcgetattr(self.sub), fcntl.fcntl(self.sub, fcntl.F_GETFL))
        saved = rmp.TerminalState.save(self.sub)
        self.assertIsNotNone(saved)
        self.assertIsNone(saved.kbmode, "a pts has no keyboard mode")
        self.assertEqual(saved.restore(), [], "nothing had changed")
        self.break_it(self.sub)
        self.assertNotEqual(self.termios.tcgetattr(self.sub), before[0])
        self.assertEqual(saved.restore(), ["its settings (echo, line editing, Ctrl+C)",
                                           "its flags (O_NONBLOCK)"])
        self.assertEqual((self.termios.tcgetattr(self.sub), fcntl.fcntl(self.sub, fcntl.F_GETFL)),
                         before)

    def test_the_keyboard_mode_of_a_virtual_console(self):
        modes = iter([3, 1])  # K_UNICODE when saved, K_XLATE after the game
        set_to = []

        def ioctl(fd, request, arg=0, *rest):
            set_to.append((request, arg))
            return 0
        with unittest.mock.patch.object(rmp.TerminalState, "keyboard_mode",
                                        staticmethod(lambda fd: next(modes))):
            saved = rmp.TerminalState.save(self.sub)
            with unittest.mock.patch("fcntl.ioctl", ioctl):
                self.assertEqual(saved.restore(), ["its keyboard mode"])
        self.assertEqual(set_to, [(rmp.KDSKBMODE, 3)])
        self.assertEqual((rmp.KDGKBMODE, rmp.KDSKBMODE), (0x4B44, 0x4B45))

    def test_what_is_not_a_terminal_is_left_alone(self):
        read, write = os.pipe()
        try:
            self.assertIsNone(rmp.TerminalState.save(read))
        finally:
            os.close(read)
            os.close(write)
        self.assertIsNone(rmp.TerminalState.save(-1))

    def test_run_puts_back_what_a_crashed_game_left(self):
        """`rmp run` on a console, with a game that breaks the terminal and dies
        the way a crash does -- before raylib's atexit could put it back."""
        broke = []

        def game(ctx, argv, cwd=None, env=None, check=True, capture=False):
            argv = [str(a) for a in argv]
            if argv[-1].endswith("/demo"):
                self.break_it(self.sub)
                broke.append(argv)
                return subprocess.CompletedProcess(argv, -11, "", "")
            return subprocess.CompletedProcess(argv, 0, "demo\n", "")
        with tempfile.TemporaryDirectory() as tmp:
            game_dir = fake_project(Path(tmp) / "g")
            before = self.termios.tcgetattr(self.sub)
            original = rmp.Ctx.run
            rmp.Ctx.run = lambda self_, *a, **k: game(self_, *a, **k)
            try:
                with console(stdin=self.sub), windows(False), quiet() as out:
                    code = rmp.main(["run"], cwd=game_dir)
            finally:
                rmp.Ctx.run = original
        self.assertEqual(code, -11, "the game's own status is rmp's")
        self.assertTrue(broke)
        self.assertEqual(self.termios.tcgetattr(self.sub), before)
        self.assertIn("the game left the terminal changed -- its settings (echo, line editing, "
                      "Ctrl+C), its flags (O_NONBLOCK) -- and rmp put it back", out.getvalue())


class ConsoleInCiTest(unittest.TestCase):
    """drm-x64-run runs rmp the way somebody at a console does, on the vkms
    card, and checks that it decided DRM/KMS by itself, built build/debug-drm
    and booted it through `rmp run`'s own path. What it greps for is what rmp
    says, read from rmp here, so a sentence reworded in one place is red.
    Seen red with the step's XDG_SESSION_TYPE taken out, and with an
    RMP_DRM=1 put in (the override would hide the detection)."""

    LINUX = REPO / "tools" / "ci" / "linux.sh"
    STAGE = 'ci_stage "rmp run on a console -- chose DRM/KMS, built, booted"'

    def step(self, script: str | None = None):
        """The stage of tools/ci/linux.sh's drm_run that runs ./rmp run, and
        the drm-x64-run job that runs it."""
        jobs = load_workflow(self, "_linux.yml")["jobs"]
        job = jobs["drm-x64-run"]
        self.assertTrue(any("rmp ci linux run linux-x64-glibc-drm" in str(s.get("run", ""))
                            for s in job["steps"]), "drm-x64-run does not run drm_run")
        text = code_lines(script if script is not None else self.LINUX.read_text())
        self.assertEqual(text.count(self.STAGE), 1, "drm_run has no stage that runs ./rmp run")
        stage = text[text.index(self.STAGE):]
        stage = stage[:stage.index('echo "PASS: rmp chose DRM/KMS on a console')]
        return stage, job

    @staticmethod
    def said():
        """What rmp prints on a console with no /dev/input: the decision and
        the device check's note, from rmp itself."""
        decision = rmp.drm_line(rmp.session_of({"XDG_SESSION_TYPE": "tty"}, "Linux", None))
        with tempfile.TemporaryDirectory() as tmp, \
                unittest.mock.patch.object(rmp, "drm_resources", lambda card: True), \
                unittest.mock.patch.object(rmp, "drm_master", lambda card: True):
            note = rmp.device_access(fake_dev(Path(tmp) / "dev", events=0)).notes[0]
        return decision, note.replace(tmp + "/dev", "/dev")

    @staticmethod
    def rmp_run_command(run: str) -> str:
        """The one `docker run ... ./rmp run` command, continuation lines and all."""
        end = run.index("./rmp run")
        return run[run.rindex("docker run", 0, end):end]

    def problems(self, run: str) -> list[str]:
        decision, note = self.said()
        try:
            command = self.rmp_run_command(run)
        except ValueError:
            return ["no `docker run ... ./rmp run`"]
        flags = {
            "the build image": '"$image"',
            "the vkms card, and no other": '--device "$VKMS_CARD:/dev/dri/card0"',
            "no network": "--network none",
            "a console's session": "-e XDG_SESSION_TYPE=tty",
            "ten frames": "-e RAY_TEST_MAX_FRAMES=10",
            "sanitizers required": "-e RMP_REQUIRE_SANITIZERS=1",
        }
        found = [f"missing on the rmp container {what}: {text}" for what, text in flags.items()
                 if text not in command]
        wanted = {
            "rmp run itself": './rmp run > "$out" 2>&1 < /dev/null',
            "the decision, as rmp says it": decision.split(" and ")[0],
            "PLATFORM=DRM in CMake": "=== PLATFORM: DRM/KMS, no X11 and no Wayland ===",
            "the framework held to its sanitizers": (
                'mode=$(python3 tools/rmp.py --mode)\n  if [ "$mode" = framework ]; then\n'
                '    grep -qF "=== SANITIZERS: address, undefined ===" "$out" \\\n'),
            "the folder": '[ -x "build/debug-drm/$name" ]',
            "not the desktop's": "[ ! -e build/debug ]",
            "the cache": "PLATFORM:STRING=DRM",
            "libdrm linked": "grep -q libdrm",
            "no X11 linked": "libX11|libwayland",
            "the device check": note.split(" of the terminal")[0],
            "the card it takes": rmp.CARD_TAKEN,
            "every marker, and no mistake of the game's": 'ci_boot_check "$out"',
            "no sanitizer report": "ERROR: (Address|Leak)Sanitizer|runtime error:",
            "its status": '[ "$rc" -eq 0 ]',
        }
        found += [f"missing {what}: {text}" for what, text in wanted.items() if text not in run]
        if run.count("=== SANITIZERS:") != 1:
            found.append("the sanitizers' line is required outside the framework's branch")
        for forbidden in ("RMP_DRM", "-e DISPLAY", "WAYLAND_DISPLAY", "SSH_"):
            if forbidden in run:
                found.append(f"{forbidden} in the step: the detection is what is under test")
        return found

    def test_the_step_runs_rmp_on_a_console_and_checks_what_it_did(self):
        run, job = self.step()
        self.assertEqual(self.problems(run), [])
        self.assertGreaterEqual(job["timeout-minutes"], 30, "a sanitized debug build needs time")
        self.assertEqual(job["needs"], "drm-x64")
        self.assertIn("image=$(build_image)", shell_function(self.LINUX.read_text(), "drm_run"))

    def test_the_check_sees_what_it_is_for(self):
        run, _ = self.step()
        command = self.rmp_run_command(run)
        for broken in (run.replace("-e XDG_SESSION_TYPE=tty", ""),
                       run.replace("./rmp run", "-e RMP_DRM=1 ./rmp run"),
                       run.replace("build/debug-drm/$name", "build/debug/$name"),
                       run.replace("there is no /dev/input/event*", "no input"),
                       run.replace(rmp.CARD_TAKEN, "a card"),
                       run.replace('--device "$VKMS_CARD:/dev/dri/card0"', ""),
                       run.replace('--device "$VKMS_CARD:/dev/dri/card0"', "--device /dev/dri"),
                       run.replace(command, command.replace("--network none ", "")),
                       run.replace('if [ "$mode" = framework ]; then', "if true; then"),
                       run.replace('ci_boot_check "$out"', "true"),
                       run.replace("=== PLATFORM:", "=== SANITIZERS: address, undefined ===\n"
                                   "=== PLATFORM:")):
            with self.subTest():
                self.assertNotEqual(broken, run, "the mutation did not apply")
                self.assertNotEqual(self.problems(broken), [])

    def play(self, framework: bool, sanitized: bool, reports="0") -> subprocess.CompletedProcess:
        """`rmp ci linux run linux-x64-glibc-drm`, all of it, in a project of
        its own: sudo, modprobe and the vkms finder stand-ins, and a docker
        that boots the archive on the card, fails it with none, and prints for
        `./rmp run` what it would -- the framework's output, or a game's, with
        or without the sanitizers, and the count of the game's mistakes the
        framework reported ("": no count)."""
        decision, note = self.said()
        tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, tmp)
        project = fake_project(tmp / "p", framework=framework)
        shutil.copytree(REPO / "tools" / "ci", project / "tools" / "ci")
        (project / "thirdparty").mkdir()
        (project / "thirdparty" / "FROZEN_VERSIONS.md").write_text("build_image_digest sha256:1\n")
        build = project / "build" / "debug-drm"
        build.mkdir(parents=True)
        (build / "demo").write_text("")
        (build / "demo").chmod(0o755)
        (build / "CMakeCache.txt").write_text("PLATFORM:STRING=DRM\n")
        artifact = project / "build" / "ci" / "linux-x64-glibc-drm"
        artifact.mkdir(parents=True)
        (artifact / "linux-x64-glibc-drm-build.zip").write_text("zip")
        out = tmp / "out.txt"
        boot = ("RAY_TEST_BOOT_OK assets_failed=0 frames=10\nRAY_TEST_RENDER_OK pixels=1\n"
                "RAY_TEST_DONE_FRAMES 10\nINFO: RAY_TEST_STACK_OK used=9000 limit=262144\n"
                + ("" if reports is None else f"INFO: RAY_TEST_REPORTS={reports}\n"))
        out.write_text("\n".join([
            f"  console  {decision}",
            "-- === PLATFORM: DRM/KMS, no X11 and no Wayland ===",
            *(["-- === SANITIZERS: address, undefined ==="] if sanitized else []),
            f"  screen   the game draws on /dev/dri/card0, {rmp.CARD_TAKEN}",
            f"  note     {note}", ""]) + boot)
        (tmp / "boot.txt").write_text(boot)
        stubs = tmp / "bin"
        stubs.mkdir()
        programs = {
            "docker": f"""case "$*" in
  pull*|*"--entrypoint ls"*) exit 0 ;;
  *"--entrypoint ldd"*) echo "libdrm.so.2 => /usr/lib/libdrm.so.2"; exit 0 ;;
  *"./rmp run"*) cat "{out}"; exit 0 ;;
  *--device*) cat "{tmp / 'boot.txt'}"; exit 0 ;;
  *) echo "RAY_TEST_BOOT_FAIL no window"; exit 1 ;;
esac""",
            "sudo": 'exec "$@"', "modinfo": "exit 0", "modprobe": "exit 0", "ls": "exit 0",
            "unzip": 'mkdir -p "$4" && : > "$4/demo"',
            "python3": f"""case "$1 $2" in
  "tools/configure.py --print-name") echo demo ;;
  "tools/rmp.py --mode") echo {"framework" if framework else "game"} ;;
  "tools/vkms_display.py --github-env") echo "VKMS_CARD=/dev/dri/card1" >> "$3" ;;
esac""",
        }
        for name, body in programs.items():
            (stubs / name).write_text(f"#!/bin/sh\n{body}\n")
            (stubs / name).chmod(0o755)
        env = {k: v for k, v in os.environ.items() if k not in ("GITHUB_ACTIONS", "GITLAB_CI")}
        return subprocess.run(["bash", "tools/ci/linux.sh", "run", "linux-x64-glibc-drm"],
                              cwd=project, capture_output=True, text=True,
                              stdin=subprocess.DEVNULL,
                              env={**env, "PATH": f"{stubs}:{os.environ['PATH']}"}, timeout=60)

    def test_a_game_passes_and_the_framework_is_held_to_its_sanitizers(self):
        """The step runs in every game that ships linux-x64-glibc-drm, and a
        game's [dev] sanitize is []. Seen red with the sanitizers' line
        required of every project: a game's release would have failed here."""
        if os.name == "nt":
            self.skipTest("bash")
        for framework, sanitized, passes in ((True, True, True), (False, False, True),
                                             (False, True, True), (True, False, False)):
            with self.subTest(framework=framework, sanitized=sanitized):
                got = self.play(framework, sanitized)
                said = got.stdout + got.stderr
                self.assertEqual(got.returncode == 0, passes, said)
                if passes:
                    self.assertIn("PASS: rmp chose DRM/KMS on a console", got.stdout)
                else:
                    self.assertIn("FAIL: the framework's debug build was not sanitized",
                                  got.stdout)

    def test_a_mistake_of_the_games_fails_it(self):
        """RAY_TEST_REPORTS=0, as `rmp test`'s smoke step requires: a count
        that is not 0, or none at all, fails the game. Seen red: the step passed both."""
        if os.name == "nt":
            self.skipTest("bash")
        for reports, passes in (("0", True), ("1", False), ("10", False), ("", False)):
            with self.subTest(reports=reports):
                got = self.play(True, True, reports=reports)
                self.assertEqual(got.returncode == 0, passes, got.stdout + got.stderr)
                if not passes:
                    self.assertIn("FAIL: the framework reported a mistake in the game",
                                  got.stdout)


def shell_function(text: str, name: str) -> str:
    """The body of `name() {` ... `}` at the left margin of a shell script."""
    m = re.search(rf"(?ms)^{re.escape(name)}\(\) \{{\n(.*?)^\}}$", text)
    return m.group(1) if m else ""


if __name__ == "__main__":
    unittest.main()
