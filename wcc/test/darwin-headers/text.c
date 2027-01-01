#include <ctype.h>
#include <errno.h>
#include <fenv.h>
#include <float.h>
#include <inttypes.h>
#include <iso646.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <wchar.h>
#include <wctype.h>

static int descending(const void *a, const void *b) { return *(const int *)b - *(const int *)a; }

static int sum_wide(wchar_t *out, size_t size, const wchar_t *pattern, ...) {
  va_list ap;
  va_start(ap, pattern);
  int written = vswprintf(out, size, pattern, ap);
  va_end(ap);
  return written;
}

int main(void) {
  unsigned classes = 0;
  for (int c = 0; c < 128; c++)
    classes = classes * 31 + !!isalpha(c) + 2 * !!isdigit(c) + 4 * !!isspace(c) + 8 * !!ispunct(c) +
              16 * !!isxdigit(c) + 32 * !!iscntrl(c) + 64 * !!isgraph(c) + toupper(c) + tolower(c);
  printf("ctype %u\n", classes);

  printf("locale %s\n", setlocale(LC_ALL, "en_US.UTF-8"));
  printf("decimal %s thousands %s max %d\n", localeconv()->decimal_point, localeconv()->thousands_sep, (int)MB_CUR_MAX);
  wchar_t wide[16];
  size_t length = mbstowcs(wide, "h\xc3\xa9\xe4\xb8\xad", 16);
  printf("mbstowcs %zu %x %x\n", length, (unsigned)wide[1], (unsigned)wide[2]);
  printf("towupper %x alpha %d width %d\n", (unsigned)towupper(wide[1]), iswalpha(wide[2]) != 0, wcwidth(wide[2]));
  mbstate_t state;
  memset(&state, 0, sizeof state);
  char bytes[8];
  printf("wcrtomb %zu\n", wcrtomb(bytes, wide[2], &state));
  wchar_t line[32];
  const wchar_t *word = L"wide";
  printf("vswprintf %d ", sum_wide(line, 32, L"%d %ls %.2f", 42, word, 1.25));
  printf("%ls %ld\n", line, wcstol(L"-123", NULL, 10));
  printf("wctype %d\n", iswctype(L'7', wctype("digit")) != 0 and not iswctype(L'x', wctype("digit")));

  printf("%" PRIu8 " %" PRIx16 " %" PRIo32 " %" PRIu64 " %" PRIdPTR " %" PRIdMAX "\n", (uint8_t)250, (uint16_t)0xbeef,
         (uint32_t)8, UINT64_MAX, (intptr_t)-5, INTMAX_MIN);
  printf("strtoimax %" PRIdMAX "\n", strtoimax("-99", NULL, 10));
  errno = 0;
  long clamped = strtol("99999999999999999999", NULL, 10);
  printf("strtol %d %d\n", clamped == LONG_MAX, errno == ERANGE);
  printf("strtold %.4Lf\n", strtold("3.14159", NULL));

  int numbers[] = {3, 9, 1, 7};
  qsort(numbers, 4, sizeof *numbers, descending);
  printf("qsort %d %d %d %d\n", numbers[0], numbers[1], numbers[2], numbers[3]);
  printf("strcasecmp %d ffs %d flsl %d max %d\n", strcasecmp("AbC", "aBc"), ffs(8), flsl(1L << 40), MAX(2, 5));
  char copy[6];
  printf("strlcpy %zu %s\n", strlcpy(copy, "truncated", sizeof copy), copy);

  volatile double zero = 0, one = 1, three = 3;
  feclearexcept(FE_ALL_EXCEPT);
  double infinite = one / zero;
  printf("divbyzero %d inf %d\n", fetestexcept(FE_DIVBYZERO) != 0, isinf(infinite));
  fesetround(FE_UPWARD);
  double up = one / three;
  fesetround(FE_DOWNWARD);
  double down = one / three;
  fesetenv(FE_DFL_ENV);
  printf("rounding %d %d\n", up > down, fegetround() == FE_TONEAREST);
  printf("math %.6f %.6Lf %d %.17g\n", lgamma(4.5), cbrtl(27.0L), ilogb(1024), DBL_MAX);
  lldiv_t divided = lldiv(17, 5);
  printf("lldiv %lld %lld\n", divided.quot, divided.rem);
  printf("drand48 %f", (srand48(7), drand48()));
  printf(" random %ld\n", (srandom(7), random()));
  return 0;
}
