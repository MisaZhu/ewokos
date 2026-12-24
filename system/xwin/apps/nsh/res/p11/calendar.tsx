import { View, mount, signal, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, IconButton, Label, Row, colors, tr } from "@ewok/ui";

const today=signal(0),month=signal(0),day=signal(1);
const names="January February March April May June July August September October November December".split(" ");
function lengths(index){
  const year=Math.floor(index/12);
  const leap=year%4===0&&(year%100!==0||year%400===0);
  return [31,leap?29:28,31,30,31,30,31,31,30,31,30,31];
}
function jump() {
  today.set(globalThis.nativeDaily("today")||0);
  const date=today()||20000101;
  month.set(Math.floor(date/10000)*12+Math.floor(date/100)%100-1);
  day.set(date%100);
}
function shift(n){
  const next=Math.max(12,Math.min(119999,month()+n));
  month.set(next);day.set(Math.min(day(),lengths(next)[next%12]));
}
function select(d){
  const last=lengths(month())[month()%12];
  if(d<1){
    if(month()===12)return;
    shift(-1); d+=lengths(month())[month()%12];
  }else if(d>last){
    if(month()===119999)return;
    shift(1);d-=last;
  }
  day.set(d);
}
function key({key,modifiers}){
  const n=({ArrowLeft:-1,ArrowRight:1,ArrowUp:-7,ArrowDown:7})[key];
  if(n)modifiers.shift?shift(Math.sign(n)):select(day()+n);
  if(key==="t")jump();
}
function App() {
  if(!month()) jump();
  const year=Math.floor(month()/12),m=month()%12,lens=lengths(month()),y=year-1;
  const start=(1+y+Math.floor(y/4)-Math.floor(y/100)+Math.floor(y/400)+lens.slice(0,m).reduce((a,b)=>a+b,0))%7;
  const {height,width}=windowSize(),c=colors(),compact=height<404;
  const gap=compact?2:5,pad=compact?6:12,head=compact?40:48,footer=height>=310?32:0;
  const tile=Math.max(18,Math.floor((height-2*pad-head-24-footer-gap*(footer?8:7))/6));
  const square={height:head,width:head,minWidth:head};
  const week=tr("Sun Mon Tue Wed Thu Fri Sat","日 一 二 三 四 五 六").split(" ");
  const date=year+" / "+(m+1)+" / "+day();
  return <Page title={tr("Calendar","日历")} style={{padding:pad,gap}}>
    <View style={{flexDirection:"row",alignItems:"center",height:head,gap:4}} onKeyDown={key}>
      <Label size={width<510?18:24} text={tr(names[m]+" "+year,year+" 年 "+(m+1)+" 月")}
        style={{flex:1,fontWeight:"bold",numberOfLines:1}}/>
      <IconButton icon="left" label={tr("Previous month","上个月")} style={square} disabled={month()===12} onPress={()=>shift(-1)}/>
      <Button label={tr("Today","今天")} style={{height:head,paddingHorizontal:8}} onPress={jump}/>
      <IconButton icon="right" label={tr("Next month","下个月")} style={square} disabled={month()===119999} onPress={()=>shift(1)}/>
    </View>
    <Row style={{height:24,gap}}>{week.map((v,i)=>
      <Label key={i} size={14} muted text={v} style={{flex:1,textAlign:"center"}}/>)}</Row>
    {[0,1,2,3,4,5].map(r=><Row key={r} style={{gap,height:tile}}>
      {[0,1,2,3,4,5,6].map(i=>{
        const d=r*7+i-start+1;
        if(d<1||d>lens[m])return <View key={i} style={{flex:1}}/>;
        const now=today()===year*10000+(m+1)*100+d,on=d===day();
        const bg=on?c.accent:i===0||i===6?c.panel:c.bg;
        return <Button key={i} label={String(d)} primary={on} onPress={()=>select(d)}
          style={{flex:1,minWidth:1,height:tile,paddingHorizontal:0,backgroundColor:bg,
            borderColor:now?c.accent:bg,borderWidth:now?2:1}}>
          <Label size={compact?15:18} text={String(d)} style={{color:on?c.on_accent:c.ink,fontWeight:on||now?"bold":"normal"}}/>
          {now&&<View style={{position:"absolute",bottom:3,width:5,height:5,borderRadius:3,
            backgroundColor:on?c.on_accent:c.accent,pointerEvents:"none"}}/>}
        </Button>;
      })}
    </Row>)}
    {footer>0&&<Row style={{height:footer}}>
      <Label text={date} style={{flex:1}}/>
      <Label muted text={today()?week[(start+day()-1)%7]:tr("Clock unavailable","时钟不可用")}/>
    </Row>}
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
