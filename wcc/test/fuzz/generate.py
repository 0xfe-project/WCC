#!/usr/bin/env python3
import random
import sys

INTS = {
    "i8": ("signed char", 8, True),
    "u8": ("unsigned char", 8, False),
    "i16": ("short", 16, True),
    "u16": ("unsigned short", 16, False),
    "i32": ("int", 32, True),
    "u32": ("unsigned int", 32, False),
    "i64": ("long long", 64, True),
    "u64": ("unsigned long long", 64, False),
}
FLOATS = {"f32": "float", "f64": "double"}
WIDE = ["i32", "u32", "i64", "u64"]

PRELUDE = """int printf(const char *, ...);
typedef signed char i8; typedef unsigned char u8;
typedef short i16; typedef unsigned short u16;
typedef int i32; typedef unsigned int u32;
typedef long long i64; typedef unsigned long long u64;
typedef float f32; typedef double f64; typedef _Bool b1;
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ < 15
#define MUSTTAIL
#pragma GCC optimize ("optimize-sibling-calls")
#else
#define MUSTTAIL __attribute__((musttail))
#endif
static u64 digest = 14695981039346656037ull;
static void mix(u64 x) { digest = (digest ^ x) * 1099511628211ull; digest ^= digest >> 29; }
static u64 bits(double x) { union { double d; u64 u; } v = {x}; return x == x ? v.u : 1; }
""" + "".join(
    f"static {t} to_{t}(f64 x) {{ return x > {low} && x < {high} ? ({t})x : 0; }}\n"
    for t, low, high in [
        ("i8", -129, 128), ("u8", -1, 256), ("i16", -32769, 32768), ("u16", -1, 65536),
        ("i32", "-2147483649.0", "2147483648.0"), ("u32", -1, "4294967296.0"),
        ("i64", "-9223372036854775808.0", "9223372036854775808.0"),
        ("u64", -1, "18446744073709551616.0")])

INTERESTING = [0, 1, 2, 3, 5, 7, 8, 15, 16, 31, 32, 63, 64, 100, 127, 128, 255, 256, 1000,
               32767, 32768, 65535, 65536, 2147483647, 2147483648, 4294967295, 4294967296,
               0x7FFFFFFFFFFFFFFF, 0x8000000000000000, 0xFFFFFFFFFFFFFFFF, 0x123456789ABCDEF]


