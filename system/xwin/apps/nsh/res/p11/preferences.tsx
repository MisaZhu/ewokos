// Settings never predicts a successful mutation. Read back the shell snapshot
// after each write and keep only pending shortcut text on the client.
import { View, Scroll, signal } from "nsh";
import { Button, IconButton, Label, ListItem, Field, Row, Card, Progress, tr, colors, metrics } from "@ewok/ui";

const call=globalThis.nativeDaily;
export const snapshot=signal(null);
const notice=signal(""), editing=signal(-1), draft=signal("");
let original=null;
const unit={height:44,paddingHorizontal:6};
const square={width:44,height:44};
export function refresh(){
  const next=call("prefs");
  if(next){
    if(!original)original=next;
    // No setting renders seconds. Avoid rebuilding the editor every tick.
    if(next.uptime>=0)next.uptime-=next.uptime%60;
    if(JSON.stringify(next)!==JSON.stringify(snapshot()))snapshot.set(next);
  }
}
export function resetEditor(){
  notice.set("");
  editing.set(-1);
  draft.set("");
}
function result(ok){
  notice.set(ok?"":tr("Change rejected. Check the service and try again.","操作未生效，请检查服务后重试。"));
  refresh();
  setTimeout(refresh,200);
}
function change(field,value=0){
  result(call("pref",field,String(value)));
}
function Hint({text}){
  return <Label muted size={metrics.caption} text={text}/>;
}
function Pair({name,value}){
  return <Row style={{minHeight:36}}>
    <Label muted text={name}/>
    <Label text={String(value)} style={{flex:1,textAlign:"right"}}/>
  </Row>;
}
function Choice({title,labels,field,value,width}){
  const columns=Math.max(1,Math.min(labels.length,Math.floor((width-40)/(104*(globalThis.p12Font||100)/100))));
  const rows=Math.ceil(labels.length/columns);
  const count=Math.ceil(labels.length/rows);
  return <Card style={{gap:8}}>
    <Label text={title} style={{height:28,fontWeight:"bold"}}/>
    {Array.from({length:rows},(_,r)=><Row key={r}>
      {labels.slice(r*count,r*count+count).map((name,k)=>{
        const i=r*count+k;
        return <Button key={i} label={name} primary={value===i} style={{...unit,flex:1}}
          onPress={()=>{if(i!==value)change(field,i);}}/>;
      })}
    </Row>)}
  </Card>;
}
function Desktop({prefs:p,navigate,width}){
  const count=p.apps.filter(a=>a.pinned).length;
  return <View style={{gap:12}}>
    <Choice title={tr("Interaction mode","交互模式")} labels={[tr("Hybrid","混合"),tr("Desktop","桌面"),tr("Tablet","平板")]}
      field="profile" value={p.profile} width={width}/>
    <Hint text={tr("Switching mode resets the layout of all workspaces.","切换模式会重置全部工作区的窗口布局。")}/>
    <Choice title={tr("Top bar","顶栏")} labels={[tr("Date + time","日期与时间"),tr("Time","时间")]}
      field="clock" value={p.clock} width={width}/>
    <Choice title={tr("Motion","动效")} labels={[tr("Standard","标准"),tr("Reduced","减少动效")]}
      field="reduced" value={+!!colors().reduced} width={width}/>
    <Card>
      <Pair name="Dock" value={p.profile===1?tr("Auto-hide","自动隐藏"):tr("Always visible","始终显示")}/>
      <ListItem label={tr("Pinned apps","固定应用")} icon="grid" detail={String(count)}
        style={unit} onPress={()=>navigate("apps")}/>
    </Card>
  </View>;
}
function Workspace({prefs:p,width}){
  return <View style={{gap:12}}>
    <Choice title={tr("Layout","窗口布局")} labels={[tr("Floating","浮动"),tr("Tiled","平铺"),tr("Scroll","滚动"),tr("Smart","智能")]}
      field="layout" value={p.layout} width={width}/>
    <Card>
      <Row>
        <Label text={tr("Spaces","工作区数量")} style={{flex:1}}/>
        <IconButton label={tr("Remove last","减少工作区")} icon="minus" style={square}
          disabled={p.spaces<=1} onPress={()=>change("spaces",p.spaces-1)}/>
        <Label text={String(p.spaces)}/>
        <IconButton label={tr("Add space","增加工作区")} icon="plus" style={square}
          disabled={p.spaces>=10} onPress={()=>change("spaces",p.spaces+1)}/>
      </Row>
      <Hint text={tr("Switch workspace","切换工作区")}/>
      {Array.from({length:Math.ceil(p.spaces/5)},(_,r)=><Row key={r}>
        {Array.from({length:Math.min(5,p.spaces-r*5)},(_,k)=>{
          const i=r*5+k+1;
          return <Button key={i} label={String(i)} style={square}
            primary={p.workspace===i} onPress={()=>change("workspace",i)}/>;
        })}
      </Row>)}
    </Card>
  </View>;
}
function InputPage({prefs:p,navigate,width}){
  let field;
  function toggle(){
    if(p.keyboard)change("keyboard",0);
    else {
      field?.focus();
      setTimeout(()=>change("keyboard",1),100);
    }
  }
  return <View style={{gap:12}}>
    <Choice title={tr("Input source","输入法")} labels={["English",tr("Pinyin","拼音")]} field="ime" value={p.ime} width={width}/>
    <Card>
      <Label text={tr("On-screen keyboard","屏幕键盘")}/>
      <Field testID="p25-input" ref={r=>{field=r;}} onKeyPress={e=>{if(e.modifiers?.control&&e.key===",")navigate("");}} placeholder={tr("Try typing here","点此试打")} style={{height:44}}/>
      <Button label={p.keyboard?tr("Hide keyboard","隐藏键盘"):tr("Show keyboard","显示键盘")}
        onPress={toggle} style={unit}/>
      <Hint text={tr("The keyboard requires an active text field.","软键盘需要输入框获得焦点。")}/>
    </Card>
    <Button label={tr("Touch and window controls","触控与窗口按钮")} icon="settings" style={unit} onPress={()=>navigate("display")}/>
  </View>;
}
function Shortcuts({prefs:p,navigate}){
  const key=p.keys.find(item=>item.id===editing());
  function save(){
    const binding=draft().trim();
    if(!binding||!call("shortcut",String(key.id),binding)){
      notice.set(tr("Check the keys, conflicts and write access.","请检查按键格式、冲突和写入权限。"));
      return;
    }
    resetEditor();
    refresh();
  }
  if(key)return <Card>
    <Label text={key.label} size={20}/>
    <Hint text={tr("Enter a chord, for example Alt+U","输入组合键，例如 Alt+U")}/>
    <Field testID="p25-binding" value={draft()} maxLength={40} style={{height:44}}
      onChange={draft.set} onSubmit={save} onKeyPress={e=>{if(e.modifiers?.control&&e.key===",")navigate("");}}/>
    <Row>
      <Button label={tr("Default","默认")} style={{...unit,flex:1}} onPress={()=>draft.set(key.defaultBinding)}/>
      <Button label={tr("Unbind","解除绑定")} style={{...unit,flex:1}} onPress={()=>draft.set("None")}/>
    </Row>
    <Row>
      <Button label={tr("Cancel","取消")} style={{...unit,flex:1}} onPress={resetEditor}/>
      <Button label={tr("Save","保存")} style={{...unit,flex:1}} primary onPress={save}/>
    </Row>
  </Card>;
  return <View style={{gap:4}}>
    <Row>
      <Button label={tr("Guide","快捷键指南")} style={{...unit,flex:1}} onPress={()=>change("help")}/>
      <Button label={tr("Reload","重载")} style={{...unit,flex:1}} onPress={()=>change("reload")}/>
    </Row>
    {p.keys.map(item=><ListItem key={item.id} label={item.label} detail={item.binding} style={unit}
      onPress={()=>{notice.set("");editing.set(item.id);draft.set(item.binding);}}/>)}
  </View>;
}
function Network({prefs:p}){
  const app=p.apps.find(a=>a.key==="network");
  return <Card>
    <Pair name={tr("Connection","连接状态")} value={p.network||tr("No address","未获取地址")}/>
    {app?.available?<Button style={unit} label={tr("Wi-Fi networks","无线网络")} onPress={()=>change("launch",app.id)}/>:
      <Hint text={tr("Network app unavailable","网络应用不可用")}/>}
  </Card>;
}
function Level({title,value,id,control}){
  const write=v=>result(call("set",String(id),String(v)));
  return <Card>
    <Row>
      <Label text={title} style={{flex:1}}/>
      {value>=0&&<Label text={value+"%"}/>}
      {control&&value>=0&&<Row>
        <IconButton label={title+" -"} icon="minus" style={square} disabled={value===0}
          onPress={()=>write(Math.max(0,value-10))}/>
        <IconButton label={title+" +"} icon="plus" style={square} disabled={value===100}
          onPress={()=>write(Math.min(100,value+10))}/>
      </Row>}
    </Row>
    {value<0?<Hint text={tr("No device reading","设备未提供读数")}/>:<Progress value={value}/>}
    {!control&&value>=0&&<Hint text={tr("Read-only device","设备仅支持读取")}/>}
  </Card>;
}
function Power({prefs:p}){
  const restoreVolume=original.volume>=0&&p.volume>=0&&original.volume!==p.volume;
  const restoreBrightness=p.brightnessControl&&original.brightness>=0&&original.brightness!==p.brightness;
  function restore(){
    const a=!restoreVolume||call("set","1",String(original.volume));
    const b=!restoreBrightness||call("set","2",String(original.brightness));
    result(a&&b);
  }
  return <View style={{gap:12}}>
    <Card>
      <Pair name={tr("Battery","电池")} value={p.battery<0?tr("No reading","无读数"):p.battery+"%"+(p.charging?tr(" charging"," 充电中"):"")}/>
      <Row>
        <Button label={tr("Sleep","待机")} style={{...unit,flex:1}} onPress={()=>change("sleep")}/>
        <Button label={tr("Lock","锁屏")} style={{...unit,flex:1}} onPress={()=>change("lock")}/>
      </Row>
    </Card>
    <Level title={tr("Volume","音量")} value={p.volume} id={1} control/>
    <Level title={tr("Brightness","亮度")} value={p.brightness} id={2} control={!!p.brightnessControl}/>
    {(restoreVolume||restoreBrightness)&&<Button label={tr("Restore levels","恢复初始音量与亮度")} style={unit} onPress={restore}/>}
  </View>;
}
function Apps({prefs:p}){
  return <View style={{gap:6}}>
    <Hint text={tr("Open an app or pin it to the Dock.","打开应用或将其固定到 Dock。")}/>
    {p.apps.map(a=><Row key={a.id}>
      <ListItem label={a.label} disabled={!a.available} style={{...unit,flex:1}}
        detail={!a.available?tr("Missing","缺失"):a.running?tr("Open","运行中"):""} onPress={()=>change("launch",a.id)}/>
      <Button label={a.pinned?tr("Unpin","取消固定"):tr("Pin","固定")} primary={a.pinned}
        disabled={!a.pinned&&!a.available} style={{...unit,width:104}} onPress={()=>change(a.pinned?"unpin":"pin",a.id)}/>
    </Row>)}
  </View>;
}
function About({prefs:p}){
  const missing=tr("No reading","无读数");
  return <Card>
    <Label text="EwokOS" size={28} style={{fontWeight:"bold"}}/>
    <Hint text="Ewok Desktop 2.0   /   Wayland"/>
    <Pair name={tr("Machine","设备")} value={p.machine||missing}/>
    <Pair name={tr("Architecture","架构")} value={p.arch||missing}/>
    <Pair name={tr("CPU cores","处理器核心")} value={p.cores||missing}/>
    <Pair name={tr("Memory","内存")} value={p.memory>0?Math.round(p.memory/1048576)+" MiB":missing}/>
    <Pair name={tr("Uptime","运行时间")} value={p.uptime>=0?Math.floor(p.uptime/3600)+" h "+Math.floor(p.uptime/60)%60+" min":missing}/>
    <Pair name={tr("Display","显示")} value={p.width+" × "+p.height}/>
  </Card>;
}
function Manager({id}){
  const plugins=id==="plugins";
  return <Card>
    <Label text={plugins?tr("Inspect installed plugins and review their permissions.","查看已安装的插件及其权限。"):
      tr("Save or restore your workspace session.","保存或恢复工作区会话。")}/>
    <Button primary style={unit} label={plugins?tr("Manage plugins","管理插件"):tr("Manage session","管理会话")}
      onPress={()=>change(id)}/>
  </Card>;
}
const sections={desktop:Desktop,workspace:Workspace,input:InputPage,shortcuts:Shortcuts,
  network:Network,power:Power,apps:Apps,plugins:Manager,session:Manager,about:About};
export function Preferences(props){
  const {id,title,onClose,prefs}=props;
  const Section=sections[id];
  return <View style={{flex:1,padding:12,gap:12}}>
    <Row style={{height:44}}>
      <IconButton icon="left" label={tr("Back","返回")} style={square} onPress={onClose}/>
      <Label text={title} size={22} style={{flex:1,fontWeight:"bold"}}/>
    </Row>
    {!!notice()&&<Label text={notice()} style={{color:colors().danger}}/>}
    <Scroll key={id+"-"+editing()} touchScroll style={{flex:1}}>
      {prefs?<Section {...props}/>:<Card>
        <Label text={tr("Waiting for desktop service","等待桌面服务响应")}/>
        <Button label={tr("Retry","重试")} style={unit} onPress={refresh}/>
      </Card>}
    </Scroll>
  </View>;
}
