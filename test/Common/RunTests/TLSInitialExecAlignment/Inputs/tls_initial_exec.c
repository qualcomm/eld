#include <stdio.h>

__attribute__((tls_model("initial-exec")))
__attribute__((aligned(64))) __thread int tls_var = 42;

__attribute__((aligned(64))) __thread int tls_zero;

int main(void) {
  printf("tls_var = %d, tls_zero = %d\n", tls_var, tls_zero);
  return tls_var != 42 || tls_zero != 0;
}
