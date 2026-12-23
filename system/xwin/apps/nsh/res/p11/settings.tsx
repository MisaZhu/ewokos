import { View, mount, signal } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Label, Row, Card, tr } from "./ui";

const call=(globalThis as any).nativeDaily;
function App() {
  const values=signal([-1,-1,-1,0]),initial=signal<number[]|null>(null);
  function refresh() {
    const next=call("query");
    if(next[0]>=0&&!initial()) initial.set(next);
    if(next.join()!==values().join()) values.set(next);
  }
  // Unlike setInterval, NSH timeouts do not occupy a stable hook slot.
  // Schedule initial queries once so settings replies cannot rearm them.
  const started=signal(false);
  if(!started()){
    started.set(true);
    setTimeout(refresh,20);
    setTimeout(refresh,180);
  }
  setInterval(refresh,750);
  function change(i:number,v:number) {
    call("set",String(i),String(Math.min(100,Math.max(0,v))));
    setTimeout(refresh,160);
  }
  function restore() {
    initial()?.slice(0,3).forEach((v,i)=>{if(v>=0&&v!==values()[i])change(i,v);});
  }
  return <Page title={tr("Desktop settings","桌面设置")}>
    {[tr("Appearance","外观"),tr("Volume","音量"),tr("Brightness","亮度")].map((name,i)=>{
      const v=values()[i];
      return <Card key={i}><Row>
        <Label text={name} style={{flex:1}}/>
        {!initial()?<Label muted text={tr("Loading...","正在加载...")}/>:v<0?<Label muted text={tr("Unavailable","不可用")}/>:i===0?
          <Row><Button label={tr("Light","浅色")} primary={!v} onPress={()=>change(i,0)}/>
          <Button label={tr("Dark","深色")} primary={!!v} onPress={()=>change(i,1)}/></Row>:
          <Row><Label text={v+"%"}/>{(i===1||!!values()[3])&&[-10,10].map(delta=>
            <Button label={delta<0?"-10":"+10"} onPress={()=>change(i,v+delta)}/>)}</Row>}
      </Row></Card>;
    })}
    <Button label={tr("Restore","恢复初始设置")} onPress={restore}/>
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
