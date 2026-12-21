/// Two non-exported (local) thread-locals using the initial-exec model.
/// Their GOT entries need distinct TLS-offset addends; if both addends are
/// zero, the two variables alias the same runtime address.
static __thread int local_a = 11;
static __thread int local_b = 22;

int get_a(void) { return local_a; }
int get_b(void) { return local_b; }
