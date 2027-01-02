#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef struct { char c[3]; } Three;
typedef struct { short s[3]; } Six;
typedef struct { int a, b; } Eight;
typedef struct { char c[9]; } Nine;
typedef struct { int i[3]; } Twelve;
typedef struct { long a, b; } Sixteen;
typedef struct { long l[3]; } TwentyFour;
typedef struct { char c[33]; } ThirtyThree;
typedef struct { _Alignas(32) long l[4]; } Aligned;
typedef union { int i; char c[16]; } Union;
typedef unsigned __int128 Wide;

#ifdef HOST_LAYS_OUT_ODD_SIZES_ITS_OWN_WAY
#define ODD_SIZES(X)
#else
#define ODD_SIZES(X) X(Three) X(Six) X(Nine) X(Twelve)
#endif

#define SHAPES(X)                                                              \
  ODD_SIZES(X) X(Eight) X(Sixteen) X(TwentyFour) X(ThirtyThree)                \
  X(Aligned) X(Union) X(Wide)

enum { ROUNDS = 20000 };

#define PASTE_(a, b) a##_##b
#define PASTE(a, b) PASTE_(a, b)
#define HERE(name) PASTE(SIDE, name)

#define INTERFACE(side, T)                                                     \
  typedef struct { char before; _Atomic T object; char after; } side##_##T##_Holder; \
  extern const int side##_##T##_layout[4];                                     \
  int side##_##T##_lock_free(_Atomic T *);                                     \
  void side##_##T##_load(_Atomic T *, T *);                                    \
  void side##_##T##_read(_Atomic T *, T *);                                    \
  void side##_##T##_store(_Atomic T *, T *);                                   \
  void side##_##T##_assign(_Atomic T *, T *);                                  \
  void side##_##T##_exchange(_Atomic T *, T *, T *);                           \
  int side##_##T##_replace(_Atomic T *, T *, T *);                             \
  int side##_##T##_local(int (*)(_Atomic T *, T *, T *), T *, T *);            \
  void *side##_##T##_count(void *);

#define BOTH_INTERFACES(T) INTERFACE(ours, T) INTERFACE(theirs, T)
SHAPES(BOTH_INTERFACES)

extern _Atomic Wide shared_wide;
Wide ours_arithmetic(void), theirs_arithmetic(void);
void *ours_add(void *), *theirs_add(void *);

#ifdef SIDE

static void fill(void *object, int size, unsigned n) {
  memset(object, n & 255, size);
  ((unsigned char *)object)[1] = n >> 8;
}

static unsigned number(const void *object, int size, int *torn) {
  const unsigned char *bytes = object;
  for (int i = 2; i < size; i++)
    if (bytes[i] != bytes[0])
      *torn = 1;
  return bytes[0] | bytes[1] << 8;
}

