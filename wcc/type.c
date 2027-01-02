#include "wcc.h"

Type *ty_void = &(Type){TY_VOID, 1, 1};
Type *ty_bool = &(Type){TY_BOOL, 1, 1};

Type *ty_char = &(Type){TY_CHAR, 1, 1, .is_plain_char = true};
Type *ty_schar = &(Type){TY_CHAR, 1, 1};
Type *ty_short = &(Type){TY_SHORT, 2, 2};
Type *ty_int = &(Type){TY_INT, 4, 4};
Type *ty_long = &(Type){TY_LONG, 4, 4};
Type *ty_llong = &(Type){TY_LLONG, 8, 8};
bool program_names_int128;
Type *ty_int128 = &(Type){TY_INT128, 16, 16};

Type *ty_uchar = &(Type){TY_CHAR, 1, 1, true};
Type *ty_ushort = &(Type){TY_SHORT, 2, 2, true};
Type *ty_uint = &(Type){TY_INT, 4, 4, true};
Type *ty_ulong = &(Type){TY_LONG, 4, 4, true};
Type *ty_ullong = &(Type){TY_LLONG, 8, 8, true};
Type *ty_uint128 = &(Type){TY_INT128, 16, 16, true};

Type *ty_float = &(Type){TY_FLOAT, 4, 4};
Type *ty_double = &(Type){TY_DOUBLE, 8, 8};
Type *ty_ldouble = &(Type){TY_LDOUBLE, 8, 8};

void init_types(void) {
  ty_char->is_unsigned = target.is_char_unsigned;
  ty_long->size = target.long_size;
  ty_long->align = target.long_align;
  ty_ulong->size = target.long_size;
  ty_ulong->align = target.long_align;
  ty_ldouble->size = target.ldouble_size;
  ty_ldouble->align = target.ldouble_align;
}

static Type *new_type(TypeKind kind, int size, int align) {
  Type *ty = zeroed(sizeof(Type));
  ty->kind = kind;
  ty->size = size;
  ty->align = align;
  return ty;
}

bool is_integer(Type *ty) {
  TypeKind k = ty->kind;
  return k == TY_BOOL || k == TY_CHAR || k == TY_SHORT ||
         k == TY_INT  || k == TY_LONG || k == TY_LLONG || k == TY_INT128 || k == TY_ENUM;
}

bool is_flonum(Type *ty) {
  return ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE ||
         ty->kind == TY_LDOUBLE;
}

bool is_numeric(Type *ty) {
  return is_integer(ty) || is_flonum(ty);
}

static bool is_record(Type *ty) {
  return ty->kind == TY_STRUCT || ty->kind == TY_UNION;
}

bool is_wide_long_double(Type *ty) {
  return ty->kind == TY_LDOUBLE && target.ldouble_format != LDOUBLE_BINARY64;
}

bool holds_long_double(Type *ty) {
  if (ty->kind == TY_ARRAY)
    return holds_long_double(ty->base);
  if (is_record(ty))
    for (Member *mem = ty->members; mem; mem = mem->next)
      if (holds_long_double(mem->ty))
        return true;
  return ty->kind == TY_LDOUBLE;
}

typedef enum { CLASS_NONE, CLASS_INTEGER, CLASS_SSE, CLASS_X87, CLASS_MEMORY } SysvClass;

typedef struct {
  SysvClass eightbyte[2];
} SysvClasses;

static SysvClass merge_classes(SysvClass a, SysvClass b) {
  if (a == b || b == CLASS_NONE)
    return a;
  if (a == CLASS_NONE)
    return b;
  if (a != CLASS_MEMORY && b != CLASS_MEMORY && (a == CLASS_INTEGER || b == CLASS_INTEGER))
    return CLASS_INTEGER;
  return CLASS_MEMORY;
}

static SysvClasses merge_eightbytes(SysvClasses a, SysvClasses b) {
  for (int i = 0; i < 2; i++)
    a.eightbyte[i] = merge_classes(a.eightbyte[i], b.eightbyte[i]);
  return a;
}

