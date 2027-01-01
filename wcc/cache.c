#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "wcc.h"
#include "cache.h"
#include <sys/stat.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifdef _WIN32
#include <direct.h>
#define WCC_MKDIR(p) _mkdir(p)
#define WCC_MTIME_SEC(st) ((long long)(st).st_mtime)
#define WCC_MTIME_NSEC(st) (0LL)
#define WCC_CTIME_SEC(st) ((long long)(st).st_ctime)
#define WCC_CTIME_NSEC(st) (0LL)
#elif defined(__APPLE__)
#define WCC_MKDIR(p) mkdir((p), 0755)
#define WCC_MTIME_SEC(st) ((long long)(st).st_mtimespec.tv_sec)
#define WCC_MTIME_NSEC(st) ((long long)(st).st_mtimespec.tv_nsec)
#define WCC_CTIME_SEC(st) ((long long)(st).st_ctimespec.tv_sec)
#define WCC_CTIME_NSEC(st) ((long long)(st).st_ctimespec.tv_nsec)
#else
#define WCC_MKDIR(p) mkdir((p), 0755)
#define WCC_MTIME_SEC(st) ((long long)(st).st_mtim.tv_sec)
#define WCC_MTIME_NSEC(st) ((long long)(st).st_mtim.tv_nsec)
#define WCC_CTIME_SEC(st) ((long long)(st).st_ctim.tv_sec)
#define WCC_CTIME_NSEC(st) ((long long)(st).st_ctim.tv_nsec)
#endif

#ifdef __wasi__
#define WCC_PROCESS_ID() 0L
#else
#define WCC_PROCESS_ID() ((long)getpid())
#endif

#define CACHE_VERSION "wcc-cache 5"

#define HASH_SEED 14695981039346656037ULL

static char *cache_dir;
static bool cache_checked;
static const char *program_path;
static struct timespec started;

void cache_set_program_path(const char *path) {
  program_path = path;
#ifdef _WIN32
  started.tv_sec = time(NULL);
#else
  clock_gettime(CLOCK_REALTIME, &started);
#endif
}

static void ensure_cache_dir(void) {
  if (cache_checked)
    return;
  cache_checked = true;

  const char *env = getenv("WNJR_CACHE");
  if (env && !strcmp(env, "0"))
    return;

#ifdef __wasi__
  char *xdg = getenv("XDG_CACHE_HOME");
  if (xdg && xdg[0] != '\0') {
    cache_dir = format("%s/wcc", xdg);
  } else {
    cache_dir = ".wcc-cache";
  }
#else
  char *xdg = getenv("XDG_CACHE_HOME");
  if (xdg && xdg[0] == '/') {
    cache_dir = format("%s/wcc", xdg);
  } else {
    char *home = getenv("HOME");
    if (home) {
      cache_dir = format("%s/.cache/wcc", home);
    } else {
      return;
    }
  }
#endif

  char *path_copy = strdup(cache_dir);
  char *p = path_copy;
  if (*p == '/')
    p++;
  
  for (; *p; p++) {
    if (*p == '/') {
      *p = '\0';
      WCC_MKDIR(path_copy);
      *p = '/';
    }
  }
  WCC_MKDIR(path_copy);
  free(path_copy);
}

static bool cache_ready(void) {
  ensure_cache_dir();
  return cache_dir != NULL;
}

static uint64_t hash_bytes(const void *data, size_t len, uint64_t h) {
  const uint8_t *p = data;
  for (size_t i = 0; i < len; i++) {
    h ^= p[i];
    h *= 1099511628211ULL;
  }
  return h;
}

static uint64_t hash_string(const char *s, uint64_t h) {
  size_t len = strlen(s);
  return hash_bytes(s, len, hash_bytes(&len, sizeof(len), h));
}

static uint64_t hash_file(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return 0;

  uint64_t h = HASH_SEED;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    h = hash_bytes(buf, n, h);
  fclose(f);
  return h ? h : 1;
}

static bool stat_compiler(struct stat *st) {
#ifdef __APPLE__
  char path[4096];
  uint32_t size = sizeof(path);
  return _NSGetExecutablePath(path, &size) == 0 && stat(path, st) == 0;
#else
  return stat("/proc/self/exe", st) == 0;
#endif
}

static uint64_t compiler_signature(void) {
  static uint64_t sig;
  static bool checked;

  if (!checked) {
    checked = true;
    struct stat st;
    if (stat_compiler(&st)) {
      uint64_t h = HASH_SEED;
      h = hash_bytes(&st.st_size, sizeof(st.st_size), h);
      long long mt_sec = WCC_MTIME_SEC(st);
      long long mt_nsec = WCC_MTIME_NSEC(st);
      h = hash_bytes(&mt_sec, sizeof(mt_sec), h);
      h = hash_bytes(&mt_nsec, sizeof(mt_nsec), h);
      sig = h ? h : 1;
    }
#ifdef __wasi__
    else if (program_path) {
      sig = hash_file(program_path);
      if (!sig)
        sig = 0x7761736d63616368ULL;
    }
#endif
  }
  return sig;
}

