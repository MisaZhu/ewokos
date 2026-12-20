// Runs inside the disposable QEMU image. Observe the official lazy boundary,
// sidebar selection, module reads and visible nodes without changing TSX.
(() => {
  const [name, module] = globalThis.sweepPage;
  let emitted = false, loaded = false, pending = false, error = "";
  const run = globalThis.withComponent, log = globalThis.nativeLog;
  const read = globalThis.nativeModule, files = new Set();
  // Observe the native ABI in the disposable guest only. Sampling each
  // window at Begin avoids treating work on another surface as a redraw.
  if (globalThis.sweepXwin) {
    const {nativeXwinBegin: begin, nativeXwinNode: node, nativeXwinEvent: event,
      nativeXwinStats: stats} = globalThis;
    if (![begin,node,event,stats].every(f=>typeof f==="function"))
      throw Error("Missing Widget++ ABI");
    let before, body, submitted;
    globalThis.nativeXwinBegin = (...args) => {
      before=stats();
      body={};
      submitted={};
      return begin(...args);
    };
    globalThis.nativeXwinNode = (...args) => {
      const result=node(...args);
      const kind=args[2], [x,y,w,h]=args.slice(7,11), paint=args[13];
      if(w>0 && h>0 && paint) {
        submitted[kind]=(submitted[kind]||0)+1;
        if(x>=232 && y>44) body[kind]=(body[kind]||0)+1;
      }
      return result;
    };
    globalThis.sweepStats = nodes => {
      const now=stats(), painted=now.painted-(before?.painted||0);
      const result={live:now.live,painted,events:now.events,windows:now.windows,body};
      const matched=Object.entries(submitted||{}).every(([kind,count])=>
        now.types?.[kind]?.painted-(before.types?.[kind]?.painted||0)===count);
      if(!nodes.xwin || !nodes.controls || !now.live || !painted || !matched ||
        painted!==Object.values(submitted||{}).reduce((a,b)=>a+b,0) || !Object.keys(body||{}).length)
        log("NSH_UNAVAILABLE Widget++ paint "+JSON.stringify(result));
      return result;
    };
    globalThis.nativeXwinEvent = (kind,x,y,value) => {
      const prev=stats();
      const id=event(kind,x,y,value);
      if(id>=0) {
        const next=stats();
        const control=Object.keys(next.types||{}).find(k=>
          next.types[k].events>(prev.types?.[k]?.events||0));
        log("NSH_HIT "+JSON.stringify({kind,id,control,value,events:next.events-prev.events}));
      }
      return id;
    };
  }
  globalThis.nativeModule = path => {
    const source = read(path);
    if (source !== undefined) files.add(path);
    return source;
  };
  globalThis.nativeLog = msg => {
    if (msg.startsWith("NSH_UNAVAILABLE")) error = msg;
    if (!msg.startsWith("NSH_LABELS")) log(msg);
  };
  globalThis.galleryDemo = name;
  globalThis.withComponent = (type, props, fn) => run(type, props, () => {
    if (type.name === "Loading" && Object.hasOwn(props, "failed")) {
      pending = true;
      if (props.failed) error = String(props.failed);
    }
    const result = fn();
    if (type.name === "Loaded") loaded = true;
    return result;
  });
  globalThis.inspectGalleryFrame = nodes => {
    if (emitted) return;
    const rows = nodes.filter(n => n.props.role === "button" && n.props.accessibilityState?.selected != null
      && n.box[0] < 232 && n.props.accessibilityLabel);
    const selected = rows.some(n => n.props.accessibilityState.selected && n.props.accessibilityLabel === name);
    if (selected && ((loaded && !pending) || error)) {
      const visible = nodes.filter(n => n.visible[0] >= 232 && n.visible[1] > 44 &&
        n.visible[2] && n.visible[3]);
      const text = visible.filter(n => n.label).map(n => n.label);
      if (!error && text.length && text.every(s => /^Loading(…|\.\.\.)?$/i.test(String(s).trim()))) {
        loaded = false;
        error = "";
        return;
      }
      if (!files.has("gallery/" + module + ".tsx") && !files.has("gallery/" + module + ".ts"))
        error ||= "missing module " + module;
      if (!visible.length) error ||= "empty body";
      emitted = true;
      log("NSH_PAGE " + JSON.stringify({name,loaded,error:error.slice(0,120),
        xwin:globalThis.sweepStats?.(nodes),visible:visible.length,title:String(text[0]||"").slice(0,32)}));
    }
    loaded = pending = false;
    error = "";
  };
})();
