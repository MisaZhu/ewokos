import { mount, signal, View } from "nsh";
import { Window } from "nsh/desktop";

const opened = signal(false);

function toggle() {
  if (opened()) {
    Window.get("orange")?.close();
    Window.get("green")?.close();
  } else {
    Window.open(() => <View style={{flex:1, backgroundColor:"#ef7434"}}/>, {
      id:"orange", title:"Orange", parent:"main", defaultSize:{width:220,height:130}
    });
    Window.open(() => <View style={{flex:1, backgroundColor:"#1a9256"}}/>, {
      id:"green", title:"Green", parent:"main", defaultSize:{width:210,height:120}
    });
  }
  opened.set(!opened());
}

function App() {
  return <View onPress={toggle} style={{
    flex:1, backgroundColor:opened() ? "#5655ac" : "#0969da"
  }}/>;
}
mount(() => <Window id="main">{App}</Window>);
