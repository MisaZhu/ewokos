// Exercise the TSX key adapter through real NSH dispatch with a synthetic PTY.
const assert=require("node:assert/strict"),fs=require("node:fs");
let list,application=false,keypad=false;
const sent=[],scrolls=[];
Object.assign(globalThis,{
  nativeWayland:true,p11Dark:false,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>Math.ceil(s.length*size*.6),
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){},inspectGalleryFrame(nodes){list=nodes;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  nativeDaily(){},nativePty(id,op,arg){if(op==="send")sent.push(arg);return op!=="poll"?true:null;},
  nativeTerm(op,id,arg){
    if(op==="config")return {size:18,foreground:"#113355",background:"#331155"};
    if(op==="view")return {x:0,y:0,offset:0,cursor:true,runs:[],application,keypad};
    if(op==="scroll")scrolls.push(arg);
    return true;
  }
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule("terminal.tsx"),"terminal.tsx");
const draw=()=>render(1440,1080);
draw();
const row=list.find(n=>n.props.__ptyRow);
assert.equal(row.props.__ptyRow.theme.terminal_bg,"#331155");
assert.equal(row.props.__ptyRow.theme.terminal_fg,"#113355");
assert.equal(row.props.__ptyRow.cell,12);
function press(value,expected,ctrl=false,shift=false) {
  keyEvent(value,true,shift,ctrl);
  keyEvent(value,false,shift,ctrl);
  assert.deepEqual(sent.splice(0),expected?[expected]:[]);
}
press(114,"\x12",true);
press(9,"\x1b[Z",false,true);
press(5,"\x1b[A");
press(5,"\x1b[1;5A",true);
press(1024+5,"\x1b[1;3A");
press(1024+120,"\x1bx");
press(512+110,"\x1b[2~");
press(258,"\x1b[3~");
press(512+59,"\x1bOP");
press(512+63,"\x1b[15~");
press(512+88,"\x1b[24;6~",true,true);
press(512+71,"7");
press(259,null,false,true);
press(260,null);
assert(scrolls[0]>0 && scrolls[1]===-scrolls[0]);
application=keypad=true;
draw();
press(256,"\x1bOH");
press(5,"\x1bOA");
press(512+96,"\x1bOM");
press(512+71,"\x1bO5w",true);
press(97,null); // Delivered once, via Wayland text commit.
console.log("PASS foot keys, modifier sequences, scrollback, keypad and configured colors/size");
