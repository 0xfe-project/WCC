#!/usr/bin/env python3
"""Prints a C program without undefined behaviour, chosen by a seed."""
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
        for n, t in self.globals:
            body += "  " + (self.digest_struct(n, t) if t.startswith("S") else self.digest_scalar(n, t)) + "\n"
        self.out.append(f'int main(void) {{\n{body}  printf("%llx\\n", digest);\n  return 0;\n}}')
        return "\n".join(self.out) + "\n"


if __name__ == "__main__":
    print(Program(int(sys.argv[1])).generate())
