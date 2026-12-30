// NJVM Binary IR (.nir) v1 low-level 32-bit word stream writer and string table.

#include "wcc.h"
#include "njvm.h"

#include <stdlib.h>
#include <string.h>

void nir_buf_init(NirBuf *b) {
  b->words = NULL;
  b->len = 0;
  b->cap = 0;
}

void nir_buf_free(NirBuf *b) {
  free(b->words);
  b->words = NULL;
  b->len = 0;
  b->cap = 0;
}

void nir_buf_clear(NirBuf *b) {
  b->len = 0;
}

static void nir_reserve(NirBuf *b, size_t extra) {
  size_t need = b->len + extra;
  if (need <= b->cap)
    return;
  size_t cap = b->cap ? b->cap : 256;
  while (cap < need)
    cap *= 2;
  uint32_t *p = realloc(b->words, cap * sizeof(uint32_t));
  if (!p)
    error("out of memory");
  b->words = p;
  b->cap = cap;
}

void nir_push(NirBuf *b, uint32_t w) {
  nir_reserve(b, 1);
  b->words[b->len++] = w;
}

void nir_push_u64(NirBuf *b, uint64_t v) {
  nir_reserve(b, 2);
  b->words[b->len++] = (uint32_t)(v & 0xFFFFFFFFu);
  b->words[b->len++] = (uint32_t)(v >> 32);
}

void nir_push_i64(NirBuf *b, int64_t v) {
  nir_push_u64(b, (uint64_t)v);
}

void nir_push_words(NirBuf *b, const uint32_t *words, size_t n) {
  if (!n)
    return;
  nir_reserve(b, n);
  memcpy(b->words + b->len, words, n * sizeof(uint32_t));
  b->len += n;
}

void nir_push_bytes_padded(NirBuf *b, const void *data, size_t byte_len) {
  size_t nwords = (byte_len + 3) / 4;
  nir_reserve(b, 1 + nwords);
  b->words[b->len++] = (uint32_t)byte_len;
  const unsigned char *p = (const unsigned char *)data;
  size_t i = 0;
  for (; i + 4 <= byte_len; i += 4) {
    uint32_t w = (uint32_t)p[i] |
                 ((uint32_t)p[i + 1] << 8) |
                 ((uint32_t)p[i + 2] << 16) |
                 ((uint32_t)p[i + 3] << 24);
    b->words[b->len++] = w;
  }
  if (i < byte_len) {
    uint32_t w = 0;
    for (size_t k = 0; i + k < byte_len; k++)
      w |= ((uint32_t)p[i + k]) << (k * 8);
    b->words[b->len++] = w;
  }
}

void nir_push_record(NirBuf *b, uint16_t opcode, const uint32_t *payload, size_t nwords) {
  size_t short_total = 1 + nwords;
  if (short_total < NIR_LONG_RECORD_MARKER) {
    nir_reserve(b, short_total);
    b->words[b->len++] = ((uint32_t)short_total << 16) | (uint32_t)opcode;
  } else {
    size_t long_total = 2 + nwords;
    nir_reserve(b, long_total);
    b->words[b->len++] = (NIR_LONG_RECORD_MARKER << 16) | (uint32_t)opcode;
    b->words[b->len++] = (uint32_t)long_total;
  }
  if (nwords) {
    memcpy(b->words + b->len, payload, nwords * sizeof(uint32_t));
    b->len += nwords;
  }
}

// ───────────────────────── STRTAB ─────────────────────────

static uint64_t fnv1a(const char *s) {
  uint64_t h = 14695981039346656037ULL;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    h ^= *p;
    h *= 1099511628211ULL;
  }
  return h;
}

void nir_strtab_init(NirStrTab *st) {
  st->strings = NULL;
  st->len = 0;
  st->cap = 0;
  st->nbuckets = 64;
  st->buckets = calloc(st->nbuckets, sizeof(uint32_t));
  if (!st->buckets)
    error("out of memory");
}

void nir_strtab_free(NirStrTab *st) {
  for (size_t i = 0; i < st->len; i++)
    free(st->strings[i]);
  free(st->strings);
  free(st->buckets);
  st->strings = NULL;
  st->buckets = NULL;
  st->len = st->cap = st->nbuckets = 0;
}

