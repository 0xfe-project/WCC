#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

. "$(dirname "$0")/prerequisites.sh"

build_wcc
require_njvm_runner

command -v cargo >/dev/null || { echo "FAIL: cargo is required for wasmparser/naga/lavapipe verification" >&2; exit 1; }

cargo build -q --locked --manifest-path "$root/Cargo.toml" --target-dir "$root/target" \
  -p wcc-aot --example wasm_wgsl_verify || {
  echo "FAIL: cannot build wasm_wgsl_verify" >&2
  exit 1
}
VERIFY="$root/target/debug/examples/wasm_wgsl_verify"

if [ -z "${NJVM_GPU_WEB_MJS:-}" ]; then
  NJVM_GPU_WEB_MJS="$(node -e '
    const { execFileSync } = require("node:child_process");
    const path = require("node:path");
    const fs = require("node:fs");
    const raw = execFileSync("cargo", [
      "metadata", "--manifest-path", process.argv[1], "--format-version", "1", "--locked"
    ], { encoding: "utf8", maxBuffer: 64 * 1024 * 1024 });
    const meta = JSON.parse(raw);
    const pkg = meta.packages.find((p) => p.name === "njvm-gpu-rt");
    if (!pkg) process.exit(1);
    const mjs = path.join(path.dirname(pkg.manifest_path), "web", "njvm_gpu_web.mjs");
    if (!fs.existsSync(mjs)) process.exit(2);
    process.stdout.write(mjs);
  ' "$root/Cargo.toml")"
fi
[ -f "$NJVM_GPU_WEB_MJS" ] || { echo "FAIL: njvm_gpu_web.mjs not found at $NJVM_GPU_WEB_MJS" >&2; exit 1; }

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# ---------------------------------------------------------------------------
# Case 1: Single-file vector add (NJVM_KERNEL + NJVM_GPU_DESC + auto & explicit
#         njvm_gpu_buf_t alloc -> upload -> dispatch -> download -> free)
# ---------------------------------------------------------------------------
cat > "$TMP/vec_add.c" <<'EOF'
#include <njvm_gpu.h>
#include <stdint.h>
#include <stdio.h>

NJVM_KERNEL(64, 1, 1)
void vec_add(const float *a, const float *b, float *out, uint32_t n) {
  uint32_t gid = __builtin_njvm_global_id_x();
  if (gid >= n)
    return;
  out[gid] = a[gid] + b[gid];
}

