// Based on chibicc by Rui Ueyama (MIT license, see LICENSE)

#include "wcc.h"
#include "embed.h"
#include "njvm.h"
#include "cache.h"
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if defined(__linux__) || defined(__APPLE__)
#include <sys/wait.h>
#define HOSTS_NATIVE_DRIVER 1
#else
#define HOSTS_NATIVE_DRIVER 0
#endif

#ifndef WCC_VERSION
#define WCC_VERSION "unknown"
#endif

StringArray include_paths;
StringArray deps;
StringArray unit_deps;
StringArray unit_missing;
bool opt_fcommon = true;
bool opt_fpic;
char *base_file;

static char *opt_o;
static char *opt_target;
static bool opt_E;
static bool opt_dump_ast;
static bool opt_emit_njvm;
static bool explicit_ir;
bool native_link;
static bool runs_wcc_aot;
bool opt_c;
bool opt_no_warnings;
static bool opt_function_sections;
static char *opt_level;
static bool opt_for_size;
bool opt_data_sections;
int pragma_pack_align = 0;

static bool opt_M;
static bool opt_MD;
static bool opt_MM;
static bool opt_MP;
static char *opt_MF;
static StringArray dep_targets;

static bool opt_shared;
static StringArray link_args;
static int linked_files;
static int user_include_paths;

static StringArray weak_syms;

void record_weak_symbol(const char *name) {
  for (int i = 0; i < weak_syms.len; i++)
    if (!strcmp(weak_syms.data[i], name))
      return;
  strarray_push(&weak_syms, strdup(name));
}

bool is_weak_symbol(const char *name) {
  for (int i = 0; i < weak_syms.len; i++)
    if (!strcmp(weak_syms.data[i], name))
      return true;
  return false;
}
static bool opt_deps;
static bool opt_dump_escapes;
bool opt_import_memory;
bool opt_shared_memory;

static void usage(int status) {
  fprintf(stderr,
          "wcc <file>... [-o <path>] [--target=<spec>] [-I<dir>] [-D<m>] [-U<m>]\n"
          "  A file that has a main and no _start is a whole program: the libc\n"
          "  this compiler carries is linked into it, and the result is written\n"
          "  to <file>.nir unless -o says otherwise.\n"
          "  -E, --dump-ast, --deps and --dump-escapes take one file and report\n"
          "  what it became.\n"
          "  -c, or an object, library or -shared on the command line, selects\n"
          "  the native target.\n");
  exit(status);
}

bool file_exists(char *path) {
  struct stat st;
  return !stat(path, &st);
}

bool stream_failed(FILE *f) {
#ifdef __wasi__
  return fflush(f) != 0;
#else
  return fflush(f) != 0 || ferror(f);
#endif
}

// The headers this compiler reads without being told: its own, then the libc it
// targets. wcc has one target and one libc, so the layout is a constant, not a
// set of flags. The libc tree sits beside the compiler's directory, which is
// what a checkout of this repository already looks like.
// One directory the include search reads. It answers from disk when it is there
// and from the embedded table when it is not (see embed.h): `embed_prefix` is
// the name its files carry in that table, and nothing at all for a directory
// that belongs to the host.
static void add_include_path(char *path, char *embed_prefix) {
  strarray_push(&include_paths, path);
  if (embed_prefix)
    embed_add_root(path, embed_prefix);
}

