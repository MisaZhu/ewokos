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
      for (const text of [props?.title, props?.accessibilityLabel, child]) {
        if (typeof text === 'string') assert.doesNotMatch(text, /\p{Script=Han}/u)
      }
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
const play = x => press('Board', {width: 480, height: 480, x, y: 240})
const count = n => assert.ok(labels.has('Move ' + n), [...labels].join(' '))

render()
press('Hint')
assert.ok(labels.has('Hint shown'))
play(0) // Outside the grid.
count(0)
play(240)
play(270) // No second move while the computer is thinking.
count(1)
assert.ok(labels.has('AI thinking'))
press('Undo')
count(0)
assert.equal(timers.size, 0)
for (const [level, name] of ['Easy', 'Medium', 'Hard'].entries()) {
  press(name)
  play(240)
  tick()
  assert.equal(levels.at(-1), level)
  play(240) // Occupied.
  count(2)
  press('Undo')
  count(0)
}
play(240)
press('New game')
press('Cancel')
count(1)
press('White')
press('Restart')
count(0)
tick()
count(1)
assert.equal(controls.get('Undo'), undefined)
play(270)
tick()
press('Undo')
count(1)
press('Black')
count(0)
console.log('Gomoku TSX interactions passed')
