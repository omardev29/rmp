#pragma once
// ---------------------------------------------------------------------------
// rmp::ecs's seam for tests (src/rmp/ecs/ecs.cpp). A game never includes it.
// ---------------------------------------------------------------------------

namespace rmp::ecs::detail {

// Every batch drawn one by one through raylib, as where OpenGL has no
// instances (ES 2.0, the software renderer), even where it has them: so
// tests/ui_render_test.cpp holds both ways to the same pixels on one GPU.
void draw_one_by_one_for_tests(bool one_by_one);

} // namespace rmp::ecs::detail