static void add_default_include_paths(char *argv0) {
  char *dir = dirname(strdup(argv0));

  // wcc's own headers win: they are the ones that agree with this front end
  // (stddef.h, and the stubs chibicc's suite expects to shadow the libc's).
  add_include_path(format("%s/include", dir), "own");

  // The libc, in the order its own build reads it. include/musl-src holds the
  // headers musl's own sources see first: they wrap the public ones in
  // include/ and reach them by a relative path, so they must come first.
  //
  // These are pushed whether or not the tree is there: an installed compiler
  // carries every header it needs in its own binary, so a path that answers
  // nothing on disk is still the path whose name the table answers to.
  if (target.link_embedded_libc) {
    static const char *libc_dirs[] = {"include/musl-src", "include"};
    for (unsigned i = 0; i < sizeof(libc_dirs) / sizeof(*libc_dirs); i++)
      add_include_path(format("%s/../wcc-libc/%s", dir, libc_dirs[i]),
                       (char *)libc_dirs[i]);
  } else if (target.sys_include_subdir) {
    add_include_path(format("%s/include/sys/%s", dir, target.sys_include_subdir),
                     format("own/sys/%s", target.sys_include_subdir));
    if (target.kind == TGT_LINUX_X86_64 || target.kind == TGT_LINUX_ARM64)
      add_include_path(format("%s/include/sys/linux", dir), "own/sys/linux");
  }

  // Standard include paths (match chibicc ordering)
  add_include_path(strdup("/usr/local/include"), NULL);
  add_include_path(strdup("/usr/include"), NULL);
}

static char *unfinished_output;

static void remove_unfinished_output(void) {
  struct stat st;
  if (unfinished_output && !stat(unfinished_output, &st) && S_ISREG(st.st_mode))
    unlink(unfinished_output);
}

static FILE *open_file(char *path) {
  if (!path || strcmp(path, "-") == 0)
    return stdout;

  FILE *out = fopen(path, "wb");
  if (!out)
    error("cannot open output file: %s: %s", path, strerror(errno));
#ifndef __wasi__
  static bool registered;
  if (!registered)
    atexit(remove_unfinished_output);
  registered = true;
#endif
  unfinished_output = path;
  return out;
}

static void close_file(FILE *out, char *path) {
  bool failed = stream_failed(out);
  if (out != stdout)
    failed = fclose(out) != 0 || failed;
  if (failed)
    error("cannot write output file: %s: %s", path ? path : "-", strerror(errno));
  unfinished_output = NULL;
}

static void print_tokens(Token *tok) {
  FILE *out = open_file(opt_o);

  int line = 1;
  for (; tok->kind != TK_EOF; tok = tok->next) {
    if (line > 1 && tok->at_bol)
      fprintf(out, "\n");
    if (tok->has_space && !tok->at_bol)
      fprintf(out, " ");
    fprintf(out, "%.*s", tok->len, tok->loc);
    line++;
  }
  fprintf(out, "\n");
  close_file(out, opt_o);
}

static StringArray cmdline_macros;
static StringArray forced_includes;

static void apply_define(char *str) {
  char *eq = strchr(str, '=');
  if (eq)
    define_macro(strndup(str, eq - str), eq + 1);
  else
    define_macro(str, "1");
}

static void record_macro(char action, char *str) {
  strarray_push(&cmdline_macros, format("%c%s", action, str));
}

static bool is_config_macro(char *macro) {
  return macro[1] == '_';
}

static void start_unit_filtered(bool config_only) {
  dep_begin_unit();
  init_macros();
  if (!config_only && opt_level && strcmp(opt_level, "-O0")) {
    define_macro("__OPTIMIZE__", "1");
    if (opt_for_size)
      define_macro("__OPTIMIZE_SIZE__", "1");
  }
  for (int i = 0; i < cmdline_macros.len; i++) {
    char *macro = cmdline_macros.data[i];
    if (config_only && !is_config_macro(macro))
      continue;
    if (macro[0] == 'D')
      apply_define(macro + 1);
    else
      undef_macro(macro + 1);
  }
}

static void start_unit(void) {
  start_unit_filtered(false);
}

static char *serialize_cmdline_defines(bool config_only) {
  char *result = strdup("");
  for (int i = 0; i < cmdline_macros.len; i++) {
    char *macro = cmdline_macros.data[i];
    if (!config_only || is_config_macro(macro))
      result = format("%s%d:%s", result, (int)strlen(macro), macro);
  }
  for (int i = 0; !config_only && i < forced_includes.len; i++)
    result = format("%sI%d:%s", result, (int)strlen(forced_includes.data[i]),
                    forced_includes.data[i]);
  return result;
}

