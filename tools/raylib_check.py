#!/usr/bin/env python3
"""What raylib asks of whoever calls it, read off raylib.h, as code that checks it
(Omar, 2026-12-22).

    python3 tools/raylib_check.py check RAYLIB_H DIR   DIR/raylib_check.h and .c, for a
                                                       game's Debug build
    python3 tools/raylib_check.py stub RAYLIB_H FILE   a raylib of rules and nothing else,
                                                       for ESBMC (tests/prove/)
    python3 tools/raylib_check.py table RAYLIB_H       what each function is held to

raylib says nothing when it is called wrong: a texture drawn after it was unloaded is
another texture or none, DrawText() before BeginDrawing() draws in no frame, a sound
played with no audio device is silence. Its header is regular enough to read what each
function needs from its name and its parameters:

  a window       whatever is on the GPU, once InitWindow() has opened one
  a frame        Draw*, and ClearBackground(): inside BeginDrawing() or BeginTextureMode()
  a device       sounds and music, once InitAudioDevice() has opened it
  its pair       Begin* is closed by its own End*, in the order they were opened
  its resource   a texture, a shader or a sound that has not been unloaded

`check` is `[dev] check_raylib` in rmp.toml: raylib_check.h is included before every
file of the game and of the framework in a Debug build, and calls each of those
functions by another name, whose body in raylib_check.c asks first and then calls
raylib. raylib itself is not touched, a release has none of it, and any compiler can
build it. What a broken rule says goes where the framework's own reports go: the log,
once, a notice on the screen, and `[dev] strict` (cmake/raylib_check_rules.h).

An image, a wave or a font is followed by the stub alone. In a running game they are
memory, whose addresses come back -- an image freed and another loaded are the same
one -- and AddressSanitizer already sees memory.
"""

from __future__ import annotations

import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

FUNCTION = re.compile(r"^RLAPI\s+(.*?)\s*(\*{0,2})([A-Za-z0-9_]+)\((.*?)\);", re.M)
PARAMETER = re.compile(r"(.*?[\s*]+)([A-Za-z0-9_]+)(\[\d*\])?$")

# A resource: what it is called, and what tells one from another.
RESOURCES = {
    "Texture2D": ("texture", "{0}.id"), "Texture": ("texture", "{0}.id"),
    "TextureCubemap": ("texture", "{0}.id"),
    "RenderTexture2D": ("render texture", "{0}.id"), "RenderTexture": ("render texture", "{0}.id"),
    "Shader": ("shader", "{0}.id"),
    "Sound": ("sound", "{0}.stream.buffer"), "Music": ("music", "{0}.stream.buffer"),
    "AudioStream": ("audio stream", "{0}.buffer"),
}
IN_MEMORY = {
    "Image": ("image", "{0}.data"), "Wave": ("wave", "{0}.data"), "Font": ("font", "{0}.glyphs"),
    "Model": ("model", "{0}.meshes"),
}
KINDS = ("texture", "render texture", "shader", "sound", "music", "audio stream",
         "image", "wave", "font", "model")
# Always on the GPU, and what is there or in memory by what is done with it.
ON_THE_GPU = {"texture", "render texture", "shader"}
HALF_ON_THE_GPU = {"font", "model"}

# What is opened by a Begin and closed by its End. The order is raylib_check_rules.h's.
MODES = ("Drawing", "Mode2D", "Mode3D", "TextureMode", "ShaderMode", "BlendMode", "ScissorMode",
         "VrStereoMode")

# These work on memory: no window, whatever they take or give back.
IN_MEMORY_ONLY = re.compile(
    r"^(Image|GenImage|LoadImage|UnloadImage|ExportImage|LoadWave|UnloadWave|ExportWave|Wave|Color|"
    r"Check|Text|GetGlyph|GetCodepoint|(Load|Unload)(Codepoints|UTF8|FileData|FileText|Directory|"
    r"Random|FontData|TextLines|Automation|Dropped))")
OF_SOUND = re.compile(
    r"^(Play|Stop|Pause|Resume|Seek|Get|Is|Set|Update|Load|Unload)(Sound|Music|AudioStream)")
# Freed by themselves, not the resource they came from.
NOT_THE_RESOURCE = {"UnloadFontData", "UnloadImageColors", "UnloadImagePalette", "UnloadWaveSamples"}


