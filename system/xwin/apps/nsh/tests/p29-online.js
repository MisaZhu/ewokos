// Use the NSH interpreter and controlled backend responses for outcomes a
// virtio Ethernet guest cannot provide. The QMP test covers real HTTP and IP.
const assert=require("node:assert/strict"),fs=require("node:fs");
const app=process.argv[2];
if(!app){
  for(const name of ["network","browser"])
    require("node:child_process").execFileSync(process.execPath,[__filename,name],{stdio:"inherit"});
  console.log("PASS P29 Wi-Fi selection, polling, credential handling, retries and reader navigation");
  return;
}
let nodes,poll,target,timer;
const aps=[{ssid:"Weak",auth:"WPA2",rssi:-83},{ssid:"Strong",auth:"WPA3",rssi:-40}];
let wifi={state:"Wi-Fi   disconnected",available:1,rows:aps,message:"",address:"IP   Offline"};
let requests=0,reader={},attempts=0;
function service(action,...args){
  if(app==="network"){
    if(action===2){
      assert.deepEqual(args,["Strong","testpass"]);
      requests++;
      return wifi={...wifi,pending:1,message:"Connecting..."};
    }
    assert.equal(args.length,0,"poll must never transmit credentials");
    return wifi;
  }
  if(action===1){
    const url=args[0];
    if(url==="about:home")return reader={url,rows:[{link:0,text:"Getting started"}],total:1};
    assert.equal(url,"/test");
    attempts++;
    if(attempts===1)return reader={url,rows:[],back:1,message:"Unable to load page. Check the address and connection."};
    return reader={url,rows:[{link:-1,text:"First"}],total:9,next:1,back:1};
  }
  if(action===2)return service(1,"about:home");
  assert.equal(action,5);
  return reader={...reader,rows:[{link:-1,text:"Last"}],next:0,prev:8};
}
Object.assign(globalThis,{
  nativeWayland:true,p11Dark:false,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>size*s.length,
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return target;},inspectGalleryFrame(list){nodes=list;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  setInterval(fn){poll=fn;},setTimeout(fn){timer=fn;},p11Service:service
});
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule(app+".tsx"),app+".tsx");
const draw=()=>render(880,640);
const field=()=>nodes.find(n=>n.type==="Input");
const button=label=>nodes.find(n=>n.props.accessibilityLabel===label);
const tap=label=>{assert(button(label),label);button(label).props.onPress();draw();};
const text=label=>assert(nodes.some(n=>n.label===label),label);
const type=value=>{nshCommit("",2);nshCommit(value,0);draw();};
draw();
if(app==="network"){
  assert(button("Strong").id<button("Weak").id);
  tap("Strong");timer();draw();
  assert(field().props.masked);
  type("tiny");tap("Connect");
  text("Use a passphrase of 8–63 bytes");
  assert.equal(requests,0);
  assert.equal(field().value,"");
  type("testpass");poll();draw();
  assert.equal(nshCopyText(),null);
  tap("Connect");text("Connecting...");
  assert.equal(field().value,"");
  wifi={...wifi,pending:0,message:"Connection not confirmed. Check the adapter and passphrase."};
  poll();draw();text(wifi.message);
  type("testpass");tap("Connect");
  assert.equal(requests,2);
  wifi={...wifi,pending:0,message:"Wi-Fi connected"};
  poll();draw();text(wifi.message);
  tap("Weak");timer();draw();type("anotherpass");poll();draw();
  assert.equal(field().value,"anotherpass");
  wifi={...wifi,rows:[aps[1]]};poll();draw();
  assert.equal(field().value,"");
  wifi={...wifi,rows:[],available:0,address:"IP   10.0.2.15"};
  poll();draw();text("Wi-Fi adapter unavailable");text(wifi.address);
  assert(!field());
}else{
  keyEvent(76,true,false,true);keyEvent(76,false,false,true);draw();
  assert(nshEditor());
  type("http://name@host");tap("Go");text("Enter an address without credentials");
  assert.equal(attempts,0);
  type("/test");tap("Go");text("Page unavailable");
  tap("Retry");text("First");tap("Next");text("Last");text("2 / 2");
  tap("Back");assert(button("Getting started"));
  tap("Forward");text("First");assert.equal(attempts,3);
}
