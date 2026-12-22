// Every function here is a mistake a player of the framework could write. BAD marks the line a compiler should point at.
#include <rmp/assets.h>
#include <rmp/save.h>
#include <rmp/scene.h>
#include <rmp/object.h>
#include <rmp/text.h>
#include <rmp/tilemap.h>
#include <rmp/ui.h>
#include <rmp/ecs.h>
#include <rmp/dialogue.h>
#include <rmp/behavior.h>
#include <string>
#include <string_view>
#include <span>
#include <vector>
using namespace std::string_literals;
void use(std::string_view); void use(const std::string &); void use(int); void use(float); void use(const rmp::Value &);
rmp::Value load_game();     // a game's own helper, as everybody writes one

void b01() { std::string_view n = rmp::assets::load_texture("a.png").name(); use(n); }                      // BAD 01 the name of a texture nobody holds
void b02() { std::string_view who = load_game()["player"]["name"].as_string(); use(who); }                  // BAD 02 text of a save that is gone
void b03() { const rmp::Value &p = load_game()["player"]; use(p["hp"].as_int()); }                          // BAD 03 a piece of a save that is gone
void b04() { auto p = load_game()["player"]; use(p["hp"].as_int()); }                                       // BAD 04 the same, with auto
void b05(const rmp::Value &v) { std::string_view s = v["name"].as_string("P"s + std::to_string(1)); use(s); } // BAD 05 the fallback is a temporary
void b06(const rmp::MapObject &o) { std::string_view s = o.property_string("name", "npc"s + std::to_string(2)); use(s); } // BAD 06 the same, in a map
void b07() { std::string_view k = rmp::Text("Play").key(); use(k); }                                        // BAD 07
void b08() { std::string_view s = rmp::ui::SoundName("click").view(); use(s); }                             // BAD 08
void b09() { for (const rmp::SheetTag &t : rmp::assets::load_sheet("p.aseprite").raw().tags) use(t.name); }  // BAD 09 a range-for over a temporary (C++20)
void b10() { const rmp::SheetTag &t = rmp::assets::load_sheet("p.aseprite").raw().tag(0); use(t.name); }     // BAD 10
void b11(std::span<const Rectangle> boxes) { std::span<const rmp::ecs::Pair> p; { rmp::ecs::Grid g; g.build(boxes); p = g.pairs(); } use(int(p.size())); } // BAD 11 the grid died first
void b12() { rmp::Ref<rmp::Object> r; { rmp::Object local; r = rmp::Ref<rmp::Object>(local); } use(r->position.x); } // BAD 12
void b13() { std::string_view level = rmp::assets::load_map("w.ldtk").level(); use(level); }                 // BAD 13
void b14() { std::string_view s; { rmp::Value v = load_game(); s = v["name"].as_string(); } use(s); }         // BAD 14 the save's variable died first
std::string_view b15() { rmp::Value v = load_game(); return v["name"].as_string(); }                          // BAD 15 returned from a function
const rmp::Value &b16() { rmp::Value v = load_game(); return v["player"]; }                                   // BAD 16
std::span<const rmp::TextArg> b17() { rmp::Text t("{n}", { { "n", 1 } }); return t.args(); }                   // BAD 17
void b18() { std::span<rmp::ecs::SpriteInstance> s; { rmp::ecs::SpriteBatch b; b.append(3); s = b.sprites(); } use(int(s.size())); } // BAD 18
struct Hud { std::string_view title; Hud(std::string name) : title(name) {} };                                // BAD 19 the player's own class
void b20() { std::string_view key = load_game().key(0); use(key); }                                           // BAD 20
std::string_view b21() { rmp::Dialogue d; return d.command(); }                                                // BAD 21
const rmp::DialogueLine &b22() { rmp::Dialogue d; return d.line(); }                                           // BAD 22
std::span<const Vector2> b23() { rmp::behavior::Pathfind p; return p.path(); }                                 // BAD 23
std::string_view b24() { rmp::Sprite s; return s.playing(); }                                                 // BAD 24