static SysvClasses classify_bytes(SysvClass class, int first, int size) {
  SysvClasses classes = {{CLASS_NONE, CLASS_NONE}};
  for (int i = first / 8; i <= (first + size - 1) / 8 && i < 2; i++)
    classes.eightbyte[i] = class;
  return classes;
}

static SysvClasses classify_sysv(Type *ty, int offset) {
  SysvClasses classes = {{CLASS_NONE, CLASS_NONE}};
  if (ty->kind == TY_ARRAY) {
    for (int i = 0; i < ty->array_len; i++)
      classes = merge_eightbytes(classes, classify_sysv(ty->base, offset + i * ty->base->size));
    return classes;
  }
  if (!is_record(ty)) {
    SysvClass class = ty->kind == TY_LDOUBLE ? CLASS_X87 : is_flonum(ty) ? CLASS_SSE : CLASS_INTEGER;
    return classify_bytes(offset % ty->size ? CLASS_MEMORY : class, offset, ty->size);
  }
  for (Member *mem = ty->members; mem; mem = mem->next) {
    if (mem->is_bitfield && !mem->name)
      continue;
    int at = offset + mem->offset;
    classes = merge_eightbytes(classes, mem->is_bitfield
                                            ? classify_bytes(CLASS_INTEGER, at + mem->bit_offset / 8,
                                                             (mem->bit_offset % 8 + mem->bit_width + 7) / 8)
                                            : classify_sysv(mem->ty, at));
  }
  bool second_half_alone = classes.eightbyte[1] == CLASS_X87 && classes.eightbyte[0] != CLASS_X87;
  if (second_half_alone || classes.eightbyte[0] == CLASS_MEMORY || classes.eightbyte[1] == CLASS_MEMORY)
    return (SysvClasses){{CLASS_MEMORY, CLASS_MEMORY}};
  return classes;
}

static bool is_sysv_pair_of(SysvClass class, Type *ty) {
  if (target.ldouble_format != LDOUBLE_X87 || ty->size != 16 || ty->kind == TY_INT128 || ty->kind == TY_ARRAY)
    return false;
  SysvClasses classes = classify_sysv(ty, 0);
  return classes.eightbyte[0] == class && classes.eightbyte[1] == class;
}

bool returns_on_x87_stack(Type *ty) {
  return is_sysv_pair_of(CLASS_X87, ty);
}

bool is_integer_pair(Type *ty) {
  return is_sysv_pair_of(CLASS_INTEGER, ty);
}

static bool is_sysv_register_record(Type *ty) {
  if (target.ldouble_format != LDOUBLE_X87 || !is_record(ty) || ty->size <= 0 || ty->size > 16)
    return false;
  SysvClass first = classify_sysv(ty, 0).eightbyte[0];
  return first == CLASS_INTEGER || first == CLASS_SSE;
}

static Type *homogeneous_element(Type *ty) {
  if (ty->kind == TY_ARRAY)
    return homogeneous_element(ty->base);
  if (!is_record(ty))
    return is_flonum(ty) ? ty : NULL;
  Type *common = NULL;
  for (Member *mem = ty->members; mem; mem = mem->next) {
    Type *element = mem->is_bitfield ? NULL : homogeneous_element(mem->ty);
    if (!element || (common && common->kind != element->kind))
      return NULL;
    common = element;
  }
  return common;
}

static VaClass aapcs64_va_class(Type *ty) {
  enum { MAX_HOMOGENEOUS_ELEMENTS = 4 };
  Type *element = homogeneous_element(ty);
  if (element && ty->size <= MAX_HOMOGENEOUS_ELEMENTS * element->size)
    return is_record(ty) && element->kind != TY_LDOUBLE ? VA_GATHERED : VA_FLOATING;
  return is_record(ty) && ty->size > 16 ? VA_BY_REFERENCE : VA_GENERAL;
}

VaClass va_class(Type *ty) {
  if (target.kind == TGT_LINUX_ARM64)
    return aapcs64_va_class(ty);
  if (is_integer(ty) || ty->kind == TY_PTR)
    return VA_GENERAL;
  if (is_flonum(ty) && !is_wide_long_double(ty))
    return VA_FLOATING;
  return is_sysv_register_record(ty) ? VA_GATHERED : VA_IN_MEMORY;
}

