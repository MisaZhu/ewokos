import { View, Text, Input as NativeInput, Canvas, Path2D, Overlay, signal, windowSize } from "nsh";
import { Tooltip as NativeTooltip } from "nsh/base";

// TSX measures in dp. P12 resolves lengths and fonts before native layout,
// so component styles must not multiply dimensions by screen density.
const touch=!!globalThis.p12Touch;
export const metrics={
  body:touch?16:15, caption:touch?14:13, title:touch?24:22, icon:touch?22:18,
  control:touch?44:34, gap:8, radius:touch?8:6, focus:2, unit:4,
  motion:{press:80,hover:100,menu:120,notice:160,theme:200}
};
export const presets=["Light","Endor Classic","Dark","High contrast","Ewok Endor",
  "Tokyo Night","Catppuccin Mocha","Gruvbox","Nord","Custom"];
const light = {
  bg:"#f2f5fa", panel:"#ffffff", ink:"#172942", muted:"#4d6079",
  border:"#d4ddea", accent:"#205fb9", danger:"#ad3042"
};
const night = {
  bg:"#111e31", panel:"#1d3049", ink:"#f0f5ff", muted:"#b3c5db",
  border:"#39516c", accent:"#2767c0", danger:"#a53145"
};
const dark = signal(!!globalThis.p11Dark);
globalThis.p11ThemeChanged = value => dark.set(!!value);
export function colors() {
  const t=globalThis.p16Theme?.();
  const fallback=dark()?night:light;
  if(!t)return {...fallback,gap:8,radius:metrics.radius,on_accent:"#ffffff",font:0,
    focus:fallback.accent,selection:fallback.accent,selection_ink:"#ffffff",
    surface:fallback.panel,dark:dark(),editor_bg:fallback.bg,editor_fg:fallback.ink,
    terminal_bg:fallback.bg,terminal_fg:fallback.ink,cursor:fallback.ink};
  return {...t,panel:t.surface,danger:t.dark?night.danger:light.danger};
}
export const tr = (en:string,zh:string) => globalThis.p11Chinese ? zh : en;

export function Label({text,size=metrics.body,muted=false,style={}}) {
  const c=colors();
  return <Text style={{fontSize:size,fontWeight:c.font?"bold":"normal",color:muted?c.muted:c.ink,...style}}>{text}</Text>;
}
export function Row({children,style={}}) {
  return <View style={{flexDirection:"row",alignItems:"center",gap:Math.min(8,colors().gap),...style}}>{children}</View>;
}
export function Card({children,style={}}) {
  return <View class="transition-colors duration-150" style={{padding:12,borderRadius:colors().radius,
    backgroundColor:colors().panel,gap:colors().gap,...style}}>{children}</View>;
}
export function Page({title,children,style={},compactBelow=320,heading=false}) {
  const narrow=signal(false),short=windowSize().height<compactBelow;
  return <View accessibilityLabel={title} onLayout={e=>{const small=e.bounds.size.width<420;if(small!==narrow())narrow.set(small);}}
    style={{flex:1,padding:short||narrow()?8:12,gap:short?5:Math.min(10,colors().gap),backgroundColor:colors().bg,...style}}>
    {heading&&!short&&<Label key="page-title" size={narrow()?18:metrics.title} text={title}/>}
    {children}
  </View>;
}
const feedback="transition-colors duration-100 hover:border-ew-muted active:border-ew-accent focus:border-ew-focus";
export function Button({label,onPress,primary=false,danger=false,disabled=false,style={},icon,tooltip,children,...rest}) {
  const c=colors();
  const color=disabled?c.muted:danger?"#ffffff":primary?c.on_accent:c.ink;
  const backgroundColor=disabled?c.bg:danger?c.danger:primary?c.accent:c.panel;
  const borderColor=primary||danger?backgroundColor:c.border;
  return <View {...rest} accessibilityLabel={label} disabled={disabled} onPress={disabled?undefined:onPress}
    tooltip={tooltip?<Tooltip text={tooltip}/>:undefined} class={feedback}
    __styleDefaults={{borderColor}}
    style={{height:metrics.control,minWidth:metrics.control,paddingHorizontal:12,borderRadius:c.radius,
      flexDirection:"row",alignItems:"center",gap:6,borderWidth:1,
      ...(globalThis.nativeXwinStyle?{}:{borderColor}),justifyContent:"center",backgroundColor,...style}}>
    {icon&&<Icon name={icon} tint={color}/>}
    {children??<Text style={{fontSize:metrics.body,fontWeight:primary||c.font?"bold":"normal",numberOfLines:1,color}}>{label}</Text>}
  </View>;
}
export function Field({style={},...props}) {
  const c=colors();
  return <NativeInput {...props} style={{height:metrics.control,fontSize:metrics.body,borderRadius:c.radius,
    fontWeight:c.font?"bold":"normal",placeholderColor:c.muted,
    focusColor:c.focus,cursorColor:c.focus,selectionColor:c.selection,selectionInk:c.selection_ink??c.on_accent,
    backgroundColor:c.panel,color:c.ink,borderWidth:1,borderColor:c.border,padding:8,...style}}/>;
}

