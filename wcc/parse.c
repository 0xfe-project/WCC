// This file contains a recursive descent parser for C.
//
// Most functions in this file are named after the symbols they are
// supposed to read from an input token list. For example, stmt() is
// responsible for reading a statement from a token list. The function
// then construct an AST node representing a statement.
//
// Each function conceptually returns two values, an AST node and
// remaining part of the input tokens. Since C doesn't support
// multiple return values, the remaining tokens are returned to the
// caller via a pointer argument.
//
// Input tokens are represented by a linked list. Unlike many recursive
// descent parsers, we don't have the notion of the "input token stream".
// Most parsing functions don't change the global state of the parser.
// So it is very easy to lookahead arbitrary number of tokens in this
// parser.

#include "wcc.h"
#include <math.h>

typedef struct {
  Obj *var;
  Type *type_def;
  Type *enum_ty;
  int enum_val;
} VarScope;

typedef struct Scope Scope;
struct Scope {
  Scope *next;

  // C has two block scopes; one is for variables/typedefs and
  // the other is for struct/union/enum tags.
  HashMap vars;
  HashMap tags;
};

typedef struct {
  bool is_typedef;
  bool is_static;
  bool is_extern;
  bool is_inline;
  bool is_tls;
  int align;
  // Attributes on a function declaration: the wasi import pair, and the name the
  // function is exported under.
  char *import_module;
  char *import_name;
  char *export_name;
  // The name this declaration is another name for (GCC's alias attribute).
  char *alias_target;
  char *asm_label;
  bool is_used;
  bool is_weak;
  bool is_noinline;
  bool is_always_inline;
  bool is_cold;
  bool is_noreturn;
  bool is_musttail;
  bool is_statement;
  bool is_gpu_kernel;
  uint32_t gpu_wg_size[3];
  bool is_gpu_shared;
} VarAttr;

// This struct represents a variable initializer. Since initializers
// can be nested (e.g. `int x[2][2] = {{1, 2}, {3, 4}}`), this struct
// is a tree data structure.
//
// `has_list` says this part of the initializer was written as a list rather than
// as one expression: a braced list, or a string literal filling a char array.
// Only a list can leave elements unspecified, so it is the only case where
// zeroing the object first decides what anything holds; see lvar_initializer.
typedef struct Initializer Initializer;
struct Initializer {
  Initializer *next;
  Type *ty;
  Token *tok;
  bool is_flexible;

  // If it's not an aggregate type and has an initializer,
  // `expr` has an initialization expression.
  Node *expr;

  // If it's an initializer for an aggregate type (e.g. array or struct),
  // `children` has initializers for its children.
  Initializer **children;

  // Only one member can be initialized for a union.
  // `mem` is used to clarify which member is initialized.
  Member *mem;

  // Written as a list: a braced one, or a string filling a char array.
  bool has_list;
  bool is_written;
};

typedef struct InitDesg InitDesg;
struct InitDesg {
  InitDesg *next;
  int idx;
  Member *member;
  Obj *var;
};

static Obj *locals;

static Obj *globals;

static Scope *scope = &(Scope){};

// The translation unit being parsed, and the number the next Obj gets.
static int cur_tu;

static bool in_static_initializer;

static Obj *current_fn;

// Set by eval2 when the constant it evaluated names a computed-goto label:
// what that word holds is a label number, not the address of an object, and
// only the lowering pass can say which number (see DataLabelFixup).
static bool eval_gave_label;

static Node *gotos;
static Node *labels;

static char *brk_label;
static char *cont_label;

static Node *current_switch;

static Obj *builtin_alloca;

static bool is_typename(Token *tok);
static Token *declaration_suffix(Token *tok, Type *ty, VarAttr *attr);
static Token *attribute_list(Token *tok, Type *ty, VarAttr *attr);
static void static_assert_decl(Token **rest, Token *tok);
static bool decl_prefix(Token **rest, Token *tok, VarAttr *attr);
static Type *builtin_va_list_type(void);
static Type *declspec(Token **rest, Token *tok, VarAttr *attr);
static Type *typename(Token **rest, Token *tok);
static Type *enum_specifier(Token **rest, Token *tok);
static Type *typeof_specifier(Token **rest, Token *tok);
static bool is_typeof_kw(Token *tok);
static Type *type_suffix(Token **rest, Token *tok, Type *ty);
static Type *declarator(Token **rest, Token *tok, Type *ty);
static Node *declaration(Token **rest, Token *tok, Type *basety, VarAttr *attr);
static void array_initializer2(Token **rest, Token *tok, Initializer *init, int i);
static void struct_initializer2(Token **rest, Token *tok, Initializer *init, Member *mem, bool follows_designator);
static void initializer2(Token **rest, Token *tok, Initializer *init);
static Initializer *initializer(Token **rest, Token *tok, Type *ty, Type **new_ty);
static Node *lvar_initializer(Token **rest, Token *tok, Obj *var);
static void gvar_initializer(Token **rest, Token *tok, Obj *var);
static Node *compound_stmt(Token **rest, Token *tok);
static Node *stmt(Token **rest, Token *tok);
static Node *expr_stmt(Token **rest, Token *tok);
static Node *expr(Token **rest, Token *tok);
static int64_t eval(Node *node);
static int64_t eval2(Node *node, char ***label);
static int64_t wrap_to_type(uint64_t val, Type *ty);
static int64_t eval_rval(Node *node, char ***label);
static bool is_const_expr(Node *node);
static Node *assign(Token **rest, Token *tok);
static Node *logor(Token **rest, Token *tok);
static double eval_double(Node *node);
static Node *conditional(Token **rest, Token *tok);
static Node *logand(Token **rest, Token *tok);
static Node *bitor(Token **rest, Token *tok);
static Node *bitxor(Token **rest, Token *tok);
static Node *bitand(Token **rest, Token *tok);
static Node *equality(Token **rest, Token *tok);
static Node *relational(Token **rest, Token *tok);
static Node *shift(Token **rest, Token *tok);
static Node *add(Token **rest, Token *tok);
static Node *new_add(Node *lhs, Node *rhs, Token *tok);
static Node *new_sub(Node *lhs, Node *rhs, Token *tok);
static Node *mul(Token **rest, Token *tok);
static Node *cast(Token **rest, Token *tok);
static Member *get_struct_member(Type *ty, Token *tok);
static Type *struct_union_decl(Token **rest, Token *tok, TypeKind kind);
static Node *postfix(Token **rest, Token *tok);
static Node *funcall(Token **rest, Token *tok, Node *node);
static Obj *find_global(char *name);
static Node *unary(Token **rest, Token *tok);
static Node *primary(Token **rest, Token *tok);
static Token *parse_typedef(Token *tok, Type *basety, VarAttr *shared_attr, Node **cur);
static bool is_function(Token *tok, Type *basety);
static Token *function(Token *tok, Type *basety, VarAttr *attr, bool *has_body);
static Token *external_declarators(Token *tok, Type *basety, VarAttr *attr);
static Token *global_variable(Token *tok, Type *basety, VarAttr *attr);

static int align_down(int n, int align) {
  return align_to(n - align + 1, align);
}

static FrameRegion outside_functions;
static FrameRegion *region = &outside_functions;
static FrameRegion **next_region = &outside_functions.next;

static void enter_region(void) {
  if (!native_link)
    return;
  FrameRegion *r = zeroed(sizeof(FrameRegion));
  r->parent = region;
  *next_region = r;
  next_region = &r->next;
  region = r;
}

static void leave_region(bool joins_parent) {
  if (!native_link)
    return;
  region->joins_parent = joins_parent;
  region = region->parent;
}

// The value of a statement expression is read after its block has ended, so one
// that is a place keeps its block's variables with the block around it.
static bool value_is_a_place(Node *body) {
  while (body && body->next)
    body = body->next;
  if (!body || body->kind != ND_EXPR_STMT)
    return false;
  add_type(body->lhs);
  switch (body->lhs->ty->kind) {
  case TY_STRUCT:
  case TY_UNION:
  case TY_ARRAY:
  case TY_VLA:
  case TY_INT128:
    return true;
  default:
    return false;
  }
}

static void enter_scope(void) {
  Scope *sc = zeroed(sizeof(Scope));
  sc->next = scope;
  scope = sc;
}

static void enter_param_scope(Type *fn_ty) {
  enter_scope();
  if (fn_ty->param_scope) {
    scope->vars = fn_ty->param_scope->vars;
    scope->tags = fn_ty->param_scope->tags;
  }
}

static void leave_scope(void) {
  scope = scope->next;
}

static VarScope *find_var(Token *tok) {
  uint64_t hash = hashmap_hash(tok->loc, tok->len);
  for (Scope *sc = scope; sc; sc = sc->next) {
    VarScope *sc2 = hashmap_get_hashed(&sc->vars, tok->loc, tok->len, hash);
    if (sc2)
      return sc2;
  }
  return NULL;
}

static Type *find_tag(Token *tok) {
  for (Scope *sc = scope; sc; sc = sc->next) {
    Type *ty = hashmap_get2(&sc->tags, tok->loc, tok->len);
    if (ty)
      return ty;
  }
  return NULL;
}

static Node *new_node(NodeKind kind, Token *tok) {
  Node *node = zeroed(sizeof(Node));
  node->kind = kind;
  node->tok = tok;
  return node;
}

static Node *new_binary(NodeKind kind, Node *lhs, Node *rhs, Token *tok) {
  Node *node = new_node(kind, tok);
  node->lhs = lhs;
  node->rhs = rhs;
  return node;
}

static Node *new_unary(NodeKind kind, Node *expr, Token *tok) {
  Node *node = new_node(kind, tok);
  node->lhs = expr;
  return node;
}

static Node *new_num(int64_t val, Token *tok) {
  Node *node = new_node(ND_NUM, tok);
  node->val = val;
  return node;
}

static Node *new_ulong(long val, Token *tok) {
  Node *node = new_node(ND_NUM, tok);
  node->val = val;
  node->ty = ty_ulong;
  return node;
}

static Node *new_ptr_scale(int64_t val, Token *tok) {
  Node *node = new_num(val, tok);
  if (target.ptr_size == 8)
    node->ty = target.long_size == 8 ? ty_long : ty_llong;
  return node;
}

static Node *widen_ptr_index(Node *rhs) {
  if (target.ptr_size != 8 || rhs->ty->size >= 8)
    return rhs;
  Type *wide_s = target.long_size == 8 ? ty_long : ty_llong;
  Type *wide_u = target.long_size == 8 ? ty_ulong : ty_ullong;
  bool is_u = rhs->ty->size >= 4 && rhs->ty->is_unsigned;
  return new_cast(rhs, is_u ? wide_u : wide_s);
}

static Node *new_var_node(Obj *var, Token *tok) {
  Node *node = new_node(ND_VAR, tok);
  node->var = var;
  if (current_fn && !var->is_local)
    strarray_push(&current_fn->refs, var->name);
  return node;
}

static Node *new_vla_ptr(Obj *var, Token *tok) {
  Node *node = new_node(ND_VLA_PTR, tok);
  node->var = var;
  return node;
}

Node *new_cast(Node *expr, Type *ty) {
  add_type(expr);

  Node *node = zeroed(sizeof(Node));
  node->kind = ND_CAST;
  node->tok = expr->tok;
  node->lhs = expr;
  node->ty = copy_type(ty);
  return node;
}

static VarScope *push_scope(char *name) {
  VarScope *sc = zeroed(sizeof(VarScope));
  hashmap_put(&scope->vars, name, sc);
  return sc;
}

static Initializer *new_initializer(Type *ty, bool is_flexible) {
  Initializer *init = calloc(1, sizeof(Initializer));
  init->ty = ty;

  if (ty->kind == TY_ARRAY) {
    if (is_flexible && ty->size < 0) {
      init->is_flexible = true;
      return init;
    }

    init->children = calloc(ty->array_len, sizeof(Initializer *));
    for (int i = 0; i < ty->array_len; i++)
      init->children[i] = new_initializer(ty->base, false);
    return init;
  }

  if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) {
    int len = 0;
    for (Member *mem = ty->members; mem; mem = mem->next)
      len++;

    init->children = calloc(len, sizeof(Initializer *));

    for (Member *mem = ty->members; mem; mem = mem->next) {
      if (is_flexible && ty->is_flexible && !mem->next) {
        Initializer *child = calloc(1, sizeof(Initializer));
        child->ty = mem->ty;
        child->is_flexible = true;
        init->children[mem->idx] = child;
      } else {
        init->children[mem->idx] = new_initializer(mem->ty, false);
      }
    }
    return init;
  }

  return init;
}

static Obj *new_var(char *name, Type *ty) {
  Obj *var = zeroed(sizeof(Obj));
  var->name = name;
  var->ty = ty;
  var->align = ty->align;
  var->promoted = -1;
  push_scope(name)->var = var;
  return var;
}

static Obj *new_lvar(char *name, Type *ty) {
  Obj *var = new_var(name, ty);
  var->is_local = true;
  var->region = region;
  var->next = locals;
  locals = var;
  return var;
}

static Obj *new_gvar(char *name, Type *ty) {
  Obj *var = new_var(name, ty);
  var->tu = cur_tu;
  var->next = globals;
  var->is_static = true;
  var->is_definition = true;
  globals = var;
  return var;
}

static char *new_unique_name(void) {
  static int id = 0;
  return format(".L..%d", id++);
}

static Obj *new_anon_gvar(Type *ty) {
  return new_gvar(new_unique_name(), ty);
}

static Obj *new_string_literal(char *p, Type *ty) {
  Obj *var = new_anon_gvar(ty);
  var->init_data = p;
  return var;
}

static char *get_ident(Token *tok) {
  if (tok->kind != TK_IDENT)
    error_tok(tok, "expected an identifier");
  return strndup(tok->loc, tok->len);
}

static Type *find_typedef(Token *tok) {
  if (tok->kind == TK_IDENT) {
    VarScope *sc = find_var(tok);
    if (sc)
      return sc->type_def;
  }
  return NULL;
}

static void push_tag_scope(Token *tok, Type *ty) {
  hashmap_put2(&scope->tags, tok->loc, tok->len, ty);
}

// declspec = ("void" | "_Bool" | "char" | "short" | "int" | "long"
//             | "typedef" | "static" | "extern" | "inline"
//             | "_Thread_local" | "__thread"
//             | "signed" | "unsigned"
//             | struct-decl | union-decl | typedef-name
//             | enum-specifier | typeof-specifier
//             | "const" | "volatile" | "auto" | "register" | "restrict"
//             | "__restrict" | "__restrict__" | "_Noreturn")+
//
// The order of typenames in a type-specifier doesn't matter. For
// example, `int long static` means the same as `static long int`.
// That can also be written as `static long` because you can omit
// `int` if `long` or `short` are specified. However, something like
// `char int` is not a valid type specifier. We have to accept only a
// limited combinations of the typenames.
//
// In this function, we count the number of occurrences of each typename
// while keeping the "current" type object that the typenames up
// until that point represent. When we reach a non-typename token,
// we returns the current type object.
static Type *declspec(Token **rest, Token *tok, VarAttr *attr) {
  // We use a single integer as counters for all typenames.
  // For example, bits 0 and 1 represents how many times we saw the
  // keyword "void" so far. With this, we can use a switch statement
  // as you can see below.
  enum {
    VOID     = 1 << 0,
    BOOL     = 1 << 2,
    CHAR     = 1 << 4,
    SHORT    = 1 << 6,
    INT      = 1 << 8,
    LONG     = 1 << 10,
    FLOAT    = 1 << 12,
    DOUBLE   = 1 << 14,
    OTHER    = 1 << 16,
    SIGNED   = 1 << 17,
    UNSIGNED = 1 << 18,
    INT128   = 1 << 19,
  };

  Type *ty = ty_int;
  int counter = 0;
  bool is_atomic = false;
  bool is_volatile = false;
  bool is_const = false;

  // An __attribute__ list is not a typename, but it can sit among the specifiers,
  // as in "extern hidden FILE *volatile ..." where hidden is
  // __attribute__((__visibility__("hidden"))).
  while (is_typename(tok) || equal(tok, "__attribute__")) {
    if (equal(tok, "typedef") || equal(tok, "static") || equal(tok, "extern") ||
        equal(tok, "inline") || equal(tok, "_Thread_local") || equal(tok, "__thread")) {
      if (!attr)
        error_tok(tok, "storage class specifier is not allowed in this context");

      if (equal(tok, "typedef"))
        attr->is_typedef = true;
      else if (equal(tok, "static"))
        attr->is_static = true;
      else if (equal(tok, "extern"))
        attr->is_extern = true;
      else if (equal(tok, "inline"))
        attr->is_inline = true;
      else
        attr->is_tls = true;

      if (attr->is_typedef &&
          attr->is_static + attr->is_extern + attr->is_inline + attr->is_tls > 1)
        error_tok(tok, "typedef may not be used together with static,"
                  " extern, inline, __thread or _Thread_local");
      tok = tok->next;
      continue;
    }

    // An annotation between the storage class and the type. wasi-libc's internal
    // headers write "extern hidden FILE *volatile __stdin_used;", where hidden is
    // __attribute__((__visibility__("hidden"))).
    if (equal(tok, "__attribute__")) {
      tok = attribute_list(tok, NULL, attr);
      continue;
    }

    // These keywords are recognized but ignored.
    if (consume(&tok, tok, "_Noreturn")) {
      if (attr)
        attr->is_noreturn = true;
      continue;
    }

    if (consume(&tok, tok, "volatile")) {
      is_volatile = true;
      continue;
    }

    if (consume(&tok, tok, "const")) {
      is_const = true;
      continue;
    }

    if (consume(&tok, tok, "auto") || consume(&tok, tok, "register") ||
        consume(&tok, tok, "restrict") || consume(&tok, tok, "__restrict") ||
        consume(&tok, tok, "__restrict__"))
      continue;

    if (equal(tok, "_Atomic")) {
      tok = tok->next;
      if (equal(tok , "(")) {
        ty = typename(&tok, tok->next);
        tok = skip(tok, ")");
      }
      is_atomic = true;
      continue;
    }

    if (equal(tok, "_Alignas")) {
      if (!attr)
        error_tok(tok, "_Alignas is not allowed in this context");
      tok = skip(tok->next, "(");

      int align = is_typename(tok) ? typename(&tok, tok)->align : const_expr(&tok, tok);
      attr->align = MAX(attr->align, align);
      tok = skip(tok, ")");
      continue;
    }

    // __builtin_va_list is a type, but not one any declaration introduces.
    if (equal(tok, "__builtin_va_list")) {
      if (counter)
        break;
      ty = builtin_va_list_type();
      tok = tok->next;
      counter += OTHER;
      continue;
    }

    Type *ty2 = find_typedef(tok);
    if (equal(tok, "struct") || equal(tok, "union") || equal(tok, "enum") ||
        is_typeof_kw(tok) || ty2) {
      if (counter)
        break;

      if (equal(tok, "struct")) {
        ty = struct_union_decl(&tok, tok->next, TY_STRUCT);
      } else if (equal(tok, "union")) {
        ty = struct_union_decl(&tok, tok->next, TY_UNION);
      } else if (equal(tok, "enum")) {
        ty = enum_specifier(&tok, tok->next);
      } else if (is_typeof_kw(tok)) {
        ty = typeof_specifier(&tok, tok->next);
      } else {
        ty = ty2;
        tok = tok->next;
      }

      counter += OTHER;
      continue;
    }

    if (equal(tok, "void"))
      counter += VOID;
    else if (equal(tok, "_Bool"))
      counter += BOOL;
    else if (equal(tok, "char"))
      counter += CHAR;
    else if (equal(tok, "short"))
      counter += SHORT;
    else if (equal(tok, "int"))
      counter += INT;
    else if (equal(tok, "long"))
      counter += LONG;
    else if (equal(tok, "float"))
      counter += FLOAT;
    else if (equal(tok, "double"))
      counter += DOUBLE;
    else if (equal(tok, "signed"))
      counter |= SIGNED;
    else if (equal(tok, "unsigned"))
      counter |= UNSIGNED;
    else if (equal(tok, "__int128") || equal(tok, "__int128_t"))
      counter += INT128;
    else if (equal(tok, "__uint128_t"))
      counter += UNSIGNED + INT128;
    else
      unreachable();

    switch (counter) {
    case VOID:
      ty = ty_void;
      break;
    case BOOL:
      ty = ty_bool;
      break;
    case CHAR:
      ty = ty_char;
      break;
    case SIGNED + CHAR:
      ty = ty_schar;
      break;
    case UNSIGNED + CHAR:
      ty = ty_uchar;
      break;
    case SHORT:
    case SHORT + INT:
    case SIGNED + SHORT:
    case SIGNED + SHORT + INT:
      ty = ty_short;
      break;
    case UNSIGNED + SHORT:
    case UNSIGNED + SHORT + INT:
      ty = ty_ushort;
      break;
    case INT:
    case SIGNED:
    case SIGNED + INT:
      ty = ty_int;
      break;
    case UNSIGNED:
    case UNSIGNED + INT:
      ty = ty_uint;
      break;
    case LONG:
    case LONG + INT:
    case SIGNED + LONG:
    case SIGNED + LONG + INT:
      ty = ty_long;
      break;
    case LONG + LONG:
    case LONG + LONG + INT:
    case SIGNED + LONG + LONG:
    case SIGNED + LONG + LONG + INT:
      ty = ty_llong;
      break;
    case UNSIGNED + LONG:
    case UNSIGNED + LONG + INT:
      ty = ty_ulong;
      break;
    case UNSIGNED + LONG + LONG:
    case UNSIGNED + LONG + LONG + INT:
      ty = ty_ullong;
      break;
    case INT128:
    case SIGNED + INT128:
      ty = ty_int128;
      program_names_int128 = true;
      break;
    case UNSIGNED + INT128:
      ty = ty_uint128;
      program_names_int128 = true;
      break;
    case FLOAT:
      ty = ty_float;
      break;
    case DOUBLE:
      ty = ty_double;
      break;
    case LONG + DOUBLE:
      ty = ty_ldouble;
      break;
    default:
      error_tok(tok, "invalid type");
    }

    tok = tok->next;
  }

  if (is_atomic)
    ty = atomic_type(ty);
  ty = qualify(ty, is_const, is_volatile);

  *rest = tok;
  return ty;
}

static Type *parameter_type(Type *ty) {
  Token *name = ty->name;
  Token *name_pos = ty->name_pos;
  if (ty->kind == TY_ARRAY || ty->kind == TY_VLA)
    ty = pointer_to(ty->base);
  else if (ty->kind == TY_FUNC)
    ty = pointer_to(ty);
  ty = copy_type(ty);
  ty->name = name;
  ty->name_pos = name_pos;
  return ty;
}

static void declare_parameter(Type *param) {
  Obj *var = zeroed(sizeof(Obj));
  var->name = get_ident(param->name);
  var->ty = param;
  var->align = param->align;
  var->promoted = -1;
  var->is_local = true;
  push_scope(var->name)->var = var;
  param->param_var = var;
}

static Type *identifier_list(Token **rest, Token *tok, Type *return_ty) {
  Type head = {};
  Type *cur = &head;
  while (!equal(tok, ")")) {
    if (cur != &head)
      tok = skip(tok, ",");
    cur = cur->next = copy_type(ty_int);
    cur->name = cur->name_pos = tok;
    get_ident(tok);
    tok = tok->next;
  }

  Type *ty = func_type(return_ty);
  ty->params = head.next;
  ty->is_oldstyle = true;
  *rest = tok->next;
  return ty;
}

// func-params = ("void" | identifier-list | param ("," param)* ("," "...")?)? ")"
// param       = declspec declarator
static Type *func_params(Token **rest, Token *tok, Type *ty) {
  if (equal(tok, "void") && equal(tok->next, ")")) {
    *rest = tok->next->next;
    return func_type(ty);
  }

  if (equal(tok, ")") || (tok->kind == TK_IDENT && !is_typename(tok)))
    return identifier_list(rest, tok, ty);

  Type head = {};
  Type *cur = &head;
  bool is_variadic = false;
  enter_scope();

  while (!equal(tok, ")")) {
    if (cur != &head)
      tok = skip(tok, ",");

    if (equal(tok, "...")) {
      is_variadic = true;
      tok = tok->next;
      skip(tok, ")");
      break;
    }

    VarAttr ignored = {};
    Type *ty2 = declspec(&tok, tok, NULL);
    ty2 = declarator(&tok, tok, ty2);
    tok = attribute_list(tok, ty2, &ignored);

    cur = cur->next = parameter_type(ty2);
    if (cur->name)
      declare_parameter(cur);
  }

  Scope *param_scope = scope;
  leave_scope();
  ty = func_type(ty);
  ty->param_scope = param_scope;
  ty->params = head.next;
  ty->is_variadic = is_variadic;
  *rest = tok->next;
  return ty;
}

