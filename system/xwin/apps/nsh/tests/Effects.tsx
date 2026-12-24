import {mount,View,Text,signal} from "nsh";
import {Window} from "nsh/desktop";

const sheet = {
  "#examples > View.tile:first-child": "bg-radial from-white to-blue-600",
  "#examples > .tile + .tile:last-child": "bg-conic from-red-500 via-green-500 to-blue-500",
  "#control > .caption": "text-white text-lg font-bold"
};
const position = (left:number,top:number,width:number,height:number) =>
  ({position:"absolute",left,top,width,height});
const animations=["spin","ping","pulse","bounce"];
mount(()=>{
  const changed=signal(false);
  return <Window renderer="nsh-xwin">
    <View class="flex-1 bg-slate-100" styleSheet={sheet}>
      <Text class="font-bold text-2xl text-slate-900" style={position(28,26,420,42)}>Widget++ motion</Text>
      <View id="examples" style={position(24,92,432,166)}>
        <View class="tile rounded-xl" style={position(0,0,208,166)}/>
        <View class="tile rounded-xl" style={position(224,0,208,166)}/>
      </View>
      <Text class="text-sm text-secondary text-center" style={position(24,270,208,28)}>Radial</Text>
      <Text class="text-sm text-secondary text-center" style={position(248,270,208,28)}>Conic</Text>
      {animations.map((name,i)=><View key={name} style={position(24+i*108,324,108,110)}>
        <View class={"bg-violet-500 rounded-lg animate-"+name} style={position(34,20,40,40)}/>
        <Text class="text-center text-secondary" style={position(0,80,108,26)}>{name}</Text>
      </View>)}
      <View id="control" class={"items-center justify-center rounded-xl transition-colors duration-1000 shadow-lg "+
          (changed()?"bg-green-500":"bg-blue-600")} style={position(48,476,384,68)}
          onPress={()=>changed.set(!changed())}>
        <Text class="caption">Switch color</Text>
      </View>
    </View>
  </Window>;
});