static StringArray inputs;

static char *backend_level(char *flag) {
  static const struct {
    char *flag;
    char *level;
  } levels[] = {
    {"-O0", "-O0"}, {"-O", "-O1"},  {"-O1", "-O1"}, {"-Og", "-O1"},
    {"-O2", "-O2"}, {"-Os", "-O2"}, {"-Oz", "-O2"}, {"-O3", "-O3"},
    {"-Ofast", "-O3"},
  };
  for (int i = 0; i < sizeof(levels) / sizeof(*levels); i++)
    if (!strcmp(flag, levels[i].flag))
      return levels[i].level;
  error("unknown optimization level: %s", flag);
}

static char *make_escaped(char *path) {
  char *out = calloc(2, strlen(path) + 1);
  char *q = out;
  for (char *p = path; *p; p++) {
    if (*p == '$')
      *q++ = '$';
    else if (*p == ' ' || *p == '\t' || *p == '#')
      *q++ = '\\';
    *q++ = *p;
  }
  return out;
}

static char *flag_value(int argc, char **argv, int *i, char *flag) {
  size_t len = strlen(flag);
  if (strncmp(argv[*i], flag, len))
    return NULL;
  if (argv[*i][len])
    return argv[*i] + len;
  if (*i + 1 >= argc)
    error("%s requires an argument", flag);
  return argv[++*i];
}

static bool has_suffix(char *path, char *suffix) {
  size_t len = strlen(path), suffix_len = strlen(suffix);
  return len > suffix_len && !strcmp(path + len - suffix_len, suffix);
}

static bool has_any_suffix(char *path, char **suffixes) {
  for (; *suffixes; suffixes++)
    if (has_suffix(path, *suffixes))
      return true;
  return false;
}

static bool is_linker_input(char *path) {
  static char *suffixes[] = {".o", ".obj", ".lo", ".a", ".lib", ".so", ".dylib", ".tbd", NULL};
  char *version = strstr(path, ".so.");
  return has_any_suffix(path, suffixes) || (version && isdigit(version[4]));
}

static void add_input(char *path, bool is_c) {
  static char *other_languages[] = {".nir", ".njvm", ".s", ".S", ".cc", ".cpp", ".cxx", NULL};
  if (!is_c && is_linker_input(path)) {
    strarray_push(&link_args, path);
    linked_files++;
    return;
  }
  if (!is_c && has_any_suffix(path, other_languages))
    error("%s: wcc compiles C, not this kind of file", path);
  strarray_push(&inputs, path);
}

static void refuse_meaningful_flag(char *flag) {
  static char *prefixes[] = {
    "-m32", "-mx32", "-fsanitize", "-fopenmp", "-fshort-enums", "-fshort-wchar",
    "-funsigned-char", "-fpack-struct", "-fprofile-", "-fcoverage-",
    "-fplugin", "-finstrument-functions", "-Wa,", "-Wp,", NULL,
  };
  for (char **prefix = prefixes; *prefix; prefix++)
    if (!strncmp(flag, *prefix, strlen(*prefix)))
      error("unsupported argument: %s", flag);
}

static bool parse_dependency_flag(int argc, char **argv, int *i) {
  char *flag = argv[*i];
  char *value;
  if (!strcmp(flag, "-M") || !strcmp(flag, "-MM")) {
    opt_M = true;
    opt_MM = opt_MM || flag[2];
  } else if (!strcmp(flag, "-MD") || !strcmp(flag, "-MMD")) {
    opt_MD = true;
    opt_MM = opt_MM || flag[2] == 'M';
  } else if (!strcmp(flag, "-MP")) {
    opt_MP = true;
  } else if ((value = flag_value(argc, argv, i, "-MF"))) {
    opt_MF = value;
  } else if ((value = flag_value(argc, argv, i, "-MT"))) {
    strarray_push(&dep_targets, value);
  } else if ((value = flag_value(argc, argv, i, "-MQ"))) {
    strarray_push(&dep_targets, make_escaped(value));
  } else {
    return false;
  }
  return true;
}

