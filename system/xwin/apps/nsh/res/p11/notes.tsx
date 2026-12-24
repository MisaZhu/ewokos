import { View, mount, signal, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Field, Label, Row, tr } from "./ui";

const call=(globalThis as any).nativeDaily;
function App() {
  const text=signal(""), message=signal("");
  function paste() {
    if(!call("paste")) return message.set(tr("Clipboard unavailable","剪贴板不可用"));
    let retries=0;
    function receive() {
      const s=call("take");
      if(s!=null) {
        if(globalThis.nativeFitsText && !globalThis.nativeFitsText(text()+s))
          message.set(tr("Note too large","便笺过大"));
        else text.update(old=>old+s);
      }
      else if(++retries<16) setTimeout(receive,80);
    }
    setTimeout(receive,60);
  }
  return <Page title={tr("Notes","便笺")}>
    <Row>
      <Button label={tr("Copy","复制")} onPress={()=>message.set(call("copy",text())?tr("Copied","已复制"):tr("Copy failed","复制失败"))}/>
      <Button label={tr("Paste","粘贴")} onPress={paste}/>
      <Label muted style={{flex:1,numberOfLines:1}} text={message()}/>
    </Row>
    <Field testID="notes-text" nativeEditor multiline onLimit={()=>message.set(tr("Note too large","便笺过大"))} value={text()} placeholder={tr("Start typing...","开始输入…")} onChange={v=>{text.set(v);message.set("");}} style={{flex:1,fontSize:17}}/>
    {windowSize().height>=260&&<Label muted text={tr("Ctrl + Space   Pinyin","Ctrl + Space   拼音")}/>}
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
