// Device-independent composition and focus tests. The native algorithm has
// separate C++ coverage. QEMU verifies the bridge with real input and pixels.
const assert=require("node:assert/strict"), fs=require("node:fs");
const app=process.argv[2];
if(!app) {
  for(const name of ["files","editor","notes"])
    require("node:child_process").execFileSync(process.execPath,[__filename,name],{stdio:"inherit"});
  console.log("PASS P22 virtual list and native editor composition, selection and focus");
  return;
}
let list,target;
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>[...s].length*20,
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return target;},inspectGalleryFrame(nodes){list=nodes;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  nativeDaily(action){
    if(action==="home")return "/home/misa";
    if(action==="list")return Array.from({length:4096},(_,i)=>({name:"file"+String(i).padStart(4,"0")}));
    return null;
  },
  nativeRows(rows,pitch,height,offset){
    assert.equal(rows,4096);assert.equal(pitch,100);assert.equal(height,1080);
    return [0,17,0];
  },
  nativeEditPlan(value,op,pos,anchor,extend){
    const from=Math.min(pos,anchor),to=Math.max(pos,anchor);
    if(op===2)return [0,0,value.length,0];
    if(op===3)return [0,0,pos-1,extend?anchor:pos-1];
    if(op===8)return [0,0,pos,pos];
    assert.equal(op,0);
    return [from,to,from,from];
  },
  nativeFitsText:s=>Buffer.byteLength(s)<=65535,
  nativeTextLines(value){
    const rows=[];
    let i=0;
    for(const sentence of value.split("\n")) {
      rows.push(i,i+sentence.length);
      i+=sentence.length+1;
    }
    return Int32Array.from(rows).buffer;
  }
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule(app+".tsx"),app+".tsx");
const frame=()=>render(1440,1080);
frame();
if(app==="files"){
  const visible=list.filter(n=>n.props.__item!=null);
  assert.equal(visible.length,17);
  assert.equal(visible[16].props.__item,16);
  assert(list.find(n=>n.props.touchScroll && n.props.nativeRows));
  const chunks=list.filter(n=>n.args[11]>1000);
  assert(chunks.every(n=>n.args[11]<=32767));
  assert.equal(chunks.reduce((sum,n)=>sum+n.args[11],0),(4096-17)*100);
  return;
}
target=list.find(n=>n.type==="Input").id;
assert(list[target].editor);
press(55,60);
frame();
const token=nshEditor();
assert(token);
nshCommit("ab中🙂d",0);
frame();
keyEvent(19,true,true,false);
keyEvent(19,false,true,false);
assert.equal(nshCopyText(),"d");
for(const invalid of ["","\0","\ud800","中".repeat(22000)]) {
  nshCommit(invalid,0);
  assert.equal(nshCopyText(),"d");
  assert.equal(list[target].value,"ab中🙂d");
}
list[target].props.readOnly=true;
nshCommit("x",0);
nshCommit("",1);
assert.equal(nshCopyText(),"d");
list[target].props.readOnly=false;
list[target].props.maxLength=1;
nshCommit("too long",0);
assert.equal(nshCopyText(),"d");
delete list[target].props.maxLength;
nshCommit("ef",0);
frame();
assert.equal(nshCopyText(),"ab中🙂ef");
nshCommit("",2);
nshCommit("中文\t\r\nabc",0);
assert.equal(nshCopyText(),"中文\t\nabc");
frame();
const text=()=>list.items[target][13].lines
  .filter(l=>app!=="editor"||l[0]>=list[target].editor.x).map(l=>l[4]);
assert.deepEqual(text(),["中文    ","abc"]);
assert.equal(nshEditor(),token);
nshCommit("",2);
nshCommit("a\n".repeat(300),0);
frame();
assert(text().length>0 && text().length<40);
assert(list[target].editor.first>250);
assert.equal(scrollAt(50,50,-300),1);
const start=list[target].editor.first;
frame();
assert.equal(list[target].editor.first,start);
keyEvent(27,true,false,false);
frame();
assert.equal(nshEditor(),0);
nshCommit("late",0);
assert(!list[target].value.includes("late"));
