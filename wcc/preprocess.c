// This file implements the C preprocessor.
//
// The preprocessor takes a list of tokens as an input and returns a
// new list of tokens as an output.
//
// The preprocessing language is designed in such a way that that's
// guaranteed to stop even if there is a recursive macro.
// Informally speaking, a macro is applied only once for each token.
// That is, if a macro token T appears in a result of direct or
// indirect macro expansion of T, T won't be expanded any further.
// For example, if T is defined as U, and U is defined as T, then
// token T is expanded to U and then to T and the macro expansion
// stops at that point.
//
// To achieve the above behavior, we attach for each token a set of
// macro names from which the token is expanded. The set is called
// "hideset". Hideset is initially empty, and every time we expand a
// macro, the macro name is added to the resulting tokens' hidesets.
//
// The above macro expansion algorithm is explained in this document
// written by Dave Prossor, which is used as a basis for the
// standard's wording:
// https://github.com/rui314/chibicc/wiki/cpp.algo.pdf

#include "wcc.h"
#include "embed.h"

// One file, one entry. A header is reached through the search path and musl's
// wrappers reach the next one with "#include_next", so the same file arrives
// spelled more than one way: "./a/../b/x.h" and "b/x.h" are the same file.
//
// This collapses "." and ".." and runs of slashes, and stops there. Following
// symbolic links would take readlink, which this program links against its own
// libc to get and does not have; two spellings that differ only by a link cost
// one extra line in the list, not a wrong answer.
static const char *collapse_path(const char *path) {
  static char out[4096];
  size_t n = 0;
  bool absolute = path[0] == '/';
  size_t floor = absolute ? 1 : 0;

  if (absolute)
    out[n++] = '/';

  for (const char *p = path; *p;) {
    while (*p == '/')
      p++;
    if (!*p)
      break;
    const char *seg = p;
    while (*p && *p != '/')
      p++;
    size_t len = (size_t)(p - seg);

    if (len == 1 && seg[0] == '.')
      continue;

    if (len == 2 && seg[0] == '.' && seg[1] == '.') {
      if (n > floor) {
        if (out[n - 1] == '/')
          n--;
        while (n > floor && out[n - 1] != '/')
          n--;
        continue;
      }
      // "/.." is "/". A relative path can walk above where it started, and what
      // is up there is not this function's to know, so the ".." stays literal.
      if (absolute)
        continue;
    }

    if (n > 0 && out[n - 1] != '/')
      out[n++] = '/';
    if (n + len >= sizeof(out))
      return path; // longer than this can hold: leave it spelled as it came
    memcpy(out + n, seg, len);
    n += len;
  }

  if (n == 0)
    out[n++] = '.';
  out[n] = '\0';
  return out;
}

typedef struct MacroParam MacroParam;
struct MacroParam {
  MacroParam *next;
  char *name;
};

typedef struct MacroArg MacroArg;
struct MacroArg {
  MacroArg *next;
  char *name;
  bool is_va_args;
  Token *tok;
  Token *expanded;
};

typedef Token *macro_handler_fn(Token *);

typedef struct Macro Macro;
struct Macro {
  char *name;
  bool is_objlike;
  MacroParam *params;
  char *va_args_name;
  Token *body;
  macro_handler_fn *handler;
};

// `#if` can be nested, so we use a stack to manage nested `#if`s.
typedef struct CondIncl CondIncl;
struct CondIncl {
  CondIncl *next;
  enum { IN_THEN, IN_ELIF, IN_ELSE } ctx;
  Token *tok;
  bool included;
};

typedef struct Hideset Hideset;
struct Hideset {
  Hideset *next;
  char *name;
};

static HashMap macros;
static CondIncl *cond_incl;
static HashMap pragma_once;
static bool in_condition;

static Token *preprocess2(Token *tok);
static Macro *find_macro(Token *tok);

static bool is_hash(Token *tok) {
  return tok->at_bol && equal(tok, "#");
}

static Token *macro_name(Token *directive) {
  Token *name = directive->next;
  if (name->kind != TK_IDENT || name->at_bol)
    error_tok(directive, "macro name must be an identifier");
  return name;
}

// Some preprocessor directives such as #include allow extraneous
// tokens before newline. This function skips such tokens.
static Token *skip_line(Token *tok) {
  if (tok->at_bol)
    return tok;
  warn_tok(tok, "extra token");
  // Stop at the first token of the next line. The loop condition used to read
  // the other way round, which returned immediately and left the rest of the
  // line in the stream; no caller noticed because every caller skipped from a
  // token that was already at a line start.
  while (tok->kind != TK_EOF && !tok->at_bol)
    tok = tok->next;
  return tok;
}

static Token *copy_token(Token *tok) {
  Token *t = zeroed(sizeof(Token));
  *t = *tok;
  t->next = NULL;
  return t;
}

static Token *new_eof(Token *tok) {
  Token *t = copy_token(tok);
  t->kind = TK_EOF;
  t->len = 0;
  return t;
}

static Hideset *new_hideset(char *name) {
  Hideset *hs = zeroed(sizeof(Hideset));
  hs->name = name;
  return hs;
}

static Hideset *hideset_union(Hideset *hs1, Hideset *hs2) {
  Hideset head = {};
  Hideset *cur = &head;

  for (; hs1; hs1 = hs1->next)
    cur = cur->next = new_hideset(hs1->name);
  cur->next = hs2;
  return head.next;
}

static bool hideset_contains(Hideset *hs, char *s, int len) {
  for (; hs; hs = hs->next)
    if ((int)strlen(hs->name) == len && !strncmp(hs->name, s, len))
      return true;
  return false;
}

static Hideset *hideset_intersection(Hideset *hs1, Hideset *hs2) {
  Hideset head = {};
  Hideset *cur = &head;

  for (; hs1; hs1 = hs1->next)
    if (hideset_contains(hs2, hs1->name, strlen(hs1->name)))
      cur = cur->next = new_hideset(hs1->name);
  return head.next;
}

static Token *add_hideset(Token *tok, Hideset *hs) {
  Token head = {};
  Token *cur = &head;

  for (; tok; tok = tok->next) {
    Token *t = copy_token(tok);
    t->hideset = hideset_union(t->hideset, hs);
    cur = cur->next = t;
  }
  return head.next;
}

static Token *append(Token *tok1, Token *tok2) {
  if (tok1->kind == TK_EOF)
    return tok2;

  Token head = {};
  Token *cur = &head;

  for (; tok1->kind != TK_EOF; tok1 = tok1->next)
    cur = cur->next = copy_token(tok1);
  cur->next = tok2;
  return head.next;
}

