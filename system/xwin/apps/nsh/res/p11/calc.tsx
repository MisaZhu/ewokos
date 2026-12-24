import { View, Scroll, mount, signal, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Field, IconButton, Label, Row, colors, tr } from "@ewok/ui";

// Evaluate numbers and four operators only. Exponents are accepted so a large
// or small previous result can be reused without losing its numeric meaning.
function solve(s:string) {
  const parts=s.match(/(?:\d+\.?\d*|\.\d+)(?:e[-+]?\d+)?|[-+*/]/g)||[];
  if(!s || parts.join("")!==s) return "";
  let sum=0, product=1, op="*", i=0;
  while(i<parts.length) {
    const sign=parts[i]==="-"?(i++,-1):1;
    const value=Number(parts[i++])*sign;
    if(!Number.isFinite(value)) return "";
    if(op==="*") product*=value;
    else if(op==="/") product/=value;
    else {sum+=product;product=op==="-"?-value:value;}
    if(i===parts.length) break;
    op=parts[i++];
    if(!"+-*/".includes(op) || i===parts.length) return "";
  }
  const answer=sum+product;
  return Number.isFinite(answer)?String(+answer.toPrecision(12)):"";
}
const expr=signal(""),done=signal(false),entries=signal([]),history=signal(false);
const status=signal("");
const square={width:44,minWidth:44,height:44};
function edit(v:string) {
  if(v.length>24||!/^[e0-9+*/.\-]*$/.test(v)){
    status.set(tr("Use up to 24 digits and operators","限 24 个数字与运算符"));return;
  }
  expr.set(v);done.set(false);status.set("");
}
function press(k:string) {
  const old=expr();
  if(k==="="){
    const value=solve(old);
    if(!value){status.set(tr("Invalid expression","表达式无效"));return;}
    if(!done())entries.set([{old,value},...entries().slice(0,29)]);
    status.set(old+" =");expr.set(value);done.set(true);return;
  }
  edit(k==="C"?"":k==="DEL"?old.slice(0,-1):(done()&&/[.0-9]/.test(k)?"":old)+k);
}
function copy(value){
  status.set(globalThis.nativeDaily("copy",value)?tr("Copied","已复制"):tr("Copy failed","复制失败"));
}
function shortcut({key,modifiers}){
  if(modifiers.control){
    if(key==="h")history.set(!history());
    if(key==="c"&&expr())copy(expr());
    return;
  }
  if(key==="escape"){history.set(false);return;}
  if(history())return;
  if(key==="enter")press("=");
  else if(key==="\b"||key==="\x7f")press("DEL");
  else if(key==="c")press("C");
  else if(/^[0-9+*/.=\-]$/.test(key))press(key);
}
function App() {
  const {height,width}=windowSize(),small=height<348,short=height<242;
  const rows=short?["789/Cd","456*0.","123-+="]:small?["789/C","456*d","123-","0.+="]:
    ["789/","456*","123-","0.d+","C="];
  const gap=short?2:small?4:8,pad=short?3:small?5:12,input=short?34:small?40:54;
  const c=colors(),main=small?input:input+20;
  const keyHeight=Math.floor((height-2*pad-main)/rows.length)-gap;
  const mini={width:Math.min(44,input),minWidth:Math.min(44,input),height:input};
  const digits=Math.max(1,expr().length);
  const size=Math.max(13,Math.min(short?20:28,Math.floor((width-124)*1.55/digits)));
  return <Page title={tr("Calculator","计算器")} style={{padding:pad,gap}}>
    <View onKeyDown={shortcut} captureKeys={["enter","escape"]} style={{height:main,gap:0}}>
      {!small&&<Label size={14} muted text={status()||tr("Expression","算式")} style={{height:20,numberOfLines:1}}/>}
      <Row style={{gap}}>
        <Field testID="expression" value={expr()} placeholder="0" onChange={edit} onSubmit={()=>press("=")}
          style={{flex:1,fontSize:size,height:input,padding:4,backgroundColor:c.bg,borderWidth:0}}/>
        <IconButton label={tr("Copy","复制")} icon={status()===tr("Copied","已复制")?"check":"copy"}
          disabled={!expr()} onPress={()=>copy(expr())} style={mini}/>
        <IconButton label={tr("History","历史")} icon="clock" onPress={()=>{status.set("");history.set(true);}} style={mini}/>
      </Row>
    </View>
    {history()?<View style={{flex:1,gap:4}}>
      <Row>
        <Label text={status()||tr("History","历史")} style={{flex:1}}/>
        <Button label={tr("Clear","清除")} disabled={!entries().length} onPress={()=>{status.set("");entries.set([]);}}/>
        <IconButton label={tr("Close","关闭")} icon="close" style={square} onPress={()=>history.set(false)}/>
      </Row>
      <Scroll touchScroll style={{flex:1}}>
        {!entries().length&&<Label muted text={tr("No calculations yet","暂无计算记录")}/>}
        {entries().map(({old,value},i)=><Row key={i} style={{height:62}}>
          <Button label={old} onPress={()=>{edit(old);history.set(false);}} style={{height:58,flex:1}}>
            <View style={{flex:1}}><Label size={14} text={old} muted/><Label text={"= "+value}/></View>
          </Button>
          <IconButton label={tr("Copy result","复制结果")} icon="copy" style={square} onPress={()=>copy(value)}/>
        </Row>)}
      </Scroll>
    </View>:rows.map(row=><Row key={row} style={{gap}}>
      {row.split("").map(k=>{
        const label=k==="d"?"DEL":k,operator="+-*/".includes(k);
        const broken=small&&status()===tr("Invalid expression","表达式无效");
        return <Button key={k} label={label} primary={k==="="} onPress={()=>press(label)}
          style={{flex:1,height:keyHeight,paddingHorizontal:0,minWidth:1,
            ...(k==="="?{}:{backgroundColor:operator?c.bg:c.panel,borderColor:operator?c.border:c.panel})}}>
          <Label text={k==="="&&broken?tr("Error","错误"):label}
            size={k==="d"||broken?14:short?17:21} style={{fontWeight:operator||k==="="?"bold":"normal",
              color:k==="="?c.on_accent:operator?c.accent:c.ink}}/>
        </Button>;
      })}
    </Row>)}
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
