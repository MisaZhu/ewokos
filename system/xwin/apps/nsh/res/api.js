// Single-window EwokOS environment. Reduced motion commits the final value.
globalThis.makeAPI = ({signal, h, View, Text, Window, effect, computed, batch, untracked, cleanup, mount, Each, If}) => {
  const platform = {os:"ewokos", desktop:true, idiom:"desktop",catalyst:false,version:"",select:o=>o.ewokos??o.desktop??o.default};
  let viewport = {width:1080,height:850};
  globalThis.setViewport = (width,height) => { viewport = {width,height}; };
  const scheme = signal("light"), fps = signal(false);
  let theme;
  function token(key) {
    if (!theme) theme = JSON.parse(nativeModule("nsh-gallery-ui/theme.json") || "{}").cssVars || {};
    for (let i=0;i<8;i++) {
      const v = theme[scheme()]?.[key] ?? theme.theme?.[key];
      if (!v) return undefined;
      if (v.startsWith("var(--")) key = v.slice(6,-1);
      else return v.endsWith("px") ? parseFloat(v) : v;
    }
  }
  const data = new Map();
  const Storage = {
    async getItem(k){return data.get(k) ?? null},
    async setItem(k,v){data.set(k,v)},
    async removeItem(k){data.delete(k)},
    async clear(){data.clear()},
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
    const value=signal(n);
    value.stop=async()=>({value:value()});
    value.getValue=async()=>value();
    value.spring=value.timing=async to=>{value.set(to);return {finished:true}};
    value.keyframes=frames=>value.timing(frames[frames.length-1]);
    value.valueOf=value;
    value.get=value;
    return animated(value);
  }
  function animated(value) {
    value.valueOf=value;
    value.mod=x=>animated(()=>value()%x);
    value.diffClamp=(min,max)=>{
      let last=value(),result=Math.max(min,Math.min(max,last));
      return animated(()=>{
        const n=value();
        result=Math.max(min,Math.min(max,result+n-last));
        last=n;
        return result;
      });
    };
    value.mul=x=>animated(()=>value()*x);
    value.add=x=>animated(()=>value()+Number(x));
    value.sub=x=>animated(()=>value()-x);
    value.div=x=>animated(()=>value()/x);
    value.interpolate=({inputRange:a,outputRange:b})=>animated(()=>{
      const v=Number(value());
      let i=1;
      while(i<a.length-1 && v>a[i]) i++;
      const p=Math.max(0,Math.min(1,(v-a[i-1])/(a[i]-a[i-1])));
      return typeof b[i]==="number"?b[i-1]+p*(b[i]-b[i-1]):b[p<.5?i-1:i];
    });
    return value;
  }
  const transition=(v,{toValue})=>({start(done){v.set(toValue);done?.({finished:true})},stop(){}});
  const group=items=>({
    start(done){for(const item of items)item.start();done?.({finished:true})},
    stop(){for(const item of items)item.stop()}
  });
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
  function derive(fn){
    if(fn.constructor?.name!=="AsyncFunction")return computed(fn);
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
    List:"List",split,resource,lifecycle:()=>"active",fontScale:()=>1,verticalSizeClass:()=>viewport.height<600?"compact":"regular",
    Scroll:"Scroll",Canvas:"Canvas",Image:"Image",Overlay:"Overlay",Path2D,
    Animated:{keyframes:(v,{keyframes:a})=>transition(v,{toValue:a[a.length-1]}),timing:transition,spring:transition,sequence:group,parallel:group,stagger:(_,items)=>group(items),loop:item=>group([item]),delay:()=>group([])},motions,createAnimatedValue,Easing,reduceMotion:()=>true,
    LayoutAnimation:{configureNext:()=>{},create:(duration,type)=>({duration,type}),Presets:{spring:{type:"spring"},linear:{type:"linear"},easeInEaseOut:{type:"easeInEaseOut"}}},createMotion,
    windowSize:()=>viewport,horizontalSizeClass:()=>viewport.width>=700?"regular":"compact",
    safeArea:zero,safeAreaInsets:()=>zero,keyboardFrame:()=>({...zero(),height:0,width:0}),
    colorScheme:scheme,setColorScheme:v=>scheme.set(v==="dark"?"dark":"light"),
    Storage,keymap,Sound:{available:async()=>false},fpsEnabled:fps,setFpsEnabled:fps.set,
    appInfo:()=>({name:"Gallery",version:"1.0.0"}),openUrl};
  const env={NSH_GALLERY_DEMO:globalThis.galleryDemo,NSH_GALLERY_SECTION:globalThis.gallerySection};
  return {nsh,process:{env},"nsh/desktop":{Window,isAvailable:false,titleBar:()=>({height:0}),currentWindow:()=>null,displays:()=>[{size:viewport}],windowState:()=>({focused:true})},"nsh/mobile":{isAvailable:false,AppSettings:{available:async()=>false}},
    "nsh/updater":{checkForUpdate:async()=>null,promptForUpdate:async()=>null},"nsh/storage":Storage};
};
if (!globalThis.console) globalThis.console = {
  log:(...v)=>globalThis.nativeLog?.(v.join(" ")),warn:(...v)=>globalThis.nativeLog?.(v.join(" ")),error:(...v)=>globalThis.nativeLog?.(v.join(" "))
};
