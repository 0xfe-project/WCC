int printf(const char *, ...);

#define OFF(object, align) (int)((unsigned long)&(object) % (align))

static char odd_data = 1;
static _Alignas(64) char cache_line = 2;
_Alignas(4096) char shared_page = 3;
static char more_data = 4;
static _Alignas(4096) char page = 5;

static const char odd_constant = 8;
static const _Alignas(128) char constant_line[3] = {9};
const _Alignas(2048) char constant_page = 10;

static char odd_zero;
static _Alignas(64) char zero_line;
_Alignas(4096) char shared_zero_page;
static char more_zero;
static _Alignas(4096) char zero_page;
char *pointers[] = {&page, &zero_page};

#ifdef __APPLE__
#define LOADER_ALIGNS_THREAD_LOCALS_TO 16
#else
#define LOADER_ALIGNS_THREAD_LOCALS_TO 64
#endif
static _Thread_local char odd_local = 6;
static _Thread_local _Alignas(64) char local_line = 7;
static _Thread_local char odd_local_zero;
static _Thread_local _Alignas(64) char local_zero_line;

typedef struct { _Alignas(64) int head; char rest[3]; } Line;
typedef struct __attribute__((aligned(128))) { long f[2]; } Block;
struct holder { char odd; Line line; };
Line shared;
static Block initialized = {{1, 2}};
static struct holder holder;
static Block blocks[2];

__attribute__((noinline)) static int past(void *p, int align) { return (int)((unsigned long)p % align); }

static int typed_globals(void) {
  return past(&shared, 64) + past(&initialized, 128) + past(&holder.line, 64) + past(&blocks[1], 128);
}

static int typed_statics(void) {
  static char odd;
  static Line line;
  static Block block = {{3}};
  return odd++ + past(&line, 64) + past(&block, 128);
}

static int aligned_statics(void) {
  static char odd;
  static _Alignas(64) char line[3];
  static _Alignas(4096) int zero;
  static _Alignas(256) int set = 5;
  return odd++ + past(line, 64) + past(&zero, 4096) + past(&set, 256);
}

__attribute__((noinline)) static int aligned_lengths(int n) {
  char odd[n];
  _Alignas(128) char line[n];
  _Alignas(64) int rows[n][n];
  return past(odd, 1) + past(line, 128) + past(rows, 64) + (n > 1 ? aligned_lengths(n - 1) : 0);
}

__attribute__((noinline)) static int typed_locals(int depth) {
  char odd[3];
  _Alignas(32) int number;
  Line line = {depth};
  Block block = {{depth}};
  struct holder inner = {1};
  int off = past(odd, 1) + past(&number, 32) + past(&line, 64) + past(&block, 128) + past(&inner.line, 64) +
            past(&(Line){4}, 64);
  return depth ? off + typed_locals(depth - 1) : off;
}

__attribute__((noinline)) static int typed_lengths(int n) {
  Line lines[n];
  char odd[n];
  Block rows[n][2];
  return past(lines, 64) + past(odd, 1) + past(rows, 128) + (n > 1 ? typed_lengths(n - 1) : 0);
}

__attribute__((noinline)) static void fill(char *p, int n) {
  for (int i = 0; i < n; i++) p[i] = n;
}

__attribute__((noinline)) static int automatic(int depth) {
  char odd[3];
  _Alignas(64) char line[10];
  _Alignas(256) int wide = depth;
  char sized[depth + 1];
  fill(odd, 3);
  fill(line, 10);
  fill(sized, depth + 1);
  fill((char *)&wide, 1);
  int off = OFF(line, 64) + OFF(wide, 256);
  return depth ? off + odd[0] + line[9] + sized[depth] + automatic(depth - 1) : off;
}

int main(void) {
  printf("%d %d %d\n", OFF(cache_line, 64), OFF(shared_page, 4096), OFF(page, 4096));
  printf("%d %d %d\n", OFF(zero_line, 64), OFF(shared_zero_page, 4096), OFF(zero_page, 4096));
  printf("%d %d %d\n", OFF(constant_line, 128), OFF(constant_page, 2048), odd_constant + constant_line[0] + constant_page);
  printf("%d %d\n", OFF(*pointers[0], 4096), OFF(*pointers[1], 4096));
  printf("%d %d\n", OFF(local_line, LOADER_ALIGNS_THREAD_LOCALS_TO), OFF(local_zero_line, LOADER_ALIGNS_THREAD_LOCALS_TO));
  printf("%d %d %d %d %d\n", odd_data, cache_line, shared_page, more_data, page);
  printf("%d %d %d\n", odd_local, local_line, odd_zero + more_zero + odd_local_zero);
  printf("%d\n", automatic(9));
  printf("%d %d\n", aligned_statics(), aligned_lengths(7));
  printf("%d %d %d %d\n", typed_globals(), typed_statics(), typed_locals(7), typed_lengths(7));
  return 0;
}
