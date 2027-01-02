// NJVM Binary IR (.nir) v1 emitter: 32-bit little-endian word stream writer,
// expression tree, and IR op builders.
//
// Wire constants mirror NJVM/njvm-io/src/wire.rs (single source of truth).

#ifndef NJVM_H
#define NJVM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// ───────────────────────── .nir v1 wire constants ─────────────────────────

#define NIR_MAGIC              0x52494E4Au
#define NIR_VERSION_MAJOR      1u
#define NIR_VERSION_MINOR      0u
#define NIR_FORMAT_VERSION     ((NIR_VERSION_MAJOR << 16) | NIR_VERSION_MINOR)
#define NIR_HEADER_WORDS       5u
#define NIR_SECTION_ENTRY_W    3u
#define NIR_NONE_U32           0xFFFFFFFFu
#define NIR_LONG_RECORD_MARKER 0xFFFFu

#define NIR_GEN_WCC            2u

#define NIR_SEC_STRTAB         1u
#define NIR_SEC_MODULE_META    2u
#define NIR_SEC_ABI_INFO       3u
#define NIR_SEC_DATA           4u
#define NIR_SEC_DATA_META      5u
#define NIR_SEC_FUNC_INDEX     6u
#define NIR_SEC_FUNC_BODIES    7u
#define NIR_SEC_GPU_META       8u

#define NIR_IMPORT_FUNCTION    0u
#define NIR_IMPORT_TABLE       1u
#define NIR_IMPORT_MEMORY      2u
#define NIR_IMPORT_GLOBAL      3u
#define NIR_IMPORT_TAG         4u

#define NIR_INIT_CONST         0u
#define NIR_INIT_GLOBAL_GET    1u

#define NIR_SEG_PASSIVE        0u
#define NIR_SEG_ACTIVE         1u
#define NIR_INLINE_NEVER       0u
#define NIR_INLINE_ALWAYS      1u

#define NIR_CONST_I32          0u
#define NIR_CONST_I64          1u
#define NIR_CONST_F32          2u
#define NIR_CONST_F64          3u
#define NIR_CONST_V128         4u

#define NIR_RELOC_DATA_OFFSET   0u
#define NIR_RELOC_BSS_OFFSET    1u
#define NIR_RELOC_LOCAL_FUNC    2u
#define NIR_RELOC_EXTERN_SYMBOL 3u

#define NIR_DATA_SYM_IS_BSS    (1u << 0)
#define NIR_DATA_SYM_IS_TLS    (1u << 1)
#define NIR_DATA_SYM_WEAK      (1u << 2)
#define NIR_DATA_SYM_IS_LOCAL  (1u << 3)

#define NIR_EXTERN_FUNC_NORETURN (1u << 0)
#define NIR_EXTERN_FUNC_COLD     (1u << 1)

// Expr opcodes (0x0001..0x00FF)
#define NIR_EXPR_CONST              0x0001u
#define NIR_EXPR_BINARY             0x0002u
#define NIR_EXPR_UNARY              0x0003u
#define NIR_EXPR_CONVERT            0x0004u
#define NIR_EXPR_BITCAST            0x0005u
#define NIR_EXPR_SELECT             0x0006u
#define NIR_EXPR_LOAD               0x0007u
#define NIR_EXPR_LOCAL_GET          0x0008u
#define NIR_EXPR_GLOBAL_GET         0x0009u
#define NIR_EXPR_LOCAL_TEE          0x000Au
#define NIR_EXPR_MEMORY_SIZE        0x000Bu
#define NIR_EXPR_MEMORY_GROW        0x000Cu
#define NIR_EXPR_CALL               0x000Du
#define NIR_EXPR_CALL_INDIRECT      0x000Eu
#define NIR_EXPR_LABEL_ADDR         0x000Fu
#define NIR_EXPR_EXTERN_GLOBAL_ADDR 0x0010u
#define NIR_EXPR_FUNC_ADDR          0x0011u
#define NIR_EXPR_CALL_C             0x0012u
#define NIR_EXPR_CALL_C_INDIRECT    0x0013u
#define NIR_EXPR_GPU_BUILTIN        0x0030u
#define NIR_EXPR_GPU_SHARED_ADDR    0x0031u