int main(void) {
  if (!njvm_gpu_available()) {
    fprintf(stderr, "vec_add: gpu unavailable\n");
    return 2;
  }

  const njvm_gpu_desc_t *desc = NJVM_GPU_DESC(vec_add);
  if (desc->magic != NJVM_GPU_DESC_MAGIC ||
      desc->format != NJVM_GPU_FORMAT_WGSL ||
      desc->blob_offset != 40 ||
      desc->wg_x != 64u || desc->wg_y != 1u || desc->wg_z != 1u ||
      desc->param_size != 28u) {
    fprintf(stderr,
            "vec_add: bad desc magic=0x%x fmt=%u off=%lld wg=(%u,%u,%u) ps=%u\n",
            desc->magic, desc->format, (long long)desc->blob_offset,
            desc->wg_x, desc->wg_y, desc->wg_z, desc->param_size);
    return 3;
  }

  enum { N = 256 };
  const uint32_t gx = (N + 63u) / 64u;
  float a[N], b[N], out[N];
  for (uint32_t i = 0; i < N; i++) {
    a[i] = (float)(i + 1u) * 0.5f;
    b[i] = (float)(N - i) * 0.25f;
    out[i] = -1.0f;
  }

  /* 1a. Variadic njvm_gpu_dispatch macro (auto alloc -> upload -> dispatch -> download -> free) */
  int32_t rc = njvm_gpu_dispatch(
      vec_add, gx, 1u, 1u,
      NJVM_GPU_IN(a), NJVM_GPU_IN(b), NJVM_GPU_OUT(out), NJVM_GPU_VAL((uint32_t)N));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "vec_add: auto dispatch failed: %d\n", rc);
    return 10;
  }
  for (uint32_t i = 0; i < N; i++) {
    float want = a[i] + b[i];
    if (out[i] != want) {
      fprintf(stderr, "vec_add auto mismatch at %u: got=%f want=%f\n", i, out[i], want);
      return 11;
    }
  }

  /* 1b. Explicit njvm_gpu_buf_t lifecycle (alloc -> upload -> dispatch -> download -> free) */
  uint64_t bytes = (uint64_t)N * sizeof(float);
  njvm_gpu_buf_t ba = {0}, bb = {0}, bout = {0};
  if (njvm_gpu_buf_alloc(bytes, &ba) != NJVM_GPU_OK ||
      njvm_gpu_buf_alloc(bytes, &bb) != NJVM_GPU_OK ||
      njvm_gpu_buf_alloc(bytes, &bout) != NJVM_GPU_OK) {
    fprintf(stderr, "vec_add: buf_alloc failed\n");
    return 20;
  }
  for (uint32_t i = 0; i < N; i++) {
    a[i] = (float)(i * 3u);
    b[i] = (float)(i + 7u);
    out[i] = 0.0f;
  }
  if (njvm_gpu_buf_upload(&ba, a, bytes, 0u) != NJVM_GPU_OK ||
      njvm_gpu_buf_upload(&bb, b, bytes, 0u) != NJVM_GPU_OK) {
    fprintf(stderr, "vec_add: buf_upload failed\n");
    return 21;
  }
  rc = njvm_gpu_dispatch(
      vec_add, gx, 1u, 1u,
      NJVM_GPU_BUF(ba), NJVM_GPU_BUF(&bb), NJVM_GPU_BUF(bout), NJVM_GPU_VAL((uint32_t)N));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "vec_add: explicit dispatch failed: %d\n", rc);
    return 22;
  }
  if (njvm_gpu_buf_download(&bout, out, bytes, 0u) != NJVM_GPU_OK) {
    fprintf(stderr, "vec_add: buf_download failed\n");
    return 23;
  }
  njvm_gpu_buf_free(&ba);
  njvm_gpu_buf_free(&bb);
  njvm_gpu_buf_free(&bout);

  for (uint32_t i = 0; i < N; i++) {
    float want = a[i] + b[i];
    if (out[i] != want) {
      fprintf(stderr, "vec_add explicit mismatch at %u: got=%f want=%f\n", i, out[i], want);
      return 24;
    }
  }
  return 0;
}
EOF

# ---------------------------------------------------------------------------
# Case 2: Single-file NJVM_SHARED + workgroup barrier tree reduction + builtins
# ---------------------------------------------------------------------------
cat > "$TMP/shared_reduce.c" <<'EOF'
#include <njvm_gpu.h>
#include <stdint.h>
#include <stdio.h>

NJVM_SHARED
float s_tile[64];

NJVM_KERNEL(64, 1, 1)
void wg_reduce(const float *in, float *block_sums, uint32_t n) {
  uint32_t gid = __builtin_njvm_global_id_x();
  uint32_t lid = __builtin_njvm_local_id_x();
  uint32_t wid = __builtin_njvm_workgroup_id_x();
  uint32_t wgs = __builtin_njvm_workgroup_size_x();
  uint32_t nwg = __builtin_njvm_num_workgroups_x();

  s_tile[lid] = (gid < n) ? in[gid] : 0.0f;
  __builtin_njvm_workgroup_barrier();

  for (uint32_t stride = 32u; stride > 0u; stride >>= 1u) {
    if (lid < stride)
      s_tile[lid] = s_tile[lid] + s_tile[lid + stride];
    __builtin_njvm_workgroup_barrier();
  }

  if (lid == 0u)
    block_sums[wid] = s_tile[0] + (float)(wgs * 100u + nwg);
}

int main(void) {
  enum { N = 256, NWG = 4 };
  float in[N], block_sums[NWG];
  for (uint32_t i = 0; i < N; i++)
    in[i] = (float)(i + 1u);
  for (uint32_t w = 0; w < NWG; w++)
    block_sums[w] = -1.0f;

  int32_t rc = njvm_gpu_dispatch(
      wg_reduce, NWG, 1u, 1u,
      NJVM_GPU_IN(in), NJVM_GPU_OUT(block_sums), NJVM_GPU_VAL((uint32_t)N));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "shared_reduce: dispatch failed: %d\n", rc);
    return 10;
  }

  for (uint32_t w = 0; w < NWG; w++) {
    float sum = 0.0f;
    for (uint32_t j = 0; j < 64u; j++)
      sum += in[w * 64u + j];
    float want = sum + (float)(64u * 100u + NWG);
    if (block_sums[w] != want) {
      fprintf(stderr, "shared_reduce mismatch wg=%u: got=%f want=%f\n", w, block_sums[w], want);
      return 11;
    }
  }
  return 0;
}
EOF