int va_register_layout(Type *ty) {
  if (va_class(ty) != VA_GATHERED)
    return 0;
  if (target.kind == TGT_LINUX_ARM64)
    return homogeneous_element(ty)->size;
  SysvClasses classes = classify_sysv(ty, 0);
  return classes.eightbyte[0] | classes.eightbyte[1] << 2;
}

static void write_word(char *buf, uint64_t word) {
  for (int i = 0; i < 8; i++)
    buf[i] = word >> (8 * i);
}

void write_long_double(char *buf, double value) {
  enum { FRACTION_BITS = 52, MAX_EXPONENT = 0x7ff, REBIAS = 16383 - 1023, WIDE_MAX_EXPONENT = 0x7fff };
  uint64_t bits;
  memcpy(&bits, &value, sizeof bits);
  if (target.ldouble_format == LDOUBLE_BINARY64) {
    write_word(buf, bits);
    return;
  }

  uint64_t hidden_bit = 1ULL << FRACTION_BITS;
  uint64_t sign = bits >> 63;
  uint64_t fraction = bits & (hidden_bit - 1);
  int exponent = bits >> FRACTION_BITS & MAX_EXPONENT;
  bool is_zero = !exponent && !fraction;
  if (!exponent && !is_zero) {
    for (exponent = 1; !(fraction & hidden_bit); exponent--)
      fraction <<= 1;
    fraction -= hidden_bit;
  }
  uint64_t wide_exponent = is_zero ? 0 : exponent == MAX_EXPONENT ? WIDE_MAX_EXPONENT : exponent + REBIAS;

  if (target.ldouble_format == LDOUBLE_X87) {
    write_word(buf, is_zero ? 0 : 1ULL << 63 | fraction << 11);
    write_word(buf + 8, sign << 15 | wide_exponent);
  } else {
    write_word(buf, fraction << 60);
    write_word(buf + 8, sign << 63 | wide_exponent << 48 | fraction >> 4);
  }
}

static bool same_qualifiers(Type *t1, Type *t2) {
  return t1->is_const == t2->is_const && t1->is_volatile == t2->is_volatile &&
         t1->is_atomic == t2->is_atomic;
}

static bool is_enum_with_int(Type *t1, Type *t2) {
  return (t1->kind == TY_ENUM && t2->kind == TY_INT) ||
         (t1->kind == TY_INT && t2->kind == TY_ENUM);
}

bool is_compatible(Type *t1, Type *t2) {
  if (t1 == t2)
    return true;

  if (t1->origin)
    return is_compatible(t1->origin, t2);

  if (t2->origin)
    return is_compatible(t1, t2->origin);

  if (is_enum_with_int(t1, t2))
    return t1->is_unsigned == t2->is_unsigned;

  if (t1->kind != t2->kind)
    return false;

  switch (t1->kind) {
  case TY_CHAR:
    return t1->is_plain_char == t2->is_plain_char && t1->is_unsigned == t2->is_unsigned;
  case TY_SHORT:
  case TY_INT:
  case TY_LONG:
  case TY_LLONG:
  case TY_INT128:
    return t1->is_unsigned == t2->is_unsigned;
  case TY_FLOAT:
  case TY_DOUBLE:
  case TY_LDOUBLE:
    return true;
  case TY_PTR:
    return same_qualifiers(t1->base, t2->base) && is_compatible(t1->base, t2->base);
  case TY_FUNC: {
    if (!is_compatible(t1->return_ty, t2->return_ty))
      return false;
    if (t1->is_oldstyle || t2->is_oldstyle)
      return true;
    if (t1->is_variadic != t2->is_variadic)
      return false;

    Type *p1 = t1->params;
    Type *p2 = t2->params;
    for (; p1 && p2; p1 = p1->next, p2 = p2->next)
      if (!is_compatible(p1, p2))
        return false;
    return p1 == NULL && p2 == NULL;
  }
  case TY_ARRAY:
    if (!same_qualifiers(t1->base, t2->base) || !is_compatible(t1->base, t2->base))
      return false;
    return t1->array_len < 0 || t2->array_len < 0 || t1->array_len == t2->array_len;
  }
  return false;
}

