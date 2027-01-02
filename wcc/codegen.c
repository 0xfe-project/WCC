// wcc codegen: C AST -> NJVM Binary IR (.nir). Based on chibicc by Rui
// Ueyama (MIT license, see LICENSE).
//
// Shape of the emitted IR
// -----------------------
// Every C object lives in linear memory at a frame-relative address: the
// prologue sets `fp = sp - frame_size` and `sp = fp`, a local at `var->offset`
// is at `fp + offset`, and every Return restores `sp = fp + frame_size`. NJVM
// locals hold only temporaries, so no construct needs a special case for
// having its address taken.
//
// The function body is a flat CFG: a Label per C label, and if/else/loop/switch
// become jumps. That is the shape the IR wants (empty operand stack at labels,
// reducible CFG), and computed goto's markers (Expr::LabelAddr,
// Op::GotoIndirect) are what njvm/computed_goto.rs lowers before the encoder.
//
// Anything this file cannot represent is a hard error naming the construct and
// its source location; nothing is silently miscompiled.

#include "wcc.h"
#include "njvm.h"

#include <stdlib.h>
#include <string.h>

// Memory layout, lowest address first:
//
//   [GLOBAL_BASE, data_end)          everything with a static extent: globals,
//                                    string literals, static locals, and the
//                                    thread-local block at the front
//   [stack_base, stack_top)          the stack, growing down from stack_top
//   [stack_top, MEMORY_END)          the heap, growing up, and what sbrk hands
//                                    out once this is used up
//
// The stack comes before the heap so that the heap is contiguous with what
// sbrk returns: sbrk grows the memory and hands back the previous end, so a heap
// with a hole above it would break. The stack has no guard page below it, so
// every prologue compares sp against stack_base and traps when it has gone
// under: without that an overflow walks into the data area, and the first sign
// of it is a wrong answer far from where it happened.
//
// STACK_SIZE is headroom for the program this compiler writes, not a number the
// compiler needs to survive its input. That was worth measuring twice: a big
// array initialiser used to cost one stack frame per element (a left-deep comma
// chain; create_lvar_init), so "int t[50000] = {...}" crashed the compiler and
// the stack looked like the fix. It was not. The compiler compiles the whole of
// itself and the libc — 274 files — inside 96 KB of stack, and an initialiser of
// two hundred thousand elements does not change that (test/init-large.sh holds
// it to 256 KB). Four megabytes is what a compiled program gets for its own
// locals and recursion, and the check above turns anything past it into a trap
// instead of a corrupted heap.
//
// A big *local* initialiser meets no limit of its own now: it cost two wasm
// locals per element until temporaries were handed back (temp_mark), and a
// function may declare fifty thousand. Static arrays never had the problem —
// theirs is data, not code.
#define MEMORY_PAGES 256
#define MEMORY_END ((uint64_t)MEMORY_PAGES * 65536)
#define GLOBAL_BASE 0x1000
#define STACK_SIZE 0x400000
#define MIN_HEAP 0x10000

// Where the stack starts and the heap ends, both decided by the data layout.
static uint32_t stack_top;
static uint32_t stack_base;

// ───────────────────────── state ─────────────────────────

static NirFuncBuf *out;

static uint32_t next_label;

// Locals of the function being generated: params first, then temporaries.
static const char **local_ty;
static int nlocals;
// Temporaries that were handed back, waiting to be used again, and the ones
// still holding a value, in the order they were made. See temp_mark().
static int *temp_dead;
static int ntemp_dead, cap_temp_dead;
static int *temp_live;
static int ntemp_live, cap_temp_live;
static int local_cap;
static int nparams;

// Frame of the function being generated.
static int fp_local;
static int frame_size;
static int sp_global;
static int tls_global; /* __tls_base global index; set in emit_module for --shared-memory */

// In --shared-memory mode data segments are passive; the main instance
// initialises them once via __wasm_call_ctors (the wasm start function).
// A flag at INIT_FLAG_ADDR (the 4 bytes just before GLOBAL_BASE, in the
// null-pointer guard region) prevents workers from re-running the init.
#define INIT_FLAG_ADDR ((GLOBAL_BASE) - 4)  /* 1020 -- never allocated to any var */
struct DataSeg { int offset; int size; };
static struct DataSeg *data_segs;
static int ndata_segs;
static Obj *ctor_obj; /* __wasm_call_ctors provided function */

typedef struct {
  const char *name;
  uint32_t id;
} LabelEnt;
static LabelEnt *labels;
static int nlabels;
static int label_cap;

// The function whose body is being emitted, and every label it names. A static
// initialiser may name a label of the function it is written in ("static void
// *p[] = {&&a};"), and that function's own table is gone by the time the data
// segment is written, so the (function, name) -> id pairs are kept module-wide.
typedef struct {
  Obj *fn;
  const char *name;
  uint32_t id;
} LabelRec;
static LabelRec *label_recs;
static int nlabel_recs;
static int label_rec_cap;
static Obj *emitting_fn;

// A label a static initialiser of a function names ("static void *p[] = {&&a};"):
// which functions name which labels. A label value carries a number only if the
// function's body names the label somewhere, and a label taken in an initialiser
// is named nowhere in the body, so the body has to be told about it (see
// emit_function).
typedef struct {
  Obj *fn;
  const char *name;
} StaticLabelRef;
static StaticLabelRef *static_label_refs;
static int nstatic_label_refs;
static int static_label_ref_cap;

// A data word that is a computed-goto label number. The number depends on which
// labels a function takes the address of, so it is only known after every body
// has been emitted; the word is left zero and this says what belongs there.
typedef struct {
  uint32_t segment;
  uint32_t offset;
  uint32_t function;
  uint32_t label;
} LabelFixup;
static LabelFixup *label_fixups;
static int nlabel_fixups;
static int label_fixup_cap;

typedef struct {
  Node *node;
  uint32_t id;
} CaseEnt;
static CaseEnt *cases;
static int ncases;
static int case_cap;

// Imported functions, in source order: wasm puts them first in the function
// index space, so entry k is function index k.
typedef struct {
  const char *module;
  const char *field;
  uint32_t type_idx;
} ImportEnt;
static ImportEnt *imports;
static int nimports;
static int import_cap;

// ───────────── NJVM v2 CallC / AbiStruct / ExternGlobal tables ─────────────

typedef enum {
  ABI_VOID,
  ABI_I8,
  ABI_U8,
  ABI_I16,
  ABI_U16,
  ABI_I32,
  ABI_U32,
  ABI_I64,
  ABI_U64,
  ABI_F32,
  ABI_F64,
  ABI_PTR,
  ABI_V128,
  ABI_STRUCT,
} AbiKind;

typedef struct {
  AbiKind kind;
  uint32_t struct_id;
} AbiTypeVal;

typedef struct {
  uint32_t offset;
  AbiTypeVal ty;
} AbiFieldEnt;

typedef struct {
  uint32_t size;
  uint32_t align;
  AbiFieldEnt *fields;
  int nfields;
} AbiStructEnt;

typedef struct {
  AbiTypeVal *params;
  int nparams;
  AbiTypeVal ret;
  int32_t fixed_args; // -1 for None
} CallCSigEnt;

typedef struct {
  const char *name;
  uint32_t sig;
  bool is_noreturn;
  bool is_cold;
} ExternFuncEnt;

typedef struct {
  const char *name;
  const char *ty;
  bool mutable;
  bool is_tls;
  uint32_t size;
  uint32_t align;
} ExternGlobalEnt;

static AbiStructEnt *abi_structs;
static int nabi_structs, abi_struct_cap;

static CallCSigEnt *call_c_sigs;
static int ncall_c_sigs, call_c_sig_cap;

static ExternFuncEnt *extern_funcs;
static int nextern_funcs, extern_func_cap;

static ExternGlobalEnt *extern_globals;
static int nextern_globals, extern_global_cap;

typedef enum {
  DREL_DATA_OFFSET,
  DREL_BSS_OFFSET,
  DREL_LOCAL_FUNC,
  DREL_EXTERN_SYMBOL,
} DataRelocKind;

typedef struct {
  uint64_t offset;
  DataRelocKind kind;
  uint64_t target_val;
  const char *extern_name;
  int64_t addend;
} DataRelocEnt;

static DataRelocEnt *data_relocs;
static int ndata_relocs, data_reloc_cap;

typedef struct {
  uint32_t func_idx;
  uint32_t sig_idx;
} FuncCAbiSigEnt;

static FuncCAbiSigEnt *func_c_abi_sigs;
static int nfunc_c_abi_sigs, func_c_abi_sig_cap;

static void push_func_c_abi_sig(uint32_t func_idx, uint32_t sig_idx) {
  if (nfunc_c_abi_sigs == func_c_abi_sig_cap) {
    func_c_abi_sig_cap = func_c_abi_sig_cap ? func_c_abi_sig_cap * 2 : 8;
    func_c_abi_sigs = realloc(func_c_abi_sigs, (size_t)func_c_abi_sig_cap * sizeof(*func_c_abi_sigs));
    if (!func_c_abi_sigs)
      error("out of memory");
  }
  func_c_abi_sigs[nfunc_c_abi_sigs].func_idx = func_idx;
  func_c_abi_sigs[nfunc_c_abi_sigs].sig_idx = sig_idx;
  nfunc_c_abi_sigs++;
}

static void push_data_reloc(uint64_t offset, DataRelocKind kind, uint64_t target_val,
                            const char *extern_name, int64_t addend) {
  if (ndata_relocs == data_reloc_cap) {
    data_reloc_cap = data_reloc_cap ? data_reloc_cap * 2 : 16;
    data_relocs = realloc(data_relocs, (size_t)data_reloc_cap * sizeof(*data_relocs));
    if (!data_relocs)
      error("out of memory");
  }
  data_relocs[ndata_relocs].offset = offset;
  data_relocs[ndata_relocs].kind = kind;
  data_relocs[ndata_relocs].target_val = target_val;
  data_relocs[ndata_relocs].extern_name = extern_name;
  data_relocs[ndata_relocs].addend = addend;
  ndata_relocs++;
}

// Ops emitted into the current function body so far.
static size_t body_len;

#define OP(emit)                                                                                   \
  do {                                                                                             \
    emit;                                                                                          \
    body_len++;                                                                                    \
  } while (0)

static noreturn void unsupported(Token *tok, const char *what) {
  // A file-scope object has no token of its own to point at.
  if (!tok)
    error("njvm-cc: %s is not supported yet", what);
  error_tok(tok, "njvm-cc: %s is not supported yet", what);
}

// The same, for a message about an object rather than a place in the source:
// a file-scope object has no token, so the message may have to stand alone.
static noreturn void error_obj(Obj *var, const char *msg) {
  if (!var->tok)
    error("njvm-cc: %s", msg);
  error_tok(var->tok, "njvm-cc: %s", msg);
}

static void gen_stmt(Node *node);
static void gen_stmt_inner(Node *node);
static void gen_effects(Node *node);
static E *gen_expr(Node *node);

// ───────────────────────── types ─────────────────────────

static bool is_int128(Type *ty) {
  return ty && ty->kind == TY_INT128;
}

static bool is_aggregate(Type *ty) {
  return ty->kind == TY_STRUCT || ty->kind == TY_UNION || ty->kind == TY_ARRAY ||
         ty->kind == TY_INT128;
}

static bool is_scalar(Type *ty) {
  return !is_aggregate(ty) && ty->kind != TY_VOID;
}

// A C value that *is* its address: an array or a struct decays to it, and a
// function designator becomes a pointer to the function. Reading one of these
// would load the wrong thing, so an expression of such a type yields the
// address.
static bool is_addr_value(Type *ty) {
  return is_aggregate(ty) || ty->kind == TY_FUNC || ty->kind == TY_VLA;
}

// Pointer-width memory access: MemType::Ptr is 4 bytes on Wasm32 and 8 bytes on Native64.
#define PTR_MEM "Ptr"
// An address as a value, rather than as the contents of a memory word. NJVM-IR
// has a type of its own for this (Type::Ptr, "equivalent to I32 in code
// generation"), and the difference is not cosmetic: the signedness of a type is
// what selects the comparison instruction, and C compares addresses as
// unsigned. With pointers carried as plain I32, the comparison of two of them
// came out signed, so (void *)0xffffffffffffffff > (void *)0 answered 0 here
// where C says 1.
#define PTR_TY "Ptr"

static E *e_ptr(int64_t v) {
  return target.ptr_size == 8 ? e_ptr_i64(v) : e_ptr_i32((int32_t)v);
}

static const char *sp_ir_ty(void) {
  return target.ptr_size == 8 ? PTR_TY : "I32";
}

// Where the thread-local block is. There is one execution context in this
// runtime, so there is one TLS block, laid out with the globals and never copied:
// the three __builtin_wasm_tls_* intrinsics report these numbers, and a runtime
// with threads would use them to give each thread its own copy of the initial
// data. Filled in by assign_global_offsets.
static int tls_base;
static long bss_base;
static int tls_size;
static long native_tdata_size;
static long native_tbss_size;
static int tls_align = 1;

// The NJVM-IR type of a C scalar. A pointer is an i32: a wasm32 address.
//
// The signedness of a 4- or 8-byte integer is part of the type, because the IR
// picks the signed or the unsigned instruction from it: an unsigned divide, a
// right shift, a less-than. Narrow integers are promoted to int before any
// arithmetic (usual_arith_conv), so they never reach here needing a U type.
static Token *cur_tok;

static const char *ir_ty(Type *ty) {
  switch (ty->kind) {
  case TY_FLOAT:
    return "F32";
  case TY_DOUBLE:
  case TY_LDOUBLE:
    return "F64";
  case TY_PTR:
  case TY_ARRAY:
  case TY_FUNC:
    return PTR_TY;
  // A variable-length array's value is the address of its region, so it is a
  // scalar of the pointer kind wherever it is not simply a place.
  case TY_VLA:
    return PTR_TY;
  case TY_STRUCT:
  case TY_UNION:
    error_tok(cur_tok, "internal error: a struct or union has no IR type");
  default:
    if (ty->size == 8)
      return ty->is_unsigned ? "U64" : "I64";
    return ty->is_unsigned ? "U32" : "I32";
  }
}

// The memory access width of a C scalar.
static const char *mem_ty(Type *ty) {
  switch (ty->kind) {
  case TY_FLOAT:
    return "F32";
  case TY_DOUBLE:
  case TY_LDOUBLE:
    return "F64";
  case TY_PTR:
  case TY_ARRAY:
  case TY_FUNC:
  // A variable-length array occupies a slot holding the address of a region
  // allocated at run time, so the slot is read and written as an address.
  case TY_VLA:
    // NJVM-IR has no pointer MemType; an address is an i32 word.
    return PTR_MEM;
  default:
    break;
  }
  switch (ty->size) {
  case 1:
    return ty->is_unsigned ? "U8" : "I8";
  case 2:
    return ty->is_unsigned ? "U16" : "I16";
  case 4:
    return "I32";
  case 8:
    return "I64";
  default:
    error("internal error: bad scalar size %d", ty->size);
  }
}

// The IR type a Load of `mem_ty(ty)` produces is the MemType itself (see
// load_type in verify.rs), so a narrow load is converted before it is used as
// an int.

// ─────────────────── function-pointer signatures ───────────────────

// One C function type reached through a pointer. It becomes one entry in the
// module's `types` list and an indirect call names it by that index. Only
// scalars cross `call_indirect`: a struct by value would need a different
// convention, and nothing here supports one yet.
typedef struct {
  const char **params;
  int nparams;
  const char *result;
} Sig;

static Sig *sigs;
static int nsigs;
static int sig_cap;
// Set when a function address is taken or a call goes through one: the module
// then needs the function-pointer table and the element segment that fills it.
static bool indirect_used;

// A program is every translation unit spliced into one object list, and a name
// may be written in one unit and defined in another. Every question about an
// object's address or index goes through this table.
//
// Two objects share a name when one is the definition and the others declare it,
// or when each is a file-scope static of a different unit, in which case the name
// means the one belonging to the unit asking.
static HashMap *syms;

// Symbols the program refers to and nothing defines. Compilation carries on past
// them -- a missing function gets index 0 and a missing object address 0 -- so
// that one run reports all of them instead of the first. The module is never
// written when the list is not empty.
static StringArray missing;
static StringArray missing_where;

static void note_missing(Token *tok, const char *name) {
  for (int i = 0; i < missing.len; i++)
    if (!strcmp(missing.data[i], name))
      return;
  strarray_push(&missing, (char *)name);
  strarray_push(&missing_where,
                tok ? format("%s:%d", tok->file->name, tok->line_no)
                    : (char *)"a static initialiser");
}

// The definition a name has in the program, or NULL. Only a definition, an
// import or an alias answers: a bare declaration is not something to call or to
// take the address of.
static Obj *find_symbol(const char *name, int tu) {
  if (!syms || !name)
    return NULL;
  Obj *static_hit = NULL;
  for (Obj *o = hashmap_get(syms, (char *)name); o; o = o->name_next) {
    // A provided symbol belongs to no unit and cannot be shadowed: the program
    // that reads __heap_base gets the compiler's, never a static of some unit.
    if (o->is_provided)
      return o;
    if (o->is_static && o->tu != tu)
      continue;
    if (!o->is_definition && !o->import_module && !o->is_alias)
      continue;
    // The definition wins over a static of the same name in another unit.
    if (!o->is_static)
      return o;
    if (!static_hit)
      static_hit = o;
  }
  return static_hit;
}

// The object behind a reference. A reference is written against whatever
// declaration was in scope, which in a program of several units is usually not
// the definition.
static Obj *definition_of(Obj *ref) {
  if (ref->is_definition || ref->import_module || ref->is_alias)
    return ref;
  Obj *def = find_symbol(ref->name, ref->tu);
  return def ? def : ref;
}

// The function type a call to this object is emitted with. A call is typed by
// the declaration its own unit saw, and in a whole program of several units the
// definition of the same name may have been written with a different prototype:
// chibicc's own test headers declare memcpy and memcmp with a long count where
// the libc defines them with a size_t one, and this runtime has size_t at four
// bytes against long's eight. Only a compiler that sees both units can settle
// that, so the definition wins for the parameters, the "..." and the return type
// alike. A pair of return types that disagree on being an aggregate keeps the
// declaration instead: a struct return and a scalar return are not two spellings
// of one convention, and parse.c has already built what the declaration implies.
static Type *call_type_of(Obj *callee, Type *declared) {
  Obj *def = definition_of(callee);
  if (!def->ty || def->ty->kind != TY_FUNC || !declared || declared->kind != TY_FUNC)
    return declared;
  if (is_aggregate(def->ty->return_ty) != is_aggregate(declared->return_ty))
    return declared;
  return def->ty;
}

// C says a tentative definition -- `int x;` at file scope -- gives way to a real
// one, and that two tentative definitions are one object. parse.c collapses them
// inside a unit; this does it across units, and reports a name that is really
// defined twice. A dropped object stops being a definition, so a reference that
// points at it resolves through the table to the one that stayed.
static Obj *collapse_definitions(Obj *prog) {
  HashMap *canon = calloc(1, sizeof(HashMap));
  for (Obj *var = prog; var; var = var->next) {
    if (!var->name || !var->is_definition || var->is_static || var->is_alias)
      continue;
    Obj *prev = hashmap_get(canon, var->name);
    if (!prev) {
      hashmap_put(canon, var->name, var);
      continue;
    }
    if (!prev->is_tentative && !var->is_tentative)
      error_obj(var,
                format("%s is defined twice: here and in %s", var->name,
                       prev->tok ? prev->tok->file->name : "another unit"));
    // The real definition replaces a tentative one; two tentative ones keep the
    // first, whose address the program may already have written down.
    if (!var->is_tentative && prev->is_tentative) {
      prev->is_definition = false;
      hashmap_put(canon, var->name, var);
    } else if (var->is_tentative && !prev->is_tentative) {
      var->is_definition = false;
    } else {
      var->is_definition = false;
    }
  }

  // A weak alias is a definition that the program may replace. musl relies on
  // this: exit.c writes weak_alias(dummy, __stdio_exit) so a program without a
  // stdio still links, and stdio's own __stdio_exit.c defines the same name. When
  // both are in the program the strong definition wins and the alias gives way,
  // which is what a linker does with a weak definition; without this the module
  // would export the name twice.
  for (Obj *var = prog; var; var = var->next) {
    if (!var->is_alias || var->is_static || !var->name)
      continue;
    Obj *strong = hashmap_get(canon, var->name);
    if (!strong || strong == var)
      continue;
    var->is_alias = false;
    var->is_definition = false;
  }

  Obj head;
  Obj *cur = &head;
  for (Obj *var = prog; var;) {
    Obj *next = var->next;
    if (var->name && var->is_definition == false && var->is_tentative) {
      var = next;
      continue;
    }
    cur = cur->next = var;
    var = next;
  }
  cur->next = NULL;
  return head.next;
}

static void build_symbols(Obj *prog) {
  syms = calloc(1, sizeof(HashMap));
  for (Obj *var = prog; var; var = var->next) {
    if (!var->name)
      continue;
    var->name_next = hashmap_get(syms, var->name);
    hashmap_put(syms, var->name, var);
  }
}


// chibicc marks a function whose parameter list is empty -- f() -- variadic,
// because at that point in the parser an empty list and "..." are the same thing.
// Here they are not: C requires a named parameter before the "...", so a variadic
// type with no parameters is an old-style declaration with none, and the calling
// convention treats it as taking nothing extra.
static bool takes_varargs(Type *fnty) {
  return fnty && fnty->is_variadic && fnty->params != NULL;
}

static void refuse_variadic_address(Obj *fn, Token *tok) {
  if (native_link && fn->is_definition && takes_varargs(fn->ty))
    error_tok(tok, "the address of a variadic function defined here is unsupported");
}

// The wasm type of parameter j of a C function type, under this frontend's two
// conventions: a struct or union return is one hidden address first, and a
// variadic function takes the caller's argument buffer last.
static const char *param_ir_type(Type *fnty, bool sret, int j) {
  int idx = sret ? 1 : 0;
  for (Type *p = fnty->params; p; p = p->next, idx++)
    if (idx == j)
      return is_aggregate(p) ? PTR_TY : ir_ty(p);
  return PTR_TY;
}

// The index in `Module::types` of this function type, adding it if new.
static uint32_t sig_of(Token *tok, Type *fnty) {
  if (!fnty || fnty->kind != TY_FUNC)
    unsupported(tok, "a call through something that is not a function pointer");

  // A struct parameter travels as the address of the caller's copy and a
  // struct return goes through a hidden first parameter, so each is one i32
  // in the wasm signature — the same convention a direct call uses.
  bool sret = is_aggregate(fnty->return_ty);
  int n = sret ? 1 : 0;
  for (Type *p = fnty->params; p; p = p->next) {
    if (!is_scalar(p) && !is_aggregate(p))
      unsupported(tok, "a parameter of this type through a function pointer");
    n++;
  }
  // A variadic callee takes the argument buffer's address as one more
  // parameter, so that its signature matches what gen_call passes.
  if (takes_varargs(fnty))
    n++;
  const char *result = NULL;
  if (!sret && fnty->return_ty->kind != TY_VOID) {
    if (!is_scalar(fnty->return_ty))
      unsupported(tok, "returning this type by value through a function pointer");
    result = ir_ty(fnty->return_ty);
  }

  for (int k = 0; k < nsigs; k++) {
    Sig *s = &sigs[k];
    if (s->nparams != n || (s->result == NULL) != (result == NULL))
      continue;
    if (result && strcmp(result, s->result))
      continue;
    bool same = true;
    for (int j = 0; j < n && same; j++)
      if (strcmp(s->params[j], param_ir_type(fnty, sret, j)))
        same = false;
    if (same)
      return (uint32_t)k;
  }

  if (nsigs == sig_cap) {
    sig_cap = sig_cap ? sig_cap * 2 : 8;
    sigs = realloc(sigs, (size_t)sig_cap * sizeof *sigs);
    if (!sigs)
      error("out of memory");
  }
  Sig *s = &sigs[nsigs];
  s->params = n ? calloc((size_t)n, sizeof *s->params) : NULL;
  if (n && !s->params)
    error("out of memory");
  s->nparams = n;
  s->result = result;
  int i = 0;
  if (sret)
    s->params[i++] = PTR_TY;
  for (Type *p = fnty->params; p; p = p->next)
    s->params[i++] = is_aggregate(p) ? PTR_TY : ir_ty(p);
  if (takes_varargs(fnty))
    s->params[i++] = PTR_TY;
  return (uint32_t)nsigs++;
}

// ───────────── NJVM v2 ABI / CallC / ExternGlobal helpers ─────────────

static bool abi_type_eq(AbiTypeVal a, AbiTypeVal b) {
  if (a.kind != b.kind)
    return false;
  return a.kind != ABI_STRUCT || a.struct_id == b.struct_id;
}

static const char *abi_type_ir_name(AbiTypeVal t) {
  switch (t.kind) {
  case ABI_I8: return "I8";
  case ABI_U8: return "U8";
  case ABI_I16: return "I16";
  case ABI_U16: return "U16";
  case ABI_I32: return "I32";
  case ABI_U32: return "U32";
  case ABI_I64: return "I64";
  case ABI_U64: return "U64";
  case ABI_F32: return "F32";
  case ABI_F64: return "F64";
  case ABI_PTR:
  case ABI_STRUCT:
    return PTR_TY;
  default:
    return "I32";
  }
}

static void emit_abi_type(NirBuf *b, AbiTypeVal t) {
  switch (t.kind) {
  case ABI_VOID: nir_push(b, 0); return;
  case ABI_I8: nir_push(b, 1); return;
  case ABI_U8: nir_push(b, 2); return;
  case ABI_I16: nir_push(b, 3); return;
  case ABI_U16: nir_push(b, 4); return;
  case ABI_I32: nir_push(b, 5); return;
  case ABI_U32: nir_push(b, 6); return;
  case ABI_I64: nir_push(b, 7); return;
  case ABI_U64: nir_push(b, 8); return;
  case ABI_F32: nir_push(b, 9); return;
  case ABI_F64: nir_push(b, 10); return;
  case ABI_PTR: nir_push(b, 11); return;
  case ABI_V128: nir_push(b, 12); return;
  case ABI_STRUCT:
    nir_push(b, 13);
    nir_push(b, t.struct_id);
    return;
  }
}

static AbiTypeVal c_type_to_abi(Type *ty);

static void push_abi_field(AbiFieldEnt **fields, int *n, int *cap, uint32_t offset, AbiTypeVal ty) {
  if (*n == *cap) {
    *cap = *cap ? *cap * 2 : 8;
    *fields = realloc(*fields, (size_t)(*cap) * sizeof(**fields));
    if (!*fields)
      error("out of memory");
  }
  (*fields)[*n].offset = offset;
  (*fields)[*n].ty = ty;
  (*n)++;
}

static void collect_abi_fields(Type *ty, uint32_t base_offset, AbiFieldEnt **fields, int *n, int *cap) {
  if (ty->kind == TY_ARRAY) {
    if (ty->array_len <= 0 || !ty->base || ty->base->size <= 0)
      return;
    for (int i = 0; i < ty->array_len; i++)
      collect_abi_fields(ty->base, base_offset + (uint32_t)(i * ty->base->size), fields, n, cap);
    return;
  }
  AbiTypeVal leaf = is_wide_long_double(ty) ? (AbiTypeVal){ABI_V128, 0} : c_type_to_abi(ty);
  push_abi_field(fields, n, cap, base_offset, leaf);
}

static void collect_x87_fields(Type *ty, AbiFieldEnt **fields, int *n, int *cap) {
  if (is_integer_pair(ty)) {
    push_abi_field(fields, n, cap, 0, (AbiTypeVal){ABI_U64, 0});
    push_abi_field(fields, n, cap, 8, (AbiTypeVal){ABI_U64, 0});
    return;
  }
  AbiTypeVal misaligned_so_passed_in_memory = {ABI_U16, 0};
  push_abi_field(fields, n, cap, 1, misaligned_so_passed_in_memory);
}

static void collect_bitfield_bytes(Member *m, AbiFieldEnt **fields, int *n, int *cap) {
  AbiTypeVal byte = {ABI_U8, 0};
  int first_bit = m->offset * 8 + m->bit_offset;
  for (int at = first_bit / 8; at * 8 < first_bit + m->bit_width; at++)
    push_abi_field(fields, n, cap, (uint32_t)at, byte);
}

static void sort_by_offset(AbiFieldEnt *fields, int n) {
  for (int i = 1; i < n; i++) {
    AbiFieldEnt moved = fields[i];
    int j = i;
    for (; j > 0 && fields[j - 1].offset > moved.offset; j--)
      fields[j] = fields[j - 1];
    fields[j] = moved;
  }
}

