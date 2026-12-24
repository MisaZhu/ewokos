import { mount, signal, Scroll } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Field, Label, Row, Card, tr } from "./ui";

const model = signal(p11Service(0));
const selected = signal(""), password = signal(""), message = signal("");
function update(action = 0) {
  const next = p11Service(action, selected(), password());
  if (!next.available || !next.rows.some(row => row.ssid === selected())) {
    selected.set("");
    password.set("");
  }
  if (JSON.stringify(model()) !== JSON.stringify(next)) model.set(next);
  if (action) message.set("");
}
function connect() {
  const size = encodeURIComponent(password()).replace(/%[A-F0-9][A-F0-9]/g,"x").length;
  if (size < 8 || size > 63) {
    message.set(tr("Use 8–63 bytes", "请输入 8–63 字节的密码"));
    return;
  }
  try { update(2); } finally { password.set(""); }
}
function App() {
  setInterval(() => update(), 2500);
  const state = model();
  return <Page compactBelow={400} title={tr("Network", "网络")}>
    <Row>
      <Label text={state.state} style={{flex:1}} />
      <Button label={tr("Rescan", "重新扫描")} onPress={() => update(1)} />
    </Row>
    <Label muted text={state.address} />
    <Row>
      <Field testID="network-password" masked value={password()} onChange={password.set} style={{flex:1}}
        placeholder={selected() ? tr("Passphrase", "密码") : tr("Choose a network", "请选择网络")} />
      <Button primary disabled={!selected()} label={tr("Connect", "连接")} onPress={connect} />
    </Row>
    <Label muted text={message() || state.message || selected()} />
    <Scroll style={{flex:1}}>
      {state.rows.length ? state.rows.map((row,i) =>
        <Button key={i} primary={row.ssid===selected()} style={{marginBottom:6}}
          label={row.ssid+"   "+row.auth+"   "+row.rssi+" dBm"}
          onPress={() => { selected.set(row.ssid); password.set(""); message.set(row.ssid); }} />
      ) : <Card><Label text={state.available ? tr("No networks found", "未找到网络") :
          tr("Wi-Fi adapter unavailable", "无线网卡不可用")} /></Card>}
    </Scroll>
  </Page>;
}
mount(() => <Window id="main" renderer="nsh-xwin">{App}</Window>);
