// A running app while something goes wrong around it: its database is moved away, replaced or damaged, requests are cut off,
// roles change elsewhere, statements don't end.
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { LYNROC, app, ask, check, done, rpc, run, same, serve, sleep, view } from './lib.mjs';

const dir = app('troubles', {
  'ui/Start.lynroc': `# @Init
start! : {} => {}
start! = |{}| {
    _ = Db.try_exec!("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT, role TEXT, password_hash TEXT)", [])
    _ = Db.try_exec!("INSERT OR IGNORE INTO users VALUES (1, 'Ada', 'member', 'x')", [])
    _ = Db.try_exec!("CREATE TABLE IF NOT EXISTS effects (what TEXT)", [])
    Auth.grant!("editor", ["notes.write"])
    Live.allow!("news", "public")
}
`,
  'ui/pages/index.lynroc': view('Index', '', '<p>no database here</p>'),
  'ui/pages/rows.lynroc': view('Rows', '', '<p>{Db.scalar!("SELECT COUNT(*) FROM effects", [])} rows</p>'),
  'ui/Api.lynroc': `# @Rpc
# @Public
enter! : {} => {}
enter! = |{}| Auth.login!(Db.one!("SELECT * FROM users WHERE id = 1", []))

# @Route("GET", "/me")
me! : {} => Val
me! = |{}| Lyn.obj([("name", Lyn.get(Auth.user!({}), "name")), ("role", Lyn.get(Auth.user!({}), "role")), ("writes", Lyn.bool(Auth.is_allowed!("notes.write")))])

# @Route("POST", "/pay")
pay! : {} => I64
pay! = |{}| match Db.try_exec!("INSERT INTO effects VALUES (?)", [Lyn.str(Lyn.get_str(Http.body!({}), "amount", "none"))]) {
    Ok(n) => n
    Err(_) => -1
}

# @Route("GET", "/later")
later! : {} => I64
later! = |{}| Queue.push!("note", Lyn.str(Http.query!("what")))

# @Job("note")
note! : Val => I64
note! = |payload| Db.exec!("INSERT INTO effects VALUES (?)", [payload])

# @Route("GET", "/tell")
tell! : {} => {}
tell! = |{}| Live.publish!("news", Lyn.int(Lyn.as_int(Lyn.str(Http.query!("n")), 0)))
`,
}, { auth: { table: 'users' }, database: 'database/app.sqlite' });
const file = path.join(dir, 'database/app.sqlite');
const sql = async (q, at = file) => (await run(['-batch', at, '.timeout 5000', q], { bin: 'sqlite3' })).out.trim();
const effects = at => sql('SELECT group_concat(what) FROM (SELECT what FROM effects ORDER BY what)', at);
const until = async (what, f) => { let r; for (let i = 0; i < 400; i++) { r = await f().catch(() => null); if (r) break; await sleep(50); } check(r, what); return r; };
const raw = (s, parts, every = 5) => new Promise(r => {
  const c = net.connect(s.port, '127.0.0.1');
  let out = '';
  c.setTimeout(15000, () => c.destroy());
  c.on('connect', async () => { for (const p of parts) { c.write(p); await sleep(every); } c.end(); });
  c.on('data', d => out += d.toString('latin1'));
  c.on('error', () => {});
  c.on('close', () => r(out));
});

