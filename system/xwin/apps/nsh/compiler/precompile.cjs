// Build immutable, individually validated JS modules. Do not execute application
// code on the host. The TSX compiler contains the transformation options.
const fs = require("node:fs");
const {createHash} = require("node:crypto");
const {deflateSync} = require("node:zlib");
const vm = require("node:vm");
const sha = data => createHash("sha256").update(data).digest();
const bytes = data => "{"+Array.from(data).join(",")+"}";
const compiler = fs.readFileSync("res/compiler.js");
const context = vm.createContext({});
vm.runInContext(compiler.toString(),context);
console.log("static const unsigned char compiler_sha[]="+bytes(sha(compiler))+";");
for(const name of ["runtime","desktop"]) {
    const source=fs.readFileSync("res/"+name+".js");
    console.log("static const unsigned char "+name+"_js[]="+bytes(Buffer.concat([source,Buffer.from([0])]))+";");
}
const packed=[], entries=[];
let offset=0;
function directory(dir,guest) {
    for(const file of fs.readdirSync(dir).sort()) {
        const path=dir+"/"+file, name=guest+"/"+file;
        if(fs.statSync(path).isDirectory()) { directory(path,name); continue; }
        if(!/\.tsx?$/.test(file)) continue;
        const source=fs.readFileSync(path);
        const code=Buffer.from(context.compileTSX(source.toString()));
        const zipped=deflateSync(code);
        entries.push(`{${JSON.stringify(name)},${bytes(sha(source))},${bytes(sha(code))},${offset},${zipped.length},${code.length}}`);
        packed.push(zipped);
        offset+=zipped.length;
    }
}
if(!process.argv.includes("--source-only")) {
    directory("res","/apps/nsh/res");
    for(const app of ["activity","gomoku","settings","xprocs"])
        directory("../"+app+"/res","/apps/"+app+"/res");
}
console.log("static const unsigned char packed_js[]="+bytes(Buffer.concat([...packed,Buffer.from([0])]))+";");
console.log("static const module_t modules[]={"+entries.concat(["{0}"]).join(",\n")+"};");