// Op opcodes (0x0100..0x01FF)
#define NIR_OP_NOP             0x0100u
#define NIR_OP_UNREACHABLE     0x0101u
#define NIR_OP_LABEL           0x0102u
#define NIR_OP_JMP             0x0103u
#define NIR_OP_JMP_IF          0x0104u
#define NIR_OP_BR_TABLE        0x0105u
#define NIR_OP_GOTO_INDIRECT   0x0106u
#define NIR_OP_STORE           0x0107u
#define NIR_OP_RETURN          0x0110u
#define NIR_OP_CALL            0x0111u
#define NIR_OP_CALL_INDIRECT   0x0112u
#define NIR_OP_CALL_C          0x0113u
#define NIR_OP_CALL_C_INDIRECT 0x0114u
#define NIR_OP_SETJMP          0x0116u
#define NIR_OP_LONGJMP         0x0117u
#define NIR_OP_LOCAL_SET       0x0119u
#define NIR_OP_GLOBAL_SET      0x011Au
#define NIR_OP_MEMORY_COPY     0x011Bu
#define NIR_OP_MEMORY_FILL     0x011Cu
#define NIR_OP_MEMORY_INIT     0x011Du
#define NIR_OP_DATA_DROP       0x011Eu
#define NIR_OP_MEMORY_SIZE     0x011Fu
#define NIR_OP_MEMORY_GROW     0x0120u
#define NIR_OP_ATOMIC          0x0121u
#define NIR_OP_DROP            0x0124u
#define NIR_OP_RETURN_CALL     0x0125u
#define NIR_OP_RETURN_CALL_C   0x0126u
#define NIR_OP_RETURN_CALL_C_INDIRECT 0x0127u
#define NIR_OP_OVERFLOW_ARITH  0x0128u
#define NIR_OP_VOLATILE_LOAD   0x0129u
#define NIR_OP_VOLATILE_STORE  0x012Au
#define NIR_OP_ALLOCA          0x012Bu
#define NIR_OP_STACK_SAVE      0x012Cu
#define NIR_OP_STACK_RESTORE   0x012Du
#define NIR_OP_GPU_BARRIER     0x0130u

// GPU barrier kind & scope discriminants (mirrors NJVM/njvm-io/src/wire.rs)
#define NIR_GPU_BARRIER_CONTROL 0u
#define NIR_GPU_BARRIER_MEMORY  1u
#define NIR_GPU_SCOPE_WORKGROUP 0u
#define NIR_GPU_SCOPE_SUBGROUP  1u
#define NIR_GPU_SCOPE_DEVICE    2u

// ───────────────────────── word buffer & string table (njvm_bin.c) ─────────────────────────

typedef struct {
  uint32_t *words;
  size_t len;
  size_t cap;
} NirBuf;

typedef struct {
  char **strings;
  size_t len;
  size_t cap;
  // Open-addressing hash table mapping string -> id+1 (0 = empty).
  uint32_t *buckets;
  size_t nbuckets;
} NirStrTab;

typedef struct {
  NirBuf exprs;
  uint32_t expr_count;
  NirBuf ops;
} NirFuncBuf;

// Final assembled .nir module buffer (also passed between main.c and codegen.c).
typedef struct {
  NirBuf buf;
} NirMod;

void nir_buf_init(NirBuf *b);
void nir_buf_free(NirBuf *b);
void nir_buf_clear(NirBuf *b);
void nir_push(NirBuf *b, uint32_t w);
void nir_push_u64(NirBuf *b, uint64_t v);
void nir_push_i64(NirBuf *b, int64_t v);
void nir_push_bytes_padded(NirBuf *b, const void *data, size_t byte_len);
void nir_push_words(NirBuf *b, const uint32_t *words, size_t n);
void nir_push_record(NirBuf *b, uint16_t opcode, const uint32_t *payload, size_t nwords);

