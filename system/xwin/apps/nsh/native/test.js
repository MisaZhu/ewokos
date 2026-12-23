const assert = require("node:assert/strict");
const fs = require("node:fs");
const { tmpdir } = require("node:os");
const { join } = require("node:path");
const { execFileSync, spawn } = require("node:child_process");
const { once } = require("node:events");
const { setTimeout: delay } = require("node:timers/promises");

async function test(dir) {
  const input = join(dir, "Counter.tsx");
  const source = fs.readFileSync(join(__dirname, "Counter.tsx"), "utf8");
  const header = join(dir, "ui.h");
  const sidecar = header + ".ui";
  const program = join(dir, "test_model");
  const args = [join(__dirname, "compile.js"), input, header];
  fs.writeFileSync(input, source);
  execFileSync(process.execPath, args);
  const original = fs.readFileSync(header);
  const ui = fs.readFileSync(sidecar, "utf8");
  assert.match(ui, /T\tCount \{count\}\n/);
  execFileSync(process.env.CXX || "c++", ["-std=c++11", "-Wall", "-Wextra", "-Werror",
    "-I", dir, join(__dirname, "test_model.cpp"), "-o", program]);

  // Start from a fresh output pair to distinguish watch startup from the first build.
  fs.unlinkSync(header);
  fs.unlinkSync(sidecar);
  const watch = spawn(process.execPath, [...args, "--watch"], { stdio: ["ignore", "ignore", "pipe"] });
  let errors = "";
  watch.stderr.on("data", chunk => errors += chunk);
  async function until(condition) {
    for (let n = 0; n < 200; ++n) {
      assert.equal(watch.exitCode, null, errors);
      if (condition()) return;
      await delay(50);
    }
    throw Error("watch timeout: " + errors);
  }
  try {
    await until(() => fs.existsSync(header) && fs.existsSync(sidecar));
    for (const bad of [source + "<", source.replace("count() + 1", "Math.random()")]) {
      const before = errors;
      fs.writeFileSync(input, bad);
      await until(() => errors !== before);
      assert.deepEqual(fs.readFileSync(header), original);
      assert.equal(fs.readFileSync(sidecar, "utf8"), ui);
    }
    fs.writeFileSync(input + ".new", source.replace("Count ", "Total ").replace("+ 1", "+ 2"));
    fs.renameSync(input + ".new", input);
    await until(() => fs.readFileSync(sidecar, "utf8").includes("Total ") &&
      !fs.readFileSync(header).equals(original));
    execFileSync(program, [sidecar]);
  } finally {
    if (watch.exitCode === null && !watch.signalCode) {
      const exited = once(watch, "exit");
      watch.kill();
      await exited;
    }
  }
}

const dir = fs.mkdtempSync(join(tmpdir(), "nsh-native-"));
test(dir).then(() => console.log("PASS native compile, watch recovery and state transfer"))
  .finally(() => fs.rmSync(dir, { recursive: true, force: true }));