class Program:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.construct_random = random.Random(f"constructs {seed}")
        self.structs = []
        self.functions = []
        self.pure = True
        self.globals = []
        self.fresh = 0
        self.out = [PRELUDE]

    def name(self, prefix):
        self.fresh += 1
        return f"{prefix}{self.fresh}"

    def literal(self, ty):
        r = self.r
        if ty == "b1":
            return r.choice(["0", "1"])
        if ty in FLOATS:
            return f"({ty}){r.choice(['0.0', '1.0', '-1.5', '3.25', '1e10', '0.1', '-7.0', '255.0', '65536.5'])}"
        _, width, signed = INTS[ty]
        value = r.choice(INTERESTING) if r.random() < 0.7 else r.getrandbits(r.choice([4, 8, 16, 33, 64]))
        value &= (1 << width) - 1
        if signed and value >> (width - 1):
            value -= 1 << width
        if value == -(1 << 63):
            return "(-9223372036854775807ll - 1)"
        suffix = "ull" if ty == "u64" else "ll" if ty == "i64" else "u" if ty == "u32" else ""
        text = f"{value}{suffix}"
        if ty == "i32" and value == -2147483648:
            text = "(-2147483647 - 1)"
        return f"({ty}){text}" if width < 32 else f"({text})"

    def lvalues(self, scope, ty):
        found = [n for n, t in scope if t == ty]
        for n, t in scope:
            if t.startswith("S"):
                for member, member_ty in self.fields(t):
                    if member_ty == ty:
                        found.append(f"{n}.{member}")
            if t.startswith("*S"):
                for member, member_ty in self.fields(t[1:]):
                    if member_ty == ty:
                        found.append(f"{n}->{member}")
        return found

    def fields(self, struct):
        for member, ty, count, _ in self.structs[int(struct[1:])]:
            if count:
                for i in range(count):
                    yield f"{member}[{i}]", ty
            else:
                yield member, ty

    def scalar(self):
        return self.r.choice(["i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64", "i64", "u64",
                              "b1", "f32", "f64"])

    def expr(self, scope, ty, depth):
        r = self.r
        if depth <= 0 or r.random() < 0.12:
            names = self.lvalues(scope, ty)
            if names and r.random() < 0.8:
                return r.choice(names)
            return self.literal(ty)
        if ty in FLOATS:
            return self.float_expr(scope, ty, depth)
        if ty == "b1":
            return f"(b1)({self.expr(scope, self.scalar(), depth - 1)})"
        kind = r.randrange(20)
        sub = lambda t: self.expr(scope, t, depth - 1)
        _, width, signed = INTS[ty]
        unsigned = "u64" if width == 64 else "u32"
        if kind < 6:
            op = r.choice(["+", "-", "*", "&", "|", "^"])
            return f"({ty})(({unsigned})({sub(ty)}) {op} ({unsigned})({sub(ty)}))"
        if kind < 7:
            op = r.choice(["&", "|", "^"])
            left, right = r.choice(list(INTS)), r.choice(list(INTS))
            return f"({ty})({sub(left)} {op} {sub(right)})"
        if kind < 9:
            other = r.choice(list(INTS))
            count_mask = (INTS[other][1] if INTS[other][1] >= 32 else 32) - 1
            if r.random() < 0.5:
                return f"({ty})(({other})({sub(other)}) >> (({sub(r.choice(list(INTS)))}) & {count_mask}))"
            wide = "u64" if INTS[other][1] == 64 else "u32"
            return f"({ty})(({wide})({sub(other)}) << (({sub(r.choice(list(INTS)))}) & {count_mask}))"
        if kind < 10:
            if r.random() < 0.3:
                return f"to_{ty}({sub(r.choice(['f32', 'f64']))})"
            t = r.choice(WIDE)
            low = "| 1" if not INTS[t][2] else "& 0xffff | 1"
            return f"({ty})(({sub(t)}) {r.choice('/%')} (({sub(t)}) {low}))"
        if kind < 13:
            left = r.choice(list(INTS) + ["f64"])
            right = r.choice(list(INTS)) if left != "f64" else "f32"
            return f"({ty})(({sub(left)}) {r.choice(['<', '<=', '>', '>=', '==', '!='])} ({sub(right)}))"
        if kind < 14:
            return f"({ty})(({sub(self.scalar())}) {r.choice(['&&', '||'])} ({sub(self.scalar())}))"
        if kind < 15:
            return f"(({sub(self.scalar())}) ? ({sub(ty)}) : ({sub(ty)}))"
        if kind < 16:
            return f"({ty})({r.choice(['~', '!', '-', '+'])}({'u64' if r.random() < .5 else 'u32'})({sub(ty)}))"
        if kind < 17:
            small = r.choice(["i8", "u8", "i16", "u16", "b1"])
            return f"({ty})({r.choice(['~', '-', '+', '!'])}({sub(small)}))"
        if kind < 18:
            return f"({ty})({sub(r.choice(list(INTS)))})"
        if kind < 19:
            names = self.lvalues(scope, ty)
            if names:
                return r.choice(names)
        call = self.call(scope, ty, depth - 1)
        return call if call else self.literal(ty)

    def float_expr(self, scope, ty, depth):
        r = self.r
        sub = lambda t: self.expr(scope, t, depth - 1)
        kind = r.randrange(8)
        if kind < 3:
            return f"({ty})(({sub(ty)}) {r.choice('+-*')} ({sub(ty)}))"
        if kind < 5:
            return f"({ty})({sub(r.choice(list(INTS)))})"
        if kind < 6:
            return f"({ty})({sub('f32' if ty == 'f64' else 'f64')})"
        if kind < 7:
            return f"(({sub(self.scalar())}) ? ({sub(ty)}) : ({sub(ty)}))"
        return f"(-({sub(ty)}))"

    def call(self, scope, ty, depth):
        candidates = [f for f in self.functions if f[1] == ty and f[3]]
        if not candidates:
            return None
        name, _, params, _ = self.r.choice(candidates)
        return f"{name}({self.arguments(scope, params, depth)})"

    def arguments(self, scope, params, depth):
        texts = []
        for t in params:
            if t.startswith("S"):
                texts.append(self.struct_value(scope, t, depth))
            elif t.startswith("*S"):
                texts.append(f"&{self.r.choice([n for n, g in self.globals if g == t[1:]])}")
            else:
                texts.append(self.expr(scope, t, depth))
        return ", ".join(texts)

    def struct_value(self, scope, ty, depth):
        names = [n for n, t in scope if t == ty] + [f"(*{n})" for n, t in scope if t == "*" + ty]
        if depth > 0 and self.r.random() < 0.3:
            call = self.call(scope, ty, depth - 1)
            if call:
                return call
        if depth > 0 and self.r.random() < 0.2 and names:
            return f"(({self.expr(scope, 'i32', 1)}) ? {self.r.choice(names)} : {self.r.choice(names)})"
        return self.r.choice(names)

    def define_struct(self):
        r = self.r
        index = len(self.structs)
        style = r.randrange(4)
        members = []
        if style == 0:
            members.append(("w", "u64", r.randint(1, 12), 0))
        elif style == 1:
            t = r.choice(["f32", "f64"])
            members = [(f"m{i}", t, 0, 0) for i in range(r.randint(1, 5))]
        else:
            for i in range(r.randint(1, 7)):
                t = self.scalar()
                width = 0
                count = 0
                if style == 3 and t in INTS and r.random() < 0.5:
                    width = r.randint(1, INTS[t][1])
                elif r.random() < 0.15:
                    count = r.randint(1, 3)
                members.append((f"m{i}", t, count, width))
        self.structs.append(members)
        body = " ".join(
            f"{t} {n}{f'[{c}]' if c else ''}{f' : {w}' if w else ''};" for n, t, c, w in members)
        self.out.append(f"typedef struct {{ {body} }} S{index};")

    def digest_struct(self, name, ty):
        return " ".join(self.digest_scalar(f"{name}.{m}", t) for m, t in self.fields(ty))

    def digest_scalar(self, text, ty):
        return f"mix(bits({text}));" if ty in FLOATS else f"mix((u64)({text}));"

    def writable(self, name):
        return not name.startswith("i_") and not (self.pure and name.startswith("g"))

    def statement(self, scope, depth, loops, ret):
        r = self.r
        kind = r.randrange(16)
        pad = "  "
        if kind < 5:
            ty = self.scalar()
            names = [n for n in self.lvalues(scope, ty) if self.writable(n)]
            if names:
                target = r.choice(names)
                if ty in INTS and INTS[ty][1] == 64 and not INTS[ty][2] and r.random() < 0.4:
                    return f"{pad}{target} {r.choice(['+=', '-=', '*=', '|=', '^=', '&='])} {self.expr(scope, ty, 2)};\n"
                if ty in ("u8", "u16", "u32", "u64", "i8", "i16") and r.random() < 0.2:
                    return f"{pad}{r.choice([target + '++', '--' + target])};\n"
                return f"{pad}{target} = {self.expr(scope, ty, 3)};\n"
        if kind < 7:
            ty = f"S{r.randrange(len(self.structs))}"
            names = [n for n, t in scope if t == ty] + [f"*{n}" for n, t in scope if t == "*" + ty]
            names = [n for n in names if self.writable(n)]
            if names:
                return f"{pad}{r.choice(names)} = {self.struct_value(scope, ty, 2)};\n"
        if kind < 9 and depth > 0:
            text = f"{pad}if ({self.expr(scope, self.scalar(), 2)}) {{\n{self.block(scope, depth - 1, loops, ret)}{pad}}}"
            if r.random() < 0.5:
                text += f" else {{\n{self.block(scope, depth - 1, loops, ret)}{pad}}}"
            return text + "\n"
        if kind < 11 and depth > 0 and loops < 2:
            i = self.name("i_")
            body = self.block(scope + [(i, "i32")], depth - 1, loops + 1, ret)
            leave = f"    if ({self.expr(scope, 'i32', 1)}) {r.choice(['break', 'continue'])};\n" if r.random() < 0.4 else ""
            limit = r.randint(1, 6)
            style = r.randrange(3)
            if style == 0:
                return f"{pad}for (i32 {i} = 0; {i} < {limit}; {i}++) {{\n{leave}{body}{pad}}}\n"
            if style == 1:
                return f"{pad}for (i32 {i} = {limit}; {i}-- > 0;) {{\n{body}{leave}{pad}}}\n"
            return f"{pad}{{ i32 {i} = 0; do {{\n{body}{pad}}} while (++{i} < {limit}); }}\n"
        if kind < 13 and depth > 0:
            t = r.choice(list(INTS))
            labels = {}
            for _ in range(r.randint(1, 8)):
                labels[self.literal(t)] = None
            seen, text = set(), f"{pad}switch ({self.expr(scope, t, 2)}) {{\n"
            for label in labels:
                value = eval(label.replace(f"({t})", "").replace("ull", "").replace("ll", "").replace("u", ""))
                if value % 2**32 in seen:
                    continue
                seen.add(value % 2**32)
                text += f"  case {label}:\n{self.block(scope, 0, 2, ret)}"
                if r.random() < 0.7:
                    text += "    break;\n"
            if r.random() < 0.6:
                text += f"  default:\n{self.block(scope, 0, 2, ret)}"
            return text + f"{pad}}}\n"
        if kind < 14 and loops < 3:
            label = self.name("skip")
            return (f"{pad}if ({self.expr(scope, 'u32', 1)}) goto {label};\n"
                    f"{self.block(scope, 0, 3, ret)}{pad}{label}:;\n")
        if kind < 15 and not self.pure:
            name = r.choice([n for n, t in scope if t in INTS] or ["0"])
            return f"{pad}mix((u64){name});\n"
        if ret and depth < 2:
            return f"{pad}if ({self.expr(scope, 'b1', 2)}) return {self.value(scope, ret)};\n"
        return ""

    def value(self, scope, ty):
        if ty.startswith("S"):
            return self.struct_value(scope, ty, 1)
        return self.expr(scope, ty, 3)

    def block(self, scope, depth, loops, ret):
        return "".join("  " + self.statement(scope, depth, loops, ret)
                       for _ in range(self.r.randint(1, 3)))

    def initializer(self, ty):
        parts = []
        for _, t, count, width in self.structs[int(ty[1:])]:
            if count:
                parts.append("{" + ", ".join(self.literal(t) for _ in range(count)) + "}")
            else:
                parts.append(self.literal(t))
        return "{" + ", ".join(parts[:self.r.randint(1, len(parts))]) + "}"

    def define_function(self):
        r = self.r
        name = self.name("fn")
        choices = lambda: r.choice([self.scalar(), self.scalar(), f"S{r.randrange(len(self.structs))}"])
        ret = choices()
        params = [choices() for _ in range(r.randint(0, 11))]
        self.pure = r.random() < 0.6
        if not self.pure and r.random() < 0.6:
            params.append(f"*S{r.randrange(len(self.structs))}")
        scope = list(self.globals)
        declared = []
        for t in params:
            n = self.name("p")
            declared.append(f"{t[1:]} *{n}" if t.startswith("*") else f"{t} {n}")
            scope.append((n, t))
        body = ""
        for _ in range(r.randint(1, 6)):
            t = choices()
            n = self.name("v")
            body += f"  {t} {n} = {self.initializer(t) if t.startswith('S') else self.expr(scope, t, 2)};\n"
            scope.append((n, t))
        if ret.startswith("S"):
            body += f"  {ret} r = {self.initializer(ret)};\n"
            scope.append(("r", ret))
        for _ in range(r.randint(2, 7)):
            body += self.statement(scope, 2, 0, ret)
        body += f"  return {self.value(scope, ret)};\n"
        storage = r.choice(["static ", "", "static inline "])
        self.out.append(f"{storage}{ret} {name}({', '.join(declared) or 'void'}) {{\n{body}}}")
        self.functions.append((name, ret, params, self.pure))

    def define_constructs(self):
        self.r = self.construct_random
        self.pure = True
        self.out.append(CONSTRUCT_PRELUDE)
        calls = []
        for construct in self.r.sample(CONSTRUCTS, self.r.randint(4, 8)):
            for _ in range(self.r.randint(1, 2)):
                name = self.name(construct.__name__)
                scope = list(self.globals) + [("a", "i64"), ("b", "u32"), ("c", "f64"), ("d", "i8")]
                self.out.append(construct(self, name, scope))
                args = ", ".join(self.literal(t) for t in ("i64", "u32", "f64", "i8"))
                calls.append(f"{name}({args})")
        return calls

    def wide(self, scope, names, depth):
        r = self.r
        if depth <= 0 or r.random() < 0.1:
            if names and r.random() < 0.6:
                return r.choice(names)
            if r.random() < 0.3:
                return f"(((u128){self.literal('u64')} << 64) | {self.literal('u64')})"
            return f"((u128){self.expr(scope, self.scalar_integer(), 1)})"
        sub = lambda: self.wide(scope, names, depth - 1)
        kind = r.randrange(14)
        if kind < 4:
            return f"({sub()} {r.choice('+-*&|^')} {sub()})"
        if kind < 6:
            return f"({sub()} {r.choice(['<<', '>>'])} ({self.expr(scope, 'u32', 1)} & 127))"
        if kind < 7:
            return f"((u128)((i128){sub()} >> ({self.expr(scope, 'u32', 1)} & 127)))"
        if kind < 8:
            return f"({sub()} {r.choice('/%')} ({sub()} | 1))"
        if kind < 9:
            return f"((u128)((i128)({sub()} >> 2) {r.choice('/%')} -(i128)({sub()} >> 2 | 1)))"
        if kind < 10:
            return f"({r.choice('~-')}{sub()})"
        if kind < 11:
            return f"({sub()} {r.choice(['<', '<=', '>', '>=', '==', '!='])} {sub()} ? {sub()} : {sub()})"
        if kind < 12:
            return f"((u128)((i128){sub()} {r.choice(['<', '<=', '>', '>='])} (i128){sub()}))"
        if kind < 13:
            return f"wide_mix({sub()}, {sub()}, {self.expr(scope, 'i32', 1)})"
        return f"((u128)(i128)({self.scalar_integer()})({sub()}))"

    def scalar_integer(self):
        return self.r.choice(list(INTS))

    def generate(self):
        r = self.r
        for _ in range(r.randint(2, 5)):
            self.define_struct()
        for i in range(len(self.structs)):
            for _ in range(2):
                n = self.name("g")
                self.out.append(f"static S{i} {n} = {self.initializer(f'S{i}')};")
                self.globals.append((n, f"S{i}"))
        for _ in range(5):
            t = self.scalar()
            n = self.name("g")
            self.out.append(f"{r.choice(['static ', ''])}{t} {n} = {self.literal(t)};")
            self.globals.append((n, t))
        for _ in range(r.randint(3, 7)):
            self.define_function()
        body = ""
        for name, ret, params, _ in self.functions:
            for _ in range(2):
                v = self.name("r")
                callee = name
                if r.random() < 0.4:
                    callee = self.name("fp")
                    kinds = ", ".join(t[1:] + " *" if t.startswith("*") else t for t in params) or "void"
                    body += f"  {ret} (*{callee})({kinds}) = {name};\n"
                body += f"  {ret} {v} = {callee}({self.arguments(self.globals, params, 1)});\n"
                body += "  " + (self.digest_struct(v, ret) if ret.startswith("S") else self.digest_scalar(v, ret)) + "\n"
                body += f'  printf("{name} %llx\\n", digest);\n'
        for call in self.define_constructs():
            body += f"  mix({call});\n"
            body += f'  printf("{call.split("(")[0]} %llx\\n", digest);\n'
        for n, t in self.globals:
            body += "  " + (self.digest_struct(n, t) if t.startswith("S") else self.digest_scalar(n, t)) + "\n"
        self.out.append(f'int main(void) {{\n{body}  printf("%llx\\n", digest);\n  return 0;\n}}')
        return "\n".join(self.out) + "\n"


