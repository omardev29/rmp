# This is a MODIFIED copy of Clay 0.14

Upstream: <https://github.com/nicbarker/clay>. Licence: zlib/libpng, reproduced
unaltered in `LICENSE.md`. Marked as altered here, as the licence's second
clause asks.

| File | Line | Change | Why |
|---|---|---|---|
| `clay.h` | 34-54 | the C++ version guard accepts `__cplusplus >= 201709L` as well as `202002L` | NetBSD 10.1's system GCC 10.5 reports `201709L` under `-std=c++20`, because C++20 was not final when it shipped, and the unpatched guard refuses to build there |
| `clay.h` | 2483, 2532 | `Clay__SizeContainersAlongAxis`, both while loops: each stops after a pass that moved no size and removed no child | from a size of hundreds of thousands of pixels a step is below what a float can take away, and the squeeze went round forever: an image 62500 design units tall at the scale of a 3300x2206 window froze the layout (found by `tests/property/ui_prop.cpp`; `tests/ui_layout_test.cpp` holds it) |
| `clay.h` | 1803-1835, 1870-1893 | `Clay__AddHashMapItem`: the map's capacity is asked after the id is looked for and after the places given back, where upstream asks it first; and when it is full, what the layouts before left in it is pruned (`Clay__PruneHashMap`, the end of `Clay_EndLayout` in a function of its own) before this one is refused | the map gives its places back at the end of a layout, but its length never goes down, so one frame that filled it left every later one refused with the map empty: an interface that went over `[ui] max_elements` once was not drawn again until the game was restarted (`tests/limits_test.cpp` and `tests/ui_layout_test.cpp` hold it) |
| `clay.h` | 2101-2113, 2118, 2142, 2161 | `Clay__SayElementsExceeded`: an element past the layout's own limit is an error the moment it is opened, once a layout | upstream remembered it and said nothing: what was said was the element map's error, full one element earlier, and with the map mended it was "still open layout elements", a mistake the game did not make |

Commented `PATCHED FOR THIS TEMPLATE` at each site. Re-apply when bumping;
revisit the guard when NetBSD's base GCC moves past 11, and the loops when
upstream stops a pass that moves nothing (`tests/ui_layout_test.cpp`, "an
image too tall for any window lays out", says whether it does).
