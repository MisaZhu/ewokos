// Run with node tests/modules.js from the nsh app directory.
const assert = require("node:assert/strict");
require("../res/compiler.js");
require("../res/runtime.js");

const modules = {
  "parts/Label.tsx": `
    import "../App.tsx";
    import { Text } from "nsh";
    import { value } from "../state";
    export function Label() { return <Text>{value}</Text>; }`,
  "state.ts": "export const value: number = 42;"
};
const reads = [];
globalThis.nativeModule = file => {
  reads.push(file);
  return modules[file];
};
loadApp(`
  import { mount } from "nsh";
  import { Label } from "./parts/Label";
  import "./parts/../state.ts";
  mount(Label);
`, "App.tsx");
assert.deepEqual(reads, ["parts/Label.tsx", "state.tsx", "state.ts"]);
for (const path of ["../outside", "./parts/../../outside", "/abs.ts", "nsh/fs", "fs"]) {
  assert.throws(() => loadApp('import "' + path + '";', "reject.tsx"),
    /outside entry directory|Unsupported NSH module/);
}
assert.equal(reads.length, 3);
assert.throws(() => loadApp('import "./absent";', "missing.tsx"), /Missing module/);