PARAMETERS = "i64 a, u32 b, f64 c, i8 d"

CONSTRUCT_PRELUDE = """typedef __int128 i128; typedef unsigned __int128 u128;
void *memcpy(void *, const void *, __SIZE_TYPE__);
int snprintf(char *, __SIZE_TYPE__, const char *, ...);
void qsort(void *, __SIZE_TYPE__, __SIZE_TYPE__, int (*)(const void *, const void *));
#include <stdarg.h>
static u64 fold(u128 x) { return (u64)x * 31 ^ (u64)(x >> 64); }
static u64 hash(const void *p, int n) { const u8 *at = p; u64 h = n; while (n--) h = h * 131 + *at++; return h; }
static u128 wide_mix(u128 x, i128 y, int z) { return x * 3 + (u128)y - (u128)z; }"""


def wide_arithmetic(p, name, scope):
    r = p.r
    names = []
    body = ""
    for _ in range(r.randint(2, 5)):
        v = p.name("w")
        body += f"  u128 {v} = {p.wide(scope, names, 2)};\n"
        names.append(v)
    for _ in range(r.randint(1, 4)):
        v = r.choice(names)
        body += f"  {v} {r.choice(['=', '+=', '-=', '*=', '^=', '|=', '&='])} {p.wide(scope, names, 3)};\n"
        body += r.choice(["", f"  {v}++;\n", f"  --{v};\n", f"  {v} += {v}--;\n".replace(f"{v}--", "1"),
                          f"  if ({v}) {r.choice(names)} = {v} >> 1;\n", f"  while ({v} >> 90) {v} >>= 7;\n",
                          f"  switch ({v} & 7) {{ case 1 ... 3: {v} ^= 9; case 5: {v}++; break; default: {v}--; }}\n",
                          f"  {v} += (u128)bits((f64){v});\n", f"  {v} ^= bits((f64)(i128){v}) + bits((f32){v});\n",
                          f"  {v} += (u128)((f64)({v} >> 1)) + (u128)(i128)-(f64)({v} >> 2);\n"])
    return (f"static u64 {name}({PARAMETERS}) {{\n{body}"
            f"  return {' ^ '.join(f'fold({v})' for v in names)};\n}}")