static bool parse_linker_flag(int argc, char **argv, int *i) {
  char *flag = argv[*i];
  char *value;
  if (!strcmp(flag, "-shared") || !strcmp(flag, "-dynamiclib")) {
    opt_shared = true;
    strarray_push(&link_args, "-shared");
  } else if (!strncmp(flag, "-Wl,", 4) || !strcmp(flag, "-rdynamic") ||
             !strcmp(flag, "-s")) {
    strarray_push(&link_args, flag);
  } else if (!strcmp(flag, "-Xlinker") || !strcmp(flag, "-framework")) {
    value = flag_value(argc, argv, i, flag);
    strarray_push(&link_args, flag);
    strarray_push(&link_args, value);
  } else if (!strcmp(flag, "-pthread")) {
    record_macro('D', "_REENTRANT");
    strarray_push(&link_args, "-lpthread");
  } else if ((value = flag_value(argc, argv, i, "-l"))) {
    strarray_push(&link_args, format("-l%s", value));
  } else if ((value = flag_value(argc, argv, i, "-L"))) {
    strarray_push(&link_args, format("-L%s", value));
  } else {
    return false;
  }
  return true;
}

static void parse_args(int argc, char **argv) {
  bool is_c = false;
  bool asked_version = false;
  char *value;

  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--help"))
      usage(0);

    if (!strcmp(argv[i], "--version")) {
      printf("wcc %s\n", WCC_VERSION);
      exit(0);
    }

    if (!strcmp(argv[i], "-v")) {
      fprintf(stderr, "wcc version %s\n", WCC_VERSION);
      asked_version = true;
      continue;
    }

    if ((value = flag_value(argc, argv, &i, "-o"))) {
      opt_o = value;
      continue;
    }

    if (!strcmp(argv[i], "-S"))
      error("-S is not supported: wcc writes objects with -c and NJVM IR with --emit-njvm");

    if ((value = flag_value(argc, argv, &i, "-x"))) {
      if (strcmp(value, "c") && strcmp(value, "none"))
        error("unsupported language: %s", value);
      is_c = !strcmp(value, "c");
      continue;
    }

    if (!strcmp(argv[i], "-include")) {
      strarray_push(&forced_includes, flag_value(argc, argv, &i, "-include"));
      continue;
    }

    if (parse_dependency_flag(argc, argv, &i) || parse_linker_flag(argc, argv, &i))
      continue;

    if (!strcmp(argv[i], "-arch")) {
      opt_target = format("darwin-%s", flag_value(argc, argv, &i, "-arch"));
      continue;
    }

    if (!strcmp(argv[i], "-pedantic") || !strcmp(argv[i], "-pedantic-errors") ||
        !strcmp(argv[i], "-ansi") || !strcmp(argv[i], "-P"))
      continue;

    refuse_meaningful_flag(argv[i]);

    if (!strcmp(argv[i], "-E")) {
      opt_E = true;
      continue;
    }

    if (!strcmp(argv[i], "-c")) {
      opt_c = true;
      continue;
    }

    if (!strncmp(argv[i], "-O", 2)) {
      opt_level = backend_level(argv[i]);
      opt_for_size = argv[i][2] == 's' || argv[i][2] == 'z';
      continue;
    }

    if (!strcmp(argv[i], "-w") || !strcmp(argv[i], "-pipe") ||
        !strcmp(argv[i], "-fPIC") || !strcmp(argv[i], "-fpic") ||
        !strcmp(argv[i], "-fPIE") || !strcmp(argv[i], "-fpie") ||
        !strncmp(argv[i], "-std=", 5) ||
        !strncmp(argv[i], "-W", 2) ||
        !strncmp(argv[i], "-f", 2) ||
        !strncmp(argv[i], "-g", 2) ||
        !strncmp(argv[i], "-m", 2)) {
      if (!strcmp(argv[i], "-w"))
        opt_no_warnings = true;
      if (!strcmp(argv[i], "-fPIC") || !strcmp(argv[i], "-fpic"))
        opt_fpic = true;
      if (!strcmp(argv[i], "-ffunction-sections"))
        opt_function_sections = true;
      if (!strcmp(argv[i], "-fdata-sections"))
        opt_data_sections = true;
      continue;
    }

    if (!strcmp(argv[i], "--dump-ast")) {
      opt_dump_ast = true;
      continue;
    }

    if (!strcmp(argv[i], "--emit-njvm")) {
      explicit_ir = true;
      opt_emit_njvm = true;
      continue;
    }

    if (!strcmp(argv[i], "--deps")) {
      opt_deps = true;
      continue;
    }

    if (!strcmp(argv[i], "--dump-escapes")) {
      opt_dump_escapes = true;
      continue;
    }

    if (!strcmp(argv[i], "--import-memory")) {
      opt_import_memory = true;
      continue;
    }

    if (!strcmp(argv[i], "--shared-memory")) {
      opt_shared_memory = true;
      continue;
    }

    if (!strcmp(argv[i], "--target")) {
      if (i + 1 >= argc)
        usage(1);
      opt_target = argv[++i];
      continue;
    }

    if (!strncmp(argv[i], "--target=", 9)) {
      opt_target = argv[i] + 9;
      continue;
    }

    if (!strcmp(argv[i], "-I")) {
      if (i + 1 >= argc)
        usage(1);
      strarray_push(&include_paths, argv[++i]);
      continue;
    }

    if (!strncmp(argv[i], "-I", 2)) {
      strarray_push(&include_paths, argv[i] + 2);
      continue;
    }

    if (!strcmp(argv[i], "-D")) {
      if (i + 1 >= argc)
        usage(1);
      record_macro('D', argv[++i]);
      continue;
    }

    if (!strncmp(argv[i], "-D", 2)) {
      record_macro('D', argv[i] + 2);
      continue;
    }

    if (!strcmp(argv[i], "-U")) {
      if (i + 1 >= argc)
        usage(1);
      record_macro('U', argv[++i]);
      continue;
    }

    if (!strncmp(argv[i], "-U", 2)) {
      record_macro('U', argv[i] + 2);
      continue;
    }

    if (!strcmp(argv[i], "-cc1-input")) {
      if (i + 1 >= argc)
        usage(1);
      base_file = argv[++i];
      continue;
    }

    if (argv[i][0] == '-' && argv[i][1] != '\0')
      error("unknown argument: %s", argv[i]);

    add_input(argv[i], is_c);
  }

  if (asked_version && !inputs.len && !linked_files)
    exit(0);
  if (opt_c || opt_E || opt_M) {
    for (int i = 0; i < link_args.len; i++)
      if (link_args.data[i][0] != '-' && !opt_no_warnings)
        fprintf(stderr, "wcc: warning: linker input unused: %s\n", link_args.data[i]);
    link_args.len = linked_files = 0;
    opt_shared = false;
  }
  if (!inputs.len && !linked_files)
    error("no input files");
  for (int i = 0; opt_o && i < inputs.len; i++)
    if (!strcmp(opt_o, inputs.data[i]))
      error("%s: the output would replace this input", opt_o);
  for (int i = 0; opt_o && i < link_args.len; i++)
    if (!strcmp(opt_o, link_args.data[i]))
      error("%s: the output would replace this input", opt_o);
  if (opt_M) {
    if (inputs.len > 1)
      error("-M and -MM take one file; %d were given", inputs.len);
    return;
  }
  if (!opt_E && !opt_dump_ast && !opt_deps && !opt_dump_escapes)
    opt_emit_njvm = true;
  if ((int)opt_E + (int)opt_dump_ast + (int)opt_deps + (int)opt_dump_escapes +
        (int)opt_emit_njvm != 1)
    error("exactly one of -E, --dump-ast, --deps, --dump-escapes or --emit-njvm"
          " is required");
  if ((opt_E || opt_dump_ast || opt_deps || opt_dump_escapes) && inputs.len > 1)
    error("-E, --dump-ast, --deps and --dump-escapes take one file; %d were"
          " given", inputs.len);
}

