// src/rmp/app/stretch.cpp's world_viewport(): for ANY window size a float can hold, NaN and infinities too, and any mode.
#include "../../tree/src/rmp/app/stretch.cpp"
float nondet_float(); int nondet_int();
int main() {
    const Vector2 screen{ nondet_float(), nondet_float() };
    const auto mode = static_cast<rmp::app::Stretch>(nondet_int());
    const auto v = rmp::app::detail::world_viewport(mode, screen);
    __ESBMC_assert(v.scale > 0 && std::isfinite(v.scale), "a camera can divide by the scale");
    __ESBMC_assert(std::isfinite(v.area.width) && std::isfinite(v.area.height) && v.area.width >= 0 && v.area.height >= 0, "an area that is a size");
    if (screen.x > 0 && screen.y > 0 && std::isfinite(screen.x) && std::isfinite(screen.y) && screen.x > 1e-30f && screen.y > 1e-30f)
        __ESBMC_assert(v.area.width <= screen.x && v.area.height <= screen.y && v.area.x >= 0 && v.area.y >= 0, "inside the window");
    return 0;
}