static Token *skip_cond_incl2(Token *tok) {
  while (tok->kind != TK_EOF) {
    if (is_hash(tok) &&
        (equal(tok->next, "if") || equal(tok->next, "ifdef") ||
         equal(tok->next, "ifndef"))) {
      tok = skip_cond_incl2(tok->next->next);
      continue;
    }
    if (is_hash(tok) && equal(tok->next, "endif"))
      return tok->next->next;
    tok = tok->next;
  }
  return tok;
}

// Skip until next `#else`, `#elif` or `#endif`.
// Nested `#if` and `#endif` are skipped.
static Token *skip_cond_incl(Token *tok) {
  while (tok->kind != TK_EOF) {
    if (is_hash(tok) &&
        (equal(tok->next, "if") || equal(tok->next, "ifdef") ||
         equal(tok->next, "ifndef"))) {
      tok = skip_cond_incl2(tok->next->next);
      continue;
    }

    if (is_hash(tok) &&
        (equal(tok->next, "elif") || equal(tok->next, "else") ||
         equal(tok->next, "endif")))
      break;
    tok = tok->next;
  }
  return tok;
}

static char *put_escaped(char *out, const char *text, int len) {
  for (int i = 0; i < len; i++) {
    if (text[i] == '\\' || text[i] == '"')
      *out++ = '\\';
    *out++ = text[i];
  }
  return out;
}

static char *quote_string(char *str) {
  int len = strlen(str);
  char *buf = calloc(1, len * 2 + 3);
  char *p = buf;
  *p++ = '"';
  p = put_escaped(p, str, len);
  *p = '"';
  return buf;
}

static Token *new_str_token(char *str, Token *tmpl) {
  char *buf = quote_string(str);
  return tokenize(new_file(tmpl->file->name, tmpl->file->file_no, buf));
}

// Copy all tokens until the next newline, terminate them with
// an EOF token and then returns them. This function is used to
// create a new list of tokens for `#if` arguments.
static Token *copy_line(Token **rest, Token *tok) {
  Token head = {};
  Token *cur = &head;

  for (; !tok->at_bol; tok = tok->next)
    cur = cur->next = copy_token(tok);

  cur->next = new_eof(tok);
  *rest = tok;
  return head.next;
}

static Token *new_num_token(int val, Token *tmpl) {
  char *buf = format("%d\n", val);
  return tokenize(new_file(tmpl->file->name, tmpl->file->file_no, buf));
}

static Token *defined_operator(Token *tok) {
  Token *start = tok;
  bool has_paren = consume(&tok, tok->next, "(");

  if (tok->kind != TK_IDENT)
    error_tok(start, "macro name must be an identifier");
  Token *value = new_num_token(find_macro(tok) ? 1 : 0, start);
  tok = tok->next;

  if (has_paren)
    tok = skip(tok, ")");
  value->next = tok;
  return value;
}

static Token *preprocess_condition(Token *tok) {
  bool outer = in_condition;
  in_condition = true;
  tok = preprocess2(tok);
  in_condition = outer;
  return tok;
}

static void widen_to_intmax(Token *tok) {
  for (Token *t = tok; t->kind != TK_EOF; t = t->next)
    if (t->kind == TK_NUM && is_integer(t->ty))
      t->ty = t->ty->is_unsigned && t->ty->size >= 4 ? ty_ullong : ty_llong;
}

static bool eval_condition(Token **rest, Token *tok) {
  Token *start = tok;
  Token *expr = preprocess_condition(copy_line(rest, tok->next));

  if (expr->kind == TK_EOF)
    error_tok(start, "no expression");

  for (Token *t = expr; t->kind != TK_EOF; t = t->next) {
    if (t->kind == TK_IDENT) {
      Token *next = t->next;
      *t = *new_num_token(0, t);
      t->next = next;
    }
  }

  convert_pp_tokens(expr);
  widen_to_intmax(expr);

  Token *rest2;
  bool holds = const_expr(&rest2, expr) != 0;
  if (rest2->kind != TK_EOF)
    error_tok(rest2, "extra token");
  return holds;
}

static CondIncl *push_cond_incl(Token *tok, bool included) {
  CondIncl *ci = zeroed(sizeof(CondIncl));
  ci->next = cond_incl;
  ci->ctx = IN_THEN;
  ci->tok = tok;
  ci->included = included;
  cond_incl = ci;
  return ci;
}

static Macro *find_macro(Token *tok) {
  if (tok->kind != TK_IDENT)
    return NULL;
  return hashmap_get2(&macros, tok->loc, tok->len);
}

static Macro *add_macro(char *name, bool is_objlike, Token *body) {
  Macro *m = zeroed(sizeof(Macro));
  m->name = name;
  m->is_objlike = is_objlike;
  m->body = body;
  hashmap_put(&macros, name, m);
  return m;
}

static MacroParam *read_macro_params(Token **rest, Token *tok, char **va_args_name) {
  MacroParam head = {};
  MacroParam *cur = &head;

  while (!equal(tok, ")")) {
    if (cur != &head)
      tok = skip(tok, ",");

    if (equal(tok, "...")) {
      *va_args_name = "__VA_ARGS__";
      *rest = skip(tok->next, ")");
      return head.next;
    }

    if (tok->kind != TK_IDENT)
      error_tok(tok, "expected an identifier");

    if (equal(tok->next, "...")) {
      *va_args_name = strndup(tok->loc, tok->len);
      *rest = skip(tok->next->next, ")");
      return head.next;
    }

    MacroParam *m = calloc(1, sizeof(MacroParam));
    m->name = strndup(tok->loc, tok->len);
    cur = cur->next = m;
    tok = tok->next;
  }

  *rest = tok->next;
  return head.next;
}

static void read_macro_definition(Token **rest, Token *tok) {
  if (tok->kind != TK_IDENT)
    error_tok(tok, "macro name must be an identifier");
  char *name = strndup(tok->loc, tok->len);
  tok = tok->next;

  if (!tok->has_space && equal(tok, "(")) {
    char *va_args_name = NULL;
    MacroParam *params = read_macro_params(&tok, tok->next, &va_args_name);

    Macro *m = add_macro(name, false, copy_line(rest, tok));
    m->params = params;
    m->va_args_name = va_args_name;
  } else {
    add_macro(name, true, copy_line(rest, tok));
  }
}