static void dump_escapes(Obj *prog, FILE *out) {
  for (Obj *fn = prog; fn; fn = fn->next) {
    if (!fn->is_function || !fn->body)
      continue;
    fprintf(out, "function %s\n", fn->name);
    for (Obj *var = fn->locals; var; var = var->next)
      fprintf(out, "  %s %s\n", var->name[0] ? var->name : "<temporary>",
              var->in_frame ? "frame" : "register");
  }
}

static Obj *append_program(Obj *tail, Obj *unit) {
  if (!unit)
    return tail;
  if (tail)
    tail->next = unit;
  while (unit->next)
    unit = unit->next;
  return unit;
}

static Token *read_unit(char *path) {
  start_unit();
  base_file = path;
  record_dep(path);
  Token *tok = tokenize_file(path);
  if (!tok)
    error("%s: cannot open file: %s", path, strerror(errno));
  for (int i = forced_includes.len - 1; i >= 0; i--) {
    Token *include = tokenize_text("<command-line>",
                                   format("#include \"%s\"\n", forced_includes.data[i]));
    Token *last = include;
    while (last->next->kind != TK_EOF)
      last = last->next;
    last->next = tok;
    tok = include;
  }
  return tok;
}

static bool is_under(char *path, char *dir) {
  size_t len = strlen(dir);
  return !strncmp(path, dir, len) && (path[len] == '/' || (len && dir[len - 1] == '/'));
}

