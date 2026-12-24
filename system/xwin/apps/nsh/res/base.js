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
    if((p.class||p.className) && globalThis.nativeXwinStyle)
      return h(View,{...p,__styleDefaults:defaults,onPress:p.disabled?undefined:press},content);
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
  const Toggle = p => action({...p,__control:"SwitchButton",__meta:{checked:!!p.pressed}},
    e=>p.onChange?.({pressed:e?.nativeValue??!p.pressed}),p.children,
    {...horizontal,padding:6,borderRadius:5,...(p.pressed && {backgroundColor:"#dae9ff"})});
  function Switch(p) {
    const style=p.style || {}, t=p.trackStyle || {};
    const width=t.width || 36, height=t.height || 20, inset=t.padding || 2;
    const knob=p.thumbStyle?.width || height-2*inset;
    const track=view({...t,width,height,borderRadius:height/2,padding:0,
        backgroundColor:p.disabled?"#bcc4d1":p.checked?accent:"#9aa8ba"},
      view({position:"absolute",left:p.checked?width-inset-knob:inset,top:(height-knob)/2,
        width:knob,height:knob,borderRadius:knob/2,backgroundColor:"#ffffff"}));
    const content=[track,...[p.children].flat()];
    // The view host exposes row and column. Apply reverse here before mounting
    // both the label and the knob, and keep overlaid tracks out of the flow.
    const reversed=style.flexDirection==="row-reverse";
    const layout=t.position==="absolute"
      ? {flexDirection:"column",alignItems:"flex-start",marginBottom:8,...style,
         ...(p.checked && {backgroundColor:"#e9f6d5"})}
      : {...horizontal,...style,flexDirection:reversed?"row":style.flexDirection||"row"};
    return action({...p,style:layout,__control:"SwitchButton",__meta:{checked:!!p.checked}},event=>{
      const checked=event?.nativeValue??!p.checked;
      p.onChange?.({checked});
      if (globalThis.galleryDemo) globalThis.nativeLog?.("NSH_SWITCH checked="+Number(checked));
    },reversed?content.reverse():content);
  }
  function Checkbox(p) {
    const mark = view({width:18,height:18,alignItems:"center",justifyContent:"center",borderRadius:4,
      backgroundColor:p.checked || p.indeterminate ? accent : "#cdd7e4"},
      label(p.indeterminate ? "−" : p.checked ? "✓" : "", "#ffffff"));
    return action({...p,__control:"Checkbox",__meta:{checked:!!p.checked}},
      e=>p.onChange?.({checked:e?.nativeValue??!p.checked}),[mark,p.children],horizontal);
  }
  function Radio(p) {
    const ring = view({width:18,height:18,borderRadius:9,padding:4,backgroundColor:p.checked ? accent : line},
      view({width:10,height:10,borderRadius:5,backgroundColor:"#ffffff"}));
    return action({...p,__control:"SwitchButton",__meta:{checked:!!p.checked}},
      e=>!p.checked && e?.nativeValue!==false && p.onChange?.({checked:true}),p.children ?? ring,horizontal);
  }
  function Input(p) {
    return h("Input",{...p,style:[{minHeight:28},p.inputStyle,p.style],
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
      const ratio=e.nativeValue??(e.x/e.width);
      const n=clamp(+(min+Math.round(ratio*(max-min)/step)*step).toFixed(8),min,max);
      const index=values.reduce((a,v,i)=>Math.abs(v-n)<Math.abs(values[a]-n)?i:a,0);
      const value=range ? values.map((v,i)=>i===index?n:v).sort((a,b)=>a-b) : n;
      change(p,value);
      if(!e.dragging)p.onChangeEnd?.({value});
    };
    const start=range ? percent(values[0]):0, end=percent(values.at(-1));
    return action({...p,__control:"Slider",__meta:{value:end/100}},set,[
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
      open && scoped({children:p.children,__control:"Menu"},menus,()=>set(false,"select"),{...panel,...p.popupStyle}));
  }
  function HoverCard(p) {
    const [open,set]=disclosure(p);
    const state=signal({})();
    state.set=set;
    state.hover??=(inside,box)=>{
      if(inside&&!open&&box)state.anchor=box;
      clearTimeout(state.timer);
      const delay=inside?p.openDelay??200:p.closeDelay??120;
      state.timer=setTimeout(()=>state.set(inside,"hover"),delay);
    };
    if(open){
      const [x,y,w,hgt]=state.anchor||[16,16,0,0];
      const left=Math.max(8,Math.min(x,globalThis.popupWidth-316));
      const top=y>globalThis.popupHeight-310?Math.max(8,y-300):y+hgt+(p.offset??6);
      globalThis.popups.push(h(View,{__hover:state.hover,style:{...panel,...p.popupStyle,position:"absolute",top,left}},p.children));
    }
    return h(View,{style:p.style,__hover:state.hover},p.trigger);
  }
  function MenuItem(p) {
    const close=menus.at(-1);
    return action({...p,__control:"MenuItem",__text:p.title??p.value},()=>{p.onSelect?.({value:p.value});if(p.closeOnSelect!==false)close?.();},p.children ?? label(p.title),horizontal);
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
  function Avatar(p) {
    const initials=(p.name||"?").trim().split(/\s+/).slice(0,2).map(w=>w[0]).join("").toUpperCase();
    return view({width:36,height:36,borderRadius:18,backgroundColor:line,alignItems:"center",
      justifyContent:"center",...p.style,...p.fallbackStyle},p.fallback || label(initials));
  }
  function Link(p) {
    return action(p,()=>{p.onPress?.(); p.onOpen?.({href:p.href});if(p.openWith==="system") openUrl?.(p.href);},
      p.children || label(p.title || p.href,accent));
  }
  function SplitView(p) {
    const mode=p.columnVisibility;
    return view({flex:1,flexDirection:"row",...p.style},
      !["doubleColumn","detailOnly"].includes(mode) && p.sidebar && view({width:190},p.sidebar),
      mode!=="detailOnly" && p.content && view({width:245},p.content),
      view({flex:1},p.detail || p.children));
  }
  function Command(p) {
    const query=signal(""), text=p.query ?? query(), term=text.toLowerCase();
    const filtered=p.items.filter(i=>[i.label,i.id,...(i.keywords||[])].join(" ").toLowerCase().includes(term));
    const pick=i=>{if(i && !i.disabled)p.onSelect?.({id:i.id,item:i});};
    return view({...panel,...p.style},Input({value:text,placeholder:p.placeholder,
      onChange:({value})=>{query.set(value);p.onQueryChange?.({query:value});},
      onSubmit:()=>pick(filtered[0])}),
      h("Scroll",{style:{maxHeight:310}},filtered.slice(0,100).map(i=>chip(i.label,()=>pick(i),false,i.disabled))),
      !filtered.length && (p.empty || label("No results",muted)));
  }
  function Tree(p) {
    const open=signal(p.defaultExpanded || []), choice=signal(null), rows=[];
    const expanded=p.expanded ?? open();
    const expand=next=>{open.set(next);p.onExpandedChange?.({expanded:next});};
    const select=id=>{choice.set(id);p.onSelectedChange?.({selected:id});};
    const walk=(nodes,depth)=>{
      for(const node of nodes) {
        const {id,children}=node, active=expanded.includes(id);
        const click=e=>{
          if(children && (e?.nativeValue??!active)!==active)expand(toggle(expanded,id));
          select(id);
        };
        rows.push(action({disabled:node.disabled,__control:"TreeItem",__text:node.label,
          __meta:{depth,expanded:active,branch:!!children,selected:(p.selected??choice())===id}},click,
          label((children ? active ? "−  " : "+  " : "    ")+node.label),
          {paddingLeft:8+depth*16,paddingVertical:5,borderRadius:5,
            backgroundColor:(p.selected??choice())===id?"#dceaff":"#ffffff"}));
        if (children && active) walk(children,depth+1);
      }
    };
    walk(p.items,0);
    const ancestors=(nodes,id)=>{
      for(const item of nodes) {
        if(item.id===id)return [];
        const path=item.children && ancestors(item.children,id);
        if(path)return [item.id,...path];
      }
    };
    p.ref?.({revealItem:id=>{
      const path=ancestors(p.items,id);
      if(path){expand([...new Set([...expanded,...path])]); select(id);}
    }});
    return h("Scroll",{style:p.style,__control:"Tree"},rows);
  }
  const carousels=[];
  function Carousel(p) {return scoped(p,carousels,{...p,seen:0});}
  function CarouselItem(p) {
    const current=carousels.at(-1);
    return current.seen++===(current.index ?? 0) ? group(p) : null;
  }
  function carouselButton(p,delta) {
    const current=carousels.at(-1);
    const index=p.index ?? (current.index??0)+delta;
    return action(p,()=>{
      if(current.seen)current.onChange?.({index:(index+current.seen)%current.seen});
    },p.children || label(delta>0?"›":delta<0?"‹":"•",index===current.index?accent:muted));
  }
  function DatePicker(p) {
    const [open,set]=disclosure(p);
    const initial=(Array.isArray(p.value)?p.value[0]:p.value)||new Date().toISOString();
    const month=signal(new Date(initial.slice(0,7)+"-01T00:00:00Z"));
    const start=signal(null);
    const body=()=>{
      const d=month(),y=d.getUTCFullYear(),m=d.getUTCMonth();
      const move=n=>month.set(new Date(Date.UTC(y,m+n,1)));
      const weeks=[],dayCount=new Date(Date.UTC(y,m+1,0)).getUTCDate();
      for(let i=1-d.getUTCDay();i<=dayCount;i+=7) {
        weeks.push(view({...horizontal,gap:3},Array.from({length:7},(_,j)=>{
          const day=i+j;
          if(day<1||day>dayCount)return view({width:34});
          const value=new Date(Date.UTC(y,m,day)).toISOString().slice(0,10);
          const active=start()===value || p.value?.includes(value);
          const disabled=Array.isArray(p.disabledMatcher)&&p.disabledMatcher.includes(j);
          return action({disabled},()=>{
            if(p.range && !start()){start.set(value);return;}
            change(p,p.range?[start(),value].sort():value);
            start.set(null);set(false,"select");
          },label(day,disabled?muted:active?"#ffffff":ink),
            {width:34,paddingVertical:6,alignItems:"center",borderRadius:5,backgroundColor:active?accent:line});
        })));
      }
      return view(panel,view(horizontal,chip("‹",()=>move(-1)),label(d.toISOString().slice(0,7)),
        chip("›",()=>move(1))),weeks);
    };
    return view(p.style,action(p,()=>set(!open),p.trigger||label(initial)),open&&body());
  }
  function DataTable(p) {
    const start=signal(0), left=signal(0), selection=signal(null);
    const count=p.rowCount ?? p.data.length;
    const reported=signal({})();
    const go=n=>{
      const first=clamp(n,0,Math.max(0,count-10)),end=Math.min(first+10,count);
      start.set(first);
      const sort=p.sort?.key+":"+p.sort?.direction;
      if(reported.start===first&&reported.end===end&&reported.sort===sort)return;
      Object.assign(reported,{start:first,end,sort,rows:null,retried:false});
      p.onVisibleRowsChange?.({range:{start:first,end}});
      return true;
    };
    const requested=go(start());
    // A controlled parent can replace its page during a replay. Re-read the
    // lazy props after a synchronous refill, and retain only the visible
    // slice. A missing page may request one retry per range, never per frame.
    function visibleRows(){
      const offset=reported.start-(p.dataStart??0),data=p.data;
      const length=reported.end-reported.start;
      if(offset>=0&&offset+length<=data.length)return data.slice(offset,offset+length);
    }
    let visible=visibleRows();
    if(!visible&&!requested&&!reported.retried&&p.onVisibleRowsChange){
      reported.retried=true;
      p.onVisibleRowsChange({range:{start:reported.start,end:reported.end}});
      visible=visibleRows();
    }
    if(visible)reported.rows=visible;
    const pan=n=>left.set(clamp(n,0,Math.max(0,p.columns.length-5)));
    p.ref?.({scrollToRow:go,scrollToColumn:k=>pan(p.columns.findIndex(c=>c.key===k))});
    const columns=p.columns.slice(left(),left()+5);
    const cell=(column,text,press,backgroundColor)=>action({},press,label(text,ink,p.fontSize || 13),
      {width:column.width || 100,height:p.rowHeight || 28,padding:4,backgroundColor});
    const header=columns.map((c,i)=>cell(c,c.title,()=>{
      if(c.sortable) p.onSortChange?.({sort:{key:c.key,direction:p.sort?.direction==="descending"?"ascending":"descending"}});
      p.onColumnPress?.({column:left()+i});
    },line));
    const rows=[];
    for(let r=start();r<Math.min(start()+10,count);r++){
      const data=reported.rows?.[r-start()]??p.data[r-(p.dataStart || 0)];
      if(!data)continue;
      rows.push(view({flexDirection:"row"},columns.map((c,i)=>{
        const column=left()+i;
        return cell(c,data[column] ?? data[c.key],()=>{
          const event={row:r,column};
          if(p.cellSelectable||p.rowSelectable!==false){
            selection.set(r);
            p.onSelectionChange?.({selection:p.cellSelectable?event:{row:r}});
          }
          p.onRowPress?.(event);
        },selection()===r?"#dceaff":p.stripe!==false&&r%2?"#f6f8fa":"#ffffff");
      })));
    }
    return h(View,{style:p.style,__control:"Grid",__meta:{columns:columns.length}},
      view(horizontal,chip("‹",()=>pan(left()-5)),chip("›",()=>pan(left()+5)),
      chip("Previous",()=>go(start()-10)),label((start()+1)+" / "+count),chip("Next",()=>go(start()+10))),
      view({flexDirection:"row"},header),rows);
  }
  // TextView's block and inline subset. Keep the visible and searchable
  // strings in the same representation, including line breaks.
  function parseMarkdown(source) {
    const blocks=String(source).split(/\r?\n/).map(line=>{
      const heading=line.match(/^(#{1,6})\s+/);
      if(heading)line=line.slice(heading[0].length);
      const spans=[];
      let start=0;
      for(const match of line.matchAll(/(!?)\[([^\]]*)\]\((\S+?)(?:\s+"([^"]*)")?\)|\*\*(.+?)\*\*|`([^`]+)`/g)){
        if(match.index>start)spans.push({text:line.slice(start,match.index)});
        const [,image,title,url,tooltip,bold,code]=match;
        spans.push({text:title??bold??code,url,tooltip,image:!!image,bold:!!bold,code:!!code});
        start=match.index+match[0].length;
      }
      if(start<line.length)spans.push({text:line.slice(start)});
      return {type:heading?"heading":"paragraph",level:heading?.[1].length,spans};
    });
    return {blocks};
  }
  const blockText=b=>b.spans?.map(s=>s.text).join("") ?? b.text ?? "";
  function TextView(p) {
    const html=p.html?.replace(/<a\s+[^>]*href=["']([^"']+)["'][^>]*>(.*?)<\/a>/gi,"[$2]($1)")
      .replace(/<br\s*\/?\s*>|<\/(?:p|div|h[1-6]|li)>/gi,"\n").replace(/<[^>]+>/g,"")
      .replace(/&lt;/g,"<").replace(/&gt;/g,">").replace(/&amp;/g,"&");
    const doc=p.document || parseMarkdown(p.markdown ?? html ?? "");
    let offset=0;
    return h(View,{style:{gap:3,...p.style},__control:"Text",__text:TextView.plainText(doc)},doc.blocks.map(b=>{
      const size=b.level?Math.max(15,24-b.level*2):14;
      const line=blockText(b);
      const hit=p.searchMatches?.findIndex(m=>m.start>=offset && m.start<offset+line.length);
      offset+=line.length+1;
      return view({flexDirection:"row",flexWrap:"wrap",minHeight:size,
        backgroundColor:hit>=0?(hit===p.currentSearchMatch?"#ffd272":"#fff3bb"):undefined},
        (b.spans || [{text:line}]).map(s=>{
          const text=h(Text,{style:{fontSize:size,color:s.url?accent:ink,fontWeight:b.level||s.bold?700:400,
            backgroundColor:s.code?"#e3e9f1":undefined,flexShrink:1}},s.text);
          if(!s.url)return text;
          return action({},()=>s.image?p.onImagePress?.({image:{src:s.url,alt:s.text}}):
            p.onLinkPress?p.onLinkPress({url:s.url}):openUrl?.(s.url),text);
        }));
    }));
  }
  TextView.parse=parseMarkdown;
  TextView.plainText=doc=>doc.blocks.map(blockText).join("\n");
  // Keep unquantized OKLCH coordinates when editing a theme token. Only
  // convert to sRGB for the screen and the picker event's canonical value.
  const colors=[];
  const colorByte=n=>Math.round(clamp(n,0,255));
  const hexColor=c=>"#"+[c.red,c.green,c.blue,c.alpha*255/100].map(v=>colorByte(v).toString(16).padStart(2,"0")).join("");
  function fromRgb(red,green,blue,alpha=100) {
    const high=Math.max(red,green,blue),low=Math.min(red,green,blue),d=high-low;
    const h=!d?0:high===red?(green-blue)/d:high===green?(blue-red)/d+2:(red-green)/d+4;
    return {red,green,blue,alpha,hue:(h*60+360)%360,saturation:high?100*d/high:0,
      brightness:high/2.55,lightness:(high+low)/5.1};
  }
  function fromHsb({hue,saturation,brightness,alpha}){
    const rgb=n=>{
      const k=(n+hue/60)%6;
      return brightness*2.55*(1-saturation/100*clamp(Math.min(k,4-k),0,1));
    };
    return fromRgb(rgb(5),rgb(3),rgb(1),alpha);
  }
  function fromLch({lightness,chroma,hue,alpha}){
    const a=chroma*Math.cos(hue*Math.PI/180),b=chroma*Math.sin(hue*Math.PI/180);
    const l=(lightness/100+0.39633778*a+0.21580376*b)**3;
    const m=(lightness/100-0.10556135*a-0.06385417*b)**3;
    const s=(lightness/100-0.08948418*a-1.29148555*b)**3;
    const encode=x=>255*clamp(x<=0.0031308?12.92*x:1.055*x**(1/2.4)-0.055,0,1);
    return {...fromRgb(encode(4.07674*l-3.30771*m+0.23097*s),encode(-1.26844*l+2.60976*m-0.34132*s),
      encode(-0.0042*l-0.70342*m+1.70762*s),alpha),lightness,chroma,hue};
  }
  function parseColor(value){
    const hex=/^#?([a-f\d]{6})([a-f\d]{2})?$/i.exec(value);
    if(hex)return fromRgb(...hex[1].match(/../g).map(s=>parseInt(s,16)),parseInt(hex[2]||"ff",16)/2.55);
    const css=/^(rgb|oklch)\(\s*([\d.]+)%?[, ]+([\d.]+)[, ]+([\d.]+)(?:\s*\/\s*([\d.]+))?\s*\)$/i.exec(value);
    if(css){
      const [x,y,z,a]=css.slice(2).map(Number);
      const alpha=css[5]==null?100:a*100;
      if([x,y,z,alpha].every(Number.isFinite))return css[1].toLowerCase()==="rgb"?fromRgb(x,y,z,alpha):
        fromLch({lightness:x,chroma:y,hue:z,alpha});
    }
  }
  function formatColor(c,format){
    const tail=colorByte(c.alpha*255/100)===255?"":" / "+ +(c.alpha/100).toFixed(2);
    if(format==="rgb")return "rgb("+[c.red,c.green,c.blue].map(colorByte).join(" ")+tail+")";
    if(format==="oklch"&&c.chroma!=null)return "oklch("+[+c.lightness.toFixed(1)+"%",+c.chroma.toFixed(3),+c.hue.toFixed(1)].join(" ")+tail+")";
    if(format==="hsb"||format==="hsl"){
      const l=c.lightness, sl=l>0&&l<100?100*(c.brightness-l)/Math.min(l,100-l):0;
      const [sat,last]=format==="hsb"?[c.saturation,c.brightness]:[sl,l];
      return format+"("+ +c.hue.toFixed(1)+" "+ +sat.toFixed(1)+"% "+ +last.toFixed(1)+"%"+tail+")";
    }
    return hexColor(c).slice(0,tail?9:7);
  }
  function ColorPicker(p){
    const color=parseColor(p.value)||fromRgb(0,0,0);
    function pick(c){
      if(!c||p.disabled)return;
      const event={value:hexColor(c),formatted:formatColor(c,p.format)};
      p.onChange?.(event);
      p.onChangeEnd?.(event);
    }
    return scoped(p,colors,{color,pick},{});
  }
  const channelMax={red:255,green:255,blue:255,hue:360,chroma:0.4};
  function channelOf(p){
    const {color,pick}=colors.at(-1);
    const max=channelMax[p.channel]??100;
    const c={...color};
    if(p.colorSpace==="hsl")c.saturation=c.lightness>0&&c.lightness<100?
      (c.brightness-c.lightness)*100/Math.min(c.lightness,100-c.lightness):0;
    const set=n=>{
      if(!Number.isFinite(n))return;
      const next={...c,[p.channel]:clamp(n,0,max)};
      if(p.channel==="alpha")pick(next);
      else if(p.colorSpace==="oklch")pick(fromLch({...next,chroma:next.chroma??0}));
      else if(p.colorSpace==="rgb")pick(fromRgb(next.red,next.green,next.blue,next.alpha));
      else {
        if(p.colorSpace==="hsl"){
          const l=next.lightness;
          next.brightness=l+Math.min(l,100-l)*next.saturation/100;
          next.saturation=next.brightness?200*(1-l/next.brightness):0;
        }
        pick(fromHsb(next));
      }
    };
    return {max,set,value:c[p.channel]??0};
  }
  function ColorField(p){
    const {color,pick}=colors.at(-1), {value,set}=channelOf(p), draft=signal(null);
    const shown=p.channel?String(+value.toFixed(p.channel==="chroma"?3:1)):formatColor(color,p.format);
    return Input({...p,value:draft()?.shown===shown?draft().text:shown,onChange:e=>draft.set({shown,text:e.value}),
      onSubmit:e=>{draft.set(null);if(p.channel)set(+e.value);else pick(parseColor(e.value.trim()));}});
  }
  function ColorSlider(p){
    const {max,set,value}=channelOf(p);
    return Slider({...p,max,value,step:max<1?0.001:1,onChange:e=>set(e.value)});
  }
  function ColorSwatch(p){
    const {color,pick}=colors.at(-1)||{};
    const item=parseColor(p.color)||color;
    return action({...p,style:{width:24,height:24,...p.style,backgroundColor:item?hexColor(item):line}},
      p.color&&pick?()=>pick(item):undefined,p.children);
  }
  function ColorArea(p){
    const {color,pick}=colors.at(-1);
    const rows=Array.from({length:7},(_,y)=>view({flex:1,flexDirection:"row"},
      Array.from({length:10},(_,x)=>view({flex:1,backgroundColor:hexColor(fromHsb({...color,
        saturation:x*100/9,brightness:100-y*100/6,alpha:100}))}))));
    rows.push(view({position:"absolute",width:10,height:10,borderRadius:5,backgroundColor:"#ffffff",
      left:color.saturation+"%",top:(100-color.brightness)+"%",marginLeft:-5,marginTop:-5}));
    return action(p,e=>pick(fromHsb({...color,saturation:clamp(e.x/e.width*100,0,100),
      brightness:clamp(100-e.y/e.height*100,0,100)})),rows,{height:160});
  }
  // The xserverd host cannot sample pixels outside this window.
  const ColorEyeDropper=()=>null;
  // Line-based LCS for short documents. Cap memory for large documents by
  // treating unmatched middle lines as a replacement after common context.
  function textDiff(before,after) {
    const a=before?before.split("\n"):[], b=after?after.split("\n"):[];
    const rows=[];
    let i=0,j=0,m=a.length,n=b.length;
    const same=()=>rows.push({old:i++,next:j++,text:a[i-1]});
    while(i<m&&j<n&&a[i]===b[j])same();
    while(m>i&&n>j&&a[m-1]===b[n-1]){m--;n--;}
    const w=n-j+1, slots=(m-i+1)*w;
    let lcs;
    const at=(x,y)=>(x-first)*w+y-second,first=i,second=j;
    if(slots<=131072){
      lcs=new Uint32Array(slots);
      for(let x=m-1;x>=i;x--)for(let y=n-1;y>=j;y--){
        lcs[at(x,y)]=a[x]===b[y]?1+lcs[at(x+1,y+1)]:Math.max(lcs[at(x+1,y)],lcs[at(x,y+1)]);
      }
    }
    while(i<m||j<n){
      if(i<m&&j<n&&a[i]===b[j])same();
      else if(j===n||(i<m&&(!lcs||lcs[at(i+1,j)]>=lcs[at(i,j+1)])))rows.push({old:i,text:a[i++]});
      else rows.push({next:j,text:b[j++]});
    }
    while(i<a.length)same();
    return rows;
  }
  function patchDiff(patch){
    const rows=[];
    let i,j;
    for(const line of patch.split("\n")){
      const h=line.match(/^@@ -(\d+)(?:,\d+)? \+(\d+)(?:,\d+)? @@(.*)/);
      if(h){i=+h[1]-1;j=+h[2]-1;rows.push({header:h[3]});continue;}
      if(i==null||!/^[-+ ]/.test(line))continue;
      rows.push({old:line[0]==="+"?undefined:i++,next:line[0]==="-"?undefined:j++,text:line.slice(1)});
    }
    return rows;
  }
  function DiffView(p){
    const rows=p.patch!=null?patchDiff(p.patch):textDiff(p.oldValue,p.newValue);
    const hunks=[], stats={added:0,deleted:0,hunks:0};
    let current;
    for(const r of rows){
      if(r.header!=null||(r.old!=null&&r.next!=null)){current=null;continue;}
      if(!current){
        current={index:hunks.length,oldLines:0,newLines:0,removed:[],added:[]};
        hunks.push(current);stats.hunks++;
      }
      r.hunk=current;
      if(r.old==null){stats.added++;current.newLines++;current.added.push(r);}
      else {stats.deleted++;current.oldLines++;current.removed.push(r);}
    }
    const prev=signal({})(), expanded=signal(!!p.expandAll), active=signal(-1);
    if(prev.added!==stats.added||prev.deleted!==stats.deleted||prev.hunks!==stats.hunks){
      Object.assign(prev,stats);
      p.onStatsChange?.({stats});
    }
    function apply(index,accept){
      if(!hunks[index]||p.patch!=null)return;
      const result=rows.filter(r=>r.hunk===hunks[index]?accept?r.next!=null:r.old!=null:accept?r.old!=null:r.next!=null)
        .map(r=>r.text).join("\n");
      p.onChange?.({change:{oldValue:accept?result:p.oldValue,newValue:accept?p.newValue:result}});
    }
    p.ref?.({acceptHunk:i=>apply(i,true),revertHunk:i=>apply(i,false),goToHunk:i=>active.set(i),
      expandAll:()=>expanded.set(true),collapseAll:()=>expanded.set(false)});
    const split=p.layout==="split", rendered=[];
    function cell(r,side){
      if(!r)return view({flex:1});
      const old=side==="old", line=old?r.old:r.next;
      const type=r.old==null?"+":r.next==null?"-":" ";
      return action({},()=>p.onLineNumberPress?.({line:{line,side}}),
        label(String(line+1).padStart(3)+" "+type+" "+r.text,ink,12),
        {flex:1,height:20,overflow:"hidden",backgroundColor:type==="+"?"#d8f8e5":type==="-"?"#fee2e2":"#ffffff"});
    }
    let skip=0;
    for(let i=0;i<rows.length;i++){
      const r=rows[i],h=r.hunk;
      if(r.header!=null){rendered.push(p.renderSeparator?.(r)??label(r.header));continue;}
      if(!h){
        if(hunks.length&&!expanded()&&p.patch==null&&!rows.slice(Math.max(0,i-3),i+4).some(row=>row.hunk)){
          skip++;continue;
        }
        if(skip){rendered.push(chip("Show "+skip+" lines",()=>expanded.set(true)));skip=0;}
        rendered.push(view({flexDirection:"row",height:20},split&&cell(r,"old"),cell(r,"new")));
        continue;
      }
      if(rows[i-1]?.hunk===h)continue;
      if(active()===h.index)rendered.push(view({height:3,backgroundColor:accent}));
      if(p.renderHunkActions)rendered.push(view({...horizontal,justifyContent:"flex-end"},p.renderHunkActions(h)));
      if(split){
        for(let k=0;k<Math.max(h.oldLines,h.newLines);k++)rendered.push(view({flexDirection:"row",height:20},
          cell(h.removed[k],"old"),cell(h.added[k],"new")));
      }else for(const item of [...h.removed,...h.added])rendered.push(view({height:20},cell(item,item.old==null?"new":"old")));
    }
    if(skip)rendered.push(chip("Show "+skip+" lines",()=>expanded.set(true)));
    return h("Scroll",{style:{flex:1,...p.style}},rendered);
  }
  // The native input host edits one line. Mount a row per source line and
  // keep document operations, diagnostics and search in document offsets.
  function Editor(p){
    const documents=signal(new Map())(), key=p.language||"";
    if(!documents.has(key))documents.set(key,{text:p.defaultValue??"",line:0,undo:[],redo:[],current:0});
    const doc=documents.get(key);
    const value=p.value??doc.text,lines=value.split("\n"),refs=[];
    const revision=signal(0);
    revision(); // Read the mutable document and selection version.
    const refresh=()=>revision.set(revision()+1);
    function change(next,remember=true){
      if(p.readOnly||next===value)return;
      if(remember){
        doc.undo.push(value);
        if(doc.undo.length>40)doc.undo.shift();
        doc.redo=[];
      }
      doc.text=next;
      p.onChange?.({value:next});
      refresh();
    }
    const offset=pos=>lines.slice(0,pos.line).reduce((n,s)=>n+s.length+1,0)+pos.column;
    const position=n=>{
      const before=value.slice(0,n).split("\n");
      return {line:before.length-1,column:before.at(-1).length};
    };
    function setSelections(selections){
      if(!selections.length)return;
      doc.line=clamp(selections.at(-1).head.line,0,lines.length-1);
      doc.selection=selections.at(-1);
      p.onSelectionChange?.({selections});
    }
    const cursor=at=>setSelections([{head:at,anchor:at}]);
    const search=p.search||{},matches=[];
    let error;
    if(search.query){
      const literal=search.query.replace(/[.*+?^$()|[\]{}\\]/g,"\\$&");
      const source=search.regex?search.query:literal;
      try{
        const pattern=new RegExp(search.wholeWord?"\\b(?:"+source+")\\b":source,search.caseSensitive?"g":"gi");
        for(const match of value.matchAll(pattern))matches.push({start:match.index,end:match.index+match[0].length});
      }catch(e){error=e.message;}
    }
    doc.current=clamp(doc.current,0,Math.max(0,matches.length-1));
    const result={count:matches.length,current:matches.length?doc.current:undefined,error};
    const signature=JSON.stringify(result);
    if(doc.result!==signature){
      doc.result=signature;
      p.onSearchChange?.({result});
    }
    function edit(edits){
      let next=value;
      for(const item of edits.slice().sort((a,b)=>offset(b.range.start)-offset(a.range.start))){
        next=next.slice(0,offset(item.range.start))+(item.text??item.newText??"")+next.slice(offset(item.range.end));
      }
      change(next);
    }
    function replace(text,all){
      const hits=all?matches:matches.slice(doc.current,doc.current+1);
      let next=value;
      for(const m of hits.slice().reverse())next=next.slice(0,m.start)+text+next.slice(m.end);
      change(next);
      return {count:hits.length};
    }
    const focus=()=>refs[doc.line]?.focus();
    function run(command){
      if(command==="undo"&&doc.undo.length){doc.redo.push(value);change(doc.undo.pop(),false);}
      if(command==="redo"&&doc.redo.length){doc.undo.push(value);change(doc.redo.pop(),false);}
      if(command==="toggleComment"){
        const line=lines[doc.line]||"";
        lines[doc.line]=/^\s*\/\//.test(line)?line.replace(/^(\s*)\/\/ ?/,"$1"):"// "+line;
        change(lines.join("\n"));
      }
      if(command==="selectAll")setSelections([{anchor:position(0),head:position(value.length)}]);
      if(command==="findWithSelection"&&doc.selection){
        const a=offset(doc.selection.anchor),b=offset(doc.selection.head);
        p.onFindWithSelection?.({query:value.slice(Math.min(a,b),Math.max(a,b))});
      }
      if((command==="findNext"||command==="findPrevious")&&matches.length){
        doc.current=(doc.current+(command==="findNext"?1:-1)+matches.length)%matches.length;
        const match=matches[doc.current];
        setSelections([{anchor:position(match.start),head:position(match.end)}]);
        refresh();
      }
    }
    p.ref?.({focus,edit,setSelections,run,replace:text=>replace(text,false),replaceAll:text=>replace(text,true),
      revealPosition:pos=>{doc.line=pos.line;focus();},
      showCompletions:()=>p.onCompletionRequest?.({id:revision(),position:doc.selection?.head??position(0)}),
      presentCompletions:(id,items)=>{if(id===revision()){doc.items=items.slice(0,6);refresh();}}});
    const hit=matches[doc.current];
    const highlighted=hit&&position(hit.start).line;
    return h("Scroll",{style:{flex:1,...p.style}},lines.map((text,i)=>{
      const diagnostic=p.diagnostics?.find(d=>d.range.start.line===i);
      const field=Input({value:text,readOnly:p.readOnly,style:{flex:1,minHeight:21,height:21,fontSize:13,
        backgroundColor:i===highlighted?"#fff1ae":diagnostic?"#fff1ed":"#ffffff"},
        ref:r=>{refs[i]=r;if(doc.focus===i){delete doc.focus;r.focus();}},
        onFocus:()=>cursor({line:i,column:text.length}),
        onChange:e=>{lines[i]=e.value;change(lines.join("\n"));cursor({line:i,column:e.value.length});},
        onSubmit:()=>{if(p.readOnly)return;lines.splice(i+1,0,"");doc.focus=i+1;change(lines.join("\n"));}});
      return [view({flexDirection:"row",height:21},p.lineNumbers!==false&&
        action({},()=>{p.onLineNumberPress?.({line:i});refs[i]?.focus();},label(i+1,diagnostic?"#b34626":muted,12),{width:38}),
        field),p.blocks?.filter(b=>b.line===i).map(b=>p.renderBlock?.(b)),
        doc.line===i&&doc.items?.map(item=>chip(item.label,()=>{
          doc.items=null;lines[i]+=item.insertText??item.label;change(lines.join("\n"));p.onCompletionAccept?.({item});
        }))];
    }));
  }
  // Markdown-backed editing. Positions refer to the serialized document.
  // The session lives in a signal slot, while event handlers and view refs
  // belong to the current render so a replay never duplicates subscriptions.
  class RichEditorPlugin {
    constructor(key){this.key=key;this.capturing=false;}
    captureKeys(keys,fn){this.keys=keys;this.handler=fn;}
  }
  const command=(name,args={})=>({name,args});
  const chain=commands=>command("chain",{commands});
  const insertContent=content=>command("insertContent",{content});
  const insertContentAt=(pos,content)=>command("insertContent",{pos,content});
  const setNode=(type,attrs)=>command("setNode",{type,...attrs});
  const setTextSelection=pos=>command("setTextSelection",{pos});
  const prefixes={paragraph:"",blockquote:"> ",bulletList:"- ",orderedList:"1. ",taskList:"- [ ] ",codeBlock:"    ",callout:"> "};
  const marks={bold:"**",italic:"*",strike:"~~",code:"`",highlight:"=="};
  const prefixOf=(type,args)=>type==="heading"?"#".repeat(clamp(args.level||1,1,6))+" ":prefixes[type];
  function serialize(node){
    if(typeof node==="string")return node;
    if(Array.isArray(node))return node.map(serialize).join("\n");
    if(node.type==="text"){
      let text=node.text;
      for(const mark of node.marks||[]){
        const marker=marks[mark.type];
        if(marker)text=marker+text+marker;
        if(mark.type==="link")text="["+text+"]("+mark.attrs.href+")";
      }
      return text;
    }
    return (prefixOf(node.type,node.attrs||{})||"")+(node.attrs?.symbol||
      (node.content||[]).map(serialize).join(node.type==="doc"?"\n":""));
  }
  function blockInfo(line){
    const prefix=line.match(/^(?:#{1,6} |- \[[ xX]\] |- |[0-9]+\. |> |    )/)?.[0]||"";
    const type=prefix.startsWith("#")?"heading":prefix.startsWith("- [")?"taskList":
      /^\d/.test(prefix)?"orderedList":Object.keys(prefixes).find(k=>prefixes[k]===prefix);
    const attrs=type==="heading"?{level:prefix.length-1}:{};
    return {type,prefix,attrs,text:line.slice(prefix.length)};
  }
  function createRichEditor(options={}){
    const state=signal({text:null,undo:[],redo:[],from:0,to:0})(), revision=signal(0);
    if(state.text==null){
      state.doc=options.doc;
      state.text=serialize(options.doc??options.content??"");
    }
    const boxes=new Map();
    const snapshot=()=>({text:state.text,doc:state.doc});
    const handlers=new Map(),decorations=new Map();
    const plugins=[...(options.plugins||[]),...(options.extensions||[]).flatMap(x=>x.addProseMirrorPlugins?.()||[])];
    function notify(update){
      revision.set(revision()+1);
      for(const name of update?["revision","update","transaction"]:["revision"])
        handlers.get(name)?.forEach(fn=>fn({editor,revision:revision()}));
    }
    function select(from,to=from){
      state.from=clamp(from,0,state.text.length);
      state.to=clamp(to,0,state.text.length);
      notify(false);
    }
    function write(text,pos,remember=true,doc){
      if(text===state.text&&doc===state.doc)return false;
      if(remember){
        state.undo.push(snapshot());
        if(state.undo.length>40)state.undo.shift();
        state.redo=[];
      }
      state.text=text;state.doc=doc;
      state.from=state.to=clamp(pos,0,text.length);
      notify(true);
      return true;
    }
    function replace(from,to,text){
      return write(state.text.slice(0,from)+text+state.text.slice(to),from+text.length);
    }
    function block(pos=state.to){
      const start=state.text.slice(0,pos).lastIndexOf("\n")+1;
      const next=state.text.indexOf("\n",pos),end=next<0?state.text.length:next;
      return {...blockInfo(state.text.slice(start,end)),start,end};
    }
    function link(){return block().text.match(/\[([^\]]+)\]\(([^)]+)\)/);}
    function isActive(type,attrs){
      const b=block();
      if(type==="link")return !!link();
      if(marks[type])return b.text.startsWith(marks[type])&&b.text.endsWith(marks[type]);
      return b.type===type&&(!attrs?.level||attrs.level===b.attrs.level);
    }
    function can(cmd){
      if(cmd.name==="undo")return state.undo.length>0;
      if(cmd.name==="redo")return state.redo.length>0;
      if(cmd.name==="chain")return cmd.args.commands.every(can);
      return /^(toggle(Bold|Italic|Strike|Code|CodeBlock|Heading|Blockquote|BulletList|OrderedList|TaskList|Highlight)|setParagraph|setNode|setTextSelection|setNodeSelection|insertContent|deleteRange|deleteSelection|insertTable|setLink|unsetLink|extendMarkRange|setHorizontalRule|createParagraphNear|liftListItem|sinkListItem)$/.test(cmd.name);
    }
    function run(cmd){
      if(!can(cmd))return false;
      const {name,args}=cmd,b=block();
      const lo=Math.min(state.from,state.to),hi=Math.max(state.from,state.to);
      if(name==="chain")return args.commands.every(run);
      if(name==="undo"||name==="redo"){
        state[name==="undo"?"redo":"undo"].push(snapshot());
        const prev=state[name].pop();
        return write(prev.text,hi,false,prev.doc);
      }
      if(name==="setTextSelection"){
        const {pos}=args;
        select(pos.from??pos,pos.to??pos);return true;
      }
      if(name==="setNodeSelection"){
        const at=block(args.pos);
        select(at.start,at.end);return true;
      }
      if(name==="deleteSelection")return replace(lo,hi,"");
      if(name==="deleteRange")return replace(args.from,args.to,"");
      if(name==="insertContent"&&state.doc){
        const items=state.doc.content.slice();
        const [row=items.length-1,col]=state.path||[];
        const item=typeof args.content==="string"?{type:"text",text:args.content}:args.content;
        const extension=editor.extensions.find(e=>e.name===item.type);
        if(item.type==="text"||extension?.node?.inline){
          const content=(items[row]?.content||[]).slice();
          content.splice(col==null?content.length:col+1,0,item);
          if(items[row]?.content)items[row]={...items[row],content};
          else items.splice(row+1,0,{type:"paragraph",content});
        }else items.splice(row+1,0,item);
        return editor.setContent({...state.doc,content:items});
      }
      if(name==="insertContent")return replace(args.pos??lo,args.pos??hi,serialize(args.content));
      if(name==="insertTable"){
        const row=body=>"|"+(" "+body+" |").repeat(clamp(args.cols||3,1,16));
        return replace(lo,hi,"\n"+[row(""),row("---"),...Array(clamp((args.rows||3)-1,0,40)).fill(row(""))].join("\n")+"\n");
      }
      if(name==="setHorizontalRule")return replace(b.start,b.end,"---");
      if(name==="createParagraphNear")return replace(b.end,b.end,"\n");
      if(name==="liftListItem")return state.text.startsWith("  ",b.start)&&replace(b.start,b.start+2,"");
      if(name==="sinkListItem")return replace(b.start,b.start,"  ");
      if(name==="extendMarkRange"){
        const match=link();
        if(match){const start=b.start+b.prefix.length+match.index;select(start,start+match[0].length);}
        return true;
      }
      const first=lo===hi?b.start+b.prefix.length:lo,last=lo===hi?b.end:hi;
      const body=state.text.slice(first,last);
      if(name==="setLink"||name==="unsetLink"){
        const title=body.replace(/^\[([^\]]+)\]\([^)]+\)$/,"$1");
        return replace(first,last,name==="setLink"?"["+title+"]("+args.href+")":title);
      }
      const type=name==="setNode"?args.type:name==="setParagraph"?"paragraph":name[6].toLowerCase()+name.slice(7);
      const mark=marks[type];
      if(mark)return replace(first,last,body.startsWith(mark)&&body.endsWith(mark)?
        body.slice(mark.length,-mark.length):mark+body+mark);
      const prefix=prefixOf(type,args);
      return prefix!=null&&replace(b.start,b.end,(name.startsWith("toggle")&&prefix===b.prefix?"":prefix)+b.text);
    }
    const editor={run,can,isActive,plugins,select,replace,decorations,
      get revision(){return revision();},get undoDepth(){return state.undo.length;},
      get selection(){return {type:"text",anchor:state.from,head:state.to,empty:state.from===state.to};},
      extensions:options.extensions||[],get structured(){return !!state.doc;},
      get selectedNode(){return state.path?.join(".");},
      selectNode:path=>{state.path=path;notify(false);},
      boxes,nodeRect:pos=>boxes.get(block(pos).start)??null,
      pageCoordsAtPos:pos=>boxes.get(block(pos).start)??null,
      pageNodeRect:pos=>boxes.get(block(pos).start)??null,
      posAtPageCoords:point=>{
        for(const [pos,bounds] of boxes)if(point.y>=bounds.y&&point.y<bounds.y+bounds.height)return pos;
        return null;
      },
      get doc(){return state.doc??{type:"doc",content:state.text.split("\n").map(line=>{
        const {type,attrs,text}=blockInfo(line);
        return {type,attrs,content:text?[{type:"text",text}]:[]};
      })};},
      getJSON:()=>editor.doc,getMarkdown:()=>state.text,
      getText:()=>state.text.split("\n").map(line=>blockInfo(line).text.replace(/\[([^\]]+)\]\([^)]+\)/g,"$1")
        .replace(/\*\*|~~|==|\*|`/g,"")).join("\n"),
      setContent:content=>write(serialize(content),0,true,content?.type==="doc"?content:undefined),insertContent:content=>run(insertContent(content)),
      getAttributes:type=>type==="link"?{href:link()?.[2]}:block().attrs,
      findParentNode:type=>isActive(type)?{...block(),depth:1}:null,
      resolve:pos=>{const b=block(pos);return {depth:pos===b.start?0:1,start:b.start+1,end:b.end,parent:b.type};},
      nodeAt:pos=>{const b=block(pos);return pos<state.text.length?{type:b.type,attrs:b.attrs,content:[{type:"text",text:b.text}]}:null;},
      on:(name,fn)=>{if(!handlers.has(name))handlers.set(name,new Set());handlers.get(name).add(fn);return ()=>handlers.get(name).delete(fn);},
      focus:()=>editor.input?.focus(),blur:()=>editor.input?.blur(),
      setDecorations:(key,items)=>decorations.set(key,items),
      suggestion:key=>{
        const spec=plugins.find(p=>p.key===key);
        if(!spec?.char)return null;
        const before=state.text.slice(0,state.to),from=before.lastIndexOf(spec.char);
        if(from<0||/\s/.test(before.slice(from)))return null;
        return {active:true,query:before.slice(from+1),range:{from,to:state.to},keyCount:0};
      }
    };
    return editor;
  }
  function nodeDocument(e,p){
    const root=e.doc;
    function render(node,path){
      const extension=e.extensions.find(x=>x.name===node.type);
      function update(next){
        function rewrite(n,depth){
          if(depth===path.length)return next;
          return {...n,content:n.content.map((v,i)=>i===path[depth]?rewrite(v,depth+1):v).filter(Boolean)};
        }
        e.setContent(rewrite(root,0));
      }
      if(extension?.addNodeView)return h(extension.addNodeView(),{
        node,selected:e.selectedNode===path.join("."),deleteNode:()=>update(null),
        updateAttributes:attrs=>update({...node,attrs:{...node.attrs,...attrs}})});
      if(node.type==="text")return Input({value:node.text,multiline:true,style:{fontSize:14,minHeight:22},
        onFocus:()=>e.selectNode(path),onChange:({value})=>update({...node,text:value})});
      return view({flexDirection:"row",flexWrap:"wrap",gap:4,alignItems:"center"},
        node.content?.map((item,i)=>render(item,path.concat(i))));
    }
    return h("Scroll",{style:{flex:1,...p.style}},root.content.map((item,i)=>render(item,[i])));
  }
  function RichEditor(p){
    const e=p.editor;
    void e.revision; // Subscribe the view, even for an externally supplied editor.
    if(e.structured)return nodeDocument(e,p);
    const lines=e.getMarkdown().split("\n");
    const page=signal(0), first=clamp(page(),0,Math.max(0,lines.length-1));
    const refs=[], rows=[];
    let pos=0;
    for(let i=0;i<first;i++)pos+=lines[i].length+1;
    for(let i=first;i<Math.min(first+32,lines.length);i++){
      const raw=lines[i],start=pos,end=pos+raw.length,b=blockInfo(raw);
      pos=end+1;
      const title=b.type==="heading",active=e.selection.head>=start&&e.selection.head<=end;
      const size=title?24-b.attrs.level*2:14;
      rows.push(Input({value:raw,multiline:true,onLayout:({bounds})=>e.boxes.set(start,bounds),placeholder:p.placeholder??p.placeholders?.[b.type],
        style:{fontSize:size,fontWeight:title?700:400,minHeight:size+8,color:title?accent:ink,
          backgroundColor:active?"#eef5ff":b.type==="codeBlock"?line:"#ffffff"},
        ref:r=>{refs[i]=r;if(active)e.input=r;},onFocus:()=>{e.input=refs[i];e.select(end);},
        onChange:({value})=>e.replace(start,end,value)}));
    }
    return view({flex:1,...p.style},lines.length>32&&view(horizontal,
      chip("Previous",()=>page.set(first-32),false,first===0),label(first+1+" / "+lines.length),
      chip("Next",()=>page.set(first+32),false,first+32>=lines.length)),
      h("Scroll",{style:{flex:1}},rows),p.bubbleMenu);
  }
  return {RichEditor,RichEditorPlugin,createRichEditor,command,chain,insertContent,insertContentAt,setNode,setTextSelection,
    StarterKit:{name:"starterKit",marks},TableKit:{name:"tableKit",commands:["insertTable"]},
    defineExtension:spec=>Object.freeze({...spec}),suggestion:spec=>({...spec}),
    undo:()=>command("undo"),redo:()=>command("redo"),deleteRange:range=>command("deleteRange",range),
    extendMarkRange:type=>command("extendMarkRange",{type}),setNodeSelection:pos=>command("setNodeSelection",{pos}),
    wrapIn:setNode,liftListItem:type=>command("liftListItem",{type}),sinkListItem:type=>command("sinkListItem",{type}),
    Editor,DiffView,ColorPicker,ColorField,ColorSlider,ColorSwatch,ColorArea,ColorEyeDropper,
    TextView,Avatar,AvatarGroup:row,Link,SplitView,Tree,Command,Carousel,CarouselItem,CarouselContent:group,
    CarouselPrevious:p=>carouselButton(p,-1),CarouselNext:p=>carouselButton(p,1),
    CarouselPagination:row,CarouselPaginationItem:p=>carouselButton(p,0),
    ResizablePanelGroup:row,ResizablePanel:wrapper({flex:1}),DataTable,DatePicker,
    createNavStack, NavStack, NavPage, Input, Button, Switch, Radio, Checkbox, RadioGroup:group,
    Toggle, ToggleGroup:row, Tabs:row, Tab, Progress, Slider, NumberInput, OtpInput, Collapsible,
    Accordion, AccordionItem, AccordionHeader:group, AccordionTrigger, AccordionPanel,
    Pagination, Menu, MenuItem, MenuSeparator:separator, Submenu:Menu, MenuButton:Button, MenuBar:row,
    Popover:Menu, ContextMenu:Menu, HoverCard, Tooltip:p=>h("Tooltip",p,p.children),
    Select, Combobox:p=>Select({...p,searchable:true}), AlertDialog, Dialog, Sheet:Dialog,
    Scrollbar, TitleBar:row, ToastManager, ToastStack:group, Toast:group, Toolbar:row,
    ToolbarGroup:row, ToolbarSeparator:separator};
};