static MacroArg *read_macro_arg_one(Token **rest, Token *tok, bool read_rest) {
  Token head = {};
  Token *cur = &head;
  int level = 0;

  for (;;) {
    // C11 §6.10.3p11: the argument list of a macro invocation may contain
    // preprocessing directives (specifically conditional-inclusion blocks).
    // The preprocessor must resolve those blocks before treating the tokens
    // as argument text.  preprocess2 encounters this token stream from the
    // top level; here we are inside read_macro_arg_one which runs BEFORE
    // preprocess2 has had a chance to strip the #if/#ifdef/#endif tokens.
    // So we replicate the same conditional-compilation logic inline.
    if (is_hash(tok)) {
      Token *hash = tok;
      Token *dir  = tok->next;   /* the directive keyword */
      if (equal(dir, "if")) {
        bool val = eval_condition(&dir, dir);
        push_cond_incl(hash, val);
        tok = val ? dir : skip_cond_incl(dir);
        continue;
      }
      if (equal(dir, "ifdef")) {
        bool defined = find_macro(dir->next);
        push_cond_incl(dir, defined);
        tok = skip_line(dir->next->next);
        if (!defined)
          tok = skip_cond_incl(tok);
        continue;
      }
      if (equal(dir, "ifndef")) {
        bool defined = find_macro(dir->next);
        push_cond_incl(dir, !defined);
        tok = skip_line(dir->next->next);
        if (defined)
          tok = skip_cond_incl(tok);
        continue;
      }
      if (equal(dir, "elif")) {
        if (!cond_incl || cond_incl->ctx == IN_ELSE)
          error_tok(hash, "stray #elif");
        cond_incl->ctx = IN_ELIF;
        if (!cond_incl->included && eval_condition(&dir, dir))
          cond_incl->included = true;
        else
          dir = skip_cond_incl(dir);
        tok = dir;
        continue;
      }
      if (equal(dir, "else")) {
        if (!cond_incl || cond_incl->ctx == IN_ELSE)
          error_tok(hash, "stray #else");
        cond_incl->ctx = IN_ELSE;
        tok = skip_line(dir->next);
        if (cond_incl->included)
          tok = skip_cond_incl(tok);
        continue;
      }
      if (equal(dir, "endif")) {
        if (!cond_incl)
          error_tok(hash, "stray #endif");
        cond_incl = cond_incl->next;
        tok = skip_line(dir->next);
        continue;
      }
      /* Any other directive inside a macro arg list: skip the line. */
      tok = skip_line(dir->next);
      continue;
    }

    if (level == 0 && equal(tok, ")"))
      break;
    if (level == 0 && !read_rest && equal(tok, ","))
      break;

    if (tok->kind == TK_EOF)
      error_tok(tok, "premature end of input");

    if (equal(tok, "("))
      level++;
    else if (equal(tok, ")"))
      level--;

    cur = cur->next = copy_token(tok);
    tok = tok->next;
  }

  cur->next = new_eof(tok);

  MacroArg *arg = zeroed(sizeof(MacroArg));
  arg->tok = head.next;
  *rest = tok;
  return arg;
}

static MacroArg *
read_macro_args(Token **rest, Token *tok, MacroParam *params, char *va_args_name) {
  Token *start = tok;
  tok = tok->next->next;

  MacroArg head = {};
  MacroArg *cur = &head;

  MacroParam *pp = params;
  for (; pp; pp = pp->next) {
    if (cur != &head)
      tok = skip(tok, ",");
    cur = cur->next = read_macro_arg_one(&tok, tok, false);
    cur->name = pp->name;
  }

  if (va_args_name) {
    MacroArg *arg;
    if (equal(tok, ")")) {
      arg = zeroed(sizeof(MacroArg));
      arg->tok = new_eof(tok);
    } else {
      if (pp != params)
        tok = skip(tok, ",");
      arg = read_macro_arg_one(&tok, tok, true);
    }
    arg->name = va_args_name;;
    arg->is_va_args = true;
    cur = cur->next = arg;
  } else if (pp) {
    error_tok(start, "too many arguments");
  }

  skip(tok, ")");
  *rest = tok;
  return head.next;
}

static MacroArg *find_arg(MacroArg *args, Token *tok) {
  for (MacroArg *ap = args; ap; ap = ap->next)
    if (tok->len == (int)strlen(ap->name) && !strncmp(tok->loc, ap->name, tok->len))
      return ap;
  return NULL;
}

static char *join_tokens(Token *tok, Token *end) {
  int len = 1;
  for (Token *t = tok; t != end && t->kind != TK_EOF; t = t->next) {
    if (t != tok && t->has_space)
      len++;
    len += t->len;
  }

  char *buf = calloc(1, len);

  int pos = 0;
  for (Token *t = tok; t != end && t->kind != TK_EOF; t = t->next) {
    if (t != tok && t->has_space)
      buf[pos++] = ' ';
    strncpy(buf + pos, t->loc, t->len);
    pos += t->len;
  }
  buf[pos] = '\0';
  return buf;
}

static bool is_quoted_literal(Token *tok) {
  return tok->kind == TK_STR || tok->kind == TK_NUM;
}

static bool is_spaced(Token *tok) {
  return tok->has_space || tok->at_bol;
}

static Token *stringize(Token *hash, Token *arg) {
  int capacity = 3;
  for (Token *t = arg; t->kind != TK_EOF; t = t->next)
    capacity += t->len * 2 + 1;

  char *buf = calloc(1, capacity);
  char *p = buf;
  *p++ = '"';
  for (Token *t = arg; t->kind != TK_EOF; t = t->next) {
    if (t != arg && is_spaced(t))
      *p++ = ' ';
    if (is_quoted_literal(t)) {
      p = put_escaped(p, t->loc, t->len);
    } else {
      memcpy(p, t->loc, t->len);
      p += t->len;
    }
  }
  *p = '"';

  Token *str = tokenize(new_file(hash->file->name, hash->file->file_no, buf));
  str->at_bol = hash->at_bol;
  str->has_space = hash->has_space;
  return str;
}

static Token *new_placemarker(Token *tmpl) {
  Token *tok = copy_token(tmpl);
  tok->kind = TK_PUNCT;
  tok->len = 0;
  tok->next = new_eof(tmpl);
  return tok;
}

static bool is_placemarker(Token *tok) {
  return tok->len == 0 && tok->kind != TK_EOF;
}

static Token *paste(Token *lhs, Token *rhs) {
  if (is_placemarker(rhs))
    return copy_token(lhs);

  Token *tok;
  if (is_placemarker(lhs)) {
    tok = copy_token(rhs);
  } else {
    char *buf = format("%.*s%.*s", lhs->len, lhs->loc, rhs->len, rhs->loc);
    tok = tokenize(new_file(lhs->file->name, lhs->file->file_no, buf));
    if (tok->kind == TK_EOF || tok->next->kind != TK_EOF)
      error_tok(lhs, "pasting forms '%s', an invalid token", buf);
  }
  tok->at_bol = lhs->at_bol;
  tok->has_space = lhs->has_space;
  return tok;
}

static Token *paste_operand(Token **rest, Token *tok, MacroArg *args) {
  MacroArg *stringized = equal(tok, "#") ? find_arg(args, tok->next) : NULL;
  if (stringized) {
    *rest = tok->next->next;
    return stringize(tok, stringized->tok);
  }

  *rest = tok->next;
  MacroArg *arg = find_arg(args, tok);
  if (arg)
    return arg->tok->kind == TK_EOF ? new_placemarker(tok) : arg->tok;

  Token *single = copy_token(tok);
  single->next = new_eof(tok);
  return single;
}

