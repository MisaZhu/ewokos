// EwokOS single-window NSH host. TSX compiles inside QuickJS; the application
// is evaluated once. A repaint reconciles signal slots in creation order.
(() => {
  // Modules retain state independently of render-time component slots.
  let slots = [], current = null;
  const tree = {slots:[], children:new Map()};
  globalThis.withComponent = (type, props, fn) => {
    const parent=current;
    if (!parent) return fn();
    const name=type.name+":"+(props.key ?? parent.position++);
    if (!parent.children.has(name)) parent.children.set(name,{slots:[],children:new Map()});
    const saved=slots, index=cursor;
    current=parent.children.get(name);
    current.position=0; current.cleanIndex=0; current.frame=frame;
    slots=current.slots; cursor=0;
    try { return fn(); } finally { current=parent; slots=saved; cursor=index; }
  };
  let listener=null, frame=0;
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
  let cursor, root, nodes, focus = 0;
  function signal(initial) {
    const slot = cursor++;
    if (!slots[slot]) {
      const id = nativeSignal(), owner=current, created=frame;
      let value = initial, initialized=false;
      const readers=new Set();
      const read = () => {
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
    for (const [id,t] of [...timers]) if(now>=t.when && timers.has(id)){
      if(t.repeat)t.when=now+t.delay;
      else timers.delete(id);
      t.fn();
    }
  };
  if (!globalThis.setInterval) {
    globalThis.setInterval=(f,ms)=>{
      if (!current) return schedule(f,ms,true);
      const slot=cursor++;
      if (!slots[slot]) {
        const id=schedule(f,ms,true);
        slots[slot]={id};
        (current.intervals ||= []).push(id);
      }
      return slots[slot].id;
    };
    globalThis.setTimeout=(f,ms)=>schedule(f,ms,false);
    globalThis.clearInterval=globalThis.clearTimeout=id=>timers.delete(id);
    globalThis.performance={now:()=>Date.now()};
  }
  let modules;
  const mount = component => { root = component; };
  const cache = new Map();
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
          local,exports,h,Each,Fragment,If,{url:"file:///apps/nsh/res/"+name});
      } finally { slots=prior;cursor=pos;current=owner; }
      return exports;
    } catch (error) {
      cache.delete(name);
      throw error;
    }
  }
  function require(name, from) {
    if (Object.hasOwn(modules,name)) return modules[name];
    if (name === "nsh") return {View, Text, signal, mount, Each};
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
    if (globalThis.makePlot) modules["nsh/base/plot"]=makePlot(modules.nsh);
    execute(name,source);
    if (!root) throw Error("Missing mount()");
    const paint=makeRenderer(0);
    globalThis.render=(w,h)=>{
      frame++;
      current=tree;current.position=0;slots=tree.slots;
      try { paint(w,h); } finally {current=null;sweep(tree);}
    };
  };
  function flatten(value) {
    if (Array.isArray(value)) return value.map(flatten).join("");
    if (typeof value === "function") return flatten(value());
    if (value?.type === Text) return flatten(value.props.children);
    return value == null || typeof value === "boolean" ? "" : String(value);
  }
  const align = v => Math.max(0, ["", "flex-start", "center", "flex-end",
    "space-between", "space-around", "space-evenly"].indexOf(v));
  function color(hex, fallback) {
    return /^#[0-9a-f]{6}$/i.test(hex) ? parseInt(hex.slice(1),16) | 0xff000000 : fallback;
  }
  function visit(node, parent, available) {
    if (node == null || typeof node === "boolean") return;
    if (Array.isArray(node)) return node.forEach(n => visit(n,parent,available));
    if (typeof node === "function") return visit(node(),parent,available);
    const {type, props} = node;
    if (typeof type === "function") return visit(type(props),parent,available);
    if (type === Window) return visit(props.children,parent,available);
    if (type !== Text && type !== View) throw Error("Unsupported element " + type);
    const s = props.style || {}, p = s.padding || 0;
    const px = s.paddingHorizontal ?? p, py = s.paddingVertical ?? p;
    const left = s.paddingLeft ?? px, right = s.paddingRight ?? px;
    const width = Math.max(1, (s.width || available) - left - right);
    const size = Math.max(8, Math.min(128,s.fontSize || 16));
    const label = type === Text ? flatten(props.children) : "";
    const lines = [];
    let tw = 0;
    if (label) {
      for (const paragraph of label.split("\n")) {
        let line = "";
        for (const word of paragraph.split(" ")) {
          const joined = line ? line + " " + word : word;
          if (line && nativeMeasure(size,joined) > width) {
            lines.push(line);
            line = word;
          } else line = joined;
        }
        lines.push(line);
      }
      for (const line of lines) tw = Math.max(tw,nativeMeasure(size,line));
    }
    const id = nativeAdd(parent, +(s.flexDirection === "row"), align(s.alignItems),
      align(s.justifyContent), s.flex || 0, s.gap || 0, left, right,
      s.paddingTop ?? py, s.paddingBottom ?? py, s.width || 0, s.height || 0,
      tw, (size + 4) * lines.length);
    nodes.push({id,props,s,label,lines,size,tw});
    if (type === View) visit(props.children,id,width);
  }
  function makeRenderer(start) {
    return (w,h) => {
      cursor = start;
      nodes = [];
      visit(root,-1,w);
      nativeCompute(w,h);
      for (const n of nodes) {
        const [x,y,width,height] = n.box = nativeBox(n.id);
        const bg = color(n.s.backgroundColor,0);
        if (bg) nativeRect(x,y,width,height,n.s.borderRadius || 0,bg);
        let top = y + 2;
        for (const line of n.lines) {
          const center = x + nativeMeasure(n.size,line)/2;
          const ink = color(n.s.color,0xff000000);
          nativeText(center,top,n.size,ink,line);
          if (n.s.fontWeight === "bold") nativeText(center+1,top,n.size,ink,line);
          top += n.size + 4;
        }
      }
    };
  }
  const buttons = () => nodes.filter(n => n.props.onPress);
  globalThis.press = (x,y) => {
    for (const n of buttons().reverse()) {
      const [a,b,w,h] = n.box;
      if (x>=a && y>=b && x<a+w && y<b+h) {
        focus = buttons().indexOf(n);
        n.props.onPress();
        return;
      }
    }
  };
  // xim_none sets modifier fields only on the modifier's own press.
  // Keep both shifts distinct (ewoksys/keydef.h), even across auto-repeat.
  const held = new Set(), armed = new Set();
  const leftShift = 0xa2, rightShift = 0xa3, control = 0x11;
  globalThis.keyEvent = (value,down,shift,ctrl) => {
    const key = ({9:"tab",13:"enter",17:"ctrl",27:"escape",32:"space",162:"shift",163:"shift"})[value]
      || String.fromCharCode(value).toLowerCase();
    const modifier = key === "shift" || key === "ctrl";
    const physical = modifier ? value : key;
    const repeat = !!down && held.has(physical);
    if (modifier && (repeat || (!down && !held.has(physical)))) return false;
    if (down) held.add(physical);
    else held.delete(physical);
    shift = held.has(leftShift) || held.has(rightShift) || (!modifier && !!shift);
    ctrl = held.has(control) || (!modifier && !!ctrl);
    const captured = spec => nodes.some(n => n.props.captureKeys?.includes(spec));
    const prefix = (ctrl?"ctrl+":"") + (shift?"shift+":"");
    const defaultPrevented = captured(prefix + key);
    // A captured chord cancels activation permanently for this press,
    // even if Shift is released before Space or Space repeats afterwards.
    for (const button of armed)
      if (captured(prefix + button)) armed.delete(button);
    const modifiers = {shift,control:ctrl,alt:false,platform:false};
    const code = value === leftShift ? "ShiftLeft" : value === rightShift ? "ShiftRight"
      : key.length === 1 ? "Key"+key.toUpperCase() : key[0].toUpperCase()+key.slice(1);
    for (const n of nodes)
      n.props[down?"onKeyDown":"onKeyUp"]?.({key,code,defaultPrevented,modifiers,repeat});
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
