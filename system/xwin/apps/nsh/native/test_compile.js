'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const {join} = require('node:path');
const {tmpdir} = require('node:os');
const {spawnSync} = require('node:child_process');
const dir = fs.mkdtempSync(join(tmpdir(), 'nsh-negative-'));
const input = join(dir, 'app.tsx');
const output = join(dir, 'ui.h');
const source = fs.readFileSync(join(__dirname, 'Counter.tsx'), 'utf8');
try {
  for (const [from, to, diagnostic] of [
    ['signal, ', '', /missing named import for signal/],
    ['Text, ', '', /missing named import for Text/],
    ['signal, ', 'signal, signal, ', /duplicate import/],
    ['const count', 'const View', /shadows/],
    ['function App', 'function Window', /shadows/],
    ['Native counter', '汉'.repeat(11), /31 bytes/],
    ['Count ', 'x'.repeat(249), /255 bytes/],
    ['signal(0)', 'signal(2147483648)', /int32/],
    ['{App}', '{App}{App}', /one root/],
  ]) {
    fs.writeFileSync(input, source.replace(from, to));
    const result = spawnSync(process.execPath, [join(__dirname, 'compile.js'), input, output], {encoding:'utf8'});
    assert.equal(result.status, 1);
    assert.match(result.stderr, diagnostic);
    assert(!fs.existsSync(output) && !fs.existsSync(output + '.ui'));
  }
  fs.writeFileSync(input, source);
  const mirror = join(dir, 'mirror.ui');
  const run = file => spawnSync(process.execPath,
    [join(__dirname, 'compile.js'), input, output, '--shared', file], {encoding: 'utf8'});
  assert.equal(run(output + '.ui').status, 2);
  fs.symlinkSync(input, mirror);
  assert.equal(run(mirror).status, 1);
  fs.unlinkSync(mirror);
  fs.linkSync(input, mirror);
  assert.equal(run(mirror).status, 1);
  assert.equal(fs.readFileSync(input, 'utf8'), source);
  fs.unlinkSync(mirror);
  assert.equal(run(mirror).status, 0);
  const ino = fs.statSync(mirror).ino;
  fs.writeFileSync(input, source.replace('Count ', 'N '));
  assert.equal(run(mirror).status, 0);
  assert.equal(fs.statSync(mirror).ino, ino);
  assert.deepEqual(fs.readFileSync(mirror), fs.readFileSync(output + '.ui'));
  assert.match(fs.readFileSync(mirror, 'utf8'), /N \{count\}/);
  console.log('PASS compiler diagnostics and shared mirror');
} finally {
  fs.rmSync(dir, {recursive:true, force:true});
}
