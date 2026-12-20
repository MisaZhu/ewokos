// Guest standard modules. Native operations fail explicitly on hosts that
// do not provide the capability (including the DOM-free Node smoke harness).
globalThis.installStandard = modules => {
  const error=(code,detail)=>Object.assign(new Error(detail),{code});
  function host(op,...args){
    if(!globalThis.nativeStandard)throw error("ENOSYS",op+" unavailable on this host");
    return nativeStandard(op,...args);
  }
  // Only these guest executables are enabled. No shell expansion.
  function spawn(command,args=[],opts={}){
    if(!(command==="cat"&&!args.length || command==="echo"&&args.length &&
      args.every(s=>typeof s==="string"&&/^[a-zA-Z0-9_ .,]+$/.test(s))))
      throw error("ERR_ACCESS_DENIED","Only echo and cat are enabled in Gallery");
    const pid=host("spawn",["/bin/"+command,...args].join(" "));
    const listeners={stdout:[],stderr:[],exit:[]};
    let input="",ended=false;
    const timer=opts.timeoutMs?setTimeout(()=>finish(true),opts.timeoutMs):null;
    function finish(stop){
      if(ended)return;
      ended=true;
      if(timer)clearTimeout(timer);
      const result=host("finish",pid,input,stop);
      process.nextTick(()=>{
        for(const key of ["stdout","stderr"])if(result[key]){
          for(const fn of listeners[key])fn(result[key]);
        }
        for(const fn of listeners.exit)fn({code:result.code});
      });
      return result;
    }
    if(opts.stdin!=="pipe")process.nextTick(()=>finish(false));
    return {pid,on(key,listener){listeners[key].push(listener);},
      write(data){if(ended)throw Error("Child has exited");input+=data;},
      end:()=>finish(false),kill:()=>finish(true)};
  }
  const process=modules.process;
  Object.assign(process,{
    platform:"ewokos",arch:"arm64",dataDir:"/tmp/nsh",
    nextTick:(fn,...args)=>Promise.resolve().then(()=>fn(...args)),
    exit(){throw error("ERR_ACCESS_DENIED","Gallery cannot exit the host")},
    run:async(...args)=>spawn(...args).end(),spawn
  });
  const os={platform:()=>process.platform,arch:()=>process.arch,EOL:"\n",homedir:()=>host("home")};
  const path={
    join(...parts){
      const absolute=parts.find(Boolean)?.startsWith("/");
      const stack=[];
      for(const p of parts.join("/").split("/")){
        if(!p || p===".")continue;
        if(p!=="..")stack.push(p);
        else if(stack.length && stack.at(-1)!=="..")stack.pop();
        else if(!absolute)stack.push(p);
      }
      return (absolute?"/":"")+stack.join("/")||".";
    },
    basename:name=>name.split("/").filter(Boolean).pop()||""
  };
  const url={
    pathToFileURL(name){
      if(!name.startsWith("/"))throw TypeError("Expected absolute path");
      const href="file://"+path.join(name).split("/").map(encodeURIComponent).join("/");
      return {href,toString:()=>href};
    },
    fileURLToPath(value){
      const s=value.href??value;
      if(!s.startsWith("file:///")||/%2f/i.test(s))throw TypeError("Invalid file URL");
      return decodeURIComponent(s.slice(7));
    }
  };
  const alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  class Buffer extends Uint8Array {
    static from(value,encoding="utf8"){
      if(typeof value!=="string")return new Buffer(value);
      if(encoding!=="utf8")throw TypeError("Unsupported input encoding");
      const out=[];
      for(const c of value){
        const n=c.codePointAt(0);
        if(n<128)out.push(n);
        else if(n<2048)out.push(192|(n>>6),128|(n&63));
        else if(n<65536)out.push(224|(n>>12),128|((n>>6)&63),128|(n&63));
        else out.push(240|(n>>18),128|((n>>12)&63),128|((n>>6)&63),128|(n&63));
      }
      return new Buffer(out);
    }
    toString(format="utf8"){
      if(format==="hex")return Array.from(this,n=>n.toString(16).padStart(2,"0")).join("");
      if(format==="utf8")return decodeURIComponent(Array.from(this,n=>"%"+n.toString(16).padStart(2,"0")).join(""));
      if(format!=="base64")throw TypeError("Unsupported output encoding");
      let out="";
      for(let i=0;i<this.length;i+=3){
        const n=this[i]<<16|this[i+1]<<8|this[i+2];
        out+=alphabet[n>>18]+alphabet[(n>>12)&63]+(i+1<this.length?alphabet[(n>>6)&63]:"=")+(i+2<this.length?alphabet[n&63]:"=");
      }
      return out;
    }
  }
  const crypto={
    randomUUID:()=>host("uuid"),
    createHash(algorithm){
      if(algorithm!=="sha256")throw TypeError("Unsupported digest");
      const data=[];
      return {update(value){for(const n of Buffer.from(value))data.push(n);return this;},
        digest(format){const bytes=new Buffer(host("sha256",new Buffer(data).buffer));return format?bytes.toString(format):bytes;}};
    }
  };
  const zlib={gzipSync:data=>new Buffer(host("gzip",Buffer.from(data).buffer)),
    gunzipSync:data=>new Buffer(host("gunzip",Buffer.from(data).buffer))};
  const stat=async(name,method="stat")=>{
    const meta=host(method,name);
    // EwokOS stat has no birth time. Report the Unix epoch as unknown.
    return {...meta,isFile:()=>(meta.mode&0xf000)===0x8000,
      isDirectory:()=>(meta.mode&0xf000)===0x4000,isSymbolicLink:()=>false,
      mtime:new Date(meta.mtimeMs),atime:new Date(meta.atimeMs),birthtime:new Date(0),birthtimeMs:0};
  };
  const fs={
    stat,lstat:name=>stat(name,"lstat"),
    async readlink(name){await stat(name);throw error("EINVAL","No symbolic link");},
    async readFile(name,encoding){
      const data=new Buffer(host("readFile",name));
      return encoding?data.toString(encoding):data;
    },
    async writeFile(name,data){host("writeFile",name,Buffer.from(data).buffer);},
    async readdir(name,options){
      const names=host("readdir",name);
      if(!options?.withFileTypes)return names;
      return Promise.all(names.map(async entry=>({name:entry,...await stat(path.join(name,entry))})));
    }
  };
  for(const method of ["mkdir","rmdir","unlink","rename","exists"])
    fs[method]=async(...args)=>host(method,...args);
  const net={connect:async options=>host("connect",options)};
  const websocket={connect:async uri=>host("websocket",uri)};
  if(!console.info)console.info=console.log;
  Object.assign(modules,{os,path,url,console,buffer:{Buffer},crypto,zlib,"fs/promises":fs,net,websocket});
  if(!globalThis.Buffer)globalThis.Buffer=Buffer;
  if(!globalThis.crypto)globalThis.crypto=crypto;
};
