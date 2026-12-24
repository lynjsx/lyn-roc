// `lynroc lsp` shows in the editor what Roc says about a page, at its line: names that aren't there and types that don't
// fit. Names of the other files of the app are known; what Lyn makes itself is never blamed.
// node tests/test_lsp.mjs
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { LYNROC, ROOT, TMP, app, check, done, same } from './lib.mjs';

/** A language server: open/change send the text, and give what it publishes next for that file */
function server(env = {}) {
  const p = spawn(LYNROC, ['lsp'], { env: { ...process.env, ...env }, stdio: ['pipe', 'pipe', 'pipe'] });
  let buf = Buffer.alloc(0), log = '', id = 0;
  const waiting = new Map(), answers = new Map();
  p.stderr.on('data', d => log += d);
  p.stdout.on('data', d => {
    buf = Buffer.concat([buf, d]);
    for (;;) {
      const h = buf.indexOf('\r\n\r\n');
      if (h < 0) return;
      const n = Number(/Content-Length: (\d+)/i.exec(buf.subarray(0, h).toString())[1]);
      if (buf.length < h + 4 + n) return;
      const m = JSON.parse(buf.subarray(h + 4, h + 4 + n).toString());
      buf = buf.subarray(h + 4 + n);
      const w = m.method === 'textDocument/publishDiagnostics' ? waiting.get(m.params.uri) : m.id !== undefined && answers.get(m.id);
      if (w && m.method) { waiting.delete(m.params.uri); w(m.params.diagnostics); } else if (w) { answers.delete(m.id); w(m); }
    }
  });
  const send = m => { const s = JSON.stringify({ jsonrpc: '2.0', ...m }); p.stdin.write(`Content-Length: ${Buffer.byteLength(s)}\r\n\r\n${s}`); };
  const next = uri => new Promise(r => { waiting.set(uri, r); setTimeout(() => { if (waiting.get(uri) === r) { waiting.delete(uri); r(null); } }, 30000); });
  send({ id: ++id, method: 'initialize', params: {} });
  let version = 1;
  return {
    get log() { return log; },
    open(file, text, uri = 'file://' + file) { const got = next(uri); send({ method: 'textDocument/didOpen', params: { textDocument: { uri, languageId: 'lynroc', version: 1, text } } }); return got; },
    /** A request: its answer */
    ask(method, params = {}) { const n = ++id; send({ id: n, method, params }); return new Promise(r => { answers.set(n, r); setTimeout(() => { if (answers.get(n) === r) { answers.delete(n); r(null); } }, 30000); }); },
    tell(method, params = {}) { send({ method, params }); },
    change(file, text) { const uri = 'file://' + file, got = next(uri); send({ method: 'textDocument/didChange', params: { textDocument: { uri, version: ++version }, contentChanges: [{ text }] } }); return got; },
    close(file) { const uri = 'file://' + file, got = next(uri); send({ method: 'textDocument/didClose', params: { textDocument: { uri } } }); return got; },
    async stop() { send({ id: ++id, method: 'shutdown' }); send({ method: 'exit' }); await new Promise(r => { p.on('close', r); setTimeout(() => { p.kill(); r(); }, 5000); }); },
    async kill() { await new Promise(r => { p.on('close', r); p.kill('SIGTERM'); }); },
  };
}
const lines = d => d === null ? 'no answer' : d.map(x => `${x.range.start.line + 1}: ${x.message}`);

// Line 5 changes; the page calls a function and a server function of another file
const PAGE = line5 => `# @Page("/")
Index! : Val => Html
Index! = |_props| {
    n = State.use!("n", Maths.twice(2))
${line5}
    <p onClick={|| { $n = Maths.bump!(n) }}>{n} {k}</p>
}
`;
const CLEAN = PAGE('    k = Maths.twice(3)');
const MATHS = 'twice : I64 -> I64\ntwice = |n| n * 2\n\n# @Rpc\n# @Public\nbump! : I64 => I64\nbump! = |n| n + 1\n';
const BAD = '    k = Maths.twice(nosuchvar)';
const dir = app('lsp', { 'ui/pages/index.lynroc': CLEAN, 'ui/Maths.lynroc': MATHS });
const index = path.join(dir, 'ui/pages/index.lynroc');

