"""Exercise guest compilation of unbundled WGSL, uniforms and texture sampling."""
import argparse
from pathlib import Path
import re
import subprocess
import time
from test_nsh_gallery import image, machine, qmp, wait_for, click


def prepare(res):
    (res / "gallery/App.tsx").write_text("""
import { mount, signal, View, Text, Shader, ShaderEffect } from "nsh";
import { Window } from "nsh/desktop";

function App(){
  const flipped = signal(false);
  const surface = `
    struct Uniforms { tint: vec3<f32>, colors: array<vec4f, 8>, }
    fn gain(x: f32) -> f32 {
      var t = 0.0;
      for (var i = 0; i < 5; i++) {
        if (i == 2) { continue; }
        t += x;
      }
      return sqrt(t);
    }
    fn shade(uv: vec2f) -> vec4f {
      let col = uniforms.tint.bgr * gain(0.25);
      let basis = mat2x2f(vec2f(0.,1.), vec2f(1.,0.));
      var palette = array<vec3f, 2>(col, col.gbr);
      palette[1] *= uniforms.colors[1].rgb;
      let p = transpose(basis)*uv;
      switch u32(step(0.5,p.y)) {
        case 0u: { return vec4f(palette[0],1.); }
        default: { return vec4f(palette[1],1.); }
      }
    }`;
  const filter = `
    fn shade(uv: vec2f) -> vec4f {
      let c = sample_content(uv);
      return vec4f(c.bgr, 1.0);
    }`;
  return <View style={{flex:1,padding:80,gap:20}}>
    <View style={{width:200,height:70}} onPress={()=>flipped.set(!flipped())}>
      <Text>{flipped()?"Flipped":"FlipShader"}</Text>
    </View>
    <Shader style={{width:160,height:100}} source={surface}
      uniforms={{tint:flipped()?[0,1,0]:[0,0,1],colors:["#000000","#ffffff"]}}/>
    <ShaderEffect style={{width:130,height:100}} source={filter}>
      <View style={{flex:1,backgroundColor:"#912345"}}/>
    </ShaderEffect>
  </View>;
}
mount(() => <Window id="main">{App}</Window>);
""")


def run(args):
    work = args.output.resolve()
    work.mkdir(parents=True, exist_ok=True)
    log = work / "serial.log"
    cmd = machine(image(work, prepare), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
        cmd[4] = "host"
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            qmp(proc, "qmp_capabilities")
            for label, colors in (("FlipShader", ("ff0000", "0000ff")),
                                  ("Flipped", ("00ff00", "ff0000"))):
                wait_for(proc, log, "=" + label, time.monotonic()+90)
                time.sleep(1)
                path = work / (label + ".ppm")
                qmp(proc, "screendump", filename=str(path), format="ppm")
                pixels = path.read_bytes().split(b"\n", 3)[3]
                for (left, top), color in zip(((830, 537), (910, 537), (830, 657)),
                                              (*colors, "452391")):
                    span = bytes.fromhex(color) * 60
                    lines = sum(pixels.startswith(span, (y*2560+left)*3)
                                for y in range(top, top+100))
                    print(label, color, lines)
                    assert lines >= 90, "missing shader raster"
                if label == "FlipShader":
                    x,y = re.findall(r"(\d+),(\d+)=FlipShader",log.read_text(errors="replace"))[-1]
                    click(proc, 740+int(x), 367+int(y))
        finally:
            if proc.poll() is None:
                qmp(proc, "quit")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args())
