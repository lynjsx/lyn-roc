// The project layout and lyn.json that every Lyn port has: what `lynroc new` writes, every key, and the names of older
// apps, which go on working with one line that says the new name. Also where the cache is, in files and in Redis.
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { ask, app, check, done, freePort, LYNROC, ROOT, run, same, serve, sleep, TMP, view } from './lib.mjs';

const studio = { 'X-Lyn-Studio': '1', 'Content-Type': 'application/json' };
const there = (dir, f) => fs.existsSync(path.join(dir, f));
const notices = text => text.split('\n').filter(l => l.startsWith('[lyn] ') && / is now /.test(l));

/* ---------------- lynroc new ---------------- */
const fresh = path.join(TMP, 'my-tea_shop');
fs.rmSync(fresh, { recursive: true, force: true });
const made = await run(['new', fresh]);
check(made.code === 0, 'lynroc new', made.out);
same(fs.readdirSync(fresh, { recursive: true }).filter(f => fs.statSync(path.join(fresh, f)).isFile()).sort(), [
  '.env', '.gitignore', 'database/migrations/.gitkeep', 'database/migrations/2026_01_01_000001_create_users.sql', 'lyn.json', 'public/style.css',
  'ui/account.lynroc', 'ui/components/tickets.lynroc', 'ui/pages/dashboard.lynroc', 'ui/pages/index.lynroc', 'ui/pages/layout.lynroc', 'ui/pages/login.lynroc', 'ui/pages/notfound.lynroc', 'ui/pages/register.lynroc',
], 'a new app has the standard layout and nothing else');
const written = JSON.parse(fs.readFileSync(path.join(fresh, 'lyn.json'), 'utf8'));
same(written, {
  name: 'My Tea Shop', sources: ['ui'], pages: 'ui/pages', components: 'ui/components', extension: 'lynroc', public: 'public', cache: '.lyn-cache',
  navigation: 'spa', database: 'database/app.sqlite', migrations: 'database/migrations', auth: { table: 'users' }, port: 8080,
}, 'its lyn.json has every standard key (Roc needs no bootstrap file: a function with @Init is one)');
const documented = JSON.parse(fs.readFileSync(path.join(ROOT, 'docs/project-structure.md'), 'utf8').match(/```json\n([^]*?)```/)[1]);
same({ ...documented, name: '' }, { ...written, name: '' }, 'docs/project-structure.md shows the same');
const env = fs.readFileSync(path.join(fresh, '.env'), 'utf8');
check(/^APP_KEY=[0-9a-f]{64}$/m.test(env) && /^APP_NAME="My Tea Shop"$/m.test(env) && /^APP_ENV=development$/m.test(env), 'its .env has a random key, the name and the environment', env.replace(/APP_KEY=.*/, 'APP_KEY=...'));
check((fs.statSync(path.join(fresh, '.env')).mode & 0o077) === 0, 'nobody else on the computer reads .env');
const ignored = fs.readFileSync(path.join(fresh, '.gitignore'), 'utf8').split('\n');
check(['.env', '.lyn-cache/', '/storage/', '/build/', '*.sqlite'].every(l => ignored.includes(l)), 'git leaves secrets, the cache, uploads and the database out', ignored);
const second = path.join(TMP, 'my-tea-shop-2');
fs.rmSync(second, { recursive: true, force: true });
await run(['new', second]);
check(fs.readFileSync(path.join(second, '.env'), 'utf8').match(/APP_KEY=.*/)[0] !== env.match(/APP_KEY=.*/)[0], 'the next app has another key');
const checked = await run(['check', fresh]);
check(checked.code === 0 && !notices(checked.out).length, 'a new app has no mistakes and no old names', checked.out);
let s = await serve(fresh);
const first = await ask(s, '/');
check(first.status === 200 && first.text.includes('My Tea Shop'), 'it runs, with its name', first.text.slice(0, 400));
check((await ask(s, '/style.css')).status === 200, 'public/ is served');
const over = (await ask(s, '/_lyn/studio/api/overview', { headers: studio })).json;
same([over.navigation, over.dbConnected, over.dbDriver], ['spa', true, 'sqlite'], 'links load in the background, and there is a database');
check(there(fresh, 'database/app.sqlite') && there(fresh, '.lyn-cache') && !there(fresh, 'data'), 'the database is in database/, nothing in data/');
same(notices(s.log), [], 'it starts without a word about old names');
await s.stop();

