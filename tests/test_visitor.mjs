// Studio, reloading, the open Admin Console and its quick sign-in are for the developer at this computer: not for the visitors of
// a tunnel (ngrok, cloudflared) or a proxy, which connects from 127.0.0.1 too. tests/run_visitor_tests.c has more ways to write
// the headers; here they go through a real `lynroc serve`.
// node tests/test_visitor.mjs
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { app, ask, check, done, rpc as call, run, same, serve, view } from './lib.mjs';

const rpc = (s, fn, args = [], cookie = '', headers = {}) => call(s, `Index.${fn}`, args, { cookie, headers });

const HOST = 'localhost:8080';
/** What reaches the app for visitors of a tunnel or proxy */
const TUNNELS = [
  ['its own name', { Host: 'abc.example-tunnel.dev', 'X-Forwarded-For': '203.0.113.9' }],
  ['its own name and nothing else', { Host: 'abc.example-tunnel.dev' }],
  ['a name that looks like an address', { Host: '127.evil.example' }],
  ['X-Forwarded-For', { Host: HOST, 'X-Forwarded-For': '203.0.113.9' }],
  ['a visitor who says 127.0.0.1', { Host: HOST, 'X-Forwarded-For': '127.0.0.1, 203.0.113.9' }],
  ['X_Forwarded_For', { Host: HOST, X_Forwarded_For: '203.0.113.9' }],
  ['X-Real-IP', { Host: HOST, 'X-Real-IP': '203.0.113.9' }],
  ['CF-Connecting-IP', { Host: '127.0.0.1:8080', 'CF-Connecting-IP': '203.0.113.9' }],
  ['True-Client-IP', { Host: HOST, 'True-Client-IP': '2001:db8::7' }],
  ['X-Client-IP', { Host: HOST, 'X-Client-IP': '203.0.113.9' }],
  ['X-Cluster-Client-IP', { Host: HOST, 'X-Cluster-Client-IP': '203.0.113.9' }],
  ['Fly-Client-IP', { Host: HOST, 'Fly-Client-IP': '203.0.113.9' }],
  ['X-Original-Forwarded-For', { Host: HOST, 'X-Forwarded-For': '127.0.0.1', 'X-Original-Forwarded-For': '203.0.113.9' }],
  ['Forwarded', { Host: HOST, Forwarded: 'for="127.0.0.1:, for="[2001:db8::7]:4711";proto=https' }],
  ['Forwarded, text after an address', { Host: HOST, Forwarded: 'for=127.0.0.1 203.0.113.9' }],
  ['X-Forwarded-Host', { Host: HOST, 'X-Forwarded-For': '127.0.0.1', 'X-Forwarded-Host': 'abc.example-tunnel.dev' }],
  ['two headers, the visitor\'s first', { Host: HOST, 'X-Forwarded-For': ['127.0.0.1', '203.0.113.9'] }],
  ['two headers, the visitor\'s last', { Host: HOST, 'X-Forwarded-For': ['203.0.113.9', '127.0.0.1'] }],
  ['a proxy that doesn\'t say for whom', { Host: HOST, 'X-Forwarded-Proto': 'https' }],
];
const AT_HOME = [
  ['localhost', { Host: HOST }], ['127.0.0.1', { Host: '127.0.0.1:80' }], ['[::1]', { Host: '[::1]:8080' }], ['shop.localhost', { Host: 'shop.localhost' }],
  ['a proxy of the developer\'s', { Host: HOST, 'X-Forwarded-For': '127.0.0.1', 'X-Forwarded-Host': HOST, 'X-Forwarded-Proto': 'http' }],
  ['two of them, and Forwarded', { Host: HOST, 'X-Forwarded-For': '::1, 127.0.0.1:9000', Forwarded: 'for="[::1]:4711"', Via: '1.1 local' }],
];
const LAN = Object.values(os.networkInterfaces()).flat().find(a => !a.internal && a.family === 'IPv4')?.address;

