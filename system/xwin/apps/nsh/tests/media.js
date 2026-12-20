// Exercise control changes across real component replays and timer ticks.
const assert=require("node:assert/strict");
let now=1000,next,painted;
Date.now=()=>now;
delete globalThis.setInterval;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeAdd:()=>next++,
  nativeMeasure:()=>0,nativeCompute(){},nativeBox:()=>[0,0,320,180],
  nativeRect(){},nativeText(){},nativeVideo:index=>{painted=index;return true;}
});
for(const name of ["compiler","api","media","runtime"])require("../res/"+name+".js");
loadApp(`
  import {Video, mount, signal} from "nsh";
  const paused=signal(true);
  globalThis.pause=paused.set;
  function App() {
    return <Video paused={paused()} repeat ref={r=>globalThis.player=r}
      src="https://interactive-examples.mdn.mozilla.net/media/cc0-videos/flower.mp4"
      onProgress={e=>globalThis.progress=e.currentTime} />;
  }
  mount(App);
`, "Player.tsx");
function frame(delta,index){
  next=0;painted=null;
  now+=delta;
  runTimers();
  render(320,180);
  assert.equal(painted,index*100);
}
frame(0,0);
frame(500,0);
pause(false);
frame(0,0);
frame(1000,10);
assert.equal(globalThis.progress,1);
pause(true);
frame(0,10);
frame(2000,10);
player.seek(4.5);
frame(0,45);
player.play();
frame(1000,5);
player.pause();
frame(1000,5);
player.seek(0);
frame(0,0);
