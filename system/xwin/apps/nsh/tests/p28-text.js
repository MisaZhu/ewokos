// Test the NSH range/command adapter and retained paint records. The underlying
// C++ scalar boundary and native line layout have their own P22 tests.
const assert=require("node:assert/strict");
let nodes,selected,shortcut,menu,hold;
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:100,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>[...s].length*10,
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return -1;},inspectGalleryFrame(items){nodes=items;},
  selectState:s=>selected=s,command:s=>shortcut=s,context:()=>menu=true,longPress:()=>hold=true,
  nativeEditPlan(text,op,pos,anchor) {
    if(pos>0 && /[\udc00-\udfff]/.test(text[pos]))pos--;
    if(op===2)return [0,0,text.length,0];
    if(op===8)return [0,0,pos,pos];
    assert.equal(op,0);
    return [Math.min(pos,anchor),Math.max(pos,anchor),0,0];
  },
  nativeFitsText:s=>Buffer.byteLength(s)<=65535,
  nativeTextLines(value){
    const rows=[];
    let i=0;
    for(const sentence of value.split("\n")) {
      if(sentence.length>40)rows.push(i,i+40);
      rows.push(i+(sentence.length>40?40:0),i+sentence.length);
      i+=sentence.length+1;
    }
    return Int32Array.from(rows).buffer;
  }
});
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(
  'import {View,Input,signal,mount} from "nsh";'+
  'import {Window} from "nsh/desktop";'+
  'const slot=signal(0),text=signal(["",""]);'+
  'globalThis.switchSlot=slot.set;'+
  'function App(){return <View>'+
  '<Input nativeEditor multiline lineNumbers codeEditor language="ts" indentSize={2} '+
  'testID="buffer" historyKey={slot()} value={text()[slot()]} '+
  'onChange={s=>text.set(text().map((v,i)=>i===slot()?s:v))} '+
  'onShortcut={command} onSelectionChange={selectState} onContextMenu={context} '+
  'onLongPress={longPress} style={{flex:1,fontSize:16,backgroundColor:"#121212",color:"white"}}/>'+
  '<Input testID="search" value="query"/></View>;}'+
  'mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);',"Text.tsx");
const frame=()=>render(640,300);
const field=()=>nodes.find(n=>n.props.testID==="buffer");
const lines=()=>nodes.items[field().id][13].lines;
const edit=(...args)=>nshEdit("buffer",...args);
const key=(ch,ctrl=false,shift=false)=>{
  const code=typeof ch==="string"?ch.charCodeAt(0):ch;
  keyEvent(code,true,shift,ctrl);keyEvent(code,false,shift,ctrl);
};
frame();
assert(edit("focus"));
const token=nshEditor();
assert(token);
nshCommit('const s = "中🙂" // text\nif (s) {',0);
frame();
assert.equal(selected.line,2);
assert.equal(selected.column,9);
assert.deepEqual(lines().filter(l=>l[0]<field().editor.x).map(l=>l[4]),["1","2"]);
assert(new Set(lines().map(l=>l[3])).size>=4);
key(13);
assert(field().value.endsWith("{\n  "));
key(9);
assert(field().value.endsWith("{\n    "));
key(9,false,true);
assert(field().value.endsWith("{\n  "));
key("z",true);assert(field().value.endsWith("{\n    "));
key("Z",true,true);assert(field().value.endsWith("{\n  "));
key("z",true);key("y",true);assert(field().value.endsWith("{\n  "));
key("S",true,true);assert.deepEqual(shortcut,{key:"s",shift:true});
assert.equal(nshEditor(),token);
frame();
const begin=field().value.indexOf("🙂");
assert(nshEdit("search","focus"));
assert(edit("mark",begin+1,begin+2));
assert.equal(nshCopyText(),"query");
assert.equal(edit("copy"),"🙂");
assert(edit("insert","测试"));
assert(field().value.includes("中测试"));
assert(edit("undo"));assert.equal(edit("copy"),"🙂");
assert(edit("insert",""));assert(field().value.includes('中"'));
assert(!edit("redo"));
assert(edit("all"));
assert(!edit("insert","中".repeat(22000)));
assert(edit("copy").includes("中"));
edit("insert","first\nsecond\nthird");
edit("select",0,13);edit("indent");
assert.equal(field().value,"  first\n  second\nthird");
edit("outdent");assert.equal(field().value,"first\nsecond\nthird");
edit("all");edit("insert","a".repeat(45)+"\nb");
frame();
assert.deepEqual(lines().filter(l=>l[0]<field().editor.x).map(l=>l[4]),["1","2"]);
edit("all");edit("insert","a\n".repeat(300)+"last");frame();
assert(field().editor.first>260);
edit("mark",0,1);frame();assert.equal(field().editor.first,0);
nshGesture(4,40,40,0,0);nshGesture(1,40,40,0,0);
assert(menu&&hold);
switchSlot(1);frame();
assert(!edit("undo"));
edit("insert","different tab");frame();
assert.equal(edit("copy"),"different tab");
switchSlot(0);frame();
assert(edit("undo"));
assert.equal(field().value,"a".repeat(45)+"\nb");
assert(edit("redo"));assert(field().value.endsWith("last"));
field().props.readOnly=true;
assert(!edit("undo"));assert(!edit("indent"));assert(!edit("insert","x"));
console.log("PASS P28 visible syntax, logical lines, range edits, shortcuts, indentation, focus and per-tab history");
