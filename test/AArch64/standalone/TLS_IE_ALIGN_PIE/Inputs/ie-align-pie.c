__attribute__((aligned(64))) __thread int big = 42;
int foo(void) { return big; }
