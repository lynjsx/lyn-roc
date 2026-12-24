// In production a request does what its answer needs and nothing else: a page, an interactive page, an endpoint and a server
// function that use no database, session, queue or permission ask for none, and look at no file.
import fs from 'node:fs';
import path from 'node:path';
import { ROOT, TMP, app, ask, check, done, rpc, run, same, serve, sleep, view } from './lib.mjs';

const mac = process.platform === 'darwin', lib = path.join(TMP, mac ? 'count.dylib' : 'count.so'), log = path.join(TMP, 'calls.txt');
fs.rmSync(log, { force: true });
const built = await run([mac ? '-dynamiclib' : '-shared', '-fPIC', '-O1', '-w', '-o', lib, path.join(ROOT, 'tests/count_calls.c'), '-lsqlite3', ...(mac ? [] : ['-ldl'])], { bin: process.env.CC || 'cc' });
same([built.code, built.out], [0, ''], 'the counter compiles');
const files = {
  'database/migrations/001_notes.sql': "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, role TEXT);\nINSERT INTO users VALUES (1, 'Ada', 'admin');\n-- down\nDROP TABLE users;\n",
  'public/a.txt': 'asset',
  'ui/pages/layout.lynroc': '# @Layout\nLayout! : Val => Html\nLayout! = |props| <main>{props.get("children")}</main>\n',
  'ui/pages/index.lynroc': view('Index', '', '<p>plain</p>'),
  'ui/pages/click.lynroc': `# @Rpc
# @Public
double! : I64 => I64
double! = |n| n * 2

${view('Click', 'n = State.use!("n", 1)', '<button onClick={|| { $n = double!(n) }}>{n}</button>')}`,
  'ui/pages/people.lynroc': view('People', '', '<p>{Db.scalar!("SELECT COUNT(*) FROM users", [])}</p>'),
  'ui/pages/may.lynroc': view('May', '', '<p>{if Auth.is_allowed!("x.y") { "yes" } else { "no" }}</p>'),
  'ui/Api.lynroc': `# @Route("GET", "/api/hello")
hello! : {} => Val
hello! = |{}| Lyn.obj([("hello", Lyn.str("world"))])

# @Route("POST", "/api/in")
enter! : {} => {}
enter! = |{}| Auth.login!(Db.one!("SELECT * FROM users", []))

# @Init
start! : {} => {}
start! = |{}| {
    Auth.grant!("staff", ["x.y"])
    Live.allow!("news", "public")
}
`,
};
const dir = app('no-waste', files, { database: 'database/app.sqlite', auth: { table: 'users' } });
const env = { APP_ENV: 'production', APP_KEY: 'k'.repeat(40), LYN_JOBS: 'off' };
same((await run(['migrate', dir], { env })).code, 0, 'migrated');
const s = await serve(dir, { env: { ...env, COUNT_CALLS: log, [mac ? 'DYLD_INSERT_LIBRARIES' : 'LD_PRELOAD']: lib } });
const WATCH = /^file .*\/database\/app\.sqlite$/;
/** What the server did while f ran */
// (once in a while the server looks whether the database file is still the one it has open)
const during = async f => { await sleep(120); const at = fs.statSync(log).size, r = await f(); await sleep(120); return [r, fs.readFileSync(log).subarray(at).toString().trim().split('\n').filter(l => l && !WATCH.test(l))]; };
try {
  const quiet = async (what, f, needs = []) => { await f(); const [r, did] = await during(f); same(did.filter(l => !needs.some(n => n.test(l))), [], what); return r; };
  check(fs.readFileSync(log, 'utf8').includes('query '), 'the counter counts', fs.readFileSync(log, 'utf8').slice(0, 300));
  const idle = (await during(() => sleep(300)))[1];
  same(idle, [], 'nothing happens while nobody asks');
  let r = await quiet('a plain page', () => ask(s, '/'));
  same([r.status, r.text.includes('plain'), r.headers['set-cookie'] ?? null], [200, true, null], 'which is there, and starts no session');
  r = await quiet('an interactive page', () => ask(s, '/click'));
  same(r.headers['set-cookie'] ?? null, null, 'without a session');
  r = await quiet('an endpoint', () => ask(s, '/api/hello'));
  same([r.json, r.headers['set-cookie'] ?? null], [{ hello: 'world' }, null], 'with its answer');
  r = await quiet('a server function', () => rpc(s, 'Click.double', [4]));
  same([r.json, r.headers['set-cookie'] ?? null], [{ ok: true, result: 8 }, null], 'with its result');
  r = await quiet('a page that isn\'t there', () => ask(s, '/nowhere'), [/^file \/.*/]);
  same(r.status, 404, 'is a 404');
  r = await quiet('a question about a guest\'s permission', () => ask(s, '/may'));
  same(r.text.includes('no'), true, 'who has none');
  await quiet('a page of rows asks for them, once', () => ask(s, '/people'), [/^query SELECT COUNT\(\*\) FROM users/, /^file .*app\.sqlite(-wal)?$/]);
  same((await during(() => ask(s, '/people')))[1].filter(l => l.startsWith('query')), ['query SELECT COUNT(*) FROM users'], 'one query');
  const { cookie } = await ask(s, '/api/in', { method: 'POST', headers: { Origin: s.base } });
  check(cookie, 'signed in');
  const [, did] = await during(() => ask(s, '/', { cookie }));
  same(did.filter(l => /^query/.test(l) && !/lyn_sessions|FROM "?users/i.test(l)), [], `for who is signed in: nothing but the session and the account: ${did.join('\n')}`);
} finally { await s.stop(); }
done('No unneeded work');
