import { View, Text, mount, signal, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Row, Card, Label, colors, tr } from "./ui";

// The native registry supplies immutable metadata, never executable paths.
// Snapshot masks and window counts use (wire ID - 1), not the grid position.
const catalog=(globalThis as any).desktopApps;
const host=(globalThis as any).nativeLauncher;
const dispatch=(globalThis as any).desktopAction;
const name=item=>tr(item.en,item.zh);
const has=(mask:number,id:number)=>!!(mask & (1<<(id-1)));

function App(){
  const controls=signal(false),offset=signal(0),msg=signal("");
  // Subscribe from the first timer tick, after the window connection opens.
  // Loading a TSX module must not open a second Wayland stream.
  const desktop=signal(undefined),dockPage=signal(0);
  const managing=signal(false),selection=signal(0);
  const state=signal([-1,-1,-1,0]);
  const size=windowSize(),wide=size.width>=720,cols=wide?4:size.width>=490?3:2;
  const rows=Math.max(1,Math.min(4,Math.floor((size.height-212)/80)));
  const snap=desktop();
  const apps=snap?catalog.filter(a=>has(snap.available,a.id)):catalog;
  const count=cols*rows,page=Math.max(0,Math.min(offset(),Math.ceil(apps.length/count)-1));
  const selected=apps.find(a=>a.id===selection());
  const ids=snap?[...snap.recent,...snap.dock]:[];
  const dock=ids.filter((id,i)=>id && ids.indexOf(id)===i).map(id=>apps.find(a=>a.id===id)).filter(Boolean);
  const capacity=wide?5:size.width>=490?3:2;
  const pages=Math.max(1,Math.ceil(dock.length/capacity)),start=(dockPage()%pages)*capacity;
  setInterval(()=>{
    // Undefined means no event. A disconnect discards stale state and
    // causes the native subscriber to request a fresh snapshot on retry.
    const next=host(5);
    if(next!==undefined){
      if(!next||!next.available) manage(-1);
      desktop.set(next);
    }
  },100);
  function refresh(){
    const next=host(-1);
    if(next.join()!==state().join()) state.set(next);
  }
  setInterval(()=>{if(controls())refresh();},1500);
  function manage(id:number){
    managing.set(id>=0);selection.set(id);msg.set("");
  }
  function toggle(){
    manage(-1);controls.update(v=>!v);
    if(controls()){refresh();setTimeout(refresh,200);}
  }
  function action(item,verb="launch"){
    if(verb!=="launch"&&(!snap||snap!==desktop()))return;
    const ok=dispatch(verb,item.id);
    manage(-1);dockPage.set(0);
    if(!ok) msg.set(tr("Not available","当前不可用"));
  }
  function activate(item){
    if(managing()) manage(item.id);
    else action(item);
  }
  function change(i:number,v:number) {
    const ok=host(i+1,Math.max(0,Math.min(100,v)));
    msg.set(ok?"":tr("Unavailable","不可用"));
    if(ok)setTimeout(refresh,200);
  }
  function tile(item){
    const id=item.id;
    const windows=snap?snap.windows[id-1]:0;
    const status=snap && has(snap.starting,id)?tr("Starting…","启动中…"):
      snap && has(snap.running,id)?tr("Running","运行中")+(windows>1?" × "+windows:""):"";
    return <View key={id} onPress={()=>activate(item)} onLongPress={()=>{if(snap)manage(id);}}
      accessibilityLabel={name(item)}
      class="transition-colors duration-150" style={{flex:1,height:globalThis.p12Active?68:72,borderRadius:14,
        flexDirection:"row",alignItems:"center",paddingHorizontal:wide?14:8,gap:10,
        backgroundColor:colors().panel,borderWidth:selection()===id?2:0,borderColor:colors().focus??colors().accent}}>
      <View style={{width:40,height:40,backgroundColor:colors().icons?colors().accent:item.color,borderRadius:colors().radius,alignItems:"center",justifyContent:"center"}}>
        <Text style={{fontWeight:"bold",fontSize:18,color:colors().icons?colors().on_accent:"#ffffff"}}>{item.badge}</Text>
      </View>
      <View style={{flex:1}}>
        <Label text={name(item)} size={wide?17:15} style={{numberOfLines:1}}/>
        {!!status&&<Label muted text={status} size={14} style={{numberOfLines:1}}/>}
      </View>
    </View>;
  }
  const pinned=!!(selected && snap && has(snap.pinned,selected.id));
  const hint=snap===false?tr("Reconnecting…","正在重新连接…"):
    managing()?(selected?name(selected):tr("Select an app","请选择应用")):
    msg()||tr("Recent apps   ·   Dock","最近使用   ·   程序坞");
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
          {apps.filter(a=>a.key==="network"||a.key==="settings").map(a=>
            <Button key={a.id} label={name(a)} onPress={()=>action(a)}/>)}
        </Row>
      </View>:Array.from({length:rows},(_,r)=><Row key={r}>
        {Array.from({length:cols},(_,c)=>{
          const item=apps[page*count+r*cols+c];
          return item?tile(item):<View style={{flex:1}}/>;
        })}
      </Row>)}
    </View>
    <Label muted text={hint}/>
    <Card style={{padding:8}}><Row>
      {selected&&snap?<Row style={{flex:1}}>
        <Button label={pinned?tr("Unpin","取消固定"):tr("Pin","固定")}
          onPress={()=>action(selected,pinned?"unpin":"pin")}/>
        {selected.multi&&<Button label={tr("New window","新建窗口")} disabled={has(snap.starting,selected.id)}
          onPress={()=>action(selected,"new-window")}/>}
      </Row>:dock.slice(start,start+capacity).map(item=><Button key={item.id} label={name(item)}
        onPress={()=>activate(item)} style={{flex:1,paddingHorizontal:3,backgroundColor:colors().bg}}/>)}
      {!selected&&pages>1&&<Button label=">" onPress={()=>dockPage.set((dockPage()+1)%pages)}/>}
      {controls()?<Button label={tr("Apps","应用")} primary onPress={toggle}/>:
        <Button label={managing()?tr("Done","完成"):tr("Manage","管理")} disabled={!snap&&!managing()}
          primary onPress={()=>manage(managing()?-1:0)}/>}
    </Row></Card>
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
