/* njvm_gpu.h - Single-file CPU+GPU AOT header for WCC and njvm-gpu-rt */
#ifndef NJVM_GPU_H
#define NJVM_GPU_H

#ifdef __cplusplus
extern "C" {
#endif

/* Freestanding fixed-width types matching each target's <stdint.h> */
typedef unsigned char __njvm_gpu_u8_t;
typedef int           __njvm_gpu_i32_t;
typedef unsigned int  __njvm_gpu_u32_t;
#if defined(_WIN32) || defined(__LLP64__) || defined(__APPLE__) || \
    (defined(__SIZEOF_LONG__) && __SIZEOF_LONG__ == 4)
typedef long long          __njvm_gpu_i64_t;
typedef unsigned long long __njvm_gpu_u64_t;
#else
typedef long          __njvm_gpu_i64_t;
typedef unsigned long __njvm_gpu_u64_t;
#endif

/* Kernel & workgroup-shared memory annotations */
#ifndef NJVM_KERNEL
#define NJVM_KERNEL(...) __attribute__((njvm_kernel __VA_OPT__((__VA_ARGS__))))
#endif
#ifndef NJVM_SHARED
#define NJVM_SHARED __attribute__((njvm_shared))
#endif

/* Embedded Fat Object descriptor constants (mirrors njvm_gpu_rt.h) */
#define NJVM_GPU_DESC_MAGIC   0x4E4A4750u /* "NJGP" */
#define NJVM_GPU_FORMAT_SPIRV 1u          /* Vulkan 1.2+ SPIR-V 1.5 */
#define NJVM_GPU_FORMAT_MSL   2u          /* Apple Metal Shading Language 3.x */
#define NJVM_GPU_FORMAT_WGSL  3u          /* WebGPU Shading Language, UTF-8, NUL-terminated (njvm::wasm embed) */

/* Runtime status codes */
#define NJVM_GPU_OK                  0
#define NJVM_GPU_ERR_INVALID_ARG    -1
#define NJVM_GPU_ERR_NO_DEVICE      -2
#define NJVM_GPU_ERR_FORMAT         -3
#define NJVM_GPU_ERR_COMPILE        -4
#define NJVM_GPU_ERR_ALLOC          -5
#define NJVM_GPU_ERR_DISPATCH       -6
#define NJVM_GPU_ERR_UNSUPPORTED    -7

/* Embedded in .rodata.__njvm_gpu_<sym> or Wasm linear memory as __njvm_gpu_desc_<sym> (40 bytes). */
typedef struct njvm_gpu_desc {
  __njvm_gpu_u32_t magic;       /* NJVM_GPU_DESC_MAGIC */
  __njvm_gpu_u32_t format;      /* NJVM_GPU_FORMAT_SPIRV, NJVM_GPU_FORMAT_MSL, or NJVM_GPU_FORMAT_WGSL */
  __njvm_gpu_u64_t blob_len;    /* Shader byte length (excluding NUL for MSL; including NUL for WGSL) */
  __njvm_gpu_i64_t blob_offset; /* Byte offset from &desc to shader blob (40 when inline) */
  __njvm_gpu_u32_t wg_x;        /* Workgroup X dimension */
  __njvm_gpu_u32_t wg_y;        /* Workgroup Y dimension */
  __njvm_gpu_u32_t wg_z;        /* Workgroup Z dimension */
  __njvm_gpu_u32_t param_size;  /* Byte size of NjvmParams / PushConstant block */
} njvm_gpu_desc_t;

/* Host-visible GPU buffer with 64-bit device virtual address (32 bytes, 8-byte aligned).
 * Identical field offsets across LP64/LLP64 and Wasm32 ILP32:
 *   offset  0: host_ptr    (4B + 4B pad on ILP32; 8B on 64-bit)
 *   offset  8: device_addr (8B)
 *   offset 16: size        (8B)
 *   offset 24: handle      (4B + 4B tail pad on ILP32; 8B on 64-bit) */
typedef struct njvm_gpu_buf {
  void            *host_ptr;    /* Host-mapped pointer (0 for Wasm32 shared WebGPU heap) */
  __njvm_gpu_u64_t device_addr; /* 64-bit GPU virtual address (VkDeviceAddress / MTLBuffer.gpuAddress / WebGPU heap offset) */
  __njvm_gpu_u64_t size;        /* Buffer size in bytes */
  void            *handle;      /* Opaque backend handle */
} njvm_gpu_buf_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#if defined(__GNUC__) || defined(__clang__)
#define __njvm_gpu_offsetof(type, member) __builtin_offsetof(type, member)
#else
#define __njvm_gpu_offsetof(type, member) ((unsigned long)&(((type *)0)->member))
#endif
_Static_assert(sizeof(njvm_gpu_desc_t) == 40u, "njvm_gpu_desc_t must be 40 bytes");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_desc_t, magic) == 0u, "njvm_gpu_desc_t.magic offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_desc_t, format) == 4u, "njvm_gpu_desc_t.format offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_desc_t, blob_len) == 8u, "njvm_gpu_desc_t.blob_len offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_desc_t, blob_offset) == 16u, "njvm_gpu_desc_t.blob_offset offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_desc_t, wg_x) == 24u, "njvm_gpu_desc_t.wg_x offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_desc_t, wg_y) == 28u, "njvm_gpu_desc_t.wg_y offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_desc_t, wg_z) == 32u, "njvm_gpu_desc_t.wg_z offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_desc_t, param_size) == 36u, "njvm_gpu_desc_t.param_size offset");

