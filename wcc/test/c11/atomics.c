#include <stdatomic.h>
int printf(const char *, ...);

#define EXERCISE(T, name, first, second)                                        \
  static _Atomic T name##_c11;                                                  \
  static T name##_gnu;                                                          \
  static void name(void) {                                                      \
    T seen = 0;                                                                 \
    atomic_init(&name##_c11, (T)first);                                         \
    printf(#T " %lld", (long long)atomic_load(&name##_c11));                    \
    printf(" %lld", (long long)atomic_fetch_add(&name##_c11, second));          \
    printf(" %lld", (long long)atomic_fetch_sub_explicit(&name##_c11, 3, memory_order_relaxed)); \
    printf(" %lld", (long long)atomic_fetch_or(&name##_c11, 0x55));             \
    printf(" %lld", (long long)atomic_fetch_and_explicit(&name##_c11, ~(T)4, memory_order_acquire)); \
    printf(" %lld", (long long)atomic_fetch_xor(&name##_c11, -1));              \
    printf(" %lld", (long long)atomic_exchange_explicit(&name##_c11, first, memory_order_acq_rel)); \
    printf(" %lld\n", (long long)atomic_load_explicit(&name##_c11, memory_order_acquire)); \
    seen = second;                                                              \
    printf("  %d", atomic_compare_exchange_strong(&name##_c11, &seen, 77));     \
    printf(" %lld", (long long)seen);                                           \
    printf(" %d", atomic_compare_exchange_strong_explicit(&name##_c11, &seen, second, \
                                      memory_order_release, memory_order_relaxed)); \
    printf(" %lld", (long long)name##_c11);                                     \
    atomic_store_explicit(&name##_c11, (T)-1, memory_order_release);            \
    seen = (T)-1;                                                               \
    while (!atomic_compare_exchange_weak(&name##_c11, &seen, 5)) {              \
    }                                                                           \
    printf(" %lld", (long long)(name##_c11 += 2));                              \
    printf(" %lld", (long long)name##_c11++);                                   \
    printf(" %lld", (long long)--name##_c11);                                   \
    printf(" %lld\n", (long long)(name##_c11 = first));                         \
    __atomic_store_n(&name##_gnu, first, __ATOMIC_RELEASE);                     \
    printf("  %lld", (long long)__atomic_load_n(&name##_gnu, __ATOMIC_ACQUIRE)); \
    printf(" %lld", (long long)__atomic_fetch_add(&name##_gnu, second, __ATOMIC_RELAXED)); \
    printf(" %lld", (long long)__atomic_add_fetch(&name##_gnu, second, __ATOMIC_SEQ_CST)); \
    printf(" %lld", (long long)__atomic_sub_fetch(&name##_gnu, second, __ATOMIC_ACQ_REL)); \
    printf(" %lld", (long long)__atomic_fetch_sub(&name##_gnu, 1, __ATOMIC_ACQ_REL)); \
    printf(" %lld", (long long)__atomic_or_fetch(&name##_gnu, 0x18, __ATOMIC_ACQ_REL)); \
    printf(" %lld", (long long)__atomic_and_fetch(&name##_gnu, ~(T)1, __ATOMIC_ACQ_REL)); \
    printf(" %lld", (long long)__atomic_xor_fetch(&name##_gnu, -1, __ATOMIC_ACQ_REL)); \
    printf(" %lld\n", (long long)__atomic_exchange_n(&name##_gnu, (T)-1, __ATOMIC_ACQ_REL)); \
    seen = 9;                                                                   \
    printf("  %d", __atomic_compare_exchange_n(&name##_gnu, &seen, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)); \
    printf(" %lld", (long long)seen);                                           \
    printf(" %d", __atomic_compare_exchange_n(&name##_gnu, &seen, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)); \
    printf(" %lld", (long long)name##_gnu);                                     \
    T generic = second, before;                                                 \
    __atomic_exchange(&name##_gnu, &generic, &before, __ATOMIC_SEQ_CST);        \
    printf(" %lld", (long long)before);                                         \
    __atomic_load(&name##_gnu, &generic, __ATOMIC_SEQ_CST);                     \
    printf(" %lld", (long long)generic);                                        \
    before = first;                                                             \
    __atomic_store(&name##_gnu, &before, __ATOMIC_SEQ_CST);                     \
    printf(" %d", __atomic_compare_exchange(&name##_gnu, &before, &generic, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)); \
    printf(" %lld\n", (long long)name##_gnu);                                   \
    printf("  %lld", (long long)__sync_fetch_and_add(&name##_gnu, second));     \
    printf(" %lld", (long long)__sync_add_and_fetch(&name##_gnu, second));      \
    printf(" %lld", (long long)__sync_val_compare_and_swap(&name##_gnu, 1, 2)); \
    printf(" %d", __sync_bool_compare_and_swap(&name##_gnu, name##_gnu, -7));   \
    printf(" %lld", (long long)__sync_lock_test_and_set(&name##_gnu, 3));       \
    __sync_lock_release(&name##_gnu);                                           \
    printf(" %lld\n", (long long)name##_gnu);                                   \
  }

EXERCISE(signed char, atomic_i8, -128, 127)
EXERCISE(unsigned char, atomic_u8, 200, 100)
EXERCISE(short, atomic_i16, -32768, 32767)
EXERCISE(unsigned short, atomic_u16, 65535, 40000)
EXERCISE(int, atomic_i32, -2147483647, -5)
EXERCISE(unsigned int, atomic_u32, 4294967290u, 100)
EXERCISE(long, atomic_i64, -9223372036854775807L, -12345678901L)
EXERCISE(unsigned long long, atomic_u64, 18446744073709551610ull, 98765432109ull)

static _Atomic(int *) cursor;
static int *plain_cursor;
static int cells[8] = {0, 11, 22, 33, 44, 55, 66, 77};
static _Atomic _Bool flag;
static atomic_flag latch = ATOMIC_FLAG_INIT;
static _Atomic double real = 1.5;
static _Atomic float single = 0.25f;

struct counted {
  char pad;
  _Atomic unsigned short refs;
  _Atomic long total;
};

int main(void) {
  atomic_i8();
  atomic_u8();
  atomic_i16();
  atomic_u16();
  atomic_i32();
  atomic_u32();
  atomic_i64();
  atomic_u64();

  atomic_store(&cursor, cells + 1);
  printf("%d", *atomic_fetch_add(&cursor, 3));
  printf(" %d", *atomic_load(&cursor));
  printf(" %d", *atomic_fetch_sub(&cursor, 2));
  int *expected = cells;
  printf(" %d", atomic_compare_exchange_strong(&cursor, &expected, cells + 7));
  printf(" %d", *expected);
  printf(" %d", atomic_compare_exchange_strong(&cursor, &expected, cells + 7));
  printf(" %d", *atomic_exchange(&cursor, cells + 5));
  printf(" %d", *cursor);
  printf(" %d\n", *++cursor);
  plain_cursor = cells;
  __atomic_fetch_add(&plain_cursor, 2 * sizeof(int), __ATOMIC_RELAXED);
  printf("%d", *__atomic_load_n(&plain_cursor, __ATOMIC_ACQUIRE));
  __atomic_store_n(&plain_cursor, 0, __ATOMIC_RELEASE);
  printf(" %d\n", plain_cursor == 0);

  flag = 256;
  printf("%d", flag);
  printf(" %d", atomic_exchange(&flag, 0));
  printf(" %d\n", atomic_load(&flag));
  printf("%d", atomic_flag_test_and_set(&latch));
  printf(" %d", atomic_flag_test_and_set_explicit(&latch, memory_order_acquire));
  atomic_flag_clear(&latch);
  printf(" %d\n", atomic_flag_test_and_set(&latch));

  real += 2;
  double was = 3.5;
  printf("%g", real);
  printf(" %d", atomic_compare_exchange_strong(&real, &was, -0.125));
  printf(" %g", atomic_load(&real));
  printf(" %g\n", atomic_exchange(&real, 9));
  single = single * 3;
  printf("%g", (double)single);
  printf(" %g\n", (double)atomic_exchange(&single, 7));

  struct counted object = {1, 65535, -1};
  struct counted *p = &object;
  p->refs++;
  p->total -= 5;
  printf("%d", p->refs);
  printf(" %ld\n", atomic_fetch_add(&p->total, 10));
  printf("%ld %d\n", p->total, (int)sizeof(struct counted));
  atomic_thread_fence(memory_order_seq_cst);
  atomic_signal_fence(memory_order_acquire);
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  __sync_synchronize();
  return atomic_is_lock_free(&real) + ATOMIC_INT_LOCK_FREE;
}
