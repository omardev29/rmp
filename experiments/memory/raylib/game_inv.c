#ifdef PROVE
#include "raylib_stub.h"
#include "raylib_rest.h"
#else
#include "raylib.h"
#endif
#define ENEMIES 3
typedef struct { Vector2 at; int hp; } Enemy;
static _Bool alive_of(unsigned id) { return alive[id]; }
static _Bool only(unsigned id) { for (unsigned i = 1; i < SLOTS; ++i) if (i != id && alive[i]) return 0; return 1; }
int main(void) {
    InitWindow(800, 450, "game");
    Texture2D ship = LoadTexture("ship.png");
    Enemy enemies[ENEMIES] = { 0 }; int left = ENEMIES; int chosen = 0;
    for (int i = 0; i < ENEMIES; ++i) enemies[i].hp = 2;
    __ESBMC_loop_invariant(chosen >= 0 && chosen < ENEMIES && rl.window == 1 && rl.depth == 0 && (ship.id == 0 || (ship.id < SLOTS && alive_of(ship.id))) && only(ship.id));
    while (!WindowShouldClose()) {
        if (IsKeyPressed(KEY_RIGHT) && chosen < ENEMIES - 1) chosen++;
        if (IsKeyPressed(KEY_LEFT) && chosen > 0) chosen--;
        if (IsKeyPressed(KEY_SPACE) && enemies[chosen].hp > 0) { enemies[chosen].hp--; if (enemies[chosen].hp == 0) left--; }
        BeginDrawing();
        ClearBackground(BLACK);
        for (int i = 0; i < ENEMIES; ++i) if (enemies[i].hp > 0) DrawTextureV(ship, enemies[i].at, WHITE);
        if (left > 0) DrawText("fight", 10, 10, 20, WHITE);
        EndDrawing();
    }
    UnloadTexture(ship);
    CloseWindow();
    return 0;
}