static Token *append_copies(Token *cur, Token *tok) {
  for (; tok->kind != TK_EOF; tok = tok->next)
    cur = cur->next = copy_token(tok);
  return cur;
}

static Token *expanded_arg(MacroArg *arg) {
  if (!arg->expanded) {
    Token head = {};
    append_copies(&head, arg->tok)->next = new_eof(arg->tok);
    arg->expanded = preprocess2(head.next);
  }
  return arg->expanded;
}

static void drop_placemarkers(Token *head) {
  for (Token *t = head; t->next;) {
    if (is_placemarker(t->next))
      t->next = t->next->next;
    else
      t = t->next;
  }
}

static bool has_varargs(MacroArg *args) {
  for (MacroArg *ap = args; ap; ap = ap->next)
    if (!strcmp(ap->name, "__VA_ARGS__"))
      return ap->tok->kind != TK_EOF;
  return false;
}

static Token *subst(Token *tok, MacroArg *args, bool is_objlike) {
  Token head = {};
  Token *cur = &head;

  while (tok->kind != TK_EOF) {
    if (equal(tok, "#") && !is_objlike) {
      MacroArg *arg = find_arg(args, tok->next);
      if (!arg)
        error_tok(tok->next, "'#' is not followed by a macro parameter");
      cur = cur->next = stringize(tok, arg->tok);
      tok = tok->next->next;
      continue;
    }

    if (equal(tok, ",") && equal(tok->next, "##")) {
      MacroArg *arg = find_arg(args, tok->next->next);
      if (arg && arg->is_va_args) {
        if (arg->tok->kind == TK_EOF) {
          tok = tok->next->next->next;
        } else {
          cur = cur->next = copy_token(tok);
          tok = tok->next->next;
        }
        continue;
      }
    }

    if (equal(tok, "##")) {
      if (cur == &head)
        error_tok(tok, "'##' cannot appear at start of macro expansion");

      if (tok->next->kind == TK_EOF)
        error_tok(tok, "'##' cannot appear at end of macro expansion");

      Token *rhs = paste_operand(&tok, tok->next, args);
      *cur = *paste(cur, rhs);
      cur = append_copies(cur, rhs->next);
      continue;
    }

    if (equal(tok->next, "##")) {
      Token *start = tok;
      Token *lhs = cur;
      cur = append_copies(cur, paste_operand(&tok, tok, args));
      lhs->next->at_bol = start->at_bol;
      lhs->next->has_space = start->has_space;
      continue;
    }

    if (equal(tok, "__VA_OPT__") && equal(tok->next, "(")) {
      MacroArg *arg = read_macro_arg_one(&tok, tok->next->next, true);
      if (has_varargs(args))
        cur = append_copies(cur, subst(arg->tok, args, is_objlike));
      tok = skip(tok, ")");
      continue;
    }

    MacroArg *arg = find_arg(args, tok);
    if (arg) {
      Token *before = cur;
      cur = append_copies(cur, expanded_arg(arg));
      if (cur != before) {
        before->next->at_bol = tok->at_bol;
        before->next->has_space = tok->has_space;
      }
      tok = tok->next;
      continue;
    }

    cur = cur->next = copy_token(tok);
    tok = tok->next;
  }

  cur->next = tok;
  drop_placemarkers(&head);
  return head.next;
}

static Token *append_expansion(Token *body, Token *following, Token *macro_token) {
  if (body->kind == TK_EOF) {
    following->has_space = following->has_space || is_spaced(macro_token);
    return following;
  }
  Token *expansion = append(body, following);
  expansion->at_bol = macro_token->at_bol;
  expansion->has_space = macro_token->has_space;
  return expansion;
}

// If tok is a macro, expand it and return true.
// Otherwise, do nothing and return false.
static bool expand_macro(Token **rest, Token *tok) {
  if (hideset_contains(tok->hideset, tok->loc, tok->len))
    return false;

  Macro *m = find_macro(tok);
  if (!m)
    return false;

  // Built-in dynamic macro application such as __LINE__
  if (m->handler) {
    *rest = m->handler(tok);
    (*rest)->next = tok->next;
    (*rest)->at_bol = tok->at_bol;
    (*rest)->has_space = tok->has_space;
    return true;
  }

  if (m->is_objlike) {
    Hideset *hs = hideset_union(tok->hideset, new_hideset(m->name));
    Token *body = add_hideset(subst(m->body, NULL, true), hs);
    for (Token *t = body; t->kind != TK_EOF; t = t->next)
      t->origin = tok;
    *rest = append_expansion(body, tok->next, tok);
    return true;
  }

  // If a funclike macro token is not followed by an argument list,
  // treat it as a normal identifier.
  if (!equal(tok->next, "("))
    return false;

  Token *macro_token = tok;
  MacroArg *args = read_macro_args(&tok, tok, m->params, m->va_args_name);
  Token *rparen = tok;

  // Tokens that consist a func-like macro invocation may have different
  // hidesets, and if that's the case, it's not clear what the hideset
  // for the new tokens should be. We take the interesection of the
  // macro token and the closing parenthesis and use it as a new hideset
  // as explained in the Dave Prossor's algorithm.
  Hideset *hs = hideset_intersection(macro_token->hideset, rparen->hideset);
  hs = hideset_union(hs, new_hideset(m->name));

  Token *body = subst(m->body, args, false);
  body = add_hideset(body, hs);
  for (Token *t = body; t->kind != TK_EOF; t = t->next)
    t->origin = macro_token;
  *rest = append_expansion(body, tok->next, macro_token);
  return true;
}

// A file the include search can answer: one on disk, or one this compiler
// carries (see embed.h). The two are the same answer to the unit that asked.
static bool source_exists(char *path) {
  return file_exists(path) || embed_lookup(path) != NULL;
}

// The tokens of that file. A path nothing on disk answers to is read out of the
// embedded table under the name it would have had there.
static Token *tokenize_source(char *path) {
  Token *tok = tokenize_file(path);
  if (tok)
    return tok;
  const char *text = embed_lookup(path);
  if (!text)
    return NULL;
  return tokenize_text(path, (char *)text);
}

char *search_include_paths(char *filename) {
  if (filename[0] == '/')
    return filename;

  static HashMap cache;
  char *cached = hashmap_get(&cache, filename);
  if (cached)
    return cached;

  for (int i = 0; i < include_paths.len; i++) {
    char *path = format("%s/%s", include_paths.data[i], filename);
    if (!source_exists(path))
      continue;
    hashmap_put(&cache, filename, path);
    return path;
  }
  return NULL;
}

static int include_path_holding(char *path) {
  int holder = -1;
  size_t longest = 0;
  for (int i = 0; i < include_paths.len; i++) {
    size_t len = strlen(include_paths.data[i]);
    if (len > longest && !strncmp(path, include_paths.data[i], len) && path[len] == '/') {
      holder = i;
      longest = len;
    }
  }
  return holder;
}

