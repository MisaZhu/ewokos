import { mount, signal, Scroll, View, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Field, Label, Row, colors, tr } from "./ui";

const address = signal("about:home");
const model = signal(p11Service(1,address()));
const error = signal("");
function navigate(action, value = 0) {
  try {
    const next = p11Service(action,value);
    if (action >= 1 && action <= 3) address.set(next.url);
    model.set(next);
    error.set("");
  } catch (_) { error.set(tr("Invalid address", "地址无效")); }
}
function App() {
  setInterval(() => { if(model().loading) { const result=p11Service(0); if(!result.loading) model.set(result); } }, 160);
  const state = model();
  // Long reader errors can consume the entire remaining height beside
  // the paging buttons. Keep them scrollable with the document on tiles.
  const compact = windowSize().width<560 || windowSize().height<360;
  const message = error() || state.message;
  return <Page title={tr("Browser", "浏览器")}>
    <Row>
      <Button disabled={!state.back || state.loading} onPress={() => navigate(2)} label={tr("Back","返回")} />
      <Button onPress={() => navigate(1,"about:home")} disabled={state.loading} label={tr("Home","主页")} />
      <Field testID="browser-address" value={address()} onChange={address.set} onSubmit={() => navigate(1,address())} style={{flex:1}} placeholder="http://  /  /home/…" />
      <Button primary onPress={() => navigate(1,address())} disabled={state.loading} label={tr("Go","转到")} />
    </Row>
    <Scroll style={{flex:1,backgroundColor:colors().panel}}>
      {compact&&<Label muted text={message} style={{padding:5}}/>}
      {state.rows.map((row,i) => <View key={i} style={{padding:5}}
          onPress={row.link<0 ? undefined : () => navigate(3,row.link)}>
        <Label text={row.text} size={row.heading ? 20:15}
          style={{color:row.link>=0 ? colors().accent : colors().ink}} />
      </View>)}
    </Scroll>
    <Row>
      <Button onPress={() => navigate(4)} disabled={!state.prev} label={tr("Previous","上一页")} />
      <Button onPress={() => navigate(5)} disabled={!state.next} label={tr("Next","下一页")} />
      {!compact&&<Label muted style={{flex:1}} text={message}/>}
    </Row>
  </Page>;
}
mount(() => <Window id="main" renderer="nsh-xwin">{App}</Window>);
