// Isolate the TSX adapter from the native parser, which has C++ and QEMU coverage.
const tabs=new Map(), grid=new Map();
globalThis.nativePty=(id,op,arg)=>{
  if(op==="start")tabs.set(id,[]);
  if(op==="send")tabs.get(id).push(arg);
  if(op==="poll")return tabs.get(id)?.shift()??null;
  if(op==="take")return null;
  if(op==="close")tabs.delete(id);
  return true;
};
globalThis.nativeTerm=(op,id,arg)=>{
  if(op==="resize"&&!grid.has(id))grid.set(id,{text:"",selected:false});
  const t=grid.get(id);
  if(op==="close")grid.delete(id);
  if(op==="copy")return t.text;
  if(op==="feed")t.text+=arg;
  if(op==="select")t.selected=true;
  if(op==="deselect")t.selected=false;
  if(op==="view")return {x:t.text.length,y:0,cursor:true,selected:t.selected,offset:0,
    runs:Array.from(t.text,(c,x)=>[0,x,1,c,"","",t.selected?8:0])};
  return true;
};