/* ---------------- every key can name another place, relative or absolute ---------------- */
const outside = path.join(TMP, 'outside'), port = await freePort();
fs.rmSync(outside, { recursive: true, force: true });
fs.mkdirSync(outside, { recursive: true });
const own = app('project-own', {
  'web/screens/index.lynroc': view('Index', '', '<p>own</p>'),
  'web/api.lynroc': '# @Route("GET", "/api/answer")\nanswer! : {} => Val\nanswer! = |{}| Db.scalar!("SELECT COUNT(*) FROM a", [])\n',
  'other/not-a-source.lynroc': 'this is no .lynroc file at all <',
  'assets/a.txt': 'asset', 'changes/001_a.sql': 'CREATE TABLE a (x TEXT);\n-- down\nDROP TABLE a;\n',
}, {
  name: 'Own', sources: { web: 'App\\Ui' }, pages: './web/screens', components: 'web/parts', public: 'assets', cache: path.join(outside, 'cache'),
  navigation: 'spa', database: path.join(outside, 'own.sqlite'), migrations: 'changes/', port,
});
const moved = await run(['migrate', own]);
check(moved.code === 0 && moved.out.includes('001_a.sql'), 'migrations: from the folder of lyn.json', moved.out);
const added = await run(['ui:add', 'Card', own]);
check(added.code === 0 && there(own, 'web/parts/Card.lynroc'), 'components: ui:add writes there', added.out);
s = await serve(own);
check((await ask(s, '/')).text.includes('own'), 'pages: another folder');
same((await ask(s, '/api/answer')).json, 0, 'sources: only they are compiled');
check((await ask(s, '/a.txt')).text === 'asset', 'public: another folder');
check(there(outside, 'cache') && !there(own, '.lyn-cache') && there(outside, 'own.sqlite'), 'cache and database: absolute paths');
same((await ask(s, '/_lyn/studio/api/migrations', { headers: studio })).json.migrations.map(m => [m.migration, m.status]), [['001_a.sql', 'ran']], 'Studio reads the same migrations');
same(notices(s.log), [], 'no word about names: they were chosen');
await s.stop();
// port: without --port
const child = spawn(LYNROC, ['serve', own], { cwd: ROOT, stdio: ['ignore', 'pipe', 'pipe'] });
process.on('exit', () => child.kill('SIGKILL'));
let said = '';
child.stdout.on('data', d => { said += d; });
child.stderr.on('data', d => { said += d; });
for (let i = 0; i < 600 && !said.includes('Listening on'); i++) await sleep(50);
check(said.includes(`:${port}`), 'port: serve without --port', said);
const gone = new Promise(r => child.on('close', r));
child.kill('SIGTERM');
await gone;

const none = app('project-no-pages', { 'ui/pages/index.lynroc': view('Index', '', '<p>only by its address</p>', '# @Page("/only")') }, { pages: false, navigation: 'ssr' });
s = await serve(none);
same([(await ask(s, '/only')).status, (await ask(s, '/')).status, (await ask(s, '/index')).status], [200, 404, 404], 'pages: false leaves only @Page');
same((await ask(s, '/_lyn/studio/api/overview', { headers: studio })).json.navigation, 'mpa', 'navigation: "ssr" is another name for "mpa"');
await s.stop();
const strange = await run(['check', app('project-navigation', { 'ui/pages/index.lynroc': view('Index', '', '<p>x</p>') }, { navigation: 'sap' })]);
check(strange.code === 1 && /lyn\.json:1: "navigation" has to be "spa" or "mpa"/.test(strange.out), 'navigation: a misspelled one is named', strange.out);
const wrong = app('project-wrong-types', { 'ui/pages/index.lynroc': view('Index', '', '<p>still here</p>') },
  { name: 5, pages: 7, components: [], public: {}, cache: null, navigation: [], migrations: false, port: 'x', auth: 'users', admin: [1], database: 'database/app.sqlite' });
s = await serve(wrong);
check((await ask(s, '/')).text.includes('still here') && there(wrong, 'database/app.sqlite') && (await ask(s, '/_lyn/admin')).status === 200, 'keys with a value of the wrong kind: the default, and the other keys count');
await s.stop();

