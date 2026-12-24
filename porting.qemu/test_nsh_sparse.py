"""Probe the Widget++ batch ABI in a disposable Gallery guest."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time

from test_nsh_gallery import image, machine, qmp, wait_for

PROBE = """
;(() => {
  const expect=(pass,msg)=>{if(!pass)throw Error("Layout ABI "+msg)};
  const patch=(rows,full=false,count=2,pass=0)=>nativeLayoutPatch(300,200,pass,count,full,rows);
  const style=(parent,w=100)=>{const a=Array(29).fill(0);a[0]=parent;a[10]=w;a[11]=40;return a;};
  const all=[0,5,style(-1),1,6,style(0)];
  expect(patch([])===false,"reject cold");
  expect(patch(all,true).length===10,"full");
  expect(patch([]).length===0,"retained");
  expect(patch([],false,2,1)===false,"cold pass 1");
  const typed=new Float64Array([0,1,6,...style(0,128)]).subarray(1);
  const moved=patch(typed);
  expect(moved.length===5&&moved[0]===1&&moved[3]===128,"typed patch");
  expect(patch(all,true,2,1).length===10&&patch([]).length===0,"separate pass");
  expect(patch(new Float64Array(0),false,1).length===0,"truncate");
  for(const rows of [[0],[1,6,[]],[1,0,style(0)],new Float64Array(1),new Int32Array(31)])
    expect(patch(rows)===false,"malformed record");
  expect(patch([1,5,style(0)])===false,"duplicate key");
  expect(patch(all,true).length===10,"recover");
  expect(patch([1,6,style(1)])===false,"invalid parent");
  const keys=[5,6],rows=[style(-1),style(0)];
  const dense=(data,prior)=>nativeLayoutDense(300,200,0,keys,data,prior);
  const boxes=dense(rows,null);
  expect(boxes.numeric && boxes.submitted===2 && boxes.changed===2,"dense metadata");
  expect(Object.keys(boxes).length===2,"hidden metadata");
  const base={keys,rows,boxes};
  const copy=dense([rows[0],rows[1].slice()],base);
  expect(!copy.submitted && !copy.changed && copy[1]===boxes[1],"dense retained");
  const updated=dense([rows[0],style(0,"80")],base);
  expect(!updated.numeric && updated[1][2]===80 && updated.submitted===1,"dense convert");
  expect(copy.inputSlots.length===0 && updated.inputSlots.length===1 &&
    updated.inputSlots[0]===1 && Object.keys(updated).length===2,"dense input slots");
  expect(!dense([rows[0],[]],base),"dense malformed");
  expect(!dense(rows,null).some(b=>b.length!==4),"dense recovery");
  const same=(x,y)=>nativeLayoutSameRows([style(-1),x],[style(-1),y]);
  expect(same(style(0,0.25),style(0,0.25))&&!same(style(0,0.25),style(0,0.5)),"float rows");
  expect(!same(style(0,NaN),style(0,NaN))&&same(style(0,-0),style(0,0)),"numeric strict equality");
  expect(same(style(0,"80%"),style(0,"80%"))&&!same(style(0,"80"),style(0,80)),"mixed rows");
  const getter=style(0);
  Object.defineProperty(getter,28,{get(){throw Error("row getter")}});
  let threw=false;
  try {same(getter,style(0))} catch(e) {threw=e.message==="row getter"}
  expect(threw,"slow row exception");
  expect(!same(style(0),[...style(0),1]),"row width");
  expect(!nativeLayoutSameRows(rows,rows.slice(1)),"row count");
  const items=rows.map((r,i)=>({args:r.slice(),layoutKey:keys[i]}));
  expect(nativeLayoutMatchNodes(items,rows,keys)===2,"matching snapshot");
  items[1].layoutKey=20;
  expect(nativeLayoutMatchNodes(items,rows,keys)===1,"geometry only");
  items[1].args[13]=47;
  expect(!nativeLayoutMatchNodes(items,rows,keys),"changed height");

  // A direct caller may mutate a style in place between the two passes.
  const largeKeys=Array.from({length:148},(_,i)=>i+1);
  const large=largeKeys.map((_,i)=>style(i?0:-1));
  let reads=0;
  Object.defineProperty(large[3],10,{get(){reads++;return reads===1?101:109}});
  const first=nativeLayoutDense(300,200,0,largeKeys,large,null);
  large[2][10]=127;
  const second=nativeLayoutDense(300,200,1,largeKeys,large,null);
  expect(first[2][2]===100 && second[2][2]===127,"pass-local style");
  expect(first[3][2]===101 && second[3][2]===109 && reads===2,"dynamic style re-read");
  nativeLog("LAYOUT_ABI_OK");
})();
;(() => {
  const batch=nativeXwinBatch, stats=nativeXwinStats;
  globalThis.nativeXwinBatch=(w,h,...args)=>{
    globalThis.nativeXwinBatch=batch;
    const assert=(ok,name)=>{if(!ok)throw Error("Sparse check failed "+name)};
    const row=(id,parent=-1)=>[id,parent,"View",0,0,32,32,0,0,32,32,0,"",null,null];
    const reset=()=>assert(batch(w,h,[row(0),row(1,0)],null),"full");
    const send=(rows,count=2,stable=true)=>batch(w,h,rows,[],count,stable);
    const motion=(rows,n=2,stable=true,flag=true)=>batch(w,h,rows,[],n,stable,flag);
    assert(nativeXwinSparse===1 && nativeXwinMotion===1,"ABI");
    assert(!motion([row(1,0)]),"cold motion");
    assert(!send([]),"cold miss");
    // Handwritten buffers with no fallback tuples. A decoder that silently
    // reads the old array instead must fail these assertions.
    if(globalThis.nativeXwinCommands===1) {
      const packet=(data,refs=[],n=1)=>{
        const items=new Array(n);
        items.cmd=new Int32Array([0x4e534801,4+data.length,n,refs.length,...data]).buffer;
        items.refs=refs;
        return items;
      };
      const init=()=>packet([0,0x7ffe,-1,0,0,32,32,0,0,32,32,0],["View","",null,null]);
      const submit=items=>batch(w,h,items,[],1,true);
      assert(!submit(packet([0,8,4])),"cold command");
      const establish=()=>assert(batch(w,h,init(),null),"command full");
      const before=stats();
      establish();
      const move=packet([0,8,4]);
      assert(submit(move),"command x");
      new Int32Array(move.cmd).fill(-1);
      const paint=packet([0,0xa000,1,0,6,0,0,32,32,0,0xff001122],[{rects:[],lines:[]}]);
      assert(submit(paint),"command rectangle");
      assert(submit(packet([0,0x1000],["中文🌐"])),"command text");
      const after=stats();
      assert(after.commandFrames-before.commandFrames===4 &&
             after.commandRows-before.commandRows===4 &&
             after.commandRefs-before.commandRefs===6 &&
             after.commandRuns-before.commandRuns===1,"command counters");
      const bad=[
        a=>a.cmd=new ArrayBuffer(12),
        a=>a.cmd=new Int32Array(4),
        a=>a.refs=[],
        ...[[0,0],[1,3],[1,99],[2,-1],[3,2],[4,1],[5,1],[5,0x8000],[5,0x10000]]
          .map(([i,v])=>a=>new Int32Array(a.cmd)[i]=v)
      ];
      function rejectCommand(items){
        const frames=stats().batchFrames;
        let refused=false;
        try{refused=submit(items)===false;}
        catch(e){refused=e instanceof RangeError || e instanceof TypeError;}
        assert(refused && stats().batchFrames===frames,"malformed command");
        establish();
      }
      for(const poison of bad){
        const a=packet([0,0x1000],["a"]);
        poison(a);
        rejectCommand(a);
      }
      for(const tail of [[-1,0],[1,0,5],[1,0,6,1],[0,1,0,0,12,0]])
        rejectCommand(packet([0,0xa000,...tail],[{rects:[],lines:[]}]));
      assert(send([],1),"legacy after commands");
      assert(submit(packet([0,8,2])),"commands after legacy");
      if(globalThis.nativeXwinDirect===1) {
        // Exercise both stable updates and structural shrink/regrowth.
        // Overwrite a reference after a malformed packet, then retry without
        // a full frame. A rejected decode must not invalidate the prior row.
        function tree(n) {
          const data=[],refs=[];
          for(let i=0;i<n;i++) {
            data.push(i,0x7ffe,i?0:-1,0,0,32,32,0,0,32,32,0);
            refs.push("View","",null,null);
          }
          return packet(data,refs,n);
        }
        const wide=tree(137),narrow=tree(2);
        const cycle=()=>{
          assert(batch(w,h,wide,null),"grow slots");
          const move=packet([0,8,2,136,8,3],[],2);
          assert(batch(w,h,move,[],137,true),"reuse patch");
          assert(batch(w,h,narrow,[],2,false),"shrink slots");
        };
        cycle();
        const warm=stats();
        for(let i=0;i<4;i++)cycle();
        const end=stats();
        assert(end.commandScratchBytes>0 && end.commandSlotGrows>0 &&
          end.commandScratchGrows===warm.commandScratchGrows &&
          end.commandSlotGrows===warm.commandSlotGrows &&
          end.commandScratchBytes===warm.commandScratchBytes &&
          end.commandFrames-warm.commandFrames===12,"scratch or slot churn");
        const broken=packet([0,0x1000,0,0x1000],["temporary","duplicate"],2);
        let rejected=false;
        try{rejected=batch(w,h,broken,[],2,true)===false;}
        catch(e){rejected=e instanceof RangeError || e instanceof TypeError;}
        broken.refs[0]="changed";
        assert(rejected && stats().batchFrames===end.batchFrames,"partial decode");
        assert(batch(w,h,packet([0,0]),[],2,true),"reuse after rejection");
        nativeLog("DIRECT_REUSE_OK");
      }
      nativeLog("COMMAND_ABI_OK");
    }
    reset();
    const before=stats();
    assert(send([row(1,0)]),"patch");
    const after=stats();
    assert(after.patchFrames-before.patchFrames===1 && after.sparseRows-before.sparseRows===1 &&
      after.retained-before.retained===1 && after.live===2,"sparse counters");
    const testMotion=()=>{
      assert(motion([row(1,0)]) && motion([row(0)]),"new moving set");
      assert(batch(w,h,[null,row(1,0)],[],true),"dense clock");
      assert(send([row(0)]) && motion([row(1,0)]),"ordinary sparse to clock");
      assert(batch(w,h,[row(0),null],[]),"ordinary dense");
    };
    testMotion();
    const m=stats();
    assert(m.patchFrames-after.patchFrames===4 && m.sparseRows-after.sparseRows===4 &&
      m.batchFrames-after.batchFrames===6 && m.live===2,"motion counters");
    assert(!motion([],3) && !motion([],2,false),"motion requires stable slots");
    const invalid=(op,poisoned)=>{
      let bad=false;
      try {op();}catch(e){bad=e instanceof TypeError || e instanceof RangeError;}
      assert(bad,"motion failure");
      if(poisoned)assert(!motion([row(0)]) && !send([]),"bad cache");
      reset();
      testMotion();
    };
    for(const f of [false,1,null,"true"])invalid(()=>motion([],2,true,f),false);
    invalid(()=>motion([row(1,0),row(1,0)]),true);
    invalid(()=>motion([row(2)]),true);
    invalid(()=>motion([row(1)]),true);
    invalid(()=>motion([[1,0]]),true);
    invalid(()=>motion([],NaN),false);
    assert(send([row(2,1)],3,false) && stats().live===3,"append");
    assert(send([],1,false) && stats().live===1,"remove");
    assert(!send([],2,false),"missing new row");
    reset();
    assert(!batch(w+1,h,[],[],2,true),"size mismatch");
    const reject=(rows,count=2)=>{
      let threw=false;
      try{send(rows,count);}catch(err){threw=err instanceof TypeError || err instanceof RangeError;}
      assert(threw,"invalid batch");
      reset();
      assert(send([row(1,0)]),"recover");
    };
    reject([row(0),row(0)]);
    reject([row(1)]);
    reject([[1,0]]);
    for(const bad of [NaN,Infinity,0.5,-1,4294967296,"0"]) {
      reject([row(bad)]);
      reject([],bad);
    }
    assert(send([row(1)],2,false),"reparent");
    // A layout-only View still owns children. Observe the actual rectangle
    // reads during composition, including retained translucent siblings.
    let order="";
    const layer=(id,parent,box,clip,color)=>{
      const rects=[];
      if(color)Object.defineProperty(rects,0,{get(){
        order+=id;
        return [...box,0,color];
      }});
      return [id,parent,"View",...box,...clip,0,"",{rects,lines:[]},null];
    };
    const area=[8,8,96,80], areaPixels=96*80;
    const container=color=>layer(0,-1,area,area,color);
    const child=color=>layer(1,0,[24,24,48,48],[24,24,16,16],color);
    const overlay=layer(2,-1,[32,32,24,24],[32,32,24,24],0x80ffffff);
    const check=(name,submit,pixels,sequence)=>{
      order="";
      const start=stats();
      assert(submit(),name);
      const end=stats();
      assert(end.dirtyPixels-start.dirtyPixels===pixels,name+" damage");
      assert(order===sequence,name+" paint order "+order);
    };
    const red=0xffff0000,blue=0xff0000ff;
    check("full stack",()=>batch(w,h,[container(),child(red),overlay],null),w*h,"12");
    check("empty parent",()=>send([container()],3),0,"");
    check("clipped child",()=>send([container(),child(blue)],3),16*16,"12");
    check("show parent",()=>send([container(red)],3),areaPixels,"012");
    check("clear parent",()=>send([container()],3),areaPixels,"12");
    check("dense show",()=>batch(w,h,[container(red),null,null],[]),areaPixels,"012");
    check("structural clear",()=>send([container()],3,false),areaPixels,"12");
    check("remove overlay",()=>send([],2,false),24*24,"1");
    check("full reference",()=>batch(w,h,[container(),child(blue)],null),w*h,"1");
    assert(nativeXwinSurfaces===1,"surface ABI");
    // A large View with no runs still paints through a borrowed callback.
    // Check both the new surface damage and the old damage when removed.
    const live=container();
    live[11]=128;
    const paintView=id=>{assert(id===0,"live View slot");order+="V";};
    const updateView=()=>batch(w,h,[live],[],2,true,paintView);
    check("show live View",updateView,areaPixels,"V1");
    check("refresh live View",updateView,areaPixels,"V1");
    check("clear live View",()=>send([container()]),areaPixels,"1");
    check("empty View again",()=>send([container()]),0,"");
    const movie=child(red);
    movie[2]="Video";movie[11]=128;
    const paint=id=>{assert(id===1,"surface slot");order+="V";};
    const mixed=fn=>batch(w,h,[movie],[],3,true,fn);
    check("surface full",()=>batch(w,h,[container(),movie,overlay],null,paint),w*h,"1V2");
    check("surface clipped",()=>mixed(paint),16*16,"1V2");
    let caught=false;
    try{mixed(()=>{throw Error("live painter")});}catch(e){caught=e.message==="live painter";}
    assert(caught && !send([]),"surface throw invalidates cache");
    const shader=child(blue);
    shader[2]="Shader";shader[11]=128;
    check("surface recovery",()=>batch(w,h,[container(),shader,overlay],null,paint),w*h,"V12");
    reset();
    nativeLog("VIEW_DAMAGE_OK");
    const ok=batch(w,h,...args);
    if(ok)nativeLog("SPARSE_ABI_OK");
    return ok;
  };
})();
"""


def inject(res):
    with (res / "runtime.js").open("a") as out:
        out.write(PROBE)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--direct", action="store_true", help="Require direct and reuse probes")
    parser.add_argument("--commands", action="store_true", help="Require binary command ABI")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=int, default=90)
    args = parser.parse_args()
    log = args.log.resolve()
    log.write_text("")
    with tempfile.TemporaryDirectory() as tmp:
        cmd = machine(image(Path(tmp), inject), log, args)
        if args.hvf:
            cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
            cmd[4] = "host"
        with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                if "QMP" not in json.loads(proc.stdout.readline()):
                    raise RuntimeError("Missing QMP greeting")
                qmp(proc, "qmp_capabilities")
                deadline = time.monotonic()+args.timeout
                wait_for(proc, log, "SPARSE_ABI_OK", deadline)
                wait_for(proc, log, "LAYOUT_ABI_OK", deadline)
                wait_for(proc, log, "VIEW_DAMAGE_OK", deadline)
                wait_for(proc, log, "=Notifications", deadline)
                if args.direct:
                    wait_for(proc, log, "DIRECT_REUSE_OK", deadline)
                    print("DIRECT_REUSE_OK")
                if args.commands or args.direct:
                    wait_for(proc, log, "COMMAND_ABI_OK", deadline)
                    print("COMMAND_ABI_OK")
                print("SPARSE_ABI_OK")
            finally:
                proc.terminate()
                proc.wait(timeout=5)


if __name__ == "__main__":
    main()
