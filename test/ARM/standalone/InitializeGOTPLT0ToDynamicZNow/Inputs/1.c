int a = 10;
extern int bar(void);
int foo() { return a + bar(); }
