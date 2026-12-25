// What a frame of the interface keeps its texts in, and the pixels a size of the design is.
#include "prove.h"
#include "rmp/ui/context.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// PROVES src/rmp/ui/context.cpp: whole_pixels_up_to, whole_pixels, font_px
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/context.cpp: `if (pixels >= 0.0f && pixels <= most) return static_cast<uint16_t>(pixels);` -> `if (pixels <= most) return static_cast<uint16_t>(pixels);`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/context.cpp: `const float pixels = design_units * ui_scale();\n    if (std::isfinite(pixels)` -> `float pixels;\n    if (std::isfinite(pixels)`
void prove_a_length_is_one_that_clay_can_keep() {
    const float most = any_of(1.0f, 65535.0f);
    const float asked = any<float>();
    const uint16_t pixels = whole_pixels_up_to(asked, most);
    RMP_HOLDS(static_cast<float>(pixels) <= most, "no more than there may be");
    if (asked >= 0 && asked <= most) {
        RMP_HOLDS(static_cast<float>(pixels) <= asked &&
                      asked - static_cast<float>(pixels) < 1,
                  "the whole of it");
    }
    RMP_HOLDS(whole_pixels(asked) == whole_pixels_up_to(asked, 65535),
              "up to all there are");
    RMP_HOLDS(static_cast<float>(font_px(any<float>())) <= MAX_FONT_PIXELS,
              "a letter there is");
}

// PROVES src/rmp/ui/context.cpp: frame_alloc
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/context.cpp: `if (aligned + static_cast<int>(bytes) > ARENA_SIZE) return nullptr;` -> ``
// BREAKS src/rmp/ui/context.cpp: `const int aligned = (text_arena.used + 7) & ~7;` -> `const int aligned = text_arena.used;`
void prove_a_frame_never_gives_out_past_its_own_memory() {
    text_arena.used = any_of(0, ARENA_SIZE);
    const int before = text_arena.used;
    const std::size_t bytes = any_of<std::size_t>(0, 4096);
    const auto *place = static_cast<char *>(frame_alloc(bytes));
    if (place != nullptr) {
        const auto at = place - text_arena.bytes.data();
        RMP_HOLDS(at >= before && at % 8 == 0,
                  "after what was there, where any type can be");
        RMP_HOLDS(static_cast<int>(at) + static_cast<int>(bytes) == text_arena.used,
                  "which is in use now");
    }
    RMP_HOLDS(text_arena.used >= before && text_arena.used <= ARENA_SIZE,
              "all of it inside");
}

// PROVES src/rmp/ui/context.cpp: cut_to, inside_box
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/context.cpp: `if (right <= left || bottom <= top) return Clay_BoundingBox{ 0, 0, 0, 0 };` -> ``
// IKOS intervals
// IKOS BREAKS src/rmp/ui/context.cpp: `const float left = box.x > clip.x ? box.x : clip.x;` -> `const float left = box.x > clip.x ? box.x : (&clip + 1)->x;`
void prove_what_is_cut_is_inside_what_cuts_it() {
    const auto whole = [] { return static_cast<float>(any_of(-60, 60)); };
    const auto size = [] { return static_cast<float>(any_of(0, 60)); };
    const Clay_BoundingBox box{ whole(), whole(), size(), size() };
    const Clay_BoundingBox clip{ whole(), whole(), size(), size() };
    const Clay_BoundingBox cut = cut_to(box, clip);
    RMP_HOLDS(cut.width >= 0 && cut.height >= 0, "a box");
    const Clay_Vector2 point{ whole(), whole() };
    if (cut.width > 0 && cut.height > 0 && inside_box(point, cut)) {
        RMP_HOLDS(inside_box(point, box) && inside_box(point, clip),
                  "what is in it is in both");
    }
}

// PROVES src/rmp/ui/context.cpp: into_view
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/context.cpp: `if (start < outer_start || size > outer_size) return outer_start - start;` -> `if (start < outer_start) return outer_start - start;`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/context.cpp: `const float over = (start + size) - (outer_start + outer_size);\n    return over` -> `float over;\n    return over`
void prove_what_has_the_focus_is_brought_into_view() {
    const auto start = static_cast<float>(any_of(-60, 60));
    const auto size = static_cast<float>(any_of(0, 60));
    const auto outer = static_cast<float>(any_of(-60, 60));
    const auto room = static_cast<float>(any_of(0, 60));
    const float moved = start + into_view(start, size, outer, room);
    RMP_HOLDS(moved >= outer, "it starts inside");
    if (size <= room)
        RMP_HOLDS(moved + size <= outer + room, "and what fits ends inside");
}