static void strtab_rehash(NirStrTab *st) {
  size_t new_nb = st->nbuckets * 2;
  uint32_t *nb = calloc(new_nb, sizeof(uint32_t));
  if (!nb)
    error("out of memory");
  size_t mask = new_nb - 1;
  for (size_t i = 0; i < st->len; i++) {
    size_t slot = (size_t)(fnv1a(st->strings[i]) & mask);
    while (nb[slot])
      slot = (slot + 1) & mask;
    nb[slot] = (uint32_t)(i + 1);
  }
  free(st->buckets);
  st->buckets = nb;
  st->nbuckets = new_nb;
}

uint32_t nir_strtab_intern(NirStrTab *st, const char *s) {
  if (!s)
    s = "";
  if ((st->len + 1) * 10 >= st->nbuckets * 7)
    strtab_rehash(st);
  size_t mask = st->nbuckets - 1;
  size_t slot = (size_t)(fnv1a(s) & mask);
  while (st->buckets[slot]) {
    uint32_t id = st->buckets[slot] - 1;
    if (!strcmp(st->strings[id], s))
      return id;
    slot = (slot + 1) & mask;
  }
  if (st->len == st->cap) {
    size_t ncap = st->cap ? st->cap * 2 : 64;
    char **ns = realloc(st->strings, ncap * sizeof(char *));
    if (!ns)
      error("out of memory");
    st->strings = ns;
    st->cap = ncap;
  }
  size_t slen = strlen(s);
  char *copy = malloc(slen + 1);
  if (!copy)
    error("out of memory");
  memcpy(copy, s, slen + 1);
  uint32_t id = (uint32_t)st->len;
  st->strings[st->len++] = copy;
  st->buckets[slot] = id + 1;
  return id;
}

void nir_strtab_encode(const NirStrTab *st, NirBuf *out) {
  nir_push(out, (uint32_t)st->len);
  for (size_t i = 0; i < st->len; i++)
    nir_push_bytes_padded(out, st->strings[i], strlen(st->strings[i]));
}

// ───────────────────────── Func & Mod wrappers ─────────────────────────

void nir_func_init(NirFuncBuf *fb) {
  nir_buf_init(&fb->exprs);
  fb->expr_count = 0;
  nir_buf_init(&fb->ops);
}

void nir_func_free(NirFuncBuf *fb) {
  nir_buf_free(&fb->exprs);
  nir_buf_free(&fb->ops);
  fb->expr_count = 0;
}

void nir_func_reset(NirFuncBuf *fb) {
  nir_buf_clear(&fb->exprs);
  fb->expr_count = 0;
  nir_buf_clear(&fb->ops);
}

void nir_mod_init(NirMod *m) {
  nir_buf_init(&m->buf);
}

void nir_mod_free(NirMod *m) {
  nir_buf_free(&m->buf);
}

void nir_mod_write_file(const NirMod *m, FILE *out) {
  if (!m->buf.len)
    return;
  // Little-endian host fast path (x86_64/ARM64/Wasm32 are all little-endian).
  if (fwrite(m->buf.words, sizeof(uint32_t), m->buf.len, out) != m->buf.len)
    error("failed to write .nir output");
}

// ───────────────────────── Enum discriminants ─────────────────────────

uint32_t nir_target_kind_id(const char *name) {
  if (!strcmp(name, "Wasm32")) return 0;
  if (!strcmp(name, "LinuxX86_64")) return 1;
  if (!strcmp(name, "LinuxArm64")) return 2;
  if (!strcmp(name, "DarwinX86_64")) return 3;
  if (!strcmp(name, "DarwinArm64")) return 4;
  if (!strcmp(name, "IosArm64")) return 5;
  if (!strcmp(name, "WindowsX86_64")) return 6;
  if (!strcmp(name, "WindowsArm64")) return 7;
  if (!strcmp(name, "Portable64")) return 8;
  if (!strcmp(name, "Gpu64")) return 9;
  error("internal error: unknown TargetKind %s", name);
}

