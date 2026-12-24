import { mount, signal, Video, View, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Button, Field, Label, Row, Icon, Slider, colors, tr } from "./ui";

const sample="/apps/nsh/res/flower.mp4";
const path=signal(sample), movie=signal(sample), pcm=signal(null), error=signal("");
const paused=signal(true), muted=signal(true), position=signal(0), duration=signal(0);
const aspect=signal(16/9), bounds=signal({width:320,height:180});
let player;
function resize({bounds:{size}}) {
  if(size.width!==bounds().width || size.height!==bounds().height)
    bounds.set(size);
}
function clock(seconds){
  const n=Math.max(0,Math.floor(seconds||0));
  return Math.floor(n/60)+":"+(n%60<10?"0":"")+n%60;
}
function fail(){
  paused.set(true);
  movie.set(""); pcm.set(null);
  error.set(tr("Cannot open video. Choose a local MP4.","无法打开视频，请选择本地 MP4。"));
}
function openFile(input) {
  const file=input.trim();
  paused.set(true); muted.set(true); position.set(0); duration.set(0);
  error.set(""); pcm.set(null); p11Service(5);
  if(!file.startsWith("/")||file.length>500||/[\0\r\n]/.test(file)||!(/\.(wav|mp4)$/i.test(file))){
    movie.set("");
    error.set(tr("Enter a local MP4 or WAV path","请输入本地 MP4 或 WAV 的绝对路径"));
    return;
  }
  path.set(file);
  if(/\.mp4$/i.test(file)){
    if(!p11Service(8,file))return fail();
    if(file===movie()&&player){
      player.seek(0);
    }else movie.set(file);
    return;
  }
  movie.set("");
  try {pcm.set(p11Service(1,file));}catch(_){pcm.set(null);}
  if(!pcm()?.ready)error.set(tr("Use 16-bit PCM WAV, up to 32 MiB","请选择不超过 32 MiB 的 16 位 PCM WAV 文件"));
}
function seek(t){
  if(movie())player?.seek(Math.max(0,Math.min(duration(),t)));
  else if(pcm()?.ready)pcm.set(p11Service(7,Math.round(t*1000)));
}
function toggle(){
  if(movie()){
    if(paused()&&position()>=duration())seek(0);
    paused.set(!paused());
  }else if(pcm()?.ready)pcm.set(p11Service(2));
}
function App() {
  setInterval(() => {
    if(!movie() && pcm()?.playing) {
      const next=p11Service(0);
      if(next) pcm.set(next);
    }
  },20);
  const playing=movie()?!paused():pcm()?.playing;
  const elapsed=movie()?position():pcm()?.position||0;
  const length=movie()?duration():pcm()?.length||0;
  const width=Math.max(1,Math.floor(Math.min(bounds().width,bounds().height*aspect())));
  const c=colors(),small=windowSize().width<450;
  const button={height:44,paddingHorizontal:small?5:10},single={numberOfLines:1};
  const failed=!!error(),info=pcm()?.message||"";
  const audioError=info==="Audio output unavailable"||info==="Audio write failed";
  return <View style={{flex:1,padding:8,gap:4,backgroundColor:c.bg}}>
    <Row style={{gap:4}}>
      <Field testID="media-path" style={{flex:1,height:44}} value={path()} onChange={path.set}
        onSubmit={()=>openFile(path())} placeholder={tr("Local WAV or MP4","本地 WAV 或 MP4 文件")}/>
      <Button style={button} primary label={tr("Open","打开")} onPress={()=>openFile(path())}/>
      <Button style={button} label={tr("Sample","示例")} onPress={()=>openFile(sample)}/>
      {movie()&&<Button style={button} label={muted()?tr("Unmute","开声音"):tr("Mute","静音")} onPress={()=>muted.set(!muted())}/>}
    </Row>
    <View onLayout={resize} style={{flex:1,backgroundColor:c.panel,borderRadius:c.radius,
        alignItems:"center",justifyContent:"center",overflow:"hidden"}}>
      {movie()?<Video ref={player} src={movie()} paused={paused()} muted={muted()}
        style={{width,height:Math.max(1,Math.round(width/aspect())),backgroundColor:c.panel}}
        onLoad={m=>{duration.set(m.duration);if(m.width&&m.height)aspect.set(m.width/m.height);}}
        onEnd={()=>paused.set(true)} onProgress={e=>{position.set(e.currentTime);duration.set(e.duration);}}
        onError={fail}/>:
        <View style={{alignItems:"center",gap:6}}>
          {windowSize().height>260&&<Icon name={failed?"file":"clock"} size={36} tint={failed?c.danger:c.accent}/>}
          <Label text={error()||(audioError?tr("Audio output unavailable","音频输出不可用"):info.startsWith("PCM")?info:
            playing?tr("Playing","正在播放"):tr("Paused","已暂停"))} style={{color:failed||audioError?c.danger:c.ink}}/>
        </View>}
    </View>
    <Row style={{paddingHorizontal:6}}>
      <Label size={14} text={clock(elapsed)} style={single}/>
      <Slider label={tr("Seek","播放位置")} style={{flex:1,height:44,marginHorizontal:6}}
        value={elapsed} max={length||1} step={0.05} onChange={seek} disabled={!length}/>
      <Label muted size={14} text={clock(length)} style={single}/>
    </Row>
    <Row style={{justifyContent:"center",gap:small?4:8}}>
      <Button style={{...button,width:small?76:98}} label={tr("Restart","重播")} disabled={failed} onPress={()=>seek(0)}/>
      <Button style={{...button,width:small?54:68}} label="-5s" disabled={failed} onPress={()=>seek(elapsed-5)}/>
      <Button style={{...button,width:small?84:104}} primary disabled={failed}
        label={playing?tr("Pause","暂停"):tr("Play","播放")} onPress={toggle}/>
      <Button style={{...button,width:small?54:68}} label="+5s" disabled={failed} onPress={()=>seek(elapsed+5)}/>
    </Row>
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
