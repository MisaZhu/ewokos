import { View, mount, signal } from "nsh";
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
  return <Page title={tr("Calculator","计算器")}>
    <Field value={expr()} placeholder="0" onChange={edit} onSubmit={()=>press("=")} style={{fontSize:24,height:54}}/>
    {["789/","456*","123-","0.⌫+","C="].map(row=><Row key={row}>
      {row.split("").map(k=><Button key={k} label={k==="⌫"?"DEL":k} style={{flex:1}} primary={k==="="} onPress={()=>press(k)}/>)}
    </Row>)}
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