let s = await serve(dir);
try {
  /* ---- requests that are cut off never reach a function ---- */
  const FORM = 'POST /pay HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/x-www-form-urlencoded\r\n';
  await raw(s, [FORM + 'Content-Length: 10\r\n\r\namount=1']);
  await raw(s, [FORM + 'Transfer-Encoding: chunked\r\n\r\n8\r\namount=1\r\n']);
  await raw(s, [FORM + 'Transfer-Encoding: chunked\r\n\r\na\r\namount=1']);
  await raw(s, [FORM + 'Transfer-Encoding: chunked\r\n\r\n8\r\namount=1\r\n0\r\n']);
  same(await effects(), '', 'a body that ends before its length, or before its last chunk, is no request');
  const whole = await raw(s, (FORM + 'Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n8\r\namount=1\r\n2;x=y\r\n00\r\n0\r\nMore: of it\r\n\r\n').match(/[^]/g), 1);
  same([/^HTTP\/1\.1 200/.test(whole), await effects()], [true, '100'], 'one in chunks, sent byte by byte, is read as what it says');
  await sql('DELETE FROM effects');

  /* ---- what another program changes counts at the next request ---- */
  const ada = (await rpc(s, 'Api.enter')).cookie, me = async () => (await ask(s, '/me', { headers: { Cookie: ada } })).json;
  same(await me(), { name: 'Ada', role: 'member', writes: false }, 'signed in');
  await sql("INSERT INTO lyn_user_roles VALUES ('1', 'editor'); UPDATE users SET role = 'lead'");
  same(await me(), { name: 'Ada', role: 'lead', writes: true }, 'a role given elsewhere');
  await sql("DELETE FROM lyn_user_roles");
  same((await me()).writes, false, 'and taken away');

  /* ---- statements without an end in Studio's SQL Runner ---- */
  const query = async body => (await ask(s, '/_lyn/studio/api/db/query', { method: 'POST', headers: { 'X-Lyn-Studio': '1', 'Content-Type': 'application/json' }, body: JSON.stringify(body) }));
  const began = Date.now(), ENDLESS = 'WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n)';
  const never = await query({ sql: `INSERT INTO effects SELECT 'kept'; ${ENDLESS} INSERT INTO effects SELECT 'x' FROM n WHERE i < 0`, allowWrite: true });
  same([never.status >= 400, /more than 10 seconds/.test(never.text), Date.now() - began < 20000, await effects()], [true, true, true, 'kept'], 'one that writes is stopped, too', never.text);
  await sql('DELETE FROM effects');

  /* ---- live events: a stream that was broken off goes on where it was ---- */
  for (let n = 1; n <= 3; n++) await ask(s, `/tell?n=${n}`);
  const all = (await ask(s, '/_lyn/live?channels=news&since=1')).json.events;
  const stream = await fetch(`http://127.0.0.1:${s.port}/_lyn/live?channels=news&stream=1&since=1`, { headers: { 'Last-Event-ID': String(all.at(-2).cursor) } }), reader = stream.body.getReader();
  let text = '';
  while (!/data:.*3/.test(text)) { const { value, done: end } = await reader.read(); if (end) break; text += Buffer.from(value).toString(); }
  await reader.cancel();
  same([...text.matchAll(/"payload":(\d+)/g)].map(m => m[1]), ['3'], 'Last-Event-ID counts, not only the address');
} finally { await s.stop(); }

