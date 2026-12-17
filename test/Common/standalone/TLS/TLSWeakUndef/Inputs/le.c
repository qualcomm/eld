extern __attribute__((weak)) __thread int w;
int foo_le(void) { return w; }
