#ifndef _WCC_DARWIN_SETJMP_H
#define _WCC_DARWIN_SETJMP_H

#if defined(__aarch64__)
typedef int jmp_buf[48];
typedef int sigjmp_buf[49];
#else
typedef int jmp_buf[37];
typedef int sigjmp_buf[38];
#endif

int setjmp(jmp_buf env);
_Noreturn void longjmp(jmp_buf env, int value);
int _setjmp(jmp_buf env);
_Noreturn void _longjmp(jmp_buf env, int value);
int sigsetjmp(sigjmp_buf env, int save_mask);
_Noreturn void siglongjmp(sigjmp_buf env, int value);

#endif
