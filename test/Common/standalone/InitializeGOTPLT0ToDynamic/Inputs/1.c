int a = 10;
extern int _DYNAMIC;
extern int bar(void);
int foo() { return a + (int)(long)(&_DYNAMIC) + bar(); }
