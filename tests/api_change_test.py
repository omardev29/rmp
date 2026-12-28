"""tools/public_api.py, the list of everything a game can name, and tools/api_change.py, which
says what a pull request does to it: untouched, inside, extended or CHANGED.

Run with:  python3 -m unittest discover -s tests -p api_change_test.py

Against headers of a few lines read by clang, scratch repositories of a real git, and a
stand-in GitHub on this machine that keeps the comments it is sent.
"""

from __future__ import annotations

import contextlib
import http.server
import importlib
import importlib.util
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import threading
import unittest
import unittest.mock
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOOLS = REPO / "tools"
CI = REPO / ".github" / "workflows" / "ci.yml"
TEMPLATE = REPO / ".github" / "pull_request_template.md"
IN_BUILD_IMAGE = Path("/etc/rmp-image-build.json").is_file()
FRAMEWORK_GATE = "needs.config.outputs.framework == 'true'"


def load_tool(name: str):
    """tools/<name>.py as `tools.<name>`, the name mutmut gives it."""
    spec = importlib.util.spec_from_file_location(f"tools.{name}", TOOLS / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


api = load_tool("api_change")
public_api = api.public_api
Entry = public_api.Entry

# A git that reads nobody's configuration: a global commit.gpgsign would make
# every commit here ask for a key.
GIT_ENV = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t",
           "GIT_COMMITTER_EMAIL": "t@t", "GIT_CONFIG_GLOBAL": os.devnull,
           "GIT_CONFIG_NOSYSTEM": "1"}

CONFIGURE = 'DEFAULTS: dict = {"window": {"title": "x", "fps": 0}, "ios": {"settings": {}}}\n'

HEADER = """#pragma once
#include <string_view>
#define RMP_PLAY(NAME) rmp::play(NAME)
#define RMP_IOS_FUNCS(A) A
namespace rmp {
enum class Align { LEFT, RIGHT = 4 };
// A comment, and; punctuation {
struct Options {
    float width = 0, height = 1.5f;  // two of them
    std::string_view title{ "a;b" };
    struct { int inside = 0; } ours;
};
class Scene {
public:
    explicit Scene(int size) : _size(size) {}
    virtual ~Scene() = default;
    [[nodiscard]] int size() const { return _size; }
    operator bool() const { return true; }
protected:
    virtual void _ready() {}
private:
    int _size;
    void secret();
};
namespace detail { void hidden(); struct Slot {}; }
void play(std::string_view name,
          const Options &options = {});  // how
template <class T> T &spawn(T value) { static T kept = value; return kept; }
inline constexpr int LIMIT = 64;
using Kind = Align;
}
"""

LISTED = """rmp/a.h: type rmp::Align: enum class Align
rmp/a.h: value rmp::Align::LEFT: LEFT -> 0
rmp/a.h: value rmp::Align::RIGHT: RIGHT = 4 -> 4
rmp/a.h: type rmp::Options: struct Options
rmp/a.h: field rmp::Options::width: float width = 0, height = 1.5f
rmp/a.h: field rmp::Options::height: float width = 0, height = 1.5f
rmp/a.h: field rmp::Options::title: std::string_view title{ "a;b" }
rmp/a.h: type rmp::Scene: class Scene
rmp/a.h: function rmp::Scene::Scene: explicit Scene(int size)
rmp/a.h: function rmp::Scene::~Scene: virtual ~Scene() = default
rmp/a.h: function rmp::Scene::size: [[nodiscard]] int size() const
rmp/a.h: function rmp::Scene::operator bool: operator bool() const
rmp/a.h: function rmp::Scene::_ready: virtual void _ready()
rmp/a.h: function rmp::play: void play(std::string_view name, const Options &options = {})
rmp/a.h: function rmp::spawn: template <class T> T &spawn(T value)
rmp/a.h: variable rmp::LIMIT: inline constexpr int LIMIT = 64
rmp/a.h: alias rmp::Kind: using Kind = Align
rmp/a.h: macro RMP_PLAY: RMP_PLAY(NAME)
rmp.toml: key [ios.settings]: {}
rmp.toml: key [window.fps]: 0
rmp.toml: key [window.title]: "x"
"""


def said(call, *arguments) -> tuple[object, str]:
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        value = call(*arguments)
    return value, out.getvalue()