Type *copy_type(Type *ty) {
  Type *ret = zeroed(sizeof(Type));
  *ret = *ty;
  ret->origin = ty;
  ret->incomplete_copies = NULL;
  if ((ty->kind == TY_STRUCT || ty->kind == TY_UNION) && ty->size < 0) {
    ret->next_copy = ty->incomplete_copies;
    ty->incomplete_copies = ret;
  }
  return ret;
}

static bool is_darwin(void) {
  return target.kind == TGT_DARWIN_ARM64 || target.kind == TGT_DARWIN_X86_64 ||
         target.kind == TGT_IOS_ARM64;
}

static bool is_linux(void) {
  return target.kind == TGT_LINUX_ARM64 || target.kind == TGT_LINUX_X86_64;
}

static int power_of_two_at_least(int size) {
  int power = 1;
  while (power < size)
    power *= 2;
  return power;
}

static void lay_out_atomic(Type *ty) {
  if (ty->size < 0 || ty->size > 16)
    return;
  int width = power_of_two_at_least(ty->size);
  if (is_darwin())
    ty->size = ty->align = width;
  else if (is_linux() && ty->size == width)
    ty->align = MAX(ty->align, width);
}

Type *atomic_type(Type *ty) {
  if (ty->is_atomic)
    return ty;
  Type *atomic = copy_type(ty);
  atomic->is_atomic = true;
  lay_out_atomic(atomic);
  return atomic;
}

Type *without_atomic(Type *ty) {
  while (ty->is_atomic && ty->origin)
    ty = ty->origin;
  if (!ty->is_atomic)
    return ty;
  Type *value = copy_type(ty);
  value->is_atomic = false;
  return value;
}

AtomicAccess atomic_access(Type *object) {
  int size = object->size;
  bool is_word = size == 1 || size == 2 || size == 4 || size == 8;
  bool is_whole = object->kind == TY_STRUCT || object->kind == TY_UNION || object->kind == TY_INT128;
  if (object->kind == TY_LDOUBLE && !is_word)
    return ATOMIC_UNSUPPORTED;
  if (native_link && is_linux())
    return is_word ? ATOMIC_WORD : ATOMIC_LIBRARY;
  if (native_link && target.kind == TGT_DARWIN_ARM64) {
    if (object->align < size)
      return ATOMIC_LIBRARY;
    return is_word ? ATOMIC_WORD : size == 16 ? ATOMIC_PAIR : ATOMIC_LIBRARY;
  }
  return is_word && !is_whole ? ATOMIC_WORD : ATOMIC_UNSUPPORTED;
}

void complete_copies(Type *ty) {
  for (Type *copy = ty->incomplete_copies; copy; copy = copy->next_copy) {
    copy->kind = ty->kind;
    copy->size = ty->size;
    copy->align = ty->align;
    copy->member_align = ty->member_align;
    copy->struct_align = ty->struct_align;
    copy->members = ty->members;
    copy->is_flexible = ty->is_flexible;
    copy->is_packed = ty->is_packed;
    if (copy->is_atomic && !ty->is_atomic)
      lay_out_atomic(copy);
    complete_copies(copy);
  }
  ty->incomplete_copies = NULL;
}

Type *qualify(Type *ty, bool is_const, bool is_volatile) {
  if ((ty->is_const || !is_const) && (ty->is_volatile || !is_volatile))
    return ty;
  Type *qualified = copy_type(ty);
  qualified->is_const |= is_const;
  qualified->is_volatile |= is_volatile;
  if (ty->kind == TY_ARRAY || ty->kind == TY_VLA)
    qualified->base = qualify(ty->base, is_const, is_volatile);
  return qualified;
}

Type *pointer_to(Type *base) {
  Type *ty = new_type(TY_PTR, target.ptr_size, target.ptr_align);
  ty->base = base;
  ty->is_unsigned = true;
  return ty;
}

Type *func_type(Type *return_ty) {
  // The C spec disallows sizeof(<function type>), but
  // GCC allows that and the expression is evaluated to 1.
  Type *ty = new_type(TY_FUNC, 1, 1);
  ty->return_ty = return_ty;
  return ty;
}

