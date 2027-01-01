int printf(const char *, ...);

#define SLOT_8158 1
#define SLOT_21450 1
#define SLOT_47696 1
#undef SLOT_8158
#define SLOT_21450 1
#undef SLOT_21450

#ifdef SLOT_21450
enum { STILL_DEFINED = 1 };
#else
enum { STILL_DEFINED = 0 };
#endif

int main(void) {
  printf("%d %d\n", STILL_DEFINED, SLOT_47696);
  return 0;
}