static Type *element_type(Token **rest, Token *tok, Type *ty) {
  ty = type_suffix(rest, tok, ty);
  if (ty->size < 0)
    error_tok(tok, "array element has incomplete type");
  return ty;
}

// array-dimensions = ("static" | type-qualifier)* ("*" | const-expr)? "]" type-suffix
static Type *array_dimensions(Token **rest, Token *tok, Type *ty) {
  while (equal(tok, "static") || equal(tok, "restrict") || equal(tok, "__restrict") ||
         equal(tok, "__restrict__") || equal(tok, "const") || equal(tok, "volatile"))
    tok = tok->next;
  if (equal(tok, "*") && equal(tok->next, "]"))
    tok = tok->next;

  if (equal(tok, "]")) {
    ty = element_type(rest, tok->next, ty);
    return array_of(ty, -1);
  }

  Node *expr = conditional(&tok, tok);
  tok = skip(tok, "]");
  ty = element_type(rest, tok, ty);

  if (ty->kind == TY_VLA || !is_const_expr(expr))
    return vla_of(ty, expr);

  int64_t len = eval(expr);
  if (len < 0 || len > INT32_MAX || (ty->size > 0 && len > INT32_MAX / ty->size))
    error_tok(expr->tok, "array size is negative or too large");
  return array_of(ty, len);
}

static void reject_static_vla(Type *ty) {
  if (ty->kind == TY_VLA)
    error_tok(ty->name_pos, "a variable length array needs automatic storage");
}

static void reject_redeclaration(Token *name) {
  VarScope *previous = hashmap_get2(&scope->vars, name->loc, name->len);
  if (previous && previous->var)
    error_tok(name, "redeclaration in the same scope");
}

// type-suffix = "(" func-params
//             | "[" array-dimensions
//             | ε
static Type *type_suffix(Token **rest, Token *tok, Type *ty) {
  if (equal(tok, "("))
    return func_params(rest, tok->next, ty);

  if (equal(tok, "["))
    return array_dimensions(rest, tok->next, ty);

  *rest = tok;
  return ty;
}

// pointers = ("*" ("const" | "volatile" | "restrict")*)*
static Type *pointers(Token **rest, Token *tok, Type *ty) {
  VarAttr ignored = {};
  tok = attribute_list(tok, NULL, &ignored);
  while (consume(&tok, tok, "*")) {
    ty = pointer_to(ty);
    tok = attribute_list(tok, NULL, &ignored);
    for (;; tok = tok->next) {
      if (equal(tok, "const"))
        ty->is_const = true;
      else if (equal(tok, "volatile"))
        ty->is_volatile = true;
      else if (equal(tok, "_Atomic"))
        ty->is_atomic = true;
      else if (!equal(tok, "restrict") && !equal(tok, "__restrict") &&
               !equal(tok, "__restrict__"))
        break;
    }
  }
  *rest = tok;
  return ty;
}

static bool opens_parameters(Token *tok) {
  return equal(tok, "(") && (equal(tok->next, ")") || is_typename(tok->next));
}

// declarator = pointers ("(" ident ")" | "(" declarator ")" | ident) type-suffix
static Type *declarator(Token **rest, Token *tok, Type *ty) {
  ty = pointers(&tok, tok, ty);

  if (equal(tok, "(") && !opens_parameters(tok)) {
    Token *start = tok;
    Type dummy = {};
    declarator(&tok, start->next, &dummy);
    tok = skip(tok, ")");
    ty = type_suffix(rest, tok, ty);
    return declarator(&tok, start->next, ty);
  }

  Token *name = NULL;
  Token *name_pos = tok;

  if (tok->kind == TK_IDENT) {
    name = tok;
    tok = tok->next;
  }

  ty = type_suffix(rest, tok, ty);
  ty->name = name;
  ty->name_pos = name_pos;
  return ty;
}

// abstract-declarator = pointers ("(" abstract-declarator ")")? type-suffix
static Type *abstract_declarator(Token **rest, Token *tok, Type *ty) {
  ty = pointers(&tok, tok, ty);

  if (equal(tok, "(") && !opens_parameters(tok)) {
    Token *start = tok;
    Type dummy = {};
    abstract_declarator(&tok, start->next, &dummy);
    tok = skip(tok, ")");
    ty = type_suffix(rest, tok, ty);
    return abstract_declarator(&tok, start->next, ty);
  }

  return type_suffix(rest, tok, ty);
}

// type-name = declspec abstract-declarator
static Type *typename(Token **rest, Token *tok) {
  Type *ty = declspec(&tok, tok, NULL);
  return abstract_declarator(rest, tok, ty);
}

static bool is_end(Token *tok) {
  return equal(tok, "}") || (equal(tok, ",") && equal(tok->next, "}"));
}

static bool consume_end(Token **rest, Token *tok) {
  if (equal(tok, "}")) {
    *rest = tok->next;
    return true;
  }

  if (equal(tok, ",") && equal(tok->next, "}")) {
    *rest = tok->next->next;
    return true;
  }

  return false;
}

// enum-specifier = ident? "{" enum-list? "}"
//                | ident ("{" enum-list? "}")?
//
// enum-list      = ident ("=" num)? ("," ident ("=" num)?)* ","?
static Type *enum_specifier(Token **rest, Token *tok) {
  Type *ty = enum_type();

  Token *tag = NULL;
  if (tok->kind == TK_IDENT) {
    tag = tok;
    tok = tok->next;
  }

  if (tag && !equal(tok, "{")) {
    Type *ty = find_tag(tag);
    if (!ty)
      error_tok(tag, "unknown enum type");
    if (ty->kind != TY_ENUM)
      error_tok(tag, "not an enum tag");
    *rest = tok;
    return ty;
  }

  tok = skip(tok, "{");

  int i = 0;
  int val = 0;
  bool has_negative = false;
  VarAttr ignored = {};
  while (!consume_end(rest, tok)) {
    if (i++ > 0)
      tok = skip(tok, ",");

    char *name = get_ident(tok);
    tok = attribute_list(tok->next, NULL, &ignored);

    if (equal(tok, "="))
      val = const_expr(&tok, tok->next);

    VarScope *sc = push_scope(name);
    sc->enum_ty = ty;
    sc->enum_val = val++;
    has_negative |= sc->enum_val < 0;
  }
  ty->is_unsigned = !has_negative;

  if (tag)
    push_tag_scope(tag, ty);
  return ty;
}

// GCC spells typeof three ways and musl's headers use the short underscored
// one, __typeof, in their macro definitions.
static bool is_typeof_kw(Token *tok) {
  return equal(tok, "typeof") || equal(tok, "__typeof__") || equal(tok, "__typeof");
}

// typeof-specifier = "(" (expr | typename) ")"
static Type *typeof_specifier(Token **rest, Token *tok) {
  tok = skip(tok, "(");

  Type *ty;
  if (is_typename(tok)) {
    ty = typename(&tok, tok);
  } else {
    Node *node = expr(&tok, tok);
    add_type(node);
    ty = node->ty;
  }
  *rest = skip(tok, ")");
  return ty;
}

static bool mentions_vla(Type *ty) {
  for (; ty; ty = ty->base)
    if (ty->kind == TY_VLA)
      return true;
  return false;
}

// Generate code for computing a VLA size.
static Node *compute_vla_size(Type *ty, Token *tok) {
  Node *node = new_node(ND_NULL_EXPR, tok);
  if (ty->base)
    node = new_binary(ND_COMMA, node, compute_vla_size(ty->base, tok), tok);

  if (ty->kind != TY_VLA || ty->vla_size)
    return node;

  Node *base_sz;
  if (ty->base->kind == TY_VLA)
    base_sz = new_var_node(ty->base->vla_size, tok);
  else
    base_sz = new_ptr_scale(ty->base->size, tok);

  Type *size_ty = target.ptr_size == 8 ? (target.long_size == 8 ? ty_ulong : ty_ullong) : ty_ulong;
  ty->vla_size = new_lvar("", size_ty);
  Node *vla_len = ty->vla_len;
  if (target.ptr_size == 8) {
    add_type(vla_len);
    vla_len = widen_ptr_index(vla_len);
  }
  Node *expr = new_binary(ND_ASSIGN, new_var_node(ty->vla_size, tok),
                          new_binary(ND_MUL, vla_len, base_sz, tok),
                          tok);
  return new_binary(ND_COMMA, node, expr, tok);
}

static Node *new_alloca(Node *sz) {
  if (current_fn)
    current_fn->uses_alloca = true;
  Node *node = new_unary(ND_FUNCALL, new_var_node(builtin_alloca, sz->tok), sz->tok);
  node->func_ty = builtin_alloca->ty;
  node->ty = builtin_alloca->ty->return_ty;
  node->args = sz;
  add_type(sz);
  return node;
}

static Node *new_vla_storage(Type *ty, int align, Token *tok) {
  Type *element = ty;
  while (element->kind == TY_VLA)
    element = element->base;
  Node *storage = new_alloca(new_var_node(ty->vla_size, tok));
  storage->alloca_align = MAX(align, element->align);
  return storage;
}

// declaration = declspec (declarator ("=" expr)? ("," declarator ("=" expr)?)*)? ";"
static Node *declaration(Token **rest, Token *tok, Type *basety, VarAttr *shared_attr) {
  Node head = {};
  Node *cur = &head;
  int i = 0;

  while (!equal(tok, ";")) {
    if (i++ > 0)
      tok = skip(tok, ",");

    VarAttr attr = shared_attr ? *shared_attr : (VarAttr){};
    if (is_function(tok, basety)) {
      bool has_body;
      tok = function(tok, basety, &attr, &has_body);
      continue;
    }

    Type *ty = declarator(&tok, tok, basety);
    tok = declaration_suffix(tok, ty, &attr);
    if (attr.asm_label)
      error_tok(ty->name_pos, "an asm label needs external or file-scope linkage");
    if (ty->kind == TY_VOID)
      error_tok(tok, "variable declared void");
    if (!ty->name)
      error_tok(ty->name_pos, "variable name omitted");
    reject_redeclaration(ty->name);

    if (attr.is_static) {
      reject_static_vla(ty);
      Obj *var = new_anon_gvar(ty);
      var->is_tls = attr.is_tls;
      if (attr.is_used)
        var->is_root = true;
      if (attr.align)
        var->align = attr.align;
      push_scope(get_ident(ty->name))->var = var;
      if (equal(tok, "="))
        gvar_initializer(&tok, tok->next, var);
      if (var->ty->size < 0)
        error_tok(ty->name, "variable has incomplete type");
      continue;
    }

    // Generate code for computing a VLA size. We need to do this
    // even if ty is not VLA because ty may be a pointer to VLA
    // (e.g. int (*foo)[n][m] where n and m are variables.)
    cur = cur->next = new_unary(ND_EXPR_STMT, compute_vla_size(ty, tok), tok);

    if (ty->kind == TY_VLA) {
      if (equal(tok, "="))
        error_tok(tok, "variable-sized object may not be initialized");

      // Variable length arrays (VLAs) are translated to alloca() calls.
      // For example, `int x[n+2]` is translated to `tmp = n + 2,
      // x = alloca(tmp)`.
      Obj *var = new_lvar(get_ident(ty->name), ty);
      Token *tok = ty->name;
      Node *expr = new_binary(ND_ASSIGN, new_vla_ptr(var, tok),
                              new_vla_storage(ty, attr.align, tok),
                              tok);

      cur = cur->next = new_unary(ND_EXPR_STMT, expr, tok);
      continue;
    }

    Obj *var = new_lvar(get_ident(ty->name), ty);
    if (attr.align)
      var->align = attr.align;

    if (equal(tok, "=")) {
      Node *expr = lvar_initializer(&tok, tok->next, var);
      cur = cur->next = new_unary(ND_EXPR_STMT, expr, tok);
    }

    if (var->ty->size < 0)
      error_tok(ty->name, "variable has incomplete type");
    if (var->ty->kind == TY_VOID)
      error_tok(ty->name, "variable declared void");
  }

  Node *node = new_node(ND_BLOCK, tok);
  node->body = head.next;
  *rest = tok->next;
  return node;
}

static Token *skip_excess_element(Token *tok) {
  if (equal(tok, "{")) {
    tok = skip_excess_element(tok->next);
    return skip(tok, "}");
  }

  assign(&tok, tok);
  return tok;
}

static bool fills_char_array(Token *tok, Type *ty) {
  return tok->kind == TK_STR && is_integer(ty->base) &&
         tok->ty->base->size == ty->base->size;
}

static void settle_length(Initializer *init, int len) {
  Initializer *sized = new_initializer(array_of(init->ty->base, len), false);
  sized->has_list = init->has_list;
  sized->is_written = init->is_written;
  *init = *sized;
}

// string-initializer = string-literal
static void string_initializer(Token **rest, Token *tok, Initializer *init) {
  if (init->is_flexible)
    settle_length(init, tok->ty->array_len);

  int len = MIN(init->ty->array_len, tok->ty->array_len);

  switch (init->ty->base->size) {
  case 1: {
    char *str = tok->str;
    for (int i = 0; i < len; i++)
      init->children[i]->expr = new_num(str[i], tok);
    break;
  }
  case 2: {
    uint16_t *str = (uint16_t *)tok->str;
    for (int i = 0; i < len; i++)
      init->children[i]->expr = new_num(str[i], tok);
    break;
  }
  case 4: {
    uint32_t *str = (uint32_t *)tok->str;
    for (int i = 0; i < len; i++)
      init->children[i]->expr = new_num(str[i], tok);
    break;
  }
  default:
    unreachable();
  }

  *rest = tok->next;
}

// array-designator = "[" const-expr "]"
//
// C99 added the designated initializer to the language, which allows
// programmers to move the "cursor" of an initializer to any element.
// The syntax looks like this:
//
//   int x[10] = { 1, 2, [5]=3, 4, 5, 6, 7 };
//
// `[5]` moves the cursor to the 5th element, so the 5th element of x
// is set to 3. Initialization then continues forward in order, so
// 6th, 7th, 8th and 9th elements are initialized with 4, 5, 6 and 7,
// respectively. Unspecified elements (in this case, 3rd and 4th
// elements) are initialized with zero.
//
// Nesting is allowed, so the following initializer is valid:
//
//   int x[5][10] = { [5][8]=1, 2, 3 };
//
// It sets x[5][8], x[5][9] and x[6][0] to 1, 2 and 3, respectively.
//
// Use `.fieldname` to move the cursor for a struct initializer. E.g.
//
//   struct { int a, b, c; } x = { .c=5 };
//
// The above initializer sets x.c to 5.
static void array_designator(Token **rest, Token *tok, Type *ty, int *begin, int *end) {
  *begin = const_expr(&tok, tok->next);
  if (*begin >= ty->array_len)
    error_tok(tok, "array designator index exceeds array bounds");

  if (equal(tok, "...")) {
    *end = const_expr(&tok, tok->next);
    if (*end >= ty->array_len)
      error_tok(tok, "array designator index exceeds array bounds");
    if (*end < *begin)
      error_tok(tok, "array designator range [%d, %d] is empty", *begin, *end);
  } else {
    *end = *begin;
  }

  *rest = skip(tok, "]");
}

// struct-designator = "." ident
static Member *struct_designator(Token **rest, Token *tok, Type *ty) {
  Token *start = tok;
  tok = skip(tok, ".");
  if (tok->kind != TK_IDENT)
    error_tok(tok, "expected a field designator");

  for (Member *mem = ty->members; mem; mem = mem->next) {
    if (!mem->name) {
      if (!mem->is_bitfield && get_struct_member(mem->ty, tok)) {
        *rest = start;
        return mem;
      }
      continue;
    }

    if (mem->name->len == tok->len && !strncmp(mem->name->loc, tok->loc, tok->len)) {
      *rest = tok->next;
      return mem;
    }
  }

  error_tok(tok, "struct has no such member");
}

static Member *skip_unnamed_bitfields(Member *mem) {
  while (mem && mem->is_bitfield && !mem->name)
    mem = mem->next;
  return mem;
}

// designation = ("[" const-expr "]" | "." ident)* "="? initializer
static void designation(Token **rest, Token *tok, Initializer *init) {
  if (equal(tok, "[") || equal(tok, "."))
    init->is_written = true;

  if (equal(tok, "[")) {
    if (init->ty->kind != TY_ARRAY)
      error_tok(tok, "array index in non-array initializer");

    int begin, end;
    array_designator(&tok, tok, init->ty, &begin, &end);

    Token *tok2;
    for (int i = begin; i <= end; i++)
      designation(&tok2, tok, init->children[i]);
    array_initializer2(rest, tok2, init, begin + 1);
    return;
  }

  if (equal(tok, ".") && init->ty->kind == TY_STRUCT) {
    Member *mem = struct_designator(&tok, tok, init->ty);
    designation(&tok, tok, init->children[mem->idx]);
    struct_initializer2(rest, tok, init, mem->next, true);
    return;
  }

  if (equal(tok, ".") && init->ty->kind == TY_UNION) {
    Member *mem = struct_designator(&tok, tok, init->ty);
    init->mem = mem;
    designation(rest, tok, init->children[mem->idx]);
    return;
  }

  if (equal(tok, "."))
    error_tok(tok, "field name not in struct or union initializer");

  if (equal(tok, "="))
    tok = tok->next;
  initializer2(rest, tok, init);
}

// An array length can be omitted if an array has an initializer
// (e.g. `int x[] = {1,2,3}`). If it's omitted, count the number
// of initializer elements.
static int count_array_init_elements(Token *tok, Type *ty) {
  bool first = true;
  Initializer *dummy = new_initializer(ty->base, true);

  int i = 0, max = 0;

  while (!consume_end(&tok, tok)) {
    if (!first)
      tok = skip(tok, ",");
    first = false;

    if (equal(tok, "[")) {
      i = const_expr(&tok, tok->next);
      if (equal(tok, "..."))
        i = const_expr(&tok, tok->next);
      tok = skip(tok, "]");
      designation(&tok, tok, dummy);
    } else {
      initializer2(&tok, tok, dummy);
    }

    i++;
    max = MAX(max, i);
  }
  return max;
}

// array-initializer1 = "{" initializer ("," initializer)* ","? "}"
static void array_initializer1(Token **rest, Token *tok, Initializer *init) {
  tok = skip(tok, "{");

  // A string in braces is still a string initializer: { "abc" } spells the same
  // thing as "abc", and an array of char is the only kind it can be. chibicc
  // reads the braces element by element, so the string lands in a single char
  // and everything becomes zero — musl's vfprintf keeps its digit table as
  // { "0123456789ABCDEF" }, and its hexadecimal output printed spaces.
  if (fills_char_array(tok, init->ty) && is_end(tok->next)) {
    string_initializer(rest, tok, init);
    if (equal(*rest, ","))
      *rest = (*rest)->next;
    *rest = skip(*rest, "}");
    return;
  }

  if (init->is_flexible) {
    int len = count_array_init_elements(tok, init->ty);
    settle_length(init, len);
  }

  bool first = true;

  for (int i = 0; !consume_end(rest, tok); i++) {
    if (!first)
      tok = skip(tok, ",");
    first = false;

    if (equal(tok, "[")) {
      int begin, end;
      array_designator(&tok, tok, init->ty, &begin, &end);

      Token *tok2;
      for (int j = begin; j <= end; j++)
        designation(&tok2, tok, init->children[j]);
      tok = tok2;
      i = end;
      continue;
    }

    if (i < init->ty->array_len)
      initializer2(&tok, tok, init->children[i]);
    else
      tok = skip_excess_element(tok);
  }
}

// A designated initializer may name a member of an enclosing aggregate, and the
// comma in front of it belongs to that aggregate's list: in
// "struct { struct { int tag; } u; int x; } v = { .u.tag = 1, .x = 2 };"
// the second designator is v's, not u's. chibicc's loops below look for a
// designator before they consume the separator, so they never see one behind a
// comma, and the comma was parsed as the start of an initializer.
static bool designator_after_comma(Token *tok) {
  return equal(tok, ",") && (equal(tok->next, "[") || equal(tok->next, "."));
}

// array-initializer2 = initializer ("," initializer)*
static void array_initializer2(Token **rest, Token *tok, Initializer *init, int i) {
  if (designator_after_comma(tok)) {
    *rest = tok;
    return;
  }

  if (init->is_flexible) {
    int len = count_array_init_elements(tok, init->ty);
    settle_length(init, len);
  }

  for (; i < init->ty->array_len && !is_end(tok); i++) {
    Token *start = tok;
    if (i > 0)
      tok = skip(tok, ",");

    if (equal(tok, "[") || equal(tok, ".")) {
      *rest = start;
      return;
    }

    initializer2(&tok, tok, init->children[i]);
  }
  *rest = tok;
}

// struct-initializer1 = "{" initializer ("," initializer)* ","? "}"
static void struct_initializer1(Token **rest, Token *tok, Initializer *init) {
  tok = skip(tok, "{");

  Member *mem = skip_unnamed_bitfields(init->ty->members);
  bool first = true;

  while (!consume_end(rest, tok)) {
    if (!first)
      tok = skip(tok, ",");
    first = false;

    if (equal(tok, ".")) {
      mem = struct_designator(&tok, tok, init->ty);
      designation(&tok, tok, init->children[mem->idx]);
      mem = skip_unnamed_bitfields(mem->next);
      continue;
    }

    if (mem) {
      initializer2(&tok, tok, init->children[mem->idx]);
      mem = skip_unnamed_bitfields(mem->next);
    } else {
      tok = skip_excess_element(tok);
    }
  }
}

// struct-initializer2 = initializer ("," initializer)*
static void struct_initializer2(Token **rest, Token *tok, Initializer *init, Member *mem, bool follows_designator) {
  if (designator_after_comma(tok)) {
    *rest = tok;
    return;
  }

  bool first = !follows_designator;

  for (mem = skip_unnamed_bitfields(mem); mem && !is_end(tok);
       mem = skip_unnamed_bitfields(mem->next)) {
    Token *start = tok;

    if (!first)
      tok = skip(tok, ",");
    first = false;

    if (equal(tok, "[") || equal(tok, ".")) {
      *rest = start;
      return;
    }

    initializer2(&tok, tok, init->children[mem->idx]);
  }
  *rest = tok;
}

static void union_initializer(Token **rest, Token *tok, Initializer *init) {
  Member *first_member = skip_unnamed_bitfields(init->ty->members);

  if (!equal(tok, "{")) {
    if (!first_member)
      error_tok(tok, "initializer for an empty union");
    init->mem = first_member;
    initializer2(rest, tok, init->children[first_member->idx]);
    return;
  }

  Member *mem = first_member;
  bool first = true;
  tok = tok->next;

  while (!consume_end(rest, tok)) {
    if (!first)
      tok = skip(tok, ",");
    first = false;

    if (equal(tok, ".")) {
      init->mem = struct_designator(&tok, tok, init->ty);
      designation(&tok, tok, init->children[init->mem->idx]);
      mem = NULL;
      continue;
    }

    if (mem) {
      init->mem = mem;
      initializer2(&tok, tok, init->children[mem->idx]);
      mem = NULL;
    } else {
      tok = skip_excess_element(tok);
    }
  }
}

static void initialize_whole(Initializer *init) {
  if (init->is_written)
    *init = *new_initializer(init->ty, false);
}

static Token *open_compound_literal(Token *tok, Type *ty, int *parens) {
  for (*parens = 0; equal(tok, "(") && equal(tok->next, "("); tok = tok->next)
    ++*parens;
  if (!equal(tok, "(") || !is_typename(tok->next))
    return NULL;

  Type *literal = typename(&tok, tok->next);
  tok = skip(tok, ")");
  bool same_type = ty->kind == TY_ARRAY
                     ? literal->kind == TY_ARRAY && is_compatible(literal->base, ty->base)
                     : is_compatible(literal, ty);
  return equal(tok, "{") && same_type ? tok : NULL;
}

