static __thread int local_tls = 10;
static int local_data = 20;
int *local_pointer = &local_data;
int get_tls(void) { return local_tls; }
