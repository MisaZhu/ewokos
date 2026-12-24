// Exercise local replay with native focus, shifting IDs and a root overlay.
const assert=require("node:assert/strict");
let list,target=-1,keyTarget=-1,edit="";
Object.assign(globalThis,{
  nativeLog(){},nativeMeasure:(_,s)=>s.length*6,nativeSignal:()=>1,nativeTouch(){},
  nativeLayout(w,h,rows){return rows.map(()=>[0,0,160,40]);},
  nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(kind,x){return kind==="key"?x:target;},
  nativeXwinEdit(id){keyTarget=id;return edit;},
  inspectGalleryFrame(nodes){list=nodes;},runs:0
});
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(`
  import {Window} from "nsh/desktop";
  import {mount,View,Text,signal} from "nsh";
  import {AlertDialog} from "nsh/base";
  const Input="Input";
  const wide=signal(false), more=signal(false);
  globalThis.more=more;
  globalThis.expand=wide;
  globalThis.showAlert=()=>AlertDialog.show({title:"Confirm",description:"Ready?",actions:[{id:"ok",label:"Close"}]});
  function Prefix(){return <View>{wide()&&<Text>extra</Text>}</View>;}
  function Second(){return <View>{more()&&<View><Text>second</Text></View>}</View>;}
  function Fields(){
    return <View><Input key="a" defaultValue="Alice"/><Input key="b" defaultValue="Bob"/></View>;
  }
  function App(){
    globalThis.runs++;
    return <View><Prefix/><View><Second/><View><Fields/></View></View></View>;
  }
  mount(()=><Window renderer="nsh-xwin">{App}</Window>);
`,"App.tsx");
function frame(){
  render(300,300);
  assert.equal(runs,1);
  for(const n of list){
    assert.equal(list[n.id],n);
    assert.equal(n.parent,n.args[0]);
  }
}
function click(id){target=id;press(2,2);frame();}
const input=k=>list.find(n=>n.type==="Input"&&n.props.key===k);
frame();
for(const [field,wide,value] of [["a",true,"Alice1"],["b",false,"Bob2"]]){
  click(input(field).id);
  const retained=input(field),previousId=retained.id;
  expand.set(wide);
  frame();
  assert.equal(input(field),retained);
  assert.equal(retained.id,previousId+(wide?1:-1));
  edit=value;
  keyEvent(value.charCodeAt(value.length-1),1,0,0);
  assert.equal(keyTarget,retained.id);
  frame();
  assert.equal(input(field).value,value);
}
// Two disjoint edits. The second parent moves with the first edit,
// and the retained input moves by the sum of both adjustments.
const initialID=input("b").id;
for(const [a,b,delta] of [[true,true,3],[false,false,0],[true,false,1],[false,true,2],[false,false,0]]) {
  const field=input("b"),parent=list[field.parent];
  expand.set(a);more.set(b);
  frame();
  assert.equal(input("b"),field);
  assert.equal(field.id,initialID+delta);
  assert.equal(list[field.parent],parent);
  edit="Bob"+delta;
  keyEvent(50,1,0,0);
  assert.equal(keyTarget,field.id);
  frame();
}
const original=list[1],size=list.length;
for(let i=0;i<4;i++){
  showAlert();
  frame();
  assert(list.some(n=>n.label==="Confirm"));
  let button=list.find(n=>n.label==="Close");
  while(button&&!button.props.onPress)button=list[button.parent];
  click(button.id);
  assert.equal(list.length,size);
  assert.equal(list[1],original);
  assert.equal(input("a").value,"Alice1");
  assert.equal(input("b").value,"Bob0");
}
console.log("Shifted edit focus and repeated overlay open/close OK");
