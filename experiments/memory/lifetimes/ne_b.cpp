static int *kept;
void keep(int *p) { kept = p; }
void later() { *kept = 99; }
