int printf(const char *, ...);

#ifdef __APPLE__
#define SYMBOL(name) __asm("_" name)
#else
#define SYMBOL(name) __asm__(name)
#endif

int shout(const char *) SYMBOL("puts") __attribute__((unused));
extern int counter SYMBOL("renamed_counter");
int counter = 5;
static int square(int) SYMBOL("renamed_square");
static int square(int x) {
  return x * x;
}
int reports_its_name(int) SYMBOL("renamed_reporter");
int reports_its_name(int x) {
  printf("%s\n", __func__);
  return x + 1;
}

int main(void) {
  shout("through the label");
  counter++;
  printf("%d %d %d\n", counter, square(3), reports_its_name(1));
  return 0;
}
