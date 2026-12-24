// EwokOS single-window NSH host. TSX compiles inside QuickJS; the application
// is evaluated once. A repaint reconciles signal slots in creation order.
(() => {
  // The resident shell reuses NSH element construction, without exposing
  // the module loader, application input methods or native widget APIs.
  if (globalThis.nativeResident) {
    globalThis.__nshJSX=h;
    return;
  }
  // TSX styles and component viewports use dp. Resolve dimensions exactly
  // once, before Taffy, so glyphs, clips, widget hits and damage all share
  // the backing store's physical coordinates. Never scale cached styles.
  const density=(globalThis.p12Scale||100)/100;
  const fontFactor=density*(globalThis.p12Font||100)/100;
  const dpKeys=/^(?:width|height|minWidth|minHeight|maxWidth|maxHeight|gap|top|bottom|start|end|left|right|borderRadius|borderWidth|translateX|translateY|shadowRadius|shadowOffsetX|shadowOffsetY|(?:padding|margin)(?:Horizontal|Vertical|Start|End|Left|Right|Top|Bottom)?)$/;
  function resolveUnits(s) {
    if(density!==1) {
      for(const key in s)
        if(typeof s[key]==="number" && dpKeys.test(key))s[key]=Math.round(s[key]*density);
    }
    if(fontFactor!==1){
      s.fontSize=Math.round((s.fontSize||16)*fontFactor);
      if(s.lineHeight)s.lineHeight=Math.round(s.lineHeight*fontFactor);
    }
  }
  function viewport(w,h) {
    globalThis.setViewport?.(Math.floor(w/density),Math.floor(h/density));
  }
  // Modules retain state independently of render-time component slots.
  let slots = [], current = null;
  let tree = {index:0,slots:[], children:new Map()};
  // Frame reasons are scheduling hints, never a promise that geometry
  // cannot change. Keep the legacy nativeTouch contract on older hosts.
  const PROPS=1, GEOMETRY=2, MOTION=4, PAINT=8, UNOBSERVED=16;
  function request(surface,reason) {
    globalThis.nativeFrame?.(surface.index,reason);
  }
  // Render subscriptions are separate from synchronous effect observers.
  // Keep the parent chain between renders so flattened children can invalidate
  // their nearest independently reconstructible JSX boundary.
  let tracking=true;
  function detach(owner) {
    for(const subscribers of owner.sources || [])subscribers.delete(owner);
    owner.sources?.clear();
  }
  function observe(readers,components) {
    if(listener){listener.deps.add(readers);readers.add(listener);}
    else if(current && tracking) {
      (current.sources??=new Set()).add(components);
      components.add(current);
    }
  }
  function notify(components) {
    let last;
    for(const component of components) {
      const surface=component.surface;
      (surface.dirty??=new Set()).add(component);
      if(last!==surface)request(surface,PROPS);
      last=surface;
    }
  }
  globalThis.withComponent = (type, props, fn) => {
    const parent=current;
    if (!parent) return fn();
    const name=type.name+":"+(props.key ?? parent.position++);
    if (!parent.children.has(name)) parent.children.set(name,{slots:[],children:new Map()});
    const saved=slots, index=cursor;
    current=parent.children.get(name);
    current.parent=parent;
    current.surface=tree;
    current.region=null;
    detach(current);
    current.position=0; current.cleanIndex=0; current.initIndex=0; current.frame=frame;
    slots=current.slots; cursor=0;
    const begin=nodes?.length;
    try { return fn(); } finally {
      if(current.intervals)current.span=[begin,nodes?.length];
      current=parent; slots=saved; cursor=index;
    }
  };
  let listener=null, frame=0, pass=0;
  function restartFrame(){frame++;pass++;}
  const blocked=new Set();
  let batching=0;
  function batch(fn) {
    batching++;
    try {return fn();}
    finally {
      if (!--batching) {
        const queue=[...blocked];
        blocked.clear();
        for(const sub of queue) sub.run();
      }
    }
  }
  function untracked(f) {
    const saved=listener, previous=tracking;
    tracking=false; listener=null;
    try {return f();} finally {listener=saved;tracking=previous;}
  }
  function release(owner) {
    for (const deps of owner.deps || []) deps.delete(owner);
    owner.deps?.clear();
    for (const dispose of owner.disposers || []) untracked(dispose);
    owner.disposers=[];
  }
  function sweep(owner, removed=false) {
    for (const [key,child] of owner.children) {
      const gone=removed || child.frame!==frame;
      sweep(child,gone);
      if (gone) owner.children.delete(key);
    }
    if (removed) {
      detach(owner);
      owner.surface?.dirty?.delete(owner);
      owner.parent=owner.region=null;
      for(const state of owner.exports || [])owner.surface.exports.delete(state);
      owner.surface=null;
      release(owner);
      for(const id of owner.intervals || [])timers.delete(id);
      for (const slot of owner.slots) if (slot?.deps) release(slot);
    }
  }
  function effect(f) {
    const id=cursor++;
    if (slots[id]) return;
    const state=slots[id]={deps:new Set()};
    state.run=()=>{
      if (state.busy) return;
      state.busy=true;
      const saved=listener;
      try {
        release(state);
        listener=state;
        f();
      } finally {listener=saved;state.busy=false;}
    };
    state.run();
  }
  function cleanup(f) {
    const owner=listener || current;
    if (owner) {
      const disposers=(owner.disposers ||= []);
      if (listener) disposers.push(f);
      else disposers[owner.cleanIndex++]=f;
    }
  }
  // Replaying a closure can invalidate a cached derivation without a
  // signal write. Compare the values consumed by live effects after
  // reconciliation, once removals have unsubscribed and slots are stable.
  const changedDerived=new Map();
  function flushDerived() {
    if(!changedDerived.size)return;
    const effects=new Set();
    try {
      for(const [state,old] of changedDerived) {
        if(!state.readers.size || Object.is(old,state.get()))continue;
        for(const sub of state.readers)if(!sub.readers)effects.add(sub);
      }
    } finally {changedDerived.clear();}
    for(const effect of effects)effect.run();
  }
  function computed(f,inputs) {
    const id=cursor++;
    if (!slots[id]) {
      const state=slots[id]={deps:new Set(),dirty:true};
      const readers=new Set(), components=new Set();
      // A closure can also be consumed outside its producer subtree. Keep
      // a reverse edge for the region planner, including chained derivations.
      state.components=components;
      state.readers=readers;
      state.owner=current;
      state.run=()=>{
        if (state.dirty) return;
        state.dirty=true;
        notify(components);
        for(const sub of [...readers]) sub.run();
      };
      state.get=()=>{
        const owner=state.owner;
        if(owner?.surface && (listener || (current && current!==owner && tracking))){
          (owner.exports??=new Set()).add(state);
          (owner.surface.exports??=new Set()).add(state);
        }
        observe(readers,components);
        if (state.dirty) {
          release(state);
          const saved=listener;
          listener=state;
          try {state.value=state.f();state.dirty=false;} finally {listener=saved;}
        }
        return state.value;
      };
    }
    // Unvisited components retain their cached result. Stable callbacks
    // depend on tracked inputs. A new closure may capture different props
    // or locals, even if its source text and signal values are identical.
    const state=slots[id], prev=state.inputs;
    // Explicit captured inputs are an opt-in contract. Always replace f,
    // so subsequent signal invalidation sees the most recent closure.
    const changes=Array.isArray(inputs)?
      !prev || inputs.length!==prev.length || inputs.some((v,i)=>!Object.is(v,prev[i])):
      !!prev || state.f!==f;
    state.f=f;
    state.inputs=Array.isArray(inputs)?inputs.slice():null;
    if(changes && !state.dirty) {
      state.dirty=true;
      // Descendant computed values may themselves retain stable callbacks.
      const invalidateDerived=s=>{
        // Region selection has already included same-window readers.
        // A derived value closed over new props may also feed a popup.
        for(const component of s.components)if(component.surface!==tree) {
          const surface=component.surface;
          (surface.dirty??=new Set()).add(component);
          request(surface,PROPS);
        }
        for(const sub of s.readers) {
          if(!sub.readers){
            if(!changedDerived.has(s))changedDerived.set(s,s.value);
          } else if(!sub.dirty) {
            sub.dirty=true;
            invalidateDerived(sub);
          }
        }
      };
      invalidateDerived(state);
    }
    return state.get;
  }
  let cursor, root, nodes, focus = 0, timerOwner;
  // Only postpone painting private interval state. A scroll, resize or any
  // other reconciliation sees the latest value. Never suppress callbacks,
  // computed dependencies, or mutations shared with other components.
  function belowViewport(owner) {
    if(owner.surface!==tree || !nodes?.items || !nodes.clocks || owner.frame!==frame || !owner.span)return false;
    const [begin,end]=owner.span;
    if(!(end>begin))return false;
    let scroll=nodes[begin];
    while(scroll && scroll.type!=="Scroll")scroll=nodes[scroll.parent];
    if(!scroll?.max || scroll.props.onViewableItemsChange || scroll.zoom)return false;
    const bottom=scroll.box[1]+scroll.box[3];
    for(let i=begin;i<end;i++) {
      const n=nodes[i];
      if(n.visible[3]>0 || n.box[1]<bottom || n.props.onLayout || n.type==="Input" ||
         n.s.position==="sticky" || n.props.__tip || n.type==="Overlay")return false;
    }
    return true;
  }
  function signal(initial) {
    const slot = cursor++;
    if (!slots[slot]) {
      const id = nativeSignal(), owner=current, created=pass;
      let value = initial, initialized=false;
      const readers=new Set(), components=new Set();
      const read = () => {
        observe(readers,components);
        return value;
      };
      read.set = next => {
        // NSH component bodies normally initialize once. Our renderer replays
        // them to reconstruct JSX. Preserve a constructor's own initial writes
        // across that replay (e.g. the first page in a virtualized table).
        // Effects, child callbacks, timers and user events still update it.
        if (current && current===owner && !listener) {
          if (pass===created) initialized=true;
          else if (initialized) return;
        }
        if (!Object.is(next, value)) {
          value = next;
          if(owner && timerOwner===owner && !readers.size &&
              components.size===1 && components.has(owner) && belowViewport(owner))return;
          // Untracked or no-longer-mounted values have no render consumer.
          // Preserve the legacy host wakeup, but don't consume the
          // fallback for unrelated changes on the frame scheduler.
          if(!components.size && !readers.size) {
            if(nodes && !current)nodes.quiet=true;
            request(tree,UNOBSERVED);
            if(globalThis.nativeFrame)return;
            revision++;
          } else {
            notify(components);
            revision++;
          }
          nativeTouch(id);
          for (const sub of [...readers]) {if(batching)blocked.add(sub);else sub.run();}
        }
      };
      read.update = fn => read.set(fn(value));
      slots[slot] = read;
    }
    return slots[slot];
  }
  const View = "View", Text = "Text", Window = "Window";
  const Fragment = props => props.children;
  const Each = ({of, children}) => of.map((item, i) => children(() => item, () => i));
  const If = props => {
    if (!props.when) return props.else;
    const items=typeof props.children==="function"?props.children():props.children;
    return Array.isArray(items) && items.length===1 && typeof items[0]==="function"
      ? items[0](()=>props.when) : items;
  };
  const timers=new Map();
  let timerId=0;
  function schedule(fn,ms,repeat) {
    if (timers.size>=512) throw Error("Timer limit");
    const delay=Math.max(1,Number(ms)||1);
    const id=++timerId;
    timers.set(id,{fn,delay,repeat,when:Date.now()+delay});
    return id;
  }
  globalThis.runTimers=()=>{
    const now=Date.now();
    // nsh_tick is paced by the monotonic host clock. A second 16 ms
    // Date.now gate would discard ticks after even a modest late wake.
    // Keep timers running, but avoid invalidating an unchanged, transparent
    // Ping tail. A revision or a wall-clock rewind cancels the sleep.
    for(const [surface,rows] of motionPending) {
      if(rows.quietUntil>now && now>=rows.now && rows.revision===revision &&
          !rows.transitioning && !rows.touched?.size)continue;
      motionPending.delete(surface);
      rows.tick=true;
      invalidate(true,MOTION,surface);
    }
    for (const [id,t] of [...timers]) if(now>=t.when && timers.has(id)){
      if(t.repeat)t.when=now+t.delay;
      else timers.delete(id);
      timerOwner=t.owner;
      try {t.fn();} finally {timerOwner=null;}
    }
  };
  if (!globalThis.setInterval) {
    globalThis.setInterval=(f,ms)=>{
      if (!current) return schedule(f,ms,true);
      const slot=cursor++;
      if (!slots[slot]) {
        const id=schedule(f,ms,true);
        timers.get(id).owner=current;
        slots[slot]={id};
        (current.intervals ||= []).push(id);
      }
      return slots[slot].id;
    };
    globalThis.setTimeout=(f,ms)=>schedule(f,ms,false);
    globalThis.clearInterval=globalThis.clearTimeout=id=>timers.delete(id);
    globalThis.performance={now:()=>Date.now()};
    globalThis.requestAnimationFrame=fn=>schedule(()=>fn(performance.now()),16,false);
    globalThis.cancelAnimationFrame=globalThis.clearTimeout;
  }
  let modules;
  const mount = component => { root = component; };
  const cache = new Map();
  // Gallery model constructors allocate signals and derive history from a
  // common initial snapshot. Re-running them once the timer has advanced just
  // some rows combines different history lengths. Keep the original model
  // and reserve its entire slot range, including the initial start timer.
  function modelFactory(create) {
    return function(...args) {
      if (!current || listener || args.length) return create(...args);
      const owner=current, slot=cursor++;
      const saved=slots[slot];
      if (saved?.create===create) {
        cursor=saved.end;
        return saved.model;
      }
      const model=create();
      const state=slots[slot]={create,model,end:cursor};
      if (typeof model?.start==="function") {
        const start=model.start;
        model.start=function(...args) {
          // A constructor's start() is replayed by the component, but a
          // user's stop/resume handlers run outside that component.
          if (current!==owner || args.length) return start.apply(this,args);
          if (!state.started) {
            start.apply(this,args);
            state.started=true;
            state.end=cursor;
          }
        };
      }
      return model;
    };
  }
  function once(initialize) {
    if(!current || listener)return initialize();
    const tasks=(current.tasks ||= []);
    const slot=current.initIndex++;
    if(!(slot in tasks))tasks[slot]=initialize();
    return tasks[slot];
  }
  function execute(name, source) {
    const exports = {};
    // Publish unfinished exports before evaluation to support cycles.
    cache.set(name, exports);
    try {
      const local = request => require(request,name);
      globalThis.nativePhase?.(2);
      let js=globalThis.nativeTSX?.(name,source);
      if(js===undefined) {
        if(!globalThis.compileTSX) globalThis.nativeFeature("compiler");
        js=compileTSX(source);
      }
      globalThis.nativePhase?.(3);
      const prior=slots, pos=cursor, owner=current;
      slots=[];cursor=0;current=null;
      try {
        new Function("require","exports","__nshJSX","Each","Fragment","If","__nshMeta",js)(
          local,exports,h,Each,Fragment,If,{once,url:"file:///apps/nsh/res/"+name});
      } finally { slots=prior;cursor=pos;current=owner; }
      if (name.startsWith("gallery/demos/")) {
        for(const [key,fn] of Object.entries(exports))
          if(/^create[A-Z]/.test(key) && typeof fn==="function" && fn.length===0)
            exports[key]=modelFactory(fn);
      }
      return exports;
    } catch (error) {
      cache.delete(name);
      throw error;
    }
  }
  function require(name, from) {
    if (Object.hasOwn(modules,name)) return modules[name];
    if (name === "nsh") return {View, Text, signal, mount, Each, Button:"Button", Input:"Input", ScrollView:"Scroll", List:"List", Canvas:"Canvas"};
    if (name === "nsh/desktop") return {Window};
    if (name === "nsh/test") return tests;
    if (name === "@ewok/ui") {
      // Share a module instance with legacy ./ui imports. Other apps use
      // the fixed system binding, never relative traversal to another app.
      if(globalThis.p11Dark!==undefined)return require("./ui","entry.tsx");
      if(cache.has(name))return cache.get(name);
      const source=nativeModule("@ewok/ui.tsx");
      if(source===undefined)throw Error("Ewok UI is not installed");
      return execute(name,source);
    }
    if (!name.startsWith("./") && !name.startsWith("../"))
      throw Error("Unsupported NSH module " + name);
    const parts = from.split("/").slice(0,-1);
    for (const part of name.split("/")) {
      if (!part || part === ".") continue;
      if (part !== "..") parts.push(part);
      else if (!parts.pop()) throw Error("Module outside entry directory: " + name);
    }
    const path = parts.join("/");
    if (/\.(svg|wav|webp|png|gif|ttf)$/.test(path)) return "/apps/nsh/res/"+path;
    if (path.endsWith(".json")) return JSON.parse(nativeModule(path));
    if (path==="nsh-gallery-ui") return require("./index","nsh-gallery-ui/index.tsx");
    const choices = /\.tsx?$/.test(path) ? [path] : [path+".tsx",path+".ts"];
    for (const file of choices) {
      if (cache.has(file)) return cache.get(file);
      const source = nativeModule(file);
      if (source !== undefined) return execute(file,source);
    }
    throw Error("Missing module " + name + " from " + from);
  }
  function h(type, props, ...children) {
    if (!type) throw Error("Unknown NSH element");
    const attributes=props || {};
    if (children.length) attributes.children=children.length===1 ? children[0] : children;
    return {type,props:attributes};
  }
  let reduced=false;
  globalThis.loadApp = (source, name) => {
    cursor = 0;
    if(globalThis.nativeWayland){
      const palette=signal(null);
      globalThis.p16Theme=palette;
      globalThis.p16ThemeChanged=value=>{
        const previous=palette();
        reduced=!!value?.reduced;
        if(reduced)stopCoast();
        if(tree && previous && previous.id!==value?.id)tree.themeEnd=Date.now()+200;
        palette.set(value);
      };
    }
    modules=globalThis.makeAPI?.({h,signal,View,Text,Window,Each,If,effect,computed,batch,untracked,cleanup,mount}) ?? {};
    if (globalThis.makeBase) modules["nsh/base"]={...makeBase(modules.nsh),DockArea:makeDock(modules.nsh)};
    if (globalThis.makeTerminal && modules["nsh/base"]) modules["nsh/base"].Terminal=makeTerminal(modules.nsh);
    if (globalThis.makePlot) modules["nsh/base/plot"]=makePlot(modules.nsh);
    // XWin keeps the eager factories installed by bridge.c. The Wayland
    // host supplies a constrained feature loader for optional scripts.
    if(globalThis.nativeFeature) {
      const lazy=(target,keys,file,init)=>{
        if(!target)return;
        for(const key of keys) Object.defineProperty(target,key,{
          configurable:true,enumerable:true,get(){
            nativeFeature(file);
            const values=init();
            for(const k of keys) Object.defineProperty(target,k,{
              configurable:true,enumerable:true,writable:true,value:values[k]});
            return values[key];
          }});
      };
      const api=modules.nsh;
      lazy(api,["Video"],"media",()=>makeMedia(api));
      lazy(api,["WebView"],"webview",()=>({WebView:makeWebView(api)}));
      lazy(api,["Shader","ShaderEffect","ShaderTransition","ScreenEffect"],"shader",()=>makeShaders(api));
      lazy(modules["nsh/base"],["Terminal"],"terminal",()=>({Terminal:makeTerminal(api)}));
      lazy(modules,["nsh/base/plot"],"plot",()=>({"nsh/base/plot":makePlot(api)}));
    }
    globalThis.installStandard?.(modules);
    if(globalThis.nativeDesktop && globalThis.installDesktop){
      const states=new Map();
      let active=0;
      installDesktop(modules,{h,Window,signal,
        // Unlike signal(), a desktop dependency is not a hook. A window
        // may open from an event callback with no active component slots.
        stateDependency(){
          const readers=new Set(), components=new Set();
          return {
            read(){observe(readers,components);},
            changed(){
              notify(components);
              for(const reader of [...readers])reader.run();
            }
          };
        },
        activate(index,component){
          if(index===active){
            if(index && component!==root){if(nodes)nodes.invalid=true;root=component;}
            return;
          }
          states.set(active,{tree,frame,root,nodes,focus,inputId,offsets,zooms,drag,hovered,recentScroll,held,armed,viewHeight});
          const state=states.get(index)||{tree:{index,slots:[],children:new Map()},frame:0,focus:0,inputId:-1,
            offsets:new Map(),zooms:new Map(),held:new Set(),armed:new Set()};
          ({tree,frame,root,nodes,focus,inputId,offsets,zooms,drag,hovered,recentScroll,held,armed,viewHeight}=state);
          if(index && component!==root){if(nodes)nodes.invalid=true;root=component;}
          active=index;
          if(nodes)viewport(nodes[0]?.box[2],nodes[0]?.box[3]);
        },
        release(index){
          const state=states.get(index);
          if(state){
            motionPending.delete(state.tree);
            sweep(state.tree,true);
          }
          states.delete(index);
        }
      });
    }
    execute(name,source);
    if (!root) throw Error("Missing mount()");
    // The installed Gallery and its test entry have the same module path.
    // All of their desktop surfaces share this renderer, including popups.
    const paint=makeRenderer(0,name==="gallery/App.tsx" && typeof globalThis.nativeXwinBegin==="function");
    globalThis.render=(w,h)=>{
      // If an animation disappeared before its tick, cancel that wakeup.
      // Visible clocks and incomplete transitions re-arm during paint.
      motionPending.delete(tree);
      // A timer tick only mutates paint tuples. Never sweep the mounted
      // component tree when bypassing reconciliation and layout.
      if(nodes?.tick && !nodes.invalid && !tree.dirty?.size && nodes.width===w && nodes.height===h && nodes.items &&
          !nodes.liveSurfaces && !nodes.touched?.size && nodes.revision===revision && nodes.clocks?.length &&
          !nodes.transitioning) {
        nodes.tick=false;
        nodes.now=Date.now();
        nodes.quietUntil=undefined;
        if(nodes.direct) {
          try {
            startCommands(nodes.batch);
            for(const update of nodes.clocks)update(true);
            if(!sendCommands(w,h,false,globalThis.nativeXwinMotion===1))resyncCommands(w,h);
          } catch(error) {
            abortCommands();
            throw error;
          }
          anotherFrame();
          return;
        }
        const compact=globalThis.nativeXwinMotion===1;
        const diff=nodes.delta??=compact?[]:new Array(nodes.items.length).fill(null);
        if(compact)diff.length=0;
        nodes.quietUntil=undefined;
        const changes=compact?prepareMasks(nodes.clocks.length):null;
        for(const update of nodes.clocks)update(diff,compact,changes);
        const accepted=compact?submitBatch(w,h,diff,changes,true,true):
          nativeXwinBatch(w,h,diff,[],true);
        if(!accepted && !submitBatch(w,h,nodes.items,null))
          throw Error("Unable to submit animation frame");
        anotherFrame();
        return;
      }
      pass++;
      const owner=selectRegions(w,h);
      tree.dirty?.clear();
      if(!owner){frame++;detach(tree);}
      tree.surface=tree;
      current=tree;current.position=0;slots=tree.slots;
      try { paint(w,h,owner); }
      catch(error) {
        if(nodes?.direct)abortCommands();
        changedDerived.clear();throw error;
      }
      finally {
        current=null;
        if(owner && nodes?.regionOwner)for(const o of owner)sweep(o);
        else sweep(tree);
      }
      flushDerived();
    };
  };
  function flatten(value) {
    if (Array.isArray(value)) return value.map(flatten).join("");
    if (typeof value === "function") return flatten(value());
    if (value == null || typeof value === "boolean") return "";
    if (typeof value !== "object") return String(value);
    // Components inside Text (including If and Each) must run with their
    // own hook slots. Descend through wrappers without stringifying VNodes.
    const {type,props}=value;
    if (!props || !type) return "";
    if (typeof type==="function")
      return globalThis.withComponent(type,props,()=>flatten(type(props)));
    if (type==="Image") return flatten(props.alt ?? props.accessibilityLabel);
    return flatten(props.children);
  }
  const alignments=["", "flex-start", "center", "flex-end", "space-between", "space-around", "space-evenly"];
  const align=v=>v?Math.max(0,alignments.indexOf(v)):0;
  // Context methods are shared, never the mutable drawing state. Invoke
  // the callback every time and memoize only pure conversion steps.
  class IconContext {
    constructor(cache) {
      this.xml=this.path="";
      this.sx=this.sy=1;
      if(cache) {
        this.oldPaths=cache.paths;this.oldArcs=cache.arcs;
        this.parts=[];
      }
    }
    emit(fill,d=this.path) {
      const ink=color(fill?this.fillStyle:this.strokeStyle,0xff626978);
      if(!ink||!d)return;
      const weight=+this.lineWidth||1;
      d=String(d);
      const cached=this.parts && this.parts.length<64 && d.length<3800 && this.xml.length<3800;
      if(cached) {
        const prior=this.oldPaths?.[this.parts.length];
        if(prior && prior.d===d && prior.ink===ink && prior.fill===fill && prior.weight===weight){
          this.xml+=prior.svg;
          this.parts.push(prior);
          return;
        }
      }
      const rgb="#"+(ink&0xffffff).toString(16).padStart(6,"0");
      const svg='<path d="'+d.replace(/[^MmLlZzQqHhVvAaSsCcTtEe0-9., +\-]/g,"")+
        '" fill="'+(fill?rgb:"none")+'" stroke="'+(fill?"none":rgb)+'" stroke-width="'+weight+'"/>';
      if(cached)this.parts.push({d,ink,fill,weight,svg});
      this.xml+=svg;
    }
    scale(a,b){this.sx*=a;this.sy*=b}
    beginPath(){this.path=""}
    closePath(){this.path+=" Z"}
    moveTo(a,b){this.path+=" M"+a+" "+b}
    lineTo(a,b){this.path+=" L"+a+" "+b}
    bezierCurveTo(...v){this.path+=" C"+v.join(" ")}
    quadraticCurveTo(...v){this.path+=" Q"+v.join(" ")}
    arc(a,b,r,start,end){this.ellipse(a,b,r,r,0,start,end)}
    ellipse(a,b,rx,ry,rot,start,end){
      // Keep at most 16 immutable arcs on a retained canvas. A mutable
      // valueOf object must never compare equal by reference.
      const arcs=this.parts && (this.arcs??=[]);
      const cached=arcs && arcs.length<16;
      if(cached) {
        const old=this.oldArcs?.[arcs.length];
        const q=old?.args;
        if(q && q[0]===a && q[1]===b && q[2]===rx && q[3]===ry &&
           q[4]===rot && q[5]===start && q[6]===end) {
          this.path+=old.path;
          arcs.push(old);
          return;
        }
      }
      let path="";
      for(let i=0;i<=16;i++){
        const t=start+(end-start)*i/16;
        path+=(i?" L":" M")+(a+rx*Math.cos(t))+" "+(b+ry*Math.sin(t));
      }
      if(cached) {
        const args=[a,b,rx,ry,rot,start,end];
        if(numericRow(args))arcs.push({args,path});
      }
      this.path+=path;
    }
    roundRect(a,b,w,h){this.path+=" M"+a+" "+b+"h"+w+"v"+h+"h"+(-w)+"z"}
    stroke(p){this.emit(false,p?.d)}
    fill(p){this.emit(true,p?.d)}
    fillRect(a,b,w,h){this.emit(true,"M"+a+" "+b+"h"+w+"v"+h+"h"+(-w)+"z")}
    save(){} restore(){} translate(){} rotate(){} setLineDash(){}
  }
  function paintIcon(n,emitIcon=globalThis.nativeIcon) {
    if(!globalThis.nativeIcon) return;
    const x=n.box[0],y=n.box[1],width=n.box[2],height=n.box[3];
    const c=new IconContext(n.type==="Canvas" && nodes.items?n:null);
    if(n.type==="Canvas") {
      try {n.props.draw?.(c,{width,height});}catch(e){return;}
      if(c.parts){n.paths=c.parts;n.arcs=c.arcs;}
    } else if(n.props.fileThumbnail && globalThis.nativeWayland && typeof n.props.src==="string") {
      const generation=Number(n.props.fileThumbnail)>>>0;
      if(n.props.src.startsWith("/")&&!n.props.src.includes("\0"))
        emitIcon(x,y,width,height,color(n.s.tintColor,0xff82948c),"nsh-thumbnail:"+generation+":"+n.props.src);
      return;
    } else if(String(n.props.src).startsWith("/apps/nsh/res/gallery/")) {
      emitIcon(x,y,width,height,0,n.props.src);
    } else if(String(n.props.src).startsWith("data:image/svg+xml,")) {
      const svg=decodeURIComponent(n.props.src.slice(19));
      c.strokeStyle=n.s.tintColor;
      c.sx=width/20;c.sy=height/20;
      for(const m of svg.matchAll(/ d="([^"]+)"/g))c.emit(false,m[1]);
    }
    if(c.xml && c.xml.length<3800 && c.sx>0 && c.sy>0){
      const w=width/c.sx,h=height/c.sy;
      const old=n.iconCache;
      if(old && old.xml===c.xml && old.w===w && old.h===h)
        return emitIcon(x,y,width,height,0,old.svg);
      const svg='<svg width="32" height="32" viewBox="0 0 '+w+' '+h+'">'+c.xml+'</svg>';
      if(c.parts)n.iconCache={xml:c.xml,w,h,svg};
      emitIcon(x,y,width,height,0,svg);
    }
  }
  const measured = new Map();
  let measureCount=0;
  let offsets = new Map(), zooms = new Map();
  let inputId = -1, scrollIndex, shown = "";
  let previousInputs;
  // The font engine measures 16-bit units. Keep scalar values intact in the
  // model, and render an unambiguous label for unsupported supplementary glyphs.
  function displayString(s) {
    return globalThis.nativeWayland && typeof s==="string" ?
      s.replace(/[\u{10000}-\u{10ffff}]/gu,c=>"[U+"+c.codePointAt(0).toString(16).toUpperCase()+"]") : s;
  }
  const editorDisplay=s=>displayString(s).replace(/\t/g,"    ");
  // TSX owns document values and focus generations. Widget++ computes scalar
  // boundaries and line ranges. Retain one selection per field, never per slot.
  function editorModel(key,previous,text,retain) {
    // Keep at most eight open/hidden documents per window. A replacement
    // supplied externally (open, reload or discard) revokes the old history.
    const cache=retain && (tree.editors??=new Map());
    let e=previous||(cache&&cache.get(key));
    if(!e||e.text!==text)e={text,pos:text.length,anchor:text.length,first:0,
      oversized:!nativeFitsText(text),undo:[],redo:[]};
    if(cache) {
      cache.delete(key);
      if(cache.size>=8)cache.delete(cache.keys().next().value);
      cache.set(key,e);
    }
    return e;
  }
  function editState(e) {
    const prefix=e.text.slice(0,e.pos), start=prefix.lastIndexOf("\n")+1;
    let line=1;
    for(let i=prefix.indexOf("\n");i>=0;i=prefix.indexOf("\n",i+1))line++;
    return {start:Math.min(e.pos,e.anchor),end:Math.max(e.pos,e.anchor),pos:e.pos,
      line,column:Array.from(prefix.slice(start)).length+1,canUndo:!!e.undo.length,canRedo:!!e.redo.length};
  }
  function reveal(n) {
    n.editor.reveal=true;
    invalidateNode(n);
    n.props.onSelectionChange?.(editState(n.editor));
    return true;
  }
  function snapshotEdit(e,stack) {
    stack.push({text:e.text,pos:e.pos,anchor:e.anchor});
    let units=0;
    // Bound the total retained payload independently from the edit count.
    for(let i=stack.length-1;i>=0;i--) {
      units+=stack[i].text.length;
      if(units>196608||stack.length-i>64) {stack.splice(0,i+1);break;}
    }
  }
  function editSplice(n,a,b,insert,pos=a+insert.length,anchor=pos) {
    const e=n.editor, p=n.props;
    if(p.disabled||e.oversized||p.readOnly||p.readonly)return false;
    const next=n.value.slice(0,a)+insert+n.value.slice(b);
    if(next.length>65535 || !nativeFitsText(next) ||
       (p.maxLength>0 && Array.from(next).length>p.maxLength)) {
      p.onLimit?.();return false;
    }
    if(next!==n.value) {
      snapshotEdit(e,e.undo);
      e.redo.length=0;
      e.text=n.value=next;
      e.anchor=anchor;e.pos=pos;
      p.onChange?.(next);
    } else {e.anchor=anchor;e.pos=pos;}
    return reveal(n);
  }
  function nativeEdit(n,action,insert="",extend=false,place) {
    const e=n.editor;
    if(n.props.disabled||e.oversized||((action===0||action===1||action===5)&&(n.props.readOnly||n.props.readonly)))return false;
    if(action===0) {
      insert=insert.replace(/\r\n?/g,"\n");
      if(!insert || /[\x00-\x08\x0b-\x1f\x7f\ud800-\udfff]/u.test(insert))return false;
    }
    const [a,b,pos,anchor]=nativeEditPlan(n.value,action,place??e.pos,e.anchor,extend);
    if(action===0||action===1||action===5)return editSplice(n,a,b,insert);
    e.pos=pos;e.anchor=anchor;
    return reveal(n);
  }
  function indentEdit(n,out) {
    const e=n.editor, size=Math.max(1,Math.min(8,n.props.indentSize|0||2));
    const lo=Math.min(e.pos,e.anchor),hi=Math.max(e.pos,e.anchor);
    const start=n.value.slice(0,lo).lastIndexOf("\n")+1;
    const pad=" ".repeat(size);
    if(!out && lo===hi)return nativeEdit(n,0,pad);
    const end=hi>lo && n.value[hi-1]==="\n" ? hi-1:hi;
    const tail=n.value.indexOf("\n",end);
    const last=tail<0?n.value.length:tail;
    let first=0;
    const next=n.value.slice(start,last).split("\n").map((line,i)=>{
      const count=line[0]==="\t"?1:Math.min(size,line.match(/^ */)[0].length);
      if(!i)first=out?-count:size;
      return out?line.slice(count):pad+line;
    }).join("\n");
    if(lo===hi)return editSplice(n,start,last,next,Math.max(start,lo+first));
    const left=start,right=start+next.length+(hi-end);
    return editSplice(n,start,last,next,e.pos===lo?left:right,e.pos===lo?right:left);
  }
  function editCommand(n,op,a,b) {
    const e=n?.editor;
    if(!e||e.oversized||n.props.disabled)return false;
    if(op==="state")return editState(e);
    if(op==="copy")return e.pos===e.anchor?n.value:
      n.value.slice(Math.min(e.pos,e.anchor),Math.max(e.pos,e.anchor));
    if(op!=="mark")focusInput(n);
    e.marked=op==="mark";
    switch(op) {
      case "focus":return reveal(n);
      case "select":case "mark":{
        const at=v=>nativeEditPlan(n.value,8,Math.min(n.value.length,Math.max(0,Math.trunc(v)||0)),0,false)[2];
        e.anchor=at(a);e.pos=at(b??a);
        return reveal(n);
      }
      case "all":return nativeEdit(n,2);
      case "insert":return a===""?editSplice(n,Math.min(e.pos,e.anchor),Math.max(e.pos,e.anchor),""):
        typeof a==="string"&&nativeEdit(n,0,a);
      case "indent":case "outdent":return indentEdit(n,op==="outdent");
      case "undo":case "redo":{
        if(n.props.readOnly||n.props.readonly)return false;
        const undo=op==="undo",from=undo?e.undo:e.redo;
        if(!from.length)return false;
        snapshotEdit(e,undo?e.redo:e.undo);
        const value=from.pop();
        e.pos=value.pos;e.anchor=value.anchor;
        e.text=n.value=value.text;
        n.props.onChange?.(n.value);
        return reveal(n);
      }
    }
    return false;
  }
  function editorRow(e) {
    let a=0,b=e.rows.length/2;
    while(a+1<b) {
      const m=(a+b)>>1;
      if(e.rows[m*2]<=e.pos)a=m;
      else b=m;
    }
    return a;
  }
  function editorPoint(n,x,y,extend=false) {
    const e=n.editor;
    if(!e.rows)return;
    const row=Math.min(e.rows.length/2-1,Math.max(0,e.first+Math.floor((y-e.y)/n.lineHeight)));
    const from=e.rows[2*row],to=e.rows[2*row+1];
    let pos=from,width=0;
    for(const c of n.value.slice(from,to)) {
      const dx=measure(n.size,editorDisplay(c));
      if(x-e.x<width+dx/2)break;
      width+=dx;pos+=c.length;
    }
    nativeEdit(n,8,"",extend,pos);
  }
  // Colour visible runs only. Cap fragment count on long rows without
  // truncating the document or overrunning the retained paint record.
  const sourceTokens=/(\/\/.*|\/\*.*?\*\/|#.*)|("(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\x60(?:\\.|[^\x60\\])*\x60)|(\b(?:0[xX][a-fA-F0-9]+|\d+(?:\.\d+)?)\b)|\b(?:abstract|as|async|auto|await|bool|break|case|catch|char|class|const|continue|def|default|do|double|else|enum|export|extends|false|float|for|from|function|if|import|in|int|let|long|new|None|null|private|public|return|self|sizeof|static|struct|switch|this|throw|true|try|type|typedef|undefined|var|void|while|yield)\b/g;
  function syntaxPalette(n,ink,tint) {
    const theme=globalThis.p16Theme?.();
    const luma=value=>{
      const channel=v=>{v=(v&255)/255;return v<=.04045?v/12.92:((v+.055)/1.055)**2.4;};
      return .2126*channel(value>>16)+.7152*channel(value>>8)+.0722*channel(value)+.05;
    };
    const background=luma(color(n.s.backgroundColor,0xffffffff));
    const colours=theme?.id===3?[theme.muted,theme.focus,theme.cursor,theme.accent]:
      background<.23?["#a1adba","#a6d9aa","#f4ba86","#b8aeff"]:
      ["#526575","#176647","#943f02","#5740a5"];
    return colours.map(c=>{
      const v=tint(c,ink),ratio=luma(v)/background;
      return Math.max(ratio,1/ratio)>=4.5?v:ink;
    });
  }
  function paintEditor(n,paint,tint,focused) {
    const e=n.editor,s=n.s,[x,y,w,h]=n.box;
    const numbers=n.props.lineNumbers&&!e.oversized;
    if(numbers && (e.numberText!==n.value||!e.numbers)) {
      e.numberText=n.value;e.numbers=1;
      for(let k=n.value.indexOf("\n");k>=0;k=n.value.indexOf("\n",k+1))e.numbers++;
    }
    const gutter=numbers?Math.min(Math.floor(w/3),
      measure(n.size,"0".repeat(Math.max(2,String(e.numbers).length)))+16*density):0;
    const width=Math.max(1,w-n.left-n.right-2*density-gutter);
    if(e.oversized) {
      const label="Document exceeds 65535 bytes";
      const cx=x+n.left+measure(n.size,label)/2,ink=tint(s.color,0xff556070);
      if(paint)paint.lines.push([cx,y+n.args[8],n.size,ink,label]);
      else nativeText(cx,y+n.args[8],n.size,ink,label);
      return;
    }
    if(e.layoutText!==n.value || e.width!==width || e.size!==n.size) {
      e.width=width;e.size=n.size;e.layoutText=n.value;
      e.rows=new Int32Array(nativeTextLines(n.value,n.size,width));
      e.reveal=focused||e.reveal;
      e.rowNumbers=null;
    }
    if(numbers && !e.rowNumbers) {
      e.rowNumbers=new Uint32Array(e.rows.length/2);
      let number=1;
      for(let i=0;i<e.rowNumbers.length;i++)
        if(!i || e.rows[2*i]>e.rows[2*i-1])e.rowNumbers[i]=number++;
    }
    e.x=x+n.left+gutter;
    e.y=y+n.args[8]+2*density;
    e.count=Math.max(1,Math.floor((h-n.args[8]-n.args[9]-2*density)/n.lineHeight));
    const total=e.rows.length/2, cursor=editorRow(e);
    e.limit=Math.max(0,total-e.count);
    if(e.reveal) {
      e.first=Math.min(cursor,Math.max(e.first,cursor-e.count+1));
      e.reveal=false;
    }
    e.first=Math.min(e.limit,e.first);
    const lo=Math.min(e.anchor,e.pos),hi=Math.max(e.anchor,e.pos);
    const line=(left,top,text,ink)=>{
      if(!text)return 0;
      const label=editorDisplay(text),length=measure(n.size,label);
      const cx=left+length/2;
      if(paint) {
        paint.lines.push([cx,top,n.size,ink,label]);
        if(s.fontWeight==="bold"||s.fontWeight>=600)paint.lines.push([cx+1,top,n.size,ink,label]);
      } else nativeText(cx,top,n.size,ink,label);
      return length;
    };
    const ink=tint(s.color,0xff556070);
    const syntax=n.props.codeEditor && !/^(txt|text|plain|plaintext)$/i.test(n.props.language||"");
    const accents=(syntax||numbers)&&syntaxPalette(n,ink,tint);
    const drawSource=(x,top,text)=>{
      if(!syntax||!text||(paint&&paint.lines.length>3500))return line(x,top,text,ink);
      let i=0,left=x,match,fragments=0;
      sourceTokens.lastIndex=0;
      while(fragments++<48 && (match=sourceTokens.exec(text))) {
        left+=line(left,top,text.slice(i,match.index),ink);
        left+=line(left,top,match[0],accents[match[1]?0:match[2]?1:match[3]?2:3]);
        i=sourceTokens.lastIndex;
      }
      return left-x+line(left,top,text.slice(i),ink);
    };
    if(numbers)addRect(paint,e.x-7*density,e.y,Math.max(1,density),e.count*n.lineHeight,0,tint(s.borderColor,ink));
    if(!n.value)line(e.x,e.y,n.props.placeholder,tint(s.placeholderColor,ink));
    for(let i=e.first;i<Math.min(total,e.first+e.count);i++) {
      const top=e.y+(i-e.first)*n.lineHeight;
      const a=e.rows[2*i],b=e.rows[2*i+1];
      if(numbers && e.rowNumbers[i]) {
        const digits=String(e.rowNumbers[i]);
        line(e.x-12*density-measure(n.size,digits),top,digits,focused&&i===cursor?ink:accents[0]);
      }
      if((focused||e.marked) && lo<hi && a<hi && b>lo) {
        const start=Math.max(a,lo),end=Math.min(b,hi);
        const left=e.x+drawSource(e.x,top,n.value.slice(a,start));
        const run=n.value.slice(start,end);
        const len=line(left,top,run,tint(s.selectionInk,ink));
        addRect(paint,left,top,len,n.lineHeight,0,tint(s.selectionColor,0xff366af6));
        drawSource(left+len,top,n.value.slice(end,b));
      } else drawSource(e.x,top,n.value.slice(a,b));
      if(focused && lo===hi && i===cursor) {
        const at=e.x+measure(n.size,editorDisplay(n.value.slice(a,e.pos)));
        addRect(paint,Math.min(x+w-3*density,at),top,2*density,n.size,0,tint(s.cursorColor,ink));
      }
    }
    if(e.limit) {
      const length=Math.max(8,h*e.count/total);
      addRect(paint,x+w-4*density,y+(h-length)*e.first/e.limit,2*density,length,density,tint(s.borderColor,ink));
    }
  }
  if(globalThis.nativeWayland) {
    globalThis.nshEdit=(id,op,a,b)=>{
      const n=nodes?.find(n=>n.type==="Input"&&n.props.testID===id);
      if(!n||n.props.disabled)return false;
      if(op==="focus"&&!n.editor){focusInput(n);return true;}
      return editCommand(n,op,a,b);
    };
    let sequence=0;
    const editor=()=>{
      const n=nodes?.[inputId];
      return n?.type==="Input" && !n.props.disabled && !n.props.__terminal ? n:null;
    };
    globalThis.nshEditor=()=>{
      const n=editor();
      if(!n) { tree.editorKey=null; return 0; }
      const key=inputId+":"+n.identity;
      if(tree.editorKey!==key) {
        tree.editorKey=key;
        tree.editGeneration=++sequence;
        tree.selectAll=false;
      }
      return tree.editGeneration;
    };
    globalThis.nshCopyText=()=>{
      const n=editor();
      if(n?.props.__pty)return n.props.__pty.copyText();
      if(n?.editor && n.editor.pos!==n.editor.anchor)
        return n.value.slice(Math.min(n.editor.pos,n.editor.anchor),Math.max(n.editor.pos,n.editor.anchor));
      return n && !n.props.masked ? n.value:null;
    };
    globalThis.nshCommit=(text,command)=>{
      const n=editor();
      if(!n)return;
      const p=n.props;
      if(p.__pty)return p.__pty.commit(text,command);
      if(n.editor)return nativeEdit(n,command,text);
      if(command===2) {
        tree.selectAll=true;
        invalidateNode(n);
        p.onSelectionChange?.({start:0,end:n.value.length});
        return;
      }
      if(p.readOnly||p.readonly)return;
      let next=tree.selectAll?"":n.value;
      if(command===1) {
        const chars=Array.from(next);
        chars.pop();
        next=chars.join("");
      } else {
        const clean=text.replace(/[\x00-\x09\x0b-\x1f\x7f]/g,"");
        next+=p.multiline?clean:clean.replace(/\n/g,"");
      }
      tree.selectAll=false;
      if(p.maxLength>0)next=Array.from(next).slice(0,p.maxLength).join("");
      if(next!==n.value) {
        n.value=next;
        invalidateNode(n);
        p.onChange?.(next);
        p.onSelectionChange?.({start:next.length,end:next.length});
      }
    };
    globalThis.nshGesture=(kind,x,y,dx,dy)=>{
      if(!nodes)return;
      if(!kind || kind===1 || kind===4) {
        if(drag)cancelDrag();
        if(nodes.xwin)widgetEvent("cancel",0,0,0);
        classPointer("styleActive","active:",null,y);
        if(!kind)return;
      }
      if(nodes.dialog)return;
      if(kind===1 || kind===4) {
        const handler=kind===4?"onContextMenu":"onLongPress";
        const n=nodes.findLast(n=>n.props[handler] && !n.props.disabled && inside(n.visible,x,y));
        if(n?.editor) {
          focusInput(n);
          if(n.editor.pos===n.editor.anchor)editorPoint(n,x,y);
        }
        if(n)n.props[handler]({x:(x-n.box[0])/density,y:(y-n.box[1])/density,pageX:x/density,pageY:y/density});
      } else if(kind===2) {
        if(dy)scrollAt(x,y,-Math.round(dy/256));
      } else if(kind===3 && dx>0) {
        const term=nodes.findLast(n=>n.props.__pty && inside(n.visible,x,y));
        if(term)return term.props.__pty.pinch(dx/256);
        const n=nodes.findLast(n=>n.type==="Scroll" && n.props.maximumZoomScale>1 && inside(n.visible,x,y));
        if(!n)return;
        const old=zooms.get(n.scroll), scale=old?.scale??1;
        scrollRef(n).zoomTo({scale:scale*dx/256,x:(x-n.box[0]+(old?.left||0))/scale,
            y:(y-n.box[1]+(offsets.get(n.scroll)||0))/scale});
      }
    };
  }
  function focusInput(n) {
    if(n?.props.disabled || (n?.id??-1)===inputId) return;
    const previous=nodes[inputId];
    inputId=n?.id??-1;
    if(globalThis.nativeWayland)tree.editorKey=null;
    previous?.props.onBlur?.();
    n?.props.onFocus?.();
    armed.clear();
    if(previous)invalidateNode(previous);
    if(n)invalidateNode(n);
  }
  function measure(size,s) {
    // Keep literal strings as keys. Most lines are measured both on visit
    // and during painting, often at a single font size.
    if(measureCount>=4096){measured.clear();measureCount=0;}
    let widths=measured.get(size);
    if(!widths)measured.set(size,widths=new Map());
    const cached=widths.get(s);
    if(cached!==undefined)return cached;
    const value=nativeMeasure(size,s);
    widths.set(s,value);
    measureCount++;
    return value;
  }
  const parsedColors=new Map();
  function color(hex, fallback) {
    if (typeof hex==="number") return hex;
    if (!hex || typeof hex!=="string") return fallback;
    if (hex==="transparent") return 0;
    if (hex==="white") return 0xffffffff;
    if (hex==="black") return 0xff000000;
    if(hex[0]==="#") {
      const known=parsedColors.get(hex);
      if(known!==undefined)return known;
      const key=hex;
      if (/^#[0-9a-f]{3}$/i.test(hex)) hex=hex.replace(/[^#]/g,x=>x+x);
      if (/^#[0-9a-f]{6}([0-9a-f]{2})?$/i.test(hex)) {
        const argb=parseInt(hex.slice(1,7),16)|(hex.length===7?0xff000000:parseInt(hex.slice(7),16)<<24);
        if(parsedColors.size>=256)parsedColors.clear();
        parsedColors.set(key,argb);
        return argb;
      }
    }
    const mix=hex.match(/color-mix\(in srgb,\s*(#[0-9a-f]+) ([\d.]+)%/i);
    if (mix) return (color(mix[1],0)&0xffffff)|(Math.round(+mix[2]*2.55)<<24);
    const rgb=hex.match(/^rgba?\((.+)\)/);
    if (!rgb) return fallback;
    const [r,g,b,a=1]=rgb[1].split(",").map(Number);
    return Math.round(a*255)<<24|r<<16|g<<8|b;
  }
  // Shared native definitions are immutable in the cache. A node receives a
  // copy because layout and explicit TSX properties can mutate its style.
  const classStyles=new Map();
  const classOf=p=>String(p.class??p.className??"");
  // Each surface owns the clock closures for its own paint records.
  const motionPending=new Map();
  function anotherFrame() {motionPending.set(tree,nodes);}
  // Rules are scoped to the owning View. Only the native selector matcher
  // understands selector grammar. Compact descriptions contain no callbacks.
  const matchedRules=new Map();
  function matchingClasses(element) {
    const rows=[], ids=new Map();
    function add(e) {
      if(!e)return -1;
      if(ids.has(e))return ids.get(e);
      const parent=add(e.parent);
      let prev=-1;
      const chain=[];
      while(e && !ids.has(e)){chain.push(e);e=e.prev;}
      if(e)prev=ids.get(e);
      while(chain.length) {
        const row=chain.pop();
        prev=rows.push([row.type,row.id,row.classes,row.state,row.index,row.count,parent,prev,row.attrs])-1;
        ids.set(row,prev);
      }
      return prev;
    }
    add(element);
    const key=JSON.stringify([element.sheet,rows]);
    if(matchedRules.has(key))return matchedRules.get(key);
    const classes=nativeXwinSelect(element.sheet,rows);
    if(key.length<4096 && classes.length<2048) {
      if(matchedRules.size>=256)matchedRules.delete(matchedRules.keys().next().value);
      matchedRules.set(key,classes);
    }
    return classes;
  }
  function describe(type,p,parent) {
    const owner=nodes[parent], prev=owner?.lastChild;
    const classes=classOf(p);
    const index=(owner?.childIndex||0)+1;
    let sheet=owner?.element?.sheet;
    if(p.styleSheet && typeof globalThis.nativeXwinSelect==="function")
      sheet=[...(sheet||[]),...Object.entries(p.styleSheet)];
    // Resolve last/only after all components return, including fragments,
    // Each, and empty conditional children. Do not re-execute component code.
    const count=parent<0?1:0;
    if(sheet||/(last|only):/.test(classes))nodes.structural=true;
    const isGroup=/(^|\s)group(\s|$)/.test(classes);
    const isPeer=/(^|\s)peer(\s|$)/.test(classes);
    const watch=sheet||isGroup||isPeer;
    const hover=watch||classes.includes("hover:");
    const active=watch||classes.includes("active:");
    if(hover)nodes["hover:"]=true;
    if(active)nodes["active:"]=true;
    const hit=h=>h?.has(nodes.length);
    const direct=(p.disabled?8:(hover&&hit(tree.styleHover)?1:0)|(active&&hit(tree.styleActive)?2:0)|
      (inputId===nodes.length || (p.onPress && tree.tabID===nodes.length)?4:0)) | (p.checked||p.__meta?.checked?131072:0);
    const group=(owner?.element?.group||0);
    const peers=(prev?.peers||0);
    const state=direct | group | peers | (index===1?32:0) | (index===count?64:0) |
      (count===1?65536:0) | (index%2?128:256) | (modules.nsh?.colorScheme?.()==="dark"?16:0);
    const attrs=sheet?Object.keys(p).filter(k=>["string","boolean","number"].includes(typeof p[k]))
      .map(k=>[k,String(p[k])]):null;
    const element={type:String(p.__control||type),id:String(p.id??p.testID??""),classes,
      parent:owner?.element,prev,state,index,count,sheet,attrs,hover,active,
      group:group|(isGroup?(direct&7)<<9:0),
      peers:peers|(isPeer?((direct&15)<<12)|((direct&131072)<<1):0)};
    return element;
  }
  function classPointer(key,variant,x,y) {
    const old=tree[key];
    if(!old && !nodes?.[variant])return;
    let hit=x==null?null:nodes.findLast(n=>inside(n.visible,x,y));
    const path=new Set();
    while(hit) {
      if(hit.element?.[variant==="hover:"?"hover":"active"])path.add(hit.id);
      hit=nodes[hit.parent];
    }
    if((old?.size||0)===path.size && [...path].every(i=>old.has(i)))return;
    tree[key]=path.size?path:null;
    invalidate(false,PAINT);
  }
  function styleOf(p,e) {
    let tokens=e?.sheet && (e.count>0 || !nodes.batchedLayout)?matchingClasses(e):e?.classes||"";
    if(tokens.includes("-ew-")) {
      // Resolve before computing the style cache key. This also preserves
      // native variant and opacity handling across a live theme change.
      const t=globalThis.p16Theme?.();
      if(t)tokens=tokens.replace(/(^|[\s:])(text|bg|border|from|via|to)-ew-(bg|surface|ink|muted|accent|on-accent|focus|border|selection|cursor|editor-bg|editor-fg|terminal-bg|terminal-fg)(?=\s|\/|$)/g,
        (all,sep,kind,key)=>{
          const v=t[key.replace("-","_")];
          return typeof v==="number"?sep+kind+"-[#"+(v&0xffffff).toString(16).padStart(6,"0")+"]":all;
        });
    }
    if(!tokens || !globalThis.nativeXwinStyle)return fallbackStyle(p,tokens);
    const state=/(?:first|last|odd|even|only|checked|group-\w+|peer-\w+):/.test(tokens)?e.state:e.state&31;
    const key=nodes.width+":"+state+":"+tokens;
    let saved=classStyles.get(key);
    if(!saved) {
      // Gallery-specific theme names are defined by the bundled theme.json.
      // Only expand known literal colors. Leave the utility grammar to C++.
      const classes=modules.nsh?.token && globalThis.nativeModule && nodes.gallery ?
        tokens.replace(/(^|[\s:])(bg|border|text|from|to|via)-(brand-fill|brand|on-brand|card|inset|raised|line|border|muted-foreground|foreground)(?=\s|\/|$)/g,
          (full,prefix,kind,name)=>{
            const v=modules.nsh.token(name);
            return /^#[0-9a-f]{6}$/i.test(v)?prefix+kind+"-["+v+"]":full;
          }):tokens;
      saved=nativeXwinStyle(classes,state,Math.floor(nodes.width/density));
      if(tokens.length<=2048) {
        if(classStyles.size>=256)classStyles.delete(classStyles.keys().next().value);
        classStyles.set(key,saved);
      }
    }
    const s={...p.__styleDefaults,...saved};
    if(p.style) {
      const explicit={};
      const merge=v=>Array.isArray(v)?v.forEach(merge):Object.assign(explicit,v);
      merge(p.style);
      // Native spacing is normalized into four sides. A TSX shorthand
      // overrides all corresponding class sides, including explicit zero.
      for(const prop of ["margin","padding"]) {
        if(explicit[prop]!=null||explicit[prop+"Horizontal"]!=null) {
          delete s[prop+"Left"];delete s[prop+"Right"];
        }
        if(explicit[prop]!=null||explicit[prop+"Vertical"]!=null) {
          delete s[prop+"Top"];delete s[prop+"Bottom"];
        }
      }
      Object.assign(s,explicit);
    }
    return s;
  }
  function fallbackStyle(p,classes) {
    const s={};
    if(classes){
      const tokens={"flex-1":{flex:1},"flex-row":{flexDirection:"row"},"items-center":{alignItems:"center"},
        "justify-center":{justifyContent:"center"},"justify-between":{justifyContent:"space-between"},
        "flex-wrap":{flexWrap:"wrap"},"rounded-lg":{borderRadius:8},"font-bold":{fontWeight:"bold"},
        "text-white":{color:"#fff"},"text-center":{textAlign:"center"},"bg-blue-600":{backgroundColor:"#2563eb"}};
      for (const t of classes.split(/\s+/)) {
        if (tokens[t]) Object.assign(s,tokens[t]);
        const m=t.match(/^(p|m|gap)([xytrbl]?)-(\d+)$/);
        if(m) s[({p:"padding",m:"margin",gap:"gap"})[m[1]]+({x:"Horizontal",y:"Vertical",t:"Top",b:"Bottom",l:"Left",r:"Right"}[m[2]]||"")]=4*m[3];
      }
    }
    if(Array.isArray(p.style)) {
      const merge=v=>Array.isArray(v)?v.forEach(merge):Object.assign(s,v);
      merge(p.style);
    } else if(p.style) Object.assign(s,p.style);
    return s;
  }
  const sizeOf=v=>typeof v==="string" && v.endsWith("%") ? -parseFloat(v) : Number(v)||0;
  // Keep a bounded band of rows around the viewport. Unmounted rows retain
  // estimated heights as spacers so very long lists stay scrollable.
  function listView(p) {
    nodes.virtualized=true;
    const items=p.each || [], count=items.length;
    const columns=Math.max(1,Math.min(32,Math.floor(p.numColumns||1)));
    const rows=Math.ceil(count/columns), gap=+p.contentStyle?.gap||0;
    const extent=Math.max(1,(+p.estimatedItemSize||52)+gap);
    const embedded=p.viewport==="parent";
    const slot=embedded?scrollIndex-1:scrollIndex;
    if(p.nativeRows && (tree.listKeys??=new Map()).get(slot)!==p.resetKey) {
      tree.listKeys.set(slot,p.resetKey);
      offsets.set(slot,Math.max(0,Math.floor((p.initialIndex||0)/columns)*extent*density));
    }
    const offset=offsets.get(slot)||0;
    const pitch=Math.max(1,Math.round(extent*density));
    const band=p.nativeRows && globalThis.nativeRows?.(rows,pitch,viewHeight,
      Math.round(offset*pitch/(extent*density)));
    const start=band?band[0]:Math.max(0,Math.min(rows,Math.floor(offset/(extent*density)))-6);
    const end=band?band[1]:Math.min(rows,start+Math.max(12,Math.ceil(viewHeight/(extent*density))+12));
    const children=[];
    if(p.header) children.push(p.header);
    // The layout bridge bounds each dimension to signed 16-bit pixels.
    // Keep oversize spacers in one gap-free flex group so a deep HiDPI
    // scroll cannot lose the leading rows or collapse the trailing extent.
    function spacer(count) {
      const height=count*extent;
      const limit=Math.floor(32760/density);
      if(height<=limit)return h(View,{style:{height}});
      const parts=Math.ceil(height/limit);
      if(!Number.isFinite(parts)||parts>4096)throw new RangeError("list extent out of range");
      return h(View,{},Array.from({length:parts},(_,i)=>
        h(View,{style:{height:Math.min(limit,height-limit*i)}})));
    }
    if(start) children.push(spacer(start));
    for(let r=start;r<end;r++) {
      const cells=[];
      for(let col=0;col<columns;col++) {
        const i=r*columns+col;
        const item=i<count ? p.children(()=>items[i],()=>i) : null;
        cells.push(h(View,{style:columns>1?{flex:1}:p.itemStyle,__item:i<count?i:undefined},item));
      }
      children.push(columns===1 ? cells[0] : h(View,{style:{flexDirection:"row",gap}},cells));
    }
    if(rows>end) children.push(spacer(rows-end));
    if(!count) children.push(p.empty);
    if(p.footer) children.push(p.footer);
    if(embedded)return h(View,{style:p.contentStyle,__list:true},children);
    return h("Scroll",{...p,__extent:extent*density,__cols:columns},
      h(View,{style:p.contentStyle},children));
  }
  let viewHeight=0, dirtyID, recentScroll;
  let revision=0;
  function invalidate(clock=false,reason=GEOMETRY,surface=tree) {
    request(surface,reason);
    if(!clock){revision++;if(nodes)nodes.invalid=true;}
    if(dirtyID===undefined) dirtyID=nativeSignal();
    nativeTouch(dirtyID);
  }
  // Offsets and focus are external to JSX. Invalidate the nearest
  // reconstruction boundary even when no application signal changed.
  function invalidateNode(n) {
    if(!n.boundary || n.boundary.surface!==tree)return invalidate();
    (tree.dirty??=new Set()).add(n.boundary);
    nodes.geometryDirty=true;
    revision++;
    invalidate(true);
  }
  function scrollRef(n) {
    const go=y=>{
      const next=Math.max(0,Math.min(n.max||0,y));
      // Several input events can arrive before the next repaint.
      if(next===(n.props.touchScroll ? offsets.get(n.scroll) : n.offset))return;
      offsets.set(n.scroll,next);
      n.props.scrollValue?.set(next);
      n.props.onScroll?.({zoomScale:n.zoom?.scale??1,offset:{x:n.zoom?.left||0,y:next},bounds:bounds(n.box),contentSize:{width:n.box[2],height:n.max+n.box[3]}});
      // A plain viewport offset only changes transforms, clip and hit tests.
      // Keep externally observable scroll callbacks on the normal replay path.
      // Virtualized lists derive JSX from offsets. Clock surfaces may
      // also have postponed below-viewport signal updates.
      if(nodes?.items && !nodes.virtualized && !nodes.clocks && nodes[n.id]===n &&
          !n.props.onScroll && !n.props.scrollValue &&
          !n.props.onViewableItemsChange && !nodes.structural && !nodes.portals?.length) {
        nodes.scrollOnly=true;
        revision++;
        invalidate(true,MOTION);
      } else invalidateNode(n);
    };
    return {
      zoomTo:({scale,x,y})=>{
        const {minimumZoomScale=1,maximumZoomScale=1,centerContent}=n.props;
        scale=Math.max(minimumZoomScale,Math.min(maximumZoomScale,Number(scale)));
        if(!(scale>0))return;
        const [, ,w,h]=n.box;
        const fit=(size,total,mid)=>total<size && centerContent ? (total-size)/2 :
          Math.max(0,Math.min(total-size,mid*scale-size/2));
        const left=fit(w,w*scale,x??w/2),height=n.contentHeight*scale;
        const top=fit(h,height,y??h/2);
        zooms.set(n.scroll,{scale,left});
        offsets.set(n.scroll,top);
        n.props.scrollValue?.set(top);
        n.props.onScroll?.({zoomScale:scale,offset:{x:left,y:top},bounds:bounds(n.box),contentSize:{width:w*scale,height}});
        // Zoom is applied after flex layout. Keep the rest of the
        // scene eligible for retained geometry and paint. Signal writes
        // (e.g. a zoom readout) still schedule their own JSX regions.
        // The scroll itself always recomputes descendant clips and hits.
        if(nodes?.items && nodes[n.id]===n && !nodes.virtualized && !nodes.clocks &&
            !n.props.onViewableItemsChange && !nodes.structural && !nodes.portals?.length &&
            (n.props.minimumZoomScale!=null || n.props.maximumZoomScale!=null)) {
          nodes.scrollOnly=true;
          if(n.boundary?.surface===tree && (n.props.scrollValue || n.props.onScroll))
            (tree.dirty??=new Set()).add(n.boundary);
          revision++;
          invalidate(true,MOTION);
        } else invalidateNode(n);
      },
      scrollTo:({y})=>go(y),
      scrollToEnd:()=>go(n.max||0),
      scrollToIndex:({index,viewPosition=0})=>go(Math.floor(index/n.props.__cols)*n.props.__extent-viewPosition*n.box[3])
    };
  }
  function wrap(label,size,width,limit) {
    if(label.length<=256 && !label.includes("\n") && !label.startsWith(" ") && measure(size,label)<=width)return [label];
    const lines=[];
    for(const paragraph of label.split("\n")) {
      let line="";
      for(const word of paragraph.split(" ")) {
        const joined=line?line+" "+word:word;
        if(line && measure(size,joined)>width) {lines.push(line);line=word;}
        else line=joined;
      }
      lines.push(line);
    }
    if(limit>0 && limit<lines.length) {
      lines.length=limit;
      lines[limit-1]+="…";
    }
    return lines.map(line=>{
      if(measure(size,line)<=width) return line;
      const chars=Array.from(line);
      let l=0,r=chars.length;
      while(l<r) {
        const m=Math.ceil((l+r)/2);
        if(measure(size,chars.slice(0,m).join("")+"…")>width) r=m-1;
        else l=m;
      }
      return chars.slice(0,l).join("")+"…";
    });
  }
  // A tooltip belongs to its trigger's component lifetime. Render its content
  // in the root overlay so it escapes clipped scroll and toolbar containers.
  function attachTip(trigger,element){
    if(!element)return;
    if(typeof element.type==="function"){
      const {type,props}=element;
      return withComponent(type,props,()=>attachTip(trigger,type(props)));
    }
    if(element.type!=="Tooltip")return;
    const p=element.props, requested=signal(!!p.defaultOpen), state=signal({})();
    state.props=p;
    const change=(open,reason)=>{
      requested.set(open);
      state.props.onOpenChange?.({open,reason});
    };
    if(!state.hover){
      state.hover=(inside,box,reason="hover")=>{
        clearTimeout(state.timer);
        if(!inside){if(requested())change(false,reason);return;}
        if(state.props.disabled)return;
        state.timer=setTimeout(()=>change(true,"hover"),state.props.delay??500);
      };
      state.hover.tip=true;
    }
    cleanup(()=>clearTimeout(state.timer));
    trigger.tip=state;
    const open=!p.disabled && (p.open??requested());
    if(open!==state.open){
      if(open)p.onOpen?.();
      else if(state.open)p.onClose?.();
      state.open=open;
    }
    if(open)popups.push(h(View,{__tip:state,style:{position:"absolute",left:0,top:0,
      maxWidth:Math.max(1,Math.min(340,popupWidth-16)),borderRadius:8,backgroundColor:"#ffffff",padding:6,...p.popupStyle}},p.children));
  }
  function positionTip(state,w,h){
    const [x,y,width,height]=state.anchor||[0,0,0,0];
    const gap=state.props.offset??6, side=state.props.placement||"top";
    let left=x+(width-w)/2,top=y+(height-h)/2;
    if(side==="left" || side==="right"){
      const right=side==="left"?x<gap+w:x+width+w+gap<=popupWidth;
      left=right?x+width+gap:x-w-gap;
    }else{
      const below=side==="top"?y<gap+h:y+height+h+gap<=popupHeight;
      top=below?y+height+gap:y-h-gap;
    }
    return [Math.max(4,Math.min(left,popupWidth-w-4)),Math.max(4,Math.min(top,popupHeight-h-4))];
  }
  function transition(n,prior) {
    const s=n.s;
    if(!(s.duration>0))return;
    // Own the prior target and interpolated value separately so an interrupted
    // transition starts exactly where the previous frame stopped.
    const old=prior?.type===n.type && prior.props.key===n.props.key?prior.motion:null;
    const target=[color(s.backgroundColor,0),color(s.color,0xff000000),color(s.borderColor,0),
      s.opacity??1,s.boxScale??100,s.rotate??0,s.translateX??0,s.translateY??0];
    const motion=n.motion=old&&sameRow(target,old.target)?old:
      {start:nodes.now,target,from:old?.value||target,value:old?.value||target};
    const duration=motion.duration??=(tree.themeEnd>motion.start?200:
      n.element?.state&2?75:s.duration);
    const t=Math.min(1,Math.max(0,(nodes.now-motion.start)/duration));
    if(t>=1 || motion.from===motion.target){motion.value=target;return;}
    nodes.transitioning=true;
    anotherFrame();
    const mix=(a,b)=>a+(b-a)*t;
    const blend=(a,b)=>[0,8,16,24].reduce((v,k)=>v|Math.round(mix(a>>>k&255,b>>>k&255))<<k,0);
    const v=motion.value=target.map((to,i)=>i<3?blend(motion.from[i],to):mix(motion.from[i],to));
    if(s.backgroundColor!=null||v[0])s.backgroundColor=v[0];
    if(s.color!=null)s.color=v[1];
    if(s.borderColor!=null)s.borderColor=v[2];
    s.opacity=v[3];
    if(v[4]!==100||v[5]||v[6]||v[7])
      [s.boxScale,s.rotate,s.translateX,s.translateY]=v.slice(4).map(Math.round);
  }
  function OverlayLayer() {
    return [...globalThis.popups,globalThis.baseAlert?.()];
  }
  function visit(node,parent,available) {
    if (node==null || typeof node==="boolean") return;
    if (Array.isArray(node)) {
      for(let i=0,len=node.length;i<len;i++)visit(node[i],parent,available);
      return;
    }
    const run=globalThis.withComponent || ((t,p,f)=>f());
    const raw=typeof node==="function";
    if (!raw && typeof node!=="object") return visit(h(Text,null,String(node)),parent,available);
    const {type,props}=raw?{type:node,props:{}}:node;
    if (typeof type==="function") {
      try { return run(type,props,()=>{
        const owner=current, begin=nodes.length;
        const host=nodes[parent], index=host?.childIndex||0, last=host?.lastChild;
        const scroll=scrollIndex, portals=popups.length;
        const result=raw?visit(type(),parent,available):visit(type(props),parent,available);
        for(let i=portals;i<popups.length;i++)popups[i].source??=owner;
        if(owner && owner!==tree && begin<nodes.length &&
            (host ? host.childIndex>index && !host.lastChild?.peers &&
              !host.element?.sheet && !host.element?.group && !last?.peers : raw && !begin)) {
          owner.region={raw,type,props,parent,available,begin,end:nodes.length,index,count:host?host.childIndex-index:1,last,scroll,scrollEnd:scrollIndex};
        }
        return result;
      }); }
      catch(error) {
        if(type.name!=="Lazy") throw error;
        globalThis.nativeLog?.("NSH_UNAVAILABLE "+String(error));
        return visit(h(Text,{style:{color:"#b73030",fontSize:16,padding:16}},
          "Unavailable: "+String(error)),parent,available);
      }
    }
    if(type==="List") return visit(listView(props),parent,available);
    if (type===Window) {
      if(parent===-1 && props.renderer==="nsh-xwin") nodes.xwin=true;
      return visit(props.children,parent,available);
    }
    const owner=nodes[parent];
    const element=(props.class||props.className||props.styleSheet||owner?.element?.sheet||
      owner?.element?.group||owner?.lastChild?.peers)?describe(type,props,parent):null;
    const s=styleOf(props,element);
    if(parent>=0 && nodes[parent].classInk!=null && s.color==null)s.color=nodes[parent].classInk;
    if (s.display==="none" || (type==="Overlay" && props.visible===false)) return;
    if (type==="Overlay") Object.assign(s,{position:"absolute",top:0,bottom:0,left:0,right:0});
    const n=measureStyle(type,props,parent,s,available,nodes.length);
    const {args,grid,width}=n;
    const input=type==="Input";
    if(parent===-1) {
      if(globalThis.__nshTestRenderer==="legacy")nodes.xwin=false;
      nodes.batchedLayout=nodes.xwin && globalThis.__nshTestRenderer!=="full" &&
        typeof globalThis.nativeLayout==="function";
    }
    const id=nodes.batchedLayout?nodes.length:nativeAdd(...args);
    n.id=id;
    if(nodes.batchedLayout && typeof globalThis.nativeLayoutPatch==="function")
      n.layoutKey=layoutIdentity(owner,props.key);
    n.layoutOwner=current.layoutOwner;
    if(input || props.focusable || type==='Scroll')n.boundary=current;
    n.element=element;
    if(owner) {
      owner.childIndex=(owner.childIndex||0)+1;
      owner.lastChild=element;
    }
    if(element?.classes||element?.sheet||nodes[parent]?.classInk!=null)n.classInk=s.color;
    if(s.opacity!=null && (props.class||props.className) || nodes[parent]?.classOpacity!=null)
      n.classOpacity=(nodes[parent]?.classOpacity??1)*Math.min(1,Math.max(0,s.opacity??1));
    nodes.push(n);
    if(props.__dialog)nodes.hasDialog=true;
    if(props.tooltip)run(attachTip,{key:id},()=>attachTip(n,props.tooltip));
    if(type==="Scroll") {
      n.scroll=scrollIndex++;
      if(props.touchScroll)nodes.touchScroll=true;
    }
    if((input || props.focusable) && typeof props.ref==="function") props.ref({
      focus:()=>focusInput(n),blur:()=>{if(inputId===n.id)focusInput(null)}
    });
    if(type===View || type==="Button" || type==="Scroll" || type==="Overlay") {
      const children=type==="Button"?props.children??props.label:props.children;
      let columns=grid;
      if(!columns && s.flexDirection==="row" && Array.isArray(children))
        for(let i=0;i<children.length;i++)if(children[i]?.props?.style?.flex===1)columns++;
      const room=columns>1?(width-(columns-1)*(s.gap||0))/columns:width;
      if(props.__scope)props.__scope(()=>visit(children,id,room));
      else visit(children,id,room);
    }
    if(parent===-1 && id===0){
      // Mount overlays as a separate trailing region. Reading an alert
      // must subscribe this region, not the whole application.
      const before=current,begin=nodes.length,scroll=scrollIndex,index=n.childIndex||0,last=n.lastChild;
      current=tree;
      try {
        run(OverlayLayer,{key:"overlay"},()=>{
          nodes.overlay=current;
          visit(OverlayLayer(),id,width);
          current.region={type:OverlayLayer,props:{},parent:id,available:width,begin,end:nodes.length,
            index,count:(n.childIndex||0)-index,last,scroll,scrollEnd:scrollIndex};
        });
      } finally {current=before;}
      nodes.portals=popups;
    }
  }
  // Initial measurements depend on text, font, room and the line cap.
  // Never cache nodes, and never mutate a shared line array during reflow.
  const textMetrics=new Map();
  function measureStyle(type,props,parent,s,available,id) {
    if(globalThis.p12Active)resolveUnits(s);
    const p=s.padding||0, px=s.paddingHorizontal??p, py=s.paddingVertical??p;
    const left=s.paddingStart??s.paddingLeft??px, right=s.paddingEnd??s.paddingRight??px;
    const mx=s.marginHorizontal??s.margin??0,my=s.marginVertical??s.margin??0;
    const width=Math.max(1, (sizeOf(s.width)>0 ? +s.width : available)-left-right-
      (s.marginStart??s.marginLeft??mx)-(s.marginEnd??s.marginRight??mx));
    const size=Math.round(Math.max(8,Math.min(128,s.fontSize||16)));
    if(type==="Video" && !s.height) s.height=Math.round(width/(s.aspectRatio||16/9));
    const input=type==="Input";
    const identity=(input||props.focusable) && [props.key,props.testID,props.accessibilityLabel,props.placeholder,props.historyKey].join("|");
    const previous=input && previousInputs.get(id);
    const value=input && String(props.value??(previous?.identity===identity?previous.value:props.defaultValue)??"");
    const native=input && props.nativeEditor && props.multiline && !props.masked &&
      globalThis.nativeWayland && globalThis.nativeEditPlan;
    const editor=native ? editorModel(identity,previous?.identity===identity?previous.editor:null,value,props.testID):null;
    const label=native?"":displayString(input ? (props.masked?"•".repeat(Array.from(value).length):value)||String(props.placeholder||"")
      : type===Text?flatten(props.children):"");
    let lines=[],tw=0;
    if(label) {
      const limit=s.numberOfLines;
      const cache=type===Text && label.length<=256 && (limit==null || typeof limit==="number");
      const prior=cache && textMetrics.get(label);
      if(prior && prior.size===size && prior.width===width && prior.limit===limit) {
        lines=prior.lines;
        tw=prior.tw;
      } else {
        lines=input&&!props.multiline?[label]:wrap(label,size,width,limit);
        tw=lines.length===1?measure(size,lines[0]):Math.max(0,...lines.map(line=>measure(size,line)));
        if(cache) {
          if(textMetrics.size>=1024)textMetrics.clear();
          textMetrics.set(label,{size,width,limit,lines,tw});
        }
      }
    }
    const lineHeight=s.lineHeight||size+4*density;
    // Preserve the original parent and node ids. Taffy creates the tracks,
    // including row gaps and partial final rows, without synthetic wrappers.
    const grid=Number.isInteger(s.gridColumns)&&s.gridColumns>=1&&s.gridColumns<=32?s.gridColumns:0;
    const axis=grid?-grid:s.flexDirection==="row"?1:s.flexDirection==="row-reverse"?2:0;
    const args=[parent,axis,align(s.alignItems),align(s.justifyContent),
      s.flex||s.flexGrow||0,s.gap||0,left,right,s.paddingTop??py,s.paddingBottom??py,
      sizeOf(s.width),sizeOf(s.height),tw,lineHeight*lines.length,
      s.marginStart??s.marginLeft??mx,s.marginEnd??s.marginRight??mx,s.marginTop??my,s.marginBottom??my,
      +s.minWidth||0,+s.minHeight||0,+s.maxWidth||0,+s.maxHeight||0,+(s.position==="absolute"),
      s.start??s.left??-32768,s.end??s.right??-32768,s.top??-32768,s.bottom??-32768,+(type==="Scroll"),+(s.flexWrap==="wrap")];
    return {id,type,parent,props,s,label,lines,size,lineHeight,left,right,args,value,identity,width,grid,available,editor};
  }
  function finishSelectors() {
    if(!nodes.structural||!nodes.batchedLayout)return;
    for(const n of nodes) {
      const e=n.element;
      if(!e||n.parent<0)continue;
      e.count=nodes[n.parent].childIndex;
      if(e.index===e.count)e.state|=64;
      if(e.count===1)e.state|=65536;
    }
    for(const n of nodes) {
      const e=n.element, p=nodes[n.parent];
      if(!(e?.sheet||e && /(last|only):/.test(e.classes)||p?.restyled))continue;
      const s=styleOf(n.props,e);
      if(p?.classInk!=null && s.color==null)s.color=p.classInk;
      if(n.type==="Overlay")Object.assign(s,{position:"absolute",top:0,bottom:0,left:0,right:0});
      Object.assign(n,measureStyle(n.type,n.props,n.parent,s,n.available,n.id));
      n.restyled=true;
      n.classInk=s.color;
      n.classOpacity=(p?.classOpacity??1)*Math.min(1,Math.max(0,s.opacity??1));
    }
  }
  function intersect(clip,box) {
    const a=clip[0],b=clip[1],c=clip[2],d=clip[3];
    const x=box[0],y=box[1],w=box[2],h=box[3];
    return [Math.max(a,x),Math.max(b,y),Math.max(0,Math.min(a+c,x+w)-Math.max(a,x)),Math.max(0,Math.min(b+d,y+h)-Math.max(b,y))];
  }
  const inside=([a,b,w,h],x,y)=>x>=a&&y>=b&&x<a+w&&y<b+h;
  function bounds([x,y,w,h]) {
    x/=density;y/=density;w/=density;h/=density;
    return {origin:{x,y},size:{width:w,height:h},x,y,width:w,height:h};
  }
  function paintSurface(n) {
    const [x,y,width,height]=n.box;
    if(n.type==="Canvas" || n.type==="Image") paintIcon(n);
    if(n.type==="WebSurface") n.props.paint(x,y,width,height);
    if(n.type==="Video" && globalThis.nativeVideo && !nativeVideo(n.props.frame,x,y,width,height,n.props.volume))
      n.props.onError?.();
    if(n.type==="Plot") globalThis.paintPlot?.(n,color,measure);
    if(n.props.__terminal)n.props.__terminal.paint(n,inputId===n.id);
  }
  // Layout ids match the native widget slots, including clipped descendants.
  // Plain controls carry paint data only. Custom drawing runs synchronously
  // inside the native widget's repaint callback in client coordinates.
  const surfaces=new Set(["Image","Video","WebSurface","Plot"]);
  const stateful=new Set(["SwitchButton","Checkbox","Slider","TreeItem"]);
  function submitWidget(n,paint) {
    const p=n.props,input=n.type==="Input";
    const press=p.onPress||p.desktop?.windowControl;
    const scroll=n.editor?.limit>0||n.max>0||p.onWheel||p.__terminal||n.type==="WebSurface";
    const flags=(n.liveSurface && paint?128:0)|(press?1:0)|(input?2:0)|(scroll?4:0)|
      (n.editor||p.__pty||p.dragValue!=null||(nodes.controls&&p.__control==="Slider"&&press)?8:0)|
      (p.onDrop?(nodes.controls?64:8):0)|
      (inputId===n.id?16:0)|(nodes.controls&&(p.__hover||n.tip)?32:0);
    let type=input?"EditLine":n.type===Text?"Label":p.__list||p.__extent?"List":
      n.type==="Scroll"?"Scroll":n.type==="Button"?"Button":
      n.type===View||n.type==="Overlay"?(press?"Button":"View"):"Canvas";
    if(paint && n.type==="Scroll") {
      paint.offset=n.offset||0;
      paint.max=n.max||0;
    }
    if(nodes.controls) {
      if(p.__control)type=p.__control;
      else if(p.__shader)type="Shader";
      else if(surfaces.has(n.type))type=n.type;
      else if(n.type===Text && n.lines.length>1)type="Text";
      else if(p.__cols>1)type="Grid";
      const meta=p.__meta || (p.__cols>1?{columns:p.__cols}:null);
      const text=displayString(input?(n.editor?"":n.value):p.__text??n.label);
      const b=n.box,c=n.paintClip||n.visible;
      if(nodes.direct)return directWidget(n.id,n.parent,type,b,c,flags,text,paint,meta);
      sendWidget([n.id,n.parent,type,b[0],b[1],b[2],b[3],c[0],c[1],c[2],c[3],flags,text,paint,meta]);
    } else nativeXwinNode(n.id,n.parent,type,...n.box,...(n.paintClip||n.visible),flags,displayString(input?(n.editor?"":n.value):n.label),paint);
  }
  // Keep the layout identity independent of the dense paint slot. Component
  // owners follow TSX keys. Within one component key primitives by their
  // logical parent and sibling slot, never by absolute preorder index.
  let nextLayoutKey=1,nextLayoutOwner=1;
  function layoutIdentity(parent,key) {
    if(current.layoutPass!==pass) {
      current.layoutPass=pass;
      current.layoutOwner??=nextLayoutOwner++;
      current.oldKeys=current.keys;
      current.keys=new Map();
      current.layoutIndex=0;
    }
    const pid=parent?.layoutKey||0;
    // Numeric paths are exact for uint32 parent IDs. Each parent has
    // at most 4096 slots. Separate component roots from direct children
    // and keep explicit keys in a distinct (string) namespace.
    let path;
    if(key==null) {
      path=pid*8192+(parent?.layoutOwner===current.layoutOwner
        ? (parent.childIndex||0) : 4096+current.layoutIndex++);
    } else {
      path=pid+":"+key;
      if(current.keys.has(path))return nextLayoutKey++; // Duplicate sibling key.
    }
    const id=current.oldKeys?.get(path)??nextLayoutKey++;
    current.keys.set(path,id);
    return id;
  }
  function sameRow(a,b) {
    if(a===b)return true;
    if(!a||!b||a.length!==b.length)return false;
    for(let k=0;k<a.length;k++)if(a[k]!==b[k])return false;
    return true;
  }
  function numericRow(row) {
    for(let i=0;i<row.length;i++)if(typeof row[i]!=="number")return false;
    return true;
  }
  function sameRows(a,b) {
    if(a.length!==b.length)return false;
    for(let i=0;i<a.length;i++)if(!sameRow(a[i],b[i]))return false;
    return true;
  }
  function sameInputs(a,b) {
    if(a.length!==b.length)return false;
    return a.length>64 && typeof globalThis.nativeLayoutSameRows==="function"
      ? nativeLayoutSameRows(a,b) : sameRows(a,b);
  }
  // Prior JS results can come from either geometry snapshot. Only diff
  // against the inputs the corresponding native pass actually consumed.
  function patchLayout(w,h,rows,pass,local) {
    const slots=tree.nativePasses??=[];
    const prior=slots[pass];
    const keys=nodes.layoutKeys??=nodes.map(n=>n.layoutKey);
    const count=rows.length;
    // A structural edit can move hundreds of slots. Let the host diff
    // retained row references without serializing them through JS loops.
    if((!local || local.length>64) && typeof globalThis.nativeLayoutDense==="function") {
      let base=prior;
      for(;;) {
        slots[pass]=null;
        const dense=nativeLayoutDense(w,h,pass,keys,rows,base);
        if(dense!==false) {
          slots[pass]={w,h,rows,keys,boxes:dense};
          return dense;
        }
        if(!base)throw Error("Layout resynchronization failed");
        base=null;
      }
    }
    const changed=local||[];
    let full=!prior;
    if(prior && !local) {
      for(let i=0;i<count;i++)
        if(keys[i]!==prior.keys[i] || !sameRow(rows[i],prior.rows[i]))changed.push(i);
      if(!changed.length && count===prior.rows.length && w===prior.w && h===prior.h)
        return prior.boxes;
    }
    for(;;) {
      const length=full?count:changed.length;
      // Large serializations avoid constructing a second full JS copy of
      // the style matrix. Small patches carry packed numeric fields.
      const packed=length<=64;
      const changes=packed?new Float64Array(length*31):[];
      for(let j=0;j<length;j++) {
        const i=full?j:changed[j], o=j*31;
        if(!packed){changes.push(i,keys[i],rows[i]);continue;}
        changes[o]=i;
        changes[o+1]=keys[i];
        changes.set(rows[i],o+2);
      }
      // A throw or a rejected update must never advance our baseline.
      slots[pass]=null;
      const result=nativeLayoutPatch(w,h,pass,count,full,changes);
      if(result===false) {
        if(full)throw Error("Layout resynchronization failed");
        full=true;
        continue;
      }
      const boxes=full?new Array(count):prior.boxes.slice(0,count);
      let confined=!!local && !full && !nodes.secondDelta;
      for(let j=0;j<result.length;j+=5) {
        const i=result[j];
        boxes[i]=[result[j+1],result[j+2],result[j+3],result[j+4]];
        // An external sibling may move. Reflow outside the edits is only
        // needed if the initial width of an external label changed.
        if(confined && !pass && nodes[i].label && prior.boxes[i][2]!==boxes[i][2] &&
            !inEdits(i))confined=false;
      }
      if(confined)nodes.localLayout=result;
      slots[pass]={w,h,rows,keys,boxes};
      return boxes;
    }
  }
  function inEdits(i) {
    for(const edit of nodes.edits)if(i>=edit.begin && i<edit.end)return true;
    return false;
  }
  function snapshot(old) {
    return old?.numeric && old.rows.length<=1024
      ? {rows:old.rows,boxes:old.boxes,pair:old.pair} : null;
  }
  // With identical initial inputs, only row 13 (wrapped text height) can
  // differ between two final passes. Check every changed height and the
  // number of changes, including heights which reverted to the initial one.
  function matchesHeights(initial,pair) {
    let count=0;
    for(const entry of nodes.wrapped) {
      const i=entry.id, height=entry.args[13];
      if(height===initial.rows[i][13])continue;
      if(height!==pair.rows[i][13])return false;
      count++;
    }
    return count===pair.count;
  }
  // Each desktop surface owns its previous layout and paint descriptions.
  // Preserve the initial measurement separately from the wrapped text pass.
  function layout(w,h,previous,pass) {
    if(!nodes.batchedLayout) {
      if(pass) {
        nativeCompute(0,0);
        for(const n of nodes)nativeAdd(...n.args);
      }
      nativeCompute(w,h);
      for(const n of nodes)n.raw=nativeBox(n.id);
      return;
    }
    const old=previous?.layout?.[pass];
    // Fixed spans preserve all Taffy inputs outside the replay. The second
    // pass also depends on the first pass widths used by text wrapping.
    nodes.localLayout=false;
    const stable=old && nodes.stableSpans && (!pass || nodes.initialHit || nodes.localWidths)
      && !(typeof globalThis.nativeLayoutSameRows==="function" && nodes.edits.some(e=>e.end-e.begin>64));
    const synced=tree.nativePasses?.[pass];
    let checked=null;
    if(!pass && !stable && old && nodes.length>64 &&
        typeof globalThis.nativeLayoutMatchNodes==="function") {
      const target=old.rows.length===nodes.length && old.numeric?old:old.alternate;
      if(target && target.rows.length===nodes.length) {
        checked=target;
        const keys=target===old && synced?.rows===target.rows?previous.layoutKeys:null;
        const match=nativeLayoutMatchNodes(nodes,target.rows,keys);
        if(match) {
          if(match===2)nodes.layoutKeys=keys;
          nodes.layout=[target===old?old:{...target,numeric:true,alternate:snapshot(old)}];
          nodes.initialBoxes=target.boxes;
          nodes.paired=target.pair;
          return;
        }
      }
    }
    if(pass && nodes.paired && matchesHeights(nodes.layout[0],nodes.paired)) {
      const {rows,boxes}=nodes.paired;
      nodes.layout[1]=old?.rows===rows?old:{rows,boxes,numeric:true,alternate:snapshot(old)};
      return;
    }
    let local=stable && synced && synced.rows===old.rows && synced.keys===previous.layoutKeys?[]:null;
    const narrow=pass && !stable && nodes.secondDelta;
    let rows, numeric;
    if(stable) {
      let hit=true, sameKeys=true;
      for(const {begin,end} of nodes.edits)
        for(let i=begin;i<end;i++) {
          const n=nodes[i];
          const same=sameRow(n.args,old.rows[i]);
          const keyOk=n.layoutKey===previous.layoutKeys?.[i];
          if(!keyOk)sameKeys=false;
          if(!same)hit=false;
          if(local && (!same || !keyOk))local.push(i);
        }
      if(sameKeys)nodes.layoutKeys=previous.layoutKeys;
      if(hit) {
        (nodes.layout??=[])[pass]=old;
        if(!pass)nodes.initialHit=true;
        for(const {begin,end} of nodes.edits)
          for(let i=begin;i<end;i++)nodes[i].raw=old.boxes[i];
        return;
      }
      rows=old.rows.slice();
      numeric=old.numeric;
      for(const {begin,end} of nodes.edits)
        for(let i=begin;i<end;i++){
          rows[i]=nodes[i].args;
          if(numeric && !numericRow(rows[i]))numeric=false;
        }
    } else if(narrow) {
      // Outside these slots the current and previous initial inputs
      // match, and neither frame modified text height in pass 1.
      const dirty=new Set(narrow);
      for(const entry of previous.wrapped)if(entry.taller)dirty.add(entry.id);
      for(const entry of nodes.wrapped)if(entry.taller)dirty.add(entry.id);
      rows=old.rows.slice();
      numeric=old.numeric;
      local=[];
      for(const i of dirty) {
        const row=nodes[i].args;
        if(synced.keys[i]===nodes.layoutKeys[i] && sameRow(row,old.rows[i]))continue;
        rows[i]=row;
        if(numeric && !numericRow(row))numeric=false;
        local.push(i);
      }
    } else {
      // Only wrapped rows can change between the two native passes.
      if(pass) {
        rows=nodes.layout[0].rows.slice();
        for(const entry of nodes.wrapped)rows[entry.n.id]=entry.args;
      } else {
        const count=nodes.length;
        rows=new Array(count);
        if(typeof globalThis.nativeLayoutPatch==="function") {
          const keys=nodes.layoutKeys=new Array(count);
          for(let i=0;i<count;i++) {
            const n=nodes[i];
            rows[i]=n.args;
            keys[i]=n.layoutKey;
          }
        } else for(let i=0;i<count;i++)rows[i]=nodes[i].args;
      }
    }
    // Segmented controls often alternate between two layouts. Reuse a
    // second immutable geometry snapshot only after exact comparison of
    // every Taffy input. Do not retain JSX, event handlers or parent frames.
    const hit=narrow?!local.length:!stable && old && checked!==old && sameInputs(rows,old.rows);
    const alt=old?.alternate;
    const boxes=hit?old.boxes:alt && checked!==alt && sameInputs(rows,alt.rows)?alt.boxes:
      typeof globalThis.nativeLayoutPatch==="function"?patchLayout(w,h,rows,pass,local):nativeLayout(w,h,rows);
    const alternate=hit?alt:snapshot(old);
    if(!stable && !narrow)numeric=hit?old.numeric:alt && boxes===alt.boxes || rows.length<=1024 &&
      (boxes.numeric??rows.every((r,i)=>old?.numeric && old.rows[i]===r || numericRow(r)));
    (nodes.layout??=[])[pass]=hit?old:{rows,boxes,alternate,numeric};
    if(pass && rows.length>64 && numeric && nodes.layout[0].numeric) {
      const initial=nodes.layout[0];
      let count=0;
      for(const entry of nodes.wrapped)
        if(initial.rows[entry.id][13]!==entry.args[13])count++;
      initial.pair={rows,boxes,count};
    }
    // A JS-only hit (including an alternate snapshot) does not advance
    // either native baseline. Propagate a diff only across synchronized
    // initial and wrapped scenes with the very same prior slot keys.
    if(!pass && boxes.inputSlots && old && old.rows.length===rows.length &&
        old.rows===synced?.rows && boxes===tree.nativePasses[0].boxes &&
        synced!==tree.nativePasses[0] && previous.layout[1] &&
        previous.layout[1].rows===tree.nativePasses[1]?.rows &&
        synced.keys===tree.nativePasses[1].keys)
      nodes.secondDelta=boxes.inputSlots;
    // Keep a full-frame cache hit eligible for sparse edits. Only publish
    // the old key vector if it still describes every current slot.
    if(!pass && hit && previous.layoutKeys) {
      if(sameRow(nodes.layoutKeys,previous.layoutKeys))nodes.layoutKeys=previous.layoutKeys;
    }
    if(boxes.numeric==null && numeric && typeof globalThis.nativeLayoutDense==="function")
      Object.defineProperty(boxes,"numeric",{value:true});
    if(nodes.localLayout) {
      if(!pass)nodes.localWidths=true;
      // Retained nodes already hold previous final geometry. On a
      // two-pass frame only pass 1 may replace it outside edited spans.
      if(pass || !previous.layout[1])
        for(let j=0;j<nodes.localLayout.length;j+=5){
          const i=nodes.localLayout[j];
          nodes[i].raw=boxes[i];
        }
      nodes.localLayout=null;
      for(const {begin,end} of nodes.edits)
        for(let i=begin;i<end;i++)nodes[i].raw=boxes[i];
    } else if(pass) {
      for(let i=0;i<nodes.length;i++)nodes[i].raw=boxes[i];
    } else nodes.initialBoxes=boxes;
  }
  // The low mask bits match the retained widget tuple indices. Compare
  // each candidate only once, including when just one paint run changed.
  const ALL_FIELDS=0x7ffe, PAINT_FIELD=1<<13, PACKED_RUNS=1<<15;
  function widgetChanges(a,b) {
    if(!b)return ALL_FIELDS;
    let mask=0;
    // Constant array indices avoid the QuickJS loop and variable shifts
    // on every candidate, including the many unchanged slots.
    if(a[1]!==b[1])mask|=2;
    if(a[2]!==b[2])mask|=4;
    if(a[3]!==b[3])mask|=8;
    if(a[4]!==b[4])mask|=16;
    if(a[5]!==b[5])mask|=32;
    if(a[6]!==b[6])mask|=64;
    if(a[7]!==b[7])mask|=128;
    if(a[8]!==b[8])mask|=256;
    if(a[9]!==b[9])mask|=512;
    if(a[10]!==b[10])mask|=1024;
    if(a[11]!==b[11])mask|=2048;
    if(a[12]!==b[12])mask|=4096;
    return paintChanges(mask,a[13],b[13],a[14],b[14]);
  }
  function paintChanges(mask,p,q,m,old) {
    if(p!==q && (!p||!q||
       ((mask&4096) && p.lines[0]?.[4]!==q.lines[0]?.[4]) ||
       p.offset!==q.offset||p.max!==q.max||
       (p.icon!==q.icon && !sameRow(p.icon,q.icon)) ||
       ((p.lines.length || q.lines.length) && !sameRows(p.lines,q.lines)) ||
       ((p.rects.length || q.rects.length) && !sameRows(p.rects,q.rects))))mask|=PAINT_FIELD;
    if(m===old)return mask;
    if(!m||!old)return mask|1<<14;
    for(const key in m)if(m[key]!==old[key])return mask|1<<14;
    for(const key in old)if(!(key in m))return mask|1<<14;
    return mask;
  }

  // Synchronous scratch space shared by desktop surfaces. Never retain
  // a callback or JS reference here across submissions. Every command
  // carries an absolute slot and a mask followed by selected int32s.
  // The reference stream holds kind, text, paint, meta and line strings
  // in that order when present. This avoids transcoding text in JS.
  let words, masks;
  const references=[];
  function prepareMasks(length) {
    if(!masks || masks.length<length)masks=new Uint16Array(Math.max(length,128));
    return masks;
  }
  // A surface keeps only the latest box, clip and immutable paint references.
  // The write cursor advances during painting, so flush needs no candidate
  // scan, mask array, or second walk over the changed slots.
  let directFrames=0,directRows=0,snapshots=0;
  globalThis.nshDirectStats=()=>({frames:directFrames,rows:directRows,snapshots});
  function snapshotWidgets(all=false) {
    snapshots++;
    const {slots,ids}=this;
    const rows=new Array(all?slots.length:this.length);
    for(let i=0;i<rows.length;i++) {
      const id=all?i:ids[i],r=slots[id];
      rows[i]=[id,r.parent,r.type,...r.box,...r.clip,r.flags,r.text,r.paint,r.meta];
    }
    return rows;
  }
  function abortCommands() {
    // An interrupted tick may have changed a clip before submission.
    // Drop the baseline so the next render reconstructs the complete frame.
    references.length=0;
    nodes.direct=false;
    nodes.items=null;
    nodes.batch=null;
  }
  function startCommands(batch) {
    batch.pos=4;
    batch.refs=0;
    batch.count=0;
    batch.stable=true;
    if(!words)words=new Int32Array(1024);
  }
  function appendCommand(batch,id,mask,parent,type,box,clip,flags,text,spec,meta) {
    let data=words,pos=batch.pos,refs=batch.refs;
    const table=references,count=++batch.count;
    if(batch.packet)batch.packet.ids[count-1]=id;
    const paint=(mask&PAINT_FIELD) && spec;
    const rects=paint && paint.rects,lines=paint && paint.lines;
    // A single changed line accounts for most updates while sorting
    // tables. Emit that exact command directly if there is room.
    if(mask===0x3000 && paint && lines.length===1 && !rects.length &&
       pos+8<=data.length && refs<49152) {
      const line=lines[0];
      data[pos++]=id;data[pos++]=0xb000;
      data[pos++]=0;data[pos++]=1;
      data[pos++]=line[0];data[pos++]=line[1];
      data[pos++]=line[2];data[pos++]=line[3];
      table[refs++]=text;table[refs++]=paint;table[refs++]=line[4];
      batch.pos=pos;batch.refs=refs;return;
    }
    let reserve=pos+12;
    if(paint) {
      const nr=rects.length,nl=lines.length;
      // Reserve the base command for all remaining slots. Oversized
      // charts still submit bounds and references through the same ABI.
      const left=4096-count,limit=reserve+2+nr*30+nl*4;
      if(nr+nl<=256 && limit+left*12<=262144 && refs+nl+(left+1)*4<=65536) {
        mask|=PACKED_RUNS;
        reserve=limit;
      }
    }
    if(reserve>data.length) {
      let size=data.length;
      while(size<reserve)size*=2;
      words=new Int32Array(size);
      words.set(data);
      data=words;
    }
    data[pos++]=id;
    data[pos++]=mask;
    if(mask&2)data[pos++]=parent;
    if(mask&4)table[refs++]=type;
    if(mask&0xff8) {
      if(mask&8)data[pos++]=box[0];
      if(mask&16)data[pos++]=box[1];
      if(mask&32)data[pos++]=box[2];
      if(mask&64)data[pos++]=box[3];
      if(mask&128)data[pos++]=clip[0];
      if(mask&256)data[pos++]=clip[1];
      if(mask&512)data[pos++]=clip[2];
      if(mask&1024)data[pos++]=clip[3];
      if(mask&2048)data[pos++]=flags;
    }
    if(mask&4096)table[refs++]=text;
    if(mask&PAINT_FIELD)table[refs++]=spec;
    if(mask&16384)table[refs++]=meta;
    if(mask&PACKED_RUNS) {
      data[pos++]=rects.length;
      data[pos++]=lines.length;
      for(let j=0;j<rects.length;j++) {
        const run=rects[j];
        data[pos++]=run.length;
        data[pos++]=run[0];data[pos++]=run[1];
        data[pos++]=run[2];data[pos++]=run[3];
        data[pos++]=run[4];data[pos++]=run[5];
        for(let k=6;k<run.length;k++)data[pos++]=run[k];
      }
      for(let j=0;j<lines.length;j++) {
        const line=lines[j];
        data[pos++]=line[0];data[pos++]=line[1];
        data[pos++]=line[2];data[pos++]=line[3];
        table[refs++]=line[4];
      }
    }
    batch.pos=pos;batch.refs=refs;
  }
  function sealCommands(batch,rows) {
    words[0]=0x4e534801;
    words[1]=batch.pos;
    words[2]=batch.count;
    words[3]=batch.refs;
    rows.cmd=words.buffer;
    rows.refs=references;
  }
  // A P8 observer expects tuple arrays in addition to the wire payload.
  // New hosts take the direct path below, materializing tuples only on demand.
  function encodeWidgets(rows,changes) {
    if(rows.length>4096)return false;
    const batch={},box=[],clip=[];
    startCommands(batch);
    for(let i=0;i<rows.length;i++) {
      const r=rows[i];
      for(let k=0;k<4;k++){box[k]=r[k+3];clip[k]=r[k+7];}
      appendCommand(batch,r[0],changes?changes[i]:ALL_FIELDS,r[1],r[2],
        box,clip,r[11],r[12],r[13],r[14]);
    }
    sealCommands(batch,rows);
    return true;
  }
  function directWidget(id,parent,type,box,clip,flags,text,paint,meta) {
    const batch=nodes.batch,prior=batch.prior,slot=prior?.items[id];
    let mask=ALL_FIELDS;
    if(slot) {
      const b=slot.box,c=slot.clip;
      mask=0;
      if(parent!==slot.parent)mask|=2;
      if(type!==slot.type)mask|=4;
      if(box[0]!==b[0])mask|=8;
      if(box[1]!==b[1])mask|=16;
      if(box[2]!==b[2])mask|=32;
      if(box[3]!==b[3])mask|=64;
      if(clip[0]!==c[0])mask|=128;
      if(clip[1]!==c[1])mask|=256;
      if(clip[2]!==c[2])mask|=512;
      if(clip[3]!==c[3])mask|=1024;
      if(flags!==slot.flags)mask|=2048;
      if(text!==slot.text)mask|=4096;
      mask=paintChanges(mask,paint,slot.paint,meta,slot.meta);
    }
    const changed=mask || (flags&128) || prior?.touched?.has(id);
    if(changed) {
      if(!slot || (mask&6) || ((flags^slot.flags)&16) ||
         type==="Tree" || type==="TreeItem" || type==="Menu" || type==="MenuItem")batch.stable=false;
      appendCommand(batch,id,mask,parent,type,box,clip,flags,text,paint,meta);
    }
    if(!mask && !nodes[id]?.clock) {
      nodes.items.push(slot);
      return;
    }
    // replayOwner has already assigned every retained node its new ID.
    // Keep an old slot intact only if a later sibling can still borrow it.
    // A replacement at the same ID (e.g. a sorted cell) reuses storage.
    if(slot && (!batch.replay || !(prior[id]?.id>id))) {
      if(mask&2)slot.parent=parent;
      if(mask&4)slot.type=type;
      if(mask&0x78)slot.box=box;
      if(mask&0x780)slot.clip=clip;
      if(mask&2048)slot.flags=flags;
      if(mask&4096)slot.text=text;
      if((mask&PAINT_FIELD) || nodes[id]?.clock)slot.paint=paint;
      if(mask&16384)slot.meta=meta;
      nodes.items.push(slot);
    } else nodes.items.push({parent,type,box,clip,flags,text,paint,meta});
  }
  function sendCommands(w,h,full,clock=false) {
    const batch=nodes.batch,rows=batch.packet;
    rows.length=batch.count;
    rows.slots=nodes.items;
    sealCommands(batch,rows);
    try {
      const ok=full?(nodes.liveSurfaces?nativeXwinBatch(w,h,rows,null,paintLiveSurface):
        nativeXwinBatch(w,h,rows,null)):clock?nativeXwinBatch(w,h,rows,[],nodes.items.length,true,true):
        nodes.liveSurfaces?nativeXwinBatch(w,h,rows,[],nodes.items.length,batch.stable,paintLiveSurface):
        nativeXwinBatch(w,h,rows,[],nodes.items.length,batch.stable);
      if(ok){directFrames++;directRows+=batch.count;}
      return ok;
    } finally {
      references.length=0;
      rows.refs=rows.cmd=null;
    }
  }
  function resyncCommands(w,h) {
    const batch=nodes.batch;
    startCommands(batch);
    for(let i=0;i<nodes.items.length;i++) {
      const r=nodes.items[i];
      appendCommand(batch,i,ALL_FIELDS,r.parent,r.type,r.box,r.clip,r.flags,r.text,r.paint,r.meta);
    }
    if(!sendCommands(w,h,true))throw Error("Unable to submit widget frame");
  }
  function submitBatch(w,h,rows,changes,stable,clock=false) {
    const binary=globalThis.nativeXwinCommands===1;
    try {
      if(binary)encodeWidgets(rows,changes);
      // Keep the observer ABI. Command-aware hosts consume only cmd and
      // refs, older hosts can still consume the original tuple array.
      if(!changes)return nodes.liveSurfaces?nativeXwinBatch(w,h,rows,null,paintLiveSurface):
        nativeXwinBatch(w,h,rows,null);
      if(clock)return nativeXwinBatch(w,h,rows,[],nodes.items.length,true,true);
      return nodes.liveSurfaces?nativeXwinBatch(w,h,rows,[],nodes.items.length,stable,paintLiveSurface):
        nativeXwinBatch(w,h,rows,[],nodes.items.length,stable);
    } finally {
      if(binary) {
        references.length=0;
        delete rows.cmd;
        delete rows.refs;
      }
    }
  }
  function sendWidget(row) {
    if(!nodes.items)return nativeXwinNode(...row);
    // Cached spans append their old rows directly. Only rebuilt slots
    // need a potentially expensive comparison of paint runs.
    (nodes.candidates??=[]).push(nodes.items.length);
    nodes.items.push(row);
  }
  function flushWidgets(w,h,previous) {
    const items=nodes.items;
    if(nodes.direct) {
      const batch=nodes.batch,prior=batch.prior;
      batch.prior=null;
      if(prior && items.length!==prior.items.length)batch.stable=false;
      if(!sendCommands(w,h,!prior)) {
        if(!prior)throw Error("Unable to submit widget frame");
        resyncCommands(w,h);
      }
      return;
    }
    if(previous?.items && !previous.direct) {
      const touched=previous.touched, rows=[];
      let stable=items.length===previous.items.length;
      const changes=prepareMasks(items.length);
      function change(id,row,old,mask) {
        changes[rows.length]=mask;
        rows.push(row);
        if(stable && (row[1]!==old[1] || row[2]!==old[2] || ((row[11]^old[11])&16) ||
            row[2]==="Tree" || row[2]==="TreeItem" || row[2]==="Menu" || row[2]==="MenuItem"))stable=false;
      }
      const candidates=nodes.candidates,prior=previous.items;
      for(let i=0,n=candidates?.length||0;i<n;i++) {
        const id=candidates[i],row=items[id],old=prior[id];
        if(touched?.has(id))continue;
        const mask=row===old?0:widgetChanges(row,old);
        if(mask || (row[11]&128))change(id,row,old,mask);
        else if(!nodes[id]?.clock)items[id]=old;
      }
      // The native widget may have changed even if TSX refused the edit.
      if(touched)for(const id of touched)
        if(id<items.length)change(id,items[id],previous.items[id],widgetChanges(items[id],previous.items[id]));
      if(globalThis.nativeXwinSparse===1) {
        if(submitBatch(w,h,rows,changes,stable))return;
      } else {
        const diff=new Array(items.length).fill(null);
        for(const row of rows)diff[row[0]]=row;
        if(nativeXwinBatch(w,h,diff,[]))return;
      }
    }
    // First frame, resize, returning from a custom surface or cache loss.
    const accepted=submitBatch(w,h,items,null);
    if(!accepted)throw Error("Unable to submit widget frame");
  }
  function widgetEvent(kind,x,y,value) {
    const id=nativeXwinEvent(kind,x,y,value);
    if(id>=0 && nodes.items && (kind==="key" || kind==="scroll" ||
        stateful.has(nodes[id]?.props.__control))) (nodes.touched??=new Set()).add(id);
    return id;
  }
  // The host borrows this function for one batch only. It never keeps
  // a closure in a retained row. Local post-effects run after composition.
  function paintLiveSurface(id) {
    const n=nodes[id],shader=n.props.__shader;
    if(!shader)paintSurface(n);
    else if(shader.kind==="Shader")shader.pass(n.box,Math.min(256,n.s.borderRadius||0));
  }
  function requiresImmediate(n) {
    return n.props.__shader||n.props.__terminal||n.type==="WebSurface"||
      n.type==="Video"||n.type==="Plot";
  }
  function selectRegions(w,h) {
    if(!nodes?.batchedLayout || nodes.invalid || nodes.width!==w || nodes.height!==h ||
        nodes.transitioning || tree.styleActive || tree.styleHover)return null;
    const chosen=new Set(), pending=new Set(tree.dirty);
    // Tree-level dependencies arise from post-layout and paint callbacks.
    if(pending.delete(tree))nodes.geometryDirty=true;
    for(const p of nodes.portals||[]) {
      if(!p.source)return null;
      pending.add(p.source);
    }
    const seen=new Set();
    function includeReaders(state) {
      if(seen.has(state))return;
      seen.add(state);
      for(const c of state.components)if(c.surface===tree)pending.add(c);
      for(const sub of state.readers)if(sub.readers)includeReaders(sub);
    }
    for(let o of pending) {
      while(o && !o.region)o=o.parent;
      if(!o || o.frame!==frame)return null;
      if(chosen.has(o))continue;
      if(o.region.parent<0)return null;
      chosen.add(o);
      for(const state of tree.exports || []) {
        let parent=state.owner;
        while(parent && parent!==o)parent=parent.parent;
        if(parent)includeReaders(state);
      }
    }
    // Rejected controlled edits still need a native value correction. No
    // changed signal means we can submit the retained row via touched.
    if(!chosen.size && !nodes.scrollOnly && !nodes.quiet && !nodes.geometryDirty && !(nodes.controlEdit && nodes.touched?.size))return null;
    const roots=[];
    for(const o of chosen) {
      let p=o.parent;
      while(p && !chosen.has(p))p=p.parent;
      if(!p)roots.push(o);
    }
    // Replaying any trigger can create a new popup. Process the tail last.
    if(nodes.overlay && !chosen.has(nodes.overlay))roots.push(nodes.overlay);
    return roots.sort((a,b)=>a.region.begin-b.region.begin);
  }
  // Rebuild disjoint regions in document order. Keep references and hook
  // state outside them. Apply index changes only after all regions validate.
  function shiftRegions(o,owners,shifted) {
    if(owners.includes(o))return;
    if(o.span)o.span=o.span.map(shifted);
    const r=o.region;
    if(r){r.begin=shifted(r.begin);r.end=shifted(r.end);r.parent=shifted(r.parent);}
    for(const c of o.children.values())shiftRegions(c,owners,shifted);
  }
  function replayOwner(owners,old) {
    nodes.xwin=nodes.batchedLayout=true;
    nodes["hover:"]=old["hover:"];
    nodes["active:"]=old["active:"];
    nodes.touchScroll=old.touchScroll;
    nodes.hasDialog=old.hasDialog;
    nodes.virtualized=old.virtualized;
    nodes.overlay=old.overlay;nodes.portals=popups;
    const edits=[];
    let pos=0;
    const retain=end=>{
      while(pos<end)nodes.push(old[pos++]);
    };
    const expire=o=>{for(const c of o.children.values()){c.frame=0;expire(c);}};
    for(const owner of owners) {
      const r=owner.region;
      const layer=owner===old.overlay;
      if(layer && r.begin===r.end && !popups.length && !untracked(()=>globalThis.baseAlert?.()))continue;
      if(r.begin<pos || r.end>old.length)return false;
      retain(r.begin);
      const host=old[r.parent], count=host?.childIndex,last=host?.lastChild;
      if(host){host.childIndex=r.index;host.lastChild=r.last;}
      else if(r.end!==old.length)return false;
      scrollIndex=r.scroll;
      current=owner;slots=owner.slots;cursor=0;
      owner.position=owner.cleanIndex=owner.initIndex=0;
      detach(owner);
      expire(owner);
      const begin=nodes.length,parent=host?.id??-1;
      // The parent is always retained, but an earlier sibling may have
      // changed length and moved it to another index.
      const parentId=parent<0?-1:edits.length?nodes.indexOf(host):parent;
      if(host && parentId<0)return false;
      const portals=popups.length;
      if(r.raw)visit(r.type(),parentId,r.available);
      else visit(r.type(r.props),parentId,r.available);
      for(let i=portals;i<popups.length;i++)popups[i].source??=owner;
      current=tree;slots=tree.slots;
      if(layer){
        r.count=host.childIndex-r.index;
        r.scrollEnd=scrollIndex;
      } else if((host && (host.childIndex!==r.index+r.count || host.lastChild?.peers ||
          host.lastChild?.group || host.lastChild?.sheet)) || begin===nodes.length ||
          scrollIndex!==r.scrollEnd || nodes.structural)return false;
      if(host&&!layer){host.childIndex=count;host.lastChild=r.index+r.count===count?host.lastChild:last;}
      edits.push({owner,begin,end:nodes.length,parentId,to:r.end,delta:nodes.length-begin-(r.end-r.begin)});
      pos=r.end;
    }
    retain(old.length);
    // A structural edit changes only slots at and after its old end.
    // Avoid rewalking the entire tree for focus, and avoid re-scanning the
    // edit list for every retained node's parent.
    const moves=edits.filter(e=>e.delta && e.owner!==old.overlay);
    const first=moves[0]?.to??Infinity;
    function shifted(id) {
      let result=id;
      for(let j=0;j<moves.length && id>=moves[j].to;j++)result+=moves[j].delta;
      return result;
    }
    if(moves.length) {
      if(inputId>=first) {
        const input=previousInputs.get(inputId), dest=shifted(inputId);
        if(input && nodes[dest]===input) {
          previousInputs.set(dest,input);
          inputId=dest;
        }
      }
      shiftRegions(tree,owners,shifted);
      if(old.overlay && !edits.some(e=>e.owner===old.overlay))old.overlay.region.begin=old.overlay.region.end=nodes.length;
    }
    for(const e of edits) {
      Object.assign(e.owner.region,{begin:e.begin,end:e.end,parent:e.parentId});
      if(e.owner.intervals)e.owner.span=[e.begin,e.end];
    }
    let next=0;
    for(let i=0;i<nodes.length;i++) {
      if(i===edits[next]?.begin){i=edits[next++].end-1;continue;}
      const n=nodes[i];
      // Parents precede children and a retained row cannot have a
      // rebuilt ancestor. Its old parent object already owns the new slot.
      if(n.id!==i)n.id=i;
      if(n.parent>=first)n.parent=old[n.parent].id;
      if(n.type==="Scroll")n.max=0;
      n.paintClip=null;
      if(n.lines0){n.lines=n.lines0;n.args=n.args0;n.lines0=n.args0=null;}
      // Only a transformed row had these layout inputs changed by paint.
      if(n.scale!==1 || n.s.scale!=null) {
        n.size=n.fontSize0;
        n.lineHeight=n.lineHeight0;
        n.left=n.args[6];
      }
      if(n.args[0]!==n.parent){ n.args=n.args.slice(); n.args[0]=n.parent; }
    }
    nodes.structural=old.structural;
    if(!old.geometryDirty && !old.portals?.length && !popups.length && !edits.some(e=>e.owner===old.overlay))
      nodes.edits=edits;
    nodes.regionOwner=owners[0]||true;
    return true;
  }
  function addRect(paint,x,y,w,h,r,c) {
    if(paint)paint.rects.push([x,y,w,h,r,c]);
    else nativeRect(x,y,w,h,r,c);
  }
  // Submit each grid row as a retained record. A changed cursor or short
  // echo need not recompose the rest of the terminal. Anchor every glyph to
  // its cell even when a fallback face has a different natural advance.
  function paintGridRow(n,paint,tint) {
    const {runs,cell,theme,cursor}=n.props.__ptyRow;
    const [x,y,,height]=n.box, dx=cell*density, top=y+Math.max(0,(height-n.size)>>1);
    const line=(cx,ink,glyph)=>{
      if(paint)paint.lines.push([cx,top,n.size,ink,glyph]);
      else nativeText(cx,top,n.size,ink,glyph);
    };
    for(const [,start,count,text,fg,bg,flags] of runs) {
      const left=x+Math.round(start*dx),width=Math.round(count*dx);
      let ink=tint(fg||theme.terminal_fg,0xffffffff),paper=tint(bg||theme.terminal_bg,0xff000000);
      if(flags&4)[ink,paper]=[paper,ink];
      if(flags&8) {
        ink=tint(theme.selection_ink??theme.on_accent,ink);
        paper=tint(theme.selection,paper);
      }
      if(bg||(flags&12))addRect(paint,left,y,width,height,0,paper);
      if(flags&2)addRect(paint,left,y+height-2*density,width,density,0,ink);
      let at=0;
      for(const c of text) {
        const cp=c.codePointAt(0);
        const combining=(cp>=0x300&&cp<=0x36f)||(cp>=0x1ab0&&cp<=0x1aff)||
          (cp>=0x20d0&&cp<=0x20ff)||(cp>=0xfe00&&cp<=0xfe0f);
        const span=flags&16?2:1;
        if(combining){
          if(at&&cp<0xfe00)line(left+Math.round((at-span/2)*dx),ink,c);
          continue;
        }
        if(at>=count)break;
        if(c!==" ") {
          const cx=left+Math.round((at+span/2)*dx);
          const glyph=cp>65535?"□":c;
          line(cx,ink,glyph);
          if((flags&1)||theme.font)line(cx+1,ink,glyph);
        }
        at+=span;
      }
    }
    if(cursor>=0)addRect(paint,x+Math.round(cursor*dx),y,2*density,height,0,tint(theme.cursor,0xffffffff));
  }
  function makeRenderer(start,widgetApp) {
    return (w,h,owner)=>{
      viewHeight=h;
      viewport(w,h);
      cursor=start;
      previousInputs=nodes?.inputs||new Map();
      const previous=nodes?.width===w && nodes.height===h?nodes:null;
      nodes=[];
      nodes.gallery=widgetApp;
      nodes.now=Date.now();
      nodes.revision=revision;
      nodes.width=w;
      nodes.height=h;
      scrollIndex=0;
      globalThis.popups=[];
      globalThis.popupWidth=w;
      globalThis.popupHeight=h;
      if(widgetApp || modules["nsh/desktop"]?.currentWindow?.()?.options?.renderer==="nsh-xwin") nodes.xwin=true;
      if(!owner)visit(root,-1,w);
      else if(!replayOwner(owner,previous)) {
        owner=null;
        restartFrame();detach(tree);
        nodes.length=0;nodes.regionOwner=null;
        nodes.structural=false;
        current=tree;tree.position=0;
        scrollIndex=0;globalThis.popups=[];cursor=start;
        visit(root,-1,w);
      }
      finishSelectors();
      // Inserting a list row before a focused input changes its layout id.
      // Restore focus only when a single field matches the prior identity.
      const old=previousInputs.get(inputId);
      if(old && nodes[inputId]?.identity!==old.identity){
        const matches=nodes.filter(n=>n.type===old.type && n.identity===old.identity);
        // A compact toolbar or a hidden title moves the editor to another
        // paint slot. Preserve its pending IME replies and selection only
        // on resize, for a uniquely identified, unchanged controlled field.
        if(!previous && matches.length===1 && previousInputs.size===1 &&
           old.type==="Input" && old.props.testID && old.props.value!=null &&
           old.value===matches[0].value && old.props.masked===matches[0].props.masked &&
           tree.editorKey===inputId+":"+old.identity)
        {
          tree.editorKey=matches[0].id+":"+old.identity;
          if(matches[0].editor && old.editor)matches[0].editor=old.editor;
        }
        inputId=matches.length===1?matches[0].id:-1;
      }
      // A PTY always owns keyboard input, including after a tab or a
      // touch command. The per-tab testID still revokes stale IME replies.
      if(inputId<0 && globalThis.nativePty)inputId=nodes.find(n=>n.props.__pty)?.id??-1;
      // Dialog capture is opt-in. Ordinary overlays (including tooltips)
      // and virtual lists must not incur a focus scan on every frame.
      if(nodes.hasDialog)nodes.dialog=nodes.findLast(n=>n.props.__dialog);
      if(nodes.dialog && !previous?.dialog) {
        focusInput(null);
        stopCoast();
        armed.clear();
        if(drag)cancelDrag();
      }
      previousInputs=null;
      nodes.stableSpans=!!(nodes.edits && !nodes.structural && nodes.length===previous?.length &&
        nodes.edits.every(e=>!e.delta));
      layout(w,h,previous,0);
      const frame=[0,0,w,h],labels=globalThis.nativeLog?[]:null;
      // Reflow measured text against the widths assigned by flexbox.
      // Only layout is replayed. No JS components or effects run twice.
      let changed=false;
      const wrapNode=(n,room)=>{
        const initial=n.args,lines0=n.lines;
        const prev=n.reflow || previous?.[n.id]?.reflow;
        const limit=n.s.numberOfLines;
        const lines=prev && prev.room===room && prev.label===n.label && prev.size===n.size &&
          prev.limit===limit ? prev.lines : wrap(n.label,n.size,room,limit);
        n.lines0=lines0;
        n.args0=initial;
        n.lines=lines;
        const taller=lines.length!==lines0.length;
        if(taller) {
          changed=true;
          if(nodes.batchedLayout)n.args=initial.slice();
          n.args[13]=lines.length*n.lineHeight;
        }
        if(nodes.batchedLayout) {
          n.reflow={room,label:n.label,size:n.size,limit,lines};
          (nodes.wrapped??=[]).push({n,id:n.id,lines,args:n.args,taller});
        }
      };
      const measureWrap=n=>{
        if(!n.label || (n.type!==Text && !(n.type==="Input" && n.props.multiline)))return;
        const room=n.raw[2]-n.left-n.right;
        if(room>0 && (n.lines.length!==1 || n.args[12]>room || n.lines[0]!==n.label))
          wrapNode(n,room);
      };
      if(nodes.initialHit || nodes.localWidths) {
        for(const entry of previous.wrapped||[]) {
          const {n,lines,args,taller}=entry;
          if(nodes[n.id]!==n)continue;
          n.lines0=n.lines;n.args0=n.args;
          n.lines=lines;n.args=args;
          (nodes.wrapped??=[]).push(entry);
          if(taller)changed=true;
        }
        for(const {begin,end} of nodes.edits)
          for(let i=begin;i<end;i++)measureWrap(nodes[i]);
        if(previous.layout[1] && !changed) {
          const boxes=nodes.layout[0].boxes;
          for(let i=0;i<nodes.length;i++)nodes[i].raw=boxes[i];
        }
      } else if(nodes.initialBoxes) {
        // Fuse width checks with geometry delivery. Once a second pass is
        // inevitable, only labels need to see the initial geometry.
        const boxes=nodes.initialBoxes, paired=nodes.paired?.boxes;
        for(let i=0;i<nodes.length;i++) {
          const n=nodes[i];
          if(paired)n.raw=paired[i];
          else if(!changed)n.raw=boxes[i];
          if(n.label && (n.type===Text || n.type==="Input" && n.props.multiline)) {
            const room=boxes[i][2]-n.left-n.right;
            if(room>0 && (n.lines.length!==1 || n.args[12]>room || n.lines[0]!==n.label))
              wrapNode(n,room);
          }
        }
        if(paired && !changed)
          for(let i=0;i<nodes.length;i++)nodes[i].raw=boxes[i];
      } else for(const n of nodes)measureWrap(n);
      if(changed)layout(w,h,previous,1);
      // Capture input IDs before any later replay moves retained nodes.
      const inputs=nodes.inputs=new Map();
      const scrolls=[],effects=[];
      let immediate=false, live=false;
      const mixed=globalThis.nativeXwinSurfaces===1 && globalThis.nativeXwinSparse===1;
      for(let i=0;i<nodes.length;i++) {
        const n=nodes[i];
        if(n.type==="Input" || n.props.focusable)inputs.set(n.id,n);
        if(n.type==="Scroll")scrolls.push(n);
        if(requiresImmediate(n)) {
          if(n.props.__shader && n.props.__shader.kind!=="Shader")effects.push(n);
          // A screen pass reads and transforms every pixel. A local
          // surface only requires a fresh composite within its own clip.
          if(!mixed || n.props.__shader?.kind==="ScreenEffect")immediate=true;
          else live=n.liveSurface=true;
        }
        const p=nodes[n.parent], b=n.raw;
        if(p?.type==="Scroll") p.max=Math.max(p.max||0,b[1]+b[3]-p.raw[1]-p.raw[3]);
        if(n.props.onLayout)n.props.onLayout({bounds:bounds([b[0]-(p?.raw[0]||0),b[1]-(p?.raw[1]||0),b[2],b[3]])});
      }
      if(nodes.xwin) {
        nodes.controls=typeof globalThis.nativeXwinValue==="function";
        if(nodes.controls && typeof globalThis.nativeXwinBatch==="function" &&
           globalThis.__nshTestRenderer!=="full" && !immediate) {
          nodes.items=[];
          nodes.liveSurfaces=live;
        }
        else nativeXwinBegin(w,h);
      }
      // A retained node owns its paint tuple only while geometry and the
      // entire inherited transform/clip path are unchanged. A shifted slot
      // must be emitted even when its apparent pixels are identical.
      const direct=nodes.direct=!!nodes.items && globalThis.nativeXwinDirect===1 &&
        globalThis.nativeXwinCommands===1 && globalThis.nativeXwinSparse===1;
      const reuse=nodes.items && previous?.items && direct===previous.direct &&
        nodes.regionOwner && !previous.geometryDirty && !nodes.structural;
      if(direct) {
        const batch=nodes.batch=previous?.batch||{packet:Object.assign([],{direct:true,ids:[],snapshot:snapshotWidgets})};
        batch.prior=previous?.direct?previous:null;
        batch.replay=reuse;
        startCommands(batch);
      }
      for(let i=0;i<nodes.length;i++) {
        const n=nodes[i],p=nodes[n.parent];
        // Replay can move a retained sibling to another dense slot.
        // Look it up by its previous slot and verify the parent identity
        // before borrowing paint. Native IDs must still be rebound.
        const oldSlot=n.paintSlot;
        if(oldSlot!==i)n.paintSlot=i;
        const cached=reuse && previous[oldSlot]===n && previous.items[oldSlot];
        const parent=cached && (direct?cached.parent:cached[1]);
        const stable=cached && (p?p.childrenStable && previous[parent]===p:parent===-1) &&
          n.cacheable && !n.clock && !n.motion && sameRow(n.paintedRaw,n.raw) &&
          (n.type!==Text || sameRow(n.paintedLines,n.lines)) &&
          ((direct?cached.flags:cached[11])&16)===(inputId===n.id?16:0) && !p?.viewable;
        n.childrenStable=!!stable;
        if(stable && n.type!=="Scroll") {
          n.paintClip=n.savedClip;
          if(direct) {
            let paint=cached.paint;
            if(n.type==="Canvas" && n.props.cachePaint!==true && paint) {
              let icon;
              paintIcon(n,(...args)=>{icon=args;});
              if(!sameRow(icon,paint.icon))paint={...paint,icon};
            }
            if(oldSlot!==i || parent!==n.parent || paint!==cached.paint || previous.touched?.has(i))
              directWidget(i,n.parent,cached.type,cached.box,cached.clip,cached.flags,cached.text,paint,cached.meta);
            else nodes.items.push(cached);
            if(labels && n.summary)labels.push(n.summary);
            continue;
          }
          let updated;
          if(oldSlot!==n.id || cached[1]!==n.parent) {
            updated=cached.slice();
            updated[0]=n.id;
            updated[1]=n.parent;
          }
          if(n.type==="Canvas" && n.props.cachePaint!==true && cached[13]) {
            let icon;
            paintIcon(n,(...args)=>{icon=args;});
            if(!sameRow(icon,cached[13].icon)) {
              (updated??=cached.slice())[13]={...cached[13],icon};
            }
          }
          if(updated)sendWidget(updated);
          else nodes.items.push(cached);
          if(labels && n.summary)labels.push(n.summary);
          continue;
        }
        // A translated container still evaluates its transform each frame.
        // Its children inherit the resolved box and clip, not the signal.
        const translated=cached && n.type===View && n.s.translate && !n.s.duration &&
          !n.liveSurface && !n.motion && !n.clock && !n.s.scale && !n.tip && !n.props.__tip &&
          !n.animatedInk && n.motionOpacity==null && n.scale===1 && n.props.cachePaint!==false &&
          (!p || p.childrenStable && previous[parent]===p) && sameRow(n.paintedRaw,n.raw)
          ? n.box : null;
        n.savedClip=null;
        n.paintedRaw=n.raw;
        if(n.type===Text)n.paintedLines=n.lines;
        n.summary=null;
        // Transform the whole subtree before clipping and hit testing.
        const z=n.scale=(p?.scale||1)*(p?.zoom?.scale||1);
        let dx=p?p.box[0]+(n.raw[0]-p.raw[0])*z-(p.zoom?.left||0):n.raw[0];
        let dy=p?p.box[1]+(n.raw[1]-p.raw[1])*z-(p.offset||0):n.raw[1];
        const sticky=n.s.position==="sticky"&&p?.type==="Scroll";
        if(sticky){dy=Math.max(dy,p.box[1]+(Number(n.s.top)||0));p.childrenStable=false;}
        if(n.s.translate)dy+=Number(n.s.translate[1])||0;
        if(n.props.__tip)[dx,dy]=positionTip(n.props.__tip,n.raw[2],n.raw[3]);
        const x=Math.round(dx),y=Math.round(dy);
        const width=Math.round(n.raw[2]*z),height=Math.round(n.raw[3]*z);
        n.box=[x,y,width,height];
        if(translated && z===1 && !sticky && sameRow(n.box,translated) &&
            sameRow(n.clip,p?.childClip||frame))n.childrenStable=true;
        const clip=n.clip=p?.childClip||frame;
        if(sticky)p.childClip=intersect(clip,[x,y+height,width,clip[3]]);
        n.fontSize0=n.size;n.lineHeight0=n.lineHeight;
        if(z!==1 || n.s.scale!=null) {
          const fontScale=z*(Number(n.s.scale)||1);
          n.size=Math.max(1,Math.round(n.size*fontScale));
          n.lineHeight*=fontScale;
          n.left*=z;
        } else {
          n.lineHeight=+n.lineHeight;
          n.left=+n.left;
        }
        n.cacheable=!!(nodes.items && !n.liveSurface && z===1 && !n.s.duration && !n.s.scale && !n.s.translate &&
          !n.tip && !n.props.__tip && n.s.position!=="sticky" && n.type!=="Input" &&
          n.props.__item==null && n.props.cachePaint!==false && (!n.props.drawRects || n.props.cachePaint===true));
        n.visible=intersect(clip,n.box);
        if(n.tip)n.tip.anchor=n.box;
        const s=n.s;
        n.childClip=(s.overflow==="hidden"||n.type==="Scroll")?n.visible:clip;
        if(n.type==="Scroll") {
          n.contentHeight=(n.max||0)+height;
          if(n.props.maximumZoomScale!=null || n.props.minimumZoomScale!=null){
            n.zoom=zooms.get(n.scroll);
            n.max=Math.max(0,n.contentHeight*(n.zoom?.scale??1)-height);
          }else zooms.delete(n.scroll);
          const oldOffset=n.offset;
          n.offset=Math.min(offsets.get(n.scroll)||0,n.max||0);
          n.childrenStable=!!(stable && !n.zoom && n.props.maximumZoomScale==null &&
            n.props.minimumZoomScale==null && oldOffset===n.offset && !n.props.onViewableItemsChange);
          offsets.set(n.scroll,n.offset);
          if(typeof n.props.ref==="function") n.props.ref(scrollRef(n));
          if(n.props.onViewableItemsChange) n.viewable=[];
        }
        if(!n.visible[2]||!n.visible[3]) {
          if(nodes.xwin)submitWidget(n,null);
          continue;
        }
        const list=nodes[p?.parent];
        if(n.props.__item!=null && list?.viewable &&
            n.visible[3]>=height*(list.props.viewabilityConfig?.itemVisibleThreshold||0)) {
          list.viewable.push({index:n.props.__item,item:list.props.each[n.props.__item]});
        }
        if(!nodes.items)globalThis.nativeClip?.(...clip);
        const prior=previous?.[n.id];
        if(reduced) {
          if(s.duration)s.duration=0;
          if(s.animation)s.animation=0;
        } else if(nodes.xwin && s.duration>0)transition(n,prior);
        if(p?.animatedInk!=null && !n.element?.classes && n.props.style?.color==null)s.color=p.animatedInk;
        if(n.motion||p?.animatedInk!=null)n.animatedInk=s.color;
        if(n.motion||p?.motionOpacity!=null)
          n.classOpacity=n.motionOpacity=(p?.classOpacity??1)*(s.opacity??1);
        const paint=nodes.xwin?{rects:[],lines:[]}:null;
        const tint=n.classOpacity==null && !s.opacity?.source?.loop?color:(value,fallback)=>{
          const argb=color(value,fallback);
          return (argb&0xffffff)|(Math.round((argb>>>24)*n.classOpacity)<<24);
        };
        const bg=tint(s.backgroundColor,0),border=tint(s.borderColor,0),r=Math.min(256,s.borderRadius||0);
        const edge=(border||s.opacity?.source?.loop&&s.borderColor!=null)&&s.borderWidth||0;
        if(!nodes.items && n.props.__shader?.kind==="Shader") n.props.__shader.pass(n.box,r);
        const orbit=p?.s.rotate?.source?.loop;
        const live=!reduced && paint && (orbit || s.scale?.source?.loop || s.rotate?.source?.loop ||
          s.opacity?.source?.loop || s.backgroundColor?.source?.loop);
        if(paint && (live || s.animation>0 || s.shadow>0 || s.shadowX || s.shadowY || s.shadowSpread || s.stop || s.gradient>=8 ||
           s.rotate || s.skewX || s.skewY || s.boxScale!=null || s.translateX || s.translateY)) {
          let time=0;
          if(s.animation>0) {
            n.epoch=prior?.s.animation===s.animation && prior.props.key===n.props.key?
              prior.epoch??nodes.now:nodes.now;
            time=Math.max(0,nodes.now-n.epoch);
          }
          // Damage includes the original bounds and the transformed shadow.
          // Input is still restricted to the untransformed widget bounds.
          const ext=Math.max(0,(s.shadow||0)+(s.shadowSpread||0))+
            Math.max(Math.abs(s.shadowX||0),Math.abs(s.shadowY||0));
          const pad=ext+Math.abs(s.translateX||0)+Math.abs(s.translateY||0)+
            ((s.animation||s.rotate||s.skewX||s.skewY||s.boxScale>100)?
              Math.ceil((width+height)*Math.max(1,(s.boxScale||100)/50)):0);
          // Bound the swept area for standard spin, ping, pulse and bounce.
          // Arbitrary scale/rotation is clipped per sample below.
          const simple=!ext && !s.skewX && !s.skewY && !s.translateX && !s.translateY &&
            !s.rotate && !s.boxScale;
          const room=simple && s.animation ? Math.ceil(
            [0,(Math.hypot(width,height)-Math.min(width,height))/2,
              Math.max(width,height)/2,0,height/2][s.animation]??pad)+2 : pad;
          n.paintClip=intersect(clip,[x-room,y-room,width+room*2,height+room*2]);
          paint.rects.push([x,y,width,height,r,bg,edge,border,s.gradient??-1,tint(s.from,0),
            tint(s.to,0),tint(s.via,0),+(s.via!=null),s.stop||0,s.shadow||0,s.shadowX||0,
            s.shadowY||0,s.shadowSpread||0,tint(s.shadowColor,0x50000000),+!!s.insetShadow,
            s.animation||0,time,s.rotate||0,s.boxScale??100,s.translateX||0,s.translateY||0,
            s.skewX||0,s.skewY||0,s.duration||0]);
          if(live || s.animation>0) {
            const update=(diff,compact,changes)=>{
              // Animation edits the retained tuple in place. Record changed
              // clip fields before overwriting the previous coordinates.
              let mask=PAINT_FIELD;
              const run=paint.rects[0];
              if(s.animation>0)run[21]=Math.max(0,nodes.now-n.epoch);
              if(live) {
                if(s.opacity?.source?.loop)n.classOpacity=(p?.classOpacity??1)*Math.max(0,Math.min(1,Number(s.opacity)));
                run[5]=tint(s.backgroundColor?.source?s.backgroundColor():s.backgroundColor,0);
                run[7]=tint(s.borderColor,0);
                run[22]=Math.round(Number(s.rotate)||0);
                if(s.scale?.source)run[23]=Math.round(100*Number(s.scale));
                if(!run[20])run[28]=Math.min(32767,live.duration||0);
                if(orbit) {
                  const rad=Number(p.s.rotate)*Math.PI/180;
                  const dx=x+width/2-p.box[0]-p.box[2]/2;
                  const dy=y+height/2-p.box[1]-p.box[3]/2;
                  run[24]=Math.round(dx*(Math.cos(rad)-1)-dy*Math.sin(rad));
                  run[25]=Math.round(dy*(Math.cos(rad)-1)+dx*Math.sin(rad));
                }
                if(!s.skewX && !s.skewY && !s.animation) {
                  const radius=width===height && r>=width/2 ? width/2 : Math.hypot(width,height)/2;
                  const extent=Math.ceil((radius+2*ext)*run[23]/100)+2;
                  const cx=x+width/2+run[24],cy=y+height/2+run[25];
                  const left=Math.floor(Math.min(x,cx-extent)),top=Math.floor(Math.min(y,cy-extent));
                  n.paintClip=intersect(clip,[left,top,Math.ceil(Math.max(x+width,cx+extent))-left,
                    Math.ceil(Math.max(y+height,cy+extent))-top]);
                  if(diff) {
                    const row=nodes.items[n.id],previous=direct?row.clip:row;
                    for(let k=0;k<4;k++) {
                      if(previous[direct?k:7+k]!==n.paintClip[k])mask|=1<<(7+k);
                      if(!direct)row[7+k]=n.paintClip[k];
                    }
                    if(direct)row.clip=n.paintClip;
                  }
                }
              }
              // Widget++ Style::sample has a constant final quarter for
              // Ping. Paint its first transparent frame, then sleep until
              // the earliest loop restart only if every clock is quiet.
              let resume=0;
              if(!live && s.animation===2 && run[21]<0xffffffff) {
                const period=run[28]>0?Math.trunc(run[28]):1000;
                const phase=run[21]%period;
                if(phase*4>=period*3)resume=nodes.now+period-phase;
              }
              nodes.quietUntil=Math.min(nodes.quietUntil??Infinity,resume);
              if(diff) {
                if(direct) {
                  const row=nodes.items[n.id];
                  appendCommand(nodes.batch,n.id,mask,row.parent,row.type,row.box,row.clip,row.flags,row.text,row.paint,row.meta);
                } else if(compact) {
                  changes[diff.length]=mask;
                  diff.push(nodes.items[n.id]);
                }
                else diff[n.id]=nodes.items[n.id];
              }
            };
            // Capture the paint object only while it belongs to this tree.
            // Retained native records hold the same JS object and a separate
            // copy of the previous damage bounds.
            update(null);
            n.clock=true;
            (nodes.clocks??=[]).push(update);
            anotherFrame();
          }
        } else {
        if(edge) addRect(paint,x,y,width,height,r,border);
        if(paint && s.gradient!=null && s.from!=null && s.to!=null) {
          const run=[x+edge,y+edge,width-2*edge,height-2*edge,Math.max(0,r-edge),
            tint(s.from,0),tint(s.to,0),s.gradient];
          if(s.via!=null)run.push(tint(s.via,0));
          paint.rects.push(run);
        } else if(bg||edge) addRect(paint,x+edge,y+edge,width-2*edge,height-2*edge,Math.max(0,r-edge),bg||color(p?.s.backgroundColor,0xffffffff));
        }
        if(s.borderBottomWidth) addRect(paint,x,y+height-s.borderBottomWidth,width,s.borderBottomWidth,0,color(s.borderBottomColor,border));
        if(s.borderTopWidth) addRect(paint,x,y,width,s.borderTopWidth,0,color(s.borderTopColor,border));
        if(n.type==="Canvas" && n.props.drawRects) {
          // Unlike SVG icons, chart primitives use the full backing resolution.
          // A retained chart can have thousands of primitives. Compare
          // the callback's output without changing last frame's tuples.
          const priorRects=cached && (direct?cached.paint:cached[13])?.rects;
          n.props.drawRects((a,b,w,h,r,c)=>{
            const old=priorRects && priorRects[paint.rects.length];
            const left=x+a,top=y+b;
            if(old && old.length===6 && old[0]===left && old[1]===top &&
               old[2]===w && old[3]===h && old[4]===r && old[5]===c)
              paint.rects.push(old);
            else addRect(paint,left,top,w,h,r,c);
          },width,height);
        } else if(n.type==="Canvas" || n.type==="Image" || n.type==="WebSurface" ||
                  n.type==="Video" || n.type==="Plot" || n.props.__terminal) {
          if(nodes.items) {
            if(!n.liveSurface)paintIcon(n,(...args)=>{paint.icon=args;});
          }
          else if(paint)paint.custom=()=>paintSurface(n);
          else paintSurface(n);
        }
        // Draw focus and short tap feedback inside the already measured
        // bounds. Custom inline colours must not hide a keyboard target.
        if(paint && globalThis.nativeWayland && n.props.onPress && !n.props.disabled) {
          const focused=tree.tabID===n.id && !nodes.dialog;
          const pulse=tree.pulse;
          const active=(n.element?.state&2) || (pulse && pulse.id===n.id &&
            pulse.key===n.props.key && pulse.label===n.props.accessibilityLabel);
          if((focused || active) && width>=8*density && height>=8*density) {
            const theme=globalThis.p16Theme?.();
            const ink=bg===theme?.accent?theme.on_accent:theme?.focus??0xff2462be;
            const pad=3*density,edge=2*density;
            addRect(paint,x+pad,y+height-pad-edge,width-pad*2,edge,0,ink);
            if(focused) {
              addRect(paint,x+pad,y+pad,width-pad*2,edge,0,ink);
              for(const left of [x+pad,x+width-pad-edge])
                addRect(paint,left,y+pad,edge,height-pad*2,0,ink);
            }
          }
        }
        const input=n.type==="Input";
        if(n.props.__ptyRow)paintGridRow(n,paint,tint);
        const editing=input&&inputId===n.id&&!n.props.__terminal&&!n.props.__pty;
        const selected=editing && tree.selectAll && n.value && s.selectionColor!=null;
        if(editing) {
          addRect(paint,x,y+height-2*density,width,2*density,0,tint(s.focusColor,0xff366af6));
          if(!n.editor && !n.lines.length && s.cursorColor!=null)
            addRect(paint,x+n.left,y+n.args[8],2*density,n.size,0,tint(s.cursorColor,0xff366af6));
        }
        if(n.editor)paintEditor(n,paint,tint,editing);
        else if(n.lines.length) {
          const ink=tint(selected?s.selectionInk:input&&!n.value?s.placeholderColor:s.color,input?0xff556070:0xff000000);
          let top=y+(input&&!n.props.multiline?Math.floor((height-n.size)/2):2*density+n.args[8]);
          if(!nodes.items) globalThis.nativeClip?.(...n.visible);
          for(let i=0;i<n.lines.length;i++) {
            const line=n.lines[i];
            const center=s.textAlign==="center"?x+width/2:
              s.textAlign==="right"?x+width-n.args[7]-measure(n.size,line)/2:x+n.left+measure(n.size,line)/2;
            if(editing && s.cursorColor!=null) {
              const length=measure(n.size,line),left=Math.floor(center-length/2);
              if(selected) addRect(paint,left,top,length,n.lineHeight,0,tint(s.selectionColor,ink));
              else if(i===n.lines.length-1) {
                const caret=Math.min(x+width-3*density,n.value?left+length:left);
                addRect(paint,caret,top,2*density,n.size,0,tint(s.cursorColor,ink));
              }
            }
            const bold=s.fontWeight==="bold"||s.fontWeight>=600;
            if(paint) {
              paint.lines.push([center,top,n.size,ink,line]);
              if(bold)paint.lines.push([center+1,top,n.size,ink,line]);
            } else {
              nativeText(center,top,n.size,ink,line);
              if(bold)nativeText(center+1,top,n.size,ink,line);
            }
            top+=n.lineHeight;
          }
        }
        n.savedClip=n.paintClip;
        if(paint)submitWidget(n,paint);
        const title=n.props.accessibilityLabel||n.label;
        if(labels && title) {
          const reused=prior && prior!==n && prior.summary && typeof title==="string" &&
            (prior.props.accessibilityLabel||prior.label)===title && sameRow(n.box,prior.box);
          labels.push(n.summary=reused?prior.summary:
            Math.round(x+width/2)+","+Math.round(y+height/2)+"="+String(title).slice(0,38));
        }
      }
      let overlay=nodes.length;
      for(const n of scrolls) if(n.max>0&&n.visible[2]&&n.visible[3]) {
        const [x,y,w,h]=n.box, len=Math.max(14,h*h/(h+n.max));
        if(!nodes.items)globalThis.nativeClip?.(...n.visible);
        const bar=[x+w-4,y+n.offset*(h-len)/n.max,3,len,1,0xffaeb5c0];
        if(nodes.xwin) {
          // The scroll thumb owns no input. Its paint clip only covers
          // its actual integer rectangle inside the scroll viewport.
          const clip=intersect(n.visible,[bar[0]|0,bar[1]|0,bar[2]|0,bar[3]|0]);
          if(direct)directWidget(overlay++,n.id,"View",n.box,clip,0,"",{rects:[bar],lines:[]},undefined);
          else sendWidget([overlay++,n.id,"View",...n.box,...clip,0,"",{rects:[bar],lines:[]}]);
        }
        else nativeRect(...bar);
      }
      if(nodes.items)flushWidgets(w,h,previous);
      else if(nodes.xwin)nativeXwinEnd();
      for(let i=effects.length-1;i>=0;i--) {
        const n=effects[i],shader=n.props.__shader;
        const screen=shader.kind==="ScreenEffect";
        if(!screen && !(n.visible[2]&&n.visible[3]))continue;
        globalThis.nativeClip?.(...(screen?frame:n.visible));
        shader.pass(screen?frame:n.box,n.s.borderRadius||0);
      }
      for(const n of scrolls) if(n.viewable) n.props.onViewableItemsChange({viewableItems:n.viewable});
      if(labels){
        const window=modules["nsh/desktop"]?.currentWindow?.();
        if(window?.main===false)globalThis.inspectSecondaryFrame?.(window,nodes);
        else globalThis.inspectGalleryFrame?.(nodes);
      }
      const summary=labels?.join(" ");
      if(globalThis.nativeLog && summary!==shown) {
        shown=summary;
        for(let i=0;i<labels.length;i+=6)nativeLog("NSH_LABELS "+labels.slice(i,i+6).join(" "));
      }
    };
  }
  function targets(kind,x,y,value) {
    if(!nodes.xwin)return nodes.slice().reverse();
    const n=nodes[widgetEvent(kind,x,y,value)];
    return n?[n]:[];
  }
  function stopCoast() {
    if(tree?.coast) {
      timers.delete(tree.coast);
      tree.coast=0;
    }
  }
  function coastScroll(n,velocity) {
    if(reduced || !n?.props.inertia || !globalThis.nativeCoast || Math.abs(velocity)<150 || timers.size>=510)return;
    const owner=tree,id=n.id;
    let last=Date.now();
    function step() {
      owner.coast=0;
      const view=nodes?.[id],now=Date.now();
      if(reduced || tree!==owner || !view?.props.inertia || view.scroll!==n.scroll ||
          view.props.resetKey!==n.props.resetKey || !view.max)return;
      const [y,speed]=nativeCoast(Math.min(view.max,offsets.get(view.scroll)||0),view.max,velocity,now-last);
      last=now;
      velocity=speed;
      scrollRef(view).scrollTo({y});
      if(speed && timers.size<510)owner.coast=schedule(step,16,false);
    }
    owner.coast=schedule(step,16,false);
  }
  globalThis.scrollAt=(x,y,delta)=>{
    stopCoast();
    if(nodes.dialog)return 1;
    for(const n of targets("scroll",x,y,delta)) {
      if(!inside(n.visible,x,y))continue;
      if(n.editor?.limit) {
        const e=n.editor;
        e.first=Math.max(0,Math.min(e.limit,e.first+Math.sign(delta)*Math.ceil(Math.abs(delta)/n.lineHeight)));
        invalidateNode(n);
        return 1;
      }
      if(n.props.onWheel && n.props.onWheel(delta)!==false)return 1;
      if(n.type==="WebSurface" && n.props.wheel(delta)) return 1;
      if(n.props.__terminal?.scroll(delta))return 1;
      if(!(n.max>0))continue;
      const next=nodes.xwin && globalThis.nativeXwinScroll
        ? nativeXwinScroll(n.id) : Math.min(n.max,Math.max(0,n.offset+delta));
      if(next===n.offset) continue;
      recentScroll=n.scroll;
      scrollRef(n).scrollTo({y:next});
      return 1;
    }
    return 0;
  };
  const buttons=()=>nodes.filter(n=>n.props.onPress && !n.props.disabled &&
    (!globalThis.nativeWayland || (n.visible?.[2]>0 && n.visible?.[3]>0)));
  function pulse(n) {
    if(!globalThis.nativeWayland || !n?.element?.active || timers.size>=510)return;
    const owner=tree;
    if(owner.pulse)timers.delete(owner.pulse.timer);
    owner.pulse={id:n.id,key:n.props.key,label:n.props.accessibilityLabel,
      timer:schedule(()=>{
        owner.pulse=null;
        if(owner===tree)invalidate(false,PAINT);
      },75,false)};
    invalidate(false,PAINT);
  }
  let drag;
  function cancelDrag(){
    drag?.over?.props.onDragLeave?.();
    drag=null;
  }
  globalThis.dragAt=(x,y,phase)=>{
    const touch=phase===3;
    if(touch)phase=0;
    if(phase===0||phase===2)classPointer("styleActive","active:",phase===0?x:null,y);
    if(nodes?.dialog)return;
    const hit=nodes?.xwin?nodes[widgetEvent("drag",x,y,phase)]:null;
    if(phase===0){
      stopCoast();
      cancelDrag();
      tree.scrollRelease=null;
      if(hit?.props.__pty) {
        drag={x,y,term:hit.id,identity:hit.identity};
        return;
      }
      if(hit?.editor && !hit.props.disabled && !hit.editor.oversized) {
        drag={x,y,field:hit.id,identity:hit.identity};
        return;
      }
      if(nodes?.controls && hit?.props.__control==="Slider") {
        drag={x,y,slider:true};
        return;
      }
      const source=nodes?.findLast(n=>(!nodes.xwin||hit===n)&&n.props.dragValue!=null&&inside(n.visible,x,y));
      if(source)drag={x,y,value:source.props.dragValue};
      if((!source||touch) && nodes?.xwin && nodes.touchScroll) {
        // Ask Widget++ which clipped viewport owns the gesture. A zero
        // wheel delta performs the hit test without moving its contents.
        const n=nodes[widgetEvent("scroll",x,y,0)];
        if(n?.props.touchScroll && n.max>0 && inside(n.visible,x,y)) {
          const scroller={x,y,scroll:n.scroll,id:n.id,last:Date.now(),speed:0};
          if(source)drag.scroller=scroller;
          else drag=scroller;
        }
      }
      return;
    }
    if(!drag)return;
    if(drag.term!=null) {
      const n=nodes[drag.term];
      if(n?.props.__pty && n.identity===drag.identity && (drag.active||Math.hypot(x-drag.x,y-drag.y)>=5)) {
        drag.active=true;
        n.props.__pty.select((drag.x-n.box[0])/density,(drag.y-n.box[1])/density,
                            (x-n.box[0])/density,(y-n.box[1])/density);
      }
      if(phase===2)drag=null;
      return;
    }
    if(drag.field!=null) {
      const n=nodes[drag.field];
      if(n?.editor && drag.identity===n.identity && !n.props.disabled &&
          (drag.active || Math.hypot(x-drag.x,y-drag.y)>=5)) {
        if(!drag.active) {
          drag.active=true;
          focusInput(n);
          editorPoint(n,drag.x,drag.y);
        }
        editorPoint(n,x,y,true);
      }
      if(phase===2)drag=null;
      return;
    }
    if(drag.scroller) {
      // Lock once. Starting sideways allows a subsequent vertical drop.
      const dx=Math.abs(x-drag.x),dy=Math.abs(y-drag.y);
      if(Math.max(dx,dy)<8*density) {
        if(phase===2)cancelDrag();
        return;
      }
      if(dy>=dx)drag=drag.scroller;
      else drag.scroller=null;
    }
    if(drag.scroll!=null) {
      const n=nodes[drag.id], dy=drag.y-y;
      // Ignore the same small vertical jitter as xserverd's MT drag gate.
      if(!drag.active && Math.abs(dy)>12*density && Math.abs(dy)>=Math.abs(x-drag.x)) {
        drag.active=true;
        classPointer("styleHover","hover:",null,y);
        hovered?.(false);
        hovered=null;
        classPointer("styleActive","active:",null,y);
      }
      if(drag.active && n?.scroll===drag.scroll && n.props.touchScroll) {
        recentScroll=n.scroll;
        scrollRef(n).scrollTo({y:(offsets.get(n.scroll)??n.offset)+dy});
        if(dy) {
          const now=Date.now(),elapsed=now-drag.last;
          drag.speed=elapsed>0 && elapsed<100 ? Math.round(dy*1000/elapsed):0;
          drag.last=now;
        }
        drag.y=y;
      }
      if(phase===2) {
        if(drag.active) {
          tree.scrollRelease={x,y};
          if(Date.now()-drag.last<70)coastScroll(n,drag.speed);
        }
        drag=null;
      }
      return;
    }
    if(!drag.active&&Math.hypot(x-drag.x,y-drag.y)<5*density){
      if(phase===2)cancelDrag();
      return;
    }
    drag.active=true;
    if(drag.slider) {
      if(hit?.props.__control==="Slider") {
        controlEdit();
        const [a,b,width,height]=hit.box;
        hit.props.onPress?.({x:(x-a)/density,y:(y-b)/density,width:width/density,height:height/density,dragging:phase===1,nativeValue:nativeXwinValue(hit.id)});
      }
      if(phase===2)drag=null;
      return;
    }
    const value=drag.value;
    const next=nodes.findLast(n=>(!nodes.xwin||hit===n)&&n.props.onDrop&&inside(n.visible,x,y)&&
      (!n.props.canDrop||n.props.canDrop(value)));
    if(drag.over&&drag.over.id!==next?.id)drag.over.props.onDragLeave?.();
    drag.over=next;
    if(next){
      const [a,b,width,height]=next.box;
      const event={value,x:(x-a)/density,y:(y-b)/density,width:width/density,height:height/density};
      if(phase===2)next.props.onDrop(event);
      else next.props.onDragOver?.(event);
    }
    if(phase===2)drag=null;
  };
  let hovered;
  globalThis.hoverAt=(x,y)=>{
    classPointer("styleHover","hover:",x,y);
    const target=nodes?.dialog ? null : nodes?.controls ? nodes[widgetEvent("hover",x,y,0)]
      : nodes?.findLast(n=>(n.props.__hover || n.tip) && inside(n.visible,x,y));
    const next=target?.props.__hover||target?.tip?.hover;
    if(hovered===next)return;
    hovered?.(false);
    hovered=next;
    hovered?.(true,target.box);
  };
  function controlEdit(){
    nodes.controlEdit=true;
    revision++;
    invalidate(true,PAINT);
  }
  globalThis.press=(x,y)=>{
    if(tree.tabID!=null){tree.tabID=null;invalidate(false,PAINT);}
    // A short drag may still generate CLICK at UP (22px MT tap slop).
    // Consume only that release. The next DOWN also clears this guard.
    const release=tree.scrollRelease;
    tree.scrollRelease=null;
    if(release && release.x===x && release.y===y)return;
    if(hovered?.tip)hovered(false,null,"press");
    for(const n of targets("press",x,y,0)){
      if(!inside(n.visible,x,y)) continue;
      if(nodes.dialog) {
        let owner=n;
        while(owner && owner!==nodes.dialog)owner=nodes[owner.parent];
        if(!owner)continue;
      }
      if(n.type==="Scroll"&&n.max>0)recentScroll=n.scroll;
      if(n.type==="Input"){focusInput(n);n.props.__pty?.tap();if(n.editor)editorPoint(n,x,y);return;}
      const control=n.props.desktop?.windowControl;
      if(control){
        const win=modules["nsh/desktop"].currentWindow();
        if(control==="maximize")win.setMode(win.state()?.mode==="normal"?"maximized":"normal");
        else if(control==="close")win.close();
        else if(control==="minimize")win.minimize();
        return 1;
      }
      if(n.props.onPress && !n.props.disabled) {
        pulse(n);
        focusInput(null);
        if(!nodes.dialog)focus=buttons().indexOf(n);
        globalThis.nativeLog?.("NSH_PRESS "+(n.props.accessibilityLabel||n.label||n.id)+" "+x+","+y);
        const [a,b,width,height]=n.box;
        const event={x:(x-a)/density,y:(y-b)/density,width:width/density,height:height/density};
        if(nodes.controls && stateful.has(n.props.__control)) {
          event.nativeValue=nativeXwinValue(n.id);
          // Controlled fields must reconcile even if the owner rejects a change.
          controlEdit();
        }
        n.props.onPress(event);
        return;
      }
    }
    // A click on non-interactive content should direct subsequent keyboard
    // scrolling to its native scroll ancestor without moving that viewport.
    if(nodes.xwin && nodes.some(n=>n.max>0 && inside(n.visible,x,y))) {
      const scroller=nodes[widgetEvent("scroll",x,y,0)];
      if(scroller?.max>0)recentScroll=scroller.scroll;
    }
    focusInput(null);
  };
  // xim_none sets modifier fields only on the modifier's own press.
  // Keep both shifts distinct (ewoksys/keydef.h), even across auto-repeat.
  let held = new Set(), armed = new Set();
  if(globalThis.nativeFeature) globalThis.nshBlur=()=>{
    if(globalThis.nativeWayland && tree) {
      tree.editorKey=null;
      if(tree.pulse){timers.delete(tree.pulse.timer);tree.pulse=null;invalidate(false,PAINT);}
      classPointer("styleActive","active:",null,0);
      if(nodes)globalThis.hoverAt(-1,-1);
      stopCoast();
      const e=nodes?.[inputId]?.editor;
      if(e && e.anchor!==e.pos) {
        e.anchor=e.pos;
        invalidateNode(nodes[inputId]);
      }
      if(nodes)globalThis.nshGesture(0,0,0,0,0);
    }
    held.clear();
    armed.clear();
    if(drag) cancelDrag();
  };
  const leftShift = 0xa2, rightShift = 0xa3, control = 0x11;
  globalThis.keyEvent = (value,down,shift,ctrl) => {
    if(down)stopCoast();
    const key = ({4:"right",5:"up",19:"left",24:"down",9:"tab",13:"enter",17:"ctrl",27:"escape",32:"space",162:"shift",163:"shift"})[value]
      || String.fromCharCode(value).toLowerCase();
    if(key==="escape"&&drag){cancelDrag();return false;}
    const modifier = key === "shift" || key === "ctrl";
    const physical = modifier ? value : key;
    const repeat = !!down && held.has(physical);
    if (modifier && (repeat || (!down && !held.has(physical)))) return false;
    if (down) held.add(physical);
    else held.delete(physical);
    shift = held.has(leftShift) || held.has(rightShift) || (!modifier && !!shift);
    ctrl = held.has(control) || (!modifier && !!ctrl);
    if(nodes.dialog) {
      if(down && !repeat)nodes.dialog.props.onKeyDown?.({key,shift,ctrl});
      return false;
    }
    const term=nodes[inputId]?.props.__pty;
    if(term) {
      if(down && !modifier)term.key(value,ctrl,shift,repeat);
      return false;
    }
    const field=nodes[inputId];
    if(down && field?.editor && !field.editor.oversized) {
      const p=field.props;
      if(ctrl && (key==="z" || key==="y")) {
        editCommand(field,key==="y"||shift?"redo":"undo");
        return false;
      }
      if(!p.disabled && ctrl && !modifier && p.onShortcut) {
        if(!repeat)p.onShortcut({key,shift});
        return false;
      }
      if(p.codeEditor && value===9) {
        indentEdit(field,shift);return false;
      }
      if(p.codeEditor && value===13) {
        const e=field.editor, before=field.value.slice(0,Math.min(e.pos,e.anchor));
        const line=before.slice(before.lastIndexOf("\n")+1);
        const extra=/[{:\[]\s*$/.test(line)?" ".repeat(Math.max(1,Math.min(8,p.indentSize|0||2))):"";
        nativeEdit(field,0,"\n"+line.match(/^[ \t]*/)[0]+extra);
        return false;
      }
    }
    if(down && ctrl && (value===11||key==="k"||key==="b")) {
      globalThis.dispatchKey?.("mod+"+(value===11?"k":key));
      invalidate();
      return false;
    }
    const input=nodes[inputId];
    if (input?.type==="Input") {
      if (down && !modifier) {
        if(input.props.__terminal){input.props.__terminal.key(value,ctrl);return false;}
        if(input.editor && !input.editor.oversized) {
          const action=({19:3,4:4,258:5,256:6,257:7})[value];
          if(action) {nativeEdit(input,action,"",shift);return false;}
          if(value===5||value===24) {
            const e=input.editor;
            if(e.rows) {
              const i=editorRow(e),j=Math.max(0,Math.min(e.rows.length/2-1,i+(value===5?-1:1)));
              nativeEdit(input,8,"",shift,Math.min(e.rows[j*2+1],e.rows[j*2]+e.pos-e.rows[i*2]));
            }
            return false;
          }
        }
        const p=input.props, text=input.value;
        const char=String.fromCharCode(value);
        p.onKeyPress?.({key:({27:"Escape",13:"Enter",127:"Backspace",8:"Backspace"})[value]||char,modifiers:{control:ctrl,shift}});
        if(value===27) focusInput(null);
        else if(value===13 && !p.multiline) p.onSubmit?.({value:text});
        else if(!p.readOnly && !p.readonly && !p.disabled && !ctrl) {
          if(globalThis.nativeWayland) {
            if(value===127||value===8||value===258)nshCommit("",1);
            else if(value===13)nshCommit("\n",0);
            // Physical printable keys notify handlers. The matching UTF-8
            // commit arrives separately and is the only insertion path.
            return false;
          }
          let next=text;
          const editable=value===127||value===8||(value>=32&&value<127)||(value>=0x4e00&&value<=0x9fff);
          if(nodes.xwin && !p.multiline && editable) {
            if(widgetEvent("key",inputId,0,value===127?8:value)!==inputId)return false;
            next=nativeXwinEdit(inputId);
          }
          else if(value===127||value===8) next=Array.from(text).slice(0,-1).join("");
          else if(value===13) next+="\n";
          else if((value>=32&&value<127)||(value>=0x4e00&&value<=0x9fff)) next+=char;
          if(p.maxLength>0) next=Array.from(next).slice(0,p.maxLength).join("");
          if(next!==text) {
            if(p.value==null||nodes.xwin) {input.value=next;invalidateNode(input);}
            p.onChange?.(next);
          }
        }
      }
      return false;
    }
    if(down && !input?.props.captureKeys?.includes(key) && (value===5||value===24)) {
      const list=nodes.find(n=>n.scroll===recentScroll&&n.max>0)||nodes.find(n=>n.max>0);
      if(list) {
        const [x,y,w,h]=list.visible;
        scrollAt(x+w/2,y+h/2,value===5?-72:72);
        return false;
      }
    }
    const captured = spec => nodes.some(n => n.props.captureKeys?.includes(spec));
    const prefix = (ctrl?"ctrl+":"") + (shift?"shift+":"");
    const defaultPrevented = captured(prefix + key);
    // A captured chord cancels activation permanently for this press,
    // even if Shift is released before Space or Space repeats afterwards.
    for (const button of armed)
      if (captured(prefix + button)) armed.delete(button);
    const modifiers = {shift,control:ctrl,alt:false,platform:false};
    const arrow = ({4:"ArrowRight",5:"ArrowUp",19:"ArrowLeft",24:"ArrowDown"})[value];
    const code = arrow || (value === leftShift ? "ShiftLeft" : value === rightShift ? "ShiftRight"
      : key.length === 1 ? "Key"+key.toUpperCase() : key[0].toUpperCase()+key.slice(1));
    for (const n of nodes)
      if(!n.props.focusable || input===n) n.props[down?"onKeyDown":"onKeyUp"]?.({key:arrow||key,code,defaultPrevented,modifiers,repeat});
    if (down && key==="tab" && !defaultPrevented) {
      const targets=buttons();
      if(targets.length) {
        if(globalThis.nativeWayland && tree.tabID==null)focus=shift?targets.length-1:0;
        else focus=(focus+(shift?-1:1)+targets.length)%targets.length;
        armed.clear();
        tree.tabID=targets[focus].id;
        invalidate(false,PAINT);
      }
    }
    if (key==="space" || key==="enter") {
      if (down && !repeat && !defaultPrevented) armed.add(key);
      if (!down && armed.delete(key) && !defaultPrevented) {
        const target=buttons()[focus];
        if(target && (tree.tabID==null || tree.tabID===target.id)) {
          pulse(target);target.props.onPress();
        }
      }
    }
    return key==="escape" && !defaultPrevented && down;
  };
  // The native test pump dispatches one click via libx before resuming
  // the pending Promise. Each assertion sees the newly laid-out tree.
  let result = 0, pending;
  const app = {
    texts: () => nodes.map(n => n.label).filter(Boolean),
    waitFor: async label => {
      if (!app.texts().includes(label)) throw Error("Missing text " + label);
    },
    press: label => new Promise(resolve => {
      const n = nodes.find(n => n.label === label);
      if (!n) throw Error("Missing button " + label);
      const [x,y,w,h] = n.box;
      pending = {x:x + (w>>1), y:y + (h>>1), resolve};
    })
  };
  const tests = {
    test: (name,fn) => fn().then(() => result = 1, e => {
      result = -1;
      globalThis.testError = String(e);
    }),
    open: async path => {
      if (path !== "./App.tsx") throw Error("Expected mounted App.tsx");
      return app;
    },
    expect: list => ({toContain(label) {
      if (!list.includes(label)) throw Error("Missing text " + label);
    }})
  };
  globalThis.testStep = () => {
    if (result < 0) throw Error(globalThis.testError);
    if (result > 0) return -1;
    if (!pending) throw Error("No test progress");
    const {x,y,resolve} = pending;
    pending = null;
    resolve();
    return (x<<16)|y;
  };
  globalThis.runTest = (source,name) => execute(name,source);
})();