/* ---------------- an app from before ---------------- */
const PAGE = view('Index', '', '<p>old</p>');
const API = row => `# @Route("GET", "/api/kept")
kept! : {} => Val
kept! = |{}| {
    seen = Cache.get!("seen")
    Cache.set!("seen", Lyn.int(Lyn.as_int(seen, 0) + 1), 600)
    _ = Storage.put!("new.txt", "new")
    _ = Mail.send!("a@example.com", "Hi", "text")
    Lyn.obj([("note", Storage.get!("note.txt")), ("seen", seen)${row ? ', ("row", Db.one!("SELECT x FROM old", []))' : ''}])
}
`;
const old = app('project-old', {
  'ui/pages/index.lynroc': PAGE, 'ui/Api.lynroc': API(true), 'migrations/001_old.sql': "CREATE TABLE old (x TEXT);\nINSERT INTO old VALUES ('kept');\n-- down\nDROP TABLE old;\n",
  'data/storage/note.txt': 'a note', '.env': 'CACHE_DRIVER=file\n',
}, { database: 'data/old.sqlite' });
const oldRun = await run(['migrate', old]);
check(oldRun.code === 0 && oldRun.out.includes('001_old.sql'), 'an app from before: its migrations run', oldRun.out);
for (let round = 1; round < 3; round++) {
  s = await serve(old);
  // The cache has no old folder yet, so it begins in the new place
  same((await ask(s, '/api/kept')).json, { note: 'a note', seen: round === 1 ? null : 1, row: { x: 'kept' } }, `an app from before works (start ${round})`);
  same(notices(s.log), [
    '[lyn] migrations/ is now database/migrations/: move the folder, or say "migrations": "migrations" in lyn.json',
    '[lyn] data/ is now storage/ (uploaded files) and .lyn-cache/ (cache, mail.log): move what is in it; data/ is used while it is there',
  ], `it says each new name once (start ${round})`);
  await s.stop();
}
check(there(old, 'data/storage/new.txt') && !there(old, 'storage'), 'uploaded files stay together in data/storage');
check(there(old, '.lyn-cache/data') && there(old, '.lyn-cache/mail.log'), 'the cache and the mail log are in .lyn-cache', fs.readdirSync(path.join(old, '.lyn-cache')));
check(there(old, 'data/old.sqlite') && !there(old, 'database'), 'the database stays where lyn.json says');

const all = app('project-old-all', { 'ui/pages/index.lynroc': PAGE, 'ui/Api.lynroc': API(false), 'data/cache/.keep': '', 'data/mail.log': 'before\n', '.env': 'CACHE_DRIVER=file\n' }, { db: 'data/all.sqlite' });
s = await serve(all);
await ask(s, '/api/kept');
same((await ask(s, '/api/kept')).json?.seen, 1, 'data/cache is used while it is there');
same(notices(s.log).map(l => l.slice(6, 30)), ['lyn.json: "db" is now "d', 'data/ is now storage/ (u'], '"db" in lyn.json, and data/, once each');
await s.stop();
check(fs.readFileSync(path.join(all, 'data/mail.log'), 'utf8').startsWith('before\n') && fs.readFileSync(path.join(all, 'data/mail.log'), 'utf8').includes('a@example.com') && !there(all, '.lyn-cache/mail.log'), 'and data/mail.log is written further');
check(there(all, 'data/all.sqlite') && there(all, 'storage/new.txt'), 'the database of "db"; what has no old folder is in the new one');
const kept = await run(['migrate', app('project-old-kept', { 'ui/pages/index.lynroc': PAGE, 'migrations/001_a.sql': 'CREATE TABLE a (x TEXT);\n' }, { migrations: 'migrations', database: 'database/app.sqlite' })]);
check(kept.code === 0 && kept.out.includes('001_a.sql') && !notices(kept.out).length, 'who names the old places in lyn.json keeps them, without a word', kept.out);
const newer = await run(['migrate', app('project-both', { 'ui/pages/index.lynroc': PAGE, 'migrations/001_old.sql': 'SELECT 1;\n', 'database/migrations/001_new.sql': 'CREATE TABLE a (x TEXT);\n' }, { database: 'database/app.sqlite' })]);
check(newer.out.includes('001_new.sql') && !newer.out.includes('001_old.sql') && !notices(newer.out).length, 'with both, the new folder counts', newer.out);

