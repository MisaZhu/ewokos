import { mount, signal, View } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Label, Row, colors, tr } from "./ui";

const swatches = [
  ["E24555","ED8538","F8C44F","62B176","428DED","9362DB"],
  ["C32042","D75A17","E89E27","229761","275BD4","6B44CC"],
  ["8C1648","AA3406","BE6815","08674B","173C96","462B85"],
  ["131923","324158","727E91","ABB5C4","D4DAE2","F8FAFC"]
];
function App() {
  const selection=signal(""), copied=signal(false);
  return <Page title={tr("Palette","调色板")}>
    {swatches.map((row,n) => <Row key={n} style={{flex:1,gap:4}}>
      {row.map(color => <View key={color} accessibilityLabel={"#"+color}
        style={{flex:1,height:"100%",backgroundColor:"#"+color,borderRadius:6,
          borderWidth:selection()===color ? 3:0,borderColor:colors().focus??"#ffffff"}}
        onPress={() => { selection.set(color); copied.set(p11Service("#"+color)); }} />)}
    </Row>)}
    <Label text={selection() ? "#"+selection()+"   "+(copied()?tr("Copied","已复制"):tr("Copy failed","复制失败")):
      tr("Tap a color to copy","点击色块复制色值")} />
  </Page>;
}
mount(() => <Window id="main" renderer="nsh-xwin">{App}</Window>);