Type *array_of(Type *base, int len) {
  Type *ty = new_type(TY_ARRAY, base->size * len, base->align);
  ty->base = base;
  ty->array_len = len;
  return ty;
}

Type *vla_of(Type *base, Node *len) {
  Type *ty = new_type(TY_VLA, target.ptr_size, target.ptr_align);
  ty->base = base;
  ty->vla_len = len;
  return ty;
}

Type *enum_type(void) {
  return new_type(TY_ENUM, 4, 4);
}

Type *struct_type(void) {
  return new_type(TY_STRUCT, 0, 1);
}

static Type *get_common_type(Type *ty1, Type *ty2) {
  if (ty1->base)
    return pointer_to(ty1->base);

  if (ty1->kind == TY_FUNC)
    return pointer_to(ty1);
  if (ty2->kind == TY_FUNC)
    return pointer_to(ty2);

  if (ty1->kind == TY_LDOUBLE || ty2->kind == TY_LDOUBLE)
    return ty_ldouble;
  if (ty1->kind == TY_DOUBLE || ty2->kind == TY_DOUBLE)
    return ty_double;
  if (ty1->kind == TY_FLOAT || ty2->kind == TY_FLOAT)
    return ty_float;

  if (ty1->size < 4)
    ty1 = ty_int;
  if (ty2->size < 4)
    ty2 = ty_int;

  if (ty1->size != ty2->size)
    return (ty1->size < ty2->size) ? ty2 : ty1;

  // Same size: pick the type with higher integer conversion rank
  // (int/enum < long < long long), and make it unsigned if either is unsigned.
  if (ty1->kind == TY_INT128 || ty2->kind == TY_INT128)
    return (ty1->is_unsigned || ty2->is_unsigned) ? ty_uint128 : ty_int128;
  int r1 = ty1->kind == TY_LLONG ? 2 : (ty1->kind == TY_LONG ? 1 : 0);
  int r2 = ty2->kind == TY_LLONG ? 2 : (ty2->kind == TY_LONG ? 1 : 0);
  int r = r1 > r2 ? r1 : r2;
  bool u = ty1->is_unsigned || ty2->is_unsigned;
  if (r == 2)
    return u ? ty_ullong : ty_llong;
  if (r == 1)
    return u ? ty_ulong : ty_long;
  return u ? ty_uint : ty_int;
}

static Member *source_bitfield(Node *node) {
  switch (node->kind) {
  case ND_MEMBER:
    return node->member->is_bitfield ? node->member : NULL;
  case ND_ASSIGN:
    return source_bitfield(node->lhs);
  case ND_COMMA:
    return source_bitfield(node->rhs);
  }
  return NULL;
}

static Node *promote_bitfield(Node *node) {
  Member *field = source_bitfield(node);
  if (!field || field->bit_width > 32)
    return node;
  bool stays_unsigned = field->bit_width == 32 && field->ty->is_unsigned;
  return new_cast(node, stays_unsigned ? ty_uint : ty_int);
}

Node *promote_integer(Node *node) {
  Node *promoted = promote_bitfield(node);
  return new_cast(promoted, get_common_type(ty_int, promoted->ty));
}

// For many binary operators, we implicitly promote operands so that
// both operands have the same type. Any integral type smaller than
// int is always promoted to int. If the type of one operand is larger
// than the other's (e.g. "long" vs. "int"), the smaller operand will
// be promoted to match with the other.
//
// This operation is called the "usual arithmetic conversion".
static void usual_arith_conv(Node **lhs, Node **rhs) {
  *lhs = promote_bitfield(*lhs);
  *rhs = promote_bitfield(*rhs);
  Type *ty = get_common_type((*lhs)->ty, (*rhs)->ty);
  *lhs = new_cast(*lhs, ty);
  *rhs = new_cast(*rhs, ty);
}

static bool is_null_pointer_constant(Node *node) {
  if (node->kind == ND_CAST && node->ty->kind == TY_PTR && node->ty->base->kind == TY_VOID)
    node = node->lhs;
  while (node->kind == ND_CAST && is_integer(node->ty))
    node = node->lhs;
  return node->kind == ND_NUM && is_integer(node->ty) && node->val == 0;
}

