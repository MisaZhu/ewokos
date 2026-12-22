// Exercise driver replies without sending any commands to hardware.
// Run with node tests/pages.js from the Settings app directory.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
require("../../nsh/res/compiler.js");

const calls = [], storage = new Map(), timers = [];
const services = {
  wifi: {state: '{"state":"connected","ssid":"Office","auth":"WPA2","channel":6,"rssi":-52}',
    list: '[{"ssid":"Office","bssid":"aa:bb:cc:dd:ee:ff"}]', manage: true, scan: "scan started"},
  bluetooth: {state: "state powered=1 ready=1 scanning=0 devices=1 pending=0",
    devices: "0: device AA:BB:CC:DD:EE:FF class=0x123 rssi=-60 connected=0 paired=1 le=0 appearance=1 name=Key Pad\n",
    scan: "scan_busy", "connect AA:BB:CC:DD:EE:FF": "connect_begin"},
  network: {ip: '[{"ip":"192.168.1.1","netmask":"255.255.255.0"}]'},
  battery: {"": {percent:72, charging:true}},
  general: {"": {machine:"virt", arch:"aarch64", cores:4, uptime:70}, monitor:true}
};
function nativeSettings(id, cmd) {
  calls.push([id,cmd]);
  return services[id]?.[cmd] ?? null;
}
const ns = {
  signal(value) {
    return Object.assign(()=>value, {set:v=>value=v, update:f=>value=f(value)});
  },
  Storage: {getItem:async key=>storage.get(key), setItem:async (key,v)=>storage.set(key,v)},
  View:"View", Text:"Text", Button:"Button", Switch:"Switch"
};
const pages = {};
const source = compileTSX(fs.readFileSync(path.join(__dirname,"../res/Pages.tsx"),"utf8"));
new Function("require","exports","__nshJSX","Fragment","globalThis","setInterval","setTimeout",source)(
  ()=>ns, pages, (type,props,...children)=>({type,props,children}), "Fragment",
  {nativeSettings}, ()=>{}, fn=>timers.push(fn));

async function check() {
  const navigated = [];
  const render = pages.createPages(id=>navigated.push(id));
  let nodes;
  function show(id,expected) {
    nodes=[];
    function visit(n) {
      if(Array.isArray(n))n.forEach(visit);
      else if(n && typeof n==="object") {
        nodes.push(n);
        visit(n.children);
      }
    }
    visit(render(id,580,500,1));
    const labels=nodes.filter(n=>n.type==="Text").map(n=>n.children[0]);
    assert.ok(labels.includes(expected), JSON.stringify(labels));
  }
  function click(text) {
    const button=nodes.find(n=>n.type==="Button" && JSON.stringify(n.children).includes('"'+text+'"'));
    assert.ok(button,text);
    button.props.onPress();
  }
  show("wifi","Connected to Office");
  click("Details...");
  show("wifi","-52 dBm");
  click("Join...");
  assert.ok(calls.some(([id,cmd])=>id==="wifi" && cmd==="manage"));
  click("Office");
  show("wifi","Remember");
  click("Remember");
  await Promise.resolve();
  show("wifi","Office");
  assert.deepEqual(JSON.parse(storage.get("settings.knownNetworks")),["Office"]);
  click("Network Details");
  assert.deepEqual(navigated,["network"]);
  show("network","192.168.1.1");
  show("bluetooth","Key Pad");
  click("Scan");
  show("bluetooth","Request failed. Try again.");
  click("Key Pad");
  show("bluetooth","Connect");
  nodes.filter(n=>n.type==="Switch").at(-1).props.onChange();
  click("Connect");
  assert.ok(calls.some(([id,cmd])=>id==="bluetooth" && cmd==="connect AA:BB:CC:DD:EE:FF"));
  services.bluetooth.devices=services.bluetooth.devices.replace("connected=0","connected=1");
  timers.shift()();
  show("bluetooth","Connected");
  show("battery","72%");
  show("general","0h 1m 10s");
  click("Processes");
  assert.ok(calls.some(([id,cmd])=>id==="general" && cmd==="monitor"));
  delete services.battery;
  delete services.wifi;
  show("battery","Battery data unavailable");
  show("wifi","No Wi-Fi adapter detected");
  console.log("System Settings pages passed");
}
check().catch(err=>{console.error(err);process.exitCode=1;});