_Static_assert(sizeof(njvm_gpu_buf_t) == 32u, "njvm_gpu_buf_t must be 32 bytes");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_buf_t, host_ptr) == 0u, "njvm_gpu_buf_t.host_ptr offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_buf_t, device_addr) == 8u, "njvm_gpu_buf_t.device_addr offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_buf_t, size) == 16u, "njvm_gpu_buf_t.size offset");
_Static_assert(__njvm_gpu_offsetof(njvm_gpu_buf_t, handle) == 24u, "njvm_gpu_buf_t.handle offset");
#undef __njvm_gpu_offsetof
#endif

#ifndef __njvm_gpu__

/* Low-level njvm-gpu-rt C ABI (provided by libnjvm_gpu_rt.a) */
__njvm_gpu_i32_t njvm_gpu_init(void);
void             njvm_gpu_shutdown(void);
__njvm_gpu_i32_t njvm_gpu_available(void);

__njvm_gpu_i32_t njvm_gpu_buf_alloc(__njvm_gpu_u64_t size, njvm_gpu_buf_t *out_buf);
void             njvm_gpu_buf_free(njvm_gpu_buf_t *buf);
__njvm_gpu_i32_t njvm_gpu_buf_upload(
    njvm_gpu_buf_t *buf, const void *src, __njvm_gpu_u64_t len, __njvm_gpu_u64_t dst_offset);
__njvm_gpu_i32_t njvm_gpu_buf_download(
    const njvm_gpu_buf_t *buf, void *dst, __njvm_gpu_u64_t len, __njvm_gpu_u64_t src_offset);

__njvm_gpu_i32_t njvm_gpu_dispatch(
    const njvm_gpu_desc_t *desc,
    __njvm_gpu_u32_t grid_x,
    __njvm_gpu_u32_t grid_y,
    __njvm_gpu_u32_t grid_z,
    const void *params,
    __njvm_gpu_u32_t params_len);

static inline __njvm_gpu_i32_t njvm_gpu_dispatch_raw(
    const njvm_gpu_desc_t *desc,
    __njvm_gpu_u32_t grid_x,
    __njvm_gpu_u32_t grid_y,
    __njvm_gpu_u32_t grid_z,
    const void *params,
    __njvm_gpu_u32_t params_len) {
  return (njvm_gpu_dispatch)(desc, grid_x, grid_y, grid_z, params, params_len);
}

/* Typed argument descriptor for variadic njvm_gpu_dispatch(kernel, gx, gy, gz, ...). */
enum {
  __NJVM_GPU_ARG_SCALAR4 = 0,
  __NJVM_GPU_ARG_SCALAR8 = 1,
  __NJVM_GPU_ARG_BUF     = 2,
  __NJVM_GPU_ARG_IN      = 3,
  __NJVM_GPU_ARG_INOUT   = 4,
  __NJVM_GPU_ARG_OUT     = 5
};

typedef struct __njvm_gpu_arg {
  __njvm_gpu_u32_t kind;
  __njvm_gpu_u32_t _pad;
  __njvm_gpu_u64_t scalar;
  void            *host_ptr;
  __njvm_gpu_u64_t size;
} __njvm_gpu_arg_t;

static inline void __njvm_gpu_write_u32(__njvm_gpu_u8_t *dst, __njvm_gpu_u32_t v) {
  dst[0] = (__njvm_gpu_u8_t)(v & 0xFFu);
  dst[1] = (__njvm_gpu_u8_t)((v >> 8) & 0xFFu);
  dst[2] = (__njvm_gpu_u8_t)((v >> 16) & 0xFFu);
  dst[3] = (__njvm_gpu_u8_t)((v >> 24) & 0xFFu);
}

