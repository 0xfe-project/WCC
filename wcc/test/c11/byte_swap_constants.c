#include <stdint.h>
#include <stdio.h>

#define NETWORK_SHORT(x) __builtin_bswap16(x)
#define TYPE_NAME(x) _Generic((x), int: "int", unsigned: "unsigned", unsigned short: "unsigned short", \
                              unsigned long long: "unsigned long long", unsigned long: "unsigned long", default: "other")

struct address {
  uint8_t length;
  uint16_t port;
  uint32_t host;
  uint64_t wide;
};

static struct address local = {
    .port = NETWORK_SHORT(80), .host = __builtin_bswap32(0x7f000001), .wide = __builtin_bswap64(0x0123456789abcdefULL)};
static const int64_t widened[] = {
    __builtin_bswap16(0x00ff), __builtin_bswap16(-2), __builtin_bswap16(0x12345), -__builtin_bswap16(1),
    ~__builtin_bswap16(0x00ff), __builtin_bswap16(0x00ff) << 8, __builtin_bswap32(0x80), -__builtin_bswap32(0x01000000),
    (int)__builtin_bswap32(0x80), (short)__builtin_bswap16(0x80), (int64_t)__builtin_bswap64(0x80), __builtin_bswap32(1.9)};
static double real = __builtin_bswap32(0x80);
static int *nowhere = (int *)(uintptr_t)__builtin_bswap64(0);

enum { HTTP = NETWORK_SHORT(80), SMALL = __builtin_bswap32(0x05000000), LARGE = __builtin_bswap64(0x0700000000000000ULL) };
static char sized[NETWORK_SHORT(0x0300)];
struct narrow { unsigned field : __builtin_bswap16(0x0500); };

_Static_assert(NETWORK_SHORT(NETWORK_SHORT(0x1234)) == 0x1234, "twice");
_Static_assert(__builtin_bswap16(0x80) > -1, "a promoted bswap16 is signed");
_Static_assert(!(__builtin_bswap32(0x80) > -1), "a bswap32 is unsigned");
_Static_assert(sizeof(__builtin_bswap16(1)) == 2 && sizeof(+__builtin_bswap16(1)) == 4, "width");
_Static_assert(__builtin_bswap64(1) >> 56 == 1, "wide");

static const char *service(int port) {
  switch (port) {
  case NETWORK_SHORT(5): return "rje";
  case NETWORK_SHORT(80): return "http";
  case NETWORK_SHORT(0x8000): return "low";
  }
  return "unknown";
}

int main(void) {
  printf("%x %x %llx\n", local.port, local.host, (unsigned long long)local.wide);
  for (int i = 0; i < (int)(sizeof widened / sizeof *widened); i++) printf("%lld\n", (long long)widened[i]);
  printf("%.1f %d %d %d %d %d\n", real, nowhere == 0, HTTP, SMALL, LARGE, (int)sizeof sized);
  printf("%d\n", ((struct narrow){.field = -1}).field);
  printf("%s, %s, %s, %s\n", TYPE_NAME(__builtin_bswap16(1)), TYPE_NAME(+__builtin_bswap16(1)), TYPE_NAME(__builtin_bswap32(1)),
         sizeof(__builtin_bswap64(1)) == 8 ? "8" : "other");
  volatile int port = 0x0500;
  printf("%s %s %s %s\n", service(port), service(0x5000), service(0x80), service(5));
  return 0;
}
