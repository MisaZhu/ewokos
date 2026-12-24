#!/usr/bin/env node
'use strict';

// Parse source only. No source expressions or imports run on the build host.
const ts = require('typescript');
const fs = require('node:fs');
const path = require('node:path');
const K = ts.SyntaxKind;
const imports = new Map([
  ['nsh', ['mount', 'signal', 'Text', 'View', 'Button']],
  ['nsh/base', ['Button']],
  ['nsh/desktop', ['Window']],
]);

function unwrap(n) {
  while (n && ts.isParenthesizedExpression(n)) n = n.expression;
  return n;
}

function call(n, name, argc) {
  return n && ts.isCallExpression(n) && !n.questionDotToken &&
    n.expression.getText() === name && n.arguments.length === argc;
}

function compile(file, source) {
  const ast = ts.createSourceFile(file, source, ts.ScriptTarget.Latest, true, ts.ScriptKind.TSX);
  function error(at, message) {
    const pos = ast.getLineAndCharacterOfPosition(at);
    throw new Error(`${file}:${pos.line + 1}:${pos.character + 1}: ${message}`);
  }
  function check(ok, n, message) {
    if (!ok) error(n.getStart(), message);
  }
  for (const d of ast.parseDiagnostics)
    error(d.start, ts.flattenDiagnosticMessageText(d.messageText, '\n'));

  function props(tag, allowed) {
    const result = Object.create(null);
    for (const attr of tag.attributes.properties) {
      const key = attr.name?.getText();
      check(allowed.includes(key) && !(key in result) && attr.initializer,
        attr, 'unsupported or duplicate attribute');
      const v = attr.initializer;
      result[key] = ts.isJsxExpression(v) ? unwrap(v.expression) : v;
      check(result[key], attr, 'missing attribute value');
    }
    return result;
  }

  function literal(n) {
    check(ts.isStringLiteralLike(n), n, 'expected a string literal');
    return n.text;
  }

  function bounded(value, limit, node) {
    check(Buffer.byteLength(value) <= limit && !/[\x00-\x1f{}]/.test(value),
      node, `expected <= ${limit} bytes without controls or braces`);
    return value;
  }

  function integer(n, sign = 1) {
    if (ts.isPrefixUnaryExpression(n) && n.operator === K.MinusToken) {
      n = n.operand;
      sign *= -1;
    }
    check(ts.isNumericLiteral(n), n, 'expected an integer literal');
    const v = sign * Number(n.text);
    check(Number.isInteger(v) && v >= -2147483648 && v <= 2147483647, n, 'expected int32');
    return v;
  }

  function arrow(n) {
    check(ts.isArrowFunction(n) && !n.parameters.length && !n.modifiers, n, 'expected () => expression');
    return unwrap(n.body);
  }

  const builtins = new Set([...imports.values()].flat());
  const bindings = new Set();
  function requireBinding(name, n) {
    check(bindings.has(name), n, 'missing named import for ' + name);
  }
  let app, win;
  for (const stmt of ast.statements) {
    if (ts.isImportDeclaration(stmt)) {
      const names = imports.get(stmt.moduleSpecifier.text);
      const c = stmt.importClause;
      check(names && !stmt.attributes && c && !c.name && !c.isTypeOnly &&
        c.namedBindings && ts.isNamedImports(c.namedBindings) &&
        c.namedBindings.elements.every(i => !i.propertyName && !i.isTypeOnly && names.includes(i.name.text)),
        stmt, 'expected named nsh imports');
      for (const item of c.namedBindings.elements) {
        check(!bindings.has(item.name.text), item, 'duplicate import');
        bindings.add(item.name.text);
      }
    } else if (ts.isFunctionDeclaration(stmt)) {
      check(!app && stmt.body && stmt.name && !stmt.modifiers && !stmt.asteriskToken &&
        !stmt.parameters.length, stmt, 'expected one top-level function component without parameters');
      check(!builtins.has(stmt.name.text), stmt, 'component shadows a builtin');
      app = stmt;
    } else {
      check(!win && ts.isExpressionStatement(stmt) && call(stmt.expression, 'mount', 1),
        stmt, 'expected mount(() => <Window>...</Window>)');
      win = arrow(stmt.expression.arguments[0]);
    }
  }

  check(win && ts.isJsxElement(win) && win.openingElement.tagName.getText() === 'Window',
    win || ast, 'expected mounted Window');
  requireBinding('mount', win);
  requireBinding('Window', win);
  const {title, id, renderer} = props(win.openingElement, ['title', 'id', 'renderer']);
  if (id) literal(id);
  if (renderer) check(literal(renderer) === 'nsh-xwin', renderer, 'expected nsh-xwin');
  const lines = ['NSH1\t' + (title ? bounded(literal(title), 31, title) : 'nsh')];
  const signals = new Set();
  const children = n => n.children.filter(c => !ts.isJsxText(c) || c.text.trim());
  const roots = children(win);
  check(roots.length === 1, win, 'Window requires one root');
  let root = roots[0];
  if (app) {
    const name = app.name.text;
    check((ts.isJsxExpression(root) && root.expression?.getText() === name) ||
      (ts.isJsxSelfClosingElement(root) && root.tagName.getText() === name && !root.attributes.properties.length),
      root, 'expected mounted component ' + name);
    const body = [...app.body.statements];
    const ret = body.pop();
    check(ret && ts.isReturnStatement(ret) && ret.expression, app, 'expected final return');
    root = unwrap(ret.expression);
    for (const s of body) {
      check(ts.isVariableStatement(s) && (s.declarationList.flags & ts.NodeFlags.Const),
        s, 'only const signal declarations are supported before return');
      for (const d of s.declarationList.declarations) {
        requireBinding('signal', d);
        const key = d.name.getText();
        check(!builtins.has(d.name.text) && key !== name, d, 'signal shadows another binding');
        check(/^[a-zA-Z_$][a-zA-Z0-9_$]*$/.test(key) && !signals.has(key) && signals.size < 16 &&
          call(d.initializer, 'signal', 1), d, 'expected unique const name = signal(integer), max 16');
        signals.add(key);
        lines.push(`S\t${key}\t${integer(d.initializer.arguments[0])}`);
      }
    }
  }

  function label(n) {
    const value = n.children.map(c => {
      if (ts.isJsxText(c)) {
        const rows = c.text.split(/\r\n?|\n/);
        const text = rows.map((s, i) => {
          if (i) s = s.trimStart();
          if (i < rows.length - 1) s = s.trimEnd();
          return s;
        }).filter(Boolean).join(' ');
        check(!/&(#\w+|\w+);/.test(text), c, 'use a string expression for JSX entities');
        return bounded(text, 255, c);
      }
      check(ts.isJsxExpression(c) && c.expression, c, 'expected text or signal read');
      const expr = unwrap(c.expression);
      if (ts.isStringLiteralLike(expr)) return bounded(expr.text, 255, expr);
      const name = expr.expression?.getText();
      check(signals.has(name) && call(expr, name, 0), expr, 'expected declared signal read');
      return '{' + name + '}';
    }).join('');
    check(Buffer.byteLength(value) <= 255, n, 'label exceeds 255 bytes');
    return value;
  }

  let nodes = 0;
  function emit(n, depth) {
    check(++nodes <= 128, n, 'maximum 128 widgets');
    check(ts.isJsxElement(n), n, 'expected paired View, Text or Button');
    const tag = n.openingElement;
    const kind = tag.tagName.getText();
    requireBinding(kind, tag);
    if (kind === 'View') {
      check(depth < 16, n, 'maximum 16 nested Views');
      const {style} = props(tag, ['style']);
      let direction = 'column';
      if (style) {
        check(ts.isObjectLiteralExpression(style) && style.properties.length === 1, style,
          'only style={{flexDirection: "row" | "column"}} supported');
        const p = style.properties[0];
        check(ts.isPropertyAssignment(p) && p.name.text === 'flexDirection', p, 'expected flexDirection');
        direction = literal(p.initializer);
        check(['row', 'column'].includes(direction), p, 'expected row or column');
      }
      lines.push('V\t' + direction);
      for (const child of children(n)) emit(child, depth + 1);
      lines.push('E');
    } else if (kind === 'Text') {
      props(tag, []);
      lines.push('T\t' + label(n));
    } else {
      check(kind === 'Button', n, 'unsupported widget ' + kind);
      const {onPress} = props(tag, ['onPress']);
      check(onPress, tag, 'Button requires onPress');
      const update = arrow(onPress);
      const key = update.expression?.expression?.getText();
      check(signals.has(key) && call(update, key + '.set', 1), update, 'expected signal.set(...)');
      const expr = unwrap(update.arguments[0]);
      check(ts.isBinaryExpression(expr) && call(expr.left, key, 0) &&
        [K.PlusToken, K.MinusToken].includes(expr.operatorToken.kind), expr,
        'expected signal() + or - integer');
      const delta = integer(expr.right, expr.operatorToken.kind === K.PlusToken ? 1 : -1);
      lines.push(`B\t${label(n)}\t${key}\t${delta}`);
    }
  }
  emit(root, 0);
  const ui = lines.join('\n') + '\nEND\n';
  check(Buffer.byteLength(ui) <= 65535, root, 'UI exceeds 65535 bytes');
  return ui;
}

function publish(out, ui) {
  const header = 'static const char nsh_ui[] =\n' +
    ui.slice(0, -1).split('\n').map(line => JSON.stringify(line + '\n').replaceAll('?', '\\?')).join('\n') + ';\n';
  const files = [[out, header], [out + '.ui', ui]];
  for (const [name] of files) {
    const stat = fs.lstatSync(name, {throwIfNoEntry: false});
    if (stat && !stat.isFile()) throw new Error('Not a regular file: ' + name);
  }
  const dir = fs.mkdtempSync(out + '.tmp-');
  const temp = name => path.join(dir, path.basename(name));
  try {
    for (const [name, data] of files) fs.writeFileSync(temp(name), data, {flag: 'wx'});
    for (const [name] of files) fs.renameSync(temp(name), name);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
}

const [input, output, ...options] = process.argv.slice(2);
const watch = options.includes('--watch');
const extra = options.filter(o => o !== '--watch');
const shared = extra[1];
if (!input || !output || options.length !== extra.length + Number(watch) ||
    (extra.length && (extra.length !== 2 || extra[0] !== '--shared' || !shared.endsWith('.ui'))) ||
    [output, output + '.ui'].some(o => path.resolve(o) === path.resolve(input)) ||
    (shared && [input, output, output + '.ui'].some(o => path.resolve(o) === path.resolve(shared)))) {
  console.error('Usage: node compile.js INPUT.tsx OUTPUT.h [--watch] [--shared PATH.ui]');
  process.exit(2);
}

// QEMU 9p can retain the old inode after rename. Keep the regular build
// outputs atomic, and truncate only this explicit development mirror.
function publishShared(ui) {
  const entry = fs.lstatSync(shared, {throwIfNoEntry: false});
  if (entry && !entry.isFile()) throw new Error('Expected regular file: ' + shared);
  const {O_WRONLY, O_CREAT, O_NOFOLLOW, O_NONBLOCK} = fs.constants;
  const fd = fs.openSync(shared, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK);
  try {
    const target = fs.fstatSync(fd, {bigint: true});
    const aliases = [input, output, output + '.ui'].some(name => {
      const stat = fs.statSync(name, {bigint: true, throwIfNoEntry: false});
      return stat && stat.dev === target.dev && stat.ino === target.ino;
    });
    if (!target.isFile() || target.nlink !== 1n || aliases)
      throw new Error('Expected a separate regular file: ' + shared);
    publish(output, ui);
    fs.ftruncateSync(fd, 0);
    fs.writeFileSync(fd, ui);
  } finally {
    fs.closeSync(fd);
  }
}

// Poll contents so editor rename-on-save and temporary removal both work.
let previous;
function build() {
  let source;
  try {
    source = fs.readFileSync(input, 'utf8');
    if (source === previous) return;
    previous = source;
    const ui = compile(input, source);
    if (shared) publishShared(ui);
    else publish(output, ui);
    console.log('Compiled', input, '->', output, output + '.ui');
  } catch (err) {
    if (source !== undefined || previous !== null) console.error(err.message);
    if (source === undefined) previous = null;
    if (!watch) process.exitCode = 1;
  }
}
build();
if (watch) setInterval(build, 200);
