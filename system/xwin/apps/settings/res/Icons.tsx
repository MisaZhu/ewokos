import { Canvas, Path2D, View } from "nsh";

// Paths share a 24-unit view box. Bare glyphs also appear in detail rows.
const blue="#078af9", gray="#92949b";
const lens="M16 16L21 21 M17 10.5A6.5 6.5 0 1 1 4 10.5A6.5 6.5 0 1 1 17 10.5Z";
const wifi="M4 9Q12 2 20 9 M7 12.6Q12 8.2 17 12.6 M10 16Q12 14 14 16";
const globe="M20 12A8 8 0 1 1 4 12A8 8 0 1 1 20 12Z M4 12H20 M12 4C5 9 8 18 12 20C16 18 19 9 12 4 M6 7Q12 11 18 7 M6 17Q12 13 18 17";
const user="M15.5 8A3.5 3.5 0 1 1 8.5 8A3.5 3.5 0 1 1 15.5 8 M5 20Q5 13 12 13Q19 13 19 20Z";
const cog="M19 12A7 7 0 1 1 5 12A7 7 0 1 1 19 12Z M15 12A3 3 0 1 1 9 12A3 3 0 1 1 15 12Z"+
  Array.from({length:14},(_,i)=>{
    const x=Math.cos(i*Math.PI/7), y=Math.sin(i*Math.PI/7);
    return "M"+(12+x*7).toFixed(1)+" "+(12+y*7).toFixed(1)+"L"+(12+x*10).toFixed(1)+" "+(12+y*10).toFixed(1);
  }).join("");
// Tile color, outline, solid, stroke width.
const icons:Record<string,[string,string,string?,number?]>={
  account:["#859bb4","",user],
  family:["#6c7ada","M3 18Q5 11 9 15 M21 18Q19 11 15 15",user],
  wifi:[blue,wifi,"M10 16H14L12 18Z",2.2],
  bluetooth:[blue,"M7 7L16 16L11 20V4L16 8L7 17"],
  network:[blue,globe,"",1.2],
  vpn:[blue,"M12 4L19 7V12Q19 17 12 20Q5 17 5 12V7Z M9 12L11 14L15 10"],
  battery:["#34c759","","M6 8H17Q19 8 19 10V14Q19 16 17 16H6Q4 16 4 14V10Q4 8 6 8 M20 10H21V14H20Z"],
  general:[gray,cog],
  access:[blue,"M21 12A9 9 0 1 1 3 12A9 9 0 1 1 21 12Z M6 9Q12 11 18 9 M9 18L12 10L15 18","M10.5 6H13.5V8.5H10.5Z"],
  appearance:["#17171a","M20 12A8 8 0 1 1 4 12A8 8 0 1 1 20 12Z","M12 4A8 8 0 0 0 12 20Z"],
  dock:["#18181c","M4 6H20V18H4Z M4 9H20 M8 15H16"],
  display:[blue,"M12 3V6 M12 18V21 M3 12H6 M18 12H21 M5 5L7 7 M17 17L19 19 M5 19L7 17 M17 7L19 5","M16 12A4 4 0 1 1 8 12A4 4 0 1 1 16 12"],
  menu:[gray,"M7 5H17A2.5 2.5 0 0 1 17 10H7A2.5 2.5 0 0 1 7 5 M7 14H17A2.5 2.5 0 0 1 17 19H7A2.5 2.5 0 0 1 7 14","M6 6H10V9H6Z M14 15H18V18H14Z"],
  siri:["#7155cc","M3 12Q6 1 12 12T21 12 M3 12Q6 23 12 12T21 12 M3 12H21"],
  spotlight:[gray,lens],
  wallpaper:["#08bdde","M12 12C-1 -4 25 -4 12 12C-1 28 25 28 12 12C-4 -1 -4 25 12 12C28 -1 28 25 12 12Z"],
  notifications:["#ff404b","","M5 17L7 14V10A5 5 0 0 1 17 10V14L19 17Z M10 18H14Q12 22 10 18"],
  sound:["#fb315c","M14 9Q17 12 14 15 M17 6Q23 12 17 18","M4 10H7L12 5V19L7 14H4Z"],
  focus:["#6558fa","","M11 4A8 8 0 1 0 20 14Q9 16 11 4"],
  screen:["#6558fa","M7 5H17L16 9L8 15L7 19H17L16 15L8 9Z"],
  screenlock:["#151517","M8 11V8A4 4 0 0 1 16 8V11","M6 10H18V19H6Z"],
  privacy:[blue,"M8 14V6 M11 14V4 M14 14V5 M17 14V7","M5 11L9 14V12H18Q18 21 12 20Q8 20 5 11"],
  touch:["#f95772","M5 12C5 1 19 1 19 12 M7 16C9 13 6 8 12 8S14 15 18 17 M10 19C12 16 10 11 12 11S12 16 15 20"],
  users:[blue,"M3 18Q5 11 9 15 M21 18Q19 11 15 15",user],
  lock:["","M7 12V8A5 5 0 0 1 17 8V12","M5 10H19V21H5Z",2],
  signal:["",wifi,"M10 16H14L12 18Z",2.4],
  next:["","M8 4L16 12L8 20","",2],
  back:["","M16 4L8 12L16 20","",2],
  check:["","M4 12L10 18L20 5","",2.5],
  search:["",lens,"",2],
  more:["","M22 12A10 10 0 1 1 2 12A10 10 0 1 1 22 12Z","M6 11H9V14H6Z M11 11H14V14H11Z M16 11H19V14H16Z"],
};
export function Icon({id,size,color}:{id:string;size:number;color?:string}) {
  const [bg,line,solid,weight]=icons[id]||icons.general;
  const pen=color||(bg?"#ffffff":"#26262a");
  return <View style={{width:size,height:size,backgroundColor:bg||"transparent",borderRadius:Math.round(size*(id==="account"?.5:.25))}}>
    <Canvas style={{width:size,height:size}} draw={(ctx:any)=>{
      ctx.scale(size/24,size/24);
      ctx.strokeStyle=ctx.fillStyle=pen;
      ctx.lineWidth=weight||1.6;
      if(line)ctx.stroke(new Path2D(line));
      if(solid)ctx.fill(new Path2D(solid));
    }}/>
  </View>;
}