// initializer = string-initializer | array-initializer
//             | struct-initializer | union-initializer
//             | assign
static void initializer2(Token **rest, Token *tok, Initializer *init) {
  bool is_aggregate = init->ty->kind == TY_ARRAY || init->ty->kind == TY_STRUCT ||
                      init->ty->kind == TY_UNION;
  if (is_aggregate && in_static_initializer) {
    int parens;
    Token *braces = open_compound_literal(tok, init->ty, &parens);
    if (braces) {
      initializer2(&tok, braces, init);
      while (parens--)
        tok = skip(tok, ")");
      *rest = tok;
      return;
    }
  }

  if (init->ty->kind == TY_ARRAY && fills_char_array(tok, init->ty)) {
    initialize_whole(init);
    string_initializer(rest, tok, init);
    init->has_list = init->is_written = true;
    return;
  }

  if (equal(tok, "{")) {
    initialize_whole(init);
    init->has_list = true;
  }
  init->is_written = true;

  if (init->ty->kind == TY_ARRAY) {
    if (equal(tok, "{"))
      array_initializer1(rest, tok, init);
    else
      array_initializer2(rest, tok, init, 0);
    return;
  }

  if (init->ty->kind == TY_STRUCT) {
    if (equal(tok, "{")) {
      struct_initializer1(rest, tok, init);
      return;
    }

    Node *expr = assign(rest, tok);
    add_type(expr);
    if (is_compatible(expr->ty, init->ty)) {
      initialize_whole(init);
      init->expr = expr;
      return;
    }

    struct_initializer2(rest, tok, init, init->ty->members, false);
    return;
  }

  if (init->ty->kind == TY_UNION) {
    if (!equal(tok, "{")) {
      Node *expr = assign(rest, tok);
      add_type(expr);
      if (is_compatible(expr->ty, init->ty)) {
        initialize_whole(init);
        init->expr = expr;
        return;
      }
    }
    union_initializer(rest, tok, init);
    return;
  }

  if (equal(tok, "{")) {
    // An initializer for a scalar variable can be surrounded by
    // braces. E.g. `int x = {3};`. Handle that case.
    initializer2(&tok, tok->next, init);
    *rest = skip(tok, "}");
    return;
  }

  init->expr = assign(rest, tok);
}

static Type *copy_struct_type(Type *ty) {
  ty = copy_type(ty);

  Member head = {};
  Member *cur = &head;
  for (Member *mem = ty->members; mem; mem = mem->next) {
    Member *m = zeroed(sizeof(Member));
    *m = *mem;
    cur = cur->next = m;
  }

  ty->members = head.next;
  return ty;
}

static Initializer *initializer(Token **rest, Token *tok, Type *ty, Type **new_ty) {
  if (ty->kind != TY_ARRAY && ty->size < 0)
    error_tok(tok, "initializer for an incomplete type");
  Initializer *init = new_initializer(ty, true);
  initializer2(rest, tok, init);

  if ((ty->kind == TY_STRUCT || ty->kind == TY_UNION) && ty->is_flexible) {
    ty = copy_struct_type(ty);

    Member *mem = ty->members;
    while (mem->next)
      mem = mem->next;
    mem->ty = init->children[mem->idx]->ty;
    ty->size += mem->ty->size;

    *new_ty = ty;
    return init;
  }

  *new_ty = init->ty;
  return init;
}

static Node *init_desg_expr(InitDesg *desg, Token *tok) {
  if (desg->var)
    return new_var_node(desg->var, tok);

  if (desg->member) {
    Node *node = new_unary(ND_MEMBER, init_desg_expr(desg->next, tok), tok);
    node->member = desg->member;
    return node;
  }

  Node *lhs = init_desg_expr(desg->next, tok);
  Node *rhs = new_num(desg->idx, tok);
  return new_unary(ND_DEREF, new_add(lhs, rhs, tok), tok);
}

// The parts of an initializer are joined with commas, and a comma expression says
// one thing: evaluate the parts in order. It must not say it by being deep.
// "int t[50000] = {...}" has one part per element, and every pass over the tree --
// add_type, gen_expr, the dump -- recurses down the left spine, so a chain of one
// link per element wants one stack frame per element: fifty thousand elements
// crashed the compiler on a program that is legal C, both on the host and, with
// the stack guard, as a trap on the guest. Folding pairs leaves the order alone
// and makes the depth the logarithm of the count.
static Node *comma_tree(Node **part, int n, Token *tok) {
  while (n > 1) {
    int m = 0;
    for (int i = 0; i + 1 < n; i += 2)
      part[m++] = new_binary(ND_COMMA, part[i], part[i + 1], tok);
    if (n % 2)
      part[m++] = part[n - 1];
    n = m;
  }
  return n ? part[0] : new_node(ND_NULL_EXPR, tok);
}

static Node *create_lvar_init(Initializer *init, Type *ty, InitDesg *desg, Token *tok) {
  if (ty->kind == TY_ARRAY) {
    int n = ty->array_len;
    Node **part = calloc(n ? n : 1, sizeof(Node *));
    for (int i = 0; i < n; i++) {
      InitDesg desg2 = {desg, i};
      part[i] = create_lvar_init(init->children[i], ty->base, &desg2, tok);
    }
    Node *node = comma_tree(part, n, tok);
    free(part);
    return node;
  }

  if (ty->kind == TY_STRUCT) {
    int n = 0;
    for (Member *mem = ty->members; mem; mem = mem->next)
      n++;
    Node **part = calloc(n + 1, sizeof(Node *));
    n = 0;
    if (init->expr)
      part[n++] = new_binary(ND_ASSIGN, init_desg_expr(desg, tok), init->expr, tok);
    for (Member *mem = ty->members; mem; mem = mem->next) {
      InitDesg desg2 = {desg, 0, mem};
      part[n++] = create_lvar_init(init->children[mem->idx], mem->ty, &desg2, tok);
    }
    Node *node = comma_tree(part, n, tok);
    free(part);
    return node;
  }

  // A union initialized from another union carries an expression, not a list
  // of members; the assignment at the end of this function handles it.
  if (ty->kind == TY_UNION && !init->expr) {
    Member *mem = init->mem ? init->mem : ty->members;
    if (!mem)
      return new_node(ND_NULL_EXPR, tok);
    InitDesg desg2 = {desg, 0, mem};
    return create_lvar_init(init->children[mem->idx], mem->ty, &desg2, tok);
  }

  if (!init->expr)
    return new_node(ND_NULL_EXPR, tok);

  Node *lhs = init_desg_expr(desg, tok);
  return new_binary(ND_ASSIGN, lhs, init->expr, tok);
}

// A variable definition with an initializer is a shorthand notation
// for a variable definition followed by assignments. This function
// generates assignment expressions for an initializer. For example,
// `int x[2][2] = {{6, 7}, {8, 9}}` is converted to the following
// expressions:
//
//   x[0][0] = 6;
//   x[0][1] = 7;
//   x[1][0] = 8;
//   x[1][1] = 9;
static Node *lvar_initializer(Token **rest, Token *tok, Obj *var) {
  Initializer *init = initializer(rest, tok, var->ty, &var->ty);
  InitDesg desg = {NULL, 0, NULL, var};
  Node *rhs = create_lvar_init(init, var->ty, &desg, tok);

  // If a partial initializer list is given, the standard requires that
  // unspecified elements are set to 0. Here, we simply zero-initialize the entire
  // memory region of a variable before initializing it with user-supplied values.
  //
  // The condition is the braced list, not the type. A list can stop early --
  // "int a[4] = {1}", "struct S s = {.b = 2}" -- and only then does the zeroing
  // decide what anything holds. One expression gives every element by itself:
  // "int a[2] = {b}" arrives here as a[0] = b[0], a[1] = b[1], which writes the
  // whole object, so the fill was work the assignments immediately undid.
  // chibicc zeroes every aggregate; the extra pass is what "unsigned free = x;"
  // showed up as -- a four-byte fill and then a four-byte store to the address
  // just zeroed -- and it costs a fill of the object on every such declaration.
  if (!init->has_list)
    return rhs;

  Node *lhs = new_node(ND_MEMZERO, tok);
  lhs->var = var;
  return new_binary(ND_COMMA, lhs, rhs, tok);
}

static void write_bits(char *buf, int first, int width, uint64_t val) {
  for (int i = 0; i < width; i++)
    if (val >> i & 1)
      buf[(first + i) / 8] |= 1 << (first + i) % 8;
}

static void write_buf(char *buf, uint64_t val, int sz) {
  if (sz == 1)
    *buf = val;
  else if (sz == 2)
    *(uint16_t *)buf = val;
  else if (sz == 4)
    *(uint32_t *)buf = val;
  else if (sz == 8)
    *(uint64_t *)buf = val;
  else
    unreachable();
}

static Node *int128_source(Node *expr) {
  while (expr->kind == ND_CAST && expr->ty->kind == TY_INT128)
    expr = expr->lhs;
  return expr;
}

static Relocation *
write_gvar_data(Relocation *cur, Initializer *init, Type *ty, char *buf, int offset) {
  if (ty->kind == TY_ARRAY) {
    int sz = ty->base->size;
    for (int i = 0; i < ty->array_len; i++)
      cur = write_gvar_data(cur, init->children[i], ty->base, buf, offset + sz * i);
    return cur;
  }

  if ((ty->kind == TY_STRUCT || ty->kind == TY_UNION) && init->expr)
    error_tok(init->expr->tok, "not a compile-time constant");

  if (ty->kind == TY_STRUCT) {
    for (Member *mem = ty->members; mem; mem = mem->next) {
      if (mem->is_bitfield) {
        Node *expr = init->children[mem->idx]->expr;
        if (!expr)
          continue;

        write_bits(buf + offset + mem->offset, mem->bit_offset, mem->bit_width,
                   eval(new_cast(expr, mem->ty)));
      } else {
        cur = write_gvar_data(cur, init->children[mem->idx], mem->ty, buf,
                              offset + mem->offset);
      }
    }
    return cur;
  }

  if (ty->kind == TY_UNION) {
    if (!init->mem)
      return cur;
    return write_gvar_data(cur, init->children[init->mem->idx],
                           init->mem->ty, buf, offset);
  }

  if (!init->expr)
    return cur;

  if (ty->kind == TY_FLOAT) {
    *(float *)(buf + offset) = eval_double(init->expr);
    return cur;
  }

  if (ty->kind == TY_DOUBLE) {
    *(double *)(buf + offset) = eval_double(init->expr);
    return cur;
  }

  if (ty->kind == TY_LDOUBLE) {
    write_long_double(buf + offset, eval_double(init->expr));
    return cur;
  }

  char **label = NULL;
  eval_gave_label = false;
  Node *expr = is_integer(ty) ? new_cast(init->expr, ty) : init->expr;
  uint64_t val = eval2(expr, &label);

  if (!label) {
    write_buf(buf + offset, val, MIN(ty->size, 8));
    if (ty->kind == TY_INT128 && (int64_t)val < 0 && !int128_source(expr)->ty->is_unsigned)
      write_buf(buf + offset + 8, -1, 8);
    return cur;
  }

  if (ty->size != target.ptr_size)
    error_tok(expr->tok, "an address does not fit in an initializer of %d bytes", ty->size);

  Relocation *rel = calloc(1, sizeof(Relocation));
  rel->offset = offset;
  rel->label = label;
  rel->addend = val;
  rel->owner = eval_gave_label ? current_fn : NULL;
  cur->next = rel;
  return cur->next;
}

// Initializers for global variables are evaluated at compile-time and
// embedded to .data section. This function serializes Initializer
// objects to a flat byte array. It is a compile error if an
// initializer list contains a non-constant expression.
static void gvar_initializer(Token **rest, Token *tok, Obj *var) {
  bool outer = in_static_initializer;
  in_static_initializer = true;
  Initializer *init = initializer(rest, tok, var->ty, &var->ty);
  in_static_initializer = outer;

  Relocation head = {};
  char *buf = calloc(1, var->ty->size);
  write_gvar_data(&head, init, var->ty, buf, 0);
  var->init_data = buf;
  var->rel = head.next;
}

// Returns true if a given token represents a type.
// A Token of one's own: struct member lookup compares names as (loc, len), and
// __builtin_va_list's members are named by the compiler rather than by any source
// file, so they need tokens that point at a string nobody can free.
static Token *synth_ident(char *name) {
  Token *tok = zeroed(sizeof(Token));
  tok->kind = TK_IDENT;
  tok->loc = name;
  tok->len = strlen(name);
  return tok;
}

static Type *builtin_va_list_type(void) {
  static Type *ty;
  if (ty)
    return ty;

  // Apple Darwin ARM64 and Windows (x64/ARM64) use char * for va_list.
  if (target.kind == TGT_DARWIN_ARM64 || target.kind == TGT_IOS_ARM64 ||
      target.kind == TGT_WINDOWS_X86_64 || target.kind == TGT_WINDOWS_ARM64) {
    ty = pointer_to(ty_char);
    return ty;
  }

  typedef struct { char *name; Type *ty; } VaField;
  VaField fields[5];
  int nfields = 0;

  if (target.kind == TGT_LINUX_ARM64) {
    // AAPCS64 __va_list: 32 bytes, 8-byte aligned.
    fields[nfields++] = (VaField){"__stack", pointer_to(ty_void)};
    fields[nfields++] = (VaField){"__gr_top", pointer_to(ty_void)};
    fields[nfields++] = (VaField){"__vr_top", pointer_to(ty_void)};
    fields[nfields++] = (VaField){"__gr_offs", ty_int};
    fields[nfields++] = (VaField){"__vr_offs", ty_int};
  } else {
    // SysV AMD64 (24 bytes, align 8) and Wasm32 (16 bytes, align 4).
    fields[nfields++] = (VaField){"gp_offset", ty_uint};
    fields[nfields++] = (VaField){"fp_offset", ty_uint};
    fields[nfields++] = (VaField){"overflow_arg_area", pointer_to(ty_void)};
    fields[nfields++] = (VaField){"reg_save_area", pointer_to(ty_void)};
  }

  Type *elem = struct_type();
  Member head = {};
  Member *cur = &head;

  for (int i = 0; i < nfields; i++) {
    Member *mem = zeroed(sizeof(Member));
    if (!mem)
      error("out of memory");
    mem->name = synth_ident(fields[i].name);
    mem->ty = fields[i].ty;
    mem->align = fields[i].ty->align;
    mem->idx = i;
    mem->offset = align_to(cur == &head ? 0 : cur->offset + cur->ty->size,
                           mem->align);
    cur = cur->next = mem;
  }

  int va_align = MAX(4, target.ptr_align);
  elem->members = head.next;
  elem->size = align_to(cur->offset + cur->ty->size, va_align);
  elem->align = va_align;

  ty = target.kind == TGT_LINUX_ARM64 ? elem : array_of(elem, 1);
  return ty;
}

static bool is_typename(Token *tok) {
  if (tok->kind != TK_IDENT && tok->kind != TK_KEYWORD)
    return false;

  static HashMap map;

  if (map.capacity == 0) {
    static char *kw[] = {
      "void", "_Bool", "char", "short", "int", "long", "struct", "union",
      "typedef", "enum", "static", "extern", "_Alignas", "signed", "unsigned",
      "const", "volatile", "auto", "register", "restrict", "__restrict",
      "__restrict__", "_Noreturn", "float", "double", "typeof", "__typeof__",
      "__typeof", "inline",
      "_Thread_local", "__thread", "_Atomic", "__builtin_va_list",
      "__int128", "__int128_t", "__uint128_t",
    };

    for (int i = 0; i < sizeof(kw) / sizeof(*kw); i++)
      hashmap_put(&map, kw[i], (void *)1);
  }

  return hashmap_get2(&map, tok->loc, tok->len) || find_typedef(tok);
}

static bool is_asm(Token *tok) {
  return equal(tok, "asm") || equal(tok, "__asm__") || equal(tok, "__asm");
}

static Token *declaration_suffix(Token *tok, Type *ty, VarAttr *attr) {
  if (!is_asm(tok))
    return attribute_list(tok, ty, attr);

  Token *label = skip(tok->next, "(");
  if (label->kind != TK_STR || label->ty->base->kind != TY_CHAR)
    error_tok(label, "expected string literal");
  size_t prefix_len = strlen(target.user_label_prefix);
  if (strncmp(label->str, target.user_label_prefix, prefix_len) || !label->str[prefix_len])
    error_tok(label, "an asm label without the prefix \"%s\" is unsupported on this target",
              target.user_label_prefix);
  attr->asm_label = label->str + prefix_len;
  return attribute_list(skip(label->next, ")"), ty, attr);
}

static Token *asm_string(char **text, Token *tok) {
  if (tok->kind != TK_STR || tok->ty->base->kind != TY_CHAR)
    error_tok(tok, "expected string literal");
  *text = tok->str;
  return tok->next;
}

static Node *opaque_operand(char *constraint, Node *operand, Token *tok) {
  bool is_output = *constraint == '+';
  if (*constraint == '=' || isdigit((unsigned char)*constraint))
    error_tok(tok, "unsupported constraint for an empty asm: \"%s\"", constraint);

  add_type(operand);
  if ((!is_numeric(operand->ty) && operand->ty->kind != TY_PTR) || operand->ty->size > 8)
    error_tok(tok, "unsupported operand type for an empty asm");

  Obj *slot = new_lvar("", operand->ty);
  Node *hide = new_unary(ND_ATOMIC_STORE, new_unary(ND_ADDR, new_var_node(slot, tok), tok), tok);
  hide->rhs = operand;
  if (!is_output)
    return hide;

  Node *reveal = new_unary(ND_ATOMIC_LOAD, new_unary(ND_ADDR, new_var_node(slot, tok), tok), tok);
  return new_binary(ND_COMMA, hide, new_binary(ND_ASSIGN, operand, reveal, tok), tok);
}

static Node *asm_operands(Token **rest, Token *tok, Node *barrier) {
  while (equal(tok, "[") || tok->kind == TK_STR) {
    if (consume(&tok, tok, "["))
      tok = skip(tok->next, "]");
    char *constraint;
    Token *start = tok;
    tok = asm_string(&constraint, tok);
    tok = skip(tok, "(");
    Node *operand = expr(&tok, tok);
    tok = skip(tok, ")");
    if (barrier)
      barrier = new_binary(ND_COMMA, barrier, opaque_operand(constraint, operand, start), start);
    if (!consume(&tok, tok, ","))
      break;
  }
  *rest = tok;
  return barrier;
}

// asm-stmt = ("asm" | "__asm__" | "__asm") qualifier* "(" string (":" operands (":" operands (":" clobbers)?)?)? ")"
static Node *asm_stmt(Token **rest, Token *tok) {
  Token *start = tok;
  tok = tok->next;

  while (equal(tok, "volatile") || equal(tok, "__volatile__") || equal(tok, "inline"))
    tok = tok->next;

  tok = skip(tok, "(");
  char *template;
  tok = asm_string(&template, tok);

  Node *unhidden = *template ? NULL : new_node(ND_NULL_EXPR, start);
  Node *barrier = unhidden;
  if (consume(&tok, tok, ":"))
    barrier = asm_operands(&tok, tok, barrier);
  if (consume(&tok, tok, ":"))
    barrier = asm_operands(&tok, tok, barrier);
  if (consume(&tok, tok, ":")) {
    char *clobber;
    do
      tok = asm_string(&clobber, tok);
    while (consume(&tok, tok, ","));
  }
  *rest = skip(tok, ")");

  if (barrier) {
    if (barrier == unhidden)
      barrier = new_node(ND_ATOMIC_FENCE, start);
    Node *node = new_unary(ND_EXPR_STMT, barrier, start);
    *rest = skip(*rest, ";");
    return node;
  }
  Node *node = new_node(ND_ASM, start);
  node->asm_str = template;
  return node;
}


static Node *tail_return(Token **rest, Token *tok) {
  if (!equal(tok, "return"))
    error_tok(tok, "musttail is allowed only before return");
  Node *node = new_node(ND_RETURN, tok);
  Node *call = expr(&tok, tok->next);
  *rest = skip(tok, ";");

  add_type(call);
  if (call->kind != ND_FUNCALL)
    error_tok(call->tok, "musttail needs a call");
  if (call->lhs->kind == ND_VAR && call->lhs->var->is_alloca_builtin)
    error_tok(call->tok, "alloca is not a tail call");
  if (call->func_ty->is_variadic || current_fn->ty->is_variadic)
    error_tok(call->tok, "a tail call to or from a variadic function is unsupported");
  if (!is_compatible(call->func_ty->return_ty, current_fn->ty->return_ty))
    error_tok(call->tok, "a tail call must return the type its caller returns");
  call->is_tail_call = true;
  node->lhs = call;
  return node;
}

static bool starts_after(int64_t begin, int64_t end, bool is_unsigned) {
  return is_unsigned ? (uint64_t)begin > (uint64_t)end : begin > end;
}

static void reject_duplicate_case(Node *node, Node *others, bool is_unsigned) {
  for (Node *other = others; other; other = other->case_next)
    if (!starts_after(node->begin, other->end, is_unsigned) &&
        !starts_after(other->begin, node->end, is_unsigned))
      error_tok(node->tok, "duplicate case value");
}

