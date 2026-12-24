// What must not be lost or done twice: live events when the server starts again, and jobs while a request has a transaction open.
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import path from 'node:path';
import { app, ask, check, done, run, same, serve, sleep, view } from './lib.mjs';

// (Roc has no way to wait: the database does, for about as long as the test needs)
const WAIT = n => `Db.scalar!("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < ${n}) SELECT max(i) FROM n", [])`;
const dir = app('restart', {
  'ui/Start.lynroc': `# @Init
start! : {} => {}
start! = |{}| {
    Live.allow!("news", "public")
    Live.allow!("other", "public")
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS notes (id INTEGER PRIMARY KEY, text TEXT)", [])
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS effects (n INTEGER)", [])
    {}
}
`,
  'ui/pages/index.lynroc': `# @Route("GET", "/tell")
tell! : {} => Val
tell! = |{}| {
    Live.publish!("news", Lyn.obj([("n", Lyn.int(1))]))
    Lyn.str("ok")
}

# @Rpc
# @Public
read_it! : {} => Str
read_it! = |{}| "read"

changed_meanwhile! : {} => Val
changed_meanwhile! = |{}| {
    Live.publish!("news", Lyn.int(7))
    Lyn.str("old")
}

# @Page("/")
Index! : Val => Html
Index! = |_props| {
    v = State.live!("v", "news", changed_meanwhile!({}), "Index.read_it")
    <p>{v}</p>
}
`,
  'ui/Work.lynroc': `# @Job("count")
count! : Val => Str
count! = |payload| {
    _ = Db.exec!("INSERT INTO effects VALUES (?)", [Lyn.int(Lyn.get_int(payload, "n", 0))])
    "done"
}

# @Job("letter")
letter! : Val => Str
letter! = |_payload| {
    text = Db.scalar!("SELECT hex(zeroblob(4000000))", []).to_str()
    if !(Mail.send!("ann@example.com", "Large", text)) { return Lyn.throw!(500, "not sent") }
    "sent"
}

# @Job("sync")
sync_all! : Val => Str
sync_all! = |_payload| Lyn.throw!(500, "no answer from redis://app:hunter2secret@cache.example")

# @Job("import")
import_all! : Val => Str
import_all! = |_payload| Lyn.throw!(422, "Line 7 has no price")

# @Route("GET", "/add/{type}")
add! : {} => Val
add! = |{}| Lyn.int(Queue.push!(Http.param!("type"), Lyn.obj([])))

# @Route("GET", "/job/{id}")
job! : {} => Val
job! = |{}| Queue.get!(Lyn.as_int(Lyn.str(Http.param!("id")), 0))

# @Route("GET", "/queue/{n}")
queue_it! : {} => Val
queue_it! = |{}| Lyn.int(Queue.push!("count", Lyn.obj([("n", Lyn.int(Lyn.as_int(Lyn.str(Http.param!("n")), 0)))])))

# Has a transaction open for a while, and takes it back
# @Route("GET", "/hold")
hold! : {} => Val
hold! = |{}| {
    Db.begin_tx!({})
    _ = Db.exec!("INSERT INTO notes (text) VALUES ('never kept')", [])
    _ = ${WAIT(3000000)}
    Db.rollback_tx!({})
    Lyn.str("undone")
}
`,
}, { database: 'database/app.sqlite' });
const news = async (s, since, channels = 'news') => (await ask(s, `/_lyn/live?channels=${channels}&since=${since}`)).json;