static inline void __njvm_gpu_write_u64(__njvm_gpu_u8_t *dst, __njvm_gpu_u64_t v) {
  __njvm_gpu_write_u32(dst, (__njvm_gpu_u32_t)(v & 0xFFFFFFFFu));
  __njvm_gpu_write_u32(dst + 4, (__njvm_gpu_u32_t)((v >> 32) & 0xFFFFFFFFu));
}

static inline __njvm_gpu_arg_t __njvm_gpu_val_i32(__njvm_gpu_i32_t v) {
  __njvm_gpu_arg_t a = {
    __NJVM_GPU_ARG_SCALAR4, 0u, (__njvm_gpu_u64_t)(__njvm_gpu_u32_t)v, (void *)0, 0u
  };
  return a;
}

static inline __njvm_gpu_arg_t __njvm_gpu_val_u32(__njvm_gpu_u32_t v) {
  __njvm_gpu_arg_t a = { __NJVM_GPU_ARG_SCALAR4, 0u, (__njvm_gpu_u64_t)v, (void *)0, 0u };
  return a;
}

static inline __njvm_gpu_arg_t __njvm_gpu_val_i64(__njvm_gpu_i64_t v) {
  __njvm_gpu_arg_t a = { __NJVM_GPU_ARG_SCALAR8, 0u, (__njvm_gpu_u64_t)v, (void *)0, 0u };
  return a;
}

static inline __njvm_gpu_arg_t __njvm_gpu_val_u64(__njvm_gpu_u64_t v) {
  __njvm_gpu_arg_t a = { __NJVM_GPU_ARG_SCALAR8, 0u, v, (void *)0, 0u };
  return a;
}

static inline __njvm_gpu_arg_t __njvm_gpu_val_long(long v) {
#if defined(_WIN32) || (defined(__SIZEOF_LONG__) && __SIZEOF_LONG__ == 4)
  return __njvm_gpu_val_i32((__njvm_gpu_i32_t)v);
#else
  return __njvm_gpu_val_i64((__njvm_gpu_i64_t)v);
#endif
}

static inline __njvm_gpu_arg_t __njvm_gpu_val_ulong(unsigned long v) {
#if defined(_WIN32) || (defined(__SIZEOF_LONG__) && __SIZEOF_LONG__ == 4)
  return __njvm_gpu_val_u32((__njvm_gpu_u32_t)v);
#else
  return __njvm_gpu_val_u64((__njvm_gpu_u64_t)v);
#endif
}

static inline __njvm_gpu_arg_t __njvm_gpu_val_f32(float v) {
  union {
    float f;
    __njvm_gpu_u32_t u;
  } bits;
  bits.f = v;
  return __njvm_gpu_val_u32(bits.u);
}

static inline __njvm_gpu_arg_t __njvm_gpu_val_f64(double v) {
  union {
    double d;
    __njvm_gpu_u64_t u;
  } bits;
  bits.d = v;
  return __njvm_gpu_val_u64(bits.u);
}

static inline __njvm_gpu_arg_t __njvm_gpu_arg_buf_val(njvm_gpu_buf_t b) {
  __njvm_gpu_arg_t a = { __NJVM_GPU_ARG_BUF, 0u, b.device_addr, (void *)0, b.size };
  return a;
}

static inline __njvm_gpu_arg_t __njvm_gpu_arg_buf_ptr(const njvm_gpu_buf_t *b) {
  __njvm_gpu_arg_t a = {
    __NJVM_GPU_ARG_BUF, 0u, b ? b->device_addr : 0u, (void *)0, b ? b->size : 0u
  };
  return a;
}

static inline __njvm_gpu_arg_t __njvm_gpu_arg_in(const void *ptr, __njvm_gpu_u64_t bytes) {
  __njvm_gpu_arg_t a = { __NJVM_GPU_ARG_IN, 0u, 0u, (void *)ptr, bytes };
  return a;
}

static inline __njvm_gpu_arg_t __njvm_gpu_arg_inout(void *ptr, __njvm_gpu_u64_t bytes) {
  __njvm_gpu_arg_t a = { __NJVM_GPU_ARG_INOUT, 0u, 0u, ptr, bytes };
  return a;
}

static inline __njvm_gpu_arg_t __njvm_gpu_arg_out(void *ptr, __njvm_gpu_u64_t bytes) {
  __njvm_gpu_arg_t a = { __NJVM_GPU_ARG_OUT, 0u, 0u, ptr, bytes };
  return a;
}

