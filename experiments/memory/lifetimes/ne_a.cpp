#include <cstdio>
#ifdef ANNOTATE
#define NE [[clang::noescape]]
#else
#define NE
#endif
void keep(int *p NE);     // it keeps p: the attribute is a lie
void later();             // and writes through it
int main() { int hp = 1; keep(&hp); int before = hp; later(); std::printf("hp before %d, after %d\n", before, hp); return 0; }