/* ---------------- live events ---------------- */
let s = await serve(dir, { env: { LYN_JOBS: 'off' } }), before;
try {
  const html = (await ask(s, '/')).text, from = Number(/"cursor":(\d+)/.exec(html)?.[1]);
  const missed = await news(s, from);
  check(from > 1.7e12, 'a page starts with a number that is the clock\'s', String(from));
  same(missed.events.map(e => e.payload), [7], 'what changes while the page\'s first value is read arrives at the page');
  for (let i = 0; i < 5; i++) await ask(s, '/tell');
  before = (await news(s, missed.cursor)).cursor;
  same([(await news(s, missed.cursor)).events.length, (await news(s, before)).events], [5, []], 'five events, each once');
} finally { await s.stop(); }
s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  const again = await news(s, before, 'news,other');
  same(again.events.map(e => [e.channel, e.payload]), [['news', null], ['other', null]], 'after a restart a page that was open reads its values again, once: something may have been missed');
  check(again.cursor > before && again.events.every(e => e.cursor <= again.cursor), 'the numbers go on', `${before} ${again.cursor}`);
  same((await news(s, again.cursor)).events, [], 'only once');
  await ask(s, '/tell');
  const next = await news(s, again.cursor);
  same([next.events.map(e => e.payload), next.cursor > again.cursor], [[{ n: 1 }], true], 'and hears the next event');
  same((await news(s, 0)).events.map(e => e.payload), [{ n: 1 }], 'who says no number gets what there is');
  const ahead = next.cursor + 60000; // the clock was set back
  same((await news(s, ahead)).events.map(e => [e.channel, e.payload]).at(0), ['news', null], 'a number that doesn\'t exist yet: the page reads again');
  const told = await new Promise((done, fail) => {
    let text = '';
    const r = http.get(`${s.base}/_lyn/live?channels=news&stream=1&since=${ahead}`, res => { res.on('data', d => text += d); setTimeout(() => { r.destroy(); done(text); }, 1500); });
    r.on('error', e => { if (!text) fail(e); });
  });
  same((told.match(/^data: /gm) || []).length, 1, 'a stream says so once, not at each look');
} finally { await s.stop(); }