// stmt = "return" expr? ";"
//      | "if" "(" expr ")" stmt ("else" stmt)?
//      | "switch" "(" expr ")" stmt
//      | "case" const-expr ("..." const-expr)? ":" stmt
//      | "default" ":" stmt
//      | "for" "(" expr-stmt expr? ";" expr? ")" stmt
//      | "while" "(" expr ")" stmt
//      | "do" stmt "while" "(" expr ")" ";"
//      | "asm" asm-stmt
//      | "goto" (ident | "*" expr) ";"
//      | "break" ";"
//      | "continue" ";"
//      | ident ":" stmt
//      | "{" compound-stmt
//      | expr-stmt
static Node *stmt(Token **rest, Token *tok) {
  if (equal(tok, "return")) {
    Node *node = new_node(ND_RETURN, tok);
    if (consume(rest, tok->next, ";"))
      return node;

    Node *exp = expr(&tok, tok->next);
    *rest = skip(tok, ";");

    add_type(exp);
    Type *ty = current_fn->ty->return_ty;
    if (ty->kind != TY_VOID)
      require_assignable(ty, exp);
    if (ty->kind != TY_STRUCT && ty->kind != TY_UNION)
      exp = new_cast(exp, current_fn->ty->return_ty);

    node->lhs = exp;
    return node;
  }

  if (equal(tok, "if")) {
    Node *node = new_node(ND_IF, tok);
    tok = skip(tok->next, "(");
    node->cond = expr(&tok, tok);
    tok = skip(tok, ")");
    node->then = stmt(&tok, tok);
    if (equal(tok, "else"))
      node->els = stmt(&tok, tok->next);
    *rest = tok;
    return node;
  }

  if (equal(tok, "switch")) {
    Node *node = new_node(ND_SWITCH, tok);
    tok = skip(tok->next, "(");
    node->cond = expr(&tok, tok);
    add_type(node->cond);
    if (is_integer(node->cond->ty))
      node->cond = promote_integer(node->cond);
    tok = skip(tok, ")");

    Node *sw = current_switch;
    current_switch = node;

    char *brk = brk_label;
    brk_label = node->brk_label = new_unique_name();

    node->then = stmt(rest, tok);

    current_switch = sw;
    brk_label = brk;
    return node;
  }

  if (equal(tok, "case")) {
    if (!current_switch)
      error_tok(tok, "stray case");

    Node *node = new_node(ND_CASE, tok);
    Type *controlling = current_switch->cond->ty;
    int64_t begin = wrap_to_type(const_expr(&tok, tok->next), controlling);
    int64_t end;

    if (equal(tok, "...")) {
      // [GNU] Case ranges, e.g. "case 1 ... 5:"
      end = wrap_to_type(const_expr(&tok, tok->next), controlling);
      if (controlling->is_unsigned ? (uint64_t)end < (uint64_t)begin : end < begin)
        error_tok(tok, "empty case range specified");
    } else {
      end = begin;
    }

    tok = skip(tok, ":");
    node->label = new_unique_name();
    node->lhs = stmt(rest, tok);
    node->begin = begin;
    node->end = end;
    reject_duplicate_case(node, current_switch->case_next, controlling->is_unsigned);
    node->case_next = current_switch->case_next;
    current_switch->case_next = node;
    return node;
  }

  if (equal(tok, "default")) {
    if (!current_switch)
      error_tok(tok, "stray default");

    Node *node = new_node(ND_CASE, tok);
    tok = skip(tok->next, ":");
    node->label = new_unique_name();
    node->lhs = stmt(rest, tok);
    if (current_switch->default_case)
      error_tok(node->tok, "multiple default labels in one switch");
    current_switch->default_case = node;
    return node;
  }

  if (equal(tok, "for")) {
    Node *node = new_node(ND_FOR, tok);
    tok = skip(tok->next, "(");

    enter_scope();

    char *brk = brk_label;
    char *cont = cont_label;
    brk_label = node->brk_label = new_unique_name();
    cont_label = node->cont_label = new_unique_name();

    if (is_typename(tok)) {
      Type *basety = declspec(&tok, tok, NULL);
      node->init = declaration(&tok, tok, basety, NULL);
    } else {
      node->init = expr_stmt(&tok, tok);
    }

    if (!equal(tok, ";"))
      node->cond = expr(&tok, tok);
    tok = skip(tok, ";");

    if (!equal(tok, ")"))
      node->inc = expr(&tok, tok);
    tok = skip(tok, ")");

    node->then = stmt(rest, tok);

    leave_scope();
    brk_label = brk;
    cont_label = cont;
    return node;
  }

  if (equal(tok, "while")) {
    Node *node = new_node(ND_FOR, tok);
    tok = skip(tok->next, "(");
    node->cond = expr(&tok, tok);
    tok = skip(tok, ")");

    char *brk = brk_label;
    char *cont = cont_label;
    brk_label = node->brk_label = new_unique_name();
    cont_label = node->cont_label = new_unique_name();

    node->then = stmt(rest, tok);

    brk_label = brk;
    cont_label = cont;
    return node;
  }

  if (equal(tok, "do")) {
    Node *node = new_node(ND_DO, tok);

    char *brk = brk_label;
    char *cont = cont_label;
    brk_label = node->brk_label = new_unique_name();
    cont_label = node->cont_label = new_unique_name();

    node->then = stmt(&tok, tok->next);

    brk_label = brk;
    cont_label = cont;

    tok = skip(tok, "while");
    tok = skip(tok, "(");
    node->cond = expr(&tok, tok);
    tok = skip(tok, ")");
    *rest = skip(tok, ";");
    return node;
  }

  if (is_asm(tok))
    return asm_stmt(rest, tok);

  if (equal(tok, "__attribute__")) {
    VarAttr attr = {.is_statement = true};
    tok = attribute_list(tok, NULL, &attr);
    return attr.is_musttail ? tail_return(rest, tok) : stmt(rest, tok);
  }

  if (equal(tok, "goto")) {
    if (equal(tok->next, "*")) {
      // [GNU] `goto *ptr` jumps to the address specified by `ptr`.
      Node *node = new_node(ND_GOTO_EXPR, tok);
      node->lhs = expr(&tok, tok->next->next);
      *rest = skip(tok, ";");
      return node;
    }

    Node *node = new_node(ND_GOTO, tok);
    node->label = get_ident(tok->next);
    node->goto_next = gotos;
    gotos = node;
    *rest = skip(tok->next->next, ";");
    return node;
  }

  if (equal(tok, "break")) {
    if (!brk_label)
      error_tok(tok, "stray break");
    Node *node = new_node(ND_GOTO, tok);
    node->unique_label = brk_label;
    *rest = skip(tok->next, ";");
    return node;
  }

  if (equal(tok, "continue")) {
    if (!cont_label)
      error_tok(tok, "stray continue");
    Node *node = new_node(ND_GOTO, tok);
    node->unique_label = cont_label;
    *rest = skip(tok->next, ";");
    return node;
  }

  if (tok->kind == TK_IDENT && equal(tok->next, ":")) {
    Node *node = new_node(ND_LABEL, tok);
    node->label = strndup(tok->loc, tok->len);
    node->unique_label = new_unique_name();
    node->lhs = stmt(rest, tok->next->next);
    node->goto_next = labels;
    labels = node;
    return node;
  }

  if (equal(tok, "{")) {
    enter_region();
    Node *node = compound_stmt(rest, tok->next);
    leave_region(false);
    return node;
  }

  return expr_stmt(rest, tok);
}

// compound-stmt = (typedef | declaration | stmt)* "}"
static Node *compound_stmt(Token **rest, Token *tok) {
  Node *node = new_node(ND_BLOCK, tok);
  Node head = {};
  Node *cur = &head;

  enter_scope();

  while (!equal(tok, "}")) {
    if (equal(tok, "__wcc_pragma_pack__")) {
      pragma_pack_align = tok->next->val;
      tok = tok->next->next;
      continue;
    }
    if (equal(tok, "_Static_assert")) {
      static_assert_decl(&tok, tok);
      continue;
    }

    if (is_typename(tok) && !equal(tok->next, ":")) {
      VarAttr attr = {};
      Type *basety = declspec(&tok, tok, &attr);

      if (attr.is_typedef) {
        tok = parse_typedef(tok, basety, &attr, &cur);
        continue;
      }

      if (attr.is_extern) {
        tok = external_declarators(tok, basety, &attr);
        continue;
      }

      cur = cur->next = declaration(&tok, tok, basety, &attr);
    } else {
      cur = cur->next = stmt(&tok, tok);
    }
    add_type(cur);
  }

  leave_scope();

  node->body = head.next;
  *rest = tok->next;
  return node;
}

// expr-stmt = expr? ";"
static Node *expr_stmt(Token **rest, Token *tok) {
  if (equal(tok, ";")) {
    *rest = tok->next;
    return new_node(ND_BLOCK, tok);
  }

  Node *node = new_node(ND_EXPR_STMT, tok);
  node->lhs = expr(&tok, tok);
  *rest = skip(tok, ";");
  return node;
}

// expr = assign ("," expr)?
static Node *expr(Token **rest, Token *tok) {
  Node *node = assign(&tok, tok);

  if (equal(tok, ","))
    return new_binary(ND_COMMA, node, expr(rest, tok->next), tok);

  *rest = tok;
  return node;
}

static int64_t eval(Node *node) {
  return eval2(node, NULL);
}

// Evaluate a given node as a constant expression.
//
// A constant expression is either just a number or ptr+n where ptr
// is a pointer to a global variable and n is a postiive/negative
// number. The latter form is accepted only as an initialization
// expression for a global variable.
static int64_t wrap_to_type(uint64_t val, Type *ty) {
  if (ty->kind == TY_BOOL)
    return val != 0;
  switch (ty->size) {
  case 1: return ty->is_unsigned ? (int64_t)(uint8_t)val : (int64_t)(int8_t)val;
  case 2: return ty->is_unsigned ? (int64_t)(uint16_t)val : (int64_t)(int16_t)val;
  case 4: return ty->is_unsigned ? (int64_t)(uint32_t)val : (int64_t)(int32_t)val;
  }
  return (int64_t)val;
}

static bool eval_truth(Node *node) {
  add_type(node);
  if (is_flonum(node->ty))
    return eval_double(node) != 0;
  char **label = NULL;
  int64_t val = eval2(node, &label);
  return label || val != 0;
}

static Node *first_address_of_label(Node *node) {
  Node *first = node;
  for (Node *other = gotos; other; other = other->goto_next)
    if (other->kind == ND_LABEL_VAL && !strcmp(other->label, node->label))
      first = other;
  return first;
}

static bool names_same_object(char **a, char **b) {
  return a == b || (a && b && *a && *b && !strcmp(*a, *b));
}

static bool eval_comparison(Node *node) {
  if (is_flonum(node->lhs->ty)) {
    double lhs = eval_double(node->lhs);
    double rhs = eval_double(node->rhs);
    switch (node->kind) {
    case ND_EQ: return lhs == rhs;
    case ND_NE: return lhs != rhs;
    case ND_LT: return lhs < rhs;
    default: return lhs <= rhs;
    }
  }
  char **lhs_label = NULL;
  char **rhs_label = NULL;
  int64_t lhs = eval2(node->lhs, &lhs_label);
  int64_t rhs = eval2(node->rhs, &rhs_label);
  bool is_unsigned = node->lhs->ty->is_unsigned;
  if (!names_same_object(lhs_label, rhs_label)) {
    if (node->kind != ND_EQ && node->kind != ND_NE)
      error_tok(node->tok, "not a compile-time constant");
    return node->kind == ND_NE;
  }
  switch (node->kind) {
  case ND_EQ: return lhs == rhs;
  case ND_NE: return lhs != rhs;
  case ND_LT: return is_unsigned ? (uint64_t)lhs < (uint64_t)rhs : lhs < rhs;
  default: return is_unsigned ? (uint64_t)lhs <= (uint64_t)rhs : lhs <= rhs;
  }
}

static int64_t eval_pointer_difference(Node *node) {
  char **lhs_label = NULL;
  char **rhs_label = NULL;
  int64_t lhs = eval2(node->lhs, &lhs_label);
  int64_t rhs = eval2(node->rhs, &rhs_label);
  if (!names_same_object(lhs_label, rhs_label))
    error_tok(node->tok, "not a compile-time constant");
  return wrap_to_type((uint64_t)lhs - (uint64_t)rhs, node->ty);
}

static int64_t eval_division(Node *node) {
  int64_t lhs = eval(node->lhs);
  int64_t rhs = eval(node->rhs);
  if (rhs == 0)
    error_tok(node->tok, "division by zero in a constant expression");
  if (node->ty->is_unsigned)
    return node->kind == ND_DIV ? (int64_t)((uint64_t)lhs / (uint64_t)rhs)
                                : (int64_t)((uint64_t)lhs % (uint64_t)rhs);
  if (rhs == -1)
    return node->kind == ND_DIV ? wrap_to_type(-(uint64_t)lhs, node->ty) : 0;
  return node->kind == ND_DIV ? lhs / rhs : lhs % rhs;
}

static int64_t eval_shift(Node *node) {
  int64_t lhs = eval(node->lhs);
  int64_t count = eval(node->rhs);
  if (count < 0 || count >= node->ty->size * 8)
    error_tok(node->tok, "a constant shift past the width of its type");
  if (node->kind == ND_SHL)
    return wrap_to_type((uint64_t)lhs << count, node->ty);
  return node->ty->is_unsigned ? (int64_t)((uint64_t)lhs >> count) : lhs >> count;
}

static int64_t saturate_to_int64(double val) {
  if (val >= 9223372036854775808.0)
    return INT64_MAX;
  return val >= -9223372036854775808.0 ? (int64_t)val : val < 0 ? INT64_MIN : 0;
}

static uint64_t saturate_to_uint64(double val) {
  if (val >= 18446744073709551616.0)
    return UINT64_MAX;
  return val >= 9223372036854775808.0 ? (uint64_t)val : (uint64_t)saturate_to_int64(val);
}

static int64_t eval_cast(Node *node, char ***label) {
  if (is_flonum(node->lhs->ty)) {
    double val = eval_double(node->lhs);
    if (node->ty->kind == TY_BOOL)
      return val != 0;
    bool is_wide_unsigned = node->ty->is_unsigned && node->ty->size == 8;
    return wrap_to_type(is_wide_unsigned ? saturate_to_uint64(val) : (uint64_t)saturate_to_int64(val), node->ty);
  }
  if (node->ty->kind == TY_BOOL)
    return eval_truth(node->lhs);
  int64_t val = eval2(node->lhs, label);
  return is_integer(node->ty) ? wrap_to_type((uint64_t)val, node->ty) : val;
}

static uint64_t swap_bytes(uint64_t val, int size) {
  uint64_t swapped = 0;
  for (int i = 0; i < size; i++)
    swapped = swapped << 8 | (val >> 8 * i & 0xff);
  return swapped;
}

static int64_t eval2(Node *node, char ***label) {
  add_type(node);

  if (is_flonum(node->ty))
    return eval_double(node);

  if (node->ty->kind == TY_INT128 && node->kind != ND_CAST && node->kind != ND_NUM)
    error_tok(node->tok, "constant arithmetic on 128-bit integers is not supported");

  switch (node->kind) {
  case ND_ADD:
    return wrap_to_type((uint64_t)eval2(node->lhs, label) + (uint64_t)eval(node->rhs), node->ty);
  case ND_SUB:
    if (node->lhs->ty->base && node->rhs->ty->base)
      return eval_pointer_difference(node);
    return wrap_to_type((uint64_t)eval2(node->lhs, label) - (uint64_t)eval(node->rhs), node->ty);
  case ND_MUL:
    return wrap_to_type((uint64_t)eval(node->lhs) * (uint64_t)eval(node->rhs), node->ty);
  case ND_DIV:
  case ND_MOD:
    return eval_division(node);
  case ND_NEG:
    return wrap_to_type(-(uint64_t)eval(node->lhs), node->ty);
  case ND_BITAND:
    return eval(node->lhs) & eval(node->rhs);
  case ND_BITOR:
    return eval(node->lhs) | eval(node->rhs);
  case ND_BITXOR:
    return eval(node->lhs) ^ eval(node->rhs);
  case ND_SHL:
  case ND_SHR:
    return eval_shift(node);
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
    return eval_comparison(node);
  case ND_COND:
    return eval_truth(node->cond) ? eval2(node->then, label) : eval2(node->els, label);
  case ND_COMMA:
    return eval2(node->rhs, label);
  case ND_NOT:
    return !eval_truth(node->lhs);
  case ND_BITNOT:
    return wrap_to_type(~(uint64_t)eval(node->lhs), node->ty);
  case ND_BSWAP:
    return wrap_to_type(swap_bytes(eval(node->lhs), node->ty->size), node->ty);
  case ND_LOGAND:
    return eval_truth(node->lhs) && eval_truth(node->rhs);
  case ND_LOGOR:
    return eval_truth(node->lhs) || eval_truth(node->rhs);
  case ND_CAST:
    return eval_cast(node, label);
  case ND_ADDR:
    return eval_rval(node->lhs, label);
  case ND_LABEL_VAL:
    if (!label)
      error_tok(node->tok, "not a compile-time constant");
    *label = &first_address_of_label(node)->unique_label;
    eval_gave_label = true;
    return 0;
  case ND_DEREF:
    if (node->ty->kind != TY_ARRAY && node->ty->kind != TY_FUNC)
      error_tok(node->tok, "not a compile-time constant");
    return eval2(node->lhs, label);
  case ND_MEMBER:
    if (node->ty->kind != TY_ARRAY)
      error_tok(node->tok, "invalid initializer");
    return eval_rval(node->lhs, label) + node->member->offset;
  case ND_VAR:
    if (!label || node->var->is_local)
      error_tok(node->tok, "not a compile-time constant");
    if (node->var->ty->kind != TY_ARRAY && node->var->ty->kind != TY_FUNC)
      error_tok(node->tok, "invalid initializer");
    *label = &node->var->name;
    return 0;
  case ND_NUM:
    return node->val;
  }

  error_tok(node->tok, "not a compile-time constant");
}

static int64_t eval_rval(Node *node, char ***label) {
  switch (node->kind) {
  case ND_VAR:
    if (!label || node->var->is_local)
      error_tok(node->tok, "not a compile-time constant");
    *label = &node->var->name;
    return 0;
  case ND_DEREF:
    return eval2(node->lhs, label);
  case ND_MEMBER:
    return eval_rval(node->lhs, label) + node->member->offset;
  }

  error_tok(node->tok, "invalid initializer");
}

static bool is_const_place(Node *node) {
  switch (node->kind) {
  case ND_MEMBER:
    return is_const_place(node->lhs);
  case ND_DEREF:
    return is_const_expr(node->lhs);
  }
  return false;
}

static bool is_const_expr(Node *node) {
  add_type(node);

  switch (node->kind) {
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
  case ND_LOGAND:
  case ND_LOGOR:
    return is_const_expr(node->lhs) && is_const_expr(node->rhs);
  case ND_COND:
    if (!is_const_expr(node->cond))
      return false;
    return is_const_expr(eval_truth(node->cond) ? node->then : node->els);
  case ND_COMMA:
    return is_const_expr(node->rhs);
  case ND_NEG:
  case ND_NOT:
  case ND_BITNOT:
  case ND_FABS:
  case ND_BSWAP:
  case ND_CAST:
    return is_const_expr(node->lhs);
  case ND_ADDR:
    return is_const_place(node->lhs);
  case ND_MEMBER:
  case ND_DEREF:
    return node->ty->kind == TY_ARRAY && is_const_place(node);
  case ND_NUM:
    return true;
  }

  return false;
}

int64_t const_expr(Token **rest, Token *tok) {
  Node *node = conditional(rest, tok);
  return eval(node);
}

static double eval_double_operation(Node *node) {
  switch (node->kind) {
  case ND_ADD:
    return eval_double(node->lhs) + eval_double(node->rhs);
  case ND_SUB:
    return eval_double(node->lhs) - eval_double(node->rhs);
  case ND_MUL:
    return eval_double(node->lhs) * eval_double(node->rhs);
  case ND_DIV:
    return eval_double(node->lhs) / eval_double(node->rhs);
  case ND_NEG:
    return -eval_double(node->lhs);
  case ND_FABS:
    return fabs(eval_double(node->lhs));
  case ND_COND:
    return eval_truth(node->cond) ? eval_double(node->then) : eval_double(node->els);
  case ND_COMMA:
    return eval_double(node->rhs);
  case ND_CAST:
    return eval_double(node->lhs);
  case ND_NUM:
    return node->fval;
  }

  error_tok(node->tok, "not a compile-time constant");
}

static double eval_double(Node *node) {
  add_type(node);

  if (is_integer(node->ty)) {
    if (node->ty->is_unsigned)
      return (uint64_t)eval(node);
    return eval(node);
  }

  double val = eval_double_operation(node);
  return node->ty->kind == TY_FLOAT ? (float)val : val;
}

static Node *atomic_update(Node *binary, bool yields_old) {
  add_type(binary->lhs);
  add_type(binary->rhs);
  Token *tok = binary->tok;
  Node head = {};
  Node *cur = &head;

  Obj *addr = new_lvar("", pointer_to(binary->lhs->ty));
  Obj *val = new_lvar("", without_atomic(binary->rhs->ty));
  Obj *old = new_lvar("", without_atomic(binary->lhs->ty));
  Obj *new = new_lvar("", without_atomic(binary->lhs->ty));

  cur = cur->next =
    new_unary(ND_EXPR_STMT,
              new_binary(ND_ASSIGN, new_var_node(addr, tok),
                         new_unary(ND_ADDR, binary->lhs, tok), tok),
              tok);

  cur = cur->next =
    new_unary(ND_EXPR_STMT,
              new_binary(ND_ASSIGN, new_var_node(val, tok), binary->rhs, tok),
              tok);

  cur = cur->next =
    new_unary(ND_EXPR_STMT,
              new_binary(ND_ASSIGN, new_var_node(old, tok),
                         new_unary(ND_DEREF, new_var_node(addr, tok), tok), tok),
              tok);

  Node *loop = new_node(ND_DO, tok);
  loop->brk_label = new_unique_name();
  loop->cont_label = new_unique_name();

  Node *body = new_binary(ND_ASSIGN,
                          new_var_node(new, tok),
                          new_binary(binary->kind, new_var_node(old, tok),
                                     new_var_node(val, tok), tok),
                          tok);

  loop->then = new_node(ND_BLOCK, tok);
  loop->then->body = new_unary(ND_EXPR_STMT, body, tok);

  Node *cas = new_node(ND_CAS, tok);
  cas->cas_addr = new_var_node(addr, tok);
  cas->cas_old = new_unary(ND_ADDR, new_var_node(old, tok), tok);
  cas->cas_new = new_var_node(new, tok);
  loop->cond = new_unary(ND_NOT, cas, tok);

  cur = cur->next = loop;
  cur = cur->next = new_unary(ND_EXPR_STMT, new_var_node(yields_old ? old : new, tok), tok);

  Node *node = new_node(ND_STMT_EXPR, tok);
  node->body = head.next;
  return node;
}

// Convert op= operators to expressions containing an assignment.
//
// In general, `A op= C` is converted to ``tmp = &A, *tmp = *tmp op B`.
// However, if a given expression is of form `A.x op= C`, the input is
// converted to `tmp = &A, (*tmp).x = (*tmp).x op C` to handle assignments
// to bitfields.
static Node *to_assign(Node *binary) {
  add_type(binary->lhs);
  add_type(binary->rhs);
  Token *tok = binary->tok;

  if (binary->lhs->ty->is_atomic)
    return atomic_update(binary, false);

  // A plain local variable needs no pointer to be assigned twice: naming it again
  // costs nothing and has no side effect, so "A op= B" is directly "A = A op B".
  // The general form takes A's address into a temporary, which is what makes the
  // variable look like one whose address escapes -- and it would then have to stay
  // in the frame for no reason. "++x", "x += 1" and "x = x + 1" all arrive here.
  Type *lt = binary->lhs->ty;
  if (binary->lhs->kind == ND_VAR && binary->lhs->var->is_local &&
      lt->kind != TY_STRUCT && lt->kind != TY_UNION && lt->kind != TY_ARRAY &&
      lt->kind != TY_VLA) {
    Node *again = new_var_node(binary->lhs->var, tok);
    again->ty = binary->lhs->ty;
    return new_binary(ND_ASSIGN, binary->lhs,
                      new_binary(binary->kind, again, binary->rhs, tok), tok);
  }

  // Convert `A.x op= C` to `tmp = &A, (*tmp).x = (*tmp).x op C`.
  if (binary->lhs->kind == ND_MEMBER && !lt->is_atomic) {
    Obj *var = new_lvar("", pointer_to(binary->lhs->lhs->ty));

    Node *expr1 = new_binary(ND_ASSIGN, new_var_node(var, tok),
                             new_unary(ND_ADDR, binary->lhs->lhs, tok), tok);

    Node *expr2 = new_unary(ND_MEMBER,
                            new_unary(ND_DEREF, new_var_node(var, tok), tok),
                            tok);
    expr2->member = binary->lhs->member;

    Node *expr3 = new_unary(ND_MEMBER,
                            new_unary(ND_DEREF, new_var_node(var, tok), tok),
                            tok);
    expr3->member = binary->lhs->member;

    Node *expr4 = new_binary(ND_ASSIGN, expr2,
                             new_binary(binary->kind, expr3, binary->rhs, tok),
                             tok);

    return new_binary(ND_COMMA, expr1, expr4, tok);
  }

  // Convert `A op= B` to ``tmp = &A, *tmp = *tmp op B`.
  Obj *var = new_lvar("", pointer_to(binary->lhs->ty));

  Node *expr1 = new_binary(ND_ASSIGN, new_var_node(var, tok),
                           new_unary(ND_ADDR, binary->lhs, tok), tok);

  Node *expr2 =
    new_binary(ND_ASSIGN,
               new_unary(ND_DEREF, new_var_node(var, tok), tok),
               new_binary(binary->kind,
                          new_unary(ND_DEREF, new_var_node(var, tok), tok),
                          binary->rhs,
                          tok),
               tok);

  return new_binary(ND_COMMA, expr1, expr2, tok);
}

// assign    = conditional (assign-op assign)?
// assign-op = "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "&=" | "|=" | "^="
//           | "<<=" | ">>="
static Node *assign(Token **rest, Token *tok) {
  Node *node = conditional(&tok, tok);

  if (equal(tok, "="))
    return new_binary(ND_ASSIGN, node, assign(rest, tok->next), tok);

  if (equal(tok, "+="))
    return to_assign(new_add(node, assign(rest, tok->next), tok));

  if (equal(tok, "-="))
    return to_assign(new_sub(node, assign(rest, tok->next), tok));

  if (equal(tok, "*="))
    return to_assign(new_binary(ND_MUL, node, assign(rest, tok->next), tok));

  if (equal(tok, "/="))
    return to_assign(new_binary(ND_DIV, node, assign(rest, tok->next), tok));

  if (equal(tok, "%="))
    return to_assign(new_binary(ND_MOD, node, assign(rest, tok->next), tok));

  if (equal(tok, "&="))
    return to_assign(new_binary(ND_BITAND, node, assign(rest, tok->next), tok));

  if (equal(tok, "|="))
    return to_assign(new_binary(ND_BITOR, node, assign(rest, tok->next), tok));

  if (equal(tok, "^="))
    return to_assign(new_binary(ND_BITXOR, node, assign(rest, tok->next), tok));

  if (equal(tok, "<<="))
    return to_assign(new_binary(ND_SHL, node, assign(rest, tok->next), tok));

  if (equal(tok, ">>="))
    return to_assign(new_binary(ND_SHR, node, assign(rest, tok->next), tok));

  *rest = tok;
  return node;
}

