// Run the same NSH element constructor and TSX compiler as wlnsh. Reuse the
// C registry and enum values so additions exercise the real command budget.
const fs=require('node:fs'),assert=require('node:assert/strict'),vm=require('node:vm');
process.chdir(__dirname+'/..');
const read=file=>fs.readFileSync(file,'utf8');
let frame;
const shell=vm.createContext({nativeResident:true,emit(...args){frame.push(args);}});
for(const [,body] of read('../ewwayd/resident-api.h').matchAll(/enum\s*\{([^}]+)\}/g)){
  let n=0;
  for(const item of body.split(',')){
    const [name,value]=item.trim().split('=');
    if(value)n=Number(value);
    shell[name]=n++;
  }
}
const apps=shell.apps=[...read('../ewwayd/app-registry.h').matchAll(/ X\((\w+), "[^"]+", "([^"]+)", "([^"]+)"/g)]
  .map(([,name,english,chinese],i)=>({id:i+1,name,english,chinese,multiple:name==='terminal'}));
assert.equal(apps.length,17);
vm.runInContext(read('res/runtime.js'),shell);
assert.equal(typeof shell.__nshJSX,'function');
assert.equal(shell.loadApp,undefined);
vm.runInContext(require('../compiler/resident.cjs')(),shell);
const text='中🙂'.repeat(40);
const base={
  width:1280,height:720,bar:44,dock:88,modules:255,query:'',page:0,selected:0,
  spaces:Array(10).fill(text),modes:[0,3,1,2,2,1,2,1,3,1],workspace:2,
  instances:apps.map(()=>2),icons:apps.slice(0,16).map(a=>a.id),
  available:0x1ffff,running:0x1ffff,starting:0,pinned:0xaaaa,dock_page:0,
  focused:1,keyboard:-1,search_keys:0,ime:0,dark:0,language:0,
  network:text,clock:'09:58',date:'2026/12/24',battery:87,brightness_control:1,
  brightness:35,volume:10,lock_available:1,unread:8,
  osd:text,osd_app:1,osd_cancel:1,
  windows:Array.from({length:32},(_,i)=>({id:i+1,app:1+i%16,space:i%10+1,title:text})),
  notices:Array(8).fill({time:'10:55',title:text,body:text})
};
let peak=0,tests=0;
function paint(overrides){
  const state={...base,...overrides};
  frame=[];
  shell.paint(state);
  assert(frame.length<=shell.RS_COMMANDS);
  peak=Math.max(peak,frame.length);
  const hits=[];
  for(const cmd of frame) {
    const [m,k,x,y,w,h,color,size,op,arg]=cmd;
    assert(cmd.slice(0,10).every(Number.isInteger),cmd);
    assert(m&state.modules);
    assert(x>=0 && y>=0 && w>0 && h>0 && x+w<=state.width && y+h<=state.height);
    if(m===shell.RS_BAR||m===shell.RS_SPACES)assert(y+h<=state.bar);
    else if(m===shell.RS_DOCK)assert(y>=state.height-state.dock);
    else if(m!==shell.RS_OSD)assert.equal(m,state.overlay);
    if(k!==shell.RD_HIT)continue;
    for(const [other,,a,b,u,v] of hits) {
      if(m!==other && ((m|other)&~7))continue;
      assert(x+w<=a||a+u<=x||y+h<=b||b+v<=y,
             'overlapping '+m+'/'+other+' '+[x,y,w,h]+' and '+[a,b,u,v]);
    }
    hits.push(cmd);
  }
  tests++;
  return hits;
}
for(const [width,height] of [[640,450],[1280,720],[1280,800],[1707,960],[2560,1440],[751,450],[752,450],[975,450],[976,450]]) {
  for(const overlay of [0,8,16,32,64])for(const options of [
    {},{page:-1,selected:-1,keyboard:1,language:1,dark:1,search_keys:1,dock_page:-1},
    {page:10,selected:96,keyboard:0,focused:0,windows:[],notices:[],search_keys:1,icons:[],query:text}
  ])paint({width,height,overlay,...options});
}
for(let modules=0;modules<=255;modules++)paint({modules,overlay:shell.RS_LAUNCHER});
function first(query){
  const selected=paint({query,overlay:shell.RS_LAUNCHER}).filter(c=>c[7]===1&&c[0]===shell.RS_LAUNCHER);
  assert.equal(selected.length,1,query);
  return selected[0].slice(8,10);
}
for(const [query,id] of [['term',9],['wifi',14],['笔记',1],['终端',9],['zhongduan',9],['biji',1],['TERM',9]])
  assert.deepEqual(first(query),[shell.RA_LAUNCH,id]);
assert.deepEqual(first('font'),[shell.RA_FONT,0]);
assert.deepEqual(first('left'),[shell.RA_LEFT,0]);
assert.deepEqual(first('锁屏'),[shell.RA_LOCK,0]);
assert.deepEqual(first('shengyin'),[shell.RA_OPEN,shell.RS_CONTROL]);
assert(!paint({query:'/bin/sh',overlay:8}).some(c=>c[7]===1));
assert.deepEqual(first('new terminal'),[shell.RA_NEW,9]);
for(const [width,height] of [[640,450],[1280,720],[1280,800]]) {
  for(let n=1;n<=4;n++) {
    const cards=paint({width,height,overlay:16,windows:base.windows.slice(0,n)}).filter(c=>c[8]===shell.RA_PICK);
    assert.equal(cards.length,n);
    if(n===1) {
      const [,,x,y,w,h]=cards[0];
      assert(x<width/2 && x+w>width/2 && y<height/2 && y+h>height/2);
      assert(h>=height/2);
    }
    if(n>1)assert.equal(cards[0][3],cards[1][3]);
    if(n>2)assert(cards[2][3]>cards[0][3]);
  }
}
for(const [overlay,expected] of [[32,10],[64,4]]) {
  const entries=new Set();
  for(let selected=0;selected<expected;selected++) {
    const row=paint({overlay,selected}).filter(c=>c[0]===overlay&&c[7]===1);
    assert.equal(row.length,1);
    entries.add(row[0].slice(8,10).join(':'));
  }
  assert.equal(entries.size,expected);
}
for(const [width,height] of [[640,450],[1280,720],[1280,800]]) {
  let keys;
  for(const query of ['', 'biji', 'not-a-command']) {
    const hits=paint({overlay:8,width,height,query,search_keys:1});
    const current=hits.filter(c=>c[8]===shell.RA_SEARCH&&c[9]>=97);
    assert.equal(current.length,26);
    if(keys)assert.deepEqual(current,keys);
    keys=current;
    const panel=frame.find(c=>c[0]===8&&c[1]===shell.RD_RECT);
    assert(panel[5]>=316 && panel[3]+panel[5]<=height);
    assert.equal(panel[2],Math.floor((width-panel[4])/2));
  }
}
const dock=page=>paint({width:640,height:450,dock_page:page}).filter(c=>c[0]===2&&c[8]===shell.RA_LAUNCH).map(c=>c[9]);
assert.deepEqual([...dock(0),...dock(1),...dock(2)],base.icons);
// Exercise live changes on the same interpreter, including a square
// high-contrast palette. Neither the hit targets nor the budget can move.
const theme={id:3,bg:0xff000000,surface:0xff121212,ink:0xffffffff,muted:0xffeeeeee,
  accent:0xffffff00,on_accent:0xff000000,focus:0xff00ffff,border:0xffffffff,radius:0,gap:16};
for(const overlay of [0,8,16,32,64]) {
  const before=paint({overlay});
  const after=paint({theme,overlay});
  assert.deepEqual(before,after);
  const rects=frame.filter(r=>r[1]===shell.RD_RECT);
  assert(rects.some(r=>r[6]===theme.accent));
  assert(rects.every(r=>r[7]<6));
  assert.equal(rects[0][6],theme.bg);
  assert.deepEqual(before,paint({overlay}));
  assert.equal(frame[0][6],0xff142238);
}
// Untrusted labels only become display data. Extensions own no hit area.
const plugin={plugin_label:'Local',plugin_clock:1,plugin_app:1,plugin_alias:'Notebook'};
for(const [width,height] of [[600,450],[640,450],[1280,720],[1707,960]]) {
  const state={width,height};
  const before=paint(state);
  assert.deepEqual(paint({...state,...plugin}),before);
  const clock=frame.find(r=>r[0]===shell.RS_BAR&&r[1]===shell.RD_TEXT&&r[10].includes(base.clock));
  assert(clock);
  if(width>=1280)assert.equal(clock[10],'Local  09:58');
  paint({...state,plugin_battery:1,plugin_label:'Cell'});
  assert(frame.some(r=>r[0]===shell.RS_BAR&&r[1]===shell.RD_TEXT&&r[10].includes('87%')));
}
const findAlias=overrides=>paint({...plugin,overlay:shell.RS_LAUNCHER,query:'notebook',...overrides})
  .filter(r=>r[8]===shell.RA_PLUGIN).map(r=>r[9]);
assert.deepEqual(findAlias({}),[1]);
assert.deepEqual(findAlias({available:0}),[]);
assert.deepEqual(findAlias({plugin_app:0}),[]);
// P23. Exercise compact width transitions, both languages, Help's native
// exclusion zone and every profile against the actual resident compiler.
for(const [bar,dock] of [[34,88],[44,88],[52,100]]) {
  for(const width of [352,360,400,480,499,500,560,600,640,659,660,751,752,789,790,975,976,1055,1056,1280,1707,2560]) {
    for(const workspace of [0,5,9]) {
      const tabs=paint({bar,dock,width,workspace,language:workspace%2,theme,overlay:16});
      const top=tabs.filter(r=>r[0]===shell.RS_BAR||r[0]===shell.RS_SPACES);
      assert(top.every(r=>r[2]>=44 && r[4]>=38));
      const open=top.filter(r=>r[8]===shell.RA_OPEN).map(r=>r[9]);
      for(const module of [4,8,16,32,64])assert(open.includes(module),[bar,width,module]);
      const quick=top.filter(r=>r[8]===shell.RA_SPACE);
      if(quick.length)assert(quick.some(r=>r[9]===workspace+1));
      if(width>=500)assert(frame.some(r=>r[0]===1&&r[1]===2&&r[10].includes(base.clock)&&
          Math.abs(r[2]+r[4]/2-width/2)<=1));
    }
  }
}
// P24. Include the compact 360dp case and the taller tablet bar. Verify
// every real hit stays inside the same panel rectangle used for dismissal.
for(const [width,height] of [[320,360],[352,420],[640,360],[640,450],[1280,720],[720,1280]]) {
  for(const [profile,bar] of [[-1,44],[0,44],[1,34],[2,52]]) {
    for(const overlay of [shell.RS_CONTROL,shell.RS_NOTICES])for(const options of [
      {},{language:1,page:-1,selected:-1,theme,lock_available:0,volume:-1,
        brightness:-1,brightness_control:0,notices:[]},
      {volume:100,brightness:-1,brightness_control:1,selected:100,available:0}
    ]) {
      const current={width,height,profile,bar,overlay,...options};
      const targets=paint(current).filter(c=>c[0]===overlay);
      const [,,left,top,w,h]=frame.find(c=>c[0]===overlay && c[1]===shell.RD_RECT);
      assert(top>=bar);
      for(const [,,x,y,u,v] of targets) {
        assert(u>=44 && v>=44 && x>=left && y>=top && x+u<=left+w && y+v<=top+h,[width,height,overlay,x,y,u,v]);
      }
      assert.equal(targets.filter(c=>c[7]===1).length,1);
      const commands=op=>targets.filter(c=>c[8]===op).map(c=>c[9]);
      if(overlay===shell.RS_CONTROL) {
        assert.deepEqual(commands(shell.RA_PROFILE),profile>=0?[0,1,2]:[]);
        assert.equal(commands(shell.RA_VOLUME).length,options.volume===-1?0:2);
        if(options.brightness===-1)
          assert.deepEqual(commands(shell.RA_BRIGHTNESS),options.brightness_control?[50]:[]);
        assert.deepEqual(commands(shell.RA_OPEN),[shell.RS_NOTICES]);
        assert.equal(commands(shell.RA_LOCK).length,options.lock_available===0?0:1);
        assert.equal(commands(shell.RA_LAUNCH).length,options.available===0?0:1);
        assert.equal(commands(shell.RA_IME).length,1);
        assert.equal(commands(shell.RA_SLEEP).length,1);
      } else {
        assert.deepEqual(commands(shell.RA_PAGE),options.notices?[]:[-1,1]);
        assert.deepEqual(commands(shell.RA_CLEAR),options.notices?[]:[0]);
      }
    }
  }
}
for(const dock of [88,96,100])for(const osd_cancel of [0,1]) {
  const toast=paint({dock,osd_cancel}).find(c=>c[0]===shell.RS_OSD);
  assert.equal(toast[8],osd_cancel?shell.RA_CANCEL:shell.RA_RETRY);
  assert(toast[3]>=base.height-156&&toast[3]+toast[5]<=base.height-104);
}
console.log('PASS resident NSH modules, geometry, search, paging and frame budget',tests,'snapshots, peak',peak);

// P24. Resolve the visible selection via the real numeric action table.
function action(query,opts={}) {
  const commands=paint({profile:0,overlay:8,query,...opts});
  return commands.find(c=>c[0]===8&&c[7])?.slice(8,10);
}
assert.deepEqual(action('recent',{recent:[9,10]}),[shell.RA_LAUNCH,9]);
assert.deepEqual(action('终端'),[shell.RA_LAUNCH,9]);
assert.deepEqual(action('tokyo'),[shell.RA_PRESET,5]);
assert.deepEqual(action('tablet'),[shell.RA_PROFILE,2]);
assert.deepEqual(action('plugins'),[shell.RA_TOOL,4]);
assert.deepEqual(action('2+3*6',{answer:"20"}),[shell.RA_ANSWER,0]);
assert.deepEqual(action('work.txt',{files:[{name:"work.txt",id:12}]}),[shell.RA_FILE,12]);
assert.equal(action('plugins',{profile:-1}),undefined);
for(const [width,height] of [[352,360],[640,360],[600,450],[1280,720],[2560,1600]]) {
  for(const search_keys of [0,1,2]) {
    const commands=paint({profile:1,width,height,search_keys,overlay:8,language:1});
    const card=frame.find(c=>c[0]===8&&c[1]===shell.RD_RECT);
    assert(Math.abs(2*card[3]+card[5]-height-base.bar)<=1);
    assert(commands.some(c=>c[0]===8&&c[7]===1));
    const pins=commands.filter(c=>c[0]===8&&[shell.RA_PIN,shell.RA_UNPIN].includes(c[8]));
    assert.equal(pins.length,1);
    assert.equal(pins[0][9],commands.find(c=>c[0]===8&&c[7]===1)[9]);
    if(search_keys===2)assert(commands.some(c=>c[8]===shell.RA_SEARCH&&c[9]===43));
  }
}
console.log("PASS P24 centered launcher, recent, search, numeric and action dispatch, peak",peak);
