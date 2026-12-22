cd /tmp; R=/work/build/examples-check/thirdparty/raylib/raylib/libraylib.a; clang -c -g -I/work/thirdparty/raylib/src /rl/rlcheck.c -o rlcheck.o
for g in ok bounds after outside leak late early noend; do sed 's/WindowShouldClose()/(++frames > 5)/; s/^int main(void) {/static int frames;\nint main(void) {/; s/"ship.png"/"\/work\/tests\/e2e\/golden\/games\/01_pong\/"SHOT/' /rl/game_$g.c > g.c
 clang -g -fsanitize=address,undefined -DSHOT="\"$(ls /work/tests/e2e/golden/games/01_pong | head -1)\"" -I/work/thirdparty/raylib/src g.c rlcheck.o @/rl/wrap.txt $R -lm -o g 2>e.txt || { echo "$g: $(grep -m1 error e.txt)"; continue; }
 timeout 60 ./g > o.txt 2>&1; echo "$g: exit $? | $(grep '^RLCHECK' o.txt | grep -v 'DONE' | sort | uniq -c | head -2 | tr '\n' ';' | cut -c1-170)"; done
