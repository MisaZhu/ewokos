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
      if(f==="gallery/UPSTREAM.md")continue;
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
  const names=[...app.matchAll(/{ name: "([^"]+)", detail: .*screen:/g)].map(m=>m[1]);
  if(!names.length) throw Error("No demos found");
  const failed=[];
  for(const name of names){
    const result=spawnSync(process.execPath,[__filename,name],{encoding:"utf8",timeout:15000});
    const reason=result.stdout.match(/NSH_UNAVAILABLE (.+)|NSH_LABELS .*?=((?:Type|Syntax|Reference|Range)?Error: [^\n]*)/);
    if(result.status!==0 || reason){
      failed.push(name);
      console.error("FAIL",name,reason?.[1]||reason?.[2]||result.error||result.stderr.trim().slice(-350));
    } else console.log("PASS",name);
  }
  console.log(names.length-failed.length,"of",names.length,"demos loaded. Failed:",failed.join(", "));
  process.exit(failed.length?1:0);
}
let labels=[], next=0;
Object.assign(globalThis,{
  galleryDemo:process.argv[2]||"Switch",
  nativeLog:console.log,nativeIcon(){},nativeClip(){},
  nativeModule:f=>fs.existsSync(path.join(res,f))?fs.readFileSync(path.join(res,f),"utf8"):undefined,
  nativeSignal:()=>next++, nativeTouch(){}, nativeAdd:()=>next++,
  nativeMeasure:(size,s)=>size*s.length/2, nativeCompute(){},nativeBox:()=>[0,0,230,40],
  nativeRect(){},nativeText:(x,y,size,color,s)=>labels.push(s)
});
require(res+"/compiler.js");
require(res+"/api.js");
delete globalThis.setInterval;
require(process.env.BASE_JS||res+"/base.js");
const plot=process.env.PLOT_JS||res+"/plot.js";
if(fs.existsSync(plot))require(plot);
require(process.env.RUNTIME_JS||res+"/runtime.js");
loadApp(nativeModule("gallery/App.tsx"),"gallery/App.tsx");
(async()=>{
  for(let i=0;i<4;i++){
    labels=[];
    runTimers();
    render(1080,850);
    await new Promise(r=>setImmediate(r));
    if (!labels.length) throw Error("Empty frame");
    console.log(i,next,labels.slice(-20));
  }
})().catch(e=>{console.error(e);process.exit(1)});