# ---------------------------------------------------------------------------
# Case 3: Single-file 32-bit global atomic accumulation
# ---------------------------------------------------------------------------
cat > "$TMP/atomic_acc.c" <<'EOF'
#include <njvm_gpu.h>
#include <stdint.h>
#include <stdio.h>

NJVM_KERNEL(64, 1, 1)
void atomic_acc(const uint32_t *vals, uint32_t *acc, uint32_t n) {
  uint32_t gid = __builtin_njvm_global_id_x();
  if (gid >= n)
    return;
  __atomic_fetch_add(&acc[0], vals[gid], __ATOMIC_RELAXED);
  __atomic_fetch_add(&acc[1], 1u, __ATOMIC_RELAXED);
}

int main(void) {
  enum { N = 256 };
  uint32_t vals[N];
  uint32_t acc[2] = { 0u, 0u };
  uint32_t want_sum = 0u;
  for (uint32_t i = 0; i < N; i++) {
    vals[i] = i + 1u;
    want_sum += vals[i];
  }

  int32_t rc = njvm_gpu_dispatch(
      atomic_acc, 4u, 1u, 1u,
      NJVM_GPU_IN(vals), NJVM_GPU_INOUT(acc), NJVM_GPU_VAL((uint32_t)N));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "atomic_acc: dispatch failed: %d\n", rc);
    return 10;
  }
  if (acc[0] != want_sum || acc[1] != (uint32_t)N) {
    fprintf(stderr, "atomic_acc mismatch: sum=%u (want %u) cnt=%u (want %u)\n",
            acc[0], want_sum, acc[1], (uint32_t)N);
    return 11;
  }
  return 0;
}
EOF

# ---------------------------------------------------------------------------
# Case 4: Pure CPU control (includes <njvm_gpu.h> but defines/dispatches no
#         kernels -> must emit 0 GPU imports and 0 GPU descriptor segments)
# ---------------------------------------------------------------------------
cat > "$TMP/pure_cpu.c" <<'EOF'
#include <njvm_gpu.h>
#include <stdint.h>

static uint32_t fib(uint32_t n) {
  return n <= 1u ? n : fib(n - 1u) + fib(n - 2u);
}

int main(void) {
  uint32_t sum = 0u;
  for (uint32_t i = 1u; i <= 100u; i++)
    sum += i;
  if (sum != 5050u || fib(10u) != 55u)
    return 1;
  return 0;
}
EOF

# ---------------------------------------------------------------------------
# Step 1 & 2: Compile every case via wcc --target wasm32 -> njvm --target wasm
#             and run wasmparser + descriptor + naga + spirv-val audits.
# ---------------------------------------------------------------------------
for name in vec_add shared_reduce atomic_acc; do
  "$wcc" --target wasm32 "$TMP/$name.c" -o "$TMP/$name.nir"
  "$NJVM" --target wasm "$TMP/$name.nir" "$TMP/$name.wasm"
  "$VERIFY" validate-wasm "$TMP/$name.wasm" --expect-gpu 1 --dump-wgsl-dir "$TMP/wgsl_$name"
done

"$wcc" --target wasm32 "$TMP/pure_cpu.c" -o "$TMP/pure_cpu.nir"
"$NJVM" --target wasm "$TMP/pure_cpu.nir" "$TMP/pure_cpu.wasm"
"$VERIFY" validate-wasm "$TMP/pure_cpu.wasm" --expect-gpu 0

# ---------------------------------------------------------------------------
# Step 3: Node host runner using njvm-gpu-rt/web/njvm_gpu_web.mjs + real
#         Mesa lavapipe compute dispatch via wasm_wgsl_verify dispatch-wgsl.
# ---------------------------------------------------------------------------
cat > "$TMP/run_e2e.mjs" <<'EOF'
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { WASI } from 'node:wasi';