void nir_strtab_init(NirStrTab *st);
void nir_strtab_free(NirStrTab *st);
uint32_t nir_strtab_intern(NirStrTab *st, const char *s);
void nir_strtab_encode(const NirStrTab *st, NirBuf *out);

void nir_func_init(NirFuncBuf *fb);
void nir_func_free(NirFuncBuf *fb);
void nir_func_reset(NirFuncBuf *fb);

void nir_mod_init(NirMod *m);
void nir_mod_free(NirMod *m);
void nir_mod_write_file(const NirMod *m, FILE *out);

// Enum string -> discriminant lookups (njvm_bin.c)
uint32_t nir_target_kind_id(const char *name);
uint32_t nir_type_id(const char *name);
uint32_t nir_mem_type_id(const char *name);
uint32_t nir_binary_op_id(const char *name);
uint32_t nir_unary_op_id(const char *name);
uint32_t nir_atomic_op_id(const char *name);

// ───────────────────────── expression tree (njvm_ir.c) ─────────────────────────

typedef struct E E;

typedef enum {
  E_LOCAL,
  E_GLOBAL,
  E_CONST_I32,  // Const { ty, ConstVal::I32(v) }
  E_CONST_I64,
  E_CONST_F32,
  E_CONST_F64,
  E_BINARY,     // Binary { op, lhs, rhs, ty }
  E_UNARY,      // Unary { op, val, ty }
  E_CONVERT,    // Convert { from, to, val }
  E_BITCAST,    // Bitcast { from, to, val }
  E_LOAD,       // Load { ty, ptr, offset, align }
  E_SELECT,     // Select { cond, then_val, else_val }
  E_LABELADDR,  // LabelAddr(idx): pre-lowering `&&label` marker
  E_MEMSIZE,    // MemorySize
  E_MEMGROW,    // MemoryGrow { delta: a }
  E_EXTERN_GLOBAL_ADDR, // ExternGlobalAddr(idx) -> Ptr
  E_FUNC_ADDR,          // FuncAddr(idx) -> Ptr
  E_GPU_BUILTIN,        // GpuBuiltin(idx) -> U32
  E_GPU_SHARED_ADDR,    // GpuSharedAddr(idx) -> Ptr
} EKind;

struct E {
  EKind kind;
  const char *ty;
  uint32_t idx;
  int64_t val;
  const char *op;
  const char *op_ty;
  E *a;
  E *b;
  E *c;
  const char *memty;
  uint32_t offset;
  uint32_t align;
};

E *e_new(EKind kind, const char *ty);
E *e_local(uint32_t idx, const char *ty);
E *e_global(uint32_t idx, const char *ty);
E *e_i32(int32_t v);
E *e_i64(int64_t v);
E *e_f32(uint32_t bits);
E *e_f64(uint64_t bits);
E *e_binary(const char *op, const char *ty, E *a, E *b);
E *e_unary(const char *op, const char *ty, E *a);
E *e_convert(const char *from, const char *to, E *a);
E *e_bitcast(const char *from, const char *to, E *a);
E *e_load(const char *memty, E *ptr, uint32_t offset, uint32_t align);
E *e_ptr_i32(int32_t v);
E *e_ptr_i64(int64_t v);
E *e_extern_global_addr(uint32_t idx);
E *e_func_addr(uint32_t idx);
E *e_gpu_builtin(uint32_t id);
E *e_gpu_shared_addr(uint32_t idx);
E *e_memsize(void);
E *e_memgrow(E *delta);
void e_free(E *e);

uint32_t nj_emit_expr(NirFuncBuf *fb, const E *e);

// ───────────────────────── ops (njvm_ir.c) ─────────────────────────