#define OPERATIONS(T)                                                          \
  const int HERE(T##_layout)[4] = {sizeof(_Atomic T), _Alignof(_Atomic T),     \
    offsetof(HERE(T##_Holder), after), __atomic_always_lock_free(sizeof(_Atomic T), 0)}; \
  int HERE(T##_lock_free)(_Atomic T *object) { return atomic_is_lock_free(object); } \
  void HERE(T##_load)(_Atomic T *object, T *result) { *result = atomic_load(object); } \
  void HERE(T##_read)(_Atomic T *object, T *result) { *result = *object; }     \
  void HERE(T##_store)(_Atomic T *object, T *value) { atomic_store(object, *value); } \
  void HERE(T##_assign)(_Atomic T *object, T *value) { *object = *value; }     \
  void HERE(T##_exchange)(_Atomic T *object, T *value, T *old) {               \
    *old = atomic_exchange_explicit(object, *value, memory_order_acq_rel);     \
  }                                                                            \
  __attribute__((noinline)) int HERE(T##_replace)(_Atomic T *object, T *expected, T *desired) {          \
    return atomic_compare_exchange_strong(object, expected, *desired);         \
  }                                                                            \
  int HERE(T##_local)(int (*replace)(_Atomic T *, T *, T *), T *value, T *other) { \
    _Atomic T initialized = *value, assigned;                                  \
    memset((void *)&assigned, 255, sizeof(assigned));                          \
    atomic_init(&assigned, *value);                                            \
    return replace(&initialized, value, other) && replace(&assigned, value, other); \
  }                                                                            \
  void *HERE(T##_count)(void *argument) {                                      \
    _Atomic T *object = argument;                                              \
    T seen, next;                                                              \
    int torn = 0;                                                              \
    for (int i = 0; i < ROUNDS; i++)                                           \
      do {                                                                     \
        seen = i % 2 ? *object : atomic_load(object);                          \
        fill(&next, sizeof(T), number(&seen, sizeof(T), &torn) + 1);           \
      } while (!HERE(T##_replace)(object, &seen, &next));                      \
    return torn ? argument : 0;                                                \
  }
SHAPES(OPERATIONS)

Wide HERE(arithmetic)(void) {
  _Atomic __int128 x = ((__int128)5 << 64) - 1;
  __int128 plain = x++;
  plain ^= ++x;
  x += (__int128)3 << 70;
  x -= 7;
  x |= (__int128)1 << 100;
  x *= 3;
  plain += atomic_fetch_add(&x, 9);
  plain ^= atomic_fetch_sub(&x, (__int128)1 << 90);
  plain += atomic_fetch_or(&x, 0x5555);
  plain ^= atomic_fetch_and(&x, ~(__int128)0x44);
  plain += atomic_fetch_xor(&x, (__int128)-1);
  __int128 sum = __atomic_add_fetch(&plain, 77, __ATOMIC_SEQ_CST);
  plain += sum;
  sum = __atomic_exchange_n(&plain, x, __ATOMIC_RELAXED);
  plain ^= sum;
  return (Wide)x * 31 + plain;
}

void *HERE(add)(void *unused) {
  for (int i = 0; i < ROUNDS; i++) {
    atomic_fetch_add(&shared_wide, ((Wide)1 << 64) + 1);
    shared_wide += ((Wide)1 << 64) + 1;
  }
  return 0;
}

#else

_Atomic Wide shared_wide;
static int failures;

static void check(int ok, const char *shape, const char *what) {
  if (ok)
    return;
  printf("%s: %s\n", shape, what);
  failures++;
}

static int differ(const void *a, const void *b, int size) { return memcmp(a, b, size); }

static int lost(void *(*ours)(void *), void *(*theirs)(void *), void *object) {
  pthread_t threads[4];
  void *torn[4];
  int any = 0;
  for (int i = 0; i < 4; i++)
    pthread_create(&threads[i], 0, i % 2 ? ours : theirs, object);
  for (int i = 0; i < 4; i++) {
    pthread_join(threads[i], &torn[i]);
    any |= torn[i] != 0;
  }
  return any;
}

#define CLANG_KEEPS_EXPECTED_OF_PADDED(side) !strcmp(#side, "theirs")

#define CROSS(T, a, b)                                                         \
  {                                                                            \
    static a##_##T##_Holder holder;                                            \
    T one, two, seen;                                                          \
    memset(&one, 0x11, sizeof(T));                                             \
    memset(&two, 0x22, sizeof(T));                                             \
    memset(&holder, 0xff, sizeof(holder));                                     \
    a##_##T##_store(&holder.object, &one);                                     \
    b##_##T##_load(&holder.object, &seen);                                     \
    check(!differ(&seen, &one, sizeof(T)), #T, "store by " #a);                \
    check(b##_##T##_replace(&holder.object, &seen, &two), #T, "stored by " #a ", replaced by " #b); \
    check(!b##_##T##_replace(&holder.object, &seen, &one), #T, "a stale value replaced by " #b); \
    if (sizeof(T) == sizeof(_Atomic T) || !CLANG_KEEPS_EXPECTED_OF_PADDED(b))  \
      check(!differ(&seen, &two, sizeof(T)), #T, "value seen by " #b);         \
    a##_##T##_read(&holder.object, &seen);                                     \
    check(!differ(&seen, &two, sizeof(T)), #T, "read by " #a);                 \
    a##_##T##_exchange(&holder.object, &one, &seen);                           \
    check(!differ(&seen, &two, sizeof(T)), #T, "exchanged by " #a);            \
    check(b##_##T##_replace(&holder.object, &one, &two), #T, "exchanged by " #a ", replaced by " #b); \
    a##_##T##_assign(&holder.object, &one);                                    \
    check(b##_##T##_replace(&holder.object, &one, &two), #T, "assigned by " #a ", replaced by " #b); \
    check(a##_##T##_local(b##_##T##_replace, &one, &two), #T, "initialized by " #a); \
    check(holder.before == (char)0xff && holder.after == (char)0xff, #T, "bytes around"); \
  }

#define SHAPE(T)                                                               \
  {                                                                            \
    static _Alignas(64) char where_libatomic_loads_whole[72];                  \
    _Atomic T *counter = (_Atomic T *)(where_libatomic_loads_whole + (_Alignof(_Atomic T) > 8 ? 0 : 8));\
    static _Alignas(16) char room[16 + sizeof(_Atomic T)];                     \
    _Atomic T *straddling = (_Atomic T *)(room + 16 - _Alignof(_Atomic T) % 16);\
    check(!differ(ours_##T##_layout, theirs_##T##_layout, sizeof(ours_##T##_layout)), #T, "layout"); \
    check(ours_##T##_lock_free(counter) == theirs_##T##_lock_free(counter), #T, "lock freedom"); \
    check(ours_##T##_lock_free(straddling) == theirs_##T##_lock_free(straddling), #T, "lock freedom when straddling"); \
    CROSS(T, ours, theirs)                                                     \
    CROSS(T, theirs, ours)                                                     \
    check(!lost(ours_##T##_count, theirs_##T##_count, counter), #T, "torn value"); \
    T total = atomic_load(counter);                                           \
    unsigned short low;                                                        \
    memcpy(&low, &total, 2);                                                   \
    check(low == (unsigned short)(4 * ROUNDS), #T, "lost update");             \
  }

int main(void) {
  SHAPES(SHAPE)
  check(ours_arithmetic() == theirs_arithmetic(), "Wide", "arithmetic");
  lost(ours_add, theirs_add, 0);
  check(shared_wide == 8 * ROUNDS * (((Wide)1 << 64) + 1), "Wide", "lost addition");
  return failures != 0;
}

#endif
