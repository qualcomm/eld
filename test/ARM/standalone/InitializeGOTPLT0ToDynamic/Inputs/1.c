int a = 10;
extern int _DYNAMIC;
extern int bar(void);
int foo() { return a + (int)&_DYNAMIC + bar(); }
