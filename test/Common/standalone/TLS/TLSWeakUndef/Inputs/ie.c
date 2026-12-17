extern __attribute__((weak)) __thread int w;
int foo_ie(void) { return w; }
