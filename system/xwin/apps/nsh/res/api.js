// Single-window EwokOS environment. Clock-driven timing loops with reduced motion fallback.
globalThis.makeAPI = ({signal, h, View, Text, Window, effect, computed, batch, untracked, cleanup, mount, Each, If}) => {
  const platform = {os:"ewokos", desktop:true, idiom:"desktop",catalyst:false,version:"",select:o=>o.ewokos??o.desktop??o.default};
  let viewport = {width:1080,height:850};
  globalThis.setViewport = (width,height) => { viewport = {width,height}; };
  const override = signal(null), fps = signal(false);
  const scheme=()=>override()??(globalThis.p16Theme?.()?.dark?"dark":"light");
  const Sound = {
    async available(){return !!globalThis.nativeSound?.();},
    async load(src){
      if(!await Sound.available())throw Object.assign(new Error("Audio unavailable"),{code:"ERR_FEATURE_UNAVAILABLE_ON_PLATFORM"});
      const [id,seconds]=nativeSound(src instanceof Uint8Array?src.slice().buffer:src);
      let live=true;
      return {
        get duration(){return live?seconds:0;},
        play({volume=1,rate=1}={}){
          if(!(volume>=0&&volume<=1&&rate>=0.5&&rate<=2))throw RangeError("Invalid Sound volume or rate");
          if(live)nativeSound(id,volume,rate);
        },
        stop(){if(live)nativeSound(id,false);},
        dispose(){if(live)nativeSound(id,true);live=false;}
      };
    }
  };
  let theme;
  const desktopTokens={
    background:"bg",card:"surface",inset:"bg",raised:"surface",field:"editor_bg",
    input:"border",border:"border",line:"border",foreground:"ink",
    "muted-foreground":"muted",brand:"accent","brand-fill":"accent","on-brand":"on_accent"
  };
  function token(key) {
    const palette=override()?null:globalThis.p16Theme?.();
    const role=desktopTokens[key];
    if(palette && typeof palette[role]==="number")return "#"+palette[role].toString(16).slice(-6);
    if (!theme) theme = JSON.parse(nativeModule("nsh-gallery-ui/theme.json") || "{}").cssVars || {};
    for (let i=0;i<8;i++) {
      const v = theme[scheme()]?.[key] ?? theme.theme?.[key];
      if (!v) return undefined;
      if (v.startsWith("var(--")) key = v.slice(6,-1);
      else return v.endsWith("px") ? parseFloat(v) : v;
    }
  }
  // A truncated write leaves the other generation readable. Neither the
  // storage key nor the value ever becomes part of a filesystem path.
  let data = new Map(), generation=0, persistent=!!globalThis.nativeStandard;
  if(globalThis.nativeStandard) for(const slot of [0,1]){
    const raw=nativeStandard("storage",slot);
    if(raw===false){persistent=false;break;}
    if(!raw)continue;
    try{
      const [version,entries]=JSON.parse(raw);
      if(Number.isSafeInteger(version)&&version>generation&&version%2===slot){
        data=new Map(entries);
        generation=version;
      }
    }catch{} // A partial generation cannot supersede a completed one.
  }
  function commit(next){
    const version=generation+1;
    if(persistent)nativeStandard("storage",version%2,JSON.stringify([version,[...next]]));
    generation=version;
    data=next;
  }
  const Storage = {
    async getItem(k){return data.get(k) ?? null},
    async setItem(k,v){if(data.get(k)!==v)commit(new Map(data).set(k,v))},
    async removeItem(k){const next=new Map(data);if(next.delete(k))commit(next)},
    async clear(){if(data.size)commit(new Map())},
    async keys(){return [...data.keys()]},
  };
  const keys = new Map();
  const keymap = {
    label:k=>k.replace(/mod/g,"Ctrl").replace(/\b\w\b/g,s=>s.toUpperCase()),
    bind(k,f){keys.set(k,f);return ()=>keys.delete(k)},
    dispatch:k=>keys.get(k)?.(),
  };
  globalThis.dispatchKey=keymap.dispatch;
  // Event subscriptions belong to the component that installed them.
  function events(){
    const handlers=new Map();
    return {
      on(name,fn){
        const slot=signal({})();
        if (!handlers.has(name)) handlers.set(name,new Map());
        const list=handlers.get(name);
        list.set(slot,fn);
        const off=()=>list.delete(slot);
        cleanup(off);
        return off;
      },
      emit(name,value){
        for(const fn of [...(handlers.get(name)?.values()||[])].reverse())
          if(fn(value)===true) return true;
        return false;
      }
    };
  }
  const BackHandler=events();
  let location=null;
  const UrlScheme={...events(),url:()=>location};
  async function openUrl(url){
    if(!url.startsWith("nsh-gallery://"))return false;
    location=url;
    UrlScheme.emit("open",{url});
    UrlScheme.emit("change",{url});
    return true;
  }
  const denied=async()=>"denied";
  const Notifications={...events(),permission:denied,requestPermission:denied,show:async()=>false,
    setBadge:()=>false,close:()=>false};
  const linear=x=>x, Easing={linear, cubic:x=>x**3,quad:x=>x*x,
    in:f=>f,out:f=>x=>1-f(1-x),inOut:f=>x=>x<0.5?f(2*x)/2:1-f(2-2*x)/2};
  // Reduced motion consumes the NSH easing descriptors without frame sampling.
  Object.assign(Easing,{
    bezier:(...points)=>points,steps:(steps,position)=>({steps,position}),
    ease:"ease",back:(param=1.7)=>({curve:"back",param}),elastic:(param=1)=>({curve:"elastic",param}),
    sin:x=>1-Math.cos(x*Math.PI/2),circle:x=>1-Math.sqrt(1-x*x),
    exp:x=>2**(10*(x-1)),bounce:"bounce"
  });
  function createAnimatedValue(n) {
    const state=signal(n);
    const value=()=>state.loop?state.loop.sample(Date.now()):state();
    value.state=state;
    value.set=x=>{
      const running=state.loop;
      state.loop=null;
      state.set(x);
      if(running) {
        const result={finished:false};
        running.finish(result);running.done?.(result);
      }
    };
    value.update=fn=>value.set(fn(value()));
    value.stop=async()=>{if(state.loop)value.set(value());return {value:value()};};
    value.getValue=async()=>value();
    value.spring=value.timing=async to=>{value.set(to);return {finished:true}};
    value.keyframes=frames=>value.timing(frames[frames.length-1]);
    value.valueOf=value;
    value.get=value;
    return animated(value);
  }
  function animated(value,source=value.state) {
    value.source=source;
    const derive=fn=>animated(fn,source);
    value.valueOf=value;
    value.mod=x=>derive(()=>value()%x);
    value.diffClamp=(min,max)=>{
      let last=value(),result=Math.max(min,Math.min(max,last));
      return derive(()=>{
        const n=value();
        result=Math.max(min,Math.min(max,result+n-last));
        last=n;
        return result;
      });
    };
    value.mul=x=>derive(()=>value()*x);
    value.add=x=>derive(()=>value()+Number(x));
    value.sub=x=>derive(()=>value()-x);
    value.div=x=>derive(()=>value()/x);
    value.interpolate=({inputRange:a,outputRange:b})=>derive(()=>{
      const v=Number(value());
      let i=1;
      while(i<a.length-1 && v>a[i]) i++;
      const p=Math.max(0,Math.min(1,(v-a[i-1])/(a[i]-a[i-1])));
      if(typeof b[i]==="number")return b[i-1]+p*(b[i]-b[i-1]);
      if(/^#[0-9a-f]{6}$/i.test(b[i-1]) && /^#[0-9a-f]{6}$/i.test(b[i])) {
        const from=parseInt(b[i-1].slice(1),16),to=parseInt(b[i].slice(1),16);
        const rgb=[0,8,16].reduce((v,k)=>v|Math.round((from>>k&255)*(1-p)+(to>>k&255)*p)<<k,0);
        return "#"+rgb.toString(16).padStart(6,"0");
      }
      return b[p<.5?i-1:i];
    });
    return value;
  }
  const transition=(v,{toValue,duration=300,easing})=>({
    steps:[{v,toValue,duration:Math.max(1,duration),easing}],
    start(done){v.set(toValue);done?.({finished:true});return Promise.resolve({finished:true});},
    stop(){v.stop?.();}
  });
  const group=(items,delay=0)=>({
    start(done){
      const promises=items.map((item,i)=>item.start(undefined,i*delay));
      return Promise.all(promises).then(all=>{
        const result={finished:all.every(r=>r?.finished!==false)};
        done?.(result);return result;
      });
    },
    stop(){for(const item of items)item.stop();}
  });
  // Single-channel timing sequences use an absolute clock. Replaying a
  // component must not reset its oscillator or install another timer.
  function loop(item) {
    const steps=item.steps, v=steps?.[0]?.v;
    if(!v?.state || !steps.every(s=>s.v===v && Number.isFinite(s.toValue)))return group([item]);
    const duration=steps.reduce((a,s)=>a+s.duration,0);
    return {
      start(done,delay=0) {
        if(v.state.loop)return;
        const initial=v(), epoch=Date.now()+delay;
        let finish;
        const promise=new Promise(resolve=>{finish=resolve;});
        v.state.loop={duration,finish,done,sample(now){
          if(now<epoch)return initial;
          let time=(now-epoch)%duration, from=initial;
          for(const s of steps) {
            if(time<s.duration){
              const t=time/s.duration;
              const k=typeof s.easing==="function"?s.easing(t):t;
              return from+(s.toValue-from)*(Number.isFinite(k)?k:t);
            }
            time-=s.duration;from=s.toValue;
          }
          return from;
        }};
        return promise;
      },
      stop(){
        v.stop();
      }
    };
  }
  const motions={
    fadeIn:{kind:"enter",keyframes:[{opacity:0},{opacity:1}]},
    fadeOut:{kind:"exit",keyframes:[{opacity:1},{opacity:0}]},
    shake:{kind:"attention",keyframes:[{translateX:-4},{translateX:4},{translateX:0}]},
    popIn:{kind:"enter",keyframes:[{scale:0},{scale:1}]},
    spin:{kind:"loop",keyframes:[{rotate:0},{rotate:360}]}
  };
  function createMotion({initial={}}={}){
    const channels=["opacity","translateX","translateY","rotate","rotateX","rotateY","scale","scaleX","scaleY"];
    const m={};
    const rest=k=>k==="opacity"||k.startsWith("scale")?1:0;
    for(const k of channels) m[k]=createAnimatedValue(initial[k]??rest(k));
    const transform=channels.slice(1).map(k=>({[k]:m[k]}));
    const reset=()=>channels.forEach(k=>m[k].set(rest(k)));
    function animation(spec){
      if(typeof spec==="string") spec=motions[spec];
      const frames=spec?.keyframes||[];
      const end=frames[frames.length-1]||{};
      return group(channels.filter(k=>k in end).map(k=>transition(m[k],{toValue:end[k]})));
    }
    return Object.assign(m,{style:{opacity:m.opacity,transform},transform,animation,reset,
      async play(spec){animation(spec).start();return {finished:true}},
      stop(){for(const k of channels)m[k].stop()}});
  }
  function resource(source,fetcher){
    const data=signal(undefined), error=signal(null), loading=signal(false);
    let seq=0;
    const refetch=async()=>{
      const key=source(),id=++seq;
      if(key===false || key==null)return;
      loading.set(true);error.set(null);
      try {const v=await fetcher(key,{});if(seq===id)data.set(v)}
      catch(e){if(seq===id)error.set(e)}
      finally {if(seq===id)loading.set(false)}
    };
    effect(refetch);
    return Object.assign(data,{refetch,error,loading});
  }
  const split=(props,...keys)=>{
    const rest={...props};
    const groups=keys.map(names=>{
      const out={};
      for(const k of names){out[k]=rest[k];delete rest[k];}
      return out;
    });
    return [...groups,rest];
  };
  class Path2D {constructor(d){this.d=d}}
  const zero=()=>({left:0,top:0,right:0,bottom:0});
  function linkedSignal(fn){
    const value=signal(undefined);
    effect(()=>value.set(fn()));
    return value;
  }
  let boundary;
  function Loading({children,fallback}){
    if(typeof children?.type!=="function")return children;
    const saved=boundary;
    const here=boundary={pending:false};
    try {
      const result=withComponent(children.type,children.props,()=>children.type(children.props));
      return here.pending?fallback:result;
    } finally {boundary=saved}
  }
  function derive(fn,inputs){
    if(fn.constructor?.name!=="AsyncFunction")return computed(fn,inputs);
    const value=signal(undefined),state=signal("pending"),error=signal(null);
    effect(()=>{
      const listeners=new Set();
      const abort={aborted:false,addEventListener:(name,f)=>{if(name==="abort")listeners.add(f)},
        removeEventListener:(_,f)=>listeners.delete(f)};
      cleanup(()=>{abort.aborted=true;for(const f of listeners)f();});
      state.set(untracked(value)===undefined?"pending":"refreshing");
      fn({signal:abort}).then(result=>{
        if(!abort.aborted)batch(()=>{value.set(result);state.set("ready");error.set(null)});
      },reason=>{
        if(!abort.aborted)batch(()=>{error.set(reason);state.set("errored")});
      });
    });
    if(boundary && state()==="pending") boundary.pending=true;
    return Object.assign(value,{state,error,loading:()=>["pending","refreshing"].includes(state())});
  }
  const nsh={h,View,Text,signal,computed:derive,Loading,linkedSignal,BackHandler,UrlScheme,Notifications,
    locale:()=>"en",pixelRatio:()=>1,screenReaderEnabled:()=>false,announce:()=>false,untracked,effect,cleanup,mount,Each,If,platform,token,
    batch,PanResponder:{create:callbacks=>({panHandlers:{
      onResponderGrant:callbacks.onPanResponderGrant,onResponderMove:callbacks.onPanResponderMove,
      onResponderRelease:callbacks.onPanResponderRelease,onResponderTerminate:callbacks.onPanResponderTerminate,
      onStartShouldSetResponder:callbacks.onStartShouldSetPanResponder,
    }})},
    NativeTextEditor:p=>h("Input",{multiline:true,...p,nativeEditor:true}),
    NativeScrollView:p=>h("Scroll",{touchScroll:true,inertia:true,...p},p.children),
    NativeVirtualList:p=>h("List",{touchScroll:true,inertia:true,...p,nativeRows:true},p.children),
    List:"List",split,resource,lifecycle:()=>"active",fontScale:()=>1,verticalSizeClass:()=>viewport.height<600?"compact":"regular",
    Button:"Button",Input:"Input",ScrollView:"Scroll",Scroll:"Scroll",Canvas:"Canvas",Image:"Image",Overlay:"Overlay",Path2D,
    Animated:{keyframes:(v,{keyframes:a})=>transition(v,{toValue:a[a.length-1]}),timing:transition,spring:transition,sequence:items=>({...group(items),steps:items.flatMap(x=>x.steps||[])}),parallel:group,stagger:(delay,items)=>group(items,delay),loop,delay:()=>group([])},motions,createAnimatedValue,Easing,reduceMotion:()=>globalThis.nativeWayland?!!globalThis.p16Theme?.()?.reduced:true,
    LayoutAnimation:{configureNext:()=>{},create:(duration,type)=>({duration,type}),Presets:{spring:{type:"spring"},linear:{type:"linear"},easeInEaseOut:{type:"easeInEaseOut"}}},createMotion,
    windowSize:()=>viewport,horizontalSizeClass:()=>viewport.width>=700?"regular":"compact",
    safeArea:zero,safeAreaInsets:()=>zero,keyboardFrame:()=>({...zero(),height:0,width:0}),
    colorScheme:scheme,setColorScheme:v=>override.set(v==="system"?null:v==="dark"?"dark":"light"),
    Storage,keymap,Sound,fpsEnabled:fps,setFpsEnabled:fps.set,
    appInfo:()=>({name:"Gallery",version:"1.0.0"}),openUrl};
  if(globalThis.makeShaders)Object.assign(nsh,makeShaders(nsh));
  if (globalThis.makeWebView) nsh.WebView=makeWebView(nsh);
  if (globalThis.makeMedia) Object.assign(nsh,makeMedia(nsh));
  const env={NSH_GALLERY_DEMO:globalThis.galleryDemo,NSH_GALLERY_SECTION:globalThis.gallerySection};
  return {nsh,process:{env},"nsh/desktop":{Window,isAvailable:false,titleBar:()=>({height:0}),currentWindow:()=>null,displays:()=>[{size:viewport}],windowState:()=>({focused:true})},"nsh/mobile":{BackHandler,InputAccessoryView:()=>null,isAvailable:false,AppSettings:{available:async()=>false}},
    "nsh/updater":{checkForUpdate:async()=>null,promptForUpdate:async()=>null},"nsh/storage":Storage};
};
if (!globalThis.console) globalThis.console = {
  log:(...v)=>globalThis.nativeLog?.(v.join(" ")),warn:(...v)=>globalThis.nativeLog?.(v.join(" ")),error:(...v)=>globalThis.nativeLog?.(v.join(" "))
};