def bit_fields(p, name, scope):
    r = p.r
    members = []
    kind = r.choice(["struct", "struct", "union"])
    for i in range(r.randint(3, 9)):
        t = r.choice(list(INTS) + (["b1"] if kind == "struct" else []))
        width = 1 if t == "b1" else r.randint(1, INTS[t][1])
        members.append((f"f{i}", t, 0 if r.random() < 0.2 else width))
    def declare(n, t, width):
        return f" {t} {n}{f' : {width}' if width else ''};"
    fields = "".join(declare(*m) for m in members)
    body = f"  static {kind} {{{fields} }} zero;\n  __typeof__(zero) s = zero, *q = &s, other[2];\n  u64 h = sizeof s;\n"
    for _ in range(r.randint(4, 10)):
        n, t, width = r.choice(members)
        value = p.expr(scope, r.choice(list(INTS)), 2)
        target = r.choice(["s.", "q->"]) + n
        unsigned = not INTS.get(t, (0, 0, False))[2]
        narrow = width and width < 31 or t in ("i8", "u8", "i16", "u16", "b1")
        forms = [f"{target} = {value};", f"h = h * 7 + (u64)({target} = {value});"]
        if unsigned:
            forms += [f"{target} {op}= {value};" for op in "&|^"]
        if narrow:
            forms += [f"{target}++;", f"{target}--;", f"h ^= ++{target};", f"{target} += (i8)({value});",
                      f"{target} >>= 1;"]
        body += "  " + r.choice(forms) + "\n"
    body += "  other[1] = s; other[0] = *(other + 1); q = other;\n"
    body += "".join(f"  h = h * 31 + (u64)q->{n};\n" for n, _, _ in members)
    return f"static u64 {name}({PARAMETERS}) {{\n{body}  return h;\n}}"