static char *search_include_next(char *filename, char *including_file) {
  for (int i = include_path_holding(including_file) + 1; i < include_paths.len; i++) {
    char *path = format("%s/%s", include_paths.data[i], filename);
    if (source_exists(path))
      return path;
  }
  return NULL;
}

static char *read_include_filename(Token **rest, Token *tok, bool *is_dquote) {
  // Pattern 1: #include "foo.h"
  if (tok->kind == TK_STR) {
    // A double-quoted filename for #include is a special kind of
    // token, and we don't want to interpret any escape sequences in it.
    // For example, "\f" in "C:\foo" is not a formfeed character but
    // just two non-control characters, backslash and f.
    // So we don't want to use token->str.
    *is_dquote = true;
    *rest = skip_line(tok->next);
    return strndup(tok->loc + 1, tok->len - 2);
  }

  // Pattern 2: #include <foo.h>
  if (equal(tok, "<")) {
    // Reconstruct a filename from a sequence of tokens between
    // "<" and ">".
    Token *start = tok;

    for (; !equal(tok, ">"); tok = tok->next)
      if (tok->at_bol || tok->kind == TK_EOF)
        error_tok(tok, "expected '>'");

    *is_dquote = false;
    *rest = skip_line(tok->next);
    return join_tokens(start->next, tok);
  }

  // Pattern 3: #include FOO
  // In this case FOO must be macro-expanded to either
  // a single string token or a sequence of "<" ... ">".
  if (tok->kind == TK_IDENT) {
    Token *tok2 = preprocess2(copy_line(rest, tok));
    if (tok2->kind == TK_IDENT)
      error_tok(tok, "expected a filename");
    return read_include_filename(&tok2, tok2, is_dquote);
  }

  error_tok(tok, "expected a filename");
}

// Detect the following "include guard" pattern.
//
//   #ifndef FOO_H
//   #define FOO_H
//   ...
//   #endif
static char *detect_include_guard(Token *tok) {
  if (!is_hash(tok) || !equal(tok->next, "ifndef"))
    return NULL;
  tok = tok->next->next;

  if (tok->kind != TK_IDENT)
    return NULL;

  char *macro = strndup(tok->loc, tok->len);
  tok = tok->next;

  if (!is_hash(tok) || !equal(tok->next, "define") || !equal(tok->next->next, macro))
    return NULL;

  tok = skip_cond_incl(tok);
  bool guards_whole_file = is_hash(tok) && equal(tok->next, "endif") &&
                           tok->next->next->kind == TK_EOF;
  return guards_whole_file ? macro : NULL;
}

// The files one unit read, for the cache entry that will stand for it. Starting
// a unit bumps dep_unit, so a mark an earlier unit left no longer matches and
// nothing has to be cleared.
static HashMap unit_seen;
static int dep_unit = 1;

void dep_begin_unit(void) {
  dep_unit++;
  unit_deps.len = 0;
}

// Record a file this run and this unit depend on, once each, in the order the
// preprocessor reached it. include_file calls this before it consults
// "#pragma once" or an include guard: a header skipped because its guard was
// already defined is still a dependency, since the guard is what decided the
// skip. The same header is reached under more than one spelling, because a musl
// wrapper is "#include_next <stdio.h>" and the search path that reaches it
// spells the way there differently. One file must appear once, so both lists
// hold collapsed paths.
void record_dep(char *path) {
  static HashMap seen;
  if (path[0] == '\0')
    return;

  // The path is kept the way the search path spelled it, only collapsed. Making
  // it absolute would take getcwd, and the compiler built by itself runs against
  // a libc whose getcwd has never been exercised -- it is one more thing that can
  // be wrong, to buy a prefix every reader already knows.
  char *key = (char *)collapse_path(path);
  if (hashmap_get(&seen, key))
    return;
  hashmap_put(&seen, format("%s", key), (void *)1);
  strarray_push(&deps, format("%s", key));

  // The same set again, per unit: two units that read the same header each have
  // to record it, and the map above is about the whole run.
  if (hashmap_get(&unit_seen, key) != (void *)(long)dep_unit) {
    hashmap_put(&unit_seen, format("%s", key), (void *)(long)dep_unit);
    strarray_push(&unit_deps, format("%s", key));
  }
}

static Token *include_file(Token *tok, char *path, Token *filename_tok) {
  record_dep(path);

  if (hashmap_get(&pragma_once, path))
    return tok;

  // If we read the same file before, and if the file was guarded
  // by the usual #ifndef ... #endif pattern, we may be able to
  // skip the file without opening it.
  static HashMap include_guards;
  char *guard_name = hashmap_get(&include_guards, path);
  if (guard_name && hashmap_get(&macros, guard_name))
    return tok;

  Token *tok2 = tokenize_source(path);
  if (!tok2)
    error_tok(filename_tok, "%s: cannot open file: %s", path, strerror(errno));

  guard_name = detect_include_guard(tok2);
  if (guard_name)
    hashmap_put(&include_guards, path, guard_name);

  return append(tok2, tok);
}

static void read_line_marker(Token **rest, Token *tok) {
  Token *start = tok;
  tok = preprocess(copy_line(rest, tok));

  if (tok->kind != TK_NUM || tok->ty->kind != TY_INT)
    error_tok(tok, "invalid line marker");
  start->file->line_delta = tok->val - start->line_no - 1;

  tok = tok->next;
  if (tok->kind == TK_EOF)
    return;

  if (tok->kind != TK_STR)
    error_tok(tok, "filename expected");
  start->file->display_name = tok->str;
}

static Token *pragma_operator(Token *tok) {
  Token *text = skip(tok->next, "(");
  if (text->kind != TK_STR || text->ty->base->kind != TY_CHAR)
    error_tok(text, "_Pragma takes a string literal");
  char *line = format("#pragma %s\n", text->str);
  Token *produced = preprocess2(tokenize(new_file(tok->file->name, tok->file->file_no, line)));
  return append(produced, skip(text->next, ")"));
}

