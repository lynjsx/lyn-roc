// The other places of the cache, bodies in chunks, and who may what when the code or the Admin Console changes it.
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';
import { app, ask, check, done, raw, rpc, same, serve, sleep, view } from './lib.mjs';

const code = grants => `# @Init
start! : {} => {}
start! = |{}| {
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT, role TEXT)", [])
    _ = Db.exec!("INSERT OR IGNORE INTO users VALUES (1,'Ann','writer'),(2,'Mia','guest'),(3,'Bea','admin')", [])
    ${grants}
}

# @Rpc
# @Public
enter! : I64 => {}
enter! = |id| Auth.login!(Db.one!("SELECT * FROM users WHERE id = ?", [Lyn.int(id)]))

# @Rpc
# @Permission("notes.read", label="Read notes", group="Notes")
read! : {} => Str
read! = |{}| "read"

# @Rpc
# @Permission("notes.write")
write! : {} => Str
write! = |{}| "written"

# @Rpc
# @Public
cache! : Str, Val, I64 => Val
cache! = |key, v, seconds| {
    old = Cache.get!(key)
    if v.is_null() { Cache.del!(key) } else { Cache.set!(key, v, seconds) }
    old
}

# @Route("POST", "/api/echo")
# @Public
echo! : {} => Val
echo! = |{}| Http.body!({})
`;
const both = 'Auth.grant!("writer", ["notes.read", "notes.write"])';
const dir = app('drivers', { 'ui/A.lynroc': code(both), 'ui/pages/index.lynroc': view('Index', '', '<p>hi</p>', '# @Page("/")') }, { database: 'database/app.sqlite' });

/** Redis as far as the cache speaks to it: SET (with EX), GET, DEL. Lengths are believed, not line ends. */
const kept = new Map(), said = [];
let broken = '';
const words = d => {
  const out = [];
  for (let at = d.indexOf('$'); at >= 0 && at < d.length;) {
    const line = d.indexOf('\r\n', at), n = Number(d.subarray(at + 1, line));
    out.push(d.subarray(line + 2, line + 2 + n).toString());
    at = line + 4 + n;
  }
  return out;
};
const redis = net.createServer(c => c.on('error', () => {}).on('data', d => {
  const w = words(d);
  said.push(w);
  if (broken) { c.end(broken); return; }
  if (w[0] === 'SET') { kept.set(w[1], w[2]); c.write('+OK\r\n'); }
  if (w[0] === 'GET') c.write(kept.has(w[1]) ? `$${Buffer.byteLength(kept.get(w[1]))}\r\n${kept.get(w[1])}\r\n` : '$-1\r\n');
  if (w[0] === 'DEL') c.write(`:${+kept.delete(w[1])}\r\n`);
}));
await new Promise(r => redis.listen(0, '127.0.0.1', r));

for (const [driver, env] of [['file', {}], ['redis', { REDIS_HOST: '127.0.0.1', REDIS_PORT: String(redis.address().port) }]]) {
  const s = await serve(dir, { env: { CACHE_DRIVER: driver, ...env } });
  const cache = async (...a) => (await rpc(s, 'A.cache', a)).json?.result, key = '../a b\r\nDEL x';
  same([await cache(key, { b: 1, a: ['é'] }, 60), await cache(key, 'x', 60), await cache(key, null, 0), await cache(key, null, 0)], [null, { b: 1, a: ['é'] }, 'x', null], `cache in ${driver}: kept, replaced, taken away; a key is only a key`);
  if (driver === 'file') {
    await cache('short', 1, 1);
    const files = fs.readdirSync(path.join(dir, '.lyn-cache/data'));
    check(files.length === 1 && files.every(f => /^[0-9a-f]{64}\.cache$/.test(f) && !(fs.statSync(path.join(dir, '.lyn-cache/data', f)).mode & 0o077)), 'cache in files: names that are hashes, for the own account only', String(files));
    await sleep(2100);
    same(await cache('short', null, 0), null, 'cache in files: too old is gone');
  } else {
    same(said[1], ['SET', `lyn:cache:${key}`, '{"b":1,"a":["é"]}', 'EX', '60'], 'cache in Redis: whole texts, with an end');
    for (broken of ['-ERR no\r\n', '$5\r\nab', '$99999999999\r\n', 'nonsense', '$2\r\n{]\r\n']) same(await cache('k', null, 0), null, `cache in Redis: ${JSON.stringify(broken)} is no value`);
    broken = '';
  }
  same((await ask(s, '/')).status, 200, `cache in ${driver}: the server goes on`);
  await s.stop();
}
redis.close();

