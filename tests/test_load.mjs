// Many visitors at once, clients that go away, and nonsense: the server stays up, nobody gets the data of another, a crash
// in the app ends one request, and memory doesn't grow.
import net from 'node:net';
import path from 'node:path';
import { LYNROC, app, serve, ask, rpc as call, run, check, same, done, view, sleep } from './lib.mjs';

const rpc = (s, fn, args, o) => call(s, `Index.${fn}`, args, o);
const dir = app('load', {
  'ui/pages/index.lynroc': view('Row', 'open = State.use!("open", False)', '<li class={if open.truthy() { "row open" } else { "row" }} onClick={|| { $open = !open }}>{props.get("text")}</li>')
    + view('Index', `who = Lyn.get_str(Auth.user!({}), "name", "nobody")
    q = Http.query!("q")
    Lyn.page_title!("Notes of \${who}")
    notes = Db.query!("SELECT id, text FROM notes WHERE owner = ? ORDER BY id LIMIT 20", [Auth.user!({}).get("id")])`,
    '<main><p id="who">{who}</p><p id="q">{q}</p><ul>{notes.map(|n| <Row text={n.get("text")} />)}</ul></main>', '# @Page("/")') + `
# @Rpc
# @Public
signIn! : I64 => I64
signIn! = |id| {
    Auth.login!(Lyn.obj([("id", Lyn.int(id)), ("name", Lyn.str("visitor\${id.to_str()}"))]))
    id
}

# @Rpc
# @Auth
addNote! : Str => Val
addNote! = |text| {
    me = Auth.user!({}).get("id")
    Db.begin_tx!({})
    _ = Db.exec!("INSERT INTO notes (owner, text) VALUES (?, ?)", [me, Lyn.str(text)])
    n = Db.one!("SELECT COUNT(*) AS n FROM notes WHERE owner = ?", [me]).get("n")
    Db.commit_tx!({})
    Live.publish!("notes", n)
    n
}

# @Rpc
# @Public
fails! : I64 => I64
fails! = |n| {
    expect n < 0
    if n == 1 { crash "on purpose" }
    10 // (n - n)
}

# @Rpc
# @Public
half! : {} => I64
half! = |{}| {
    Db.begin_tx!({})
    _ = Db.exec!("INSERT INTO notes (owner, text) VALUES (0, 'half')", [])
    crash "in the middle of a transaction"
}

# @Init
start! : {} => {}
start! = |{}| {
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS notes (id INTEGER PRIMARY KEY, owner INTEGER, text TEXT)", [])
    {}
}
`,
}, { database: 'database/app.sqlite' });
const s = await serve(dir);
/** The server and its workers together */
const family = async () => { const rows = (await run(['-A', '-o', 'pid=,ppid=,rss='], { bin: 'ps' })).out.trim().split('\n').map(l => l.trim().split(/\s+/).map(Number)), all = new Set([s.process.pid]); for (let k = 0; k < 4; k++) for (const [p, pp] of rows) if (all.has(pp)) all.add(p); return rows.filter(r => all.has(r[0])); };
const memory = async () => (await family()).reduce((a, r) => a + r[2], 0) / 1024;
const workers = async () => (await family()).map(r => r[0]).filter(p => p !== s.process.pid).sort().join();
const before = await workers();
check(before !== '', 'the app runs in workers of the server');

