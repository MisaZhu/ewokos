// nsh/base/plot. A Plot owns one Taffy box. Its marks share data coordinates
// and paint only when the box is visible, independent of the number of rows.
globalThis.makePlot = ({h}) => {
  const parts={PlotAppearScope:p=>p.children};
  for(const name of ["Line","Area","Grid","PlotAxis","PlotLabel","Rule","Dot","Bar",
    "Arc","Pie","Cell","Treemap","Sankey","RadialGrid","RadialLine"]) parts[name]=name;
  parts.Plot=p=>h("Plot",{...p,onPress:p.interactive===false ? undefined : e=>{
    p.onPress?.(e);
    const index=p.pick?.(e);
    if(index!=null) p.onHoverChange?.({index,datum:p.data[index]});
  },source:p});
  return parts;
};

globalThis.paintPlot = (n,color,measure) => {
  const [x,y,w,h]=n.box, p=n.props.source;
  const data=p.data||[], marks=[p.children].flat(Infinity).filter(m=>m?.props);
  const palette=p.colorScale?.range||["#366af6","#22a06b","#dd7233","#c64774","#9a64cb"];
  const access=(d,key,i)=>typeof key==="function"?key(d,i):typeof key==="string"?d[key]:key;
  const clamp=t=>Math.min(1,Math.max(0,t));
  const value=(d,i)=>access(d,p.x,i)??i;
  function scale(s,values,lo,hi) {
    const band=s?.type==="band";
    const domain=s?.domain || (band?[...new Set(values)]:[Math.min(...values),Math.max(...values)]);
    const a=domain[0],b=domain[domain.length-1];
    const map=v=>lo+(hi-lo)*(band?(domain.indexOf(v)+0.5)/domain.length:clamp((v-a)/(b-a||1)));
    map.ticks=k=>band?domain:Array.from({length:k},(_,i)=>a+(b-a)*i/(k-1));
    return map;
  }
  const X=scale(p.xScale,data.map(value),x,x+w-1);
  const horizontal=p.yScale?.type==="band";
  const Y=scale(p.yScale,data.map((d,i)=>access(d,p.y,i)??i),horizontal?y:y+h-1,horizontal?y+h-1:y);
  const Y2=p.y2Scale?scale(p.y2Scale,[],y+h-1,y):Y;
  const barMarks=marks.filter(m=>m.type==="Bar" && !m.props.stack);
  const stacks=new Map(), ordinals=new Map((p.colorScale?.domain||[]).map((key,i)=>[key,i]));
  const band=Math.max(1,Math.min(p.xScale?.maxBandWidth||w,w*(1-(p.xScale?.paddingInner??0.25))/(p.xScale?.domain?.length||data.length||1)));
  const rect=(a,b,width,height,ink,r=0)=>{
    if(Number.isFinite(a+b+width+height)&&ink)
      nativeRect(Math.round(a),Math.round(b),Math.max(1,Math.round(width)),Math.max(1,Math.round(height)),r,ink);
  };
  const label=(a,b,text,s={},align="center")=>{
    const size=Math.round(s.fontSize||11);
    text=String(text??"");
    if(!text||!Number.isFinite(a+b))return;
    const width=measure(size,text);
    const center=a+(align==="left"?width/2:align==="right"?-width/2:0);
    if(s.backgroundColor)rect(center-width/2-3,b-size/2-3,width+6,size+6,color(s.backgroundColor,0),3);
    nativeText(center,b-size/2,size,color(s.color,0xff687080),text);
  };
  // One vertical span per pixel column, with an optional step at its end.
  function span(a,b,ink,thickness,fill,step) {
    const dx=Math.round(b[0])-Math.round(a[0]),count=Math.abs(dx)||1;
    for(let i=0;i<count;i++){
      const t=i/count, u=(i+1)/count;
      const from=step?a[1]:a[1]+(b[1]-a[1])*t;
      const to=step&&i<count-1?a[1]:a[1]+(b[1]-a[1])*u;
      const end=fill?a[2]+(b[2]-a[2])*t:to;
      rect(a[0]+dx*t,Math.min(from,end),1,Math.abs(end-from)+thickness,ink);
    }
  }
  function arc(a,b,inner,outer,ink) {
    const cx=x+w/2,cy=y+h/2;
    outer=Math.min(outer,Math.min(w,h)/2);
    inner=Math.max(0,inner);
    // Scanline fill avoids repeated blending of translucent arc pixels.
    if(!(outer>inner && b>a))return;
    const tau=2*Math.PI, count=Math.min(128,Math.ceil((b-a)*outer/3));
    const vertices=[];
    for(const [r,reverse] of [[outer,false],[inner,true]]) {
      for(let i=0;i<=count;i++){
        const t=a+Math.min(tau,b-a)*(reverse?count-i:i)/count;
        vertices.push([cx+r*Math.sin(t),cy-r*Math.cos(t)]);
      }
    }
    for(let row=Math.ceil(cy-outer);row<cy+outer;row++){
      const points=[];
      let prev=vertices[vertices.length-1];
      for(const cur of vertices){
        if((cur[1]>row)!==(prev[1]>row))
          points.push(cur[0]+(row-cur[1])*(prev[0]-cur[0])/(prev[1]-cur[1]));
        prev=cur;
      }
      points.sort((a,b)=>a-b);
      for(let i=1;i<points.length;i+=2)rect(points[i-1],row,points[i]-points[i-1],1,ink);
    }
  }
  // Split the longest edge near half total weight. The first pass allocates
  // space to groups, the second lays out their children below the titles.
  function treemap(m){
    const groups=new Map(),hits=[];
    data.forEach((d,i)=>{
      const parent=access(d,m.parent,i),id=parent??access(d,m.id,i);
      if(!groups.has(id))groups.set(id,{items:[],weight:0});
      const group=groups.get(id);
      const weight=+access(d,m.value,i);
      if(parent==null)group.title=access(d,m.groupLabel,i);
      if(weight>0){group.items.push({i,weight});group.weight+=weight;}
    });
    function split(items,left,top,width,height,draw){
      if(!items.length||width<1||height<1)return;
      if(items.length===1)return draw(items[0],left,top,width,height);
      const total=items.reduce((sum,it)=>sum+it.weight,0);
      let a=0,i=0;
      while(a<total/2&&i<items.length-1)a+=items[i++].weight;
      const dx=width>=height?width*a/total:0,dy=width>=height?0:height*a/total;
      split(items.slice(0,i),left,top,dx||width,dy||height,draw);
      split(items.slice(i),left+dx,top+dy,width-dx,height-dy,draw);
    }
    split([...groups.values()].filter(g=>g.weight),x,y,w,h,(group,a,b,c,d)=>{
      const pad=group.title?m.paddingTop||16:0;
      if(pad&&measure(11,group.title)<c)label(a+2,b+pad/2,group.title,m.groupLabelStyle,"left");
      split(group.items,a,b+pad,c-2,d-pad-2,({i,weight},left,top,width,height)=>{
        const row=data[i], [low,high]=p.colorScale?.domain||[-1,1];
        const k=m.colorValue?Math.round(clamp((access(row,m.colorValue,i)-low)/(high-low))*(palette.length-1)):
          ordinals.get(access(row,m.color,i))??i;
        const ink=color(palette[k%palette.length],0xff687080);
        rect(left,top,width-1,height-1,ink,+m.cornerRadii||0);
        hits.push({i,left,top,width,height});
        const caption=access(row,m.label,i);
        if(caption&&height>=16&&measure(12,caption)<width-2){
          label(left+width/2,top+height/2-(height>30?6:0),caption,{color:"#fff",...m.labelStyle});
          if(height>30&&m.valueLabel){
            const v=m.valueLabel(row,weight);
            if(measure(11,v)<width-2)label(left+width/2,top+height/2+7,v,{color:"#fff",...m.valueLabelStyle});
          }
        }
      });
    });
    p.pick=e=>hits.find(t=>x+e.x>=t.left&&x+e.x<t.left+t.width&&y+e.y>=t.top&&y+e.y<t.top+t.height)?.i;
  }
  function sankey(m){
    const nodes=data.map((d,i)=>({d,i,level:0,incoming:0,outgoing:0,left:0,right:0,edges:[],degree:0}));
    const edges=[];
    for(const link of m.links||[]){
      const from=nodes[link.source],to=nodes[link.target],v=+link.value;
      if(!from||!to||!(v>0))continue;
      to.incoming+=v;from.outgoing+=v;
      from.edges.push(to);to.degree++;
      edges.push({from,to,v});
    }
    const queue=nodes.filter(a=>!a.degree),columns=[];
    for(const a of queue){
      (columns[a.level]??=[]).push(a);
      a.amount=Math.max(a.incoming,a.outgoing);
      for(const b of a.edges){
        b.level=Math.max(b.level,a.level+1);
        if(!--b.degree)queue.push(b);
      }
    }
    if(queue.length!==nodes.length||!edges.length)return;
    const gap=m.nodePadding||8,width=m.nodeWidth||4;
    const unit=Math.min(...columns.map(col=>(h-gap*(col.length-1))/col.reduce((s,a)=>s+a.amount,0)));
    if(!(unit>0))return;
    for(const col of columns){
      let top=y;
      for(const a of col){
        a.x=x+(w-width)*a.level/(columns.length-1);
        a.y=top;a.height=a.amount*unit;
        top+=a.height+gap;
      }
    }
    for(const {from,to,v} of edges){
      const start=from.y+from.right,end=to.y+to.left,height=v*unit;
      const length=Math.max(1,to.x-from.x-width);
      for(let i=0;i<length;i++){
        const t=i/length;
        rect(from.x+width+i,start+(end-start)*t*t*(3-2*t),1,height,0x554582bf);
      }
      from.right+=height;to.left+=height;
    }
    for(const a of nodes){
      rect(a.x,a.y,width,a.height,color(palette[a.i%palette.length],0xff4582bf));
      if(m.nodeLabel){
        const pos=!a.level?-1:a.level===columns.length-1?1:0;
        label(a.x+pos*6,pos?a.y+a.height/2:a.y-8,access(a.d,m.nodeLabel,a.i),
          m.nodeLabelStyle,pos===-1?"right":pos?"left":"center");
      }
    }
  }
  p.pick=e=>{
    let best,dist=Infinity;
    data.forEach((d,i)=>{
      const delta=horizontal?Math.abs(Y(i)-y-e.y):Math.abs(X(value(d,i))-x-e.x);
      if(delta<dist){best=i;dist=delta;}
    });
    return best;
  };
  for(const mark of marks) {
    const {type,props:m}=mark;
    const s=m.style||{}, sy=m.scale==="y2"?Y2:Y;
    const stroke=color(s.stroke,0xff366af6), thick=Math.ceil(s.strokeWidth||1);
    const fill=color(s.fill,stroke);
    if(type==="Treemap")treemap(m);
    else if(type==="Sankey")sankey(m);
    else if(type==="RadialGrid"||type==="RadialLine"){
      const cx=x+w/2,cy=y+h/2,r=m.outerRadius||Math.min(w,h)/2;
      const tau=Math.PI*2;
      for(const ring of m.rings||[null]){
        const points=data.map((d,i)=>{
          const angle=tau*i/data.length;
          const length=r*(y+h-1-sy(ring??access(d,m.radius,i)))/(h-1||1);
          return [cx+length*Math.sin(angle),cy-length*Math.cos(angle)];
        });
        points.forEach((pt,i)=>{
          if(m.spokes)span([cx,cy],pt,stroke,1);
          if(i||m.closed||ring!=null)span(points[(i+points.length-1)%points.length],pt,stroke,thick);
          if(m.dot)rect(pt[0]-2,pt[1]-2,4,4,stroke,2);
        });
      }
      p.pick=e=>Math.round((Math.atan2(e.x-w/2,h/2-e.y)+tau)*data.length/tau)%data.length;
    } else if(type==="Grid") {
      for(const v of m.y||[]) rect(x,sy(v),w,thick,color(s.stroke,0xffe3e6ea));
      for(const v of m.x||[]) rect(X(v),y,thick,h,color(s.stroke,0xffe3e6ea));
    } else if(type==="PlotAxis") {
      const side=m.placement||"bottom", vertical=["left","right"].includes(side);
      const map=vertical?sy:X, ticks=m.tickValues||map.ticks(m.ticks||5), style=m.labelStyle||{};
      ticks.forEach((v,i)=>{
        const text=m.format?m.format(v,i):v;
        if(vertical) label(side==="left"?x-(style.paddingRight||4):x+w+(style.paddingLeft||4),
          map(v),text,style,side==="left"?"right":"left");
        else label(map(v),side==="top"?y-12:y+h+12,text,style,i===0?"left":i===ticks.length-1?"right":"center");
      });
    } else if(type==="PlotLabel") {
      for(const t of m.texts||[]) {
        const style=t.style||{};
        label(X(t.x)+(style.marginLeft||0),sy(t.y)+(style.marginTop||0),t.text,style,
          style.marginLeft?"left":t.align);
      }
    } else if(type==="Arc"||type==="Pie") {
      let a=m.startAngle||0;
      const range=(m.endAngle??2*Math.PI)-a;
      const draw=(end,ink)=>arc(a,end,m.innerRadius||0,m.outerRadius??Math.min(w,h)/2,ink);
      if(type==="Arc") draw(a+range,fill);
      else {
        const values=data.map((d,i)=>Math.max(0,access(d,m.value,i)));
        const sum=values.reduce((a,b)=>a+b,0);
        if(!sum)continue;
        values.forEach((v,i)=>{
          const end=a+range*v/sum;
          if(v) draw(end-(m.padAngle||0),color(palette[i%palette.length],fill));
          a=end;
        });
      }
    } else if(["Line","Area","Rule","Bar","Dot","Cell"].includes(type)) {
      let last;
      data.forEach((d,i)=>{
        const u=X(access(d,m.x,i)??value(d,i)), v=access(d,m.value??m.y1??m.y??p.y,i);
        if(v==null){last=null;return;}
        const k=access(d,m.color,i);
        if(!ordinals.has(k)) ordinals.set(k,ordinals.size);
        const ink=k==null?fill:color(palette[ordinals.get(k)%palette.length],fill);
        let base=access(d,m.base??m.y0,i)??0;
        if(m.stack){
          const key=m.stack+":"+i;
          base=stacks.get(key)||0;
          stacks.set(key,base+v);
        }
        const top=sy(v+(m.stack?base:0)), bottom=sy(base);
        if(horizontal&&type!=="Cell"){
          const a=X(base),b=X(v),cy=sy(i);
          const size=type==="Rule"?thick:h*(1-(p.yScale.paddingInner||0))/data.length;
          if(type==="Dot"){
            const r=+access(d,m.r,i)||3;
            rect(b-r,cy-r,r*2,r*2,ink,r);
          }else rect(Math.min(a,b),cy-size/2,Math.abs(b-a),size,ink);
        } else if(type==="Line"||type==="Area"){
          const point=[u,top,bottom],area=type==="Area";
          const wash=s.fill?fill:color(m.backgroundStyle?.backgroundImage,(stroke&0xffffff)|0x24000000);
          if(last)span(last,point,area?wash:stroke,area?0:thick,area,m.curve==="stepAfter");
          last=point;
        } else if(type==="Dot") {
          const r=+access(d,m.r,i)||3;
          rect(u-r,top-r,r*2,r*2,ink,r);
        } else if(type==="Cell") {
          const height=h/Math.max(1,p.yScale?.domain?.length||data.length);
          const center=sy(access(d,m.y,i)), [lo,hi]=p.colorScale?.domain||[0,1];
          const tint=palette[Math.round(clamp((v-lo)/(hi-lo))*(palette.length-1))];
          rect(u-band/2,center-height/2,band,height-1,color(tint,ink),+m.cornerRadii||0);
          if(m.label)label(u,center,access(d,m.label,i),m.labelStyle);
        } else {
          const width=type==="Rule"?thick:band/(barMarks.length||1);
          const left=barMarks.includes(mark)?u-band/2+barMarks.indexOf(mark)*width:u-width/2;
          rect(left,Math.min(top,bottom),width,Math.abs(top-bottom),ink);
          if(m.label)label(left+width/2,top-9,access(d,m.label,i),m.labelStyle);
        }
      });
    }
  }
};
