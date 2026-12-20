const assert=require("node:assert/strict");
require("../res/standard-web.js");
require("../res/standard.js");
const modules={process:{env:{}}};
installStandard(modules);
const {buffer,path,url,process:guest}=modules;
for(const s of ["","Native Shell","é","猫🙂"]){
  const bytes=buffer.Buffer.from(s);
  for(const encoding of ["utf8","hex","base64"])
    assert.equal(bytes.toString(encoding),Buffer.from(s).toString(encoding));
}
for(const enc of ["hex","base64"]){
  const bytes=buffer.Buffer.from("猫🙂");
  assert.deepEqual(buffer.Buffer.from(bytes.toString(enc),enc),bytes);
}
assert.equal(buffer.Buffer.concat([buffer.Buffer.from("hello"),buffer.Buffer.alloc(2,33)]).toString(),"hello!!");
assert.equal(path.join("/tmp","a","../b"),"/tmp/b");
assert.equal(path.basename("/tmp/b"),"b");
const file="/tmp/a b%#中";
assert.equal(url.fileURLToPath(url.pathToFileURL(file)),file);
assert.throws(()=>guest.exit(),{code:"ERR_ACCESS_DENIED"});
let done=false;
guest.nextTick(()=>{done=true;});
assert.equal(done,false);
queueMicrotask(()=>assert.equal(done,true));
assert.throws(()=>guest.spawn("sh",["-c","uname"]),{code:"ERR_ACCESS_DENIED"});
assert.throws(()=>guest.spawn("echo",["bad\ncommand"]),{code:"ERR_ACCESS_DENIED"});
globalThis.nativeStandard=(op,value)=>{
  if(op==="spawn"){
    assert.equal(value,'/bin/echo "Native Shell"');
    return 23;
  }
  assert.equal(op,"finish");
  assert.equal(value,23);
  return {code:0,stdout:"Native Shell",stderr:""};
};
guest.spawn("echo",["Native Shell"],{stdin:"pipe"}).end();

// Exercise the actual handshake parser and frame encoder with an in-memory
// transport. This is not a guest network test.
(async()=>{
  await assert.rejects(modules.net.connect({host:"example.com",port:9876}),{code:"ERR_ACCESS_DENIED"});
  const hash=require("node:crypto").createHash;
  const pending=[];
  let closed=false;
  globalThis.nativeStandard=(name,port,data)=>{
    if(name==="nonce")return Uint8Array.from({length:16},(_,i)=>i+1).buffer;
    if(name==="ws.accept")return Uint8Array.from(hash("sha1").update(new Uint8Array(port)).digest()).buffer;
    assert.equal(port,9877);
    if(name==="tcp.connect")return;
    if(name==="tcp.close"){closed=true;return;}
    if(name==="tcp.read")return Uint8Array.from(pending.splice(0,9)).buffer;
    assert.equal(name,"tcp.write");
    const bytes=new Uint8Array(data);
    if(bytes[0]===71){
      const key=/Sec-WebSocket-Key: (.*)\r/.exec(Buffer.from(data).toString())[1];
      const accept=hash("sha1").update(key+"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64");
      pending.push(...Buffer.from("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "+accept+"\r\n\r\n"));
      return;
    }
    if(bytes[1]===254){
      assert.equal((bytes[2]<<8)|bytes[3],bytes.length-8);
      pending.push(bytes[0],126,bytes[2],bytes[3],...bytes.slice(8).map((b,i)=>b^bytes[4+i%4]));
      return;
    }
    assert.equal(bytes[1],128+bytes.length-6);
    pending.push(bytes[0],bytes.length-6,...bytes.slice(6).map((b,i)=>b^bytes[2+i%4]));
  };
  const ws=await modules.websocket.connect("ws://127.0.0.1:9877/");
  await ws.write("hello");
  assert.equal(await ws.read(),"hello");
  await ws.write(new Uint8Array([0,127,255]));
  assert.deepEqual(await ws.read(),new Uint8Array([0,127,255]));
  for(const length of [125,126,255,256,9000]){
    await ws.write("a".repeat(length));
    assert.equal(await ws.read(),"a".repeat(length));
  }
  await assert.rejects(ws.write("x".repeat(65536)),RangeError);
  await ws.close();
  assert.equal(closed,true);
})().catch(e=>{console.error(e);process.exitCode=1;});
