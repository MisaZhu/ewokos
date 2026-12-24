// Cases adapted from crates/nsh-js/tests/standard/utilities.rs.
// Only the test image calls this function. Use the guest's own native bridge.
globalThis.checkUtilities=async ({path,url,crypto,zlib,buffer})=>{
  const {Buffer:B}=buffer;
  let count=0;
  function check(label,actual,expected){
    if(JSON.stringify(actual)!==JSON.stringify(expected))
      throw Error(label+" expected "+JSON.stringify(expected)+" got "+JSON.stringify(actual));
    count++;
    nativeLog("NSH_UTIL_OK "+label);
  }
  check("path",[path.join("/workspace","a","..","你好","report.md"),path.relative("/a/b","/a/c/report.md"),
    path.normalize("/a//b/../c"),path.basename("/a/report.md",".md"),path.extname(".gitignore"),
    path.format(path.parse("/workspace/你好/report.test.md")),path.isAbsolute("/a"),path.sep,path.delimiter],
    ["/workspace/你好/report.md","../c/report.md","/a/c","report","","/workspace/你好/report.test.md",true,"/",":"]);
  const u=new url.URL("../你好?q=a+b&q=c%26d#part","https://example.com/a/b/");
  const p=new url.URLSearchParams(u.search);
  const before=p.getAll("q");
  p.set("q","中文 &");
  p.append("empty","");
  check("URL",[u.pathname,before,p.toString(),u.origin,url.domainToASCII("例え.jp"),url.domainToUnicode("xn--r8jz45g.jp")],
    ["/a/%E4%BD%A0%E5%A5%BD",["a b","c&d"],"q=%E4%B8%AD%E6%96%87+%26&empty=","https://example.com","xn--r8jz45g.jp","例え.jp"]);
  const file="/tmp/#% 文件.txt";
  check("fileURL",url.fileURLToPath(url.pathToFileURL(file)),file);
  check("base64",buffer.atob(buffer.btoa("\x00\xff\x80A")),"\x00\xff\x80A");
  const view=B.alloc(6);
  view.writeUInt32BE(0x12345678,1);
  view.subarray(1,5)[0]=0xab;
  check("Buffer view",view.toString("hex"),"00ab34567800");
  const utf=B.from("A中🌍","UTF-16BE");
  check("UTF-16BE",[utf.toString("hex"),utf.toString("utf16be")],["00414e2dd83cdf0d","A中🌍"]);
  const vectors={
    md5:"900150983cd24fb0d6963f7d28e17f72",
    sha1:"a9993e364706816aba3e25717850c26c9cd0d89d",
    sha256:"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
    sha384:"cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7",
    sha512:"ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"
  };
  for(const [alg,expected] of Object.entries(vectors))
    check(alg,crypto.createHash(alg).update("a").update(B.from("bc")).digest("hex"),expected);
  check("empty SHA-256",crypto.createHash("sha256").digest("hex"),"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  check("HMAC",crypto.createHmac("sha256","key").update("The quick brown fox jumps over the lazy dog").digest("hex"),
    "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
  check("CRC32C",new crypto.Crc32c().update("123456789").digest("hex"),"e3069283");
  const backing=Uint8Array.of(255,97,98,99,255);
  check("WebCrypto",B.from(await crypto.webcrypto.subtle.digest("SHA-256",backing.subarray(1,4))).toString("hex"),vectors.sha256);
  for(const name of ["randomBytes","randomFill","randomFillSync","getRandomValues","randomInt"]){
    let failure;
    try{crypto[name](view);}catch(e){failure=e.code;}
    check(name+" fail closed",failure,"ERR_FEATURE_UNAVAILABLE_ON_PLATFORM");
  }
  const source=B.concat([B.from("你好 🌍"),B.from([0,255,128])]);
  check("known gzip",zlib.gunzipSync(B.from("1f8b08000000000002034b4c4a0600c241243503000000","hex")).toString(),"abc");
  for(const [pack,unpack] of [["deflate","inflate"],["deflateRaw","inflateRaw"],["gzip","gunzip"]]){
    const expected="e4bda0e5a5bd20f09f8c8d00ff80";
    check(pack,zlib[unpack+"Sync"](zlib[pack+"Sync"](source)).toString("hex"),expected);
    let calls=0;
    const run=(fn,data)=>new Promise((resolve,reject)=>fn(data,(err,out)=>{calls++;err?reject(err):resolve(out);}));
    const out=await run(zlib[unpack],await run(zlib[pack],source));
    check(pack+" callbacks",[calls,B.isBuffer(out),out.toString("hex")],[2,true,expected]);
  }
  nativeLog("NSH_UTIL_DONE "+count);
};
