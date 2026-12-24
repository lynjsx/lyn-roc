// What a function of the server can use, asked through a real server: database, sign-in, sessions, cache, jobs, mail, files,
// signed texts, live channels, dates, requests and answers.
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';
import { app, ask, check, done, open, raw, rpc as call, run, same, serve, sleep, view } from './lib.mjs';

/** A function for everybody: its type, its parameters, its body */
const fn = (name, type, params, body, above = '# @Rpc\n# @Public') => `${above}\n${name}! : ${type}\n${name}! = |${params}| {\n    ${body}\n}\n\n`;
const files = {
  'ui/A.lynroc': [
    // database
    fn('add', 'Str, Bool => I64', 'name, undo', `match Db.transaction!(|{}| {
        _ = Db.exec!("INSERT INTO t (name) VALUES (?)", [Lyn.str(name)])
        if undo { Err(No) } else { Ok({}) }
    }) {
        Ok(_) => {}
        Err(No) => {}
    }
    Db.one!("SELECT COUNT(*) AS n FROM t", []).get("n").to_i64(-1)`),
    fn('back', '{} => I64', '{}', `Db.begin_tx!({})
    _ = Db.exec!("DELETE FROM t", [])
    Db.rollback_tx!({})
    Db.one!("SELECT COUNT(*) AS n FROM t", []).get("n").to_i64(-1)`),
    fn('forgotten', '{} => {}', '{}', 'Db.begin_tx!({})\n    _ = Db.exec!("INSERT INTO t (name) VALUES (\'lost\')", [])\n    {}'),
    fn('nested', '{} => {}', '{}', 'Db.begin_tx!({})\n    Db.begin_tx!({})'),
    fn('find', 'Val => Val', 'what', 'Db.query!("SELECT name FROM t WHERE name = ? ORDER BY id", [what])'),
    fn('kinds', '{} => Val', '{}', `_ = Db.exec!("INSERT INTO k (i, f, s, n, b) VALUES (?, ?, ?, ?, ?)", [Lyn.int(9007199254740991), Lyn.num(0.1), Lyn.str("é\\u(0)x"), Lyn.null_val, Lyn.bool(True)])
    Db.one!("SELECT i, f, length(s) AS s, n, b, typeof(b) AS t FROM k", [])`),
    fn('tooMany', '{} => Val', '{}', 'Db.query!("SELECT ?", [Lyn.int(1), Lyn.int(2)])'),
    fn('two', '{} => Val', '{}', 'Db.query!("SELECT 1; DROP TABLE t", [])'),
    // accounts
    fn('register', 'Str, Str => I64', 'name, password', 'Db.insert!("INSERT INTO users (name, role, password_hash) VALUES (?, \'member\', ?)", [Lyn.str(name), Lyn.str(Auth.hash_password!(password))])'),
    fn('signIn', 'Str, Str => Bool', 'name, password', `u = Db.one!("SELECT * FROM users WHERE name = ?", [Lyn.str(name)])
    if Auth.verify_password!(password, u.get("password_hash")) {
        Auth.login!(u)
        True
    } else {
        False
    }`),
    fn('endAll', 'I64 => {}', 'id', 'Auth.end_sessions!(Lyn.int(id))'),
    fn('may', 'Str => Val', 'what', 'Val.from([Auth.is_allowed!(what)])'),
    fn('must', 'Str => Str', 'what', 'Auth.require_perm!(what)\n    "yes"'),
    fn('keep', 'Str, Val => Val', 'key, v', 'old = Auth.session_get!(key)\n    if v.is_null() { Auth.session_del!(key) } else { Auth.session_set!(key, v) }\n    old'),
    fn('sign', 'Val, I64 => Str', 'claims, seconds', 'Auth.jwt_sign!(claims, seconds)'),
    fn('verify', 'Str => Val', 'token', 'Auth.jwt_verify!(token)'),
    // the rest
    fn('cache', 'Str, Val, I64 => Val', 'key, v, seconds', 'old = Cache.get!(key)\n    if v.is_null() { Cache.del!(key) } else { Cache.set!(key, v, seconds) }\n    old'),
    fn('work', 'Val => I64', 'what', 'Queue.push!("work", what)'),
    fn('noJob', '{} => I64', '{}', 'Queue.push!("nobody", Lyn.null_val)'),
    fn('job', 'I64 => Val', 'id', 'Queue.get!(id)'),
    fn('doWork', 'Val => Val', 'payload', `Queue.progress!(40, "half way")
    Lyn.log!("a job\\nwith two lines")
    if payload.get("fail").truthy() { Lyn.throw!(500, "this job fails") }
    _ = Db.exec!("INSERT INTO t (name) VALUES (?)", [payload.get("name")])
    Lyn.obj([("done", payload.get("name"))])`, '# @Job("work")'),
    fn('mail', 'Str, Str, Str => Bool', 'to, subject, text', 'Mail.send!(to, subject, text)'),
    fn('file', 'Str, Val => Val', 'name, text', `got = if text.is_null() { Lyn.bool(Storage.del!(name)) } else { Lyn.bool(Storage.put!(name, text.to_str())) }
    Val.from([got, Storage.get!(name)])`),
    fn('crypto', '{} => Val', '{}', 'Val.from([LynCrypto.sha256!("abc"), LynCrypto.hmac_sha256!("key", "The quick brown fox jumps over the lazy dog"), LynCrypto.random_hex!(16), if LynCrypto.same!("a", "a") { "same" } else { "" }, if LynCrypto.same!("a", "ab") { "same" } else { "other" }])'),
    fn('days', 'Str, I64 => Str', 'date, n', 'Lyn.add_days!(date, n)'),
    fn('clock', '{} => Val', '{}', 'Val.from([Lyn.int(Lyn.now!({})), Lyn.str(Lyn.today!({}))])'),
    fn('setting', 'Str => Str', 'name', 'Env.get!(name, "not there")'),
    fn('request', '{} => Val', '{}', 'Val.from([Http.header!("X-Test"), Http.get_cookie!("flavour"), Http.header!("X-Nothing")])'),
    fn('away', '{} => Val', '{}', 'Http.redirect_away!(Http.query!("to"))', '# @Route("GET", "/api/away")'),
    fn('feed', '{} => Val', '{}', 'Http.respond!(201, "application/rss+xml", "<rss/>")', '# @Route("GET", "/api/feed")'),
    fn('oddType', '{} => Val', '{}', 'Http.respond!(200, "text/html\\r\\nX-Injected: 1", "x")', '# @Route("GET", "/api/odd")'),
    fn('news', '{} => I64', '{}', 'Db.one!("SELECT COUNT(*) AS n FROM t", []).get("n").to_i64(0)'),
    fn('tell', '{} => {}', '{}', '_ = Db.exec!("INSERT INTO t (name) VALUES (\'told\')", [])\n    Live.publish!("news", Lyn.null_val)'),
  ].join(''),
  'ui/pages/index.lynroc': view('Index', 'n = State.live!("n", "news", A.news!({}), "A.news")\n    Lyn.page_title!("Server")\n    Lyn.page_meta!("description", "a \\"quoted\\" one")', '<p id="n">{n}</p>', '# @Page("/")'),
  'ui/Start.lynroc': `# @Init
start! : {} => {}
start! = |{}| {
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS t (id INTEGER PRIMARY KEY, name TEXT)", [])
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS k (i, f, s, n, b)", [])
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT, role TEXT, password_hash TEXT)", [])
    Auth.grant!("member", ["notes.*"])
    Live.allow!("news", "public")
}
`,
  '.env': 'GREETING="hello there"\n',
};
const config = { database: 'database/app.sqlite', auth: { table: 'users' } };
const dir = app('server', files, config);
let s = await serve(dir, { env: { MAIL_DRIVER: 'log' } });
const rpc = async (f, ...args) => { const r = await call(s, `A.${f}`, args); return r.json?.ok ? r.json.result : r.status; };
try {
  // ---- Database ----
  same([await rpc('add', 'one', false), await rpc('add', 'two', true), await rpc('back')], [1, 1, 1], 'a transaction is kept, or gone with Err, or with rollback_tx!');
  await rpc('forgotten');
  same(await rpc('add', 'three', false), 2, 'a transaction that nobody ended is undone with its request');
  same(await rpc('nested'), 500, 'no transaction in a transaction');
  same([await rpc('find', 'one'), await rpc('find', "one' OR '1'='1"), await rpc('find', ['one']), await rpc('find', null)], [[{ name: 'one' }], [], [], []], 'H-22: a value is a value, never SQL');
  same(await rpc('kinds'), { i: 9007199254740991, f: 0.1, s: 1, n: null, b: 1, t: 'integer' }, 'values keep their kind in the database');
  same([await rpc('tooMany'), await rpc('two')], [500, 500], 'H-22: more values than ?, or two statements, are errors');
  same(await rpc('news'), 2, 'and the table is still there');

  // ---- Accounts ----
  const id = await rpc('register', 'mia', 'correct horse');
  same([typeof id, (await run([path.join(dir, 'database/app.sqlite'), 'SELECT password_hash FROM users'], { bin: 'sqlite3' })).out.startsWith('$lyn-pbkdf2-sha256$600000$')], ['number', true], 'H-15: PBKDF2 with 600,000 rounds');
  const time = async (...a) => { const t = performance.now(), r = await rpc('signIn', ...a); return [r, performance.now() - t]; };
  await time('mia', 'x');
  const [wrong, t1] = await time('mia', 'wrong'), [nobody, t2] = await time('nobody', 'wrong');
  check(wrong === false && nobody === false && t2 > t1 / 3 && t2 < t1 * 3, 'H-15: no account takes as long as a wrong password', [t1, t2]);
  const inn = await call(s, 'A.signIn', ['mia', 'correct horse']), mia = { cookie: inn.cookie }, as = async (f, ...args) => { const r = await call(s, `A.${f}`, args, mia); return r.json?.ok ? r.json.result : r.status; };
  same([inn.json.result, await as('may', 'notes.edit'), await as('may', 'users.edit'), await as('must', 'notes.see'), await as('must', 'users.see'), await rpc('must', 'notes.see')], [true, [true], [false], 'yes', 403, 401], 'permissions, asked in the code');
  await rpc('endAll', id);
  same(await as('must', 'notes.see'), 401, 'H-53: Auth.end_sessions! signs an account out everywhere');
  const kept = await call(s, 'A.keep', ['basket', { b: 1, a: [2] }]), basket = async v => (await call(s, 'A.keep', ['basket', v], { cookie: kept.cookie })).json.result;
  same([kept.json.result, await basket('other'), await basket(null), await basket(null)], [null, { b: 1, a: [2] }, 'other', null], 'a session without an account');

  // ---- Signed texts ----
  const token = await rpc('sign', { sub: 'u1', role: 'x' }, 60), parts = token.split('.');
  same([(await rpc('verify', token)).sub, JSON.parse(Buffer.from(parts[0], 'base64url')).alg], ['u1', 'HS256'], 'H-17: a signed token');
  const b64 = o => Buffer.from(JSON.stringify(o)).toString('base64url');
  for (const [what, t] of [['alg none', `${b64({ alg: 'none', typ: 'JWT' })}.${parts[1]}.`], ['another algorithm', `${b64({ alg: 'HS512', typ: 'JWT' })}.${parts[1]}.${parts[2]}`], ['other claims', `${parts[0]}.${b64({ sub: 'admin' })}.${parts[2]}`], ['no signature', `${parts[0]}.${parts[1]}`], ['four parts', `${token}.x`], ['nothing', ''], ['junk', 'a.b.c']]) same(await rpc('verify', t), null, `H-17: not with ${what}`);
  const short = await rpc('sign', { sub: 'u1' }, 1);
  await sleep(2100);
  same(await rpc('verify', short), null, 'H-17: nor when it is too old');

  // ---- Cache, jobs ----
  same([await rpc('cache', 'k', { b: 1, a: 2 }, 60), await rpc('cache', 'k', 'x', 1), await rpc('cache', 'k', null, 0), await rpc('cache', 'k', 'y', 1)], [null, { b: 1, a: 2 }, 'x', null], 'the cache');
  await sleep(2100);
  same(await rpc('cache', 'k', null, 0), null, 'a value that is too old is gone');
  const good = await rpc('work', { name: 'from a job' }), bad = await rpc('work', { fail: true });
  let j; for (let i = 0; i < 200 && (j = await rpc('job', good))?.status !== 'completed'; i++) await sleep(25);
  same([j.status, j.result?.done, j.progress], ['completed', 'from a job', 100], 'a job is done after the request');
  same([(await rpc('job', bad)).status !== 'completed', await rpc('noJob'), (await rpc('find', 'from a job')).length], [true, 500, 1], 'one that fails isn\'t, and a job that nobody does is an error');
  check(!/\nwith two lines/.test(s.log) && s.log.includes('a job\\nwith two lines'), 'H-40: a line of the log stays one line', s.log.slice(-300));

  // ---- Mail into a file ----
  same([await rpc('mail', 'ann@example.com', 'Hello', 'Hi'), await rpc('mail', 'ann@example.com\r\nBcc: all@example.com', 'x', 'x'), await rpc('mail', 'ann@example.com', 'a\nBcc: b@example.com', 'x')], [true, false, false], 'H-28: no line in an address or a subject');
  const log = path.join(dir, '.lyn-cache/mail.log');
  check(fs.readFileSync(log, 'utf8').includes('Subject: Hello') && !fs.readFileSync(log, 'utf8').includes('Bcc'), 'MAIL_DRIVER=log', fs.readFileSync(log, 'utf8'));
  same((fs.statSync(log).mode & 0o077).toString(8), '0', 'H-30: only its owner reads the mails');

  // ---- Files ----
  same([await rpc('file', 'a/b.txt', 'text'), await rpc('file', 'a/b.txt', null), await rpc('file', 'a/b.txt', null)], [[true, 'text'], [true, null], [false, null]], 'files of the app');
  for (const n of ['../out.txt', '/etc/out.txt', 'a/../../out.txt', '.env', 'a/.hidden', '', 'a\\..\\..\\out.txt', 'a\0.txt']) same((await rpc('file', n, 'x'))[1], null, `H-10: no file ${JSON.stringify(n)}`);
  check(!fs.existsSync(path.join(dir, 'out.txt')) && !fs.existsSync(path.join(dir, 'out.txt')), 'H-10: nothing outside of the folder');
  await rpc('file', 'own.txt', 'x');
  same(['storage', 'storage/own.txt', 'database/app.sqlite'].map(f => fs.statSync(path.join(dir, f)).mode & 0o077), [0, 0, 0], 'H-30: what the app stores is for its owner only');
  same((await rpc('file', 'a', null))[1], null, 'a folder is no file');

  // ---- Texts, dates, settings, the request ----
  const c = await rpc('crypto');
  same([c[0], c[1], /^[0-9a-f]{32}$/.test(c[2]), c[3], c[4]], ['ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad', 'f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8', true, 'same', 'other'], 'H-16: LynCrypto');
  same([await rpc('days', '2024-02-28', 1), await rpc('days', '2026-01-01', -1), await rpc('days', '2026-02-30', 1), await rpc('days', 'x', 1), await rpc('days', '2026-01-01', 2 ** 50)], ['2024-02-29', '2025-12-31', '', '', ''], 'Lyn.add_days!');
  const [now, today] = await rpc('clock');
  check(Math.abs(now - Date.now() / 1000) < 5 && /^\d{4}-\d\d-\d\d$/.test(today), 'Lyn.now! and Lyn.today!', [now, today]);
  same([await rpc('setting', 'GREETING'), await rpc('setting', 'NOPE')], ['hello there', 'not there'], 'Env.get!');
  same((await call(s, 'A.request', [], { headers: { 'x-test': 'é'.normalize(), Cookie: 'flavour=plum%20jam' } })).json.result.slice(1), ['plum jam', ''], 'Http.header! and Http.get_cookie!');
  for (const [to, want] of [['https://example.com/a?b=1', 'https://example.com/a?b=1'], ['javascript:alert(1)', undefined], ['\x01https://example.com', undefined], ['https://example.com/\r\nX-Injected: 1', undefined]]) {
    const r = await ask(s, '/api/away?to=' + encodeURIComponent(to));
    same([r.headers.location, r.headers['x-injected']], [want, undefined], `H-09: Http.redirect_away! to ${JSON.stringify(to)}`);
  }
  const feed = await ask(s, '/api/feed'), odd = await ask(s, '/api/odd');
  same([feed.status, feed.headers['content-type'], feed.text], [201, 'application/rss+xml', '<rss/>'], 'Http.respond!');
  same([odd.status, odd.headers['x-injected']], [500, undefined], 'H-08: a type with a line in it');

  // ---- Live ----
  const p = await open(s, '/');
  same([p.text('#n'), p.window.document.title, p.find('meta[name=description]')?.content], [String(await rpc('news')), 'Server', 'a "quoted" one'], 'State.live! begins with the value of the server');
  const was = +p.text('#n');
  await rpc('tell');
  await p.until(() => +p.text('#n') === was + 1, 'the news');
  check(true, 'and follows its channel');
  p.close();
} finally { await s.stop(); }