@dataclass
class Function:
    returns: str
    name: str
    written: str  # its parameters as raylib.h has them
    parameters: list[tuple[str, str]] = field(default_factory=list)  # (type, name)
    window: bool = False
    frame: bool = False
    device: bool = False
    opens: str = ""
    closes: str = ""
    makes: tuple[str, str] | None = None
    frees: bool = False
    uses: list[tuple[str, tuple[str, str]]] = field(default_factory=list)

    @property
    def checked(self) -> bool:
        return bool(self.window or self.frame or self.device or self.opens or self.closes or
                    self.makes or self.frees or self.uses or self.name in
                    ("InitWindow", "CloseWindow", "InitAudioDevice", "CloseAudioDevice"))

    @property
    def arguments(self) -> str:
        return ", ".join(name for _, name in self.parameters)

    def declared(self, name: str) -> str:
        return f"{self.returns} {name}({self.written or 'void'})"


def read(header: str, resources: dict[str, tuple[str, str]]) -> list[Function]:
    """Every function of raylib.h that takes a fixed number of arguments."""
    found = []
    for m in FUNCTION.finditer(header):
        written = "" if m[4].strip() == "void" else m[4].strip()
        if "..." in written:
            continue
        f = Function(f"{m[1]} {m[2]}".strip(), m[3], written)
        for i, text in enumerate(p.strip() for p in written.split(",") if p.strip()):
            p = PARAMETER.match(text)
            f.parameters.append((p[1].strip(), p[2]) if p else (text, f"a{i}"))
        rules_of(f, resources)
        found.append(f)
    return found


def rules_of(f: Function, resources: dict[str, tuple[str, str]]) -> None:
    f.opens = next((m for m in MODES if f.name == f"Begin{m}"), "")
    f.closes = next((m for m in MODES if f.name == f"End{m}"), "")
    if f.name.endswith("Valid"):
        return  # what asks whether a resource is good may be asked of a bad one
    f.uses = [(name, resources[kind]) for kind, name in f.parameters if kind in resources]
    f.device = bool(OF_SOUND.match(f.name))
    if f.name.startswith("Is") and not f.device:
        f.uses = []
        return
    if f.returns in resources and f.name.startswith(("Load", "Gen", "Image")):
        f.makes = resources[f.returns]
    f.frees = f.name.startswith("Unload") and bool(f.uses) and f.name not in NOT_THE_RESOURCE
    f.frame = f.name.startswith("Draw") or f.name == "ClearBackground" or bool(
        f.opens and f.opens not in ("Drawing", "TextureMode"))
    about = {kind for _, (kind, _) in f.uses} | ({f.makes[0]} if f.makes else set())
    f.window = bool(f.frame or f.opens or f.closes or about & ON_THE_GPU or
                    (about & HALF_ON_THE_GPU and not IN_MEMORY_ONLY.match(f.name)) or
                    f.name in ("LoadImageFromScreen", "TakeScreenshot"))


def constant(text: str) -> str:
    return "RMP_RL_" + text.upper().replace(" ", "_")


def questions(f: Function) -> list[str]:
    """The calls that come before raylib's, in C."""
    asks = []
    # Unloading what never loaded is nothing at all, wherever it is done.
    some = "".join(f"if ({what.format(name)} != 0) " for name, (_, what) in f.uses) if f.frees else ""
    if f.name == "CloseWindow":
        asks.append("rmp_rl_window_closing();")
    elif f.frame:
        asks.append(f'rmp_rl_needs_a_frame("{f.name}");')
    elif f.window:
        asks.append(f'{some}rmp_rl_needs_a_window("{f.name}");')
    if f.device:
        asks.append(f'{some}rmp_rl_needs_a_device("{f.name}");')
    for name, (kind, what) in f.uses:
        verb = "frees" if f.frees else "uses"
        asks.append(f'rmp_rl_{verb}("{f.name}", {constant(kind)}, (uintptr_t){what.format(name)});')
    if f.opens:
        asks.append(f"rmp_rl_opens({constant(f.opens)});")
    if f.closes:
        asks.append(f"rmp_rl_closes({constant(f.closes)});")
    return asks


def names_in_c() -> list[str]:
    modes = ", ".join(constant(m) for m in MODES)
    kinds = ", ".join(constant(k) for k in KINDS)
    return [f"enum {{ {modes}, RMP_RL_MODES }};", f"enum {{ {kinds}, RMP_RL_KINDS }};",
            "static const char *const RMP_RL_MODE[] = { " + ", ".join(f'"{m}"' for m in MODES) + " };",
            "static const char *const RMP_RL_KIND[] = { " + ", ".join(f'"{k}"' for k in KINDS) + " };"]


