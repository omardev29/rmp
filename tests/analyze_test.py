#!/usr/bin/env python3
"""tools/analyze.py, clang-tidy's half of `rmp analyze`: whose code it
reads, what it makes of what clang-tidy says, and every way it can have read nothing. The
last class plants mistakes in a small game and runs the clang-tidy that is here.

    python3 -m unittest discover -s tests -p analyze_test.py
"""

import contextlib
import importlib.util
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock

REPO = Path(__file__).resolve().parent.parent


def load():
    spec = importlib.util.spec_from_file_location("tools.analyze", REPO / "tools" / "analyze.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules["tools.analyze"] = module
    spec.loader.exec_module(module)
    return module


analyze = load()


class WhoseCodeTest(unittest.TestCase):
    def test_the_players_and_nobody_elses(self):
        for path, theirs in (("src/main.cpp", True), ("src/scenes/menu.h", True),
                             ("include/enemy.h", True), ("tests/game/enemy_test.cpp", True),
                             ("src/rmp/app/app.cpp", False), ("include/rmp/object.h", False),
                             ("thirdparty/raylib/src/raylib.h", False), ("tests/smoke_test.h", False),
                             ("build/debug/x.cpp", False), ("/usr/include/math.h", False),
                             ("src/rmpish.cpp", True), ("main.cpp", False)):
            with self.subTest(path=path):
                self.assertEqual(analyze.is_the_games(path), theirs)

    def test_cppcheck_asks_the_same_question(self):
        """One answer for both halves: tools/cppcheck_check.sh imports it."""
        script = (REPO / "tools" / "cppcheck_check.sh").read_text()
        self.assertIn("from analyze import is_the_games", script)


class CommandsTest(unittest.TestCase):
    def of(self, *entries):
        full = [{"directory": str(REPO / "build" / "lint"), **e} for e in entries]
        return analyze.commands(json.dumps(full))

    def test_a_file_is_read_once_with_the_first_command_it_has(self):
        """src/ is in the game and in its tests: two commands, and one reading."""
        got = self.of({"file": str(REPO / "src/main.cpp"), "command": "c++ -DGAME -c main.cpp"},
                      {"file": str(REPO / "src/main.cpp"), "command": "c++ -DTESTS -c main.cpp"},
                      {"file": str(REPO / "src/rmp/app/app.cpp"), "command": "c++ -c app.cpp"},
                      {"file": str(REPO / "thirdparty/clay/clay.c"), "command": "cc -c clay.c"},
                      {"file": "../../tests/game/a_test.cpp", "arguments": ["c++", "-c", "a_test.cpp"]})
        self.assertEqual(list(got), ["src/main.cpp", "tests/game/a_test.cpp"])
        self.assertEqual(got["src/main.cpp"]["arguments"], ["c++", "-DGAME", "-c", "main.cpp"])

    def test_what_only_gcc_or_a_linker_knows_is_left_out(self):
        got = self.of({"file": str(REPO / "src/main.cpp"), "command":
                       'g++ -fno-fat-lto-objects -flto=auto -fmodules-ts -Werror=return-type -Werror '
                       '-DNAME="my game" -Wall -c main.cpp'})
        self.assertEqual(got["src/main.cpp"]["arguments"],
                         ["g++", "-DNAME=my game", "-Wall", "-c", "main.cpp"])

    def test_the_editor_reads_them_with_the_same_flags(self):
        """.clangd reads the same commands, with the same flags taken out and put in: what
        it was told once about gcc and Visual Studio is not to be found out again here."""
        text = (REPO / ".clangd").read_text()
        added, removed = re.search(r"  Add:\n(.*?)\n  Remove:\n(.*?)\nDiagnostics:", text, re.S).groups()
        for flag in re.findall(r'- "([^"]+)"', removed):
            with self.subTest(flag=flag):
                self.assertTrue(flag.rstrip("*").startswith(analyze.NOT_CLANGS), flag)
        self.assertEqual(re.findall(r'- "([^"]+)"', added),
                         [*sorted(analyze.FOR_CLANG, key=lambda f: f.startswith("-W")),
                          *analyze.lifetime_flags(23)])


class FindingsTest(unittest.TestCase):
    def test_a_finding_is_whole_and_the_frameworks_are_not_the_games(self):
        found, unread = analyze.findings(textwrap.dedent(f"""\
            {REPO}/src/enemy.cpp:12:5: warning: a null pointer [clang-analyzer-core.NullDereference]
               12 |     return enemy->hp;
                  |            ^
            {REPO}/src/enemy.cpp:20:3: note: Calling 'hurt'
               20 |   hurt(nullptr);
            {REPO}/include/rmp/object.h:7:1: warning: not yours [misc-const-correctness]
                7 | what the framework wrote
            {REPO}/include/rmp/object.h:9:1: note: nor is this
            {REPO}/build/../include/bag.h:3:9: warning: a macro [cppcoreguidelines-macro-usage]
            """))
        self.assertEqual(unread, [])
        self.assertEqual([f.key for f in found],
                         [("src/enemy.cpp", 12, 5, "clang-analyzer-core.NullDereference"),
                          ("include/bag.h", 3, 9, "cppcoreguidelines-macro-usage")])
        self.assertEqual(found[0].lines[0],
                         "src/enemy.cpp:12:5: a null pointer [clang-analyzer-core.NullDereference]")
        self.assertIn("src/enemy.cpp:20:3: note: Calling 'hurt'", found[0].lines)
        self.assertEqual(len(found[0].lines), 5)
        self.assertEqual(len(found[1].lines), 1)

    def test_an_error_anywhere_is_a_file_nobody_read(self):
        """A clang older than the C++ library here: the error is in a system header."""
        found, unread = analyze.findings(
            "/usr/include/c++/16/bits/x.h:9:2: error: no such builtin [clang-diagnostic-error]\n"
            f"{REPO}/src/a.cpp:1:10: fatal error: 'gone.h' file not found\n")
        self.assertEqual(found, [])
        self.assertEqual(unread, ["/usr/include/c++/16/bits/x.h:9:2: no such builtin",
                                  "src/a.cpp:1:10: 'gone.h' file not found"])


class Game(unittest.TestCase):
    """A game of one source and one header, with stand-ins for cmake and clang-tidy."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="rmp-analyze-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        for folder in ("src/rmp", "include/rmp", "tests/game", "build/lint", "bin"):
            (self.root / folder).mkdir(parents=True)
        shutil.copy(REPO / "tools" / "game.clang-tidy", self.root / ".clang-tidy")
        self.database("src/main.cpp")
        for name, value in (("REPO", self.root),
                            ("DATABASE", self.root / "build/lint/compile_commands.json")):
            patch = mock.patch.object(analyze, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.stand_in("cmake", "exit 0")

    def database(self, *files):
        flags = f"-std=c++20 -I{self.root}/include"
        (self.root / "build/lint/compile_commands.json").write_text(json.dumps(
            [{"directory": str(self.root), "file": str(self.root / f),
              "command": f"clang++ {flags} -c {self.root / f}"} for f in files]))

    def stand_in(self, name, script):
        path = self.root / "bin" / name
        path.write_text(f"#!/bin/bash\n{script}\n")
        path.chmod(0o755)

    def tidy_says(self, script):
        self.stand_in("clang-tidy", 'printf "%s\\n" "$*" >> "$0.asked"\n'
                      'case "$1" in\n'
                      '  --version) echo "LLVM version 23.1.8"; exit 0 ;;\n'
                      '  --list-checks) printf "Enabled checks:\\n    bugprone-x\\n'
                      '    clang-analyzer-core.Null\\n    clang-analyzer-unix.Malloc\\n"; exit 0 ;;\n'
                      f"esac\n{script}")

    def run_it(self, *argv, path=None, **env):
        out = io.StringIO()
        where = path or f"{self.root / 'bin'}{os.pathsep}{os.environ['PATH']}"
        # CI's own RMP_REQUIRE_CLANG_TIDY is not this run's, unless it is what is asked about.
        env = {"PATH": where, "RMP_REQUIRE_CLANG_TIDY": "", **env}
        with mock.patch.dict(os.environ, env), contextlib.redirect_stdout(out):
            code = analyze.main(list(argv or ("tidy",)))
        return code, out.getvalue()

    def asked(self):
        return (self.root / "bin" / "clang-tidy.asked").read_text().splitlines()[-1]


class VerdictTest(Game):
    def test_nothing_found(self):
        self.tidy_says("exit 0")
        code, out = self.run_it()
        self.assertEqual(code, 0, out)
        self.assertIn("read  1 file(s) of your game, and its headers, with clang-tidy 23.1.8", out)
        self.assertIn("ok    nothing found", out)
        asked = self.asked()
        self.assertIn(f"-p {self.root}/build/lint/analyze", asked)
        self.assertIn("--extra-arg=-Wlifetime-safety", asked)
        self.assertNotIn("--checks", asked)
        self.assertTrue(asked.endswith(f"{self.root}/src/main.cpp"), asked)

    def test_a_finding_fails_and_is_said_once(self):
        """A header two files include is read twice, and its finding is one."""
        self.database("src/main.cpp", "src/enemy.cpp")
        self.tidy_says(f'echo "{self.root}/include/bag.h:3:9: warning: a macro [a-check]"')
        code, out = self.run_it()
        self.assertEqual(code, 1, out)
        self.assertEqual(out.count("include/bag.h:3:9: a macro [a-check]"), 1, out)
        self.assertIn("1 finding(s) in 1 file(s)", out)
        self.assertIn("// NOLINT(the-check): why", out)

    def test_a_file_it_could_not_read_fails(self):
        for script, said in ((f'echo "{self.root}/src/main.cpp:1:10: error: no such file '
                              '[clang-diagnostic-error]"; exit 1', "src/main.cpp:1:10: no such file"),
                             ('echo "it died" >&2; exit 139', "it died")):
            with self.subTest(said=said):
                self.tidy_says(script)
                code, out = self.run_it()
                self.assertEqual(code, 1, out)
                self.assertIn("FAIL  clang-tidy could not read src/main.cpp:", out)
                self.assertIn(said, out)
                self.assertNotIn("nothing found", out)

    def test_the_analyzer_alone(self):
        """The checks .clang-tidy has on, and no other: one it takes out stays out."""
        self.tidy_says("exit 0")
        self.assertEqual(self.run_it("csa")[0], 0)
        self.assertIn("--checks=-*,clang-analyzer-core.Null,clang-analyzer-unix.Malloc", self.asked())
        self.stand_in("clang-tidy", 'echo "    bugprone-x"')
        code, out = self.run_it("csa")
        self.assertEqual(code, 0, out)
        self.assertIn("skip  .clang-tidy has every check of clang's static analyzer off", out)

    def test_no_clang_tidy_here(self):
        only = str(self.root / "bin")
        code, out = self.run_it(path=only)
        self.assertEqual(code, 0, out)
        self.assertIn("skip  clang-tidy is not installed", out)
        code, out = self.run_it(path=only, RMP_REQUIRE_CLANG_TIDY="1")
        self.assertEqual(code, 1, out)

    def test_nothing_to_read_is_not_a_pass(self):
        self.tidy_says("exit 0")
        self.database("src/rmp/app.cpp", "thirdparty/x.c")
        code, out = self.run_it()
        self.assertEqual(code, 1, out)
        self.assertIn("none of the files the game compiles is in src/ or tests/game/", out)
        # A dash in Windows' own code page, which is no UTF-8.
        self.stand_in("cmake", 'printf "game \\227 "; echo "CMake Error: no such preset"; exit 1')
        code, out = self.run_it()
        self.assertEqual(code, 1, out)
        self.assertIn("no such preset", out)

    def test_what_it_takes(self):
        for argv in (("all",), ("tidy", "csa"), ("fix",)):
            with self.subTest(argv=argv):
                self.assertEqual(self.run_it(*argv)[0], 2)


class ChecksTest(unittest.TestCase):
    """A game is asked for what the framework asks of itself, but how it names things and
    the framework's own rules."""

    @staticmethod
    def checks(path):
        text = (REPO / path).read_text()
        listed = re.search(r"^Checks: >\n(.*?)\n(?=\S)", text, re.M | re.S)[1]
        return [c.strip() for c in listed.replace("\n", " ").split(",") if c.strip()]

    def test_every_family_of_the_frameworks_but_two(self):
        ours, theirs = self.checks(".clang-tidy"), self.checks("tools/game.clang-tidy")
        self.assertGreater(len(ours), 40)
        self.assertEqual(set(ours) - set(theirs), {"custom-*"})
        self.assertEqual(set(theirs) - set(ours), {"-readability-identifier-naming"})
        self.assertEqual(theirs[0], "-*")
        self.assertEqual(len(theirs), len(set(theirs)))

    def test_the_game_gets_it_under_its_own_name(self):
        rmp = (REPO / "tools" / "rmp.py").read_text()
        self.assertIn('"tools/game.clang-tidy": ".clang-tidy"', rmp)


@unittest.skipIf(shutil.which("clang-tidy") is None and os.environ.get("RMP_REQUIRE_CLANG_TIDY") != "1",
                 "no clang-tidy")
class RealClangTidyTest(Game):
    """Mistakes a player makes, read by the clang-tidy on PATH with a game's .clang-tidy."""

    MISTAKES = textwrap.dedent("""\
        #include "bag.h"
        #include <string>
        #include <utility>

        static int hurt(const int *hp) {
            if (hp == nullptr) { std::puts("nobody"); }
            return *hp;
        }
        int nobody() { return hurt(nullptr); }

        std::string steal(std::string bag) {
            const std::string mine = std::move(bag);
            return bag + mine;
        }
        """)

    def setUp(self):
        super().setUp()
        (self.root / "include" / "bag.h").write_text("#pragma once\n#include <cstdio>\n#define SLOTS 3\n")
        (self.root / "include" / "rmp" / "theirs.h").write_text("#pragma once\n#define THEIRS 3\n")

    def read(self, text, *argv):
        (self.root / "src" / "main.cpp").write_text(text)
        return self.run_it(*argv)

    def test_each_mistake_is_found_where_it_is(self):
        code, out = self.read('#include "rmp/theirs.h"\n' + self.MISTAKES)
        self.assertEqual(code, 1, out)
        for where, check in (("src/main.cpp:8:", "clang-analyzer-core.NullDereference"),
                             ("src/main.cpp:14:", "bugprone-use-after-move"),
                             ("include/bag.h:3:", "cppcoreguidelines-macro-usage")):
            with self.subTest(check=check):
                self.assertRegex(out, rf"(?m)^{re.escape(where)}\d+: .*\[{re.escape(check)}")
        self.assertIn("note: Passing null pointer value via 1st parameter 'hp'", out)
        self.assertNotIn("THEIRS", out)

    def test_the_analyzer_alone_says_its_own(self):
        code, out = self.read(self.MISTAKES, "csa")
        self.assertEqual(code, 1, out)
        self.assertIn("[clang-analyzer-core.NullDereference]", out)
        self.assertNotIn("bugprone", out)

    def test_code_with_nothing_wrong_and_a_line_that_says_why(self):
        (self.root / "include" / "bag.h").write_text(
            "#pragma once\n// NOLINTNEXTLINE(cppcoreguidelines-macro-usage): the preprocessor reads it\n"
            "#define SLOTS 3\n")
        code, out = self.read('#include "bag.h"\n#include "rmp/theirs.h"\n\n'
                              "int badlyNamed(int speedOfIt) { return speedOfIt * SLOTS; }\n")
        self.assertEqual(code, 0, out)
        self.assertIn("ok    nothing found", out)


if __name__ == "__main__":
    unittest.main()