/* ---------------- the database file is gone, back, and another one ---------------- */
s = await serve(dir);
const worker = spawn(LYNROC, ['queue:work', dir], { stdio: ['ignore', 'pipe', 'pipe'] });
let said = '';
worker.stdout.on('data', d => said += d); worker.stderr.on('data', d => said += d);
try {
  const ada = (await rpc(s, 'Api.enter')).cookie, as = url => ask(s, url, { headers: { Cookie: ada } });
  await ask(s, '/later?what=before');
  await until('a job runs', async () => (await effects()) === 'before');
  await sql('VACUUM INTO ' + `'${file}.copy'`);
  await sql("INSERT INTO effects VALUES ('only in the old one')");

  fs.renameSync(file, file + '.moved');
  await sleep(1200);
  same([(await ask(s, '/')).status, (await as('/')).status, (await ask(s, '/')).text.includes('no database here')], [200, 200, true], 'without the file, pages that need no database are there, for who is signed in as well');
  const pay = { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{"amount":"lost"}' };
  same([(await ask(s, '/pay', pay)).json, fs.existsSync(file)], [-1, false], 'nothing is written where nobody finds it, and no empty file is made');
  same((await ask(s, '/_lyn/admin/api/schema', { headers: { 'X-Lyn-Admin': '1' } })).status, 503, 'the console is closed');
  const studio = await ask(s, '/_lyn/studio/api/db/tables', { headers: { 'X-Lyn-Studio': '1' } });
  same([studio.status, /The database file is gone/.test(studio.json.error)], [500, true], 'Studio says why', studio.text);
  same([s.log.split('is gone').length - 1 >= 1, s.log.split('app.sqlite is gone').length - 1], [true, 1], 'the terminal too, once', s.log);
  fs.renameSync(file + '.moved', file);
  same([(await as('/me')).json.name, (await ask(s, '/pay', { ...pay, body: '{"amount":"back"}' })).json], ['Ada', 1], 'the same file is back: it goes on, who was signed in is');
  await ask(s, '/later?what=after');
  await until('the worker goes on, too', async () => (await effects()) === 'after,back,before,only in the old one');

  const pid = s.log;
  fs.renameSync(file, file + '.old');
  fs.renameSync(file + '.copy', file);
  await until('with a copy in its place the server starts again', async () => s.log.length > pid.length && /starting again/i.test(s.log) && (await ask(s, '/rows')).text.includes('1 rows'));
  same((await ask(s, '/pay', { ...pay, body: '{"amount":"new"}' })).json, 1, 'it writes');
  await ask(s, '/later?what=job');
  await until('into the new file, and so does the worker', async () => (await effects()) === 'before,job,new');
  same([await sql('PRAGMA integrity_check'), (await as('/me')).json.name], ['ok', 'Ada'], 'which is whole, with the session it has');
  same(await effects(file + '.old'), 'after,back,before,only in the old one', 'the old file has all that was written before it was moved');

  /* the same while another program still reads the old one, so that its last changes stay in the -wal beside it */
  await sql('VACUUM INTO ' + `'${file}.copy2'`);
  const reader = spawn('sqlite3', ['-batch', file], { stdio: ['pipe', 'pipe', 'ignore'] });
  reader.stdin.write('BEGIN;\nSELECT COUNT(*) FROM effects;\n');
  await new Promise(r => reader.stdout.once('data', r));
  same((await ask(s, '/pay', { ...pay, body: '{"amount":"in the old wal"}' })).json, 1, 'a change that stays in the -wal');
  const before2 = s.log.length;
  fs.renameSync(file + '.copy2', file);
  await until('the server starts again', async () => /starting again/i.test(s.log.slice(before2)) && (await ask(s, '/rows')).text.includes('3 rows'));
  same([(await ask(s, '/pay', { ...pay, body: '{"amount":"last"}' })).json, await effects(), await sql('PRAGMA integrity_check')], [1, 'before,job,last,new', 'ok'], 'what was left beside the old file never gets into the new one');
  reader.stdin.end('COMMIT;\n');
  await sql("DELETE FROM effects WHERE what = 'last'");

  /* damaged while it is open: errors, no crash */
  const good = fs.readFileSync(file);
  await sql('PRAGMA wal_checkpoint(TRUNCATE)');
  const healthy = fs.readFileSync(file), bad = Buffer.from(healthy);
  bad.fill(0xff, 0, 100);
  fs.writeFileSync(file + '.bad', bad);
  fs.renameSync(file + '.bad', file);
  await sleep(1500);
  const broken = await ask(s, '/rows').catch(e => ({ status: e.code }));
  fs.writeFileSync(file + '.good', healthy);
  fs.renameSync(file + '.good', file);
  await until('after a damaged one, a whole one works again', async () => (await ask(s, '/rows')).text.includes('3 rows'));
  check(good.length > 0 && !/signal|Segmentation|Abort|Trap/.test(s.log), 'no crash on the way', [broken.status, s.log]);

  /* a worker beside no server: the job is only in the file that was put there */
  await s.stop();
  await sql('VACUUM INTO ' + `'${file}.copy3'`);
  await sql("INSERT INTO lyn_jobs (type, payload, priority, owner_id, max_attempts, available_at, created_at, updated_at) VALUES ('note', '\"alone\"', 0, '', 1, 0, 0, 0)", file + '.copy3');
  fs.renameSync(file + '.copy3', file);
  await until('queue:work alone starts again with another file, too', async () => (await effects()) === 'alone,before,job,new');
} finally { worker.kill('SIGTERM'); await s.stop(); }
await until('queue:work ends when it is asked', async () => worker.exitCode !== null);
check(/\d+ jobs? done/.test(said) && !/signal|not authorized/.test(said + s.log), 'and says how many it did', said);

/* ---------------- a worker that was killed leaves its last changes in the -wal, and then a copy is put back ---------------- */
const killed = spawn(LYNROC, ['queue:work', dir], { stdio: 'ignore' });
const add = what => sql(`INSERT INTO lyn_jobs (type, payload, priority, owner_id, max_attempts, available_at, created_at, updated_at) VALUES ('note', '"${what}"', 0, '', 1, 0, 0, 0)`);
try {
  await add('kept');
  await until('a worker works', async () => (await effects()).includes('kept'));
  await sql(`.backup '${file}.copy4'`);
  await add('later than the copy');
  await until('and goes on', async () => (await effects()).includes('later'));
} finally { killed.kill('SIGKILL'); await new Promise(r => killed.exitCode === null && killed.signalCode === null ? killed.once('exit', r) : r()); }
check(fs.statSync(file + '-wal').size > 0, 'its last changes are in the -wal');
fs.renameSync(file + '.copy4', file);
s = await serve(dir);
try {
  const rows = (await effects()).split(',');
  same([rows.includes('kept'), rows.includes('later than the copy'), await sql('PRAGMA integrity_check')], [true, false, 'ok'], 'the copy is what it was, not mixed with them');
  same([(await ask(s, '/pay', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{"amount":"after it"}' })).json, (await effects()).includes('after it')], [1, true], 'and can be written');
  check(fs.statSync(file + '-wal.old').size > 0 && /The last changes of the database that was at .*app\.sqlite-wal\.old/.test(s.log), 'they are kept beside it, and the server says where', s.log);
} finally { await s.stop(); }
done('Troubles');
