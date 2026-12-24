import { View, Text, Scroll, signal, windowSize } from "nsh";
import { Row, Button, IconButton, Icon, Input, SearchField, Checkbox, Radio, Switch, Slider, Progress,
  StatusBar, Avatar, Tabs, Menu, Select, Dropdown, Sidebar, CommandPalette, Toast, Label,
  WindowHeader, Dialog, EmptyState, TextArea, ListItem, colors, tr, metrics } from "@ewok/ui";

export function Showcase({onClose}) {
  const section=signal(0), checked=signal(true), volume=signal(42), message=signal(""), text=signal("");
  const pick=signal(1),confirm=signal(false);
  const c=colors(),wide=windowSize().width>=620;
  const items=[{label:tr("Home","主页"),value:1,icon:"home"},
    {label:tr("Files","文件"),value:2,icon:"folder"},{label:tr("Recent","最近"),value:3,icon:"clock"}];
  const pages=[tr("Controls","控件"),tr("Lists","列表"),tr("Search","搜索")].map((label,value)=>({label,value}));
  return <View style={{flex:1,padding:12,gap:8,backgroundColor:c.bg}}>
    <WindowHeader title={tr("Ewok UI","界面组件")} onClose={onClose}/>
    <Tabs items={pages} value={section()} onChange={section.set}/>
    <Scroll touchScroll style={{flex:1}}><View style={{gap:12,maxWidth:760}}>
      {section()===0&&<View style={{gap:12}}>
        <View class="flex-row items-center gap-3 rounded-lg bg-ew-surface p-3">
          <Avatar name="Ewok"/>
          <View style={{flex:1}}>
            <Text class="text-ew-ink font-bold" style={{fontSize:metrics.body}}>Endor · 中文 123</Text>
            <Text class="text-ew-muted" style={{fontSize:metrics.caption}}>@ewok/ui</Text>
          </View><Icon name="grid" tint={c.accent}/>
        </View>
        <Row><Button primary label={tr("Save","保存")} icon="save" onPress={()=>confirm.set(true)}/>
          <Button disabled label={tr("Disabled","已禁用")}/>
          <IconButton icon="plus" label={tr("Add","添加")} onPress={()=>volume.set(Math.min(100,volume()+5))}/>
        </Row>
        <Switch label={tr("Notifications","通知")} checked={checked()} onChange={checked.set}/>
        <Checkbox label={tr("Show badges","显示标记")} disabled={!checked()} checked={checked()} onChange={checked.set}/>
        <Row>{items.slice(0,2).map(i=><Radio key={i.value} checked={pick()===i.value} label={i.label} onChange={()=>pick.set(i.value)}/>)}</Row>
        <StatusBar text={tr("Level","级别")+" · "+volume()+"%"}/>
        <Slider value={volume()} label={tr("Level","级别")} style={{marginHorizontal:10}} onChange={volume.set}/>
        <Progress value={volume()}/>
        <Input placeholder={tr("Your name","你的名字")} value={text()} onChange={text.set}/>
        <TextArea placeholder={tr("Description","备注")} value={text()} onChange={text.set}/>
      </View>}
      {section()===1&&<Row style={{alignItems:"flex-start"}}>
        {wide&&<Sidebar items={items} value={pick()} onChange={pick.set}/>}
        <View style={{flex:1,gap:8}}>
          <ListItem icon="settings" label={tr("Settings","设置")} detail="Ctrl + ,"/>
          <Select items={items} value={pick()} onChange={pick.set}/>
          <Dropdown label={tr("Go to","跳转")} items={items} onChange={pick.set}/>
          {!wide&&<Menu items={items} value={pick()} onChange={pick.set}/>}
          <EmptyState title={tr("Empty folder","空文件夹")}/>
        </View>
      </Row>}
      {section()===2&&<CommandPalette items={items} onChange={value=>message.set(items[value-1].label)}/>}
    </View></Scroll>
    {!!message()&&<Toast text={message()} onClose={()=>message.set("")}/>}
    <Dialog open={confirm()} title={tr("Save example?","保存示例？")} onClose={()=>confirm.set(false)}>
      <Button primary label={tr("Confirm","确认")} onPress={()=>{confirm.set(false);message.set(tr("Saved in memory","已保存在内存中"));}}/>
    </Dialog>
  </View>;
}
