// ---------------------------------------------------------------------------
// examples/ecs/01_crowd/src/main.cpp
//
// Three thousand dots and not one rmp::Object: a crowd kept the data-oriented
// way, as a structure of arrays -- one std::vector per field, dot i being
// field i of each -- moved in one loop, collided through rmp::ecs::Grid and
// drawn by rmp::ecs::SpriteBatch in one draw call. It is what a game does when
// a profile says its objects ARE the frame: particles, bullets, an army.
//
// Space adds a thousand more. Two dots that touch bounce apart and glow.
//
// Run it: `rmp example 01_crowd`.
// ---------------------------------------------------------------------------

#include <rmp/app.h>
#include <rmp/ecs.h>
#include <rmp/input.h>
#include <rmp/random.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

#include <cstddef>
#include <utility>
#include <vector>

namespace {

constexpr int START = 3000;
constexpr int MORE = 1000;
constexpr float SIZE = 5;
constexpr float SPEED = 60;
constexpr float GLOW = 0.4f; // seconds a dot glows after it is hit
constexpr Color DOT{ 80, 170, 255, 255 };
constexpr Color HIT{ 255, 240, 200, 255 };
constexpr auto WIDTH = static_cast<float>(RMP_WINDOW_WIDTH);
constexpr auto HEIGHT = static_cast<float>(RMP_WINDOW_HEIGHT);

// Back inside the window, going the other way along that axis.
void bounce(float &at, float &speed, float most) {
    if (at < 0) {
        at = 0;
        speed = -speed;
    } else if (at > most) {
        at = most;
        speed = -speed;
    }
}

} // namespace

class CrowdScene : public rmp::Scene {
public:
    void _ready() override {
        background = Color{ 18, 20, 28, 255 };
        rmp::input::action("more", KEY_SPACE, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        add(START);
    }

    void _update(float delta) override {
        if (rmp::input::just_pressed("more")) add(MORE);
        move(delta);
        collide();
    }

    void _draw() override {
        _batch.clear();
        for (std::size_t i = 0; i < _position.size(); ++i) {
            _batch.add({ .position = _position[i],
                         .size = { SIZE, SIZE },
                         .tint = _glow[i] > 0 ? HIT : DOT });
        }
        _batch.draw(); // rectangles: no texture

        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT });
        rmp::ui::text(TextFormat("%d dots, %d touching",
                                 static_cast<int>(_position.size()), _touching));
        rmp::ui::end();
    }

private:
    void add(int count) {
        for (int i = 0; i < count; ++i) {
            _position.push_back({ rmp::random::range(0.0f, WIDTH - SIZE),
                                  rmp::random::range(0.0f, HEIGHT - SIZE) });
            const Vector2 heading = rmp::random::direction();
            _velocity.push_back({ heading.x * SPEED, heading.y * SPEED });
            _glow.push_back(0);
        }
    }

    // One loop over plain arrays: what the processor does best.
    void move(float delta) {
        for (std::size_t i = 0; i < _position.size(); ++i) {
            _position[i].x += _velocity[i].x * delta;
            _position[i].y += _velocity[i].y * delta;
            bounce(_position[i].x, _velocity[i].x, WIDTH - SIZE);
            bounce(_position[i].y, _velocity[i].y, HEIGHT - SIZE);
            _glow[i] -= delta;
        }
    }

    // The grid finds the pairs that touch; the game decides what touching does.
    void collide() {
        _boxes.clear();
        for (const Vector2 &p : _position) _boxes.push_back({ p.x, p.y, SIZE, SIZE });
        _grid.build(_boxes);
        _touching = 0;
        for (const rmp::ecs::Pair &pair : _grid.pairs()) {
            _glow[pair.a] = GLOW;
            _glow[pair.b] = GLOW;
            // Apart: each takes the other's velocity.
            std::swap(_velocity[pair.a], _velocity[pair.b]);
            ++_touching;
        }
    }

    // The crowd: dot i is field i of every array.
    std::vector<Vector2> _position;
    std::vector<Vector2> _velocity;
    std::vector<float> _glow;

    std::vector<Rectangle> _boxes; // kept, so a steady crowd allocates nothing
    rmp::ecs::Grid _grid;
    rmp::ecs::SpriteBatch _batch;
    int _touching = 0;
};

RMP_GAME(CrowdScene);
