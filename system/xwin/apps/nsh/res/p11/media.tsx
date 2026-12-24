import { mount, signal, Video, View } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Field, Label, Row, colors, tr } from "./ui";

const sample="/apps/nsh/res/flower.mp4";
const path=signal(sample), movie=signal(sample), pcm=signal(null);
const paused=signal(true), muted=signal(true), failed=signal(false);
const position=signal(0), duration=signal(0);
const aspect=signal(16/9), bounds=signal({width:334,height:188});
let player;
function resize({bounds:{size}}) {
  if(size.width!==bounds().width || size.height!==bounds().height)
    bounds.set(size);
}
function openFile(file) {
  if (file && (!file.startsWith("/") || file.length>500)) { failed.set(true); return; }
  path.set(file);
  paused.set(true);
  position.set(0);
  failed.set(false);
  if (/\.mp4$/i.test(file)) {
    p11Service(5);
    pcm.set(null);
    movie.set(file);
    player?.seek(0);
  } else {
    movie.set("");
    try { pcm.set(p11Service(1,file)); } catch (_) { failed.set(true); }
  }
}
function seek(delta) {
  if(movie()) player?.seek(delta ? position()+delta : 0);
  else pcm.set(p11Service(delta<0 ? 3 : delta>0 ? 4 : 6));
}
function App() {
  setInterval(() => {
    if(!movie() && pcm()?.playing) {
      const next=p11Service(0);
      if(next) pcm.set(next);
    }
  },20);
  const playing=movie() ? !paused() : pcm()?.playing;
  const elapsed=movie() ? position() : pcm()?.position;
  const length=movie() ? duration() : pcm()?.length;
  const width=Math.max(1,Math.floor(Math.min(bounds().width,bounds().height*aspect())));
  return <Page compactBelow={420} title={tr("Media","媒体")}>
    <Row>
      <Field testID="media-path" style={{flex:1}} value={path()} onChange={path.set} onSubmit={() => openFile(path())} placeholder={tr("Local WAV or MP4","本地 WAV 或 MP4 文件")} />
      <Button primary label={tr("Open","打开")} onPress={() => openFile(path())} />
    </Row>
    <Row>
      <Button label={tr("Sample","视频示例")} onPress={() => openFile(sample)} />
      <Button label={tr("Sound check","试音")} onPress={() => openFile("")} />
      {movie() && <Button label={muted()?tr("Unmute","开启声音"):tr("Mute","静音")} onPress={() => muted.set(!muted())} />}
    </Row>
    <View onLayout={resize} style={{flex:1,backgroundColor:colors().panel,alignItems:"center",justifyContent:"center",overflow:"hidden"}}>
      {movie() ? <Video ref={player} src={movie()} paused={paused()} muted={muted()}
        style={{width:width,height:Math.round(width/aspect()),backgroundColor:"#111827"}}
        onLoad={m => { duration.set(m.duration); if(m.width && m.height) aspect.set(m.width/m.height); }} onEnd={() => paused.set(true)}
        onProgress={e => position.set(e.currentTime)} onError={() => failed.set(true)} /> :
        <Label text={pcm()?.message || ""} />}
    </View>
    <Label text={failed() ? tr("Could not open file","无法打开文件") :
      Math.floor(elapsed||0)+" / "+Math.floor(length||0)+" s"} />
    <Row>
      <Button label="-5s" onPress={() => seek(-5)} />
      <Button label={tr("Restart","重播")} onPress={() => seek(0)} />
      <Button primary label={playing ? tr("Pause","暂停"):tr("Play","播放")} onPress={() => {
        if(movie()) { if(paused() && position()>=duration()) seek(0); paused.set(!paused()); }
        else pcm.set(p11Service(2));
      }} />
      <Button label="+5s" onPress={() => seek(5)} />
    </Row>
  </Page>;
}
mount(() => <Window id="main" renderer="nsh-xwin">{App}</Window>);
