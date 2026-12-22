// Every function here is right. A warning on any line is a false alarm.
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
#include <raylib.h>
#include <string>
#include <string_view>
using namespace std::string_literals;
void use(std::string_view); void use(const std::string &); void use(int); void use(float); void use(const rmp::Value &);
rmp::Value load_game();
void g01() { rmp::Texture t = rmp::assets::load_texture("a.png"); std::string_view n = t.name(); use(n); DrawTexture(t, 0, 0, WHITE); }
void g02() { rmp::Value v = load_game(); std::string_view who = v["player"]["name"].as_string(); use(who); }     // the Ref is a temporary, the text is v's
void g03() { rmp::Value v = load_game(); const rmp::Value &p = v["player"]; use(p["hp"].as_int()); }
void g04() { rmp::Value v = load_game(); auto p = v["player"]; p["hp"] = 3; use(p["hp"].as_int()); }
void g05() { use(load_game()["player"]["name"].as_string()); }                                                     // used within the statement
void g06() { std::string who(load_game()["player"]["name"].as_string()); use(who); }                                 // copied within the statement
void g07(const rmp::Value &v) { std::string_view s = v["name"].as_string("nobody"); use(s); }                        // a literal lives forever
void g08(const rmp::MapObject &o) { std::string_view s = o.property_string("name", "npc"); use(s); }
void g09(rmp::Value &v) { std::string_view key = v.key(0); use(key); for (int i = 0; i < v.size(); ++i) use(v[v.key(i)].as_int()); }
struct Coin : rmp::Object {
    int score = 0;
    void _ready() override { on_click([this](rmp::Object &self) { ++score; self.destroy(); }); on_collision([](rmp::Object &a, rmp::Object &) { a.destroy(); }); }
};
struct Level : rmp::Scene {
    rmp::Handle<Coin> best;
    void _ready() override {
        auto &c = spawn<Coin>({ .position = { 1, 2 } }); c.velocity = { 3, 4 }; best = c.handle<Coin>();
        auto &hp = c.add<rmp::behavior::Health>(); hp.hp = 3;
        if (auto h = c.get<rmp::behavior::Health>()) h->hp -= 1;
        map = rmp::assets::load_map("w.ldtk"); std::string_view l = map.level(); use(l);
        map.on_object("door", [](rmp::Scene &s, const rmp::MapObject &o) { s.spawn({ .position = o.position }); });
        if (auto hit = raycast({ .from = { 0, 0 }, .to = { 9, 9 } })) use(hit.point.x);
    }
    void _update(float) override { if (best) best->velocity.x += 1; if (auto b = best.get()) b->score += 1; }
};
std::string_view g10(const rmp::Text &t) { return t.key(); }
std::string_view g11(const rmp::Value &v) { return v["name"].as_string(); }
const rmp::Value &g12(const rmp::Value &v) { return v["a"]["b"]; }
void g13() { rmp::ecs::Grid g; std::vector<Rectangle> boxes(3); g.build(boxes); for (auto [a, b] : g.pairs()) use(int(a + b)); }
void g14() { rmp::ui::text(rmp::Text("Lives: {n}", { { "n", 3 } })); if (rmp::ui::button("Play"s)) use(1); }
void g15() { rmp::SpriteSheet s = rmp::assets::load_sheet("p.aseprite"); for (const rmp::SheetTag &t : s.raw().tags) use(t.name); const auto &f = s.raw().frame(0); use(f.seconds); }
void g16(rmp::Object &o) { rmp::Ref<rmp::behavior::Health> h = o.get<rmp::behavior::Health>(); if (h) { int &hp = h->hp; hp = 2; } }
std::string g17() { rmp::Value v = load_game(); return std::string(v["name"].as_string("x")); }
rmp::Value g18() { rmp::Value v = load_game(); return v["player"]; }                                               // a copy leaves
