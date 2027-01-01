// NJVM Binary IR (.nir) v1 constructs: expression tree and self-delimiting op stream.

#include "wcc.h"
#include "njvm.h"

#include <stdlib.h>
#include <string.h>

// ───────────────────────── expression tree ─────────────────────────

static E *e_alloc(EKind kind, const char *ty) {
  E *e = calloc(1, sizeof(E));
  if (!e)
    error("out of memory");
  e->kind = kind;
  e->ty = ty;
  return e;
}

E *e_new(EKind kind, const char *ty) {
  return e_alloc(kind, ty);
}

E *e_local(uint32_t idx, const char *ty) {
  E *e = e_alloc(E_LOCAL, ty);
  e->idx = idx;
  return e;
}

E *e_global(uint32_t idx, const char *ty) {
  E *e = e_alloc(E_GLOBAL, ty);
  e->idx = idx;
  return e;
}

E *e_i32(int32_t v) {
  E *e = e_alloc(E_CONST_I32, "I32");
  e->val = v;
  return e;
}

E *e_i64(int64_t v) {
  E *e = e_alloc(E_CONST_I64, "I64");
  e->val = v;
  return e;
}

E *e_f32(uint32_t bits) {
  E *e = e_alloc(E_CONST_F32, "F32");
  e->val = bits;
  return e;
}

E *e_f64(uint64_t bits) {
  E *e = e_alloc(E_CONST_F64, "F64");
  e->val = (int64_t)bits;
  return e;
}

static int is_cmp_op(const char *op) {
  return !strcmp(op, "Eq") || !strcmp(op, "Ne") || !strcmp(op, "Lt") ||
         !strcmp(op, "Le") || !strcmp(op, "Gt") || !strcmp(op, "Ge");
}

E *e_binary(const char *op, const char *ty, E *a, E *b) {
  E *e = e_alloc(E_BINARY, is_cmp_op(op) ? "I32" : ty);
  e->op = op;
  e->op_ty = ty;
  e->a = a;
  e->b = b;
  return e;
}

E *e_unary(const char *op, const char *ty, E *a) {
  E *e = e_alloc(E_UNARY, ty);
  e->op = op;
  e->a = a;
  return e;
}

E *e_convert(const char *from, const char *to, E *a) {
  E *e = e_alloc(E_CONVERT, to);
  e->op = from;
  e->a = a;
  return e;
}

E *e_bitcast(const char *from, const char *to, E *a) {
  E *e = e_alloc(E_BITCAST, to);
  e->op = from;
  e->a = a;
  return e;
}

E *e_load(const char *memty, E *ptr, uint32_t offset, uint32_t align) {
  E *e = e_alloc(E_LOAD, memty);
  e->memty = memty;
  e->a = ptr;
  e->offset = offset;
  e->align = align;
  return e;
}

E *e_ptr_i32(int32_t v) {
  E *e = e_alloc(E_CONST_I32, "Ptr");
  e->val = v;
  return e;
}

E *e_ptr_i64(int64_t v) {
  E *e = e_alloc(E_CONST_I64, "Ptr");
  e->val = v;
  return e;
}

E *e_extern_global_addr(uint32_t idx) {
  E *e = e_alloc(E_EXTERN_GLOBAL_ADDR, "Ptr");
  e->idx = idx;
  return e;
}

E *e_func_addr(uint32_t idx) {
  E *e = e_alloc(E_FUNC_ADDR, "Ptr");
  e->idx = idx;
  return e;
}

E *e_gpu_builtin(uint32_t id) {
  E *e = e_alloc(E_GPU_BUILTIN, "U32");
  e->idx = id;
  return e;
}

E *e_gpu_shared_addr(uint32_t idx) {
  E *e = e_alloc(E_GPU_SHARED_ADDR, "Ptr");
  e->idx = idx;
  return e;
}

E *e_memsize(void) {
  return e_alloc(E_MEMSIZE, "I32");
}

E *e_memgrow(E *delta) {
  E *e = e_alloc(E_MEMGROW, "I32");
  e->a = delta;
  return e;
}

void e_free(E *e) {
  if (!e)
    return;
  e_free(e->a);
  e_free(e->b);
  e_free(e->c);
  free(e);
}

// ───────────────────────── expression emission ─────────────────────────

