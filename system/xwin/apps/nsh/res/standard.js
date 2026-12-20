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
    if(!(command==="cat"&&!args.length || command==="echo"&&
      args.every(s=>typeof s==="string"&&/^[^"\x00-\x1f\x7f]*$/.test(s))))
      throw error("ERR_ACCESS_DENIED","Only echo and cat are enabled in Gallery");
    // EwokOS echo writes argv[1] alone. Its command-line parser preserves
    // double-quoted spaces. The allowlist above excludes quote characters.
    const line=command==="echo"?'/bin/echo "' + args.join(" ") + '"':"/bin/cat";
    if(Buffer.byteLength(line)>200)throw RangeError("Command too long");
    const pid=host("spawn",line);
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
          const pieces=opts.lines?result[key].match(/[^\n]*\n|[^\n]+$/g):[result[key]];
          for(const piece of pieces)for(const fn of listeners[key])fn(piece);
        }
        for(const fn of listeners.exit)fn({code:result.code});
      });
      return result;
    }
    if(opts.stdin!=="pipe")process.nextTick(()=>finish(false));
    return {pid,on(key,listener){listeners[key].push(listener);},
      write(data){if(ended)throw Error("Child has exited");input+=typeof data==="string"?data:Buffer.from(data).toString();},
      end(data){if(data!=null)this.write(data);return finish(false);},kill:()=>finish(true)};
  }
  const process=modules.process;
  Object.assign(process,{
    platform:"ewokos",arch:"arm64",dataDir:"/tmp/nsh",
    nextTick:(fn,...args)=>Promise.resolve().then(()=>fn(...args)),
    exit(){throw error("ERR_ACCESS_DENIED","Gallery cannot exit the host")},
    run:async(command,args,opts={})=>spawn(command,args,opts).end(opts.input),spawn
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
    static alloc(size,fill=0){
      if(!Number.isSafeInteger(size)||size<0)throw RangeError("Invalid size");
      return new Buffer(size).fill(fill);
    }
    static isBuffer(value){return value instanceof Buffer;}
    static byteLength(data,encoding){return Buffer.from(data,encoding).length;}
    static concat(parts,length=parts.reduce((size,p)=>size+p.length,0)){
      const out=Buffer.alloc(length);
      let pos=0;
      for(const p of parts){
        if(pos>=length)break;
        out.set(p.subarray(0,length-pos),pos);
        pos+=p.length;
      }
      return out;
    }
    static from(value,encoding="utf8"){
      if(typeof value!=="string")return new Buffer(value);
      if(encoding==="hex"){
        const pairs=value.match(/^(?:[0-9a-f]{2})+/i)?.[0]||"";
        return new Buffer((pairs.match(/../g)||[]).map(pair=>parseInt(pair,16)));
      }
      if(encoding==="base64"){
        let bits=0,acc=0;
        const bytes=[];
        for(const c of value){
          if(c==="=")break;
          const digit=alphabet.indexOf(c);
          if(digit<0)continue;
          acc=(acc<<6)|digit;
          bits+=6;
          if(bits>=8){bits-=8;bytes.push((acc>>>bits)&255);}
        }
        return new Buffer(bytes);
      }
      if(encoding!=="utf8" && encoding!=="utf-8")throw TypeError("Unsupported input encoding");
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
      if(format==="utf8"||format==="utf-8")return decodeURIComponent(Array.from(this,n=>"%"+n.toString(16).padStart(2,"0")).join(""));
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
      if(typeof encoding==="object")encoding=encoding?.encoding;
      return encoding?data.toString(encoding):data;
    },
    async writeFile(name,data,options){
      host("writeFile",name,Buffer.from(data,typeof options==="string"?options:options?.encoding).buffer);
    },
    async appendFile(name,data,options){
      const bytes=Buffer.from(data,typeof options==="string"?options:options?.encoding);
      const old=host("exists",name)?new Buffer(host("readFile",name)):new Buffer(0);
      host("writeFile",name,Buffer.concat([old,bytes]).buffer);
    },
    async copyFile(source,target){host("writeFile",target,host("readFile",source));},
    async mkdir(name,options){
      if(options?.recursive && name.startsWith(process.dataDir+"/")){
        let dir=process.dataDir;
        for(const entry of name.slice(dir.length+1).split("/"))host("mkdir",dir+="/"+entry);
      }else host("mkdir",name);
    },
    async rm(name,options){
      if(options?.force && !host("exists",name))return;
      if(!(await stat(name)).isDirectory())return host("unlink",name);
      if(!options?.recursive)throw error("EISDIR","Use recursive for directories");
      for(const entry of host("readdir",name))await fs.rm(name+"/"+entry,options);
      host("rmdir",name);
    },
    async readdir(name,options){
      const names=host("readdir",name);
      if(!options?.withFileTypes)return names;
      return Promise.all(names.map(async entry=>({name:entry,...await stat(path.join(name,entry))})));
    }
  };
  for(const method of ["rmdir","unlink","rename","exists"])
    fs[method]=async(...args)=>host(method,...args);
  const net={
    async connect({host:address,port}){
      if(address!=="127.0.0.1" || !Number.isInteger(port) || port<1024 || port>65535)
        throw error("ERR_ACCESS_DENIED","Expected an unprivileged guest loopback port");
      host("tcp.connect",port);
      let closed=false;
      return {
        close(){if(!closed){closed=true;host("tcp.close",port);}},
        async write(msg){
          if(closed)throw Error("Socket closed");
          host("tcp.write",port,Buffer.from(msg).buffer);
        },
        async read(n=8192){
          if(closed)throw Error("Socket closed");
          const data=host("tcp.read",port,n);
          return data===null?null:new Buffer(data);
        }
      };
    }
  };
  // RFC 6455 subset for the local echo demo: unfragmented frames up to 65535 bytes.
  async function connect(uri){
    const match=/^ws:\/\/127\.0\.0\.1:(\d{1,5})(\/[^\s#\x00-\x1f]*)?$/.exec(uri);
    if(!match)throw error("ERR_ACCESS_DENIED","Expected loopback URL");
    const port=Number(match[1]);
    const socket=await net.connect({host:"127.0.0.1",port});
    const pending=[];
    async function take(n){
      while(pending.length<n){
        const buf=await socket.read(2048);
        if(!buf)throw Error("WebSocket peer closed");
        pending.push(...buf);
      }
      return new Buffer(pending.splice(0,n));
    }
    try{
      const nonce=new Buffer(host("nonce")).toString("base64");
      const challenge=Buffer.from(nonce+"258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
      const expected=new Buffer(host("ws.accept",challenge.buffer)).toString("base64");
      await socket.write("GET "+(match[2]||"/")+" HTTP/1.1\r\nHost: 127.0.0.1:"+port+"\r\nUpgrade: websocket\r\n"+
        "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: "+nonce+"\r\n\r\n");
      let header="";
      while(!header.endsWith("\r\n\r\n")){
        if(header.length>=4096)throw Error("Oversized response headers");
        header+=String.fromCharCode((await take(1))[0]);
      }
      if(!/^HTTP\/1\.1 101 /.test(header)||!/^Upgrade:\s*websocket\s*$/im.test(header)||
        !/^Connection:.*\bupgrade\b/im.test(header)||/^Sec-WebSocket-Accept: *([^\r\n]+)/im.exec(header)?.[1]!==expected)
        throw Error("Rejected WebSocket upgrade");
    }catch(e){socket.close();throw e;}
    async function frame(op,data){
      const body=Buffer.from(data);
      if(body.length>65535)throw RangeError("WebSocket frame too large");
      const size=body.length<126?[128|body.length]:[254,body.length>>8,body.length&255];
      const mask=new Buffer(host("nonce")).slice(0,4);
      await socket.write(Buffer.concat([new Buffer([128|op,...size]),mask,body.map((v,i)=>v^mask[i%4])]));
    }
    return {
      write:msg=>frame(typeof msg==="string"?1:2,msg),
      async read(){
        for(let i=0;i<8;i++){
          let [first,len]=await take(2);
          if((first&240)!==128 || len>126 || (first>=136 && len===126))throw Error("Unsupported WebSocket frame");
          if(len===126){
            const [hi,lo]=await take(2);
            len=hi*256+lo;
            if(len<126)throw Error("Non-canonical length");
          }
          const payload=await take(len);
          if(first===129)return payload.toString();
          if(first===130)return new Uint8Array(payload);
          if(first===137)await frame(10,payload);
          else if(first!==138)throw Error("WebSocket closed");
        }
        throw Error("No data frame");
      },
      async close(){try{await frame(8,[3,232]);}finally{socket.close();}}
    };
  }
  const websocket={connect};
  if(!globalThis.WebSocket)globalThis.WebSocket=class WebSocket{
    constructor(uri){
      connect(uri).then(socket=>{
        this.socket=socket;
        if(this.closed)this.close();
        else this.onopen?.();
      }).catch(e=>this.onerror?.(e));
    }
    send(msg){
      this.socket.write(msg).then(()=>this.socket.read()).then(value=>{
        const data=this.binaryType==="arraybuffer"&&typeof value!=="string"?value.buffer:value;
        if(!this.closed)this.onmessage?.({data});
      }).catch(e=>this.onerror?.(e));
    }
    close(){
      this.closed=true;
      const socket=this.socket;
      this.socket=null;
      socket?.close().catch(e=>this.onerror?.(e)).finally(()=>this.onclose?.());
    }
  };
  if(!console.info)console.info=console.log;
  Object.assign(modules,{os,path,url,console,buffer:{Buffer},crypto,zlib,"fs/promises":fs,net,websocket});
  if(!globalThis.Buffer)globalThis.Buffer=Buffer;
  if(!globalThis.crypto)globalThis.crypto=crypto;
};