static inline __njvm_gpu_i32_t __njvm_gpu_dispatch_args(
    const njvm_gpu_desc_t *desc,
    __njvm_gpu_u32_t grid_x,
    __njvm_gpu_u32_t grid_y,
    __njvm_gpu_u32_t grid_z,
    const __njvm_gpu_arg_t *args,
    __njvm_gpu_u32_t nargs) {
  if (!desc)
    return NJVM_GPU_ERR_INVALID_ARG;

  __njvm_gpu_u32_t off = 0u;
  __njvm_gpu_u32_t max_align = 4u;
  __njvm_gpu_u32_t temp_count = 0u;
  for (__njvm_gpu_u32_t i = 0u; i < nargs; i++) {
    __njvm_gpu_u32_t sz = (args[i].kind == __NJVM_GPU_ARG_SCALAR4) ? 4u : 8u;
    if (sz > max_align)
      max_align = sz;
    off = (off + sz - 1u) & ~(sz - 1u);
    off += sz;
    if (args[i].kind >= __NJVM_GPU_ARG_IN && args[i].size > 0u)
      temp_count++;
  }
  if (desc->param_size > off)
    off = desc->param_size;
  if (off > 0u)
    off = (off + max_align - 1u) & ~(max_align - 1u);

  if (off > 2048u || temp_count > 64u)
    return NJVM_GPU_ERR_INVALID_ARG;

  __njvm_gpu_u8_t params[2048];
  for (__njvm_gpu_u32_t i = 0u; i < off; i++)
    params[i] = 0u;

  njvm_gpu_buf_t temps[64];
  __njvm_gpu_u32_t temp_arg[64];
  __njvm_gpu_u32_t ntemps = 0u;
  __njvm_gpu_i32_t rc = NJVM_GPU_OK;
  __njvm_gpu_u32_t pos = 0u;
  for (__njvm_gpu_u32_t i = 0u; i < nargs; i++) {
    __njvm_gpu_u32_t sz = (args[i].kind == __NJVM_GPU_ARG_SCALAR4) ? 4u : 8u;
    pos = (pos + sz - 1u) & ~(sz - 1u);
    if (args[i].kind == __NJVM_GPU_ARG_SCALAR4) {
      __njvm_gpu_write_u32(params + pos, (__njvm_gpu_u32_t)args[i].scalar);
    } else if (args[i].kind == __NJVM_GPU_ARG_SCALAR8 || args[i].kind == __NJVM_GPU_ARG_BUF) {
      __njvm_gpu_write_u64(params + pos, args[i].scalar);
    } else {
      if (args[i].size == 0u) {
        __njvm_gpu_write_u64(params + pos, 0u);
      } else {
        if (!args[i].host_ptr) {
          rc = NJVM_GPU_ERR_INVALID_ARG;
          break;
        }
        njvm_gpu_buf_t b = { (void *)0, 0u, 0u, (void *)0 };
        rc = njvm_gpu_buf_alloc(args[i].size, &b);
        if (rc != NJVM_GPU_OK)
          break;
        if (args[i].kind == __NJVM_GPU_ARG_IN || args[i].kind == __NJVM_GPU_ARG_INOUT) {
          rc = njvm_gpu_buf_upload(&b, args[i].host_ptr, args[i].size, 0u);
          if (rc != NJVM_GPU_OK) {
            njvm_gpu_buf_free(&b);
            break;
          }
        }
        temps[ntemps] = b;
        temp_arg[ntemps] = i;
        ntemps++;
        __njvm_gpu_write_u64(params + pos, b.device_addr);
      }
    }
    pos += sz;
  }

  if (rc == NJVM_GPU_OK)
    rc = (njvm_gpu_dispatch)(desc, grid_x, grid_y, grid_z, off > 0u ? (const void *)params : (const void *)0, off);

  if (rc == NJVM_GPU_OK) {
    for (__njvm_gpu_u32_t t = 0u; t < ntemps; t++) {
      const __njvm_gpu_arg_t *a = &args[temp_arg[t]];
      if (a->kind == __NJVM_GPU_ARG_INOUT || a->kind == __NJVM_GPU_ARG_OUT) {
        __njvm_gpu_i32_t drc = njvm_gpu_buf_download(&temps[t], a->host_ptr, a->size, 0u);
        if (drc != NJVM_GPU_OK && rc == NJVM_GPU_OK)
          rc = drc;
      }
    }
  }

  for (__njvm_gpu_u32_t t = 0u; t < ntemps; t++)
    njvm_gpu_buf_free(&temps[t]);

  return rc;
}

