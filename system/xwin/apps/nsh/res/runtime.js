// EwokOS single-window NSH host. TSX compiles inside QuickJS; the application
// is evaluated once. A repaint reconciles signal slots in creation order.
(() => {
  const slots = [];
  let cursor, root, nodes, focus = 0;
  function signal(initial) {
    const slot = cursor++;
    if (!slots[slot]) {
      const id = nativeSignal();
      let value = initial;
      const read = () => value;
      read.set = next => {
        if (!Object.is(next, value)) {
          value = next;
          nativeTouch(id);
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
  const mount = component => { root = component; };
  const cache = new Map();
  function execute(name, source) {
    const exports = {};
    // Publish unfinished exports before evaluation to support cycles.
    cache.set(name, exports);
    try {
      const local = request => require(request,name);
      new Function("require","exports","h","Each","Fragment",compileTSX(source))(
        local,exports,h,Each,Fragment);
      return exports;
    } catch (error) {
      cache.delete(name);
      throw error;
    }
  }
  function require(name, from) {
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
    return {type, props: {...props, children: children.length === 1 ? children[0] : children}};
  }
  globalThis.loadApp = (source, name) => {
    cursor = 0;
    execute(name,source);
    if (!root) throw Error("Missing mount()");
    globalThis.render = makeRenderer(cursor);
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
