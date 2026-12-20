// Freestyle Gomoku. Each position is a row-major index, 0 empty, 1 black, 2 white.
const size = 15
const directions = [[1, 0], [0, 1], [1, 1], [-1, 1]]

function inside(x: number, y: number) {
  return x >= 0 && x < size && y >= 0 && y < size
}

export function winningLine(board: number[], index: number): number[] {
  const stone = board[index]
  if (!stone) return []
  for (const [dx, dy] of directions) {
    let x = index % size
    let y = Math.floor(index / size)
    const step = dy * size + dx
    while (inside(x - dx, y - dy) && board[y * size + x - step] === stone) {
      x -= dx
      y -= dy
    }
    const line = []
    while (inside(x, y) && board[y * size + x] === stone) {
      line.push(y * size + x)
      x += dx
      y += dy
    }
    if (line.length >= 5) return line
  }
  return []
}

// Index all five-point windows once. Gaps count and open lines contribute
// multiple windows. A window containing both colors can never score.
const windows: number[][][] = Array.from({length: size * size}, () => [])
for (let i = 0; i < windows.length; i++) {
  for (const [dx, dy] of directions) {
    if (!inside(i % size + 4 * dx, Math.floor(i / size) + 4 * dy)) continue
    const line = Array.from({length: 5}, (_, k) => i + k * (dx + size * dy))
    for (const point of line) windows[point].push(line)
  }
}

const win = 1000000
const weights = [0, 2, 40, 1200, win]

function evaluate(board: number[], point: number, side: number) {
  let attack = 0
  let defense = 0
  let forced = -1
  const lines = windows[point]
  for (let j = 0; j < lines.length; j++) {
    const line = lines[j]
    let own = 0
    let other = 0
    let gap = -1
    for (let k = 0; k < 5; k++) {
      const p = line[k]
      if (board[p] === side) own++
      else if (board[p]) other++
      else if (p !== point) gap = p
    }
    if (!other) {
      attack += weights[own]
      // Two distinct winning replies cannot both be blocked.
      if (own === 3 && forced !== gap) forced = forced === -1 ? gap : -2
    }
    if (!own) defense += weights[other]
  }
  return {point, attack, defense, forced, score: attack + defense * 0.9}
}

export function chooseMove(board: number[], side: number, level: number): number {
  const candidates = []
  let block = -1
  let first = -1
  for (let p = 0; p < board.length; p++) {
    if (board[p]) continue
    if (first === -1) first = p
    const move = evaluate(board, p, side)
    if (move.attack >= win) return p
    if (move.defense >= win) block = p
    if (move.score > 0) candidates.push(move)
  }
  if (block !== -1) return block
  if (!candidates.length) return board[112] === 0 ? 112 : first
  candidates.sort((a, b) => b.score - a.score)
  if (level === 0) return candidates[Math.floor(Math.random() * Math.min(8, candidates.length))].point
  if (level === 1) return candidates[0].point

  // Check the strongest counterattack after each shortlisted move. Only
  // existing candidates can improve for the opponent when we add a stone.
  const fork = candidates.find(move => move.forced === -2)
  if (fork) return fork.point
  const trial = board.slice()
  let best = -Infinity
  let choice = -1
  for (const move of candidates.slice(0, 10)) {
    trial[move.point] = side
    let counter = 0
    for (const reply of candidates) {
      if (reply === move || (move.forced >= 0 && reply.point !== move.forced)) continue
      const response = evaluate(trial, reply.point, 3 - side)
      counter = Math.max(counter, response.forced === -2 ? 50000 : response.attack)
    }
    trial[move.point] = 0
    const score = move.score - counter
    if (score > best) {
      best = score
      choice = move.point
    }
  }
  return choice
}
