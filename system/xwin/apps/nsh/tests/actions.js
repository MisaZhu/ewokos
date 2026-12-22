// A run passes only when QMP input reached the mounted window and the
// expected new output was absent before the action. Select by semantics
// rather than desktop pixel positions. This observer does not fire handlers.
(() => {
  const scenarios = {
    Text:["By continuing","the sentence"],
    Image:["Reload","^2$"],
    Scroll:["Tile 1","zoomed in"],
    List:["Sections","Ada Lovelace"],
    Canvas:["Idle","2,?304 rpm"],
    Shader:["2×","selected: 2×"],
    WebView:["Post to the app","hello from the page"],
    Video:["Play","0:01"],
    "Drag and drop":["Scout","Scout moved to Research"],
    Accordion:["When will my order ship","FAQ: all closed"],
    Avatar:["JL","Jason Lee: away|1 online"],
    Button:["Save","pressed Save"],
    Carousel:["Step 1:","Onboarding: step 1"],
    Checkbox:["−","Select all: true"],
    Collapsible:["Storage","120 GB"],
    ColorPicker:["Fill color saturation","Picked #"],
    Combobox:["Topics","Search|Animation"],
    Command:["Search files","No file matches","zzq"],
    DataTable:["Go to row 500000","Tesla 500000"],
    DatePicker:["Due date","^‹$"],
    Dialog:["Delete note","Delete “Launch notes”"],
    DiffView:["Long lines","Show 6 lines"],
    Dock:["Toggle files","Left dock: Files, 200 pt, closed"],
    Editor:["/** An order","shop. [*]/zzz","zzz"],
    EmojiPicker:["🎉 4","🎉 [35]"],
    HoverCard:["mention-mira","Design lead"],
    Input:["Search cities","London · United Kingdom","london"],
    Link:["external","1 visited"],
    Menu:["File","New document"],
    NavStack:["Full screen","Close with the button"],
    NumberInput:["−","Seats: 1"],
    OtpInput:["Show digits","PIN: digits shown"],
    Pagination:["2","Result 11:"],
    Plot:["Pause","PAUSED"],
    Popover:["Share","3 people have access"],
    Progress:["Send","Upload: started"],
    Radio:["Free","Continue with Free"],
    Resizable:["Hide the console","Show the console"],
    RichEditor:["Heading 2","^## Release notes"],
    Select:["Sort by","Oldest first"],
    Sheet:["Filters","Relevance"],
    Slider:["Volume","Volume: [0-9]"],
    SplitView:["Starred","Brand colors, final"],
    Switch:["Notifications","Notifications: off"],
    Tabs:["Activity","Tab: Activity"],
    Terminal:["Terminal","^hello$","echo hello\n"],
    TextView:["HTML","An article page"],
    Toast:["Save changes","Changes saved"],
    Toggle:["Bold","Bold: off"],
    Toolbar:["Bold","Bold: (on|off)"],
    Tooltip:["Default","^After half a second$"],
    Tree:["Reveal compose.rs","compose.rs"],
    Stocks:["Pause the market","Resume the market"],
    "AI Chat":["Load a long conversation","Switchback Society"],
    Photos:["Refresh","Refreshing"],
    "Block editor":["Next","33 / 34"],
    Styles:["Interactive","Interactive [(]off[)]"],
    Tailwind:["Pressed 0","Pressed 1"],
    Patterns:["Fades while pressed","Fading tile"],
    Animations:["Like","^42 likes$"],
    Gestures:["Click, hold, or slide off","^1$|pressOut · press"],
    Physics:["Coast","Coasts to a stop"],
    "Collapsing header":["page","Recent: 15px in 44px header"],
    System:["Alert","Your changes were saved"],
    Reactivity:["Mercury","planet: Mercury"],
    Storage:["Note","^Saved$","nsh"],
    Updater:["Check with a UI","No update available"],
    Notifications:["Allow notifications","^Pressed chat:ada$"],
    Sound:["Play tap","NSH_SOUND name=tap[.]wav frames=([1-9][0-9]*) written=([1-9][0-9]*) peak=([1-9][0-9]*)"],
    "URL scheme":["Open a link","^nsh-gallery://demo/linking"],
    Windows:["Open document","2 open"],
    Tray:["Show icon","^Update$"],
    "Global shortcut":["Register","^Registered$"],
    Keyboard:["Start","Held: →"],
    "Standard APIs":["Run Utilities","SHA-256: d740d13d9e0914084173a5a525fe734e4717d4ac6ae8666a39b8511b87f9ff0e"]
  };
  const [name] = sweepPage;
  const [target,expected,keys=""]=scenarios[name];
  const pattern=new RegExp(expected);
  let ready=new Set(), started=false, hit=false, finished=false;
  const oldFrame=inspectGalleryFrame, oldLog=nativeLog;
  const press=globalThis.press, key=globalThis.keyEvent;
  const text=globalThis.nativeText;
  let painted=[];
  globalThis.nativeText=(x,y,size,color,label)=>{
    if(x>232 && y>44 && y<850)painted.push(String(label));
    return text(x,y,size,color,label);
  };
  // Widget++ consumes text runs without calling the legacy nativeText ABI.
  const widget=globalThis.nativeXwinNode;
  if(widget)globalThis.nativeXwinNode=(...args)=>{
    const result=widget(...args);
    for(const [x,y,,,label] of args[13]?.lines||[])
      if(x>232 && y>44 && y<850)painted.push(String(label));
    return result;
  };
  const observed=new WeakSet();
  if(name==="Notifications")globalThis.inspectSecondaryFrame=(win,nodes)=>{
    if(!observed.has(win)){
      observed.add(win);
      win.on("close",()=>oldLog("NSH_NOTICE_CLOSED "+win.id));
    }
    const info=win.state();
    if(!info?.visible)return;
    const {x,y}=info.bounds.origin;
    const label=win.id==="@permission"?"Allow":"Open notification";
    const item=nodes.find(n=>n.props.onPress&&n.props.accessibilityLabel===label);
    if(!item)return;
    const [dx,dy,w,h]=item.visible;
    const body=nodes.filter(n=>n.label).map(n=>n.label).join(" ");
    oldLog("NSH_NOTICE "+JSON.stringify({id:win.id,index:win.index,x:x+Math.round(dx+w/2),y:y+Math.round(dy+h/2),body}));
  };
  const drag=globalThis.dragAt;
  globalThis.dragAt=(...args)=>{if(name==="Drag and drop"&&args[2]===2)hit=true;return drag(...args)};
  const hover=globalThis.hoverAt;
  globalThis.hoverAt=(...args)=>{if(started&&(name==="HoverCard"||name==="Tooltip"))hit=true;return hover(...args)};
  const scroll=globalThis.scrollAt;
  globalThis.scrollAt=(...args)=>{hit=true;return scroll(...args)};
  globalThis.press=(...args)=>{hit=true;return press(...args)};
  globalThis.keyEvent=(...args)=>{
    hit=true;
    if(args[1] && globalThis.sweepXwin)oldLog("NSH_KEY "+args[0]);
    return key(...args);
  };
  // The sweep observer holds the original logger, so check selected row here too.
  globalThis.inspectGalleryFrame=nodes=>{
    oldFrame(nodes);
    const labels=painted;
    // The result may be a status message lower in the scrollable content.
    // Read mounted text and accessibility state, excluding the sidebar.
    for(const n of nodes)if(n.box[0]>=232 || name==="System") {
      if(n.label)labels.push(n.label);
      const a=n.props.accessibilityLabel;
      if(a)labels.push(a);
      if(n.props.accessibilityState?.selected)labels.push("selected: "+(a||n.label));
    }
    painted=[];
    if(finished)return;
    const visible=nodes.filter(n=>n.visible[0]>=232 && n.visible[1]>=44 && n.visible[2]&&n.visible[3]);
    if(name==="Collapsing header"){
      const header=nodes.find(n=>n.props.testID==="header");
      const recent=visible.find(n=>n.label==="Recent");
      if(recent&&header)labels.push("Recent: "+recent.size+"px in "+header.visible[3]+"px header");
    }
    if(name==="Keyboard"){
      const i=nodes.findIndex(n=>n.label==="Held");
      if(i>=0)labels.push("Held: "+nodes.slice(i+1).find(n=>n.label)?.label);
    }
    if(!hit){
      if(!nodes.some(n=>n.props.accessibilityLabel===name && n.props.accessibilityState?.selected))return;
      if(!visible.length || visible.some(n=>n.label==="Loading…"))return;
      const title=n=>n.props.accessibilityLabel||n.label||n.props.testID||"";
      const options=[];
      for(const n of visible){
        if(!n.props.onPress && n.type!=="Input" && !(n.type==="Scroll"&&n.props.testID===target))continue;
        const titles=[title(n)];
        for(let j=n.id+1;j<nodes.length&&nodes[j].parent>=n.id;j++)titles.push(title(nodes[j]));
        options.push({n,titles:titles.filter(Boolean)});
      }
      const item=name==="Collapsing header"?{n:nodes.find(n=>n.props.testID==="page")}:name==="WebView"?options.find(a=>a.n.type==="WebSurface"):options.find(a=>title(a.n)===target) || options.find(a=>a.titles.includes(target)) || options.find(a=>a.titles.some(t=>String(t).startsWith(target)));

      const action={target,expected,keys};
      if(item?.n){
        const [x,y,w,h]=item.n.visible;
        Object.assign(action,{x:Math.round(x+w/2),y:Math.round(y+h/2)});
      } else {
        action.options=options.map(a=>a.titles[0]).slice(0,12).join("|").slice(0,180);
      }
      if(name==="Notifications"){
        for(const label of ["Show","Replace","Remove"]){
          const [x,y,w,h]=options.find(a=>title(a.n)===label)?.n.visible||[];
          if(w&&h)action[label]=[740+Math.round(x+w/2),367+Math.round(y+h/2)];
        }
      }
      if(name==="WebView"&&item)Object.assign(action,{x:item.n.box[0]+86,y:item.n.box[1]+99});
      if(name==="Collapsing header")action.hold="down";
      if(name==="Keyboard")action.hold="right";
      if(name==="HoverCard"||name==="Tooltip")action.hover=true;
      if(name==="Drag and drop"){
        const dest=visible.find(n=>n.props.testID==="category-Research");
        if(dest){
          const [x,y,w,h]=dest.visible;
          action.drop={target:"Research",x:Math.round(x+w/2),y:Math.round(y+h/2)};
        }else delete action.x;
      }
      action.before=labels.filter(t=>t && pattern.test(t)).slice(0,3).map(t=>String(t).slice(0,80));
      const json=JSON.stringify(action);
      if(json!==started)oldLog("NSH_ACTION "+json);
      started=json;
      ready=new Set([...labels,...visible.map(n=>n.label)]);
    } else if(hit){
      const delta=[...new Set(labels.filter(t=>t&&!ready.has(t)))];
      if(delta.length && !globalThis.diagnostic) {
        oldLog("NSH_CHANGED "+JSON.stringify(delta.slice(0,8)).slice(0,230));
        globalThis.diagnostic=true;
      }
      const result=[...visible.map(n=>n.label),...labels].find(t=>t && !ready.has(t) && pattern.test(t));
      if(result){
        if(globalThis.__work)oldLog("NSH_WORK "+JSON.stringify(globalThis.__work));
        if(globalThis.sweepStats)oldLog("NSH_REDRAW "+JSON.stringify(sweepStats(nodes)));
        oldLog("NSH_RESULT "+JSON.stringify(String(result).slice(0,140)));
        finished=true;
      }
    }
  };
})();
