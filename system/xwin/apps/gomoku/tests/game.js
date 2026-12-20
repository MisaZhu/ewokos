// Headless TSX interactions. Record controls on each render and advance timers by hand.
const assert = require('node:assert/strict')
const fs = require('node:fs')
const vm = require('node:vm')
require('../../nsh/res/compiler.js')

let app, cursor, timerId = 0
const signals = [], timers = new Map(), controls = new Map(), labels = new Set()
const nsh = {
  mount(root) { app = root() },
  windowSize: () => ({width: 870, height: 610}),
  signal(value) {
    return signals[cursor++] ??= Object.assign(() => value, {set: next => value = next})
  },
}
const modules = {nsh, 'nsh/desktop': {Window: 'Window'}}
function load(file) {
  const source = fs.readFileSync(__dirname + '/../res/' + file, 'utf8')
  const exports = {}
  vm.runInNewContext(globalThis.compileTSX(source), {
    exports, require: id => modules[id], Fragment: 'Fragment',
    setTimeout(fn) { timers.set(++timerId, fn); return timerId },
    clearTimeout: id => timers.delete(id),
    __nshJSX(type, props, child) {
      if (type === 'Window') return child
      if (props?.accessibilityLabel) controls.set(props.accessibilityLabel, props.onPress)
      if (typeof child === 'string') labels.add(child)
    },
  })
  return exports
}
modules['./Board'] = load('Board.tsx')
modules['./engine'] = load('engine.ts')
const levels = []
const choose = modules['./engine'].chooseMove
modules['./engine'].chooseMove = (board, side, level) => {
  levels.push(level)
  return choose(board, side, level)
}
load('App.tsx')
function render() {
  cursor = 0
  controls.clear()
  labels.clear()
  app()
}
function press(name, event) {
  assert.ok(controls.get(name), name)
  controls.get(name)(event)
  render()
}
function tick() {
  assert.equal(timers.size, 1)
  const [[id, fn]] = timers
  timers.delete(id)
  fn()
  render()
}
const play = x => press('棋盘', {width: 480, height: 480, x, y: 240})
const count = n => assert.ok(labels.has('第 ' + n + ' 手'), [...labels].join(' '))

render()
press('提示')
assert.ok(labels.has('绿圈为推荐点'))
play(0) // Outside the grid.
count(0)
play(240)
play(270) // No second move while the computer is thinking.
count(1)
assert.ok(labels.has('电脑思考中'))
press('悔棋')
count(0)
assert.equal(timers.size, 0)
for (const [level, name] of ['低', '中', '高'].entries()) {
  press(name)
  play(240)
  tick()
  assert.equal(levels.at(-1), level)
  play(240) // Occupied.
  count(2)
  press('悔棋')
  count(0)
}
play(240)
press('重新开始')
press('取消')
count(1)
press('执白后手')
press('确认重开')
count(0)
tick()
count(1)
assert.equal(controls.get('悔棋'), undefined)
play(270)
tick()
press('悔棋')
count(1)
console.log('Gomoku TSX interactions passed')
