// UI side of the EWebView bridge. Only serialized strings cross the VM boundary.
globalThis.makeWebView=({signal,h,cleanup})=>function WebView(p){
  const state=signal({history:[],index:-1})(), revision=signal(0);
  const dirty=()=>revision.update(n=>n+1);
  revision(); // Browser paint events update a native surface, not JSX props.
  const bootstrap=`<script>
    window.nsh={postMessage:function(value){alert("nsh:"+String(value))}};
    window.nshListeners=[];
    window.nshReceive=function(value){
      for(var i=0;i<window.nshListeners.length;i++)window.nshListeners[i]({data:value});
    };
    var oldListen=window.addEventListener;
    window.addEventListener=function(type,f){
      if(type==="message")window.nshListeners.push(f);
      else oldListen.call(window,type,f);
    };
  </script>`;
  state.props=p;
  function close(){
    if(state.handle)nativeWeb("close",state.handle);
    state.handle=0;
  }
  cleanup(close);
  const record=url=>{
    if(state.history[state.index]!==url)state.history.splice(++state.index,Infinity,url);
  };
  const status=()=>state.props.onNavigationStateChange?.({url:state.history[state.index],
    title:state.title,loading:state.loading,canGoBack:state.index>0,canGoForward:state.index<state.history.length-1});
  function open(url){
    close();
    const inline=url==="about:blank";
    const html=inline?String(state.props.html):"";
    const source=inline?(/<head[^>]*>/i.test(html)?html.replace(/<head[^>]*>/i,"$&"+bootstrap):bootstrap+html):url;
    state.title="";
    state.loading=true;
    state.handle=nativeWeb("open",0,source,inline?1:state.props.network?2:0);
    status();
    dirty();
  }
  const source=p.html??p.src;
  if(!state.handle||state.source!==source){
    state.source=source;
    const url=p.html!=null?"about:blank":p.src;
    record(url);
    open(url);
  }
  setInterval(()=>{
    if(!state.handle)return;
    const e=nativeWeb("tick",state.handle);
    if(!e)return;
    if(e.message!=null)state.props.onMessage?.({data:e.message});
    if(e.url && state.props.html==null)record(e.url);
    if(e.title!=null)state.title=e.title;
    const loaded=e.paint&&state.loading;
    if(loaded){state.loading=false;state.props.onLoad?.({url:state.history[state.index]});}
    if(loaded||e.url||e.title)status();
    dirty();
  },25);
  p.ref?.({
    postMessage:value=>nativeWeb("eval",state.handle,"window.nshReceive("+JSON.stringify(String(value))+");"),
    reload:()=>open(state.history[state.index]),
    goBack:()=>{if(state.index>0)open(state.history[--state.index]);},
    goForward:()=>{if(state.index<state.history.length-1)open(state.history[++state.index]);}
  });
  return h("WebSurface",{style:p.style,onPress:e=>nativeWeb("click",state.handle,e.x,e.y),
    paint:(...box)=>nativeWeb("paint",state.handle,...box),wheel:delta=>nativeWeb("wheel",state.handle,delta)});
};
