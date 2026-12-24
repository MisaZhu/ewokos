// QEMU asserts the controlled model via these colors, independently of glyphs.
import { mount, signal, Input, Scroll, View } from "nsh";
import { Window } from "nsh/desktop";
const sample="Aé中🙂";
const source=signal(sample), target=signal(""), selection=signal(false);
const taps=signal(0), holds=signal(0), moved=signal(false), zoomed=signal(false);
const style={height:60,backgroundColor:"#ffffff",padding:12};
function App() {
  return <View style={{flex:1,backgroundColor:"#fafafa"}}>
    <Input key="source" value={source()} onChange={source.set} style={style}
      onSelectionChange={s=>selection.set(s.end===sample.length && !s.start)}/>
    <Input key="target" value={target()} onChange={target.set} style={style}/>
    <View style={{height:16,backgroundColor:selection()?"#7137cc":"#393939"}}/>
    <View style={{height:24,backgroundColor:target()===sample?"#0ba569":target()==="Aé中"?"#a37722":
      target()==="x"?"#1155ac":target()===""?"#ccddee":"#bb1010"}}/>
    <View style={{height:80,backgroundColor:taps()===1 && holds()===1?"#45a790":
        taps()>1?"#bb1010":taps()?"#6a478b":"#3765dd"}}
      onPress={()=>taps.set(taps()+1)} onLongPress={()=>holds.set(holds()+1)}/>
    <View style={{height:32,backgroundColor:moved()&&zoomed()?"#9b18c4":moved()?"#78aabb":"#556677"}}/>
    <Scroll style={{height:268}} minimumZoomScale={1} maximumZoomScale={4}
      onScroll={e=>{if(e.offset.y>0)moved.set(true);if(e.zoomScale>1.1)zoomed.set(true);}}>
      <View style={{height:700,backgroundColor:"#2387ad"}}/>
    </Scroll>
  </View>;
}
mount(()=><Window id="main">{App}</Window>);