const [webMjsPath, verifyBin, workDir, runLavapipeFlag] = process.argv.slice(2);
const runLavapipe = runLavapipeFlag === '1';

const {
  createNjvmGpuRuntime,
  createNjvmGpuImports,
  NJVM_GPU_DESC_MAGIC,
  NJVM_GPU_FORMAT_WGSL,
} = await import(pathToFileURL(webMjsPath).href);

function align4(n) {
  return (n + 3) & ~3;
}

class LavapipeGpuBuffer {
  constructor(size, usage) {
    this.size = size;
    this.usage = usage;
    this.store = new Uint8Array(size);
    this.destroyed = false;
  }
  destroy() {
    this.destroyed = true;
  }
}

class LavapipeWebGpuDevice {
  constructor(log, getRequiredBytes) {
    this.log = log;
    this.getRequiredBytes = getRequiredBytes;
    const self = this;
    this.queue = {
      writeBuffer(buffer, offset, data) {
        const src = data instanceof Uint8Array ? data : new Uint8Array(data);
        assert.equal(offset % 4, 0, 'WebGPU writeBuffer offset must be 4-byte aligned');
        assert.equal(src.byteLength % 4, 0, 'WebGPU writeBuffer size must be 4-byte aligned');
        buffer.store.set(src, offset);
        self.log.uploads.push({ offset, bytes: src.byteLength });
      },
      submit(commandBuffers) {
        for (const cmd of commandBuffers) cmd._run();
      },
      async onSubmittedWorkDone() {},
    };
  }

  createBuffer({ size, usage }) {
    return new LavapipeGpuBuffer(size, usage);
  }

  createShaderModule({ code }) {
    this.log.shaders.push(code);
    return { code };
  }

  createBindGroupLayout(desc) {
    this.log.bindGroupLayouts.push(desc);
    return { entries: desc.entries };
  }

  createPipelineLayout(desc) {
    return { bindGroupLayouts: desc.bindGroupLayouts };
  }

  createComputePipeline({ layout, compute }) {
    return { layout, module: compute.module, entryPoint: compute.entryPoint };
  }

  createBindGroup({ layout, entries }) {
    const map = new Map();
    for (const e of entries) map.set(e.binding, e.resource.buffer);
    return { layout, map };
  }

  createCommandEncoder() {
    const ops = [];
    const self = this;
    return {
      copyBufferToBuffer(src, srcOffset, dst, dstOffset, size) {
        ops.push(() => {
          dst.store.set(src.store.subarray(srcOffset, srcOffset + size), dstOffset);
        });
      },
      beginComputePass() {
        let pipeline = null;
        let bindGroup = null;
        return {
          setPipeline(p) {
            pipeline = p;
          },
          setBindGroup(_idx, bg) {
            bindGroup = bg;
          },
          dispatchWorkgroups(gx, gy, gz) {
            const p = pipeline;
            const bg = bindGroup;
            ops.push(() => {
              const heapBuf = bg.map.get(0);
              const paramsBuf = bg.map.get(1);
              const activeHeap = Math.min(
                heapBuf.size,
                Math.max(4096, align4(self.getRequiredBytes() + 256)),
              );
              const scratch = mkdtempSync(path.join(tmpdir(), 'wcc-lvp-'));
              try {
                const wgslFile = path.join(scratch, 'shader.wgsl');
                const heapFile = path.join(scratch, 'heap.bin');
                const paramsFile = path.join(scratch, 'params.bin');
                writeFileSync(wgslFile, p.module.code, 'utf8');
                writeFileSync(heapFile, heapBuf.store.subarray(0, activeHeap));
                writeFileSync(paramsFile, paramsBuf.store);
                execFileSync(
                  verifyBin,
                  [
                    'dispatch-wgsl',
                    wgslFile,
                    p.entryPoint,
                    String(gx),
                    String(gy),
                    String(gz),
                    heapFile,
                    paramsFile,
                  ],
                  { stdio: ['ignore', 'pipe', 'inherit'] },
                );
                const updated = readFileSync(heapFile);
                assert.equal(updated.byteLength, activeHeap);
                heapBuf.store.set(updated, 0);
              } finally {
                rmSync(scratch, { recursive: true, force: true });
              }
              self.log.dispatches.push({
                entryPoint: p.entryPoint,
                gx,
                gy,
                gz,
                paramsBytes: Uint8Array.from(paramsBuf.store),
                wgslBytes: p.module.code.length,
              });
            });
          },
          end() {},
        };
      },
      finish() {
        return {
          _run() {
            for (const op of ops) op();
          },
        };
      },
    };
  }
}