static uint32_t push_expr_rec(NirFuncBuf *fb, uint16_t opcode, const uint32_t *payload, size_t n) {
  uint32_t id = fb->expr_count++;
  nir_push_record(&fb->exprs, opcode, payload, n);
  return id;
}

uint32_t nj_emit_expr(NirFuncBuf *fb, const E *e) {
  switch (e->kind) {
  case E_LOCAL: {
    uint32_t p[1] = { e->idx };
    return push_expr_rec(fb, NIR_EXPR_LOCAL_GET, p, 1);
  }
  case E_GLOBAL: {
    uint32_t p[1] = { e->idx };
    return push_expr_rec(fb, NIR_EXPR_GLOBAL_GET, p, 1);
  }
  case E_CONST_I32: {
    uint32_t p[3] = { nir_type_id(e->ty), NIR_CONST_I32, (uint32_t)(int32_t)e->val };
    return push_expr_rec(fb, NIR_EXPR_CONST, p, 3);
  }
  case E_CONST_I64: {
    uint64_t u = (uint64_t)e->val;
    uint32_t p[4] = {
      nir_type_id(e->ty), NIR_CONST_I64,
      (uint32_t)(u & 0xFFFFFFFFu), (uint32_t)(u >> 32)
    };
    return push_expr_rec(fb, NIR_EXPR_CONST, p, 4);
  }
  case E_CONST_F32: {
    uint32_t p[3] = { nir_type_id(e->ty), NIR_CONST_F32, (uint32_t)e->val };
    return push_expr_rec(fb, NIR_EXPR_CONST, p, 3);
  }
  case E_CONST_F64: {
    uint64_t u = (uint64_t)e->val;
    uint32_t p[4] = {
      nir_type_id(e->ty), NIR_CONST_F64,
      (uint32_t)(u & 0xFFFFFFFFu), (uint32_t)(u >> 32)
    };
    return push_expr_rec(fb, NIR_EXPR_CONST, p, 4);
  }
  case E_BINARY: {
    if (strcmp(e->op_ty, e->a->ty) || strcmp(e->op_ty, e->b->ty))
      error("internal error: %s in %s with operands of %s and %s", e->op, e->op_ty, e->a->ty,
            e->b->ty);
    uint32_t l = nj_emit_expr(fb, e->a);
    uint32_t r = nj_emit_expr(fb, e->b);
    uint32_t p[4] = { nir_binary_op_id(e->op), nir_type_id(e->op_ty), l, r };
    return push_expr_rec(fb, NIR_EXPR_BINARY, p, 4);
  }
  case E_UNARY: {
    uint32_t v = nj_emit_expr(fb, e->a);
    uint32_t p[3] = { nir_unary_op_id(e->op), nir_type_id(e->ty), v };
    return push_expr_rec(fb, NIR_EXPR_UNARY, p, 3);
  }
  case E_CONVERT: {
    uint32_t v = nj_emit_expr(fb, e->a);
    uint32_t p[3] = { nir_type_id(e->op), nir_type_id(e->ty), v };
    return push_expr_rec(fb, NIR_EXPR_CONVERT, p, 3);
  }
  case E_BITCAST: {
    uint32_t v = nj_emit_expr(fb, e->a);
    uint32_t p[3] = { nir_type_id(e->op), nir_type_id(e->ty), v };
    return push_expr_rec(fb, NIR_EXPR_BITCAST, p, 3);
  }
  case E_LOAD: {
    uint32_t ptr_id = nj_emit_expr(fb, e->a);
    uint32_t p[4] = { nir_mem_type_id(e->memty), ptr_id, e->offset, e->align };
    return push_expr_rec(fb, NIR_EXPR_LOAD, p, 4);
  }
  case E_SELECT: {
    uint32_t c = nj_emit_expr(fb, e->a);
    uint32_t t = nj_emit_expr(fb, e->b);
    uint32_t el = nj_emit_expr(fb, e->c);
    uint32_t p[3] = { c, t, el };
    return push_expr_rec(fb, NIR_EXPR_SELECT, p, 3);
  }
  case E_LABELADDR: {
    uint32_t p[1] = { e->idx };
    return push_expr_rec(fb, NIR_EXPR_LABEL_ADDR, p, 1);
  }
  case E_MEMSIZE:
    return push_expr_rec(fb, NIR_EXPR_MEMORY_SIZE, NULL, 0);
  case E_MEMGROW: {
    uint32_t d = nj_emit_expr(fb, e->a);
    uint32_t p[1] = { d };
    return push_expr_rec(fb, NIR_EXPR_MEMORY_GROW, p, 1);
  }
  case E_EXTERN_GLOBAL_ADDR: {
    uint32_t p[1] = { e->idx };
    return push_expr_rec(fb, NIR_EXPR_EXTERN_GLOBAL_ADDR, p, 1);
  }
  case E_FUNC_ADDR: {
    uint32_t p[1] = { e->idx };
    return push_expr_rec(fb, NIR_EXPR_FUNC_ADDR, p, 1);
  }
  case E_GPU_BUILTIN: {
    uint32_t p[1] = { e->idx };
    return push_expr_rec(fb, NIR_EXPR_GPU_BUILTIN, p, 1);
  }
  case E_GPU_SHARED_ADDR: {
    uint32_t p[1] = { e->idx };
    return push_expr_rec(fb, NIR_EXPR_GPU_SHARED_ADDR, p, 1);
  }
  }
  error("internal error: unknown EKind %d", (int)e->kind);
}

