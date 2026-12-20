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
    WebView:["Post to the page","hi #[0-9]+"],
    Video:["Play","0:01"],
    "Drag and drop":["Scout","Scout selected"],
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
    Toolbar:["Strikethrough","Strikethrough: on"],
    Tooltip:["Text","tool text"],
    Tree:["Reveal compose.rs","compose.rs"],
    Stocks:["Pause the market","Resume the market"],
    "AI Chat":["Tell me a short story","lighthouse keeper"],
    Photos:["Refresh","Refreshing"],
    "Block editor":["Next","33 / 34"],
    Styles:["Interactive","Interactive [(]off[)]"],
    Tailwind:["Pressed 0","Pressed 1"],
    Patterns:["Fades while pressed","Fading tile"],
    Animations:["Like","^42 likes$"],
    Gestures:["Click, hold, or slide off","^1$|pressOut · press"],
    Physics:["Coast","Coasts to a stop"],
    "Collapsing header":["Recent","Collapsed"],
    System:["Alert","Your changes were saved"],
    Reactivity:["Mercury","planet: Mercury"],
    Storage:["Note","^Saved$","nsh"],
    Updater:["Check with a UI","No update available"],
    Notifications:["Add one","^1$"],
    Sound:["Play tap","Played tap"],
    "URL scheme":["Open a link","^nsh-gallery://demo/linking"],
    Windows:["Open document","2 open"],
    Tray:["Show icon","Remove icon"],
    "Global shortcut":["Register","Registered"],
    Keyboard:["Start","^focused$"],
    "Standard APIs":["Run Utilities","SHA-256: d740d13d9e0914084173a5a525fe734e4717d4ac6ae8666a39b8511b87f9ff0e"]
  };
  const [name] = sweepPage;
  const [target,expected,keys=""]=scenarios[name];
  const pattern=new RegExp(expected);
  let ready=false, started=false, hit=false, finished=false;
  const oldFrame=inspectGalleryFrame, oldLog=nativeLog;
  const press=globalThis.press, key=globalThis.keyEvent;
  const text=globalThis.nativeText;
  let painted=[];
  globalThis.nativeText=(x,y,size,color,label)=>{
    if(x>232 && y>44 && y<850)painted.push(String(label));
    return text(x,y,size,color,label);
  };
  globalThis.press=(...args)=>{hit=true;return press(...args)};
  globalThis.keyEvent=(...args)=>{hit=true;return key(...args)};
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
    if(!started){
      if(!nodes.some(n=>n.props.accessibilityLabel===name && n.props.accessibilityState?.selected))return;
      if(!visible.length || visible.some(n=>n.label==="Loading…"))return;
      const title=n=>n.props.accessibilityLabel||n.label||n.props.testID||"";
      const options=[];
      for(const n of visible){
        if(!n.props.onPress && n.type!=="Input")continue;
        const titles=[title(n)];
        for(let j=n.id+1;j<nodes.length&&nodes[j].parent>=n.id;j++)titles.push(title(nodes[j]));
        options.push({n,titles:titles.filter(Boolean)});
      }
      const item=options.find(a=>title(a.n)===target) || options.find(a=>a.titles.includes(target)) || options.find(a=>a.titles.some(t=>String(t).startsWith(target)));
      started=true;
      const action={target,expected,keys};
      if(item){
        const [x,y,w,h]=item.n.visible;
        Object.assign(action,{x:Math.round(x+w/2),y:Math.round(y+h/2)});
      } else {
        action.options=options.map(a=>a.titles[0]).slice(0,12).join("|").slice(0,180);
      }
      oldLog("NSH_ACTION "+JSON.stringify(action));
      ready=new Set([...labels,...visible.map(n=>n.label)]);
    } else if(hit){
      const delta=[...new Set(labels.filter(t=>t&&!ready.has(t)))];
      if(delta.length && !globalThis.diagnostic) {
        oldLog("NSH_CHANGED "+JSON.stringify(delta.slice(0,8)).slice(0,230));
        globalThis.diagnostic=true;
      }
      const result=[...visible.map(n=>n.label),...labels].find(t=>t && !ready.has(t) && pattern.test(t));
      if(result){
        oldLog("NSH_RESULT "+JSON.stringify(String(result).slice(0,140)));
        finished=true;
      }
    }
  };
})();