/* ---------------- a .env that is there and can't be read: the app would start in development, with other settings ---------------- */
const closedEnv = app('project-env', { 'ui/pages/index.lynroc': PAGE });
fs.mkdirSync(path.join(closedEnv, '.env'));
for (const [what, args] of [['serve', ['serve', closedEnv, '--port', String(port)]], ['migrate', ['migrate', closedEnv]]]) {
  const r = await run(args, { timeout: 60000 });
  same([r.code !== 0, r.out.includes(".env is there and can't be read"), r.out.includes('Listening on')], [true, true, false], `${what} says so and stops: ${r.out}`);
}
// "database" that is an address or a folder: said, and nothing made of that name
for (const [what, database, says] of [['an address', 'file:data/x.sqlite', 'not an address'], ['another', 'sqlite:///x/y.sqlite', 'not an address'], ['a folder', 'public', 'it is a folder']]) {
  const dir = app('project-db', { 'ui/pages/index.lynroc': PAGE, 'public/a.txt': 'a' }, { database });
  const before = fs.readdirSync(dir).filter(f => f !== '.lyn-cache').sort(), r = await run(['migrate', dir]);
  same([r.code !== 0, r.out.includes(says), fs.readdirSync(dir).filter(f => f !== '.lyn-cache').sort()], [true, true, before], `"database" is ${what}: ${r.out}`);
}
// a migration that can't run names its file, and nothing of that run stays
const failing = app('project-migration', { 'ui/pages/index.lynroc': PAGE, 'database/migrations/001_ok.sql': 'CREATE TABLE a (x TEXT);\n', 'database/migrations/002_bad.sql': 'CREATE TABEL b (x TEXT);\n', 'database/migrations/003_after.sql': 'CREATE TABLE c (x TEXT);\n' }, { database: 'database/app.sqlite' });
const fails = await run(['migrate', failing]);
same([fails.code !== 0, /002_bad\.sql[^\n]*(syntax error|TABEL)/.test(fails.out), (await run(['-batch', path.join(failing, 'database/app.sqlite'), "SELECT group_concat(name) FROM sqlite_master WHERE name IN ('a','b','c')"], { bin: 'sqlite3' })).out.trim()], [true, true, ''], `a migration that can't run names its file, and nothing was changed: ${fails.out}`);

