import { mount, signal, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Field, Label, Row, tr } from "./ui";

// Calculator grammar only. Keep the two accumulators separate for precedence.
function solve(s:string) {
  const parts=s.match(/\d+\.?\d*|\.\d+|[-+*/]/g)||[];
  if(!s || parts.join("")!==s) return "Error";
  let sum=0, product=1, op="*", i=0;
  while(i<parts.length) {
    const sign=parts[i]==="-"?(i++,-1):1;
    const value=Number(parts[i++])*sign;
    if(!Number.isFinite(value)) return "Error";
    if(op==="*") product*=value;
    else if(op==="/") product/=value;
    else {sum+=product;product=op==="-"?-value:value;}
    if(i===parts.length) break;
    op=parts[i++];
    if(!"+-*/".includes(op) || i===parts.length) return "Error";
  }
  const answer=sum+product;
  return Number.isFinite(answer)?String(+answer.toPrecision(12)):"Error";
}
function App() {
  const expr=signal(""),done=signal(false);
  function edit(v:string) {
    if(v.length<=24 && /^[-0-9+*/.]*$/.test(v)) {expr.set(v);done.set(false);}
  }
  function press(k:string) {
    if(k==="="){expr.set(solve(expr()));done.set(true);return;}
    const old=expr()==="Error"?"":expr();
    edit(k==="C"?"":k==="⌫"?old.slice(0,-1):(done()&&/[.0-9]/.test(k)?"":old)+k);
  }
  // Reserve the bottom row for real buttons even under a 200% small
  // display. The calculator has 18 keys, so three rows suffice in landscape.
  const {height,width}=windowSize(),small=height<348,short=height<242;
  const rows=short?["789/C⌫","456*0.","123-+="]:small?["789/C","456*⌫","123-","0.+="]:
    ["789/","456*","123-","0.⌫+","C="];
  const gap=short?2:small?4:8,pad=short?3:small?5:12,input=short?34:small?40:54;
  const keyHeight=Math.max(24,Math.min(56,Math.floor((height-2*pad-input)/rows.length)-gap));
  return <Page title={tr("Calculator","计算器")} style={{padding:pad,gap}}>
    <Field value={expr()} placeholder="0" onChange={edit} onSubmit={()=>press("=")} style={{fontSize:short?18:24,height:input,padding:4}}/>
    {rows.map(row=><Row key={row} style={{gap}}>
      {row.split("").map(k=><Button key={k} label={k==="⌫"?"DEL":k}
        style={{flex:1,height:keyHeight,paddingHorizontal:2,minWidth:Math.max(1,Math.min(44,Math.floor(width/row.length)-gap-pad))}}
        primary={k==="="} onPress={()=>press(k)}/>)}
    </Row>)}
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
