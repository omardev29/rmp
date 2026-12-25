// The broad phase: which cell a box is in, and the pairs in order.
#include "prove.h"
#include "rmp/scene/collision.cpp"

// A coordinate becomes a cell only when an int holds it.
// PROVES src/rmp/scene/collision.cpp: cell_floor, span_of
// WITH TEXT 4 ITEMS 4 UNWIND 6
// BREAKS src/rmp/scene/collision.cpp: `const bool in_range = f >= -END && f < END; // false for a NaN, too` -> `const bool in_range = f >= -END && f <= END;`
void prove_a_cell_is_an_int_or_none() {
    const float cell = any<float>();
    RMP_GIVEN(cell >= 8 && cell <= 4e18f);
    const auto span =
        rmp::span_of(any<float>(), any<float>(), any<float>(), any<float>(), cell);
    (void)span;
}

// Two boxes overlap or do not whichever is asked first, and never when a side is not a number.
// PROVES src/rmp/scene/collision.cpp: boxes_overlap
// WITH TEXT 4 ITEMS 4 UNWIND 6
// BREAKS src/rmp/scene/collision.cpp: `return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&` -> `return a.x <= b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&`
// IKOS intervals
// IKOS BREAKS src/rmp/scene/collision.cpp: `a.y < b.y + b.height &&\n        b.y < a.y + a.height;` -> `a.y < b.y + b.height &&\n        b.y < a.y + (&a + 1)->height;`
void prove_overlap_has_no_order() {
    const Rectangle a{ any<float>(), any<float>(), any<float>(), any<float>() };
    const Rectangle b{ any<float>(), any<float>(), any<float>(), any<float>() };
    RMP_HOLDS(rmp::boxes_overlap(a, b) == rmp::boxes_overlap(b, a), "the same both ways");
    if (std::isnan(a.x) || std::isnan(b.width)) {
        RMP_HOLDS(!rmp::boxes_overlap(a, b), "nothing touches what is nowhere");
    }
}

// The pairs come out in order, the same ones, with no write past what counts them: every list of up
// to three of the three pairs that three objects make, one after another.
// PROVES src/rmp/scene/collision.cpp: order_pairs
// WITH TEXT 4 ITEMS 4 UNWIND 30
// BREAKS src/rmp/scene/collision.cpp: `[](const Pair &x, const Pair &y) { return x.b < y.b; });` -> `[](const Pair &x, const Pair &y) { return x.b > y.b; });`
// BREAKS src/rmp/scene/collision.cpp: `firsts.assign(static_cast<std::size_t>(objects) + 1, 0);` -> `firsts.assign(static_cast<std::size_t>(objects) - 1, 0);`
void prove_pairs_come_out_in_order() {
    const rmp::Pair all[3] = { { 0, 1 }, { 0, 2 }, { 1, 2 } };
    for (int count = 0; count <= 3; ++count) {
        for (int which = 0; which < 27; ++which) {
            std::vector<rmp::Pair> pairs;
            int sum = 0;
            for (int i = 0, rest = which; i < count; ++i, rest /= 3) {
                pairs.push_back(all[rest % 3]);
                sum += all[rest % 3].a * 10 + all[rest % 3].b;
            }
            rmp::order_pairs(pairs, 3);
            RMP_HOLDS(static_cast<int>(pairs.size()) == count, "as many as there were");
            for (std::size_t i = 0; i < pairs.size(); ++i) {
                sum -= pairs[i].a * 10 + pairs[i].b;
                if (i == 0) continue;
                RMP_HOLDS(
                    pairs[i - 1].a < pairs[i].a ||
                        (pairs[i - 1].a == pairs[i].a && pairs[i - 1].b <= pairs[i].b),
                    "in order");
            }
            RMP_HOLDS(sum == 0, "the same ones");
        }
    }
}