function runPureCpuCase(wasmPath) {
  const mod = new WebAssembly.Module(readFileSync(wasmPath));
  const gpuImports = WebAssembly.Module.imports(mod).filter((i) => i.name.startsWith('njvm_gpu_'));
  assert.equal(gpuImports.length, 0, 'pure_cpu.wasm must have 0 GPU imports');

  const wasi = new WASI({ version: 'preview1', args: ['pure_cpu'], returnOnExit: true });
  const inst = new WebAssembly.Instance(mod, {
    wasi_snapshot_preview1: wasi.wasiImport,
  });
  const rc = wasi.start(inst);
  assert.equal(rc, 0, 'pure_cpu main() must exit 0, got ' + rc);
  console.log('node E2E OK (pure_cpu): rc=0, gpu_imports=0');
}

async function runHeteroCase(spec) {
  const wasmPath = path.join(workDir, spec.name + '.wasm');
  const mod = new WebAssembly.Module(readFileSync(wasmPath));
  const gpuImports = WebAssembly.Module.imports(mod).filter(
    (i) => i.module === 'env' && i.name.startsWith('njvm_gpu_'),
  );
  assert.ok(gpuImports.length >= 4, spec.name + ': expected env.njvm_gpu_* imports');

  const log = {
    allocs: 0,
    frees: 0,
    uploads: [],
    downloads: 0,
    shaders: [],
    bindGroupLayouts: [],
    dispatches: [],
    descs: [],
  };

  let rt = null;
  const device = new LavapipeWebGpuDevice(log, () => (rt ? rt.allocator.required : 4096));
  rt = createNjvmGpuRuntime({
    backend: {
      async requestDevice() {
        return device;
      },
    },
    syncDownload(handle, byteLen, srcOffset, dstBytes) {
      const info = rt.buffers.get(handle);
      assert.ok(info, 'syncDownload unknown handle ' + handle);
      dstBytes.set(rt.heapBuffer.store.subarray(info.offset + srcOffset, info.offset + srcOffset + byteLen));
      log.downloads++;
    },
  });
  await rt.init();

  const origAlloc = rt.allocBuf.bind(rt);
  rt.allocBuf = (size) => {
    log.allocs++;
    return origAlloc(size);
  };
  const origFree = rt.freeBuf.bind(rt);
  rt.freeBuf = (handle) => {
    log.frees++;
    return origFree(handle);
  };
  const origDispatch = rt.dispatch.bind(rt);
  rt.dispatch = (descPtr, gx, gy, gz, paramsPtr, paramsLen) => {
    const desc = rt.readDesc(descPtr);
    const view = new DataView(rt.memory.buffer);
    const magic = view.getUint32((descPtr >>> 0) + 0, true);
    const format = view.getUint32((descPtr >>> 0) + 4, true);
    const blobOffset = Number(view.getBigInt64((descPtr >>> 0) + 16, true));
    assert.equal(magic, NJVM_GPU_DESC_MAGIC, spec.name + ': desc magic');
    assert.equal(format, NJVM_GPU_FORMAT_WGSL, spec.name + ': desc format');
    assert.equal(blobOffset, 40, spec.name + ': desc blob_offset');
    assert.deepEqual([desc.wgX, desc.wgY, desc.wgZ], spec.wg, spec.name + ': desc workgroup_size');
    assert.equal(desc.paramSize, spec.paramSize, spec.name + ': desc param_size');
    assert.equal(Number(paramsLen), spec.paramsLen, spec.name + ': dispatch params_len');
    log.descs.push({ descPtr: descPtr >>> 0, ...desc });
    return origDispatch(descPtr, gx, gy, gz, paramsPtr, paramsLen);
  };

  const wasi = new WASI({ version: 'preview1', args: [spec.name], returnOnExit: true });
  const gpuImportObj = createNjvmGpuImports(rt);
  const inst = new WebAssembly.Instance(mod, {
    wasi_snapshot_preview1: wasi.wasiImport,
    env: gpuImportObj.env,
  });
  rt.attachMemory(inst.exports.memory);

  const rc = wasi.start(inst);
  assert.equal(rc, 0, spec.name + ': main() returned ' + rc + ' (expected 0)');

  assert.equal(log.dispatches.length, spec.expectedDispatches, spec.name + ': dispatch count');
  assert.equal(log.allocs, spec.expectedAllocs, spec.name + ': alloc count');
  assert.equal(log.frees, spec.expectedAllocs, spec.name + ': every buffer must be freed');
  assert.equal(rt.buffers.size, 0, spec.name + ': no leaked GPU buffers');
  assert.ok(log.downloads >= spec.expectedDownloads, spec.name + ': download count');
  assert.equal(log.shaders.length, 1, spec.name + ': pipeline cache compiles shader once');

  for (const d of log.dispatches) {
    assert.equal(d.entryPoint, spec.entryPoint, spec.name + ': entry point name');
    assert.deepEqual([d.gx, d.gy, d.gz], spec.grid, spec.name + ': grid dims');
    const pv = new DataView(d.paramsBytes.buffer, d.paramsBytes.byteOffset, d.paramsBytes.byteLength);
    const nArg = pv.getUint32(spec.nParamOffset, true);
    assert.equal(nArg, spec.nVal, spec.name + ': trailing N scalar in params byte stream');
    for (const off of spec.ptrParamOffsets) {
      const devAddr = pv.getBigUint64(off, true);
      assert.ok(devAddr >= 8n, spec.name + ': device_addr at param+' + off + ' must be >= 8');
      assert.equal(devAddr % 8n, 0n, spec.name + ': device_addr must be 8-byte aligned');
    }
  }

  rt.shutdown();
  console.log(
    'node + lavapipe E2E OK (' + spec.name + '): rc=0, dispatches=' + log.dispatches.length +
    ', allocs/frees=' + log.allocs + '/' + log.frees +
    ', downloads=' + log.downloads + ', wg=(' + spec.wg.join(',') + '), max_err=0',
  );
}