uint32_t nir_type_id(const char *name) {
  if (!strcmp(name, "I8")) return 0;
  if (!strcmp(name, "U8")) return 1;
  if (!strcmp(name, "I16")) return 2;
  if (!strcmp(name, "U16")) return 3;
  if (!strcmp(name, "I32")) return 4;
  if (!strcmp(name, "U32")) return 5;
  if (!strcmp(name, "I64")) return 6;
  if (!strcmp(name, "U64")) return 7;
  if (!strcmp(name, "F32")) return 8;
  if (!strcmp(name, "F64")) return 9;
  if (!strcmp(name, "Ptr")) return 10;
  if (!strcmp(name, "V128")) return 11;
  error("internal error: unknown Type %s", name);
}

uint32_t nir_mem_type_id(const char *name) {
  if (!strcmp(name, "I8")) return 0;
  if (!strcmp(name, "U8")) return 1;
  if (!strcmp(name, "I16")) return 2;
  if (!strcmp(name, "U16")) return 3;
  if (!strcmp(name, "I32")) return 4;
  if (!strcmp(name, "I64")) return 5;
  if (!strcmp(name, "F32")) return 6;
  if (!strcmp(name, "F64")) return 7;
  if (!strcmp(name, "Ptr")) return 8;
  if (!strcmp(name, "V128")) return 9;
  error("internal error: unknown MemType %s", name);
}

uint32_t nir_binary_op_id(const char *name) {
  if (!strcmp(name, "Add")) return 0;
  if (!strcmp(name, "Sub")) return 1;
  if (!strcmp(name, "Mul")) return 2;
  if (!strcmp(name, "Div")) return 3;
  if (!strcmp(name, "Rem")) return 4;
  if (!strcmp(name, "And")) return 5;
  if (!strcmp(name, "Or")) return 6;
  if (!strcmp(name, "Xor")) return 7;
  if (!strcmp(name, "Shl")) return 8;
  if (!strcmp(name, "Shr")) return 9;
  if (!strcmp(name, "Rotl")) return 10;
  if (!strcmp(name, "Rotr")) return 11;
  if (!strcmp(name, "Lt")) return 12;
  if (!strcmp(name, "Le")) return 13;
  if (!strcmp(name, "Gt")) return 14;
  if (!strcmp(name, "Ge")) return 15;
  if (!strcmp(name, "Eq")) return 16;
  if (!strcmp(name, "Ne")) return 17;
  if (!strcmp(name, "Min")) return 18;
  if (!strcmp(name, "Max")) return 19;
  if (!strcmp(name, "Copysign")) return 20;
  error("internal error: unknown BinaryOp %s", name);
}

uint32_t nir_unary_op_id(const char *name) {
  if (!strcmp(name, "Neg")) return 0;
  if (!strcmp(name, "Not")) return 1;
  if (!strcmp(name, "Abs")) return 2;
  if (!strcmp(name, "Sqrt")) return 3;
  if (!strcmp(name, "Ceil")) return 4;
  if (!strcmp(name, "Floor")) return 5;
  if (!strcmp(name, "Trunc")) return 6;
  if (!strcmp(name, "Nearest")) return 7;
  if (!strcmp(name, "Clz")) return 8;
  if (!strcmp(name, "Ctz")) return 9;
  if (!strcmp(name, "Popcnt")) return 10;
  error("internal error: unknown UnaryOp %s", name);
}

uint32_t nir_atomic_op_id(const char *name) {
  if (!strcmp(name, "Load")) return 0;
  if (!strcmp(name, "Store")) return 1;
  if (!strcmp(name, "Add")) return 2;
  if (!strcmp(name, "Sub")) return 3;
  if (!strcmp(name, "And")) return 4;
  if (!strcmp(name, "Or")) return 5;
  if (!strcmp(name, "Xor")) return 6;
  if (!strcmp(name, "Xchg")) return 7;
  if (!strcmp(name, "Cmpxchg")) return 8;
  if (!strcmp(name, "Wait")) return 9;
  if (!strcmp(name, "Notify")) return 10;
  if (!strcmp(name, "Fence")) return 11;
  error("internal error: unknown AtomicOp %s", name);
}