// ---- Mail over SMTP ----
const said = [], smtp = net.createServer(c => {
  let data = false, text = '';
  c.on('error', () => {});
  c.write('220 test\r\n');
  c.on('data', d => {
    text += d.toString('latin1');
    for (;;) {
      if (data) { const e = text.indexOf('\r\n.\r\n'); if (e < 0) return; said.push(['BODY', text.slice(0, e)]); text = text.slice(e + 5); data = false; c.write('250 ok\r\n'); continue; }
      const e = text.indexOf('\r\n'); if (e < 0) return;
      const line = text.slice(0, e); text = text.slice(e + 2); said.push(line);
      if (/^DATA/i.test(line)) { data = true; c.write('354 go\r\n'); } else if (/^RCPT TO:<refused/i.test(line)) c.write('550 no\r\n'); else c.write('250 ok\r\n');
      if (/^QUIT/i.test(line)) c.end();
    }
  });
});
await new Promise(r => smtp.listen(0, '127.0.0.1', r));
s = await serve(dir, { env: { MAIL_DRIVER: 'smtp', SMTP_HOST: '127.0.0.1', SMTP_PORT: String(smtp.address().port), MAIL_FROM: 'shop@example.com', LYN_JOBS: 'off' } });
try {
  same(await rpc('mail', 'Ann <ann@example.com>', 'Grüße', 'one\n.\r.\nRSET\r\n.end'), true, 'SMTP');
  const body = said.find(x => Array.isArray(x))?.[1] || '';
  same(said.filter(x => typeof x === 'string').map(l => l.split(' ')[0]), ['EHLO', 'MAIL', 'RCPT', 'DATA', 'QUIT'], 'H-28: a line with one dot ends nothing');
  check(said.includes('RCPT TO:<ann@example.com>') && /\r\n\.\.\r\n\.\.\r\nRSET\r\n\.\.end$/.test(body) && /Subject: =\?utf-8\?B\?/.test(body), 'H-28: what the mail server gets', body);
  same([await rpc('mail', 'refused@example.com', 'x', 'x'), await rpc('mail', 'a@b.c> RCPT TO:<d@e.f', 'x', 'x'), await rpc('mail', 'nobody', 'x', 'x')], [false, false, false], 'false when it could not be handed over');
} finally { await s.stop(); smtp.close(); }

