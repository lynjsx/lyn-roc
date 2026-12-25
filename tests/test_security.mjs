// What a stranger, another site, a former member or a colleague in another window may not get, asked of a real server.
// The numbers are those of the list that every Lyn port keeps to (H-01 to H-53); docs/security.md says what each is.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { app, ask as asks, check, done, open as visit, raw, rpc as call0, run, same, serve, view, ROOT } from './lib.mjs';

const ask = (s, url, o = {}) => asks(s, url, o);
const rpc = (s, fn, args = [], cookie = '', headers = {}) => call0(s, fn, args, { cookie, headers });
const TOKEN = 'a-long-admin-token-of-more-than-32-characters';
const KEYTEXT = 'zq8f3nVx0LwT7pRk2HsYb5JcEu9GmDa1';
const fn = (name, above, body = `"ran ${name}"`, params = '{}', type = 'Str', args = '{}') => `${above.map(a => `# ${a}\n`).join('')}${name}! : ${params} => ${type}\n${name}! = |${args}| {\n    ${body}\n}\n\n`;
const page = (name, url, above = [], body = `<p>SECRET-${name}</p>`, vars = '') => view(name, vars, body, [`# @Page("${url}")`, ...above.map(a => `# ${a}`)].join('\n')) + '\n';
const endpoint = (name, method, url, above = []) => fn(name, [`@Route("${method}", "${url}")`, ...above], `Lyn.obj([("ran", Lyn.str("${name}"))])`, '{}', 'Val');

// .env secrets: Studio shows them with the middle hidden, and env/reveal gives the full value to Studio's page only
const ENV = { SHORT_TOKEN: 'abc1234', MID_SECRET: 'abcdefghij12', LONG_API_KEY: 'sk_live_0123456789abcdef3f9a', UTF8_PASSWORD: 'äöüß1234567890€€', EMPTY_TOKEN: '', APP_NAME: 'Lyn Test' };
const dir = app('security', {
  '.env': Object.entries(ENV).map(([k, v]) => `${k}=${v}`).join('\n') + '\n',
  'ui/pages/index.lynroc': page('Index', '/', [], `<main>
        <p id="q">{q}</p><a id="link" href={q}>x</a><p id="who">{Auth.user!({}).get("name")}</p><p id="dev">{if Auth.is_dev!({}) { "dev" } else { "live" }}</p>
        <button onClick={|| { $r = Actions.openOne!({}) }}>x</button>{r}{"src: hiddenInText"}
    </main>`, 'r = State.use!("r", "")\n    q = Http.query!("q")'),
  'ui/pages/private.lynroc': page('Staff', '/staff', ['@Auth("staff", "admin")']) + page('Members', '/members', ['@Auth']) + page('Reports', '/reports', ['@Permission("reports.see")'])
    + page('Busy', '/busy', ['@RateLimit(3, 60)']) + page('Broken', '/broken', [], '<p>{broken}</p>', 'broken = if Http.query!("ok") == "1" { "fine" } else { crash "secret detail" }'),
  'ui/pages/zero.lynroc': page('Zero', '/zero', [], '<main><p title={kept}>{kept}</p>{Html.raw("<i>${made}</i>")}<b>behind it</b></main>', `kept = Db.scalar!("SELECT 'a' || char(0) || 'b<'", [])
    made = Str.from_utf8_lossy([99, 0, 100])`),
  'ui/pages/leak.lynroc': page('Leak', '/leak', [], '<p>[{q}] [{name}]</p>', `q = Http.query!("q")
    row = Db.one!("SELECT name FROM users WHERE id = 1 AND ? = 'yes'", ["no"])
    name = if q == "name" { "private-name" } else { Lyn.get_str(row, "name", "nobody") }`),
  'ui/Actions.lynroc': `${[
    fn('openOne', ['@Rpc', '@Public']), fn('limited', ['@Rpc', '@Public', '@RateLimit(3, 60)']), fn('forMembers', ['@Rpc', '@Auth']), fn('forStaff', ['@Rpc', '@Auth("staff")']),
    fn('forPermission', ['@Rpc', '@Permission("reports.see")']), fn('forAdmin', ['@Rpc', '@Auth("admin")']),
    fn('notCalled', []), fn('hiddenInText', []),
    fn('adminList', ['@Admin(title="People <b>", type="table", group="Staff")']), fn('aTask', ['@Schedule("0 0 1 1 *")'], '{}', '{}', '{}'),
    fn('aJob', ['@Job("a_job")'], '{}', 'Val', '{}', '_payload'),
    fn('signInAs', ['@Rpc', '@Public'], 'Auth.login!(Db.one!("SELECT * FROM users WHERE id = ?", [Lyn.int(id)]))\n    "in"', 'I64', 'Str', 'id'),
    fn('enter', ['@Rpc', '@Public'], 'if name == password { "in" } else { "no" }', 'Str, Str', 'Str', 'name, password'),
    fn('signOut', ['@Rpc', '@Public'], 'Auth.logout!({})\n    "out"'),
    fn('newPassword', ['@Rpc', '@Public'], `_ = Db.exec!("UPDATE users SET password_hash = 'HASH-NEW' WHERE id = 3", [])\n    "changed"`),
    fn('saveNote', ['@Rpc', '@Auth'], '"saved"', 'Str', 'Str', '_body'),
    fn('typed', ['@Rpc', '@Public'], '"${amount.to_str()}:${name}"', 'I32, Str', 'Str', 'amount, name'),
    fn('throws', ['@Rpc', '@Public'], 'Lyn.throw!(400, "No more tickets")'),
    fn('fails', ['@Rpc', '@Public'], 'crash "secret detail"'),
    fn('sql', ['@Rpc', '@Public'], 'Db.query!("SELECT secret_detail FROM nowhere", [])', '{}', 'Val'),
    fn('keepPage', ['@Rpc', '@Public'], '_ = Storage.put!("in/written.html", "<html><script>1</script></html>")\n    Storage.url!("in/written.html", 60)'),
    fn('echo', ['@Rpc', '@Public'], 'value', 'Val', 'Val', 'value'),
    fn('address', ['@Rpc', '@Public'], 'Http.req!({}).get("ip")', '{}', 'Val'),
    fn('watch', ['@Rpc', '@Public'], `for c in ["news", "staff", "board", "unruled"] { Live.publish!(c, Lyn.obj([("n", Lyn.str("IN-\${c}"))])) }\n    Queue.push_for!("a_job", Lyn.obj([]), Lyn.int(3))`, '{}', 'I64'),
  ].join('')}
${endpoint('apiOpen', 'GET', '/api/open')}${endpoint('apiSave', 'POST', '/api/save', ['@Auth'])}${endpoint('apiStaff', 'GET', '/api/staff', ['@Auth("staff")'])}${endpoint('apiPerm', 'GET', '/api/perm', ['@Permission("reports.see")'])}${endpoint('apiBusy', 'GET', '/api/busy', ['@RateLimit(3, 60)'])}
${fn('go', ['@Route("GET", "/api/go")'], 'Http.redirect!(Http.query!("to"))', '{}', 'Val')}${fn('header', ['@Route("GET", "/api/header")'], 'Http.set_header!("X-Said", Http.query!("say"))\n    Lyn.str("x")', '{}', 'Val')}
${fn('csv', ['@Route("GET", "/api/csv")'], 'Http.csv!("a\\"b\\r\\nX-Injected: 1.csv", Val.from([{ a: "=1+1", b: "x" }]))', '{}', 'Val')}
${fn('notesCsv', ['@Route("GET", "/api/notes.csv")'], 'Http.csv!("notes.csv", Db.query!("SELECT * FROM notes", []))', '{}', 'Val')}
${fn('upload', ['@Route("POST", "/api/upload")'], `f = Http.files!({}).at(0)
    if f.is_null() { Lyn.throw!(422, "no file") }
    kept = Storage.put_upload!("in/\${Lyn.get_str(f, "name", "x")}", f)
    Lyn.obj([("kept", Lyn.bool(kept)), ("name", f.get("name")), ("mime", f.get("type")), ("size", f.get("size")), ("field", Http.body!({}).get("field")), ("url", Lyn.str(Storage.url!("in/\${Lyn.get_str(f, "name", "x")}", 60)))])`, '{}', 'Val')}
`,
  'ui/Start.lynroc': `# @Init
start! : {} => {}
start! = |{}| {
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT, email TEXT, role TEXT, password_hash TEXT, api_token TEXT)", [])
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS notes (id INTEGER PRIMARY KEY, body TEXT)", [])
    if Db.scalar!("SELECT COUNT(*) FROM users", []) == 0 {
        _ = Db.exec!("INSERT INTO users VALUES (1,'Ann','ann@x.y','admin','HASH-ANN','TOKEN-ANN'),(2,'Sam','sam@x.y','staff','HASH-SAM','TOKEN-SAM'),(3,'Mia','mia@x.y','member','HASH-MIA','TOKEN-MIA'),(4,'Rob','rob@x.y','','HASH-ROB',''),(5,'Max','max@x.y','manager','',''),(6,'Bea','bea@x.y','board','','')", [])
        _ = Db.exec!("INSERT INTO notes (body) VALUES ('=HYPERLINK(1)'),('+cmd'),('-cmd'),('@SUM(1)'),('fine'),('a \\"quoted\\" one'),('semi; colon')", [])
        hash = Auth.hash_password!("right-password")
        _ = Db.exec!("UPDATE users SET password_hash = ? WHERE id >= 5 OR id = 1", [Lyn.str(hash)])
        {}
    }
    Auth.grant!("staff", ["reports.see"])
    Live.allow!("news", "public")
    Live.allow!("staff", "auth")
    Live.allow!("board", "role:admin")
    Live.allow!("job:*", "owner")
    Live.allow!("user:*", "owner")
}
`,
}, { database: 'database/app.sqlite', auth: { table: 'users' } });

