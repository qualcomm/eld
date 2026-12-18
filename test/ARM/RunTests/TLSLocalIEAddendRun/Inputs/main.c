#include <stdio.h>

extern int get_a(void);
extern int get_b(void);

int main(void) {
  printf("a=%d b=%d\n", get_a(), get_b());
  return 0;
}
