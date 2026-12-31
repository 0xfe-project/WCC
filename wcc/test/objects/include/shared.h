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
const char *file_static(void);

inline __attribute__((noinline)) int emitted_once(int x) { return x * SCALE; }
inline int either_copy(int x) { return x + SCALE; }
