// tests/prove/health.cpp
// Whatever the numbers are, a blow takes life and gives none.
#include "prove.h"
#include "objects/health.cpp"

void prove_a_hit_never_heals() {
    const int life = any_of(0, 999);
    const int power = any_of(0, 999);
    const int armour = any_of(0, 999);
    const int left = life_after(life, power, armour);
    RMP_HOLDS(left <= life, "a hit gives no life");
}
