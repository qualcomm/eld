#include <stdio.h>

// .tdata keeps its natural 4-byte alignment; the over-aligned .tbss variable
// raises the PT_TLS alignment to 64.
__thread int tls_var = 42;
__attribute__((aligned(64))) __thread int tls_zero;

int main(void) {
  printf("tls_var = %d, tls_zero = %d\n", tls_var, tls_zero);
  return tls_var != 42 || tls_zero != 0;
}