{ // ---- Bodies in chunks ----
  const s = await serve(dir);
  const P = 'POST /api/echo HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\nConnection: close\r\n', T = `${P}Transfer-Encoding: chunked\r\n\r\n`;
  const answer = async bytes => { const t = (await raw(s, bytes)).text; return [t.slice(9, 12), t.slice(t.indexOf('\r\n\r\n') + 4)]; };
  same(await answer(`${T}8\r\n{"a":"xy\r\nA;note=1\r\n","b":[1,2\r\n2\r\n]}\r\n0\r\nX-After: 1\r\n\r\n`), ['200', '{"a":"xy","b":[1,2]}'], 'H-06: a body in chunks, with what may stand behind them');
  for (const [what, body, want] of [['a chunk that is longer than it says', '2\r\n{}}\r\n0\r\n\r\n', '400'], ['a size of nine digits', '000000002\r\n{}\r\n0\r\n\r\n', '413'], ['a chunk of 256 MB', 'FFFFFFF\r\n{}', '413'], ['a size that is no number', '2x\r\n{}\r\n0\r\n\r\n', '400'],
    ['no size', '\r\n{}\r\n0\r\n\r\n', '400'], ['a space before the size', ' 2\r\n{}\r\n0\r\n\r\n', '400'], ['a line that ends without a return', '2\n{}\r\n0\r\n\r\n', '400'], ['lines behind it without an end', `2\r\n{}\r\n0\r\n${'X: 1\r\n'.repeat(40)}\r\n`, '400']])
    same((await answer(T + body))[0], want, `H-06: ${what}`);
  const big = 'a'.repeat(60000);
  same((await answer(`${T}${`EA60\r\n${big}\r\n`.repeat(20)}0\r\n\r\n`))[0], '413', 'H-06: chunks that are too much together');
  const slow = await raw(s, `${P}Expect: 100-continue\r\nContent-Length: 2\r\n\r\n`, 500);
  check(slow.text.startsWith('HTTP/1.1 100 Continue\r\n\r\n'), 'a client that asks first is told to go on', slow.text);
  await s.stop();
}

{ // ---- Rights that the code gives and takes, and those of the Admin Console ----
  const may = async (s, id) => { const { cookie } = await rpc(s, 'A.enter', [id]); return [(await rpc(s, 'A.read', [], { cookie })).status, (await rpc(s, 'A.write', [], { cookie })).status]; };
  const boss = async s => { const r = await ask(s, '/_lyn/admin/api/dev-login', { method: 'POST', headers: { 'X-Lyn-Admin': '1', 'Content-Type': 'application/json' }, body: '{"id":"3"}' }); return r.cookie; };
  const admin = async (s, method, what, body) => { const r = await ask(s, `/_lyn/admin/api/rbac${what}`, { method, headers: { 'X-Lyn-Admin': '1', 'Content-Type': 'application/json', Cookie: await boss(s) }, body: body && JSON.stringify(body) }); return r.json ?? r.text; };
  let s = await serve(dir);
  same([await may(s, 1), await may(s, 2)], [[200, 200], [403, 403]], 'H-13: rights from the code');
  const role = (await admin(s, 'POST', '/roles', { name: 'Reader', permissions: ['notes.read'] })).role, group = (await admin(s, 'POST', '/groups', { name: 'Readers', roleIds: [role.id], memberIds: [2] })).group;
  const look = async q => { const r = await admin(s, 'GET', `/inspect?userId=2&check=${q}`); return [r.permissions, r.check?.allowed, r.groups.map(g => g.name)]; };
  same([await may(s, 2), await look('notes.read'), await look('notes.write')], [[200, 403], [['notes.read'], true, ['Readers']], [['notes.read'], false, ['Readers']]], 'a role given to a group in the Admin Console, and what it shows of the account');
  await s.stop();

  fs.writeFileSync(path.join(dir, 'ui/A.lynroc'), code('Auth.grant!("writer", ["notes.read"])\n    Auth.grant!("nobody", ["notes.write"])'));
  s = await serve(dir);
  same([await may(s, 1), await may(s, 2)], [[200, 403], [200, 403]], 'H-13: a right that the code gives no more is gone; those of the Admin Console stay');
  await admin(s, 'DELETE', '/groups', { id: group.id });
  same(await may(s, 2), [403, 403], 'a group is taken away');
  await admin(s, 'POST', '/groups', { name: 'Readers', roleIds: [role.id], memberIds: [2] });
  same((await may(s, 2))[0], 200, 'and made again');
  await admin(s, 'DELETE', '/roles', { id: role.id });
  same(await may(s, 2), [403, 403], 'a role is taken away');
  await s.stop();
}
done('drivers');
