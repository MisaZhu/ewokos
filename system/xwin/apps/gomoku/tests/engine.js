// Run with Node using the same TypeScript transform as the native shell.
const assert = require('node:assert/strict')
const fs = require('node:fs')
require('../../nsh/res/compiler.js')
const source = fs.readFileSync(__dirname + '/../res/engine.ts', 'utf8')
const engine = {}
new Function('exports', globalThis.compileTSX(source))(engine)
const { winningLine, chooseMove } = engine

function position(black, white = []) {
  const board = Array(225).fill(0)
  for (const i of black) board[i] = 1
  for (const i of white) board[i] = 2
  return Object.freeze(board)
}

for (const step of [1, 15, 16, 14]) {
  const line = Array.from({ length: 6 }, (_, i) => (step === 14 ? 14 : 0) + i * step)
  assert.deepEqual(winningLine(position(line), line[2]), line)
  assert.deepEqual(winningLine(position(line.slice(0, 4)), line[2]), [])
}
assert.deepEqual(winningLine(position([12, 13, 14, 15, 16]), 14), [])
assert.deepEqual(winningLine(position([]), 0), [])

for (const level of [0, 1, 2]) {
  assert.equal(chooseMove(position([]), 1, level), 112)
  assert.equal(chooseMove(Array(225).fill(1), 2, level), -1)
  const racing = position([0, 1, 2, 3], [220, 221, 223, 224])
  assert.equal(chooseMove(racing, 1, level), 4)
  assert.equal(chooseMove(racing, 2, level), 222)
  assert.equal(chooseMove(position([220, 221, 223, 224]), 2, level), 222)
  assert.equal(chooseMove(position([], [14, 28, 42, 56]), 1, level), 70)
  const board = position([112])
  assert.equal(board[chooseMove(board, 2, level)], 0)
}

// Create an open four even when another line could create a closed four.
assert.equal(chooseMove(position([0, 1, 2, 110, 111, 113]), 1, 2), 112)
// Prevent the opponent from creating an open four in the gap.
assert.equal(chooseMove(position([110, 111, 113], [0, 1, 2]), 2, 2), 112)
const midgame = position([99, 110, 114], [94, 96, 128])
assert.notEqual(chooseMove(midgame, 2, 1), chooseMove(midgame, 2, 2))
console.log('Gomoku engine tests passed')