def unions(p, name, scope):
    r = p.r
    body = ("  union { u64 q; u32 w[2]; u16 h[4]; u8 b[8]; f64 d; f32 f[2]; struct { u8 lo; i16 mid; i32 hi; } s; } u, v;\n"
            f"  u.q = {p.expr(scope, 'u64', 2)};\n  u64 h = 0;\n")
    writes = [("w", 2, "u32"), ("h", 4, "u16"), ("b", 8, "u8")]
    for _ in range(r.randint(3, 8)):
        member, count, t = r.choice(writes)
        index = f"({p.expr(scope, 'u32', 1)} & {count - 1})"
        body += "  " + r.choice([
            f"u.{member}[{index}] = {p.expr(scope, t, 2)};",
            f"u.{member}[{index}] ^= {p.expr(scope, t, 1)};",
            f"u.s.mid = {p.expr(scope, 'i16', 2)};",
            f"u.d = {p.expr(scope, 'f64', 2)}; if (u.d != u.d) u.q = 1;",
            f"u.f[{r.randrange(2)}] = {p.expr(scope, 'f32', 2)}; if (u.f[0] != u.f[0] || u.f[1] != u.f[1]) u.q = 2;",
            f"v = u; u.q = h; u.b[3] = v.b[{r.randrange(8)}];",
            "h = h * 33 + u.q;",
        ]) + "\n"
    return f"static u64 {name}({PARAMETERS}) {{\n{body}  return h ^ u.q;\n}}"


def conversions(p, name, scope):
    r = p.r
    body = "  u64 h = 0;\n"
    for _ in range(r.randint(3, 8)):
        f = r.choice(["f32", "f64"])
        x = p.name("x")
        source = r.choice([p.expr(scope, f, 3), f"({f})({p.expr(scope, r.choice(list(INTS)), 2)})",
                           f"({f})({p.wide(scope, [], 1)})"])
        body += f"  {f} {x} = {source};\n"
        y = p.expr(scope, r.choice(["f32", "f64", "i32", "u64"]), 2)
        body += "  h = h * 31 + " + r.choice([
            f"(u64)to_{r.choice(list(INTS))}({x})", f"bits((f32){x})", f"bits({x} {r.choice('+-*/')} {y})",
            f"(({x} < {y}) + 2 * ({x} >= {y}) + 4 * ({x} == {y}) + 8 * ({x} != {y}) + 16 * !({x} > {y}))",
            f"(u64)({x} ? 3 : 5) + !{x}", f"(u64)(b1){x}", f"bits(++{x})", f"bits({x} *= {y})",
            f"(u64)({x} && {y})", f"(u64)to_i64({x} = {y})"]) + ";\n"
    return f"static u64 {name}({PARAMETERS}) {{\n{body}  return h;\n}}"