class Fixture(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        patch = unittest.mock.patch.dict(os.environ, GIT_ENV)
        patch.start()
        self.addCleanup(patch.stop)

    def write(self, files: dict) -> None:
        for name, text in files.items():
            path = self.root / name
            if text is None:
                path.unlink()
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")

    def git(self, *argv: str) -> str:
        return subprocess.run(["git", *argv], cwd=self.root, check=True, capture_output=True,
                              text=True).stdout.strip()

    def commit(self, files: dict) -> None:
        self.write(files)
        self.git("add", "-A")
        self.git("commit", "-q", "--allow-empty", "-m", "x")

    def needs_clang(self) -> str:
        cxx = public_api.clang()
        if cxx is None:
            self.assertFalse(IN_BUILD_IMAGE, "no clang++ in the build image")
            self.skipTest("no clang++")
        return cxx


class PublicApiTest(Fixture):
    def read(self, header: str = HEADER, configure: str = CONFIGURE) -> list[str]:
        cxx = self.needs_clang()
        self.write({"include/rmp/a.h": header, "tools/configure.py": configure})
        return [str(entry) for entry in public_api.read(self.root, cxx)]

    def test_what_a_game_can_name_and_nothing_else(self):
        self.assertEqual("\n".join(self.read()) + "\n", LISTED)

    def test_a_comment_a_body_and_a_line_break_are_not_the_api(self):
        same = HEADER.replace("// how", "// what it does").replace("return _size;", "return 1 + _size;")
        same = same.replace("name,\n          const", "name, const").replace("void secret();", "")
        self.assertNotEqual(same, HEADER)
        self.assertEqual(self.read(same), LISTED.splitlines())

    def test_one_letter_of_anything_is(self):
        for old, new in (("string_view name,", "string_view names,"), ("options = {}", "options"),
                         ("LIMIT = 64", "LIMIT = 65"), ("height = 1.5f", "height = 1.6f"),
                         ("[[nodiscard]] ", ""), ("size() const", "size()"), ("RIGHT = 4", "RIGHT = 5"),
                         ("RMP_PLAY(NAME) ", "RMP_PLAY(N) "), ("explicit ", ""),
                         ("virtual void _ready", "void _ready"), ("class T> T &", "class T> T ")):
            with self.subTest(old=old):
                self.assertIn(old, HEADER)
                self.assertNotEqual(self.read(HEADER.replace(old, new)), LISTED.splitlines())
        self.assertNotEqual(self.read(configure=CONFIGURE.replace('"fps": 0', '"fps": 60')),
                            LISTED.splitlines())

    def test_it_reads_back_what_it_writes(self):
        entries = public_api.parse(public_api.written(public_api.parse(LISTED)))
        self.assertEqual("".join(f"{entry}\n" for entry in entries), LISTED)
        with self.assertRaisesRegex(api.Unsure, "public_api.txt:2 is not"):
            public_api.parse("# x\nnonsense\n")

    def test_a_header_clang_cannot_read_is_never_a_shorter_list(self):
        with self.assertRaisesRegex(api.Unsure, "could not read the public headers"):
            self.read(HEADER + "nonsense\n")

    def test_a_list_that_is_behind_fails_and_says_how_to_write_it(self):
        cxx = self.needs_clang()
        self.write({"include/rmp/a.h": HEADER, "tools/configure.py": CONFIGURE,
                    "tools/public_api.txt": public_api.HEAD + LISTED.replace("name,", "nam,")})
        with unittest.mock.patch.object(public_api, "REPO", self.root), \
                unittest.mock.patch.object(public_api, "INCLUDES", ["include"]), \
                unittest.mock.patch.object(public_api, "write_the_config", lambda: None), \
                unittest.mock.patch.object(public_api, "clang", lambda: cxx):
            code, out = said(public_api.main, [])
            self.assertEqual(code, 1, out)
            self.assertIn("- rmp/a.h: function rmp::play: void play(std::string_view nam,", out)
            self.assertIn("+ rmp/a.h: function rmp::play: void play(std::string_view name,", out)
            self.assertIn("rmp test api-update", out)
            self.assertEqual(said(public_api.main, ["update"])[0], 0)
            code, out = said(public_api.main, [])
            self.assertEqual((code, out), (0, "  ok    tools/public_api.txt: 21 things a game can name\n"))

    def test_with_no_clang_it_skips_here_and_fails_where_it_must_read(self):
        with unittest.mock.patch.object(public_api, "clang", lambda: None):
            with unittest.mock.patch.dict(os.environ, {"RMP_REQUIRE_CLANG": "0"}):
                self.assertEqual(said(public_api.main, [])[0], 0)
                self.assertEqual(said(public_api.main, ["update"])[0], 1)
            with unittest.mock.patch.dict(os.environ, {"RMP_REQUIRE_CLANG": "1"}):
                self.assertEqual(said(public_api.main, [])[0], 1)

    def test_what_defaults_cannot_say_is_never_a_pass(self):
        for source, words in (("x = 1\n", "assigns no DEFAULTS"), ("DEFAULTS = [1]\n", "not a table"),
                              ("DEFAULTS = {f(): 1}\n", "not a literal"), ("DEFAULTS = {\n", "does not parse")):
            with self.subTest(source=source), self.assertRaisesRegex(api.Unsure, words):
                public_api.defaults_of(source, "configure.py")


class CompareTest(unittest.TestCase):
    def compare(self, old: str, new: str) -> tuple[str, str]:
        changed, added = api.compare(public_api.parse(LISTED.replace(old, "", 1) if new is None
                                                      else LISTED),
                                     public_api.parse(LISTED if new is None
                                                      else LISTED.replace(old, new, 1)))
        return "\n".join(changed), "\n".join(added)

    PLAY = "rmp/a.h: function rmp::play: void play(std::string_view name, const Options &options = {})\n"

    def test_the_same_is_nothing(self):
        self.assertEqual(self.compare("x", "x"), ("", ""))

    def test_a_letter_is_a_change_with_what_it_was_and_what_it_is(self):
        changed, added = self.compare("view name,", "view nam,")
        self.assertEqual(changed, "function rmp::play\n"
                         "  was  rmp/a.h: void play(std::string_view name, const Options &options = {})\n"
                         "  is   rmp/a.h: void play(std::string_view nam, const Options &options = {})")
        self.assertEqual(added, "")

    def test_what_is_gone_and_what_is_new(self):
        self.assertIn("function rmp::play\n  gone rmp/a.h: void play(", self.compare(self.PLAY, "")[0])
        changed, added = self.compare(self.PLAY, None)
        self.assertEqual(changed, "")
        self.assertIn("function rmp::play\n  rmp/a.h: void play(", added)

    def test_an_overload_beside_the_old_one_extends(self):
        changed, added = self.compare(self.PLAY, self.PLAY + "rmp/a.h: function rmp::play: void play()\n")
        self.assertEqual((changed, added), ("", "function rmp::play\n  rmp/a.h: void play()"))

    def test_a_default_another_header_and_a_key(self):
        for old, new in (("[window.fps]: 0", "[window.fps]: 60"), ("rmp/a.h: function rmp::play", "rmp/b.h: function rmp::play")):
            with self.subTest(old=old):
                changed, added = self.compare(old, new)
                self.assertIn("  was  ", changed)
                self.assertEqual(added, "")

    def test_a_field_more_extends_and_another_order_changes(self):
        title = 'rmp/a.h: field rmp::Options::title: std::string_view title{ "a;b" }\n'
        first = "rmp/a.h: field rmp::Options::width: float width = 0, height = 1.5f\n"
        self.assertEqual(self.compare(title, "rmp/a.h: field rmp::Options::x: int x\n" + title)[0], "")
        changed, added = api.compare(public_api.parse(LISTED), public_api.parse(
            LISTED.replace(title, "").replace(first, title + first)))
        self.assertEqual(added, [])
        self.assertEqual(len(changed), 1)
        self.assertIn("  was  width, height, title\n  is   title, width, height", changed[0])

    def test_a_function_every_scene_now_has_to_write_changes(self):
        line = "rmp/a.h: function rmp::Scene::_more: virtual void _more() = 0\n"
        self.assertIn("has to write it", self.compare(self.PLAY, self.PLAY + line)[0])
        self.assertEqual(self.compare(self.PLAY, self.PLAY + line.replace(" = 0", ""))[0], "")


class EnumNumbersTest(Fixture):
    """The number of each value of an enum, which a save or a packet may hold: a value put in
    front of others moved theirs, not a letter of them had changed, and it was "extended"."""

    STRETCH = "NONE, LETTERBOX, EXPAND"

    def setUp(self):
        super().setUp()
        self.needs_clang()

    def read(self, values: str, before: str = "", kind: str = "enum class Stretch") -> list:
        path = self.root / "include/rmp/a.h"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(f"#pragma once\nnamespace rmp {{\n{before}\n{kind} {{ {values} }};\n}}\n")
        (self.root / "tools").mkdir(exist_ok=True)
        (self.root / "tools/configure.py").write_text(CONFIGURE)
        return public_api.read(self.root, public_api.clang())

    def numbers(self, values: str, *more) -> dict[str, int]:
        return {e.name.rpartition("::")[2]: int(e.text.rpartition(" -> ")[2])
                for e in self.read(values, *more) if e.kind == "value"}

    def compare(self, old: str, new: str, was: str = "", now: str = "") -> tuple[list, list]:
        return api.compare(self.read(old, was), self.read(new, now))

    def test_one_put_between_two_changes_every_one_after_it(self):
        changed, added = self.compare(self.STRETCH, "NONE, FIT, LETTERBOX, EXPAND")
        self.assertEqual(changed, [
            f"value rmp::Stretch::{name}\n  was  rmp/a.h: {name} -> {was}\n  is   rmp/a.h: {name} -> {was + 1}"
            for name, was in (("LETTERBOX", 1), ("EXPAND", 2))])
        self.assertEqual(added, ["value rmp::Stretch::FIT\n  rmp/a.h: FIT -> 1"])

    def test_where_a_new_one_goes(self):
        for new, moved in ((f"FIT, {self.STRETCH}", ["NONE", "LETTERBOX", "EXPAND"]),
                           ("NONE, LETTERBOX, FIT, EXPAND", ["EXPAND"]),
                           (f"{self.STRETCH}, FIT", []),
                           ("NONE, FIT = 9, LETTERBOX = 1, EXPAND", ["LETTERBOX"]),
                           ("NONE, FIT = 0, LETTERBOX, EXPAND", [])):
            with self.subTest(new=new):
                changed, added = self.compare(self.STRETCH, new)
                self.assertEqual([c.splitlines()[0].rpartition("::")[2] for c in changed], moved)
                self.assertEqual(len(added), 1)

    def test_one_taken_out_moves_the_rest_too(self):
        changed, added = self.compare(self.STRETCH, "NONE, EXPAND")
        self.assertEqual(added, [])
        self.assertEqual([c.splitlines()[0] for c in changed],
                         ["value rmp::Stretch::LETTERBOX", "value rmp::Stretch::EXPAND"])
        self.assertIn("  gone rmp/a.h: LETTERBOX -> 1", changed[0])
        self.assertIn("  is   rmp/a.h: EXPAND -> 1", changed[1])

    def test_two_that_change_places(self):
        changed, added = self.compare(self.STRETCH, "NONE, EXPAND, LETTERBOX")
        self.assertEqual((len(changed), added), (2, []))
        # With their numbers written, the order says nothing to anybody.
        self.assertEqual(self.compare("A = 1, B = 2", "B = 2, A = 1"), ([], []))

    def test_a_number_that_comes_from_somewhere_else(self):
        """Not a letter of the enum moves, and its numbers do."""
        for was, now in (("constexpr int FIRST = 1;", "constexpr int FIRST = 2;"),
                         ("namespace detail { enum Kind { X, Y }; }\nconstexpr int FIRST = detail::Y;",
                          "namespace detail { enum Kind { X, Z, Y }; }\nconstexpr int FIRST = detail::Y;")):
            with self.subTest(now=now):
                changed, _ = self.compare("A = FIRST, B", "A = FIRST, B", was, now)
                values = [c.splitlines()[0] for c in changed if c.startswith("value")]
                self.assertEqual(values, ["value rmp::Stretch::A", "value rmp::Stretch::B"])

    def test_every_way_of_writing_a_number(self):
        for values, more, numbers in (
                ("A, B = 7, C, D = B + 1, E = -5, F", (), {"A": 0, "B": 7, "C": 8, "D": 8, "E": -5, "F": -4}),
                ("A = 'a', B", ("", "enum class C : char"), {"A": 97, "B": 98}),
                ("NO = false, YES = true", ("", "enum class Y : bool"), {"NO": 0, "YES": 1}),
                ("BIG = 1u << 31, MORE", ("", "enum Old : unsigned"), {"BIG": 2147483648, "MORE": 2147483649}),
                ("ALL = ~0ull", ("", "enum class U : unsigned long long"), {"ALL": 2**64 - 1}),
                ("A = static_cast<int>(Other::X), B = (3), /* = 9 */ C", ("enum class Other { X = 40 };",),
                 {"X": 40, "A": 40, "B": 3, "C": 4}),
                ("A = 2, B", ("", "enum"), {"A": 2, "B": 3}),
                ("A [[deprecated]], B [[deprecated]] = 5, C", (), {"A": 0, "B": 5, "C": 6}),
                ("A, ///< the first\n B", (), {"A": 0, "B": 1})):
            with self.subTest(values=values):
                self.assertEqual(self.numbers(values, *more), numbers)

    def test_what_the_compiler_says_is_what_is_written(self):
        """Every value of the framework's own list, asserted by clang against its headers."""
        entries = public_api.parse((REPO / "tools/public_api.txt").read_text())
        values = [e for e in entries if e.kind == "value"]
        self.assertGreater(len(values), 90)
        self.assertTrue(public_api.numbered(entries))
        public_api.write_the_config()
        unit = self.root / "numbers.cpp"
        unit.write_text("".join(f"#include <{h}>\n" for h in sorted({e.header for e in values})) + "".join(
            f'static_assert(static_cast<long long>({e.name}) == {e.text.rpartition(" -> ")[2]});\n' for e in values))
        got = subprocess.run([public_api.clang(), "-fsyntax-only", "-w", *public_api.flags(REPO), str(unit)],
                             capture_output=True, text=True)
        self.assertEqual(got.returncode, 0, got.stderr[:2000])

    def test_a_number_clang_does_not_say_is_never_a_guess(self):
        for inner in ([{"kind": "ConstantExpr"}], [{"kind": "ConstantExpr", "value": "x"}],
                      [{"kind": "IntegerLiteral", "value": "3"}]):
            with self.subTest(inner=inner), self.assertRaisesRegex(api.Unsure, "what number A is"):
                public_api.number_of({"name": "A", "inner": inner}, 0)

    def test_a_list_written_before_the_numbers_is_read_again_from_its_headers(self):
        """Or the first pull request after this would have said that every value changed."""
        self.git("init", "-q", "-b", "main")
        old = re.sub(r" -> -?\d+$", "", LISTED, flags=re.M)
        self.assertNotEqual(old, LISTED)
        self.assertFalse(public_api.numbered(public_api.parse(old)))
        self.commit({"tools/public_api.txt": old, "tools/configure.py": CONFIGURE,
                     "include/rmp/a.h": HEADER})
        self.git("switch", "-q", "-c", "pr")
        with unittest.mock.patch.object(api, "old_examples", lambda since, cwd=None: []):
            self.commit({"tools/public_api.txt": LISTED})
            self.assertEqual(api.look("main", "pr", str(self.root)).level, "untouched")
            self.commit({"tools/public_api.txt": LISTED.replace(
                "RIGHT = 4 -> 4\n", "RIGHT = 4 -> 4\nrmp/a.h: value rmp::Align::MORE: MORE -> 5\n")})
            self.assertEqual(api.look("main", "pr", str(self.root)).level, "extended")
            self.commit({"tools/public_api.txt": LISTED.replace("LEFT -> 0", "LEFT -> 1")})
            self.assertEqual(api.look("main", "pr", str(self.root)).level, "changed")
            with unittest.mock.patch.object(public_api, "clang", lambda: None), \
                    self.assertRaisesRegex(api.Unsure, "with the numbers of its enums"):
                api.look("main", "pr", str(self.root))


class LookTest(Fixture):
    """The four words, in a scratch repository whose lists are written by hand."""

    def setUp(self):
        super().setUp()
        self.git("init", "-q", "-b", "main")
        self.commit({"tools/public_api.txt": LISTED, "src/rmp/a.cpp": "int a;\n", "README.md": "x\n",
                     "include/rmp/a.h": HEADER, "examples/one/src/main.cpp": "int main() {}\n"})
        self.git("switch", "-q", "-c", "pr")
        patch = unittest.mock.patch.object(api, "old_examples", lambda since, cwd=None: self.broken)
        self.broken: list[str] = []
        patch.start()
        self.addCleanup(patch.stop)

    def look(self, files: dict) -> object:
        self.commit(files)
        return api.look("main", "pr", str(self.root))

    def test_each_of_the_four(self):
        self.assertEqual(self.look({"README.md": "y\n"}).level, "untouched")
        self.assertEqual(self.look({"src/rmp/a.cpp": "int b;\n"}).level, "inside")
        self.assertEqual(self.look({"tools/public_api.txt": LISTED + "rmp/a.h: function rmp::more: void more()\n"}).level, "extended")
        self.assertEqual(self.look({"tools/public_api.txt": LISTED.replace("LEFT ", "LEFT_ ")}).level, "changed")

    def test_an_example_that_no_longer_builds_is_a_change(self):
        self.broken = ["examples/one/src/main.cpp, as it was, does not build any more"]
        self.assertEqual(self.look({"src/rmp/a.cpp": "int b;\n"}).level, "inside")
        found = self.look({"include/rmp/a.h": HEADER + "// more\n"})
        self.assertEqual((found.level, found.changed), ("changed", self.broken))

    def test_what_main_did_since_is_not_this_change(self):
        self.git("switch", "-q", "main")
        self.commit({"tools/public_api.txt": LISTED.replace("LEFT", "LEFT_")})
        self.git("switch", "-q", "pr")
        self.assertEqual(self.look({"README.md": "y\n"}).level, "untouched")

    def test_a_commit_that_is_not_there_is_never_a_pass(self):
        with self.assertRaisesRegex(api.Unsure, "nowhere is not a commit"):
            api.look("nowhere", "pr", str(self.root))
        with self.assertRaisesRegex(api.Unsure, "is not a commit"):
            api.look("--output=stolen", "pr", str(self.root))
        self.assertFalse((self.root / "stolen").exists())

    def test_a_base_with_no_list_is_read_from_its_headers(self):
        self.needs_clang()
        self.git("switch", "-q", "main")
        self.commit({"tools/public_api.txt": None, "tools/configure.py": CONFIGURE})
        self.assertEqual("".join(f"{e}\n" for e in api.listed("main", str(self.root))), LISTED)


class OldExamplesTest(Fixture):
    def test_an_example_mended_to_fit_is_still_seen(self):
        self.needs_clang()
        self.git("init", "-q", "-b", "main")
        good = "#include <rmp/a.h>\nint main() { rmp::play(\"x\"); }\n"
        self.commit({"include/rmp/a.h": HEADER, "examples/one/src/main.cpp": good,
                     "examples/two/src/main.cpp": "#include <mine.h>\nint main() { return MINE; }\n",
                     "examples/two/include/mine.h": "#define MINE 0\n"})
        self.assertEqual(said(api.old_examples, "main", str(self.root))[0], [])
        self.commit({"include/rmp/a.h": HEADER.replace("void play(", "void start("),
                     "examples/one/src/main.cpp": good.replace("play", "start")})
        broken, out = said(api.old_examples, "main~1", str(self.root))
        self.assertEqual(len(broken), 1, out)
        self.assertRegex(broken[0], r"(?s)^examples/one/src/main\.cpp, as it was.*error: .*play")
        self.assertIn("1 of 2 example sources", out)


class Github(http.server.BaseHTTPRequestHandler):
    comments: list[dict] = []
    refuses = False

    def answer(self, value) -> None:
        self.send_response(403 if self.refuses else 200)
        self.end_headers()
        self.wfile.write(json.dumps(value).encode())

    def body(self) -> dict:
        return json.loads(self.rfile.read(int(self.headers["Content-Length"])))

    def do_GET(self):
        page = int(re.search(r"&page=(\d+)", self.path)[1])
        self.answer(self.comments[(page - 1) * 100:page * 100])

    def do_POST(self):
        self.comments.append({"id": len(self.comments) + 1, **self.body()})
        self.answer({})

    def do_PATCH(self):
        self.comments[int(self.path.rpartition("/")[2]) - 1].update(self.body())
        self.answer({})

    def log_message(self, *_):
        pass


class CommentTest(unittest.TestCase):
    CHANGED = api.Found("changed", ["function rmp::play\n  gone rmp/a.h: void play()"], [])

    def setUp(self):
        Github.comments, Github.refuses = [], False
        server = http.server.HTTPServer(("127.0.0.1", 0), Github)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        patch = unittest.mock.patch.dict(os.environ, {
            "GITHUB_API_URL": f"http://127.0.0.1:{server.server_port}", "GH_TOKEN": "t",
            "GITHUB_REPOSITORY": "o/r", "no_proxy": "127.0.0.1"})
        patch.start()
        self.addCleanup(patch.stop)

    def test_one_comment_written_again_on_each_push(self):
        Github.comments = [{"id": i + 1, "body": "somebody else's"} for i in range(120)]
        api.comment(7, self.CHANGED)
        self.assertEqual(len(Github.comments), 121)
        self.assertIn("### The API: CHANGED", Github.comments[-1]["body"])
        self.assertIn("gone rmp/a.h: void play()", Github.comments[-1]["body"])
        api.comment(7, api.Found("untouched", [], []))
        self.assertEqual(len(Github.comments), 121)
        self.assertIn("### The API: untouched", Github.comments[-1]["body"])

    def test_nothing_is_said_of_a_change_elsewhere(self):
        api.comment(7, api.Found("untouched", [], []))
        self.assertEqual(Github.comments, [])

    def test_a_token_that_may_not_write_fails_nothing(self):
        Github.refuses = True
        self.assertIn("was not written", said(api.comment, 7, self.CHANGED)[1])

    def test_it_writes_to_a_repository_and_to_nothing_else(self):
        for name in ("", "o/r/../../users", "o"):
            with unittest.mock.patch.dict(os.environ, {"GITHUB_REPOSITORY": name}), \
                    self.assertRaisesRegex(api.Unsure, "needs GITHUB_REPOSITORY"):
                api.comment(7, self.CHANGED)

    def test_more_than_github_takes_is_cut_and_says_so(self):
        api.comment(7, api.Found("extended", [], ["x" * 70000]))
        self.assertLess(len(Github.comments[0]["body"]), 65536)
        self.assertIn("on the run's page", Github.comments[0]["body"])


class ToldTest(Fixture):
    def run_it(self, found) -> tuple[int, str, str]:
        page = self.root / "page"
        with unittest.mock.patch.object(api, "look", lambda *_: found), \
                unittest.mock.patch.dict(os.environ, {"GITHUB_STEP_SUMMARY": str(page)}):
            code, out = said(api.main, [])
        return code, out, page.read_text() if page.is_file() else ""

    def test_a_change_warns_with_every_line_and_does_not_fail(self):
        code, out, page = self.run_it(api.Found("changed", ["one", "two"], ["three"]))
        self.assertEqual(code, 0)
        self.assertIn("::warning title=The API CHANGED::2 thing(s)", out)
        for text in (out, page):
            self.assertIn("one\ntwo", text)
            self.assertIn("three", text)

    def test_the_rest_does_not_warn(self):
        for level, added in (("extended", ["one"]), ("inside", []), ("untouched", [])):
            with self.subTest(level=level):
                code, out, _ = self.run_it(api.Found(level, [], added))
                self.assertEqual(code, 0)
                self.assertNotIn("::warning", out)
                self.assertIn(f"### The API: {level}", out)

    def test_what_it_cannot_tell_is_not_a_pass(self):
        with unittest.mock.patch.object(api, "look", side_effect=api.Unsure("no such commit")):
            code, out = said(api.main, [])
        self.assertEqual(code, 2)
        self.assertIn("no such commit", out)


class RealTreeTest(unittest.TestCase):
    def test_the_free_form_tables_are_the_ones_configure_py_passes_through(self):
        """deep_merge() takes such a table as written, `v if here in (...)`;
        a second one there is a second table whose keys are the game's."""
        configure = load_tool("configure")
        source = (TOOLS / "configure.py").read_text()
        passes = re.findall(r'\bv if here in \(([^)]*)\) else deep_merge\(', source)
        self.assertEqual(len(passes), 1, "one place passes tables through")
        through = re.findall(r'"([\w.]+)"', passes[0])
        self.assertEqual(through, list(public_api.FREE_FORM))
        for table in through:
            section, key = table.split(".")
            self.assertIsInstance(configure.DEFAULTS[section][key], dict)

    def test_the_frameworks_toml_has_no_key_the_list_lacks(self):
        import tomllib
        keys = public_api.leaves(tomllib.loads((REPO / "rmp.toml").read_text(encoding="utf-8")))
        listed = {entry.name for entry in public_api.parse((REPO / public_api.LIST).read_text(
            encoding="utf-8")) if entry.kind == "key"}
        self.assertEqual({f"[{key}]" for key in keys} - listed, set())
        self.assertGreater(len(listed), 80)

    def test_every_type_of_detail_a_game_uses_by_an_alias_is_in_the_list(self):
        listed = public_api.parse((REPO / public_api.LIST).read_text(encoding="utf-8"))
        aliased = {match[1] for entry in listed if entry.kind == "alias"
                   for match in [re.search(r"= detail::(\w+)", entry.text)] if match}
        self.assertTrue(aliased)
        for name in aliased:
            self.assertIn(f"rmp::detail::{name}", public_api.EXPOSED)
        types = {entry.name for entry in listed if entry.kind == "type"}
        self.assertLessEqual(set(public_api.EXPOSED), types)


class ApiJobTest(unittest.TestCase):
    """The `api` job of ci.yml, as it is written."""

    def setUp(self):
        if importlib.util.find_spec("yaml") is None:
            self.assertFalse(IN_BUILD_IMAGE, "PyYAML is missing inside the build image")
            self.skipTest("PyYAML not installed (it ships in the build image)")
        self.job = importlib.import_module("yaml").safe_load(CI.read_text(encoding="utf-8"))["jobs"]["api"]

    def test_it_runs_on_a_pull_request_in_the_image_and_in_the_framework(self):
        self.assertEqual(self.job["if"], "github.event_name == 'pull_request'")
        self.assertEqual(self.job["container"]["image"], "${{ needs.config.outputs.build_image }}")
        for step in self.job["steps"]:
            self.assertEqual(step["if"], FRAMEWORK_GATE)

    def test_it_asks_for_what_it_uses_and_no_more(self):
        self.assertEqual(self.job["permissions"],
                         {"contents": "read", "packages": "read", "pull-requests": "write"})
        self.assertEqual(self.job["steps"][0]["with"], {"fetch-depth": 2, "persist-credentials": False})

    def test_it_compares_the_merge_with_its_base(self):
        self.assertIn('python3 tools/api_change.py --base HEAD^1 --head HEAD --pr "$PR"',
                      self.job["steps"][-1]["run"])


class NoLabelIsWaitedForTest(unittest.TestCase):
    """No label approves anything: whoever has only a phone at hand cannot add one."""

    def test_no_file_asks_for_one(self):
        files = [p for folder in (".github", "tools", ".claude") for p in (REPO / folder).rglob("*")
                 if p.is_file() and p.suffix in (".yml", ".yaml", ".py", ".sh", ".ps1", ".md", ".txt")]
        files += [REPO / "CLAUDE.md", REPO / "TECHNICAL.md", REPO / "include" / "rmp" / "CLAUDE.md"]
        self.assertGreater(len(files), 100)
        for path in files:
            text = path.read_text(encoding="utf-8", errors="replace")
            with self.subTest(file=path.relative_to(REPO).as_posix()):
                self.assertNotRegex(text, r"\b(api|rules|target|behaviour)-approved\b|\bapi-change\b")
                if path.parent.name == "workflows":
                    self.assertNotRegex(text, r"pull_request\.labels|event\.label\b")


class SharedWordsTest(unittest.TestCase):
    """What CLAUDE.md and the template have to say, in the words the tools use."""

    def test_claude_md_says_how_an_agent_works_here(self):
        text = (REPO / "CLAUDE.md").read_text()
        heading = "\n## How an agent works here\n"
        self.assertTrue(heading in text, "CLAUDE.md has no section How an agent works here")
        section = " ".join(text.split(heading, 1)[1].split("\n## ", 1)[0].split())
        self.assertEqual(load_tool("finding").LABEL, "nightly-finding")
        for words in ("`.github/pull_request_template.md`", "`tools/api_change.py`",
                      "`tools/public_api.txt`", "**untouched**", "**inside**", "**extended**",
                      "**CHANGED**", "**No label approves anything, and no check waits for one.**",
                      "**Never push to `main`**", "**Never weaken a gate to get green.**",
                      "`nightly-finding`"):
            with self.subTest(words=words):
                self.assertTrue(words in section, f"the section does not say {words}")


class TemplateTest(unittest.TestCase):
    """.github/pull_request_template.md: what every pull request says, and
    every command in it one that rmp runs."""

    SECTIONS = ("## What changed, and why", "## The API", "## The ladder", "## Seen red first",
                "## Not verified", "## Checklist")

    def test_it_asks_for_each_part(self):
        text = TEMPLATE.read_text()
        for heading in self.SECTIONS:
            with self.subTest(heading=heading):
                self.assertIn(f"\n{heading}\n", text)
        self.assertEqual([line for line in text.splitlines() if line.startswith("## ")],
                         list(self.SECTIONS))

    def test_every_command_it_names_is_one_rmp_runs(self):
        rmp = load_tool("rmp")
        stages = {s.name for s in rmp.STAGES}
        named = re.findall(r"`rmp ([a-z-]+)(?: ([a-z-]+))?", TEMPLATE.read_text())
        self.assertGreaterEqual(len(named), 6, named)
        for command, word in named:
            with self.subTest(command=f"rmp {command} {word}".strip()):
                self.assertIn(command, rmp.COMMANDS)
                if command == "test" and word:
                    self.assertIn(word, stages)


if __name__ == "__main__":
    unittest.main()