const as = async (s, id) => { const r = await rpc(s, 'Actions.signInAs', [id]); if (r.status !== 200) throw new Error(`signInAs: ${r.text}`); return r.cookie; };
const CROSS = [['another Origin', { Origin: 'https://evil.example' }], ['Origin null', { Origin: 'null' }], ['Sec-Fetch-Site cross-site', { 'Sec-Fetch-Site': 'cross-site' }], ['Sec-Fetch-Site same-site', { 'Sec-Fetch-Site': 'same-site' }]];
const JSON_ADMIN = { 'X-Lyn-Admin': '1', 'Content-Type': 'application/json' };
const post = (s, url, body, headers) => ask(s, url, { method: 'POST', headers, body: JSON.stringify(body) });

let s = await serve(dir, { env: { LYN_JOBS: 'off', LYN_ENV: 'development', PROCESS_ONLY_TOKEN: 'from-the-process' } });
try {
  // ---- one visitor's data in another's page ----
  const first = await ask(s, '/leak?q=name');
  check(first.text.includes('[name] [private-name]'), 'the first visitor', first.text);
  const second = await ask(s, '/leak');
  check(second.text.includes('[] [nobody]'), 'nothing of the first visitor is left for the second', second.text.match(/<p>.*<\/p>/)?.[0]);

  // ---- a character that ends a text in C: whoever could store one would cut the page off for everybody ----
  const zero = (await ask(s, '/zero')).text;
  check(/<p title="a(b&lt;)?">ab&lt;<\/p><i>cd<\/i><b>behind it<\/b><\/main>/.test(zero) && zero.includes('</html>'), 'a page is whole behind a zero character', zero.slice(0, 400));

  // ---- what the browser may call ----
  same((await rpc(s, 'Actions.openOne')).json, { ok: true, result: 'ran openOne' }, 'a function that browser code calls answers');
  const unknown = await rpc(s, 'no-such-function');
  check(unknown.status === 404 && !unknown.text.includes('no-such-function'), 'the 404 does not repeat the name', unknown.text);
  const ann = await as(s, 1);
  for (const f of ['Actions.notCalled', 'Actions.hiddenInText', 'Actions.adminList', 'Actions.aJob', 'a_job', 'Actions.aTask', 'Start.start', 'Index.Index', 'Actions.apiOpen', 'actions.openone', 'openOne', 'Actions.openOne!', 'Db.exec!', '', '__proto__'])
    for (const cookie of ['', ann]) {
      const r = await rpc(s, f, [], cookie);
      same([r.status, r.text], [404, unknown.text], `${f || 'no name'} gets the same 404${cookie ? ', also for an administrator' : ''}`);
    }
  const batch = await post(s, '/_lyn/rpc', { batch: [{ fn: 'Actions.adminList', args: [] }, { fn: 'Actions.openOne', args: [] }] }, { 'Content-Type': 'application/json', 'X-Lyn-Rpc': '1' });
  same(batch.json?.results?.map(r => r.ok), [false, true], 'nor in a batch');
  check((await ask(s, '/_lyn/rpc', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{"fn":"Actions.openOne","args":[]}' })).status === 403, 'RPC needs its header');
  check((await ask(s, '/_lyn/rpc', { method: 'POST', headers: { 'Content-Type': 'text/plain', 'X-Lyn-Rpc': '1' }, body: '{"fn":"Actions.openOne","args":[]}' })).status === 415, 'and its content type');
  for (const [args, want] of [[[1, 'x'], 200], [['1', 'x'], 422], [[1.5, 'x'], 422], [[2 ** 40, 'x'], 422], [[1], 422], [[1, 'x', 2], 422], [[null, 'x'], 422], [[{}, []], 422]]) same((await rpc(s, 'Actions.typed', args)).status, want, `typed(${JSON.stringify(args)})`);
  const thrown = await rpc(s, 'Actions.throws');
  same([thrown.status, thrown.json.error], [400, 'No more tickets'], 'what a function throws is what the browser hears');

  // ---- guards, at every door ----
  const sam = await as(s, 2), mia = await as(s, 3), rob = await as(s, 4);
  for (const [f, who] of [['Actions.forStaff', { guest: 401, member: 403, norole: 403, admin: 403, staff: 200 }], ['Actions.forPermission', { guest: 401, member: 403, norole: 403, staff: 200 }], ['Actions.forAdmin', { guest: 401, member: 403, staff: 403, admin: 200 }]])
    for (const [w, want] of Object.entries(who)) same((await rpc(s, f, [], { guest: '', member: mia, norole: rob, staff: sam, admin: ann }[w])).status, want, `${f} for a ${w}`);
  for (const [url, who] of [['/staff', [401, 403, 200]], ['/members', [401, 200, 200]], ['/reports', [401, 403, 200]], ['/api/staff', [401, 403, 200]], ['/api/perm', [401, 403, 200]]])
    for (const [i, cookie] of ['', mia, sam].entries()) {
      const r = await ask(s, url, { headers: cookie ? { Cookie: cookie } : {} });
      same(r.status, who[i], `${url} for ${['a guest', 'a member', 'staff'][i]}`);
      check(r.text.includes('SECRET') || r.text.includes('"ran"') ? who[i] === 200 : who[i] !== 200, `${url} shows ${who[i] === 200 ? 'it' : 'nothing'}`);
    }
  for (const [what, go] of [['a page', () => ask(s, '/busy')], ['an endpoint', () => ask(s, '/api/busy')], ['a function', () => rpc(s, 'Actions.limited')]]) {
    const got = [];
    let last;
    for (let i = 0; i < 4; i++) got.push((last = await go()).status);
    same(got, [200, 200, 200, 429], `@RateLimit on ${what}`);
    check(Number(last.headers['retry-after']) > 0, `${what} says when to come back`, last.headers);
  }
  same((await ask(s, '/busy', { headers: { 'X-Forwarded-For': '9.9.9.9' } })).status, 429, 'a made-up address does not start a new count');

  // ---- live channels ----
  const job = (await rpc(s, 'Actions.watch')).json.result;
  const live = (channels, cookie = '') => ask(s, `/_lyn/live?channels=${channels}`, { headers: cookie ? { Cookie: cookie } : {} });
  const both = await live('news,staff', mia);
  check(both.status === 200 && both.text.includes('IN-news') && both.text.includes('IN-staff') && !/IN-board|IN-unruled/.test(both.text), 'two channels give the events of those two', both.text);
  for (const [c, cookie, want] of [['news', '', 200], ['staff', '', 403], ['news,staff', '', 403], ['board', mia, 403], ['news,board', mia, 403], ['board', ann, 200], ['unruled', ann, 403], ['*', ann, 403], ['', '', 400], ['news,,', '', 403], [Array(40).fill('news').join(','), '', 400],
    [`job:${job}`, mia, 200], [`job:${job}`, sam, 403], [`job:${job}`, '', 403], ['job:3', mia, job === 3 ? 200 : 403], ['job:999999', mia, 403], ['job:', mia, 403], ['job:*', mia, 403], [`job:${job}x`, mia, 403],
    ['user:3', mia, 200], ['user:2', mia, 403], ['user:', mia, 403], ['user:3', '', 403]])
    same((await live(c, cookie)).status, want, `channels "${c.slice(0, 30)}" for ${cookie === ann ? 'an administrator' : cookie === sam ? 'staff' : cookie ? 'a member' : 'a guest'}`);

  // ---- requests that another site makes ----
  for (const [what, h] of CROSS) {
    same((await ask(s, '/api/save', { method: 'POST', headers: { Cookie: mia, 'Content-Type': 'application/x-www-form-urlencoded', ...h }, body: 'a=1' })).status, 403, `a form on another site, ${what}`);
    same((await rpc(s, 'Actions.openOne', [], mia, h)).status, 403, `RPC from another site, ${what}`);
  }
  same((await ask(s, '/api/save', { method: 'POST', headers: { Cookie: mia, Origin: s.base, 'Sec-Fetch-Site': 'same-origin' }, body: 'a=1' })).status, 200, 'our own form works');
  same((await ask(s, '/api/save', { headers: { Cookie: mia } })).status, 405, 'and not with GET');
  const set = (await rpc(s, 'Actions.signInAs', [3])).headers['set-cookie']?.join();
  check(/HttpOnly/i.test(set) && /SameSite=Lax/i.test(set), 'the cookie is HttpOnly and SameSite', set);

  // ---- sessions ----
  const canSave = async cookie => (await rpc(s, 'Actions.saveNote', ['x'], cookie)).status;
  const one = await as(s, 3), other = await as(s, 3);
  check(one !== other, 'every sign-in has its own session');
  check(!Buffer.from(decodeURIComponent(one), 'utf8').toString().includes('Mia') && !one.split(/[=.]/).some(p => Buffer.from(p, 'base64').toString().includes('Mia')), 'the cookie holds no account');
  same([await canSave(one), await canSave(other)], [200, 200], 'both work');
  await rpc(s, 'Actions.signOut', [], one);
  same([await canSave(one), await canSave(other)], [401, 200], 'a copy of the cookie ends with sign-out, the other session does not');
  for (const bad of [other.slice(0, -2) + (other.endsWith('A') ? 'BB' : 'AA'), other.replace(/=.*/, '=x'), other.replace(/=.*/, '=' + 'a'.repeat(5000))]) same(await canSave(bad), 401, 'a changed cookie is nothing');
  await rpc(s, 'Actions.newPassword');
  same(await canSave(other), 401, 'a changed password ends the sessions made with the old one');
  const sql = (...q) => run(['-batch', path.join(dir, 'database/app.sqlite'), '.timeout 5000', ...q], { bin: 'sqlite3' });
  const sam2 = await as(s, 2);
  same((await rpc(s, 'Actions.forStaff', [], sam2)).status, 200, 'staff before');
  await sql("UPDATE users SET role='member' WHERE id=2");
  same((await rpc(s, 'Actions.forStaff', [], sam2)).status, 403, 'a demoted account loses its role at once');
  await sql('DELETE FROM users WHERE id=2');
  same(await canSave(sam2), 401, 'a deleted account is signed out');
  const late = await as(s, 4);
  await sql(`UPDATE lyn_sessions SET seen=seen-${11 * 3600}`);
  same(await canSave(late), 200, 'eleven hours without a visit is fine');
  await sql(`UPDATE lyn_sessions SET seen=seen-${13 * 3600}`);
  same(await canSave(late), 401, 'twelve hours without a visit ends a session');
  const old = await as(s, 4);
  await sql(`UPDATE lyn_sessions SET born=born-${6 * 86400}`);
  same(await canSave(old), 200, 'six days after signing in is fine');
  await sql(`UPDATE lyn_sessions SET born=born-${86400 + 60}`);
  same(await canSave(old), 401, 'after seven days every session ends');
  const last = await as(s, 4);
  check(!(await sql('SELECT * FROM lyn_sessions')).out.includes(last.split('=')[1].split('.')[0]), 'the database does not hold the cookie itself');

  // ---- the console and Studio, while developing ----
  const admin = (url, headers = {}, more = {}) => ask(s, url, { headers, ...more });
  const closed = await admin('/_lyn/admin', JSON_ADMIN);
  check(closed.status === 200 && /type="password"/.test(closed.text) && !/api\/invoke/.test(closed.text), 'an app with accounts asks who is there, also in development', closed.text.slice(0, 200));
  for (const a of ['schema', 'docs', 'rbac', 'rbac/inspect?userId=1']) same((await admin(`/_lyn/admin/api/${a}`, JSON_ADMIN)).status, 401, `/_lyn/admin/api/${a} without an account`);
  const strangers = [['a foreign Host', { Host: 'evil.example' }], ['a Host that only begins right', { Host: '127.0.0.1.evil.example' }], ...CROSS, ['through a proxy', { 'X-Forwarded-For': '203.0.113.9' }]];
  for (const url of ['/_lyn/admin', '/_lyn/admin/login', '/_lyn/admin/api/schema', '/_lyn/admin/api/rbac', '/_lyn/admin/api/rbac/inspect?userId=1', '/_lyn/studio', '/_lyn/studio/api/db?table=users', '/_lyn/studio/api/db/rows?table=users', '/_lyn/studio/api/profiler', '/_lyn/studio/api/impersonation', '/_lyn/studio/api/overview', '/_lyn/studio/api/graph', '/_lyn/hmr'])
    for (const [what, h] of strangers) same((await admin(url, h)).status, 403, `${url} with ${what}`);
  for (const [what, h] of strangers) {
    const r = await post(s, '/_lyn/admin/api/dev-login', { id: '1' }, { ...JSON_ADMIN, ...h });
    check(r.status === 403 && !r.cookie, `dev-login with ${what}`, `${r.status} ${r.cookie}`);
  }
  same((await post(s, '/_lyn/admin/api/dev-login', {}, { 'Content-Type': 'application/json' })).status, 403, 'dev-login needs its header');
  const own = await post(s, '/_lyn/admin/api/dev-login', {}, JSON_ADMIN);
  same([own.status, (await rpc(s, 'Actions.forAdmin', [], own.cookie)).status], [422, 401], 'an app with accounts has no made-up administrator');
  const picked = await post(s, '/_lyn/admin/api/dev-login', { id: '1' }, JSON_ADMIN);
  same([picked.status, (await rpc(s, 'Actions.forAdmin', [], picked.cookie)).status], [200, 200], 'one of its administrators can be picked');
  for (const id of ['3', '5', '6', '77']) same((await post(s, '/_lyn/admin/api/dev-login', { id }, JSON_ADMIN)).status, 403, `account ${id} is no administrator`);
  const boss = { ...JSON_ADMIN, Cookie: picked.cookie };
  for (const [url, h] of [['/_lyn/studio/api/db/tables', {}], ['/_lyn/studio/api/db/rows?table=users', {}], ['/_lyn/studio/api/impersonation', {}], ['/_lyn/admin/api/rbac', boss], ['/_lyn/admin/api/rbac/inspect?userId=1', boss], ['/_lyn/admin/api/schema', boss]]) {
    const r = await admin(url, h);
    check(r.status === 200 && !/HASH-|TOKEN-|scrypt|pbkdf/.test(r.text) && (/tables$/.test(url) || r.text.includes('Ann')), `${url} without what is in password and token columns`, r.text.slice(0, 300));
  }
  same((await admin('/_lyn/admin/api/export.csv?table=users', boss)).status, 404, 'the console exports only what an item shows');
  const csv = (await admin('/api/notes.csv')).text;
  for (const cell of ["'=HYPERLINK(1)", "'+cmd", "'-cmd", "'@SUM(1)", 'semi; colon']) check(csv.includes(cell), `CSV cell ${cell}`, csv);
  check(csv.includes('"a ""quoted"" one"'), 'quotes in CSV', csv);
  const call = (body, headers = boss) => post(s, '/_lyn/admin/api/invoke', body, headers);
  same([(await call({ id: 'admin_rpc:Actions.adminList', args: {} })).json?.result, (await call({ id: 'admin_rpc:Actions.adminList', args: {} }, { 'Content-Type': 'application/json', Cookie: picked.cookie })).status, (await call({ id: 'admin_rpc:Actions.adminList', args: {} }, JSON_ADMIN)).status], ['ran adminList', 403, 401], 'invoke needs the header and an administrator');
  for (const f of ['Actions.openOne', 'Actions.notCalled', 'Actions.apiOpen', 'nothing']) for (const kind of ['', 'rpc:', 'admin_rpc:', 'endpoint:', 'registered:']) same((await call({ id: kind + f, args: {} })).status, 404, `invoke only reaches what the console shows: ${kind}${f}`);
  same([(await call({ fn: 'Actions.adminList', args: [] })).status, (await post(s, '/_lyn/admin/api/call', { fn: 'Actions.adminList', args: [] }, boss)).status], [400, 404], 'and nothing by the name of a function');

  // ---- roles and groups ----
  const roles = (body, method = 'POST') => ask(s, '/_lyn/admin/api/rbac/roles', { method, headers: boss, body: JSON.stringify(body) });
  const groups = (body, method = 'POST') => ask(s, '/_lyn/admin/api/rbac/groups', { method, headers: boss, body: JSON.stringify(body) });
  const reader = (await roles({ name: 'Reader', permissions: ['reports.see'] })).json.role;
  const rob2 = await as(s, 4);
  const sees = async () => (await rpc(s, 'Actions.forPermission', [], rob2)).status;
  same(await sees(), 403, 'Rob may not see the reports');
  const g = (await groups({ name: 'Night', roleIds: [reader.id], memberIds: ['4'] })).json.group;
  same(await sees(), 200, 'in a group with the role he may');
  await groups({ id: g.id, name: 'Night', roleIds: [reader.id], memberIds: [] });
  same(await sees(), 403, 'out of the group he may not');
  await groups({ id: g.id, name: 'Night', roleIds: [reader.id], memberIds: ['4'] });
  await groups({ id: g.id }, 'DELETE');
  same(await sees(), 403, 'nor when the group is gone');
  same((await roles({ id: reader.id, name: 'Staff', slug: 'staff' })).status, 422, 'two roles do not get one name');
  for (const url of ['roles', 'groups', 'permissions']) {
    const at = headers => ask(s, `/_lyn/admin/api/rbac/${url}`, { method: 'POST', headers, body: '{"name":"x","key":"x"}' });
    same([(await at({ 'Content-Type': 'application/json', Cookie: picked.cookie })).status, (await at(JSON_ADMIN)).status, (await at({ ...JSON_ADMIN, Cookie: rob2 })).status], [403, 401, 403], `rbac/${url} needs the header and an administrator`);
  }

  // ---- Studio ----
  const studio = (act, body, cookie) => post(s, `/_lyn/studio/api/${act}`, body, { 'X-Lyn-Studio': '1', 'Content-Type': 'application/json', ...(cookie ? { Cookie: cookie } : {}) });
  const overview = await admin('/_lyn/studio/api/overview');
  same(overview.json?.env, [
    { key: 'SHORT_TOKEN', value: '••••••••', masked: true }, { key: 'MID_SECRET', value: 'ab••••••••12', masked: true },
    { key: 'LONG_API_KEY', value: 'sk_l••••••••3f9a', masked: true }, { key: 'UTF8_PASSWORD', value: 'äöüß••••••••90€€', masked: true },
    { key: 'EMPTY_TOKEN', value: '', masked: false }, { key: 'APP_NAME', value: 'Lyn Test', masked: false },
  ], 'the .env view hides the middle of secrets, by character');
  for (const v of ['abc1234', 'abcdefghij12', 'sk_live_0123456789abcdef3f9a', 'äöüß1234567890€€', 'from-the-process']) check(!overview.text.includes(v), `the overview never carries ${v}`, overview.text.slice(0, 300));
  for (const key of ['SHORT_TOKEN', 'LONG_API_KEY', 'UTF8_PASSWORD', 'APP_NAME']) same((await studio('env/reveal', { key })).json, { key, value: ENV[key] }, `env/reveal gives ${key}`);
  for (const key of ['PROCESS_ONLY_TOKEN', 'PATH', 'NOPE', '']) same((await studio('env/reveal', { key })).status, 404, `env/reveal has no ${key || 'empty key'}`);
  same((await studio('env/reveal', { key: 42 })).status, 404, 'env/reveal wants a string');
  same((await admin('/_lyn/studio/api/env/reveal')).status, 405, 'env/reveal is POST only');
  same((await post(s, '/_lyn/studio/api/env/reveal', { key: 'LONG_API_KEY' }, { 'Content-Type': 'application/json' })).status, 403, 'env/reveal needs its header');
  for (const [what, h] of CROSS) {
    const r = await post(s, '/_lyn/studio/api/env/reveal', { key: 'LONG_API_KEY' }, { 'X-Lyn-Studio': '1', 'Content-Type': 'application/json', ...h });
    check(r.status === 403 && !r.text.includes('0123456789'), `env/reveal with ${what}`, `${r.status} ${r.text}`);
  }
  for (const file of ['.env', 'ui/Start.lynroc', '../secret.lynroc', '/etc/passwd', 'lyn.json']) same((await studio('ui/export', { file })).status, file.includes('..') ? 400 : file.startsWith('ui/') ? 422 : 404, `no export of ${file}`);
  for (const q of ['DELETE FROM notes', 'SELECT 1; DELETE FROM notes', 'WITH a AS (SELECT 1) DELETE FROM notes', 'SELECT * FROM lyn_sessions', 'SELECT * FROM LYN_SESSIONS', "ATTACH 'x' AS y", 'PRAGMA journal_mode=DELETE'])
    same((await studio('db/query', { sql: q })).status, 403, `not run: ${q}`);
  check((await sql('SELECT COUNT(*) FROM notes')).out.trim() === '7', 'the notes are still there');
  const before = await as(s, 1);
  const then = await studio('impersonation/start', { id: 3 }, before);
  same([then.json?.currentUser?.name, (await rpc(s, 'Actions.forAdmin', [], then.cookie)).status], ['Mia', 403], 'Studio shows the app as another account sees it');
  const back = await studio('impersonation/stop', {}, then.cookie);
  same([back.json?.currentUser?.name, (await rpc(s, 'Actions.forAdmin', [], back.cookie)).status], ['Ann', 200], 'and goes back');
  same((await studio('impersonation/start', { id: 99 }, before)).status, 404, 'there is no account 99');
  await rpc(s, 'Actions.enter', ['ann', 'hunter2']);
  await rpc(s, 'nobody-knows-this', ['hunter3']);
  await ask(s, '/?token=hunter4&q=seen', { headers: { Authorization: 'Bearer hunter5', Cookie: 'a=hunter6' } });
  await post(s, '/api/save', { password: 'hunter7', deep: { api_key: 'hunter8' } }, { 'Content-Type': 'application/json' });
  const kept = (await admin('/_lyn/studio/api/profiler')).text;
  check(kept.includes('seen') && kept.includes('"ann"') && !/hunter\d/.test(kept), 'the list of requests keeps no password, token or cookie', kept.match(/.{60}hunter\d.{20}/)?.[0]);
  check(!kept.includes(ann.split('=')[1]), 'nor a session');

  // ---- H-06, H-24: what a request may look like ----
  const typed = args => rpc(s, 'Actions.typed', args);
  for (const [args, want] of [[['one', 'x'], 422], [['0x1', 'x'], 422], [[true, 'x'], 422], [[1, { a: 1 }], 422], [[-2147483649, 'x'], 422]]) same((await typed(args)).status, want, `H-24: typed(${JSON.stringify(args)})`);
  const say = body => ask(s, '/_lyn/rpc', { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Lyn-Rpc': '1' }, body });
  same((await say(`{"fn":"Actions.echo","args":[${'['.repeat(20000)}${']'.repeat(20000)}]}`)).status, 400, 'H-06: JSON nested 20000 deep');
  same((await say(JSON.stringify({ batch: Array(101).fill({ fn: 'Actions.openOne', args: [] }) }))).status, 400, 'H-06: a batch has at most 100 calls');
  same((await ask(s, '/_lyn/rpc?fn=Actions.openOne')).status, 405, 'H-07: no function with GET');
  const markup = await say('{"fn":"Actions.echo","args":[{"\\u0001html":"<img src=x onerror=alert(1)>","a":[{"\\u0001html":"<b>"}]}]}');
  check(markup.status === 200 && !markup.text.includes('onerror') && !markup.text.includes('<b>'), 'H-25: nobody sends markup as markup', markup.text);
  const G = 'GET / HTTP/1.1\r\nHost: localhost\r\n', P = 'POST /api/save HTTP/1.1\r\nHost: localhost\r\n';
  for (const [what, bytes, want] of [
    ['two lengths', `${P}Content-Length: 4\r\nContent-Length: 0\r\n\r\nabcd`, 400], ['a length and chunks', `${P}Content-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n`, '400|501'], ['another coding', `${P}Transfer-Encoding: gzip, chunked\r\n\r\n0\r\n\r\n`, '400|501'],
    ['a chunk with a sign', `${P}Transfer-Encoding: chunked\r\n\r\n-1\r\n\r\n`, '400|501'], ['a length with a sign', `${P}Content-Length: +4\r\n\r\nabcd`, 400], ['a length below zero', `${P}Content-Length: -4\r\n\r\nabcd`, 400], ['a length that is a list', `${P}Content-Length: 4, 4\r\n\r\nabcd`, 400],
    ['a space before the colon', `${G}X-A : b\r\n\r\n`, 400], ['a line that goes on', `${G}X-A: b\r\n c\r\n\r\n`, 400], ['a line without a colon', `${G}nonsense\r\n\r\n`, 400], ['a zero byte', `${G}X-A: b\0c\r\n\r\n`, 400], ['two hosts', `${G}Host: other.example\r\n\r\n`, 400],
    ['no host', 'GET / HTTP/1.1\r\n\r\n', 400], ['an address of another server', 'GET http://other.example/ HTTP/1.1\r\nHost: localhost\r\n\r\n', 400], ['no address', 'GET  HTTP/1.1\r\nHost: localhost\r\n\r\n', 400], ['another protocol', 'GET / HTTP/3.0\r\nHost: localhost\r\n\r\n', '400|505'],
    ['a very long address', `GET /${'a'.repeat(20000)} HTTP/1.1\r\nHost: localhost\r\n\r\n`, '414|431'], ['very long headers', `${G}X-A: ${'a'.repeat(90000)}\r\n\r\n`, 431], ['300 headers', `${G}${Array.from({ length: 300 }, (_, i) => `X-A${i}: b\r\n`).join('')}\r\n`, 431],
    ['a body that is too large', `${P}Content-Length: 99999999999\r\n\r\n`, 413], ['a length beyond every number', `${P}Content-Length: 99999999999999999999999\r\n\r\n`, '400|413'],
  ]) {
    const r = await raw(s, bytes);
    check(new RegExp(`^HTTP/1\\.1 (${want}) `).test(r.text) && !/HTTP\/1\.1 \d.*HTTP\/1\.1 \d/s.test(r.text), `H-06: ${what} (${want})`, r.text.slice(0, 120));
  }
  for (const junk of ['\x16\x03\x01\x02\x00\x01\x00', '\0\0\0\0', '\r\n\r\n\r\n', 'A'.repeat(100000), '{"json":true}\r\n\r\n']) await raw(s, junk, 300);
  same([(await ask(s, '/')).status, s.ended], [200, null], 'after all this the server is still there');

  // ---- H-08, H-09: redirects and headers ----
  for (const to of ['//other.example', '/\\other.example', '/\t/other.example', '/\n/other.example', '\x01/other.example', '\x01//other.example', 'http:/other.example', 'https:other.example', 'https://other.example', '\\\\other.example', ' //other.example', 'javascript:alert(1)', '/ok\r\nSet-Cookie: a=b']) {
    const r = await ask(s, '/api/go?to=' + encodeURIComponent(to));
    check(!/^[^/]|^\/[\s\\/]|javascript/.test(r.headers.location || '/') && !r.headers['set-cookie'], `H-09: no redirect to ${JSON.stringify(to)}`, `${r.status} ${r.headers.location}`);
  }
  same((await ask(s, '/api/go?to=' + encodeURIComponent('/members?x=1'))).headers.location, '/members?x=1', 'H-09: within the site it goes');
  for (const u of ['//other.example/', '/..//other.example', '//other.example/%2e%2e']) { const r = await ask(s, u); check(!/other\.example/.test(r.headers.location || '') && r.status !== 200, `H-09: ${u} opens nothing`, `${r.status} ${r.headers.location}`); }
  const said = await ask(s, '/api/header?say=' + encodeURIComponent('a\r\nX-Injected: yes\r\n\r\n<script>'));
  check(!said.headers['x-injected'] && !said.text.includes('<script>'), 'H-08: a value ends no line of the headers', said.headers);
  const sheet = await ask(s, '/api/csv');
  check(!sheet.headers['x-injected'] && /filename="[^"\r\n]*"/.test(sheet.headers['content-disposition']) && /'=1\+1/.test(sheet.text), 'H-08, H-42: nor does the name of a file, and a cell is no formula', [sheet.headers, sheet.text]);

  // ---- H-25, H-27: what a visitor sends, in the page ----
  for (const q of ['javascript:alert(1)"><script>window.pwned=1</script>', '\x01javascript:alert(1)//<script>', ' java\tscript:alert(1)<script>', 'data:text/html,<script>1</script>']) {
    const p = await visit(s, '/?q=' + encodeURIComponent(q));
    check(!p.window.pwned && !/^(javascript|data):/i.test(p.find('#link').href) && p.text('#q').includes('<script>'), `H-25: ${JSON.stringify(q)} is text, and no address of a script`, p.find('#link').outerHTML);
    p.close();
  }
  const bytes = await raw(s, `GET /?q=%ff%fe%00%c0%80 HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n`);
  check(/^HTTP\/1.1 (200|400)/.test(bytes.text), 'H-27: bytes that are no text are no error', bytes.text.slice(0, 100));

  // ---- H-04, H-05, H-39: headers ----
  const home = await ask(s, '/');
  check(home.headers['x-content-type-options'] === 'nosniff' && /DENY|SAMEORIGIN/.test(home.headers['x-frame-options']) && home.headers['referrer-policy'] && home.headers['cross-origin-opener-policy'] && /base-uri 'self'; object-src 'none'; frame-ancestors 'none'/.test(home.headers['content-security-policy']), 'H-05: the security headers', home.headers);
  check(!home.headers['set-cookie'], 'who only looks gets no cookie', home.headers['set-cookie']);
  check(!/lynroc|0\.[1-9]\d*\.\d/i.test(JSON.stringify(home.headers) + (await ask(s, '/_lyn/health')).text), 'H-04: no version in the headers or in /_lyn/health', [home.headers, (await ask(s, '/_lyn/health')).text]);
  const mia3 = await as(s, 3), mine = await ask(s, '/', { headers: { Cookie: mia3 } });
  check(mine.text.includes('Mia') && /private|no-store/.test(mine.headers['cache-control']), 'H-39: no cache keeps the page of an account', mine.headers['cache-control']);
  for (const u of ['/%73taff', '/staff/', '//staff', '/./staff', '/x/../staff']) check((await ask(s, u, { headers: { Cookie: mia3 } })).status >= 300, `H-39: ${u} is no way around a guard`);
  same((await ask(s, '/_lyn/%73tudio', { headers: { Host: 'other.example' } })).status >= 400, true, 'H-39: nor around Studio\'s');

  // ---- H-29, H-36: uploads ----
  const form = (name, content, type = 'image/png') => `--b\r\nContent-Disposition: form-data; name="field"\r\n\r\nv\r\n--b\r\nContent-Disposition: form-data; name="f"; filename="${name}"\r\nContent-Type: ${type}\r\n\r\n${content}\r\n--b--\r\n`;
  const up = (body, type = 'multipart/form-data; boundary=b') => ask(s, '/api/upload', { method: 'POST', headers: { 'Content-Type': type }, body });
  for (const name of ['../../page.html', 'page.html', 'page.svg']) {
    const got = await up(form(name, '<html><script>1</script></html>'));
    check(got.status === 200 && got.json.field === 'v' && !/[/\\]/.test(got.json.name), `H-29: ${name}: the name of an upload has no folder`, got.text);
    same([got.json.kept, (await ask(s, got.json.url)).status], [false, 404], `H-29: ${name}: a page isn't kept`);
  }
  const PNG = '\x89PNG\r\n\x1a\n' + '\0'.repeat(30);
  for (const [name, content, type] of [['a.png', PNG, 'image/png'], ['a.txt', 'plain', 'text/plain'], ['written.html', '', '']]) {
    const got = content ? await up(form(name, content, type)) : { json: { url: (await rpc(s, 'Actions.keepPage')).json.result, kept: true } };
    check(got.json?.kept === true, `H-29: ${name} is kept`, got.text);
    if (content) same([got.json.name, got.json.mime, got.json.size], [name, type, content === PNG ? got.json.size : 5], `H-29: ${name}: its name, and its type by its content`);
    const f = got.json?.url ? await ask(s, got.json.url) : { headers: {} };
    check(f.status === 200 && f.headers['x-content-type-options'] === 'nosniff' && (/attachment/.test(f.headers['content-disposition']) || !/html|svg|xml/.test(f.headers['content-type'])), `H-29: ${name}: what somebody uploaded is no page of this site`, [f.status, f.headers]);
    check(f.status && (await ask(s, got.json.url.replace(/(sig|s|signature)=[^&]*/, '$1=x'))).status >= 400, `H-29: ${name}: and has an address only with the signature`);
  }
  for (const [what, body, type] of [['a boundary that is missing', form('a', 'b'), 'multipart/form-data'], ['an end that is missing', '--b\r\nContent-Disposition: form-data; name="f"; filename="a"\r\n\r\nxyz'], ['nothing', ''], ['no name', '--b\r\n\r\nx\r\n--b--'], ['a very long boundary', form('a', 'b'), `multipart/form-data; boundary=${'b'.repeat(5000)}`],
    ['20000 parts', '--b\r\nContent-Disposition: form-data; name="a"\r\n\r\n1\r\n'.repeat(20000) + '--b--']]) {
    const t = Date.now(), r = await up(body, type);
    check([200, 400, 413, 422].includes(r.status) && Date.now() - t < 3000, `H-36: a form with ${what}`, `${r.status} ${Date.now() - t} ms`);
  }

  // ---- H-02: errors while developing ----
  check((await ask(s, '/broken')).text.includes('secret detail'), 'while developing the page says what went wrong', (await ask(s, '/broken')).text.slice(0, 400));
  check(!(await ask(s, '/broken', { headers: { 'X-Forwarded-For': '203.0.113.9' } })).text.includes('secret detail'), 'H-02: but to the developer only');
  same([(await ask(s, '/')).text.includes('id="dev">dev<'), (await ask(s, '/', { headers: { 'X-Forwarded-For': '203.0.113.9' } })).text.includes('id="dev">live<')], [true, true], 'Auth.is_dev! is for the developer only');
} finally { await s.stop(); }

// ---- on a live site ----
const PROD = { LYN_ENV: 'production', LYN_JOBS: 'off' };
const refused = await run(['serve', dir, '--port', '0'], { env: { ...PROD, APP_KEY: '' } });
check(refused.code !== 0 && /APP_KEY/.test(refused.out), 'production does not start without a key', refused.out);
const weak = await run(['serve', dir, '--port', '0'], { env: { ...PROD, APP_KEY: 'dev-secret' } });
check(weak.code !== 0 && /APP_KEY/.test(weak.out), 'nor with a short one', weak.out);
const KEY = { ...PROD, APP_KEY: KEYTEXT };
s = await serve(dir, { env: { ...KEY, LYN_ADMIN_TOKEN: TOKEN } });
try {
  for (const [url, want] of [['/_lyn/admin/api/schema', 401], ['/_lyn/admin/api/docs', 401], ['/_lyn/admin/api/rbac', 401], ['/_lyn/studio', 404], ['/_lyn/studio/api/db/rows?table=users', 404], ['/_lyn/studio/api/graph', 404], ['/_lyn/hmr', 403]]) same((await ask(s, url, { headers: JSON_ADMIN })).status, want, `${url} in production`);
  for (const id of [undefined, '1']) { const r = await post(s, '/_lyn/admin/api/dev-login', { id }, JSON_ADMIN); same([r.status, r.cookie], [403, ''], 'dev-login in production'); }
  same((await ask(s, '/_lyn/admin/api/schema', { headers: { ...JSON_ADMIN, 'X-Lyn-Admin-Token': TOKEN } })).status, 200, 'the token opens the console');
  for (const t of ['', TOKEN.slice(0, -1), TOKEN + 'x', TOKEN.toUpperCase()]) same((await ask(s, '/_lyn/admin/api/schema', { headers: { ...JSON_ADMIN, 'X-Lyn-Admin-Token': t } })).status, 401, 'another token does not');
  for (const [id, want] of [[1, 200], [3, 403], [4, 403], [5, 403], [6, 403]]) same((await ask(s, '/_lyn/admin/api/schema', { headers: { ...JSON_ADMIN, Cookie: await as(s, id) } })).status, want, `in production the console is for administrators: account ${id}`);

  // the console's own sign-in page
  const enter = (email, password) => post(s, '/_lyn/admin/api/login', { email, password }, JSON_ADMIN);
  const open = async cookie => (await ask(s, '/_lyn/admin/api/schema', { headers: { ...JSON_ADMIN, Cookie: cookie } })).status;
  const guestPage = await ask(s, '/_lyn/admin'), memberPage = await ask(s, '/_lyn/admin', { headers: { Cookie: await as(s, 3) } });
  check(guestPage.status === 200 && /type="password"/.test(guestPage.text) && !/api\/invoke/.test(guestPage.text), 'a guest gets the sign-in page at the address of the console', guestPage.text.slice(0, 300));
  check(memberPage.status === 403 && /Access Denied/.test(memberPage.text), 'a member is told why not', memberPage.text.slice(0, 300));
  const loginPage = await ask(s, '/_lyn/admin/login');
  check(loginPage.status === 200 && !/Ann|ann@/.test(loginPage.text), 'the sign-in page names no account');
  const a = await enter('ann@x.y', 'right-password');
  same([a.status, await open(a.cookie)], [200, 200], 'an administrator signs in there');
  check(!/password|scrypt|pbkdf|TOKEN-/.test(a.text), 'the answer holds no password', a.text);
  same([(await enter('max@x.y', 'right-password')).status, (await enter('ann@x.y', 'wrong')).status, (await enter('nobody@x.y', 'wrong')).status], [403, 401, 401], 'a manager or a wrong password does not');
  const sqlp = q => run(['-batch', path.join(dir, 'database/app.sqlite'), '.timeout 5000', q], { bin: 'sqlite3' });
  await sqlp("UPDATE users SET role='member' WHERE id=1");
  same(await open(a.cookie), 403, 'who is no administrator any more is out at once');
  await sqlp("UPDATE users SET role='admin' WHERE id=1");
  const tries = [];
  for (let i = 0; i < 10; i++) tries.push((await enter('ann@x.y', 'guess' + i)).status);
  check(tries.at(-1) === 429, 'guessing passwords is slowed down', tries);

  const r = await rpc(s, 'Actions.signInAs', [3]);
  check(/Secure/i.test(r.headers['set-cookie']?.join()), 'the cookie is Secure in production');
  const home = await ask(s, '/');
  check(!/hmr/.test(home.text) && home.headers['strict-transport-security'] && home.headers['x-content-type-options'] === 'nosniff' && home.headers['x-frame-options'] === 'DENY', 'no development code on a page, and the security headers', home.headers);
} finally { await s.stop(); }
let envAdmin;
s = await serve(dir, { env: { ...KEY, LYN_ADMIN_TOKEN: 'short', LYN_ADMIN_PASSWORD: 'the-operator-password' } });
try {
  same((await ask(s, '/_lyn/admin/api/schema', { headers: { ...JSON_ADMIN, 'X-Lyn-Admin-Token': 'short' } })).status, 401, 'a short token never opens it');
  same((await post(s, '/_lyn/admin/api/login', { email: 'admin', password: 'not-it' }, JSON_ADMIN)).status, 401, 'LYN_ADMIN_PASSWORD: a wrong one');
  envAdmin = await post(s, '/_lyn/admin/api/login', { email: 'admin', password: 'the-operator-password' }, JSON_ADMIN);
  same([envAdmin.status, (await ask(s, '/_lyn/admin/api/schema', { headers: { ...JSON_ADMIN, Cookie: envAdmin.cookie } })).status, (await rpc(s, 'Actions.forAdmin', [], envAdmin.cookie)).status], [200, 200, 401], 'the right one opens the console, and no account of the app');
} finally { await s.stop(); }
s = await serve(dir, { env: { ...KEY, LYN_ADMIN_PASSWORD: 'a-new-operator-password' } });
try { same((await ask(s, '/_lyn/admin/api/schema', { headers: { ...JSON_ADMIN, Cookie: envAdmin.cookie } })).status, 401, 'another LYN_ADMIN_PASSWORD ends the sessions made with the old one'); } finally { await s.stop(); }

// ---- files that may not be served ----
fs.mkdirSync(path.join(dir, 'public'), { recursive: true });
fs.writeFileSync(path.join(dir, '.env'), 'SECRET_IN_ENV=1\n');
fs.writeFileSync(path.join(dir, 'public/.hidden'), 'HIDDEN');
fs.writeFileSync(path.join(dir, 'public/ok.txt'), 'OK');
fs.symlinkSync(path.join(dir, '.env'), path.join(dir, 'public/link.txt'));
s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  same((await ask(s, '/ok.txt')).text, 'OK', 'a public file');
  for (const u of ['/.env', '/../.env', '/%2e%2e/.env', '/..%2f.env', '/.hidden', '/link.txt', '/%2ehidden', '/ok.txt%00.html', '/lyn.json', '/database/app.sqlite', '/ui/Start.lynroc', '/.lyn-cache/app-key', '/_lyn/../.env', '/_lyn/assets/../../lyn.json', '/%252e%252e/.env'])
    { const r = await ask(s, u); check(r.status >= 400 && !/SECRET_IN_ENV|HIDDEN|SQLite/.test(r.text), `not served: ${u}`, `${r.status} ${r.text.slice(0, 60)}`); }
} finally { await s.stop(); }



// ---- In production: errors, the log ----
s = await serve(dir, { env: KEY });
{
  const broken = await ask(s, '/broken');
  same([broken.status, broken.text.includes('secret detail')], [500, false], 'H-02: production doesn\'t say why');
  for (const f of ['fails', 'sql']) { const r = await rpc(s, `Actions.${f}`); same([r.status, /secret.detail/.test(r.text)], [500, false], `H-02: nor does a function: ${f}`); }
  check(s.log.includes('secret detail') && s.log.includes('secret_detail'), 'H-02: the log does', s.log.slice(-300));
  same((await ask(s, '/')).text.includes('id="dev">live<'), true, 'Auth.is_dev! is false');
  const log = await ask(s, '/x%0a2026-01-01%20forged%1b[31m');
  check(log.status >= 400 && !/^2026-01-01 forged/m.test(s.log) && !s.log.includes('\x1b'), 'H-40: a visitor writes no lines into the log');
}
await s.stop();

// ---- Behind a proxy that the app names ----
s = await serve(dir, { env: { ...KEY, LYN_TRUSTED_PROXIES: '127.0.0.1', TRUSTED_PROXIES: '127.0.0.1' } });
{
  const from = async h => (await rpc(s, 'Actions.address', [], '', h)).json?.result;
  same(await from({ 'X-Forwarded-For': '198.51.100.7, 203.0.113.9' }), '203.0.113.9', 'H-12: the address that the proxy saw, not the one the visitor wrote');
  same(await from({}), '127.0.0.1', 'H-12: without the header the connection\'s');
  same((await rpc(s, 'Actions.openOne', [], '', { Host: 'shop.example', Origin: 'https://shop.example', 'X-Forwarded-For': '203.0.113.9', 'X-Forwarded-Proto': 'https' })).status, 200, 'H-07: the site\'s own address behind the proxy is no other site');
}
await s.stop();

// ---- H-47: a limit holds when all come at once; H-30: files that are for their owner only ----
s = await serve(dir);
const rush = await Promise.all(Array.from({ length: 30 }, () => ask(s, '/busy')));
same(rush.filter(r => r.status === 200).length, 3, 'H-47: thirty at once: three get in');
const mode = f => (fs.statSync(path.join(dir, f)).mode & 0o777).toString(8);
const kept = fs.readdirSync(path.join(dir, 'database')).filter(f => /sqlite(-wal|-shm)?$/.test(f));
same([kept.length > 0, ...new Set(kept.map(f => mode(`database/${f}`)))], [true, '600'], 'H-30: only its owner reads the database');
await s.stop();

// ---- From the network, while developing ----
const LAN = Object.values(os.networkInterfaces()).flat().find(a => !a.internal && a.family === 'IPv4')?.address;
if (LAN) {
  s = await serve(dir, { args: ['--host', '0.0.0.0'] });
  same((await ask(s, '/', { from: LAN })).status, 200, 'the app answers the network');
  for (const u of ['/_lyn/studio', '/_lyn/studio/api/overview', '/_lyn/admin']) same((await ask(s, u, { from: LAN })).status, 403, `H-01: ${u} doesn't`);
  same((await ask(s, '/_lyn/admin/api/dev-login', { from: LAN, method: 'POST', headers: JSON_ADMIN, body: '{"id":"1"}' })).status, 403, 'H-01: nor does signing in without a password');
  await s.stop();
} else console.log('  this computer has no address in a network: requests from there are LEFT OUT');

// ---- what isn't understood is refused, not ignored ----
for (const [what, above, message] of [['a permission nobody has', '@Permission("nobody.has.this")', /nobody\.has\.this/], ['an unknown guard', '@Middleware("admin")', /Middleware/]]) {
  const r = await run(['check', app('security-refused', { 'ui/pages/index.lynroc': page('Index', '/', [above]) })]);
  check(r.code !== 0 && message.test(r.out), what, r.out);
}
// ---- H-32 to H-35, H-52: the project itself ----
{
  const read = f => fs.readFileSync(path.join(ROOT, f), 'utf8');
  const files = (await run(['-C', ROOT, 'ls-files', '--cached', '--others', '--exclude-standard'], { bin: 'git' })).out.trim().split('\n').filter(f => !f.startsWith('old/') && fs.existsSync(path.join(ROOT, f)));
  check(files.length > 100 && !files.some(f => /(^|\/)\.env($|\.)(?!example)/.test(f) || /\.(sqlite|pem|key)$/.test(f)), 'H-33: no secrets and no databases among the files', files.filter(f => /\.env|sqlite|pem|key$/.test(f)));
  for (const f of ['.env', 'examples/board/.env', 'examples/board/database/app.sqlite']) check((await run(['-C', ROOT, 'check-ignore', '-q', f], { bin: 'git' })).code === 0, `H-33: git leaves ${f} out`);
  for (const f of ['runtime/dist/lyn.js', 'runtime/new/default/ui/pages/index.lynroc', 'src/main.c', 'platform/Val.roc', '.env.example']) check((await run(['-C', ROOT, 'check-ignore', '-q', f], { bin: 'git' })).code === 1, `and not ${f}`);
  check(/^\.env$/m.test(read('runtime/new/common/gitignore')), 'H-33: a new project keeps .env out of git');
  const home = files.filter(f => !/\.(png|svg|o)$/.test(f) && /\/(Users|home)\/[a-z]|\/Volumes\//.test(read(f)) && !/^tests\/test_security/.test(f));
  same(home, [], 'no paths of the computer it was written on');
  const flow = read('.github/workflows/tests.yml');
  check([...flow.matchAll(/uses: (\S+)/g)].every(([, a]) => /@[0-9a-f]{40}$/.test(a)), 'H-34: the workflow names its actions by commit');
  check(/persist-credentials: false/.test(flow) && /^permissions:\n  contents: read$/m.test(flow) && !/github\.event|secrets\./.test(flow), 'H-34: it may only read');
  check((flow.match(/sha256: [0-9a-f]{64}/g) || []).length === (flow.match(/- os:/g) || []).length && /shasum -a 256 -c/.test(flow) && /npm ci --ignore-scripts/.test(flow), 'H-52: and checks the Roc it loads');
  check(/github-actions/.test(read('.github/dependabot.yml')) && /npm/.test(read('.github/dependabot.yml')), 'H-35: updates are proposed');
  check(/Report a vulnerability/.test(read('SECURITY.md')), 'H-32: how to report a problem');
  same([Object.keys(JSON.parse(read('package.json')).dependencies || {}), Object.keys(JSON.parse(read('package.json')).devDependencies)], [[], ['jsdom']], 'H-35: nothing from elsewhere at run time');
}
done('security');
