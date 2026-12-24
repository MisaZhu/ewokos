// The real NSH compiler, widgets and keyboard dispatch run in each child.
// Only layout, drawing and the native service boundary are mocked.
const assert=require("node:assert/strict"), fs=require("node:fs");
const app=process.argv[2];
if(!app){
  for(const name of ["calc","calendar","palette"])
    require("node:child_process").execFileSync(process.execPath,[__filename,name],{stdio:"inherit"});
  console.log("PASS P29 keypad and history, calendar boundaries, swatches and clipboard");
  return;
}
let list,clipboard,today=20261231;
Object.assign(globalThis,{
  nativeWayland:true,p11Dark:false,p12Scale:200,p12Font:130,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>Math.ceil([...s].length*size*.59),
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  inspectGalleryFrame(nodes){list=nodes;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  nativeDaily(action,v){
    if(app==="calendar"){assert.equal(action,"today");return today;}
    assert.equal(action,"copy");
    clipboard=v;return true;
  },
  p11Service(color){assert.equal(app,"palette");clipboard=color;return true;}
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule(app+".tsx"),app+".tsx");
const field=()=>list.find(n=>n.type==="Input").value;
const button=label=>list.find(n=>n.props.accessibilityLabel===label);
const draw=(w=480,h=500)=>render(w*2,h*2);
const tap=label=>{assert(button(label),label);button(label).props.onPress();draw();};
function key(c,shift=false,ctrl=false){
  const code=typeof c==="number"?c:c.charCodeAt(0);
  for(const down of [true,false])keyEvent(code,down,shift,ctrl);
  draw();
}
draw();
if(app==="calc"){
  for(const height of [200,244,348,428,540]){
    draw(320,height);
    for(const k of "0123456789-+*/.=C")assert(button(k),k);
    assert(button("DEL"));
  }
  for(const c of "3+4*2")key(c);
  key(13);
  assert.equal(field(),"11");
  for(const k of "/-2=")tap(k);
  assert.equal(field(),"-5.5");
  key("h",false,true);
  tap("Copy result");
  assert.equal(clipboard,"-5.5");
  tap("3+4*2");
  assert.equal(field(),"3+4*2");
  tap("C");
  for(const k of "1/0=")tap(k);
  assert(list.some(n=>n.label==="Invalid expression"));
  tap("History");
  tap("Clear");
  assert(!button("Copy result"));
  key(27);
  assert(button("="));
}else if(app==="calendar"){
  const check=date=>assert(list.some(n=>n.label===date),date);
  key(4);check("2027 / 1 / 1");
  key(19);check("2026 / 12 / 31");
  key(4,true);check("2027 / 1 / 31");
  tap("Next month");check("2027 / 2 / 28");
  for(const [year,last] of [[1900,28],[2000,29],[2024,29],[2100,28]]){
    today=year*10000+228;
    key("t");assert.equal(!!button("29"),last===29);
    tap(String(last));
    key(4);check(year+" / 3 / 1");
    key(5);check(year+" / 2 / "+(last-6));
  }
}else{
  tap("#275BD4");assert.equal(clipboard,"#275BD4");
  key("6");assert.equal(clipboard,"#9362DB");
  key("t");key("1");assert.match(clipboard,/^#[0-9A-F]{6}$/);
  assert.notEqual(clipboard,"#E24555");
  const expected=clipboard;
  assert.equal(list.filter(n=>n.props.style?.borderWidth===3&&n.props.style?.width===12).length,1);
  clipboard="";tap("Copy");assert.equal(clipboard,expected);
  tap("Theme");key("c");assert.equal(clipboard,"#E24555");
}