// conditional = logor ("?" expr? ":" conditional)?
static Node *conditional(Token **rest, Token *tok) {
  Node *cond = logor(&tok, tok);

  if (!equal(tok, "?")) {
    *rest = tok;
    return cond;
  }

  if (equal(tok->next, ":")) {
    // [GNU] Compile `a ?: b` as `tmp = a, tmp ? tmp : b`.
    add_type(cond);
    Obj *var = new_lvar("", cond->ty);
    Node *lhs = new_binary(ND_ASSIGN, new_var_node(var, tok), cond, tok);
    Node *rhs = new_node(ND_COND, tok);
    rhs->cond = new_var_node(var, tok);
    rhs->then = new_var_node(var, tok);
    rhs->els = conditional(rest, tok->next->next);
    return new_binary(ND_COMMA, lhs, rhs, tok);
  }

  Node *node = new_node(ND_COND, tok);
  node->cond = cond;
  node->then = expr(&tok, tok->next);
  tok = skip(tok, ":");
  node->els = conditional(rest, tok);
  return node;
}

// logor = logand ("||" logand)*
static Node *logor(Token **rest, Token *tok) {
  Node *node = logand(&tok, tok);
  while (equal(tok, "||")) {
    Token *start = tok;
    node = new_binary(ND_LOGOR, node, logand(&tok, tok->next), start);
  }
  *rest = tok;
  return node;
}

// logand = bitor ("&&" bitor)*
static Node *logand(Token **rest, Token *tok) {
  Node *node = bitor(&tok, tok);
  while (equal(tok, "&&")) {
    Token *start = tok;
    node = new_binary(ND_LOGAND, node, bitor(&tok, tok->next), start);
  }
  *rest = tok;
  return node;
}

// bitor = bitxor ("|" bitxor)*
static Node *bitor(Token **rest, Token *tok) {
  Node *node = bitxor(&tok, tok);
  while (equal(tok, "|")) {
    Token *start = tok;
    node = new_binary(ND_BITOR, node, bitxor(&tok, tok->next), start);
  }
  *rest = tok;
  return node;
}

// bitxor = bitand ("^" bitand)*
static Node *bitxor(Token **rest, Token *tok) {
  Node *node = bitand(&tok, tok);
  while (equal(tok, "^")) {
    Token *start = tok;
    node = new_binary(ND_BITXOR, node, bitand(&tok, tok->next), start);
  }
  *rest = tok;
  return node;
}

// bitand = equality ("&" equality)*
static Node *bitand(Token **rest, Token *tok) {
  Node *node = equality(&tok, tok);
  while (equal(tok, "&")) {
    Token *start = tok;
    node = new_binary(ND_BITAND, node, equality(&tok, tok->next), start);
  }
  *rest = tok;
  return node;
}

// equality = relational ("==" relational | "!=" relational)*
static Node *equality(Token **rest, Token *tok) {
  Node *node = relational(&tok, tok);

  for (;;) {
    Token *start = tok;

    if (equal(tok, "==")) {
      node = new_binary(ND_EQ, node, relational(&tok, tok->next), start);
      continue;
    }

    if (equal(tok, "!=")) {
      node = new_binary(ND_NE, node, relational(&tok, tok->next), start);
      continue;
    }

    *rest = tok;
    return node;
  }
}

// relational = shift ("<" shift | "<=" shift | ">" shift | ">=" shift)*
static Node *relational(Token **rest, Token *tok) {
  Node *node = shift(&tok, tok);

  for (;;) {
    Token *start = tok;

    if (equal(tok, "<")) {
      node = new_binary(ND_LT, node, shift(&tok, tok->next), start);
      continue;
    }

    if (equal(tok, "<=")) {
      node = new_binary(ND_LE, node, shift(&tok, tok->next), start);
      continue;
    }

    if (equal(tok, ">")) {
      node = new_binary(ND_LT, shift(&tok, tok->next), node, start);
      continue;
    }

    if (equal(tok, ">=")) {
      node = new_binary(ND_LE, shift(&tok, tok->next), node, start);
      continue;
    }

    *rest = tok;
    return node;
  }
}

// shift = add ("<<" add | ">>" add)*
static Node *shift(Token **rest, Token *tok) {
  Node *node = add(&tok, tok);

  for (;;) {
    Token *start = tok;

    if (equal(tok, "<<")) {
      node = new_binary(ND_SHL, node, add(&tok, tok->next), start);
      continue;
    }

    if (equal(tok, ">>")) {
      node = new_binary(ND_SHR, node, add(&tok, tok->next), start);
      continue;
    }

    *rest = tok;
    return node;
  }
}

static void require_complete_pointee(Type *ty, Token *tok) {
  if (ty->base && ty->base->size < 0)
    error_tok(tok, "arithmetic on a pointer to an incomplete type");
}

// In C, `+` operator is overloaded to perform the pointer arithmetic.
// If p is a pointer, p+n adds not n but sizeof(*p)*n to the value of p,
// so that p+n points to the location n elements (not bytes) ahead of p.
// In other words, we need to scale an integer value before adding to a
// pointer value. This function takes care of the scaling.
static Node *new_add(Node *lhs, Node *rhs, Token *tok) {
  add_type(lhs);
  add_type(rhs);

  if (is_numeric(lhs->ty) && is_numeric(rhs->ty))
    return new_binary(ND_ADD, lhs, rhs, tok);

  if (lhs->ty->base && rhs->ty->base)
    error_tok(tok, "invalid operands");

  if (!lhs->ty->base && rhs->ty->base) {
    Node *tmp = lhs;
    lhs = rhs;
    rhs = tmp;
  }

  if (!lhs->ty->base || !is_integer(rhs->ty))
    error_tok(tok, "invalid operands");
  require_complete_pointee(lhs->ty, tok);
  rhs = widen_ptr_index(rhs);

  if (lhs->ty->base->kind == TY_VLA) {
    rhs = new_binary(ND_MUL, rhs, new_var_node(lhs->ty->base->vla_size, tok), tok);
    return new_binary(ND_ADD, lhs, rhs, tok);
  }

  // ptr + num
  // On 32-bit targets (wasm32), keep the 32-bit stride so 32-bit indices do not
  // pay for 64-bit widening inside a 32-bit linear memory. On 64-bit targets,
  // widen `rhs` by signedness and scale in 64 bits so offsets past 2 GiB do not
  // truncate in 32-bit multiplication.
  rhs = new_binary(ND_MUL, rhs, new_ptr_scale(lhs->ty->base->size, tok), tok);
  return new_binary(ND_ADD, lhs, rhs, tok);
}

// Like `+`, `-` is overloaded for the pointer type.
static Node *pointee_size(Type *lhs, Type *rhs, Type *difference, Token *tok) {
  Type *pointee = rhs->base->kind == TY_VLA ? rhs->base : lhs->base;
  if (pointee->kind == TY_VLA)
    return new_cast(new_var_node(pointee->vla_size, tok), difference);
  return new_ptr_scale(pointee->size, tok);
}

static Node *new_sub(Node *lhs, Node *rhs, Token *tok) {
  add_type(lhs);
  add_type(rhs);

  if (is_numeric(lhs->ty) && is_numeric(rhs->ty))
    return new_binary(ND_SUB, lhs, rhs, tok);

  require_complete_pointee(lhs->ty, tok);

  if (lhs->ty->base && lhs->ty->base->kind == TY_VLA && is_integer(rhs->ty)) {
    rhs = widen_ptr_index(rhs);
    rhs = new_binary(ND_MUL, rhs, new_var_node(lhs->ty->base->vla_size, tok), tok);
    add_type(rhs);
    Node *node = new_binary(ND_SUB, lhs, rhs, tok);
    node->ty = lhs->ty;
    return node;
  }

  if (lhs->ty->base && is_integer(rhs->ty)) {
    rhs = widen_ptr_index(rhs);
    rhs = new_binary(ND_MUL, rhs, new_ptr_scale(lhs->ty->base->size, tok), tok);
    add_type(rhs);
    Node *node = new_binary(ND_SUB, lhs, rhs, tok);
    node->ty = lhs->ty;
    return node;
  }

  if (lhs->ty->base && rhs->ty->base) {
    Node *node = new_binary(ND_SUB, lhs, rhs, tok);
    node->ty = target.ptr_size == 8 ? (target.long_size == 8 ? ty_long : ty_llong) : ty_long;
    return new_binary(ND_DIV, node, pointee_size(lhs->ty, rhs->ty, node->ty, tok), tok);
  }

  error_tok(tok, "invalid operands");
}

// add = mul ("+" mul | "-" mul)*
static Node *add(Token **rest, Token *tok) {
  Node *node = mul(&tok, tok);

  for (;;) {
    Token *start = tok;

    if (equal(tok, "+")) {
      node = new_add(node, mul(&tok, tok->next), start);
      continue;
    }

    if (equal(tok, "-")) {
      node = new_sub(node, mul(&tok, tok->next), start);
      continue;
    }

    *rest = tok;
    return node;
  }
}

// mul = cast ("*" cast | "/" cast | "%" cast)*
static Node *mul(Token **rest, Token *tok) {
  Node *node = cast(&tok, tok);

  for (;;) {
    Token *start = tok;

    if (equal(tok, "*")) {
      node = new_binary(ND_MUL, node, cast(&tok, tok->next), start);
      continue;
    }

    if (equal(tok, "/")) {
      node = new_binary(ND_DIV, node, cast(&tok, tok->next), start);
      continue;
    }

    if (equal(tok, "%")) {
      node = new_binary(ND_MOD, node, cast(&tok, tok->next), start);
      continue;
    }

    *rest = tok;
    return node;
  }
}

// cast = "(" type-name ")" cast | unary
static Node *cast(Token **rest, Token *tok) {
  if (equal(tok, "(") && is_typename(tok->next)) {
    Token *start = tok;
    Type *ty = typename(&tok, tok->next);
    tok = skip(tok, ")");

    if (equal(tok, "{"))
      return unary(rest, start);

    Node *node = new_cast(cast(rest, tok), ty);
    node->tok = start;
    return node;
  }

  return unary(rest, tok);
}

// unary = ("+" | "-" | "*" | "&" | "!" | "~") cast
//       | ("++" | "--") unary
//       | "&&" ident
//       | postfix
static Node *unary(Token **rest, Token *tok) {
  if (equal(tok, "+")) {
    Node *operand = cast(rest, tok->next);
    add_type(operand);
    return is_integer(operand->ty) ? promote_integer(operand) : operand;
  }

  if (equal(tok, "-"))
    return new_unary(ND_NEG, cast(rest, tok->next), tok);

  if (equal(tok, "&")) {
    Node *lhs = cast(rest, tok->next);
    add_type(lhs);
    if (lhs->kind == ND_MEMBER && lhs->member->is_bitfield)
      error_tok(tok, "cannot take address of bitfield");
    return new_unary(ND_ADDR, lhs, tok);
  }

  if (equal(tok, "*")) {
    // [https://www.sigbus.info/n1570#6.5.3.2p4] This is an oddity
    // in the C spec, but dereferencing a function shouldn't do
    // anything. If foo is a function, `*foo`, `**foo` or `*****foo`
    // are all equivalent to just `foo`.
    Node *node = cast(rest, tok->next);
    add_type(node);
    if (node->ty->kind == TY_FUNC)
      return node;
    return new_unary(ND_DEREF, node, tok);
  }

  if (equal(tok, "!"))
    return new_unary(ND_NOT, cast(rest, tok->next), tok);

  if (equal(tok, "~"))
    return new_unary(ND_BITNOT, cast(rest, tok->next), tok);

  if (equal(tok, "++"))
    return to_assign(new_add(unary(rest, tok->next), new_num(1, tok), tok));

  if (equal(tok, "--"))
    return to_assign(new_sub(unary(rest, tok->next), new_num(1, tok), tok));

  // [GNU] labels-as-values
  if (equal(tok, "&&")) {
    Node *node = new_node(ND_LABEL_VAL, tok);
    node->label = get_ident(tok->next);
    node->goto_next = gotos;
    gotos = node;
    *rest = tok->next->next;
    return node;
  }

  return postfix(rest, tok);
}

static int bit_field_width(Token **rest, Token *tok, Member *mem) {
  Token *start = tok;
  int64_t width = const_expr(rest, tok);
  if (!is_integer(mem->ty))
    error_tok(start, "a bit-field needs an integer type");
  int limit = mem->ty->kind == TY_BOOL ? 1 : mem->ty->size * 8;
  if (width < 0 || width > limit || (width == 0 && mem->name))
    error_tok(start, "invalid bit-field width");
  return width;
}

static void check_member_type(Member *mem, Token *tok) {
  if (mem->name)
    tok = mem->name;
  if (mem->ty->kind == TY_VLA)
    error_tok(tok, "a variable length array cannot be a member");
  if (mem->ty->kind == TY_FUNC)
    error_tok(tok, "a function cannot be a member");
  bool is_flexible_array = !mem->next && mem->ty->kind == TY_ARRAY && mem->ty->array_len < 0;
  if (mem->ty->kind == TY_VOID || (mem->ty->size < 0 && !is_flexible_array))
    error_tok(tok, "member has incomplete type");
}

// struct-members = (declspec declarator (","  declarator)* ";")*
static void struct_members(Token **rest, Token *tok, Type *ty) {
  Member head = {};
  Member *cur = &head;
  int idx = 0;

  while (!equal(tok, "}")) {
    if (equal(tok, "_Static_assert")) {
      static_assert_decl(&tok, tok);
      continue;
    }

    VarAttr shared_attr = {};
    Type *basety = declspec(&tok, tok, &shared_attr);
    bool first = true;

    if ((basety->kind == TY_STRUCT || basety->kind == TY_UNION) &&
        consume(&tok, tok, ";")) {
      Member *mem = zeroed(sizeof(Member));
      mem->ty = basety;
      mem->idx = idx++;
      mem->explicit_align = shared_attr.align;
      cur = cur->next = mem;
      continue;
    }

    while (!consume(&tok, tok, ";")) {
      if (!first)
        tok = skip(tok, ",");
      first = false;

      Member *mem = zeroed(sizeof(Member));
      mem->ty = declarator(&tok, tok, basety);
      mem->name = mem->ty->name;
      mem->idx = idx++;

      if (consume(&tok, tok, ":")) {
        mem->is_bitfield = true;
        mem->bit_width = bit_field_width(&tok, tok, mem);
      }

      VarAttr attr = shared_attr;
      Type layout = {};
      tok = attribute_list(tok, &layout, &attr);
      mem->explicit_align = attr.align;
      mem->is_packed = layout.is_packed;

      cur = cur->next = mem;
    }
  }

  for (Member *mem = head.next; mem; mem = mem->next)
    check_member_type(mem, tok);

  // If the last element is an array of incomplete type, it's
  // called a "flexible array member". It should behave as if
  // if were a zero-sized array.
  if (cur != &head && cur->ty->kind == TY_ARRAY && cur->ty->array_len < 0) {
    cur->ty = array_of(cur->ty->base, 0);
    ty->is_flexible = true;
  }

  *rest = tok->next;
  ty->members = head.next;
}

static bool attr_is(Token *tok, char *name) {
  int len = strlen(name);
  if (equal(tok, name))
    return true;
  return tok->len == len + 4 && !strncmp(tok->loc, "__", 2) &&
         !strncmp(tok->loc + 2, name, len) && !strncmp(tok->loc + 2 + len, "__", 2);
}

static bool attr_among(Token *tok, char **names, int count) {
  for (int i = 0; i < count; i++)
    if (attr_is(tok, names[i]))
      return true;
  return false;
}

static char *annotation_attrs[] = {
  "artificial", "assume_aligned", "alloc_align", "alloc_size",
  "const", "deprecated", "fallthrough", "flatten", "format", "format_arg", "hot", "leaf",
  "malloc", "may_alias", "maybe_unused", "nodebug", "nonnull", "nonstring",
  "nothrow", "pure", "returns_nonnull", "returns_twice", "sentinel", "tls_model", "unused",
  "visibility", "warn_unused_result",
};

static char *unsupported_attrs[] = {
  "cleanup", "common", "constructor", "destructor", "ext_vector_type", "gnu_inline", "ifunc",
  "interrupt", "mode", "ms_struct", "naked", "scalar_storage_order", "section",
  "transparent_union", "vector_size", "weakref",
};

#define ATTR_AMONG(tok, names) attr_among(tok, names, sizeof(names) / sizeof(*names))

// Skip a parenthesised group, whatever is inside it. An ignored attribute's
// arguments are still tokens, and a string with a comma in it must not be read as
// two arguments.
static Token *skip_parens(Token *tok) {
  for (int depth = 0;; tok = tok->next) {
    if (tok->kind == TK_EOF)
      error_tok(tok, "unclosed attribute");
    if (equal(tok, "("))
      depth++;
    else if (equal(tok, ")") && !--depth)
      return tok->next;
  }
}

// attribute = ("__attribute__" "(" "(" attr ("," attr)* ")" ")")*
//
// The same list sits in front of a struct body and between a declarator and the
// ";" that ends its declaration, so ty (what a type attribute may change) and
// attr (what a declaration attribute may record) can each be absent.
static Token *attribute_list(Token *tok, Type *ty, VarAttr *attr) {
  while (consume(&tok, tok, "__attribute__")) {
    tok = skip(tok, "(");
    tok = skip(tok, "(");

    while (!consume(&tok, tok, ")")) {
      // Separators are optional: GCC accepts both
      // __attribute__((__nothrow__, __leaf__)) and __attribute__((__nothrow__ __leaf__)),
      // and wasi-libc's headers use both.
      consume(&tok, tok, ",");
      if (tok->kind == TK_EOF)
        error_tok(tok, "unclosed attribute");

      if (attr_is(tok, "packed")) {
        if (!ty)
          error_tok(tok, "packed is not allowed here");
        ty->is_packed = true;
        tok = tok->next;
        continue;
      }

      if (attr_is(tok, "aligned")) {
        if (!ty && !attr)
          error_tok(tok, "aligned is not allowed here");
        int align = 16;
        tok = tok->next;
        if (consume(&tok, tok, "(")) {
          align = const_expr(&tok, tok);
          tok = skip(tok, ")");
        }
        if (attr)
          attr->align = MAX(attr->align, align);
        else
          ty->align = align;
        continue;
      }

      // The name this module imports from, or exports as. See the note in
      // njvm_emit_module about where these end up.
      if (equal(tok, "__import_module__") || equal(tok, "__import_name__") ||
          equal(tok, "export_name")) {
        if (!attr)
          error_tok(tok, "%s is not allowed here", get_ident(tok));

        char *attr_name = get_ident(tok);
        char **slot;
        if (equal(tok, "__import_module__"))
          slot = &attr->import_module;
        else if (equal(tok, "__import_name__"))
          slot = &attr->import_name;
        else
          slot = &attr->export_name;

        tok = skip(tok->next, "(");
        if (tok->kind != TK_STR || tok->ty->base->kind != TY_CHAR)
          error_tok(tok, "expected a string literal");
        if (*slot)
          error_tok(tok, "duplicate %s", attr_name);

        // array_len counts the terminating NUL.
        int len = tok->ty->array_len - 1;
        char *s = calloc((size_t)len + 1, 1);
        if (!s)
          error("out of memory");
        memcpy(s, tok->str, (size_t)len);
        *slot = s;

        tok = skip(tok->next, ")");
        continue;
      }

      // GCC's alias attribute: this declaration is another name for another
      // function of the same file. It is a real mechanism here — two exports can
      // name one function — rather than an annotation, so it is recorded and
      // checked when the function indices are assigned.
      if (equal(tok, "alias") || equal(tok, "__alias__")) {
        if (!attr)
          error_tok(tok, "%s is not allowed here", get_ident(tok));
        tok = skip(tok->next, "(");
        if (tok->kind != TK_STR || tok->ty->base->kind != TY_CHAR)
          error_tok(tok, "expected a string literal");
        if (attr->alias_target)
          error_tok(tok, "duplicate alias");
        int len = tok->ty->array_len - 1;
        char *s = calloc((size_t)len + 1, 1);
        if (!s)
          error("out of memory");
        memcpy(s, tok->str, (size_t)len);
        attr->alias_target = s;
        tok = skip(tok->next, ")");
        continue;
      }

      // __attribute__((used)) is not in that list: it means "keep this definition
      // even though nothing refers to it", which matters here because the encoder
      // exports the definitions that are reachable and nothing else. wasi-libc's
      // crt uses it to name symbols a linker would otherwise drop.
      if (attr_is(tok, "used")) {
        tok = tok->next;
        if (attr)
          attr->is_used = true;
        continue;
      }

      if (equal(tok, "njvm_kernel") || equal(tok, "__njvm_kernel__")) {
        if (!attr)
          error_tok(tok, "njvm_kernel is not allowed here");
        attr->is_gpu_kernel = true;
        attr->gpu_wg_size[0] = 64;
        attr->gpu_wg_size[1] = 1;
        attr->gpu_wg_size[2] = 1;
        tok = tok->next;
        if (consume(&tok, tok, "(")) {
          attr->gpu_wg_size[0] = (uint32_t)const_expr(&tok, tok);
          if (consume(&tok, tok, ","))
            attr->gpu_wg_size[1] = (uint32_t)const_expr(&tok, tok);
          if (consume(&tok, tok, ","))
            attr->gpu_wg_size[2] = (uint32_t)const_expr(&tok, tok);
          tok = skip(tok, ")");
        }
        continue;
      }

      if (equal(tok, "njvm_shared") || equal(tok, "__njvm_shared__")) {
        if (!attr)
          error_tok(tok, "njvm_shared is not allowed here");
        attr->is_gpu_shared = true;
        tok = tok->next;
        continue;
      }

      if (attr_is(tok, "noinline")) {
        if (attr)
          attr->is_noinline = true;
        tok = tok->next;
        continue;
      }

      if (attr_is(tok, "always_inline")) {
        if (attr)
          attr->is_always_inline = true;
        tok = tok->next;
        continue;
      }

      if (attr_is(tok, "cold")) {
        if (attr)
          attr->is_cold = true;
        tok = tok->next;
        continue;
      }

      if (attr_is(tok, "noreturn") || equal(tok, "_Noreturn")) {
        if (attr)
          attr->is_noreturn = true;
        if (ty) {
          if (ty->kind == TY_FUNC)
            ty->is_noreturn = true;
          else if (ty->kind == TY_PTR && ty->base && ty->base->kind == TY_FUNC)
            ty->base->is_noreturn = true;
        }
        tok = tok->next;
        continue;
      }

      if (attr_is(tok, "weak")) {
        if (!attr)
          error_tok(tok, "weak is not allowed here");
        attr->is_weak = true;
        tok = tok->next;
        continue;
      }

      if (attr_is(tok, "musttail")) {
        if (!attr || !attr->is_statement)
          error_tok(tok, "musttail is not allowed here");
        attr->is_musttail = true;
        tok = tok->next;
        continue;
      }

      if (ATTR_AMONG(tok, unsupported_attrs))
        error_tok(tok, "unsupported attribute");

      if (!ATTR_AMONG(tok, annotation_attrs))
        warn_tok(tok, "unknown attribute ignored");

      tok = tok->next;
      if (equal(tok, "("))
        tok = skip_parens(tok);
    }

    tok = skip(tok, ")");
  }

  return tok;
}


// _Static_assert(constant-expression, "message");
//
// A declaration and not a statement: it can stand at file scope and among the
// declarations of a block, and it emits nothing. It is checked here because a C
// library uses it to assert the layout it was written against — "non-wasi data
// layout" is a header telling the compiler what it expects — and that check is
// exactly what a new frontend should be held to.
static void static_assert_decl(Token **rest, Token *tok) {
  Token *start = tok;
  tok = skip(tok->next, "(");
  int64_t cond = const_expr(&tok, tok);
  char *msg = "";
  if (consume(&tok, tok, ",")) {
    if (tok->kind != TK_STR)
      error_tok(tok, "expected a string literal");
    msg = tok->str;
    tok = tok->next;
  }
  tok = skip(tok, ")");
  *rest = skip(tok, ";");

  if (!cond)
    error_tok(start, "static assertion failed: %s", msg);
}

