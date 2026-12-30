__attribute__((section(".tdata.hi"))) __thread long var_hi = 1;
__attribute__((aligned(64), section(".tdata.lo"))) __thread int var_lo = 2;

long bar_hi(void) { return var_hi; }
int bar_lo(void) { return var_lo; }
