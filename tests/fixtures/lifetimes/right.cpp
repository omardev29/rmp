// Every function here is right: a warning on any line of this file is a false alarm, and
// tools/lifetime_check.py fails on it. They are the shapes a game uses all the time, next to the
// wrong ones of mistakes.cpp.
#include <raylib.h>
#include <rmp/assets.h>
#include <rmp/behavior.h>
#include <rmp/dialogue.h>
#include <rmp/ecs.h>
#include <rmp/object.h>
#include <rmp/save.h>
#include <rmp/scene.h>
#include <rmp/text.h>
#include <rmp/tilemap.h>
#include <rmp/ui.h>
#include <string>
#include <string_view>
#include <vector>

void use(std::string_view text);
void use(int number);
rmp::Value load_game();

void a_texture_held_while_its_name_is_used() {
    const rmp::Texture coin = rmp::assets::load_texture("coin.png");
    const std::string_view name = coin.name();
    use(name);
    DrawTexture(coin, 0, 0, WHITE);
}

// The path is a temporary; the text it found is the save's.
void a_text_of_a_save_that_is_kept() {
    rmp::Value save = load_game();
    const std::string_view who = save["player"]["name"].as_string();
    use(who);
}

void a_piece_of_a_save_that_is_kept() {
    rmp::Value save = load_game();
    const rmp::Value &player = save["player"];
    use(player["hp"].as_int());
    auto there = save["player"];
    there["hp"] = 3;
    use(there["hp"].as_int());
}

// A piece of a save nobody kept is a Value of its own.
void a_piece_of_a_save_nobody_kept() {
    const rmp::Value &player = load_game()["player"];
    use(player["hp"].as_int());
    auto also = load_game()["player"];
    also["hp"] = 3;
    use(also["hp"].as_int());
    const int hp = load_game()["player"]["hp"].as_int();
    use(hp);
}

void used_or_copied_on_the_line_that_made_it() {
    use(load_game()["player"]["name"].as_string());
    const std::string who(load_game()["player"]["name"].as_string());
    use(who);
}

void a_literal_as_the_fallback(const rmp::Value &save, const rmp::MapObject &object) {
    const std::string_view name = save["name"].as_string("nobody");
    use(name);
    const std::string_view kind = object.property_string("kind", "npc");
    use(kind);
}

void a_walk_over_the_keys(const rmp::Value &save) {
    for (int i = 0; i < save.size(); ++i) use(save[save.key(i)].as_int());
}

std::string_view a_view_of_what_the_caller_holds(const rmp::Text &text) {
    return text.key();
}
std::string_view a_text_of_the_callers_save(const rmp::Value &save) {
    return save["name"].as_string();
}
const rmp::Value &deep_in_the_callers_save(const rmp::Value &save) {
    return save["a"]["b"];
}

std::string a_copy_leaves_the_function() {
    rmp::Value save = load_game();
    return std::string(save["name"].as_string("nobody"));
}

rmp::Value a_piece_by_value_leaves_the_function() {
    rmp::Value save = load_game();
    return save["player"];
}

struct Coin : rmp::Object {
    int score = 0;
    void _ready() override {
        on_click([this](rmp::Object &self) {
            ++score;
            self.destroy();
        });
        on_collision([](rmp::Object &coin, rmp::Object &) { coin.destroy(); });
    }
};

struct Level : rmp::Scene {
    rmp::Handle<Coin> best;
    int gold = 0;
    rmp::Dialogue talk;
    void _ready() override {
        auto &coin = spawn<Coin>({ .position = { 1, 2 } });
        coin.velocity = { 3, 4 };
        best = coin.handle<Coin>();
        coin.add<rmp::behavior::Health>().hp = 3;
        if (auto health = coin.get<rmp::behavior::Health>()) health->hp -= 1;
        map = rmp::assets::load_map("world.ldtk");
        const std::string_view level = map.level();
        use(level);
        map.on_object("door", [](rmp::Scene &scene, const rmp::MapObject &door) {
            scene.spawn({ .position = door.position });
        });
        if (auto hit = raycast({ .from = { 0, 0 }, .to = { 9, 9 } })) {
            use(static_cast<int>(hit.point.x));
        }
        talk.bind("$gold", gold);
        talk.advance();
        use(talk.line().text);
    }
    void _update(float) override {
        if (best) best->velocity.x += 1;
        if (auto coin = best.get()) coin->score += 1;
    }
};

void pairs_while_the_grid_lives(const std::vector<Rectangle> &boxes) {
    rmp::ecs::Grid grid;
    grid.build(boxes);
    for (const auto &[a, b] : grid.pairs()) use(static_cast<int>(a + b));
}

void a_temporary_text_and_string_in_the_ui(int lives) {
    rmp::ui::text(rmp::Text("Lives: {n}", { { "n", lives } }));
    if (rmp::ui::button("Player " + std::to_string(lives))) use(1);
}

void a_loop_over_a_sheet_that_is_kept() {
    const rmp::SpriteSheet sheet = rmp::assets::load_sheet("hero.aseprite");
    for (const rmp::SheetTag &tag : sheet.raw().tags) use(tag.name);
    const auto &frame = sheet.raw().frame(0);
    use(static_cast<int>(frame.seconds));
}

void a_reference_through_a_ref(rmp::Object &object) {
    const rmp::Ref<rmp::behavior::Health> health = object.get<rmp::behavior::Health>();
    if (health) {
        int &hp = health->hp;
        hp = 2;
    }
}
