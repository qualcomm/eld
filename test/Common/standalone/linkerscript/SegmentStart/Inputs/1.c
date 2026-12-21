extern char __executable_start;
int data = 1;
int bss;

int foo() { return data + bss + (unsigned long)&__executable_start; }