const VISITORS = 40, ROUNDS = 12;
const wrong = [];
const visit = async id => {
  const { cookie } = await rpc(s, 'signIn', [id]);
  for (let i = 1; i <= ROUNDS; i++) {
    const [note, page, plain] = await Promise.all([
      rpc(s, 'addNote', [`note ${id}/${i} <b>`], { cookie }),
      ask(s, `/?q=${id}-${i}`, { cookie }),
      ask(s, `/?q=g${id}-${i}`),
    ]);
    if (note.json?.result !== i) wrong.push(`note ${id}/${i}: ${note.status} ${note.text.slice(0, 100)}`);
    const who = /id="who"[^>]*>(?:<!--.*?-->)?([^<]*)/.exec(page.text)?.[1];
    if (who !== `visitor${id}` || !page.text.includes(`${id}-${i}<`) || [...page.text.matchAll(/note (\d+)\//g)].some(m => m[1] !== String(id))) wrong.push(`page of ${id}: ${page.status} ${who}`);
    if (!/nobody/.test(plain.text) || /note \d/.test(plain.text)) wrong.push(`a guest saw something of ${id}`);
  }
};
const since = Date.now();
await Promise.all(Array.from({ length: VISITORS }, (_, i) => visit(i + 1)));
const n = VISITORS * (1 + ROUNDS * 3);
same(wrong.slice(0, 5), [], `${VISITORS} visitors at once: everybody gets their own`);
same((await run([path.join(dir, 'database/app.sqlite'), 'SELECT COUNT(*) FROM notes'], { bin: 'sqlite3' })).out.trim(), String(VISITORS * ROUNDS), 'and nothing is lost');
console.log(`  ${n} requests in ${Date.now() - since} ms, ${Math.round(await memory())} MB`);

// ---- A crash, an expect that fails and a division by zero end the call, not the server ----
for (const i of [0, 1, 7, -1]) same((await rpc(s, 'fails', [i])).status, 500, `H-06: fails(${i})`);
same([(await rpc(s, 'half', [])).status, (await rpc(s, 'signIn', [77])).status], [500, 200], 'after a crash in a transaction the next call works');
same((await run([path.join(dir, 'database/app.sqlite'), "SELECT COUNT(*) FROM notes WHERE text = 'half'"], { bin: 'sqlite3' })).out.trim(), '0', 'and what it had written is gone');
const together = await Promise.all(Array.from({ length: 60 }, (_, i) => i % 2 ? rpc(s, 'fails', [1]) : rpc(s, 'signIn', [i])));
same(together.map(r => r.status).filter((x, i) => x !== (i % 2 ? 500 : 200)), [], 'crashes beside other calls: the others get their answer');

// ---- Clients that go away in the middle, and nonsense ----
let seed = 7;
const rnd = k => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) % k;
const GOOD = 'POST /_lyn/rpc HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\nX-Lyn-Rpc: 1\r\nCookie: a=b; lyn=x.y\r\nContent-Length: 39\r\n\r\n{"fn":"Index.signIn","args":[1,"a\\u00"]}';
const FORM = 'POST / HTTP/1.1\r\nHost: localhost\r\nContent-Type: multipart/form-data; boundary=b\r\nContent-Length: 90\r\n\r\n--b\r\nContent-Disposition: form-data; name="a"; filename="b"\r\n\r\nx\r\n--b--\r\n';
for (let round = 0; round < 12; round++) {
  await Promise.all(Array.from({ length: 40 }, () => {
    const bytes = Buffer.from(rnd(2) ? GOOD : FORM, 'latin1');
    for (let k = rnd(6); k > 0; k--) bytes[rnd(bytes.length)] = rnd(256);
    const part = rnd(3) ? bytes : bytes.subarray(0, rnd(bytes.length));
    return new Promise(r => {
      const c = net.connect(s.port, '127.0.0.1', () => { c.write(part); if (rnd(2)) c.end(); setTimeout(() => { c.destroy(); r(); }, 20 + rnd(60)); });
      c.on('error', () => r());
      c.on('data', () => {});
    });
  }));
}
same((await ask(s, '/')).status, 200, '480 broken requests later the server answers');
const slow = net.connect(s.port, '127.0.0.1');
slow.on('error', () => {});
slow.write('GET / HTTP/1.1\r\nHos');
same((await ask(s, '/')).status, 200, 'somebody who doesn\'t finish a request keeps nobody waiting');
slow.destroy();

{ // ---- As many connections and streams as there may be, from a shell that allows 256 open files ----
  const f = await serve(s.dir, { files: 256 });
  const all = [], connect = (bytes = '') => new Promise(r => { const c = net.connect(f.port, '127.0.0.1', () => { if (bytes) c.write(bytes); r(c); }); c.said = ''; c.on('data', d => { c.said += d; }); c.on('error', () => {}); all.push(c); });
  for (let i = 0; i < 130; i++) await connect('GET /_lyn/hmr HTTP/1.1\r\nHost: localhost\r\n\r\n');
  await new Promise(r => setTimeout(r, 500));
  same([all.filter(c => c.said.startsWith('HTTP/1.1 200')).length, all.filter(c => c.said.startsWith('HTTP/1.1 503')).length, (await ask(f, '/')).status], [128, 2, 200], 'H-06: 128 streams at most, and pages for the others');
  while (all.length < 300) await connect();
  await new Promise(r => setTimeout(r, 500));
  check(all.filter(c => c.said.startsWith('HTTP/1.1 503')).length > 30, 'H-06: 256 connections at most; more are told to come back');
  for (const c of all) c.destroy();
  let status = 0;
  for (let i = 0; i < 50 && status !== 200; i++) { await new Promise(r => setTimeout(r, 100)); status = await ask(f, '/').then(r => r.status, () => 0); }
  same([status, f.ended], [200, null], 'and when they are gone there is room again');
  await f.stop();
}

const first = await memory();
for (let round = 0; round < 15; round++) await Promise.all(Array.from({ length: 30 }, (_, i) => ask(s, `/?q=${i}`)));
const last = await memory();
check(last - first < (/asan/.test(LYNROC) ? 250 : 15), // the address sanitizer keeps what was freed for a while
  'memory doesn\'t grow with the requests', `${first} -> ${last} MB`);
same([s.ended, await workers()], [null, before], 'it is still the same process, and so are its workers');
await s.stop();

// ---- What no longer comes to an end takes its process with it, and another one goes on ----
{
  const e = await serve(app('endless', { 'ui/pages/index.lynroc': `
# @Rpc
# @Public
forever! : I64 => I64
forever! = |n| {
    var $i = n
    while $i >= 0 { $i = ($i + 1) % 1000 }
    $i
}

deep : List(I64), I64 -> List(I64)
deep = |l, n| if n < 0 { l } else { deep(l, n + 1).append(n) }

# @Rpc
# @Public
deeper! : I64 => U64
deeper! = |n| deep([], n).len()

` + view('Index', '', '<p>here</p>', '# @Page("/")') }), { env: { LYN_MAX_SECONDS: '2' } });
  const here = async () => { for (let i = 0; i < 60; i++) { try { return (await ask(e, '/')).status; } catch { await new Promise(r => setTimeout(r, 200)); } } return 0; };
  const t = Date.now(), lost = await rpc(e, 'forever', [1]).then(r => r.status, () => 'no answer');
  check(lost === 'no answer' && Date.now() - t < 12000, 'an endless loop is stopped after LYN_MAX_SECONDS', [lost, Date.now() - t]);
  same(await here(), 200, 'and the next visitor gets his page');
  const down = await rpc(e, 'deeper', [1]).then(r => r.status, () => 'no answer');
  check([500, 'no answer'].includes(down), 'nor does a recursion without an end', down);
  same([await here(), e.ended], [200, null], 'end the server');
  await e.stop();
}
done('load');
