// Exercise both submission paths on identical TSX. Compare wire bytes and
// delayed observations, and make sure normal frames need no inspection rows.
const assert=require("node:assert/strict");
const vm=require("node:vm"),fs=require("node:fs"),path=require("node:path");
const app=`
  import {mount,View,Text} from "nsh";
  import {Window} from "nsh/desktop";
  mount(()=><Window renderer="nsh-xwin"><View>
    {globalThis.extra && <Text>before</Text>}
    <Text>{globalThis.label}</Text>
    <View style={{backgroundColor:globalThis.color}}/>
  </View></Window>);
`;
function host(direct) {
  let reuse, refs, packet, miss, trace=[];
  const env=vm.createContext({
    nativeSignal:()=>1,nativeTouch(){},nativeMeasure:(_,text)=>text.length*5,
    nativeLayout(w,h,rows){return rows.map((_,i)=>[0,i*20,100,20]);},
    nativeXwinBegin(){},nativeXwinValue(){},nativeXwinEvent:()=>-1,
    nativeXwinCommands:1,nativeXwinSparse:1,nativeXwinDirect:+direct,
    nativeXwinBatch(w,h,items,damage,total,stable){
      if(direct) {
        assert.equal(items.direct,true);
        for(let i=0;i<items.length;i++)assert(!(i in items));
        assert.equal(items,reuse??items);
        reuse=items;
      }
      packet=items;
      refs=items.refs;
      const words=new Int32Array(items.cmd);
      assert.equal(words[2],items.length);
      trace.push(JSON.stringify([damage,total,stable,Array.from(words.slice(0,words[1])),refs]));
      if(miss){miss=false;return false;}
      return true;
    }
  });
  for(const f of ["compiler","api","base","runtime"])
    vm.runInContext(fs.readFileSync(path.join(__dirname,"../res",f+".js"),"utf8"),env);
  env.loadApp(app,"App.tsx");
  return (label,extra,color,fail=false,observe=true)=>{
    Object.assign(env,{label,extra,color});
    miss=fail;
    trace=[];
    const before=env.nshDirectStats();
    env.render(180,180);
    const after=env.nshDirectStats();
    assert.equal(trace.length,fail?2:1);
    assert.equal(after.frames-before.frames,+direct);
    assert.equal(after.snapshots,before.snapshots);
    if(direct)assert.equal(after.rows-before.rows,packet.length);
    assert.equal(refs.length,0);
    if(observe)trace.push(JSON.stringify(direct?packet.snapshot():packet));
    return trace;
  };
}
const previous=host(false),current=host(true);
for(const args of [["甲乙",true,0xff112233],["甲乙",true,0xff112233],
     ["中文",true,0xff112233],["中文",false,0xff223344],["😀",true,0xff223344],
     ["retry",true,0xff223344,true],["next",false,0,false,false]])
  assert.deepEqual(current(...args),previous(...args));
console.log("DIRECT_COMMANDS_OK");
