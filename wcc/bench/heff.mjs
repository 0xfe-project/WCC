import { spawnSync } from "node:child_process";
import { appendFileSync, chmodSync, constants, copyFileSync, cpSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { cpus } from "node:os";
import { join, resolve } from "node:path";
import { parseArgs } from "node:util";

const { values: given } = parseArgs({
  options: {
    heff: { type: "string" },
    "heff-name": { type: "string" },
    reference: { type: "string" },
    current: { type: "string" },
    "reference-commit": { type: "string" },
    "current-commit": { type: "string" },
    rounds: { type: "string", default: "2" },
    work: { type: "string", default: "wcc/bench/.work/heff" },
    out: { type: "string", default: "wcc/bench/.work/heff-results" },
  },
});
for (const name of ["heff", "heff-name", "reference", "current", "reference-commit", "current-commit"])
  if (!given[name]) throw new Error(`--${name} is required`);

const heff = resolve(given.heff);
const work = resolve(given.work);
const out = resolve(given.out);
const measure = join(work, "measure");
const platform = `${process.platform}-${process.arch}`;
const onOneCpu = process.platform === "linux" ? ["taskset", "-c", "1"] : [];
const rounds = Number(given.rounds);
if (!Number.isInteger(rounds) || rounds < 1) throw new Error("--rounds takes a positive number");

const cpuLimit = process.platform === "linux" ? 1.05 : undefined;
const metrics = [
  { key: "compileCpu", title: "WCC compiling heff's C, CPU", unit: "s", digits: 1, limit: cpuLimit },
  { key: "buildCpu", title: "building heff, CPU", unit: "s", digits: 1, limit: cpuLimit },
  { key: "buildElapsed", title: "building heff, elapsed", unit: "s", digits: 1 },
  { key: "compileMemory", title: "WCC peak memory", unit: "MB", digits: 0, limit: 1.05 },
  { key: "selfCpu", title: "heff compiling itself, CPU", unit: "s", digits: 1, limit: cpuLimit },
  { key: "textSize", title: "heff code size", unit: "MB", digits: 2, limit: 1.02 },
];

function run(command, args, options = {}) {
  const ended = spawnSync(command, args, { encoding: "utf8", maxBuffer: 1 << 28, ...options });
  if (ended.status !== 0)
    throw new Error(`${command} ${args.join(" ")} ended with ${ended.status ?? ended.signal ?? ended.error}:\n${(ended.stdout ?? "").slice(-2000)}\n${(ended.stderr ?? "").slice(-4000)}`);
  return ended.stdout;
}

function measurements(log) {
  return readFileSync(log, "utf8").trim().split("\n").map((line) => {
    const [cpu, elapsed, kilobytes] = line.split(" ").map(Number);
    return { cpu, elapsed, kilobytes };
  });
}

function timed(log, command, options) {
  rmSync(log, { force: true });
  run(measure, [log, ...command], options);
  return measurements(log)[0];
}

function fresh(directory) {
  rmSync(directory, { recursive: true, force: true });
  mkdirSync(directory, { recursive: true });
  return directory;
}

function prepare(name) {
  const home = fresh(join(work, name));
  const tree = join(home, "tree");
  cpSync(heff, tree, { recursive: true, verbatimSymlinks: true, preserveTimestamps: true, mode: constants.COPYFILE_FICLONE });
  const toolchain = resolve(given[name]);
  const wrapper = fresh(join(home, "wcc"));
  const calls = join(home, "calls");
  copyFileSync(join(toolchain, "wcc-aot"), join(wrapper, "wcc-aot"));
  writeFileSync(join(wrapper, "wcc"), `#!/bin/sh\nexec '${measure}' '${calls}' '${join(toolchain, "wcc")}' "$@"\n`);
  chmodSync(join(wrapper, "wcc"), 0o755);
  return { name, home, tree, calls, wcc: join(wrapper, "wcc"), built: join(tree, ".heff/out/heff-by-wcc"), samples: [] };
}

function build(variant) {
  const { home, tree, calls, wcc, built } = variant;
  for (const kept of ["build", "bin", "cache"]) rmSync(join(tree, ".heff", kept), { recursive: true, force: true });
  rmSync(calls, { force: true });
  const env = {
    ...process.env,
    HEFF_WCC: wcc,
    HEFF_HOME: fresh(join(home, "heff-home")),
    TMPDIR: fresh(join(home, "tmp")) + "/",
    ZIG_GLOBAL_CACHE_DIR: fresh(join(home, "zig-cache")),
  };
  const whole = timed(join(home, "time"), [".heff/out/heff", "build", "heff"], { cwd: tree, env });
  copyFileSync(join(tree, ".heff/bin/heff"), built);
  const perCall = measurements(calls);
  return {
    calls: perCall.length,
    compileCpu: perCall.reduce((sum, { cpu }) => sum + cpu, 0),
    compileMemory: Math.max(...perCall.map(({ kilobytes }) => kilobytes)) / 1024,
    buildCpu: whole.cpu,
    buildElapsed: whole.elapsed,
    textSize: Number(run("size", [built]).trim().split("\n")[1].trim().split(/\s+/)[0]) / 1e6,
  };
}

function compileItself({ home, tree, built }) {
  rmSync(join(tree, ".heff/cache"), { recursive: true, force: true });
  const generated = fresh(join(home, "generated"));
  const env = { ...process.env, HEFF_HOME: fresh(join(home, "heff-home")) };
  const { cpu } = timed(join(home, "time"), [...onOneCpu, built, "compile", "app/heff/main.hf", generated + "/", "--name", "main", "--backend=c"], { cwd: tree, env });
  run("diff", ["-rq", "-x", "*.link", join(heff, ".heff/out/heff.d"), generated]);
  return { selfCpu: cpu };
}

fresh(work);
run("cc", ["-O2", "-o", measure, join(import.meta.dirname, "heff/measure.c")]);
mkdirSync(out, { recursive: true });
const variants = ["reference", "current"].map(prepare);
for (let round = 1; round <= rounds; round++) {
  const measured = variants.map((variant) => [variant, build(variant)]);
  for (const [variant, sample] of measured) {
    Object.assign(sample, compileItself(variant));
    variant.samples.push(sample);
    console.log(`round ${round} ${variant.name.padEnd(9)} ${metrics.map(({ key, digits, unit }) => `${key} ${sample[key].toFixed(digits)} ${unit}`).join("  ")}`);
  }
}

const [reference, current] = variants.map(({ samples }) =>
  Object.fromEntries([...metrics.map(({ key }) => key), "calls"].map((key) => [key, Math.min(...samples.map((sample) => sample[key]))])),
);
if (!(reference.calls > 0) || reference.calls !== current.calls) throw new Error(`WCC was called ${reference.calls} and ${current.calls} times`);

const rows = metrics.map((metric) => {
  const ratio = current[metric.key] / reference[metric.key];
  return { ...metric, ratio, regressed: metric.limit !== undefined && ratio > metric.limit };
});
const rounded = (values) => Object.fromEntries(metrics.map(({ key }) => [key, Number(values[key].toFixed(3))]));
const record = {
  date: new Date().toISOString(),
  commit: given["current-commit"],
  referenceCommit: given["reference-commit"],
  platform,
  heff: given["heff-name"],
  heffCommit: run("git", ["-C", heff, "rev-parse", "HEAD"]).trim(),
  machine: cpus()[0].model.trim(),
  cores: cpus().length,
  rounds,
  ratio: Object.fromEntries(rows.map(({ key, ratio }) => [key, Number(ratio.toFixed(4))])),
  current: rounded(current),
  reference: rounded(reference),
  regressed: rows.filter((row) => row.regressed).map(({ key }) => key),
};
const percent = (ratio) => `${ratio >= 1 ? "+" : "−"}${Math.abs((ratio - 1) * 100).toFixed(1)}%`;
const report = [
  `# heff ${record.heff} built by WCC on ${platform}`,
  "",
  `WCC ${record.commit.slice(0, 8)} against ${record.referenceCommit.slice(0, 8)}, building heff ${record.heff} (${record.heffCommit.slice(0, 8)}) on ${record.machine} (${record.cores} CPUs). The lowest of ${rounds} alternating rounds.`,
  "",
  "| | reference | this commit | change | fails above |",
  "|---|---:|---:|---:|---:|",
  ...rows.map(({ key, title, unit, digits, ratio, limit, regressed }) =>
    `| ${title} | ${reference[key].toFixed(digits)} ${unit} | ${current[key].toFixed(digits)} ${unit} | ${regressed ? `**${percent(ratio)}**` : percent(ratio)} | ${limit === undefined ? "" : percent(limit)} |`),
  "",
].join("\n");
writeFileSync(join(out, "record.json"), JSON.stringify(record) + "\n");
writeFileSync(join(out, "HEFF.md"), report);
if (process.env.GITHUB_STEP_SUMMARY) appendFileSync(process.env.GITHUB_STEP_SUMMARY, report);
console.log(report);
if (record.regressed.length > 0) {
  console.error(`slower or larger than the reference allows: ${record.regressed.join(", ")}`);
  process.exitCode = 1;
}