// ───────────────────────── ops ─────────────────────────

void nj_op_label(NirFuncBuf *fb, uint32_t id) {
  uint32_t p[2] = { id, 0 };
  nir_push_record(&fb->ops, NIR_OP_LABEL, p, 2);
}

void nj_op_jmp(NirFuncBuf *fb, uint32_t target) {
  uint32_t p[1] = { target };
  nir_push_record(&fb->ops, NIR_OP_JMP, p, 1);
}

void nj_op_jmpif(NirFuncBuf *fb, const E *cond, uint32_t target) {
  uint32_t p[2] = { nj_emit_expr(fb, cond), target };
  nir_push_record(&fb->ops, NIR_OP_JMP_IF, p, 2);
}

void nj_op_brtable(NirFuncBuf *fb, const E *index, const uint32_t *targets, size_t n, uint32_t dflt) {
  uint32_t idx_id = nj_emit_expr(fb, index);
  size_t total = 3 + n;
  uint32_t stack_buf[32];
  uint32_t *p = total <= 32 ? stack_buf : malloc(total * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  p[0] = idx_id;
  p[1] = dflt;
  p[2] = (uint32_t)n;
  if (n)
    memcpy(p + 3, targets, n * sizeof(uint32_t));
  nir_push_record(&fb->ops, NIR_OP_BR_TABLE, p, total);
  if (p != stack_buf)
    free(p);
}

void nj_op_localset(NirFuncBuf *fb, uint32_t idx, const E *val) {
  uint32_t p[2] = { idx, nj_emit_expr(fb, val) };
  nir_push_record(&fb->ops, NIR_OP_LOCAL_SET, p, 2);
}

void nj_op_globalset(NirFuncBuf *fb, uint32_t idx, const E *val) {
  uint32_t p[2] = { idx, nj_emit_expr(fb, val) };
  nir_push_record(&fb->ops, NIR_OP_GLOBAL_SET, p, 2);
}

void nj_op_store(NirFuncBuf *fb, const char *memty, const E *ptr, const E *val, uint32_t offset, uint32_t align) {
  uint32_t p[5] = {
    nir_mem_type_id(memty),
    nj_emit_expr(fb, ptr),
    nj_emit_expr(fb, val),
    offset,
    align
  };
  nir_push_record(&fb->ops, NIR_OP_STORE, p, 5);
}

void nj_op_volatile_load(NirFuncBuf *fb, const char *memty, const E *ptr, uint32_t dst) {
  uint32_t p[3] = {
    nir_mem_type_id(memty),
    nj_emit_expr(fb, ptr),
    dst
  };
  nir_push_record(&fb->ops, NIR_OP_VOLATILE_LOAD, p, 3);
}

void nj_op_volatile_store(NirFuncBuf *fb, const char *memty, const E *ptr, const E *val) {
  uint32_t p[3] = {
    nir_mem_type_id(memty),
    nj_emit_expr(fb, ptr),
    nj_emit_expr(fb, val)
  };
  nir_push_record(&fb->ops, NIR_OP_VOLATILE_STORE, p, 3);
}

void nj_op_alloca(NirFuncBuf *fb, const E *size, uint32_t align, uint32_t dst) {
  uint32_t p[3] = { nj_emit_expr(fb, size), align, dst };
  nir_push_record(&fb->ops, NIR_OP_ALLOCA, p, 3);
}

void nj_op_stack_save(NirFuncBuf *fb, uint32_t dst) {
  uint32_t p[1] = { dst };
  nir_push_record(&fb->ops, NIR_OP_STACK_SAVE, p, 1);
}

void nj_op_stack_restore(NirFuncBuf *fb, const E *ptr) {
  uint32_t p[1] = { nj_emit_expr(fb, ptr) };
  nir_push_record(&fb->ops, NIR_OP_STACK_RESTORE, p, 1);
}

void nj_op_memorycopy(NirFuncBuf *fb, const E *dest, const E *src, const E *len) {
  uint32_t p[3] = { nj_emit_expr(fb, dest), nj_emit_expr(fb, src), nj_emit_expr(fb, len) };
  nir_push_record(&fb->ops, NIR_OP_MEMORY_COPY, p, 3);
}

void nj_op_memoryinit(NirFuncBuf *fb, uint32_t data_idx, const E *dest, const E *src, const E *len) {
  uint32_t p[4] = {
    data_idx,
    nj_emit_expr(fb, dest),
    nj_emit_expr(fb, src),
    nj_emit_expr(fb, len)
  };
  nir_push_record(&fb->ops, NIR_OP_MEMORY_INIT, p, 4);
}

void nj_op_datadrop(NirFuncBuf *fb, uint32_t data_idx) {
  uint32_t p[1] = { data_idx };
  nir_push_record(&fb->ops, NIR_OP_DATA_DROP, p, 1);
}

void nj_op_memoryfill(NirFuncBuf *fb, const E *dest, const E *val, const E *len) {
  uint32_t p[3] = { nj_emit_expr(fb, dest), nj_emit_expr(fb, val), nj_emit_expr(fb, len) };
  nir_push_record(&fb->ops, NIR_OP_MEMORY_FILL, p, 3);
}

void nj_op_memorygrow(NirFuncBuf *fb, const E *delta) {
  uint32_t p[1] = { nj_emit_expr(fb, delta) };
  nir_push_record(&fb->ops, NIR_OP_MEMORY_GROW, p, 1);
}

void nj_op_memorysize(NirFuncBuf *fb) {
  nir_push_record(&fb->ops, NIR_OP_MEMORY_SIZE, NULL, 0);
}

void nj_op_overflow_arith(NirFuncBuf *fb, uint32_t operation, const char *ty, const E *lhs, const E *rhs,
                          uint32_t value, uint32_t overflowed) {
  uint32_t lhs_id = nj_emit_expr(fb, lhs);
  uint32_t rhs_id = nj_emit_expr(fb, rhs);
  uint32_t p[6] = { operation, nir_type_id(ty), lhs_id, rhs_id, value, overflowed };
  nir_push_record(&fb->ops, NIR_OP_OVERFLOW_ARITH, p, 6);
}

void nj_op_atomic(NirFuncBuf *fb, const char *op, uint32_t width, uint32_t offset, const E *ptr,
                  const E *val, const E *replacement, int32_t dest) {
  uint32_t ptr_id = ptr ? nj_emit_expr(fb, ptr) : NIR_NONE_U32;
  uint32_t val_id = val ? nj_emit_expr(fb, val) : NIR_NONE_U32;
  uint32_t rep_id = replacement ? nj_emit_expr(fb, replacement) : NIR_NONE_U32;
  uint32_t dest_id = dest < 0 ? NIR_NONE_U32 : (uint32_t)dest;
  uint32_t p[7] = {
    nir_atomic_op_id(op), width, offset, ptr_id, val_id, rep_id, dest_id
  };
  nir_push_record(&fb->ops, NIR_OP_ATOMIC, p, 7);
}

void nj_op_setjmp(NirFuncBuf *fb, const E *buf, uint32_t dest) {
  uint32_t p[2] = { nj_emit_expr(fb, buf), dest };
  nir_push_record(&fb->ops, NIR_OP_SETJMP, p, 2);
}

void nj_op_longjmp(NirFuncBuf *fb, const E *buf, const E *val) {
  uint32_t p[2] = { nj_emit_expr(fb, buf), nj_emit_expr(fb, val) };
  nir_push_record(&fb->ops, NIR_OP_LONGJMP, p, 2);
}

void nj_op_call(NirFuncBuf *fb, uint32_t func, E *const *args, size_t nargs) {
  size_t total = 2 + nargs;
  uint32_t stack_buf[32];
  uint32_t *p = total <= 32 ? stack_buf : malloc(total * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  p[0] = func;
  p[1] = (uint32_t)nargs;
  for (size_t i = 0; i < nargs; i++)
    p[2 + i] = nj_emit_expr(fb, args[i]);
  nir_push_record(&fb->ops, NIR_OP_CALL, p, total);
  if (p != stack_buf)
    free(p);
}

void nj_op_localset_call(NirFuncBuf *fb, uint32_t idx, uint32_t func, E *const *args, size_t nargs) {
  size_t total = 2 + nargs;
  uint32_t stack_buf[32];
  uint32_t *p = total <= 32 ? stack_buf : malloc(total * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  p[0] = func;
  p[1] = (uint32_t)nargs;
  for (size_t i = 0; i < nargs; i++)
    p[2 + i] = nj_emit_expr(fb, args[i]);
  uint32_t call_id = push_expr_rec(fb, NIR_EXPR_CALL, p, total);
  if (p != stack_buf)
    free(p);
  uint32_t lp[2] = { idx, call_id };
  nir_push_record(&fb->ops, NIR_OP_LOCAL_SET, lp, 2);
}

void nj_op_callindirect(NirFuncBuf *fb, uint32_t type_idx, uint32_t table_idx, const E *callee,
                        E *const *args, size_t nargs) {
  uint32_t callee_id = nj_emit_expr(fb, callee);
  size_t total = 4 + nargs;
  uint32_t stack_buf[32];
  uint32_t *p = total <= 32 ? stack_buf : malloc(total * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  p[0] = type_idx;
  p[1] = table_idx;
  p[2] = callee_id;
  p[3] = (uint32_t)nargs;
  for (size_t i = 0; i < nargs; i++)
    p[4 + i] = nj_emit_expr(fb, args[i]);
  nir_push_record(&fb->ops, NIR_OP_CALL_INDIRECT, p, total);
  if (p != stack_buf)
    free(p);
}

void nj_op_localset_callindirect(NirFuncBuf *fb, uint32_t idx, uint32_t type_idx, uint32_t table_idx,
                                 const E *callee, E *const *args, size_t nargs) {
  uint32_t callee_id = nj_emit_expr(fb, callee);
  size_t total = 4 + nargs;
  uint32_t stack_buf[32];
  uint32_t *p = total <= 32 ? stack_buf : malloc(total * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  p[0] = type_idx;
  p[1] = table_idx;
  p[2] = callee_id;
  p[3] = (uint32_t)nargs;
  for (size_t i = 0; i < nargs; i++)
    p[4 + i] = nj_emit_expr(fb, args[i]);
  uint32_t call_id = push_expr_rec(fb, NIR_EXPR_CALL_INDIRECT, p, total);
  if (p != stack_buf)
    free(p);
  uint32_t lp[2] = { idx, call_id };
  nir_push_record(&fb->ops, NIR_OP_LOCAL_SET, lp, 2);
}

void nj_op_callc(NirFuncBuf *fb, uint32_t func_idx, int32_t sig_override, E *const *args, size_t nargs,
                 const E *sret_dst, int32_t ret_local) {
  uint32_t sret_id = sret_dst ? nj_emit_expr(fb, sret_dst) : NIR_NONE_U32;
  size_t total = 5 + nargs;
  uint32_t stack_buf[32];
  uint32_t *p = total <= 32 ? stack_buf : malloc(total * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  p[0] = func_idx;
  p[1] = sig_override >= 0 ? (uint32_t)sig_override : NIR_NONE_U32;
  p[2] = sret_id;
  p[3] = ret_local >= 0 ? (uint32_t)ret_local : NIR_NONE_U32;
  p[4] = (uint32_t)nargs;
  for (size_t i = 0; i < nargs; i++)
    p[5 + i] = nj_emit_expr(fb, args[i]);
  nir_push_record(&fb->ops, NIR_OP_CALL_C, p, total);
  if (p != stack_buf)
    free(p);
}

void nj_op_callc_indirect(NirFuncBuf *fb, uint32_t sig_idx, const E *callee, E *const *args, size_t nargs,
                          const E *sret_dst, int32_t ret_local) {
  uint32_t callee_id = nj_emit_expr(fb, callee);
  uint32_t sret_id = sret_dst ? nj_emit_expr(fb, sret_dst) : NIR_NONE_U32;
  size_t total = 5 + nargs;
  uint32_t stack_buf[32];
  uint32_t *p = total <= 32 ? stack_buf : malloc(total * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  p[0] = sig_idx;
  p[1] = callee_id;
  p[2] = sret_id;
  p[3] = ret_local >= 0 ? (uint32_t)ret_local : NIR_NONE_U32;
  p[4] = (uint32_t)nargs;
  for (size_t i = 0; i < nargs; i++)
    p[5 + i] = nj_emit_expr(fb, args[i]);
  nir_push_record(&fb->ops, NIR_OP_CALL_C_INDIRECT, p, total);
  if (p != stack_buf)
    free(p);
}

static void push_tail_call(NirFuncBuf *fb, uint32_t op, const uint32_t *callee, size_t callee_words,
                           E *const *args, size_t nargs) {
  size_t total = callee_words + 1 + nargs;
  uint32_t *p = malloc(total * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  memcpy(p, callee, callee_words * sizeof(uint32_t));
  p[callee_words] = (uint32_t)nargs;
  for (size_t i = 0; i < nargs; i++)
    p[callee_words + 1 + i] = nj_emit_expr(fb, args[i]);
  nir_push_record(&fb->ops, op, p, total);
  free(p);
}

void nj_op_return_call(NirFuncBuf *fb, uint32_t func, E *const *args, size_t nargs) {
  push_tail_call(fb, NIR_OP_RETURN_CALL, &func, 1, args, nargs);
}

void nj_op_return_callc(NirFuncBuf *fb, uint32_t func_idx, E *const *args, size_t nargs) {
  push_tail_call(fb, NIR_OP_RETURN_CALL_C, &func_idx, 1, args, nargs);
}

void nj_op_return_callc_indirect(NirFuncBuf *fb, uint32_t sig_idx, const E *callee, E *const *args, size_t nargs) {
  uint32_t target[2] = { sig_idx, nj_emit_expr(fb, callee) };
  push_tail_call(fb, NIR_OP_RETURN_CALL_C_INDIRECT, target, 2, args, nargs);
}

void nj_op_return(NirFuncBuf *fb, const E *val) {
  if (val) {
    uint32_t p[2] = { 1, nj_emit_expr(fb, val) };
    nir_push_record(&fb->ops, NIR_OP_RETURN, p, 2);
  } else {
    uint32_t p[1] = { 0 };
    nir_push_record(&fb->ops, NIR_OP_RETURN, p, 1);
  }
}

void nj_op_return_void(NirFuncBuf *fb) {
  nj_op_return(fb, NULL);
}

void nj_op_drop(NirFuncBuf *fb, const E *val) {
  uint32_t p[1] = { nj_emit_expr(fb, val) };
  nir_push_record(&fb->ops, NIR_OP_DROP, p, 1);
}

void nj_op_gotoindirect(NirFuncBuf *fb, const E *target) {
  uint32_t p[1] = { nj_emit_expr(fb, target) };
  nir_push_record(&fb->ops, NIR_OP_GOTO_INDIRECT, p, 1);
}

void nj_op_unreachable(NirFuncBuf *fb) {
  nir_push_record(&fb->ops, NIR_OP_UNREACHABLE, NULL, 0);
}

void nj_op_nop(NirFuncBuf *fb) {
  nir_push_record(&fb->ops, NIR_OP_NOP, NULL, 0);
}

void nj_op_gpu_barrier(NirFuncBuf *fb, uint32_t kind, uint32_t scope) {
  uint32_t p[2] = { kind, scope };
  nir_push_record(&fb->ops, NIR_OP_GPU_BARRIER, p, 2);
}
