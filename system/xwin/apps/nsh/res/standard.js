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
  const {path,buffer:vendor,punycode}=globalThis.standardWeb;
  const {Buffer}=vendor;
  const bytes=(value,encoding)=>typeof value==="string"?Buffer.from(value,encoding):
    ArrayBuffer.isView(value)?Buffer.from(new Uint8Array(value.buffer,value.byteOffset,value.byteLength)):
    value instanceof ArrayBuffer?Buffer.from(new Uint8Array(value)):Buffer.from(value);
  const buffer={...vendor,constants:{MAX_LENGTH:vendor.kMaxLength,MAX_STRING_LENGTH:(1<<29)-24},
    atob(input){
      const text=String(input).replace(/[\t\n\f\r ]/g,"");
      const unpadded=text.length%4===0?text.replace(/={1,2}$/,""):text;
      if(unpadded.length%4===1||/[^a-zA-Z0-9+/]/.test(unpadded))throw TypeError("Invalid base64");
      return Buffer.from(unpadded,"base64").toString("latin1");
    },
    btoa(input){
      const text=String(input);
      if(/[^\x00-\xff]/.test(text))throw TypeError("Expected a binary string");
      return Buffer.from(text,"latin1").toString("base64");
    }};
  const url={
    URL,URLSearchParams,
    domainToASCII:value=>punycode.toASCII(String(value).toLowerCase()),
    domainToUnicode:value=>punycode.toUnicode(String(value).toLowerCase()),
    fileURLToPath(value){
      const parsed=new URL(String(value));
      if(parsed.protocol!=="file:"||parsed.hostname||/%2f/i.test(parsed.pathname))throw TypeError("Invalid file URL");
      return decodeURIComponent(parsed.pathname);
    },
    pathToFileURL(value){
      const parsed=new URL("file:///");
      parsed.pathname=path.resolve(value).replaceAll("%","%25").replaceAll("\\","%5C")
        .replaceAll("\r","%0D").replaceAll("\n","%0A").replaceAll("\t","%09");
      return parsed;
    },
    format(value,{auth=true,unicode=false,search=true,fragment=true}={}){
      const parsed=new URL(String(value));
      if(!auth)parsed.username=parsed.password="";
      if(!search)parsed.search="";
      if(!fragment)parsed.hash="";
      return unicode?parsed.href.replace(parsed.hostname,url.domainToUnicode(parsed.hostname)):parsed.href;
    },
    urlToHttpOptions(value){
      const {protocol,hostname,pathname,href,search,hash,username,password,port}=new URL(String(value));
      const options={protocol,hostname,pathname,href,path:pathname+search};
      if(port)options.port=port;
      if(hash)options.hash=hash.slice(1);
      if(search)options.search=search;
      if(username)options.auth=username+":"+password;
      return options;
    }
  };
  function callback(fn,cb){
    if(typeof cb!=="function")throw TypeError("Expected callback");
    Promise.resolve().then(fn).then(value=>cb(null,value),cb);
  }
  const limit=1024*1024;
  function hash(name,key){
    const algorithm=String(name).toLowerCase().replace("-","");
    if(!["sha1","sha256","sha384","sha512","md5","crc32","crc32c"].includes(algorithm))
      throw TypeError("Unsupported digest");
    const crc=algorithm.startsWith("crc");
    if(crc&&key)throw TypeError("HMAC needs a hash");
    let parts=[],size=0;
    return {
      update(value,encoding){
        if(!parts)throw Error("Digest already called");
        const part=bytes(value,encoding);
        if(size+part.length>limit)throw RangeError("Input too large");
        size+=part.length;
        parts.push(part);
        return this;
      },
      digest(format){
        if(!parts)throw Error("Digest already called");
        const data=Buffer.concat(parts,size);
        parts=null;
        let result;
        if(crc){
          const poly=algorithm==="crc32"?0xedb88320:0x82f63b78;
          let value=-1;
          for(const octet of data){
            value^=octet;
            for(let bit=0;bit<8;bit++)value=(value>>>1)^((value&1)?poly:0);
          }
          result=Buffer.alloc(4);
          result.writeUInt32BE(~value>>>0);
        }else result=Buffer.from(host("digest."+algorithm,data.buffer,key?.buffer));
        return format?result.toString(format):result;
      }
    };
  }
  // libgloss getentropy currently uses a non-cryptographic mixer.
  function noEntropy(){
    throw error("ERR_FEATURE_UNAVAILABLE_ON_PLATFORM","Secure random source unavailable");
  }
  const webcrypto={
    subtle:{async digest(alg,input){
      const name=String(alg?.name??alg).toUpperCase();
      if(!["SHA-1","SHA-256","SHA-384","SHA-512"].includes(name))throw TypeError("Invalid digest");
      return hash(name).update(input).digest().buffer;
    }},
    getRandomValues:noEntropy,randomUUID:noEntropy
  };
  const crypto={
    ...webcrypto,webcrypto,
    // Compatibility only. Gallery displays a session identifier.
    randomUUID:()=>host("uuid"),
    randomBytes:noEntropy,randomFillSync:noEntropy,randomFill:noEntropy,randomInt:noEntropy,
    createHash:algorithm=>hash(algorithm),createHmac:(algorithm,key)=>hash(algorithm,bytes(key))
  };
  for(const type of ["Md5","Sha1","Sha256","Sha384","Sha512","Crc32","Crc32c"])
    crypto[type]=class{
      constructor(){this.state=hash(type);}
      update(value,encoding){this.state.update(value,encoding);return this;}
      digest(encoding){return this.state.digest(encoding);}
    };
  crypto.crypto=crypto;
  const zlib={};
  for(const name of ["gzip","gunzip","deflate","inflate","deflateRaw","inflateRaw"]){
    const sync=zlib[name+"Sync"]=(value,{level=-1,maxOutputLength=limit}={})=>{
      if(!Number.isInteger(level)||level< -1||level>9)throw RangeError("Invalid compression level");
      if(!Number.isSafeInteger(maxOutputLength)||maxOutputLength<0)throw RangeError("Invalid output limit");
      const output=Buffer.from(host(name,bytes(value).buffer,level));
      if(output.length>maxOutputLength)throw RangeError("Output too large");
      return output;
    };
    zlib[name]=(value,options,cb)=>{
      if(typeof options==="function"){cb=options;options=undefined;}
      return callback(()=>sync(value,options),cb);
    };
  }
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
  globalThis.atob??=buffer.atob;
  globalThis.btoa??=buffer.btoa;
  for(const module of [path,url,crypto,zlib,buffer])module.default=module;
  Object.assign(modules,{os,path,url,console,buffer,crypto,zlib,"fs/promises":fs,net,websocket});
  if(!globalThis.Buffer)globalThis.Buffer=Buffer;
  if(!globalThis.crypto)globalThis.crypto=crypto;
};