static Token *preprocess2(Token *tok) {
  Token head = {};
  Token *cur = &head;

  while (tok->kind != TK_EOF) {
    if (in_condition && equal(tok, "defined")) {
      Token *value = defined_operator(tok);
      cur = cur->next = value;
      tok = value->next;
      continue;
    }

    if (equal(tok, "_Pragma") && equal(tok->next, "(")) {
      tok = pragma_operator(tok);
      continue;
    }

    if (expand_macro(&tok, tok))
      continue;

    if (!is_hash(tok)) {
      tok->line_delta = tok->file->line_delta;
      tok->filename = tok->file->display_name;
      cur = cur->next = tok;
      tok = tok->next;
      continue;
    }

    Token *start = tok;
    tok = tok->next;

    if (equal(tok, "include")) {
      bool is_dquote;
      char *filename = read_include_filename(&tok, tok->next, &is_dquote);

      if (filename[0] != '/' && is_dquote) {
        char *path = format("%s/%s", dirname(strdup(start->file->name)), filename);
        if (source_exists(path)) {
          tok = include_file(tok, path, start->next->next);
          continue;
        }
      }

      char *path = search_include_paths(filename);
      tok = include_file(tok, path ? path : filename, start->next->next);
      continue;
    }

    if (equal(tok, "include_next")) {
      bool ignore;
      char *filename = read_include_filename(&tok, tok->next, &ignore);
      char *path = search_include_next(filename, start->file->name);
      tok = include_file(tok, path ? path : filename, start->next->next);
      continue;
    }

    if (equal(tok, "define")) {
      read_macro_definition(&tok, tok->next);
      continue;
    }

    if (equal(tok, "undef")) {
      tok = macro_name(tok);
      undef_macro(strndup(tok->loc, tok->len));
      tok = skip_line(tok->next);
      continue;
    }

    if (equal(tok, "if")) {
      bool val = eval_condition(&tok, tok);
      push_cond_incl(start, val);
      if (!val)
        tok = skip_cond_incl(tok);
      continue;
    }

    if (equal(tok, "ifdef")) {
      bool defined = find_macro(macro_name(tok));
      push_cond_incl(tok, defined);
      tok = skip_line(tok->next->next);
      if (!defined)
        tok = skip_cond_incl(tok);
      continue;
    }

    if (equal(tok, "ifndef")) {
      bool defined = find_macro(macro_name(tok));
      push_cond_incl(tok, !defined);
      tok = skip_line(tok->next->next);
      if (defined)
        tok = skip_cond_incl(tok);
      continue;
    }

    if (equal(tok, "elif")) {
      if (!cond_incl || cond_incl->ctx == IN_ELSE)
        error_tok(start, "stray #elif");
      cond_incl->ctx = IN_ELIF;

      if (!cond_incl->included && eval_condition(&tok, tok))
        cond_incl->included = true;
      else
        tok = skip_cond_incl(tok);
      continue;
    }

    if (equal(tok, "else")) {
      if (!cond_incl || cond_incl->ctx == IN_ELSE)
        error_tok(start, "stray #else");
      cond_incl->ctx = IN_ELSE;
      tok = skip_line(tok->next);

      if (cond_incl->included)
        tok = skip_cond_incl(tok);
      continue;
    }

    if (equal(tok, "endif")) {
      if (!cond_incl)
        error_tok(start, "stray #endif");
      cond_incl = cond_incl->next;
      tok = skip_line(tok->next);
      continue;
    }

    if (equal(tok, "line")) {
      read_line_marker(&tok, tok->next);
      continue;
    }

    if (tok->kind == TK_PP_NUM) {
      read_line_marker(&tok, tok);
      continue;
    }

    if (equal(tok, "pragma") && equal(tok->next, "once")) {
      hashmap_put(&pragma_once, tok->file->name, (void *)1);
      tok = skip_line(tok->next->next);
      continue;
    }

    if (equal(tok, "pragma") && equal(tok->next, "weak")) {
      Token *t = tok->next->next;
      if (!t->at_bol && t->kind == TK_IDENT) {
        char *sym = strndup(t->loc, t->len);
        record_weak_symbol(sym);
        Token *pt = tokenize(new_file("<pragma>", 1, format("__wcc_pragma_weak__ %s", sym)));
        Token *tail = pt;
        while (tail->next && tail->next->kind != TK_EOF)
          tail = tail->next;
        tail->next = NULL;
        cur->next = pt;
        cur = tail;
      }
      while (!t->at_bol)
        t = t->next;
      tok = t;
      continue;
    }

    if (equal(tok, "pragma") && equal(tok->next, "pack")) {
      Token *t = tok->next->next;
      int pack_val = -1;
      bool is_pop = false;
      if (!t->at_bol && equal(t, "(")) {
        t = t->next;
        if (!t->at_bol && equal(t, "push")) {
          t = t->next;
          if (!t->at_bol && equal(t, ",")) {
            t = t->next;
            if (!t->at_bol && t->kind == TK_PP_NUM)
              pack_val = strtol(strndup(t->loc, t->len), NULL, 10);
          }
        } else if (!t->at_bol && equal(t, "pop")) {
          is_pop = true;
        } else if (!t->at_bol && t->kind == TK_PP_NUM) {
          pack_val = strtol(strndup(t->loc, t->len), NULL, 10);
        } else if (!t->at_bol && equal(t, ")")) {
          is_pop = true;
        }
      }
      if (is_pop) {
        Token *pt = tokenize(new_file("<pragma>", 1, "__wcc_pragma_pack_pop__"));
        pt->next = NULL;
        cur = cur->next = pt;
      } else if (pack_val == 1) {
        Token *pt = tokenize(new_file("<pragma>", 1, "__wcc_pragma_pack_1__"));
        pt->next = NULL;
        cur = cur->next = pt;
      }
      while (!t->at_bol)
        t = t->next;
      tok = t;
      continue;
    }

    if (equal(tok, "pragma")) {
      do {
        tok = tok->next;
      } while (!tok->at_bol);
      continue;
    }

    if (equal(tok, "error"))
      error_tok(tok, "error");

    if (equal(tok, "warning")) {
      warn_tok(tok, "warning");
      tok = tok->next;
      continue;
    }

    // `#`-only line is legal. It's called a null directive.
    if (tok->at_bol)
      continue;

    error_tok(tok, "invalid preprocessor directive");
  }

  cur->next = tok;
  return head.next;
}

bool macro_defined(char *name) {
  return hashmap_get(&macros, name) != NULL;
}

void define_macro(char *name, char *buf) {
  Token *tok = tokenize(new_file("<built-in>", 1, buf));
  add_macro(name, true, tok);
}

void undef_macro(char *name) {
  hashmap_delete(&macros, name);
}

static Macro *add_builtin(char *name, macro_handler_fn *fn) {
  Macro *m = add_macro(name, true, NULL);
  m->handler = fn;
  return m;
}

static Token *file_macro(Token *tmpl) {
  while (tmpl->origin)
    tmpl = tmpl->origin;
  return new_str_token(tmpl->file->display_name, tmpl);
}

static Token *line_macro(Token *tmpl) {
  while (tmpl->origin)
    tmpl = tmpl->origin;
  int i = tmpl->line_no + tmpl->file->line_delta;
  return new_num_token(i, tmpl);
}

// __COUNTER__ is expanded to serial values starting from 0.
static Token *counter_macro(Token *tmpl) {
  static int i = 0;
  return new_num_token(i++, tmpl);
}

