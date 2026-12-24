import { View, Canvas, Path2D, mount, signal, Scroll, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Button, IconButton, Field, Label, Row, colors, tr } from "@ewok/ui";
import { Showcase } from "./showcase";
import { Appearance, Display } from "./appearance";
import { Preferences, refresh, snapshot, resetEditor } from "./preferences";

const call=globalThis.nativeDaily;
const page=signal(globalThis.p15Fonts?"display":""), search=signal(""), error=signal("");
const started=signal(false);
const sidebar=228;
const categories=[
  ["appearance","Appearance","外观","theme color wallpaper icons endor zhuti bizhi 主题 配色 壁纸 图标","M12 2A10 10 0 1 0 12 22A3 3 0 0 0 15 19V16H18A4 4 0 0 0 22 12A10 10 0 0 0 12 2 M6 11H9 M10 7H13 M15 10H18"],
  ["display","Display and fonts","显示与字体","dpi scale touch resolution font size 缩放 分辨率 触摸 字号 ziti","M2 4H22V17H2Z M12 17V20 M6 21H18"],
  ["desktop","Desktop","桌面","motion reduce accessibility 动效 无障碍 top bar date clock dock pinned mode profile tablet hybrid 顶栏 时间 日期 固定 模式 平板 桌面 混合","M2 4H22V20H2Z M2 9H22 M8 16H16"],
  ["workspace","Workspaces","工作区","workspace layout smart tile float scroll 布局 智能 平铺 浮动 滚动","M2 4H10V20H2Z M14 4H22V10H14Z M14 14H22V20H14Z"],
  ["input","Input","输入","keyboard touch ime pinyin chinese 输入法 拼音 软键盘 触控 中文","M2 5H22V19H2Z M5 10H7 M9 10H11 M13 10H15 M17 10H19 M7 15H17"],
  ["shortcuts","Shortcuts","快捷键","keyboard bindings hotkey help 键盘 按键 绑定 帮助","M8 8H5A3 3 0 1 1 8 5V19A3 3 0 1 1 5 16H19A3 3 0 1 1 16 19V5A3 3 0 1 1 19 8H8"],
  ["network","Network","网络","wifi wi-fi wlan internet ip 无线 联网","M2 9Q12 -1 22 9 M5 13Q12 6 19 13 M8 17Q12 13 16 17 M11 20H13"],
  ["power","Power and sound","电源与声音","sleep battery brightness volume audio lock 待机 睡眠 电池 亮度 音量 锁屏","M2 6H19V18H2Z M22 10V14 M6 10V14 M10 10V14"],
  ["apps","Applications","应用","launch dock pin running start 启动 固定 运行","M3 3H10V10H3Z M14 3H21V10H14Z M3 14H10V21H3Z M14 17H22 M18 13V21"],
  ["plugins","Plugins","插件","extension permission 权限 扩展","M8 2V8 M16 2V8 M5 8H19V12L15 17H9L5 12Z M12 17V22"],
  ["session","Session","会话","restore save 恢复 保存","M4 3V10H11 M4 10A9 9 0 1 1 5 18 M12 7V13L16 15"],
  ["about","About","关于","ewokos version system device memory cpu uptime 系统 设备 版本 内存","M22 12A10 10 0 1 1 2 12A10 10 0 1 1 22 12 M12 10V18 M12 6V8"]
];
function navigate(id){
  if(colors().preview&&!call("theme","cancel","0")){
    error.set(tr("Could not cancel preview. Try again.","预览撤销失败，请重试。"));
    return;
  }
  error.set("");
  resetEditor();
  search.set("");
  page.set(id);
  refresh();
}
function update(){
  const values=call("query");
  if(values?.[4])navigate("display");
  else if(!snapshot()||["desktop","workspace","input","apps","power","network","about"].includes(page()))refresh();
}
function Navigation({active,width}){
  const c=colors(), query=search().trim().toLowerCase();
  const matches=categories.filter(item=>item.slice(0,4).join(" ").toLowerCase().includes(query));
  return <View style={{width,padding:12,gap:12,backgroundColor:c.panel}}>
    <Row style={{height:44,gap:8}}>
      <Field style={{flex:1,height:44,backgroundColor:c.bg}} placeholder={tr("Search","搜索设置")}
        value={search()} onChange={search.set} onKeyPress={e=>{if(e.key==="Escape")search.set("");else if(e.modifiers?.control&&e.key===",")navigate("");}}
        onSubmit={()=>{if(matches.length)navigate(matches[0][0]);}}/>
      {search()?<IconButton icon="close" label={tr("Clear","清空")} onPress={()=>search.set("")} style={{height:44,width:44}}/>:
        <IconButton icon="grid" label={tr("Ewok UI","界面组件")} onPress={()=>navigate("gallery")} style={{height:44,width:44}}/>}
    </Row>
    <Scroll key={query?"matches":"all"} touchScroll style={{flex:1}}>
      <View style={{gap:4}}>
        {!matches.length&&<Label muted text={tr("No matches","未找到相关设置")}/>}
        {matches.map(([id,en,zh,_,path])=>{
          const selected=id===active,ink=selected?c.on_accent:c.ink;
          const label=tr(en,zh);
          return <Button key={id} primary={selected} label={label} onPress={()=>navigate(id)}
            style={{height:44,paddingHorizontal:8,gap:10,borderColor:selected?c.accent:c.panel,justifyContent:"flex-start"}}>
            <Canvas style={{width:20,height:20,pointerEvents:"none"}} draw={(ctx,{width})=>{
              ctx.scale(width/24,width/24);
              ctx.strokeStyle=selected?ink:c.muted;
              ctx.lineWidth=1.8;
              ctx.stroke(new Path2D(path));
            }}/>
            <Label size={globalThis.p12Font>110&&width===sidebar?13:15} text={label}
              style={{color:ink,flex:1,numberOfLines:1,fontWeight:selected?"bold":"normal"}}/>
          </Button>;
        })}
      </View>
    </Scroll>
  </View>;
}
function App(){
  if(!started()){
    started.set(true);
    setTimeout(update,20);
    setTimeout(update,180);
  }
  setInterval(update,1200);
  const width=windowSize().width,wide=width>=768;
  const id=page()||(wide?"appearance":"");
  const back=()=>navigate("");
  const props={width:wide?width-sidebar:width,onClose:back,prefs:snapshot()};
  const entry=categories.find(c=>c[0]===id);
  return <View style={{flex:1,backgroundColor:colors().bg}} captureKeys={["ctrl+,"]}
    onKeyDown={e=>{if(e.modifiers.control&&e.key===","&&!e.repeat)back();}}>
    {error()&&<Label text={error()} style={{padding:8,color:colors().danger}}/>}
    {id==="gallery"?<Showcase onClose={back}/>:
      <View style={{flex:1,flexDirection:"row"}}>
        {(wide||!id)&&<Navigation active={id} width={wide?sidebar:width}/>}
        {id==="appearance"?<Appearance {...props}/>:id==="display"?<Display {...props}/>:
          entry?<Preferences {...props} title={tr(entry[1],entry[2])} id={id} navigate={navigate}/>:null}
      </View>}
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
