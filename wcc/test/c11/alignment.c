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

static _Thread_local char odd_local = 6;
static _Thread_local _Alignas(64) char local_line = 7;
static _Thread_local char odd_local_zero;
static _Thread_local _Alignas(64) char local_zero_line;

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
  printf("%d %d\n", OFF(local_line, 64), OFF(local_zero_line, 64));
  printf("%d %d %d %d %d\n", odd_data, cache_line, shared_page, more_data, page);
  printf("%d %d %d\n", odd_local, local_line, odd_zero + more_zero + odd_local_zero);
  printf("%d\n", automatic(9));
  return 0;
}