static Type *decayed(Type *ty) {
  if (ty->kind == TY_FUNC)
    return pointer_to(ty);
  return ty->base ? pointer_to(ty->base) : ty;
}

static Type *conditional_pointer_type(Node *then, Node *els) {
  Type *t1 = decayed(then->ty);
  Type *t2 = decayed(els->ty);
  if (!t1->base || (t2->base && is_null_pointer_constant(then)))
    return t2;
  if (!t2->base || is_null_pointer_constant(els))
    return t1;
  Type *chosen = t2->base->kind == TY_VOID ? t2 : t1;
  return pointer_to(qualify(chosen->base, t1->base->is_const || t2->base->is_const,
                            t1->base->is_volatile || t2->base->is_volatile));
}

static bool is_aggregate(Type *ty) {
  return ty->kind == TY_STRUCT || ty->kind == TY_UNION;
}

void require_assignable(Type *to, Node *from) {
  if ((is_aggregate(to) || is_aggregate(from->ty)) && !is_compatible(to, from->ty))
    error_tok(from->tok, "incompatible types");
}

static void require_operand(Node *node, Node *operand, bool (*accepts)(Type *)) {
  if (!accepts(operand->ty))
    error_tok(node->tok, "invalid operands");
}

static Type *atomic_value_type(Node *object) {
  if (object->ty->kind != TY_PTR)
    error_tok(object->tok, "pointer expected");
  return without_atomic(object->ty->base);
}

static Node *atomic_operand(Node *value, Node *object) {
  Type *ty = atomic_value_type(object);
  return ty->kind == TY_STRUCT || ty->kind == TY_UNION ? value : new_cast(value, ty);
}

static Node *last_statement(Node *stmt_expr) {
  Node *stmt = stmt_expr->body;
  while (stmt->next)
    stmt = stmt->next;
  return stmt;
}

