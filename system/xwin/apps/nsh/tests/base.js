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
const picker=base.ColorPicker({value:"#6366f1ff",onChange});
picker.props.__scope(()=>{
  base.ColorSwatch({color:"#ef4444"}).props.onPress();
  assert.deepEqual(event,{value:"#ef4444ff",formatted:"#ef4444"});
  assert.equal(base.ColorField({channel:"red",colorSpace:"rgb"}).props.value,"99");
  base.ColorField({format:"hex"}).props.onSubmit({value:"rgb(0 128 255)"});
  assert.equal(event.formatted,"#0080ff");
  base.ColorSlider({channel:"alpha"}).props.onPress({x:0,width:100});
  assert.equal(event.value,"#6366f100");
});
const token=base.ColorPicker({value:"oklch(54.6% 0.215 262.9)",format:"oklch",onChange});
token.props.__scope(()=>{
  base.ColorField({channel:"lightness",colorSpace:"oklch"}).props.onSubmit({value:"70"});
  assert.equal(event.formatted,"oklch(70% 0.215 262.9)");
});
let ref,stats;
const capture=r=>{ref=r;};
const onStatsChange=e=>{stats=e.stats;};
base.DiffView({oldValue:"a\nb\nc\nd",newValue:"a\nB\nc\nd\ne",ref:capture,onChange,onStatsChange});
assert.deepEqual(stats,{added:2,deleted:1,hunks:2});
ref.acceptHunk(0);
assert.deepEqual(event.change,{oldValue:"a\nB\nc\nd",newValue:"a\nB\nc\nd\ne"});
ref.revertHunk(1);
assert.deepEqual(event.change,{oldValue:"a\nb\nc\nd",newValue:"a\nB\nc\nd"});
base.DiffView({patch:"@@ -1,1 +1,1 @@\n-old\n+new\n",onStatsChange});
assert.deepEqual(stats,{added:1,deleted:1,hunks:1});
let result;
const editor=base.Editor({defaultValue:"A.b\naxb\na.b",ref:capture,onChange,
  search:{query:"a.b"},onSearchChange:e=>{result=e.result;}});
assert.equal(result.count,2);
assert.deepEqual(ref.replaceAll("hit"),{count:2});
assert.equal(event.value,"hit\naxb\nhit");
const field=editor.props.children[0][1][0].props.children[1];
field.props.onChange("updated");
assert.equal(event.value,"A.b\nupdated\na.b");
field.props.onSubmit();
assert.equal(event.value,"A.b\nupdated\n\na.b");
const ranges=[];
base.DataTable({ref:capture,data:[],columns:[],rowCount:1000000,onVisibleRowsChange:e=>ranges.push(e.range)});
ref.scrollToRow(0);
ref.scrollToRow(499999);
ref.scrollToRow(499999);
assert.deepEqual(ranges,[{start:0,end:10},{start:499999,end:500009}]);
// A paged source can restore a stale initial page on replay. It must not
// request the same refill forever, or drop the rows returned by a getter.
let slot=0,pageStart=0;
const slots=[],requests=[];
const table=makeBase({h,View:"View",Text:"Text",signal:initial=>slots[slot++]??=signal(initial)}).DataTable;
function renderTable(){
  slot=pageStart=0;
  return table({columns:[{title:"ID"}],rowCount:1000000,ref:capture,
    get dataStart(){return pageStart;},
    get data(){return Array.from({length:10},(_,i)=>[pageStart+i+1]);},
    onVisibleRowsChange:({range})=>{requests.push(range.start);pageStart=range.start;}});
}
renderTable();
ref.scrollToRow(499999);
for(let i=0;i<4;i++)assert.match(JSON.stringify(renderTable()),/"500000"/);
assert.deepEqual(requests,[0,499999,499999]);
const rich=base.createRichEditor({content:"Hello\nWorld",format:"markdown"});
let updated=0;
rich.on("update",()=>updated++);
assert.equal(rich.can(base.undo()),false);
rich.run(base.setTextSelection(5));
rich.run(base.command("toggleBold"));
assert.equal(rich.getMarkdown(),"**Hello**\nWorld");
assert.equal(rich.getText(),"Hello\nWorld");
rich.run(base.undo());
assert.equal(rich.getMarkdown(),"Hello\nWorld");
rich.run(base.redo());
assert.equal(updated,3);
rich.setContent("title");
rich.run(base.setNode("heading",{level:2}));
assert.equal(rich.getMarkdown(),"## title");
assert.equal(rich.isActive("heading",{level:2}),true);
const stock=base.defineExtension({name:"stock",node:{inline:true},addNodeView:()=>()=>"stock"});
const structured=base.createRichEditor({extensions:[stock],doc:{type:"doc",content:[
  {type:"paragraph",content:[{type:"text",text:"Tickers"}]}
]}});
structured.insertContent({type:"stock",attrs:{symbol:"MSFT"}});
assert.equal(structured.getJSON().content[0].content[1].attrs.symbol,"MSFT");
const atom=base.RichEditor({editor:structured}).props.children[0][0].props.children[0][1];
atom.props.updateAttributes({symbol:"NVDA"});
assert.equal(structured.getJSON().content[0].content[1].attrs.symbol,"NVDA");
structured.run(base.undo());
assert.equal(structured.getJSON().content[0].content[1].attrs.symbol,"MSFT");
atom.props.deleteNode();
assert.equal(structured.getJSON().content[0].content.length,1);
