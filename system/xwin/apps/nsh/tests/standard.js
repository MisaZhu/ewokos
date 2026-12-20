const assert=require("node:assert/strict");
require("../res/standard.js");
const modules={process:{env:{}}};
installStandard(modules);
const {buffer,path,url,process:guest}=modules;
for(const s of ["","Native Shell","é","猫🙂"]){
  const bytes=buffer.Buffer.from(s);
  for(const encoding of ["utf8","hex","base64"])
    assert.equal(bytes.toString(encoding),Buffer.from(s).toString(encoding));
}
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
