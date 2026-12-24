import { mount, signal, View, Image, NativeVirtualList, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Button, Field, Icon, IconButton, Label, Row, colors, tr } from "./ui";

const call=globalThis.nativeDaily,home=call("home");
const sample="/usr/system/images/wallpapers/ewok-endor.png";
const photo=p=>/\.(png|jpe?g|gif|tga)$/i.test(p);
const base=p=>p.slice(p.lastIndexOf("/")+1);
const parent=p=>p.slice(0,p.lastIndexOf("/"))||"/";
const folder=signal(home),address=signal(home),rows=signal([]),epoch=signal(0),first=signal(0);
const current=signal(""),dims=signal(""),scale=signal(100),error=signal(""),anchor=signal("");
const square={width:44,height:44},single={numberOfLines:1};
function browse(dir) {
  const list=dir ? call("list",dir):call("recent");
  if(!list)return error.set(tr("Cannot read folder","无法读取文件夹"));
  const entries=dir?list.filter(f=>f.dir||photo(f.name)).map(f=>({
    dir:f.dir,path:(dir==="/"?"":dir)+"/"+f.name
  })).sort((a,b)=>a.dir!==b.dir?(a.dir?1:-1):a.path<b.path?-1:1)
    :list.filter(photo).map(path=>({dir:false,path}));
  folder.set(dir); address.set(dir); rows.set(entries); first.set(0);
  epoch.set(epoch()+1); error.set("");
}
function show(path) {
  const size=call("photo",path);
  if(!size)return error.set(tr("Cannot decode image","无法解码图片")+"   "+base(path));
  error.set(""); current.set(path); dims.set(size); scale.set(100); anchor.set("");
}
function open(){
  const path=address().trim().replace(/\/+$/,"")||"/";
  if(!path.startsWith("/")||path.includes("\0"))return error.set(tr("Use an absolute path","请输入绝对路径"));
  if(photo(path))show(path);
  else browse(path);
}
function close(){
  call("zoom","0"); current.set(""); error.set(""); address.set(folder());
}
function zoom(n){
  n=Math.max(25,Math.min(400,n));
  scale.set(n); call("zoom",String(n));
  if(n<=100)anchor.set("");
}
function pan(e){
  if(scale()<=100){zoom(200);return;}
  const axis=(n,d)=>String(Math.max(0,Math.min(1000,Math.round(1000*n/d))));
  const x=axis(e.x,e.width),y=axis(e.y,e.height);
  if(call("pan",x,y))anchor.set(x+" / "+y);
}
browse(home);
function App() {
  const c=colors(),w=windowSize().width,small=w<440;
  const pitch=small?130:154,columns=Math.max(1,Math.floor((w-16)/(small?126:164)));
  const photos=rows().filter(f=>!f.dir),i=photos.findIndex(f=>f.path===current());
  const many=i>=0&&photos.length>1;
  function step(delta){if(many)show(photos[(i+delta+photos.length)%photos.length].path);}
  function key(e){
    if(e.key==="escape")close();
    if(e.key==="ArrowRight")step(1);
    if(e.key==="ArrowLeft")step(-1);
    if(e.key==="+"||e.key==="=")zoom(scale()+25);
    if(e.key==="-")zoom(scale()-25);
    if(e.key==="0")zoom(100);
  }
  if(current())return <View key="viewer" style={{flex:1,backgroundColor:c.bg}}
    captureKeys={["escape"]} onKeyDown={key}>
    <Row style={{height:60,paddingHorizontal:8,gap:small?3:8}}>
      <IconButton style={square} icon="grid" label={tr("Browse","浏览")} onPress={close}/>
      <IconButton style={square} icon="left" label={tr("Previous","上一张")} disabled={!many} onPress={()=>step(-1)}/>
      <IconButton style={square} icon="right" label={tr("Next","下一张")} disabled={!many} onPress={()=>step(1)}/>
      <Label text={small?"":base(current())} style={{flex:1,...single}}/>
      <IconButton style={square} icon="minus" label={tr("Zoom out","缩小")} disabled={scale()===25} onPress={()=>zoom(scale()-25)}/>
      <Button style={{height:44,paddingHorizontal:5}} label={tr("Fit","适应")} primary={scale()===100} onPress={()=>zoom(100)}/>
      <IconButton style={square} icon="plus" label={tr("Zoom in","放大")} disabled={scale()===400} onPress={()=>zoom(scale()+25)}/>
    </Row>
    <View style={{flex:1,marginHorizontal:12}} onPress={pan} onWheel={dy=>zoom(scale()-25*Math.sign(dy))}/>
    <Row style={{height:36,paddingHorizontal:12}}>
      <Label size={14} text={error()||(small?base(current()):scale()>100?
        tr("Tap to pan","轻点平移")+(anchor()?"   "+anchor():""):tr("Tap to magnify","轻点放大"))}
        style={{...single,flex:1,color:error()?c.danger:c.muted}}/>
      {i>=0&&!small&&<Label size={14} muted text={(i+1)+" / "+photos.length}/>}
      <Label size={14} text={dims()+"   "+scale()+"%"}/>
    </Row>
  </View>;
  function tile(f){
    const thumb=!f.dir&&/\.(png|jpe?g)$/i.test(f.path)&&f.path.startsWith(home+"/");
    return <View style={{height:pitch,padding:4}}>
      <Button key={f.path} label={f.path} onPress={()=>f.dir?browse(f.path):show(f.path)}
        style={{height:pitch-8,flexDirection:"column",gap:6,paddingHorizontal:6}}>
        {thumb?<Image src={f.path} fileThumbnail={epoch()} style={{width:small?98:138,height:pitch-54,pointerEvents:"none"}}/>:
          <Icon name={f.dir?"folder":"grid"} size={44} tint={f.dir?c.accent:c.muted}/>}
        <Label size={14} text={base(f.path)} style={{...single,width:"100%",textAlign:"center"}}/>
      </Button>
    </View>;
  }
  return <View key="browser" style={{flex:1,backgroundColor:c.bg,padding:8,gap:4}}>
    <Row style={{gap:small?4:8}}>
      <IconButton style={square} icon="home" label={tr("Home","主目录")} onPress={()=>browse(home)}/>
      <IconButton style={square} icon="up" label={tr("Parent folder","上一级")} disabled={!folder()||folder()==="/"} onPress={()=>browse(parent(folder()))}/>
      <Field testID="images-path" value={address()} placeholder={tr("Recent","最近")} onChange={address.set}
        onSubmit={open} style={{flex:1,height:44}}/>
      <IconButton style={square} icon="right" label={tr("Open","打开")} primary onPress={open}/>
      <IconButton style={square} icon="clock" label={tr("Recent","最近")} primary={!folder()} onPress={()=>browse("")}/>
    </Row>
    <NativeVirtualList each={rows()} numColumns={columns} estimatedItemSize={pitch} itemStyle={{height:pitch}}
      resetKey={epoch()+"|"+columns} initialIndex={first()} style={{flex:1}}
      onScroll={e=>first.set(columns*Math.floor(e.offset.y/(pitch*((globalThis.p12Scale||100)/100))))}
      empty={<Label muted text={tr("No images here. Try the Endor sample.","暂无图片，可查看恩多示例。")} style={{padding:12}}/>}>
      {item=>tile(item())}
    </NativeVirtualList>
    <Row>
      <Label size={14} text={error()||photos.length+tr(" images"," 张图片")+"    "+(folder()||tr("Recent","最近"))}
        style={{flex:1,...single,color:error()?c.danger:c.muted}}/>
      <Button style={{height:44}} label={tr("Endor","恩多")} onPress={()=>show(sample)}/>
    </Row>
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
