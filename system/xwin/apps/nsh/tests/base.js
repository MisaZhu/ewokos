// Run with node tests/base.js. Exercise component contracts independently
// from native layout, with the same props/events passed by the view host.
const assert = require("node:assert/strict");
require("../res/base.js");
const h = (type,props,...children)=>({type,props:{...props,children}});
function signal(value) {
  const read=()=>value;
  read.set=next=>{value=next;};
  return read;
}
const base=makeBase({h,View:"View",Text:"Text",signal});
const stack=base.createNavStack(["root"]);
stack.push("one");
stack.replace("two");
assert.deepEqual(stack.routes(),["root","two"]);
stack.pop(3);
assert.equal(stack.canGoBack(),false);
assert.deepEqual(stack.routes(),["root"]);
let event;
const onChange=e=>{event=e;};
base.Switch({checked:true,onChange}).props.onPress();
assert.deepEqual(event,{checked:false});
assert.equal(base.Switch({disabled:true,onChange}).props.onPress,undefined);
base.Toggle({pressed:false,onChange}).props.onPress();
assert.deepEqual(event,{pressed:true});
base.Slider({min:2,max:12,step:2,value:[4,8],onChange}).props.onPress({x:9,width:10});
assert.deepEqual(event,{value:[4,12]});
const markdown='# Title\nRead **the** [docs](https://nsh.dev "Documentation")';
assert.equal(base.TextView.plainText(base.TextView.parse(markdown)),"Title\nRead the docs");
const text=base.TextView({markdown,onLinkPress:onChange});
text.props.children.flat()[1].props.children.flat().at(-1).props.onPress();
assert.deepEqual(event,{url:"https://nsh.dev"});
