// Verify the actual paint records, not just TSX props. Keep a live editor
// and its Wayland input generation through theme changes and selection.
const assert=require("node:assert/strict"), fs=require("node:fs");
const app=process.argv[2];
if(!app) {
  for(const name of ["editor","notes","terminal"])
    require("node:child_process").execFileSync(process.execPath,[__filename,name],{stdio:"inherit"});
  console.log("PASS P16 live editor, notes and terminal focus, caret, selection ink and UTF-8");
  return;
}
let list,target;
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>Math.ceil([...s].length*size*.59),
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return target;},inspectGalleryFrame(nodes){list=nodes;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  nativeDaily(action){return action==="home"?"/home/misa":null;}
});
if(app==="terminal")require("./p26-terminal-mock");
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule(app+".tsx"),app+".tsx");
function frame(){
  render(1440,1080);
  target=list.find(n=>n.type==="Input").id;
  if(app==="terminal"){
    const items=list.filter(n=>n.props.__ptyRow||n.props.__pty).map(n=>list.items[n.id][13]);
    return {lines:items.flatMap(p=>p.lines),rects:items.flatMap(p=>p.rects)};
  }
  return list.items[target][13];
}
const t={id:3,dark:1,bg:0xff000000,surface:0xff121212,ink:0xffffffff,muted:0xffeeeeee,
  editor_bg:0xff020202,editor_fg:0xfff1f1f1,terminal_bg:0xff030303,terminal_fg:0xfff2f2f2,
  accent:0xffffff00,on_accent:0xff111111,selection:0xffffee00,focus:0xff00ffff,cursor:0xff00ffdd,
  border:0xffffffff,gap:8,radius:0,font:1};
frame();
press(2,2);
frame();
const token=nshEditor();
assert(token);
nshCommit("Aé中",0);
frame();
p16ThemeChanged(t);
let paint=frame();
const has=color=>paint.rects.some(r=>r[5]===color);
assert(has(app==="editor"?t.editor_bg:app==="terminal"?t.terminal_bg:t.surface));
assert(has(app==="terminal"?t.cursor:t.focus));
assert.equal(nshEditor(),token);
assert.equal(nshCopyText(),"Aé中");
nshCommit("",2);
paint=frame();
assert(has(t.selection));
if(app==="terminal")assert.equal(paint.lines.filter(l=>l[3]===t.on_accent).map(l=>l[4]).join(""),"AAéé中中");
else assert(paint.lines.some(l=>l[3]===t.on_accent && l[4]==="Aé中"));
p16ThemeChanged({...t,id:1,selection:0xff075641});
paint=frame();
assert(has(0xff075641));
nshCommit("保留",0);
frame();
assert.equal(nshCopyText(),app==="terminal"?"Aé中保留":"保留");
assert.equal(nshEditor(),token);