runPureCpuCase(path.join(workDir, 'pure_cpu.wasm'));

if (runLavapipe) {
  await runHeteroCase({
    name: 'vec_add',
    entryPoint: 'vec_add',
    wg: [64, 1, 1],
    grid: [4, 1, 1],
    paramSize: 28,
    paramsLen: 32,
    ptrParamOffsets: [0, 8, 16],
    nParamOffset: 24,
    nVal: 256,
    expectedDispatches: 2,
    expectedAllocs: 6,
    expectedDownloads: 2,
  });
  await runHeteroCase({
    name: 'shared_reduce',
    entryPoint: 'wg_reduce',
    wg: [64, 1, 1],
    grid: [4, 1, 1],
    paramSize: 20,
    paramsLen: 24,
    ptrParamOffsets: [0, 8],
    nParamOffset: 16,
    nVal: 256,
    expectedDispatches: 1,
    expectedAllocs: 2,
    expectedDownloads: 1,
  });
  await runHeteroCase({
    name: 'atomic_acc',
    entryPoint: 'atomic_acc',
    wg: [64, 1, 1],
    grid: [4, 1, 1],
    paramSize: 20,
    paramsLen: 24,
    ptrParamOffsets: [0, 8],
    nParamOffset: 16,
    nVal: 256,
    expectedDispatches: 1,
    expectedAllocs: 2,
    expectedDownloads: 1,
  });
}
EOF

vulkan_rc=0
"$VERIFY" check-vulkan >/dev/null || vulkan_rc=$?
if [ "$vulkan_rc" -eq 0 ]; then
  NODE_NO_WARNINGS=1 node "$TMP/run_e2e.mjs" "$NJVM_GPU_WEB_MJS" "$VERIFY" "$TMP" 1
elif [ "$vulkan_rc" -eq 77 ]; then
  NODE_NO_WARNINGS=1 node "$TMP/run_e2e.mjs" "$NJVM_GPU_WEB_MJS" "$VERIFY" "$TMP" 0
  echo "gpu-wasm-wgsl-e2e.sh: skipped lavapipe execution (no Vulkan compute device; wasmparser + naga + pure-cpu passed)"
  exit 0
else
  exit "$vulkan_rc"
fi

echo "gpu-wasm-wgsl-e2e.sh: PASS"
