import re
import sys
from pathlib import Path

HEADERS = Path(__file__).resolve().parents[2] / "include" / "sys" / "darwin-arm64"
OUTPUT = Path(sys.argv[1])
IS_ARM64 = sys.argv[2] == "arm64"
TAKES_ANY_MACRO_VALUE = {"alloca", "assert", "static_assert", "NAN"}
TOKENS_NOT_VALUES = re.compile(r"iso646\.h$")
SPELLED_BY_THIS_COMPILER = re.compile(r"^_WCC_|^_CLOCK_|^(st_|d_fileno|sa_)")
INITIALIZER = re.compile(r"_INITIALIZER$|^PTHREAD_ONCE_INIT$")
STREAMS = {"stdin", "stdout", "stderr"}

names = sorted(path.relative_to(HEADERS).as_posix() for path in HEADERS.rglob("*.h"))
ARM64_OR_ELSE = re.compile(r"^#if defined\(__aarch64__\)\n(.*?)^#else\n(.*?)^#endif\n", re.M | re.S)
ONLY_X86_64 = re.compile(r"^#if defined\(__x86_64__\)\n(.*?)^#endif\n", re.M | re.S)


def for_this_architecture(header):
    header = ARM64_OR_ELSE.sub(r"\1" if IS_ARM64 else r"\2", header)
    return ONLY_X86_64.sub("" if IS_ARM64 else r"\1", header)


text = {name: for_this_architecture((HEADERS / name).read_text()) for name in names}
public = [name for name in names if not name.startswith("bits/")]
includes = (
    "#define _REENTRANT 1\n#include <stddef.h>\n"
    + "".join(f"#include <{name}>\n" for name in public)
    + "#ifndef __wcc__\n#include <sys/random.h>\nextern char **environ;\nint ___mb_cur_max(void);\n#endif\n"
)

values, prototypes, aggregates, scalars = [], [], [], []
for name in names:
    body = text[name]
    if not TOKENS_NOT_VALUES.search(name):
        for macro in re.findall(r"^#define[ \t]+(\w+)[ \t]+(?!\1\$)\S", body, re.M):
            skipped = macro in TAKES_ANY_MACRO_VALUE | STREAMS | {"errno", "math_errhandling", "LC_ALL_MASK"}
            if not skipped and not SPELLED_BY_THIS_COMPILER.search(macro) and not INITIALIZER.search(macro):
                values.append(macro)
    code = re.sub(r"^#.*(?:\\\n.*)*$", "", body, flags=re.M)
    for tag, fields, alias in re.findall(r"^(?:typedef )?(?:struct|union)(?: (\w+))? \{\n(.*?)\n\}\s*(\w*);", code, re.M | re.S):
        kind = alias or ("union " if f"union {tag} {{" in code else "struct ") + tag
        members = []
        for field in fields.split(";"):
            field = re.sub(r"\[[^]]*\]", "", field.strip())
            pointer = re.search(r"\(\*(\w+)\)", field)
            members += [pointer[1]] if pointer else re.findall(r"(\w+)(?=\s*(?:,|$))", field)
        aggregates.append((kind, [m for m in members if not m.startswith("__")]))
    for declaration in re.split(r"(?<=;)\n", re.sub(r"\{[^{}]*\}", "{}", code, flags=re.S)):
        declaration = declaration.strip()
        alias = re.match(r"typedef (?!struct |union |enum )[^{(]*?(\w+)(\[\d+\])?;$", declaration)
        if alias:
            scalars.append(alias[1])
        elif "(" in declaration and not declaration.startswith(("typedef", "extern const")):
            prototypes.append(re.sub(r"^extern ", "", declaration))

functions = []
for prototype in prototypes:
    special = re.match(r"void \(\*(\w+)\(", prototype)
    functions.append(special[1] if special else re.match(r"[^(]*?(\w+)\(", prototype)[1])

values = list(dict.fromkeys(values))
scalars = list(dict.fromkeys(scalars))
layout = [includes, "#include <stdio.h>\n", "int main(void) {\n"]
for value in values:
    layout.append(
        f'  printf("{value} %d %d ", (int)sizeof({value}), _Generic(({value}), float: 3, double: 3, long double: 3, '
        f"char *: 2, const char *: 2, default: 1));\n"
        f'  _Generic(({value}), float: show_real, double: show_real, long double: show_real, char *: show_text, '
        f"const char *: show_text, void *: show_pointer, void (*)(int): show_handler, const fenv_t *: show_environment, "
        f"default: show_integer)({value});\n"
    )
for scalar in scalars:
    signedness = "" if scalar.endswith("jmp_buf") else f" + 10 * (({scalar})-1 < ({scalar})1)"
    pointer = re.search(rf"\*{scalar};|\(\*{scalar}\)", "".join(text.values()))
    layout.append(f'  printf("{scalar} %d\\n", (int)sizeof({scalar}){"" if pointer else signedness});\n')
for kind, members in aggregates:
    layout.append(f'  printf("{kind} %d %d\\n", (int)sizeof({kind}), (int)_Alignof({kind}));\n')
    for member in members:
        layout.append(
            f'  printf("{kind}.{member} %d %d\\n", (int)offsetof({kind}, {member}), (int)sizeof((({kind} *)0)->{member}));\n'
        )
layout.append("  return 0;\n}\n")
helpers = """
static void show_real(double value) { printf("%a\\n", value); }
static void show_text(const char *value) { printf("%s\\n", value); }
static void show_integer(long long value) { printf("%lld\\n", value); }
static void show_pointer(void *value) { printf("%p\\n", value); }
static void show_handler(void (*value)(int)) { printf("%p\\n", (void *)value); }
static void show_environment(const fenv_t *value) { printf("%d\\n", (int)sizeof(*value)); }
"""
layout.insert(2, helpers)

(OUTPUT / "layout.c").write_text("".join(layout))
unexpanded = [
    re.sub(rf"\b{function}\(", f"({function})(", prototype, count=1)
    for function, prototype in zip(functions, prototypes)
]
(OUTPUT / "prototypes.c").write_text(includes + "\n".join(unexpanded) + "\n")
(OUTPUT / "symbols.c").write_text(
    includes
    + "void *const references[] = {\n"
    + "".join(f"  (void *){name},\n" for name in functions)
    + "  &__stdinp, &__stdoutp, &__stderrp, &environ, &optarg, &optind, &optreset, (void *)&_FE_DFL_ENV, tzname, &timezone, &signgam,\n};\n"
    + "int main(void) { return references[0] == 0; }\n"
)
print(f"{len(values)} values, {len(scalars)} types, {len(aggregates)} aggregates, {len(functions)} functions")
