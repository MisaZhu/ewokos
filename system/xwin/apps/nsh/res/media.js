// The host evaluates scripts only in trusted, app-supplied inline HTML.
// Remote documents come from an inert, text-only cache, with no scripts.
globalThis.makeMedia=({signal,h,View,Text})=>{
  const url="https://interactive-examples.mdn.mozilla.net/media/cc0-videos/flower.mp4";
  const button=(caption,onPress)=>h(View,{onPress,accessibilityLabel:caption,
    style:{backgroundColor:"#3154bb",padding:10,borderRadius:8,alignItems:"center"}},
    h(Text,{style:{color:"#ffffff",fontSize:15}},caption));

  function Video(p){
    const state=signal({})(), frame=signal(0), controlsChanged=signal(0);
    controlsChanged(); // A pause can update playback controls without advancing time.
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

  return {Video};
};
