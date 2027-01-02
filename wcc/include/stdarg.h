#ifndef __STDARG_H
#define __STDARG_H

// va_list belongs to the frontend (__builtin_va_list) so its ABI layout
// matches the active target:
//   - wasm32:       16-byte cursor struct
//   - linux-x86_64: 24-byte SysV AMD64 __va_list_tag struct
//   - linux-arm64:  32-byte AAPCS64 __va_list struct
//   - darwin-arm64: char * stack pointer
typedef __builtin_va_list va_list;

#if defined(__aarch64__) && defined(__linux__)

static __builtin_va_list __va_begin(void *args) {
  __builtin_va_list ap;
  ap.__stack = args;
  ap.__gr_top = 0;
  ap.__vr_top = 0;
  ap.__gr_offs = 0;
  ap.__vr_offs = 0;
  return ap;
}

#define va_start(ap, last) ((ap) = __va_begin(__va_buf__))
#define va_end(ap)
#define va_copy(dest, src) ((dest) = (src))

static void *__va_arg_mem(__builtin_va_list *ap, int sz, int align) {
  unsigned long p = (unsigned long)ap->__stack;
  if (align > 8)
    p = (p + 15) / 16 * 16;
  ap->__stack = (void *)((p + (unsigned long)sz + 7) / 8 * 8);
  return (void *)p;
}

static void *__va_arg_gp(__builtin_va_list *ap, int sz, int align) {
  int offs = ap->__gr_offs;
  if (offs >= 0)
    return __va_arg_mem(ap, sz, align);
  if (align > 8)
    offs = offs / 16 * 16;
  ap->__gr_offs = offs + (sz + 7) / 8 * 8;
  if (ap->__gr_offs > 0)
    return __va_arg_mem(ap, sz, align);
  return (char *)ap->__gr_top + offs;
}

static void *__va_arg_fp(__builtin_va_list *ap, int sz, int align) {
  int offs = ap->__vr_offs;
  if (offs >= 0)
    return __va_arg_mem(ap, sz, align);
  ap->__vr_offs = offs + (sz + 15) / 16 * 16;
  if (ap->__vr_offs > 0)
    return __va_arg_mem(ap, sz, align);
  return (char *)ap->__vr_top + offs;
}

static void *__va_arg_gathered(__builtin_va_list *ap, void *gathered, int element, int sz, int align) {
  int offs = ap->__vr_offs;
  if (offs >= 0)
    return __va_arg_mem(ap, sz, align);
  ap->__vr_offs = offs + sz / element * 16;
  if (ap->__vr_offs > 0)
    return __va_arg_mem(ap, sz, align);

  char *from = (char *)ap->__vr_top + offs;
  for (int i = 0; i < sz / element; i++)
    if (element == 4)
      ((unsigned *)gathered)[i] = *(unsigned *)(from + i * 16);
    else
      ((unsigned long *)gathered)[i] = *(unsigned long *)(from + i * 16);
  return gathered;
}

#define va_arg(ap, ty)                                                                       \
  ({                                                                                         \
    int klass = __builtin_reg_class(ty);                                                     \
    *(ty *)(klass == 0   ? __va_arg_gp(&(ap), sizeof(ty), _Alignof(ty))                      \
            : klass == 1 ? __va_arg_fp(&(ap), sizeof(ty), _Alignof(ty))                      \
            : klass == 3 ? *(void **)__va_arg_gp(&(ap), 8, 8)                                \
                         : __va_arg_gathered(&(ap), (char[32]){0}, klass >> 3, sizeof(ty), _Alignof(ty))); \
  })

#elif defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))

#define va_start(ap, last) ((ap) = (char *)__va_buf__)
#define va_end(ap)
#define va_copy(dest, src) ((dest) = (src))

static void *__va_arg_mem(__builtin_va_list *ap, int sz, int align) {
  unsigned long p = (unsigned long)(*ap);
  if (align > 8)
    p = (p + 15) / 16 * 16;
  *ap = (char *)((p + (unsigned long)sz + 7) / 8 * 8);
  return (void *)p;
}

#define va_arg(ap, ty) (*(ty *)__va_arg_mem(&(ap), sizeof(ty), _Alignof(ty)))

#elif defined(__x86_64__) && !defined(_WIN32)

static void __va_begin(__builtin_va_list ap, void *args) {
  ap->gp_offset = 48;
  ap->fp_offset = 176;
  ap->reg_save_area = 0;
  ap->overflow_arg_area = args;
}

#define va_start(ap, last) __va_begin(ap, __va_buf__)
#define va_end(ap)
#define va_copy(dest, src) ((void)(*(dest) = *(src)))

static void *__va_arg_mem(__builtin_va_list ap, int sz, int align) {
  unsigned long p = (unsigned long)ap->overflow_arg_area;
  if (align > 8)
    p = (p + 15) / 16 * 16;
  ap->overflow_arg_area = (void *)((p + (unsigned long)sz + 7) / 8 * 8);
  return (void *)p;
}

