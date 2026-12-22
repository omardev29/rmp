# Memory safety: a study (2026-12-22), not a feature

Prototypes behind a question of Omar's: lifetime attributes behind `RMP_` macros, ESBMC / IKOS / Frama-C on the
framework, and a raylib with nothing in it but its rules. Nothing here is built, tested by CI or shipped. The first
commit's changes to `include/rmp/` and `src/rmp/` are the annotated headers the numbers below are about.

`STUDY` is the folder the scripts look for the tools and a tree in.

## Lifetimes (`lifetimes/`)

`bad.cpp` is 24 mistakes a player could write with our API, `good.cpp` 18 right uses. `suite.py` counts both.

| | before | annotated | false alarms |
|---|---|---|---|
| gcc 13, `-Wall -Wextra` and the dangling flags | 0 | 0 | 0 |
| clang 18, no flag at all | 0 | 13 | 0 |
| clang 22, today's flags | 0 | 17 | 0 |
| clang 23, `-Wlifetime-safety` | 1 | 19 | 0 |
| clangd 22 in the editor, on a game built with gcc and today's `.clangd` | 0 | 15 | - |

- clang 23 put 79 of the attributes itself (`fixit.py`: its own fix-its, with our macro's name), in two rounds.
- 54 objects of the framework at -O2 are byte for byte the same with and without them.
- No warning in the 166 tests and examples (clang 23), nor in all 223 files (clang 18).
- MSVC 17.6 to 18.6 (`/analyze` with `EspXEngine.dll`) sees them too, but `[[msvc::lifetimebound]]` on a *parameter*
  that is a `string_view` warns about right code (`ms3.cpp`): there, clang only.
- `[[clang::noescape]]` changes the code: a wrong one makes `ne_a.cpp` print 1 where 99 is right, and clang 23 sees 2 of
  6 wrong ones. Not a macro to have.
- `lifetime_capture_by` on a function that takes a lambda warns about right code and misses the mistake (`cb.cpp`).
- Clang 23 dropped `-fexperimental-lifetime-safety`, so `CMakeLists.txt`'s probe turns the analysis off there.
- `Value::Ref` cannot be annotated: "points where I point" has no attribute, and one that lies cries wolf on
  `save["a"]["b"].as_string()`. `save_temporary.patch` closes the trap of a temporary save in the API instead.

## Proofs (`prove/`)

ESBMC 8.9 takes 9 of the 61 `.cpp` of `src/rmp` as it comes, and 30 with `models/` (60 lines).

| What | Result |
|---|---|
| `cursor.cpp`: the Aseprite reader, any 0-12 bytes, any 6 reads | proved, 10 s; 32 bits, 4 s |
| ... `_at + count > size` instead | right on 64 bits, refuted on 32 |
| `viewport.cpp`: `world_viewport()`, any float | proved, 1.5 s |
| `yarn_count.cpp`: `Reader::count()` | proved on 64 bits, **refuted on 32**: a real bug (`run32.cpp` shows it) |
| `build.cpp`: the Huffman table | 4 symbols 12 s; 8 not in 100 s |
| cJSON, any 3 bytes | not in 55 s |

IKOS 3.2: the same reader, everything proved but the three reads that matter; correct programs of ten lines with
`std::string`, `std::vector` or `std::shared_ptr`, 18 to 55 false alarms; cJSON, 297.

Frama-C 34 (Eva, C only) on cJSON: any 3 bytes, 2 alarms, both explained; 4 bytes, 6; 8 bytes, not in 12 minutes.

## raylib's rules (`raylib/`)

`rlcheck_gen.py` reads `raylib.h` and writes a checker for a running game (`ld --wrap`) and a stub for ESBMC.
ESBMC finds 7 of 7 mistakes planted in `game_ok.c` in 5 s each, and proves `game_inv.c` for any number of frames in 2 s.
The checker finds the 4 that show without playing.
The 27 scripts of `tests/e2e/` play with the checker around raylib's 190 functions: no rule broken.