void add_type(Node *node) {
  if (!node || node->ty)
    return;

  add_type(node->lhs);
  add_type(node->rhs);
  add_type(node->cond);
  add_type(node->then);
  add_type(node->els);
  add_type(node->init);
  add_type(node->inc);

  for (Node *n = node->body; n; n = n->next)
    add_type(n);
  for (Node *n = node->args; n; n = n->next)
    add_type(n);

  switch (node->kind) {
  case ND_NUM:
    node->ty = ty_int;
    return;
  case ND_MUL:
  case ND_DIV:
    require_operand(node, node->lhs, is_numeric);
    require_operand(node, node->rhs, is_numeric);
    usual_arith_conv(&node->lhs, &node->rhs);
    node->ty = node->lhs->ty;
    return;
  case ND_MOD:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
    require_operand(node, node->lhs, is_integer);
    require_operand(node, node->rhs, is_integer);
    usual_arith_conv(&node->lhs, &node->rhs);
    node->ty = node->lhs->ty;
    return;
  case ND_ADD:
  case ND_SUB:
    usual_arith_conv(&node->lhs, &node->rhs);
    node->ty = node->lhs->ty;
    return;
  case ND_NEG:
    require_operand(node, node->lhs, is_numeric);
    node->lhs = promote_integer(node->lhs);
    node->ty = node->lhs->ty;
    return;
  case ND_ASSIGN:
    if (node->lhs->ty->kind == TY_ARRAY)
      error_tok(node->lhs->tok, "not an lvalue");
    require_assignable(node->lhs->ty, node->rhs);
    if (!is_aggregate(node->lhs->ty))
      node->rhs = new_cast(node->rhs, node->lhs->ty);
    node->ty = node->lhs->ty;
    return;
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
    usual_arith_conv(&node->lhs, &node->rhs);
    node->ty = ty_int;
    return;
  case ND_FUNCALL:
    node->ty = node->func_ty->return_ty;
    return;
  case ND_NOT:
  case ND_LOGOR:
  case ND_LOGAND:
    node->ty = ty_int;
    return;
  case ND_SHL:
  case ND_SHR:
    require_operand(node, node->lhs, is_integer);
    require_operand(node, node->rhs, is_integer);
    node->lhs = promote_integer(node->lhs);
    node->ty = node->lhs->ty;
    return;
  case ND_BITNOT:
    require_operand(node, node->lhs, is_integer);
    node->lhs = promote_integer(node->lhs);
    node->ty = node->lhs->ty;
    return;
  case ND_VAR:
  case ND_VLA_PTR:
    node->ty = node->var->ty;
    return;
  case ND_COND:
    if (node->then->ty->kind == TY_VOID || node->els->ty->kind == TY_VOID) {
      node->ty = ty_void;
    } else if (node->then->ty->kind == TY_STRUCT || node->then->ty->kind == TY_UNION) {
      node->ty = node->then->ty;
    } else if (decayed(node->then->ty)->base || decayed(node->els->ty)->base) {
      node->ty = conditional_pointer_type(node->then, node->els);
      node->then = new_cast(node->then, node->ty);
      node->els = new_cast(node->els, node->ty);
    } else {
      usual_arith_conv(&node->then, &node->els);
      node->ty = node->then->ty;
    }
    return;
  case ND_COMMA:
    node->ty = node->rhs->ty;
    return;
  case ND_MEMBER:
    node->ty = qualify(node->member->ty, node->lhs->ty->is_const, node->lhs->ty->is_volatile);
    return;
  case ND_ADDR:
    node->ty = pointer_to(node->lhs->ty);
    return;
  case ND_DEREF:
    if (!node->lhs->ty->base)
      error_tok(node->tok, "invalid pointer dereference");
    if (node->lhs->ty->base->kind == TY_VOID)
      error_tok(node->tok, "dereferencing a void pointer");

    node->ty = node->lhs->ty->base;
    return;
  case ND_STMT_EXPR:
    node->ty = last_statement(node)->lhs->ty;
    return;
  case ND_LABEL_VAL:
    node->ty = pointer_to(ty_void);
    return;
  case ND_CAS:
    add_type(node->cas_addr);
    add_type(node->cas_old);
    add_type(node->cas_new);
    node->ty = ty_bool;

    if (node->cas_addr->ty->kind != TY_PTR)
      error_tok(node->cas_addr->tok, "pointer expected");
    if (node->cas_old->ty->kind != TY_PTR)
      error_tok(node->cas_old->tok, "pointer expected");
    node->cas_new = atomic_operand(node->cas_new, node->cas_addr);
    return;
  case ND_ATOMIC_LOAD:
    node->ty = atomic_value_type(node->lhs);
    return;
  case ND_ATOMIC_STORE:
    node->rhs = atomic_operand(node->rhs, node->lhs);
    node->ty = ty_void;
    return;
  case ND_EXCH:
    node->rhs = atomic_operand(node->rhs, node->lhs);
    node->ty = atomic_value_type(node->lhs);
    return;
  case ND_TRAP:
    node->ty = ty_void;
    return;
  case ND_CLZ:
  case ND_CTZ:
  case ND_POPCOUNT:
    if (!is_integer(node->lhs->ty))
      error_tok(node->tok, "an integer operand is required");
    node->ty = ty_int;
    return;
  case ND_FABS:
    if (!is_flonum(node->lhs->ty))
      error_tok(node->tok, "a floating-point operand is required");
    node->ty = node->lhs->ty;
    return;
  case ND_ISNAN:
    if (!is_flonum(node->lhs->ty))
      error_tok(node->tok, "a floating-point operand is required");
    node->ty = ty_int;
    return;
  case ND_TLS:
    // The base is an address; the other two are sizes.
    node->ty = node->fclass == TLS_BASE ? pointer_to(ty_void) : ty_ulong;
    return;
  case ND_GPU_BUILTIN:
    node->ty = ty_uint;
    return;
  case ND_GPU_BARRIER:
    node->ty = ty_void;
    return;
  case ND_FLOAT_TEST:
    if (!is_flonum(node->lhs->ty))
      error_tok(node->tok, "a floating-point operand is required");
    node->ty = ty_int;
    return;
  // The two-operand tests compare, so they convert like any other comparison.
  case ND_FLOAT_CMP:
    if (!is_flonum(node->lhs->ty) || !is_flonum(node->rhs->ty))
      error_tok(node->tok, "a floating-point operand is required");
    usual_arith_conv(&node->lhs, &node->rhs);
    node->ty = ty_int;
    return;
  // A result pointer, then two values of one integer type. The builtins take
  // any integer width, but not a pointer and not a float.
  case ND_OVERFLOW: {
    add_type(node->cas_addr);
    add_type(node->lhs);
    add_type(node->rhs);
    if (!is_integer(node->lhs->ty) || !is_integer(node->rhs->ty))
      error_tok(node->tok, "integer operands are required");
    if (node->cas_addr->ty->kind != TY_PTR ||
        !is_integer(node->cas_addr->ty->base))
      error_tok(node->tok, "a pointer to an integer is required");
    node->ty = ty_int;
    return;
  }
  case ND_ATOMIC_CAS:
  case ND_ATOMIC_CAS_BOOL: {
    Type *value = atomic_value_type(node->lhs);
    node->rhs = atomic_operand(node->rhs, node->lhs);
    node->cond = atomic_operand(node->cond, node->lhs);
    node->ty = node->kind == ND_ATOMIC_CAS ? value : ty_int;
    return;
  }
  case ND_ATOMIC_RMW: {
    Type *value = atomic_value_type(node->lhs);
    if (!strcmp(node->atomic_op, "Xchg"))
      node->rhs = atomic_operand(node->rhs, node->lhs);
    else if (is_integer(value) && value->kind != TY_BOOL)
      node->rhs = new_cast(node->rhs, value);
    else if (value->kind == TY_PTR)
      node->rhs = new_cast(node->rhs, ty_llong);
    else
      error_tok(node->tok, "an atomic read-modify-write needs an integer or a pointer");
    node->ty = value;
    return;
  }
  case ND_BSWAP:
    node->ty = node->lhs->ty;
    return;
  case ND_ATOMIC_WAIT:
    add_type(node->lhs);
    add_type(node->rhs);
    add_type(node->cond);
    if (node->lhs->ty->kind != TY_PTR)
      error_tok(node->lhs->tok, "pointer expected");
    node->ty = ty_int;
    return;
  case ND_ATOMIC_NOTIFY:
    add_type(node->lhs);
    add_type(node->rhs);
    if (node->lhs->ty->kind != TY_PTR)
      error_tok(node->lhs->tok, "pointer expected");
    node->ty = ty_int;
    return;
  case ND_ATOMIC_FENCE:
    node->ty = ty_void;
    return;
  case ND_SETJMP:
    add_type(node->lhs);
    if (node->lhs->ty->kind != TY_PTR && node->lhs->ty->kind != TY_ARRAY)
      error_tok(node->lhs->tok, "pointer expected");
    node->ty = ty_int;
    return;
  case ND_LONGJMP:
    add_type(node->lhs);
    add_type(node->rhs);
    if (node->lhs->ty->kind != TY_PTR && node->lhs->ty->kind != TY_ARRAY)
      error_tok(node->lhs->tok, "pointer expected");
    node->ty = ty_void;
    return;
  case ND_MEMORY_SIZE:
    // memory.size yields an i32 page count, and C multiplies it by a page size,
    // so it is carried as the eight-byte long this frontend uses for size_t.
    node->ty = ty_long;
    return;
  case ND_MEMORY_GROW:
    add_type(node->lhs);
    if (!is_integer(node->lhs->ty))
      error_tok(node->lhs->tok, "an integer page count is required");
    node->ty = ty_long;
    return;
  case ND_MEMCPY:
  case ND_MEMSET:
    if (node->lhs->ty->kind != TY_PTR && node->lhs->ty->kind != TY_ARRAY)
      error_tok(node->lhs->tok, "pointer expected");
    if (node->kind == ND_MEMCPY &&
        node->rhs->ty->kind != TY_PTR && node->rhs->ty->kind != TY_ARRAY)
      error_tok(node->rhs->tok, "pointer expected");
    if (!is_integer(node->cond->ty))
      error_tok(node->cond->tok, "an integer length is required");
    // C's memcpy and memset return the destination, and so does this.
    node->ty = pointer_to(ty_void);
    return;
  }
}