static uint64_t hash_flags(uint64_t h, const char *cmdline_defines) {
  h = hash_string(target.ir_target_name, h);
  h = hash_string(cmdline_defines, h);
  for (int i = 0; i < include_paths.len; i++)
    h = hash_string(include_paths.data[i], h);
  uint64_t exe = compiler_signature();
  return hash_bytes(&exe, sizeof(exe), h);
}

static char *key_path_from_hash(uint64_t h) {
  if (!h)
    h = 1;
  return format("%s/%016llx.pp", cache_dir, (unsigned long long)h);
}

static char *key_for_source(const char *path, const char *cmdline_defines) {
  if (!cache_ready() || !compiler_signature())
    return NULL;

  struct stat st;
  if (stat(path, &st) != 0)
    return NULL;

  uint64_t src = hash_file(path);
  if (!src)
    return NULL;

  uint64_t h = HASH_SEED;
  h = hash_string("source", h);
  h = hash_string(path, h);
  h = hash_bytes(&src, sizeof(src), h);
  return key_path_from_hash(hash_flags(h, cmdline_defines));
}

static char *key_for_name(const char *name, const char *cmdline_defines) {
  if (!cache_ready() || !compiler_signature())
    return NULL;

  uint64_t h = HASH_SEED;
  h = hash_string("embedded", h);
  h = hash_string(name, h);
  return key_path_from_hash(hash_flags(h, cmdline_defines));
}

typedef struct {
  uint64_t hash;
  long long size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec;
  unsigned long long inode;
} Signature;

static Signature stat_signature(const struct stat *st) {
  return (Signature){
    .size = (long long)st->st_size,
    .mtime_sec = WCC_MTIME_SEC(*st), .mtime_nsec = WCC_MTIME_NSEC(*st),
    .ctime_sec = WCC_CTIME_SEC(*st), .ctime_nsec = WCC_CTIME_NSEC(*st),
    .inode = (unsigned long long)st->st_ino,
  };
}

static bool same_file_state(Signature a, Signature b) {
  return a.size == b.size && a.inode == b.inode &&
         a.mtime_sec == b.mtime_sec && a.mtime_nsec == b.mtime_nsec &&
         a.ctime_sec == b.ctime_sec && a.ctime_nsec == b.ctime_nsec;
}

static bool changed_since_start(Signature s) {
  return s.ctime_sec > started.tv_sec ||
         (s.ctime_sec == started.tv_sec && s.ctime_nsec >= started.tv_nsec);
}

static bool dep_ok(const char *path, Signature recorded) {
  struct stat st;

  if (stat(path, &st) != 0)
    return recorded.size < 0;
  if (recorded.size < 0)
    return false;
  return same_file_state(stat_signature(&st), recorded) ||
         hash_file(path) == recorded.hash;
}

static bool read_line(char **p, char *buf, size_t cap) {
  char *s = *p;
  if (!*s)
    return false;

  size_t n = 0;
  while (s[n] && s[n] != '\n' && n + 1 < cap) {
    buf[n] = s[n];
    n++;
  }
  buf[n] = 0;

  char *nl = strchr(s, '\n');
  *p = nl ? nl + 1 : s + strlen(s);
  return true;
}

static char *read_entry(char *key_path) {
  if (!key_path)
    return NULL;

  struct stat st;
  if (stat(key_path, &st) != 0)
    return NULL;

  FILE *f = fopen(key_path, "rb");
  if (!f)
    return NULL;

  char *buf = calloc(1, (size_t)st.st_size + 1);
  if (!buf) {
    fclose(f);
    return NULL;
  }
  size_t nread = fread(buf, 1, (size_t)st.st_size, f);
  fclose(f);
  if (nread != (size_t)st.st_size) {
    free(buf);
    return NULL;
  }

  char *p = buf;
  char line[8192];
  StringArray present = {};

  if (!read_line(&p, line, sizeof(line)) || strcmp(line, CACHE_VERSION)) {
    free(buf);
    return NULL;
  }

  while (read_line(&p, line, sizeof(line)) && line[0]) {
    char *q = line;
    if (strncmp(q, "dep ", 4)) {
      free(buf);
      return NULL;
    }
    q += 4;

    Signature recorded;
    recorded.hash = strtoull(q, &q, 16);
    recorded.size = strtoll(q, &q, 10);
    recorded.mtime_sec = strtoll(q, &q, 10);
    recorded.mtime_nsec = strtoll(q, &q, 10);
    recorded.ctime_sec = strtoll(q, &q, 10);
    recorded.ctime_nsec = strtoll(q, &q, 10);
    recorded.inode = strtoull(q, &q, 10);
    q++;

    if (!dep_ok(q, recorded)) {
      free(buf);
      return NULL;
    }
    if (recorded.size >= 0)
      strarray_push(&present, strdup(q));
  }
  for (int i = 0; i < present.len; i++)
    record_dep(present.data[i]);

  size_t rest = strlen(p);
  memmove(buf, p, rest + 1);
  return buf;
}

