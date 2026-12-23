// One QuickJS runtime shares application signals across all xserverd surfaces.
globalThis.installDesktop=(modules,{h,Window,signal,activate,release,stateDependency})=>{
  const host=nativeDesktop, surfaces=new Map(), keys=new Map(), revision=signal(0);
  const notify=()=>revision.update(n=>n+1);
  // Captured children, tray icons and notification text live outside
  // the signal graph. Their own surface must refresh even if no other
  // window reads the desktop revision.
  const refresh=win=>globalThis.nativeFrame?.(win.index,1);
  const bounds=([x,y,width,height])=>({origin:{x,y},size:{width,height}});
  const displays=()=>{
    const area=bounds(host("display",0));
    return [{name:"EwokOS",bounds:area,visibleBounds:area,scaleFactor:1}];
  };
  let current, tray, menu;
  const stateChanges=new Map();
  function make(index,id,component,options){
    const listeners=new Map(), dependency=stateDependency?.();
    // Closed numeric slots can be reused before delayed callbacks run.
    const send=(op,...args)=>surfaces.get(index)===win ? host(op,index,...args) : undefined;
    const win={
      id,index,component,options,main:index===0,
      on(name,f){
        if(!listeners.has(name))listeners.set(name,new Set());
        const handlers=listeners.get(name);handlers.add(f);
        return ()=>handlers.delete(f);
      },
      emit(name,data){for(const f of listeners.get(name)||[])f(data);},
      state(){
        if(surfaces.get(index)!==win)return null;
        dependency?.read();
        const info=dependency ? host("state",index,1) : host("state",index);
        return info?{bounds:bounds(info),focused:!!info[4],visible:!!info[5],minimized:!info[5],
          mode:globalThis.nativeWayland && info[6]===2?"fullScreen":info[6]===1?"maximized":"normal",scaleFactor:1,display:displays()[0]}:null;
      },
      focus:()=>send("focus"), close:()=>send("close"),
      minimize:()=>send("hide"), restore:()=>send("focus"),
      setMode:mode=>send("max",mode==="normal"?0:globalThis.nativeWayland && mode==="fullScreen"?2:1),
      requestAttention:()=>send("focus"),
      set(props){
        if(surfaces.get(index)!==win)return;
        Object.assign(options,props);
        if(props.title!=null)send("title",String(props.title));
      },
      setBounds({origin={},size={}}){
        const old=win.state()?.bounds;
        if(old)send("bounds",origin.x??old.origin.x,origin.y??old.origin.y,
          size.width??old.size.width,size.height??old.size.height);
      },
      center(){
        const {origin,size}=displays()[0].visibleBounds, box=win.state()?.bounds;
        if(box)win.setBounds({origin:{x:origin.x+(size.width-box.size.width)/2,y:origin.y+(size.height-box.size.height)/2}});
      }
    };
    if(dependency)stateChanges.set(win,dependency.changed);
    surfaces.set(index,win);
    return win;
  }
  current=make(0,"main",null,{});
  const get=id=>[...surfaces.values()].find(w=>w.id===id);
  function open(component,options={}){
    let index=1;
    while(surfaces.has(index))index++;
    const {id="window-"+index,title=id,defaultSize={},defaultPosition:pos,kind}=options;
    const old=get(id);
    if(old)return old;
    const area=displays()[0].visibleBounds;
    const w=defaultSize.width||460,h=defaultSize.height||420;
    const x=pos?.x??area.origin.x+(area.size.width-w)/2;
    const y=pos?.y??area.origin.y+(area.size.height-h)/2;
    let flags=kind==="popup"||options.frame==="none"?3:0;
    if(kind==="popup"||options.level==="floating")flags|=32;
    if(kind==="tray")flags=3|16|32;
    const relation=globalThis.nativeWayland?[get(options.parent)?.index??0,options.modal?1:0]:[];
    if(!host("open",index,title,x,y,w,h,flags,...relation))throw Error("Cannot create xserverd window");
    const win=make(index,id,component,options);
    notify();
    return win;
  }
  function DesktopWindow(props){
    if(!props.id || props.id==="main")return props.renderer
      ? h(Window,{renderer:props.renderer},props.children) : props.children;
    const old=get(props.id);
    if(props.open===false)old?.close();
    else if(!old)open(()=>props.children,props);
    else {old.component=()=>props.children;old.options=props;refresh(old);}
    return null;
  }
  DesktopWindow.open=open;
  DesktopWindow.get=get;
  const Tray={
    set(value){
      tray=value;
      const old=get("@tray");
      if(!tray){old?.close();get("@menu")?.close();return;}
      const area=displays()[0].visibleBounds;
      if(old)refresh(old);
      else open(()=>h("View",{style:{flex:1,backgroundColor:"#344265",alignItems:"center",justifyContent:"center"},
        onPress:()=>tray?.onClick?.({bounds:get("@tray").state().bounds})},
        h("Image",{src:tray?.icon,style:{width:26,height:26}})),
        {id:"@tray",title:tray.tooltip,kind:"tray",defaultSize:{width:36,height:36},
          defaultPosition:{x:area.origin.x+area.size.width-56,y:area.origin.y+40}});
      notify();
    }
  };
  function showMenu(items){
    if(!items?.length)return;
    const icon=get("@tray").state().bounds;
    const render=items=>items.flatMap(item=>item.submenu?render(item.submenu):item.label?
      [h("View",{__control:"MenuItem",__text:item.label,style:{padding:9},onPress:()=>{get("@menu")?.close();item.onSelect?.();}},
        h("Text",{style:{fontSize:14,color:"#193455"}},(item.checked?"✓ ":"")+item.label))]:[]);
    const rows=render(items);
    open(()=>h("View",{__control:"Menu",style:{flex:1,backgroundColor:"#f7f9ff"}},rows),{id:"@menu",kind:"popup",
      defaultPosition:{x:icon.origin.x-142,y:icon.origin.y+38},defaultSize:{width:178,height:rows.length*38}});
  }
  // Guest-local, session-scoped notifications. No outbound service or
  // persistence. An explicit response in a separate window grants permission.
  const notifications=modules.nsh.Notifications;
  let permission="default",asking;
  const messages=new Map();
  const line=(text,size=14)=>h("Text",{style:{fontSize:size,color:"#142541",numberOfLines:2}},text);
  const button=(label,action)=>h("View",{accessibilityLabel:label,onPress:action,
    style:{backgroundColor:"#dce9ff",paddingHorizontal:15,paddingVertical:8,borderRadius:7}},line(label));
  const card={flex:1,backgroundColor:"#f5f8ff",padding:14,borderRadius:10,gap:8};
  Object.assign(notifications,{
    permission:async()=>permission,
    requestPermission(){
      if(permission!=="default")return Promise.resolve(permission);
      if(asking)return asking;
      asking=new Promise(resolve=>{
        const choose=answer=>{
          permission=answer;
          resolve(answer);
          win.close();
          notify();
        };
        const win=open(()=>h("View",{style:card},
          line("Allow local notifications?",18),line("Only for this Gallery session."),
          h("View",{style:{flexDirection:"row",gap:12}},
            button("Deny",()=>choose("denied")),button("Allow",()=>choose("granted")))),
          {id:"@permission",title:"Native Shell",defaultSize:{width:340,height:138}});
        win.on("close",()=>{resolve(permission);asking=null;});
        win.focus();
      });
      return asking;
    },
    async show({id,title,body}){
      if(permission!=="granted")return false;
      const key="@notification:"+id;
      let message=messages.get(key);
      if(!message){
        const {origin,size}=displays()[0].visibleBounds;
        const occupied=new Set([...messages.values()].map(m=>m.slot));
        let slot=0;
        while(occupied.has(slot))slot++;
        if((slot+1)*110+80>size.height)return false;
        message={slot};
        const press=()=>{
          notifications.emit("press",{id});
          notifications.close(id);
        };
        const win=open(()=>h("View",{style:card,onPress:press,accessibilityLabel:"Open notification"},
          h("View",{style:{flexDirection:"row",alignItems:"center",justifyContent:"space-between"}},
            line(message.title,18),button("Dismiss",()=>notifications.close(id))),line(message.body)),
          {id:key,kind:"tray",defaultSize:{width:350,height:104},
            defaultPosition:{x:origin.x+size.width-366,y:origin.y+80+slot*110}});
        win.on("close",()=>messages.delete(key));
        messages.set(key,message);
      }
      message.title=String(title??"");
      message.body=String(body??"");
      refresh(get(key));
      notify();
      return true;
    },
    close(id){
      const win=get("@notification:"+id);
      win?.close();
      return !!win;
    },
    setBadge(count){
      const old=get("@badge");
      if(!(count>0)){old?.close();return true;}
      const {origin,size}=displays()[0].visibleBounds;
      const content=()=>h("View",{style:{flex:1,backgroundColor:"#ac2541",justifyContent:"center",alignItems:"center"}},
        h("Text",{style:{color:"#ffffff",fontSize:16}},String(count)));
      if(old){old.component=content;refresh(old);}
      else open(content,{id:"@badge",kind:"tray",defaultSize:{width:42,height:32},
        defaultPosition:{x:origin.x+size.width-108,y:origin.y+42}});
      notify();
      return true;
    }
  });
  const GlobalShortcut={
    async register(chord,fn){
      const key=/^ctrl\+alt\+([a-z])$/i.exec(chord)?.[1]?.toLowerCase().charCodeAt(0);
      if(!key||keys.has(key)||!host("shortcut",0,key))return false;
      keys.set(key,fn);
      return true;
    },
    unregister(chord){
      const key=/^ctrl\+alt\+([a-z])$/i.exec(chord)?.[1]?.toLowerCase().charCodeAt(0);
      if(keys.delete(key))host("shortcut",0,-key);
    },
    unregisterAll(){for(const key of keys.keys())host("shortcut",0,-key);keys.clear();}
  };
  globalThis.desktopEvent=(index,event)=>{
    const win=surfaces.get(index);
    if(!win)return;
    if(!event){current=win;activate(index,win.component);}
    else if(event===1){
      if(current===win){current=surfaces.get(0);activate(0);}
      surfaces.delete(index);release(index);
      stateChanges.get(win)?.();
      stateChanges.delete(win);
      win.emit("close");
      win.options.onOpenChange?.({open:false,reason:"close"});notify();
    }
    else if(event===4)stateChanges.get(win)?.();
    else if(event===2 && win.options.kind==="popup"){
      win.options.onOpenChange?.({open:false,reason:"blur"});win.close();
    }else if(event===3 && win.id==="@tray")showMenu(tray?.menu);
    else if(event>=97)keys.get(event)?.();
  };
  modules["nsh/desktop"]={
    Window:DesktopWindow,Tray,GlobalShortcut,isAvailable:true,titleBar:()=>({height:0}),
    currentWindow:()=>current,windowState:()=>current.state(),displays,
    windows:()=>{revision();return [...surfaces.values()].filter(w=>!w.id.startsWith("@"));},
    Application:{on:(name,f)=>surfaces.get(0).on(name,f),
      quit(){const main=surfaces.get(0);main.emit("quit");main.close();},
      cancelQuitRequest:()=>surfaces.get(0).focus()},
    Menu:{setApplicationMenu(items){menu=items;},getApplicationMenu:()=>menu}
  };
};
