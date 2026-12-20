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
    return action({...p,style:layout},()=>{
      p.onChange?.({checked:!p.checked});
      if (globalThis.galleryDemo) globalThis.nativeLog?.("NSH_SWITCH checked="+Number(!p.checked));
    },reversed?content.reverse():content);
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
    return action(p,()=>{p.onSelect?.({value:p.value});if(p.closeOnSelect!==false)close?.();},p.children ?? label(p.title),horizontal);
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
        const click=()=>{
          if(children) expand(toggle(expanded,id));
          select(id);
        };
        rows.push(action({disabled:node.disabled},click,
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
    return h("Scroll",{style:p.style},rows);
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
    const go=n=>{
      const first=clamp(n,0,Math.max(0,count-10));
      start.set(first);
      p.onVisibleRowsChange?.({range:{start:first,end:Math.min(first+10,count)}});
    };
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
      const data=p.data[r-(p.dataStart || 0)];
      if(!data)continue;
      rows.push(view({flexDirection:"row"},columns.map((c,i)=>{
        const column=left()+i;
        return cell(c,data[column] ?? data[c.key],()=>{
          const event={row:r,column};
          selection.set(r);p.onSelectionChange?.({selection:event});p.onRowPress?.(event);
        },selection()===r?"#dceaff":r%2?"#f6f8fa":"#ffffff");
      })));
    }
    return view(p.style,view(horizontal,chip("‹",()=>pan(left()-5)),chip("›",()=>pan(left()+5)),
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
    return view({gap:3,...p.style},doc.blocks.map(b=>{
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
  return {ColorPicker,ColorField,ColorSlider,ColorSwatch,ColorArea,ColorEyeDropper,
    TextView,Avatar,AvatarGroup:row,Link,SplitView,Tree,Command,Carousel,CarouselItem,CarouselContent:group,
    CarouselPrevious:p=>carouselButton(p,-1),CarouselNext:p=>carouselButton(p,1),
    CarouselPagination:row,CarouselPaginationItem:p=>carouselButton(p,0),
    ResizablePanelGroup:row,ResizablePanel:wrapper({flex:1}),DataTable,DatePicker,
    createNavStack, NavStack, NavPage, Input, Button, Switch, Radio, Checkbox, RadioGroup:group,
    Toggle, ToggleGroup:row, Tabs:row, Tab, Progress, Slider, NumberInput, OtpInput, Collapsible,
    Accordion, AccordionItem, AccordionHeader:group, AccordionTrigger, AccordionPanel,
    Pagination, Menu, MenuItem, MenuSeparator:separator, Submenu:Menu, MenuButton:Button, MenuBar:row,
    Popover:Menu, ContextMenu:Menu, HoverCard:Menu, Tooltip:p=>p.trigger||p.children,
    Select, Combobox:p=>Select({...p,searchable:true}), AlertDialog, Dialog, Sheet:Dialog,
    Scrollbar, TitleBar:row, ToastManager, ToastStack:group, Toast:group, Toolbar:row,
    ToolbarGroup:row, ToolbarSeparator:separator};
};