def variadic_calls(p, name, scope):
    r = p.r
    aggregates = [f"S{i}" for i in range(len(p.structs))]
    kinds = [r.choice(["i32", "u32", "i64", "u64", "f64", "u128", "ptr"] + aggregates) for _ in range(r.randint(1, 12))]
    reads = ""
    for k in kinds:
        if k.startswith("S"):
            v = p.name("s")
            reads += f"  {k} {v} = va_arg(ap, {k});\n  " + "".join(
                f"h = h * 31 + {f'bits({v}.{m})' if t in FLOATS else f'(u64){v}.{m}'}; " for m, t in p.fields(k)) + "\n"
        elif k == "ptr":
            reads += "  h = h * 31 + *va_arg(ap, const u8 *);\n"
        elif k == "u128":
            reads += "  h = h * 31 + fold(va_arg(ap, u128));\n"
        else:
            reads += f"  h = h * 31 + {'bits' if k == 'f64' else '(u64)'}(va_arg(ap, {k}));\n"
    def argument(k):
        if k.startswith("S"):
            return p.struct_value(scope, k, 1)
        if k == "ptr":
            return '(const u8 *)"text"'
        if k == "u128":
            return p.wide(scope, [], 1)
        if k == "i32":
            return p.expr(scope, r.choice(["i8", "u8", "i16", "u16", "i32"]), 1)
        if k == "f64":
            return p.expr(scope, r.choice(["f32", "f64"]), 1)
        return f"({k})({p.expr(scope, k, 1)})"
    callee = p.name("va")
    formats = {"i32": "%d", "u32": "%x", "i64": "%lld", "u64": "%llu", "f64": "%a", "ptr": "%s"}
    printed = [k for k in kinds if k in formats]
    text = (f"static u64 {callee}(int n, ...) {{\n  u64 h = n;\n  va_list ap;\n  va_start(ap, n);\n{reads}  va_end(ap);\n  return h;\n}}\n"
            f"static u64 {name}({PARAMETERS}) {{\n  char text[600];\n"
            f"  u64 h = {callee}({', '.join([p.expr(scope, 'i32', 1)] + [argument(k) for k in kinds])});\n")
    if printed:
        finite = [f"to_i32({argument(k)}) + 0.5" if k == "f64" else argument(k) for k in printed]
        text += (f"  int n = snprintf(text, sizeof text, \"{' '.join(formats[k] for k in printed)}\", {', '.join(finite)});\n"
                 f"  h = h * 31 + hash(text, n);\n")
    return text + "  return h;\n}"


def atomics(p, name, scope):
    r = p.r
    t = r.choice(list(INTS))
    unsigned = {"i8": "u8", "i16": "u16", "i32": "u32", "i64": "u64"}.get(t, t)
    body = f"  _Atomic {t} x = {p.literal(t)};\n  {t} plain = {p.literal(t)}, seen = 0;\n  u64 h = 0;\n"
    fetch = ["add", "sub", "and", "or", "xor"]
    for _ in range(r.randint(3, 9)):
        v = p.expr(scope, t, 2)
        body += "  " + r.choice([
            f"x = {v};", f"h = h * 31 + (u64)x;", f"x {r.choice('&|^')}= {v};", f"h += (u64)(x {r.choice('&|^')}= {v});",
            f"h = h * 31 + (u64)__atomic_fetch_{r.choice(fetch)}(({unsigned} *)&plain, {v}, 5);",
            f"h = h * 31 + (u64)__atomic_{r.choice(fetch)}_fetch(({unsigned} *)&plain, {v}, 5);",
            f"h = h * 31 + (u64)__atomic_exchange_n(&plain, {v}, 5);",
            f"seen = {r.choice(['plain', v])}; h = h * 3 + __atomic_compare_exchange_n(&plain, &seen, {v}, 0, 5, 5); h += (u64)seen;",
            f"h = h * 3 + (u64)__sync_val_compare_and_swap(&plain, {r.choice(['plain', v])}, {v});",
            f"h = h * 3 + (u64)__atomic_load_n(&plain, 2);", f"__atomic_store_n(&plain, {v}, 3);",
        ]) + "\n"
    return f"static u64 {name}({PARAMETERS}) {{\n{body}  return h ^ (u64)x ^ (u64)plain;\n}}"


def dynamic_arrays(p, name, scope):
    r = p.r
    t = r.choice(list(INTS))
    inner = [("x", t)] + scope
    leave = r.choice(["", "", "    if (i % 3 == 1) continue;\n", "    if (i == 7) break;\n", "    if (i == 5) goto out;\n"])
    kept = (f"  {t} *kept = __builtin_alloca(4 * sizeof *kept);\n"
            f"  for (int i = 0; i < 4; i++) kept[i] = {p.expr(scope, t, 1)};\n") if r.random() < 0.6 else ""
    rows = r.randint(1, 4)
    body = (f"  u64 h = 0;\n  int n = ({p.expr(scope, 'u32', 1)} & 15) + 1;\n{kept}"
            f"  for (int i = 0; i < {r.choice([9, 9, 3000])}; i++) {{\n"
            f"    {t} v[n + i % 7];\n    int count = sizeof v / sizeof *v;\n"
            f"    for (int j = 0; j < count; j++) v[j] = ({t})((u32)i * 3u + (u32)j);\n{leave}"
            f"    {{\n      {t} m[{rows}][n];\n"
            f"      for (int j = 0; j < {rows} * n; j++) m[j / n][j % n] = ({t})(j ^ i);\n"
            f"      {t} x = m[{rows - 1}][n - 1];\n"
            f"      h = h * 31 + (u64)({p.expr(inner, 'u64', 2)}) + sizeof m;\n    }}\n"
            f"    h = h * 31 + (u64)v[count - 1] + (u64)v[0];\n  }}\nout:\n")
    if kept:
        body += "  for (int i = 0; i < 4; i++) h = h * 31 + (u64)kept[i];\n"
    return f"static u64 {name}({PARAMETERS}) {{\n{body}  return h;\n}}"


