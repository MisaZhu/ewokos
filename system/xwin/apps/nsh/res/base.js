// Native Shell controls for the EwokOS view host. Controlled components
// report changes through the same event objects as the TSX components.
globalThis.makeBase = ({h, View, Text, signal, openUrl}) => {
  const accent = "#2563eb", ink = "#243348", muted = "#68768b", line = "#e3e9f1";
  const horizontal = {flexDirection:"row", alignItems:"center", gap:8};
  const panel = {backgroundColor:"#ffffff", padding:12, gap:6, borderRadius:10};
  const view = (style, ...children) => h(View, {style}, ...children);
  const label = (value, color = ink, size = 14) => h(Text, {style:{color, fontSize:size}}, String(value ?? ""));
  const wrapper = (defaults = {}) => p => h(View, {...p, style:{...defaults,...p.style}}, p.children);
  const row = wrapper(horizontal), group = wrapper();
  function action(p, press, content, defaults = {}) {
    return h(View, {...p, style:{...defaults, ...p.style, ...(p.disabled && {opacity:0.5})},
      onPress:p.disabled ? undefined : press}, content);
  }
  function chip(title, fn, selected, disabled) {
    return action({disabled},fn,label(title, disabled ? muted : selected ? "#ffffff" : ink),
      {paddingVertical:6,paddingHorizontal:9,borderRadius:6,backgroundColor:selected ? accent : line,alignItems:"center"});
  }
  function scoped(p, context, data, style) {
    return h(View, {...p,style:{...style,...p.style}, __scope:fn => {
      context.push(data);
      try { return fn(); } finally { context.pop(); }
    }}, p.children);
  }
  const toggle = (items,key) => items.includes(key) ? items.filter(v=>v!==key) : items.concat(key);
  const Button = p => action(p,p.onPress,p.children ?? label(p.label),
    {...horizontal,justifyContent:"center",paddingHorizontal:8,paddingVertical:5,borderRadius:6});
  const Tab = p => action(p,p.onPress,p.children,{...horizontal,padding:6,borderRadius:5,
    ...(p.selected && {backgroundColor:"#dae9ff"})});
  const Toggle = p => action(p,()=>p.onChange?.({pressed:!p.pressed}),p.children,
    {...horizontal,padding:6,borderRadius:5,...(p.pressed && {backgroundColor:"#dae9ff"})});
  function Switch(p) {
    const track = view({width:38,height:22,borderRadius:11,padding:3,flexDirection:"row",
      justifyContent:p.checked ? "flex-end" : "flex-start",backgroundColor:p.disabled ? "#bcc4d1" : p.checked ? accent : "#9aa8ba"},
      view({width:16,height:16,borderRadius:8,backgroundColor:"#ffffff"}));
    return action(p,()=>p.onChange?.({checked:!p.checked}),[track,p.children],horizontal);
  }
  function Checkbox(p) {
    const mark = view({width:18,height:18,alignItems:"center",justifyContent:"center",borderRadius:4,
      backgroundColor:p.checked || p.indeterminate ? accent : "#cdd7e4"},
      label(p.indeterminate ? "−" : p.checked ? "✓" : "", "#ffffff"));
    return action(p,()=>p.onChange?.({checked:!p.checked}),[mark,p.children],horizontal);
  }
  function Radio(p) {
    const ring = view({width:18,height:18,borderRadius:9,padding:4,backgroundColor:p.checked ? accent : line},
      view({width:10,height:10,borderRadius:5,backgroundColor:"#ffffff"}));
    return action(p,()=>!p.checked && p.onChange?.({checked:true}),p.children ?? ring,horizontal);
  }
  function Input(p) {
    return h("Input",{...p,style:{minHeight:28, ...p.inputStyle,...p.style},
      onChange:value=>{ if (!p.disabled && !p.readOnly) p.onChange?.({value}); }});
  }
  const change = (p,value) => { if (!p.disabled) p.onChange?.({value}); };
  function OtpInput(p) {
    return Input({...p,placeholder:p.placeholder || "· ".repeat(p.length || 6),
      onChange:({value}) => {
        value = value.replace(/\D/g,"").slice(0,p.length || 6);
        change(p,value);
        if (value.length === (p.length || 6)) p.onComplete?.({value});
      }});
  }
  const clamp = (v,min,max) => Math.max(min,Math.min(max,v));
  function NumberInput(p) {
    const {min=-Infinity,max=Infinity,step=1,value}=p;
    const set = n=>Number.isFinite(n) && change(p,clamp(+n.toFixed(8),min,max));
    return view({...horizontal,...p.style},
      chip("−",()=>set((value??0)-step),false,p.disabled || value<=min),
      Input({...p,value:String(value??""),style:{flex:1,...p.inputStyle},
        onChange:e=>e.value==="" ? change(p,null) : set(Number(e.value))}),
      chip("+",()=>set((value??0)+step),false,p.disabled || value>=max));
  }
  function Progress(p) {
    const percent = clamp(100*(p.value ?? 35)/(p.max || 100),0,100);
    return view({height:7,backgroundColor:line,borderRadius:4,...p.style},
      view({backgroundColor:accent,borderRadius:4,...p.indicatorStyle,width:percent+"%",height:"100%"}));
  }
  function Slider(p) {
    const {min=0,max=100,step=1}=p, range=Array.isArray(p.value);
    const values=range ? p.value : [p.value??min];
    const percent=n=>clamp(100*(n-min)/(max-min || 1),0,100);
    const set=e=>{
      if (!e?.width || step<=0) return;
      const n=clamp(+(min+Math.round(e.x/e.width*(max-min)/step)*step).toFixed(8),min,max);
      const index=values.reduce((a,v,i)=>Math.abs(v-n)<Math.abs(values[a]-n)?i:a,0);
      const value=range ? values.map((v,i)=>i===index?n:v).sort((a,b)=>a-b) : n;
      change(p,value);
      p.onChangeEnd?.({value});
    };
    const start=range ? percent(values[0]):0, end=percent(values.at(-1));
    return action(p,set,[
      view({height:5,borderRadius:3,backgroundColor:line},
        view({marginLeft:start+"%",width:(end-start)+"%",height:5,borderRadius:3,backgroundColor:accent})),
      ...values.map(n=>view({position:"absolute",left:percent(n)+"%",marginLeft:-7,width:14,height:14,borderRadius:7,backgroundColor:accent}))
    ],{height:28,justifyContent:"center"});
  }
  function Collapsible(p) {
    return view(p.style,p.children,p.open && p.content);
  }
  const accordions=[], items=[];
  function Accordion(p) {return scoped(p,accordions,p);}
  function AccordionItem(p) {
    const owner=accordions.at(-1);
    const current=owner.value || [];
    const open=current.includes(p.value);
    const press=()=>owner.onChange?.({value:owner.multiple ? toggle(current,p.value) : open ? [] : [p.value]});
    return scoped(p,items,{open,press,disabled:p.disabled || owner.disabled});
  }
  function AccordionTrigger(p) {
    const item=items.at(-1);
    return action({...p,disabled:item.disabled || p.disabled},item.press,p.children,horizontal);
  }
  const AccordionPanel = p => items.at(-1)?.open ? group(p) : null;
  function createNavStack(initial) {
    const routes=signal(initial.slice());
    return {routes, setRoutes:next=>routes.set(next),push:route=>routes.set([...routes(),route]),
      replace:route=>routes.set([...routes().slice(0,-1),route]),
      pop:(count=1)=>{ if (routes().length>1) routes.set(routes().slice(0,Math.max(1,routes().length-count))); },
      popToRoot:()=>{ if (routes().length>1) routes.set(routes().slice(0,1)); },
      canGoBack:()=>routes().length>1};
  }
  const navigation=[];
  function NavStack(p) {
    const active=p.state.routes().at(-1);
    return scoped({...p,children:active!=null ? p.children(active) : null},navigation,p.state,{flex:1});
  }
  function NavPage(p) {
    const state=navigation.at(-1);
    const header=p.header || (p.title && view({...horizontal,padding:10},
      state?.canGoBack() && chip("Back",()=>state.pop()),label(p.title,ink,18),p.headerRight));
    return view({flex:1,...p.style},p.headerVisible!==false && header,p.children);
  }
  function Pagination(p) {
    const {page=1,totalPages=1,visiblePages=5}=p;
    const at=n=>()=>p.onChange?.({page:n});
    const start=clamp(page-Math.floor(visiblePages/2),1,Math.max(1,totalPages-visiblePages+1));
    return view({...horizontal,...p.style},chip("‹",at(page-1),false,p.disabled||page<=1),
      ...Array.from({length:Math.min(totalPages,visiblePages)},(_,i)=>chip(i+start,at(i+start),page===i+start,p.disabled)),
      chip("›",at(page+1),false,p.disabled||page>=totalPages));
  }
  function disclosure(p) {
    const shown=signal(!!p.defaultOpen);
    return [p.open ?? shown(), (open, reason="press")=>{
      if (!p.disabled) { shown.set(open); p.onOpenChange?.({open,reason}); }
    }];
  }
  const menus=[];
  function Menu(p) {
    const [open,set]=disclosure(p);
    return view(p.style,action(p,()=>set(!open),p.trigger),
      open && scoped({children:p.children},menus,()=>set(false,"select"),{...panel,...p.popupStyle}));
  }
  function MenuItem(p) {
    const close=menus.at(-1);
    return action(p,()=>{p.onSelect?.({value:p.value});close?.();},p.children ?? label(p.title),horizontal);
  }
  function Select(p) {
    const [open,set]=disclosure(p), search=signal("");
    const chosen=v=>p.multiple ? (p.value||[]).includes(v) : p.value===v;
    const title=i=>i.title ?? i.label ?? i.value;
    const filtered=p.items.filter(i=>String(title(i)).toLowerCase().includes(search().toLowerCase()));
    const choose=i=>{
      const value=p.multiple?toggle(p.value||[],i.value):i.value;
      change(p,value);
      if (!p.multiple) {p.onConfirm?.({value});set(false,"select");}
    };
    return view(p.style,
      action(p,()=>set(!open),p.trigger || view({...horizontal,padding:7,backgroundColor:line,borderRadius:6},
        label(p.items.filter(i=>chosen(i.value)).map(title).join(", ") || p.placeholder || "Select"),p.triggerButton)),
      open && view(panel,
        p.searchable && Input({value:search(),onChange:e=>search.set(e.value),placeholder:"Search"}),
        !filtered.length && p.empty,filtered.map(i=>chip(title(i),()=>choose(i),chosen(i.value),i.disabled)),
        p.multiple && chip("Done",()=>{p.onConfirm?.({value:p.value});set(false,"select");},true)));
  }
  function Dialog(p) {
    if (!p.open) return null;
    return view({...panel,...p.style},p.children);
  }
  const pendingAlert=signal(null);
  const AlertDialog={show:options=>new Promise(resolve=>pendingAlert.set({options,resolve}))};
  globalThis.baseAlert=()=>{
    const alert=pendingAlert();
    if (!alert) return null;
    const {title,description,actions}=alert.options;
    return view({...panel,position:"absolute",top:90,left:60,width:320},
      label(title,ink,18),label(description,muted),view(horizontal,actions.map(a=>chip(a.label,()=>{
        pendingAlert.set(null);alert.resolve({action:a.id});
      },a.role!=="cancel"))));
  };
  class ToastManager {
    constructor() {this.entries=[];this.last=Date.now();}
    push(id,value,{timeout=5000}={}) {
      this.entries=this.entries.filter(e=>e.id!==id);
      this.entries.push({id,value,status:"visible",remaining:timeout});
    }
    visible(limit) {return this.entries.filter(e=>!e.closed).slice(-limit);}
    dismiss(id) {for(const e of this.entries) if(e.id===id)e.closed=true;}
    dismissAll() {for(const e of this.entries)e.closed=true;}
    isEmpty() {return !this.entries.length;}
    advance(paused) {
      const now=Date.now();
      if (!paused) for(const e of this.entries) e.remaining-=now-this.last;
      this.last=now;
      const removed=this.entries.filter(e=>e.closed||e.remaining<=0);
      this.entries=this.entries.filter(e=>!removed.includes(e));
      return {removed,changed:removed.length>0};
    }
  }
  const Scrollbar = p=>view(p.style);
  Scrollbar.setTheme=value=>{Scrollbar.theme=value;};
  const separator=()=>view({height:1,backgroundColor:line});
  return {createNavStack, NavStack, NavPage, Input, Button, Switch, Radio, Checkbox, RadioGroup:group,
    Toggle, ToggleGroup:row, Tabs:row, Tab, Progress, Slider, NumberInput, OtpInput, Collapsible,
    Accordion, AccordionItem, AccordionHeader:group, AccordionTrigger, AccordionPanel,
    Pagination, Menu, MenuItem, MenuSeparator:separator, Submenu:Menu, MenuButton:Button, MenuBar:row,
    Popover:Menu, ContextMenu:Menu, HoverCard:Menu, Tooltip:p=>p.trigger||p.children,
    Select, Combobox:p=>Select({...p,searchable:true}), AlertDialog, Dialog, Sheet:Dialog,
    Scrollbar, TitleBar:row, ToastManager, ToastStack:group, Toast:group, Toolbar:row,
    ToolbarGroup:row, ToolbarSeparator:separator};
};
