// Exercise real P11 components and editor state. Mock only device services,
// input events and layout. Pixel geometry is covered by QEMU.
const assert=require("node:assert/strict"), fs=require("node:fs");
const sizes={notes:[320,200],browser:[420,240],editor:[360,220],terminal:[360,200],
  media:[480,360],network:[440,350],settings:[420,230],calendar:[440,500]};
const app=process.argv[2];
if(!app){
  for(const name in sizes)
    require("node:child_process").execFileSync(process.execPath,[__filename,name],{stdio:"inherit"});
  console.log("PASS P14 compact controls, selection and input generations across eight P11 apps");
  return;
}
let list,target,dpi=3111;
const message="HTTPS unavailable. This reader supports HTTP and local files.";
Object.assign(globalThis,{
  nativeWayland:true,p11Dark:false,p12Scale:200,p12Font:130,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>Math.ceil([...s].reduce((w,c)=>w+(c.codePointAt(0)>255?size:size*.59),0)),
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return target;},inspectGalleryFrame(nodes){list=nodes;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  nativeDaily(action,v){
    if(action==="home")return "/home/misa";
    if(action==="today")return 20261224;
    if(action==="dpi")return dpi;
    if(action==="dpi-save")return dpi=+v;
    return null;
  },
  p11Service:()=>({rows:[],message,available:true,address:"Offline",state:"Offline"}),
  nativeFeature(name){assert.equal(name,"media");require("../res/media.js");}
});
if(app==="terminal")require("./p26-terminal-mock");
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule(app+".tsx"),app+".tsx");
const field=()=>list.find(n=>n.type==="Input");
const button=label=>list.find(n=>n.props.accessibilityLabel===label);
const small=()=>render(sizes[app][0]*2,sizes[app][1]*2);
const wide=()=>render(1440,1080);
wide();
if(app==="settings"){
  small();
  button("Display and fonts").props.onPress();
  small();
  assert(list.some(n=>n.type==="Scroll"));
  button("150%").props.onPress();
  wide();
  button("Save").props.onPress();
  assert.equal(dpi,2111);
  return;
}
if(app==="calendar"){
  small();
  button("25").props.onPress();
  wide();
  assert(list.some(n=>n.label==="2026 / 12 / 25"));
  return;
}
target=field().id;
press(2,2);
wide();
const generation=nshEditor();
assert(generation);
nshCommit("",2);
if(app==="terminal"){
  keyEvent(65,true,true,false);
  keyEvent(65,false,true,false);
  assert.equal(nshCopyText(),"","physical key must not duplicate UTF-8 commit");
}
nshCommit("Aé中🙂",0);
wide();
assert.equal(app==="terminal"?nshCopyText():field().value,"Aé中🙂");
nshCommit("",2);
small();
// P21 removed the duplicate application title. Only the toolbar-paging
// editor are expected to move their input to a different id.
if(app==="editor")assert.notEqual(field().id,target);
else if(app!=="terminal")assert.equal(field().id,target);
assert.equal(nshEditor(),generation);
if(app==="browser"){
  let status=list.find(n=>n.label===message);
  while(status && status.type!=="Scroll")status=list[status.parent];
  assert(status,"long browser status must scroll");
  assert(button("Go") && button("Previous") && button("Next"));
}
if(app==="media")assert(button("Play") && button("Unmute") && button("Open"));
if(app==="network")assert(button("Rescan") && button("Connect"));
nshCommit("保留",0);
wide();
if(app==="terminal"){
  assert.equal(nshCopyText(),"Aé中🙂保留");
  assert.equal(nshEditor(),generation);
  keyEvent(84,true,true,true);
  wide();
  assert.notEqual(nshEditor(),generation);
  assert.equal(nshCopyText(),"");
  keyEvent(87,true,true,true);
  wide();
  assert.equal(nshCopyText(),"Aé中🙂保留");
  return;
}
assert.equal(field().value,"保留");
assert.equal(nshCopyText(),app==="network"?null:"保留");
assert.equal(nshEditor(),generation);
if(app==="editor"){
  button("Save as").props.onPress();
  small();
  assert.equal(nshEditor(),0,"changing to a different field must revoke the old token");
}