const s = server();
try {
  same(lines(await s.open(index, CLEAN)), [], 'a clean page: nothing, with names of another file');
  const undef = await s.change(index, PAGE(BAD));
  check(undef?.length === 1 && undef[0].range.start.line === 4 && /nosuchvar/.test(undef[0].message) && undef[0].severity === 1 && undef[0].source === 'roc', 'a name that is not declared: an error of the compiler on its line', lines(undef));
  check(undef?.[0]?.range.start.character === 4, 'from the first character of the line that is not blank', undef?.[0]?.range);
  const plus = await s.change(index, PAGE('    k = Maths.twice("x")'));
  check(plus?.length === 1 && plus[0].range.start.line === 4 && plus[0].severity === 1 && plus[0].source === 'roc', 'a text where a number belongs: an error of Roc on its line', lines(plus));
  same(lines(await s.change(index, CLEAN)), [], 'fixed: the errors go');
  const fn = await s.change(index, PAGE('    k = Maths.thrice(3)'));
  check(fn?.length === 1 && fn[0].range.start.line === 4 && /thrice/.test(fn[0].message), 'a function that is not declared', lines(fn));
  const lyn = await s.change(index, PAGE('    k = 1').replace('{n} {k}', '{n} {k} <Nope />'));
  check(lyn?.length === 1 && lyn[0].range.start.line === 5 && /Nope/.test(lyn[0].message), 'a mistake that Lyn finds is still shown, alone', lines(lyn));
  same(lines(await s.close(index)), [], 'a closed file loses its diagnostics');
  // What is on disk doesn't matter: the text of the editor is checked, of this file and of the others that are open
  const maths = path.join(dir, 'ui/Maths.lynroc');
  same(lines(await s.open(maths, MATHS + '\nthrice : I64 -> I64\nthrice = |n| n * 3\n')), [], 'another file, changed in the editor');
  same(lines(await s.open(index, PAGE('    k = Maths.thrice(3)'))), [], 'its new function is known before it is saved');
  // The examples, and many changes in a row: one check, for the last text
  for (const page of ['examples/site/ui/pages/index.lynroc', 'runtime/new/default/ui/pages/index.lynroc']) {
    const file = path.join(ROOT, page);
    same(lines(await s.open(file, fs.readFileSync(file, 'utf8'))), [], `${page}: nothing`);
  }
  for (let i = 0; i < 5; i++) s.change(index, i < 4 ? PAGE(BAD) : CLEAN);
  const after = await s.change(index, PAGE('    k = other'));
  check(after?.length === 1 && after[0].range.start.line === 4 && /other/.test(after[0].message), 'after quick changes, the last text is what is checked', lines(after));
} finally {
  await s.stop();
}

