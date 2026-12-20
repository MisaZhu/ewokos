// Run with node tests/keyboard.js. Match the native xim_none event fields.
const assert = require("node:assert/strict");
const fs = require("node:fs");
require("../res/compiler.js");
require("../res/runtime.js");
let labels, id = 0, layoutId = 0;
Object.assign(globalThis, {
  nativeSignal: () => id++, nativeTouch: () => {},
  nativeMeasure: (size,text) => text.length * size / 2,
  nativeAdd: parent => parent === -1 ? (layoutId = 0) : ++layoutId, nativeCompute: () => {}, nativeBox: () => [0,0,480,50],
  nativeRect: () => {}, nativeText: (x,y,size,color,text) => labels.add(text)
});
loadApp(fs.readFileSync(__dirname+"/../res/Keyboard.tsx","utf8"),"Keyboard.tsx");
function frame(count) {
  labels = new Set();
  render(480,640);
  assert.ok(labels.has("Count: "+count), [...labels].join("\n"));
}
const down = v => keyEvent(v,1,v===162||v===163 ? v : 0,0);
const up = v => keyEvent(v,0,0,0);
frame(0);
down(162); down(162); down(32); down(32); up(32); up(162);
frame(0);
assert.ok(labels.has("up space Space shift defaultPrevented"));
assert.ok(labels.has("down space Space shift repeat defaultPrevented"));
down(32); down(163); up(163); down(32); up(32);
frame(0);
down(162); down(163); up(162); down(32); up(163); up(32);
frame(0);
down(32); down(32); up(32); up(32);
frame(1);
down(32); down(162); up(32); up(162);
frame(1);
assert.equal(down(27),false);
up(27);
