// Exercise the Desktop TSX against reordered, sparse catalog IDs. The mock
// bridge publishes state only after the compositor confirms an operation.
const assert=require("node:assert/strict");
const fs=require("node:fs");
require("../res/compiler.js");
const source=fs.readFileSync(__dirname+"/../res/p11/desktop.tsx","utf8");
const hooks=[],events=[],actions=[];
let cursor=0,app,tree;
function signal(initial){
  const n=cursor++;
  if(!hooks[n]){
    let v=initial;
    const get=()=>v;
    get.set=next=>v=next;
    get.update=fn=>v=fn(v);
    hooks[n]=get;
  }
  return hooks[n];
}
const modules={
  nsh:{signal,View:"View",Text:"Text",windowSize:()=>({width:900,height:540}),mount:root=>app=root().children[0]},
  "nsh/desktop":{Window:"Window"},
  "./ui":{Page:"Page",Button:"Button",Row:"Row",Card:"Card",Label:"Label",colors:()=>({}),tr:en=>en}
};
const jsx=(type,props,...children)=>({type,...props,children:children.flat()});
const initial={available:261,pinned:1,running:1,starting:256,windows:[1],recent:[1,0,0],dock:[3,1,0]};
let update=initial;
const bridge={
  p12Active:true,p12Touch:true,p12Scale:200,
  desktopApps:[{id:9,en:"Term",multi:true},{id:1,en:"Note"},{id:3,en:"Count"},{id:2,en:"Hidden"}],
  desktopAction:(verb,id)=>{actions.push([verb,id]);return true;},
  nativeLauncher:cmd=>{assert.equal(cmd,5);const next=update;update=undefined;return next;}
};
new Function("require","__nshJSX","globalThis","setInterval",compileTSX(source))(
  key=>modules[key],jsx,bridge,(fn,ms)=>{if(!events[ms])events[ms]=fn;});
function render(){
  tree=[];cursor=0;
  function walk(node){
    if(node?.children){tree.push(node);node.children.forEach(walk);}
  }
  walk(app());
}
const button=label=>tree.find(n=>n.label===label);
const tile=name=>tree.find(n=>n.accessibilityLabel===name);
const text=value=>tree.some(n=>n.text===value);
function publish(snapshot){update=snapshot;events[100]();render();}
render();
assert(button("Manage").disabled);
publish(initial);
assert(!tile("Hidden"));
assert(text("Starting…") && text("Running"));
assert.deepEqual(tree.filter(n=>n.type==="Button").map(n=>n.label),["Controls","Note","Count","Manage"]);
button("Count").onPress();
render();
assert.deepEqual(actions.pop(),["launch",3]);
assert.equal(tree.find(n=>n.type==="Button" && n.label!=="Controls").label,"Note");
button("Manage").onPress();render();
tile("Term").onPress();render();
assert(button("New window").disabled);
publish({...initial,starting:0,running:257,windows:[1,0,0,0,0,0,0,0,2]});
assert(text("Running × 2"));
assert(!button("New window").disabled);
button("New window").onPress();render();
assert.deepEqual(actions.pop(),["new-window",9]);
tile("Note").onLongPress();render();
assert(!button("New window"));
button("Unpin").onPress();render();
assert.deepEqual(actions.pop(),["unpin",1]);
tile("Note").onLongPress();render();
const stale=button("Unpin");
publish(false);
assert(text("Reconnecting…") && !button("Note") && !button("Unpin"));
stale.onPress();
assert.equal(actions.length,0);
publish({...initial,pinned:0,dock:[3,0],recent:[]});
assert(button("Count") && !button("Note"));
tile("Note").onLongPress();render();
button("Pin").onPress();
assert.deepEqual(actions.pop(),["pin",1]);
console.log("PASS Desktop registry, watch, launch, new window, pin, unpin and reconnect");
