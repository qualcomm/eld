__asm__(".symver bar_v1, bar@V1");
int bar_v1(void) { return 4; }

__asm__(".symver hidden_impl, hidden@HIDDEN");
__attribute__((visibility("hidden"))) int hidden_impl(void) { return 5; }
