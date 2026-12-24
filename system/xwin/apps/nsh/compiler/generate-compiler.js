import {build} from "esbuild";
import {readFileSync, writeFileSync} from "node:fs";
import {runInNewContext} from "node:vm";
const result = await build({
  entryPoints: ["index.js"],
  outfile: "../res/compiler.js",
  bundle: true,
  minify: true,
  target: "es2020",
  platform: "browser",
  metafile: true,
  write: false,
});
const code = result.outputFiles[0].text;
const sandbox = {};
runInNewContext(code, sandbox);
const js = sandbox.compileTSX('import {Text} from "nsh"; const n: number = 2; export default <Text>{n}</Text>');
if (!js.includes("require(") || !js.includes("__nshJSX(") || js.includes(": number"))
  throw new Error("Compilation failed");
const packages = new Set();
for (const input of Object.keys(result.metafile.inputs)) {
  if (input === "index.js") continue;
  const dir = input.match(/^node_modules\/(?:@[^/]+\/)?[^/]+/);
  if (!dir) throw new Error("Unknown source " + input);
  packages.add(dir[0]);
}
let notices = "";
for (const dir of [...packages].sort()) {
  const {name,version} = JSON.parse(readFileSync(dir + "/package.json"));
  notices += name + " " + version + "\n" +
    readFileSync(dir + "/LICENSE","utf8").replace(/[ \t]+$/gm,"").trimEnd() + "\n\n";
}
writeFileSync("../res/compiler.js", code);
writeFileSync("LICENSES.txt", notices.trimEnd() + "\n");
