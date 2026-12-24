// Studio's Activity pages: Live Hub, Schedules and Sent Mail, and what is kept for them in .lyn-cache/studio.
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import { hostname } from 'node:os';
import path from 'node:path';
import { LYNROC, app, ask, check, done, run, same, serve, sleep, view } from './lib.mjs';
import { spawnSync } from 'node:child_process';

const S = '/_lyn/studio/api/', X = { 'X-Lyn-Studio': '1', 'Content-Type': 'application/json' };
const ADDRESS = 'redis://ada:S3cr/et@1@10.0.0.9:6379', HIDDEN = '••••••••', TOKEN = 'tok-12345678/x';
let s;
const get = (action, headers = X) => ask(s, S + action, { headers });
const post = (action, body = {}, headers = {}) => ask(s, S + action, { method: 'POST', headers: { ...X, ...headers }, body: typeof body === 'string' ? body : JSON.stringify(body) });
const call = (url, body = {}) => ask(s, url, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
const until = async (what, f) => { for (let i = 0; i < 300; i++) { try { const v = await f(); if (v) return v; } catch { /* starting again */ } await sleep(100); } check(false, `in time: ${what}`); return null; };
const sql = async (dir, q) => (await run(['-batch', path.join(dir, 'database/app.sqlite'), '.timeout 5000', q], { bin: 'sqlite3' })).out.trim();
const studio = (dir, ...more) => path.join(dir, '.lyn-cache/studio', ...more);
const mode = f => (fs.statSync(f).mode & 0o777).toString(8);
const all = d => fs.existsSync(d) ? fs.readdirSync(d, { recursive: true }).map(f => path.join(d, f)) : [];

const relay = net.createServer(c => {
  let data = false;
  c.on('error', () => {});
  c.write('220 ready\r\n');
  c.on('data', d => {
    if (data) { if (d.toString().endsWith('\r\n.\r\n')) { data = false; c.write('250 taken\r\n'); } return; }
    for (const line of d.toString().split('\r\n').filter(Boolean)) {
      if (/^RCPT TO:<refused/.test(line)) c.write('550 S3cr/et@1 no such user\r\n');
      else if (line === 'DATA') { data = true; c.write('354 go on\r\n'); } else c.write('250 ok\r\n');
    }
  });
});
await new Promise(r => relay.listen(0, '127.0.0.1', r));

const TASKS = `note! : Str => {}
note! = |what| {
    _ = Db.exec!("INSERT INTO effects (what) VALUES (?)", [Lyn.str(what)])
    {}
}

# (the database counts for as long as a test needs)
wait! : I64 => {}
wait! = |millions| {
    _ = Db.scalar!("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < ?) SELECT max(i) FROM n", [Lyn.int(millions * 1000000)])
    {}
}

# @Schedule("0 3 * * *")
nightly! : {} => {}
nightly! = |{}| {
    note!("nightly")
}

# @Schedule("0 0 31 2 *")
never! : {} => {}
never! = |{}| {
    Lyn.log!("printed by a task")
    note!("never")
}

# @Schedule("0 0 29 2 *")
throws! : {} => {}
throws! = |{}| {
    note!("undone")
    Lyn.throw!(500, "${ADDRESS} said no: password=hunter2 ${TOKEN}")
}

# @Schedule("0 0 1 1 *")
slow! : {} => {}
slow! = |{}| {
    note!("slow")
    wait!(8)
}

# @Schedule("0 0 1 1 *")
longer! : {} => {}
longer! = |{}| {
    wait!(130)
    note!("longer")
}

# @Schedule("0 0 1 1 *")
who! : {} => {}
who! = |{}| {
    note!(if Auth.user!({}).is_null() { "who: nobody" } else { "who: somebody" })
}

# @Schedule("0 0 1 1 *")
open_one! : {} => {}
open_one! = |{}| {
    Db.begin_tx!({})
    note!("left open")
}

# @Schedule("0 0 1 1 *")
empty_words! : {} => {}
empty_words! = |{}| {
    Lyn.throw!(500, "")
}

# @Schedule("0 0 1 1 *")
crashes! : {} => {}
crashes! = |{}| {
    crash "it fell over"
}

# @Schedule("0 0 1 1 *")
writes! : {} => {}
writes! = |{}| {
    _ = Mail.send!("ann@example.com", "From a task", "x")
    {}
}

# @Schedule("* * * * *")
minute! : {} => {}
minute! = |{}| {
    note!("minute")
}

# @Job("letter")
letter! : Val => Bool
letter! = |payload| Mail.send!("ben@example.com", Lyn.get_str(payload, "subject", ""), "by a worker")

# @Job("bytes")
bytes! : Val => Bool
bytes! = |_payload| Lyn.throw!(500, "${ADDRESS} password='a b' ${TOKEN}")

# @Job("half")
half! : Val => Bool
half! = |_payload| {
    Queue.progress!(50, "at ${ADDRESS}")
    True
}
`;
const FILES = {
  '.env': `APP_KEY=0123456789abcdef0123456789abcdef\nMAIL_DRIVER=smtp\nMAIL_FROM=Shop <shop@example.com>\nSMTP_HOST=127.0.0.1\nSMTP_PORT=${relay.address().port}\nAPI_TOKEN=${TOKEN}\nSHORT_TOKEN=no\n`,
  'ui/pages/index.lynroc': view('Index', '', '<main><h1>Home</h1></main>'),
  'ui/Tasks.lynroc': TASKS,
  'ui/Api.lynroc': `# @Init
rules! : {} => {}
rules! = |{}| {
    _ = Db.try_exec!("CREATE TABLE IF NOT EXISTS effects (id INTEGER PRIMARY KEY, what TEXT)", [])
    Live.allow!("orders", "public")
    Live.allow!("orders:*", "public")
    Live.allow!("private", "auth")
}

# @Route("POST", "/api/emit")
emit! : {} => {}
emit! = |{}| Live.publish!(Lyn.get_str(Http.body!({}), "channel", ""), Lyn.get(Http.body!({}), "payload"))

# @Route("POST", "/api/mail")
mail! : {} => Bool
mail! = |{}| Mail.send!(Lyn.get_str(Http.body!({}), "to", ""), Lyn.get_str(Http.body!({}), "subject", ""), Lyn.get_str(Http.body!({}), "text", ""))

# @Route("POST", "/api/fails")
fails! : {} => {}
fails! = |{}| Lyn.throw!(500, "${ADDRESS} password=hunter2 ${TOKEN}")

# @Route("GET", "/api/tells")
tells! : {} => Val
tells! = |{}| Lyn.obj([("up", Lyn.arr([Lyn.str("${ADDRESS}"), Lyn.obj([("q", Lyn.str("password='x"))])])), ("to", Lyn.str("ann@x.example"))])

# @Route("GET", "/api/says")
says! : {} => Val
says! = |{}| Http.respond!(200, "text/plain", "at ${ADDRESS}")

# @Route("GET", "/api/long")
long! : {} => Val
long! = |{}| {
    # (an odd number of bytes: the cut is inside a character)
    _ = Db.query!("SELECT ?  AS a, '".concat(Str.repeat("é", 150000)).concat("' AS b"), [Lyn.str("hunter2")])
    Db.query!("SELECT ? AS a", [Lyn.str("SELECT ?  AS a, '".concat(Str.repeat("é", 2500)))])
}

# @Route("GET", "/away")
away! : {} => Val
away! = |{}| Http.redirect!(Http.query!("to"))

# @Route("POST", "/api/push")
push! : {} => {}
push! = |{}| {
    _ = Queue.push!(Lyn.get_str(Http.body!({}), "job", ""), Http.body!({}))
    {}
}
`,
};
const CONFIG = { database: 'database/app.sqlite' };

/* ---------------- Guards, and what isn't there ---------------- */
let dir = app('activity', FILES, CONFIG);
s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  const features = (await get('overview')).json.features;
  for (const f of ['activity.live', 'activity.schedules', 'activity.mail', 'diagnostics.files']) check(features.includes(f), `${f} is listed`);
  for (const f of ['db.connections', 'activity.workflows', 'activity.traces']) check(!features.includes(f), `${f} isn't`);
  for (const a of ['db/connections', 'workflows', 'workflows/run?id=1', 'traces', 'traces/trace?id=1', 'traces/clear', 'live/', 'mail/other']) {
    const r = await get(a);
    same([r.status, r.json], [404, { error: 'Unknown studio endpoint' }], `${a} isn't there`);
  }
  for (const a of ['live', 'schedules', 'mail', 'mail/message?id=1']) {
    same((await get(a, { ...X, 'Sec-Fetch-Site': 'cross-site' })).status, 403, `${a} from another site`);
    same((await get(a, { ...X, Host: 'evil.example' })).status, 403, `${a} at another name`);
    same((await get(a, { ...X, 'X-Forwarded-For': '203.0.113.9' })).status, 403, `${a} through a proxy`);
  }
  for (const a of ['mail', 'mail/message?id=1']) same([(await get(a, {})).status, (await get(a, {})).json], [403, { error: 'Missing X-Lyn-Studio header' }], `${a} without the header`);
  for (const a of ['live/send', 'schedules/run', 'mail/clear']) {
    same((await get(a)).status, 405, `${a} with GET`);
    same((await get(a)).headers.allow, 'POST', `${a} says what it takes`);
    same((await post(a, {}, { 'X-Lyn-Studio': '0' })).json, { error: 'Missing X-Lyn-Studio header' }, `${a} without the header`);
    same((await post(a, {}, { Origin: 'http://evil.example' })).status, 403, `${a} from another origin`);
    same((await post(a, {}, { 'X-Forwarded-For': '203.0.113.9' })).status, 403, `${a} through a proxy`);
    for (const wrong of ['[]', '"x"', '{', 'null']) same((await post(a, wrong)).status, 400, `${a} with ${wrong}`);
  }


  /* ---------------- The one connection ---------------- */
  for (const c of ['', '&connection=', '&connection=default']) {
    same((await get(`db/rows?table=effects${c}`)).status, 200, `db/rows${c}`);
    same([(await get(`db/tables?x=1${c}`)).status, (await get(`migrations?x=1${c}`)).status], [200, 200], `db/tables and migrations${c}`);
  }
  for (const c of ['other', 'Default', 'default ', 'app.sqlite']) for (const a of ['db/tables?', 'db/rows?table=effects&', 'migrations?']) {
    const r = await get(`${a}connection=${encodeURIComponent(c)}`);
    same([r.status, r.json], [404, { error: `No connection is called "${c}"` }], `${a} with ${JSON.stringify(c)}`);
  }
  for (const [a, body] of [['db/query', { sql: 'DELETE FROM effects', allowWrite: true }], ['migrations/run', {}], ['migrations/rollback', {}]]) {
    same((await post(a, { ...body, connection: 'other' })).json, { error: 'No connection is called "other"' }, `${a} on another connection`);
    for (const c of [5, true, ['default'], {}]) same([(await post(a, { ...body, connection: c })).status, (await post(a, { ...body, connection: c })).json], [422, { error: '"connection" has to be text' }], `${a} with ${JSON.stringify(c)}`);
    for (const c of [null, '', 'default']) same((await post(a, { ...body, connection: c })).status, 200, `${a} with ${JSON.stringify(c)}`);
  }


  /* ---------------- Live Hub ---------------- */
  const live = async () => (await get('live')).json;
  same(await live(), { channels: [{ name: 'orders', pattern: false, subscribers: 0 }, { name: 'orders:*', pattern: true, subscribers: 0 }, { name: 'private', pattern: false, subscribers: 0 }],
    events: [], transport: 'memory', scope: 'process', history: 'all', payloads: true, error: null }, 'an app whose channels are still quiet');
  const newest = async () => (await live()).events[0];
  const sent = async body => (await post('live/send', body)).json;
  same(await sent({ channel: ' orders ', payload: '{"n": 9007199254740993, "b": 1, "a": "</script>\\u0000é"}' }), { ok: true, registered: true }, 'an event from the page');
  let e = await newest();
  same([e.channel, e.event, e.payload], ['orders', null, '{"n":9007199254740993,"b":1,"a":"</script>\\u0000é"}'], 'large numbers, the order of keys and odd characters stay');
  check(typeof e.id === 'number' && Math.abs(e.createdAt - Date.now() / 1000) < 60, 'with its number and time', JSON.stringify(e));
  for (const blank of [{}, { payload: null }, { payload: '' }, { payload: ' \t\r\n ' }]) { await sent({ channel: 'orders', ...blank }); same((await newest()).payload, 'null', `nothing to send: ${JSON.stringify(blank)}`); }
  for (const p of ['5', '"x"', '[1,2]', 'false']) { await sent({ channel: 'orders', payload: p }); same((await newest()).payload, p, `any JSON: ${p}`); }
  const count = (await live()).events.length;
  for (const p of ['{', 'x', '{"a":1}}', "{'a':1}", '1e400', '[-1e999]', '{"a":{"b":1e400}}', '[1,]', '\u00a0', '['.repeat(100) + ']'.repeat(100)]) {
    const r = await post('live/send', { channel: 'orders', payload: p });
    same([r.status, r.json], [422, { error: '"payload" isn\'t valid JSON' }], `not JSON: ${JSON.stringify(p).slice(0, 40)}`);
  }
  for (const p of [5, true, {}, ['x']]) same((await post('live/send', { channel: 'orders', payload: p })).json, { error: '"payload" has to be text' }, `a payload that is no text: ${JSON.stringify(p)}`);
  for (const c of [undefined, null, '', '  ']) same([(await post('live/send', { channel: c })).status, (await post('live/send', { channel: c })).json], [400, { error: 'A channel is required' }], `no channel: ${JSON.stringify(c)}`);
  for (const c of [true, {}, ['orders'], 'a\0b']) same((await post('live/send', { channel: c })).status, 422, `no name of a channel: ${JSON.stringify(c)}`);
  for (const c of ['orders:*', '*']) same([(await post('live/send', { channel: c })).status, (await post('live/send', { channel: c })).json], [422, { error: `"${c}" stands for many channels: write the name of one` }], `a pattern: ${c}`);
  same((await live()).events.length, count, 'and none of these was sent');
  for (const [c, r] of [['orders:7', true], ['private', true], ['private:7', false], ['order', false], ['orders,private', false], ['a*b', false]]) same(await sent({ channel: c }), { ok: true, registered: r }, `can a page follow ${c}?`);
  same((await live()).channels.map(c => [c.name, c.pattern]), [['orders', false], ['orders:*', true], ['private', false], ['a*b', false], ['orders,private', false], ['order', false], ['private:7', false], ['orders:7', false]], 'the app\'s own channels first, then those with an event, latest first');
  const kib = n => JSON.stringify('é'.repeat(n * 512 - 1)), long = kib(64);
  same([Buffer.byteLength(long), (await post('live/send', { channel: 'orders', payload: long })).status], [65536, 200], '64 KiB');
  same([(await post('live/send', { channel: 'orders', payload: `${long} ` })).status, (await post('live/send', { channel: 'orders', payload: `${'x'.repeat(65537)}` })).json], [422, { error: '"payload" is longer than 64 KiB' }], 'and one byte more, looked at before what it says');
  await sent({ channel: 'orders', payload: JSON.stringify(`a${'é'.repeat(4500)}`) });
  e = (await newest()).payload;
  same([Buffer.byteLength(e.slice(0, -1)), e.at(-1), e.includes('�')], [8192, '…', false], 'nine KiB are cut to eight, between two characters');
  await sent({ channel: 'orders', payload: JSON.stringify(`${'é'.repeat(4500)}`) });
  e = (await newest()).payload;
  same([Buffer.byteLength(e.slice(0, -1)), e.at(-1), e.includes('�')], [8191, '…', false], 'also where the limit is inside one');
  for (let i = 0; i < 60; i++) await call('/api/emit', { channel: 'orders', payload: { i } });
  e = (await live()).events;
  same([e.length, e[0].payload, e[49].payload, e.every((x, i) => !i || x.id < e[i - 1].id)], [50, '{"i":59}', '{"i":10}', true], 'the newest 50 of 60, latest first');
  for (let i = 0; i < 250; i++) await call('/api/emit', { channel: `room:${i}` });
  e = (await live()).channels;
  same([e.length, e[0].name, e[3].name, e[199].name], [200, 'orders', 'room:249', 'room:53'], 'at most 200 channels');
  same((await live()).events[0].payload, 'null', 'an event of the app without a payload is what its pages get');
  await call('/api/emit', { channel: 'orders', payload: { password: 'x', url: ADDRESS } });
  same((await newest()).payload, JSON.stringify({ url: ADDRESS }), 'an event is shown as its pages get it: without a password, which Live.publish! leaves out');
  same((await sent({ channel: 'orders:1,2', payload: '1' })).registered, false, 'no page can follow a channel with a comma, whatever pattern it matches');
  // Who follows
  const streams = [];
  const follow = channels => new Promise(r => { const q = http.get({ host: '127.0.0.1', port: s.port, path: `/_lyn/live?stream=1&channels=${channels}`, agent: false, headers: { Accept: 'text/event-stream' } }, res => { res.on('data', () => {}); res.on('error', () => {}); r(res.statusCode); }); q.on('error', () => {}); streams.push(q); });
  same([await follow('orders'), await follow('orders,orders:1,orders:2'), await follow('orders:1')], [200, 200, 200], 'three pages follow');
  const followers = async () => Object.fromEntries((await live()).channels.slice(0, 3).map(c => [c.name, c.subscribers]));
  await until('the streams are counted', async () => { const f = await followers(); return f.orders === 2 && f['orders:*'] === 2; });
  same(await followers(), { orders: 2, 'orders:*': 2, private: 0 }, 'a page counts once for a pattern');
  streams.splice(1).forEach(q => q.destroy());
  await until('those that left aren\'t', async () => { const f = await followers(); return f.orders === 1 && f['orders:*'] === 0; });
  same(await followers(), { orders: 1, 'orders:*': 0, private: 0 }, 'and only while it is there');
  streams[0].destroy();


  /* ---------------- Schedules ---------------- */
  const tasks = async () => (await get('schedules')).json.tasks;
  const task = async name => (await tasks()).find(t => t.name === `Tasks.${name}`);
  const go = async name => (await post('schedules/run', { id: (await task(name)).id })).json;
  const effects = what => sql(dir, `SELECT COUNT(*) FROM effects WHERE what LIKE '${what}'`);
  let list = (await get('schedules')).json;
  same(list.scope, 'shared', 'runs are in files, so other processes\' are there too');
  const own = list.tasks.map(t => t.id.replace(/^\d+:/, ''));
  same(list.tasks.map(t => t.id), own.map((n, i) => `${i}:${n}`), 'an id is the place and the name');
  check(list.tasks.every(t => t.running === false && t.lastRun === null && t.description === null && t.timezone === null), 'nothing ran yet');
  same((await task('never')).nextRun, null, 'the 31st of February doesn\'t come');
  let at = new Date((await task('nightly')).nextRun * 1000);
  same([at.getHours(), at.getMinutes(), at.getSeconds(), at > new Date(), at - new Date() <= 25 * 3600e3], [3, 0, 0, true, true], 'the next 3:00 by the clock of this computer');
  at = new Date((await task('throws')).nextRun * 1000);
  same([at.getMonth(), at.getDate(), at.getHours()], [1, 29, 0], 'the next 29th of February');
  same(at.getFullYear() % 4, 0, 'in a leap year');
  for (const [id, status, error] of [['99:Tasks.nightly', 404, 'No task has this id'], ['Tasks.nightly', 404, 'No task has this id'], ['1:Tasks.nightly', 404, 'No task has this id'], ['00:Tasks.nightly', 404, 'No task has this id'], [0, 404, 'No task has this id'], ['', 400, 'An id is required'], [null, 400, 'An id is required'], [undefined, 400, 'An id is required'], [true, 422, '"id" has to be text'], [['0'], 422, '"id" has to be text']]) {
    const r = await post('schedules/run', { id });
    same([r.status, r.json.error], [status, error], `Run now of ${JSON.stringify(id)}`);
  }
  let r = await go('never');
  same([r.ok, r.status, r.error, typeof r.durationMs], [true, 'ran', null, 'number'], 'Run now of a task that is never due');
  same(String(r.durationMs).split('.')[1]?.length > 2, false, 'its time has two decimals at most');
  check(s.log.includes('printed by a task'), 'what it prints is in the server\'s log', s.log);
  same(await effects('never'), '1', 'it did its work once');
  let last = (await task('never')).lastRun;
  same([last.status, last.durationMs, last.error, Math.abs(last.startedAt - Date.now() / 1000) < 60], ['ran', r.durationMs, null, true], 'its last run');
  const masked = `redis://${HIDDEN}@10.0.0.9:6379 said no: password=${HIDDEN} ${HIDDEN}`;
  r = await go('throws');
  same([r.ok, r.status, r.error], [false, 'failed', masked], 'one that fails says why, without passwords');
  same((await task('throws')).lastRun.error, masked, 'also in the list');
  check(!all(studio(dir)).filter(f => fs.statSync(f).isFile()).some(f => /S3cr|hunter2|tok-1234/.test(fs.readFileSync(f, 'utf8'))), 'and in what is kept');
  same((await go('empty_words')).error, 'Server error', 'one that fails without a word');
  r = await go('crashes');
  same([r.ok, r.status, /it fell over/.test(r.error)], [false, 'failed', true], 'one that crashes');
  same([(await go('who')).status, await sql(dir, "SELECT what FROM effects WHERE what LIKE 'who%'")], ['ran', 'who: nobody'], 'nobody is signed in, and there is no request');
  same([(await go('open_one')).status, await effects('left open')], ['ran', '0'], 'a transaction that it left open is undone');
  // The same twice at once, and two others at once
  const slow = (await task('slow')).id, nightly = '0:Tasks.nightly';
  let both = await Promise.all([post('schedules/run', { id: slow }), post('schedules/run', { id: slow }), sleep(500).then(() => task('slow')), post('schedules/run', { id: nightly }),
    sleep(500).then(() => fs.readdirSync(studio(dir, 'runs')).map(f => mode(studio(dir, 'runs', f))))]);
  same(both.slice(0, 2).map(x => [x.json.ok, x.json.status, x.json.error]).sort(), [[false, 'skipped', 'Not run: it is still running'], [true, 'ran', null]], 'the same one twice at once: one is skipped');
  check(both[4].length > 0 && both[4].every(m => m === '600'), 'the mark of a run is private', both[4]);
  same([both[2].running, both[2].lastRun, both[3].json.status], [true, null, 'ran'], 'it is shown as running, and another one runs meanwhile');
  same([await effects('slow'), (await task('slow')).running, (await task('slow')).lastRun.status], ['1', false, 'ran'], 'it had one effect, and is over');
  // It is free again before it shows as ended: whoever sees the end can run it
  const again = [];
  for (let i = 0; i < 10; i++) again.push((await post('schedules/run', { id: nightly })).json.status);
  same(again, Array(10).fill('ran'), 'ten times one after the other');
  // Longer than the answer waits
  const { id } = await task('longer'), other = await serve(dir, { env: { LYN_JOBS: 'off' } }), before = Date.now();
  r = await go('longer');
  same([r, Date.now() - before < 6900], [{ ok: true, status: 'running', durationMs: null, error: null }, true], 'a long one goes on after the answer');
  same([(await task('longer')).running, (await go('longer')).status], [true, 'skipped'], 'and is still running');
  const there = await ask(other, S + 'schedules/run', { method: 'POST', headers: X, body: JSON.stringify({ id }) });
  same([there.json.ok, there.json.status, there.json.error], [false, 'skipped', 'Not run: it is still running'], 'another server of the app doesn\'t run it meanwhile either');
  await other.stop();
  await until('it ends', async () => { const t = await task('longer'); return t.lastRun && !t.running; });
  last = await task('longer');
  same([last.running, last.lastRun.status, last.lastRun.durationMs > 3000, await effects('longer')], [false, 'ran', true, '1'], 'its result is in the list later');
  // Files
  same([mode(studio(dir)), mode(studio(dir, 'runs')), mode(studio(dir, 'locks'))], ['700', '700', '700'], 'the folders are private');
  same(all(studio(dir)).filter(f => fs.statSync(f).isFile() && mode(f) !== '600'), [], 'and so is each file');
  same(fs.readdirSync(studio(dir, 'runs')), [], 'the marks of runs that ended are gone');
  same(Object.keys(JSON.parse(fs.readFileSync(studio(dir, 'schedule.json')))).every(k => /^[0-9a-f]{40}$/.test(k)), true, 'schedule.json has a key for each task');


  /* ---------------- Sent Mail ---------------- */
  const mails = async () => (await get('mail')).json.messages;
  const mail = async id => (await get(`mail/message?id=${encodeURIComponent(id)}`)).json;
  same((await get('mail')).json, { scope: 'shared', messages: [] }, 'no mail yet');
  same((await call('/api/mail', { to: 'Ann <ann@example.com>', subject: 'Grüße', text: `Sign in: https://shop.example/in?token=abc\n.\n` })).json, true, 'a mail');
  let [m] = await mails();
  same([m.to, m.recipients, m.subject, m.transport, m.status, m.error], [['Ann <ann@example.com>'], 1, 'Grüße', 'smtp', 'sent', null], 'is in the list');
  check(/^\d{16}-[0-9a-f]{8}$/.test(m.id) && Math.abs(m.sentAt - Date.now() / 1000) < 60, 'with its id and time', JSON.stringify(m));
  let full = await mail(m.id);
  same([full.id, full.from, full.replyTo, full.cc, full.bcc, full.text, full.html, full.cut, full.attachments], [m.id, 'Shop <shop@example.com>', null, [], [], 'Sign in: https://shop.example/in?token=abc\n.\n', null, false, []], 'and whole');
  same(full.headers.map(h => h.name), ['Date', 'Message-ID', 'MIME-Version', 'Content-Type', 'Content-Transfer-Encoding'], 'with the headers of the message that went out');
  same((await call('/api/mail', { to: 'refused@example.com', subject: '', text: '' })).json, false, 'one that the relay refuses');
  [m] = await mails();
  same([m.to, m.subject, m.status, m.error], [['refused@example.com'], '', 'failed', 'The mail wasn\'t sent'], 'is kept as failed');
  full = await mail(m.id);
  same([full.text, full.html, JSON.stringify(full).includes('S3cr')], [null, null, false], 'an empty text is none');
  for (const to of ['no-address', '', 'a@b\r\nBcc: c@d']) await call('/api/mail', { to, subject: 'x', text: 'x' });
  await call('/api/mail', { to: 'a@example.com', subject: 'x\nBcc: b@example.com', text: 'x' });
  same((await mails()).length, 2, 'one that was never handed over isn\'t kept');
  await call('/api/mail', { to: 'ann@example.com', subject: 'ü'.repeat(1500), text: `${'x'.repeat(256 * 1024)}` });
  full = await mail((await mails())[0].id);
  same([full.subject, full.text.length, full.cut], [`${'ü'.repeat(1000)}…`, 256 * 1024, false], 'a long subject is cut, and a text of exactly 256 KiB isn\'t');
  for (const id of ['../../.env', '../on', '/etc/passwd', '..%2f..%2f.env', `${m.id}.json`, m.id.slice(0, -1), `../mail/${m.id}`, '.', '*']) {
    r = await get(`mail/message?id=${encodeURIComponent(id)}`);
    check([404, 422].includes(r.status) && !/APP_KEY|machine/.test(r.text), `no mail is called ${JSON.stringify(id)}`, `${r.status} ${r.text}`);
  }
  same([(await get('mail/message?id=nothing')).status, (await get('mail/message?id=nothing')).json], [404, { error: 'This mail is no longer kept' }], 'one that is gone');
  same([(await get('mail/message')).status, (await get('mail/message?id=')).json], [400, { error: 'An id is required' }], 'and none');
  same([mode(studio(dir, 'mail')), fs.readdirSync(studio(dir, 'mail')).filter(f => mode(studio(dir, 'mail', f)) !== '600')], ['700', []], 'mails are private');
  // What another version or a full disk left there
  for (const [name, text] of [['9999999999999999-00000000.json', '{"half'], ['9999999999999998-00000000.json', '[]'], ['9999999999999997-00000000.json', '{"sentAt":"x"}'], ['9999999999999996-00000000.json', '']]) fs.writeFileSync(studio(dir, 'mail', name), text, { mode: 0o600 });
  same((await mails()).length, 3, 'files that can\'t be read are passed over');
  same((await get('mail/message?id=9999999999999999-00000000')).status, 404, 'also by their id');
  same([(await post('mail/clear')).json, await mails(), fs.readdirSync(studio(dir, 'mail'))], [{ ok: true }, [], []], 'Clear takes them all away');
  for (let i = 0; i < 60; i++) await call('/api/mail', { to: 'ann@example.com', subject: `Mail ${i}`, text: 'x' });
  list = await mails();
  same([list.length, list[0].subject, list[49].subject, fs.readdirSync(studio(dir, 'mail')).length], [50, 'Mail 59', 'Mail 10', 50], 'the last 50 of 60');
  for (let i = 0; i < 40; i++) await call('/api/mail', { to: 'ann@example.com', subject: `Long ${i}`, text: 'y'.repeat(300 * 1024) });
  list = fs.readdirSync(studio(dir, 'mail')).reduce((n, f) => n + fs.statSync(studio(dir, 'mail', f)).size, 0);
  check(list <= 8 * 1024 * 1024 && list > 7.5 * 1024 * 1024, 'and no more than 8 MiB', list);
  // One that is older than a day
  await post('mail/clear');
  await call('/api/mail', { to: 'ann@example.com', subject: 'Today', text: 'x' });
  const [today] = fs.readdirSync(studio(dir, 'mail')), old = `${(BigInt(today.slice(0, 16)) - 86401000000n).toString().padStart(16, '0')}-00000000.json`;
  fs.copyFileSync(studio(dir, 'mail', today), studio(dir, 'mail', old));
  same([(await mails()).map(x => x.subject), fs.existsSync(studio(dir, 'mail', old))], [['Today'], false], 'a mail older than a day goes');
  for (const [f, age] of [['1-a.json.tmp.1.1', 120], ['2-b.json.tmp.2.1', 0]]) { fs.writeFileSync(studio(dir, 'mail', f), '{'); fs.utimesSync(studio(dir, 'mail', f), Date.now() / 1000 - age, Date.now() / 1000 - age); }
  same([(await mails()).length, ...['1-a.json.tmp.1.1', '2-b.json.tmp.2.1'].map(f => fs.existsSync(studio(dir, 'mail', f)))], [1, false, true], 'and what a process left half written, not what one is writing');
  // A worker, a task
  await call('/api/push', { job: 'letter', subject: 'By a worker' });
  same((await run(['queue:work', dir, '--once'])).out.includes('1 job done'), true, 'queue:work sends one');
  await go('writes');
  same((await mails()).map(x => x.subject), ['From a task', 'By a worker', 'Today'], 'mails of other processes are there');


  /* ---------------- Queue & Jobs says nothing secret either ---------------- */
  await call('/api/push', { job: 'bytes' });
  await call('/api/push', { job: 'half' });
  await post('queue/work', {});
  r = (await get('queue')).json;
  const why = `redis://${HIDDEN}@10.0.0.9:6379 password=${HIDDEN} ${HIDDEN}`;
  same([r.jobs.map(j => j.lastError), r.progress.find(p => p.name === 'half').message], [[why], `at redis://${HIDDEN}@10.0.0.9:6379`], 'a job that waits for its next try, and one that says how far it is');
  await sql(dir, 'UPDATE lyn_jobs SET available_at = 0, max_attempts = attempts + 1');
  await post('queue/work', {});
  r = await get('queue');
  same([r.json.failed.map(j => j.error_message), r.json.progress.find(p => p.name === 'bytes').error, /S3cr|tok-1234|a b'/.test(r.text)], [[why], why, false], 'one that failed for good');

  await call('/api/fails');
  same((await get('profiler')).json.entries.find(e => e.path === '/api/fails').error, why, 'nor does the profiler');
  const entry = async url => { await ask(s, url, { headers: { 'X-From': ADDRESS } }); return (await get('profiler')).json.entries.find(e => e.path === url); };
  let seen = await entry('/api/tells');
  same([JSON.parse(seen.response.preview), Object.entries(seen.headers).find(([k]) => /^x-from$/i.test(k))[1]],
    [{ up: [`redis://${HIDDEN}@10.0.0.9:6379`, { q: `password=${HIDDEN}` }], to: 'ann@x.example' }, `redis://${HIDDEN}@10.0.0.9:6379`], 'nor do the answer and the headers of the request, and JSON stays JSON');
  same((await entry('/api/says')).response.preview, `at redis://${HIDDEN}@10.0.0.9:6379`, 'nor an answer that is text');
  seen = (await entry('/api/long')).queries;
  same(seen.map(q => [[...q.sql].length, q.sql.endsWith('é… (cut at 100,000 characters)'), 'cut' in q, q.bindings[0].length < 100 ? q.bindings[0] : q.bindings[0].length]), [[100029, true, false, '[REDACTED]'], [13, false, false, 1009]], 'of a long statement and a long value the start is kept, and no value of a statement that isn\'t kept whole');


  /* ---------------- No way to another site by a redirect with an address from outside ---------------- */
  for (const to of ['//other.example', '\x01//other.example', '\x1f/\\other.example', '/\x01/other.example', '/\t/other.example', '/\n/other.example', '/\r\n/other.example', '/\\other.example', '\\\\other.example', '/\t\\other.example', '\t//other.example', ' //other.example', 'http:/other.example', 'http:other.example',
    'https://other.example', 'other.example', 'javascript:alert(1)', '/\0/other.example', '/x\r\nLocation: https://other.example']) {
    const { headers } = await ask(s, `/away?to=${encodeURIComponent(to)}`), where = headers.location;
    check(where === undefined || new URL(where, 'http://this.example/away').origin === 'http://this.example', `a redirect to ${JSON.stringify(to)} stays here`, where);
  }
  same((await ask(s, '/away?to=/tea%3Fa=1')).headers.location, '/tea?a=1', 'one to a page of this site goes there');


  /* ---------------- After a restart, and without a change by all this reading ---------------- */
  const schema = await sql(dir, 'SELECT group_concat(sql) FROM sqlite_master'), mine = await mails(), runs = (await tasks()).map(t => t.lastRun);
  fs.writeFileSync(path.join(dir, 'ui/pages/index.lynroc'), view('Index', '', '<main><h1>Other</h1></main>'));
  await until('the server starts again', async () => (await ask(s, '/')).text.includes('Other'));
  same([await mails(), (await tasks()).map(t => t.lastRun)], [mine, runs], 'mails and runs are there after a restart');
  same((await live()).events, [], 'events aren\'t: they are in memory');
  for (const a of ['live', 'schedules', 'mail', `mail/message?id=${mine[0].id}`, 'db/tables', 'db/rows?table=effects', 'migrations', 'queue', 'diagnostics', 'profiler']) await get(a);
  same(await sql(dir, 'SELECT group_concat(sql) FROM sqlite_master'), schema, 'reading changes no table');
  r = (await get('profiler')).text;
  same(/studio|"orders"/.test(r), false, 'Studio\'s own requests aren\'t in the profiler');
  // A task that was removed is forgotten, and one that moved is still itself
  fs.writeFileSync(path.join(dir, 'ui/Tasks.lynroc'), TASKS.replace('# @Schedule("0 0 31 2 *")\n', ''));
  await until('the task is gone', async () => !(await tasks()).some(t => t.name === 'Tasks.never'));
  same((await task('throws')).lastRun.error, masked, 'a task that moved up keeps its last run');
  const size = Object.keys(JSON.parse(fs.readFileSync(studio(dir, 'schedule.json')))).length;
  await go('nightly');
  same(Object.keys(JSON.parse(fs.readFileSync(studio(dir, 'schedule.json')))).length, size - 1, 'the one that is gone is forgotten');
  fs.writeFileSync(studio(dir, 'schedule.json'), '{"half');
  same((await task('throws')).lastRun, null, 'a file that can\'t be read is no error');
  same([(await go('nightly')).status, (await tasks())[0].lastRun.status], ['ran', 'ran'], 'and is written again');


  /* ---------------- Diagnostics: each file ---------------- */
  r = (await get('diagnostics')).json;
  same([r.files, r.problems, r.checked], [3, [], ['ui/Api.lynroc', 'ui/Tasks.lynroc', 'ui/pages/index.lynroc'].map(file => ({ file, errors: 0, warnings: 0 }))], 'every file that was looked at');
  fs.writeFileSync(path.join(dir, 'ui/two.lynroc'), 'Two! : Val => Html\nTwo! = |_props| <p><b>x</p>\n');
  r = await until('the mistakes', async () => { const j = (await get('diagnostics')).json; return j.problems.length && j; });
  same([r.checked.length, r.checked[0].file, r.checked[0].errors, r.checked.slice(1).map(c => c.errors)], [4, 'ui/two.lynroc', r.problems.filter(p => p.file === 'ui/two.lynroc').length, [0, 0, 0]], 'the one with mistakes first');
} finally { await s.stop(); }


/* ---------------- The scheduler itself: once a minute, and Run now doesn't take its turn ---------------- */
dir = app('activity-minute', { ...FILES, 'ui/Unreadable.lynroc': '# @Schedule("61 * * * *")\nunreadable! : {} => {}\nunreadable! = |{}| {}\n', '.env': `APP_KEY=0123456789abcdef0123456789abcdef\nAPI_TOKEN=${TOKEN}\n` }, CONFIG);
s = await serve(dir);
try {
  const minute = async () => (await get('schedules')).json.tasks.find(t => t.name === 'Tasks.minute');
  const first = await until('the scheduler runs the task', async () => { const t = await minute(); return t.lastRun && !t.running && t; });
  same([first.lastRun.status, first.running], ['ran', false], 'a run of the scheduler is in the list');
  same((await post('schedules/run', { id: first.id })).json.status, 'ran', 'Run now in the minute it ran in');
  const wrong = (await get('schedules')).json.tasks.find(t => t.name.endsWith('unreadable'));
  same([wrong.problem, wrong.nextRun ?? null, /ui\/Unreadable\.lynroc:1: @Schedule\("61 \* \* \* \*"\) isn't a time/.test(s.log)], ['"61 * * * *" isn\'t a time: minute hour day month weekday', null, true], 'a task whose time can\'t be read shows it in Studio and in the terminal; the app runs, and the other tasks', s.log);
  check(Number(await sql(dir, "SELECT COUNT(*) FROM effects WHERE what = 'minute'")) >= 2, 'both had their effect');
  check((await minute()).lastRun.startedAt >= first.lastRun.startedAt, 'the last one is shown');
  await call('/api/mail', { to: 'ann@example.com', subject: 'Logged', text: 'x' });
  same((await get('mail')).json.messages.map(m => [m.transport, m.status, m.error]), [['log', 'logged', null]], 'a mail that is only written down');
} finally { await s.stop(); }
// A table whose module isn't there: the message has the module's name
await run(['-batch', path.join(dir, 'database/app.sqlite'), '.timeout 5000', '.dbconfig defensive off',
  `PRAGMA writable_schema = ON; INSERT INTO sqlite_master (type, name, tbl_name, rootpage, sql) VALUES ('table', 'ghost', 'ghost', 0, 'CREATE VIRTUAL TABLE ghost USING "${TOKEN}"(a)');`], { bin: 'sqlite3' });
s = await serve(dir);
try {
  same((await get('db/tables')).json.tables.find(t => t.name === 'ghost').error, `no such module: ${HIDDEN}`, 'a table that can\'t be read says why, without the secret in it');
  await run(['-batch', path.join(dir, 'database/app.sqlite'), '.timeout 5000', '.dbconfig defensive off',
    "PRAGMA writable_schema = ON; INSERT INTO sqlite_master (type, name, tbl_name, rootpage, sql) VALUES ('table', 'half', 'half', 0, 'CREATE TABLE half (');", 'PRAGMA schema_version = 4242;'], { bin: 'sqlite3' });
  const broken = await get('db/tables');
  same([broken.status, /malformed database schema/.test(broken.json.error)], [500, true], 'a database that can\'t be read isn\'t an empty one');
  const down = (await get('overview')).json;
  same([down.dbConnected, down.dbDriver, down.tablesCount, down.pagesCount > 0], [false, 'sqlite', 0, true], 'the overview still comes, and says that the database is not there');
  const why = 'malformed database schema (half) - incomplete input';
  for (const a of ['db/rows?table=users', 'migrations', 'queue', 'impersonation']) { const r = await get(a); same([r.status, r.json.error], [500, why], `nor for ${a}`); }
  for (const [a, body] of [['queue/work', {}], ['queue/retry', { all: true }], ['queue/forget', { id: 1 }], ['impersonation/start', { id: 1 }], ['migrations/run', {}]]) { const r = await post(a, body); same([r.status, r.json.error], [500, why], `nor for ${a}`); }
  for (const a of ['rbac', 'rbac/inspect?userId=1']) { const r = await ask(s, `/_lyn/admin/api/${a}`, { headers: { 'X-Lyn-Admin': '1' } }); same([r.status, /The database can't be read/.test(r.json.error), r.json.error.includes('malformed')], [503, true, false], `nor for ${a} of the console`); }
  await run(['-batch', path.join(dir, 'database/app.sqlite'), '.timeout 5000', '.dbconfig defensive off', "PRAGMA writable_schema = ON; DELETE FROM sqlite_master WHERE name = 'half'; PRAGMA schema_version = 4243;"], { bin: 'sqlite3' });
  same([(await get('overview')).json.dbConnected, (await get('queue')).status, (await ask(s, '/_lyn/admin/api/rbac', { headers: { 'X-Lyn-Admin': '1' } })).status], [true, 200, 200], 'when it is well again, so is all of that, without a restart');
} finally { await s.stop(); }

// The process of Run now, when the app was broken meanwhile
{
  const broken = app('activity-broken', { 'ui/Work.lynroc': '# @Schedule("0 0 1 1 *")\nonce! : {} => {}\nonce! = |{}| nothing_like_it!({})\n' }, CONFIG);
  const r = spawnSync(LYNROC, ['schedule:run', '0:Work.once', broken, '--studio'], { stdio: ['ignore', 'pipe', 'pipe', 'pipe'] }), said = JSON.parse(String(r.output[3]));
  same([said.status, said.durationMs, said.error.startsWith("The app doesn't compile: ") && said.error.includes('nothing_like_it')], ['failed', null, true], 'a task whose app doesn\'t compile says so');
}


/* ---------------- When nothing is kept ---------------- */
const kept = () => all(studio(dir, 'mail')).filter(f => f.endsWith('.json')).length;
const mailed = async subject => (await call('/api/mail', { to: 'ann@example.com', subject, text: 'x' })).json;
const on = (until, machine = hostname(), where = studio(dir)) => { fs.mkdirSync(where, { recursive: true, mode: 0o700 }); fs.chmodSync(where, 0o700); fs.writeFileSync(path.join(where, 'on.json'), JSON.stringify({ machine, until }), { mode: 0o600 }); };
const now = () => Math.floor(Date.now() / 1000);
const work = async subject => { await sql(dir, `INSERT INTO lyn_jobs SELECT * FROM lyn_jobs WHERE 0`); await call('/api/push', { job: 'letter', subject }); return (await run(['queue:work', dir, '--once'])).out; };

dir = app('activity-off', { ...FILES, '.env': FILES['.env'].replace('MAIL_DRIVER=smtp', 'MAIL_DRIVER=log') }, CONFIG);
s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  let file = JSON.parse(fs.readFileSync(studio(dir, 'on.json')));
  same([file.machine, Math.abs(file.until - now() - 86400) < 60], [hostname(), true], 'the dev server says that Studio is used here, for a day');
  await mailed('One');
  same(kept(), 1, 'a mail is kept');
  on(now() + 1000);
  await get('live');
  file = JSON.parse(fs.readFileSync(studio(dir, 'on.json')));
  check(file.until > now() + 86000, 'a request to Studio makes it a day again');
  on(now() + 1000);
  await get('live', { 'X-Forwarded-For': '203.0.113.9' });
  same(JSON.parse(fs.readFileSync(studio(dir, 'on.json'))).until < now() + 1001, true, 'one that is refused doesn\'t');
  // Copied from another computer: this one keeps nothing, and leaves what is there
  on(now() + 1000, 'another-computer');
  await work('Two');
  same(kept(), 1, 'on another computer nothing is kept, and nothing deleted');
  for (const text of ['', '[]', '{"machine":5}', '{']) { fs.writeFileSync(studio(dir, 'on.json'), text); await work('Two'); same(kept(), 1, `nor when on.json says ${text || 'nothing'}`); }
  on(now() - 1);
  await work('Three');
  same([kept(), fs.readdirSync(studio(dir, 'mail'))], [0, []], 'when the day is over, what was there goes');
  fs.rmSync(studio(dir, 'on.json'));
  await work('Four');
  same(kept(), 0, 'without on.json nothing is kept');
  on(now() + 1000);
  fs.chmodSync(studio(dir), 0o755);
  await work('Five');
  same(kept(), 0, 'nor in a folder that others can open');
  fs.chmodSync(studio(dir), 0o700);
  await work('Six');
  same(kept(), 1, 'the same worker, when all is as it should be');
  await get('live');
  // A folder that can't be written in
  fs.chmodSync(studio(dir, 'mail'), 0o500);
  same([await mailed('Seven'), kept()], [true, 1], 'a mail goes out when it can\'t be kept');
  fs.chmodSync(studio(dir, 'mail'), 0o700);
  fs.rmSync(studio(dir), { recursive: true });
  fs.writeFileSync(studio(dir), 'a file');
  same([await mailed('Eight'), (await get('mail')).json, (await get('schedules')).json.scope], [true, { scope: 'process', messages: [] }, 'process'], 'nor where a file is in the way');
  const nightly = (await post('schedules/run', { id: '0:Tasks.nightly' })).json;
  same([nightly.status, (await get('schedules')).json.tasks[0].lastRun], ['ran', null], 'a task runs without being written down');
  fs.rmSync(studio(dir));
  fs.mkdirSync(path.join(dir, 'elsewhere'), { mode: 0o700 });
  on(now() + 1000, hostname(), path.join(dir, 'elsewhere'));
  fs.symlinkSync(path.join(dir, 'elsewhere'), studio(dir));
  await mailed('Nine');
  same(fs.readdirSync(path.join(dir, 'elsewhere')), ['on.json'], 'nor through a link to somewhere else');
  fs.unlinkSync(studio(dir));
} finally { await s.stop(); }
for (const [name, env, status] of [['in production', { APP_ENV: 'production' }, 404], ['with the mailer of tests', { MAIL_DRIVER: 'fake' }, 200]]) {
  on(now() + 1000);
  fs.rmSync(studio(dir, 'mail'), { recursive: true, force: true });
  s = await serve(dir, { env: { LYN_JOBS: 'off', ...env } });
  try {
    same([(await get('mail')).status, await mailed(name), kept()], [status, true, 0], `${name} no mail is kept`);
    if (status === 404) {
      await call('/api/push', { job: 'letter', subject: name });
      await run(['queue:work', dir, '--once'], { env });
      same([kept(), JSON.parse(fs.readFileSync(studio(dir, 'on.json'))).until < now() + 1001], [0, true], 'also by a worker, and nobody is asked to');
    }
  } finally { await s.stop(); }
}
// A database in memory
dir = app('activity-memory', { ...FILES, '.env': '' }, { database: ':memory:' });
s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  const r = (await post('schedules/run', { id: '0:Tasks.nightly' })).json;
  same([r.status, /in memory/.test(r.error)], ['skipped', true], 'a task isn\'t run where it would find another database');
} finally { await s.stop(); }
dir = app('activity-no-database', { 'ui/pages/index.lynroc': FILES['ui/pages/index.lynroc'], 'ui/Tasks.lynroc': '# @Schedule("0 3 * * *")\nnightly! : {} => {}\nnightly! = |{}| {}\n' });
s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  const [t] = (await get('schedules')).json.tasks;
  same((await post('schedules/run', { id: t.id })).json.status, 'ran', 'an app without a database runs its tasks');
} finally { await s.stop(); }
await new Promise(r => relay.close(r));
done('Studio\'s Activity pages');
