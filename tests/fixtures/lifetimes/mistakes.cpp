// Every function here keeps a view, a reference or a span of something of the framework's for
// longer than that something lives: what RMP_LIFETIMEBOUND and the other attributes of
// rmp/config.h are there to have a compiler say. tools/lifetime_check.py compiles this file
// with the Clang on PATH and with clang-tidy, and never links it.
//
// `// SEEN n` is on the line the compiler has to point at, and n is the first Clang that does:
// 14, the oldest this was tried with, or a later one: from 22, an analysis that follows a
// pointer through assignments and scopes. `// UNSEEN why` is a mistake nobody reports yet, here
// so that the day one does, it is written down.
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
#include <span>
#include <string>
#include <string_view>

void use(std::string_view text);
void use(int number);
rmp::Value load_game(); // a game's own helper: a save, by value

// ---- the thing died on the line that made it ----------------------------------------------

void the_name_of_a_texture_nobody_holds() {
    std::string_view name = rmp::assets::load_texture("coin.png").name(); // SEEN 14
    use(name);
}

void a_text_of_a_save_that_is_gone() {
    std::string_view who = load_game()["player"]["name"].as_string(); // SEEN 14
    use(who);
}

void a_key_of_a_save_that_is_gone() {
    std::string_view key = load_game().key(0); // SEEN 14
    use(key);
}

void a_fallback_that_is_gone(const rmp::Value &save, int player) {
    std::string_view name =
        save["name"].as_string("Player " + std::to_string(player)); // SEEN 20
    use(name);
}

void a_fallback_of_a_map_object(const rmp::MapObject &object, int number) {
    std::string_view name =
        object.property_string("name", "npc" + std::to_string(number)); // SEEN 20
    use(name);
}

void the_key_of_a_text_that_is_gone() {
    std::string_view key = rmp::Text("Play").key(); // SEEN 14
    use(key);
}

void the_name_of_a_sound_that_is_gone() {
    std::string_view name = rmp::ui::SoundName("click").view(); // SEEN 14
    use(name);
}

void a_loop_over_a_sheet_that_is_gone() {
    // C++20: what the loop runs over is kept, and the sheet it came from is not.
    for (const rmp::SheetTag &tag :
         rmp::assets::load_sheet("hero.aseprite").raw().tags) { // SEEN 14
        use(tag.name);
    }
}

void a_tag_of_a_sheet_that_is_gone() {
    const rmp::SheetTag &tag =
        rmp::assets::load_sheet("hero.aseprite").raw().tag(0); // SEEN 14
    use(tag.name);
}

void the_level_of_a_map_that_is_gone() {
    std::string_view level = rmp::assets::load_map("world.ldtk").level(); // SEEN 14
    use(level);
}

// ---- returned from the function that owned it ---------------------------------------------

std::string_view a_text_of_a_local_save() {
    rmp::Value save = load_game();
    return save["name"].as_string(); // UNSEEN a Ref reads the save, not itself
}

const rmp::Value &a_piece_of_a_local_save() {
    rmp::Value save = load_game();
    return save["player"]; // UNSEEN the same
}

std::span<const rmp::TextArg> the_arguments_of_a_local_text() {
    rmp::Text lives("Lives: {n}", { { "n", 3 } });
    return lives.args(); // SEEN 14
}

std::string_view the_command_of_a_local_dialogue() {
    rmp::Dialogue talk;
    return talk.command(); // SEEN 14
}

const rmp::DialogueLine &the_line_of_a_local_dialogue() {
    rmp::Dialogue talk;
    return talk.line(); // SEEN 14
}

std::span<const Vector2> the_path_of_a_local_walker() {
    rmp::behavior::Pathfind walk;
    return walk.path(); // SEEN 14
}

std::string_view the_tag_of_a_local_sprite() {
    rmp::Sprite sprite;
    return sprite.playing(); // SEEN 14
}

// ---- it left its scope first --------------------------------------------------------------

void pairs_of_a_grid_that_left(std::span<const Rectangle> boxes) {
    std::span<const rmp::ecs::Pair> pairs;
    {
        rmp::ecs::Grid grid;
        grid.build(boxes);
        pairs = grid.pairs(); // SEEN 22
    }
    use(static_cast<int>(pairs.size()));
}

void sprites_of_a_batch_that_left() {
    std::span<rmp::ecs::SpriteInstance> sprites;
    {
        rmp::ecs::SpriteBatch crowd;
        crowd.append(3);
        sprites = crowd.sprites(); // SEEN 22
    }
    use(static_cast<int>(sprites.size()));
}

void a_reference_to_an_object_that_left() {
    rmp::Ref<rmp::Object> found;
    {
        rmp::Object local;
        found = rmp::Ref<rmp::Object>(local); // SEEN 23
    }
    use(static_cast<int>(found->position.x));
}

void a_text_of_a_save_that_left() {
    std::string_view name;
    {
        rmp::Value save = load_game();
        name = save.key(0); // SEEN 22
    }
    use(name);
}

// ---- the dialogue outlives what it was told to keep ---------------------------------------

void a_variable_that_left_before_its_dialogue() {
    rmp::Dialogue talk;
    {
        int gold = 3;
        talk.bind("$gold", gold); // SEEN 24
    }
    talk.advance();
}