// What can stand in front of a declaration without being part of it: an
// __attribute__ list for the declaration that follows, or a _Static_assert, which
// is a declaration that produces nothing. Returns true when it consumed
// something.
static bool decl_prefix(Token **rest, Token *tok, VarAttr *attr) {
  if (equal(tok, "_Static_assert")) {
    static_assert_decl(rest, tok);
    return true;
  }

  if (equal(tok, "__attribute__")) {
    *rest = attribute_list(tok, NULL, attr);
    return true;
  }

  return false;
}

static bool ignores_bit_units(Type *ty, Member *mem) {
  return ty->is_packed || mem->is_packed || pragma_pack_align;
}

static int place_bit_field(Type *ty, Member *mem, int bits) {
  int unit = mem->ty->size * 8;
  if (mem->bit_width == 0)
    return align_to(bits, unit);

  bool is_dense = ignores_bit_units(ty, mem);
  if (!is_dense && bits / unit != (bits + mem->bit_width - 1) / unit)
    bits = align_to(bits, unit);
  if (mem->explicit_align && mem->explicit_align <= mem->align)
    bits = align_to(bits, mem->explicit_align * 8);

  mem->offset = is_dense ? bits / 8 : align_down(bits / 8, mem->ty->size);
  mem->bit_offset = bits - mem->offset * 8;
  return bits + mem->bit_width;
}

static int natural_alignment(Type *ty, Member *mem) {
  bool counts = mem->name || !mem->is_bitfield || target.kind == TGT_LINUX_ARM64;
  return ty->is_packed || mem->is_packed || !counts ? 1 : mem->ty->align;
}

static int place_member(Type *ty, Member *mem, int bits) {
  mem->align = MAX(mem->explicit_align, natural_alignment(ty, mem));
  if (pragma_pack_align)
    mem->align = MIN(mem->align, pragma_pack_align);

  if (mem->is_bitfield)
    return place_bit_field(ty, mem, bits);
  bits = align_to(bits, mem->align * 8);
  mem->offset = bits / 8;
  return bits + mem->ty->size * 8;
}

static Type *bit_unit(Type *ty, Member *mem) {
  bool fits = mem->bit_offset + mem->bit_width <= mem->ty->size * 8;
  if (fits && !ignores_bit_units(ty, mem))
    return mem->ty;
  Type *units[] = {ty_uchar, ty_ushort, ty_uint, ty_ullong};
  for (int i = 0; i < 4; i++) {
    int shift = MAX(0, mem->offset + units[i]->size - ty->size);
    if (shift <= mem->offset && mem->bit_offset + shift * 8 + mem->bit_width <= units[i]->size * 8) {
      mem->offset -= shift;
      mem->bit_offset += shift * 8;
      return qualify(units[i], false, mem->ty->is_volatile);
    }
  }
  return NULL;
}

static void lay_out(Type *ty) {
  int bits = 0;
  for (Member *mem = ty->members; mem; mem = mem->next) {
    int end = place_member(ty, mem, ty->kind == TY_UNION ? 0 : bits);
    bits = MAX(bits, end);
    ty->member_align = MAX(ty->member_align, mem->align);
  }
  ty->align = ty->struct_align = MAX(ty->align, ty->member_align);
  ty->size = align_to(bits, ty->align * 8) / 8;
  for (Member *mem = ty->members; mem; mem = mem->next)
    if (mem->is_bitfield)
      mem->bit_unit = bit_unit(ty, mem);
}

// struct-union-decl = attribute? ident? ("{" struct-members)?
static Type *struct_union_decl(Token **rest, Token *tok, TypeKind kind) {
  Type *ty = struct_type();
  ty->kind = kind;
  tok = attribute_list(tok, ty, NULL);

  Token *tag = NULL;
  if (tok->kind == TK_IDENT) {
    tag = tok;
    tok = tok->next;
  }

  if (tag && !equal(tok, "{")) {
    *rest = tok;

    Type *ty2 = equal(tok, ";") ? hashmap_get2(&scope->tags, tag->loc, tag->len) : find_tag(tag);
    if (ty2)
      return ty2;

    ty->size = -1;
    push_tag_scope(tag, ty);
    return ty;
  }

  tok = skip(tok, "{");

  Type *declared = tag ? hashmap_get2(&scope->tags, tag->loc, tag->len) : NULL;
  if (tag && !declared) {
    declared = struct_type();
    declared->kind = kind;
    declared->size = -1;
    push_tag_scope(tag, declared);
  }

  struct_members(&tok, tok, ty);
  *rest = attribute_list(tok, ty, NULL);
  ty->kind = kind;
  lay_out(ty);

  if (!declared)
    return ty;
  ty->incomplete_copies = declared->incomplete_copies;
  *declared = *ty;
  complete_copies(declared);
  return declared;
}

static Member *get_struct_member(Type *ty, Token *tok) {
  for (Member *mem = ty->members; mem; mem = mem->next) {
    if (!mem->name) {
      if (!mem->is_bitfield && get_struct_member(mem->ty, tok))
        return mem;
      continue;
    }

    if (mem->name->len == tok->len &&
        !strncmp(mem->name->loc, tok->loc, tok->len))
      return mem;
  }
  return NULL;
}

// Create a node representing a struct member access, such as foo.bar
// where foo is a struct and bar is a member name.
//
// C has a feature called "anonymous struct" which allows a struct to
// have another unnamed struct as a member like this:
//
//   struct { struct { int a; }; int b; } x;
//
// The members of an anonymous struct belong to the outer struct's
// member namespace. Therefore, in the above example, you can access
// member "a" of the anonymous struct as "x.a".
//
// This function takes care of anonymous structs.
static Node *struct_ref(Node *node, Token *tok) {
  add_type(node);
  if (node->ty->kind != TY_STRUCT && node->ty->kind != TY_UNION)
    error_tok(node->tok, "not a struct nor a union");

  Type *ty = node->ty;
  if (ty->size < 0)
    error_tok(tok, "member of an incomplete type");

  for (;;) {
    Member *mem = get_struct_member(ty, tok);
    if (!mem)
      error_tok(tok, "no such member");
    node = new_unary(ND_MEMBER, node, tok);
    node->member = mem;
    if (mem->name)
      break;
    ty = mem->ty;
  }
  return node;
}

static Node *bind_place(Node *place, Node **binding) {
  Token *tok = place->tok;
  bool is_member = place->kind == ND_MEMBER;
  Node *object = is_member ? place->lhs : place;
  Obj *address = new_lvar("", pointer_to(object->ty));
  *binding = new_binary(ND_ASSIGN, new_var_node(address, tok), new_unary(ND_ADDR, object, tok), tok);

  Node *bound = new_unary(ND_DEREF, new_var_node(address, tok), tok);
  if (!is_member)
    return bound;
  bound = new_unary(ND_MEMBER, bound, tok);
  bound->member = place->member;
  return bound;
}

static bool recovers_old_value(Node *place) {
  bool is_bitfield = place->kind == ND_MEMBER && place->member->is_bitfield;
  return !is_bitfield && !is_flonum(place->ty) && place->ty->kind != TY_BOOL;
}

static Node *new_inc_dec(Node *node, Token *tok, int addend) {
  add_type(node);
  if (node->ty->is_atomic)
    return new_cast(atomic_update(new_add(node, new_num(addend, tok), tok), true), node->ty);

  if (recovers_old_value(node)) {
    Node *step = to_assign(new_add(node, new_num(addend, tok), tok));
    Node *value_before = new_cast(new_add(step, new_num(-addend, tok), tok), node->ty);
    if (step->kind == ND_ASSIGN)
      value_before->postfix_assign = step;
    return value_before;
  }

  bool is_local = node->kind == ND_VAR && node->var->is_local;
  Node *binding = NULL;
  Node *place = is_local ? node : bind_place(node, &binding);
  Type *value_ty = copy_type(node->ty);
  value_ty->is_volatile = false;
  Obj *old = new_lvar("", value_ty);
  Node *save = new_binary(ND_ASSIGN, new_var_node(old, tok), place, tok);
  Node *update = new_binary(ND_ASSIGN, place,
                            new_add(new_var_node(old, tok), new_num(addend, tok), tok), tok);
  Node *result = new_binary(ND_COMMA, save,
                            new_binary(ND_COMMA, update, new_var_node(old, tok), tok), tok);
  return binding ? new_binary(ND_COMMA, binding, result, tok) : result;
}

// postfix = "(" type-name ")" "{" initializer-list "}"
//         = ident "(" func-args ")" postfix-tail*
//         | primary postfix-tail*
//
// postfix-tail = "[" expr "]"
//              | "(" func-args ")"
//              | "." ident
//              | "->" ident
//              | "++"
//              | "--"
static Node *postfix(Token **rest, Token *tok) {
  Node *node;

  if (equal(tok, "(") && is_typename(tok->next)) {
    // Compound literal. Its suffixes are its own: (int [2]){1,2}[0] is an
    // element of the literal and not a subscript of whatever follows, so this
    // produces the node and falls into the suffix loop below instead of
    // returning from here.
    Token *start = tok;
    Type *ty = typename(&tok, tok->next);
    tok = skip(tok, ")");

    if (scope->next == NULL) {
      Obj *var = new_anon_gvar(ty);
      gvar_initializer(&tok, tok, var);
      node = new_var_node(var, start);
    } else {
      Obj *var = new_lvar("", ty);
      Node *lhs = lvar_initializer(&tok, tok, var);
      Node *rhs = new_var_node(var, tok);
      node = new_binary(ND_COMMA, lhs, rhs, start);
    }
  } else {
    node = primary(&tok, tok);
  }

  for (;;) {
    if (equal(tok, "(")) {
      node = funcall(&tok, tok->next, node);
      continue;
    }

    if (equal(tok, "[")) {
      // x[y] is short for *(x+y)
      Token *start = tok;
      Node *idx = expr(&tok, tok->next);
      tok = skip(tok, "]");
      node = new_unary(ND_DEREF, new_add(node, idx, start), start);
      continue;
    }

    if (equal(tok, ".")) {
      node = struct_ref(node, tok->next);
      tok = tok->next->next;
      continue;
    }

    if (equal(tok, "->")) {
      // x->y is short for (*x).y
      node = new_unary(ND_DEREF, node, tok);
      node = struct_ref(node, tok->next);
      tok = tok->next->next;
      continue;
    }

    if (equal(tok, "++")) {
      node = new_inc_dec(node, tok, 1);
      tok = tok->next;
      continue;
    }

    if (equal(tok, "--")) {
      node = new_inc_dec(node, tok, -1);
      tok = tok->next;
      continue;
    }

    *rest = tok;
    return node;
  }
}

static Node *default_promoted(Node *arg) {
  if (arg->ty->kind == TY_FLOAT)
    return new_cast(arg, ty_double);
  if (is_integer(arg->ty))
    return promote_integer(arg);
  if (arg->ty->kind == TY_ARRAY || arg->ty->kind == TY_VLA)
    return new_cast(arg, pointer_to(arg->ty->base));
  if (arg->ty->kind == TY_FUNC)
    return new_cast(arg, pointer_to(arg->ty));
  return arg;
}

static Type *type_from_arguments(Type *oldstyle, Node *args) {
  Type head = {};
  Type *cur = &head;
  for (Node *arg = args; arg; arg = arg->next)
    cur = cur->next = copy_type(arg->ty);
  Type *ty = copy_type(oldstyle);
  ty->params = head.next;
  return ty;
}

static Obj *new_memory_slots(int count) {
  Obj *slots = new_lvar("", array_of(ty_char, 16 * count));
  slots->align = 16;
  return slots;
}

// funcall = (assign ("," assign)*)? ")"
static Node *funcall(Token **rest, Token *tok, Node *fn) {
  add_type(fn);

  if (fn->ty->kind != TY_FUNC &&
      (fn->ty->kind != TY_PTR || fn->ty->base->kind != TY_FUNC))
    error_tok(fn->tok, "not a function");

  Type *ty = (fn->ty->kind == TY_FUNC) ? fn->ty : fn->ty->base;
  Type *param_ty = ty->params;

  Node head = {};
  Node *cur = &head;

  if (ty->is_oldstyle)
    param_ty = NULL;

  while (!equal(tok, ")")) {
    if (cur != &head)
      tok = skip(tok, ",");

    Node *arg = assign(&tok, tok);
    add_type(arg);

    if (ty->is_oldstyle) {
      cur = cur->next = default_promoted(arg);
      continue;
    }

    if (!param_ty && !ty->is_variadic)
      error_tok(tok, "too many arguments");

    if (param_ty) {
      require_assignable(param_ty, arg);
      if (param_ty->kind != TY_STRUCT && param_ty->kind != TY_UNION)
        arg = new_cast(arg, param_ty);
      param_ty = param_ty->next;
    } else if (arg->ty->kind == TY_FLOAT) {
      // If parameter type is omitted (e.g. in "..."), float
      // arguments are promoted to double.
      arg = new_cast(arg, ty_double);
    }

    cur = cur->next = arg;
  }

  if (param_ty)
    error_tok(tok, "too few arguments");

  *rest = skip(tok, ")");

  if (ty->is_oldstyle)
    ty = type_from_arguments(ty, head.next);

  Node *node = new_unary(ND_FUNCALL, fn, tok);
  node->func_ty = ty;
  node->ty = ty->return_ty;
  node->args = head.next;
  if (fn->kind == ND_VAR && fn->var->is_alloca_builtin && current_fn)
    current_fn->uses_alloca = true;

  if (node->ty->kind == TY_STRUCT || node->ty->kind == TY_UNION || node->ty->kind == TY_INT128)
    node->ret_buffer = new_lvar("", node->ty);

  if (is_wide_long_double(node->ty))
    node->ret_buffer = new_memory_slots(1);
  int nargs = 0;
  bool passes_long_double = false;
  for (Node *arg = node->args; arg; arg = arg->next, nargs++)
    passes_long_double |= is_wide_long_double(arg->ty);
  if (passes_long_double)
    node->ldouble_args = new_memory_slots(nargs);

  if (ty->is_variadic) {
    int nextra = 0;
    int bytes = 16;
    Type *p = ty->params;
    for (Node *arg = node->args; arg; arg = arg->next) {
      if (p) {
        p = p->next;
        continue;
      }
      nextra++;
      int slot = 16 + align_to(arg->ty->size, 8);
      bytes += va_class(arg->ty) == VA_BY_REFERENCE ? 2 * slot : slot;
    }
    if (nextra) {
      node->va_buf = new_lvar("__va_args__", array_of(ty_char, bytes));
      node->va_buf->align = 16;
    }
  }
  return node;
}

// generic-selection = "(" assign "," generic-assoc ("," generic-assoc)* ")"
//
// generic-assoc = type-name ":" assign
//               | "default" ":" assign
static Node *generic_selection(Token **rest, Token *tok) {
  Token *start = tok;
  tok = skip(tok, "(");

  Node *ctrl = assign(&tok, tok);
  add_type(ctrl);

  Type *t1 = ctrl->ty;
  if (t1->kind == TY_FUNC)
    t1 = pointer_to(t1);
  else if (t1->kind == TY_ARRAY)
    t1 = pointer_to(t1->base);

  Node *ret = NULL;
  bool matched = false;

  while (!consume(rest, tok, ")")) {
    tok = skip(tok, ",");

    if (equal(tok, "default")) {
      tok = skip(tok->next, ":");
      Node *node = assign(&tok, tok);
      if (!ret)
        ret = node;
      continue;
    }

    Type *t2 = typename(&tok, tok);
    tok = skip(tok, ":");
    Node *node = assign(&tok, tok);
    if (is_compatible(t1, t2) && !matched) {
      ret = node;
      matched = true;
    }
  }

  if (!ret)
    error_tok(start, "controlling expression type not compatible with"
              " any generic association type");
  return ret;
}

static Node *atomic_order(Token **rest, Token *tok, Node *operation) {
  Node *order = assign(&tok, tok);
  *rest = tok;
  if (is_const_expr(order))
    return operation;
  return new_binary(ND_COMMA, order, operation, order->tok);
}

static Node *deref(Node *ptr) {
  return new_unary(ND_DEREF, ptr, ptr->tok);
}

static Node *atomic_operation(NodeKind kind, Node *object, Node *operand, Token *tok) {
  Node *node = new_binary(kind, object, operand, tok);
  add_type(object);
  if (object->ty->kind != TY_PTR)
    error_tok(object->tok, "pointer expected");
  return node;
}

static Node *atomic_compare_exchange(Node *object, Node *expected, Node *desired, Token *tok) {
  Node *node = new_node(ND_CAS, tok);
  node->cas_addr = object;
  node->cas_old = expected;
  node->cas_new = desired;
  return node;
}

#define ATOMIC_RMW_SPELLINGS(word, op, kind)                                   \
  {"__sync_fetch_and_" word, op, kind, false, false, false},                   \
  {"__sync_" word "_and_fetch", op, kind, true, false, false},                 \
  {"__atomic_fetch_" word, op, kind, false, false, true},                      \
  {"__atomic_" word "_fetch", op, kind, true, false, true},                    \
  {"__c11_atomic_fetch_" word, op, kind, false, true, true}

static Node *ask_atomic_library(int64_t size, Node *object, Token *tok) {
  char *name = "__atomic_is_lock_free";
  Obj *fn = find_global(name);
  if (!fn) {
    Type *ty = func_type(ty_bool);
    ty->params = copy_type(ty_ulong);
    ty->params->next = pointer_to(ty_void);
    fn = new_gvar(name, ty);
    fn->is_function = true;
    fn->is_definition = false;
    fn->is_static = false;
  }
  Node *call = new_unary(ND_FUNCALL, new_var_node(fn, tok), tok);
  call->func_ty = fn->ty;
  call->ty = fn->ty->return_ty;
  call->args = new_cast(new_num(size, tok), ty_ulong);
  call->args->next = new_cast(object, pointer_to(ty_void));
  return new_cast(call, ty_int);
}

static Node *lock_free_answer(int64_t size, Node *object, Token *tok) {
  Type *whole = copy_type(ty_int128);
  whole->size = whole->align = size;
  AtomicAccess access = atomic_access(whole);
  if (object && access == ATOMIC_LIBRARY && target.kind != TGT_DARWIN_ARM64)
    return ask_atomic_library(size, object, tok);
  bool is_word = size == 1 || size == 2 || size == 4 || size == 8;
  return new_num(is_word || access == ATOMIC_PAIR, tok);
}

static Node *atomic_builtin(Token **rest, Token *tok) {
  static const struct {
    char *name;
    char *op;
    NodeKind kind;
    bool yields_new;
    bool scales_pointer;
    bool has_order;
  } rmw[] = {
    ATOMIC_RMW_SPELLINGS("add", "Add", ND_ADD),
    ATOMIC_RMW_SPELLINGS("sub", "Sub", ND_SUB),
    ATOMIC_RMW_SPELLINGS("and", "And", ND_BITAND),
    ATOMIC_RMW_SPELLINGS("or", "Or", ND_BITOR),
    ATOMIC_RMW_SPELLINGS("xor", "Xor", ND_BITXOR),
    {"__sync_lock_test_and_set", "Xchg", ND_EXCH, false, false, false},
    {"__atomic_exchange_n", "Xchg", ND_EXCH, false, false, true},
    {"__c11_atomic_exchange", "Xchg", ND_EXCH, false, false, true},
  };

  Token *start = tok;
  for (int i = 0; i < sizeof(rmw) / sizeof(*rmw); i++) {
    if (!equal(tok, rmw[i].name))
      continue;
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *operand = assign(&tok, skip(tok, ","));
    Node *node = atomic_operation(ND_ATOMIC_RMW, object, operand, start);
    node->atomic_op = rmw[i].op;
    node->yields_new = rmw[i].yields_new;
    Type *value = object->ty->base;
    if (rmw[i].scales_pointer && value->kind == TY_PTR)
      node->rhs = new_binary(ND_MUL, new_cast(operand, ty_llong),
                             new_num(value->base->size, start), start);
    if (rmw[i].kind != ND_EXCH && value->kind == TY_INT128)
      node = atomic_update(new_binary(rmw[i].kind, deref(object), operand, start),
                           !rmw[i].yields_new);
    if (rmw[i].has_order)
      node = atomic_order(&tok, skip(tok, ","), node);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__builtin_atomic_exchange")) {
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *value = assign(&tok, skip(tok, ","));
    *rest = skip(tok, ")");
    return atomic_operation(ND_EXCH, object, value, start);
  }

  if (equal(tok, "__atomic_load_n") || equal(tok, "__c11_atomic_load")) {
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *node = atomic_order(&tok, skip(tok, ","),
                              atomic_operation(ND_ATOMIC_LOAD, object, NULL, start));
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__atomic_load")) {
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *result = assign(&tok, skip(tok, ","));
    Node *load = atomic_order(&tok, skip(tok, ","),
                              atomic_operation(ND_ATOMIC_LOAD, object, NULL, start));
    *rest = skip(tok, ")");
    return new_cast(new_binary(ND_ASSIGN, deref(result), load, start), ty_void);
  }

  if (equal(tok, "__atomic_store_n") || equal(tok, "__c11_atomic_store") ||
      equal(tok, "__atomic_store")) {
    bool by_address = equal(tok, "__atomic_store");
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *value = assign(&tok, skip(tok, ","));
    Node *store = atomic_operation(ND_ATOMIC_STORE, object,
                                   by_address ? deref(value) : value, start);
    Node *node = atomic_order(&tok, skip(tok, ","), store);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__c11_atomic_init")) {
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *value = assign(&tok, skip(tok, ","));
    *rest = skip(tok, ")");
    return atomic_operation(ND_ATOMIC_STORE, object, value, start);
  }

  if (equal(tok, "__atomic_exchange")) {
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *value = assign(&tok, skip(tok, ","));
    Node *result = assign(&tok, skip(tok, ","));
    Node *exchange = atomic_operation(ND_ATOMIC_RMW, object, deref(value), start);
    exchange->atomic_op = "Xchg";
    Node *node = atomic_order(&tok, skip(tok, ","), exchange);
    *rest = skip(tok, ")");
    return new_cast(new_binary(ND_ASSIGN, deref(result), node, start), ty_void);
  }

  if (equal(tok, "__builtin_compare_and_swap")) {
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *expected = assign(&tok, skip(tok, ","));
    Node *desired = assign(&tok, skip(tok, ","));
    *rest = skip(tok, ")");
    return atomic_compare_exchange(object, expected, desired, start);
  }

  if (equal(tok, "__c11_atomic_compare_exchange_strong") ||
      equal(tok, "__c11_atomic_compare_exchange_weak") ||
      equal(tok, "__atomic_compare_exchange_n") ||
      equal(tok, "__atomic_compare_exchange")) {
    bool by_address = equal(tok, "__atomic_compare_exchange");
    bool has_weak_argument = by_address || equal(tok, "__atomic_compare_exchange_n");
    Node *object = assign(&tok, skip(tok->next, "("));
    Node *expected = assign(&tok, skip(tok, ","));
    Node *desired = assign(&tok, skip(tok, ","));
    Node *node = atomic_compare_exchange(object, expected,
                                         by_address ? deref(desired) : desired, start);
    if (has_weak_argument)
      node = atomic_order(&tok, skip(tok, ","), node);
    node = atomic_order(&tok, skip(tok, ","), node);
    node = atomic_order(&tok, skip(tok, ","), node);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__sync_val_compare_and_swap") ||
      equal(tok, "__sync_bool_compare_and_swap")) {
    bool want_bool = equal(tok, "__sync_bool_compare_and_swap");
    Node *node = new_node(want_bool ? ND_ATOMIC_CAS_BOOL : ND_ATOMIC_CAS, start);
    node->lhs = assign(&tok, skip(tok->next, "("));
    node->rhs = assign(&tok, skip(tok, ","));
    node->cond = assign(&tok, skip(tok, ","));
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__sync_lock_release")) {
    Node *object = assign(&tok, skip(tok->next, "("));
    *rest = skip(tok, ")");
    return atomic_operation(ND_ATOMIC_STORE, object, new_num(0, start), start);
  }

  if (equal(tok, "__atomic_test_and_set")) {
    Node *object = new_cast(assign(&tok, skip(tok->next, "(")), pointer_to(ty_uchar));
    Node *node = atomic_operation(ND_ATOMIC_RMW, object, new_num(1, start), start);
    node->atomic_op = "Xchg";
    node = atomic_order(&tok, skip(tok, ","), new_cast(node, ty_bool));
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__atomic_clear")) {
    Node *object = new_cast(assign(&tok, skip(tok->next, "(")), pointer_to(ty_uchar));
    Node *node = atomic_operation(ND_ATOMIC_STORE, object, new_num(0, start), start);
    node = atomic_order(&tok, skip(tok, ","), node);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__sync_synchronize")) {
    *rest = skip(skip(tok->next, "("), ")");
    return new_node(ND_ATOMIC_FENCE, start);
  }

  if (equal(tok, "__atomic_thread_fence") || equal(tok, "__atomic_signal_fence") ||
      equal(tok, "__c11_atomic_thread_fence") || equal(tok, "__c11_atomic_signal_fence")) {
    Node *node = atomic_order(&tok, skip(tok->next, "("), new_node(ND_ATOMIC_FENCE, start));
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__atomic_always_lock_free") || equal(tok, "__atomic_is_lock_free")) {
    bool asks_library = equal(tok, "__atomic_is_lock_free");
    int64_t size = const_expr(&tok, skip(tok->next, "("));
    Node *object = assign(&tok, skip(tok, ","));
    *rest = skip(tok, ")");
    return lock_free_answer(size, asks_library ? object : NULL, start);
  }

  if (equal(tok, "__c11_atomic_is_lock_free")) {
    int64_t size = const_expr(&tok, skip(tok->next, "("));
    *rest = skip(tok, ")");
    return lock_free_answer(size, new_num(0, start), start);
  }

  return NULL;
}

