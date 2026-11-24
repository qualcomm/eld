int aaa(void) { return 1; }
int bbb(void) __attribute__((section(".text.custom")));
int bbb(void) { return 2; }
int alias_bbb(void) __attribute__((alias("bbb")));
int ccc(void) { return 3; }
static int local(void) { return 4; }
int unlisted_first(void) { return 5; }
int unlisted_second(void) { return 6; }
int extra(void);

volatile int data_first __attribute__((section(".data.data_first"))) = 11;
volatile int data_second __attribute__((section(".data.data_second"))) = 22;

int main(void) {
  return aaa() + bbb() + ccc() + local() + unlisted_first() +
         unlisted_second() + extra() + data_first + data_second;
}
