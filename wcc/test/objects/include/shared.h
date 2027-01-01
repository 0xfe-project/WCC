#ifndef SCALE
#error SCALE comes from the command line
#endif
struct pair { long a; long b; };
struct quad { long f[4]; };
struct dozen { long f[12]; };
struct mixed { float x; int y; double z; };
struct floats { float f[3]; };

extern int counter;
extern const char *const names[3];
extern int (*const table[2])(int);

#define ALIGNED_OBJECTS(owner)                                \
  char owner##_odd_data = 1, owner##_odd_zero;                \
  _Alignas(64) char owner##_line = 2;                         \
  _Alignas(1024) char owner##_page[5] = {3};                  \
  const _Alignas(512) char owner##_constant[3] = {4};         \
  _Alignas(128) char owner##_zero_line;                       \
  _Alignas(2048) char owner##_zero_page[7];
#define MISALIGNMENT(owner)                                                            \
  (int)((unsigned long)&owner##_line % 64 + (unsigned long)owner##_page % 1024 +       \
        (unsigned long)owner##_constant % 512 + (unsigned long)&owner##_zero_line % 128 + \
        (unsigned long)owner##_zero_page % 2048)
extern char library_line, library_page[5], library_zero_line, library_zero_page[7];
extern const char library_constant[3];
int library_misalignment(void);

int increment(int by);
unsigned char narrow(unsigned char a, signed char b, short c, _Bool d);
struct pair make_pair(long a, long b);
struct quad make_quad(struct pair p, long c);
struct dozen make_dozen(struct quad q, int at);
struct mixed make_mixed(struct floats f, struct mixed m);
long many(int a, long b, short c, char d, float e, double f, int g, int h, long i, char j, short k,
          struct dozen l, struct pair m, int n);
int variadic(void);
int replaceable(void);
int replaceable_through_library(void);
struct pair replaceable_pair(void);
long replaceable_pair_through_library(void);
void may_return(void);
int after_may_return(void);
const char *file_static(void);

inline __attribute__((noinline)) int emitted_once(int x) { return x * SCALE; }
inline int either_copy(int x) { return x + SCALE; }
