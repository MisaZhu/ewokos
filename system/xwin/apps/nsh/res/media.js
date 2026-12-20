// The host evaluates scripts only in trusted, app-supplied inline HTML.
// Remote documents come from an inert, text-only cache, with no scripts.
globalThis.makeMedia=({signal,h,View,Text})=>{
  let cache;
  const url="https://interactive-examples.mdn.mozilla.net/media/cc0-videos/flower.mp4";
  const button=(caption,onPress)=>h(View,{onPress,accessibilityLabel:caption,
    style:{backgroundColor:"#3154bb",padding:10,borderRadius:8,alignItems:"center"}},
    h(Text,{style:{color:"#ffffff",fontSize:15}},caption));

  function Video(p){
    const state=signal({})(), frame=signal(0), controlsChanged=signal(0);
    const path=p.src===url?"/apps/nsh/res/flower.mp4":p.src;
    const meta=globalThis.videoInfo?videoInfo(path):{duration:5,width:960,height:540};
    const duration=meta?.duration||0;
    const fail=()=>{
      if(state.failed)return;
      state.failed=true;
      state.props.onError?.({message:"Unavailable or invalid video source"});
    };
    const seek=t=>{
      if(!Number.isFinite(t))return;
      state.time=Math.min(duration,Math.max(0,t));
      state.last=Date.now();
      frame.set(Math.floor(state.time*1000));
      state.props.onProgress?.({duration,currentTime:state.time});
    };
    state.props=p;
    if(state.src!==p.src || state.time==null){
      Object.assign(state,{src:p.src,time:0,failed:false,last:Date.now()});
      frame.set(0);
      if(!meta)fail();
      else {
        p.onLoad?.(meta);
        p.onBuffer?.({isBuffering:false});
      }
    }
    // Render-time signal writes are treated as one-time initialization by
    // the host. Keep controlled playback on the object shared by the timer
    // and every replay, and invalidate only on imperative control changes.
    if(state.paused!==p.paused || state.stopped==null){
      state.paused=p.paused; state.stopped=!!p.paused; state.last=Date.now();
    }
    const stop=value=>{
      if(state.stopped===value)return;
      state.stopped=value;
      controlsChanged.update(n=>n+1);
    };
    const play=()=>{
      if(state.time===duration)seek(0);
      state.last=Date.now(); stop(false);
    };
    const pause=()=>stop(true);
    p.ref?.({seek,play,pause});
    setInterval(()=>{
      if(state.stopped||state.failed)return;
      const t=state.time+Math.max(0,Date.now()-state.last)/1000;
      if(t>=duration){
        state.props.onEnd?.();
        if(!state.props.repeat)pause();
      }
      seek(state.props.repeat?t%duration:t);
    },33);
    if(state.failed)return h(Text,{},"Video source unavailable");
    return h(View,{},h("Video",{frame:frame(),volume:p.muted||state.stopped?0:Math.round(100*Math.max(0,Math.min(1,p.volume??1))),style:p.style,onError:fail}),
      p.controls && h(View,{style:{flexDirection:"row",gap:10}},
        button(state.stopped?"Play":"Pause",state.stopped?play:pause),
        button("Restart",()=>seek(0)),button("+1s",()=>seek(state.time+1))));
  }

  function css(source){
    const rules={};
    for(const [,selector,body] of source.matchAll(/([^{}]+)\{([^{}]+)\}/g)){
      const style=rules[selector.trim()]={};
      for(const dec of body.split(";")){
        const [prop,v]=dec.trim().split(/:\s*/);
        if(!v)continue;
        const key=prop.replace(/-([a-z])/g,(_,c)=>c.toUpperCase());
        const n=parseFloat(v);
        if(key==="background")style.backgroundColor=v.startsWith("#")?v:"#3154bb";
        else if(key==="color")style.color=v;
        else if((key==="padding"||key==="margin")&&Number.isFinite(n)){
          const [a,b=a,c=a,d=b]=v.split(/\s+/).map(s=>parseFloat(s));
          for(const [i,side] of ["Top","Right","Bottom","Left"].entries())
            style[key+side]=[a,b,c,d][i];
        }else if(key==="border" && n){
          style.borderWidth=n;style.borderColor=v.split(" ").pop();
        }else if(["height","fontWeight","fontSize","borderRadius","marginTop"].includes(key))
          style[key]=n;
      }
    }
    return rules;
  }

  function parse(html,notify,app,trusted){
    const body=html.match(/<body[^>]*>([\s\S]*?)<\/body>/i)?.[1]??html;
    const rules=css(html.match(/<style>([\s\S]*?)<\/style>/i)?.[1]||"");
    const ids=new Map(),items=[],listeners=new Set();
    const window={nsh:{postMessage:data=>app.props.onMessage?.({data:String(data)})},
      addEventListener:(event,f)=>{if(event==="message")listeners.add(f);},
      removeEventListener:(event,f)=>{if(event==="message")listeners.delete(f);}};
    const document={getElementById:id=>ids.get(id)||null};
    const execute=src=>Function("window","document",src)(window,document);
    const plain=s=>s.replace(/<[^>]*>/g,"").replace(/&lt;/g,"<").replace(/&gt;/g,">")
      .replace(/&quot;/g,'"').replace(/&#x27;/g,"'").replace(/&amp;/g,"&");
    const markup=body.replace(/<script[^>]*>[\s\S]*?<\/script>/gi,"");
    for(const [,tag,attrs,text] of markup.matchAll(/<(h[1-6]|button|p|div|a)\b([^>]*)>([\s\S]*?)<\/\1>/gi)){
      const id=attrs.match(/\bid=["']([^"']+)["']/)?.[1];
      const handler=attrs.match(/\bonclick="([^"]*)"/)?.[1];
      let value=plain(text);
      const item={tag,id,get textContent(){return value;},set textContent(next){value=String(next);notify();},
        press:trusted&&handler?()=>execute(handler):undefined};
      if(id)ids.set(id,item);
      items.push(item);
    }
    if(!items.length)items.push({tag:"p",textContent:plain(markup)});
    if(trusted)for(const [,script] of body.matchAll(/<script>([\s\S]*?)<\/script>/gi))execute(script);
    return {postMessage(data){for(const fn of listeners)fn({data});},
      view(style){
        const base=rules.body||{};
        return h("Scroll",{style:{padding:14,...style,...base}},items.map(item=>{
          const heading=item.tag[0]==="h";
          const look={marginBottom:10,...rules[item.tag],...rules["#"+item.id]};
          if(item.tag==="button")Object.assign(look,{alignItems:"center",justifyContent:"center"});
          return h(View,{style:look,onPress:item.press},
            h(Text,{style:{fontSize:look.fontSize??(heading?19:base.fontSize||15),
              fontWeight:look.fontWeight??(heading?600:400),color:look.color||base.color||"#202838"}},item.textContent));
        }));
      }};
  }

  function WebView(p){
    const data=signal({history:[],index:-1})(), revision=signal(0);
    const notify=()=>revision.update(n=>n+1);
    data.props=p;
    const inline=p.html!=null;
    const open=(url)=>{
      const entry=inline?{html:p.html,title:""}:cache[url];
      const nav={url,title:entry?.title||"Page unavailable",canGoBack:data.index>0,
        canGoForward:data.index+1<data.history.length};
      p.onNavigationStateChange?.({...nav,loading:true});
      data.page=parse(entry?.html??"<p>No offline copy</p>",notify,data,inline);
      if(!entry)p.onError?.({url,message:"Page not cached"});
      p.onNavigationStateChange?.({...nav,loading:false});
      p.onLoad?.(nav);
      notify();
    };
    const navigate=url=>{
      data.history.splice(++data.index,Infinity,url);open(url);
    };
    if(!inline)cache??=JSON.parse(nativeModule("offline.json")||"{}");
    const source=inline?p.html:p.src;
    if(!data.page||data.source!==source){
      data.source=source;navigate(inline?"about:blank":source);
    }
    const here=()=>data.history[data.index];
    p.ref?.({goBack(){if(data.index>0)open(data.history[--data.index]);},
      goForward(){if(data.index+1<data.history.length)open(data.history[++data.index]);},
      reload:()=>open(here()),postMessage:msg=>data.page.postMessage(msg)});
    if(inline)return data.page.view(p.style);
    const target=here()==="https://nsh.dev"?"https://nsh.dev/gallery":"https://nsh.dev";
    return h(View,{style:{...p.style,gap:6,padding:10}},
      h(Text,{style:{fontSize:13,color:"#657080"}},"Offline text cache"),
      button(target,()=>navigate(target)),data.page.view({flex:1,backgroundColor:"#ffffff"}));
  }
  return {Video,WebView};
};
