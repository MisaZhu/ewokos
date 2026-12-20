// Runs inside the disposable QEMU image. Observe the official lazy boundary,
// sidebar selection, module reads and visible nodes without changing TSX.
(() => {
  const [name, module] = globalThis.sweepPage;
  let emitted = false, loaded = false, pending = false, error = "";
  const run = globalThis.withComponent, log = globalThis.nativeLog;
  const read = globalThis.nativeModule, files = new Set();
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
        visible:visible.length,title:String(text[0]||"").slice(0,32)}));
    }
    loaded = pending = false;
    error = "";
  };
})();
