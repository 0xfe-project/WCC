int printf(const char *, ...);

#define SHOW(type) printf(#type " %d %d\n", (int)sizeof(type), (int)_Alignof(type))

struct Natural { char c; int i; double d; };
#pragma pack(push, 4)
struct Four { char c; double d; short s; };
#pragma pack(push, 2)
struct Two { char c; int i; struct Natural n; };
#pragma pack(push)
#pragma pack(1)
struct One { char c; unsigned a : 20; unsigned long long d : 37; };
struct Spread { unsigned char low : 7; unsigned long long wide : 64; unsigned char high : 1; };
struct Odd { unsigned a : 4, b : 20; };
union Overlay { char c; int b : 9; };
#pragma pack(pop)
struct TwoAgain { char c; long l; };
#pragma pack(pop)
struct FourAgain { char c; long l; };
#pragma pack(pop)
struct NaturalAgain { char c; long l; struct One one; };
#pragma pack(8)
struct Eight { char c; _Alignas(16) int i; };
#pragma pack()
struct Signed { char c; int x : 3; int y : 30; long z : 50; } __attribute__((packed));
struct Member { char c; int x : 20 __attribute__((packed)); int y : 20; int i __attribute__((packed)); };
struct Unnamed { char c; int : 5; char d; };
struct Raised { char c; long l __attribute__((aligned(2))); };

struct Crossing { char a : 1; int b : 25 __attribute__((aligned(2))); short c : 15; };
struct WideCrossing { _Bool a; unsigned long long b : 53 __attribute__((aligned(4))); _Bool c; };

static struct One one = {1, 0xabcde, 0x1234567890};
static struct Spread spread = {5, 0x8123456789abcdef, 1};

static void dump(const void *object, int size) {
  const unsigned char *bytes = object;
  for (int i = 0; i < size; i++)
    printf("%02x", bytes[i]);
  printf("\n");
}

int main(void) {
  SHOW(struct Four);
  SHOW(struct Two);
  SHOW(struct One);
  SHOW(struct Spread);
  SHOW(struct Odd);
  SHOW(union Overlay);
  SHOW(struct TwoAgain);
  SHOW(struct FourAgain);
  SHOW(struct NaturalAgain);
  SHOW(struct Eight);
  SHOW(struct Signed);
  SHOW(struct Member);
  SHOW(struct Unnamed);
  SHOW(struct Raised);
  dump(&one, sizeof one);
  dump(&spread, sizeof spread);

  struct Spread local[2] = {{0}};
  local[0].wide = spread.wide + 1;
  local[1].low = ++local[0].low;
  local[1].wide--;
  dump(local, sizeof local);
  printf("%llx %d %d\n", (unsigned long long)local[0].wide, local[0].high, local[1].low);

  struct Odd odd = {3, 0xfffff};
  odd.b -= 2;
  printf("%d %x\n", odd.a, odd.b);

  volatile struct Signed s = {1, -2, 123456, -5};
  s.y = -s.y;
  s.z *= 3;
  printf("%d %d %d %ld\n", s.c, s.x, s.y, (long)s.z);

  struct Crossing crossing = {-1, 11188838, -7};
  struct WideCrossing wide = {1, 5800777230883880, 1};
  crossing.b++;
  wide.b--;
  printf("%d %d %d %d\n", (int)sizeof crossing, crossing.a, crossing.b, crossing.c);
  printf("%d %d %llu %d\n", (int)sizeof wide, wide.a, (unsigned long long)wide.b, wide.c);
  return 0;
}
