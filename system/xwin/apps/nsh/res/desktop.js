// One QuickJS runtime shares application signals across all xserverd surfaces.
globalThis.installDesktop=(modules,{h,Window,signal,activate,release})=>{
  const host=nativeDesktop, surfaces=new Map(), keys=new Map(), revision=signal(0);
  const notify=()=>revision.update(n=>n+1);
  const bounds=([x,y,width,height])=>({origin:{x,y},size:{width,height}});
  const displays=()=>{
    const area=bounds(host("display",0));
    return [{name:"EwokOS",bounds:area,visibleBounds:area,scaleFactor:1}];
  };
  let current, tray, menu;
  function make(index,id,component,options){
    const listeners=new Map();
    const win={
      id,index,component,options,main:index===0,
      on(name,f){
        if(!listeners.has(name))listeners.set(name,new Set());
        const handlers=listeners.get(name);handlers.add(f);
        return ()=>handlers.delete(f);
      },
      emit(name,data){for(const f of listeners.get(name)||[])f(data);},
      state(){
        const info=host("state",index);
        return info?{bounds:bounds(info),focused:!!info[4],visible:!!info[5],minimized:!info[5],
          mode:info[6]?"maximized":"normal",scaleFactor:1,display:displays()[0]}:null;
      },
      focus:()=>host("focus",index), close:()=>host("close",index),
      minimize:()=>host("hide",index), restore:()=>host("focus",index),
      setMode:mode=>host("max",index,mode==="normal"?0:1),
      requestAttention:()=>host("focus",index),
      set(props){
        Object.assign(options,props);
        if(props.title!=null)host("title",index,String(props.title));
      },
      setBounds({origin={},size={}}){
        const old=win.state()?.bounds;
        if(old)host("bounds",index,origin.x??old.origin.x,origin.y??old.origin.y,
          size.width??old.size.width,size.height??old.size.height);
      },
      center(){
        const {origin,size}=displays()[0].visibleBounds, box=win.state()?.bounds;
        if(box)win.setBounds({origin:{x:origin.x+(size.width-box.size.width)/2,y:origin.y+(size.height-box.size.height)/2}});
      }
    };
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
    if(!host("open",index,title,x,y,w,h,flags))throw Error("Cannot create xserverd window");
    const win=make(index,id,component,options);
    notify();
    return win;
  }
  function DesktopWindow(props){
    if(!props.id || props.id==="main")return props.children;
    const old=get(props.id);
    if(props.open===false)old?.close();
    else if(!old)open(()=>props.children,props);
    else {old.component=()=>props.children;old.options=props;}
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
      if(!old)open(()=>h("View",{style:{flex:1,backgroundColor:"#344265",alignItems:"center",justifyContent:"center"},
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
      [h("View",{style:{padding:9},onPress:()=>{get("@menu")?.close();item.onSelect?.();}},
        h("Text",{style:{fontSize:14,color:"#193455"}},(item.checked?"✓ ":"")+item.label))]:[]);
    const rows=render(items);
    open(()=>h("View",{style:{flex:1,backgroundColor:"#f7f9ff"}},rows),{id:"@menu",kind:"popup",
      defaultPosition:{x:icon.origin.x-142,y:icon.origin.y+38},defaultSize:{width:178,height:rows.length*38}});
  }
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
      surfaces.delete(index);release(index);win.emit("close");
      win.options.onOpenChange?.({open:false,reason:"close"});notify();
    }
    else if(event===2 && win.options.kind==="popup"){
      win.options.onOpenChange?.({open:false,reason:"blur"});win.close();
    }else if(event===3 && win.id==="@tray")showMenu(tray?.menu);
    else if(event>=97)keys.get(event)?.();
  };
  modules["nsh/desktop"]={
    Window:DesktopWindow,Tray,GlobalShortcut,isAvailable:true,titleBar:()=>({height:0}),
    currentWindow:()=>current,windowState:()=>current.state(),displays,
    windows:()=>{revision();return [...surfaces.values()].filter(w=>w.id!=="@tray"&&w.id!=="@menu");},
    Application:{on:(name,f)=>surfaces.get(0).on(name,f),
      quit(){const main=surfaces.get(0);main.emit("quit");main.close();},
      cancelQuitRequest:()=>surfaces.get(0).focus()},
    Menu:{setApplicationMenu(items){menu=items;},getApplicationMenu:()=>menu}
  };
};