static void *__va_arg_gp(__builtin_va_list ap, int sz, int align) {
  int next = ap->gp_offset + (sz + 7) / 8 * 8;
  if (next > 48)
    return __va_arg_mem(ap, sz, align);

  void *r = (char *)ap->reg_save_area + ap->gp_offset;
  ap->gp_offset = next;
  return r;
}

static void *__va_arg_fp(__builtin_va_list ap, int sz, int align) {
  if (ap->fp_offset >= 176)
    return __va_arg_mem(ap, sz, align);

  void *r = (char *)ap->reg_save_area + ap->fp_offset;
  ap->fp_offset += 16;
  return r;
}

static void *__va_arg_gathered(__builtin_va_list ap, void *gathered, int eightbytes, int sz, int align) {
  enum { __in_gp = 1, __in_fp = 2 };
  int first = eightbytes & 3, second = eightbytes >> 2;
  int gp = (first == __in_gp) + (second == __in_gp);
  int fp = (first == __in_fp) + (second == __in_fp);
  if (ap->gp_offset + gp * 8 > 48 || ap->fp_offset + fp * 16 > 176)
    return __va_arg_mem(ap, sz, align);

  unsigned long *out = gathered;
  for (int i = 0; i < 2; i++) {
    int place = i ? second : first;
    if (place == __in_gp)
      out[i] = *(unsigned long *)__va_arg_gp(ap, 8, 8);
    else if (place == __in_fp)
      out[i] = *(unsigned long *)__va_arg_fp(ap, 8, 8);
  }
  return out;
}

#define va_arg(ap, ty)                                                                    \
  ({                                                                                      \
    int klass = __builtin_reg_class(ty);                                                  \
    *(ty *)(klass == 0   ? __va_arg_gp(ap, sizeof(ty), _Alignof(ty))                      \
            : klass == 1 ? __va_arg_fp(ap, sizeof(ty), _Alignof(ty))                      \
            : klass == 2 ? __va_arg_mem(ap, sizeof(ty), _Alignof(ty))                     \
                         : __va_arg_gathered(ap, (char[16]){0}, klass >> 3, sizeof(ty), _Alignof(ty))); \
  })

#else

#ifdef __x86_64__
#define __WCC_VA_FP_MAX 176
#else
#define __WCC_VA_FP_MAX 112
#endif

// Every argument this frontend passes through "..." is in memory: the caller
// marshals them into a buffer of its own frame and passes the address as one
// more parameter, because a wasm signature is fixed. So a va_list starts with
// both counters spent and only the memory path live.
static void __va_begin(__builtin_va_list ap, void *args) {
  ap->gp_offset = 48;
  ap->fp_offset = __WCC_VA_FP_MAX;
  ap->reg_save_area = 0;
  ap->overflow_arg_area = args;
}

#define va_start(ap, last) __va_begin(ap, __va_buf__)
#define va_end(ap)
#define va_copy(dest, src) ((void)(*(dest) = *(src)))

static void *__va_arg_mem(__builtin_va_list ap, int sz, int align) {
  unsigned long p = (unsigned long)ap->overflow_arg_area;
  if (align > 8)
    p = (p + 15) / 16 * 16;
  ap->overflow_arg_area = (void *)((p + (unsigned long)sz + 7) / 8 * 8);
  return (void *)p;
}

static void *__va_arg_gp(__builtin_va_list ap, int sz, int align) {
  if (ap->gp_offset >= 48)
    return __va_arg_mem(ap, sz, align);

  void *r = (char *)ap->reg_save_area + ap->gp_offset;
  ap->gp_offset += 8;
  return r;
}

static void *__va_arg_fp(__builtin_va_list ap, int sz, int align) {
  if (ap->fp_offset >= __WCC_VA_FP_MAX)
    return __va_arg_mem(ap, sz, align);

  void *r = (char *)ap->reg_save_area + ap->fp_offset;
  ap->fp_offset += 8;
  return r;
}

#define va_arg(ap, ty)                                                    \
  ({                                                                      \
    int klass = __builtin_reg_class(ty);                                  \
    *(ty *)(klass == 0 ? __va_arg_gp(ap, sizeof(ty), _Alignof(ty))      \
            : klass == 1 ? __va_arg_fp(ap, sizeof(ty), _Alignof(ty))    \
                         : __va_arg_mem(ap, sizeof(ty), _Alignof(ty))); \
  })

#endif

// GCC spells the same four operations __builtin_va_something, and musl's printf
// uses those spellings. One implementation, two names.
#define __builtin_va_start(ap, last) va_start(ap, last)
#define __builtin_va_arg(ap, ty) va_arg(ap, ty)
#define __builtin_va_end(ap) va_end(ap)
#define __builtin_va_copy(dest, src) va_copy(dest, src)

#define __GNUC_VA_LIST 1
typedef va_list __gnuc_va_list;

#endif
