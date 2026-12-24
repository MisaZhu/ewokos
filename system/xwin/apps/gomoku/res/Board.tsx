type Rect = (x:number, y:number, w:number, h:number, r:number, color:number) => void;
type Press = { x:number; y:number; width:number };

const round = Math.round;
export function intersection(event?:Press) {
  if (!event) return -1;
  const pitch = event.width / 16;
  const col = round(event.x / pitch) - 1;
  const row = round(event.y / pitch) - 1;
  return col < 0 || col >= 15 || row < 0 || row >= 15 ? -1 : row * 15 + col;
}

function disk(rect:Rect, x:number, y:number, radius:number, color:number) {
  const r = Math.max(1, round(radius));
  rect(round(x)-r, round(y)-r, 2*r, 2*r, r, color);
}

export function stone(rect:Rect, x:number, y:number, r:number, side:number) {
  const black = side === 1;
  disk(rect, x, y, r, black ? 0xff101714 : 0xffbda989);
  disk(rect, x, y-r*.07, r*.91, black ? 0xff1d2423 : 0xffe1dcd1);
  disk(rect, x-r*.08, y-r*.17, r*.76, black ? 0xff2b3332 : 0xfff7f5eb);
  disk(rect, x-r*.2, y-r*.33, r*.48, black ? 0xff3b4343 : 0xffffffff);
  if (black) disk(rect, x-r*.27, y-r*.46, r*.16, 0xff626967);
}

export function boardPaint(board:number[], last:number, hint:number, win:number[]) {
  return (rect:Rect, width:number) => {
    const p = width/16, at = (i:number) => round((i+1)*p);
    const edge = at(0), span = at(14)-edge+1;
    const line = Math.max(3, round(width/256)), half = Math.floor(line/2);
    const r = round(.42*p);
    rect(0,0,width,width,round(.4*p),0xffab7043);
    rect(1,1,width-2,width-2,round(.39*p),0xffffe1a4);
    rect(2,3,width-4,width-6,round(.36*p),0xffedc384);
    // Subtle, repeatable horizontal grain under the grid.
    for (let i=1; i<85; i++) {
      const x = round(width*(.05+(i*19%39)/80));
      const length = round(width*(.08+(i*37%43)/123));
      rect(x,round(width*i/86),length,1,0,i%2 ? 0xffefc789 : 0xffeabf80);
    }
    for (let i=0; i<15; i++) {
      const color = i===0 || i===14 ? 0xff754b2b : 0xff946a40;
      // Thick enough to stay visible when QEMU scales the framebuffer down.
      rect(edge-half,at(i)-half,span+line-1,line,0,color);
      rect(at(i)-half,edge-half,line,span+line-1,0,color);
      if (i%2===0) {
        rect(at(i)-1,round(p*.42),3,3,1,0xffb68652);
        rect(at(i)-1,width-round(p*.42),3,3,1,0xffb68652);
      }
    }
    for (const i of [48,56,112,168,176])
      disk(rect,at(i%15),at(Math.floor(i/15)),p*.105,0xff694228);

    board.forEach((side,i)=>{
      if (!side && i!==hint) return;
      const x = at(i%15), y = at(Math.floor(i/15));
      if (i===hint) {
        disk(rect,x,y,r,0xff157864);
        disk(rect,x,y,r*.75,0xfff9e5ba);
        disk(rect,x,y,r*.32,0xff157864);
        return;
      }
      disk(rect,x+1,y+round(r*.17),r,0xffbb8a55);
      if (win.includes(i)) disk(rect,x,y,p*.5,0xffe95629);
      stone(rect,x,y,r,side);
      if (i===last || win.includes(i))
        disk(rect,x,y,r*.24,side===1 ? 0xffff8b60 : 0xffdb4420);
    });
  };
}
