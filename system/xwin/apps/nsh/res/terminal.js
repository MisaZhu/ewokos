// A bounded ANSI screen for nsh/base. Programs own their I/O. The widget
// only translates XIM keys, buffers cells and draws visible text runs.
globalThis.makeTerminal = ({h,signal,cleanup}) => {
  const palette=[0x161922,0xe4505a,0x47c179,0xe2b75a,0x719dfa,0xc48cec,0x55cfde,0xd9deed,
    0x747c91,0xff7d87,0x76e7a9,0xffdf8c,0x9bc0ff,0xe7b2ff,0x86edff,0xffffff];
  const opaque=rgb=>0xff000000|rgb;
  const indexed=i=>{
    if(i<16)return opaque(palette[i]);
    if(i>=232)return opaque((8+(i-232)*10)*0x010101);
    const v=n=>n%6===0?0:55+40*(n%6);
    return opaque(v(Math.floor((i-16)/36))<<16|v(Math.floor((i-16)/6))<<8|v(i-16));
  };
  function screen(p,redraw) {
    let lines=[[]],column=0,row=0,cols=80,rows=0,scroll=0,escape="";
    let fg,bg,bold,dim,host,attached=false;
    const reset=()=>{fg=indexed(7);bg=0;bold=dim=false;};
    reset();
    function sgr(args){
      for(let i=0;i<args.length;i++){
        const code=args[i];
        if(code===0)reset();
        else if(code===1)bold=true;
        else if(code===2)dim=true;
        else if(code===22)bold=dim=false;
        else if(code===39)fg=indexed(7);
        else if(code===49)bg=0;
        else if(code>=30&&code<38)fg=indexed(code-30);
        else if(code>=40&&code<48)bg=indexed(code-40);
        else if(code>=90&&code<98)fg=indexed(code-90+8);
        else if(code>=100&&code<108)bg=indexed(code-100+8);
        else if(code===38||code===48){
          const mode=args[++i];
          let ink;
          if(mode===5)ink=indexed(args[++i]&255);
          else if(mode===2)ink=opaque((args[++i]&255)<<16|(args[++i]&255)<<8|(args[++i]&255));
          else continue;
          if(code===38)fg=ink;else bg=ink;
        }
      }
    }
    function newline(){
      if(!lines[++row])lines.push([]);
      if(lines.length>512){lines.shift();row--;}
    }
    function write(text){
      for(const ch of String(text)){
        if(escape){
          escape+=ch;
          if(escape==="\x1b[")continue;
          if(!/[A-Za-z]/.test(ch)&&escape.length<64)continue;
          const args=escape.slice(2,-1).split(";").map(Number);
          if(ch==="m")sgr(args);
          else if(ch==="J"&&args[0]===2){lines=[[]];row=column=0;}
          else if(ch==="H"){row=Math.min(lines.length-1,Math.max(0,(args[0]||1)-1));column=Math.min(cols-1,Math.max(0,(args[1]||1)-1));}
          else if(ch==="K")lines[row].length=column;
          escape="";
        } else if(ch==="\x1b")escape=ch;
        else if(ch==="\r")column=0;
        else if(ch==="\n")newline();
        else if(ch==="\b")column=Math.max(0,column-1);
        else if(ch==="\t")column=Math.min(cols-1,column+8-column%8);
        else if(ch>=" "){
          if(column>=cols){newline();column=0;}
          lines[row][column++]={ch,fg:dim?(fg&0xffffff)|0x99000000:fg,bg,bold};
        }
      }
      scroll=0;
      redraw();
    }
    const ref={write,focus:()=>host?.focus(),blur:()=>host?.blur(),clear:()=>write("\x1b[2J\x1b[H")};
    return {
      attach(r){host=r;},
      resize(width,height){
        const w=Math.min(512,Math.max(1,Math.floor((width-24)/this.cell)));
        const h=Math.max(1,Math.floor((height-16)/20));
        if(!attached){attached=true;p.ref?.(ref);}
        if(w===cols&&h===rows)return;
        cols=w;rows=h;
        p.onResize?.({cols,rows,columns:cols});
      },
      scroll(delta){
        const next=Math.max(0,Math.min(lines.length-rows,scroll-Math.sign(delta)*3));
        if(next===scroll)return false;
        scroll=next;redraw();return true;
      },
      key(value,ctrl){
        if(value===8)value=127;
        if(ctrl&&value>=64&&value<=127)value&=31;
        if(value>0&&value<128)p.onData?.({data:String.fromCharCode(value)});
      },
      paint(n,focused){
        nativeClip(...n.visible);
        const cell=this.cell,left=n.box[0]+12,top=n.box[1]+8;
        const start=Math.max(0,lines.length-rows-scroll);
        for(let i=start;i<Math.min(lines.length,start+rows);i++){
          const cells=lines[i],y=top+(i-start)*20;
          for(let j=0;j<cells.length;){
            const first=cells[j];
            if(!first){j++;continue;}
            const x=left+j*cell;
            let text="",end=j;
            while(end<cells.length){
              const c=cells[end];
              if(!c||c.fg!==first.fg||c.bg!==first.bg||c.bold!==first.bold)break;
              text+=c.ch;end++;
            }
            const width=(end-j)*cell;
            if(first.bg)nativeRect(x,y,width,20,0,first.bg);
            if(text.trim()){
              nativeText(x+width/2,y+2,15,first.fg,text);
              if(first.bold)nativeText(x+width/2+1,y+2,15,first.fg,text);
            }
            j=end;
          }
        }
        if(focused&&!scroll)nativeRect(left+Math.min(column,cols-1)*cell,top+(row-start)*20,2,18,0,0xff86edff);
      }
    };
  }
  return function Terminal(p) {
    // The app may keep its command line in the original onData closure.
    // Preserve that session across signal-driven re-renders.
    const state=signal({}), revision=signal(0);
    // ANSI cells are mutable. Subscribe this component to writes and
    // scrolls so the scheduler can target the owning surface.
    revision();
    const term=state().screen??=screen(p,()=>revision.update(v=>v+1));
    term.cell=Math.max(1,nativeMeasure(15,"M"));
    cleanup(()=>term.attach(null));
    return h("Input",{...p,ref:r=>term.attach(r),__terminal:term,
      style:[{backgroundColor:"#161922",borderRadius:10,minHeight:64},p.style],
      onLayout:e=>{term.resize(e.bounds.width,e.bounds.height);p.onLayout?.(e);}});
  };
};
