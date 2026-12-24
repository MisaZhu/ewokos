// Node diagnostic for loading the same sources as the guest.
const fs=require("node:fs");
const path=require("node:path");
const res=path.resolve(__dirname,"../res");
const {spawnSync}=require("node:child_process");
if(process.argv[2]==="--verify"){
  const root=path.resolve(process.argv[3]);
  const revision="b799cb02bf7b01ffec81b2d2df6b42fee56f9b74";
  let count=0;
  const listing=spawnSync("git",["-C",root,"ls-tree","-r","--name-only",revision,
    "examples/gallery","examples/nsh-gallery-ui"],{encoding:"utf8"});
  if(listing.status) throw Error(listing.stderr);
  const upstream=listing.stdout.trim().split("\n");
  for(const f of upstream.filter(f=>!f.includes("/tests/")&&/\.tsx?$/.test(f))){
    if(!fs.existsSync(path.join(res,f.slice(9)))) throw Error("Missing "+f);
  }
  function verify(dir){
    for(const entry of fs.readdirSync(path.join(res,dir),{withFileTypes:true})){
      const f=dir+"/"+entry.name;
      if(entry.isDirectory()){verify(f);continue}
      if(f==="gallery/UPSTREAM.md" || f==="gallery/LICENSE-LUCIDE")continue;
      const original=spawnSync("git",["-C",root,"show",revision+":examples/"+f],{maxBuffer:8<<20});
      if(original.status || !fs.readFileSync(path.join(res,f)).equals(original.stdout))
        throw Error("Differs from upstream: "+f);
      count++;
    }
  }
  verify("gallery");
  verify("nsh-gallery-ui");
  console.log(count,"files verified against",revision);
  process.exit(0);
}
if(process.argv[2]==="--all"){
  const app=fs.readFileSync(path.join(res,"gallery/App.tsx"),"utf8");
  const names=[...app.matchAll(/{ name: "([^"]+)", detail: .*screen: lazy\(\(\) => import\("\.\/([^"]+)"/g)];
  if(names.length!==(app.match(/screen: lazy\(/g)||[]).length)throw Error("Missed lazy demo");
  if(!names.length) throw Error("No demos found");
  const failed=[];
  for(const [,name,source] of names){
    const result=spawnSync(process.execPath,[__filename,name,source],{encoding:"utf8",timeout:15000});
    const reason=result.stdout.match(/NSH_UNAVAILABLE (.+)|NSH_LABELS .*?=((?:Type|Syntax|Reference|Range)?Error: [^\n]*)/);
    if(result.status!==0 || reason){
      failed.push(name);
      console.error("FAIL",name,reason?.[1]||reason?.[2]||result.error||result.stderr.trim().slice(-350));
    } else console.log("PASS",name);
  }
  console.log(names.length-failed.length,"of",names.length,"demos loaded. Failed:",failed.join(", "));
  process.exit(failed.length?1:0);
}
let labels=[], next=0, layoutId=0, loaded=false, loadError="",jump, touches=0,table;
const read=new Set();
Object.assign(globalThis,{
  galleryDemo:process.argv[2]||"Switch",
  nativeLog:console.log,nativeIcon(){},nativeClip(){},
  nativeModule(f){
    if(!fs.existsSync(path.join(res,f)))return;
    read.add(f);
    return fs.readFileSync(path.join(res,f),"utf8");
  },
  nativeSignal:()=>next++, nativeTouch(){touches++}, nativeAdd:parent=>parent===-1?(layoutId=0):++layoutId,
  nativeMeasure:(size,s)=>size*s.length/2, nativeCompute(){},nativeBox:()=>[0,0,230,40],
  nativeRect(){},nativeText:(x,y,size,color,s)=>labels.push(s)
});
require(res+"/shader.js");
require(res+"/compiler.js");
require(res+"/standard-web.js");
require(res+"/standard.js");
require(res+"/api.js");
require(res+"/media.js");
require(res+"/webview.js");
// Node supplies a geometry-only host. Browser behavior is tested in QEMU.
globalThis.nativeWeb = op=>op==="open"?1:null;
delete globalThis.setInterval;
require(process.env.BASE_JS||res+"/base.js");
const plot=process.env.PLOT_JS||res+"/plot.js";
if(fs.existsSync(plot))require(plot);
const terminal=process.env.TERMINAL_JS||res+"/terminal.js";
if(fs.existsSync(terminal))require(terminal);
require(process.env.RUNTIME_JS||res+"/runtime.js");
// Track the Gallery lazy boundary itself. Rendering only the shell or a
// fallback is not a successful load, even if a frame has hundreds of labels.
const run=globalThis.withComponent;
globalThis.withComponent=(type,props,fn)=>run(type,props,()=>{
  if(type.name==="Tool" && props.label==="Go to row 500000") jump=props.onPress;
  if(type.name==="DataTable" && props.testID==="table") table=props;
  if(type.name==="Loading" && props.failed) loadError=props.failed;
  const result=fn();
  if(type.name==="Loaded") loaded=true;
  return result;
});
loadApp(nativeModule("gallery/App.tsx"),"gallery/App.tsx");
(async()=>{
  // Advance past a minute boundary so the simulated market has a mixture
  // of updated and stale candles when the component is repainted.
  const stocks=galleryDemo==="Stocks";
  let now=Date.now();
  if(stocks) Date.now=()=>now;
  for(let i=0;i<(stocks?67:4);i++){
    now+=100;
    labels=[];loaded=false;
    runTimers();
    render(1080,850);
    await new Promise(r=>setImmediate(r));
    if (!labels.length) throw Error("Empty frame");
    console.log(i,next,labels.slice(-20));
  }
  if(stocks && !labels.some(label=>/^10:13:/.test(label)))
    throw Error("Missing live market clock after one simulated minute");
  if(galleryDemo==="DataTable"){
    if(!jump || !table)throw Error("Missing table controls");
    for(const key of ["data","dataStart"])
      if(!Object.getOwnPropertyDescriptor(table,key).get)throw Error("Static "+key);
    jump();
    // Freeze the 33ms ticker. A second paint must settle without a timer.
    for(let i=0;i<3;i++){
      labels=[];touches=0;
      render(1080,850);
      await new Promise(r=>setImmediate(r));
      console.log("DataTable",i,table.dataStart,touches,labels.slice(-50,-43));
      if(table.data[499999-table.dataStart]?.[0]!==500000 || !labels.includes("500000"))throw Error("Missing row 500000");
    }
    if(touches)throw Error("DataTable keeps invalidating: "+touches);
  }
  if(loadError)throw Error(loadError);
  if(!loaded)throw Error("Lazy page did not render");
  const target=process.argv[3];
  if(target && ![".ts",".tsx"].some(ext=>read.has("gallery/"+target+ext)))throw Error("Missing "+target);
})().catch(e=>{console.error(e);process.exit(1)});