static bool holds_all_of(Type *wide, Type *narrow) {
  if (wide->is_unsigned == narrow->is_unsigned)
    return wide->size >= narrow->size;
  return narrow->is_unsigned && wide->size > narrow->size;
}

static Node *widened_overflow(int operation, Node *lhs, Node *rhs, Node *result, Token *tok) {
  NodeKind kind = operation == OVF_ADD ? ND_ADD : operation == OVF_SUB ? ND_SUB : ND_MUL;
  Type *narrow = result->ty->base;
  Obj *where = new_lvar("", result->ty);
  program_names_int128 = true;
  Obj *exact = new_lvar("", ty_int128);
  Node *point = new_binary(ND_ASSIGN, new_var_node(where, tok), result, tok);
  Node *compute = new_binary(ND_ASSIGN, new_var_node(exact, tok),
                             new_binary(kind, new_cast(lhs, ty_int128), new_cast(rhs, ty_int128), tok), tok);
  Node *store = new_binary(ND_ASSIGN, new_unary(ND_DEREF, new_var_node(where, tok), tok),
                           new_cast(new_var_node(exact, tok), narrow), tok);
  Node *differs = new_binary(ND_NE, new_cast(new_cast(new_var_node(exact, tok), narrow), ty_int128),
                             new_var_node(exact, tok), tok);
  return new_binary(ND_COMMA, point,
                    new_binary(ND_COMMA, compute, new_binary(ND_COMMA, store, differs, tok), tok), tok);
}

static Node *overflow_builtin(Token **rest, Token *tok) {
  static const struct { const char *name; int operation; } operations[] = {
    {"add", OVF_ADD}, {"sub", OVF_SUB}, {"mul", OVF_MUL},
  };
  Type *named[] = {NULL, ty_int, ty_long, ty_llong, ty_uint, ty_ulong, ty_ullong};
  static const char *spellings[][2] = {{"", ""}, {"s", ""}, {"s", "l"}, {"s", "ll"},
                                       {"u", ""}, {"u", "l"}, {"u", "ll"}};
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 7; j++) {
      char name[40];
      snprintf(name, sizeof(name), "__builtin_%s%s%s_overflow", spellings[j][0],
               operations[i].name, spellings[j][1]);
      if (!equal(tok, name))
        continue;

      Token *start = tok;
      tok = skip(tok->next, "(");
      Node *lhs = assign(&tok, tok);
      tok = skip(tok, ",");
      Node *rhs = assign(&tok, tok);
      tok = skip(tok, ",");
      Node *result = assign(&tok, tok);
      *rest = skip(tok, ")");

      add_type(lhs);
      add_type(rhs);
      add_type(result);
      if (named[j]) {
        lhs = new_cast(lhs, named[j]);
        rhs = new_cast(rhs, named[j]);
      }
      if (!is_integer(lhs->ty) || !is_integer(rhs->ty))
        error_tok(start, "integer operands are required");
      if (result->ty->kind != TY_PTR || !is_integer(result->ty->base))
        error_tok(start, "a pointer to an integer is required");
      Type *ty = result->ty->base;
      if (lhs->ty->size > 8 || rhs->ty->size > 8 || ty->size > 8)
        error_tok(start, "overflow checks wider than 64 bits are unsupported");

      if (ty->size < 4 || !holds_all_of(ty, lhs->ty) || !holds_all_of(ty, rhs->ty))
        return widened_overflow(operations[i].operation, lhs, rhs, result, start);
      Node *node = new_node(ND_OVERFLOW, start);
      node->fclass = operations[i].operation;
      node->lhs = new_cast(lhs, ty);
      node->rhs = new_cast(rhs, ty);
      node->cas_addr = result;
      return node;
    }
  }
  return NULL;
}

static Node *builtin_call(Token **rest, Token *tok) {
  Token *start = tok;

  if (equal(tok, "__builtin_types_compatible_p")) {
    tok = skip(tok->next, "(");
    Type *t1 = typename(&tok, tok);
    tok = skip(tok, ",");
    Type *t2 = typename(&tok, tok);
    *rest = skip(tok, ")");
    return new_num(is_compatible(t1, t2), start);
  }

  if (equal(tok, "__builtin_reg_class")) {
    tok = skip(tok->next, "(");
    Type *ty = typename(&tok, tok);
    *rest = skip(tok, ")");

    return new_num(va_class(ty) | va_register_layout(ty) << 3, start);
  }

  // Builtins that reduce to an operation this backend already has. The spellings
  // are GCC's and clang's, and wasi-libc's headers use both.
  if (equal(tok, "__builtin_trap") || equal(tok, "__builtin_unreachable")) {
    *rest = skip(skip(tok->next, "("), ")");
    return new_node(ND_TRAP, start);
  }

  if (equal(tok, "__builtin_expect")) {
    tok = skip(tok->next, "(");
    Node *v = new_cast(assign(&tok, tok), ty_long);
    tok = skip(tok, ",");
    // The expected value is a hint for a branch predictor there is none of here,
    // so it is parsed and dropped.
    assign(&tok, tok);
    *rest = skip(tok, ")");
    return v;
  }

  // There is no optimiser to inform and no static analyser to convince: a
  // constant is a constant when the frontend can fold it, and an assumption is
  // not something to check at runtime.
  if (equal(tok, "__builtin_constant_p") || equal(tok, "__builtin_assume")) {
    tok = skip(tok->next, "(");
    assign(&tok, tok);
    *rest = skip(tok, ")");
    return new_num(0, start);
  }

  {
    struct {
      char *name;
      Type *ty;
      bool takes_payload;
      double val;
    } constants[] = {
      {"__builtin_nan", ty_double, true, NAN},
      {"__builtin_nanf", ty_float, true, NAN},
      {"__builtin_nanl", ty_ldouble, true, NAN},
      {"__builtin_inf", ty_double, false, HUGE_VAL},
      {"__builtin_inff", ty_float, false, HUGE_VAL},
      {"__builtin_infl", ty_ldouble, false, HUGE_VAL},
      {"__builtin_huge_val", ty_double, false, HUGE_VAL},
      {"__builtin_huge_valf", ty_float, false, HUGE_VAL},
      {"__builtin_huge_vall", ty_ldouble, false, HUGE_VAL},
    };
    for (int i = 0; i < sizeof(constants) / sizeof(*constants); i++) {
      if (!equal(tok, constants[i].name))
        continue;
      tok = skip(tok->next, "(");
      if (constants[i].takes_payload)
        assign(&tok, tok);
      *rest = skip(tok, ")");
      Node *node = new_num(0, start);
      node->ty = constants[i].ty;
      node->fval = constants[i].val;
      return node;
    }
  }

  {
    struct {
      char *name;
      Type *ty;
    } magnitudes[] = {
      {"__builtin_fabs", ty_double},
      {"__builtin_fabsf", ty_float},
      {"__builtin_fabsl", ty_ldouble},
    };
    for (int i = 0; i < sizeof(magnitudes) / sizeof(*magnitudes); i++) {
      if (!equal(tok, magnitudes[i].name))
        continue;
      Node *arg = assign(&tok, skip(tok->next, "("));
      *rest = skip(tok, ")");
      return new_unary(ND_FABS, new_cast(arg, magnitudes[i].ty), start);
    }
  }

  // The TLS and stack intrinsics. This runtime has one main execution context,
  // so the TLS block is laid out with the globals and the frontend knows where it
  // starts, how large it is and how it is aligned: all three are constants here.
  if (equal(tok, "__builtin_wasm_tls_base") ||
      equal(tok, "__builtin_wasm_tls_size") ||
      equal(tok, "__builtin_wasm_tls_align") ||
      equal(tok, "__builtin_wasm_get_stack_pointer")) {
    Node *node = new_node(ND_TLS, start);
    node->fclass = equal(tok, "__builtin_wasm_tls_base") ? TLS_BASE
                   : equal(tok, "__builtin_wasm_tls_size") ? TLS_SIZE
                   : equal(tok, "__builtin_wasm_get_stack_pointer") ? TLS_GET_STACK_PTR
                                                           : TLS_ALIGN;
    tok = skip(tok->next, "(");
    *rest = skip(tok, ")");
    return node;
  }

  {
    struct {
      char *name;
      int id;
    } gpu_builtins[] = {
      {"__builtin_njvm_global_id_x", 0},
      {"__builtin_njvm_global_id_y", 1},
      {"__builtin_njvm_global_id_z", 2},
      {"__builtin_njvm_local_id_x", 3},
      {"__builtin_njvm_local_id_y", 4},
      {"__builtin_njvm_local_id_z", 5},
      {"__builtin_njvm_workgroup_id_x", 6},
      {"__builtin_njvm_workgroup_id_y", 7},
      {"__builtin_njvm_workgroup_id_z", 8},
      {"__builtin_njvm_workgroup_size_x", 9},
      {"__builtin_njvm_workgroup_size_y", 10},
      {"__builtin_njvm_workgroup_size_z", 11},
      {"__builtin_njvm_num_workgroups_x", 12},
      {"__builtin_njvm_num_workgroups_y", 13},
      {"__builtin_njvm_num_workgroups_z", 14},
      {"__builtin_njvm_subgroup_id", 15},
      {"__builtin_njvm_subgroup_local_id", 16},
      {"__builtin_njvm_subgroup_size", 17},
    };
    for (int i = 0; i < (int)(sizeof(gpu_builtins) / sizeof(*gpu_builtins)); i++) {
      if (!equal(tok, gpu_builtins[i].name))
        continue;
      Node *node = new_node(ND_GPU_BUILTIN, start);
      node->fclass = gpu_builtins[i].id;
      tok = skip(tok->next, "(");
      *rest = skip(tok, ")");
      return node;
    }
  }

  if (equal(tok, "__builtin_njvm_workgroup_barrier") ||
      equal(tok, "__builtin_njvm_subgroup_barrier") ||
      equal(tok, "__builtin_njvm_memory_barrier") ||
      equal(tok, "__builtin_njvm_workgroup_memory_barrier")) {
    Node *node = new_node(ND_GPU_BARRIER, start);
    if (equal(tok, "__builtin_njvm_workgroup_barrier"))
      node->fclass = (0 << 8) | 0; // Control, Workgroup
    else if (equal(tok, "__builtin_njvm_subgroup_barrier"))
      node->fclass = (0 << 8) | 1; // Control, Subgroup
    else if (equal(tok, "__builtin_njvm_workgroup_memory_barrier"))
      node->fclass = (1 << 8) | 0; // Memory, Workgroup
    else
      node->fclass = (1 << 8) | 2; // Memory, Device
    tok = skip(tok->next, "(");
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__builtin_wasm_set_tls_base") ||
      equal(tok, "__builtin_wasm_set_stack_pointer")) {
    Node *node = new_node(ND_TLS, start);
    node->fclass = equal(tok, "__builtin_wasm_set_tls_base") ? TLS_SET_BASE
                                                              : TLS_SET_STACK_PTR;
    tok = skip(tok->next, "(");
    node->lhs = assign(&tok, tok);
    *rest = skip(tok, ")");
    node->ty = ty_void;
    return node;
  }

  {
    struct {
      char *name;
      NodeKind kind;
      Type *operand;
    } bits[] = {
      {"__builtin_clz", ND_CLZ, ty_uint},
      {"__builtin_clzl", ND_CLZ, ty_ulong},
      {"__builtin_clzll", ND_CLZ, ty_ullong},
      {"__builtin_ctz", ND_CTZ, ty_uint},
      {"__builtin_ctzl", ND_CTZ, ty_ulong},
      {"__builtin_ctzll", ND_CTZ, ty_ullong},
      {"__builtin_popcount", ND_POPCOUNT, ty_uint},
      {"__builtin_popcountl", ND_POPCOUNT, ty_ulong},
      {"__builtin_popcountll", ND_POPCOUNT, ty_ullong},
      {"__builtin_bswap16", ND_BSWAP, ty_ushort},
      {"__builtin_bswap32", ND_BSWAP, ty_uint},
      {"__builtin_bswap64", ND_BSWAP, ty_ullong},
    };
    for (int i = 0; i < sizeof(bits) / sizeof(*bits); i++) {
      if (!equal(tok, bits[i].name))
        continue;
      Node *arg = assign(&tok, skip(tok->next, "("));
      *rest = skip(tok, ")");
      return new_unary(bits[i].kind, new_cast(arg, bits[i].operand), start);
    }
  }

  {
    struct {
      char *name;
      NodeKind kind;
      int fclass;
    } unary[] = {
      {"__builtin_isnan", ND_ISNAN, 0},
      {"__builtin_isinf", ND_FLOAT_TEST, FC_ISINF},
      {"__builtin_isfinite", ND_FLOAT_TEST, FC_ISFINITE},
      {"__builtin_isnormal", ND_FLOAT_TEST, FC_ISNORMAL},
      {"__builtin_signbit", ND_FLOAT_TEST, FC_SIGNBIT},
    };
    for (int i = 0; i < sizeof(unary) / sizeof(*unary); i++) {
      if (!equal(tok, unary[i].name))
        continue;
      Node *arg = assign(&tok, skip(tok->next, "("));
      *rest = skip(tok, ")");
      Node *node = new_unary(unary[i].kind, arg, start);
      node->fclass = unary[i].fclass;
      return node;
    }
  }

  // C's relational macros are two-operand tests, and the four that are a plain
  // comparison are built as one: isgreater is isless with the operands swapped,
  // which is how the parser already reads a greater-than.
  {
    struct {
      char *name;
      NodeKind kind;
      int fclass;
      bool swap;
    } binary[] = {
      {"__builtin_isunordered", ND_FLOAT_CMP, FC_ISUNORDERED, false},
      {"__builtin_islessgreater", ND_FLOAT_CMP, FC_ISLESSGREATER, false},
      {"__builtin_isless", ND_LT, 0, false},
      {"__builtin_islessequal", ND_LE, 0, false},
      {"__builtin_isgreater", ND_LT, 0, true},
      {"__builtin_isgreaterequal", ND_LE, 0, true},
    };
    for (int i = 0; i < sizeof(binary) / sizeof(*binary); i++) {
      if (!equal(tok, binary[i].name))
        continue;
      Node *lhs = assign(&tok, skip(tok->next, "("));
      tok = skip(tok, ",");
      Node *rhs = assign(&tok, tok);
      *rest = skip(tok, ")");
      Node *node = new_binary(binary[i].kind, binary[i].swap ? rhs : lhs,
                              binary[i].swap ? lhs : rhs, start);
      node->fclass = binary[i].fclass;
      return node;
    }
  }

  // __builtin_{add,sub,mul}_overflow(a, b, &result): the result is written
  // through the pointer and the value is 1 when the arithmetic wrapped. The
  // pointer is the same field the atomic builtins use for their object.
  Node *overflow = overflow_builtin(rest, tok);
  if (overflow)
    return overflow;

  if (equal(tok, "__builtin_memcpy") || equal(tok, "__builtin_memmove") ||
      equal(tok, "__builtin_memset")) {
    bool fill = equal(tok, "__builtin_memset");
    Node *node = new_node(fill ? ND_MEMSET : ND_MEMCPY, start);
    tok = skip(tok->next, "(");
    node->lhs = assign(&tok, tok);
    tok = skip(tok, ",");
    node->rhs = assign(&tok, tok);
    tok = skip(tok, ",");
    node->cond = assign(&tok, tok);
    *rest = skip(tok, ")");
    return node;
  }

  Node *atomic = atomic_builtin(rest, tok);
  if (atomic)
    return atomic;

  if (equal(tok, "__builtin_wasm_memory_size")) {
    Node *node = new_node(ND_MEMORY_SIZE, start);
    tok = skip(tok->next, "(");
    // NJVM-IR has one memory, so the index is required to be that one.
    Node *idx = assign(&tok, tok);
    if (idx->kind != ND_NUM || idx->val != 0)
      error_tok(idx->tok, "only memory 0 exists");
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__builtin_wasm_memory_grow")) {
    Node *node = new_node(ND_MEMORY_GROW, start);
    tok = skip(tok->next, "(");
    Node *idx = assign(&tok, tok);
    if (idx->kind != ND_NUM || idx->val != 0)
      error_tok(idx->tok, "only memory 0 exists");
    tok = skip(tok, ",");
    node->lhs = assign(&tok, tok);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__builtin_wasm_memory_atomic_wait32") ||
      equal(tok, "__builtin_wasm_memory_atomic_wait64")) {
    Node *node = new_node(ND_ATOMIC_WAIT, start);
    tok = skip(tok->next, "(");
    node->lhs = assign(&tok, tok);
    tok = skip(tok, ",");
    node->rhs = assign(&tok, tok);
    tok = skip(tok, ",");
    node->cond = assign(&tok, tok);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__builtin_wasm_memory_atomic_notify")) {
    Node *node = new_node(ND_ATOMIC_NOTIFY, start);
    tok = skip(tok->next, "(");
    node->lhs = assign(&tok, tok);
    tok = skip(tok, ",");
    node->rhs = assign(&tok, tok);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__njvm_setjmp")) {
    Node *node = new_node(ND_SETJMP, tok);
    tok = skip(tok->next, "(");
    node->lhs = assign(&tok, tok);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "__njvm_longjmp")) {
    Node *node = new_node(ND_LONGJMP, tok);
    tok = skip(tok->next, "(");
    node->lhs = assign(&tok, tok);
    tok = skip(tok, ",");
    node->rhs = assign(&tok, tok);
    *rest = skip(tok, ")");
    return node;
  }

  return NULL;
}

static Node *ending_in_expression(Node *body, Token *tok) {
  Node head = {.next = body};
  Node *last = &head;
  while (last->next)
    last = last->next;
  if (last->kind != ND_EXPR_STMT || last == &head) {
    Node *nothing = new_unary(ND_EXPR_STMT, new_cast(new_num(0, tok), ty_void), tok);
    add_type(nothing);
    last->next = nothing;
  }
  return head.next;
}

static bool names_parenthesized_type(Token *tok) {
  if (!equal(tok, "(") || !is_typename(tok->next))
    return false;
  typename(&tok, tok->next);
  return !equal(skip(tok, ")"), "{");
}

static int complete_size(Type *ty, Token *tok) {
  while (ty->is_flexible && ty->origin)
    ty = ty->origin;
  if (ty->size < 0)
    error_tok(tok, "sizeof an incomplete type");
  return ty->size;
}

// primary = "(" "{" stmt+ "}" ")"
//         | "(" expr ")"
//         | "sizeof" "(" type-name ")"
//         | "sizeof" unary
//         | "_Alignof" "(" type-name ")"
//         | "_Alignof" unary
//         | "_Generic" generic-selection
//         | "__builtin_types_compatible_p" "(" type-name, type-name, ")"
//         | "__builtin_reg_class" "(" type-name ")"
//         | ident
//         | str
//         | num
static Node *primary(Token **rest, Token *tok) {
  Token *start = tok;

  if (equal(tok, "(") && equal(tok->next, "{")) {
    Node *node = new_node(ND_STMT_EXPR, tok);
    enter_region();
    node->body = ending_in_expression(compound_stmt(&tok, tok->next->next)->body, tok);
    leave_region(value_is_a_place(node->body));
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "(")) {
    Node *node = expr(&tok, tok->next);
    *rest = skip(tok, ")");
    return node;
  }

  if (equal(tok, "sizeof") && names_parenthesized_type(tok->next)) {
    Type *ty = typename(&tok, tok->next->next);
    *rest = skip(tok, ")");

    if (ty->kind == TY_VLA) {
      if (ty->vla_size)
        return new_var_node(ty->vla_size, tok);

      Node *lhs = compute_vla_size(ty, tok);
      Node *rhs = new_var_node(ty->vla_size, tok);
      return new_binary(ND_COMMA, lhs, rhs, tok);
    }

    return new_ulong(complete_size(ty, start), start);
  }

  if (equal(tok, "sizeof")) {
    Node *node = unary(rest, tok->next);
    add_type(node);
    if (node->ty->kind == TY_VLA)
      return new_var_node(node->ty->vla_size, tok);
    return new_ulong(complete_size(node->ty, tok), tok);
  }

  if (equal(tok, "_Alignof") && names_parenthesized_type(tok->next)) {
    Type *ty = typename(&tok, tok->next->next);
    *rest = skip(tok, ")");
    return new_ulong(ty->align, tok);
  }

  if (equal(tok, "_Alignof")) {
    Node *node = unary(rest, tok->next);
    add_type(node);
    return new_ulong(node->ty->align, tok);
  }

  if (equal(tok, "_Generic"))
    return generic_selection(rest, tok->next);

  if (tok->kind == TK_IDENT && tok->len > 2 && !strncmp(tok->loc, "__", 2)) {
    Node *node = builtin_call(rest, tok);
    if (node)
      return node;
  }

  if (tok->kind == TK_IDENT) {
    VarScope *sc = find_var(tok);
    *rest = tok->next;

    if (sc) {
      if (sc->var)
        return new_var_node(sc->var, tok);
      if (sc->enum_ty)
        return new_num(sc->enum_val, tok);
    }

    if (equal(tok->next, "("))
      error_tok(tok, "implicit declaration of a function");
    error_tok(tok, "undefined variable");
  }

  if (tok->kind == TK_STR) {
    Obj *var = new_string_literal(tok->str, tok->ty);
    *rest = tok->next;
    return new_var_node(var, tok);
  }

  if (tok->kind == TK_NUM) {
    Node *node;
    if (is_flonum(tok->ty)) {
      node = new_node(ND_NUM, tok);
      node->fval = tok->fval;
    } else {
      node = new_num(tok->val, tok);
    }

    node->ty = tok->ty;
    *rest = tok->next;
    return node;
  }

  error_tok(tok, "expected an expression");
}

static Token *parse_typedef(Token *tok, Type *basety, VarAttr *shared_attr, Node **cur) {
  bool first = true;

  while (!consume(&tok, tok, ";")) {
    if (!first)
      tok = skip(tok, ",");
    first = false;

    Type *ty = declarator(&tok, tok, basety);
    if (!ty->name)
      error_tok(ty->name_pos, "typedef name omitted");
    char *name = get_ident(ty->name);

    VarAttr attr = *shared_attr;
    ty = copy_type(ty);
    tok = attribute_list(tok, ty, &attr);
    if (attr.align)
      ty->align = attr.align;
    push_scope(name)->type_def = ty;
    if (cur && mentions_vla(ty)) {
      *cur = (*cur)->next = new_unary(ND_EXPR_STMT, compute_vla_size(ty, tok), tok);
      add_type(*cur);
    }
  }
  return tok;
}

static void create_param_lvars(Type *param) {
  if (param) {
    create_param_lvars(param->next);
    if (!param->name)
      error_tok(param->name_pos, "parameter name omitted");
    if (!param->param_var)
      declare_parameter(param);
    Obj *var = param->param_var;
    push_scope(var->name)->var = var;
    var->region = region;
    var->next = locals;
    locals = var;
  }
}

static bool same_spelling(Token *a, Token *b) {
  return a->len == b->len && !strncmp(a->loc, b->loc, a->len);
}

