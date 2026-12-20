// Single-window EwokOS environment. Reduced motion commits the final value.
globalThis.makeAPI = ({signal, h, View, Text, Window, effect, computed, batch, untracked, cleanup, mount, Each, If}) => {
  const platform = {os:"ewokos", desktop:true, idiom:"desktop"};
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
  const linear=x=>x, Easing={linear, cubic:x=>x**3,quad:x=>x*x,
    in:f=>f,out:f=>x=>1-f(1-x),inOut:f=>x=>x<0.5?f(2*x)/2:1-f(2-2*x)/2};
  function createAnimatedValue(n) {
    const value=signal(n);
    value.stop=()=>{};
    value.spring=value.timing=value.set;
    value.valueOf=value;
    value.get=value;
    return animated(value);
  }
  function animated(value) {
    value.valueOf=value;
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
  const nsh={h,View,Text,signal,computed,untracked,effect,cleanup,mount,Each,If,platform,token,
    batch,PanResponder:{create:callbacks=>({panHandlers:{
      onResponderGrant:callbacks.onPanResponderGrant,onResponderMove:callbacks.onPanResponderMove,
      onResponderRelease:callbacks.onPanResponderRelease,onResponderTerminate:callbacks.onPanResponderTerminate,
      onStartShouldSetResponder:callbacks.onStartShouldSetPanResponder,
    }})},
    List:"List",split,resource,lifecycle:()=>"active",fontScale:()=>1,verticalSizeClass:()=>viewport.height<600?"compact":"regular",
    Scroll:"Scroll",Canvas:"Canvas",Image:"Image",Overlay:"Overlay",Path2D,
    Animated:{timing:transition,spring:transition,sequence:group,parallel:group,stagger:(_,items)=>group(items),loop:item=>group([item]),delay:()=>group([])},motions:{},createAnimatedValue,Easing,reduceMotion:()=>true,
    LayoutAnimation:{configureNext:()=>{}},createMotion:()=>({style:{},stop(){},dispose(){}}),
    windowSize:()=>viewport,horizontalSizeClass:()=>viewport.width>=700?"regular":"compact",
    safeArea:zero,safeAreaInsets:()=>zero,keyboardFrame:()=>({...zero(),height:0,width:0}),
    colorScheme:scheme,setColorScheme:v=>scheme.set(v==="dark"?"dark":"light"),
    Storage,keymap,Sound:{available:async()=>false},fpsEnabled:fps,setFpsEnabled:fps.set,
    appInfo:()=>({name:"Gallery",version:"1.0.0"}),openUrl:async()=>false};
  const env={NSH_GALLERY_DEMO:globalThis.galleryDemo,NSH_GALLERY_SECTION:globalThis.gallerySection};
  return {nsh,process:{env},"nsh/desktop":{Window,isAvailable:false,titleBar:()=>({height:0}),currentWindow:()=>null,displays:()=>[{size:viewport}],windowState:()=>({focused:true})},"nsh/mobile":{isAvailable:false},"nsh/storage":Storage};
};
if (!globalThis.console) globalThis.console = {
  log:(...v)=>nativeLog(v.join(" ")),warn:(...v)=>nativeLog(v.join(" ")),error:(...v)=>nativeLog(v.join(" "))
};
