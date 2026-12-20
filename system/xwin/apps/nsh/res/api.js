// Single-window EwokOS environment. Reduced motion commits the final value.
globalThis.makeAPI = ({signal, h, View, Text, Window, effect, computed, untracked, cleanup, mount, Each, If}) => {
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
  const linear=x=>x, Easing={linear, cubic:x=>x**3,quad:x=>x*x,
    in:f=>f,out:f=>x=>1-f(1-x),inOut:f=>x=>x<0.5?f(2*x)/2:1-f(2-2*x)/2};
  function createAnimatedValue(n) {
    const value=signal(n);
    value.stop=()=>{};
    value.spring=value.timing=value.set;
    value.valueOf=value;
    value.get=value;
    value.interpolate=({inputRange:[a,b],outputRange:[l,r]})=>l+(value()-a)*(r-l)/(b-a);
    return value;
  }
  const transition=(v,{toValue})=>({start(done){v.set(toValue);done?.({finished:true})},stop(){}});
  class Path2D {constructor(d){this.d=d}}
  const zero=()=>({left:0,top:0,right:0,bottom:0});
  const nsh={h,View,Text,signal,computed,untracked,effect,cleanup,mount,Each,If,platform,token,
    Scroll:"Scroll",Canvas:"Canvas",Image:"Image",Overlay:"Overlay",Path2D,
    Animated:{timing:transition,spring:transition},createAnimatedValue,Easing,reduceMotion:()=>true,
    LayoutAnimation:{configureNext:()=>{}},createMotion:()=>({style:{},stop(){},dispose(){}}),
    windowSize:()=>viewport,horizontalSizeClass:()=>viewport.width>=700?"regular":"compact",
    safeArea:zero,safeAreaInsets:zero,keyboardFrame:()=>({...zero(),height:0,width:0}),
    colorScheme:scheme,setColorScheme:v=>scheme.set(v==="dark"?"dark":"light"),
    Storage,keymap,Sound:{available:async()=>false},fpsEnabled:fps,setFpsEnabled:fps.set,
    appInfo:()=>({name:"Gallery",version:"1.0.0"}),openUrl:async()=>false};
  const env={NSH_GALLERY_DEMO:globalThis.galleryDemo,NSH_GALLERY_SECTION:globalThis.gallerySection};
  return {nsh,process:{env},"nsh/desktop":{Window,isAvailable:false},"nsh/storage":Storage};
};
if (!globalThis.console) globalThis.console = {
  log:(...v)=>nativeLog(v.join(" ")),warn:(...v)=>nativeLog(v.join(" ")),error:(...v)=>nativeLog(v.join(" "))
};