// __TIMESTAMP__ is expanded to a string describing the last
// modification time of the current file. E.g.
// "Fri Jul 24 01:32:50 2020"
static Token *timestamp_macro(Token *tmpl) {
  struct stat st;
  if (stat(tmpl->file->name, &st) != 0)
    return new_str_token("??? ??? ?? ??:??:?? ????", tmpl);

  char buf[30];
#ifdef _WIN32
  const char *ct = ctime(&st.st_mtime);
  if (!ct)
    return new_str_token("??? ??? ?? ??:??:?? ????", tmpl);
  strncpy(buf, ct, 24);
#else
  ctime_r(&st.st_mtime, buf);
#endif
  buf[24] = '\0';
  return new_str_token(buf, tmpl);
}

static Token *base_file_macro(Token *tmpl) {
  return new_str_token(base_file, tmpl);
}

// __DATE__ is expanded to the current date, e.g. "May 17 2020".
static char *format_date(struct tm *tm) {
  static char mon[][4] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
  };

  return format("\"%s %2d %d\"", mon[tm->tm_mon], tm->tm_mday, tm->tm_year + 1900);
}

// __TIME__ is expanded to the current time, e.g. "13:34:03".
static char *format_time(struct tm *tm) {
  return format("\"%02d:%02d:%02d\"", tm->tm_hour, tm->tm_min, tm->tm_sec);
}

// A translation unit starts from the predefined macros and nothing else: the
// ones the previous unit defined are its own business, and a header it included
// must be able to be included again by name.
void init_macros(void) {
  macros = (HashMap){};

  // Common predefined macros
  define_macro("__C99_MACRO_WITH_VA_ARGS", "1");
  define_macro("__SIZEOF_DOUBLE__", "8");
  define_macro("__SIZEOF_FLOAT__", "4");
  define_macro("__SIZEOF_INT__", "4");
  define_macro("__SIZEOF_LONG_LONG__", "8");
  define_macro("__SIZEOF_SHORT__", "2");
  define_macro("__SIZEOF_LONG__", format("%d", target.long_size));
  define_macro("__SIZEOF_POINTER__", format("%d", target.ptr_size));
  define_macro("__SIZEOF_PTRDIFF_T__", format("%d", target.ptr_size));
  define_macro("__SIZEOF_SIZE_T__", format("%d", target.ptr_size));
  define_macro("__SIZEOF_LONG_DOUBLE__", format("%d", target.ldouble_size));
  define_macro("__SIZE_TYPE__", "unsigned long");
  define_macro("__SSIZE_TYPE__", "long");
  define_macro("__PTRDIFF_TYPE__", "long");
  define_macro("__INTPTR_TYPE__", "long");
  define_macro("__UINTPTR_TYPE__", "unsigned long");
  define_macro("__STDC_HOSTED__", "1");
  define_macro("__STDC_NO_COMPLEX__", "1");
  define_macro("__STDC_UTF_16__", "1");
  define_macro("__STDC_UTF_32__", "1");
  define_macro("__STDC_VERSION__", "201112L");
  define_macro("__STDC__", "1");
  define_macro("__USER_LABEL_PREFIX__", (char *)target.user_label_prefix);
  define_macro("__wcc__", "1");
  define_macro("__extension__", "");
  define_macro("__alignof", "_Alignof");
  define_macro("__alignof__", "_Alignof");
  define_macro("__const", "const");
  define_macro("__const__", "const");
  define_macro("__inline", "inline");
  define_macro("__inline__", "inline");
  define_macro("__signed", "signed");
  define_macro("__signed__", "signed");
  define_macro("__typeof__", "typeof");
  define_macro("__volatile", "volatile");
  define_macro("__volatile__", "volatile");
  define_macro("__ORDER_LITTLE_ENDIAN__", "1234");
  define_macro("__ORDER_BIG_ENDIAN__", "4321");
  define_macro("__ORDER_PDP_ENDIAN__", "3412");
  define_macro("__BYTE_ORDER__", "1234");

  // Data model macros and width-dependent limits
  define_macro("__CHAR_BIT__", "8");
  define_macro("__ATOMIC_RELAXED", "0");
  define_macro("__ATOMIC_CONSUME", "1");
  define_macro("__ATOMIC_ACQUIRE", "2");
  define_macro("__ATOMIC_RELEASE", "3");
  define_macro("__ATOMIC_ACQ_REL", "4");
  define_macro("__ATOMIC_SEQ_CST", "5");
  define_macro("__SCHAR_MAX__", "127");
  define_macro("__SHRT_MAX__", "32767");
  define_macro("__INT_MAX__", "2147483647");
  define_macro("__LONG_LONG_MAX__", "9223372036854775807LL");
  bool is_apple = target.kind == TGT_DARWIN_X86_64 || target.kind == TGT_DARWIN_ARM64 ||
                  target.kind == TGT_IOS_ARM64;
  define_macro("__WCHAR_MAX__", is_apple ? "2147483647" : "4294967295U");
  define_macro("__WCHAR_MIN__", is_apple ? "(-2147483647-1)" : "0U");
  define_macro("__WINT_MAX__", "4294967295U");
  define_macro("__WINT_MIN__", "0U");

  if (target.ptr_size == 4) {
    define_macro("__ILP32__", "1");
    define_macro("__LONG_MAX__", "2147483647L");
    define_macro("__SIZE_MAX__", "4294967295UL");
    define_macro("__PTRDIFF_MAX__", "2147483647L");
    define_macro("__INTPTR_MAX__", "2147483647L");
    define_macro("__UINTPTR_MAX__", "4294967295UL");
    define_macro("__INTMAX_TYPE__", "long long");
    define_macro("__UINTMAX_TYPE__", "unsigned long long");
    define_macro("__INTMAX_MAX__", "9223372036854775807LL");
    define_macro("__UINTMAX_MAX__", "18446744073709551615ULL");
  } else {
    define_macro("_LP64", "1");
    define_macro("__LP64__", "1");
    define_macro("__SIZEOF_INT128__", "16");
    define_macro("__LONG_MAX__", "9223372036854775807L");
    define_macro("__SIZE_MAX__", "18446744073709551615UL");
    define_macro("__PTRDIFF_MAX__", "9223372036854775807L");
    define_macro("__INTPTR_MAX__", "9223372036854775807L");
    define_macro("__UINTPTR_MAX__", "18446744073709551615UL");
    define_macro("__INTMAX_TYPE__", "long");
    define_macro("__UINTMAX_TYPE__", "unsigned long");
    define_macro("__INTMAX_MAX__", "9223372036854775807L");
    define_macro("__UINTMAX_MAX__", "18446744073709551615UL");
  }

  // Target platform identification macros
  switch (target.kind) {
  case TGT_WASM32:
    define_macro("__wasm", "1");
    define_macro("__wasm__", "1");
    define_macro("__wasm32", "1");
    define_macro("__wasm32__", "1");
    define_macro("__wasi__", "1");
    define_macro("__wasip1__", "1");
    define_macro("HAVE_MMAP", "0");
    break;
  case TGT_LINUX_X86_64:
    define_macro("__x86_64__", "1");
    define_macro("__x86_64", "1");
    define_macro("__amd64__", "1");
    define_macro("__amd64", "1");
    define_macro("__linux__", "1");
    define_macro("__linux", "1");
    define_macro("linux", "1");
    define_macro("__unix__", "1");
    define_macro("__unix", "1");
    define_macro("__ELF__", "1");
    break;
  case TGT_LINUX_ARM64:
    define_macro("__aarch64__", "1");
    define_macro("__linux__", "1");
    define_macro("__linux", "1");
    define_macro("linux", "1");
    define_macro("__unix__", "1");
    define_macro("__unix", "1");
    define_macro("__ELF__", "1");
    break;
  case TGT_DARWIN_X86_64:
    define_macro("__x86_64__", "1");
    define_macro("__x86_64", "1");
    define_macro("__amd64__", "1");
    define_macro("__amd64", "1");
    define_macro("__APPLE__", "1");
    define_macro("__MACH__", "1");
    define_macro("TARGET_OS_OSX", "1");
    define_macro("TARGET_OS_IPHONE", "0");
    break;
  case TGT_DARWIN_ARM64:
    define_macro("__aarch64__", "1");
    define_macro("__arm64__", "1");
    define_macro("__APPLE__", "1");
    define_macro("__MACH__", "1");
    define_macro("TARGET_OS_OSX", "1");
    define_macro("TARGET_OS_IPHONE", "0");
    break;
  case TGT_IOS_ARM64:
    define_macro("__aarch64__", "1");
    define_macro("__arm64__", "1");
    define_macro("__APPLE__", "1");
    define_macro("__MACH__", "1");
    define_macro("TARGET_OS_OSX", "0");
    define_macro("TARGET_OS_IPHONE", "1");
    break;
  case TGT_WINDOWS_X86_64:
    define_macro("__x86_64__", "1");
    define_macro("__x86_64", "1");
    define_macro("__amd64__", "1");
    define_macro("__amd64", "1");
    define_macro("_WIN32", "1");
    define_macro("_WIN64", "1");
    define_macro("__LLP64__", "1");
    break;
  case TGT_WINDOWS_ARM64:
    define_macro("__aarch64__", "1");
    define_macro("_WIN32", "1");
    define_macro("_WIN64", "1");
    define_macro("__LLP64__", "1");
    break;
  case TGT_GPU64:
    define_macro("__njvm_gpu__", "1");
    define_macro("__gpu64__", "1");
    define_macro("__LP64__", "1");
    break;
  }
  define_macro("__WCHAR_TYPE__", is_apple ? "int" : "unsigned int");
  define_macro("__WINT_TYPE__", "unsigned int");
  define_macro("__CHAR16_TYPE__", "unsigned short");
  define_macro("__CHAR32_TYPE__", "unsigned int");

  add_builtin("__FILE__", file_macro);
  add_builtin("__LINE__", line_macro);
  add_builtin("__COUNTER__", counter_macro);
  add_builtin("__TIMESTAMP__", timestamp_macro);
  add_builtin("__BASE_FILE__", base_file_macro);

  time_t now = time(NULL);
  struct tm *tm = localtime(&now);
  define_macro("__DATE__", format_date(tm));
  define_macro("__TIME__", format_time(tm));
}