static Token *oldstyle_declarations(Token *tok, Type *params) {
  while (!equal(tok, "{")) {
    VarAttr attr = {};
    Type *basety = declspec(&tok, tok, &attr);
    for (bool first = true; !consume(&tok, tok, ";"); first = false) {
      if (!first)
        tok = skip(tok, ",");
      Type *declared = parameter_type(declarator(&tok, tok, basety));
      if (!declared->name)
        error_tok(declared->name_pos, "parameter name omitted");
      Type *param = params;
      while (param && !same_spelling(param->name, declared->name))
        param = param->next;
      if (!param)
        error_tok(declared->name, "not a parameter");
      declared->next = param->next;
      *param = *declared;
    }
  }
  return tok;
}

static Node *in_sequence(Node *before, Node *after) {
  return before ? new_binary(ND_COMMA, before, after, after->tok) : after;
}

static Node *parameter_prologue(Type *fn_ty, Token *tok) {
  Node *prologue = NULL;
  for (Type *param = fn_ty->params; param; param = param->next) {
    if (fn_ty->is_oldstyle && param->kind == TY_FLOAT) {
      Obj *promoted = param->param_var;
      promoted->ty = copy_type(ty_double);
      promoted->align = ty_double->align;
      Obj *narrow = new_lvar(promoted->name, ty_float);
      prologue = in_sequence(prologue, new_binary(ND_ASSIGN, new_var_node(narrow, tok),
                                                  new_var_node(promoted, tok), tok));
      *param = (Type){TY_DOUBLE, 8, 8, .next = param->next, .name = param->name,
                      .name_pos = param->name_pos, .param_var = promoted};
    }
    if (mentions_vla(param))
      prologue = in_sequence(prologue, compute_vla_size(param, tok));
  }
  if (!prologue)
    return NULL;
  Node *node = new_unary(ND_EXPR_STMT, prologue, tok);
  add_type(node);
  return node;
}

// This function matches gotos or labels-as-values with labels.
//
// We cannot resolve gotos as we parse a function because gotos
// can refer a label that appears later in the function.
// So, we need to do this after we parse the entire function.
static void resolve_goto_labels(void) {
  for (Node *x = gotos; x; x = x->goto_next) {
    for (Node *y = labels; y; y = y->goto_next) {
      if (!strcmp(x->label, y->label)) {
        x->unique_label = y->unique_label;
        break;
      }
    }

    if (x->unique_label == NULL)
      error_tok(x->tok->next, "use of undeclared label");
  }

  gotos = labels = NULL;
}

static Obj *find_global(char *name) {
  Scope *sc = scope;
  while (sc->next)
    sc = sc->next;
  VarScope *found = hashmap_get(&sc->vars, name);
  return found ? found->var : NULL;
}

static Obj *find_func(char *name) {
  Obj *var = find_global(name);
  return var && var->is_function ? var : NULL;
}

static void settle_inline_definitions(void) {
  for (Obj *fn = globals; fn; fn = fn->next) {
    if (!fn->is_function || !fn->is_inline || fn->has_internal_linkage)
      continue;
    if (fn->is_externally_defined) {
      fn->is_static = false;
      fn->is_root = fn->is_definition;
    } else if (fn->is_noinline) {
      fn->is_static = false;
      fn->is_definition = false;
      fn->is_root = false;
    }
  }
}

static void mark_live(HashMap *by_name, char *name) {
  Obj *first = hashmap_get(by_name, name);
  if (!first || first->is_live)
    return;
  for (Obj *var = first; var; var = var->same_name)
    var->is_live = true;

  for (Obj *var = first; var; var = var->same_name) {
    for (int i = 0; i < var->refs.len; i++)
      mark_live(by_name, var->refs.data[i]);
    for (Relocation *rel = var->rel; rel; rel = rel->next)
      if (!rel->owner)
        mark_live(by_name, *rel->label);
  }
}

static bool is_live_root(Obj *var) {
  return var->is_root || (!var->is_function && (!native_link || !var->is_static));
}

static void mark_gpu_reachable(HashMap *by_name, char *name);

static void drop_dead_globals(void) {
  HashMap by_name = {};
  for (Obj *var = globals; var; var = var->next) {
    var->same_name = hashmap_get(&by_name, var->name);
    hashmap_put(&by_name, var->name, var);
  }
  for (Obj *var = globals; var; var = var->next)
    if (var->is_function && var->is_definition && var->is_gpu_func)
      for (int i = 0; i < var->refs.len; i++)
        mark_gpu_reachable(&by_name, var->refs.data[i]);
  for (Obj *var = globals; var; var = var->next)
    if (is_live_root(var))
      mark_live(&by_name, var->name);
  if (!native_link)
    return;
  for (Obj **link = &globals; *link;) {
    if ((*link)->is_live)
      link = &(*link)->next;
    else
      *link = (*link)->next;
  }
}

static Token *function(Token *tok, Type *basety, VarAttr *attr, bool *has_body) {
  *has_body = false;
  Type *ty = declarator(&tok, tok, basety);
  tok = declaration_suffix(tok, ty, attr);
  if (ty->is_oldstyle && ty->params)
    tok = oldstyle_declarations(tok, ty->params);
  if (current_fn && equal(tok, "{"))
    error_tok(tok, "nested functions are not supported");
  if (!ty->name)
    error_tok(ty->name_pos, "function name omitted");
  char *name_str = get_ident(ty->name);

  Obj *fn = find_func(name_str);
  if (fn) {
    if (!fn->is_function)
      error_tok(tok, "redeclared as a different kind of symbol");
    if (fn->is_definition && equal(tok, "{"))
      error_tok(tok, "redefinition of %s", name_str);
    if (!fn->is_static && attr->is_static)
      error_tok(tok, "static declaration follows a non-static declaration");
    fn->is_definition = fn->is_definition || equal(tok, "{");
    if (!ty->is_oldstyle || fn->ty->is_oldstyle) {
      ty->is_noreturn |= fn->ty->is_noreturn;
      fn->ty = ty;
    }
    if (scope->next)
      push_scope(name_str)->var = fn;
  } else {
    fn = new_gvar(name_str, ty);
    fn->is_function = true;
    fn->is_definition = equal(tok, "{");
    fn->is_static = attr->is_static || (attr->is_inline && !attr->is_extern);
    fn->has_internal_linkage = attr->is_static;
    fn->is_inline = attr->is_inline;
  }

  if (attr->asm_label)
    fn->name = attr->asm_label;

  if (attr->import_module || attr->import_name) {
    if (!attr->import_module || !attr->import_name)
      error_tok(ty->name_pos,
                "an import needs both __import_module__ and __import_name__");
    if (equal(tok, "{"))
      error_tok(tok, "%s is declared as an import and cannot have a body", name_str);
    // An import has a fixed signature, so a "..." is a hard error. An empty
    // parameter list is not that: C calls it unspecified, and chibicc marks it
    // variadic because it cannot tell the two apart. Every call to such an import
    // passes nothing (wasi's sched_yield), so its signature has no arguments.
    if (ty->is_variadic && ty->params)
      error_tok(ty->name_pos,
                "%s is imported and variadic; a wasm import has a fixed signature, "
                "so the extra arguments have no way across",
                name_str);
    if (ty->return_ty->kind == TY_STRUCT || ty->return_ty->kind == TY_UNION)
      error_tok(ty->name_pos,
                "%s is imported and returns a struct or union, which this frontend "
                "passes through a hidden parameter an outside function does not know "
                "about",
                name_str);

    if (fn->import_module &&
        (strcmp(fn->import_module, attr->import_module) ||
         strcmp(fn->import_name, attr->import_name)))
      error_tok(ty->name_pos, "%s is declared as two different imports", name_str);

    fn->import_module = attr->import_module;
    fn->import_name = attr->import_name;
  }

  if (attr->export_name) {
    if (fn->export_name && strcmp(fn->export_name, attr->export_name))
      error_tok(ty->name_pos, "%s is exported as two different names", name_str);
    fn->export_name = attr->export_name;
  }

  if (attr->alias_target) {
    if (fn->alias_target && strcmp(fn->alias_target, attr->alias_target))
      error_tok(ty->name_pos, "%s is declared as two different aliases", name_str);
    if (equal(tok, "{"))
      error_tok(tok, "%s is an alias and cannot have a body", name_str);
    fn->alias_target = attr->alias_target;
    strarray_push(&fn->refs, attr->alias_target);
    fn->is_alias = true;
  }

  // A file-scope object carries no token of its own, and error_tok dereferences
  // it; the name's token is the useful caret anyway.
  fn->tok = ty->name_pos;

  if (attr->is_gpu_kernel) {
    fn->is_gpu_kernel = true;
    fn->gpu_wg_size[0] = attr->gpu_wg_size[0];
    fn->gpu_wg_size[1] = attr->gpu_wg_size[1];
    fn->gpu_wg_size[2] = attr->gpu_wg_size[2];
  }

  if (attr->is_used)
    fn->is_used = true;
  if (attr->is_weak)
    record_weak_symbol(fn->name);
  if (attr->is_noinline)
    fn->is_noinline = true;
  if (attr->is_always_inline)
    fn->is_always_inline = true;
  if (attr->is_cold)
    fn->is_cold = true;
  if (attr->is_noreturn || (ty && ty->is_noreturn)) {
    fn->is_noreturn = true;
    if (fn->ty && fn->ty->kind == TY_FUNC)
      fn->ty->is_noreturn = true;
  }
  if (!attr->is_inline || attr->is_extern)
    fn->is_externally_defined = true;

  fn->is_root = !(fn->is_static && (fn->is_inline || native_link)) || fn->export_name || fn->is_gpu_kernel || fn->is_used;

  if (equal(tok, ",") || equal(tok, ";"))
    return tok;

  *has_body = true;
  current_fn = fn;
  locals = NULL;
  region = fn->regions = zeroed(sizeof(FrameRegion));
  next_region = &region->next;
  enter_param_scope(ty);
  create_param_lvars(ty->params);

  // A buffer for a struct/union return value is passed
  // as the hidden first parameter.
  Type *rty = ty->return_ty;
  if ((rty->kind == TY_STRUCT || rty->kind == TY_UNION) && rty->size > 16)
    new_lvar("", pointer_to(rty));

  fn->params = locals;

  if (ty->is_variadic) {
    fn->va_area = new_lvar("__va_area__", array_of(ty_char, 136));
    // The caller marshals its "..." arguments into a buffer it owns and passes
    // the address as one more trailing parameter, because a wasm signature is
    // fixed. That pointer lands here in the prologue, and va_start reads it.
    fn->va_buf = new_lvar("__va_buf__", pointer_to(ty_char));
  }
  fn->alloca_bottom = new_lvar("__alloca_size__", pointer_to(ty_char));

  tok = skip(tok, "{");

  // [https://www.sigbus.info/n1570#6.4.2.2p1] "__func__" is
  // automatically defined as a local variable containing the
  // current function name.
  push_scope("__func__")->var =
    new_string_literal(name_str, array_of(ty_char, strlen(name_str) + 1));

  // [GNU] __FUNCTION__ is yet another name of __func__.
  push_scope("__FUNCTION__")->var =
    new_string_literal(name_str, array_of(ty_char, strlen(name_str) + 1));

  Node *prologue = parameter_prologue(ty, tok);
  fn->body = compound_stmt(&tok, tok);
  if (prologue) {
    prologue->next = fn->body->body;
    fn->body->body = prologue;
  }
  leave_scope();
  resolve_goto_labels();
  fn->locals = locals;
  mark_escapes(fn);
  current_fn = NULL;
  return tok;
}

// ─────────────────────── address escape ───────────────────────

// A variable whose address the program can see has to keep living in the frame:
// whatever took that address keeps pointing at that memory. One whose address no
// one takes is only ever a value.
//
// The walk runs over the whole body before anything is generated, and it answers
// conservatively: what it cannot see through stays escaped. Being wrong in that
// direction costs the optimization and nothing else.
//
// C hands out the address of a declared object in exactly one way, "&", and the
// lowerings in this file that need an address (compound assignment, ++/--, the
// atomic builtins, VLA allocation) all build an ND_ADDR node, so the walk sees
// those too.
static void note_escapes(Node *node);

// Set when "&x" is added to or subtracted from something. The result is an
// address C does not tie to x's object: "&x + 1" may point at whatever the
// compiler put after x, and nothing promises that is x's own storage. Once one
// of those exists, every variable of the function is reachable through it, so
// none of them may leave the frame.
//
// chibicc's own suite leans on exactly that: "int x = 3, y = 5; *(&x + 1)" is
// asserted to see y. It is not C -- clang -O0 prints 0 for the same program and
// clang -O1 prints garbage -- but keeping it costs one function's promotion and
// nothing else, since code that never does pointer arithmetic on a local's
// address is the code that matters.
static bool addr_in_arithmetic;
static bool fn_uses_gpu_ops;

// The other way a variable's address leaves: not "&x" but an assignment whose
// left side is not a name. "(a, b) = 5" stores through b, and code generation
// gets there by asking for the address the expression designates -- so b is
// handed out. A conditional is the same. A member or a dereference is not: the
// memory it designates was settled somewhere else, so the walk stops there.
static void note_place(Node *node) {
  if (!node)
    return;
  switch (node->kind) {
  case ND_VAR:
    if (node->var && node->var->is_local)
      node->var->in_frame = true;
    return;
  case ND_COMMA:
    note_place(node->lhs);
    note_place(node->rhs);
    return;
  case ND_COND:
    note_place(node->then);
    note_place(node->els);
    return;
  default:
    note_escapes(node);
    return;
  }
}

static bool designates_local(Node *node) {
  switch (node->kind) {
  case ND_VAR:
    return node->var->is_local;
  case ND_MEMBER:
    return designates_local(node->lhs);
  case ND_DEREF:
    return false;
  default:
    return true;
  }
}

static bool is_address_of_local(Node *node) {
  return node && node->kind == ND_ADDR && designates_local(node->lhs);
}

static void note_escapes_list(Node *node) {
  for (; node; node = node->next)
    note_escapes(node);
}

static Type *atomic_object(Node *node) {
  switch (node->kind) {
  case ND_VAR:
    return node->var->ty->is_atomic ? node->var->ty : NULL;
  case ND_MEMBER:
  case ND_DEREF:
    return node->ty->is_atomic ? node->ty : NULL;
  case ND_ASSIGN:
    return node->lhs->ty->is_atomic ? node->lhs->ty : NULL;
  case ND_CAS:
    return node->cas_addr->ty->base;
  case ND_ATOMIC_CAS:
  case ND_ATOMIC_CAS_BOOL:
  case ND_ATOMIC_LOAD:
  case ND_ATOMIC_STORE:
  case ND_ATOMIC_RMW:
  case ND_EXCH:
    return node->lhs->ty->base;
  default:
    return NULL;
  }
}

static void reserve_atomic_storage(Node *node) {
  Type *object = atomic_object(node);
  if (!object || object->size < 0 || node->atomic_storage)
    return;
  AtomicAccess access = atomic_access(object);
  bool holds_operands = access == ATOMIC_PAIR || access == ATOMIC_LIBRARY ||
                        object->kind == TY_STRUCT || object->kind == TY_UNION;
  if (access == ATOMIC_UNSUPPORTED || !holds_operands)
    return;
  Obj *storage = new_lvar("", array_of(object, 2));
  storage->in_frame = true;
  node->atomic_storage = storage;
}

static void note_escapes(Node *node) {
  if (!node)
    return;
  if (node->kind == ND_GPU_BUILTIN || node->kind == ND_GPU_BARRIER ||
      (node->kind == ND_VAR && node->var && node->var->is_gpu_shared))
    fn_uses_gpu_ops = true;

  reserve_atomic_storage(node);

  if ((node->kind == ND_ADD || node->kind == ND_SUB) &&
      (is_address_of_local(node->lhs) || is_address_of_local(node->rhs)))
    addr_in_arithmetic = true;

  if (node->kind == ND_ADDR || (node->kind == ND_ASSIGN && node->lhs &&
                                node->lhs->kind != ND_VAR &&
                                node->lhs->kind != ND_MEMBER &&
                                node->lhs->kind != ND_DEREF))
    note_place(node->kind == ND_ADDR ? node->lhs : node->lhs);

  note_escapes(node->lhs);
  note_escapes(node->rhs);
  note_escapes(node->cond);
  note_escapes(node->then);
  note_escapes(node->els);
  note_escapes(node->init);
  note_escapes(node->inc);
  note_escapes(node->cas_addr);
  note_escapes(node->cas_old);
  note_escapes(node->cas_new);
  note_escapes(node->atomic_expr);
  note_escapes_list(node->body);
  note_escapes_list(node->args);
}

static void mark_escapes_inner(Obj *fn, bool is_gpu) {
  if (!fn->body)
    return;

  for (Obj *var = fn->locals; var; var = var->next)
    var->in_frame = false;
  addr_in_arithmetic = false;
  fn_uses_gpu_ops = false;
  locals = fn->locals;
  note_escapes(fn->body);
  fn->locals = locals;
  if (fn->is_gpu_kernel || fn_uses_gpu_ops)
    fn->is_gpu_func = true;
  bool gc_scans_shadow_stack =
      target.kind != TGT_GPU64 && !native_link && !is_gpu && !fn->is_gpu_func;

  for (Obj *var = fn->locals; var; var = var->next) {
    Type *ty = var->ty;
    if (addr_in_arithmetic)
      var->in_frame = true;
    if ((ty->kind == TY_PTR && gc_scans_shadow_stack && strcmp(var->name, "__alloca_size__") != 0) ||
        ty->kind == TY_STRUCT || ty->kind == TY_UNION ||
        ty->kind == TY_ARRAY || ty->kind == TY_VLA || ty->is_atomic || ty->is_volatile ||
        (!is_flonum(ty) && ty->size != 4 && ty->size != 8 && !(native_link && is_integer(ty) && ty->size < 4)))
      var->in_frame = true;
    // The objects the compiler builds for itself are read and written through
    // addresses codegen constructs directly, never by naming them.
    //
    // __alloca_size__ is not one of them: it is the register chibicc's x86 backend
    // keeps the stack adjustment of alloca in, and this backend restores the stack
    // from the frame pointer instead, so nothing here ever reads or writes it.
    if (var == fn->va_area || var == fn->va_buf)
      var->in_frame = true;
  }
}

void mark_escapes(Obj *fn) {
  mark_escapes_inner(fn, fn->is_gpu_func);
}

static void mark_gpu_reachable(HashMap *by_name, char *name) {
  Obj *first = hashmap_get(by_name, name);
  if (!first)
    return;
  for (Obj *var = first; var; var = var->same_name) {
    if (!var->is_function || !var->is_definition || var->is_gpu_func)
      continue;
    var->is_gpu_func = true;
    mark_escapes_inner(var, true);
    for (int i = 0; i < var->refs.len; i++)
      mark_gpu_reachable(by_name, var->refs.data[i]);
  }
}

static Token *global_variable(Token *tok, Type *basety, VarAttr *attr) {
  Type *ty = declarator(&tok, tok, basety);
  attr->import_module = NULL;
  attr->import_name = NULL;
  attr->export_name = NULL;
  tok = declaration_suffix(tok, ty, attr);
  if (attr->import_module || attr->import_name)
    error_tok(ty->name_pos,
              "the import attribute applies to a function, not to a variable");
  if (attr->export_name)
    error_tok(ty->name_pos,
              "export_name applies to a function, not to a variable");
  if (!ty->name)
    error_tok(ty->name_pos, "variable name omitted");

  reject_static_vla(ty);

  char *name = get_ident(ty->name);
  Obj *previous = find_global(name);
  if (previous && previous->is_alloca_builtin)
    previous = NULL;
  if (previous && previous->is_function)
    error_tok(ty->name, "redeclared as a different kind of symbol");
  if (previous && previous->init_data && equal(tok, "="))
    error_tok(ty->name, "redefinition of %s", name);
  if (previous && previous->ty->kind == TY_ARRAY && ty->kind == TY_ARRAY) {
    if (ty->array_len < 0)
      ty = previous->ty;
    else if (previous->ty->array_len < 0)
      previous->ty = ty;
  }

  Obj *var = new_gvar(name, ty);
  var->tok = ty->name_pos;
  if (attr->asm_label)
    var->name = attr->asm_label;
  else if (previous)
    var->name = previous->name;
  var->is_definition = !attr->is_extern;
  var->is_static = attr->is_static;
  var->is_tls = attr->is_tls;
  var->is_gpu_shared = attr->is_gpu_shared;
  var->gpu_shared_idx = -1;
  if (attr->is_used)
    var->is_root = true;
  if (attr->is_weak)
    record_weak_symbol(var->name);
  if (attr->align)
    var->align = attr->align;

  if (equal(tok, "="))
    gvar_initializer(&tok, tok->next, var);
  else if (!attr->is_extern)
    var->is_tentative = true;
  return tok;
}

static Token *external_declarators(Token *tok, Type *basety, VarAttr *shared_attr) {
  bool first = true;

  while (!consume(&tok, tok, ";")) {
    if (!first)
      tok = skip(tok, ",");
    first = false;

    VarAttr attr = *shared_attr;
    if (is_function(tok, basety)) {
      bool has_body;
      tok = function(tok, basety, &attr, &has_body);
      if (has_body)
        return tok;
    } else {
      tok = global_variable(tok, basety, &attr);
    }
  }
  return tok;
}

static bool is_function(Token *tok, Type *basety) {
  if (equal(tok, ";"))
    return false;

  Type dummy = {};
  return declarator(&tok, tok, basety ? basety : &dummy)->kind == TY_FUNC;
}

static void scan_globals(void) {
  Obj head;
  Obj *cur = &head;

  for (Obj *var = globals; var; var = var->next) {
    if (!var->is_tentative) {
      cur = cur->next = var;
      continue;
    }

    Obj *var2 = globals;
    for (; var2; var2 = var2->next)
      if (var != var2 && var2->is_definition && !strcmp(var->name, var2->name))
        break;

    // If there's another definition, the tentative definition is redundant.
    // It stops being a definition here rather than only being left out of the
    // list: a reference made after it was declared still points at this object,
    // and codegen resolves a reference that is not a definition by name -- which
    // is how "int y = 7; int y;" reads 7 instead of reading from address zero.
    if (!var2) {
      if (var->ty->kind == TY_ARRAY && var->ty->array_len < 0)
        var->ty = array_of(var->ty->base, 1);
      if (var->ty->size < 0)
        error_tok(var->tok, "variable has incomplete type");
      cur = cur->next = var;
    } else {
      var->is_definition = false;
    }
  }

  cur->next = NULL;
  globals = head.next;
}

static void declare_builtin_functions(void) {
  Type *ty = func_type(pointer_to(ty_void));
  ty->params = copy_type(ty_int);
  builtin_alloca = new_gvar("alloca", ty);
  builtin_alloca->is_definition = false;
  builtin_alloca->is_alloca_builtin = true;

  Type *bty = func_type(pointer_to(ty_void));
  bty->params = copy_type(target.ptr_size == 8 ? ty_ulong : ty_uint);
  Obj *ba = new_gvar("__builtin_alloca", bty);
  ba->is_definition = false;
  ba->is_alloca_builtin = true;
}

// program = (typedef | function-definition | global-variable)*
Obj *parse(Token *tok, int tu) {
  // Each unit has its own scope: a file-scope static of one unit must not be
  // visible in another, and a struct tag or typedef belongs to its unit.
  cur_tu = tu;
  scope = &(Scope){};
  pragma_pack_align = 0;
  declare_builtin_functions();
  globals = NULL;

  while (tok->kind != TK_EOF) {
    if (equal(tok, "__wcc_pragma_weak__")) {
      tok = tok->next;
      if (tok->kind == TK_IDENT) {
        record_weak_symbol(strndup(tok->loc, tok->len));
        tok = tok->next;
      }
      continue;
    }
    if (equal(tok, "__wcc_pragma_pack__")) {
      pragma_pack_align = tok->next->val;
      tok = tok->next->next;
      continue;
    }
    VarAttr attr = {};
    while (decl_prefix(&tok, tok, &attr))
      ;
    if (tok->kind == TK_EOF)
      break;
    Type *basety = declspec(&tok, tok, &attr);

    if (attr.is_typedef) {
      tok = parse_typedef(tok, basety, &attr, NULL);
      continue;
    }

    tok = external_declarators(tok, basety, &attr);
  }

  if (native_link)
    settle_inline_definitions();

  drop_dead_globals();

  scan_globals();
  return globals;
}
