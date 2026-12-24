// The panel is part of the signed-in session's executable, never a script
// selected by a client. Compile with exactly the same JSX transform as P11.
const fs=require('node:fs');
const vm=require('node:vm');
function compile() {
  const context=vm.createContext({});
  vm.runInContext(fs.readFileSync('res/compiler.js','utf8'),context);
  return context.compileTSX(fs.readFileSync('res/resident.tsx','utf8'));
}
module.exports=compile;
if(require.main===module) {
  const js=compile();
  const names=[...new Set(js.match(/\bR[ASD]_[A-Z_]+\b/g))];
  console.log('static const struct {const char *name;int value;} symbols[] = {');
  for(const key of names) console.log('{"'+key+'",'+key+'},');
  console.log('};');
  console.log('static const unsigned char panel_js[]={'+[...Buffer.from(js),0].join(',')+'};');
}