const dir = app('visitor', {
  'ui/pages/index.lynroc': view('Index', 'r = State.use!("r", "")\n    who = Lyn.get_str(Auth.user!({}), "name", "nobody")\n    what = if Auth.is_dev!({}) { "developer" } else { "visitor" }', `<main><p>[{who}] [{what}]</p>
        <button onClick={|| { _ = signIn!({})
            $r = address!({}) }}>{r}</button></main>`, '# @Page("/")') + `
# @Rpc
# @Public
signIn! : {} => Str
signIn! = |{}| {
    Auth.login!(Db.one!("SELECT * FROM users WHERE id = 1", []))
    "in"
}

# @Rpc
# @Public
address! : {} => Str
address! = |{}| Http.req!({}).get("ip").to_str()
`,
  'ui/Start.lynroc': `# @Init
start! : {} => {}
start! = |{}| {
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT, email TEXT, role TEXT)", [])
    _ = Db.exec!("INSERT OR IGNORE INTO users VALUES (1,'Ann','ann@x.y','admin'),(2,'Mia','mia@x.y','member')", [])
    {}
}
`,
}, { auth: { table: 'users' }, database: 'database/app.sqlite' });

const JSON_ADMIN = { 'X-Lyn-Admin': '1', 'Content-Type': 'application/json' };
let s;
const get = (url, headers = {}, cookie = '', more = {}) => ask(s, url, { headers: { ...headers, ...(cookie ? { Cookie: cookie } : {}) }, ...more });
const post = (url, body, headers = {}, cookie = '', more = {}) => get(url, { ...JSON_ADMIN, 'X-Lyn-Studio': '1', ...headers }, cookie, { method: 'POST', body: JSON.stringify(body), ...more });
const quick = (headers = { Host: HOST }, more = {}) => post('/_lyn/admin/api/dev-login', { id: '1' }, headers, '', more);
const listed = async (headers, more) => /"devAccounts":\[\{"id":"1"/.test((await get('/_lyn/admin/login', headers, '', more)).text);
/** Who the app thinks it is: Ann, Mia or nobody */
const who = async (cookie, headers = { Host: HOST }, more) => (await get('/', headers, cookie, more)).text.match(/\[(\w+)\] \[/)?.[1];
/** What the server answers to exactly these lines */
const raw = lines => new Promise((ok, fail) => {
  const c = net.connect(s.port, '127.0.0.1', () => c.write(Buffer.from([...lines, '', ''].join('\r\n'), 'latin1')));
  c.once('data', d => { ok(Number(String(d).split(' ')[1])); c.destroy(); });
  c.on('error', fail);
});
const START = { args: ['--host', '0.0.0.0'], env: { LYN_JOBS: 'off', LYN_ENV: 'development' } };
const DEV_ONLY = ['/_lyn/studio', '/_lyn/studio/api/overview', '/_lyn/studio/api/graph', '/_lyn/hmr', '/_lyn/admin', '/_lyn/admin/login'];

s = await serve(dir, START);
let older, login;
try {
  // ---- the tools ----
  for (const [what, h] of AT_HOME) {
    for (const url of DEV_ONLY) same((await get(url, h)).status, 200, `${url}, ${what}`);
    const page = await get('/', h);
    check(page.text.includes('[developer]') && page.text.includes('lyn-hmr'), `is_dev() and reloading, ${what}`, page.text.slice(0, 300));
    same([await listed(h), (await quick(h)).status], [true, 200], `quick sign-in, ${what}`);
    if (!LAN) continue;
    for (const url of DEV_ONLY) same((await get(url, h, '', { from: LAN })).status, 403, `${url}, ${what}, but from the network`);
    same([await listed(h, { from: LAN }), (await quick(h, { from: LAN })).status], [false, 403], `quick sign-in, ${what}, but from the network`);
  }
  for (const [what, h] of TUNNELS) {
    for (const url of DEV_ONLY) same((await get(url, h)).status, 403, `${url}, ${what}`);
    const page = await get('/', h), one = await quick(h);
    check(page.status === 200 && page.text.includes('[visitor]') && !page.text.includes('lyn-hmr'), `the app itself answers everybody, without the tools: ${what}`, page.text.slice(0, 300));
    same([await listed(h), one.status, one.cookie], [false, 403, ''], `no quick sign-in, ${what}`);
  }
  if (!LAN) console.log('  this computer has no address in a network: requests from there are LEFT OUT');
  const refusal = (await get('/_lyn/studio/api/overview', { Host: HOST, 'CF-Connecting-IP': '203.0.113.9' })).json;
  check(refusal?.error?.includes('(CF-Connecting-IP)'), 'a refusal says which header', refusal);

  // ---- what isn't text, isn't a header or comes in a strange way ----
  const GET = ['GET /_lyn/studio/api/overview HTTP/1.1'];
  for (const bytes of ['\xff\xfe', 'localhost\xff', '\xe2\x98', '<script>', 'a b', 'a'.repeat(30000)])
    for (const lines of [[`Host: ${bytes}`], ['Host: localhost', `X-Forwarded-For: ${bytes}`], ['Host: localhost', `Origin: http://${bytes}`], ['Host: localhost', `Sec-Fetch-Site: ${bytes}`], ['Host: localhost', `X-Forwarded-Host: ${bytes}`]])
      same(await raw([...GET, ...lines]), 403, `${lines.at(-1).slice(0, 40)}`);
  for (const lines of [['Host: localhost', 'X-Forwarded-For: 127.0.0.1,', ' 203.0.113.9'], ['Host: localhost', 'X-Forwarded-For: 127.0.0.1,', '\t2001:db8::7'], ['Host: localhost', 'X-Forwarded-For : 203.0.113.9'],
    ['Host: localhost', 'X-Forwarded-For: 127.0.0.1\0, 203.0.113.9'], ['Host: evil.example', 'Host: localhost'], []])
    same(await raw([...GET, ...lines]), 400, `not understood, so not answered: ${JSON.stringify(lines)}`);
  same(await raw(['GET /_lyn/studio/api/overview HTTP/1.0']), 403, 'no Host at all');
  same(await raw([...GET, 'Host: localhost', 'X-Forwarded-For:']), 200, 'an empty header says nothing');

  // ---- the session of a quick sign-in ----
  for (const [what, h] of [...TUNNELS, ...(LAN ? [['the network', { Host: HOST }, { from: LAN }]] : [])].map(([w, h, more]) => [w, h, more])) {
    const { cookie } = await quick();
    same([await who(cookie), await who(cookie, h, h.Host === HOST && what === 'the network' ? { from: LAN } : {}), await who(cookie)], ['Ann', 'nobody', 'nobody'], `it ends when it comes from elsewhere: ${what}`);
  }
  let { cookie } = await quick();
  same(await who(cookie, { Host: HOST, 'Sec-Fetch-Site': 'cross-site' }), 'Ann', 'a link on another site doesn\'t end it');
  const seen = (await post('/_lyn/studio/api/impersonation/start', { id: 2 }, { Host: HOST }, cookie)).cookie;
  same([await who(seen), await who(seen, { Host: HOST, 'X-Real-IP': '203.0.113.9' })], ['Mia', 'nobody'], 'nor does Studio\'s "sign in as" make it another kind of session');
  const start = (await post('/_lyn/studio/api/impersonation/start', { id: 2 }, { Host: HOST }, (await quick()).cookie)).cookie;
  const back = (await post('/_lyn/studio/api/impersonation/stop', {}, { Host: HOST }, start)).cookie;
  same([await who(back), await who(back, { Host: HOST, 'X-Real-IP': '203.0.113.9' })], ['Ann', 'nobody'], 'or going back');
  const alone = (await post('/_lyn/studio/api/impersonation/start', { id: 2 }, { Host: HOST })).cookie;
  same([await who(alone), (await post('/_lyn/studio/api/impersonation/stop', {}, { Host: HOST }, alone)).json?.currentUser], ['Mia', null], 'without a sign-in before it there is nobody to go back to');
  // the app's own sign-in in the same browser makes an ordinary session of it
  cookie = (await rpc(s, 'signIn', [], (await quick()).cookie, { Host: HOST })).cookie;
  same(await who(cookie, TUNNELS[0][1]), 'Ann', 'who signed in to the app itself is in from everywhere');
  login = cookie;
  older = (await quick()).cookie;
} finally { await s.stop(); }

// ---- sessions from before v0.3.1 don't say how they were made ----
const sql = q => run(['-batch', path.join(dir, 'database/app.sqlite'), '.timeout 5000', q], { bin: 'sqlite3' });
const quickToo = older;
s = await serve(dir, START);
try {
  same([await who(login), await who(quickToo)], ['Ann', 'Ann'], 'a restart ends no session');
  await sql("UPDATE lyn_sessions SET data = json_remove(data, '$._by') WHERE data LIKE '%\"login\"%'");
  same(await who(login), 'nobody', 'while developing an older session ends');
} finally { await s.stop(); }

// ---- LYN_ADMIN_PASSWORD, or its hash: the console asks everybody for it, at this computer too ----
const over = [];
const hash = 'pbkdf2$' + 'a'.repeat(40); // (no password has it: it only says that there is one)
for (const [what, set] of [['a password', { LYN_ADMIN_PASSWORD: 'the-operator-password' }], ['the hash of one', { LYN_ADMIN_PASSWORD_HASH: hash }]]) {
  s = await serve(dir, START);
  const before = (await quick()).cookie;
  over.push(before);
  await s.stop();
  s = await serve(dir, { ...START, env: { ...START.env, ...set, LYN_ADMIN_HOSTS: 'abc.example-tunnel.dev' } });
  try {
    same([await listed({ Host: HOST }), (await quick()).status, await who(before)], [false, 403, 'nobody'], `with ${what} there is no quick sign-in, and its sessions are over`);
    const page = await get('/_lyn/admin', { Host: HOST });
    for (const [where, h] of AT_HOME) same([(await get('/_lyn/admin/api/schema', { ...h, ...JSON_ADMIN })).status, (await get('/_lyn/admin/api/rbac', { ...h, ...JSON_ADMIN })).status, (await get('/_lyn/studio', h)).status], [401, 401, 200], `with ${what} the console asks the developer too, and Studio opens: ${where}`);
    check(page.text.includes('type="password"') && !page.text.includes('api/invoke'), `it shows the sign-in page, with ${what}`, page.text.slice(0, 200));
    for (const [where, h] of TUNNELS) check([401, 403].includes((await get('/_lyn/admin/api/schema', { ...h, ...JSON_ADMIN })).status) && (await quick(h)).status === 403, `and is closed to ${where}, with ${what}`);
    if (what !== 'a password') continue;
    const mine = await post('/_lyn/admin/api/login', { email: 'admin', password: 'the-operator-password' }, { Host: HOST });
    same([mine.status, (await get('/_lyn/admin/api/schema', { Host: HOST, ...JSON_ADMIN }, mine.cookie)).status], [200, 200], 'the password opens it here');
    const operator = await post('/_lyn/admin/api/login', { email: 'admin', password: 'the-operator-password' }, TUNNELS[0][1]);
    same([operator.status, (await get('/_lyn/admin/api/schema', { ...TUNNELS[0][1], ...JSON_ADMIN }, operator.cookie)).status, (await get('/_lyn/studio', TUNNELS[0][1], operator.cookie)).status], [200, 200, 403], 'through a tunnel whose name is allowed the password opens the console, and not Studio');
    same((await post('/_lyn/admin/api/login', { email: 'admin', password: 'the-operator-password' }, { ...TUNNELS[0][1], Host: 'xyz.example-tunnel.dev' })).status, 403, 'one whose name isn\'t allowed gets no sign-in');
  } finally { await s.stop(); }
}
s = await serve(dir, START);
try { same([await who(over[0]), await who(over[1])], ['nobody', 'nobody'], 'for good'); } finally { await s.stop(); }

// ---- trusted proxies say who a visitor is, not that it is the developer ----
if (LAN) {
  s = await serve(dir, { ...START, env: { ...START.env, TRUSTED_PROXIES: `127.0.0.1, ${LAN}` } });
  try {
    const h = { Host: HOST, 'X-Forwarded-For': '127.0.0.1' };
    same((await ask(s, '/_lyn/rpc', { method: 'POST', from: LAN, headers: { ...h, 'Content-Type': 'application/json', 'X-Lyn-Rpc': '1' }, body: '{"fn":"Index.address","args":[]}' })).json?.result, '127.0.0.1', 'the app believes the header');
    for (const url of DEV_ONLY) same((await get(url, h, '', { from: LAN })).status, 403, `${url} doesn't`);
    same([(await quick(h, { from: LAN })).status, (await quick(h)).status, (await quick({ ...h, 'X-Forwarded-For': '203.0.113.9' })).status], [403, 200, 403], 'nor does the quick sign-in');
  } finally { await s.stop(); }
}

// ---- on a live site ----
const PROD = { ...START, env: { LYN_JOBS: 'off', LYN_ENV: 'production', APP_KEY: 'k'.repeat(48) } };
s = await serve(dir, PROD);
try {
  for (const url of DEV_ONLY.slice(0, 4)) same((await get(url, { Host: HOST })).status, url === '/_lyn/hmr' ? 403 : 404, `${url} in production`);
  same([await listed({ Host: HOST }), (await get('/_lyn/admin/api/schema', { Host: HOST, ...JSON_ADMIN })).status], [false, 401], 'the console asks who it is');
  const { cookie } = await rpc(s, 'signIn');
  await sql("UPDATE lyn_sessions SET data = json_remove(data, '$._by')");
  same(await who(cookie), 'Ann', 'nobody has to sign in again after the update');
  await sql("UPDATE lyn_sessions SET data = json_set(data, '$._by', 'quick')");
  same([(await quick()).status, await who(cookie)], [403, 'nobody'], 'the session of a quick sign-in is nothing here');
} finally { await s.stop(); }
done('Visitors');