// ---- an address in a header is ASCII, whoever writes it, and stays one line ----
s = await serve(app('server-away', { 'ui/pages/index.lynroc': view('Index', '', '<p>x</p>', '# @Page("/")'), 'ui/Away.lynroc': `# @Route("GET", "/to")
to! : {} => {}
to! = |{}| Http.redirect!(Http.query!("next"))

# @Route("GET", "/away")
away! : {} => {}
away! = |{}| Http.redirect_away!(Http.query!("next"))
` }), { env: { LYN_JOBS: 'off' } });
try {
  for (const [next, want] of [['/%C4%AF/other.example', '/%C4%AF/other.example'], ['/%C4%8D%C4%8A', '/%C4%8D%C4%8A'], ['/ok%3Fa=1%202', '/ok?a=1%202'], ['/tea%2541%25C4', '/tea%41%C4']])
    for (const url of ['/to', '/away']) {
      const head = (await raw(s, `GET ${url}?next=${next} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n`)).text.split('\r\n\r\n')[0].split('\r\n');
      same([head[0].split(' ')[1], head.filter(l => /^location:/i.test(l)).map(l => l.slice(10)), head.filter(l => !/^[A-Za-z-]+: |^HTTP/.test(l))], ['302', [want], []], `${url} to ${next}`);
    }
} finally { await s.stop(); }

// ---- a slip in the name of where the app runs doesn't open the tools of development ----
for (const [name, dev] of [['prodution', false], ['staging', false], ['PROD', false], ['Local', true], ['testing', true]]) {
  s = await serve(app('server-env', { 'ui/pages/index.lynroc': view('Index', '', '<p>x</p>', '# @Page("/")'), '.env': `LYN_ENV=\nAPP_ENV=${name}\nAPP_KEY=0123456789abcdef0123456789abcdef\n` }), { env: { LYN_JOBS: 'off' } });
  const tools = [];
  try {
    for (const u of ['/_lyn/studio', '/_lyn/studio/api/overview', '/_lyn/hmr']) { const r = await fetch(s.base + u, { signal: AbortSignal.timeout(20000) }); tools.push(r.status === 200); await r.body?.cancel(); }
  } finally { await s.stop(); }
  const slip = ['prodution', 'staging'].includes(name);
  same([tools, s.log.split(`APP_ENV is "${name}"`).length - 1, /as in production/.test(s.log)], [[dev, dev, dev], slip ? 1 : 0, slip], `APP_ENV=${name}`);
}
done('server');