static bool is_homogeneous_float(Type *ty, AbiFieldEnt *fields, int n) {
  if (!n || (fields[0].ty.kind != ABI_F32 && fields[0].ty.kind != ABI_F64))
    return false;
  int element = fields[0].ty.kind == ABI_F32 ? 4 : 8;
  int count = 0;
  for (int i = 0; i < n; i++) {
    if (!abi_type_eq(fields[i].ty, fields[0].ty))
      return false;
    count += i == 0 || fields[i].offset != fields[i - 1].offset;
  }
  return count <= 4 && count * element == ty->size;
}

static int abi_alignment(Type *ty, AbiFieldEnt *fields, int n) {
  bool is_arm = target.kind == TGT_LINUX_ARM64 || target.kind == TGT_DARWIN_ARM64 ||
                target.kind == TGT_IOS_ARM64;
  bool is_indirect = is_arm && ty->size > 16 && !is_homogeneous_float(ty, fields, n);
  int align = is_indirect ? ty->align
              : target.kind == TGT_LINUX_ARM64 ? ty->member_align : ty->struct_align;
  int power = 1;
  while (power < align)
    power *= 2;
  return power;
}

static uint32_t intern_abi_struct(Type *ty) {
  uint32_t size = ty->size > 0 ? (uint32_t)ty->size : 0;
  AbiFieldEnt *fields = NULL;
  int nfields = 0, cap = 0;
  bool has_x87_part = target.ldouble_format == LDOUBLE_X87 && holds_long_double(ty);
  if (has_x87_part)
    collect_x87_fields(ty, &fields, &nfields, &cap);
  for (Member *m = has_x87_part ? NULL : ty->members; m; m = m->next) {
    if (m->is_bitfield)
      collect_bitfield_bytes(m, &fields, &nfields, &cap);
    else if (m->ty->kind != TY_VOID && (uint32_t)m->offset < size)
      collect_abi_fields(m->ty, (uint32_t)m->offset, &fields, &nfields, &cap);
  }
  sort_by_offset(fields, nfields);
  uint32_t align = (uint32_t)abi_alignment(ty, fields, nfields);

  for (int i = 0; i < nabi_structs; i++) {
    AbiStructEnt *s = &abi_structs[i];
    if (s->size != size || s->align != align || s->nfields != nfields)
      continue;
    bool same = true;
    for (int j = 0; j < nfields && same; j++)
      if (s->fields[j].offset != fields[j].offset || !abi_type_eq(s->fields[j].ty, fields[j].ty))
        same = false;
    if (same) {
      free(fields);
      return (uint32_t)i;
    }
  }

  if (nabi_structs == abi_struct_cap) {
    abi_struct_cap = abi_struct_cap ? abi_struct_cap * 2 : 8;
    abi_structs = realloc(abi_structs, (size_t)abi_struct_cap * sizeof(*abi_structs));
    if (!abi_structs)
      error("out of memory");
  }
  AbiStructEnt *s = &abi_structs[nabi_structs];
  s->size = size;
  s->align = align;
  s->fields = fields;
  s->nfields = nfields;
  return (uint32_t)nabi_structs++;
}

static AbiTypeVal c_type_to_abi(Type *ty) {
  AbiTypeVal v = {ABI_VOID, 0};
  if (!ty)
    return v;
  if (is_wide_long_double(ty)) {
    Member value = {.ty = ty};
    Type wrapper = {.kind = TY_STRUCT, .size = 16, .align = 16, .member_align = 16,
                    .struct_align = 16, .members = &value};
    v.kind = ABI_STRUCT;
    v.struct_id = intern_abi_struct(&wrapper);
    return v;
  }
  switch (ty->kind) {
  case TY_VOID:
    v.kind = ABI_VOID;
    return v;
  case TY_BOOL:
    v.kind = ABI_U8;
    return v;
  case TY_CHAR:
    v.kind = ty->is_unsigned ? ABI_U8 : ABI_I8;
    return v;
  case TY_SHORT:
    v.kind = ty->is_unsigned ? ABI_U16 : ABI_I16;
    return v;
  case TY_INT:
  case TY_ENUM:
    v.kind = ty->is_unsigned ? ABI_U32 : ABI_I32;
    return v;
  case TY_LONG:
  case TY_LLONG:
    if (ty->size == 8)
      v.kind = ty->is_unsigned ? ABI_U64 : ABI_I64;
    else
      v.kind = ty->is_unsigned ? ABI_U32 : ABI_I32;
    return v;
  case TY_FLOAT:
    v.kind = ABI_F32;
    return v;
  case TY_DOUBLE:
  case TY_LDOUBLE:
    v.kind = ABI_F64;
    return v;
  case TY_PTR:
  case TY_ARRAY:
  case TY_FUNC:
  case TY_VLA:
    v.kind = ABI_PTR;
    return v;
  case TY_INT128: {
    static Type i128_abi_struct;
    static Member i128_m_lo, i128_m_hi;
    if (!i128_abi_struct.size) {
      i128_m_lo.ty = ty_ullong;
      i128_m_lo.offset = 0;
      i128_m_lo.align = 8;
      i128_m_lo.next = &i128_m_hi;
      i128_m_hi.ty = ty_ullong;
      i128_m_hi.offset = 8;
      i128_m_hi.align = 8;
      i128_m_hi.next = NULL;
      i128_abi_struct.kind = TY_STRUCT;
      i128_abi_struct.size = 16;
      i128_abi_struct.align = 16;
      i128_abi_struct.member_align = 16;
      i128_abi_struct.struct_align = 16;
      i128_abi_struct.members = &i128_m_lo;
    }
    v.kind = ABI_STRUCT;
    v.struct_id = intern_abi_struct(&i128_abi_struct);
    return v;
  }
  case TY_STRUCT:
  case TY_UNION:
    v.kind = ABI_STRUCT;
    v.struct_id = intern_abi_struct(ty);
    return v;
  }
  return v;
}

static AbiTypeVal c_result_abi(Type *ty) {
  return c_type_to_abi(returns_on_x87_stack(ty) ? ty_void : ty);
}

static uint32_t intern_call_c_sig(const AbiTypeVal *params, int nparams, AbiTypeVal ret,
                                  int32_t fixed_args) {
  for (int i = 0; i < ncall_c_sigs; i++) {
    CallCSigEnt *s = &call_c_sigs[i];
    if (s->nparams != nparams || s->fixed_args != fixed_args || !abi_type_eq(s->ret, ret))
      continue;
    bool same = true;
    for (int j = 0; j < nparams && same; j++)
      if (!abi_type_eq(s->params[j], params[j]))
        same = false;
    if (same)
      return (uint32_t)i;
  }
  if (ncall_c_sigs == call_c_sig_cap) {
    call_c_sig_cap = call_c_sig_cap ? call_c_sig_cap * 2 : 8;
    call_c_sigs = realloc(call_c_sigs, (size_t)call_c_sig_cap * sizeof(*call_c_sigs));
    if (!call_c_sigs)
      error("out of memory");
  }
  CallCSigEnt *s = &call_c_sigs[ncall_c_sigs];
  s->params = nparams ? calloc((size_t)nparams, sizeof(*s->params)) : NULL;
  if (nparams && !s->params)
    error("out of memory");
  if (nparams)
    memcpy(s->params, params, (size_t)nparams * sizeof(*s->params));
  s->nparams = nparams;
  s->ret = ret;
  s->fixed_args = fixed_args;
  return (uint32_t)ncall_c_sigs++;
}

static uint32_t intern_extern_func(const char *name, Type *fnty, bool is_noreturn) {
  for (int i = 0; i < nextern_funcs; i++)
    if (!strcmp(extern_funcs[i].name, name)) {
      if (is_noreturn)
        extern_funcs[i].is_noreturn = true;
      return (uint32_t)i;
    }
  int np = 0;
  for (Type *p = fnty ? fnty->params : NULL; p; p = p->next)
    np++;
  AbiTypeVal *params = np ? calloc((size_t)np, sizeof(*params)) : NULL;
  if (np && !params)
    error("out of memory");
  int idx = 0;
  for (Type *p = fnty ? fnty->params : NULL; p; p = p->next)
    params[idx++] = c_type_to_abi(p);
  AbiTypeVal ret = c_result_abi(fnty ? fnty->return_ty : ty_void);
  int32_t fixed = takes_varargs(fnty) ? (int32_t)np : -1;
  uint32_t sig = intern_call_c_sig(params, np, ret, fixed);
  free(params);

  if (nextern_funcs == extern_func_cap) {
    extern_func_cap = extern_func_cap ? extern_func_cap * 2 : 8;
    extern_funcs = realloc(extern_funcs, (size_t)extern_func_cap * sizeof(*extern_funcs));
    if (!extern_funcs)
      error("out of memory");
  }
  extern_funcs[nextern_funcs].name = name;
  extern_funcs[nextern_funcs].sig = sig;
  extern_funcs[nextern_funcs].is_noreturn = is_noreturn;
  extern_funcs[nextern_funcs].is_cold = false;
  return (uint32_t)nextern_funcs++;
}

static bool is_njvm_gpu_extern_global(const char *name) {
  return name &&
         (!strncmp(name, "__njvm_gpu_desc_", 16) || !strncmp(name, "__njvm_gpu_blob_", 16));
}

static bool is_njvm_gpu_extern_func(const char *name) {
  return name && !strncmp(name, "njvm_gpu_", 9);
}

static uint32_t intern_extern_global(Obj *var) {
  for (int i = 0; i < nextern_globals; i++)
    if (!strcmp(extern_globals[i].name, var->name)) {
      if (var->is_tls)
        extern_globals[i].is_tls = true;
      return (uint32_t)i;
    }
  if (nextern_globals == extern_global_cap) {
    extern_global_cap = extern_global_cap ? extern_global_cap * 2 : 8;
    extern_globals = realloc(extern_globals, (size_t)extern_global_cap * sizeof(*extern_globals));
    if (!extern_globals)
      error("out of memory");
  }
  ExternGlobalEnt *eg = &extern_globals[nextern_globals];
  eg->name = var->name;
  eg->ty = (var->ty && is_scalar(var->ty)) ? ir_ty(var->ty) : PTR_TY;
  eg->mutable = true;
  eg->is_tls = var->is_tls;
  eg->size = (var->ty && var->ty->size > 0) ? (uint32_t)var->ty->size : (uint32_t)target.ptr_size;
  uint32_t al = var->align >= 1 ? (uint32_t)var->align
                : (var->ty && var->ty->align >= 1 ? (uint32_t)var->ty->align : 1u);
  if ((al & (al - 1)) != 0) {
    uint32_t p = 1;
    while (p < al)
      p <<= 1;
    al = p;
  }
  eg->align = al;
  return (uint32_t)nextern_globals++;
}

// ───────────────────────── locals ─────────────────────────

static void reset_locals(void) {
  nlocals = 0;
  nparams = 0;
  ntemp_dead = 0;
  ntemp_live = 0;
}

static int add_local(const char *ty) {
  if (nlocals == local_cap) {
    local_cap = local_cap ? local_cap * 2 : 64;
    local_ty = realloc(local_ty, local_cap * sizeof(*local_ty));
    if (!local_ty)
      error("out of memory");
  }
  local_ty[nlocals] = ty;
  return nlocals++;
}

static E *as_type(E *e, const char *want);

// A temporary is a wasm local of its own, and a local's type is fixed for the
// whole function, so a slot is only handed back to the same type: handing it to
// a different one would leave the emitted locals array claiming the wrong type
// for an instruction that uses it.
static void temp_grow(int **v, int *cap) {
  *cap = *cap ? *cap * 2 : 64;
  *v = realloc(*v, (size_t)*cap * sizeof(**v));
  if (!*v)
    error("out of memory");
}

static int new_temp(const char *ty) {
  // An index of the same type that was handed back, if there is one.
  for (int i = ntemp_dead - 1; i >= 0; i--) {
    int l = temp_dead[i];
    if (strcmp(local_ty[l], ty))
      continue;
    temp_dead[i] = temp_dead[--ntemp_dead];
    if (ntemp_live == cap_temp_live)
      temp_grow(&temp_live, &cap_temp_live);
    temp_live[ntemp_live++] = l;
    return l;
  }
  int l = add_local(ty);
  if (ntemp_live == cap_temp_live)
    temp_grow(&temp_live, &cap_temp_live);
  temp_live[ntemp_live++] = l;
  return l;
}

// Where the temporaries stand right now. Everything made after this point is
// dead once the value it was made for has been dropped, and temp_release() hands
// those locals back to be used again.
//
// Without this a function's local count grew with the *source* instead of with
// the nesting of its expressions: one temporary for the address of a store and
// one for the value it leaves behind, per element of an initializer, per
// statement of a body. "int t[20000] = {...}" is one statement and twenty
// thousand stores, so it asked for forty thousand locals, and wasm allows fifty
// thousand in a function -- the module was refused at instantiation rather than
// compiled slowly. The statement is not the only mark: a comma expression drops
// each part in turn, so an initializer of any size now costs what one element
// costs, and its depth instead of its length.
static int temp_mark(void) {
  return ntemp_live;
}

static void temp_release(int mark) {
  if (mark < 0)
    mark = 0;
  while (ntemp_live > mark) {
    int l = temp_live[--ntemp_live];
    if (ntemp_dead == cap_temp_dead)
      temp_grow(&temp_dead, &cap_temp_dead);
    temp_dead[ntemp_dead++] = l;
  }
}

// base + byte offset, in the type the base already has: a frame address and a
// loaded pointer are both addresses, and this keeps the arithmetic in whichever
// one it was handed.
static E *e_addr(E *base, int offset) {
  if (!offset)
    return base;
  if (!strcmp(base->ty, PTR_TY))
    return e_binary("Add", PTR_TY, base, e_ptr(offset));
  return e_binary("Add", base->ty, base, as_type(e_i32(offset), base->ty));
}

// The frame is given back the way the prologue took it: sp = fp + frame_size.
// Every return goes through here. The one at the end of a body that falls off
// its end used to return without it, so each call to such a function leaked its
// whole frame; a long run walked the stack pointer down through the stack and
// into the data area, and every answer after that came from corrupted memory.
// Whether the function being emitted took a frame, and so has to give one back.
// A function whose locals all live in wasm locals has none: there is nothing to
// take, and nothing to restore.
static bool restore_needed;

static void restore_frame(void) {
  if (native_link || !restore_needed)
    return;
  // sp = fp + frame_size. A function with alloca but no frame still has to come
  // back: fp is what sp held on entry, and alloca moved sp below it.
  E *v = frame_size ? e_binary("Add", PTR_TY, e_local(fp_local, PTR_TY),
                               e_ptr(frame_size))
                    : e_local(fp_local, PTR_TY);
  OP(nj_op_globalset(out, sp_global, as_type(v, sp_ir_ty())));
}

// The address of a local, as a Ptr: two of them may be compared, and C compares
// addresses as unsigned.
static E *frame_addr(int offset) {
  return e_addr(e_local(fp_local, PTR_TY), offset);
}

// ───────────────────────── labels ─────────────────────────

static void reset_labels(void) {
  next_label = 1;
  nlabels = 0;
  ncases = 0;
}

static uint32_t label_id(const char *name) {
  for (int i = 0; i < nlabels; i++)
    if (!strcmp(labels[i].name, name))
      return labels[i].id;
  if (nlabels == label_cap) {
    label_cap = label_cap ? label_cap * 2 : 32;
    labels = realloc(labels, label_cap * sizeof(*labels));
    if (!labels)
      error("out of memory");
  }
  labels[nlabels].name = name;
  labels[nlabels].id = next_label++;
  if (nlabel_recs == label_rec_cap) {
    label_rec_cap = label_rec_cap ? label_rec_cap * 2 : 64;
    label_recs = realloc(label_recs, label_rec_cap * sizeof(*label_recs));
    if (!label_recs)
      error("out of memory");
  }
  label_recs[nlabel_recs].fn = emitting_fn;
  label_recs[nlabel_recs].name = name;
  label_recs[nlabel_recs].id = labels[nlabels].id;
  nlabel_recs++;
  return labels[nlabels++].id;
}

static uint32_t fresh_label(void) {
  return next_label++;
}

// The id a label of `fn` was given, if that function names it.
static bool label_id_of(Obj *fn, const char *name, uint32_t *id) {
  for (int i = 0; i < nlabel_recs; i++)
    if (label_recs[i].fn == fn && !strcmp(label_recs[i].name, name)) {
      *id = label_recs[i].id;
      return true;
    }
  return false;
}

static void push_static_label_ref(Obj *fn, const char *name) {
  for (int i = 0; i < nstatic_label_refs; i++)
    if (static_label_refs[i].fn == fn && !strcmp(static_label_refs[i].name, name))
      return;
  if (nstatic_label_refs == static_label_ref_cap) {
    static_label_ref_cap = static_label_ref_cap ? static_label_ref_cap * 2 : 8;
    static_label_refs =
        realloc(static_label_refs, (size_t)static_label_ref_cap * sizeof(*static_label_refs));
    if (!static_label_refs)
      error("out of memory");
  }
  static_label_refs[nstatic_label_refs].fn = fn;
  static_label_refs[nstatic_label_refs].name = name;
  nstatic_label_refs++;
}

static E *e_label_addr(uint32_t id) {
  E *e = e_new(E_LABELADDR, "I32");
  e->idx = id;
  return e;
}

static void push_label_fixup(uint32_t segment, uint32_t offset, uint32_t function,
                             uint32_t label) {
  if (nlabel_fixups == label_fixup_cap) {
    label_fixup_cap = label_fixup_cap ? label_fixup_cap * 2 : 8;
    label_fixups = realloc(label_fixups, (size_t)label_fixup_cap * sizeof(*label_fixups));
    if (!label_fixups)
      error("out of memory");
  }
  label_fixups[nlabel_fixups].segment = segment;
  label_fixups[nlabel_fixups].offset = offset;
  label_fixups[nlabel_fixups].function = function;
  label_fixups[nlabel_fixups].label = label;
  nlabel_fixups++;
}

static void add_case(Node *node, uint32_t id) {
  if (ncases == case_cap) {
    case_cap = case_cap ? case_cap * 2 : 32;
    cases = realloc(cases, case_cap * sizeof(*cases));
    if (!cases)
      error("out of memory");
  }
  cases[ncases].node = node;
  cases[ncases].id = id;
  ncases++;
}

static uint32_t case_id(Node *node) {
  for (int i = 0; i < ncases; i++)
    if (cases[i].node == node)
      return cases[i].id;
  error_tok(node->tok, "internal error: case label without an id");
}

// ───────────────────────── expressions ─────────────────────────

// Materialize an expression into a local so it can be read more than once or
// evaluated before something with a side effect runs.
// Every local is set with a value of the type it was declared with: the IR
// verifier requires it, and checking here names the construct that got it wrong
// instead of leaving an instruction index to be decoded.
static Token *cur_tok; // the node being generated, for messages like the one below

static void set_local(uint32_t l, E *v) {
  if (strcmp(local_ty[l], v->ty))
    error_tok(cur_tok, "internal error: local %u is %s and is set with a %s", l,
              local_ty[l], v->ty);
  OP(nj_op_localset(out, l, v));
}

// Materialize an expression into a local so it can be read more than once or
// evaluated before something with a side effect runs.
static E *to_temp(E *e) {
  if (e->kind == E_LOCAL)
    return e;
  int l = new_temp(e->ty);
  set_local(l, e);
  e_free(e);
  return e_local(l, local_ty[l]);
}

// Keep image references distinct from integer offsets (including frame
// sizes). The Native64 loader binds immutable global 1 to the image base.
static E *image_addr(int offset) {
  if (target.ptr_size == 8 && !opt_shared_memory)
    return e_addr(e_global(1, PTR_TY), offset);
  return e_ptr(offset);
}

static E *gen_addr(Node *node) {
  switch (node->kind) {
  case ND_VAR:
    // A promoted variable has no frame address: its storage is a wasm local. The
    // escape analysis is what decides that no one can ask for one, so getting
    // here means it let a use through -- an error, not a wrong answer.
    if (node->var->is_local && node->var->promoted >= 0)
      error_tok(node->tok,
                "internal error: the address of %s was taken but it was promoted",
                node->var->name);
    // A variable-length array's object is a local slot that holds the address of
    // the region alloca handed out, so the place its name designates is what the
    // slot points at, not the slot itself.
    if (node->var->ty->kind == TY_VLA)
      return e_load(PTR_MEM, frame_addr(node->var->offset), 0, 0);
    if (node->var->is_local)
      return frame_addr(node->var->offset);
    if (node->var->is_function) {
      Obj *fn = definition_of(node->var);
      if (native_link || target.kind == TGT_GPU64 ||
          (emitting_fn && emitting_fn->is_gpu_func)) {
        refuse_variadic_address(fn, node->tok);
        if (fn->is_definition || fn->is_alias)
          return e_func_addr((uint32_t)(fn->offset - nimports));
        Obj ext = {.name = fn->name, .align = 8};
        return e_extern_global_addr(intern_extern_global(&ext));
      }
      // A C function pointer is an index into table 0, and the element
      // segment puts function i at index i, so the function's own index is
      // the value to use. An imported function has an index too, and one
      // defined in another translation unit is found by name.
      indirect_used = true;
      if (!fn->is_definition && !fn->import_module && !fn->is_alias) {
        note_missing(node->tok, fn->name);
        return e_ptr(0);
      }
      return e_ptr(fn->offset);
    }
    Obj *def = definition_of(node->var);
    if (def->is_gpu_shared && def->gpu_shared_idx >= 0)
      return e_gpu_shared_addr((uint32_t)def->gpu_shared_idx);
    if (!def->is_definition) {
      if (!target.link_embedded_libc || is_njvm_gpu_extern_global(def->name))
        return e_extern_global_addr(intern_extern_global(def));
      note_missing(node->tok, def->name);
      return e_ptr(0);
    }
    // In --shared-memory mode a _Thread_local variable lives in the per-thread
    // TLS block, whose base address is in global __tls_base.  The offset
    // recorded in def->offset is the main-thread layout address, so the
    // per-thread address is: GlobalGet(__tls_base) + (def->offset - tls_base).
    if (opt_shared_memory && def->is_tls) {
      int32_t delta = (int32_t)def->offset - (int32_t)tls_base;
      const char *sty = sp_ir_ty();
      if (delta == 0)
        return as_type(e_global((uint32_t)tls_global, sty), PTR_TY);
      return as_type(e_binary("Add", sty,
                              e_global((uint32_t)tls_global, sty),
                              !strcmp(sty, PTR_TY) ? e_ptr(delta) : e_i32(delta)), PTR_TY);
    }
    if (native_link) {
      if (def->is_tls) {
        if (!def->is_static && is_weak_symbol(def->name))
          return e_extern_global_addr(intern_extern_global(def));
        if (def->init_data) {
          Obj tdata = {.name = "__wcc_tdata", .align = 16, .is_tls = true};
          return e_addr(e_extern_global_addr(intern_extern_global(&tdata)), def->offset);
        }
        Obj tbss = {.name = "__wcc_tbss", .align = 16, .is_tls = true};
        return e_addr(e_extern_global_addr(intern_extern_global(&tbss)), def->offset);
      }
      if (def->data_bind_name) {
        if (!def->is_static && is_weak_symbol(def->name))
          return e_extern_global_addr(intern_extern_global(def));
        Obj sym = {.name = def->data_bind_name, .align = def->align < 1 ? 1 : def->align};
        return e_extern_global_addr(intern_extern_global(&sym));
      }
      if (!def->init_data && def->offset >= bss_base) {
        Obj bss = {.name = "__wcc_bss", .align = 16};
        return e_addr(e_extern_global_addr(intern_extern_global(&bss)), def->offset - (int)bss_base);
      }
      Obj data = {.name = "__wcc_data", .align = 16};
      return e_addr(e_extern_global_addr(intern_extern_global(&data)), def->offset);
    }
    return image_addr(def->offset);

  case ND_DEREF:
    return as_type(gen_expr(node->lhs), PTR_TY);
  // The designator of a variable-length array: the place where the address alloca
  // returned is stored. "int x[n];" becomes "x = alloca(...)" through this node.
  case ND_VLA_PTR:
    return frame_addr(node->var->offset);
  case ND_MEMBER: {
    E *base = gen_addr(node->lhs);
    return e_addr(base, node->member->offset);
  }
  // An expression that *is* an aggregate has its address as its value, so an
  // aggregate-valued call or assignment can be indexed, member-selected or
  // copied like any other object.
  // C says a comma expression designates what its right operand designates, so
  // "(i = 5, j) = 6" assigns through j after evaluating the left side. The left
  // side is evaluated for its effect and its value dropped.
  case ND_COMMA: {
    gen_effects(node->lhs);
    return gen_addr(node->rhs);
  }
  case ND_FUNCALL:
  case ND_ASSIGN:
  case ND_COND:
  case ND_CAST:
  case ND_STMT_EXPR:
    if (is_aggregate(node->ty))
      return to_temp(gen_expr(node));
    unsupported(node->tok, "taking the address of this expression");
  default:
    unsupported(node->tok, "taking the address of this expression");
  }
}

static void call_runtime(const char *name, Type *result, Type *params, E **args, E *dst, int value) {
  Type *fnty = func_type(result);
  fnty->params = params;
  size_t nargs = 0;
  for (Type *param = params; param; param = param->next)
    nargs++;
  OP(nj_op_callc(out, intern_extern_func(name, fnty, false), -1, args, nargs, dst, value));
}

static E *load_long_double(E *addr) {
  bool x87 = target.ldouble_format == LDOUBLE_X87;
  int value = new_temp("F64");
  call_runtime(x87 ? "__wcc_x87_load" : "__trunctfdf2", ty_double,
               x87 ? pointer_to(ty_ldouble) : copy_type(ty_ldouble), &addr, NULL, value);
  return e_local((uint32_t)value, "F64");
}

static void store_long_double(E *addr, E *value) {
  Type *source = copy_type(ty_double);
  if (target.ldouble_format == LDOUBLE_X87) {
    Type *params = pointer_to(ty_ldouble);
    params->next = source;
    call_runtime("__wcc_x87_store", ty_void, params, (E *[]){addr, value}, NULL, -1);
  } else {
    call_runtime("__extenddftf2", ty_ldouble, source, &value, addr, -1);
  }
}

static E *take_x87_result(Type *ty, Obj *buffer) {
  if (ty->kind == TY_LDOUBLE) {
    int value = new_temp("F64");
    call_runtime("__wcc_x87_pop_double", ty_double, NULL, NULL, NULL, value);
    return e_local((uint32_t)value, "F64");
  }
  E *addr = frame_addr(buffer->offset);
  call_runtime("__wcc_x87_pop", ty_void, pointer_to(ty), &addr, NULL, -1);
  return frame_addr(buffer->offset);
}

static E *gen_load(Node *node, Type *ty, E *addr) {
  if (!is_scalar(ty))
    unsupported(node->tok, "reading a struct, union or array by value");
  if (is_wide_long_double(ty))
    return load_long_double(as_type(addr, PTR_TY));
  const char *mt = mem_ty(ty);
  const char *want = ir_ty(ty);
  E *v;
  if (ty->is_volatile) {
    int dst = new_temp(mt);
    OP(nj_op_volatile_load(out, mt, addr, (uint32_t)dst));
    e_free(addr);
    v = e_local((uint32_t)dst, mt);
  } else {
    v = e_load(mt, addr, 0, 0);
  }
  if (strcmp(mt, want))
    return e_convert(mt, want, v);
  return v;
}

// A bitfield: the bits it occupies inside the storage unit at the member's
// offset. The load brings the field to the top of a 64-bit word and shifts it
// back down, which is right for every width and both signednesses -- the same
// two shifts chibicc emits (codegen.c:760).
static E *extract_bits(E *unit, Type *ty, int bit_offset, int bit_width) {
  const char *word = ty->is_unsigned || ty->kind == TY_BOOL ? "U64" : "I64";
  E *v = as_type(unit, word);
  v = e_binary("Shl", word, v, as_type(e_i64(64 - bit_width - bit_offset), word));
  v = e_binary("Shr", word, v, as_type(e_i64(64 - bit_width), word));
  return as_type(v, ir_ty(ty));
}

static Type *bits_access_type(Node *node) {
  Type *byte = qualify(ty_uchar, false, node->ty->is_volatile);
  return node->member->bit_unit ? node->member->bit_unit : byte;
}

static E *load_spread_bits(Node *node, int base) {
  Member *mem = node->member;
  Type *byte = bits_access_type(node);
  E *bits = NULL;
  for (int at = 0; at * 8 < mem->bit_offset + mem->bit_width; at++) {
    int shift = at * 8 - mem->bit_offset;
    E *piece = as_type(gen_load(node, byte, e_addr(e_local((uint32_t)base, PTR_TY), at)), "U64");
    piece = e_binary(shift < 0 ? "Shr" : "Shl", "U64", piece, as_type(e_i64(shift < 0 ? -shift : shift), "U64"));
    bits = bits ? e_binary("Or", "U64", bits, piece) : piece;
  }
  return bits;
}

