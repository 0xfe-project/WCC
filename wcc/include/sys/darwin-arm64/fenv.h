#ifndef _WCC_DARWIN_FENV_H
#define _WCC_DARWIN_FENV_H

#if defined(__aarch64__)

typedef unsigned short fexcept_t;

typedef struct {
  unsigned long long __fpsr;
  unsigned long long __fpcr;
} fenv_t;

#define FE_INVALID     0x01
#define FE_DIVBYZERO   0x02
#define FE_OVERFLOW    0x04
#define FE_UNDERFLOW   0x08
#define FE_INEXACT     0x10
#define FE_FLUSHTOZERO 0x80
#define FE_ALL_EXCEPT  0x9f

#define FE_TONEAREST  0x000000
#define FE_UPWARD     0x400000
#define FE_DOWNWARD   0x800000
#define FE_TOWARDZERO 0xc00000

#else

typedef unsigned short fexcept_t;

typedef struct {
  unsigned short __control;
  unsigned short __status;
  unsigned int __mxcsr;
  char __reserved[8];
} fenv_t;

#define FE_INVALID       0x01
#define FE_DENORMALOPERAND 0x02
#define FE_DIVBYZERO     0x04
#define FE_OVERFLOW      0x08
#define FE_UNDERFLOW     0x10
#define FE_INEXACT       0x20
#define FE_ALL_EXCEPT    0x3f

#define FE_TONEAREST  0x0000
#define FE_DOWNWARD   0x0400
#define FE_UPWARD     0x0800
#define FE_TOWARDZERO 0x0c00

#endif

extern const fenv_t _FE_DFL_ENV;
#define FE_DFL_ENV (&_FE_DFL_ENV)

int feclearexcept(int excepts);
int fegetexceptflag(fexcept_t *flags, int excepts);
int feraiseexcept(int excepts);
int fesetexceptflag(const fexcept_t *flags, int excepts);
int fetestexcept(int excepts);
int fegetround(void);
int fesetround(int rounding);
int fegetenv(fenv_t *env);
int feholdexcept(fenv_t *env);
int fesetenv(const fenv_t *env);
int feupdateenv(const fenv_t *env);

#endif