// Dock groups are controlled by layout/onLayoutChange or keep their own defaultLayout.
globalThis.makeDock=({h,View,Text,signal})=>function DockArea(p){
  const internal=signal(p.defaultLayout), zoom=signal(null);
  const layout=p.layout??internal();
  function change(next){
    if(!p.layout)internal.set(next);
    p.onLayoutChange?.({layout:next});
  }
  function update(node,fn){
    function replace(n){
      if(n===node)return fn(n);
      if(n.type==="split")return {...n,children:n.children.map(replace)};
      return n;
    }
    const next={...layout,center:replace(layout.center)};
    for(const key of ["left","right","bottom"]){
      if(layout[key])next[key]={...layout[key],layout:replace(layout[key].layout)};
    }
    change(next);
  }
  const groups=new Map();
  function render(node,key){
    if(node.type==="split")return h(View,{style:{flex:1,flexDirection:node.axis==="horizontal"?"row":"column"}},
      node.children.map((child,i)=>render(child,key+"/"+i)));
    groups.set(key,node);
    const index=Math.min(node.activeIndex??0,node.panels.length-1);
    const id=node.panels[index];
    if(!id)return p.renderEmpty?.();
    return h(View,{class:p.groupClass,style:{flex:1}},
      h(View,{class:p.tabBarClass,style:{flexDirection:"row",height:32}},
        node.panels.map((panel,i)=>{
          const active=i===index;
          const closable=!p.locked && p.panels?.find(x=>x.id===panel)?.closable!==false;
          return h(View,{onPress:()=>{
            update(node,n=>({...n,activeIndex:i}));
            p.onPanelActiveChange?.({panel,active:true});
          }},p.renderTab?.({panel,group:key,active,closable})??h(Text,{},panel));
        })),
      h(View,{style:{flex:1},class:p.contentClass},p.renderPanel({id,group:key,active:true})));
  }
  function dock(placement){
    const d=layout[placement];
    if(!d || d.open===false)return null;
    return h(View,{class:p.dockClass,style:{[placement==="bottom"?"height":"width"]:d.size??160}},
      p.renderDock?.({placement}),render(d.layout,placement));
  }
  if(typeof p.ref==="function")p.ref({
    toggleDock(placement){
      const d=layout[placement];
      if(!d)return;
      const open=d.open===false;
      change({...layout,[placement]:{...d,open}});
      p.onDockOpenChange?.({placement,open});
    },
    closePanel(panel){
      if(p.locked)return;
      for(const n of groups.values())if(n.panels.includes(panel)){
        update(n,item=>({...item,panels:item.panels.filter(x=>x!==panel)}));
        p.onPanelRemove?.({panel});
        return;
      }
    },
    toggleZoom(group){
      const node=groups.get(group);
      zoom.set(node?group:null);
      p.onZoomChange?.({panel:node?.panels[node.activeIndex??0]??null});
    }
  });
  const body=h(View,{style:{flex:1,flexDirection:"row"}},dock("left"),
    h(View,{style:{flex:1}},render(layout.center,"center"),dock("bottom")),dock("right"));
  return groups.has(zoom())?render(groups.get(zoom()),zoom()):body;
};