void nj_op_label(NirFuncBuf *fb, uint32_t id);
void nj_op_jmp(NirFuncBuf *fb, uint32_t target);
void nj_op_jmpif(NirFuncBuf *fb, const E *cond, uint32_t target);
void nj_op_brtable(NirFuncBuf *fb, const E *index, const uint32_t *targets, size_t n, uint32_t dflt);
void nj_op_localset(NirFuncBuf *fb, uint32_t idx, const E *val);
void nj_op_globalset(NirFuncBuf *fb, uint32_t idx, const E *val);
void nj_op_store(NirFuncBuf *fb, const char *memty, const E *ptr, const E *val, uint32_t offset, uint32_t align);
void nj_op_volatile_load(NirFuncBuf *fb, const char *memty, const E *ptr, uint32_t dst);
void nj_op_volatile_store(NirFuncBuf *fb, const char *memty, const E *ptr, const E *val);
void nj_op_alloca(NirFuncBuf *fb, const E *size, uint32_t align, uint32_t dst);
void nj_op_stack_save(NirFuncBuf *fb, uint32_t dst);
void nj_op_stack_restore(NirFuncBuf *fb, const E *ptr);
void nj_op_memorycopy(NirFuncBuf *fb, const E *dest, const E *src, const E *len);
void nj_op_memoryinit(NirFuncBuf *fb, uint32_t data_idx, const E *dest, const E *src, const E *len);
void nj_op_datadrop(NirFuncBuf *fb, uint32_t data_idx);
void nj_op_memoryfill(NirFuncBuf *fb, const E *dest, const E *val, const E *len);
void nj_op_memorygrow(NirFuncBuf *fb, const E *delta);
void nj_op_memorysize(NirFuncBuf *fb);
void nj_op_atomic(NirFuncBuf *fb, const char *op, uint32_t width, uint32_t offset, const E *ptr,
                  const E *val, const E *replacement, int32_t dest);
void nj_op_overflow_arith(NirFuncBuf *fb, uint32_t operation, const char *ty, const E *lhs, const E *rhs,
                          uint32_t value, uint32_t overflowed);
void nj_op_setjmp(NirFuncBuf *fb, const E *buf, uint32_t dest);
void nj_op_longjmp(NirFuncBuf *fb, const E *buf, const E *val);
void nj_op_call(NirFuncBuf *fb, uint32_t func, E *const *args, size_t nargs);
void nj_op_return_call(NirFuncBuf *fb, uint32_t func, E *const *args, size_t nargs);
void nj_op_return_callc(NirFuncBuf *fb, uint32_t func_idx, E *const *args, size_t nargs);
void nj_op_return_callc_indirect(NirFuncBuf *fb, uint32_t sig_idx, const E *callee, E *const *args, size_t nargs);
void nj_op_return(NirFuncBuf *fb, const E *val);
void nj_op_return_void(NirFuncBuf *fb);
void nj_op_drop(NirFuncBuf *fb, const E *val);
void nj_op_gotoindirect(NirFuncBuf *fb, const E *target);
void nj_op_localset_call(NirFuncBuf *fb, uint32_t idx, uint32_t func, E *const *args, size_t nargs);
void nj_op_callindirect(NirFuncBuf *fb, uint32_t type_idx, uint32_t table_idx, const E *callee,
                        E *const *args, size_t nargs);
void nj_op_localset_callindirect(NirFuncBuf *fb, uint32_t idx, uint32_t type_idx, uint32_t table_idx,
                                 const E *callee, E *const *args, size_t nargs);
void nj_op_unreachable(NirFuncBuf *fb);
void nj_op_nop(NirFuncBuf *fb);
void nj_op_gpu_barrier(NirFuncBuf *fb, uint32_t kind, uint32_t scope);
void nj_op_callc(NirFuncBuf *fb, uint32_t func_idx, int32_t sig_override, E *const *args, size_t nargs,
                 const E *sret_dst, int32_t ret_local);
void nj_op_callc_indirect(NirFuncBuf *fb, uint32_t sig_idx, const E *callee, E *const *args, size_t nargs,
                          const E *sret_dst, int32_t ret_local);

// ───────────────────────── codegen.c ─────────────────────────

typedef struct Obj Obj;

void njvm_emit_module(Obj *prog, NirMod *m);

#endif
