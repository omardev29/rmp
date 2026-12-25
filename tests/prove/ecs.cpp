// The data-oriented side's grid, and a box moved against a map.
#include "prove.h"

// The map is any map: solid here and not there, as it likes, and a different answer each time.
#include <rmp/tilemap.h>
bool rmp::Tilemap::solid_in(Rectangle) const { return any<bool>(); }

#include "rmp/ecs/ecs.cpp"

// PROVES src/rmp/ecs/ecs.cpp: usable, cell_floor, span_of
// WITH TEXT 4 ITEMS 2 UNWIND 4
// BREAKS src/rmp/ecs/ecs.cpp: `const bool in_range = f >= -END && f < END;` -> `const bool in_range = f > -END - 1 && f <= END;`
void prove_a_box_is_in_cells_an_int_holds() {
    const Rectangle box{ any<float>(), any<float>(), any<float>(), any<float>() };
    const float cell = any<float>();
    RMP_GIVEN(cell >= 8 && cell <= 4e18f);
    if (!rmp::ecs::usable(box)) return;
    const auto span = rmp::ecs::span_of(box, cell);
    (void)span; // the claim is in cell_floor(): what it converts fits
}

// PROVES src/rmp/ecs/ecs.cpp: overlap
// WITH TEXT 4 ITEMS 2 UNWIND 4
// BREAKS src/rmp/ecs/ecs.cpp: `return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&` -> `return a.x <= b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&`
// IKOS intervals
// IKOS BREAKS src/rmp/ecs/ecs.cpp: `a.y < b.y + b.height &&\n        b.y < a.y + a.height;` -> `a.y < b.y + b.height &&\n        b.y < a.y + (&a + 1)->height;`
void prove_overlap_has_no_order() {
    const Rectangle a{ any<float>(), any<float>(), any<float>(), any<float>() };
    const Rectangle b{ any<float>(), any<float>(), any<float>(), any<float>() };
    RMP_HOLDS(rmp::ecs::overlap(a, b) == rmp::ecs::overlap(b, a), "the same both ways");
}

// The pairs come out in order and the same ones, in place: every list of up to three of the three
// pairs that three boxes make, one after another.
// PROVES src/rmp/ecs/ecs.cpp: order_pairs
// WITH TEXT 4 ITEMS 4 UNWIND 30
// BREAKS src/rmp/ecs/ecs.cpp: `g.firsts.assign(n + 1, 0);` -> `g.firsts.assign(n - 1, 0);`
void prove_pairs_come_out_in_order() {
    const std::uint32_t first[3] = { 0, 0, 1 };
    const std::uint32_t second[3] = { 1, 2, 2 };
    for (int count = 0; count <= 3; ++count) {
        for (int which = 0; which < 27; ++which) {
            rmp::ecs::detail::GridData g;
            g.boxes.resize(3);
            std::uint32_t sum = 0;
            for (int i = 0, rest = which; i < count; ++i, rest /= 3) {
                g.pairs.push_back({ first[rest % 3], second[rest % 3] });
                sum += first[rest % 3] * 10 + second[rest % 3];
            }
            rmp::ecs::order_pairs(g);
            RMP_HOLDS(static_cast<int>(g.pairs.size()) == count, "as many as there were");
            for (std::size_t i = 0; i < g.pairs.size(); ++i) {
                const auto &p = g.pairs[i];
                sum -= p.a * 10 + p.b;
                if (i == 0) continue;
                const auto &q = g.pairs[i - 1];
                RMP_HOLDS(q.a < p.a || (q.a == p.a && q.b <= p.b), "in order");
            }
            RMP_HOLDS(sum == 0, "the same ones");
        }
    }
}
