__thread int tls_var = 1;

int _start(void) { return tls_var; }

// Satisfy the ARM thread-pointer helper without linking a runtime library.
#ifdef __arm__
void *__aeabi_read_tp(void) { return 0; }
#endif
