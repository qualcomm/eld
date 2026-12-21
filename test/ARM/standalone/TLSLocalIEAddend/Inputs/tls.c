static __thread int padding __attribute__((used)) = 1;
static __thread int local_initialized[6] = {1};
static __thread int local_zero;
__thread int exported_tls;

int _start(void) { return local_initialized[0] + local_zero + exported_tls; }

int repeat(void) { return local_initialized[0]; }
