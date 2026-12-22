#include <stdlib.h>
#include "cJSON.h"
#include "__fc_builtin.h"
#ifndef N
#define N 16
#endif
int main(void) {                       // ANY text of N bytes, read, and freed
    static char buf[N + 1];
    Frama_C_make_unknown(buf, N);
    buf[N] = 0;
    cJSON *j = cJSON_ParseWithLength(buf, N + 1);
    if (j) cJSON_Delete(j);
    return 0;
}