// A single touch-sized toolbar stays visible even on short quarter tiles.
// Keep commands in their original order and page at the current font size.
export function Toolbar({children}) {
  const page=signal(0);
  const items=Array.isArray(children)?children:[children];
  const width=windowSize().width-24;
  const font=(globalThis.p12Font||100)/100;
  const cell=Math.ceil(24+68*font);
  if(width>=(cell+8)*items.length-8)return <Row>{items}</Row>;
  const count=Math.max(1,Math.floor((width-52)/(cell+8)));
  const pages=Math.ceil(items.length/count),i=page()%pages;
  return <Row>
    {items.slice(i*count,(i+1)*count)}
    <View style={{flex:1}}/>
    <Button label="•••" primary onPress={()=>page.set((i+1)%pages)} style={{width:48,paddingHorizontal:0}}/>
  </Row>;
}

// Original monochrome strokes. NSH caches unchanged icon paths at the target
// density. No icon-font fallback, emoji substitution or runtime network load.
const paths={
  search:"M16 16L22 22 M18 10A8 8 0 1 1 2 10A8 8 0 1 1 18 10",
  plus:"M12 4V20 M4 12H20",minus:"M4 12H20",close:"M5 5L19 19 M19 5L5 19",
  check:"M3 12L9 18L21 5",left:"M15 5L8 12L15 19",right:"M9 5L16 12L9 19",
  up:"M5 15L12 8L19 15",down:"M5 9L12 16L19 9",
  menu:"M3 6H21 M3 12H21 M3 18H21",more:"M3 12H6 M10 12H13 M17 12H20",
  folder:"M2 5H10L13 8H22V20H2Z M2 10H22",
  file:"M5 2H14L19 7V22H5Z M14 2V7H19 M8 12H16 M8 16H15",
  edit:"M3 21L4 16L17 3L21 7L8 20Z M14 6L18 10",
  home:"M2 11L12 3L22 11 M5 9V21H10V14H14V21H19V9",
  terminal:"M2 4H22V20H2Z M6 8L10 12L6 16 M12 16H18",
  settings:"M3 6H7 M11 6H21 M7 4H11V8H7Z M3 17H13 M17 17H21 M13 15H17V19H13Z",
  copy:"M8 8H21V21H8Z M4 16H3V3H16V4",
  paste:"M8 5H4V22H20V5H16 M8 3H16V7H8Z M8 12H16 M8 16H14",
  save:"M3 3H17L21 7V21H3Z M7 3V9H16V3 M7 21V14H17V21",
  trash:"M3 6H21 M9 6V3H15V6 M6 6L7 21H17L18 6 M10 10V17 M14 10V17",
  clock:"M22 12A10 10 0 1 1 2 12A10 10 0 1 1 22 12 M12 6V12L16 15",
  grid:"M3 3H10V10H3Z M14 3H21V10H14Z M3 14H10V21H3Z M14 14H21V21H14Z",
  list:"M3 5H5 M8 5H21 M3 12H5 M8 12H21 M3 19H5 M8 19H21"
};
export function Icon({name,size=metrics.icon,tint=colors().ink}) {
  return <Canvas style={{width:size,height:size,pointerEvents:"none"}} draw={(cx,{width})=>{
    cx.scale(width/24,width/24);
    cx.strokeStyle=tint;cx.lineWidth=1.8;
    cx.stroke(new Path2D(paths[name]||paths.grid));
  }}/>;
}
export function IconButton({icon,label,style={},...rest}) {
  return <Button {...rest} label={label} tooltip={label} icon={icon}
    style={{width:metrics.control,paddingHorizontal:0,gap:0,...style}}>{false}</Button>;
}
export function Input(props){return <Field {...props}/>;}
export function TextArea({style={},...props}){
  return <Field {...props} multiline style={{height:128,...style}}/>;
}
export function SearchField({value,onChange,placeholder=tr("Search","搜索"),...props}) {
  return <Row><Icon name="search" tint={colors().muted}/>
    <Field {...props} style={{flex:1}} placeholder={placeholder} value={value} onChange={onChange}/>
    {!!value&&<IconButton icon="close" label={tr("Clear","清空")} onPress={()=>onChange("")}/>}
  </Row>;
}
function Check({checked,disabled,label,onChange,kind}) {
  const c=colors(),toggle=kind==="switch",radio=kind==="radio";
  return <View disabled={disabled} checked={checked} class={feedback} accessibilityLabel={label}
    onPress={disabled?undefined:()=>onChange(radio||!checked)}
    style={{height:metrics.control,alignItems:"center",flexDirection:"row",gap:10,
      borderRadius:c.radius,borderWidth:1,paddingHorizontal:8,backgroundColor:c.panel}} __styleDefaults={{borderColor:c.panel}}>
    <View style={{width:toggle?38:20,height:20,borderRadius:radio||toggle?10:4,
      backgroundColor:checked&&!disabled?c.accent:c.border,alignItems:"center",justifyContent:"center"}}>
      {toggle?<View style={{position:"absolute",left:checked?20:2,top:2,width:16,height:16,
          borderRadius:8,backgroundColor:checked?c.on_accent:c.ink}}/>:
        checked&&(radio?<View style={{width:10,height:10,borderRadius:5,backgroundColor:c.on_accent}}/>:
        <Icon name="check" size={16} tint={c.on_accent}/>)}
    </View>
    <Label muted={disabled} text={label}/>
  </View>;
}
export function Switch(props){return <Check {...props} kind="switch"/>;}
export function Checkbox(props){return <Check {...props} kind="check"/>;}
export function Radio(props){return <Check {...props} kind="radio"/>;}
export function Progress({value,max=100,style={}}) {
  const percent=Math.max(0,Math.min(100,value*100/(max||1)));
  return <View style={{height:6,borderRadius:3,backgroundColor:colors().border,...style}}>
    <View style={{height:6,borderRadius:3,width:percent+"%",backgroundColor:colors().accent}}/>
  </View>;
}
export function Slider({value,min=0,max=100,step=1,onChange,disabled=false,label,style={}}) {
  // Widget++ accepts numeric absolute offsets. Use the measured track in
  // logical units so the thumb stays aligned with the percentage fill.
  const track=signal(0);
  const width=max-min||1,fraction=Math.max(0,Math.min(1,(value-min)/width));
  function set(e) {
    const ratio=e?.nativeValue??(e?.width?e.x/e.width:fraction+step/width);
    onChange(Math.max(min,Math.min(max,min+Math.round(ratio*width/(step||1))*(step||1))));
  }
  return <View class={feedback} accessibilityLabel={label} disabled={disabled} __control="Slider"
    __meta={{value:fraction}} onPress={disabled?undefined:set}
    onLayout={e=>track.set(e.bounds.size.width)}
    style={{height:metrics.control,justifyContent:"center",...style}}>
    <Progress value={fraction} max={1}/>
    <View style={{position:"absolute",left:Math.round(track()*fraction)-7,width:14,height:14,
      borderRadius:7,backgroundColor:disabled?colors().muted:colors().accent}}/>
  </View>;
}
export function ListItem({label,detail,icon,selected,onPress,disabled,children,style={}}) {
  const c=colors(),ink=selected?c.on_accent:disabled?c.muted:c.ink;
  return <View class={feedback} accessibilityLabel={label} onPress={disabled?undefined:onPress}
    __styleDefaults={{borderColor:selected?c.accent:c.panel}} disabled={disabled}
    style={{flexDirection:"row",alignItems:"center",minHeight:metrics.control,borderRadius:c.radius,
      borderWidth:1,paddingHorizontal:12,paddingVertical:6,gap:10,backgroundColor:selected?c.accent:c.panel,...style}}>
    {icon&&<Icon name={icon} tint={ink}/>}
    <Label text={label} style={{flex:1,color:ink,numberOfLines:1}}/>
    {detail&&<Label text={detail} size={metrics.caption} style={{color:selected?ink:c.muted,numberOfLines:1}}/>}
    {children}
  </View>;
}
export function Menu({items,value,onChange,style={}}) {
  return <View style={{gap:4,...style}}>{items.map(i=><ListItem key={i.value} {...i}
    selected={value===i.value} onPress={()=>onChange(i.value)}/>)}</View>;
}
export function Sidebar(props){return <Menu {...props} style={{width:196,...props.style}}/>;}
export function Tabs({items,value,onChange}) {
  return <Row>{items.map(i=><Button key={i.value} label={i.label} style={{flex:1,paddingHorizontal:4}}
    primary={value===i.value} disabled={i.disabled} onPress={()=>onChange(i.value)}/>)}</Row>;
}
export function Popover({open,children,style={}}) {
  return open?<Card style={{borderWidth:1,borderColor:colors().border,...style}}>{children}</Card>:null;
}
export function ContextMenu({open,onClose,onChange,...props}) {
  return <Popover open={open}><Menu {...props} onChange={v=>{onChange(v);onClose?.();}}/></Popover>;
}
export function Dropdown({label,items,value,onChange,disabled}) {
  const open=signal(false);
  return <View style={{gap:4}}>
    <Button label={label} icon={open()?"up":"down"} onPress={()=>open.set(!open())} disabled={disabled}/>
    <ContextMenu open={open()} items={items} value={value} onChange={onChange} onClose={()=>open.set(false)}/>
  </View>;
}
export function Select(props) {
  return <Dropdown {...props} label={props.items.find(i=>i.value===props.value)?.label??props.placeholder}/>;
}
export function Tooltip({text,...props}){
  return <NativeTooltip {...props} popupStyle={{backgroundColor:colors().panel}}>
    <Label size={metrics.caption} text={text}/>
  </NativeTooltip>;
}
export function Dialog({open,title,onClose,onConfirm,detail,error=false,confirmLabel,children}) {
  if(!open)return null;
  const c=colors(),{width,height}=windowSize(),compact=height<216||width<360;
  const selected=signal(true),single=!onConfirm;
  const accept=onConfirm||onClose;
  function key({key,ctrl}) {
    if(key==="escape")onClose();
    else if(!ctrl && (key==="enter"||key==="space"))(single||selected()?accept:onClose)();
    else if(!single && (key==="tab"||key==="left"||key==="right"))
      selected.set(key==="tab"?!selected():key==="right");
  }
  function action(primary) {
    const active=single||primary===selected();
    return <Button primary={primary} label={primary?(confirmLabel||tr("OK","知道了")):tr("Cancel","取消")}
      onPress={primary?accept:onClose} style={{flex:1,height:44,paddingHorizontal:4,
        borderWidth:2,borderColor:active?c.focus:c.border}}/>;
  }
  return <Overlay visible __dialog onKeyDown={key} onPress={onClose}
    style={{justifyContent:"center",alignItems:"center",backgroundColor:"#00000080"}}>
    <View onPress={()=>{}} style={{width:Math.min(396,width-24),borderRadius:c.radius,
      padding:compact?8:18,gap:compact?6:14,borderColor:c.border,borderWidth:1,backgroundColor:c.panel}}>
      <Row><View style={{width:4,height:22,borderRadius:2,backgroundColor:error?c.danger:c.accent}}/>
        <Label text={title} size={compact?16:19} style={{fontWeight:"bold",flex:1,numberOfLines:1}}/></Row>
      {detail&&<Label muted text={detail} size={compact?13:15} style={{numberOfLines:compact?2:4}}/>}
      {children}
      <Row>{!single&&action(false)}{action(true)}</Row>
    </View>
  </Overlay>;
}
export function Toast({text,onClose}) {
  return <ListItem label={text} selected>{onClose&&<IconButton icon="close" label={tr("Close","关闭")} onPress={onClose}/>}</ListItem>;
}
export function EmptyState({title,detail,icon="folder",children}) {
  return <View style={{alignItems:"center",justifyContent:"center",padding:16,gap:8}}>
    <Icon name={icon} size={32} tint={colors().muted}/><Label text={title}/>
    {detail&&<Label muted text={detail}/>} {children}
  </View>;
}
export function Avatar({name,size=36}){
  return <View style={{width:size,height:size,borderRadius:size/2,backgroundColor:colors().accent,
    justifyContent:"center",alignItems:"center"}}><Label text={Array.from(name)[0]} style={{color:colors().on_accent}}/></View>;
}
export function StatusBar({text,children}) {
  return <Row><Label muted size={metrics.caption} text={text} style={{flex:1,numberOfLines:1}}/>{children}</Row>;
}
export function WindowHeader({title,onClose,children}) {
  return <Row><Label size={metrics.title} text={title} style={{fontWeight:"bold",flex:1,numberOfLines:1}}/>
    {children}{onClose&&<IconButton icon="close" label={tr("Close","关闭")} onPress={onClose}/>}
  </Row>;
}
export function CommandPalette({items,onChange}) {
  const query=signal("");
  const filtered=items.filter(i=>i.label.toLowerCase().includes(query().toLowerCase()));
  return <Card><SearchField value={query()} onChange={query.set} onSubmit={()=>filtered.length&&onChange(filtered[0].value)}/>
    {filtered.length?<Menu items={filtered.slice(0,8)} onChange={onChange}/>:<EmptyState title={tr("No results","没有结果")} icon="search"/>}
  </Card>;
}
