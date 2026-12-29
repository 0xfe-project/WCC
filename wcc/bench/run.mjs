// Compares the same C program built with clang -O1 vs wcc --target=native (AOT O2)
// and optionally njvm-jit (when NJVM_JIT env var is set).
// Reports process wall clock and verifies checksums match before trusting any time.
//
// Usage: node run.mjs [--runs N] [--only name,name] [--out FILE]
import { spawnSync } from "node:child_process";
import { mkdirSync, writeFileSync, existsSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { performance } from "node:perf_hooks";
import { cpus, totalmem, platform, release, arch } from "node:os";

const here = dirname(fileURLToPath(import.meta.url));
const root = join(here, "..", "..");
const work = join(here, ".work");

const args = process.argv.slice(2);
const opt = (name, fallback) => {
  const i = args.indexOf(name);
  return i >= 0 ? args[i + 1] : fallback;
};
const runs = Number(opt("--runs", "5"));
const only = opt("--only", "");
const outPath = opt("--out", join(here, "RESULTS.md"));
const benches = (only ? only.split(",") : ["startup", "matmul", "pi", "mergesort", "nqueens"]).filter(Boolean);

mkdirSync(work, { recursive: true });

function sh(cmd, cmdArgs, env) {
  const r = spawnSync(cmd, cmdArgs, { cwd: root, encoding: "utf8", env: { ...process.env, ...env } });
  if (r.status !== 0)
    throw new Error(cmd + " " + cmdArgs.join(" ") + " failed (status " + r.status + "):\n" + (r.stderr || r.stdout));
  return r;
}

function build() {
  sh("make", ["-C", "wcc", "native"]);
}

function time(cmd, cmdArgs, env) {
  const samples = [];
  let out = "";
  for (let i = 0; i < 3; i++)
    spawnSync(cmd, cmdArgs, { cwd: root, encoding: "utf8", env: { ...process.env, ...env } });
  for (let i = 0; i < runs; i++) {
    const t0 = performance.now();
    const r = spawnSync(cmd, cmdArgs, { cwd: root, encoding: "utf8", env: { ...process.env, ...env } });
    const dt = performance.now() - t0;
    if (r.status !== 0)
      throw new Error(cmd + " " + cmdArgs.join(" ") + " on run " + (i + 1) + " exited " + r.status + ":\n" + (r.stderr || ""));
    out = r.stdout;
    samples.push(dt);
  }
  const sorted = [...samples].sort((a, b) => a - b);
  const median = sorted.length % 2 ? sorted[(sorted.length - 1) / 2] : (sorted[sorted.length / 2 - 1] + sorted[sorted.length / 2]) / 2;
  return { min: sorted[0], median, samples, out };
}

function checksum(out, what) {
  const m = out.match(/checksum (-?\d+)/);
  if (!m)
    throw new Error(what + " printed no checksum, it printed: " + JSON.stringify(out.slice(0, 200)));
  return m[1];
}

const wcc = join(root, "wcc", "wcc");
const njvmJit = process.env.NJVM_JIT && existsSync(process.env.NJVM_JIT) ? process.env.NJVM_JIT : null;
const cc = ["clang", "-O1"];

build();

const rows = [];
for (const name of benches) {
  const src = join(here, name + ".c");
  if (!existsSync(src))
    throw new Error("no such benchmark: " + name);

  const nativeBin = join(work, name + ".native");
  const aotBin = join(work, name + ".aot2");

  let t0 = performance.now();
  sh(cc[0], [...cc.slice(1), "-o", nativeBin, src]);
  const nativeBuildMs = performance.now() - t0;

  t0 = performance.now();
  sh(wcc, ["--target=native", src, "-o", aotBin], { NJVM_OPT_LEVEL: "2" });
  const aotBuildMs = performance.now() - t0;

  const native = time(nativeBin, []);
  const aot = time(aotBin, []);

  const nSum = checksum(native.out, name + " native");
  const aSum = checksum(aot.out, name + " wcc-aot-O2");
  if (nSum !== aSum)
    throw new Error(name + ": checksum mismatch, clang -O1 says " + nSum + " and wcc AOT O2 says " + aSum);

  let jit = null;
  let jitBuildMs = null;
  if (njvmJit) {
    const mod = join(work, name + ".nir");
    t0 = performance.now();
    sh(wcc, ["--target=native", "--emit-njvm", src, "-o", mod]);
    jitBuildMs = performance.now() - t0;
    jit = time(njvmJit, [mod], { NJVM_OPT_LEVEL: "2" });
    const jSum = checksum(jit.out, name + " njvm-jit-O2");
    if (jSum !== nSum)
      throw new Error(name + ": checksum mismatch, clang -O1 says " + nSum + " and njvm-jit O2 says " + jSum);
  }

  rows.push({ name, checksum: nSum, native, aot, jit, nativeBuildMs, aotBuildMs, jitBuildMs });
  const jitStr = jit ? "   jit " + jit.min.toFixed(1).padStart(8) + " ms" : "";
  console.log(name.padEnd(10) + " checksum " + nSum.padStart(20) + "  clang -O1 " + native.min.toFixed(1).padStart(8) + " ms   wcc AOT O2 " + aot.min.toFixed(1).padStart(8) + " ms" + jitStr);
}

const base = rows.find((r) => r.name === "startup");
const fmt = (v, d = 1) => v.toFixed(d);
const out = [];
out.push("# wcc native AOT (-O2) vs clang -O1");
out.push("");
out.push("Machine: " + (cpus()[0]?.model?.trim() ?? "unknown") + ", " + arch() + ", " + platform() + " " + release() + ", " + (totalmem() / 2 ** 30).toFixed(0) + " GiB. " + runs + " runs each after 3 warm-up runs, " + new Date().toISOString().slice(0, 16).replace("T", " ") + " UTC.");
out.push("");
out.push("## Wall clock per process (ms)");
out.push("");
if (njvmJit) {
  out.push("| benchmark | checksum | clang -O1 ms | wcc AOT O2 ms | AOT / clang | njvm-jit O2 ms | JIT / clang |");
  out.push("|---|---|---:|---:|---:|---:|---:|");
  for (const r of rows)
    out.push("| " + r.name + " | " + r.checksum + " | " + fmt(r.native.min) + " | " + fmt(r.aot.min) + " | " + (r.aot.min / r.native.min).toFixed(2) + "x | " + fmt(r.jit.min) + " | " + (r.jit.min / r.native.min).toFixed(2) + "x |");
} else {
  out.push("| benchmark | checksum | clang -O1 ms | wcc AOT O2 ms | AOT / clang |");
  out.push("|---|---|---:|---:|---:|");
  for (const r of rows)
    out.push("| " + r.name + " | " + r.checksum + " | " + fmt(r.native.min) + " | " + fmt(r.aot.min) + " | " + (r.aot.min / r.native.min).toFixed(2) + "x |");
}
out.push("");
if (base) {
  out.push("## Work only (total minus startup, ms)");
  out.push("");
  out.push("| benchmark | clang -O1 work ms | wcc AOT O2 work ms | AOT / clang |");
  out.push("|---|---:|---:|---:|");
  for (const r of rows) {
    if (r.name === "startup") continue;
    const nw = Math.max(0, r.native.min - base.native.min);
    const aw = Math.max(0, r.aot.min - base.aot.min);
    out.push("| " + r.name + " | " + fmt(nw) + " | " + fmt(aw) + " | " + (nw > 0 ? (aw / nw).toFixed(2) + "x" : "-") + " |");
  }
  out.push("");
}
out.push("## Compile time (ms)");
out.push("");
out.push("| benchmark | clang -O1 ms | wcc AOT O2 ms |");
out.push("|---|---:|---:|");
for (const r of rows)
  out.push("| " + r.name + " | " + fmt(r.nativeBuildMs) + " | " + fmt(r.aotBuildMs) + " |");
out.push("");

writeFileSync(outPath, out.join("\n") + "\n");
console.log("\nwrote " + outPath);