def jumps(p, name, scope):
    r = p.r
    count = r.randint(3, 8)
    body = "  u64 h = b; int fuel = 60; u32 x = b; i64 y = a; f64 z = 1;\n"
    inner = scope + [("x", "u32"), ("y", "i64"), ("z", "f64"), ("h", "u64")]
    body += f"  if ({p.expr(scope, 'i32', 2)}) goto L{r.randrange(count)};\n"
    for i in range(count):
        t, v = r.choice([("u32", "x"), ("i64", "y"), ("u64", "h")])
        body += f"L{i}:\n  if (fuel-- <= 0) goto done;\n  {v} = {p.expr(inner, t, 2)};\n  h = h * 31 + x + (u64)y;\n"
        if r.random() < 0.3:
            body += f"  while ((x >>= 1) > 3) {{ h += x; if (h & 1) goto L{r.randrange(count)}; }}\n"
        body += f"  if ({p.expr(inner, 'i32', 1)}) goto L{r.randrange(count)};\n"
    return f"static u64 {name}({PARAMETERS}) {{\n{body}done:\n  return h ^ x ^ (u64)y ^ bits(z);\n}}"


def switches(p, name, scope):
    r = p.r
    t = r.choice(["i8", "u8", "i16", "i32", "u32", "i64", "u64"])
    low = 0 if t.startswith("u") else -20
    points = sorted(r.sample(range(low, 90), r.randint(4, 24)))
    arms = ""
    i = 0
    while i < len(points):
        first = points[i]
        if i + 1 < len(points) and r.random() < 0.3:
            arms += f"    case {first} ... {points[i + 1]}:\n"
            i += 1
        else:
            arms += f"    case {first}:\n"
        i += 1
        arms += r.choice(["", f"      h = h * 7 + {r.randrange(99)};\n", f"      h ^= {p.expr(scope, 'u64', 1)};\n"])
        arms += r.choice(["", "      break;\n", "      continue;\n", "      if (h & 1) break;\n"])
    if r.random() < 0.7:
        arms += "    default: h += 3;\n"
    else:
        arms += "    case 100: h += 5;\n"
    return (f"static u64 {name}({PARAMETERS}) {{\n  u64 h = b;\n"
            f"  for (int i = -25; i < 95; i++) {{\n    switch (({t})(i * {r.choice([1, 1, 3])})) {{\n{arms}    }}\n    h = h * 31 + 1;\n  }}\n"
            f"  int n = (b & 15) + 1, k = (n + 3) / 4;\n"
            f"  switch (n % 4) {{ case 0: do {{ h = h * 5 + n; case 3: h += 3; case 2: h ^= 2; case 1: h++; }} while (--k > 0); }}\n"
            "  return h;\n}")


def volatiles(p, name, scope):
    r = p.r
    t = r.choice(list(INTS) + ["f32", "f64"])
    body = (f"  volatile {t} x = {p.expr(scope, t, 1)}; volatile S0 s = {p.initializer('S0')};\n"
            f"  volatile {t} *q = &x; volatile i32 i; {t} y = x; u64 h = 0;\n"
            f"  for (i = 0; i < {r.randint(1, 9)}; ++i) {{\n")
    integral = t in INTS
    for _ in range(r.randint(1, 5)):
        m, mt = r.choice(list(p.fields("S0")))
        body += "    " + r.choice([
            f"*q = {p.expr(scope, t, 2)};", f"y = *q;", f"s.{m} = {p.expr(scope, mt, 2)};",
            f"h = h * 31 + {'bits' if mt in FLOATS else '(u64)'}(s.{m});",
            f"x {r.choice('&|^')}= {p.expr(scope, t, 1)};" if integral else "x *= 2;", "(void)x;",
            "q[0] = y;", f"h += {'(u64)' if integral else 'bits'}(x = y);"]) + "\n"
    shown = "(u64)x ^ (u64)y" if integral else "bits(x) ^ bits(y)"
    return f"static u64 {name}({PARAMETERS}) {{\n{body}  }}\n  return h ^ {shown};\n}}"


def tail_calls(p, name, scope):
    r = p.r
    kinds = [r.choice(["i8", "u16", "i32", "u64", "i64", "f32", "f64"]) for _ in range(r.randint(1, 10))]
    names = [f"t{i}" for i in range(len(kinds))]
    parameters = ", ".join(["int n", "u64 h"] + [f"{k} {n}" for k, n in zip(kinds, names)])
    types = ", ".join(["int", "u64"] + kinds)
    first, second = p.name("tail"), p.name("tail")
    inner = list(p.globals) + list(zip(names, kinds)) + [("h", "u64")]
    def definition(own, other):
        mixed = " + ".join(f"{'bits' if k in FLOATS else '(u64)'}({n})" for k, n in zip(kinds, names))
        passed = ", ".join(["n - 1", f"h * 31 + {mixed}"] + [p.expr(inner, k, 1) for k in kinds])
        callee = r.choice([other, f"(n & 1 ? {other} : {own})"])
        return (f"static u64 {own}({parameters}) {{\n  if (n <= 0) return h;\n"
                f"  MUSTTAIL return {callee}({passed});\n}}\n")
    arguments = ", ".join([str(r.choice([5, 40, 100000])), "b"] + [p.expr(scope, k, 1) for k in kinds])
    return (f"static u64 {second}({types});\n{definition(first, second)}{definition(second, first)}"
            f"static u64 {name}({PARAMETERS}) {{ return {first}({arguments}); }}")


