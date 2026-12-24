// Deterministic mark placement at a nonzero workspace origin.
const assert=require("node:assert/strict");
require("../res/plot.js");
const h=(type,props)=>({type,props});
const {Plot,Line,Bar,Arc,PlotAxis,Area,Grid}=makePlot({h});
let picked,rects,labels;
globalThis.nativeRect=(...r)=>rects.push(r);
globalThis.nativeText=(...t)=>labels.push(t);
function draw(children,props={}){
  rects=[]; labels=[];
  const plot=Plot({data:[{a:0,b:2},{a:5,b:3},{a:10,b:0}],y:"a",
    yScale:{domain:[0,10]},children,onHoverChange:e=>picked=e.index,...props});
  paintPlot({...plot,box:[10,20,101,101]},(c,d)=>typeof c==="number"?c:d,(size,str)=>str.length*6);
  for(const r of rects) assert.ok(r.every(Number.isFinite));
  return plot;
}
const line=draw([h(Grid,{y:[5]}),h(Area,{style:{fill:15}}),h(Line,{style:{stroke:16}}),
  h(PlotAxis,{ticks:3,format:v=>"x"+v})]);
assert.ok(rects.some(([x,y,w])=>x===10&&y===70&&w===101));
assert.ok(rects.some(([x,y,w,h,r,c])=>x===60&&y<=70&&y+h>70&&c===16));
assert.ok(rects.some(([x,y,w,h,r,c])=>x===60&&y===70&&h===50&&c===15));
assert.deepEqual(labels.map(t=>t[4]),["x0","x1","x2"]);
line.props.onPress({x:90});
assert.equal(picked,2);
draw([h(Bar,{value:"a",stack:"pair"}),h(Bar,{value:"b",stack:"pair"})],{xScale:{type:"band"}});
assert.equal(rects[4][1],40);
assert.equal(rects[4][3],30);
draw([h(Arc,{innerRadius:20,outerRadius:40,endAngle:Math.PI})]);
assert.ok(rects.length>50);
assert.ok(rects.every(([x])=>x>=60));
draw([h("RadialGrid",{rings:[10],spokes:true}),h("RadialLine",{radius:"b",closed:true})]);
assert.ok(rects.length>100);
draw([h("Sankey",{links:[{source:0,target:1,value:2},{source:1,target:2,value:2}]})]);
assert.ok(rects.length>80);
assert.ok(rects.slice(-3).every(r=>r[3]===101));
const tree=draw([h("Treemap",{id:"id",parent:"parent",value:"count",label:"id"})],
  {data:[{id:"a"},{id:"b",parent:"a",count:3},{id:"c",parent:"a",count:1}]});
assert.equal(rects.length,2);
assert.ok(rects[0][2]>2*rects[1][2]);
tree.props.onPress({x:90,y:50});
assert.equal(picked,2);
