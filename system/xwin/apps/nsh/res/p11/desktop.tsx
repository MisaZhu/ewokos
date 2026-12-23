import { View, Text, mount, signal, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Row, Card, Label, colors, tr } from "./ui";

// IDs follow ewwayd's fixed application registry. A button can only ask
// the compositor to activate a registered app, never spawn a command.
const apps=[
  ["Notes","便笺","N","#ad6a1a"], ["Calculator","计算器","=","#395ea0"],
  ["Counter","计数器","+1","#16806a"], ["Palette","调色板","P","#bc4a63"],
  ["Gallery","组件库","G","#7657b3"], ["Gomoku","五子棋","5","#865635"],
  ["Activity","活动监视器","A","#137a80"], ["Files","文件","F","#2972c9"],
  ["Terminal","终端",">_","#223751"], ["Settings","设置","S","#57697f"],
  ["Images","图片","I","#268365"], ["Editor","编辑器","E","#8451a9"],
  ["Calendar","日历","31","#c14853"], ["Network","网络","@","#197a9f"],
  ["Browser","浏览器","B","#235fbe"], ["Media","媒体","M","#a43f77"]
];
const host=(globalThis as any).nativeLauncher;
const name=(id:number)=>tr(apps[id][0],apps[id][1]);

function App(){
  const controls=signal(false),offset=signal(0),msg=signal("");
  const dock=signal([7,0,8,14,9]);
  const state=signal([-1,-1,-1,0]);
  const size=windowSize(),wide=size.width>=720,cols=wide?4:size.width>=490?3:2;
  const rows=Math.max(1,Math.min(4,Math.floor((size.height-212)/80)));
  const count=cols*rows,page=Math.min(offset(),Math.ceil(apps.length/count)-1);
  function refresh(){
    const next=host(-1);
    if(next.join()!==state().join()) state.set(next);
  }
  setInterval(()=>{if(controls())refresh();},1500);
  function toggle(){
    msg.set("");controls.update(v=>!v);
    if(controls()){refresh();setTimeout(refresh,200);}
  }
  function launch(id:number){
    const ok=host(101+id);
    msg.set(ok?name(id):tr("Not available","当前不可用"));
    if(ok) dock.update(list=>[id,...list.filter(i=>i!==id)].slice(0,5));
  }
  function change(i:number,v:number) {
    const ok=host(i+1,Math.max(0,Math.min(100,v)));
    msg.set(ok?"":tr("Unavailable","不可用"));
    if(ok)setTimeout(refresh,200);
  }
  function tile(id:number){
    const item=apps[id];
    return <View key={id} onPress={()=>launch(id)} accessibilityLabel={name(id)}
      class="transition-colors duration-150" style={{flex:1,height:globalThis.p12Active?68:72,borderRadius:14,
        flexDirection:"row",alignItems:"center",paddingHorizontal:wide?14:8,gap:10,backgroundColor:colors().panel}}>
      <View style={{width:40,height:40,backgroundColor:item[3],borderRadius:12,alignItems:"center",justifyContent:"center"}}>
        <Text style={{fontWeight:"bold",fontSize:18,color:"#ffffff"}}>{item[2]}</Text>
      </View>
      <Label text={name(id)} size={wide?17:15} style={{flex:1}}/>
    </View>;
  }
  return <Page title="EwokOS">
    <Row>
      <Label size={wide?20:15} text={controls()?tr("Control Center","控制中心"):tr("Applications","应用程序")} style={{flex:1}}/>
      {!controls()&&apps.length>count&&<Row>
        <Button label="<" disabled={!page} onPress={()=>offset.set(page-1)}/>
        <Label muted text={(page+1)+" / "+Math.ceil(apps.length/count)}/>
        <Button label=">" disabled={(page+1)*count>=apps.length} onPress={()=>offset.set(page+1)}/>
      </Row>}
      <Button primary label={controls()?tr("Apps","应用"):tr("Controls","控制")} onPress={toggle}/>
    </Row>
    <View style={{flex:1,gap:8}}>
      {controls()?<View style={{gap:8}}>
        {[tr("Appearance","外观"),tr("Volume","音量"),tr("Brightness","亮度")].map((title,i)=>{
          const v=state()[i],adjust=i===1||!!state()[3];
          return <Card key={i}><Row>
            <Label text={title} style={{flex:1}}/>
            {v<0?<Label muted text={tr("Unavailable","不可用")}/>:i===0?
            <Row><Button label={tr("Light","浅色")} primary={!v} onPress={()=>change(0,0)}/>
              <Button label={tr("Dark","深色")} primary={!!v} onPress={()=>change(0,1)}/></Row>:
            <Row><Button label="-" disabled={!adjust} onPress={()=>change(i,v-10)}/>
              <Label text={v+"%"}/><Button label="+" disabled={!adjust} onPress={()=>change(i,v+10)}/></Row>}
          </Row></Card>;
        })}
        <Row>
          <Button primary label={tr("Sleep","待机")} onPress={()=>host(4)}/>
          <Button label={name(13)} onPress={()=>launch(13)}/>
          <Button label={name(9)} onPress={()=>launch(9)}/>
        </Row>
      </View>:Array.from({length:rows},(_,r)=><Row key={r}>
        {Array.from({length:cols},(_,c)=>{
          const id=page*count+r*cols+c;
          return id<apps.length?tile(id):<View style={{flex:1}}/>;
        })}
      </Row>)}
    </View>
    <Label muted text={msg()||tr("Dock   ·   Recent apps","程序坞   ·   最近使用")}/>
    <Card style={{padding:8}}><Row>
      {dock().slice(0,wide?5:3).map(id=><Button key={id} label={name(id)} onPress={()=>launch(id)}
        style={{flex:1,paddingHorizontal:3,backgroundColor:colors().bg}}/>)}
      <Button label={controls()?tr("Apps","应用"):tr("Controls","控制")} primary onPress={toggle}/>
    </Row></Card>
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
