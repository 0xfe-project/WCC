<div align="center">
  <h1>WCC</h1>

  <p><strong>Self-hosting C11 Compiler Frontend, Embedded Libc, and Native AOT Toolchain
  targeting NJVM-IR, Native ELF (x86_64 / ARM64), and WebAssembly.
  </strong></p>

  <p>
    <img alt="C11" src="https://img.shields.io/badge/C-C11-2ea44f">
    <img alt="targets" src="https://img.shields.io/badge/targets-x86__64%20%7C%20ARM64%20%7C%20wasm32-f97316">
    <img alt="self-hosting" src="https://img.shields.io/badge/self--hosting-yes-654ff0">
    <img alt="license" src="https://img.shields.io/badge/license-Apache--2.0-blue">
  </p>

  <p>
    <a href="#overview">Overview</a> |
    <a href="#layout">Repository layout</a> |
    <a href="#building">Building</a> |
    <a href="#native-aot">Native AOT</a> |
    <a href="#webassembly-target">WebAssembly target</a> |
    <a href="#self-hosting">Self-hosting</a>
  </p>
</div>

> **WCC** compiles C to **NJVM Binary IR** (`.nir`) and pairs with [NJVM](https://github.com/0xfe-project/NJVM) (`codegen-core`, `aot-core`, `jit-core`, `njvm-link`) and [WNJR](https://github.com/0xfe-project/WNJR) to produce native executables or WebAssembly modules.

## Overview

`wcc` is a C compiler based on [chibicc](https://github.com/rui314/chibicc) (MIT) that emits typed **NJVM Binary IR** (SPIR-V-style 32-bit word stream `.nir` modules) and drives native AOT compilation through `wcc-aot` and `aot_rt`.

### Implemented C features

- Integer and floating-point arithmetic, comparisons, conversions, pointers, arrays, structs and unions (by value via address-passing and hidden sret parameter).
- Control flow: `if`/`for`/`while`/`do`, `switch` (including GCC range `case 1 ... 5`), `goto`, computed `goto *p` / `&&label`.
- Globals, static locals, string literals, static pointer and function-pointer initializers, function pointers, variadic functions (`va_list` / `va_start` / `va_arg` / `va_copy`).
- Attributes: `packed`, `aligned`, `__import_module__` / `__import_name__`, `export_name`, `used`, `alias`, `_Static_assert`, and standard libc annotation attributes.
- Builtins: `__builtin_trap`, `__builtin_unreachable`, `__builtin_clz`/`ctz`/`popcount`, `__builtin_memcpy`/`memmove`/`memset`, `__builtin_isnan`, `__builtin_expect`, `__builtin_constant_p`.
- SIMD: `<wcc_simd.h>` exposes `__wcc_add_i32x4(dst, lhs, rhs)`.

## Repository layout

| Path | Description |
| --- | --- |
| `wcc/` | C compiler frontend (`wcc`), embedded libc driver, tests, and benchmarks |
| `wcc-libc/` | Embedded WASI/C standard library headers and sources |
| `wcc-aot/` | Rust AOT driver bridging `wcc` NJVM-IR output to `NJVM` (`njvm` + `codegen-core` + `aot-core`) to emit ELF `.o` objects |
| `aot_rt/` | Minimal C startup and trap runtime archive (`libaot_rt.a`) linked into native AOT binaries |

## Building

```bash
# Build the C frontend
make -C wcc

# Build the native AOT driver (wcc-aot) and startup archive (libaot_rt.a)
make -C wcc native
```

## Native AOT

Keep `wcc-aot` and `libaot_rt.a` beside `wcc` (automatically staged by `make -C wcc native`):

```bash
wcc/wcc --target=native prog.c -o prog
./prog

# Run native AOT regression tests
make -C wcc check-native
```

`wcc-aot` compiles NJVM-IR v2 via [NJVM](https://github.com/0xfe-project/NJVM)'s unified SSA + `regalloc2` pipeline, writes a relocatable ELF object with `aot-core`, and invokes host `cc` only to link the object with `libaot_rt.a` and system libc. The resulting executable needs no runtime installation.

Use `--emit-njvm` or a `.nir` output filename to emit NJVM Binary IR directly (which can also be executed with `njvm-jit` from NJVM):

```bash
wcc/wcc --target=native prog.c --emit-njvm -o prog.nir
njvm-jit prog.nir -O2
```

## WebAssembly target

For `wasm32-wasip1`, `wcc` emits NJVM Binary IR (`.nir`) which NJVM's `njvm-io` / `njvm-link` lowers to `.wasm` for [WNJR](https://github.com/0xfe-project/WNJR) or any WASI runtime:

```bash
wcc/wcc prog.c                                     # produces prog.nir
njvm prog.nir prog.wasm                            # lower & encode via NJVM
wnjr-cli prog.wasm                                 # run on WNJR
```

## Self-hosting

`wcc` compiles its own translation units and embedded libc into a single NJVM module (274 files) and reproduces byte-identical modules across generations when executed on WNJR (`wcc/test/bootstrap.sh`, `wcc/test/bootstrap-emit.sh`).

## Validation

```bash
make -C wcc
make -C wcc test
make -C wcc check-native
cargo test --workspace
```

## License

Apache-2.0 (see [LICENSE](LICENSE)). The C frontend incorporates code from [chibicc](https://github.com/rui314/chibicc) (MIT).
