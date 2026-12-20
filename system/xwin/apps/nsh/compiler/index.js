import {transform} from 'sucrase';
import {parse} from 'sucrase/dist/parser/index.js';

// Conditional JSX must not evaluate children (including property reads)
// until their branch is selected. Use the parser's paired context IDs
// instead of scanning nested JS expressions or template literals.
function lazyBranches(code) {
  if (!code.includes("__nshJSX(If,")) return code;
  const {tokens}=parse(code,false,false,false);
  const insert=[];
  const text=t=>t && code.slice(t.start,t.end);
  const ends=new Map();
  for(const t of tokens) if(t.contextId!=null) ends.set(t.contextId,t);
  for(let i=0;i<tokens.length;i++) {
    if(text(tokens[i])!=="__nshJSX" || text(tokens[i+2])!=="If") continue;
    const end=ends.get(tokens[i+1].contextId),props=tokens[i+4];
    if(!end || text(props)!=="{") continue;
    const close=ends.get(props.contextId);
    for(let k=i+5;tokens[k].start<close.start;k++) {
      if(tokens[k].contextId===props.contextId && text(tokens[k])==="else" && text(tokens[k+1])===":"){
        insert.push([tokens[k].start,"get "],[tokens[k].end,"() {return "]);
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
        insert.push([tokens[n].start,"}"]);
      }
    }
    let k=i+5;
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
