#undef assert

#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
_Noreturn void __assert_rtn(const char *function, const char *file, int line, const char *assertion);
#define assert(expr) ((expr) ? (void)0 : __assert_rtn(__func__, __FILE__, __LINE__, #expr))
#endif

#ifndef static_assert
#define static_assert _Static_assert
#endif
