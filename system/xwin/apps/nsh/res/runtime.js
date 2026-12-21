// EwokOS single-window NSH host. TSX compiles inside QuickJS; the application
// is evaluated once. A repaint reconciles signal slots in creation order.
(() => {
  // Modules retain state independently of render-time component slots.
  let slots = [], current = null;
  let tree = {slots:[], children:new Map()};
  globalThis.withComponent = (type, props, fn) => {
    const parent=current;
    if (!parent) return fn();
    const name=type.name+":"+(props.key ?? parent.position++);
    if (!parent.children.has(name)) parent.children.set(name,{slots:[],children:new Map()});
    const saved=slots, index=cursor;
    current=parent.children.get(name);
    current.parent=parent;
    current.position=0; current.cleanIndex=0; current.initIndex=0; current.frame=frame;
    slots=current.slots; cursor=0;
    const begin=nodes?.length;
    try { return fn(); } finally {
      if(current.intervals)current.span=[begin,nodes?.length];
      current.parent=null;
      current=parent; slots=saved; cursor=index;
    }
  };
  let listener=null, frame=0;
  function restartFrame(){frame++;}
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
    const saved=listener;
    listener=null;
    try {return f();} finally {listener=saved;}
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
  function computed(f) {
    const id=cursor++;
    if (!slots[id]) {
      const state=slots[id]={deps:new Set(),dirty:true};
      const readers=new Set();
      state.run=()=>{
        if (state.dirty) return;
        state.dirty=true;
        for(const sub of [...readers]) sub.run();
      };
      state.get=()=>{
        if(listener){listener.deps.add(readers); readers.add(listener);}
        if (state.dirty) {
          release(state);
          const saved=listener;
          listener=state;
          try {state.value=state.f();state.dirty=false;} finally {listener=saved;}
        }
        return state.value;
      };
    }
    slots[id].f=f;
    if(current) slots[id].dirty=true;
    return slots[id].get;
  }
  let cursor, root, nodes, focus = 0, timerOwner;
  // Only postpone painting private interval state. A scroll, resize or any
  // other reconciliation sees the latest value. Never suppress callbacks,
  // computed dependencies, or mutations shared with other components.
  function belowViewport(owner) {
    if(!nodes?.items || !nodes.clocks || owner.frame!==frame || !owner.span)return false;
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
      const id = nativeSignal(), owner=current, created=frame;
      let value = initial, initialized=false, shared=false, external=false;
      const readers=new Set();
      const read = () => {
        if(current && current!==owner) {
          shared=true;
          let scope=current;
          while(scope && scope!==owner)scope=scope.parent;
          if(!scope)external=true;
        }
        if(listener){listener.deps.add(readers); readers.add(listener);}
        return value;
      };
      read.set = next => {
        // NSH component bodies normally initialize once. Our renderer replays
        // them to reconstruct JSX. Preserve a constructor's own initial writes
        // across that replay (e.g. the first page in a virtualized table).
        // Effects, child callbacks, timers and user events still update it.
        if (current && current===owner && !listener) {
          if (frame===created) initialized=true;
          else if (initialized) return;
        }
        if (!Object.is(next, value)) {
          value = next;
          if(owner && timerOwner===owner && !shared && !readers.size && belowViewport(owner))return;
          if(pressScope) {
            if(external || readers.size || !owner?.region || owner.frame!==frame ||
                pressScope.owner && pressScope.owner!==owner)pressScope.blocked=true;
            else pressScope.owner=owner;
          }
          revision++;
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
    if(motionPending) {
      motionPending=false;
      if(nodes)nodes.tick=true;
      invalidate(true);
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
      const prior=slots, pos=cursor, owner=current;
      slots=[];cursor=0;current=null;
      try {
        new Function("require","exports","__nshJSX","Each","Fragment","If","__nshMeta",compileTSX(source))(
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
  globalThis.loadApp = (source, name) => {
    cursor = 0;
    modules=globalThis.makeAPI?.({h,signal,View,Text,Window,Each,If,effect,computed,batch,untracked,cleanup,mount}) ?? {};
    if (globalThis.makeBase) modules["nsh/base"]={...makeBase(modules.nsh),DockArea:makeDock(modules.nsh)};
    if (globalThis.makeTerminal && modules["nsh/base"]) modules["nsh/base"].Terminal=makeTerminal(modules.nsh);
    if (globalThis.makePlot) modules["nsh/base/plot"]=makePlot(modules.nsh);
    globalThis.installStandard?.(modules);
    if(globalThis.nativeDesktop && globalThis.installDesktop){
      const states=new Map();
      let active=0;
      installDesktop(modules,{h,Window,signal,
        activate(index,component){
          if(index===active){
            if(index)root=component;
            return;
          }
          states.set(active,{tree,root,nodes,focus,inputId,offsets,zooms,drag,hovered,recentScroll,held,armed,viewHeight});
          const state=states.get(index)||{tree:{slots:[],children:new Map()},focus:0,inputId:-1,
            offsets:new Map(),zooms:new Map(),held:new Set(),armed:new Set()};
          ({tree,root,nodes,focus,inputId,offsets,zooms,drag,hovered,recentScroll,held,armed,viewHeight}=state);
          if(index)root=component;
          active=index;
          if(nodes)globalThis.setViewport?.(nodes[0]?.box[2],nodes[0]?.box[3]);
        },
        release(index){
          const state=states.get(index);
          if(state)sweep(state.tree,true);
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
      // A timer tick only mutates paint tuples. Never sweep the mounted
      // component tree when bypassing reconciliation and layout.
      if(nodes?.tick && nodes.width===w && nodes.height===h && nodes.items &&
          !nodes.touched?.size && nodes.revision===revision && nodes.clocks?.length &&
          !nodes.transitioning) {
        nodes.tick=false;
        nodes.now=Date.now();
        const diff=nodes.delta??=new Array(nodes.items.length).fill(null);
        for(const update of nodes.clocks)update(diff);
        if(!nativeXwinBatch(w,h,diff,[],true) && !nativeXwinBatch(w,h,nodes.items,null))
          throw Error("Unable to submit animation frame");
        anotherFrame();
        return;
      }
      const owner=nodes?.pendingOwner;
      const local=owner && nodes.width===w && nodes.height===h && nodes.pendingRevision===revision &&
        owner.region && owner.frame===frame && (!nodes.regionOwner || nodes.regionOwner===owner) &&
        nodes.batchedLayout && !nodes.transitioning && !globalThis.popups.length && !globalThis.baseAlert?.() &&
        !nodes.touched?.size && inputId<0 && !tree.styleActive && !tree.styleHover;
      if(!local)frame++;
      current=tree;current.position=0;slots=tree.slots;
      try { paint(w,h,local?owner:null); }
      finally {current=null;sweep(local && nodes.regionOwner?owner:tree);}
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
  const align = v => Math.max(0, ["", "flex-start", "center", "flex-end",
    "space-between", "space-around", "space-evenly"].indexOf(v));
  function paintIcon(n,emitIcon=globalThis.nativeIcon) {
    if(!globalThis.nativeIcon) return;
    const [x,y,width,height]=n.box;
    let xml="",path="",sx=1,sy=1;
    const safe=d=>String(d).replace(/[^MmLlZzQqHhVvAaSsCcTtEe0-9., +\-]/g,"");
    const emit=(fill,d=path)=>{
      const ink=color(fill?c.fillStyle:c.strokeStyle,0xff626978);
      if(!ink||!d)return;
      const rgb="#"+(ink&0xffffff).toString(16).padStart(6,"0");
      xml+='<path d="'+safe(d)+'" fill="'+(fill?rgb:"none")+'" stroke="'+(fill?"none":rgb)+'" stroke-width="'+(+c.lineWidth||1)+'"/>';
    };
    const c={
      scale(a,b){sx*=a;sy*=b}, beginPath(){path=""},closePath(){path+=" Z"},
      moveTo(a,b){path+=" M"+a+" "+b},lineTo(a,b){path+=" L"+a+" "+b},
      bezierCurveTo(...v){path+=" C"+v.join(" ")},quadraticCurveTo(...v){path+=" Q"+v.join(" ")},
      arc(a,b,r,start,end){this.ellipse(a,b,r,r,0,start,end)},
      ellipse(a,b,rx,ry,rot,start,end){
        for(let i=0;i<=16;i++){
          const t=start+(end-start)*i/16;
          this[i?"lineTo":"moveTo"](a+rx*Math.cos(t),b+ry*Math.sin(t));
        }
      },
      roundRect(a,b,w,h){path+=" M"+a+" "+b+"h"+w+"v"+h+"h"+(-w)+"z"},
      stroke(p){emit(false,p?.d)},fill(p){emit(true,p?.d)},
      fillRect(a,b,w,h){emit(true,"M"+a+" "+b+"h"+w+"v"+h+"h"+(-w)+"z")},
      save(){},restore(){},translate(){},rotate(){},setLineDash(){}
    };
    if(n.type==="Canvas") {
      try {n.props.draw?.(c,{width,height});}catch(e){return;}
    } else if(String(n.props.src).startsWith("/apps/nsh/res/gallery/")) {
      emitIcon(x,y,width,height,0,n.props.src);
    } else if(String(n.props.src).startsWith("data:image/svg+xml,")) {
      const svg=decodeURIComponent(n.props.src.slice(19));
      c.strokeStyle=n.s.tintColor;
      sx=width/20;sy=height/20;
      for(const m of svg.matchAll(/ d="([^"]+)"/g))emit(false,m[1]);
    }
    if(xml && xml.length<3800 && sx>0 && sy>0)
      emitIcon(x,y,width,height,0,'<svg width="32" height="32" viewBox="0 0 '+width/sx+' '+height/sy+'">'+xml+'</svg>');
  }
  const measured = new Map();
  let offsets = new Map(), zooms = new Map();
  let inputId = -1, scrollIndex, shown = "";
  let previousInputs;
  function focusInput(n) {
    if(n?.props.disabled || (n?.id??-1)===inputId) return;
    const previous=nodes[inputId];
    inputId=n?.id??-1;
    previous?.props.onBlur?.();
    n?.props.onFocus?.();
    armed.clear();
    invalidate();
  }
  function measure(size,s) {
    const key=size+":"+s;
    if (measured.size>4096) measured.clear();
    if (!measured.has(key)) measured.set(key,nativeMeasure(size,s));
    return measured.get(key);
  }
  function color(hex, fallback) {
    if (typeof hex==="number") return hex;
    if (!hex || typeof hex!=="string") return fallback;
    if (hex==="transparent") return 0;
    if (hex==="white") return 0xffffffff;
    if (hex==="black") return 0xff000000;
    if (/^#[0-9a-f]{3}$/i.test(hex)) hex=hex.replace(/[^#]/g,x=>x+x);
    if (/^#[0-9a-f]{6}$/i.test(hex)) return parseInt(hex.slice(1),16)|0xff000000;
    if (/^#[0-9a-f]{8}$/i.test(hex)) return parseInt(hex.slice(1,7),16)|(parseInt(hex.slice(7),16)<<24);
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
  let motionPending=false;
  function anotherFrame() {motionPending=true;}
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
      (inputId===nodes.length?4:0)) | (p.checked||p.__meta?.checked?131072:0);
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
    invalidate();
  }
  function styleOf(p,e) {
    const tokens=e?.sheet && (e.count>0 || !nodes.batchedLayout)?matchingClasses(e):e?.classes||"";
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
      saved=nativeXwinStyle(classes,state,nodes.width);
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
    const items=p.each || [], count=items.length;
    const columns=Math.max(1,Math.min(32,Math.floor(p.numColumns||1)));
    const rows=Math.ceil(count/columns), gap=+p.contentStyle?.gap||0;
    const extent=Math.max(1,(+p.estimatedItemSize||52)+gap);
    const embedded=p.viewport==="parent";
    const start=Math.max(0,Math.min(rows,Math.floor((offsets.get(embedded?scrollIndex-1:scrollIndex)||0)/extent))-6);
    const end=Math.min(rows,start+Math.max(12,Math.ceil(viewHeight/extent)+12));
    const children=[];
    if(p.header) children.push(p.header);
    if(start) children.push(h(View,{style:{height:start*extent}}));
    for(let r=start;r<end;r++) {
      const cells=[];
      for(let col=0;col<columns;col++) {
        const i=r*columns+col;
        const item=i<count ? p.children(()=>items[i],()=>i) : null;
        cells.push(h(View,{style:columns>1?{flex:1}:p.itemStyle,__item:i<count?i:undefined},item));
      }
      children.push(columns===1 ? cells[0] : h(View,{style:{flexDirection:"row",gap}},cells));
    }
    if(rows>end) children.push(h(View,{style:{height:(rows-end)*extent}}));
    if(!count) children.push(p.empty);
    if(p.footer) children.push(p.footer);
    if(embedded)return h(View,{style:p.contentStyle,__list:true},children);
    return h("Scroll",{...p,__extent:extent,__cols:columns},
      h(View,{style:p.contentStyle},children));
  }
  let viewHeight=0, dirtyID, recentScroll;
  let revision=0;
  function invalidate(clock=false) {
    if(!clock)revision++;
    if(dirtyID===undefined) dirtyID=nativeSignal();
    nativeTouch(dirtyID);
  }
  function scrollRef(n) {
    const go=y=>{
      const next=Math.max(0,Math.min(n.max||0,y));
      if(next===n.offset)return;
      offsets.set(n.scroll,next);
      n.props.scrollValue?.set(next);
      n.props.onScroll?.({zoomScale:n.zoom?.scale??1,offset:{x:n.zoom?.left||0,y:next},bounds:bounds(n.box),contentSize:{width:n.box[2],height:n.max+n.box[3]}});
      invalidate();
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
        invalidate();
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
      maxWidth:Math.max(1,Math.min(340,popupWidth-16)),borderRadius:8,backgroundColor:"#ffffff",padding:6}},p.children));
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
    const t=Math.min(1,Math.max(0,(nodes.now-motion.start)/s.duration));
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
  function visit(node,parent,available) {
    if (node==null || typeof node==="boolean") return;
    if (Array.isArray(node)) {
      for(let i=0,len=node.length;i<len;i++)visit(node[i],parent,available);
      return;
    }
    const run=globalThis.withComponent || ((t,p,f)=>f());
    if (typeof node==="function") return run(node,{},()=>visit(node(),parent,available));
    if (typeof node!=="object") return visit(h(Text,null,String(node)),parent,available);
    const {type,props}=node;
    if (typeof type==="function") {
      try { return run(type,props,()=>{
        const owner=current, begin=nodes.length;
        const host=nodes[parent], index=host?.childIndex||0, last=host?.lastChild;
        const scroll=scrollIndex, portals=popups.length;
        const result=visit(type(props),parent,available);
        if(owner && owner!==tree && owner.slots.length) {
          owner.region=host && begin<nodes.length && portals===popups.length && !Object.keys(props).length &&
            !owner.intervals && host.childIndex===index+1 && !host.lastChild?.peers && !host.element?.sheet && !host.element?.group && !last?.peers ?
            {type,props,parent,available,begin,end:nodes.length,index,last,scroll,scrollEnd:scrollIndex}:null;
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
    n.element=element;
    if(owner) {
      owner.childIndex=(owner.childIndex||0)+1;
      owner.lastChild=element;
    }
    if(element?.classes||element?.sheet||nodes[parent]?.classInk!=null)n.classInk=s.color;
    if(s.opacity!=null && (props.class||props.className) || nodes[parent]?.classOpacity!=null)
      n.classOpacity=(nodes[parent]?.classOpacity??1)*Math.min(1,Math.max(0,s.opacity??1));
    nodes.push(n);
    if(props.tooltip)run(attachTip,{key:id},()=>attachTip(n,props.tooltip));
    if(type==="Scroll") n.scroll=scrollIndex++;
    if((input || props.focusable) && typeof props.ref==="function") props.ref({
      focus:()=>focusInput(n),blur:()=>{if(inputId===id)focusInput(null)}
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
    if(parent===-1)for(const popup of globalThis.popups)visit(popup,id,width);
    if(parent===-1 && globalThis.baseAlert) visit(baseAlert(),id,width);
  }
  function measureStyle(type,props,parent,s,available,id) {
    const p=s.padding||0, px=s.paddingHorizontal??p, py=s.paddingVertical??p;
    const left=s.paddingStart??s.paddingLeft??px, right=s.paddingEnd??s.paddingRight??px;
    const mx=s.marginHorizontal??s.margin??0,my=s.marginVertical??s.margin??0;
    const width=Math.max(1, (sizeOf(s.width)>0 ? +s.width : available)-left-right-
      (s.marginStart??s.marginLeft??mx)-(s.marginEnd??s.marginRight??mx));
    const size=Math.round(Math.max(8,Math.min(128,s.fontSize||16)));
    if(type==="Video" && !s.height) s.height=Math.round(width/(s.aspectRatio||16/9));
    const input=type==="Input";
    const identity=(input||props.focusable) && [props.key,props.testID,props.accessibilityLabel,props.placeholder].join("|");
    const previous=input && previousInputs.get(id);
    const value=input && String(props.value??(previous?.identity===identity?previous.value:props.defaultValue)??"");
    const label=input ? (props.masked?"•".repeat(Array.from(value).length):value)||String(props.placeholder||"")
      : type===Text?flatten(props.children):"";
    const lines=label ? input&&!props.multiline?[label]:wrap(label,size,width,s.numberOfLines):[];
    const tw=!lines.length?0:lines.length===1?measure(size,lines[0]):Math.max(0,...lines.map(line=>measure(size,line)));
    const lineHeight=s.lineHeight||size+4;
    // Preserve the original parent and node ids. Taffy creates the tracks,
    // including row gaps and partial final rows, without synthetic wrappers.
    const grid=Number.isInteger(s.gridColumns)&&s.gridColumns>=1&&s.gridColumns<=32?s.gridColumns:0;
    const axis=grid?-grid:({row:1,"row-reverse":2})[s.flexDirection]||0;
    const args=[parent,axis,align(s.alignItems),align(s.justifyContent),
      s.flex||s.flexGrow||0,s.gap||0,left,right,s.paddingTop??py,s.paddingBottom??py,
      sizeOf(s.width),sizeOf(s.height),tw,lineHeight*lines.length,
      s.marginStart??s.marginLeft??mx,s.marginEnd??s.marginRight??mx,s.marginTop??my,s.marginBottom??my,
      +s.minWidth||0,+s.minHeight||0,+s.maxWidth||0,+s.maxHeight||0,+(s.position==="absolute"),
      s.start??s.left??-32768,s.end??s.right??-32768,s.top??-32768,s.bottom??-32768,+(type==="Scroll"),+(s.flexWrap==="wrap")];
    return {id,type,parent,props,s,label,lines,size,lineHeight,left,right,args,value,identity,width,grid,available};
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
  function intersect([a,b,c,d],[x,y,w,h]) {
    return [Math.max(a,x),Math.max(b,y),Math.max(0,Math.min(a+c,x+w)-Math.max(a,x)),Math.max(0,Math.min(b+d,y+h)-Math.max(b,y))];
  }
  const inside=([a,b,w,h],x,y)=>x>=a&&y>=b&&x<a+w&&y<b+h;
  const bounds=([x,y,w,h])=>({origin:{x,y},size:{width:w,height:h},x,y,width:w,height:h});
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
    const scroll=n.max>0||p.onWheel||p.__terminal||n.type==="WebSurface";
    const flags=(press?1:0)|(input?2:0)|(scroll?4:0)|
      (p.dragValue!=null||(nodes.controls&&p.__control==="Slider"&&press)?8:0)|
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
      const text=input?n.value:p.__text??n.label;
      sendWidget([n.id,n.parent,type,...n.box,...(n.paintClip||n.visible),flags,text,paint,meta]);
    } else nativeXwinNode(n.id,n.parent,type,...n.box,...(n.paintClip||n.visible),flags,input?n.value:n.label,paint);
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
    const rows=nodes.map(n=>n.args);
    const old=previous?.layout?.[pass];
    // Segmented controls often alternate between two layouts. Reuse a
    // second immutable geometry snapshot only after exact comparison of
    // every Taffy input. Do not retain JSX, event handlers or parent frames.
    const hit=old && sameRows(rows,old.rows);
    const alt=old?.alternate;
    const boxes=hit?old.boxes:alt && sameRows(rows,alt.rows)?alt.boxes:nativeLayout(w,h,rows);
    const alternate=hit?alt:old && old.rows.length<=1024 && old.numeric?
      {rows:old.rows,boxes:old.boxes}:null;
    const numeric=hit?old.numeric:alt && boxes===alt.boxes || rows.length<=1024 && rows.every(numericRow);
    (nodes.layout??=[])[pass]={rows,boxes,alternate,numeric};
    for(const n of nodes)n.raw=boxes[n.id];
  }
  function sameWidget(a,b) {
    if(!b)return false;
    // id, parent, type, box, clip, flags, text
    for(let k=0;k<13;k++)if(a[k]!==b[k])return false;
    const p=a[13],q=b[13];
    if(p!==q && (!p||!q||p.offset!==q.offset||p.max!==q.max||
       !sameRow(p.icon,q.icon)||!sameRows(p.lines,q.lines)||!sameRows(p.rects,q.rects)))return false;
    const m=a[14],old=b[14];
    if(m===old)return true;
    if(!m||!old)return false;
    for(const key in m)if(m[key]!==old[key])return false;
    for(const key in old)if(!(key in m))return false;
    return true;
  }
  function sendWidget(row) {
    if(nodes.items)nodes.items.push(row);
    else nativeXwinNode(...row);
  }
  function flushWidgets(w,h,previous) {
    const items=nodes.items;
    if(previous?.items) {
      // The native host accounts for old and new clips, including deleted
      // trailing slots. Events may have mutated native controlled values.
      const diff=items.map((row,id)=>{
        const old=previous.items[id];
        if(previous.touched?.has(id)||!sameWidget(row,old))return row;
        if(!nodes[id]?.clock)items[id]=old;
        return null;
      });
      if(nativeXwinBatch(w,h,diff,[]))return;
    }
    // First frame, resize, returning from a custom surface or cache loss.
    if(!nativeXwinBatch(w,h,items,null))throw Error("Unable to submit widget frame");
  }
  function widgetEvent(kind,x,y,value) {
    const id=nativeXwinEvent(kind,x,y,value);
    if(id>=0 && nodes.items && (kind==="key" || kind==="scroll" ||
        stateful.has(nodes[id]?.props.__control))) (nodes.touched??=new Set()).add(id);
    return id;
  }
  function requiresImmediate(n) {
    return n.props.__shader||n.props.__terminal||n.type==="WebSurface"||
      n.type==="Video"||n.type==="Plot";
  }
  let pressScope;
  // Keep mounted siblings for a press changing a single component-local
  // signal. A shared mutation or later invalidation takes the full path.
  function replayOwner(owner,old) {
    const r=owner.region;
    const host=old[r.parent], count=host.childIndex, last=host.lastChild;
    nodes.xwin=nodes.batchedLayout=true;
    nodes.regionOwner=owner;
    nodes["hover:"]=old["hover:"];
    nodes["active:"]=old["active:"];
    for(let i=0;i<r.begin;i++) nodes.push(old[i]);
    host.childIndex=r.index;host.lastChild=r.last;
    scrollIndex=r.scroll;
    current=owner;slots=owner.slots;cursor=0;
    owner.position=owner.cleanIndex=owner.initIndex=0;
    const expire=o=>{for(const c of o.children.values()){c.frame=0;expire(c);}};
    expire(owner);
    visit(r.type(r.props),r.parent,r.available);
    current=tree;slots=tree.slots;
    if(host.childIndex!==r.index+1 || scrollIndex!==r.scrollEnd || popups.length || nodes.structural ||
        host.lastChild?.peers || host.lastChild?.group || host.lastChild?.sheet)return false;
    host.childIndex=count;host.lastChild=last;
    const delta=nodes.length-r.end;
    // Input and focus refs can capture absolute row IDs.
    if(delta)for(let i=r.end;i<old.length;i++)
      if(old[i].type==="Input" || old[i].props.focusable)return false;
    for(let i=r.end;i<old.length;i++) {
      const n=old[i];
      if(delta) {
        n.id+=delta;
        if(n.parent>=r.end)n.parent+=delta;
      }
      nodes.push(n);
    }
    if(delta){
      // Spans within the newly visited owner are already current. Other
      // components must remount before their own next private replay.
      const shift=o=>{
        if(o===owner)return;
        if(o.span && o.span[0]>=r.end)o.span=o.span.map(n=>n+delta);
        else if(o.span && o.span[1]>=r.end)o.span[1]+=delta;
        if(o!==owner && o.region)o.region=null;
        for(const c of o.children.values())shift(c);
      };
      shift(tree);
    }
    r.end+=delta;
    for(let i=0;i<nodes.length;i++) {
      if(i>=r.begin && i<r.end)continue;
      const n=nodes[i];
      if(n.type==="Scroll")n.max=0;
      n.paintClip=null;
      if(n.lines0){n.lines=n.lines0;n.args=n.args0;n.lines0=n.args0=null;}
      n.size=n.fontSize0;
      n.lineHeight=n.lineHeight0;
      n.left=n.args[6];
      if(n.args[0]!==n.parent){ n.args=n.args.slice(); n.args[0]=n.parent; }
    }
    return true;
  }
  function makeRenderer(start,widgetApp) {
    return (w,h,owner)=>{
      viewHeight=h;
      globalThis.setViewport?.(w,h);
      cursor=start;
      previousInputs=new Map((nodes||[]).filter(n=>n.type==="Input"||n.props.focusable).map(n=>[n.id,n]));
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
        restartFrame();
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
        inputId=matches.length===1?matches[0].id:-1;
      }
      previousInputs=null;
      layout(w,h,previous,0);
      const frame=[0,0,w,h],labels=globalThis.nativeLog?[]:null;
      // Reflow measured text against the widths assigned by flexbox.
      // Only layout is replayed. No JS components or effects run twice.
      let changed=false;
      for(const n of nodes) {
        if((n.type!==Text && !(n.type==="Input" && n.props.multiline)) || !n.label) continue;
        const room=n.raw[2]-n.left-n.right;
        if(room<=0 || (n.lines.length===1 && measure(n.size,n.label)<=room && n.lines[0]===n.label))continue;
        const lines=wrap(n.label,n.size,room,n.s.numberOfLines);
        n.lines0=n.lines;
        n.args0=n.args;
        if(lines.length!==n.lines.length) {
          if(nodes.batchedLayout)n.args=n.args.slice();
          n.args[13]=lines.length*n.lineHeight;
          changed=true;
        }
        n.lines=lines;
      }
      if(changed)layout(w,h,previous,1);
      for(const n of nodes) {
        const [x,y,width,height]=n.raw;
        const p=nodes[n.parent];
        if(p?.type==="Scroll") p.max=Math.max(p.max||0,y+height-p.raw[1]-p.raw[3]);
        n.props.onLayout?.({bounds:bounds([x-(p?.raw[0]||0),y-(p?.raw[1]||0),width,height])});
      }
      if(nodes.xwin) {
        nodes.controls=typeof globalThis.nativeXwinValue==="function";
        if(nodes.controls && typeof globalThis.nativeXwinBatch==="function" &&
           globalThis.__nshTestRenderer!=="full" && !nodes.some(requiresImmediate))nodes.items=[];
        else nativeXwinBegin(w,h);
      }
      for(const n of nodes) {
        const p=nodes[n.parent];
        // Transform the whole subtree before clipping and hit testing.
        const z=n.scale=(p?.scale||1)*(p?.zoom?.scale||1);
        let dx=p?p.box[0]+(n.raw[0]-p.raw[0])*z-(p.zoom?.left||0):n.raw[0];
        let dy=p?p.box[1]+(n.raw[1]-p.raw[1])*z-(p.offset||0):n.raw[1];
        const sticky=n.s.position==="sticky"&&p?.type==="Scroll";
        if(sticky)dy=Math.max(dy,p.box[1]+(Number(n.s.top)||0));
        if(n.s.translate)dy+=Number(n.s.translate[1])||0;
        if(n.props.__tip)[dx,dy]=positionTip(n.props.__tip,n.raw[2],n.raw[3]);
        const x=Math.round(dx),y=Math.round(dy);
        const width=Math.round(n.raw[2]*z),height=Math.round(n.raw[3]*z);
        n.box=[x,y,width,height];
        const clip=n.clip=p?.childClip||frame;
        if(sticky)p.childClip=intersect(clip,[x,y+height,width,clip[3]]);
        const fontScale=z*(Number(n.s.scale)||1);
        n.fontSize0=n.size;n.lineHeight0=n.lineHeight;
        n.size=Math.max(1,Math.round(n.size*fontScale));
        n.lineHeight*=fontScale;
        n.left*=z;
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
          n.offset=Math.min(offsets.get(n.scroll)||0,n.max||0);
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
        if(nodes.xwin && s.duration>0)transition(n,prior);
        if(p?.animatedInk!=null && !n.element?.classes && n.props.style?.color==null)s.color=p.animatedInk;
        if(n.motion||p?.animatedInk!=null)n.animatedInk=s.color;
        if(n.motion||p?.motionOpacity!=null)
          n.classOpacity=n.motionOpacity=(p?.classOpacity??1)*(s.opacity??1);
        const paint=nodes.xwin?{rects:[],lines:[]}:null;
        const rect=paint?(...r)=>paint.rects.push(r):nativeRect;
        const label=paint?(...line)=>paint.lines.push(line):nativeText;
        const tint=n.classOpacity==null && !s.opacity?.source?.loop?color:(value,fallback)=>{
          const argb=color(value,fallback);
          return (argb&0xffffff)|(Math.round((argb>>>24)*n.classOpacity)<<24);
        };
        const bg=tint(s.backgroundColor,0),border=tint(s.borderColor,0),r=Math.min(256,s.borderRadius||0);
        const edge=(border||s.opacity?.source?.loop&&s.borderColor!=null)&&s.borderWidth||0;
        if(n.props.__shader?.kind==="Shader") n.props.__shader.pass(n.box,r);
        const orbit=p?.s.rotate?.source?.loop;
        const live=paint && (orbit || s.scale?.source?.loop || s.rotate?.source?.loop ||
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
            const update=diff=>{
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
                  if(diff)for(let k=0;k<4;k++)nodes.items[n.id][7+k]=n.paintClip[k];
                }
              }
              if(diff)diff[n.id]=nodes.items[n.id];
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
        if(edge) rect(x,y,width,height,r,border);
        if(paint && s.gradient!=null && s.from!=null && s.to!=null) {
          const run=[x+edge,y+edge,width-2*edge,height-2*edge,Math.max(0,r-edge),
            tint(s.from,0),tint(s.to,0),s.gradient];
          if(s.via!=null)run.push(tint(s.via,0));
          paint.rects.push(run);
        } else if(bg||edge) rect(x+edge,y+edge,width-2*edge,height-2*edge,Math.max(0,r-edge),bg||color(p?.s.backgroundColor,0xffffffff));
        }
        if(s.borderBottomWidth) rect(x,y+height-s.borderBottomWidth,width,s.borderBottomWidth,0,color(s.borderBottomColor,border));
        if(s.borderTopWidth) rect(x,y,width,s.borderTopWidth,0,color(s.borderTopColor,border));
        if(n.type==="Canvas" && n.props.drawRects) {
          // Unlike SVG icons, chart primitives use the full backing resolution.
          n.props.drawRects((a,b,w,h,r,c)=>rect(x+a,y+b,w,h,r,c),width,height);
        } else if(n.type==="Canvas" || n.type==="Image" || n.type==="WebSurface" ||
                  n.type==="Video" || n.type==="Plot" || n.props.__terminal) {
          if(nodes.items)paintIcon(n,(...args)=>{paint.icon=args;});
          else if(paint)paint.custom=()=>paintSurface(n);
          else paintSurface(n);
        }
        const input=n.type==="Input";
        const ink=tint(input&&!n.value?s.placeholderColor:s.color,input?0xff556070:0xff000000);
        let top=y+(input&&!n.props.multiline?Math.floor((height-n.size)/2):2+n.args[8]);
        if(input&&inputId===n.id&&!n.props.__terminal) rect(x,y+height-2,width,2,0,0xff366af6);
        if(!nodes.items && n.lines.length) globalThis.nativeClip?.(...n.visible);
        for(const line of n.lines) {
          const center=s.textAlign==="center"?x+width/2:
            s.textAlign==="right"?x+width-n.args[7]-measure(n.size,line)/2:x+n.left+measure(n.size,line)/2;
          label(center,top,n.size,ink,line);
          if(s.fontWeight==="bold"||s.fontWeight>=600) label(center+1,top,n.size,ink,line);
          top+=n.lineHeight;
        }
        if(paint)submitWidget(n,paint);
        const title=n.props.accessibilityLabel||n.label;
        if(labels && title) labels.push(Math.round(x+width/2)+","+Math.round(y+height/2)+"="+String(title).slice(0,38));
      }
      let overlay=nodes.length;
      for(const n of nodes) if(n.max>0&&n.visible[2]&&n.visible[3]) {
        const [x,y,w,h]=n.box, len=Math.max(14,h*h/(h+n.max));
        if(!nodes.items)globalThis.nativeClip?.(...n.visible);
        const bar=[x+w-4,y+n.offset*(h-len)/n.max,3,len,1,0xffaeb5c0];
        if(nodes.xwin)sendWidget([overlay++,n.id,"View",...n.box,...n.visible,0,"",{rects:[bar],lines:[]}]);
        else nativeRect(...bar);
      }
      if(nodes.items)flushWidgets(w,h,previous);
      else if(nodes.xwin)nativeXwinEnd();
      for(let i=nodes.length-1;i>=0;i--) {
        const n=nodes[i], shader=n.props.__shader;
        if(!shader || shader.kind==="Shader")continue;
        const screen=shader.kind==="ScreenEffect";
        if(!screen && !(n.visible[2]&&n.visible[3]))continue;
        globalThis.nativeClip?.(...(screen?frame:n.visible));
        shader.pass(screen?frame:n.box,n.s.borderRadius||0);
      }
      for(const n of nodes) if(n.viewable) n.props.onViewableItemsChange({viewableItems:n.viewable});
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
  globalThis.scrollAt=(x,y,delta)=>{
    for(const n of targets("scroll",x,y,delta)) {
      if(!inside(n.visible,x,y))continue;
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
  const buttons=()=>nodes.filter(n=>n.props.onPress);
  let drag;
  function cancelDrag(){
    drag?.over?.props.onDragLeave?.();
    drag=null;
  }
  globalThis.dragAt=(x,y,phase)=>{
    if(phase===0||phase===2)classPointer("styleActive","active:",phase===0?x:null,y);
    const hit=nodes?.xwin?nodes[widgetEvent("drag",x,y,phase)]:null;
    if(phase===0){
      cancelDrag();
      if(nodes?.controls && hit?.props.__control==="Slider") {
        drag={x,y,slider:true};
        return;
      }
      const source=nodes?.findLast(n=>(!nodes.xwin||hit===n)&&n.props.dragValue!=null&&inside(n.visible,x,y));
      if(source)drag={x,y,value:source.props.dragValue};
      return;
    }
    if(!drag)return;
    if(!drag.active&&Math.hypot(x-drag.x,y-drag.y)<5){
      if(phase===2)cancelDrag();
      return;
    }
    drag.active=true;
    if(drag.slider) {
      if(hit?.props.__control==="Slider") {
        const [a,b,width,height]=hit.box;
        hit.props.onPress?.({x:x-a,y:y-b,width,height,dragging:phase===1,nativeValue:nativeXwinValue(hit.id)});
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
      const event={value,x:x-a,y:y-b,width,height};
      if(phase===2)next.props.onDrop(event);
      else next.props.onDragOver?.(event);
    }
    if(phase===2)drag=null;
  };
  let hovered;
  globalThis.hoverAt=(x,y)=>{
    classPointer("styleHover","hover:",x,y);
    const target=nodes?.controls ? nodes[widgetEvent("hover",x,y,0)]
      : nodes?.findLast(n=>(n.props.__hover || n.tip) && inside(n.visible,x,y));
    const next=target?.props.__hover||target?.tip?.hover;
    if(hovered===next)return;
    hovered?.(false);
    hovered=next;
    hovered?.(true,target.box);
  };
  globalThis.press=(x,y)=>{
    if(hovered?.tip)hovered(false,null,"press");
    for(const n of targets("press",x,y,0)){
      if(!inside(n.visible,x,y)) continue;
      if(n.type==="Scroll"&&n.max>0)recentScroll=n.scroll;
      if(n.type==="Input"){focusInput(n);return;}
      const control=n.props.desktop?.windowControl;
      if(control){
        const win=modules["nsh/desktop"].currentWindow();
        if(control==="maximize")win.setMode(win.state()?.mode==="normal"?"maximized":"normal");
        else if(control==="close")win.close();
        else if(control==="minimize")win.minimize();
        return 1;
      }
      if(n.props.onPress) {
        focusInput(null);
        focus=buttons().indexOf(n);
        globalThis.nativeLog?.("NSH_PRESS "+(n.props.accessibilityLabel||n.label||n.id)+" "+x+","+y);
        const [a,b,width,height]=n.box;
        const event={x:x-a,y:y-b,width,height};
        if(nodes.controls && stateful.has(n.props.__control)) {
          event.nativeValue=nativeXwinValue(n.id);
          // Controlled fields must reconcile even if the owner rejects a change.
          invalidate();
        }
        if(!nodes.items || inputId>=0 || revision!==nodes.revision || pressScope) {
          n.props.onPress(event);
          return;
        }
        const action=pressScope={};
        try {n.props.onPress(event);} finally {pressScope=null;}
        if(action.owner && !action.blocked && revision===nodes.revision+1) {
          nodes.pendingOwner=action.owner;
          nodes.pendingRevision=revision;
        }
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
  const leftShift = 0xa2, rightShift = 0xa3, control = 0x11;
  globalThis.keyEvent = (value,down,shift,ctrl) => {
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
    if(down && ctrl && (value===11||key==="k"||key==="b")) {
      globalThis.dispatchKey?.("mod+"+(value===11?"k":key));
      invalidate();
      return false;
    }
    const input=nodes[inputId];
    if (input?.type==="Input") {
      if (down && !modifier) {
        if(input.props.__terminal){input.props.__terminal.key(value,ctrl);return false;}
        const p=input.props, text=input.value;
        const char=String.fromCharCode(value);
        p.onKeyPress?.({key:({27:"Escape",13:"Enter",127:"Backspace",8:"Backspace"})[value]||char});
        if(value===27) focusInput(null);
        else if(value===13 && !p.multiline) p.onSubmit?.({value:text});
        else if(!p.readOnly && !p.readonly && !p.disabled && !ctrl) {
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
            if(p.value==null||nodes.xwin) {input.value=next;invalidate();}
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
    if (down && key==="tab") focus = (focus+1) % Math.max(1,buttons().length);
    if (key==="space" || key==="enter") {
      if (down && !repeat && !defaultPrevented) armed.add(key);
      if (!down && armed.delete(key) && !defaultPrevented) buttons()[focus]?.props.onPress();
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
