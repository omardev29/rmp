// ---------------------------------------------------------------------------
// examples/input/02_events/src/main.cpp
//
// _input(): being told that something was pressed, instead of asking every
// frame. A hero that jumps, cards that take the click from whatever is under
// them, a table that gets the clicks no card wanted, and a "press the new key"
// screen.
//
// Run it: `rmp example 02_events`.
// ---------------------------------------------------------------------------

#include <rmp/app.h>
#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

namespace {

constexpr float FLOOR = 400;
constexpr float JUMP_SPEED = 520;
constexpr float ZOOM_STEP = 0.1f;
constexpr Color FACE_DOWN{ 60, 72, 110, 255 };
constexpr Color FACE_UP{ 232, 200, 110, 255 };

// "Press the new key": whatever is pressed next -- a key, a button of the mouse
// or the gamepad, a stick -- is what jumps from now on.
class NewKeyScene : public rmp::Scene {
public:
    void _input(const rmp::input::Event &event) override {
        const auto chosen = event.just_pressed();
        if (!chosen) return; // the release of what opened this screen
        rmp::input::action("jump", *chosen);
        pop();
    }
    void _draw() override {
        rmp::ui::overlay([] { rmp::ui::text("Press the new key to jump"); });
    }
};

class Hero : public rmp::Object {
public:
    int jumps = 0;

    void _ready() override {
        shape = rmp::circle(18);
        shape.color = SKYBLUE;
        gravity_scale = 1;
    }
    // Called when something is pressed or let go, and at no other time. Let go
    // early, the jump is a short one.
    void _input(const rmp::input::Event &event) override {
        if (event.just_pressed("jump") && position.y >= FLOOR) {
            velocity.y = -JUMP_SPEED;
            ++jumps;
        }
        if (event.just_released("jump") && velocity.y < 0) velocity.y *= 0.4f;
    }
    // What is HELD is not an event: walking stays where it was.
    void _update(float /*delta*/) override {
        velocity.x = rmp::input::axis() * 220;
        // Falling, and not merely below: _input() ran first, and a hero on the
        // floor that was just told to jump is on their way up.
        if (position.y > FLOOR && velocity.y >= 0) {
            position.y = FLOOR;
            velocity.y = 0;
        }
    }
};

// doc-region: card
class Card : public rmp::Object {
public:
    void _ready() override { shape = rmp::rect({ 110, 150 }); }
    // The card drawn last hears it first. The one that takes the click consumes
    // it, so the card under it does not turn over too, and the table never knows.
    void _input(const rmp::input::Event &event) override {
        if (!event.just_pressed(MOUSE_BUTTON_LEFT)) return;
        if (!CheckCollisionPointRec(rmp::input::pointer(), world_bounds())) return;
        _face_up = !_face_up;
        event.consume();
    }
    void _update(float /*delta*/) override {
        shape.color = _face_up ? FACE_UP : FACE_DOWN;
    }
    void _draw() override { DrawRectangleLinesEx(world_bounds(), 2, RAYWHITE); }

private:
    bool _face_up = false;
};
// doc-region-end: card

class TableScene : public rmp::Scene {
public:
    void _ready() override {
        rmp::input::action("jump", KEY_SPACE, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        rmp::input::action("new_key", KEY_K, GAMEPAD_BUTTON_MIDDLE_RIGHT);
        for (int i = 0; i < 3; ++i) {
            const float along = static_cast<float>(i) * 70;
            spawn<Card>({ .position = { 330 + along, 170 + along / 4 }, .layer = i });
        }
        _hero = spawn<Hero>({ .position = { 140, FLOOR }, .layer = 5 }).handle<Hero>();
    }
    // After its objects: what gets here, none of them consumed.
    void _input(const rmp::input::Event &event) override {
        if (event.just_pressed("new_key")) push<NewKeyScene>();
        if (event.just_pressed(MOUSE_BUTTON_LEFT)) ++_table_clicks;
        if (event.wheel() != 0) camera.zoom += ZOOM_STEP * event.wheel();
    }
    void _draw() override {
        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT });
        // Which picture to draw beside the action: the one of what the player
        // has in their hands.
        rmp::ui::text(rmp::input::using_gamepad() ? "Start: another key to jump"
                                                  : "K: another key to jump");
        rmp::ui::text(TextFormat("%d jumps", _hero ? _hero->jumps : 0));
        rmp::ui::text(TextFormat("%d clicks on the table", _table_clicks));
        rmp::ui::end();
    }

private:
    rmp::Handle<Hero> _hero;
    int _table_clicks = 0;
};

} // namespace

RMP_GAME(TableScene);