typedef enum {
  STR_NONE, STR_UTF8, STR_UTF16, STR_UTF32, STR_WIDE,
} StringKind;

static StringKind getStringKind(Token *tok) {
  if (!strncmp(tok->loc, "u8", 2))
    return STR_UTF8;

  switch (tok->loc[0]) {
  case '"': return STR_NONE;
  case 'u': return STR_UTF16;
  case 'U': return STR_UTF32;
  case 'L': return STR_WIDE;
  }
  unreachable();
}

// Concatenate adjacent string literals into a single string literal
// as per the C spec.
void join_adjacent_string_literals(Token *tok) {
  // First pass: If regular string literals are adjacent to wide
  // string literals, regular string literals are converted to a wide
  // type before concatenation. In this pass, we do the conversion.
  for (Token *tok1 = tok; tok1->kind != TK_EOF;) {
    if (tok1->kind != TK_STR || tok1->next->kind != TK_STR) {
      tok1 = tok1->next;
      continue;
    }

    StringKind kind = getStringKind(tok1);
    Type *basety = tok1->ty->base;

    for (Token *t = tok1->next; t->kind == TK_STR; t = t->next) {
      StringKind k = getStringKind(t);
      if (kind == STR_NONE) {
        kind = k;
        basety = t->ty->base;
      } else if (k != STR_NONE && kind != k) {
        error_tok(t, "unsupported non-standard concatenation of string literals");
      }
    }

    if (basety->size > 1)
      for (Token *t = tok1; t->kind == TK_STR; t = t->next)
        if (t->ty->base->size == 1)
          *t = *tokenize_string_literal(t, basety);

    while (tok1->kind == TK_STR)
      tok1 = tok1->next;
  }

  // Second pass: concatenate adjacent string literals.
  for (Token *tok1 = tok; tok1->kind != TK_EOF;) {
    if (tok1->kind != TK_STR || tok1->next->kind != TK_STR) {
      tok1 = tok1->next;
      continue;
    }

    Token *tok2 = tok1->next;
    while (tok2->kind == TK_STR)
      tok2 = tok2->next;

    int len = tok1->ty->array_len;
    for (Token *t = tok1->next; t != tok2; t = t->next)
      len = len + t->ty->array_len - 1;

    char *buf = calloc(tok1->ty->base->size, len);

    int i = 0;
    for (Token *t = tok1; t != tok2; t = t->next) {
      memcpy(buf + i, t->str, t->ty->size);
      i = i + t->ty->size - t->ty->base->size;
    }

    *tok1 = *copy_token(tok1);
    tok1->ty = array_of(tok1->ty->base, len);
    tok1->str = buf;
    tok1->next = tok2;
    tok1 = tok2;
  }
}

// Everything preprocess does except joining adjacent string literals.
//
// The cache stores this form. A joined literal is one token whose loc/len still
// covers only the first literal it was built from -- the text of the pieces after
// it is reachable through tok->str and nowhere else -- so joining before the
// write loses them.
Token *preprocess_to_join(Token *tok) {
  tok = preprocess2(tok);
  if (cond_incl)
    error_tok(cond_incl->tok, "unterminated conditional directive");
  convert_pp_tokens(tok);

  for (Token *t = tok; t; t = t->next)
    t->line_no += t->line_delta;
  return tok;
}

Token *preprocess(Token *tok) {
  tok = preprocess_to_join(tok);
  join_adjacent_string_literals(tok);
  return tok;
}
