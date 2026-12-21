__asm__(".symver foo_ref, foo@V1");
extern int foo_ref(void);
int call_foo(void) { return foo_ref(); }
