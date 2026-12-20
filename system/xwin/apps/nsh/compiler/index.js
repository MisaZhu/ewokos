import {transform} from 'sucrase';
import {parse} from 'sucrase/dist/parser/index.js';

// Conditional JSX must not evaluate children (including property reads)
// until their branch is selected. Use the parser's paired context IDs
// instead of scanning nested JS expressions or template literals.
function lazyBranches(code) {
  if (!code.includes("__nshJSX(If,") && !code.includes("ref:") && !code.includes("DataTable") && !code.includes("import.meta") && !code.includes("async")) return code;
  const {tokens}=parse(code,false,false,false);
  const insert=[];
  const text=t=>t && code.slice(t.start,t.end);
  const ends=new Map();
  for(const t of tokens) if(t.contextId!=null) ends.set(t.contextId,t);
  const locals=new Set(), jsxProps=new Set();
  for(let i=0;i<tokens.length;i++) {
    if(text(tokens[i])==="import" && text(tokens[i+1])==="." && text(tokens[i+2])==="meta"){
      insert.push([tokens[i].start,"__nshMeta",tokens[i+2].end]);
    }
    // A standalone async IIFE in a component body runs when mounted.
    // Event handlers run outside reconciliation and still invoke it each time.
    if(text(tokens[i])==="(" && text(tokens[i+1])==="async" && text(tokens[i+2])==="("
       && text(tokens[i+3])===")" && text(tokens[i+4])==="=>" && [";","{"].includes(text(tokens[i-1]))){
      let depth=1,j=i+1;
      while(depth && j<tokens.length){
        const t=text(tokens[j++]);
        if(t==="(")depth++;
        if(t===")")depth--;
      }
      if(text(tokens[j])==="(" && text(tokens[j+1])===")" && text(tokens[j+2])===";"){
        insert.push([tokens[i].start,"__nshMeta.once(()=>"],[tokens[j+1].end,")"]);
      }
    }
    // NSH shorthand ref={local} assigns the mounted handle to a local let.
    if(text(tokens[i])==="let") locals.add(text(tokens[i+1]));
    if(text(tokens[i])==="__nshJSX"){
      let end=i+3;
      while(text(tokens[end])===".")end+=2;
      if(text(tokens[end])==="," && text(tokens[end+1])==="{")jsxProps.add(tokens[end+1].contextId);
    }
    if(jsxProps.has(tokens[i].contextId) && text(tokens[i])==="ref" && text(tokens[i+1])===":" && locals.has(text(tokens[i+2]))
      && [",","}"].includes(text(tokens[i+3]))){
      insert.push([tokens[i+2].start,"__refHandle=>"],[tokens[i+2].end,"=__refHandle"]);
    }
    if(text(tokens[i])!=="__nshJSX")continue;
    let tag=i+2;
    while(text(tokens[tag+1])===".")tag+=2;
    const conditional=text(tokens[tag])==="If";
    if(!conditional && text(tokens[tag])!=="DataTable")continue;
    const end=ends.get(tokens[i+1].contextId),props=tokens[tag+2];
    if(!end || text(props)!=="{") continue;
    const close=ends.get(props.contextId);
    // A visible-range callback may supply new data during layout.
    const deferred=conditional?["else"]:["data","dataStart"];
    for(let k=tag+3;tokens[k].start<close.start;k++) {
      if(tokens[k].contextId===props.contextId && deferred.includes(text(tokens[k])) && text(tokens[k+1])===":"){
        insert.push([tokens[k].start,"get "],[tokens[k].end,"() {return ("]);
        // Omit the colon by replacing it with whitespace.
        insert.push([tokens[k+1].start,"",tokens[k+1].end]);
        let n=k+2;
        while(tokens[n].start<close.start && text(tokens[n])!==",") {
          const t=tokens[n];
          if(["(","{","["].includes(text(t)) && ends.has(t.contextId)) {
            const last=ends.get(t.contextId);
            while(tokens[n].start<last.start)n++;
          }
          n++;
        }
        insert.push([tokens[n].start,")}"]);
      }
    }
    if(!conditional)continue;
    let k=tag+3;
    while(tokens[k].start<close.end)k++;
    if(text(tokens[k])===",") {
      insert.push([tokens[k].end,"()=>["],[end.start,"]"]);
    }
  }
  let result="",at=0;
  for(const [pos,s,next] of insert.sort((a,b)=>a[0]-b[0])){
    result+=code.slice(at,pos)+s;
    at=next??pos;
  }
  return result+code.slice(at);
}
globalThis.compileTSX = src => lazyBranches(transform(src, {
    transforms: ['typescript', 'jsx', 'imports'],
    jsxPragma: '__nshJSX',
    jsxFragmentPragma: 'Fragment',
    production: true
}).code);
