t=open('game_ok.c').read()
bad={ 'bounds':('chosen < ENEMIES - 1','chosen < ENEMIES'), 'after':('    UnloadTexture(ship);\n    CloseWindow();','    CloseWindow();\n    UnloadTexture(ship);'),
 'outside':('        BeginDrawing();\n        ClearBackground(BLACK);','        ClearBackground(BLACK);\n        BeginDrawing();'), 'leak':('    UnloadTexture(ship);\n',''),
 'late':('if (enemies[chosen].hp == 0) alive--; }','if (enemies[chosen].hp == 0) { alive--; if (alive == 0) UnloadTexture(ship); } }'),
 'early':('    InitWindow(800, 450, "game");\n    Texture2D ship = LoadTexture("ship.png");','    Texture2D ship = LoadTexture("ship.png");\n    InitWindow(800, 450, "game");'),
 'noend':('if (alive > 0) DrawText("fight", 10, 10, 20, WHITE);\n        EndDrawing();','if (alive > 0) { DrawText("fight", 10, 10, 20, WHITE);\n        EndDrawing(); }') }
for k,(a,b) in bad.items():
    assert t.count(a)==1,k; open(f'game_{k}.c','w').write(t.replace(a,b))