static E *load_bitfield(Node *node, E *addr) {
  Member *mem = node->member;
  if (mem->bit_unit)
    return extract_bits(gen_load(node, bits_access_type(node), addr), node->ty, mem->bit_offset, mem->bit_width);
  addr = to_temp(addr);
  return extract_bits(load_spread_bits(node, addr->idx), node->ty, 0, mem->bit_width);
}

static E *wide_const(uint64_t v, const char *ty) {
  if (!strcmp(ty, "I64") || !strcmp(ty, "U64"))
    return as_type(e_i64((int64_t)v), ty);
  return as_type(e_i32((int32_t)v), ty);
}
// A store takes the type its memory type produces on a load (see gen_load), so a
// value of another IR type of the same width is converted first. An unsigned
// 32-bit value into an i32 word is the pair that occurs: same bits, and the
// conversion only says which of the two they are.
static E *store_value(E *v, const char *mt) {
  if (!strcmp(v->ty, mt))
    return v;
  return e_convert(v->ty, mt, v);
}

static const char *binary_op_name(NodeKind kind) {
  switch (kind) {
  case ND_ADD:
    return "Add";
  case ND_SUB:
    return "Sub";
  case ND_MUL:
    return "Mul";
  case ND_DIV:
    return "Div";
  case ND_MOD:
    return "Rem";
  case ND_BITAND:
    return "And";
  case ND_BITOR:
    return "Or";
  case ND_BITXOR:
    return "Xor";
  case ND_SHL:
    return "Shl";
  case ND_SHR:
    return "Shr";
  case ND_EQ:
    return "Eq";
  case ND_NE:
    return "Ne";
  case ND_LT:
    return "Lt";
  case ND_LE:
    return "Le";
  default:
    error("internal error: %d is not a binary operator", kind);
  }
}

static bool is_32bit_integer(const char *ty) {
  return !strcmp(ty, "I32") || !strcmp(ty, "U32");
}

static bool is_64bit_integer(const char *ty) {
  return !strcmp(ty, "I64") || !strcmp(ty, "U64");
}

static E *convert_integer_const(E *e, const char *want) {
  bool from_32 = e->kind == E_CONST_I32 && is_32bit_integer(e->ty);
  bool from_64 = e->kind == E_CONST_I64 && is_64bit_integer(e->ty);
  if (from_32 && is_64bit_integer(want)) {
    e->kind = E_CONST_I64;
    e->val = !strcmp(e->ty, "U32") ? (int64_t)(uint32_t)e->val : (int32_t)e->val;
  } else if (from_64 && is_32bit_integer(want)) {
    e->kind = E_CONST_I32;
    e->val = (int32_t)e->val;
  } else if (!(from_32 && is_32bit_integer(want)) && !(from_64 && is_64bit_integer(want))) {
    return NULL;
  }
  e->ty = want;
  return e;
}

static E *as_type(E *e, const char *want) {
  if (!strcmp(e->ty, want))
    return e;
  E *folded = convert_integer_const(e, want);
  if (folded)
    return folded;
  return e_convert(e->ty, want, e);
}

// A case label as a constant of the switch discriminant's type.
static E *switch_const(int64_t v, const char *ty) {
  if (!strcmp(ty, "I32") || !strcmp(ty, "U32"))
    return as_type(e_i32((int32_t)v), ty);
  return as_type(e_i64(v), ty);
}

// A zero of the same IR type, for the tests below. Converting the value to i32 and
// comparing that would truncate a 64-bit one, and a float has to be compared as a
// float, so the zero is made in the value's own type.
static E *zero_of(const char *ty) {
  if (!strcmp(ty, "F32"))
    return e_f32(0);
  if (!strcmp(ty, "F64"))
    return e_f64(0);
  if (!strcmp(ty, PTR_TY))
    return e_ptr(0);
  if (!strcmp(ty, "I64") || !strcmp(ty, "U64"))
    return as_type(e_i64(0), ty);
  return as_type(e_i32(0), ty);
}

// The C truth value of a scalar, as an i32: is it non-zero. A comparison yields an
// i32 whatever type it reads, and a NaN compares unequal to zero, which is the
// answer C wants.
static const char *opposite_comparison(E *v) {
  if (v->kind != E_BINARY)
    return NULL;
  if (!strcmp(v->op, "Eq"))
    return "Ne";
  if (!strcmp(v->op, "Ne"))
    return "Eq";
  if (!strcmp(v->op_ty, "F32") || !strcmp(v->op_ty, "F64"))
    return NULL;
  return !strcmp(v->op, "Lt")   ? "Ge"
         : !strcmp(v->op, "Le") ? "Gt"
         : !strcmp(v->op, "Gt") ? "Le"
         : !strcmp(v->op, "Ge") ? "Lt"
                                : NULL;
}

static E *truthy(E *v) {
  if (opposite_comparison(v))
    return v;
  return e_binary("Ne", v->ty, v, zero_of(v->ty));
}

static E *falsy(E *v) {
  const char *opposite = opposite_comparison(v);
  if (opposite) {
    v->op = opposite;
    return v;
  }
  return e_binary("Eq", v->ty, v, zero_of(v->ty));
}

// The type two operands are brought to. Their generated types decide, which
// keeps the emitted op and its operands consistent by construction.
//
// Two operands that already agree keep their type exactly: U32 and I32 are the
// same width but not the same operation, so collapsing an unsigned operand into
// a signed one here would turn an unsigned divide into a signed one.
static const char *common_ty(E *a, E *b) {
  if (!strcmp(a->ty, b->ty))
    return a->ty;
  if (!strcmp(a->ty, "F64") || !strcmp(b->ty, "F64"))
    return "F64";
  if (!strcmp(a->ty, "F32") || !strcmp(b->ty, "F32"))
    return "F32";
  if (target.ptr_size == 8 && (!strcmp(a->ty, PTR_TY) || !strcmp(b->ty, PTR_TY)))
    return PTR_TY;
  if (!strcmp(a->ty, "I64") || !strcmp(b->ty, "I64") ||
      !strcmp(a->ty, "U64") || !strcmp(b->ty, "U64"))
    return "I64";
  return "I32";
}

static bool is_comparison(NodeKind kind) {
  return kind == ND_EQ || kind == ND_NE || kind == ND_LT || kind == ND_LE;
}

// A comparison takes operands of one type and yields an i32, so its result type
// and its operand type are different; e_binary() sets both from one type, which
// is right for arithmetic and wrong here.
static E *cmp_(const char *op, const char *oty, E *a, E *b) {
  E *r = e_new(E_BINARY, "I32");
  r->op = op;
  r->op_ty = oty;
  r->a = a;
  r->b = b;
  return r;
}

static E *and_(E *a, E *b) { return e_binary("And", "I32", a, b); }
static E *or_(E *a, E *b) { return e_binary("Or", "I32", a, b); }

// cond ? then : else, as control flow rather than a select. wasm evaluates both
// arms of a select, and the arm this guards is a division that traps on exactly
// the value the condition excludes.
static E *guarded(const char *ty, E *cond, E *then_val, E *else_val) {
  int t = new_temp(ty);
  uint32_t l_else = fresh_label();
  uint32_t l_end = fresh_label();
  OP(nj_op_jmpif(out, falsy(cond), l_else));
  set_local((uint32_t)t, then_val);
  OP(nj_op_jmp(out, l_end));
  OP(nj_op_label(out, l_else));
  set_local((uint32_t)t, else_val);
  OP(nj_op_label(out, l_end));
  return e_local((uint32_t)t, ty);
}

// ───────────────────────── 128-bit integer helpers ─────────────────────────

#define I128_SCRATCH_SLOTS 32
static int i128_scratch_base;
static int i128_scratch_cursor;
static uint32_t i128_held_slots;

static bool node_uses_i128(Node *n) {
  if (!n)
    return false;
  if (n->ty && n->ty->kind == TY_INT128)
    return true;
  if (node_uses_i128(n->lhs) || node_uses_i128(n->rhs) ||
      node_uses_i128(n->cond) || node_uses_i128(n->then) ||
      node_uses_i128(n->els) || node_uses_i128(n->init) ||
      node_uses_i128(n->inc))
    return true;
  for (Node *c = n->body; c; c = c->next)
    if (node_uses_i128(c))
      return true;
  for (Node *a = n->args; a; a = a->next)
    if (node_uses_i128(a))
      return true;
  return false;
}

static bool fn_uses_i128(Obj *fn) {
  if (!program_names_int128)
    return false;
  if (fn->ty && fn->ty->return_ty && fn->ty->return_ty->kind == TY_INT128)
    return true;
  for (Obj *v = fn->locals; v; v = v->next)
    if (v->ty && v->ty->kind == TY_INT128)
      return true;
  return node_uses_i128(fn->body);
}

static int i128_take_slot(void) {
  if (i128_held_slots == UINT32_MAX)
    unsupported(cur_tok, "a call with this many 128-bit arguments");
  while (i128_held_slots >> i128_scratch_cursor & 1)
    i128_scratch_cursor = (i128_scratch_cursor + 1) % I128_SCRATCH_SLOTS;
  int slot = i128_scratch_cursor;
  i128_scratch_cursor = (i128_scratch_cursor + 1) % I128_SCRATCH_SLOTS;
  return slot;
}

static E *i128_alloc_slot(void) {
  return frame_addr(i128_scratch_base + i128_take_slot() * 16);
}

static E *i128_store_pair(E *lo, E *hi) {
  E *dst = to_temp(i128_alloc_slot());
  int d = (int)dst->idx;
  OP(nj_op_store(out, "I64", e_local((uint32_t)d, PTR_TY), as_type(lo, "I64"), 0, 0));
  OP(nj_op_store(out, "I64", e_local((uint32_t)d, PTR_TY), as_type(hi, "I64"), 8, 0));
  return dst;
}

static void i128_load_pair(E *ptr_expr, int *lo_out, int *hi_out) {
  E *p = to_temp(as_type(ptr_expr, PTR_TY));
  int pidx = (int)p->idx;
  int lo = new_temp("U64");
  int hi = new_temp("U64");
  set_local((uint32_t)lo, as_type(e_load("I64", e_local((uint32_t)pidx, PTR_TY), 0, 0), "U64"));
  set_local((uint32_t)hi, as_type(e_load("I64", e_local((uint32_t)pidx, PTR_TY), 8, 0), "U64"));
  e_free(p);
  *lo_out = lo;
  *hi_out = hi;
}

static E *gen_argument(Node *arg, Node *callee) {
  E *val = gen_expr(arg);
  if (!is_int128(arg->ty))
    return val;
  bool scratch_is_reused = node_uses_i128(callee);
  for (Node *later = arg->next; later && !scratch_is_reused; later = later->next)
    scratch_is_reused = node_uses_i128(later);
  if (!scratch_is_reused)
    return val;
  int lo, hi;
  i128_load_pair(val, &lo, &hi);
  int slot = i128_scratch_cursor = i128_take_slot();
  E *held = i128_store_pair(e_local((uint32_t)lo, "U64"), e_local((uint32_t)hi, "U64"));
  i128_held_slots |= 1u << slot;
  return held;
}

static E *i128_is_nonzero(E *ptr_expr) {
  int lo, hi;
  i128_load_pair(ptr_expr, &lo, &hi);
  return cmp_("Ne", "U64",
              e_binary("Or", "U64", e_local((uint32_t)lo, "U64"), e_local((uint32_t)hi, "U64")),
              as_type(e_i64(0), "U64"));
}

static E *i128_is_zero(E *ptr_expr) {
  int lo, hi;
  i128_load_pair(ptr_expr, &lo, &hi);
  return cmp_("Eq", "U64",
              e_binary("Or", "U64", e_local((uint32_t)lo, "U64"), e_local((uint32_t)hi, "U64")),
              as_type(e_i64(0), "U64"));
}

static E *float_to_int(E *v, bool wide);
static E *cast_value(E *v, Type *ty);

static E *f_const(const char *fty, double d);
static E *i128_neg_pair(int lo, int hi);

static void i128_negate_if(int negative, int lo, int hi) {
  uint32_t l_done = fresh_label();
  OP(nj_op_jmpif(out, falsy(e_local((uint32_t)negative, "I32")), l_done));
  int nlo, nhi;
  i128_load_pair(i128_neg_pair(lo, hi), &nlo, &nhi);
  set_local((uint32_t)lo, e_local((uint32_t)nlo, "U64"));
  set_local((uint32_t)hi, e_local((uint32_t)nhi, "U64"));
  OP(nj_op_label(out, l_done));
}

static E *i128_from_double(E *val) {
  const double word = 18446744073709551616.0;
  int magnitude = new_temp("F64"), negative = new_temp("I32");
  set_local((uint32_t)magnitude, as_type(val, "F64"));
  set_local((uint32_t)negative,
            cmp_("Lt", "F64", e_local((uint32_t)magnitude, "F64"), f_const("F64", 0)));
  uint32_t l_positive = fresh_label();
  OP(nj_op_jmpif(out, falsy(e_local((uint32_t)negative, "I32")), l_positive));
  set_local((uint32_t)magnitude, e_unary("Neg", "F64", e_local((uint32_t)magnitude, "F64")));
  OP(nj_op_label(out, l_positive));

  int lo = new_temp("U64"), hi = new_temp("U64");
  set_local((uint32_t)hi,
            e_convert("F64", "U64",
                      e_binary("Div", "F64", e_local((uint32_t)magnitude, "F64"), f_const("F64", word))));
  set_local((uint32_t)lo,
            e_convert("F64", "U64",
                      e_binary("Sub", "F64", e_local((uint32_t)magnitude, "F64"),
                               e_binary("Mul", "F64",
                                        e_convert("U64", "F64", e_local((uint32_t)hi, "U64")),
                                        f_const("F64", word)))));
  i128_negate_if(negative, lo, hi);
  return i128_store_pair(e_local((uint32_t)lo, "U64"), e_local((uint32_t)hi, "U64"));
}

static E *i128_to_float(int lo, int hi, Type *src_ty, const char *fty) {
#define LO e_local((uint32_t)lo, "U64")
#define HI e_local((uint32_t)hi, "U64")
#define COUNT e_local((uint32_t)count, "U64")
#define U64_(n) as_type(e_i64(n), "U64")
  int negative = new_temp("I32");
  set_local((uint32_t)negative,
            src_ty->is_unsigned ? e_i32(0) : cmp_("Lt", "I64", as_type(HI, "I64"), e_i64(0)));
  i128_negate_if(negative, lo, hi);

  int result = new_temp("F64"), narrow = new_temp(fty);
  uint32_t l_wide = fresh_label(), l_end = fresh_label();
  OP(nj_op_jmpif(out, cmp_("Ne", "U64", HI, U64_(0)), l_wide));
  set_local((uint32_t)narrow, e_convert("U64", fty, LO));
  OP(nj_op_jmp(out, l_end));

  OP(nj_op_label(out, l_wide));
  int count = new_temp("U64"), top = new_temp("U64");
  set_local((uint32_t)count, e_binary("Sub", "U64", U64_(64), e_unary("Clz", "U64", HI)));
  uint32_t l_full = fresh_label(), l_scale = fresh_label();
  OP(nj_op_jmpif(out, cmp_("Eq", "U64", COUNT, U64_(64)), l_full));
  E *lost = e_binary("Shl", "U64", LO, e_binary("Sub", "U64", U64_(64), COUNT));
  E *kept = e_binary("Or", "U64", e_binary("Shr", "U64", LO, COUNT),
                     e_binary("Shl", "U64", HI, e_binary("Sub", "U64", U64_(64), COUNT)));
  set_local((uint32_t)top,
            e_binary("Or", "U64", kept,
                     e_convert("U32", "U64", as_type(cmp_("Ne", "U64", lost, U64_(0)), "U32"))));
  OP(nj_op_jmp(out, l_scale));
  OP(nj_op_label(out, l_full));
  set_local((uint32_t)top,
            e_binary("Or", "U64", HI,
                     e_convert("U32", "U64", as_type(cmp_("Ne", "U64", LO, U64_(0)), "U32"))));
  OP(nj_op_label(out, l_scale));
  E *power = e_bitcast("I64", "F64",
                       as_type(e_binary("Shl", "U64", e_binary("Add", "U64", COUNT, U64_(1023)), U64_(52)),
                               "I64"));
  E *mantissa = e_convert("U64", fty, e_local((uint32_t)top, "U64"));
  set_local((uint32_t)result, e_binary("Mul", "F64", as_type(mantissa, "F64"), power));
  set_local((uint32_t)narrow, as_type(e_local((uint32_t)result, "F64"), fty));
  OP(nj_op_label(out, l_end));
  return guarded(fty, e_local((uint32_t)negative, "I32"),
                 e_unary("Neg", fty, e_local((uint32_t)narrow, fty)), e_local((uint32_t)narrow, fty));
#undef LO
#undef HI
#undef COUNT
#undef U64_
}

static E *i128_from_scalar(E *val, Type *src_ty) {
  if (src_ty->kind == TY_FLOAT || src_ty->kind == TY_DOUBLE || src_ty->kind == TY_LDOUBLE) {
    return i128_from_double(val);
  }
  int lo = new_temp("I64");
  if (src_ty->kind == TY_BOOL) {
    set_local((uint32_t)lo, as_type(e_convert("U32", "U64", as_type(truthy(val), "U32")), "I64"));
    return i128_store_pair(e_local((uint32_t)lo, "I64"), e_i64(0));
  }
  if (src_ty->is_unsigned || src_ty->kind == TY_PTR) {
    E *u = !strcmp(val->ty, "U64") ? val
         : !strcmp(val->ty, "I64") ? as_type(val, "U64")
         : !strcmp(val->ty, PTR_TY) ? e_convert(PTR_TY, "U64", val)
         : e_convert("U32", "U64", as_type(val, "U32"));
    set_local((uint32_t)lo, as_type(u, "I64"));
    return i128_store_pair(e_local((uint32_t)lo, "I64"), e_i64(0));
  } else {
    E *s = !strcmp(val->ty, "I64") ? val
         : !strcmp(val->ty, "U64") ? as_type(val, "I64")
         : e_convert("I32", "I64", as_type(val, "I32"));
    set_local((uint32_t)lo, s);
    E *hi = e_binary("Shr", "I64", e_local((uint32_t)lo, "I64"), e_i64(63));
    return i128_store_pair(e_local((uint32_t)lo, "I64"), hi);
  }
}

static E *i128_to_scalar(E *ptr_expr, Type *src_ty, Type *dst_ty) {
  if (dst_ty->kind == TY_BOOL)
    return i128_is_nonzero(ptr_expr);
  int lo, hi;
  i128_load_pair(ptr_expr, &lo, &hi);
  if (dst_ty->kind == TY_FLOAT || dst_ty->kind == TY_DOUBLE || dst_ty->kind == TY_LDOUBLE)
    return i128_to_float(lo, hi, src_ty, dst_ty->kind == TY_FLOAT ? "F32" : "F64");
  return cast_value(e_local((uint32_t)lo, "U64"), dst_ty);
}

static E *i128_neg_pair(int lo, int hi) {
  int rlo = new_temp("U64");
  set_local((uint32_t)rlo, e_binary("Sub", "U64", as_type(e_i64(0), "U64"), e_local((uint32_t)lo, "U64")));
  int borrow = new_temp("U64");
  set_local((uint32_t)borrow,
            e_convert("U32", "U64",
                      as_type(cmp_("Ne", "U64", e_local((uint32_t)lo, "U64"), as_type(e_i64(0), "U64")), "U32")));
  int rhi = new_temp("U64");
  set_local((uint32_t)rhi,
            e_binary("Sub", "U64",
                     e_binary("Sub", "U64", as_type(e_i64(0), "U64"), e_local((uint32_t)hi, "U64")),
                     e_local((uint32_t)borrow, "U64")));
  return i128_store_pair(e_local((uint32_t)rlo, "U64"), e_local((uint32_t)rhi, "U64"));
}

// 128-bit unsigned multiplication: (a_hi:a_lo) * (b_hi:b_lo) -> (r_hi:r_lo)
// Uses 32x32->64 schoolbook products for the low 64x64->128 part, plus cross terms.
static E *i128_mul_pair(int alo, int ahi, int blo, int bhi) {
  E *mask32 = as_type(e_i64(0xFFFFFFFFLL), "U64");
  int a0 = new_temp("U64"), a1 = new_temp("U64");
  int b0 = new_temp("U64"), b1 = new_temp("U64");
  set_local((uint32_t)a0, e_binary("And", "U64", e_local((uint32_t)alo, "U64"), as_type(e_i64(0xFFFFFFFFLL), "U64")));
  set_local((uint32_t)a1, e_binary("Shr", "U64", e_local((uint32_t)alo, "U64"), as_type(e_i64(32), "U64")));
  set_local((uint32_t)b0, e_binary("And", "U64", e_local((uint32_t)blo, "U64"), mask32));
  set_local((uint32_t)b1, e_binary("Shr", "U64", e_local((uint32_t)blo, "U64"), as_type(e_i64(32), "U64")));

  int p00 = new_temp("U64"), p01 = new_temp("U64"), p10 = new_temp("U64"), p11 = new_temp("U64");
  set_local((uint32_t)p00, e_binary("Mul", "U64", e_local((uint32_t)a0, "U64"), e_local((uint32_t)b0, "U64")));
  set_local((uint32_t)p01, e_binary("Mul", "U64", e_local((uint32_t)a0, "U64"), e_local((uint32_t)b1, "U64")));
  set_local((uint32_t)p10, e_binary("Mul", "U64", e_local((uint32_t)a1, "U64"), e_local((uint32_t)b0, "U64")));
  set_local((uint32_t)p11, e_binary("Mul", "U64", e_local((uint32_t)a1, "U64"), e_local((uint32_t)b1, "U64")));

  int mid = new_temp("U64");
  set_local((uint32_t)mid,
            e_binary("Add", "U64",
                     e_binary("Add", "U64",
                              e_binary("Shr", "U64", e_local((uint32_t)p00, "U64"), as_type(e_i64(32), "U64")),
                              e_binary("And", "U64", e_local((uint32_t)p01, "U64"), as_type(e_i64(0xFFFFFFFFLL), "U64"))),
                     e_binary("And", "U64", e_local((uint32_t)p10, "U64"), as_type(e_i64(0xFFFFFFFFLL), "U64"))));

  int rlo = new_temp("U64");
  set_local((uint32_t)rlo,
            e_binary("Or", "U64",
                     e_binary("And", "U64", e_local((uint32_t)p00, "U64"), as_type(e_i64(0xFFFFFFFFLL), "U64")),
                     e_binary("Shl", "U64", e_local((uint32_t)mid, "U64"), as_type(e_i64(32), "U64"))));

  int rhi = new_temp("U64");
  E *h1 = e_binary("Add", "U64", e_local((uint32_t)p11, "U64"),
                   e_binary("Shr", "U64", e_local((uint32_t)p01, "U64"), as_type(e_i64(32), "U64")));
  E *h2 = e_binary("Add", "U64",
                   e_binary("Shr", "U64", e_local((uint32_t)p10, "U64"), as_type(e_i64(32), "U64")),
                   e_binary("Shr", "U64", e_local((uint32_t)mid, "U64"), as_type(e_i64(32), "U64")));
  E *cross = e_binary("Add", "U64",
                      e_binary("Mul", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)blo, "U64")),
                      e_binary("Mul", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)bhi, "U64")));
  set_local((uint32_t)rhi, e_binary("Add", "U64", e_binary("Add", "U64", h1, h2), cross));
  return i128_store_pair(e_local((uint32_t)rlo, "U64"), e_local((uint32_t)rhi, "U64"));
}

// 128-bit unsigned restoring binary long division: computes q and r in 128 iterations.
static E *i128_udivmod_pair(int nlo, int nhi, int dlo, int dhi, bool want_rem) {
  int qlo = new_temp("U64"), qhi = new_temp("U64");
  int rlo = new_temp("U64"), rhi = new_temp("U64");
  int alo = new_temp("U64"), ahi = new_temp("U64");
  int cnt = new_temp("I32");
  set_local((uint32_t)qlo, as_type(e_i64(0), "U64"));
  set_local((uint32_t)qhi, as_type(e_i64(0), "U64"));
  set_local((uint32_t)rlo, as_type(e_i64(0), "U64"));
  set_local((uint32_t)rhi, as_type(e_i64(0), "U64"));
  set_local((uint32_t)alo, e_local((uint32_t)nlo, "U64"));
  set_local((uint32_t)ahi, e_local((uint32_t)nhi, "U64"));
  set_local((uint32_t)cnt, e_i32(128));

  uint32_t l_loop = fresh_label();
  uint32_t l_done = fresh_label();
  uint32_t l_nosub = fresh_label();
  OP(nj_op_label(out, l_loop));
  OP(nj_op_jmpif(out, cmp_("Le", "I32", e_local((uint32_t)cnt, "I32"), e_i32(0)), l_done));

  int top = new_temp("U64");
  set_local((uint32_t)top, e_binary("Shr", "U64", e_local((uint32_t)ahi, "U64"), as_type(e_i64(63), "U64")));
  set_local((uint32_t)ahi,
            e_binary("Or", "U64",
                     e_binary("Shl", "U64", e_local((uint32_t)ahi, "U64"), as_type(e_i64(1), "U64")),
                     e_binary("Shr", "U64", e_local((uint32_t)alo, "U64"), as_type(e_i64(63), "U64"))));
  set_local((uint32_t)alo, e_binary("Shl", "U64", e_local((uint32_t)alo, "U64"), as_type(e_i64(1), "U64")));
  set_local((uint32_t)rhi,
            e_binary("Or", "U64",
                     e_binary("Shl", "U64", e_local((uint32_t)rhi, "U64"), as_type(e_i64(1), "U64")),
                     e_binary("Shr", "U64", e_local((uint32_t)rlo, "U64"), as_type(e_i64(63), "U64"))));
  set_local((uint32_t)rlo,
            e_binary("Or", "U64",
                     e_binary("Shl", "U64", e_local((uint32_t)rlo, "U64"), as_type(e_i64(1), "U64")),
                     e_local((uint32_t)top, "U64")));
  set_local((uint32_t)qhi,
            e_binary("Or", "U64",
                     e_binary("Shl", "U64", e_local((uint32_t)qhi, "U64"), as_type(e_i64(1), "U64")),
                     e_binary("Shr", "U64", e_local((uint32_t)qlo, "U64"), as_type(e_i64(63), "U64"))));
  set_local((uint32_t)qlo, e_binary("Shl", "U64", e_local((uint32_t)qlo, "U64"), as_type(e_i64(1), "U64")));

  E *r_lt_d = or_(
      cmp_("Lt", "U64", e_local((uint32_t)rhi, "U64"), e_local((uint32_t)dhi, "U64")),
      and_(cmp_("Eq", "U64", e_local((uint32_t)rhi, "U64"), e_local((uint32_t)dhi, "U64")),
           cmp_("Lt", "U64", e_local((uint32_t)rlo, "U64"), e_local((uint32_t)dlo, "U64"))));
  OP(nj_op_jmpif(out, r_lt_d, l_nosub));
  int borrow = new_temp("U64");
  set_local((uint32_t)borrow,
            e_convert("U32", "U64",
                      as_type(cmp_("Lt", "U64", e_local((uint32_t)rlo, "U64"), e_local((uint32_t)dlo, "U64")), "U32")));
  set_local((uint32_t)rlo, e_binary("Sub", "U64", e_local((uint32_t)rlo, "U64"), e_local((uint32_t)dlo, "U64")));
  set_local((uint32_t)rhi,
            e_binary("Sub", "U64",
                     e_binary("Sub", "U64", e_local((uint32_t)rhi, "U64"), e_local((uint32_t)dhi, "U64")),
                     e_local((uint32_t)borrow, "U64")));
  set_local((uint32_t)qlo, e_binary("Or", "U64", e_local((uint32_t)qlo, "U64"), as_type(e_i64(1), "U64")));

  OP(nj_op_label(out, l_nosub));
  set_local((uint32_t)cnt, e_binary("Sub", "I32", e_local((uint32_t)cnt, "I32"), e_i32(1)));
  OP(nj_op_jmp(out, l_loop));
  OP(nj_op_label(out, l_done));
  if (want_rem)
    return i128_store_pair(e_local((uint32_t)rlo, "U64"), e_local((uint32_t)rhi, "U64"));
  return i128_store_pair(e_local((uint32_t)qlo, "U64"), e_local((uint32_t)qhi, "U64"));
}

