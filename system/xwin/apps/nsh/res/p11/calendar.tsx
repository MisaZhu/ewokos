import { View, mount, signal } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Label, Row, tr } from "./ui";

function App() {
  const today=signal(0),month=signal(0),day=signal(1);
  function jump() {
    today.set((globalThis as any).nativeDaily("today")||0);
    const date=today()||20000101;
    month.set(Math.floor(date/10000)*12+Math.floor(date/100)%100-1);
    day.set(date%100);
  }
  if(!month()) jump();
  const year=Math.floor(month()/12), m=month()%12;
  const leap=year%4===0&&(year%100!==0||year%400===0);
  const lengths=[31,leap?29:28,31,30,31,30,31,31,30,31,30,31];
  const y=year-1;
  const start=(1+y+Math.floor(y/4)-Math.floor(y/100)+Math.floor(y/400)+lengths.slice(0,m).reduce((a,b)=>a+b,0))%7;
  const selected=Math.min(lengths[m],day());
  return <Page compactBelow={525} title={tr("Calendar","日历")}>
    <Row>
      <Button label="<" onPress={()=>month.update(v=>Math.max(12,v-1))}/>
      <Label size={18} text={year+" / "+(m+1)+" / "+selected} style={{flex:1}}/>
      <Button label={tr("Today","今天")} onPress={jump}/>
      <Button label=">" onPress={()=>month.update(v=>Math.min(119999,v+1))}/>
    </Row>
    <Row>{tr("Sun Mon Tue Wed Thu Fri Sat","日 一 二 三 四 五 六").split(" ").map(v=><Label text={v} style={{flex:1,textAlign:"center"}}/>)}</Row>
    {[0,1,2,3,4,5].map(r=><Row key={r}>
      {[0,1,2,3,4,5,6].map(c=>{
        const d=r*7+c-start+1;
        if(d<1||d>lengths[m]) return <View style={{flex:1}}/>;
        const now=today()===year*10000+(m+1)*100+d;
        return <Button label={String(d)+(now?"•":"")} style={{flex:1,paddingHorizontal:0}}
          primary={d===selected} onPress={()=>day.set(d)}/>;
      })}
    </Row>)}
    {!today()&&<Label muted text={tr("Clock unavailable","时钟不可用")}/>}
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