/* Argument wrappers for njvm_gpu_dispatch(kernel, gx, gy, gz, ...). */
#define NJVM_GPU_VAL(v) _Generic((v),           \
    _Bool:              __njvm_gpu_val_u32,     \
    char:               __njvm_gpu_val_i32,     \
    signed char:        __njvm_gpu_val_i32,     \
    unsigned char:      __njvm_gpu_val_u32,     \
    short:              __njvm_gpu_val_i32,     \
    unsigned short:     __njvm_gpu_val_u32,     \
    int:                __njvm_gpu_val_i32,     \
    unsigned int:       __njvm_gpu_val_u32,     \
    long:               __njvm_gpu_val_long,    \
    unsigned long:      __njvm_gpu_val_ulong,   \
    long long:          __njvm_gpu_val_i64,     \
    unsigned long long: __njvm_gpu_val_u64,     \
    float:              __njvm_gpu_val_f32,     \
    double:             __njvm_gpu_val_f64      \
)(v)

#define NJVM_GPU_BUF(b) _Generic((b),           \
    njvm_gpu_buf_t:         __njvm_gpu_arg_buf_val, \
    njvm_gpu_buf_t *:       __njvm_gpu_arg_buf_ptr, \
    const njvm_gpu_buf_t *: __njvm_gpu_arg_buf_ptr  \
)(b)

#define __NJVM_GPU_PICK2(_1, _2, NAME, ...) NAME
#define __NJVM_GPU_IN_1(arr)         __njvm_gpu_arg_in((arr), (__njvm_gpu_u64_t)sizeof(arr))
#define __NJVM_GPU_IN_2(ptr, bytes)  __njvm_gpu_arg_in((ptr), (__njvm_gpu_u64_t)(bytes))
#define NJVM_GPU_IN(...)             __NJVM_GPU_PICK2(__VA_ARGS__, __NJVM_GPU_IN_2, __NJVM_GPU_IN_1)(__VA_ARGS__)

#define __NJVM_GPU_INOUT_1(arr)        __njvm_gpu_arg_inout((arr), (__njvm_gpu_u64_t)sizeof(arr))
#define __NJVM_GPU_INOUT_2(ptr, bytes) __njvm_gpu_arg_inout((ptr), (__njvm_gpu_u64_t)(bytes))
#define NJVM_GPU_INOUT(...)            __NJVM_GPU_PICK2(__VA_ARGS__, __NJVM_GPU_INOUT_2, __NJVM_GPU_INOUT_1)(__VA_ARGS__)

#define __NJVM_GPU_OUT_1(arr)        __njvm_gpu_arg_out((arr), (__njvm_gpu_u64_t)sizeof(arr))
#define __NJVM_GPU_OUT_2(ptr, bytes) __njvm_gpu_arg_out((ptr), (__njvm_gpu_u64_t)(bytes))
#define NJVM_GPU_OUT(...)            __NJVM_GPU_PICK2(__VA_ARGS__, __NJVM_GPU_OUT_2, __NJVM_GPU_OUT_1)(__VA_ARGS__)

/* Obtain the embedded njvm_gpu_desc_t* for a kernel defined in this program. */
#define NJVM_GPU_DESC(kernel) __extension__ ({                 \
  extern const njvm_gpu_desc_t __njvm_gpu_desc_##kernel;       \
  &__njvm_gpu_desc_##kernel;                                   \
})

/* Dispatch a kernel defined with __attribute__((njvm_kernel(...))). */
#define njvm_gpu_dispatch(kernel, gx, gy, gz, ...) __extension__ ({                     \
  extern const njvm_gpu_desc_t __njvm_gpu_desc_##kernel;                                \
  const __njvm_gpu_arg_t __njvm_args[] = {                                              \
    __VA_OPT__(__VA_ARGS__,) { 0u, 0u, 0u, (void *)0, 0u }                              \
  };                                                                                    \
  __njvm_gpu_u32_t __njvm_nargs =                                                       \
      (__njvm_gpu_u32_t)(sizeof(__njvm_args) / sizeof(__njvm_args[0])) - 1u;            \
  __njvm_gpu_dispatch_args(&__njvm_gpu_desc_##kernel, (gx), (gy), (gz),                 \
                           __njvm_args, __njvm_nargs);                                  \
})

#endif /* !__njvm_gpu__ */

#ifdef __cplusplus
}
#endif

#endif /* NJVM_GPU_H */