static bool mentions_time(const char *text) {
  return strstr(text, "__DATE__") || strstr(text, "__TIME__") ||
         strstr(text, "__TIMESTAMP__");
}

static bool depends_on_time(const char *cmdline_defines) {
  if (mentions_time(cmdline_defines))
    return true;
  static int scanned;
  static bool found;
  for (File **files = get_input_files(); !found && files[scanned]; scanned++)
    found = mentions_time(files[scanned]->contents);
  return found;
}

static bool write_deps(FILE *f) {
  for (int i = 0; i < unit_deps.len; i++) {
    char *dep = unit_deps.data[i];
    struct stat st;
    if (stat(dep, &st) != 0) {
      fprintf(f, "dep 0 -1 0 0 0 0 0 %s\n", dep);
      continue;
    }
    Signature s = stat_signature(&st);
    if (changed_since_start(s))
      return false;
    fprintf(f, "dep %016llx %lld %lld %lld %lld %lld %llu %s\n",
            (unsigned long long)hash_file(dep), s.size, s.mtime_sec, s.mtime_nsec, s.ctime_sec,
            s.ctime_nsec, s.inode, dep);
  }
  for (int i = 0; i < unit_missing.len; i++)
    fprintf(f, "dep 0 -1 0 0 0 0 0 %s\n", unit_missing.data[i]);
  return true;
}

static bool write_entry(char *key_path, Token *tok, const char *cmdline_defines) {
  if (!key_path || depends_on_time(cmdline_defines))
    return false;

  char *tmp_path = format("%s.%ld.%ld.tmp", key_path, WCC_PROCESS_ID(),
                          (long)started.tv_nsec);
  FILE *f = fopen(tmp_path, "wb");
  if (!f)
    return false;

  fprintf(f, "%s\n", CACHE_VERSION);
  bool written = write_deps(f);
  fprintf(f, "\n");

  for (Token *t = tok; t->kind != TK_EOF; t = t->next) {
    fputc(t->at_bol ? '\n' : ' ', f);
    fwrite(t->loc, 1, (size_t)t->len, f);
  }
  fputc('\n', f);
  written = written && !stream_failed(f);
  written = fclose(f) == 0 && written;

  if (!written || rename(tmp_path, key_path) != 0) {
    unlink(tmp_path);
    return false;
  }
  return true;
}

char *cache_read_pp(const char *path, const char *cmdline_defines) {
  return read_entry(key_for_source(path, cmdline_defines));
}

bool cache_write_pp(const char *path, Token *tok, const char *cmdline_defines) {
  return write_entry(key_for_source(path, cmdline_defines), tok, cmdline_defines);
}

char *cache_read_pp_named(const char *name, const char *cmdline_defines) {
  return read_entry(key_for_name(name, cmdline_defines));
}

bool cache_write_pp_named(const char *name, Token *tok,
                          const char *cmdline_defines) {
  return write_entry(key_for_name(name, cmdline_defines), tok, cmdline_defines);
}

void cache_verify(const char *name, Token *cached, char *path, char *text) {
  Token *fresh = preprocess(text ? tokenize_text(path, text) : tokenize_file(path));
  Token *a = fresh;
  Token *b = cached;
  int i = 0;

  for (; a->kind != TK_EOF && b->kind != TK_EOF; a = a->next, b = b->next) {
    if (a->kind != b->kind || a->len != b->len || memcmp(a->loc, b->loc, a->len))
      error("%s: cache entry differs from preprocessing at token %d: "
            "fresh '%.*s' (kind %d) vs cached '%.*s' (kind %d)",
            name, i, a->len, a->loc, a->kind, b->len, b->loc, b->kind);

    if (a->kind == TK_STR) {
      if (a->ty->array_len != b->ty->array_len ||
          a->ty->base->size != b->ty->base->size ||
          memcmp(a->str, b->str, (size_t)a->ty->size))
        error("%s: cache entry's string literal differs from preprocessing's at "
              "token %d ('%.*s')", name, i, a->len, a->loc);
    }
    i++;
  }

  if (a->kind != b->kind)
    error("%s: cache entry ends early: fresh has %d more tokens", name, 1);
}
