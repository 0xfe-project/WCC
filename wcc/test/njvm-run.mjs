import { spawnSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, writeSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { WASI } from "node:wasi";
import { Worker, isMainThread, workerData } from "node:worker_threads";

const usage = "usage: njvm-run.mjs <module.nir> [--guest-arg <word>]... (--batch <calls> | <export> [<int>...])";

const SHARED_MEMORY_PAGES = 256;
const WASI_SUCCESS = 0;
const WASI_CHARACTER_DEVICE = 2;
const FDSTAT_RIGHTS_OFFSET = 8;
const FD_SEEK_AND_TELL = (1n << 2n) | (1n << 5n);

function parseCommandLine([module, ...words]) {
  const guestArgs = [];
  let batch;
  while (words[0]?.startsWith("--")) {
    const [option, value] = words.splice(0, 2);
    if (option === "--guest-arg") guestArgs.push(value);
    else if (option === "--batch") batch = value;
    else throw new Error(usage);
  }
  if (!module || (batch === undefined) === (words.length === 0)) throw new Error(usage);
  const calls = batch === undefined
    ? [words]
    : readFileSync(batch, "utf8").split("\n").map((line) => line.trim())
        .filter((line) => line && !line.startsWith("#")).map((line) => line.split(/\s+/));
  return { module, args: guestArgs.length ? guestArgs : [module], calls, labelled: batch !== undefined };
}

function lowerToWasm(module) {
  const scratch = mkdtempSync(join(tmpdir(), "njvm-run-"));
  try {
    const wasm = join(scratch, "module.wasm");
    const { status, error } = spawnSync(process.env.NJVM, ["--target", "wasm", module, wasm], { stdio: "inherit" });
    if (error) throw error;
    if (status !== 0) process.exitCode = 1;
    else return new WebAssembly.Module(readFileSync(wasm));
  } finally {
    rmSync(scratch, { recursive: true });
  }
}

function instantiate({ module, args, sharedMemory, threadCount }) {
  const wasi = new WASI({ version: "preview1", args, preopens: { "/": process.cwd() } });
  const { wasi_snapshot_preview1: host } = wasi.getImportObject();
  let memory = sharedMemory;
  const fd_fdstat_get = (fd, stat) => {
    const errno = host.fd_fdstat_get(fd, stat);
    if (errno === WASI_SUCCESS && fd <= 2) {
      const view = new DataView(memory.buffer);
      view.setUint8(stat, WASI_CHARACTER_DEVICE);
      const rights = view.getBigUint64(stat + FDSTAT_RIGHTS_OFFSET, true);
      view.setBigUint64(stat + FDSTAT_RIGHTS_OFFSET, rights & ~FD_SEEK_AND_TELL, true);
    }
    return errno;
  };
  const spawnThread = (start) => {
    const thread = Atomics.add(threadCount, 0, 1) + 1;
    new Worker(new URL(import.meta.url), { workerData: { module, args, sharedMemory, threadCount, thread, start } });
    return thread;
  };
  const instance = new WebAssembly.Instance(module, {
    wasi_snapshot_preview1: { ...host, fd_fdstat_get },
    wasi: { "thread-spawn": spawnThread },
    env: { memory: sharedMemory },
  });
  memory ??= instance.exports.memory;
  wasi.initialize({ exports: { memory } });
  return instance.exports;
}

function runCalls() {
  const { module: path, args, calls, labelled } = parseCommandLine(process.argv.slice(2));
  const module = lowerToWasm(path);
  if (!module) return;
  const importsMemory = WebAssembly.Module.imports(module).some(({ kind }) => kind === "memory");
  const sharedMemory = importsMemory
    ? new WebAssembly.Memory({ initial: SHARED_MEMORY_PAGES, maximum: SHARED_MEMORY_PAGES, shared: true })
    : undefined;
  const threadCount = new Int32Array(new SharedArrayBuffer(4));
  const exports = instantiate({ module, args, sharedMemory, threadCount });
  for (const [name, ...words] of calls) {
    const value = exports[name](...words.map(Number));
    writeSync(1, labelled ? `${[name, ...words].join(" ")} -> ${value}\n` : `${value}\n`);
  }
  process.exit(0);
}

if (isMainThread) runCalls();
else instantiate(workerData).wasi_thread_start(workerData.thread, workerData.start);