static E *i128_sdivmod_pair(int nlo, int nhi, int dlo, int dhi, bool want_rem) {
  int nneg = new_temp("I32"), dneg = new_temp("I32");
  set_local((uint32_t)nneg, cmp_("Lt", "I64", as_type(e_local((uint32_t)nhi, "U64"), "I64"), e_i64(0)));
  set_local((uint32_t)dneg, cmp_("Lt", "I64", as_type(e_local((uint32_t)dhi, "U64"), "I64"), e_i64(0)));

  int unlo = new_temp("U64"), unhi = new_temp("U64");
  set_local((uint32_t)unlo, e_local((uint32_t)nlo, "U64"));
  set_local((uint32_t)unhi, e_local((uint32_t)nhi, "U64"));
  uint32_t l_n = fresh_label();
  OP(nj_op_jmpif(out, falsy(e_local((uint32_t)nneg, "I32")), l_n));
  {
    E *neg = i128_neg_pair(unlo, unhi);
    int tlo, thi;
    i128_load_pair(neg, &tlo, &thi);
    set_local((uint32_t)unlo, e_local((uint32_t)tlo, "U64"));
    set_local((uint32_t)unhi, e_local((uint32_t)thi, "U64"));
  }
  OP(nj_op_label(out, l_n));

  int udlo = new_temp("U64"), udhi = new_temp("U64");
  set_local((uint32_t)udlo, e_local((uint32_t)dlo, "U64"));
  set_local((uint32_t)udhi, e_local((uint32_t)dhi, "U64"));
  uint32_t l_d = fresh_label();
  OP(nj_op_jmpif(out, falsy(e_local((uint32_t)dneg, "I32")), l_d));
  {
    E *neg = i128_neg_pair(udlo, udhi);
    int tlo, thi;
    i128_load_pair(neg, &tlo, &thi);
    set_local((uint32_t)udlo, e_local((uint32_t)tlo, "U64"));
    set_local((uint32_t)udhi, e_local((uint32_t)thi, "U64"));
  }
  OP(nj_op_label(out, l_d));

  E *ures = i128_udivmod_pair(unlo, unhi, udlo, udhi, want_rem);
  int rlo, rhi;
  i128_load_pair(ures, &rlo, &rhi);
  E *flip = want_rem ? e_local((uint32_t)nneg, "I32")
                     : e_binary("Xor", "I32", e_local((uint32_t)nneg, "I32"), e_local((uint32_t)dneg, "I32"));
  uint32_t l_done = fresh_label();
  OP(nj_op_jmpif(out, falsy(flip), l_done));
  {
    E *neg = i128_neg_pair(rlo, rhi);
    int tlo, thi;
    i128_load_pair(neg, &tlo, &thi);
    set_local((uint32_t)rlo, e_local((uint32_t)tlo, "U64"));
    set_local((uint32_t)rhi, e_local((uint32_t)thi, "U64"));
  }
  OP(nj_op_label(out, l_done));
  return i128_store_pair(e_local((uint32_t)rlo, "U64"), e_local((uint32_t)rhi, "U64"));
}