/* ---------------- the cache in Redis: a small one of our own, which also holds what other programs keep there ---------------- */
const store = new Map([['session:of-another-program', 'x'], ['lyn:cachet', 'x']]), log = [], asked = [];
const bulk = t => t === null ? '$-1\r\n' : `$${Buffer.byteLength(t)}\r\n${t}\r\n`;
const redis = net.createServer(c => {
  let buf = '';
  c.on('error', () => {});
  c.on('data', d => {
    buf += d.toString('latin1');
    for (;;) {
      const m = buf.match(/^\*(\d+)\r\n/);
      if (!m) return;
      let at = m[0].length;
      const args = [];
      for (let i = 0; i < Number(m[1]); i++) {
        const l = buf.slice(at).match(/^\$(\d+)\r\n/);
        if (!l || buf.length < at + l[0].length + Number(l[1]) + 2) return;
        at += l[0].length;
        args.push(buf.slice(at, at + Number(l[1])));
        at += Number(l[1]) + 2;
      }
      buf = buf.slice(at);
      const cmd = args[0].toUpperCase();
      log.push(args);
      if (cmd === 'SET' || cmd === 'SETEX') { store.set(args[1], cmd === 'SET' ? args[2] : args[3]); c.write('+OK\r\n'); }
      else if (cmd === 'GET') c.write(bulk(store.get(args[1]) ?? null));
      else if (cmd === 'DEL' || cmd === 'UNLINK') c.write(`:${args.slice(1).filter(k => store.delete(k)).length}\r\n`);
      else if (cmd === 'SCAN') { // in two parts, as a large one answers, and all keys: a server between that doesn't know MATCH
        asked.push(args[3]);
        const keys = [...store.keys()], half = Math.ceil(keys.length / 2);
        const part = args[1] === '0' ? keys.slice(0, half) : keys.slice(half);
        c.write(`*2\r\n${bulk(args[1] === '0' ? '7' : '0')}*${part.length}\r\n${part.map(bulk).join('')}`);
      } else if (cmd === 'TTL' || cmd === 'PTTL') c.write(`:${store.has(args[1]) ? cmd === 'TTL' ? 600 : 600000 : -2}\r\n`);
      else if (cmd === 'STRLEN') c.write(`:${(store.get(args[1]) ?? '').length}\r\n`);
      else c.write('-ERR unknown command\r\n');
    }
  });
});
await new Promise(r => redis.listen(0, '127.0.0.1', r));
const cached = app('project-redis', {
  'ui/pages/index.lynroc': PAGE,
  'ui/Api.lynroc': `# @Route("GET", "/api/set/{k}")
set_it! : {} => Val
set_it! = |{}| {
    Cache.set!(Http.param!("k"), Lyn.str("value"), 600)
    Cache.get!(Http.param!("k"))
}
`,
  '.env': `CACHE_DRIVER=redis\nREDIS_HOST=127.0.0.1\nREDIS_PORT=${redis.address().port}\n`,
});
s = await serve(cached);
for (const k of ['one', 'two', 'three']) same((await ask(s, `/api/set/${k}`)).json, 'value', `Redis keeps ${k}`);
check(['one', 'two', 'three'].every(k => store.has(`lyn:cache:${k}`)) && store.size === 5, 'under names that begin with lyn:cache:', [...store.keys()]);
let list = (await ask(s, '/_lyn/studio/api/cache', { headers: studio })).json;
same([list.store.toLowerCase().includes('redis'), list.listed, list.entries.map(e => e.key).sort(), list.error], [true, true, ['one', 'three', 'two'], null], "Studio lists Lyn's keys, and nobody else's");
check(list.entries.every(e => e.expiresAt > list.now && e.bytes > 0) && !JSON.stringify(list).includes('value'), 'with their size and end, never what is in them', list);
same((await ask(s, '/_lyn/studio/api/cache/forget', { method: 'POST', headers: studio, body: '{"key":"one"}' })).json, { ok: true }, 'Studio takes one out');
check(!store.has('lyn:cache:one') && store.has('lyn:cache:two'), 'and only that one');
same((await ask(s, '/_lyn/studio/api/cache/flush', { method: 'POST', headers: studio, body: '{}' })).json, { ok: true }, 'Studio empties the cache');
same([...store.keys()].sort(), ['lyn:cachet', 'session:of-another-program'], 'and leaves what others keep in the same Redis');
same([...new Set(asked)], ['lyn:cache:*'], 'Redis is asked for those only');
same((await ask(s, '/_lyn/studio/api/cache/forget', { method: 'POST', headers: studio, body: '{"key":"one"}' })).json, { ok: false }, 'a key that is gone');
check(!log.some(a => /^(FLUSH|KEYS)/i.test(a[0])), 'without FLUSHDB or KEYS', log.map(a => a[0]));
await new Promise(r => { redis.close(r); redis.closeAllConnections?.(); });
list = (await ask(s, '/_lyn/studio/api/cache', { headers: studio })).json;
check(list.entries.length === 0 && typeof list.error === 'string' && list.error, 'when Redis is away, Studio says so', list);
for (const [action, body] of [['flush', '{}'], ['forget', '{"key":"two"}']]) {
  const r = await ask(s, `/_lyn/studio/api/cache/${action}`, { method: 'POST', headers: studio, body });
  same([r.status, /Redis doesn't answer/.test(r.json?.error)], [500, true], `and that nothing was changed: ${action}`);
}
await s.stop();

/* ---------------- mail through a relay ---------------- */
const mails = [];
const relay = net.createServer(c => {
  let buf = '', data = false;
  c.on('error', () => {});
  c.write('220-relay\r\n220 ready\r\n');
  c.on('data', d => {
    buf += d;
    for (;;) {
      const end = data ? '\r\n.\r\n' : '\r\n', at = buf.indexOf(end);
      if (at < 0) return;
      const line = buf.slice(0, at);
      buf = buf.slice(at + end.length);
      mails.push(line);
      if (data) { data = false; c.write('250 taken\r\n'); }
      else if (/^RCPT TO:<nobody@/.test(line)) c.write('550 no such person\r\n');
      else if (line === 'DATA') { data = true; c.write('354 go on\r\n'); }
      else c.write(/^EHLO/.test(line) ? '250-hello\r\n250 SIZE 1000000\r\n' : '250 ok\r\n');
    }
  });
});
await new Promise(r => relay.listen(0, '127.0.0.1', r));
const mixed = app('project-mail', {
  'ui/pages/index.lynroc': PAGE,
  'ui/Api.lynroc': '# @Route("GET", "/api/mail/{to}")\nmail_it! : {} => Val\nmail_it! = |{}| Lyn.bool(Mail.send!(Http.param!("to"), "Tea", "Hello\\n.\\nBye"))\n',
  '.env': `MAIL_DRIVER=smtp\nMAIL_FROM=Shop <shop@example.com>\nSMTP_HOST=127.0.0.1\nSMTP_PORT=${relay.address().port}\n`,
});
s = await serve(mixed);
same([(await ask(s, '/api/mail/ann@example.com')).json, (await ask(s, '/api/mail/nobody@example.com')).json, (await ask(s, '/api/mail/no-address')).json], [true, false, false], 'mail goes to the relay, which may refuse it');
check(mails.some(m => m.includes('Subject: Tea') && m.includes('\r\n..\r\n')), 'a line with one dot is sent as two', mails);
await s.stop();
await new Promise(r => relay.close(r));
done('Project layout');
