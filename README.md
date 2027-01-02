<div align="center">
  <h1>WCC</h1>

  <p><strong>Self-hosting C11 Compiler Frontend, Embedded Libc, and Native AOT Toolchain
  targeting NJVM-IR, Native ELF (x86_64 / ARM64), and WebAssembly.
  </strong></p>

  <p>
    <img alt="C11" src="https://img.shields.io/badge/C-C11-2ea44f">
    <img alt="targets" src="https://img.shields.io/badge/targets-x86__64%20%7C%20ARM64%20%7C%20wasm32%20%7C%20SPIR--V%20%7C%20Metal-f97316">
    <img alt="self-hosting" src="https://img.shields.io/badge/self--hosting-yes-654ff0">
    <img alt="license" src="https://img.shields.io/badge/license-Apache--2.0-blue">
  </p>

  <p>
    <a href="#overview">Overview</a> |
    <a href="#layout">Repository layout</a> |
    <a href="#building">Building</a> |
    <a href="#native-aot">Native AOT</a> |
    <a href="#webassembly-target">WebAssembly target</a> |
    <a href="#gpu-compute-target">GPU Compute (Vulkan &amp; Metal)</a> |
    <a href="#self-hosting">Self-hosting</a>
  </p>
</div>

> **WCC** compiles C to **NJVM Binary IR** (`.nir`) and pairs with [NJVM](https://github.com/0xfe-project/NJVM) (`codegen-core`, `aot-core`, `jit-core`, `njvm`) and [WNJR](https://github.com/0xfe-project/WNJR) to produce native executables or WebAssembly modules.

## Overview

`wcc` is a C compiler based on [chibicc](https://github.com/rui314/chibicc) (MIT) that emits typed **NJVM Binary IR** (SPIR-V-style 32-bit word stream `.nir` modules) and drives native AOT compilation through `wcc-aot` and `aot_rt`.

### Implemented C features

- Integer and floating-point arithmetic, comparisons, conversions, pointers, arrays, structs and unions (by value via address-passing and hidden sret parameter).
- Control flow: `if`/`for`/`while`/`do`, `switch` (including GCC range `case 1 ... 5`), `goto`, computed `goto *p` / `&&label`.
- Globals, static locals, string literals, static pointer and function-pointer initializers, function pointers, variadic functions (`va_list` / `va_start` / `va_arg` / `va_copy`).
- `long double` has the size, alignment, memory format and calling convention of the platform's C compiler (x87 on Linux x86_64, binary128 on Linux arm64), so it can be exchanged with other objects. WCC computes with it as `double`: every read, including one that only copies the value, rounds to 53 bits and to the range of `double`, and `LDBL_*` describe `double`.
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

`wcc-aot` needs Rust 1.95 or newer.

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

`wcc-aot` compiles NJVM-IR v2 via [NJVM](https://github.com/0xfe-project/NJVM)'s unified SSA + `regalloc2` pipeline, writes a relocatable object with `aot-core`, and links it with the system libc through the built-in mold linker on Linux x86_64 and macOS arm64, or through `zig cc` for any other target. The resulting executable needs no runtime installation.

`wcc` also works as the `CC` of a build. `-c`, or an object, library or linker flag on the command line, selects the native target; a source alone still becomes an NJVM module, so a build that compiles and links in one step passes `--target=native`:

```bash
make -j CC=/path/to/wcc/wcc
make -j CC="/path/to/wcc/wcc --target=native"
```

Header dependencies (`-MD`, `-MMD`, `-MP`, `-MF`, `-MT`, `-MQ`) are written as GNU C writes them. Options that would change the program and are not implemented, such as `-m32` or `-fsanitize=`, are refused; `-g`, `-W*` and the other `-f*`/`-m*` options are accepted without effect.

Use `--emit-njvm` or a `.nir` output filename to emit NJVM Binary IR directly. `--target=native` writes the module that `wcc-aot` compiles; `--target=njvm` writes a self-contained one, with its own stack and memory, for `njvm-jit` from NJVM:

```bash
wcc/wcc --target=native prog.c --emit-njvm -o prog.nir
wcc/wcc-aot -c prog.o < prog.nir

wcc/wcc --target=njvm prog.c -o prog.nir
njvm-jit prog.nir -O2
```

## WebAssembly target

For `wasm32-wasip1`, `wcc` emits NJVM Binary IR (`.nir`) which NJVM's `njvm --target wasm` lowers to `.wasm` for [WNJR](https://github.com/0xfe-project/WNJR) or any WASI runtime:

```bash
wcc/wcc prog.c                                     # produces prog.nir
njvm --target wasm prog.nir prog.wasm              # lower & encode via NJVM
wnjr-cli prog.wasm                                 # run on WNJR
```

## GPU Compute target

WCC supports **single-file CPU+GPU AOT** compilation with `--target=native` (as well as standalone shader emission via `--target=gpu64`). Include `<njvm_gpu.h>`, mix `__attribute__((njvm_kernel(x, y, z)))` / `__attribute__((njvm_shared))` with host `main()`, and compile directly to a native executable. `wcc-aot` reuses [NJVM](https://github.com/0xfe-project/NJVM)'s single-platform Fat Object embedding (Linux/Windows: SPIR-V 1.5 only; macOS: MSL 3.x only; `.nir` remains 100% cross-platform) and default-links `libnjvm_gpu_rt.a` with linker GC so pure CPU binaries carry zero GPU symbols and zero size overhead.

### C11 GPU Syntax & `<njvm_gpu.h>`

Mark compute entry points with `NJVM_KERNEL(x, y, z)` (`__attribute__((njvm_kernel(x, y, z)))`), workgroup-shared memory with `NJVM_SHARED` (`__attribute__((njvm_shared))`), and query coordinates/barriers with `__builtin_njvm_{global_id,local_id,workgroup_id,workgroup_size,num_workgroups}_{x,y,z}()` and `__builtin_njvm_workgroup_barrier()` — while keeping ordinary C **64-bit pointers, `goto` / irreducible loops, recursion, and function pointers**:

```c
#include <njvm_gpu.h>
#include <stdint.h>

NJVM_SHARED
float tile[64];

NJVM_KERNEL(64, 1, 1)
void saxpy(float a, const float *x, float *y, uint32_t n) {
  uint32_t gid = __builtin_njvm_global_id_x();
  uint32_t lid = __builtin_njvm_local_id_x();
  if (gid >= n) return;
  tile[lid] = x[gid];
  __builtin_njvm_workgroup_barrier();
  y[gid] = a * tile[lid] + y[gid];
}

int main(void) {
  float x[256], y[256];
  /* Auto H2D/D2H for host arrays/pointers, or explicit njvm_gpu_buf_t via NJVM_GPU_BUF() */
  return njvm_gpu_dispatch(
      saxpy, 4, 1, 1,
      NJVM_GPU_VAL(2.5f), NJVM_GPU_IN(x), NJVM_GPU_INOUT(y), NJVM_GPU_VAL(256u));
}
```

```bash
# Single-file CPU+GPU native AOT executable (default-links libnjvm_gpu_rt.a)
wcc/wcc --target=native -O2 saxpy.c -o saxpy
./saxpy

# Standalone shader IR -> Vulkan SPIR-V / native Metal MSL
wcc/wcc --target=gpu64 kernel.c -o kernel.nir
njvm --target spirv kernel.nir kernel.spv    # Vulkan 1.2+ SPIR-V 1.5
njvm --target metal kernel.nir kernel.metal  # Native macOS Metal MSL 3.x
```

### GPU Benchmark (1024 × 1024 `f32` GEMM, `njvm-gpu-lower` Pipeline)

Measured on **NVIDIA RTX 3080** (Vulkan 1.4.303, warmup=2, iters=5, median; `max_err=0.000006` vs CPU reference; CPU `clang -O3` 1T baseline: i5-12600KF **3,662.20 ms**, Apple M4 CPU **806.31 ms**):

| Kernel / Frontend | Compile (`.c` → `.nir` → `.spv`) | RTX 3080 Pure Kernel | vs Native SPIR-V (5.22 ms) | Speedup vs i5 / M4 CPU |
| :--- | ---: | ---: | ---: | ---: |
| **WCC C11 `gemm_naive`** (structured CFG) | **5.2 ms** (3.0 ms + 2.1 ms) | **5.66 ms** (min 4.76–5.40 ms) | **1.08×** | **647×** / **142×** |
| **WCC C11 `gemm_tiled`** (16×16 `njvm_shared`) | **13.7 ms** (7.8 ms + 5.9 ms) | **10.85 ms** (min 10.09 ms) | 2.14× (switch fallback) | **337×** / **74×** |
| **`cg_njvm` Rust `gemm_naive` / `gemm_tiled`** | ~27 ms | **5.44 ms** / **4.84 ms** | **1.04×** / **0.95×** | **673×–757×** / **148×–167×** |

### Toolchain Footprint & Setup Comparison

| Toolchain | Install Size | Setup Friction | GPU Targets | C / Kernel Capabilities |
| :--- | :--- | :--- | :--- | :--- |
| **WCC + NJVM** | **~3.0 MB** (`wcc` 1.89 MB + `njvm` 0.98 MB + runner 52–179 KB, stripped) | **Zero GPU SDK install** — single binary + OS `vulkan-1.dll` / `Metal.framework` | Vulkan 1.2+ (Win/Linux) + Native Metal 3.x (macOS) | Standard C11: 64-bit pointers, `goto`/irreducible CFG, recursion, function pointers |
| **CUDA Toolkit** | ~3 – 5 GB | Heavy installer, driver/toolkit lock | NVIDIA only (no macOS) | CUDA C++ |
| **ROCm / HIP** | ~10 – 20 GB | Linux kernel driver + ROCm stack | AMD (no macOS) | HIP C++ |
| **OpenCL** | ~100 MB – 1 GB | Vendor ICD + SDK; deprecated on macOS | Cross-vendor (legacy) | C99 subset (no recursion / fn-pointers) |
| **CubeCL** | ~50 – 200+ Cargo crates + runtime SDKs | Depends on `wgpu` / CUDA / ROCm | Vulkan / Metal (via wgpu) / CUDA / HIP | Rust proc-macro DSL |

## Self-hosting

`wcc` compiles its own translation units and embedded libc into a single NJVM module (274 files) and reproduces byte-identical modules across generations when executed on WNJR (`wcc/test/bootstrap.sh`, `wcc/test/bootstrap-emit.sh`).

## Validation

```bash
make -C wcc
make -C wcc test
make -C wcc check-native
cargo test --workspace
```

A suite whose prerequisite is absent prints `NOT RUN: <reason>` and exits with status 77.

| Suites in `wcc/test` | Prerequisite |
| --- | --- |
| `test.sh`, `dump-test.sh`, `chibicc-test.sh`, `bootstrap-emit.sh` | `git clone https://github.com/rui314/chibicc.git vendor/chibicc` |
| `e2e.sh`, `init-large.sh`, `libc-io.sh`, `gc/run.sh`, `pthread/run.sh`, `chibicc-test.sh --target=wasm`, `bootstrap.sh`, `bootstrap-emit.sh`, `self-compile.sh --run` | Node.js 26, and `njvm`, built from the revision in `Cargo.lock` unless `NJVM` names one |
| `cache-wasi.sh` | `wasmtime` and `WCC_WASM=<wcc.wasm>` |

## License

Apache-2.0 (see [LICENSE](LICENSE)). The C frontend incorporates code from [chibicc](https://github.com/rui314/chibicc) (MIT).
