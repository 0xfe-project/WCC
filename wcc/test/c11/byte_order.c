#include <stdint.h>
#include <string.h>

int printf(const char *, ...);

typedef struct { int64_t len; const uint8_t *bytes; } Text;

static inline uint64_t word_in_order(const uint8_t *p) {
  uint64_t word;
  memcpy(&word, p, sizeof word);
  return __builtin_bswap64(word);
}

__attribute__((noinline)) static int order(const Text *x, const Text *y) {
  int64_t n = x->len < y->len ? x->len : y->len, i = 0;
  for (; i + 8 <= n; i += 8) {
    uint64_t u = word_in_order(x->bytes + i), v = word_in_order(y->bytes + i);
    if (u != v) return u < v ? -1 : 1;
  }
  for (; i < n; i++)
    if (x->bytes[i] != y->bytes[i]) return x->bytes[i] < y->bytes[i] ? -1 : 1;
  return x->len == y->len ? 0 : x->len < y->len ? -1 : 1;
}

static uint32_t by_hand(uint32_t x) {
  return x >> 24 | (x >> 8 & 0xff00) | (x << 8 & 0xff0000) | x << 24;
}

static uint32_t nearly(uint32_t x) {
  return x >> 24 | (x >> 8 & 0xff00) | (x << 8 & 0xfe0000) | x << 24;
}

static uint32_t halves(uint32_t x) {
  return (x >> 8 & 0x00ff00ff) | (x & 0x00ff00ff) << 8;
}

typedef struct Cell { int tag; intptr_t field[3]; } Cell;
enum { NIL, CONS, LEAF, PAIR, SWAPPED, LAST };

static Cell cells[512];
static int used;

static intptr_t cell(int tag, intptr_t *fields) {
  Cell *made = &cells[used++ % 512];
  made->tag = tag;
  for (int i = 0; i < 3; i++) made->field[i] = fields[i];
  return (intptr_t)made;
}

__attribute__((noinline)) static intptr_t kept(intptr_t value) { return value; }

__attribute__((noinline)) static int64_t size_up_to(int64_t limit, int64_t size, intptr_t list) {
next:;
  Cell *at = (Cell *)list;
  if (at->tag == NIL || size > limit) return size;
  Cell *head = (Cell *)at->field[0];
  intptr_t rest = at->field[1];
  size++;
  switch (head->tag) {
  case PAIR:
    list = cell(CONS, (intptr_t[]){head->field[0],
                                   cell(CONS, (intptr_t[]){head->field[1], rest, 0}), 0});
    goto next;
  case SWAPPED:
    list = cell(CONS, (intptr_t[]){head->field[1],
                                   cell(CONS, (intptr_t[]){head->field[0], rest, 0}), 0});
    goto next;
  case LAST: {
    intptr_t inner = kept(head->field[2]);
    size += size_up_to(limit, 0, cell(CONS, (intptr_t[]){inner, cell(NIL, (intptr_t[]){0, 0, 0}), 0}));
    list = cell(CONS, (intptr_t[]){kept(head->field[0]), rest, size});
    goto next;
  }
  default: list = kept(rest); goto next;
  }
}

static intptr_t tree(int depth) {
  intptr_t leaf = cell(LEAF, (intptr_t[]){0, 0, 0});
  if (depth == 0) return leaf;
  return cell(PAIR + depth % 3, (intptr_t[]){tree(depth - 1), tree(depth - 1), leaf});
}

int main(void) {
  static const char *words[] = {"", "a", "abcdefgh", "abcdefgi", "abcdefghi", "bbcdefgh",
                                "abcdefg\xff", "\x80" "bcdefgh", "the same sixteen",
                                "the same sixteem", "the same sixteen bytes and more"};
  enum { COUNT = sizeof words / sizeof *words };
  for (int i = 0; i < COUNT; i++) {
    for (int j = 0; j < COUNT; j++) {
      Text x = {strlen(words[i]), (const uint8_t *)words[i]};
      Text y = {strlen(words[j]), (const uint8_t *)words[j]};
      printf("%d ", order(&x, &y));
    }
    printf("\n");
  }
  uint64_t mixed = 1;
  for (int i = 0; i < 40; i++) {
    mixed = mixed * 6364136223846793005u + 1442695040888963407u;
    uint32_t low = (uint32_t)mixed;
    uint16_t half;
    memcpy(&half, &mixed, sizeof half);
    printf("%llx %x %x %x ", (unsigned long long)__builtin_bswap64(mixed), __builtin_bswap32(low),
           __builtin_bswap16(half), __builtin_bswap16(low));
    printf("%d %x %x %x\n", (short)__builtin_bswap16(half), by_hand(low), nearly(low), halves(low));
  }
  for (int depth = 0; depth < 6; depth++) {
    intptr_t nil = cell(NIL, (intptr_t[]){0, 0, 0});
    printf("%lld %lld\n",
           (long long)size_up_to(1000, 0, cell(CONS, (intptr_t[]){tree(depth), nil, 0})),
           (long long)size_up_to(5, 0, cell(CONS, (intptr_t[]){tree(depth), nil, 0})));
  }
  return 0;
}