static bool is_system_header(char *path) {
  for (int i = 0; i < include_paths.len; i++)
    if (is_under(path, (char *)collapse_path(include_paths.data[i])))
      return i >= user_include_paths;
  return false;
}

static char *replace_extension(char *path, char *extension) {
  char *slash = strrchr(path, '/');
  char *name = slash ? slash + 1 : path;
  char *dot = strrchr(name, '.');
  int len = dot && dot != name ? dot - path : strlen(path);
  return format("%.*s%s", len, path, extension);
}

static char *default_object(char *source) {
  return replace_extension(basename(strdup(source)), ".o");
}

static void write_dependencies(void) {
  char *path = opt_MF;
  if (!path && opt_MD)
    path = replace_extension(opt_o && !opt_E ? opt_o : default_object(inputs.data[0]), ".d");
  if (!path)
    path = opt_o;
  if (!dep_targets.len)
    strarray_push(&dep_targets,
                  make_escaped(opt_o && !opt_M && !opt_E ? opt_o : default_object(inputs.data[0])));

  FILE *out = open_file(path);
  for (int i = 0; i < dep_targets.len; i++)
    fprintf(out, "%s%s", i ? " " : "", dep_targets.data[i]);
  fprintf(out, ":");
  StringArray headers = {};
  for (int i = 0; i < deps.len; i++) {
    char *dep = deps.data[i];
    if (!file_exists(dep) || (opt_MM && is_system_header(dep)))
      continue;
    fprintf(out, " \\\n  %s", make_escaped(dep));
    bool is_input = false;
    for (int j = 0; j < inputs.len; j++)
      is_input = is_input || !strcmp(dep, collapse_path(inputs.data[j]));
    if (!is_input)
      strarray_push(&headers, dep);
  }
  fprintf(out, "\n");
  for (int i = 0; opt_MP && i < headers.len; i++)
    fprintf(out, "\n%s:\n", make_escaped(headers.data[i]));
  close_file(out, path);
}

