import { Button, Canvas, Text, View, mount, signal, windowSize } from "nsh";
import { Window, currentWindow } from "nsh/desktop";
import { boardPaint, intersection, stone } from "./Board";
import { chooseMove, winningLine } from "./engine";

const ink = "#193f36", jade = "#16755d", muted = "#64756a", ivory = "#faf8ef";
const empty = () => Array(225).fill(0);
let titled = false;
function App() {
  if (!titled) {
    currentWindow?.()?.set({title:"Gomoku"});
    titled = true;
  }
  const moves = signal<number[]>([]), human = signal(1), level = signal(1);
  const hint = signal(-1), pending = signal(0), timer = signal(0);
  const history = moves(), count = history.length, last = history[count-1];
  const board = empty();
  history.forEach((i,n)=>board[i]=1+n%2);
  const line = count ? winningLine(board,last) : [];
  const over = line.length>0 || count===225;
  const thinking = !over && count%2+1!==human();
  const canUndo = count >= human();

  function stop() {
    clearTimeout(timer());
    timer.set(0);
    hint.set(-1);
    pending.set(0);
  }
  function reply(position:number[], sequence:number[]) {
    const id = setTimeout(()=>{
      if (timer()!==id || moves()!==sequence) return;
      timer.set(0);
      const move = chooseMove(position,3-human(),level());
      if (move>=0 && position[move]===0) moves.set([...sequence,move]);
    },360);
    timer.set(id);
  }
  function play(e?:{x:number;y:number;width:number}) {
    const i = intersection(e);
    if (over || thinking || pending() || board[i]!==0 || history!==moves()) return;
    hint.set(-1);
    const next = [...history,i], position = board.slice();
    position[i] = human();
    moves.set(next);
    if (next.length<225 && !winningLine(position,i).length) reply(position,next);
  }
  function restart(side:number) {
    stop();
    const next:number[] = [];
    human.set(side);
    moves.set(next);
    if (side===2) reply(empty(),next);
  }
  function request(side:number) {
    if (!canUndo || over) restart(side);
    else pending.set(side);
  }
  function undo() {
    if (!canUndo) return;
    stop();
    const n = history.length;
    moves.set(history.slice(0,n-((n-1)%2+1===human()?1:2)));
  }
  const status = pending() ? "Restart game?" :
    line.length ? (board[last]===human() ? "You win!" : "AI wins") :
    over ? "Draw" : thinking ? "AI thinking" : hint()>=0 ? "Hint shown" : "Your turn";

  const {width,height} = windowSize();
  const wide = width>height*1.1;
  const s = Math.min(width/(wide?870:480),height/(wide?610:640));
  const px = (v:number)=>Math.round(v*s);
  const box = (x:number,y:number,w:number,h:number)=>({
    position:"absolute", left:px(x), top:px(y), width:px(w), height:px(h)
  });
  function text(value:string,x:number,y:number,w:number,size:number,color=ink,bold=false,center=false) {
    return <Text class={(bold?"font-bold ":"")+(center?"text-center":"")}
      style={{...box(x,y,w,size+7),color,fontSize:px(size),numberOfLines:1}}>{value}</Text>;
  }
  function button(name:string,fn:()=>void,x:number,y:number,w:number,h:number,
    bg:string,color:string,enabled=true) {
    return <Button class="rounded-lg items-center justify-center" accessibilityLabel={name}
      onPress={enabled?fn:undefined} style={{...box(x,y,w,h),backgroundColor:enabled?bg:"#e7e8df"}}>
      <Text class="text-center font-bold" style={{fontSize:px(w<75?13:15),color:enabled?color:"#98a299"}}>{name}</Text>
    </Button>;
  }
  function options(names:string[],value:number,select:(v:number)=>void,x:number,y:number,w:number) {
    const segment = (w-6)/names.length;
    return <View class="rounded-lg" style={{...box(x,y,w,42),backgroundColor:"#e3e9df"}}>
      {names.map((name,i)=>button(name,()=>select(i),3+i*segment,3,segment,36,
        value===i?jade:"#e3e9df",value===i?ivory:muted))}
    </View>;
  }
  const size = wide?570:448, panel = wide?250:448;
  const controlsY = wide?430:580;
  const side = pending() || human();
  const half = (panel-12)/2;
  return <View class="flex-1 items-center justify-center" style={{backgroundColor:ivory}}>
    <View style={{width:px(wide?830:448),height:px(wide?570:624)}}>
      <View style={{...box(0,wide?4:64,size,size),backgroundColor:"#d2bf9e",borderRadius:px(15)}}/>
      <Canvas accessibilityLabel="Board" style={box(0,wide?0:60,size,size)} onPress={play}
        drawRects={boardPaint(board,last,hint(),line)}/>
      <View style={box(wide?580:0,0,panel,wide?570:624)}>
        <Canvas class="rounded-lg" style={{...box(0,wide?12:6,42,42),backgroundColor:ink}}
          drawRects={(rect:any,w:number)=>{
            stone(rect,w*.61,w*.39,w*.26,2);
            stone(rect,w*.38,w*.63,w*.27,1);
          }}/>
        {text("Gomoku",53,wide?16:10,wide?180:100,wide?24:21,ink,true)}
        <View class="rounded-lg" style={{...box(wide?0:156,wide?80:5,wide?250:292,wide?112:44),
          backgroundColor:over?"#994324":ink}}>
          <Canvas style={box(wide?17:11,wide?19:9,26,26)} drawRects={(rect:any,w:number)=>
            stone(rect,w/2,w/2,w*.45,over?board[last]:1+count%2)}/>
          {text(status,wide?54:46,wide?18:10,wide?187:145,wide?19:16,ivory,true)}
          {wide && <View style={{...box(18,59,214,1),backgroundColor:"#66847b"}}/>}
          {wide && text(human()===1?"You play black":"You play white",18,73,125,14,"#d9e5d9")}
          {text("Move "+count,wide?150:193,wide?73:11,90,14,"#ffe2a6",false,true)}
        </View>
        {wide && text("AI difficulty",0,216,120,15,muted,true)}
        {options(["Easy","Medium","Hard"],level(),v=>{level.set(v);hint.set(-1);},0,wide?248:523,wide?250:half)}
        {wide && text("Play as",0,316,120,15,muted,true)}
        {options(["Black","White"],side-1,v=>{
          if (human()===v+1) pending.set(0);
          else request(v+1);
        },wide?0:half+12,wide?348:523,wide?250:half)}
        {pending() ? <>
          {button("Cancel",()=>pending.set(0),0,controlsY,half,44,"#dceae1",ink)}
          {button("Restart",()=>restart(side),half+12,controlsY,half,44,"#a24b2a",ivory)}
        </> : <>
          {button("Undo",undo,0,controlsY,wide?half:116,44,"#dceae1",ink,canUndo)}
          {button(hint()<0?"Hint":"Hide hint",()=>hint.set(hint()<0?chooseMove(board,human(),2):-1),
            wide?half+12:128,controlsY,wide?half:116,44,"#dceae1",ink,!over&&!thinking)}
          {button(over?"Play again":"New game",()=>request(human()),wide?0:256,wide?486:controlsY,
            wide?250:192,44,ink,ivory)}
        </>}
        {wide && text("15 x 15    /    Five in a row wins",0,547,panel,13,muted,false,true)}
      </View>
    </View>
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