// Without Roc the server goes on with what Lyn finds, and says so once
const none = server({ LYN_ROC: 'no-such-roc-here' });
try {
  same(lines(await none.open(index, PAGE('    k = Maths.twice("x")'))), [], 'no Roc: nothing more');
  same(lines(await none.change(index, PAGE(BAD))), [], 'and again');
  const lyn = await none.change(index, PAGE('    k = 1').replace('{n} {k}', '{n} {k} <Nope />'));
  check(lyn?.length === 1, 'what Lyn finds, still', lines(lyn));
} finally {
  await none.stop();
}
check((none.log.match(/no-such-roc-here can't be started/g) || []).length === 1, 'said once', none.log);
// Its own folder (the platform and the modules it checks) goes when it ends, also when an editor kills it
const own = path.join(TMP, 'lsp-tmpdir');
fs.rmSync(own, { recursive: true, force: true });
fs.mkdirSync(own, { recursive: true });
for (const how of ['stop', 'kill']) {
  const k = server({ TMPDIR: own });
  same(lines(await k.open(index, PAGE(BAD))).length, 1, `checked before ${how}`);
  check(fs.readdirSync(own).length === 1, 'a folder of its own while it runs', fs.readdirSync(own));
  await k[how]();
  same(fs.readdirSync(own), [], `gone after ${how}`);
}
fs.rmSync(own, { recursive: true, force: true });

// Edge cases: odd paths, odd text, the flags of the app, a folder or a compiler that doesn't work
const e = server();
try {
  // A folder with a space and an accent: the editor sends it percent-encoded
  const spaced = app('lsp spaced é', { 'ui/pages/index.lynroc': CLEAN, 'ui/Maths.lynroc': fs.readFileSync(path.join(dir, 'ui/Maths.lynroc'), 'utf8') });
  const spacedPage = path.join(spaced, 'ui/pages/index.lynroc'), spacedUri = 'file://' + spacedPage.split('/').map(encodeURIComponent).join('/');
  same(lines(await e.open(spacedPage, CLEAN, spacedUri)), [], 'a percent-encoded path: its app is found, nothing wrong');
  const sp = await e.open(spacedPage, PAGE(BAD), spacedUri);
  check(sp?.length === 1 && sp[0].range.start.line === 4 && /nosuchvar/.test(sp[0].message), 'and Roc\'s error on its line', lines(sp));
  // Not ASCII: LSP counts UTF-16 units, so the error ends where the editor's line ends
  const wide = '    k = if "h\u00e9llo \u{1F642}" == "" { Maths.twice(nosuchvar) } else { 1 }';
  const w = await e.change(index, PAGE(wide));
  check(w?.length === 1 && w[0].range.start.line === 4 && w[0].range.start.character === 4 && w[0].range.end.character === wide.length, 'a line with an accent and an emoji: the range in UTF-16', w?.[0]?.range);
  // Windows line endings: the same line, without the \r
  const crlf = await e.change(index, PAGE(BAD).replace(/\n/g, '\r\n'));
  check(crlf?.length === 1 && crlf[0].range.start.line === 4 && crlf[0].range.end.character === BAD.length, 'CRLF: the error on its line, the \\r left out', crlf?.[0]?.range);
  // A big page: still checked, the error still on its line
  const filler = Array.from({ length: 300 }, (_, i) => `filler${i} : I64\nfiller${i} = ${i}`).join('\n');
  const big = PAGE(BAD).replace('# @Page("/")', `${filler}\n\n# @Page("/")`);
  const bg = await e.change(index, big);
  check(bg?.length === 1 && bg[0].range.start.line === 605 && /nosuchvar/.test(bg[0].message), 'a page of 600 more lines: the error on line 606', lines(bg));
  same(lines(await e.close(index)), [], 'closed');
  // Not in an app (no lyn.json in the 15 folders above it): the page alone, with what Lyn finds
  const deep = path.join(TMP, 'lsp-deep', ...'abcdefghijklmnopq'.split(''));
  fs.mkdirSync(deep, { recursive: true });
  const alone = path.join(deep, 'Page.lynroc');
  same(lines(await e.open(alone, 'Page! : Val => Html\nPage! = |_props| <p>hi</p>\n')), [], 'a page in no app: nothing');
  const al = await e.change(alone, 'Page! : Val => Html\nPage! = |_props| <p>hi</div>\n');
  check(al?.length === 1 && al[0].range.start.line === 1 && /still open/.test(al[0].message) && al[0].source === 'lyn-roc', 'a page in no app: what Lyn finds', lines(al));
  // Other messages: hover, a request it doesn't know, a notification it doesn't know
  const hover = await e.ask('textDocument/hover', { textDocument: { uri: 'file://' + index }, position: { line: 0, character: 0 } });
  check(/Lyn/.test(hover?.result?.contents?.value ?? ''), 'hover', hover);
  e.tell('initialized');
  e.tell('$/someNotification');
  const unknown = await e.ask('workspace/noSuchRequest');
  same(unknown?.error?.code, -32601, 'a request it does not know: Method not found, and the server goes on');
} finally {
  await e.stop();
}
// A temp folder that can't be made: what Lyn finds, and one line that says so
const noTmp = server({ TMPDIR: path.join(TMP, 'lsp-no-such-folder', 'x') });
try {
  same(lines(await noTmp.open(index, PAGE(BAD))), [], 'no temp folder: no compiler errors');
  const lyn = await noTmp.change(index, PAGE('    k = 1').replace('{n} {k}', '{n} {k} <Nope />'));
  check(lyn?.length === 1 && /Nope/.test(lyn[0].message), 'but what Lyn finds', lines(lyn));
  await noTmp.change(index, PAGE(BAD));
} finally {
  await noTmp.stop();
}
check((noTmp.log.match(/can't be made, so the editor shows only what Lyn finds/g) || []).length === 1, 'said once', noTmp.log);
// A compiler that never ends is stopped after 15 s, with everything it started; the page keeps what Lyn finds
const slowCc = path.join(TMP, 'lsp-slow-roc.sh'), pidFile = path.join(TMP, 'lsp-slow-roc.pid');
fs.writeFileSync(slowCc, `#!/bin/sh\nsleep 120 &\necho $! > '${pidFile}'\nwait\n`, { mode: 0o755 });
fs.rmSync(pidFile, { force: true });
const slow = server({ LYN_ROC: slowCc });
try {
  const t0 = Date.now(), sl = await slow.open(index, PAGE(BAD));
  same(lines(sl), [], 'a compiler that takes too long: nothing of it');
  check(Date.now() - t0 >= 14000, 'after the time it is given', Date.now() - t0);
  let alive = true;
  try { process.kill(Number(fs.readFileSync(pidFile, 'utf8')), 0); } catch { alive = false; }
  check(!alive, 'what it started is stopped with it');
} finally {
  await slow.stop();
}
check(/took more than 20 s/.test(slow.log), 'and the log says so', slow.log);
for (const d of ['lsp', 'lsp spaced é', 'lsp-deep', 'lsp-slow-roc.sh', 'lsp-slow-roc.pid']) fs.rmSync(path.join(TMP, d), { recursive: true, force: true });
done('Language server');