#if HOSTS_NATIVE_DRIVER
static void compile_each_input_in_a_child(void) {
  StringArray sources = inputs;
  bool failed = false;
  for (int i = 0; i < sources.len; i++) {
    pid_t child = fork();
    if (child < 0)
      error("cannot start a compilation: %s", strerror(errno));
    if (child == 0) {
      inputs = (StringArray){};
      strarray_push(&inputs, sources.data[i]);
      return;
    }
    int status;
    if (waitpid(child, &status, 0) < 0)
      error("cannot wait for a compilation: %s", strerror(errno));
    failed = failed || !WIFEXITED(status) || WEXITSTATUS(status);
  }
  exit(failed);
}

static _Noreturn void run_native_driver(NirMod *mod) {
  char path[4096];
#if defined(__APPLE__)
  uint32_t size = sizeof(path);
  if (_NSGetExecutablePath(path, &size) != 0)
    error("cannot locate wcc executable");
#else
  ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
  if (n < 0 || n == sizeof(path) - 1)
    error("cannot locate wcc executable");
  path[n] = 0;
#endif
  StringArray args = {};
  strarray_push(&args, format("%s/wcc-aot", dirname(path)));
  if (mod) {
    FILE *ir = tmpfile();
    if (!ir)
      error("cannot create temporary IR: %s", strerror(errno));
    nir_mod_write_file(mod, ir);
    if (stream_failed(ir) || fseek(ir, 0, SEEK_SET) || dup2(fileno(ir), STDIN_FILENO) < 0)
      error("cannot pass IR to wcc-aot: %s", strerror(errno));
    if (opt_c)
      strarray_push(&args, "-c");
    if (opt_function_sections)
      strarray_push(&args, "-ffunction-sections");
    if (opt_level)
      strarray_push(&args, opt_level);
  } else {
    strarray_push(&args, format("--link=%s", target.ir_target_name));
  }
  strarray_push(&args, opt_o[0] == '-' ? format("./%s", opt_o) : opt_o);
  if (link_args.len)
    strarray_push(&args, "--");
  for (int i = 0; i < link_args.len; i++)
    strarray_push(&args, link_args.data[i]);
  strarray_push(&args, NULL);
  execv(args.data[0], args.data);
  error("cannot execute %s: %s (run make -C wcc native)", args.data[0], strerror(errno));
}
#endif

static Obj *find_function(Obj *prog, char *name) {
  for (Obj *obj = prog; obj; obj = obj->next)
    if (obj->is_function && !strcmp(obj->name, name))
      return obj;
  return NULL;
}

static bool inputs_include_libc(void) {
  for (int i = 0; i < inputs.len; i++)
    if (strstr(inputs.data[i], "wcc-libc/"))
      return true;
  return false;
}

