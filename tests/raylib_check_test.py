#!/usr/bin/env python3
"""tools/raylib_check.py and cmake/raylib_check_rules.h: [dev] check_raylib in rmp.toml.
Every rule is seen broken, in a program built from the files a Debug build is built from
over a raylib that does nothing, and a correct one hears nothing.

    python3 -m unittest discover -s tests -p raylib_check_test.py
"""

import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
RAYLIB_H = REPO / "thirdparty" / "raylib" / "src" / "raylib.h"


def load():
    spec = importlib.util.spec_from_file_location("raylib_check", REPO / "tools" / "raylib_check.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules["raylib_check"] = module
    spec.loader.exec_module(module)
    return module


check = load()
FUNCTIONS = {f.name: f for f in check.read(RAYLIB_H.read_text(), check.RESOURCES)}


class RulesReadOffTheHeaderTest(unittest.TestCase):
    """What each function is held to, of raylib.h as it is vendored: one of every
    kind, and those a name alone would get wrong."""

    def rules(self, name):
        f = FUNCTIONS[name]
        return {word for word, so in (("window", f.window), ("frame", f.frame), ("device", f.device),
                                      ("opens", f.opens), ("closes", f.closes), ("makes", f.makes),
                                      ("frees", f.frees), ("uses", f.uses)) if so}

    def test_one_of_every_kind(self):
        for name, rules in {
            "LoadTexture": {"window", "makes"},
            "UnloadTexture": {"window", "frees", "uses"},
            "DrawTexture": {"window", "frame", "uses"},
            "DrawText": {"window", "frame"},
            "ClearBackground": {"window", "frame"},
            "BeginDrawing": {"window", "opens"},
            "EndDrawing": {"window", "closes"},
            "BeginTextureMode": {"window", "opens", "uses"},
            "BeginMode2D": {"window", "frame", "opens"},
            "LoadSound": {"device", "makes"},
            "PlaySound": {"device", "uses"},
            "UnloadSound": {"device", "frees", "uses"},
            "GetMusicTimeLength": {"device", "uses"},
            "SetShaderValue": {"window", "uses"},
            "LoadImageFromTexture": {"window", "uses"},
        }.items():
            with self.subTest(function=name):
                self.assertEqual(self.rules(name), rules)

    def test_what_needs_nothing_is_not_asked(self):
        """What works on memory, what asks whether something is good, and the names that
        look like another's."""
        for name in ("LoadImage", "ImageResize", "GetColor", "CheckCollisionRecs", "MeasureText",
                     "IsTextureValid", "IsSoundValid", "GetScreenWidth", "IsKeyDown",
                     "StopAutomationEventRecording", "SetTargetFPS"):
            with self.subTest(function=name):
                self.assertFalse(FUNCTIONS[name].checked)

    def test_every_begin_has_its_end(self):
        opens = {f.opens for f in FUNCTIONS.values() if f.opens}
        closes = {f.closes for f in FUNCTIONS.values() if f.closes}
        begins = {n.removeprefix("Begin") for n in FUNCTIONS if n.startswith("Begin")}
        self.assertEqual(opens, set(check.MODES))
        self.assertEqual(closes, set(check.MODES))
        self.assertEqual(begins, set(check.MODES), "raylib has a mode the check does not know")

    def test_another_header_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            other = Path(tmp) / "raylib.h"
            other.write_text("RLAPI void InitWindow(int width, int height, const char *title);\n")
            got = subprocess.run([sys.executable, str(REPO / "tools" / "raylib_check.py"), "check",
                                  str(other), tmp], capture_output=True, text=True)
        self.assertEqual(got.returncode, 1, got.stdout + got.stderr)
        self.assertIn("so it is not the raylib.h this knows", got.stdout)


CC = shutil.which(os.environ.get("CC", "cc")) or shutil.which("gcc") or shutil.which("clang")


@unittest.skipIf(CC is None, "no C compiler")
class RulesAskedTest(unittest.TestCase):
    """A program of a few calls, with raylib_check.h before it as the build puts it, over
    a raylib whose functions do nothing and make a new number each."""

    @classmethod
    def setUpClass(cls):
        cls._tmp = tempfile.TemporaryDirectory(prefix="rmp-raylib-check-")
        cls.addClassCleanup(cls._tmp.cleanup)
        cls.dir = Path(cls._tmp.name)
        check.write_check(RAYLIB_H.read_text(), cls.dir)
        nothing = ['#include <raylib.h>', '#include <stdarg.h>', '#include <stdint.h>',
                   '#include <stdio.h>', 'static uintptr_t next = 1;', 'static int window, device;']
        for f in FUNCTIONS.values():
            if not f.checked and f.name not in ("IsWindowReady", "IsAudioDeviceReady"):
                continue
            body = {"InitWindow": "window = width > 0;", "CloseWindow": "window = 0;",
                    "InitAudioDevice": "device = 1;", "CloseAudioDevice": "device = 0;"}.get(f.name, "")
            if f.name == "IsWindowReady":
                body = "return window;"
            elif f.name == "IsAudioDeviceReady":
                body = "return device;"
            elif f.returns != "void":
                body = f"{f.returns} made = {{ 0 }};"
                if f.makes:
                    place = f.makes[1].format("made")
                    # An asset that is not there is a 0, as raylib gives it.
                    missing = "fileName[0] == '?'" if "fileName" in f.arguments else "0"
                    body += f" if (!({missing})) {place} = (__typeof__({place}))next++;"
                body += " return made;"
            nothing.append(f"{f.declared(f.name)} {{ {body} }}")
        nothing.append("void TraceLog(int level, const char *text, ...) { va_list args; (void)level; "
                       "va_start(args, text); vprintf(text, args); va_end(args); putchar('\\n'); }")
        nothing.append("void nothing_makes(unsigned id) { next = id; }")
        (cls.dir / "nothing.c").write_text("\n".join(nothing) + "\n")
        for name in ("nothing", "raylib_check"):
            cls.build(["-c", f"{name}.c", "-o", f"{name}.o"], name == "raylib_check")

    @classmethod
    def build(cls, arguments, ours=True):
        got = subprocess.run([CC, "-std=gnu99", *(["-Wall", "-Wextra", "-Werror"] if ours else ["-w"]),
                              "-Wno-missing-field-initializers", f"-I{RAYLIB_H.parent}",
                              f"-I{REPO / 'cmake'}", *arguments],
                             cwd=cls.dir, capture_output=True, text=True)
        if got.returncode != 0:
            raise AssertionError(got.stderr[:3000])

    def said(self, calls: str, before: str = "") -> list[str]:
        """What the checks say about a program whose main() makes these calls."""
        (self.dir / "game.c").write_text(f"{before}\nint main(void) {{\n{calls}\nreturn 0;\n}}\n")
        self.build(["-include", "raylib_check.h", "game.c", "raylib_check.o", "nothing.o", "-o", "game"])
        got = subprocess.run([str(self.dir / "game")], capture_output=True, text=True, check=False)
        self.assertEqual(got.returncode, 0, got.stdout + got.stderr)
        return [line for line in got.stdout.splitlines() if line.startswith("RAYLIB: ")]

    OPEN = 'InitWindow(800, 450, "game"); InitAudioDevice();'
    FRAME = "BeginDrawing(); ClearBackground(RAYWHITE);"

    def assert_says(self, calls, *parts, before=""):
        said = self.said(calls, before)
        self.assertEqual(len(said), 1, said)
        for part in parts:
            self.assertIn(part, said[0])

    def test_a_correct_game_hears_nothing(self):
        self.assertEqual(self.said(self.OPEN + """
            Texture2D hero = LoadTexture("hero.png");
            RenderTexture2D small = LoadRenderTexture(320, 180);
            Shader glow = LoadShader(0, "glow.fs");
            Sound jump = LoadSound("jump.wav");
            for (int frame = 0; frame < 3; ++frame) {
                BeginTextureMode(small);
                ClearBackground(BLACK);
                DrawTexture(hero, 0, 0, WHITE);
                EndTextureMode();
                BeginDrawing();
                ClearBackground(RAYWHITE);
                BeginMode2D((Camera2D){ 0 });
                BeginShaderMode(glow);
                DrawTexture(hero, 10, 10, WHITE);
                EndShaderMode();
                EndMode2D();
                DrawText("score", 10, 10, 20, BLACK);
                EndDrawing();
                PlaySound(jump);
            }
            UnloadSound(jump); UnloadShader(glow); UnloadRenderTexture(small); UnloadTexture(hero);
            CloseAudioDevice(); CloseWindow();"""), [])

    def test_drawn_outside_of_a_frame(self):
        """A scene that draws in its _update()."""
        self.assert_says(self.OPEN + 'DrawText("hi", 0, 0, 20, BLACK);',
                         "DrawText() was called outside of BeginDrawing() and EndDrawing()",
                         "draw in _draw()")

    def test_it_is_said_once_a_function(self):
        """A game does it sixty times a second."""
        said = self.said(self.OPEN + 'for (int i = 0; i < 100; ++i) { DrawText("hi", 0, 0, 20, BLACK); '
                         "DrawCircle(0, 0, 5, RED); }")
        self.assertEqual([re.match(r"RAYLIB: (\w+)", s)[1] for s in said], ["DrawText", "DrawCircle"])

    def test_loaded_before_the_window(self):
        """Said when the window opens, naming the first; a run that opens none is a test."""
        early = 'Texture2D a = LoadTexture("a.png"); Texture2D b = LoadTexture("b.png"); (void)a; (void)b;'
        self.assert_says(early + self.OPEN, "LoadTexture() (and others) was called before InitWindow()")
        self.assertEqual(self.said(early), [])
        # One that did not open, for want of a screen, is the game's to end.
        self.assertEqual(self.said(early + 'InitWindow(0, 0, "no");'), [])

    def test_used_after_the_window(self):
        self.assert_says(self.OPEN + 'Texture2D t = LoadTexture("a.png"); CloseWindow(); UnloadTexture(t);',
                         "UnloadTexture() was called after CloseWindow()")

    def test_a_texture_drawn_after_it_was_unloaded(self):
        self.assert_says(self.OPEN + 'Texture2D t = LoadTexture("a.png"); UnloadTexture(t);' + self.FRAME +
                         "DrawTexture(t, 0, 0, WHITE); EndDrawing();",
                         "DrawTexture() was given a texture that has been unloaded")

    def test_a_number_that_comes_back_is_another_texture(self):
        """The GPU gives an unloaded texture's number to the next one."""
        again = "nothing_makes(t.id);"
        self.assertEqual(self.said(self.OPEN + 'Texture2D t = LoadTexture("a.png"); UnloadTexture(t);' +
                                   again + 'Texture2D u = LoadTexture("b.png");' + self.FRAME +
                                   "DrawTexture(u, 0, 0, WHITE); EndDrawing(); UnloadTexture(u);",
                                   before="void nothing_makes(unsigned id);"), [])

    def test_unloaded_twice(self):
        self.assert_says(self.OPEN + 'Texture2D t = LoadTexture("a.png"); Texture2D copy = t; '
                         "UnloadTexture(t); UnloadTexture(copy);",
                         "UnloadTexture() unloads a texture for the second time")

    def test_a_texture_that_did_not_load_is_nobodys(self):
        """raylib gives a 0 for a file that is not there, and takes one back."""
        self.assertEqual(self.said(self.OPEN + 'Texture2D t = LoadTexture("?"); UnloadTexture(t); '
                                   "UnloadTexture(t);" + self.FRAME + "DrawTexture(t, 0, 0, WHITE); "
                                   "EndDrawing();"), [])

    def test_unloading_what_never_loaded_is_nothing(self):
        """An asset that was not there, given back once the game is over."""
        self.assertEqual(self.said("Sound s = { 0 }; UnloadSound(s);" + self.OPEN +
                                   'Texture2D t = LoadTexture("?"); CloseAudioDevice(); CloseWindow(); '
                                   "UnloadTexture(t); UnloadSound(s);"), [])

    def test_one_made_where_nobody_looked_is_let_be(self):
        """A library of the game's own, built without the check."""
        self.assertEqual(self.said(self.OPEN + "Texture2D t = { 77 };" + self.FRAME +
                                   "DrawTexture(t, 0, 0, WHITE); EndDrawing(); UnloadTexture(t);"), [])

    def test_a_sound_with_no_device(self):
        self.assert_says('InitWindow(8, 8, "g"); Sound s = { 0 }; PlaySound(s);',
                         "PlaySound() was called with no audio device open", "InitAudioDevice()")

    def test_a_sound_played_after_it_was_unloaded(self):
        self.assert_says(self.OPEN + 'Sound s = LoadSound("a.wav"); UnloadSound(s); PlaySound(s);',
                         "PlaySound() was given a sound that has been unloaded")

    def test_an_end_with_no_begin(self):
        self.assert_says(self.OPEN + self.FRAME + "EndMode2D(); EndDrawing();",
                         "EndMode2D() was called with no BeginMode2D() open")

    def test_a_frame_that_ends_with_something_open(self):
        self.assert_says(self.OPEN + self.FRAME + "BeginMode2D((Camera2D){ 0 }); EndDrawing();" + self.FRAME +
                         "EndDrawing();",
                         "EndDrawing() was called with a BeginMode2D() still open inside")

    def test_a_begin_inside_its_own(self):
        self.assert_says(self.OPEN + self.FRAME + "BeginDrawing(); EndDrawing(); EndDrawing();",
                         "BeginDrawing() was called with a BeginDrawing() open")

    def test_the_framework_hears_it_instead_of_the_log(self):
        """What src/rmp/app/app.cpp sets, for its own report."""
        (self.dir / "game.c").write_text(
            "#include <stdio.h>\nstatic void hear(const char *what) { printf(\"HEARD %s\\n\", what); }\n"
            f"int main(void) {{ rmp_raylib_report = hear; {self.OPEN} EndMode2D(); return 0; }}\n")
        self.build(["-include", "raylib_check.h", "game.c", "raylib_check.o", "nothing.o", "-o", "game"])
        got = subprocess.run([str(self.dir / "game")], capture_output=True, text=True, check=True)
        self.assertEqual(got.stdout.splitlines(),
                         ["HEARD RAYLIB: EndMode2D() was called with no BeginMode2D() open."])

    def test_a_pointer_to_a_function_of_raylibs_is_checked_too(self):
        """The names are given back as names: a table of functions works."""
        self.assert_says(self.OPEN + 'void (*draw)(const char *, int, int, int, Color) = DrawText; '
                         'draw("hi", 0, 0, 20, BLACK);', "DrawText() was called outside of")


class TheBuildTest(unittest.TestCase):
    """The key reaches the build, and a release has none of it."""

    CMAKE = (REPO / "cmake" / "raylib_check.cmake").read_text()

    def test_a_debug_build_alone(self):
        self.assertIn("if(TEMPLATE_DEV_CHECK_RAYLIB AND NOT PRODUCTION_BUILD)", self.CMAKE)

    def test_every_game_and_the_framework_are_checked(self):
        lists = (REPO / "CMakeLists.txt").read_text()
        self.assertIn("rmp_check_raylib(rmp)", lists)
        game = lists[lists.index("function(rmp_add_game NAME DIR)"):]
        self.assertIn("rmp_check_raylib(${NAME})", game[:game.index("endfunction()")])
        self.assertIn("rmp_check_raylib(game_test)", (REPO / "cmake" / "game_tests.cmake").read_text())

    def test_the_framework_reports_it_as_its_own(self):
        app = (REPO / "src" / "rmp" / "app" / "app.cpp").read_text()
        self.assertIn('rmp_raylib_report = [](const char *what) { RMP_REPORT_ONCE_KEYED(what, "%s", what); };',
                      app)

    def test_the_framework_keeps_it_on(self):
        """Every example's boot and every e2e script runs under it."""
        self.assertRegex((REPO / "rmp.toml").read_text(), r"(?m)^check_raylib = true$")


if __name__ == "__main__":
    unittest.main()
