import { mount, signal, View } from "nsh";
import { Window } from "nsh/desktop";

const stage = signal(0);

function advance() {
  const n = stage() + 1;
  stage.set(n);
  if (n <= 2) Window.open(() => <View style={{flex:1}}/>, {
    id: "aux"+n, title: n === 1 ? "Detach" : "Restart",
    defaultSize: {width: 200, height: 120},
  });
}

function App() {
  return <View onPress={advance} style={{
    flex: 1, backgroundColor: ["#0969da","#1a9256","#ce2020","#5655ac"][stage()]
  }}/>;
}
mount(() => <Window id="main">{App}</Window>);
