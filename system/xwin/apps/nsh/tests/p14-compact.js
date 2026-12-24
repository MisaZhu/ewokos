// Exercise TSX paging with the same component instance across configure events.
const assert=require("node:assert/strict");
const fs=require("node:fs");
require("../res/compiler.js");
let size={width:720,height:540};
let slot=0;
const signals=[];
function signal(initial){
  const n=slot++;
  if(!signals[n]){
    let value=initial;
    const get=()=>value;
    get.set=v=>value=v;
    signals[n]=get;
  }
  return signals[n];
}
const api={View:"View",Text:"Text",Input:"Input",windowSize:()=>size,signal};
const jsx=(type,props,...children)=>({type,...props,children:children.flat()});
const globals={p12Active:true,p12Touch:true,p12Font:100};
const ui={};
new Function("require","exports","__nshJSX","globalThis",
    compileTSX(fs.readFileSync(__dirname+"/../res/p11/ui.tsx","utf8")))(
    key=>api,ui,jsx,globals);
const base=slot,children=["Up","Home","/","Path","New","Folder","Refresh"];
function draw(){
  slot=base;
  return ui.Toolbar({children}).children;
}
assert.deepEqual(draw(),children);
for(const width of [360,420,630]){
  size={width,height:220};
  for(const font of [90,100,130]){
    globals.p12Font=font;
    const seen=new Set();
    for(let i=0;i<children.length;i++){
      const row=draw();
      row.filter(item=>typeof item==="string").forEach(name=>seen.add(name));
      if(!row.at(-1)?.onPress) break;
      assert.equal(row.at(-1).type,ui.Button);
      row.at(-1).onPress();
    }
    assert.deepEqual([...seen].sort(),children.slice().sort());
  }
}
globals.p12Font=100;
size={width:720,height:540};
assert.deepEqual(draw(),children);
console.log("PASS compact toolbar paging and wide layout restoration");
