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
    const batch=globalThis.nativeXwinBatch;
    let before, body, visible, transaction;
    function start() {
      before=stats();
      body={};
      visible={};
      transaction=null;
    }
    function observe(args) {
      const kind=args[2], [x,y,w,h]=args.slice(7,11), paint=args[13];
      if(w>0 && h>0 && paint) {
        visible[kind]=(visible[kind]||0)+1;
        if(x>=232 && y>44) body[kind]=(body[kind]||0)+1;
      }
    }
    globalThis.nativeXwinBegin = (...args) => {
      start();
      return begin(...args);
    };
    globalThis.nativeXwinNode = (...args) => {
      const result=node(...args);
      observe(args);
      return result;
    };
    if(batch)globalThis.nativeXwinBatch=(w,h,items,damage,...args)=>{
      start();
      const accepted=batch(w,h,items,damage,...args);
      if(accepted) {
        const sparse=args.length===2 || args.length===3;
        transaction={items,binary:!!items.cmd,direct:items.direct===true,
          full:damage===null,sparse,count:sparse?args[0]:items.length};
      }
      return accepted;
    };
    globalThis.sweepStats = nodes => {
      const now=stats(), delta=k=>now[k]-(before?.[k]||0), painted=delta("painted");
      // Both the page and action probes may inspect the same batch. Rebuild
      // its counts on each read; direct-mode counts come from nativeXwinNode.
      if(transaction){visible={};body={};}
      const result={live:now.live,painted,events:now.events,windows:now.windows,body};
      let matched=true, exact=true;
      if(transaction) {
        // The native host paints retained siblings overlapping the damage,
        // sometimes multiple times. Count visible controls separately from
        // paint calls and verify actual submissions against the native totals.
        const {items,full,sparse,count}=transaction;
        const retained=sparse?count-items.length:items.filter(row=>row===null).length;
        const mode=delta("fullFrames")?"full":delta("partialFrames")?"partial":"skipped";
        const submitted=count-retained;
        const pixels=delta("dirtyPixels");
        Object.assign(result,{mode,submitted,retained,pixels});
        if(now.damageRects!=null)Object.assign(result,{rects:delta("damageRects"),
          envelopePixels:delta("envelopePixels")});
        if(now.sparseFrames!=null)Object.assign(result,{sparse:delta("sparseFrames"),
          sparseRows:delta("sparseRows"),patch:delta("patchFrames")});
        if(now.commandFrames!=null)Object.assign(result,{commands:delta("commandFrames"),
          commandRows:delta("commandRows"),commandFields:delta("commandFields"),
          commandBytes:delta("commandBytes"),commandRefs:delta("commandRefs")});
        if(now.commandScratchGrows!=null)Object.assign(result,{direct:+transaction.direct,
          scratchGrows:delta("commandScratchGrows"),slotGrows:delta("commandSlotGrows")});
        matched=nodes.items?.length===count && now.live===count &&
          (globalThis.nativeXwinDirect!==1 || (transaction.binary && transaction.direct &&
             (!items.length || !(0 in items)))) &&
          (!sparse || result.sparse===1 && result.sparseRows===items.length) &&
          (!transaction.binary || result.commands===1 && result.commandRows===submitted) &&
          delta("batchFrames")===1 && (!full||(!retained && mode==="full")) &&
          delta("submitted")===submitted && delta("retained")===retained &&
          delta("fullFrames")+delta("partialFrames")+delta("skippedFrames")===1 &&
          (mode==="skipped"?painted===0 && pixels===0:pixels>0);
        exact=mode==="full";
        // Reconstruct only after the layout probe has stopped the render timer.
        const rows=transaction.direct?items.snapshot(true):nodes.items;
        for(const row of rows||[])observe(row);
      }
      const sum=Object.values(now.types||{}).reduce((n,t)=>n+t.painted,0);
      matched=matched && sum===now.painted && Object.entries(visible).every(([kind,count])=>
        now.types?.[kind]?.live>=count && (!exact ||
          now.types[kind].painted-(before.types?.[kind]?.painted||0)===count));
      if(!nodes.xwin || !nodes.controls || !now.live || !matched ||
        (exact && (!painted || painted!==Object.values(visible).reduce((a,b)=>a+b,0))) ||
        !Object.keys(body).length)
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