static E *gen_binary_i128(Node *node) {
  int alo, ahi;
  i128_load_pair(gen_expr(node->lhs), &alo, &ahi);

  if (node->kind == ND_SHL || node->kind == ND_SHR) {
    E *sh_e = gen_expr(node->rhs);
    int sh = new_temp("U64");
    E *sh_u64 = node->rhs->ty->kind == TY_INT128 ? as_type(e_load("I64", sh_e, 0, 0), "U64")
              : !strcmp(sh_e->ty, "U64") ? sh_e
              : !strcmp(sh_e->ty, "I64") ? as_type(sh_e, "U64")
              : e_convert("U32", "U64", as_type(sh_e, "U32"));
    set_local((uint32_t)sh, e_binary("And", "U64", sh_u64, as_type(e_i64(127), "U64")));
    int rlo = new_temp("U64"), rhi = new_temp("U64");
    uint32_t l_zero = fresh_label(), l_big = fresh_label(), l_end = fresh_label();
    OP(nj_op_jmpif(out, cmp_("Eq", "U64", e_local((uint32_t)sh, "U64"), as_type(e_i64(0), "U64")), l_zero));
    OP(nj_op_jmpif(out, cmp_("Ge", "U64", e_local((uint32_t)sh, "U64"), as_type(e_i64(64), "U64")), l_big));
    int inv = new_temp("U64");
    set_local((uint32_t)inv, e_binary("Sub", "U64", as_type(e_i64(64), "U64"), e_local((uint32_t)sh, "U64")));
    if (node->kind == ND_SHL) {
      set_local((uint32_t)rlo, e_binary("Shl", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)sh, "U64")));
      set_local((uint32_t)rhi,
                e_binary("Or", "U64",
                         e_binary("Shl", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)sh, "U64")),
                         e_binary("Shr", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)inv, "U64"))));
    } else if (node->lhs->ty->is_unsigned) {
      set_local((uint32_t)rlo,
                e_binary("Or", "U64",
                         e_binary("Shr", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)sh, "U64")),
                         e_binary("Shl", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)inv, "U64"))));
      set_local((uint32_t)rhi, e_binary("Shr", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)sh, "U64")));
    } else {
      set_local((uint32_t)rlo,
                e_binary("Or", "U64",
                         e_binary("Shr", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)sh, "U64")),
                         e_binary("Shl", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)inv, "U64"))));
      set_local((uint32_t)rhi,
                as_type(e_binary("Shr", "I64",
                                 as_type(e_local((uint32_t)ahi, "U64"), "I64"),
                                 as_type(e_local((uint32_t)sh, "U64"), "I64")),
                        "U64"));
    }
    OP(nj_op_jmp(out, l_end));
    OP(nj_op_label(out, l_big));
    int s2 = new_temp("U64");
    set_local((uint32_t)s2, e_binary("Sub", "U64", e_local((uint32_t)sh, "U64"), as_type(e_i64(64), "U64")));
    if (node->kind == ND_SHL) {
      set_local((uint32_t)rlo, as_type(e_i64(0), "U64"));
      set_local((uint32_t)rhi, e_binary("Shl", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)s2, "U64")));
    } else if (node->lhs->ty->is_unsigned) {
      set_local((uint32_t)rlo, e_binary("Shr", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)s2, "U64")));
      set_local((uint32_t)rhi, as_type(e_i64(0), "U64"));
    } else {
      set_local((uint32_t)rlo,
                as_type(e_binary("Shr", "I64",
                                 as_type(e_local((uint32_t)ahi, "U64"), "I64"),
                                 as_type(e_local((uint32_t)s2, "U64"), "I64")),
                        "U64"));
      set_local((uint32_t)rhi,
                as_type(e_binary("Shr", "I64",
                                 as_type(e_local((uint32_t)ahi, "U64"), "I64"),
                                 e_i64(63)),
                        "U64"));
    }
    OP(nj_op_jmp(out, l_end));
    OP(nj_op_label(out, l_zero));
    set_local((uint32_t)rlo, e_local((uint32_t)alo, "U64"));
    set_local((uint32_t)rhi, e_local((uint32_t)ahi, "U64"));
    OP(nj_op_label(out, l_end));
    return i128_store_pair(e_local((uint32_t)rlo, "U64"), e_local((uint32_t)rhi, "U64"));
  }

  int blo, bhi;
  i128_load_pair(gen_expr(node->rhs), &blo, &bhi);
  bool is_u = node->lhs->ty->is_unsigned;

  switch (node->kind) {
  case ND_ADD: {
    int rlo = new_temp("U64");
    set_local((uint32_t)rlo, e_binary("Add", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64")));
    int carry = new_temp("U64");
    set_local((uint32_t)carry,
              e_convert("U32", "U64",
                        as_type(cmp_("Lt", "U64", e_local((uint32_t)rlo, "U64"), e_local((uint32_t)alo, "U64")), "U32")));
    int rhi = new_temp("U64");
    set_local((uint32_t)rhi,
              e_binary("Add", "U64",
                       e_binary("Add", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")),
                       e_local((uint32_t)carry, "U64")));
    return i128_store_pair(e_local((uint32_t)rlo, "U64"), e_local((uint32_t)rhi, "U64"));
  }
  case ND_SUB: {
    int borrow = new_temp("U64");
    set_local((uint32_t)borrow,
              e_convert("U32", "U64",
                        as_type(cmp_("Lt", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64")), "U32")));
    int rlo = new_temp("U64");
    set_local((uint32_t)rlo, e_binary("Sub", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64")));
    int rhi = new_temp("U64");
    set_local((uint32_t)rhi,
              e_binary("Sub", "U64",
                       e_binary("Sub", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")),
                       e_local((uint32_t)borrow, "U64")));
    return i128_store_pair(e_local((uint32_t)rlo, "U64"), e_local((uint32_t)rhi, "U64"));
  }
  case ND_MUL:
    return i128_mul_pair(alo, ahi, blo, bhi);
  case ND_DIV:
    return is_u ? i128_udivmod_pair(alo, ahi, blo, bhi, false)
                : i128_sdivmod_pair(alo, ahi, blo, bhi, false);
  case ND_MOD:
    return is_u ? i128_udivmod_pair(alo, ahi, blo, bhi, true)
                : i128_sdivmod_pair(alo, ahi, blo, bhi, true);
  case ND_BITAND:
    return i128_store_pair(e_binary("And", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64")),
                           e_binary("And", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")));
  case ND_BITOR:
    return i128_store_pair(e_binary("Or", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64")),
                           e_binary("Or", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")));
  case ND_BITXOR:
    return i128_store_pair(e_binary("Xor", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64")),
                           e_binary("Xor", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")));
  case ND_EQ:
    return and_(cmp_("Eq", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64")),
                cmp_("Eq", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")));
  case ND_NE:
    return or_(cmp_("Ne", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64")),
               cmp_("Ne", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")));
  case ND_LT: {
    const char *hty = is_u ? "U64" : "I64";
    return or_(cmp_("Lt", hty, as_type(e_local((uint32_t)ahi, "U64"), hty), as_type(e_local((uint32_t)bhi, "U64"), hty)),
               and_(cmp_("Eq", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")),
                    cmp_("Lt", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64"))));
  }
  case ND_LE: {
    const char *hty = is_u ? "U64" : "I64";
    return or_(cmp_("Lt", hty, as_type(e_local((uint32_t)ahi, "U64"), hty), as_type(e_local((uint32_t)bhi, "U64"), hty)),
               and_(cmp_("Eq", "U64", e_local((uint32_t)ahi, "U64"), e_local((uint32_t)bhi, "U64")),
                    cmp_("Le", "U64", e_local((uint32_t)alo, "U64"), e_local((uint32_t)blo, "U64"))));
  }
  default:
    unsupported(node->tok, "this 128-bit binary operator");
  }
}

static E *gen_binary(Node *node) {
  if (is_int128(node->lhs->ty) || is_int128(node->rhs->ty))
    return gen_binary_i128(node);
  E *a = gen_expr(node->lhs);
  E *b = gen_expr(node->rhs);
  // C converts only the left operand of a shift; the count keeps its own type.
  // Taking the common type here would let an int literal's signedness decide the
  // instruction, which turns an unsigned right shift into an arithmetic one.
  const char *ty;
  if (node->kind == ND_SHL || node->kind == ND_SHR) {
    ty = a->ty;
    b = as_type(b, ty);
  } else {
    ty = common_ty(a, b);
    a = as_type(a, ty);
    b = as_type(b, ty);
  }
  // p - q is not an address: it is a signed count of elements, and the byte
  // difference is negative whenever p sits below q. Subtracting two ptrs leaves
  // the answer in 32 bits and the enclosing division then widens it as an
  // address, i.e. zero-extended: (uint32_t*)p - (uint32_t*)q with p one below q
  // became 1073741823 instead of -1, and musl's printf computed its decimal
  // exponent from that and walked its digit buffer out of bounds. The addresses
  // widen as unsigned, which is what an address is, and the subtraction happens
  // in the 64 bits its C type (long) has.
  if (node->kind == ND_SUB && !strcmp(ty, PTR_TY)) {
    ty = target.long_size == 8 ? "I64" : "I32";
    a = e_convert(PTR_TY, ty, a);
    b = e_convert(PTR_TY, ty, b);
  }
  E *e = e_new(E_BINARY, is_comparison(node->kind) ? "I32" : ty);
  e->op = binary_op_name(node->kind);
  e->op_ty = ty;
  e->a = a;
  e->b = b;
  return e;
}

static E *gen_truthy_node(Node *n) {
  E *v = gen_expr(n);
  return is_int128(n->ty) ? i128_is_nonzero(v) : truthy(v);
}

static E *gen_falsy_node(Node *n) {
  E *v = gen_expr(n);
  return is_int128(n->ty) ? i128_is_zero(v) : falsy(v);
}

static E *gen_logical(Node *node) {
  // 0/1, stopping at the first decisive operand.
  int t = new_temp("I32");
  uint32_t l_end = fresh_label();
  set_local(t, gen_truthy_node(node->lhs));
  if (node->kind == ND_LOGAND)
    OP(nj_op_jmpif(out, e_binary("Eq", "I32", e_local(t, "I32"), e_i32(0)), l_end));
  else
    OP(nj_op_jmpif(out, e_local(t, "I32"), l_end));
  set_local(t, gen_truthy_node(node->rhs));
  OP(nj_op_label(out, l_end));
  return e_local(t, "I32");
}

// A floating-point constant of the given IR type, from the nearest double.
static E *f_const(const char *fty, double d) {
  if (!strcmp(fty, "F32")) {
    float f = (float)d;
    uint32_t bits;
    memcpy(&bits, &f, sizeof bits);
    return e_f32(bits);
  }
  uint64_t bits;
  memcpy(&bits, &d, sizeof bits);
  return e_f64(bits);
}

// A cast from a floating type to a signed integer. C leaves a value that does not
// fit undefined, and the answer here is the one the C compiler this frontend is
// compared against gives (x86's cvttsd2si): the smallest integer. A plain trunc
// traps instead, and a trap takes the program with it -- chibicc's own float test
// asserts that (double)(unsigned long)(long)-1 converts to -2147483648. NaN fails
// both bound comparisons, so it lands in the same place. The bounds are powers of
// two, which both float widths hold exactly.
static E *float_to_int(E *v, bool wide) {
  const char *fty = v->ty;
  const char *ity = wide ? "I64" : "I32";
  int x = new_temp(fty);
  int t = new_temp(ity);
  set_local((uint32_t)x, v);
  uint32_t l_end = fresh_label();
  set_local((uint32_t)t, as_type(wide ? e_i64(INT64_MIN) : e_i32(INT32_MIN), ity));
  E *in_range = and_(cmp_("Ge", fty, e_local((uint32_t)x, fty),
                           f_const(fty, wide ? -9223372036854775808.0 : -2147483648.0)),
                     cmp_("Lt", fty, e_local((uint32_t)x, fty),
                           f_const(fty, wide ? 9223372036854775808.0 : 2147483648.0)));
  OP(nj_op_jmpif(out, falsy(in_range), l_end));
  set_local((uint32_t)t, e_convert(fty, ity, e_local((uint32_t)x, fty)));
  OP(nj_op_label(out, l_end));
  return e_local((uint32_t)t, ity);
}
// A cast to a narrow integer truncates, and this frontend carries every integer
// in an i32 (ir_ty names no narrow value type), so the truncation has to be said
// out loud: to the narrow IR type -- which normalizes to the width and the
// signedness, exactly as a load of that width does -- and back to the i32 the
// value travels in. Without it a cast to short was a plain i32 wrap, and
// (short)8590066177 came out 131585 instead of 513.
static E *to_narrow(E *v, Type *ty) {
  const char *want = ir_ty(ty);
  v = as_type(v, want);
  if (ty->size != 1 && ty->size != 2)
    return v;
  const char *narrow;
  if (ty->size == 1)
    narrow = ty->is_unsigned ? "U8" : "I8";
  else
    narrow = ty->is_unsigned ? "U16" : "I16";
  return e_convert(narrow, want, e_convert(want, narrow, v));
}
static const char *atomic_word_ty(int width) {
  return width == 8 ? "I64" : "I32";
}

static const char *atomic_word_mem(int width) {
  switch (width) {
  case 1: return "U8";
  case 2: return "U16";
  case 4: return "I32";
  default: return "I64";
  }
}

static E *load_atomic_word(E *addr, int width) {
  const char *mem = atomic_word_mem(width);
  const char *word = atomic_word_ty(width);
  return as_type(e_load(mem, addr, 0, 0), word);
}

static E *atomic_slot(Node *node, Type *object, int index) {
  return to_temp(frame_addr(node->atomic_storage->offset + index * object->size));
}

static E *hold_atomic_operand(Node *node, Type *object, E *val, int index) {
  Type *value = without_atomic(object);
  E *slot = atomic_slot(node, object, index);
  if (value->size < object->size)
    OP(nj_op_memoryfill(out, slot, e_i32(0), e_i32(object->size)));
  if (is_aggregate(object))
    OP(nj_op_memorycopy(out, slot, as_type(val, PTR_TY), e_i32(value->size)));
  else
    OP(nj_op_store(out, mem_ty(object), slot, store_value(val, mem_ty(object)), 0, 0));
  return slot;
}

static E *held_atomic_value(Node *node, Type *object, E *slot) {
  return is_aggregate(object) ? slot : gen_load(node, without_atomic(object), slot);
}

static E *atomic_word(Node *node, E *v, Type *ty) {
  const char *word = atomic_word_ty(ty->size);
  if (is_aggregate(ty))
    return load_atomic_word(hold_atomic_operand(node, ty, v, 0), ty->size);
  if (is_flonum(ty))
    return e_bitcast(v->ty, word, v);
  v = as_type(v, word);
  if (ty->size > 2)
    return v;
  const char *narrow = ty->size == 1 ? "U8" : "U16";
  return e_convert(narrow, word, e_convert(word, narrow, v));
}

static E *atomic_value(Node *node, E *word, Type *ty) {
  if (is_aggregate(ty)) {
    const char *mem = atomic_word_mem(ty->size);
    E *slot = atomic_slot(node, ty, 1);
    OP(nj_op_store(out, mem, slot, store_value(word, mem), 0, 0));
    return slot;
  }
  if (is_flonum(ty))
    return e_bitcast(word->ty, ir_ty(ty), word);
  return to_narrow(word, ty);
}

static AtomicAccess require_atomic_access(Token *tok, Type *object) {
  AtomicAccess access = atomic_access(object);
  if (access == ATOMIC_UNSUPPORTED)
    unsupported(tok, "an atomic object that is not a 1-, 2-, 4- or 8-byte scalar");
  return access;
}

#define SEQ_CST 5

static E *call_atomic_library(const char *name, Type *answer, Type *object, E **addresses,
                              int naddresses, int norders) {
  Type *fnty = func_type(answer);
  Type **param = &fnty->params;
  E *args[6] = {as_type(e_i64(object->size), abi_type_ir_name(c_type_to_abi(ty_ulong)))};
  int nargs = 1;
  *param = copy_type(ty_ulong);
  for (int i = 0; i < naddresses; i++) {
    param = &(*param)->next;
    *param = pointer_to(ty_void);
    args[nargs++] = addresses[i];
  }
  for (int i = 0; i < norders; i++) {
    param = &(*param)->next;
    *param = copy_type(ty_int);
    args[nargs++] = e_i32(SEQ_CST);
  }
  uint32_t callee = intern_extern_func(name, fnty, false);
  int result = answer->kind == TY_VOID ? -1 : new_temp(abi_type_ir_name(c_type_to_abi(answer)));
  OP(nj_op_callc(out, callee, -1, args, (size_t)nargs, NULL, result));
  return result < 0 ? NULL : to_narrow(e_local((uint32_t)result, local_ty[result]), answer);
}

static void copy_from_atomic(AtomicAccess access, Type *object, E *addr, E *slot) {
  if (access == ATOMIC_PAIR)
    OP(nj_op_atomic(out, "Load", 16, 0, addr, slot, NULL, -1));
  else
    call_atomic_library("__atomic_load", ty_void, object, (E *[]){addr, slot}, 2, 1);
}

static E *exchange_if_equal(AtomicAccess access, Type *object, E *addr, E *expected, E *desired) {
  int exchanged = new_temp("I32");
  if (access == ATOMIC_PAIR)
    OP(nj_op_atomic(out, "Cmpxchg", 16, 0, addr, expected, desired, exchanged));
  else
    set_local((uint32_t)exchanged,
              as_type(call_atomic_library("__atomic_compare_exchange", ty_bool, object,
                                          (E *[]){addr, expected, desired}, 3, 2), "I32"));
  return e_local((uint32_t)exchanged, "I32");
}

static E *gen_atomic_load(Node *node, Type *ty, E *addr) {
  AtomicAccess access = require_atomic_access(node->tok, ty);
  if (access != ATOMIC_WORD) {
    E *slot = atomic_slot(node, ty, 0);
    copy_from_atomic(access, ty, to_temp(addr), slot);
    return held_atomic_value(node, ty, slot);
  }
  int word = new_temp(atomic_word_ty(ty->size));
  OP(nj_op_atomic(out, "Load", (uint32_t)ty->size, 0, addr, NULL, NULL, word));
  return atomic_value(node, e_local((uint32_t)word, atomic_word_ty(ty->size)), ty);
}

static void gen_atomic_store(Node *node, Type *ty, E *addr, E *val) {
  AtomicAccess access = require_atomic_access(node->tok, ty);
  if (access == ATOMIC_WORD) {
    OP(nj_op_atomic(out, "Store", (uint32_t)ty->size, 0, addr, atomic_word(node, val, ty), NULL, -1));
    return;
  }
  E *slot = hold_atomic_operand(node, ty, val, 0);
  if (access == ATOMIC_PAIR)
    OP(nj_op_atomic(out, "Store", 16, 0, addr, slot, NULL, -1));
  else
    call_atomic_library("__atomic_store", ty_void, ty, (E *[]){addr, slot}, 2, 1);
}

static E *gen_atomic_exchange(Node *node, AtomicAccess access, Type *ty, E *addr, E *val) {
  E *desired = hold_atomic_operand(node, ty, val, 0);
  E *old = atomic_slot(node, ty, 1);
  if (access == ATOMIC_PAIR) {
    uint32_t retry = fresh_label(), done = fresh_label();
    copy_from_atomic(access, ty, addr, old);
    OP(nj_op_label(out, retry));
    OP(nj_op_jmpif(out, exchange_if_equal(access, ty, addr, old, desired), done));
    OP(nj_op_jmp(out, retry));
    OP(nj_op_label(out, done));
  } else {
    call_atomic_library("__atomic_exchange", ty_void, ty, (E *[]){addr, desired, old}, 3, 1);
  }
  return held_atomic_value(node, ty, old);
}

static E *gen_atomic_rmw(Node *node, const char *op, Type *ty, E *addr, E *val, bool yields_new) {
  AtomicAccess access = require_atomic_access(node->tok, ty);
  if (access != ATOMIC_WORD) {
    if (strcmp(op, "Xchg"))
      unsupported(node->tok, "an atomic read-modify-write of an object aligned below its size");
    return gen_atomic_exchange(node, access, ty, addr, val);
  }
  int width = ty->size;
  const char *word = atomic_word_ty(width);
  int operand = new_temp(word);
  set_local((uint32_t)operand, atomic_word(node, val, ty));
  int old = new_temp(word);
  OP(nj_op_atomic(out, op, (uint32_t)width, 0, addr, e_local((uint32_t)operand, word), NULL, old));
  E *result = e_local((uint32_t)old, word);
  if (yields_new)
    result = e_binary(op, word, result, e_local((uint32_t)operand, word));
  return atomic_value(node, result, ty);
}

static E *gen_compare_exchange(Node *node, Type *ty, E *object, E *expected_ptr, E *desired) {
  AtomicAccess access = require_atomic_access(node->tok, ty);
  Type *value = without_atomic(ty);
  E *exchanged, *seen;
  if (access == ATOMIC_WORD) {
    const char *word = atomic_word_ty(ty->size);
    int wanted = new_temp(word);
    set_local((uint32_t)wanted, atomic_word(node, desired, ty));
    E *contents = is_aggregate(ty) ? expected_ptr : gen_load(node, value, expected_ptr);
    int expected = new_temp(word);
    set_local((uint32_t)expected, atomic_word(node, contents, ty));
    int old = new_temp(word);
    OP(nj_op_atomic(out, "Cmpxchg", (uint32_t)ty->size, 0, object,
                    e_local((uint32_t)expected, word), e_local((uint32_t)wanted, word), old));
    exchanged = to_temp(cmp_("Eq", word, e_local((uint32_t)old, word),
                             e_local((uint32_t)expected, word)));
    seen = e_local((uint32_t)old, word);
  } else {
    E *replacement = hold_atomic_operand(node, ty, desired, 0);
    E *contents = is_aggregate(ty) ? expected_ptr : gen_load(node, value, expected_ptr);
    seen = hold_atomic_operand(node, ty, contents, 1);
    exchanged = exchange_if_equal(access, ty, object, seen, replacement);
  }
  uint32_t done = fresh_label();
  OP(nj_op_jmpif(out, exchanged, done));
  E *observed = access == ATOMIC_WORD ? atomic_value(node, seen, ty)
                                      : held_atomic_value(node, ty, seen);
  if (is_aggregate(ty))
    OP(nj_op_memorycopy(out, expected_ptr, observed, e_i32(value->size)));
  else
    OP(nj_op_store(out, mem_ty(value), expected_ptr, store_value(observed, mem_ty(value)), 0, 0));
  OP(nj_op_label(out, done));
  return exchanged;
}

static E *swap_adjacent_groups(int x, const char *ty, uint64_t mask, int width) {
  E *high = e_binary("And", ty,
                     e_binary("Shr", ty, e_local((uint32_t)x, ty), wide_const(width, ty)),
                     wide_const(mask, ty));
  E *low = e_binary("Shl", ty,
                    e_binary("And", ty, e_local((uint32_t)x, ty), wide_const(mask, ty)),
                    wide_const(width, ty));
  return e_binary("Or", ty, high, low);
}

static E *gen_bswap(E *v, int size) {
  const char *ty = v->ty;
  int x = new_temp(ty);
  set_local((uint32_t)x, v);
  if (size == 8) {
    set_local((uint32_t)x, swap_adjacent_groups(x, ty, 0x00FF00FF00FF00FFull, 8));
    set_local((uint32_t)x, swap_adjacent_groups(x, ty, 0x0000FFFF0000FFFFull, 16));
    return swap_adjacent_groups(x, ty, 0x00000000FFFFFFFFull, 32);
  }
  if (size == 4) {
    set_local((uint32_t)x, swap_adjacent_groups(x, ty, 0x00FF00FFull, 8));
    return swap_adjacent_groups(x, ty, 0x0000FFFFull, 16);
  }
  return swap_adjacent_groups(x, ty, 0xFFull, 8);
}

// Convert a value to the C type `ty`, which is what a cast does and what a call
// does with the value it gets back (see gen_call).
static E *cast_value(E *v, Type *ty) {
  // _Bool is not a truncation: C turns any non-zero value into 1.
  if (ty->kind == TY_BOOL)
    return truthy(v);
  // A float to a signed integer does not simply truncate (see float_to_int). The
  // unsigned targets keep the plain conversion.
  if ((!strcmp(v->ty, "F32") || !strcmp(v->ty, "F64")) && is_integer(ty) && !ty->is_unsigned)
    return to_narrow(float_to_int(v, ty->size == 8), ty);
  return to_narrow(v, ty);
}
// The IR type a value of C type `ty` is carried in. Narrow integers travel as
// i32, so this is the type a temp for that C type should have. A struct or union
// value is the address of the object (see the top of this file), so it travels as
// a Ptr: "1 ? x : y" on two structs is a choice between two addresses.
static const char *value_ty(Type *ty) {
  return is_aggregate(ty) ? PTR_TY : ir_ty(ty);
}

static E *gen_probe_ty(Node *node) {
  // A zero of the node's value type, discarded: only its type is wanted.
  E *e = e_new(E_CONST_I32, value_ty(node->ty));
  return e;
}

static E *gen_cond(Node *node) {
  const char *ty = common_ty(gen_probe_ty(node->then), gen_probe_ty(node->els));
  int t = new_temp(ty);
  uint32_t l_else = fresh_label();
  uint32_t l_end = fresh_label();
  OP(nj_op_jmpif(out, gen_falsy_node(node->cond), l_else));
  E *a = as_type(gen_expr(node->then), ty);
  set_local(t, a);
  OP(nj_op_jmp(out, l_end));
  OP(nj_op_label(out, l_else));
  E *b = as_type(gen_expr(node->els), ty);
  set_local(t, b);
  OP(nj_op_label(out, l_end));
  return e_local(t, ty);
}

static uint32_t func_index(Obj *fn) {
  if (!fn->is_function)
    error_tok(fn->tok, "njvm-cc: not a function");
  // A declared but undefined function is callable only when an import attribute
  // said where it comes from, when it is another name for a function here, or
  // when another unit defines it.
  Obj *def = definition_of(fn);
  if (!def->is_definition && !def->import_module && !def->is_alias) {
    note_missing(fn->tok, fn->name);
    return 0;
  }
  return (uint32_t)def->offset;
}

// What a "..." argument becomes before it is stored. C requires the default
// argument promotions here (6.5.2.2p6): the callee has no parameter to say what
// the argument is, so it reads an int or a double. A char or a short widens to
// the four bytes of an int — sign-extended when it is signed, zero-extended when
// it is unsigned, both of which fit in an int — and a float becomes a double.
// Without this the caller wrote one byte of an eight-byte slot and left the rest
// alone, so printf("%d", (char)-1) read three bytes of whatever had been stored
// there before: this frontend printed its own --dump-ast data bytes as 5b904f
// instead of 4f for exactly that reason.
static Type *vararg_promoted(Type *ty) {
  ty = without_atomic(ty);
  if (ty->kind == TY_FLOAT)
    return ty_double;
  if (is_integer(ty) && ty->size < 4)
    return ty_int;
  if (ty->kind == TY_ARRAY || ty->kind == TY_VLA)
    return pointer_to(ty->base);
  if (ty->kind == TY_FUNC)
    return pointer_to(ty);
  return ty;
}

static E *promote_vararg(E *val, Type *ty) {
  if (ty->kind == TY_FLOAT)
    return e_convert("F32", "F64", val);
  return is_integer(ty) && ty->size < 4 ? to_narrow(val, ty) : val;
}

static void store_va_arg(Obj *vb, int off, Type *ty, E *val) {
  E *addr = e_addr(frame_addr(vb->offset), off);
  if (is_wide_long_double(ty)) {
    store_long_double(addr, val);
    return;
  }
  if (is_aggregate(ty)) {
    OP(nj_op_memorycopy(out, addr, val, e_i32(ty->size)));
    return;
  }
  // An address — a pointer, or an array that decayed to one — is 32 bits wide in
  // a 64-bit slot, and va_arg reads the whole slot as a pointer, so the upper
  // half has to be a defined zero.
  if (!strcmp(ir_ty(ty), PTR_TY)) {
    OP(nj_op_store(out, "I64", addr, e_convert(PTR_TY, "I64", val), 0, 0));
    return;
  }
  OP(nj_op_store(out, mem_ty(ty), addr, store_value(val, mem_ty(ty)), 0, 0));
}

// alloca, and the allocation parse.c inserts for a variable-length array: the
// region is carved out of the stack this function already owns, which runs from
// the frame base downwards. Locals are addressed upwards from the frame base, so
// moving the stack pointer down cannot disturb one, and every Return puts it back.
static E *gen_alloca(Node *node) {
  int align = node->alloca_align > 16 ? node->alloca_align : 16;
  if (native_link) {
    E *size = as_type(gen_expr(node->args), "U64");
    int t = new_temp(PTR_TY);
    OP(nj_op_alloca(out, size, (uint32_t)align, (uint32_t)t));
    return e_local((uint32_t)t, PTR_TY);
  }
  const char *sty = sp_ir_ty();
  E *size = as_type(gen_expr(node->args), sty);
  // Rounding down leaves the region strictly below the
  // stack pointer, which is what keeps it from overlapping anything live.
  E *mask = !strcmp(sty, PTR_TY) ? e_ptr(-align) : e_i32(-align);
  E *p = e_binary("And", sty,
                  e_binary("Sub", sty, e_global((uint32_t)sp_global, sty), size),
                  mask);
  int t = new_temp(sty);
  set_local((uint32_t)t, p);
  OP(nj_op_globalset(out, (uint32_t)sp_global, e_local((uint32_t)t, sty)));
  return as_type(e_local((uint32_t)t, sty), PTR_TY);
}

static E *gen_call_holding_arguments(Node *node);

typedef struct VlaScope VlaScope;
struct VlaScope {
  VlaScope *outer;
  uint32_t sp_before;
};
static VlaScope *vla_scope;

typedef struct ScopedLabel ScopedLabel;
struct ScopedLabel {
  ScopedLabel *next;
  uint32_t id;
  VlaScope *scope;
};
static ScopedLabel *scoped_labels;

typedef struct ScopeExit ScopeExit;
struct ScopeExit {
  ScopeExit *next;
  uint32_t entry;
  uint32_t target;
  VlaScope *from;
};
static ScopeExit *scope_exits;

static void *vla_record(size_t size) {
  void *record = calloc(1, size);
  if (!record)
    error("out of memory");
  return record;
}

static void enter_vla_scope(void) {
  VlaScope *scope = vla_record(sizeof *scope);
  scope->outer = vla_scope;
  scope->sp_before = (uint32_t)add_local(native_link ? PTR_TY : sp_ir_ty());
  if (native_link)
    OP(nj_op_stack_save(out, scope->sp_before));
  else
    set_local(scope->sp_before, e_global((uint32_t)sp_global, sp_ir_ty()));
  vla_scope = scope;
}

static void release_vlas(VlaScope *from, VlaScope *to) {
  if (from == to)
    return;
  while (from->outer != to)
    from = from->outer;
  E *sp = e_local(from->sp_before, local_ty[from->sp_before]);
  if (native_link)
    OP(nj_op_stack_restore(out, sp));
  else
    OP(nj_op_globalset(out, (uint32_t)sp_global, sp));
}

static void leave_vla_scopes(VlaScope *to) {
  release_vlas(vla_scope, to);
  vla_scope = to;
}

static void place_label(uint32_t id) {
  OP(nj_op_label(out, id));
  if (!emitting_fn->uses_alloca)
    return;
  ScopedLabel *label = vla_record(sizeof *label);
  label->next = scoped_labels;
  label->id = id;
  label->scope = vla_scope;
  scoped_labels = label;
}

static void gen_goto(uint32_t target) {
  if (!vla_scope) {
    OP(nj_op_jmp(out, target));
    return;
  }
  ScopeExit *leaving = vla_record(sizeof *leaving);
  leaving->next = scope_exits;
  leaving->entry = fresh_label();
  leaving->target = target;
  leaving->from = vla_scope;
  scope_exits = leaving;
  OP(nj_op_jmp(out, leaving->entry));
}

static VlaScope *innermost_common_scope(VlaScope *a, VlaScope *b) {
  for (; a; a = a->outer)
    for (VlaScope *around = b; around; around = around->outer)
      if (a == around)
        return a;
  return NULL;
}

static void emit_scope_exits(void) {
  for (ScopeExit *leaving = scope_exits; leaving; leaving = leaving->next) {
    ScopedLabel *label = scoped_labels;
    while (label && label->id != leaving->target)
      label = label->next;
    if (!label)
      error("internal error: a jump leaves a variable-length array for an unplaced label");
    OP(nj_op_label(out, leaving->entry));
    release_vlas(leaving->from,
                 innermost_common_scope(leaving->from, label->scope));
    OP(nj_op_jmp(out, leaving->target));
  }
}

static bool is_vla_allocation(Node *node) {
  return node->kind == ND_ASSIGN && node->lhs->kind == ND_VLA_PTR;
}

static bool declares_vla(Node *block) {
  for (Node *n = block->body; n; n = n->next)
    if (n->kind == ND_EXPR_STMT && n->lhs && is_vla_allocation(n->lhs))
      return true;
  return false;
}

static E *by_value_argument(Node *call, int position, Type *ty, E *val) {
  if (!is_wide_long_double(ty))
    return as_type(val, PTR_TY);
  if (!call->ldouble_args)
    unsupported(call->tok, "a long double parameter the declaration in scope does not mention");
  int slot = call->ldouble_args->offset + 16 * position;
  store_long_double(frame_addr(slot), as_type(val, "F64"));
  return frame_addr(slot);
}

static E *result_in_buffer(Type *ty, Obj *buffer) {
  E *addr = frame_addr(buffer->offset);
  return is_wide_long_double(ty) ? load_long_double(addr) : addr;
}

static E *gen_call_c(Node *node, Obj *fn) {
  Type *fnty = fn->ty && fn->ty->kind == TY_FUNC ? fn->ty : node->func_ty;
  bool is_noreturn = fn->is_noreturn || (node->lhs->kind == ND_VAR && node->lhs->var->is_noreturn);
  uint32_t ef_idx = intern_extern_func(fn->name, fnty, is_noreturn);
  extern_funcs[ef_idx].is_cold |= fn->is_cold;
  uint32_t base_sig = extern_funcs[ef_idx].sig;

  Type *ret_ty = fnty ? fnty->return_ty : node->ty;
  Obj *rb = node->ret_buffer;
  if ((is_aggregate(ret_ty) || is_wide_long_double(ret_ty)) && !rb)
    unsupported(node->tok, "a struct or union returned by this call");

  int nargs = 0;
  for (Node *arg = node->args; arg; arg = arg->next)
    nargs++;
  E **args = nargs ? calloc((size_t)nargs, sizeof(E *)) : NULL;
  AbiTypeVal *arg_abis = nargs ? calloc((size_t)nargs, sizeof(AbiTypeVal)) : NULL;
  if (nargs && (!args || !arg_abis))
    error("out of memory");

  bool variadic = takes_varargs(fnty);
  Type *declared = fnty ? fnty->params : NULL;
  int nfixed = 0;
  int i = 0;
  for (Node *arg = node->args; arg; arg = arg->next) {
    if (!is_scalar(arg->ty) && !is_aggregate(arg->ty))
      unsupported(arg->tok, "a variable-length array argument");
    E *val = gen_argument(arg, node->lhs);
    if (declared) {
      AbiTypeVal ab = c_type_to_abi(declared);
      arg_abis[i] = ab;
      if (ab.kind == ABI_STRUCT)
        args[i] = by_value_argument(node, i, declared, val);
      else
        args[i] = as_type(val, abi_type_ir_name(ab));
      declared = declared->next;
      nfixed++;
      i++;
      continue;
    }
    Type *pty = vararg_promoted(arg->ty);
    val = promote_vararg(val, arg->ty);
    AbiTypeVal ab = c_type_to_abi(pty);
    arg_abis[i] = ab;
    if (ab.kind == ABI_STRUCT)
      args[i] = by_value_argument(node, i, pty, val);
    else
      args[i] = as_type(val, abi_type_ir_name(ab));
    i++;
  }

  AbiTypeVal ret_abi = c_result_abi(ret_ty);
  int32_t fixed_args = variadic ? (int32_t)nfixed : -1;
  uint32_t call_sig = intern_call_c_sig(arg_abis, i, ret_abi, fixed_args);
  int32_t sig_override = (call_sig == base_sig) ? -1 : (int32_t)call_sig;

  E *result;
  if (node->is_tail_call) {
    if (sig_override >= 0)
      unsupported(node->tok, "a tail call with arguments its callee does not declare");
    OP(nj_op_return_callc(out, ef_idx, args, (size_t)i));
    result = NULL;
  } else if (ret_abi.kind == ABI_STRUCT) {
    E *dst = frame_addr(rb->offset);
    OP(nj_op_callc(out, ef_idx, sig_override, args, (size_t)i, dst, -1));
    e_free(dst);
    result = result_in_buffer(ret_ty, rb);
  } else if (ret_abi.kind == ABI_VOID) {
    OP(nj_op_callc(out, ef_idx, sig_override, args, (size_t)i, NULL, -1));
    result = returns_on_x87_stack(ret_ty) ? take_x87_result(ret_ty, rb) : e_i32(0);
  } else {
    const char *rty = abi_type_ir_name(ret_abi);
    int t = new_temp(rty);
    OP(nj_op_callc(out, ef_idx, sig_override, args, (size_t)i, NULL, t));
    E *raw = e_local((uint32_t)t, local_ty[t]);
    result = is_aggregate(node->ty) ? raw : to_narrow(raw, node->ty);
  }
  if (!node->is_tail_call && is_noreturn)
    OP(nj_op_unreachable(out));

  for (int j = 0; j < i; j++)
    e_free(args[j]);
  free(args);
  free(arg_abis);
  return result;
}

static E *gen_call_c_indirect(Node *node) {
  Node *callee = node->lhs;
  Type *fnty = callee->ty->kind == TY_FUNC ? callee->ty : callee->ty->base;
  if (!fnty || fnty->kind != TY_FUNC)
    fnty = node->func_ty;

  Type *ret_ty = fnty ? fnty->return_ty : node->ty;
  Obj *rb = node->ret_buffer;
  if ((is_aggregate(ret_ty) || is_wide_long_double(ret_ty)) && !rb)
    unsupported(node->tok, "a struct or union returned by this call");

  int nargs = 0;
  for (Node *arg = node->args; arg; arg = arg->next)
    nargs++;
  E **args = nargs ? calloc((size_t)nargs, sizeof(E *)) : NULL;
  AbiTypeVal *arg_abis = nargs ? calloc((size_t)nargs, sizeof(AbiTypeVal)) : NULL;
  if (nargs && (!args || !arg_abis))
    error("out of memory");

  bool variadic = takes_varargs(fnty);
  Type *declared = fnty ? fnty->params : NULL;
  int nfixed = 0;
  int i = 0;
  for (Node *arg = node->args; arg; arg = arg->next) {
    if (!is_scalar(arg->ty) && !is_aggregate(arg->ty))
      unsupported(arg->tok, "a variable-length array argument");
    E *val = gen_argument(arg, node->lhs);
    if (declared) {
      AbiTypeVal ab = c_type_to_abi(declared);
      arg_abis[i] = ab;
      if (ab.kind == ABI_STRUCT)
        args[i] = by_value_argument(node, i, declared, val);
      else
        args[i] = as_type(val, abi_type_ir_name(ab));
      declared = declared->next;
      nfixed++;
      i++;
      continue;
    }
    Type *pty = vararg_promoted(arg->ty);
    val = promote_vararg(val, arg->ty);
    AbiTypeVal ab = c_type_to_abi(pty);
    arg_abis[i] = ab;
    if (ab.kind == ABI_STRUCT)
      args[i] = by_value_argument(node, i, pty, val);
    else
      args[i] = as_type(val, abi_type_ir_name(ab));
    i++;
  }

  E *callee_e = to_temp(as_type(gen_expr(callee), PTR_TY));
  AbiTypeVal ret_abi = c_result_abi(ret_ty);
  int32_t fixed_args = variadic ? (int32_t)nfixed : -1;
  uint32_t call_sig = intern_call_c_sig(arg_abis, i, ret_abi, fixed_args);

  E *result;
  if (node->is_tail_call) {
    OP(nj_op_return_callc_indirect(out, call_sig, callee_e, args, (size_t)i));
    result = NULL;
  } else if (ret_abi.kind == ABI_STRUCT) {
    E *dst = frame_addr(rb->offset);
    OP(nj_op_callc_indirect(out, call_sig, callee_e, args, (size_t)i, dst, -1));
    e_free(dst);
    result = result_in_buffer(ret_ty, rb);
  } else if (ret_abi.kind == ABI_VOID) {
    OP(nj_op_callc_indirect(out, call_sig, callee_e, args, (size_t)i, NULL, -1));
    result = returns_on_x87_stack(ret_ty) ? take_x87_result(ret_ty, rb) : e_i32(0);
  } else {
    const char *rty = abi_type_ir_name(ret_abi);
    int t = new_temp(rty);
    OP(nj_op_callc_indirect(out, call_sig, callee_e, args, (size_t)i, NULL, t));
    E *raw = e_local((uint32_t)t, local_ty[t]);
    result = is_aggregate(node->ty) ? raw : to_narrow(raw, node->ty);
  }
  {
    bool is_nr = (fnty && fnty->is_noreturn) ||
                 (callee->kind == ND_VAR && callee->var->is_function &&
                  (callee->var->is_noreturn || definition_of(callee->var)->is_noreturn));
    if (!node->is_tail_call && is_nr)
      OP(nj_op_unreachable(out));
  }

  for (int j = 0; j < i; j++)
    e_free(args[j]);
  free(args);
  free(arg_abis);
  e_free(callee_e);
  return result;
}

static bool fn_needs_c_abi_sig(Type *fnty) {
  if (!native_link || !fnty || fnty->kind != TY_FUNC || takes_varargs(fnty))
    return false;
  if (is_aggregate(fnty->return_ty) || is_wide_long_double(fnty->return_ty))
    return true;
  for (Type *p = fnty->params; p; p = p->next)
    if (is_aggregate(p) || is_wide_long_double(p))
      return true;
  return false;
}

static bool packs_narrow_stack_arguments(Type *fnty) {
  enum { ARGUMENT_REGISTERS = 8 };
  int count = 0;
  bool has_narrow = false;
  for (Type *p = fnty->params; p; p = p->next, count++)
    has_narrow |= is_integer(p) && p->size < 4;
  return has_narrow && count > ARGUMENT_REGISTERS;
}

static bool fn_declares_c_abi_sig(Type *fnty) {
  return fn_needs_c_abi_sig(fnty) ||
         (native_link && !takes_varargs(fnty) && packs_narrow_stack_arguments(fnty));
}

static bool takes_by_address(Type *fnty, Type *param) {
  return is_aggregate(param) || (is_wide_long_double(param) && fn_declares_c_abi_sig(fnty));
}

static bool returns_through_address(Type *fnty) {
  Type *ty = fnty->return_ty;
  bool on_x87_stack = returns_on_x87_stack(ty) && fn_declares_c_abi_sig(fnty);
  return takes_by_address(fnty, ty) && !on_x87_stack;
}

static void gen_return(E *value, Type *fnty) {
  Type *ty = fnty->return_ty;
  if (!takes_by_address(fnty, ty)) {
    int t = new_temp(value->ty);
    set_local((uint32_t)t, value);
    e_free(value);
    restore_frame();
    OP(nj_op_return(out, e_local((uint32_t)t, local_ty[t])));
    return;
  }
  if (returns_through_address(fnty)) {
    if (is_aggregate(ty)) {
      E *src = to_temp(value);
      OP(nj_op_memorycopy(out, e_local(0, PTR_TY), src, e_i32(ty->size)));
      e_free(src);
    } else {
      store_long_double(e_local(0, PTR_TY), value);
    }
  } else if (is_aggregate(ty)) {
    call_runtime("__wcc_x87_push", ty_void, pointer_to(ty), &value, NULL, -1);
  } else {
    call_runtime("__wcc_x87_push_double", ty_void, copy_type(ty_double), &value, NULL, -1);
  }
  restore_frame();
  OP(nj_op_return_void(out));
}

static E *gen_call(Node *node) {
  uint32_t held_by_callers = i128_held_slots;
  E *result = gen_call_holding_arguments(node);
  i128_held_slots = held_by_callers;
  return result;
}

static E *gen_call_holding_arguments(Node *node) {
  Node *callee = node->lhs;
  // A call to alloca is a stack-pointer move, not a call: the name has no body,
  // no import and no definition anywhere in the program.
  if (callee->kind == ND_VAR && callee->var->is_alloca_builtin)
    return gen_alloca(node);
  // A direct call names a function of this translation unit; anything else is
  // an indirect call through a function pointer, whose value is a table index.
  bool direct = callee->kind == ND_VAR && callee->var->is_function;
  if (direct) {
    Obj *def = definition_of(callee->var);
    if (!def->is_definition && !def->import_module && !def->is_alias &&
        (!target.link_embedded_libc || is_njvm_gpu_extern_func(def->name)))
      return gen_call_c(node, def);
    if (native_link && def->is_definition && fn_needs_c_abi_sig(def->ty))
      return gen_call_c_indirect(node);
  }
  if (!direct && (native_link || target.kind == TGT_GPU64 ||
                  (emitting_fn && emitting_fn->is_gpu_func)))
    return gen_call_c_indirect(node);
  uint32_t idx = 0;
  uint32_t type_idx = 0;
  if (direct) {
    idx = func_index(callee->var);
  } else {
    Type *fnty = callee->ty->kind == TY_FUNC ? callee->ty : callee->ty->base;
    type_idx = sig_of(node->tok, fnty);
    indirect_used = true;
  }

  // A struct return goes through a buffer the caller owns; parse.c has already
  // made it a local of this function, so it has a frame slot before the body is
  // generated, and its address is the hidden first argument.
  Obj *rb = is_aggregate(node->ty) ? node->ret_buffer : NULL;
  if (is_aggregate(node->ty) && !rb)
    unsupported(node->tok, "a struct or union returned by this call");

  int nargs = 0;
  for (Node *arg = node->args; arg; arg = arg->next)
    nargs++;
  E **args = calloc((size_t)nargs + 1, sizeof(E *));
  if (!args)
    error("out of memory");
  // A variadic callee's "..." arguments are not parameters: the caller lays them
  // out in a buffer of its own frame and passes that buffer's address as the
  // last argument (parse.c:funcall made the buffer a local).
  Type *fnty = direct ? call_type_of(callee->var, node->func_ty) : node->func_ty;
  bool variadic = takes_varargs(fnty);
  Obj *vb = variadic ? node->va_buf : NULL;
  Type *declared = fnty ? fnty->params : NULL;
  int slot = 0;
  int copies = vb ? vb->ty->size : 0;

  int i = 0;
  if (rb)
    args[i++] = frame_addr(rb->offset);
  for (Node *arg = node->args; arg; arg = arg->next) {
    // A struct argument is passed as the address of the argument object; the
    // callee copies it into its own frame, so by-value semantics hold without a
    // temporary here. parse.c inserts no cast for a struct parameter, so the
    // value of the expression is already that address.
    if (!is_scalar(arg->ty) && !is_aggregate(arg->ty))
      unsupported(arg->tok, "a variable-length array argument");
    E *val = gen_argument(arg, node->lhs);
    if (declared) {
      // The argument was converted to the type of the declaration in scope; the
      // parameter this call really lands on may be another one (call_type_of).
      if (is_scalar(declared))
        val = as_type(val, ir_ty(declared));
      args[i++] = val;
      declared = declared->next;
      continue;
    }
    // Everything from here on goes through "...".
    if (!vb)
      unsupported(arg->tok, "an argument with no parameter to travel in");
    Type *pty = vararg_promoted(arg->ty);
    val = promote_vararg(val, arg->ty);
    int align = pty->align > 8 ? 16 : 8;
    if (va_class(pty) == VA_BY_REFERENCE) {
      copies = (copies - pty->size) / 16 * 16;
      OP(nj_op_memorycopy(out, frame_addr(vb->offset + copies), val, e_i32(pty->size)));
      store_va_arg(vb, slot, pointer_to(pty), frame_addr(vb->offset + copies));
      slot += 8;
      continue;
    }
    slot = align_to(slot, align);
    store_va_arg(vb, slot, pty, val);
    slot += align_to(pty->size, 8);
    e_free(val);
  }
  if (variadic) {
    // A call with no "..." argument of its own still has to fill the slot
    // (parse.c makes the buffer only when there is one), and a null address
    // says there is nothing for the callee to read.
    args[i++] = vb ? frame_addr(vb->offset) : e_ptr(0);
  }
  size_t narg = (size_t)i;

  // The arguments are evaluated before the callee (erase.rs documents that
  // order for CallIndirect), so a callee expression that itself contains a
  // call cannot disturb the argument temporaries.
  E *callee_e = direct ? NULL : to_temp(gen_expr(callee));

  E *result;
  if (node->is_tail_call) {
    OP(nj_op_return_call(out, idx, args, narg));
    result = NULL;
  } else if (rb) {
    // The callee wrote into the buffer and returned nothing; the value of the
    // call is that buffer's address.
    if (direct)
      OP(nj_op_call(out, idx, args, narg));
    else
      OP(nj_op_callindirect(out, type_idx, 0, callee_e, args, narg));
    result = frame_addr(rb->offset);
  } else if ((fnty ? fnty->return_ty : node->ty)->kind == TY_VOID) {
    if (direct)
      OP(nj_op_call(out, idx, args, narg));
    else
      OP(nj_op_callindirect(out, type_idx, 0, callee_e, args, narg));
    result = e_i32(0);
  } else {
    // What the call leaves behind is the callee's own return type; what the caller
    // has is the declaration it saw. The two differ only in a program whose units
    // disagree about a prototype, and then both halves matter: chibicc's own test
    // declares "_Bool true_fn();" for a function that returns 513 and expects 1.
    Type *def_ret = fnty ? fnty->return_ty : node->ty;
    int t = new_temp(ir_ty(def_ret));
    if (direct)
      OP(nj_op_localset_call(out, (uint32_t)t, idx, args, narg));
    else
      OP(nj_op_localset_callindirect(out, (uint32_t)t, type_idx, 0, callee_e, args, narg));
    // The upper bits of a narrow return are cleared, not normalized: chibicc
    // clears them after a call (movzx/movsbl, codegen.c:941) and its own tests
    // depend on that -- a _Bool function that returns 512 answers 0, because the
    // low byte is 0, while a cast to _Bool of 512 answers 1. So this is a
    // truncation to the declared width, not cast_value.
    E *raw = e_local(t, local_ty[t]);
    result = is_aggregate(node->ty) ? raw : to_narrow(raw, node->ty);
  }
  if (!node->is_tail_call &&
      ((fnty && fnty->is_noreturn) ||
       (direct && (callee->var->is_noreturn || definition_of(callee->var)->is_noreturn))))
    OP(nj_op_unreachable(out));
  for (size_t j = 0; j < narg; j++)
    e_free(args[j]);
  free(args);
  if (callee_e)
    e_free(callee_e);
  return result;
}

static void store_bits(Node *place, int base, int at, int value) {
  Member *mem = place->member;
  Type *unit = bits_access_type(place);
  const char *ity = ir_ty(unit);
  int shift = at * 8 - mem->bit_offset;
  uint64_t field = mem->bit_width >= 64 ? ~0ULL : (1ULL << mem->bit_width) - 1;
  uint64_t mask = shift < 0 ? field << -shift : field >> shift;

  E *bits = as_type(e_local((uint32_t)value, local_ty[value]), "U64");
  bits = e_binary(shift < 0 ? "Shl" : "Shr", "U64", bits, as_type(e_i64(shift < 0 ? -shift : shift), "U64"));
  E *put = e_binary("And", ity, as_type(bits, ity), wide_const(mask, ity));
  E *kept = gen_load(place, unit, e_addr(e_local((uint32_t)base, local_ty[base]), at));
  E *merged = e_binary("Or", ity, e_binary("And", ity, kept, wide_const(~mask, ity)), put);
  E *stored = store_value(merged, mem_ty(unit));
  E *addr = e_addr(e_local((uint32_t)base, local_ty[base]), at);
  if (unit->is_volatile)
    OP(nj_op_volatile_store(out, mem_ty(unit), addr, stored));
  else
    OP(nj_op_store(out, mem_ty(unit), addr, stored, 0, 0));
  e_free(stored);
  e_free(addr);
}

static bool is_promoted(Node *node) {
  return node->kind == ND_VAR && node->var->is_local && node->var->promoted >= 0;
}

static E *gen_postfix_step(Node *assign) {
  uint32_t var = (uint32_t)assign->lhs->var->promoted;
  const char *ty = local_ty[var];
  uint32_t before = (uint32_t)new_temp(ty);
  set_local(before, e_local(var, ty));
  E *after = as_type(gen_expr(assign->rhs), ty);
  set_local(var, after);
  e_free(after);
  return e_local(before, ty);
}

static E *gen_expr(Node *node) {
  if (!node)
    return e_i32(0);
  cur_tok = node->tok;

  switch (node->kind) {
  case ND_NULL_EXPR:
    return e_i32(0);

  // A declaration with an initializer zeroes the object first; that reaches
  // codegen as an expression inside a comma.
  case ND_MEMZERO:
    OP(nj_op_memoryfill(out, frame_addr(node->var->offset), e_i32(0), e_i32(node->var->ty->size)));
    return e_i32(0);

  case ND_NUM:
    switch (node->ty->kind) {
    case TY_FLOAT: {
      // The bit pattern, not the value rounded to an integer.
      float v = (float)node->fval;
      uint32_t bits;
      memcpy(&bits, &v, sizeof bits);
      return e_f32(bits);
    }
    case TY_DOUBLE:
    case TY_LDOUBLE: {
      double v = (double)node->fval;
      uint64_t bits;
      memcpy(&bits, &v, sizeof bits);
      return e_f64(bits);
    }
    case TY_INT128: {
      int64_t hi = (!node->ty->is_unsigned && node->val < 0) ? -1LL : 0LL;
      return i128_store_pair(e_i64(node->val), e_i64(hi));
    }
    default:
      // A constant carries its C type's signedness into the IR, because that is
      // what decides which instruction consumes it: a size_t constant is a U64,
      // and treating it as an I64 makes a fill's length the wrong type.
      if (node->ty->size == 8)
        return as_type(e_i64(node->val), ir_ty(node->ty));
      return as_type(e_i32((int32_t)node->val), ir_ty(node->ty));
    }

  case ND_NEG:
    if (is_int128(node->ty)) {
      int lo, hi;
      i128_load_pair(gen_expr(node->lhs), &lo, &hi);
      return i128_neg_pair(lo, hi);
    }
    return e_unary("Neg", ir_ty(node->ty), gen_expr(node->lhs));

  case ND_BITNOT:
    if (is_int128(node->ty)) {
      int lo, hi;
      i128_load_pair(gen_expr(node->lhs), &lo, &hi);
      return i128_store_pair(e_unary("Not", "U64", e_local((uint32_t)lo, "U64")),
                             e_unary("Not", "U64", e_local((uint32_t)hi, "U64")));
    }
    return e_unary("Not", ir_ty(node->ty), gen_expr(node->lhs));

  // A trap is an unreachable instruction: the engine stops here with no value,
  // which is what both spellings mean.
  case ND_TRAP:
    OP(nj_op_unreachable(out));
    return e_i32(0);

  // The IR types a Unary by its operand type, so a 64-bit operand names an I64
  // unary; the C result is an int either way, so it is converted back.
  case ND_CLZ:
  case ND_CTZ:
  case ND_POPCOUNT: {
    const char *oty = ir_ty(node->lhs->ty);
    const char *op = node->kind == ND_CLZ     ? "Clz"
                     : node->kind == ND_CTZ   ? "Ctz"
                                              : "Popcnt";
    E *val = gen_expr(node->lhs);
    E *r = e_unary(op, oty, val);
    if (strcmp(oty, "I32"))
      return e_convert(oty, "I32", r);
    return r;
  }

  case ND_FABS:
    return e_unary("Abs", ir_ty(node->ty), gen_expr(node->lhs));

  // x != x is true only for a NaN, and the operand is read once.
  case ND_ISNAN: {
    const char *oty = ir_ty(node->lhs->ty);
    int t = new_temp(oty);
    set_local((uint32_t)t, gen_expr(node->lhs));
    // A comparison takes operands of one type and yields an i32, which is why
    // the result type and op_ty are set separately here (as gen_binary does).
    E *r = e_new(E_BINARY, "I32");
    r->op = "Ne";
    r->op_ty = oty;
    r->a = e_local((uint32_t)t, oty);
    r->b = e_local((uint32_t)t, oty);
    return r;
  }

  // The C99 classification family, as comparisons the IR already has: no new
  // instruction is needed for any of them. The operand is read once into a temp
  // local, and every use of it is a separate read of that local: e_free() walks
  // a tree and frees every node in it, so one node reached twice would be freed
  // twice.
  case ND_GPU_BUILTIN:
    return e_gpu_builtin((uint32_t)node->fclass);

  case ND_GPU_BARRIER:
    OP(nj_op_gpu_barrier(out, (uint32_t)(node->fclass >> 8), (uint32_t)(node->fclass & 0xFF)));
    return e_new(E_CONST_I32, "I32");

  case ND_TLS: {
    const char *sty = sp_ir_ty();
    if (node->fclass == TLS_GET_STACK_PTR)
      return as_type(e_global((uint32_t)sp_global, sty), ir_ty(node->ty));
    if (node->fclass == TLS_SET_BASE || node->fclass == TLS_SET_STACK_PTR) {
      // GlobalSet(__tls_base, val) or GlobalSet(__stack_pointer, val)
      uint32_t gidx = (node->fclass == TLS_SET_STACK_PTR) ? (uint32_t)sp_global
                                                           : (uint32_t)tls_global;
      OP(nj_op_globalset(out, gidx, as_type(gen_expr(node->lhs), sty)));
      // Return a dummy i32 like ND_ATOMIC_FENCE: ND_EXPR_STMT drops the value.
      return e_new(E_CONST_I32, "I32");
    }
    if (node->fclass == TLS_BASE && opt_shared_memory) {
      // In --shared-memory mode __tls_base is a runtime global (each thread
      // sets its own), not the compile-time constant.
      return as_type(e_global((uint32_t)tls_global, sty), ir_ty(node->ty));
    }
    // The block is laid out with the globals, so all three are known here.
    int64_t v = node->fclass == TLS_BASE   ? tls_base
                : node->fclass == TLS_SIZE ? tls_size
                                           : tls_align;
    if (node->ty->size == 8)
      return as_type(e_i64(v), ir_ty(node->ty));
    return as_type(e_i32((int32_t)v), ir_ty(node->ty));
  }

  case ND_FLOAT_TEST: {
    const char *oty = ir_ty(node->lhs->ty);
    bool f32 = !strcmp(oty, "F32");
    int t = new_temp(oty);
    set_local((uint32_t)t, gen_expr(node->lhs));
#define V e_local((uint32_t)t, oty)
    // Constants are made per use, like any other node: the tree is freed by
    // ownership, so one node in two places is one node freed twice.
#define ZERO (f32 ? e_f32(0) : e_f64(0))
#define INF (f32 ? e_f32(0x7f800000u) : e_f64(0x7ff0000000000000ull))
#define NINF (f32 ? e_f32(0xff800000u) : e_f64(0xfff0000000000000ull))
#define FMIN (f32 ? e_f32(0x00800000u) : e_f64(0x0010000000000000ull))
#define NFMIN (f32 ? e_f32(0x80800000u) : e_f64(0x8010000000000000ull))

    switch (node->fclass) {
    case FC_ISINF:
      return or_(cmp_("Eq", oty, V, INF), cmp_("Eq", oty, V, NINF));
    case FC_ISFINITE:
      // x - x is zero exactly when x is neither infinite nor a NaN.
      return cmp_("Eq", oty, e_binary("Sub", oty, V, V), ZERO);
    case FC_ISNORMAL:
      // Not zero and not subnormal: |x| is at least the smallest normal number.
      // The finite half of the definition is the same subtraction as above.
      return and_(or_(cmp_("Ge", oty, V, FMIN), cmp_("Le", oty, V, NFMIN)),
                  cmp_("Eq", oty, e_binary("Sub", oty, V, V), ZERO));
    case FC_SIGNBIT:
      return f32 ? cmp_("Lt", "I32", e_bitcast("F32", "I32", V), e_i32(0))
                 : cmp_("Lt", "I64", e_bitcast("F64", "I64", V), e_i64(0));
    default:
      error("internal error: unknown floating-point test %d", node->fclass);
      return e_i32(0);
    }
#undef V
#undef ZERO
#undef INF
#undef NINF
#undef FMIN
#undef NFMIN
  }

  case ND_FLOAT_CMP: {
    const char *oty = ir_ty(node->lhs->ty);
    int a = new_temp(oty), b = new_temp(oty);
    set_local((uint32_t)a, gen_expr(node->lhs));
    set_local((uint32_t)b, gen_expr(node->rhs));
#define X e_local((uint32_t)a, oty)
#define Y e_local((uint32_t)b, oty)
    if (node->fclass == FC_ISUNORDERED)
      return or_(cmp_("Ne", oty, X, X), cmp_("Ne", oty, Y, Y));
    // islessgreater: both comparisons are false when either operand is a NaN,
    // which is the C answer for an unordered pair.
    return or_(cmp_("Lt", oty, X, Y), cmp_("Gt", oty, X, Y));
#undef X
#undef Y
  }

  // __builtin_{add,sub,mul}_overflow writes the wrapped result and answers
  // whether it wrapped. Each operand is read once into a temp, and a check that
  // needs a division is guarded, because a division traps on the value its own
  // condition excludes.
  case ND_OVERFLOW: {
    Type *ty = node->lhs->ty;
    const char *ity = ir_ty(ty);
    E *addr = to_temp(gen_expr(node->cas_addr));
    E *lhs = to_temp(as_type(gen_expr(node->lhs), ity));
    E *rhs = as_type(gen_expr(node->rhs), ity);
    int value = new_temp(ity), overflowed = new_temp("I32");
    OP(nj_op_overflow_arith(out, (uint32_t)node->fclass, ity, lhs, rhs, (uint32_t)value,
                            (uint32_t)overflowed));
    e_free(lhs);
    e_free(rhs);
    OP(nj_op_store(out, mem_ty(ty), addr, store_value(e_local((uint32_t)value, ity), mem_ty(ty)), 0, 0));
    e_free(addr);
    return e_local((uint32_t)overflowed, "I32");
  }

  case ND_MEMCPY:
  case ND_MEMSET: {
    // The destination is evaluated once; its address is also the value, which is
    // what C's memcpy and memset return.
    int t = new_temp(PTR_TY);
    set_local((uint32_t)t, as_type(gen_expr(node->lhs), PTR_TY));
    E *src = gen_expr(node->rhs);
    // Both engine ops take a 32-bit count.
    E *len = as_type(gen_expr(node->cond), "I32");
    if (node->kind == ND_MEMCPY)
      OP(nj_op_memorycopy(out, e_local((uint32_t)t, PTR_TY), as_type(src, PTR_TY), len));
    else
      OP(nj_op_memoryfill(out, e_local((uint32_t)t, PTR_TY), as_type(src, "I32"), len));
    return e_local((uint32_t)t, PTR_TY);
  }

  case ND_BSWAP:
    return gen_bswap(gen_expr(node->lhs), node->lhs->ty->size);

  case ND_CAS: {
    E *object = to_temp(as_type(gen_expr(node->cas_addr), PTR_TY));
    E *expected = to_temp(as_type(gen_expr(node->cas_old), PTR_TY));
    return as_type(gen_compare_exchange(node, node->cas_addr->ty->base, object, expected,
                                        gen_expr(node->cas_new)), ir_ty(node->ty));
  }

  case ND_ATOMIC_CAS:
  case ND_ATOMIC_CAS_BOOL: {
    Type *ty = node->lhs->ty->base;
    bool yields_old = node->kind == ND_ATOMIC_CAS;
    AtomicAccess access = require_atomic_access(node->tok, ty);
    E *object = to_temp(as_type(gen_expr(node->lhs), PTR_TY));
    if (access != ATOMIC_WORD) {
      E *seen = hold_atomic_operand(node, ty, gen_expr(node->rhs), 1);
      E *desired = hold_atomic_operand(node, ty, gen_expr(node->cond), 0);
      E *exchanged = exchange_if_equal(access, ty, object, seen, desired);
      return yields_old ? held_atomic_value(node, ty, seen) : exchanged;
    }
    const char *word = atomic_word_ty(ty->size);
    int expected = new_temp(word);
    set_local((uint32_t)expected, atomic_word(node, gen_expr(node->rhs), ty));
    E *desired = atomic_word(node, gen_expr(node->cond), ty);
    int old = new_temp(word);
    OP(nj_op_atomic(out, "Cmpxchg", (uint32_t)ty->size, 0, object,
                    e_local((uint32_t)expected, word), desired, old));
    if (yields_old)
      return atomic_value(node, e_local((uint32_t)old, word), ty);
    return cmp_("Eq", word, e_local((uint32_t)old, word), e_local((uint32_t)expected, word));
  }

  case ND_ATOMIC_LOAD:
    return gen_atomic_load(node, node->lhs->ty->base, as_type(gen_expr(node->lhs), PTR_TY));

  case ND_ATOMIC_STORE: {
    int object = new_temp(PTR_TY);
    set_local((uint32_t)object, as_type(gen_expr(node->lhs), PTR_TY));
    E *val = gen_expr(node->rhs);
    gen_atomic_store(node, node->lhs->ty->base, e_local((uint32_t)object, PTR_TY), val);
    return e_i32(0);
  }

  case ND_EXCH:
  case ND_ATOMIC_RMW: {
    int object = new_temp(PTR_TY);
    set_local((uint32_t)object, as_type(gen_expr(node->lhs), PTR_TY));
    E *val = gen_expr(node->rhs);
    const char *op = node->kind == ND_EXCH ? "Xchg" : node->atomic_op;
    return gen_atomic_rmw(node, op, node->lhs->ty->base,
                          e_local((uint32_t)object, PTR_TY), val, node->yields_new);
  }

  case ND_ATOMIC_WAIT: {
    // The width follows the expected value's type: wait32 for a 4-byte one,
    // wait64 for an 8-byte one. A timeout is a nanosecond count and both wasm
    // instructions take an i64.
    E *addr = gen_expr(node->lhs);
    E *expected = gen_expr(node->rhs);
    int w = node->rhs->ty->size;
    const char *vty = w == 8 ? "I64" : "I32";
    expected = as_type(expected, vty);
    E *timeout = as_type(gen_expr(node->cond), "I64");
    int r = new_temp("I32");
    OP(nj_op_atomic(out, "Wait", (uint32_t)w, 0, addr, expected, timeout, r));
    return e_local((uint32_t)r, "I32");
  }

  case ND_ATOMIC_NOTIFY: {
    E *addr = gen_expr(node->lhs);
    E *count = as_type(gen_expr(node->rhs), "I32");
    int r = new_temp("I32");
    OP(nj_op_atomic(out, "Notify", 4, 0, addr, count, NULL, r));
    return e_local((uint32_t)r, "I32");
  }

  case ND_SETJMP: {
    // The jmp_buf is an array of int: as an expression it is its address.
    E *buf = as_type(gen_expr(node->lhs), "Ptr");
    int r = new_temp("I32");
    OP(nj_op_setjmp(out, buf, (uint32_t)r));
    return e_local((uint32_t)r, "I32");
  }

  case ND_LONGJMP: {
    E *buf = as_type(gen_expr(node->lhs), "Ptr");
    E *val = as_type(gen_expr(node->rhs), "I32");
    OP(nj_op_longjmp(out, buf, val));
    return e_new(E_CONST_I32, "I32");
  }

  case ND_ATOMIC_FENCE:
    OP(nj_op_atomic(out, "Fence", 0, 0, NULL, NULL, NULL, -1));
    return e_new(E_CONST_I32, "I32");

  case ND_MEMORY_SIZE: {
    int t = new_temp("I32");
    set_local((uint32_t)t, e_memsize());
    return as_type(e_local((uint32_t)t, "I32"), ir_ty(node->ty));
  }

  case ND_MEMORY_GROW: {
    E *delta = as_type(gen_expr(node->lhs), "I32");
    int t = new_temp("I32");
    set_local((uint32_t)t, e_memgrow(delta));
    return as_type(e_local((uint32_t)t, "I32"), ir_ty(node->ty));
  }

  // "!x" is "x == 0", in x's own type: an unsigned 32-bit value arrives as a U32
  // and a 64-bit one as an I64 or U64, and a Binary takes both operands in the
  // type it names.
  case ND_NOT:
    if (is_int128(node->lhs->ty))
      return i128_is_zero(gen_expr(node->lhs));
    return falsy(gen_expr(node->lhs));

  case ND_VAR:
  case ND_MEMBER:
  case ND_DEREF: {
    // A promoted variable is a wasm local: reading it is a register read, with no
    // address to compute and no memory in between.
    if (node->kind == ND_VAR && node->var->is_local && node->var->promoted >= 0)
      return e_local((uint32_t)node->var->promoted, local_ty[node->var->promoted]);
    E *addr = gen_addr(node);
    if (node->ty->is_atomic)
      return gen_atomic_load(node, node->ty, addr);
    if (is_addr_value(node->ty))
      return addr; // an array, struct or function is its address
    if (node->kind == ND_MEMBER && node->member->is_bitfield)
      return load_bitfield(node, addr);
    return gen_load(node, node->ty, addr);
  }

  case ND_ADDR:
    return gen_addr(node->lhs);

  case ND_ASSIGN: {
    if (is_vla_allocation(node))
      enter_vla_scope();
    if (node->lhs->ty->is_atomic) {
      E *object = to_temp(gen_addr(node->lhs));
      E *val = gen_expr(node->rhs);
      int stored = new_temp(val->ty);
      set_local((uint32_t)stored, val);
      gen_atomic_store(node, node->lhs->ty, object, e_local((uint32_t)stored, local_ty[stored]));
      return e_local((uint32_t)stored, local_ty[stored]);
    }
    if (is_aggregate(node->lhs->ty)) {
      // A struct or union assignment is a byte copy of the object; the value of
      // the expression is the destination, whose address is what an aggregate
      // value is everywhere else in this file.
      E *dst = to_temp(gen_addr(node->lhs));
      E *src = to_temp(gen_expr(node->rhs));
      int size = node->lhs->ty->size;
      OP(nj_op_memorycopy(out, dst, src, e_i32(size)));
      e_free(src);
      return dst;
    }
    // A promoted variable is assigned through its own wasm local: the same
    // snapshot, without the address arithmetic and the store.
    if (node->lhs->kind == ND_VAR && node->lhs->var->is_local &&
        node->lhs->var->promoted >= 0) {
      int p = node->lhs->var->promoted;
      E *val = gen_expr(node->rhs);
      int t = new_temp(val->ty);
      set_local((uint32_t)t, val);
      e_free(val);
      // The declaration's type is the slot's type, and a wasm local keeps it, so
      // a narrower value is widened here the way the store used to do it.
      set_local((uint32_t)p, as_type(e_local((uint32_t)t, local_ty[t]), local_ty[p]));
      return e_local((uint32_t)t, local_ty[t]);
    }

    // The value of an assignment is a snapshot of what was stored, taken before
    // the store: parse.c's compound-assignment lowering re-reads the lvalue from
    // its own value expression, so returning the tree would read the *new*
    // value again (that is how `++i` once came out as i+2).
    E *addr = to_temp(gen_addr(node->lhs));
    E *val = gen_expr(node->rhs);
    int t = new_temp(val->ty);
    set_local((uint32_t)t, val);
    e_free(val);
    if (node->lhs->kind == ND_MEMBER && node->lhs->member->is_bitfield) {
      Member *mem = node->lhs->member;
      for (int at = 0; at * 8 < mem->bit_offset + mem->bit_width; at += bits_access_type(node->lhs)->size)
        store_bits(node->lhs, addr->idx, at, t);
      e_free(addr);
      return extract_bits(e_local((uint32_t)t, local_ty[t]), node->lhs->ty, 0, mem->bit_width);
    }
    if (is_wide_long_double(node->lhs->ty)) {
      store_long_double(addr, as_type(e_local((uint32_t)t, local_ty[t]), "F64"));
      return e_local((uint32_t)t, local_ty[t]);
    }
    E *sval = store_value(e_local((uint32_t)t, local_ty[t]), mem_ty(node->lhs->ty));
    if (node->lhs->ty->is_volatile)
      OP(nj_op_volatile_store(out, mem_ty(node->lhs->ty), addr, sval));
    else
      OP(nj_op_store(out, mem_ty(node->lhs->ty), addr, sval, 0, 0));
    e_free(sval);
    e_free(addr);
    return e_local((uint32_t)t, local_ty[t]);
  }

  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
  case ND_DIV:
  case ND_MOD:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_SHL:
  case ND_SHR:
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
    return gen_binary(node);

  case ND_LOGAND:
  case ND_LOGOR:
    return gen_logical(node);

  case ND_COND:
    return gen_cond(node);

  case ND_CAST: {
    // A cast to void throws the value away and keeps the side effect of
    // computing it. Nothing can read the result of such an expression -- C says
    // it has no value -- so a zero stands in for it and the caller drops that.
    if (node->ty->kind == TY_VOID) {
      e_free(gen_expr(node->lhs));
      return e_i32(0);
    }
    if (node->postfix_assign && is_promoted(node->postfix_assign->lhs))
      return gen_postfix_step(node->postfix_assign);
    if (is_int128(node->ty) && is_int128(node->lhs->ty))
      return gen_expr(node->lhs);
    if (is_int128(node->ty))
      return i128_from_scalar(gen_expr(node->lhs), node->lhs->ty);
    if (is_int128(node->lhs->ty))
      return i128_to_scalar(gen_expr(node->lhs), node->lhs->ty, node->ty);
    if (is_aggregate(node->ty)) {
      // C allows a cast to the same struct or union type and nothing wider, and
      // here the value of an aggregate expression is its address, so the cast
      // is a no-op. Upstream chibicc wraps the right side of every union
      // assignment in one; keeping that shape keeps the AST dump identical to
      // chibicc's, which test/dump-test.sh compares.
      if (node->lhs->ty->kind != node->ty->kind || without_atomic(node->lhs->ty)->size != without_atomic(node->ty)->size)
        unsupported(node->tok, "a cast between two different struct or union types");
      return gen_expr(node->lhs);
    }
    E *v = gen_expr(node->lhs);
    if (!is_scalar(node->ty))
      unsupported(node->tok, "a cast to a struct or union");
    // The conversion starts from what the value actually is, not from the C type
    // of the operand. The two can differ: an expression of pointer type whose
    // value went through 64-bit arithmetic (a pointer difference, or a sum the
    // usual conversions widened) arrives in a wider type than ir_ty names for
    // its C type, and naming the C type as the source left the conversion lying
    // about its input.
    //
    // _Bool is not a truncation either: C turns any non-zero value into 1.
    return cast_value(v, node->ty);
  }

  case ND_COMMA: {
    int mark = temp_mark();
    gen_effects(node->lhs);
    temp_release(mark);
    return gen_expr(node->rhs);
  }

  case ND_FUNCALL:
    return gen_call(node);

  case ND_STMT_EXPR: {
    VlaScope *around = vla_scope;
    for (Node *n = node->body; n && n->next; n = n->next)
      gen_stmt(n);
    Node *last = node->body;
    while (last && last->next)
      last = last->next;
    if (!last)
      return e_i32(0);
    E *value = gen_expr(last->lhs);
    bool keeps_value = is_scalar(last->lhs->ty);
    if (keeps_value && (native_link || vla_scope != around))
      value = to_temp(value);
    if (keeps_value)
      leave_vla_scopes(around);
    vla_scope = around;
    return value;
  }

  case ND_LABEL_VAL:
    return e_label_addr(label_id(node->unique_label));

  case ND_VLA_PTR:
    return gen_addr(node);

  default:
    unsupported(node->tok, "this expression");
  }
}

typedef struct {
  uint64_t begin;
  uint64_t end;
  uint32_t label;
} CaseRange;

typedef struct {
  int selector;
  const char *ty;
  uint64_t sign_bit;
  uint32_t no_match;
} Dispatch;

typedef struct {
  CaseRange *ranges;
  int count;
} CaseCluster;

enum { MAX_COMPARED_RANGES = 6, MIN_COMPARISONS_A_TABLE_SAVES = 14, MAX_ENTRIES_PER_COMPARISON = 4 };

static uint64_t switch_order(int64_t v, const char *ty, uint64_t sign_bit) {
  if (!strcmp(ty, "I32"))
    v = (int32_t)v;
  else if (!strcmp(ty, "U32"))
    v = (uint32_t)v;
  return (uint64_t)v ^ sign_bit;
}

static int compare_case_ranges(const void *a, const void *b) {
  uint64_t x = ((const CaseRange *)a)->begin, y = ((const CaseRange *)b)->begin;
  return (x > y) - (x < y);
}

static E *dispatch_bound(Dispatch *d, uint64_t order) {
  return switch_const((int64_t)(order ^ d->sign_bit), d->ty);
}

static uint32_t shared_case_label(Node *node) {
  while (node->lhs && node->lhs->kind == ND_CASE)
    node = node->lhs;
  return case_id(node);
}

static int merge_adjacent_ranges(CaseRange *ranges, int n) {
  int last = 0;
  for (int i = 1; i < n; i++) {
    if (ranges[i].label == ranges[last].label && ranges[i].begin == ranges[last].end + 1)
      ranges[last].end = ranges[i].end;
    else
      ranges[++last] = ranges[i];
  }
  return n ? last + 1 : 0;
}

static const char *unsigned_selector_type(Dispatch *d) {
  return !strcmp(d->ty, "I64") || !strcmp(d->ty, "U64") ? "U64" : "U32";
}

static E *selector_above(Dispatch *d, uint64_t order) {
  const char *ty = unsigned_selector_type(d);
  return e_binary("Sub", ty, as_type(e_local(d->selector, d->ty), ty),
                  as_type(dispatch_bound(d, order), ty));
}

static void emit_range_test(Dispatch *d, CaseRange range) {
  const char *ty = unsigned_selector_type(d);
  E *is_inside = range.begin == range.end
                     ? e_binary("Eq", d->ty, e_local(d->selector, d->ty), dispatch_bound(d, range.begin))
                     : e_binary("Le", ty, selector_above(d, range.begin),
                                switch_const((int64_t)(range.end - range.begin), ty));
  OP(nj_op_jmpif(out, is_inside, range.label));
}

static void emit_case_table(Dispatch *d, CaseCluster cluster, uint32_t outside) {
  uint64_t first = cluster.ranges[0].begin;
  uint64_t last_entry = cluster.ranges[cluster.count - 1].end - first;
  uint32_t *targets = malloc((size_t)(last_entry + 1) * sizeof(*targets));
  if (!targets)
    error("out of memory");
  uint64_t filled = 0;
  for (int i = 0; i < cluster.count; i++) {
    while (filled < cluster.ranges[i].begin - first)
      targets[filled++] = d->no_match;
    while (filled <= cluster.ranges[i].end - first)
      targets[filled++] = cluster.ranges[i].label;
  }
  if (!strcmp(unsigned_selector_type(d), "U64"))
    OP(nj_op_jmpif(out, e_binary("Gt", "U64", selector_above(d, first),
                                 switch_const((int64_t)last_entry, "U64")), outside));
  OP(nj_op_brtable(out, as_type(selector_above(d, first), "U32"), targets, (size_t)filled, outside));
  free(targets);
}

static bool is_table(CaseCluster cluster) {
  return cluster.count > 1;
}

static int form_clusters(CaseRange *ranges, int n, CaseCluster *clusters) {
  int count = 0;
  for (int first = 0; first < n;) {
    int next = first;
    uint64_t comparisons = 0;
    for (; next < n; next++) {
      uint64_t with_next = comparisons + (ranges[next].begin == ranges[next].end ? 1 : 2);
      if (ranges[next].end - ranges[first].begin >= with_next * MAX_ENTRIES_PER_COMPARISON)
        break;
      comparisons = with_next;
    }
    int size = comparisons >= MIN_COMPARISONS_A_TABLE_SAVES ? next - first : 1;
    clusters[count++] = (CaseCluster){ranges + first, size};
    first += size;
  }
  return count;
}

static void emit_cluster_tests(Dispatch *d, CaseCluster *clusters, int n) {
  for (int i = 0; i < n; i++)
    if (is_table(clusters[i])) {
      uint32_t outside = fresh_label();
      emit_case_table(d, clusters[i], outside);
      OP(nj_op_label(out, outside));
    }
  for (int i = 0; i < n; i++)
    if (!is_table(clusters[i]))
      emit_range_test(d, *clusters[i].ranges);
  OP(nj_op_jmp(out, d->no_match));
}

static void emit_dispatch(Dispatch *d, CaseCluster *clusters, int n) {
  if (n <= MAX_COMPARED_RANGES) {
    emit_cluster_tests(d, clusters, n);
    return;
  }
  int middle = n / 2;
  uint32_t lower = fresh_label();
  OP(nj_op_jmpif(out, e_binary("Lt", d->ty, e_local(d->selector, d->ty),
                               dispatch_bound(d, clusters[middle].ranges->begin)), lower));
  emit_dispatch(d, clusters + middle, n - middle);
  OP(nj_op_label(out, lower));
  emit_dispatch(d, clusters, middle);
}

static bool emit_sorted_dispatch(Node *node, int selector, const char *ty, uint32_t no_match) {
  int ncase = 0;
  for (Node *n = node->case_next; n; n = n->case_next)
    ncase++;
  if (ncase <= MAX_COMPARED_RANGES)
    return false;

  Dispatch d = {selector, ty, 0, no_match};
  if (!strcmp(ty, "I32") || !strcmp(ty, "I64"))
    d.sign_bit = 1ull << 63;
  CaseRange *ranges = malloc((size_t)ncase * sizeof(*ranges));
  CaseCluster *clusters = malloc((size_t)ncase * sizeof(*clusters));
  if (!ranges || !clusters)
    error("out of memory");
  int count = 0;
  for (Node *n = node->case_next; n; n = n->case_next) {
    CaseRange range = {switch_order(n->begin, ty, d.sign_bit), switch_order(n->end, ty, d.sign_bit),
                       shared_case_label(n)};
    if (range.begin <= range.end)
      ranges[count++] = range;
  }
  qsort(ranges, count, sizeof(*ranges), compare_case_ranges);

  bool disjoint = true;
  for (int i = 1; i < count; i++)
    disjoint &= ranges[i - 1].end < ranges[i].begin;
  if (disjoint) {
    count = merge_adjacent_ranges(ranges, count);
    emit_dispatch(&d, clusters, form_clusters(ranges, count, clusters));
  }
  free(clusters);
  free(ranges);
  return disjoint;
}

static void gen_effects(Node *node) {
  if (!node)
    return;
  cur_tok = node->tok;

  switch (node->kind) {
  case ND_NULL_EXPR:
  case ND_NUM:
    return;
  case ND_CAST:
  case ND_NEG:
  case ND_NOT:
  case ND_BITNOT:
    gen_effects(node->lhs);
    return;
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_SHL:
  case ND_SHR:
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_COMMA: {
    int mark = temp_mark();
    gen_effects(node->lhs);
    temp_release(mark);
    gen_effects(node->rhs);
    return;
  }
  case ND_ASSIGN:
    if (is_promoted(node->lhs)) {
      int p = node->lhs->var->promoted;
      E *val = as_type(gen_expr(node->rhs), local_ty[p]);
      set_local((uint32_t)p, val);
      e_free(val);
      return;
    }
    break;
  }

  E *e = gen_expr(node);
  if (e->kind != E_LOCAL && e->kind != E_CONST_I32)
    OP(nj_op_drop(out, e));
  e_free(e);
}

// ───────────────────────── statements ─────────────────────────

// Every statement is a place a temporary stops being readable: its value is gone
// by the time the next one starts, and this codegen hands each temporary a wasm
// local it never takes back (see temp_mark). A body of twenty thousand
// statements was twenty thousand pairs of locals for the same reason an
// initializer was, so the mark belongs here and not only on the comma chain.
static void gen_stmt(Node *node) {
  int mark = temp_mark();
  gen_stmt_inner(node);
  temp_release(mark);
}

static E *gen_i128_selector(E *value, uint32_t l_no_case) {
  int lo, hi;
  i128_load_pair(value, &lo, &hi);
  int selector = new_temp("I64");
  set_local((uint32_t)selector, as_type(e_local((uint32_t)lo, "U64"), "I64"));
  E *label_range_hi = e_binary("Shr", "I64", e_local((uint32_t)selector, "I64"), e_i64(63));
  OP(nj_op_jmpif(out, cmp_("Ne", "I64", as_type(e_local((uint32_t)hi, "U64"), "I64"), label_range_hi),
                 l_no_case));
  return e_local((uint32_t)selector, "I64");
}

static void gen_stmt_inner(Node *node) {
  if (!node)
    return;
  cur_tok = node->tok;

  switch (node->kind) {
  case ND_NULL_EXPR:
    return;

  case ND_MEMZERO:
    OP(nj_op_memoryfill(out, frame_addr(node->var->offset), e_i32(0), e_i32(node->var->ty->size)));
    return;

  case ND_EXPR_STMT: {
    gen_effects(node->lhs);
    return;
  }

  case ND_BLOCK: {
    VlaScope *around = vla_scope;
    for (Node *n = node->body; n; n = n->next)
      gen_stmt(n);
    if (!declares_vla(node))
      leave_vla_scopes(around);
    return;
  }

  case ND_RETURN: {
    if (node->lhs && node->lhs->is_tail_call) {
      if (!native_link)
        unsupported(node->tok, "musttail outside native targets");
      gen_expr(node->lhs);
      return;
    }
    if (node->lhs) {
      gen_return(gen_expr(node->lhs), emitting_fn->ty);
      return;
    }
    restore_frame();
    OP(nj_op_return_void(out));
    return;
  }

  case ND_IF: {
    uint32_t l_else = fresh_label();
    uint32_t l_end = fresh_label();
    OP(nj_op_jmpif(out, gen_falsy_node(node->cond), l_else));
    gen_stmt(node->then);
    OP(nj_op_jmp(out, l_end));
    OP(nj_op_label(out, l_else));
    gen_stmt(node->els);
    OP(nj_op_label(out, l_end));
    return;
  }

  case ND_FOR: {
    // break/continue are already ND_GOTO to this loop's brk/cont labels.
    uint32_t l_begin = fresh_label();
    uint32_t l_cont = label_id(node->cont_label);
    uint32_t l_end = label_id(node->brk_label);
    VlaScope *around = vla_scope;
    gen_stmt(node->init);
    OP(nj_op_label(out, l_begin));
    if (node->cond) {
      OP(nj_op_jmpif(out, gen_falsy_node(node->cond), l_end));
    }
    gen_stmt(node->then);
    place_label(l_cont);
    gen_stmt(node->inc);
    OP(nj_op_jmp(out, l_begin));
    place_label(l_end);
    leave_vla_scopes(around);
    return;
  }

  case ND_DO: {
    uint32_t l_begin = fresh_label();
    uint32_t l_cont = label_id(node->cont_label);
    uint32_t l_end = label_id(node->brk_label);
    OP(nj_op_label(out, l_begin));
    gen_stmt(node->then);
    place_label(l_cont);
    {
      E *c = gen_expr(node->cond);
      OP(nj_op_jmpif(out, truthy(c), l_begin));
    }
    place_label(l_end);
    return;
  }

  case ND_SWITCH: {
    uint32_t l_end = label_id(node->brk_label);
    if (!is_integer(node->cond->ty))
      unsupported(node->tok, "a switch on a non-integer");
    for (Node *n = node->case_next; n; n = n->case_next)
      add_case(n, fresh_label());
    if (node->default_case)
      add_case(node->default_case, fresh_label());
    uint32_t l_no_case = node->default_case ? case_id(node->default_case) : l_end;

    E *sv = gen_expr(node->cond);
    sv = is_int128(node->cond->ty) ? gen_i128_selector(sv, l_no_case) : to_temp(sv);
    int s_local = (int)sv->idx;
    const char *sty = sv->ty;
    e_free(sv);

    if (native_link && emit_sorted_dispatch(node, s_local, sty, l_no_case)) {
      gen_stmt(node->then);
      place_label(l_end);
      return;
    }

    for (Node *n = node->case_next; n; n = n->case_next) {
      uint32_t id = case_id(n);
      E *begin = switch_const(n->begin, sty);
      if (n->begin == n->end) {
        OP(nj_op_jmpif(out, e_binary("Eq", sty, e_local(s_local, sty), begin), id));
      } else {
        E *end = switch_const(n->end, sty);
        E *ge = e_binary("Ge", sty, e_local(s_local, sty), begin);
        E *le = e_binary("Le", sty, e_local(s_local, sty), end);
        OP(nj_op_jmpif(out, e_binary("And", "I32", ge, le), id));
      }
    }
    OP(nj_op_jmp(out, l_no_case));

    gen_stmt(node->then);
    place_label(l_end);
    return;
  }

  case ND_CASE:
    OP(nj_op_label(out, case_id(node)));
    gen_stmt(node->lhs);
    return;

  case ND_GOTO:
    if (!node->unique_label)
      unsupported(node->tok, "a jump to a label the function does not name");
    gen_goto(label_id(node->unique_label));
    return;

  case ND_GOTO_EXPR:
    // The selector is a label number in an i32, whichever pointer type the C
    // expression had: LabelAddr values are numbered per function and the
    // dispatch compares them as unsigned i32.
    OP(nj_op_gotoindirect(out, as_type(gen_expr(node->lhs), "I32")));
    return;

  case ND_LABEL:
    place_label(label_id(node->unique_label));
    gen_stmt(node->lhs);
    return;

  default:
    gen_effects(node);
    return;
  }
}

// ───────────────────────── provided symbols ─────────────────────────

// A few names a C source may use are the linker's in a normal toolchain. They
// belong to the module rather than to any translation unit, and their values are
// facts about the layout this compiler chose.
//
//   __heap_base         the first byte of the heap
//   __heap_end          the end of the memory as it starts out, which is where
//                       sbrk continues from
//   __wasm_call_ctors   runs the C++ static constructors; there are none here,
//                       so its body is empty and calling it does nothing
static Obj *heap_base_obj;
static Obj *heap_end_obj;
static Obj *gc_data_start_obj;
static Obj *gc_data_end_obj;
static Obj *gc_stack_base_obj;
static Obj *gc_stack_top_obj;
static long data_end;

static Obj *new_provided_object(const char *name) {
  Obj *o = calloc(1, sizeof(Obj));
  o->name = (char *)name;
  o->is_definition = true;
  o->is_provided = true;
  o->is_static = true; // not exported: it is not this program's to offer
  o->align = 1;
  o->ty = ty_int; // an address; the size is never used, since it is not laid out
  return o;
}

// The ones that need a function index have to be in the object list, because that
// is what the indices are handed out over and what the bodies are emitted from.
static Obj *new_provided_function(const char *name) {
  Obj *o = new_provided_object(name);
  o->is_function = true;
  o->ty = func_type(ty_void);
  return o;
}

static Obj *add_provided_symbols(Obj *prog) {
  heap_base_obj = new_provided_object("__heap_base");
  heap_end_obj = new_provided_object("__heap_end");
  gc_data_start_obj = new_provided_object("__njvm_data_start");
  gc_data_end_obj = new_provided_object("__njvm_data_end");
  gc_stack_base_obj = new_provided_object("__njvm_stack_base");
  gc_stack_top_obj = new_provided_object("__njvm_stack_top");
  heap_base_obj->next = heap_end_obj;
  heap_end_obj->next = gc_data_start_obj;
  gc_data_start_obj->next = gc_data_end_obj;
  gc_data_end_obj->next = gc_stack_base_obj;
  gc_stack_base_obj->next = gc_stack_top_obj;
  gc_stack_top_obj->next = prog;
  if (target.kind == TGT_WASM32) {
    Obj *ctor = new_provided_function("__wasm_call_ctors");
    ctor_obj = ctor;
    ctor->next = heap_base_obj;
    return ctor;
  }
  ctor_obj = NULL;
  return heap_base_obj;
}

// In --shared-memory mode: collect the segments we will make passive so that
// emit_function can synthesise the __wasm_call_ctors body before the data
// section is written.
static void collect_data_segments(Obj *prog) {
  ndata_segs = 0;
  for (Obj *var = prog; var; var = var->next) {
    if (var->is_function || !var->is_definition || !var->init_data || var->is_gpu_shared)
      continue;
    ndata_segs++;
  }
  if (data_segs) { free(data_segs); data_segs = NULL; }
  if (ndata_segs == 0) return;
  data_segs = calloc((size_t)ndata_segs, sizeof(*data_segs));
  int i = 0;
  for (Obj *var = prog; var; var = var->next) {
    if (var->is_function || !var->is_definition || !var->init_data || var->is_gpu_shared)
      continue;
    data_segs[i].offset = var->offset;
    data_segs[i].size   = var->ty->size;
    i++;
  }
}

// ───────────────────────── module ─────────────────────────

static int zero_data_align(Obj *prog) {
  int align = 16;
  for (Obj *var = prog; var; var = var->next)
    if (!var->is_function && var->is_definition && !var->is_tls && !var->init_data &&
        !var->is_gpu_shared && var->align > align)
      align = var->align;
  return align;
}

// Every object with a static extent gets one address in the data area. The
// thread-local ones come first, so that they form one contiguous block whose base
// and size are known; the rest follow in definition order. One that is never
// initialised writes no data segment: memory starts zeroed, which is what C asks
// for.
static void assign_global_offsets(Obj *prog) {
  for (Obj *var = prog; var; var = var->next) {
    if (var->is_function || !var->is_definition || !var->is_tls)
      continue;
    int align = var->align < 1 ? 1 : var->align;
    if (align > tls_align)
      tls_align = align;
  }

  int top = native_link ? 0 : align_to(GLOBAL_BASE, tls_align);
  tls_base = top;
  native_tdata_size = 0;
  native_tbss_size = 0;
  if (native_link) {
    // In native ELF mode, TLS variables live in dedicated .tdata and .tbss sections
    // with offsets starting at 0, separate from .data and .bss.
    long tdata_top = 0, tbss_top = 0;
    for (Obj *var = prog; var; var = var->next) {
      if (var->is_function || !var->is_definition || !var->is_tls)
        continue;
      int align = var->align < 1 ? 1 : var->align;
      if (var->init_data) {
        tdata_top = align_to((int)tdata_top, align);
        var->offset = (int)tdata_top;
        tdata_top += var->ty->size;
      } else {
        tbss_top = align_to((int)tbss_top, align);
        var->offset = (int)tbss_top;
        tbss_top += var->ty->size;
      }
    }
    native_tdata_size = tdata_top;
    native_tbss_size = tbss_top;
  }
  // Pass 0: TLS variables (non-native Wasm mode only)
  // Pass 1: non-TLS initialized globals (with init_data)
  // Pass 2: non-TLS zero-initialized globals (BSS, no init_data)
  // Placing zero-initialized globals last lets native AOT trim trailing zeros into SHT_NOBITS (.bss).
  int next_gpu_shared = 0;
  for (Obj *var = prog; var; var = var->next) {
    if (var->is_function || !var->is_definition || !var->is_gpu_shared)
      continue;
    var->gpu_shared_idx = next_gpu_shared++;
  }
  for (int pass = native_link ? 1 : 0; pass < 3; pass++) {
    for (Obj *var = prog; var; var = var->next) {
      if (var->is_function || !var->is_definition || var->is_gpu_shared)
        continue;
      if (pass == 0 && !var->is_tls)
        continue;
      if (pass == 1 && (var->is_tls || !var->init_data))
        continue;
      if (pass == 2 && (var->is_tls || var->init_data))
        continue;
      int align = var->align < 1 ? 1 : var->align;
      top = align_to(top, align);
      var->offset = top;
      top += var->ty->size;
    }
    if (pass == 0)
      tls_size = top - tls_base;
    if (pass == 1) {
      top = align_to(top, zero_data_align(prog));
      bss_base = top;
    }
  }
  data_end = top;
  if (native_link && opt_data_sections) {
    int bind_seq = 0;
    for (Obj *var = prog; var; var = var->next) {
      if (var->is_function || !var->is_definition || var->is_tls || var->is_provided ||
          var->is_gpu_shared)
        continue;
      var->data_bind_name = format("__wcc_d_%d", bind_seq++);
    }
  }

  uint32_t base = align_to(top, 16);
  stack_base = base;
  stack_top = base + STACK_SIZE;
  if (stack_top + MIN_HEAP > MEMORY_END)
    error("the data area leaves no room for a stack of %d bytes and a heap of "
          "%d below the end of memory; raise MEMORY_PAGES",
          STACK_SIZE, MIN_HEAP);
}

// A static initialiser may name an object (int *p = &g;). chibicc records that
// as a relocation with the address left zero; every data address is known by
// now, so the pointer word is written in place. The word is four bytes wide
// because an address is an i32: chibicc's layout reserves eight bytes for a
// pointer and the upper half simply stays zero.
static void resolve_relocations(Obj *prog) {
  ndata_relocs = 0;
  for (Obj *var = prog; var; var = var->next) {
    if (var->is_function || !var->is_definition || var->is_gpu_shared)
      continue;
    for (Relocation *rel = var->rel; rel; rel = rel->next) {
      // A computed-goto label is not an object: what the word holds is the
      // number the lowering pass gives the label, not an address. parse.c has
      // said which function it belongs to, and the data segment keeps the word
      // at zero until lower_module writes the number (see LabelFixup).
      if (rel->owner)
        continue;
      Obj *sym = find_symbol(*rel->label, var->tu);
      if (native_link) {
        uint64_t patch_off = (uint64_t)var->offset + (uint64_t)rel->offset;
        uint64_t zero = 0;
        memcpy(var->init_data + rel->offset, &zero, sizeof(zero));
        if (!sym || (!sym->is_definition && !sym->is_alias)) {
          push_data_reloc(patch_off, DREL_EXTERN_SYMBOL, 0, *rel->label, rel->addend);
        } else if (sym->is_function) {
          refuse_variadic_address(sym, sym->tok);
          push_data_reloc(patch_off, DREL_LOCAL_FUNC, (uint64_t)(sym->offset - nimports),
                          NULL, rel->addend);
        } else if (!sym->is_tls && sym->data_bind_name) {
          const char *tname = (!sym->is_static && is_weak_symbol(sym->name))
                                  ? sym->name
                                  : sym->data_bind_name;
          push_data_reloc(patch_off, DREL_EXTERN_SYMBOL, 0, tname, rel->addend);
        } else if (!sym->is_tls && !sym->init_data && sym->offset >= bss_base) {
          push_data_reloc(patch_off, DREL_BSS_OFFSET, (uint64_t)(sym->offset - bss_base),
                          NULL, rel->addend);
        } else {
          push_data_reloc(patch_off, DREL_DATA_OFFSET, (uint64_t)sym->offset,
                          NULL, rel->addend);
        }
        continue;
      }
      if (!sym) {
        if (is_njvm_gpu_extern_global(*rel->label)) {
          uint64_t patch_off = (uint64_t)var->offset + (uint64_t)rel->offset;
          uint64_t zero = 0;
          memcpy(var->init_data + rel->offset, &zero, (size_t)target.ptr_size);
          push_data_reloc(patch_off, DREL_EXTERN_SYMBOL, 0, *rel->label, rel->addend);
          continue;
        }
        note_missing(var->tok, *rel->label);
        continue;
      }
      // A function's value is its index in the function-pointer table, which
      // is assigned from `offset` when the function indices are handed out.
      if (sym->is_function)
        indirect_used = true;
      if (target.ptr_size == 8) {
        uint64_t word = (uint64_t)(sym->offset + rel->addend);
        memcpy(var->init_data + rel->offset, &word, sizeof(word));
      } else {
        uint32_t word = (uint32_t)(sym->offset + rel->addend);
        memcpy(var->init_data + rel->offset, &word, sizeof(word));
      }
    }
  }
}

static FrameRegion *place_of(FrameRegion *region) {
  while (region->joins_parent)
    region = region->parent;
  return region;
}

#define NATIVE_STACK_ALIGN 16

static int frame_align(Obj *fn) {
  int align = NATIVE_STACK_ALIGN;
  for (Obj *var = fn->locals; var; var = var->next)
    if ((!native_link || var->in_frame) && var->align > align)
      align = var->align;
  return align;
}

static void assign_lvar_offsets(Obj *prog) {
  for (Obj *fn = prog; fn; fn = fn->next) {
    if (!fn->is_function || !fn->is_definition)
      continue;
    // chibicc stacks a frame downward from its base register; this one grows
    // upward from its base, so the same layout is used seen from the other end:
    // offset = frame - offset_from_the_top. Two locals then differ in address
    // exactly as they do in the C compiler this frontend is compared against --
    // "&y - &x", and the padding between an int and the char declared after it,
    // are both observable in C -- while every object stays aligned, because the
    // frame is a multiple of the widest alignment any of them asks for.
    //
    // The rule for arrays of 16 bytes or more is chibicc's: the AMD64 System V
    // ABI aligns them to 16.
    // Does anything at all live in the frame? A promoted variable is a wasm
    // local, but a function that keeps a frame anyway still gives it its bytes
    // there. "&z - &y" is a number C leaves unspecified and chibicc's own suite
    // asserts (test/variable.c expects 7), and it depends on everything sitting
    // between the two -- so the layout has to stay what it was. Only a function
    // with nothing in its frame at all can have the frame taken away.
    bool uses_i128 = fn_uses_i128(fn);
    bool any_in_frame = uses_i128;
    for (Obj *var = fn->locals; var && !any_in_frame; var = var->next)
      if (var->in_frame)
        any_in_frame = true;
    if (!any_in_frame) {
      fn->stack_size = 0;
      continue;
    }

    int align_max = frame_align(fn);
    for (Obj *var = fn->locals; var; var = var->next) {
      if (native_link && !var->in_frame)
        continue;
      int align = var->align < 1 ? 1 : var->align;
      if (var->ty->kind == TY_ARRAY && var->ty->size >= 16 && align < 16)
        align = 16;
      FrameRegion *region = var->region = place_of(var->region);
      region->size = align_to(region->size + var->ty->size, align);
      var->offset = region->size; // from the top of its region, for now
    }
    int frame = 0;
    for (FrameRegion *r = fn->regions; r; r = r->next) {
      if (r->parent) {
        FrameRegion *around = place_of(r->parent);
        r->top = align_to(around->top + around->size, align_max);
      }
      if (frame < r->top + r->size)
        frame = r->top + r->size;
    }
    frame = align_to(frame, align_max);
    for (Obj *var = fn->locals; var; var = var->next)
      if (!native_link || var->in_frame)
        var->offset = frame - var->region->top - var->offset;
    if (uses_i128)
      frame = align_to(frame, 16) + I128_SCRATCH_SLOTS * 16;
    fn->stack_size = frame;
  }
}
static void emit_type_array(NirBuf *b, const char **tys, int n) {
  nir_push(b, (uint32_t)n);
  for (int i = 0; i < n; i++)
    nir_push(b, nir_type_id(tys[i]));
}


static void emit_function(Obj *fn, NirBuf *func_bodies, NirBuf *fn_index_buf) {
  emitting_fn = fn;
  reset_locals();
  reset_labels();
  body_len = 0;
  frame_size = fn->stack_size;
  i128_scratch_base = frame_size >= I128_SCRATCH_SLOTS * 16 ? frame_size - I128_SCRATCH_SLOTS * 16 : 0;
  i128_scratch_cursor = 0;
  i128_held_slots = 0;
  vla_scope = NULL;
  scoped_labels = NULL;
  scope_exits = NULL;
  // A frame is worth taking only when something lives on the stack: a variable
  // that could not be promoted to a wasm local, or alloca, which moves the stack
  // pointer itself. Otherwise every local made it into a wasm local, and the
  // prologue would be guarding and shaping an empty region.
  restore_needed = !native_link && (frame_size > 0 || fn->uses_alloca);

  bool sret = returns_through_address(fn->ty);
  int arg_base = 0;
  if (sret) {
    add_local(PTR_TY);
    arg_base = 1;
  }
  // chibicc keeps a local for the hidden return-buffer pointer at the head of
  // fn->params when the aggregate is wider than 16 bytes. The parameter itself is
  // wasm parameter 0 (added above), so counting the local again would give the
  // function one more parameter than any caller passes.
  Obj *first_param = fn->params;
  if (sret && fn->ty->return_ty->size > 16 && first_param)
    first_param = first_param->next;
  for (Obj *p = first_param; p; p = p->next)
    add_local(takes_by_address(fn->ty, p->ty) ? PTR_TY : ir_ty(p->ty));
  // A variadic function's last wasm parameter is the address of the caller's
  // argument buffer; a wasm signature is fixed, so the "..." arguments cannot
  // be parameters of their own.
  int va_param = -1;
  if (takes_varargs(fn->ty))
    va_param = add_local(PTR_TY);
  nparams = nlocals;

  if (fn_declares_c_abi_sig(fn->ty)) {
    int np = 0;
    for (Obj *p = first_param; p; p = p->next)
      np++;
    AbiTypeVal *pabis = np ? calloc((size_t)np, sizeof(*pabis)) : NULL;
    if (np && !pabis)
      error("out of memory");
    int k = 0;
    for (Obj *p = first_param; p; p = p->next)
      pabis[k++] = c_type_to_abi(p->ty);
    AbiTypeVal ret_abi = c_result_abi(fn->ty->return_ty);
    uint32_t sig_idx = intern_call_c_sig(pabis, np, ret_abi, -1);
    free(pabis);
    push_func_c_abi_sig(func_index(fn), sig_idx);
  }

  // A variable the escape analysis proved no one can reach through memory is a
  // value, and a value belongs in a wasm local -- which is a register. Reading
  // one was "compute its frame address, load" and writing one was "compute its
  // frame address, store"; this is that variable's storage.
  //
  // A parameter is already a wasm local: promoting it costs nothing more than
  // naming that slot, and the prologue then has nothing to copy into the frame.
  // Everything else gets a slot here, before any temporary is made, so
  // temp_release() -- which only ever hands back what it handed out -- cannot
  // take one away.
  for (Obj *var = fn->locals; var; var = var->next)
    var->promoted = -1;
  int pi = arg_base;
  for (Obj *p = first_param; p; p = p->next, pi++)
    if (!p->in_frame && !takes_by_address(fn->ty, p->ty))
      p->promoted = pi;
  for (Obj *var = fn->locals; var; var = var->next)
    if (!var->in_frame && var->promoted < 0)
      var->promoted = add_local(ir_ty(var->ty));

  fp_local = new_temp(PTR_TY);

  NirFuncBuf fb;
  nir_func_init(&fb);
  out = &fb;

  // Native frames are reserved by the backend next to the local spill slots.
  if (native_link && opt_c && !fn->is_static && takes_varargs(fn->ty))
    error_tok(fn->tok, "a variadic function that other objects may call is unsupported");
  if (native_link && frame_size) {
    int align = frame_align(fn);
    int reserved = frame_size + align - NATIVE_STACK_ALIGN;
    Obj frame = {.name = format("__wcc_frame_%d", reserved), .align = NATIVE_STACK_ALIGN};
    uint32_t id = intern_extern_global(&frame);
    extern_globals[id].size = reserved;
    uint32_t lowest_local = align > NATIVE_STACK_ALIGN ? (uint32_t)new_temp(PTR_TY) : (uint32_t)fp_local;
    set_local(lowest_local, e_extern_global_addr(id));
    if (align > NATIVE_STACK_ALIGN) {
      E *lowest = e_convert(PTR_TY, "I64", e_local(lowest_local, PTR_TY));
      E *aligned = e_binary("And", "I64", e_binary("Add", "I64", lowest, e_i64(align - 1)), e_i64(-align));
      set_local(fp_local, e_convert("I64", PTR_TY, aligned));
    }
  } else if (frame_size) {
    const char *sty = sp_ir_ty();
    E *fsize = !strcmp(sty, PTR_TY) ? e_ptr(frame_size) : e_i32(frame_size);
    E *sbase = !strcmp(sty, PTR_TY) ? image_addr(stack_base) : e_i32((int32_t)stack_base);
    OP(nj_op_localset(out, (uint32_t)fp_local,
                      as_type(e_binary("Sub", sty, e_global((uint32_t)sp_global, sty), fsize),
                              PTR_TY)));
    OP(nj_op_globalset(out, (uint32_t)sp_global,
                       as_type(e_local((uint32_t)fp_local, PTR_TY), sty)));
    // The stack has no guard page below it, so without this an overflow walks
    // down into the data area and corrupts whatever it finds there. One compare
    // turns that into a trap at the moment it happens.
    {
      uint32_t ok = next_label++;
      OP(nj_op_jmpif(
          out,
          e_binary("Ge", sty, e_global((uint32_t)sp_global, sty), sbase),
          ok));
      OP(nj_op_unreachable(out));
      OP(nj_op_label(out, ok));
    }
  } else if (!native_link && fn->uses_alloca) {
    set_local((uint32_t)fp_local, as_type(e_global((uint32_t)sp_global, sp_ir_ty()), PTR_TY));
  }
  int i = arg_base;
  for (Obj *p = first_param; p; p = p->next) {
    bool by_address = takes_by_address(fn->ty, p->ty);
    if (by_address && p->promoted >= 0) {
      set_local((uint32_t)p->promoted, load_long_double(e_local((uint32_t)i, PTR_TY)));
    } else if (by_address) {
      OP(nj_op_memorycopy(out, frame_addr(p->offset), e_local((uint32_t)i, local_ty[i]),
                          e_i32(p->ty->size)));
    } else if (p->promoted < 0 && is_wide_long_double(p->ty)) {
      store_long_double(frame_addr(p->offset), e_local((uint32_t)i, "F64"));
    } else if (p->promoted < 0) {
      OP(nj_op_store(out, mem_ty(p->ty), frame_addr(p->offset),
                     store_value(e_local((uint32_t)i, local_ty[i]), mem_ty(p->ty)), 0, 0));
    } else if (p->ty->size < 4) {
      set_local((uint32_t)i, to_narrow(e_local((uint32_t)i, local_ty[i]), p->ty));
    }
    i++;
  }
  if (va_param >= 0) {
    OP(nj_op_store(out, PTR_MEM, frame_addr(fn->va_buf->offset),
                   e_local((uint32_t)va_param, PTR_TY), 0, 0));
    // va_start builds a va_list from __va_buf__ (include/stdarg.h). chibicc has a
    // second way to start one -- "*ap = *(__va_elem *)__va_area__", which copies
    // the register save area its prologue filled -- and its own test suite uses
    // it, so the same va_list is written at the head of that area too. The layout
    // is builtin_va_list_type's (parse.c): gp_offset, fp_offset, then the two
    // pointers, and both counters are already spent because everything past the
    // named parameters travelled in memory.
    E *area = frame_addr(fn->va_area->offset);
    E *buf = e_local((uint32_t)va_param, PTR_TY);
    OP(nj_op_store(out, "I32", area, e_i32(48), 0, 0));
    OP(nj_op_store(out, "I32", area, e_i32(112), 4, 0));
    if (target.ptr_size == 8) {
      OP(nj_op_store(out, "I64", area, e_convert(PTR_TY, "I64", e_local((uint32_t)va_param, PTR_TY)), 8, 0));
      OP(nj_op_store(out, "I64", area, e_i64(0), 16, 0));
    } else {
      OP(nj_op_store(out, PTR_MEM, area, e_local((uint32_t)va_param, PTR_TY), 8, 0));
      OP(nj_op_store(out, PTR_MEM, area, e_i32(0), 12, 0));
    }
    e_free(area);
    e_free(buf);
  }

  // A label this function's static initialisers name but no expression takes the
  // address of: name it here, as a dropped address, so the lowering gives it a
  // number. Without this the initialiser's word would have no number to hold.
  for (int r = 0; r < nstatic_label_refs; r++)
    if (static_label_refs[r].fn == fn)
      OP(nj_op_drop(out, e_label_addr(label_id(static_label_refs[r].name))));

  // In --shared-memory mode __wasm_call_ctors initialises passive data segments.
  // It becomes the wasm start function, so it runs at instantiation time on
  // every instance; a flag in shared memory (INIT_FLAG_ADDR) makes it a no-op
  // for worker instances whose main thread already copied the data.
  if (opt_shared_memory && fn == ctor_obj && ndata_segs > 0) {
    uint32_t done = next_label++;
    // If flag != 0 the main thread already did this; jump past the init body.
    OP(nj_op_jmpif(out,
        e_load("I32", as_type(e_i32(INIT_FLAG_ADDR), PTR_TY), 0, 0),
        done));
    OP(nj_op_store(out, "I32", as_type(e_i32(INIT_FLAG_ADDR), PTR_TY),
                   e_i32(1), 0, 0));
    // Copy each passive segment into place, then drop it.
    for (int s = 0; s < ndata_segs; s++) {
      OP(nj_op_memoryinit(out, (uint32_t)s,
                          as_type(e_i32(data_segs[s].offset), PTR_TY),
                          e_i32(0), e_i32(data_segs[s].size)));
      OP(nj_op_datadrop(out, (uint32_t)s));
    }
    OP(nj_op_label(out, done));
  }

  // A provided function has no body, only an empty one.
  if (fn->body)
    gen_stmt(fn->body);

  Type *rty = fn->ty->return_ty;
  if (is_wide_long_double(rty)) {
    gen_return(f_const("F64", 0), fn->ty);
  } else {
    restore_frame();
    if (rty->kind == TY_VOID || is_aggregate(rty))
      OP(nj_op_return_void(out));
    else
      OP(nj_op_return(out, zero_of(ir_ty(rty))));
  }
  emit_scope_exits();

  uint32_t start_word = (uint32_t)func_bodies->len;
  emit_type_array(func_bodies, local_ty, nparams);
  if (fn->ty->return_ty->kind == TY_VOID || takes_by_address(fn->ty, fn->ty->return_ty)) {
    nir_push(func_bodies, 0);
  } else {
    const char *rt = ir_ty(fn->ty->return_ty);
    emit_type_array(func_bodies, &rt, 1);
  }
  emit_type_array(func_bodies, local_ty + nparams, nlocals - nparams);
  nir_push(func_bodies, fb.expr_count);
  nir_push_words(func_bodies, fb.exprs.words, fb.exprs.len);
  nir_push_words(func_bodies, fb.ops.words, fb.ops.len);
  uint32_t body_words = (uint32_t)func_bodies->len - start_word;
  nir_push(fn_index_buf, start_word);
  nir_push(fn_index_buf, body_words);
  nir_func_free(&fb);
  out = NULL;
}

void njvm_emit_module(Obj *prog, NirMod *m) {
  out = NULL;
  nsigs = 0;
  indirect_used = false;
  nabi_structs = 0;
  ncall_c_sigs = 0;
  nextern_funcs = 0;
  nextern_globals = 0;
  // Drop unreferenced static inline function definitions on non-native targets
  // as well so unused header helpers (e.g. <njvm_gpu.h>) do not pull in
  // spurious extern symbols or CallC imports.
  if (!native_link) {
    for (Obj *fn = prog; fn; fn = fn->next) {
      if (fn->is_function && fn->is_definition && fn->is_static && fn->is_inline &&
          !fn->is_live && !fn->export_name && !fn->is_gpu_kernel && !fn->is_used)
        fn->is_definition = false;
    }
  }
  // One object per name, the symbols the linker would provide, then the table
  // that resolves a name to one of them.
  prog = collapse_definitions(prog);
  prog = add_provided_symbols(prog);
  assign_global_offsets(prog);
  heap_base_obj->offset = (int)stack_top;
  heap_end_obj->offset = (int)MEMORY_END;
  gc_data_start_obj->offset = GLOBAL_BASE;
  gc_data_end_obj->offset = (int)data_end;
  gc_stack_base_obj->offset = (int)stack_base;
  gc_stack_top_obj->offset = (int)stack_top;
  build_symbols(prog);
  assign_lvar_offsets(prog);
  nlabel_recs = 0;
  nlabel_fixups = 0;

  // Which labels the function bodies have to name even though no expression in
  // them does: the ones a static initialiser of theirs takes the address of.
  nstatic_label_refs = 0;
  for (Obj *var = prog; var; var = var->next) {
    if (var->is_function || !var->is_definition || !var->init_data)
      continue;
    for (Relocation *rel = var->rel; rel; rel = rel->next)
      if (rel->owner)
        push_static_label_ref(rel->owner, *rel->label);
  }

  // Function indices first: a body may call a function defined later. A static
  // function is still part of the module; it is only left out of the exports.
  //
  // Imported functions take the low indices, because that is the order wasm
  // puts the two groups in: import function k is function index k, and the
  // first function this module defines is index nimports.
  // -1 means "no function index yet". Zero is the default in a calloc'd Obj and
  // is a legitimate index, so it cannot stand for "unassigned" — an alias reads
  // its target's index, and reading it too early would silently name function 0.
  for (Obj *fn = prog; fn; fn = fn->next)
    if (fn->is_function)
      fn->offset = -1;

  nimports = 0;
  uint32_t nfunc = 0;
  for (Obj *fn = prog; fn; fn = fn->next) {
    if (!fn->is_function || !fn->import_module)
      continue;
    if (fn->is_definition)
      error_tok(fn->tok,
                "njvm-cc: %s carries an import attribute and is defined in this file",
                fn->name);
    if (nimports == import_cap) {
      import_cap = import_cap ? import_cap * 2 : 8;
      imports = realloc(imports, (size_t)import_cap * sizeof *imports);
      if (!imports)
        error("out of memory");
    }
    ImportEnt *ie = &imports[nimports];
    ie->module = fn->import_module;
    ie->field = fn->import_name;
    ie->type_idx = sig_of(fn->tok, fn->ty);
    fn->offset = (int)nimports++;
    nfunc++;
  }
  for (Obj *fn = prog; fn; fn = fn->next) {
    if (!fn->is_function || !fn->is_definition)
      continue;
    fn->offset = (int)nfunc++;
  }

  // An alias is another name for a function of this module: it takes that
  // function's index, and the export table names the same index twice. Resolved
  // by name here, once every definition has its index.
  for (int pass = 0; pass < 8; pass++) {
    bool pending = false;
    for (Obj *fn = prog; fn; fn = fn->next) {
      if (!fn->is_function || !fn->is_alias || fn->offset >= 0)
        continue;
      Obj *target = find_symbol(fn->alias_target, fn->tu);
      if (!target || !target->is_function)
        error_tok(fn->tok, "njvm-cc: %s is an alias of %s, which is not a function here",
                  fn->name, fn->alias_target);
      if (target->offset < 0) {
        pending = true;
        continue;
      }
      fn->offset = target->offset;
    }
    if (!pending)
      break;
  }

  // After the function indices: a static initialiser may name a function, and
  // the word written for it is that index.
  resolve_relocations(prog);
  if (opt_shared_memory)
    collect_data_segments(prog);

  sp_global = 0;
  tls_global = 1; /* meaningful only when opt_shared_memory */

  NirStrTab strtab;
  nir_strtab_init(&strtab);

  // 1. Emit all function bodies first (populates sigs, indirect_used, extern_funcs,
  //    extern_globals, abi_structs, call_c_sigs, and label records).
  NirBuf sec_func_index, sec_func_bodies;
  nir_buf_init(&sec_func_index);
  nir_buf_init(&sec_func_bodies);
  nir_push(&sec_func_index, 0); // placeholder for func_count
  uint32_t nf = 0;
  for (Obj *fn = prog; fn; fn = fn->next) {
    if (!fn->is_function || !fn->is_definition)
      continue;
    emit_function(fn, &sec_func_bodies, &sec_func_index);
    nf++;
  }
  sec_func_index.words[0] = nf;

  // 2. DATA section (also populates label_fixups).
  NirBuf sec_data;
  nir_buf_init(&sec_data);
  nir_push(&sec_data, 0); // placeholder for nseg
  uint32_t nseg = 0;
  for (Obj *var = prog; var; var = var->next) {
    if (var->is_function || !var->is_definition || !var->init_data || var->is_gpu_shared)
      continue;
    if (native_link && var->is_tls)
      continue;
    if (opt_shared_memory) {
      nir_push(&sec_data, NIR_SEG_PASSIVE);
    } else {
      nir_push(&sec_data, NIR_SEG_ACTIVE);
      nir_push(&sec_data, 0); // memory 0
      nir_push(&sec_data, NIR_INIT_CONST);
      nir_push(&sec_data, NIR_CONST_I32);
      nir_push(&sec_data, (uint32_t)(int32_t)var->offset);
    }
    nir_push_bytes_padded(&sec_data, var->init_data, (size_t)var->ty->size);
    for (Relocation *rel = var->rel; rel; rel = rel->next) {
      if (!rel->owner)
        continue;
      uint32_t id;
      if (!label_id_of(rel->owner, *rel->label, &id))
        error_tok(var->tok,
                  "njvm-cc: %s is not a label of %s, which this initialiser "
                  "names it from",
                  *rel->label, rel->owner->name ? rel->owner->name : "a function");
      push_label_fixup(nseg, (uint32_t)rel->offset,
                       (uint32_t)(rel->owner->offset - nimports), id);
    }
    nseg++;
  }
  sec_data.words[0] = nseg;

  // tls_data in DATA section
  if (native_link && native_tdata_size > 0) {
    unsigned char *tbuf = calloc((size_t)native_tdata_size, 1);
    if (!tbuf)
      error("out of memory");
    for (Obj *var = prog; var; var = var->next) {
      if (var->is_function || !var->is_definition || !var->is_tls || !var->init_data)
        continue;
      memcpy(tbuf + var->offset, var->init_data, (size_t)var->ty->size);
    }
    nir_push_bytes_padded(&sec_data, tbuf, (size_t)native_tdata_size);
    free(tbuf);
  } else {
    nir_push_bytes_padded(&sec_data, NULL, 0);
  }

  // 3. MODULE_META section.
  NirBuf sec_meta;
  nir_buf_init(&sec_meta);
  nir_push(&sec_meta, nir_target_kind_id(target.ir_target_name));
  uint32_t tl_packed = ((uint32_t)target.ptr_size) |
                       (((uint32_t)target.ptr_align) << 8) |
                       (((uint32_t)target.long_size) << 16) |
                       (0u << 24); // Endian::Little = 0
  nir_push(&sec_meta, tl_packed);
  nir_push(&sec_meta, (opt_shared_memory && ctor_obj) ? (uint32_t)ctor_obj->offset : NIR_NONE_U32);
  nir_push(&sec_meta, (uint32_t)sp_global);
  nir_push(&sec_meta, opt_shared_memory ? (uint32_t)tls_global : NIR_NONE_U32);
  nir_push_u64(&sec_meta, (native_link && native_tbss_size > 0) ? (uint64_t)native_tbss_size : 0);

  nir_push(&sec_meta, (uint32_t)nsigs);
  for (int k = 0; k < nsigs; k++) {
    emit_type_array(&sec_meta, sigs[k].params, sigs[k].nparams);
    if (sigs[k].result)
      emit_type_array(&sec_meta, &sigs[k].result, 1);
    else
      nir_push(&sec_meta, 0);
  }

  nir_push(&sec_meta, (uint32_t)nimports + (opt_import_memory ? 1u : 0u));
  for (int i = 0; i < nimports; i++) {
    nir_push(&sec_meta, nir_strtab_intern(&strtab, imports[i].module));
    nir_push(&sec_meta, nir_strtab_intern(&strtab, imports[i].field));
    nir_push(&sec_meta, NIR_IMPORT_FUNCTION);
    nir_push(&sec_meta, imports[i].type_idx);
  }
  if (opt_import_memory) {
    nir_push(&sec_meta, nir_strtab_intern(&strtab, "env"));
    nir_push(&sec_meta, nir_strtab_intern(&strtab, "memory"));
    nir_push(&sec_meta, NIR_IMPORT_MEMORY);
    nir_push(&sec_meta, MEMORY_PAGES);
    nir_push(&sec_meta, opt_shared_memory ? (uint32_t)MEMORY_PAGES : NIR_NONE_U32);
    nir_push(&sec_meta, opt_shared_memory ? 1u : 0u);
  }

  if (indirect_used) {
    nir_push(&sec_meta, 1);
    nir_push(&sec_meta, nfunc);
    nir_push(&sec_meta, NIR_NONE_U32);
  } else {
    nir_push(&sec_meta, 0);
  }

  if (!opt_import_memory) {
    nir_push(&sec_meta, 1);
    nir_push(&sec_meta, MEMORY_PAGES);
    nir_push(&sec_meta, opt_shared_memory ? (uint32_t)MEMORY_PAGES : NIR_NONE_U32);
    nir_push(&sec_meta, opt_shared_memory ? 1u : 0u);
  } else {
    nir_push(&sec_meta, 0);
  }

  {
    const char *sty = sp_ir_ty();
    uint32_t sty_id = nir_type_id(sty);
    bool is64 = target.ptr_size == 8;
    uint32_t nglobals = (opt_shared_memory || is64) ? 2u : 1u;
    nir_push(&sec_meta, nglobals);
    nir_push(&sec_meta, sty_id);
    nir_push(&sec_meta, 1); // mutable = true
    nir_push(&sec_meta, NIR_INIT_CONST);
    int64_t g0_val = native_link ? data_end : (int64_t)stack_top;
    if (is64) {
      nir_push(&sec_meta, NIR_CONST_I64);
      nir_push_i64(&sec_meta, g0_val);
    } else {
      nir_push(&sec_meta, NIR_CONST_I32);
      nir_push(&sec_meta, (uint32_t)(int32_t)g0_val);
    }
    if (nglobals == 2) {
      nir_push(&sec_meta, sty_id);
      nir_push(&sec_meta, opt_shared_memory ? 1u : 0u);
      nir_push(&sec_meta, NIR_INIT_CONST);
      int64_t g1_val = opt_shared_memory ? (int64_t)tls_base : (native_link ? bss_base : 0);
      if (is64) {
        nir_push(&sec_meta, NIR_CONST_I64);
        nir_push_i64(&sec_meta, g1_val);
      } else {
        nir_push(&sec_meta, NIR_CONST_I32);
        nir_push(&sec_meta, (uint32_t)(int32_t)g1_val);
      }
    }
  }

  nir_push(&sec_meta, 0);

  {
    size_t cnt_pos = sec_meta.len;
    nir_push(&sec_meta, 0);
    uint32_t ne = 0;
    for (Obj *fn = prog; fn; fn = fn->next) {
      if (!fn->is_function || (!fn->is_definition && !fn->is_alias))
        continue;
      if (fn->is_static && !fn->export_name)
        continue;
      char *name = fn->export_name ? fn->export_name : fn->name;
      nir_push(&sec_meta, nir_strtab_intern(&strtab, name));
      nir_push(&sec_meta, 0); // ExportKind::Function
      nir_push(&sec_meta, (uint32_t)fn->offset);
      ne++;
    }
    sec_meta.words[cnt_pos] = ne;
  }

  if (indirect_used) {
    nir_push(&sec_meta, 1);
    nir_push(&sec_meta, NIR_SEG_ACTIVE);
    nir_push(&sec_meta, 0);
    nir_push(&sec_meta, NIR_INIT_CONST);
    nir_push(&sec_meta, NIR_CONST_I32);
    nir_push(&sec_meta, 0);
    nir_push(&sec_meta, nfunc);
    for (uint32_t k = 0; k < nfunc; k++)
      nir_push(&sec_meta, k);
  } else {
    nir_push(&sec_meta, 0);
  }

  if (native_link) {
    size_t cnt_pos = sec_meta.len;
    nir_push(&sec_meta, 0);
    uint32_t nweak = 0;
    for (Obj *fn = prog; fn; fn = fn->next) {
      if (!fn->is_function || (!fn->is_definition && !fn->is_alias))
        continue;
      if (fn->is_static && !fn->export_name)
        continue;
      char *name = fn->export_name ? fn->export_name : fn->name;
      if (is_weak_symbol(name)) {
        nir_push(&sec_meta, nir_strtab_intern(&strtab, name));
        nweak++;
      }
    }
    sec_meta.words[cnt_pos] = nweak;
  } else {
    nir_push(&sec_meta, 0);
  }

  if (native_link) {
    nir_push(&sec_meta, (uint32_t)nfunc_c_abi_sigs);
    for (int i = 0; i < nfunc_c_abi_sigs; i++) {
      nir_push(&sec_meta, func_c_abi_sigs[i].func_idx);
      nir_push(&sec_meta, func_c_abi_sigs[i].sig_idx);
    }
  } else {
    nir_push(&sec_meta, 0);
  }

  if (native_link) {
    size_t cnt_pos = sec_meta.len;
    nir_push(&sec_meta, 0);
    uint32_t netls = 0;
    for (int i = 0; i < nextern_globals; i++) {
      if (extern_globals[i].is_tls) {
        nir_push(&sec_meta, (uint32_t)i);
        netls++;
      }
    }
    sec_meta.words[cnt_pos] = netls;
  } else {
    nir_push(&sec_meta, 0);
  }

  size_t hint_count_pos = sec_meta.len;
  nir_push(&sec_meta, 0);
  for (Obj *fn = prog; fn; fn = fn->next) {
    if (!fn->is_function || !fn->is_definition || (!fn->is_noinline && !fn->is_always_inline))
      continue;
    nir_push(&sec_meta, func_index(fn));
    nir_push(&sec_meta, fn->is_noinline ? NIR_INLINE_NEVER : NIR_INLINE_ALWAYS);
    sec_meta.words[hint_count_pos]++;
  }

  size_t cold_count_pos = sec_meta.len;
  nir_push(&sec_meta, 0);
  for (Obj *fn = prog; fn; fn = fn->next) {
    if (!fn->is_function || !fn->is_definition || !fn->is_cold)
      continue;
    nir_push(&sec_meta, func_index(fn));
    sec_meta.words[cold_count_pos]++;
  }

  // 4. ABI_INFO section.
  NirBuf sec_abi;
  nir_buf_init(&sec_abi);
  nir_push(&sec_abi, (uint32_t)nabi_structs);
  for (int i = 0; i < nabi_structs; i++) {
    AbiStructEnt *s = &abi_structs[i];
    nir_push(&sec_abi, s->size);
    nir_push(&sec_abi, s->align);
    nir_push(&sec_abi, (uint32_t)s->nfields);
    for (int j = 0; j < s->nfields; j++) {
      nir_push(&sec_abi, s->fields[j].offset);
      emit_abi_type(&sec_abi, s->fields[j].ty);
    }
  }
  nir_push(&sec_abi, (uint32_t)ncall_c_sigs);
  for (int i = 0; i < ncall_c_sigs; i++) {
    CallCSigEnt *s = &call_c_sigs[i];
    nir_push(&sec_abi, (uint32_t)s->nparams);
    for (int j = 0; j < s->nparams; j++)
      emit_abi_type(&sec_abi, s->params[j]);
    emit_abi_type(&sec_abi, s->ret);
    nir_push(&sec_abi, s->fixed_args >= 0 ? (uint32_t)s->fixed_args : NIR_NONE_U32);
  }
  nir_push(&sec_abi, (uint32_t)nextern_funcs);
  for (int i = 0; i < nextern_funcs; i++) {
    nir_push(&sec_abi, nir_strtab_intern(&strtab, extern_funcs[i].name));
    nir_push(&sec_abi, extern_funcs[i].sig);
    nir_push(&sec_abi, (extern_funcs[i].is_noreturn ? NIR_EXTERN_FUNC_NORETURN : 0u) |
                           (extern_funcs[i].is_cold ? NIR_EXTERN_FUNC_COLD : 0u));
  }
  nir_push(&sec_abi, (uint32_t)nextern_globals);
  for (int i = 0; i < nextern_globals; i++) {
    ExternGlobalEnt *eg = &extern_globals[i];
    nir_push(&sec_abi, nir_strtab_intern(&strtab, eg->name));
    nir_push(&sec_abi, nir_type_id(eg->ty));
    nir_push(&sec_abi, eg->mutable ? 1u : 0u);
    nir_push(&sec_abi, eg->size);
    nir_push(&sec_abi, eg->align);
  }

  // 5. DATA_META section.
  NirBuf sec_data_meta;
  nir_buf_init(&sec_data_meta);
  nir_push(&sec_data_meta, (uint32_t)nlabel_fixups);
  for (int i = 0; i < nlabel_fixups; i++) {
    nir_push(&sec_data_meta, label_fixups[i].segment);
    nir_push(&sec_data_meta, label_fixups[i].offset);
    nir_push(&sec_data_meta, label_fixups[i].function);
    nir_push(&sec_data_meta, label_fixups[i].label);
  }
  nir_push(&sec_data_meta, (uint32_t)ndata_relocs);
  for (int i = 0; i < ndata_relocs; i++) {
    DataRelocEnt *r = &data_relocs[i];
    nir_push_u64(&sec_data_meta, r->offset);
    if (r->kind == DREL_DATA_OFFSET) {
      nir_push(&sec_data_meta, NIR_RELOC_DATA_OFFSET);
      nir_push_u64(&sec_data_meta, r->target_val);
    } else if (r->kind == DREL_BSS_OFFSET) {
      nir_push(&sec_data_meta, NIR_RELOC_BSS_OFFSET);
      nir_push_u64(&sec_data_meta, r->target_val);
    } else if (r->kind == DREL_LOCAL_FUNC) {
      nir_push(&sec_data_meta, NIR_RELOC_LOCAL_FUNC);
      nir_push(&sec_data_meta, (uint32_t)r->target_val);
    } else {
      nir_push(&sec_data_meta, NIR_RELOC_EXTERN_SYMBOL);
      nir_push(&sec_data_meta, nir_strtab_intern(&strtab, r->extern_name));
    }
    nir_push_i64(&sec_data_meta, r->addend);
  }
  if (native_link) {
    size_t cnt_pos = sec_data_meta.len;
    nir_push(&sec_data_meta, 0);
    uint32_t ndsyms = 0;
    for (Obj *var = prog; var; var = var->next) {
      if (var->is_function || !var->is_definition || var->is_provided || var->is_gpu_shared)
        continue;
      bool in_bss = var->is_tls
                        ? !var->init_data
                        : (!var->init_data && var->offset >= bss_base);
      uint64_t off = var->is_tls
                         ? (uint64_t)var->offset
                         : (in_bss ? (uint64_t)(var->offset - bss_base) : (uint64_t)var->offset);
      uint32_t flags = 0;
      if (in_bss) flags |= NIR_DATA_SYM_IS_BSS;
      if (var->is_tls) flags |= NIR_DATA_SYM_IS_TLS;
      if (is_weak_symbol(var->name)) flags |= NIR_DATA_SYM_WEAK;
      if (var->is_static) flags |= NIR_DATA_SYM_IS_LOCAL;
      nir_push(&sec_data_meta, nir_strtab_intern(&strtab, var->name));
      nir_push_u64(&sec_data_meta, off);
      nir_push_u64(&sec_data_meta, (uint64_t)var->ty->size);
      nir_push(&sec_data_meta, flags);
      nir_push(&sec_data_meta, var->align > 0 ? (uint32_t)var->align : 0u);
      nir_push(&sec_data_meta, var->data_bind_name
                                   ? nir_strtab_intern(&strtab, var->data_bind_name)
                                   : NIR_NONE_U32);
      ndsyms++;
    }
    sec_data_meta.words[cnt_pos] = ndsyms;
  } else {
    nir_push(&sec_data_meta, 0);
  }

  // 5b. Optional GPU_META section.
  NirBuf sec_gpu_meta;
  nir_buf_init(&sec_gpu_meta);
  uint32_t ngpu_k = 0, ngpu_sv = 0;
  for (Obj *fn = prog; fn; fn = fn->next)
    if (fn->is_function && fn->is_definition && fn->is_gpu_kernel)
      ngpu_k++;
  for (Obj *var = prog; var; var = var->next)
    if (!var->is_function && var->is_definition && var->is_gpu_shared)
      ngpu_sv++;
  bool has_gpu_meta = (ngpu_k > 0 || ngpu_sv > 0);
  if (has_gpu_meta) {
    nir_push(&sec_gpu_meta, ngpu_k);
    for (Obj *fn = prog; fn; fn = fn->next) {
      if (!fn->is_function || !fn->is_definition || !fn->is_gpu_kernel)
        continue;
      const char *kname = fn->export_name ? fn->export_name : fn->name;
      nir_push(&sec_gpu_meta, (uint32_t)(fn->offset - nimports));
      nir_push(&sec_gpu_meta, nir_strtab_intern(&strtab, kname));
      nir_push(&sec_gpu_meta, fn->gpu_wg_size[0]);
      nir_push(&sec_gpu_meta, fn->gpu_wg_size[1]);
      nir_push(&sec_gpu_meta, fn->gpu_wg_size[2]);
    }
    nir_push(&sec_gpu_meta, ngpu_sv);
    for (Obj *var = prog; var; var = var->next) {
      if (var->is_function || !var->is_definition || !var->is_gpu_shared)
        continue;
      Type *et = var->ty;
      uint32_t count = 1;
      while (et->kind == TY_ARRAY) {
        count *= (uint32_t)et->array_len;
        et = et->base;
      }
      nir_push(&sec_gpu_meta, nir_strtab_intern(&strtab, var->name));
      nir_push(&sec_gpu_meta, nir_type_id(ir_ty(et)));
      nir_push(&sec_gpu_meta, count);
      nir_push(&sec_gpu_meta, var->align > 0 ? (uint32_t)var->align : (uint32_t)et->align);
    }
  }

  // 6. Encode STRTAB now that all strings are interned.
  NirBuf sec_strtab;
  nir_buf_init(&sec_strtab);
  nir_strtab_encode(&strtab, &sec_strtab);

  // 7. Assemble final .nir file: 5-word header + 7 (or 8) section entries + payloads.
  const uint32_t sec_kinds[8] = {
    NIR_SEC_STRTAB,
    NIR_SEC_MODULE_META,
    NIR_SEC_ABI_INFO,
    NIR_SEC_DATA,
    NIR_SEC_DATA_META,
    NIR_SEC_FUNC_INDEX,
    NIR_SEC_FUNC_BODIES,
    NIR_SEC_GPU_META
  };
  NirBuf *sec_bufs[8] = {
    &sec_strtab,
    &sec_meta,
    &sec_abi,
    &sec_data,
    &sec_data_meta,
    &sec_func_index,
    &sec_func_bodies,
    &sec_gpu_meta
  };
  int nsec = has_gpu_meta ? 8 : 7;

  nir_buf_clear(&m->buf);
  nir_push(&m->buf, NIR_MAGIC);
  nir_push(&m->buf, NIR_FORMAT_VERSION);
  nir_push(&m->buf, NIR_GEN_WCC);
  nir_push(&m->buf, 0); // flags
  nir_push(&m->buf, (uint32_t)nsec); // section_count

  uint32_t cursor = NIR_HEADER_WORDS + (uint32_t)nsec * NIR_SECTION_ENTRY_W;
  for (int i = 0; i < nsec; i++) {
    nir_push(&m->buf, sec_kinds[i]);
    nir_push(&m->buf, cursor);
    nir_push(&m->buf, (uint32_t)sec_bufs[i]->len);
    cursor += (uint32_t)sec_bufs[i]->len;
  }
  for (int i = 0; i < nsec; i++) {
    nir_push_words(&m->buf, sec_bufs[i]->words, sec_bufs[i]->len);
    nir_buf_free(sec_bufs[i]);
  }
  if (!has_gpu_meta)
    nir_buf_free(&sec_gpu_meta);
  nir_strtab_free(&strtab);

  // A reference to something nothing defines was given index 0 or address 0
  // above so that the rest of the program could still be checked. Say which, and
  // do not let the module out.
  if (missing.len) {
    for (int i = 0; i < missing.len; i++)
      fprintf(stderr, "njvm-cc: undefined: %s (used at %s)\n", missing.data[i],
              missing_where.data[i]);
    error("njvm-cc: %d symbol(s) are used and defined nowhere", missing.len);
  }
}