def callbacks(p, name, scope):
    r = p.r
    s = f"S{r.randrange(len(p.structs))}"
    t = r.choice(list(INTS))
    visit, pick, order = p.name("visit"), p.name("pick"), p.name("order")
    globals_of = [n for n, g in p.globals if g == s]
    m, mt = r.choice(list(p.fields(s)))
    shown = f"{'bits' if mt in FLOATS else '(u64)'}(x.{m})"
    return (
        f"static {s} {visit}0({s} x, {t} k) {{ if (k) x.{m} = {p.expr(list(p.globals) + [('k', t)], mt, 2)}; return x; }}\n"
        f"static {s} {visit}1({s} x, {t} k) {{ k = ({t})(k + {shown}); return k > 3 ? x : {visit}0(x, k); }}\n"
        f"static {s} (*{pick}(int i))({s}, {t}) {{ static {s} (*const table[])({s}, {t}) = {{{visit}0, {visit}1}}; return table[i & 1]; }}\n"
        f"static int {order}(const void *l, const void *r) {{ {t} x = *(const {t} *)l, y = *(const {t} *)r; return (x > y) - (x < y); }}\n"
        f"static u64 {name}({PARAMETERS}) {{\n  u64 h = 0; {t} items[{r.randint(3, 12)}]; int n = sizeof items / sizeof *items;\n"
        f"  struct {{ {s} (*call)({s}, {t}); {s} held; }} o = {{{visit}{r.randrange(2)}, {r.choice(globals_of)}}};\n"
        f"  for (int i = 0; i < n; i++) {{\n    items[i] = ({t})((u64)(i + 1) * {p.expr(scope, 'u64', 1)});\n"
        f"    {s} x = o.call({pick}(i)(o.held, items[i]), {p.expr(scope, t, 1)});\n"
        f"    h = h * 31 + {shown}; o.held = x; o.call = {pick}((int)h);\n  }}\n"
        f"  qsort(items, n, sizeof *items, {order});\n"
        "  for (int i = 0; i < n; i++) h = h * 31 + (u64)items[i];\n  return h;\n}")


def builtins(p, name, scope):
    r = p.r
    body = "  u64 h = 0;\n"
    for _ in range(r.randint(3, 8)):
        t = r.choice(WIDE)
        bits = INTS[t][1]
        long_suffix = "ll" if bits == 64 else ""
        u = "u64" if bits == 64 else "u32"
        x, y = p.expr(scope, t, 2), p.expr(scope, r.choice(list(INTS)), 2)
        to = r.choice(list(INTS))
        v = p.name("v")
        body += f"  {to} {v} = 0;\n  h = h * 31 + " + r.choice([
            f"__builtin_clz{long_suffix}(({u}){x} | 1)", f"__builtin_ctz{long_suffix}(({u}){x} | 1u << 31)",
            f"__builtin_popcount{long_suffix}({x})", f"__builtin_bswap{bits}({x})", f"__builtin_bswap16((u16){x})",
            f"__builtin_{r.choice(['add', 'sub', 'mul'])}_overflow({x}, {y}, &{v})",
            f"({{ {to} inner = ({to}){x}; inner ? (u64)inner : 7; }})",
        ]) + f";\n  h = h * 31 + (u64){v};\n"
    return f"static u64 {name}({PARAMETERS}) {{\n{body}  return h;\n}}"


def static_data(p, name, scope):
    r = p.r
    s = f"S{r.randrange(len(p.structs))}"
    data = p.name("data")
    literals = ", ".join(f"[{i}] = {p.literal('i32')}" for i in r.sample(range(12), r.randint(1, 6)))
    offset = r.randrange(12)
    members = "".join(f"  h = h * 31 + {'bits' if t in FLOATS else '(u64)'}({data}.all[i].{m});\n" for m, t in p.fields(s))
    return (
        f"static i32 {data}_i[12] = {{{literals}}};\nstatic const char *const {data}_t[] = {{\"one\", \"three\" + 2, 0}};\n"
        f"static struct {{ {s} all[3]; i32 *at; const char *const *text; u64 (*f)(u128); struct {{ i8 c; union {{ i16 s; f64 d; }} u; }} deep[2]; char tail[7]; }} {data} = {{\n"
        f"  .at = &{data}_i[{offset}], .all = {{[1] = {p.initializer(s)}, {p.initializer(s)}}}, .text = {data}_t + {r.randrange(2)}, .f = fold,\n"
        f"  .deep[1] = {{.c = {p.literal('i8')}, .u.d = 2.5}}, .deep[0].u.s = {p.literal('i16')}, .tail = \"abc\" \"def\"}};\n"
        f"static u64 {name}({PARAMETERS}) {{\n  static u64 calls = {p.literal('u64')}; u64 h = ++calls;\n"
        f"  for (int i = 0; i < 3; i++) {{\n{members}  }}\n"
        f"  h = h * 31 + (u64)*{data}.at + (u64)({data}.at - {data}_i) + (u64)**{data}.text + {data}.f(h);\n"
        f"  h = h * 31 + (u64){data}.deep[0].u.s + bits({data}.deep[1].u.d) + (u64){data}.deep[1].c + hash({data}.tail, 7) + hash({data}_i, sizeof {data}_i);\n"
        "  return h;\n}")


CONSTRUCTS = [wide_arithmetic, bit_fields, unions, conversions, variadic_calls, atomics, dynamic_arrays, jumps,
              switches, volatiles, tail_calls, callbacks, builtins, static_data]

if __name__ == "__main__":
    print(Program(int(sys.argv[1])).generate())