int main(int argc, char **argv) {
  cache_set_program_path(argv[0]);
  parse_args(argc, argv);
  if ((opt_c || link_args.len) && !opt_target)
    opt_target = "native";
  init_target(opt_target);
  native_link = opt_emit_njvm && target.kind != TGT_WASM32 && target.kind != TGT_GPU64 &&
                opt_target && strcmp(opt_target, "njvm") != 0;
#if HOSTS_NATIVE_DRIVER
  runs_wcc_aot = native_link && !explicit_ir &&
                 !(opt_o && (has_suffix(opt_o, ".nir") || has_suffix(opt_o, ".njvm")));
  if (runs_wcc_aot && opt_c && !opt_o && inputs.len > 1)
    compile_each_input_in_a_child();
  if (runs_wcc_aot && !opt_o)
    opt_o = opt_c ? default_object(inputs.data[0]) : "a.out";
#endif
  if ((linked_files || opt_shared) && !runs_wcc_aot)
    error("linking needs a native target and a macOS or Linux host");
#if HOSTS_NATIVE_DRIVER
  if (runs_wcc_aot && !inputs.len)
    run_native_driver(NULL);
#endif

  user_include_paths = include_paths.len;
  add_default_include_paths(argv[0]);

  char *defines_str = serialize_cmdline_defines(false);
  char *defines_config = serialize_cmdline_defines(true);
  bool verify_cache = getenv("WNJR_CACHE_VERIFY") != NULL;

  if (opt_E || opt_M || opt_dump_ast || opt_deps || opt_dump_escapes) {
    Token *tok = preprocess(read_unit(inputs.data[0]));
    if (opt_M || opt_MD)
      write_dependencies();
    if (opt_M)
      return 0;
    if (opt_deps) {
      FILE *out = open_file(opt_o);
      for (int i = 0; i < deps.len; i++)
        fprintf(out, "%s\n", deps.data[i]);
      close_file(out, opt_o);
      return 0;
    }
    if (opt_E) {
      print_tokens(tok);
      return 0;
    }
    if (opt_dump_escapes) {
      FILE *out = open_file(opt_o);
      dump_escapes(parse(tok, 0), out);
      close_file(out, opt_o);
      return 0;
    }
    FILE *out = open_file(opt_o);
    dump_ast(parse(tok, 0), out);
    close_file(out, opt_o);
    return 0;
  }

  Obj *prog = NULL;
  Obj *tail = NULL;
  for (int i = 0; i < inputs.len; i++) {
    Token *tok = read_unit(inputs.data[i]);
    char *cached_pp = cache_read_pp(inputs.data[i], defines_str);
    if (cached_pp) {
      Token *source = tok;
      tok = tokenize_text(inputs.data[i], cached_pp);
      convert_pp_tokens(tok);
      join_adjacent_string_literals(tok);
      if (verify_cache)
        cache_verify(inputs.data[i], tok, source);
    } else {
      tok = preprocess_to_join(tok);
      cache_write_pp(inputs.data[i], tok, defines_str);
      join_adjacent_string_literals(tok);
    }

    Obj *unit = parse(tok, i);
    if (!prog)
      prog = unit;
    tail = append_program(tail, unit);
  }

  bool link_libc = false;
  bool main_void = false;
  if (opt_emit_njvm && target.link_embedded_libc && !inputs_include_libc()) {
    Obj *main_fn = find_function(prog, "main");
    if (main_fn && !find_function(prog, "_start")) {
      main_void = main_fn->ty->params == NULL;
      main_fn->name = strdup(main_void ? "__main_void" : "__main_argc_argv");

      if (!main_fn->export_name)
        main_fn->export_name = strdup("main");

      link_libc = true;
    }
  }

  if (link_libc) {
    for (int i = 0; i < libc_units_len; i++) {
      if (main_void && !strcmp(libc_units[i].name, "src/__main_void.c"))
        continue;
      start_unit_filtered(true);
      base_file = (char *)libc_units[i].name;
      Token *tok;
      char *cached_pp = cache_read_pp_named(libc_units[i].name, defines_config);
      if (cached_pp) {
        tok = tokenize_text(base_file, cached_pp);
        convert_pp_tokens(tok);
        join_adjacent_string_literals(tok);
        if (verify_cache)
          cache_verify(libc_units[i].name, tok,
                       tokenize_text(base_file, (char *)libc_units[i].text));
      } else {
        tok = preprocess_to_join(tokenize_text(base_file, (char *)libc_units[i].text));
        cache_write_pp_named(libc_units[i].name, tok, defines_config);
        join_adjacent_string_literals(tok);
      }
      tail = append_program(tail, parse(tok, inputs.len + i));
    }
  }

  if (opt_emit_njvm && !opt_o) {
    char *name = inputs.data[0];
    int len = strlen(name);
    if (len > 2 && !strcmp(name + len - 2, ".c"))
      len -= 2;
    opt_o = format("%.*s.nir", len, name);
  }

  if (opt_emit_njvm) {
    NirMod mod;
    nir_mod_init(&mod);
    njvm_emit_module(prog, &mod);
    if (opt_MD)
      write_dependencies();
#if HOSTS_NATIVE_DRIVER
    if (runs_wcc_aot)
      run_native_driver(&mod);
#endif
    FILE *out = open_file(opt_o);
    nir_mod_write_file(&mod, out);
    close_file(out, opt_o);
    nir_mod_free(&mod);
  }

  return 0;
}