/* ---------------- a job while a request has a transaction open ---------------- */
s = await serve(dir, {});
try {
  const jobs = 6, db = path.join(dir, 'database/app.sqlite');
  const effects = async () => (await run(['-batch', '-readonly', db, '.timeout 5000', 'SELECT n FROM effects ORDER BY n'], { bin: 'sqlite3' })).out.trim().split('\n');
  for (let n = 1; n <= jobs; n++) {
    await ask(s, `/queue/${n}`);
    same((await ask(s, '/hold')).json, 'undone', `a request that takes its transaction back (${n})`);
  }
  for (let i = 0; i < 100 && (await effects()).length < jobs; i++) await sleep(100);
  await sleep(600);
  same(await effects(), Array.from({ length: jobs }, (_, i) => String(i + 1)), 'each job is done once');
  const left = (await run(['-batch', db, '.timeout 5000', "SELECT status || attempts, COUNT(*) FROM lyn_jobs GROUP BY 1; SELECT COUNT(*) FROM notes;"], { bin: 'sqlite3' })).out.trim();
  same(left, `completed1|${jobs}\n0`, 'at the first try, and nothing of the requests is there');
} finally { await s.stop(); }
/* ---------------- what a failed job tells, and whom; and one whose data can't be read ---------------- */
s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  const file = path.join(dir, 'database/app.sqlite'), sql = async q => (await run(['-batch', file, '.timeout 5000', q], { bin: 'sqlite3' })).out.trim();
  const lines = async () => Number(await sql('SELECT COUNT(*) FROM effects')), before = await lines();
  const ids = {}, said = {}, reasons = {};
  for (const type of ['sync', 'import']) ids[type] = (await ask(s, `/add/${type}`)).json;
  same((await ask(s, '/add/nobody')).status, 500, 'a job that no function does isn\'t queued');
  ids.nobody = (await ask(s, '/queue/9')).json; // (by an older version of the app)
  await sql(`UPDATE lyn_jobs SET type = 'nobody' WHERE id = ${ids.nobody}`);
  for (const [name, text] of [['cut', '{"n": 9'], ['none', ''], ['two', '{"n": 9}{"n": 9}']]) { ids[name] = (await ask(s, '/queue/9')).json; await sql(`UPDATE lyn_jobs SET payload = '${text}' WHERE id = ${ids[name]}`); }
  ids.blob = (await ask(s, '/queue/9')).json;
  await sql(`UPDATE lyn_jobs SET payload = CAST('{"n": 9}' || char(0) || 'x' AS BLOB) WHERE id = ${ids.blob}`);
  ids.whole = (await ask(s, '/queue/9')).json;
  const worker = await run(['queue:work', dir, '--once']);
  const studio = (await ask(s, '/_lyn/studio/api/queue', { headers: { 'X-Lyn-Studio': '1' } })).json.jobs;
  for (const [name, id] of Object.entries(ids)) {
    const page = await ask(s, `/job/${id}`), row = studio.find(j => String(j.id) === String(id));
    said[name] = page.json.last_error;
    reasons[name] = row?.lastError ?? null;
    check(!/failure|"lease"|hunter2secret/.test(page.text), `${name}: a page gets nothing else about it`, page.text);
  }
  const CUT = "What was queued with this job can't be read: its payload isn't JSON", FAILED = 'The job failed';
  same(said, { sync: FAILED, import: 'Line 7 has no price', nobody: FAILED, cut: FAILED, none: FAILED, two: FAILED, blob: FAILED, whole: '' }, 'pages hear that it failed, and what was written for them');
  same(reasons, { sync: 'no answer from redis://\u2022\u2022\u2022\u2022\u2022\u2022\u2022\u2022@cache.example', import: 'Line 7 has no price', nobody: 'No @Job handler for nobody', cut: CUT, none: CUT, two: CUT, blob: CUT, whole: null }, 'Studio says why');
  same(await lines(), before + 1, 'only the job whose data is whole ran');
  same([worker.out.includes('no answer from redis:'), worker.out.includes('hunter2secret'), worker.out.includes(CUT)], [true, false, true], 'the terminal says why too, without the password', worker.out);
} finally { await s.stop(); }
/* ---------------- a mail server that hangs up in the middle of a mail ---------------- */
const relay = net.createServer(c => { c.on('error', () => {}); c.write('220 a\r\n'); c.on('data', d => { if (/^DATA/m.test(d)) { c.write('354 b\r\n'); setTimeout(() => c.destroy(), 20); c.pause(); } else c.write('250 c\r\n'); }); });
await new Promise(r => relay.listen(0, '127.0.0.1', r));
fs.writeFileSync(path.join(dir, '.env'), `MAIL_DRIVER=smtp\nMAIL_FROM=shop@example.com\nSMTP_HOST=127.0.0.1\nSMTP_PORT=${relay.address().port}\n`);
try {
  const db = path.join(dir, 'database/app.sqlite'), sql = async q => (await run(['-batch', db, '.timeout 5000', q], { bin: 'sqlite3' })).out.trim();
  await sql("DELETE FROM lyn_jobs; INSERT INTO lyn_jobs (type, payload, status, available_at, created_at, updated_at) VALUES ('letter', '{}', 'pending', 0, 0, 0)");
  const worker = await run(['queue:work', dir, '--once']);
  same([worker.code, await sql("SELECT status || attempts || failure FROM lyn_jobs")], [0, 'pending1not sent'], 'is an error of that job, not the end of the worker');
} finally { relay.close(); }
/* ---------------- an app that crashes while it starts ---------------- */
{
  const started = (await run(['serve', app('restart-crash', { 'ui/pages/index.lynroc': view('Index', '', '<p>x</p>', '# @Page("/")'), 'ui/Start.lynroc': 'deeper : I64 -> I64\ndeeper = |n| if n < 0 { 0 } else { 1 + deeper(n + 1) }\n\n# @Init\nstart! : {} => {}\nstart! = |{}| Lyn.log!(deeper(Lyn.str(Env.get!("FROM", "1")).to_i64(1)).to_str())\n' }), '--port', '0'], { timeout: 100000 }));
  check(started.code === 1 && started.out.split('The app crashed while it started').length === 2, 'is tried again, and then said', started.out);
}
done('Restarts and jobs');