def write_check(header: str, folder: Path) -> int:
    functions = [f for f in read(header, RESOURCES) if f.checked]
    said = "/* Written by tools/raylib_check.py from raylib.h: [dev] check_raylib in rmp.toml. */"
    lines = [said, "#ifndef RMP_RAYLIB_CHECK_H", "#define RMP_RAYLIB_CHECK_H", "#include <raylib.h>",
             "#ifdef __cplusplus", 'extern "C" {', "#endif"]
    lines.append("extern void (*rmp_raylib_report)(const char *what); /* NULL: raylib's log */")
    lines += [f.declared(f"rmp_checked_{f.name}") + ";" for f in functions]
    lines += ["#ifdef __cplusplus", "}", "#endif"]
    lines += [f"#define {f.name} rmp_checked_{f.name}" for f in functions]
    lines += ["#endif", ""]
    (folder / "raylib_check.h").write_text("\n".join(lines))

    body = [said, "#include <raylib.h>", "#include <stdint.h>", *names_in_c(),
            '#include "raylib_check_rules.h"']
    after = {"InitWindow": "rmp_rl_window_opened();", "InitAudioDevice": "rmp_rl_device_opened();",
             "CloseAudioDevice": "rmp_rl_device_closed();"}
    for f in functions:
        body.append(f"{f.declared(f'rmp_checked_{f.name}')};")
        body.append(f"{f.declared(f'rmp_checked_{f.name}')} {{")
        body += [f"    {ask}" for ask in questions(f)]
        call = f"{f.name}({f.arguments});"
        if f.returns == "void":
            body.append(f"    {call}")
            if f.name in after:
                body.append(f"    {after[f.name]}")
        else:
            body.append(f"    {f.returns} made = {call}")
            if f.makes:
                kind, what = f.makes
                body.append(f"    rmp_rl_makes({constant(kind)}, (uintptr_t){what.format('made')});")
            body.append("    return made;")
        body.append("}")
    (folder / "raylib_check.c").write_text("\n".join(body) + "\n")
    return len(functions)


def write_stub(header: str, out: Path) -> int:
    functions = read(header, {**RESOURCES, **IN_MEMORY})
    body = ["// Written by tools/raylib_check.py from raylib.h: raylib with nothing in it but what it "
            "asks of its caller.", "#include <raylib.h>", "#include <stdint.h>", *names_in_c(),
            '#include "raylib_rules.h"']
    checked = [f for f in functions if f.checked]
    after = {"InitWindow": "rmp_rl_window_opened();", "InitAudioDevice": "rmp_rl_device_opened();",
             "CloseAudioDevice": "rmp_rl_device_closed();"}
    for f in checked:
        body.append(f"{f.declared(f.name)} {{")
        body += [f"    {ask}" for ask in questions(f)]
        if f.name in after:
            body.append(f"    {after[f.name]}")
        if f.returns != "void":
            # Uninitialised is any value there is, to ESBMC; and a load may fail.
            body.append(f"    {f.returns} made;")
            if f.makes:
                kind, what = f.makes
                place = what.format("made")
                body.append(f"    {place} = (__typeof__({place}))(nondet_bool() ? "
                            f"rmp_rl_made({constant(kind)}) : 0);")
            body.append("    return made;")
        body.append("}")
    out.write_text("\n".join(body) + "\n")
    return len(checked)


def main(argv: list[str]) -> int:
    if len(argv) == 3 and argv[0] == "check":
        folder = Path(argv[2])
        folder.mkdir(parents=True, exist_ok=True)
        count = write_check(Path(argv[1]).read_text(encoding="utf-8"), folder)
    elif len(argv) == 3 and argv[0] == "stub":
        count = write_stub(Path(argv[1]).read_text(encoding="utf-8"), Path(argv[2]))
    elif len(argv) == 2 and argv[0] == "table":
        functions = read(Path(argv[1]).read_text(encoding="utf-8"), {**RESOURCES, **IN_MEMORY})
        for f in functions:
            rules = [word for word, is_so in (("a window", f.window), ("a frame", f.frame),
                                              ("the audio device", f.device)) if is_so]
            rules += [f"opens {f.opens}"] if f.opens else []
            rules += [f"closes {f.closes}"] if f.closes else []
            rules += [f"makes a {f.makes[0]}"] if f.makes else []
            rules += [f"{'frees' if f.frees else 'uses'} a {kind}" for _, (kind, _) in f.uses]
            print(f"{f.name:<34} {', '.join(rules) or '-'}")
        return 0
    else:
        print("usage: raylib_check.py check RAYLIB_H DIR | stub RAYLIB_H FILE | table RAYLIB_H")
        return 2
    if count < 100:
        print(f"  FAIL  {argv[1]}: only {count} functions were read off it, so it is not the "
              "raylib.h this knows")
        return 1
    print(f"  ok    {count} functions of raylib are asked for what they need")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
