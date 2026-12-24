// These observers run outside the dispatch-to-handoff interval. Never invoke
// handlers or change application state. The real mounted TSX owns each result.
globalThis.benchState=()=>{
  const nodes=globalThis.__benchNodes;
  if(!nodes || !!nodes.xwin !== (__nshTestRenderer!=="legacy"))return;
  function parentOf(n){
    while(n && !n.props.onPress)n=nodes[n.parent];
    return n;
  }
  function button(label){
    return parentOf(nodes.find(n=>n.label===label && n.visible[2]>0 && n.visible[3]>0));
  }
  function result(button,state,box,first,last){
    const [x,y,w,h]=button.visible;
    return [Math.round(x+w/2),Math.round(y+h/2),state,...box,first,last];
  }
  if(globalThis.galleryDemo==="Switch"){
    const item=nodes.find(n=>n.props.__control==="SwitchButton" && n.visible[2] && n.visible[3]);
    if(!item || !nodes.some(n=>n.label==="Notifications" && parentOf(n)===item))return;
    const on=item.props.__meta.checked;
    if(!nodes.some(n=>n.label===(on?"Banners, sounds and badges":"Off")))return;
    return result(item,on?1:0,item.visible,+on,+on);
  }
  const pause=button("Pause");
  if(pause)return result(pause,2,pause.visible,0,0);
  const pid=button("PID");
  if(!pid || !button("Resume"))return;
  const [x,y,w,h]=pid.visible;
  const rows=nodes.filter(n=>n.visible[2] && n.visible[3] && n.box[1]>=y+h &&
    n.box[0]>=x && n.box[0]<x+w && /^\d+$/.test(n.label));
  if(rows.length<2)return;
  const a=rows.map(n=>+n.label);
  const sorted=direction=>a.every((v,i)=>!i || (v-a[i-1])*direction>0);
  const state=sorted(-1)?1:sorted(1)?0:3;
  return result(pid,state,[x,y+h,w,rows[1].visible[1]+rows[1].visible[3]-y-h],a[0],a.at(-1));
};
globalThis.benchStats=()=>{
  const s=nativeXwinStats(),d=globalThis.nshDirectStats?.();
  if(globalThis.nativeXwinDirect===1 && __nshTestRenderer==="batch" && !d)
    throw Error("Missing direct counters");
  return ["created","reused","painted","events","batchFrames","fullFrames","partialFrames",
          "skippedFrames","submitted","retained","dirtyPixels","damageCalls",
          "commandFrames","commandRows","commandFields","commandBytes","commandRefs",
          "commandScratchGrows","commandSlotGrows","commandScratchBytes"].map(k=>s[k]||0)
      .concat([d?.frames||0,d?.rows||0,d?.snapshots||0,+(globalThis.nativeXwinDirect===1)]);
};

// Observe TSX state without invoking handlers. Return a wheel target whenever
// the requested control or animated region is outside the viewport.
globalThis.motionState=()=>{
  const nodes=globalThis.__benchNodes;
  if(!nodes?.xwin)return;
  const tw=galleryDemo==="Tailwind";
  const find=name=>nodes.find(n=>n.label===name);
  const pressed=nodes.find(n=>/^Pressed \d+/.test(n.label));
  const state=tw?+(pressed?.label.match(/\d+/)[0]??-1):find("shake")?0:find("popIn")?1:-1;
  let btn=tw?pressed:find(state===0?"Enter":"Attention");
  while(btn&&!btn.props.onPress)btn=nodes[btn.parent];
  const anchor=find(tw?"Spin":"Native motion");
  if(!anchor||!btn)return;
  let scroll=anchor;
  while(scroll&&!(scroll.max>0))scroll=nodes[scroll.parent];
  if(!scroll)return;
  const [x,y,w,h]=scroll.visible;
  const [l,t,bw,bh]=btn.visible;
  const top=anchor.box[1]-(tw?90:0), height=tw?120:290;
  return [Math.round(l+bw/2),Math.round(t+bh/2),state,x,Math.max(y,top),w,
    Math.min(y+h,top+height)-Math.max(y,top),bw&&bh>=10?0:btn.box[1]<y?-1:1,
    top+height>y+h?1:top<y?-1:0,Math.round(x+w/2),Math.round(y+h/2)];
};
