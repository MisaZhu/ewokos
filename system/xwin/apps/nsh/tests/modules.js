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

// A line break immediately after return triggers automatic semicolon
// insertion. Multi-line JSX branches and virtualized page data must survive.
const code=compileTSX(`
  const empty = <If when={false} else={
    <Text>fallback</Text>
  } />;
  const table = <DataTable data={
    page().rows
  } dataStart={
    page().start
  } />;
`);
let page={rows:["one"],start:0};
const read=new Function("__nshJSX","If","Text","DataTable","page",
  code+";return [empty,table];");
const [empty,table]=read((type,props,...children)=>({type,props,children}),
  "If","Text","DataTable",()=>page);
assert.equal(empty.props.else.children[0],"fallback");
page={rows:["two"],start:42};
assert.deepEqual(table.props.data,["two"]);
assert.equal(table.props.dataStart,42);
