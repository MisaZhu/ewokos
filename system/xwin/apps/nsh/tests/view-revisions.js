// Mutable data, native browser paint and clocks must remain render readers.
const assert=require("node:assert/strict");
let now=100,dirty=false,web=false,next=0;
Date.now=()=>now;
delete globalThis.setInterval;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeAdd:()=>next++,
  nativeFrame:(i,f)=>{if(i===0&&f&15)dirty=true;},
  nativeMeasure:()=>0,nativeCompute(){},nativeBox:()=>[0,0,320,180],
  nativeRect(){},nativeText(){},nativeVideo:()=>true,nativeClip(){},nativeShader(){},
  nativeWeb:op=>op==="open"?1:op==="tick"&&web?{paint:true}:null
});
for(const m of ["compiler","api","media","base","webview","shader","runtime"])require("../res/"+m+".js");
loadApp(`
import {Video, WebView, Shader, View, mount} from "nsh";
import {Editor, RichEditor, createRichEditor} from "nsh/base";
const model=createRichEditor({content:"Hello"});
globalThis.model=model;
mount(()=><View>
  <Editor defaultValue="hello" ref={r=>globalThis.editor=r}/>
  <RichEditor editor={model}/>
  <WebView html="<p>hello</p>"/>
  <Shader source="nsh.time"/>
  <Video paused={true} src="clip.mp4" ref={r=>globalThis.player=r}/>
</View>);
`,"Mutable.tsx");
render(320,180);
function check(name,action){
  dirty=false;
  action();
  assert(dirty,name);
}
check("editor",()=>editor.presentCompletions(0,[{label:"done"}]));
check("rich editor",()=>model.setContent("changed"));
check("play",()=>player.play());
check("pause",()=>player.pause());
check("browser",()=>{web=true;now+=30;runTimers();});
check("shader",()=>{web=false;now+=60;runTimers();});
console.log("View revision scheduling OK");
