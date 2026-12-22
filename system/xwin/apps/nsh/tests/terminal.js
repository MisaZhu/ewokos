// Run the actual Gallery TSX shell. Redraw after every key so retaining the
// program's command buffer is exercised as well as ANSI parsing.
const assert=require("node:assert/strict");
const fs=require("node:fs");
require("../res/compiler.js");
require("../res/api.js");
require("../res/terminal.js");
require(process.env.BASE_JS||"../res/base.js");
require("../res/runtime.js");
let labels,next,colors,dirty=false;
Object.assign(globalThis,{
  nativeFrame(index,flags){if(index===0 && flags&15)dirty=true;},
  nativeSignal:()=>1,nativeTouch(){},nativeAdd:()=>next++,
  nativeMeasure:(size,line)=>line.length*8,nativeCompute(){},
  nativeBox:()=>[0,0,800,600],nativeClip(){},
  nativeRect:(x,y,w,h,r,c)=>colors.add(c),
  nativeText:(x,y,size,color,text)=>labels.push(text)
});
const source=fs.readFileSync(__dirname+"/../res/gallery/demos/TerminalDemo.tsx","utf8");
loadApp(source+'\nimport {mount} from "nsh"; mount(TerminalDemo);',"TerminalTest.tsx");
function frame(){
  labels=[];next=0;colors=new Set();
  render(800,600);
}
function type(text){
  for(const ch of text){
    const value=ch.charCodeAt(0);
    keyEvent(value,1,0,0);
    keyEvent(value,0,0,0);
    frame();
  }
}
frame();
assert.ok(labels.includes("Welcome to the "));
// One burst may arrive between two paints. A command must schedule
// its own frame without help from a focus change or unrelated timer.
dirty=false;
for(const ch of "echo hello\r"){
  keyEvent(ch.charCodeAt(0),1,0,0);
  keyEvent(ch.charCodeAt(0),0,0,0);
}
assert(dirty);
frame();
assert.ok(labels.includes("hello"));
type("echo Testt\b\r");
assert.ok(labels.includes("Test"));
type("colors\r");
assert.ok(colors.size>=64);
type("clear\r");
assert.ok(!labels.includes("Welcome to the "));
type("help\r");
assert.ok(labels.includes("Commands:"));
keyEvent(17,1,0,17);
type("l");
keyEvent(17,0,0,0);
frame();
assert.ok(!labels.includes("Commands:"));
const tasks=[];
const schedule=globalThis.setTimeout;
globalThis.setTimeout=f=>tasks.push(f);
try {
  type("progress\r");
  for(let i=0;i<19;i++){tasks.shift()();frame();}
  assert.ok(labels.includes(" 100%"));
  assert.equal(tasks.length,0);
} finally {globalThis.setTimeout=schedule;}
