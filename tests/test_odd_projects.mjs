// Projects with something missing, doubled or broken, accounts with other columns, and repositories of every form in the
// Online Explorer.   node tests/test_odd_projects.mjs
import fs from 'node:fs';
import path from 'node:path';
import { TMP, app, ask, check, done, freePort, hub, run, same, serve, view } from './lib.mjs';

const INDEX = view('Index', '', '<main><h1>Home</h1></main>', '# @Page("/")');
/** What runs at the start: statements of Roc */
const start = (...lines) => `# @Init\nstart! : {} => {}\nstart! = |{}| {\n    ${lines.join('\n    ')}\n    {}\n}\n`;
const DB = { database: 'database/app.sqlite', sources: ['app', 'ui'] };
const S = '/_lyn/studio/api/', A = '/_lyn/admin/api/';
const JSON_ = { 'Content-Type': 'application/json' };
let s;
const studio = (action, body, headers = {}) => ask(s, S + action, { method: body === undefined ? 'GET' : 'POST', headers: { 'X-Lyn-Studio': '1', ...JSON_, ...headers }, body: body === undefined ? undefined : JSON.stringify(body) });
const admin = (action, body, cookie = '', headers = {}) => ask(s, A + action, { method: body === undefined ? 'GET' : 'POST', headers: { 'X-Lyn-Admin': '1', ...JSON_, ...(cookie ? { Cookie: cookie } : {}), ...headers }, body: body === undefined ? undefined : JSON.stringify(body) });
const sql = (dir, ...q) => run(['-batch', path.join(dir, 'database/app.sqlite'), ...q], { bin: 'sqlite3' });
const github = hub('odd'), env = { ...github.env, LYN_JOBS: 'off' };

// ---------------------------------------------------------------------------------------------------------------------
// lynroc clear takes only what lynroc made
// ---------------------------------------------------------------------------------------------------------------------
const mixed = app('odd-clear', { 'ui/pages/index.lynroc': INDEX, 'var/cache/mine.txt': 'mine' }, { cache: 'var/cache' });
await run(['build', mixed]);
fs.mkdirSync(path.join(mixed, 'var/cache/studio-demos/x'), { recursive: true });
const there = fs.readdirSync(path.join(mixed, 'var/cache'));
same([(await run(['clear', mixed])).code, there.includes('gen') || there.includes('bin'), fs.readdirSync(path.join(mixed, 'var/cache')).filter(f => f !== 'dev-key')], [0, true, ['mine.txt']], 'a cache folder that the app shares');
const own = app('odd-clear-own', { 'ui/pages/index.lynroc': INDEX });
await run(['build', own]);
same([fs.existsSync(path.join(own, '.lyn-cache')), (await run(['clear', own])).code, fs.existsSync(path.join(own, '.lyn-cache'))], [true, 0, false], 'its own is deleted whole');
const target = path.join(TMP, 'odd-clear-target');
fs.mkdirSync(target, { recursive: true });
fs.writeFileSync(path.join(target, 'keep'), 'x');
fs.mkdirSync(path.join(own, '.lyn-cache/gen'), { recursive: true });
fs.symlinkSync(target, path.join(own, '.lyn-cache/gen/link'));
same([(await run(['clear', own])).code, fs.existsSync(path.join(target, 'keep')), fs.existsSync(path.join(own, '.lyn-cache'))], [0, true, false], 'a link in it is deleted, not what it points at');
check((await run(['clear', path.join(TMP, 'odd-nowhere')])).code !== 0, 'a folder that isn\'t there');

// ---------------------------------------------------------------------------------------------------------------------
// An app without a lyn.json, a database file, pages, or anything: the pages of Studio and the console still work
// ---------------------------------------------------------------------------------------------------------------------
const bare = path.join(TMP, 'odd-bare');
fs.rmSync(bare, { recursive: true, force: true });
fs.mkdirSync(bare);
fs.writeFileSync(path.join(bare, 'lyn.json'), '{}');
const empty = await run(['check', bare]);
check(empty.code !== 0 && empty.out.includes('There is no .lynroc or .lroc file in this project'), 'an empty folder is no app', empty.out);
fs.writeFileSync(path.join(bare, 'One.lynroc'), 'one = 1\n');
s = await serve(bare, { env });
try {
  const seen = {};
  for (const a of ['overview', 'graph', 'routes', 'services', 'middlewares', 'impersonation', 'db/tables', 'migrations', 'queue', 'cache', 'profiler', 'ui/catalog', 'diagnostics']) { const r = await studio(a); seen[a] = r.json; same([a, r.status, typeof r.json], [a, 200, 'object'], `next to nothing: ${a}`); }
  same([seen.overview.pagesCount, seen.migrations.migrations, seen.impersonation.accounts, seen.graph.components, seen.diagnostics.problems], [0, [], [], [], []], 'nothing, not an error');
  const none = initialized => ({ connected: true, initialized, stats: { pending: 0, delayed: 0, reserved: 0, failed: 0, queues: {} }, jobs: [], failed: [], progress: [] });
  same(seen.queue, none(true), 'a queue that nobody has used');
  same([(await studio('db/query', { sql: 'DROP TABLE lyn_jobs', allowWrite: true })).status, (await studio('queue')).json], [200, none(false)], 'and one whose table somebody has dropped');
  same([(await studio('queue/work', {})).status, (await studio('migrations/run', {})).status, (await studio('env/reveal', { key: 'APP_KEY' })).status], [200, 200, 404], 'actions on nothing');
  same([(await studio('ui/nothing')).status, (await studio('nothing')).status, (await admin('nothing')).status], [404, 404, 404], 'actions that aren\'t there');
  for (const site of ['same-site', 'cross-site', 'junk']) same([(await studio('env/reveal', { key: 'A' }, { 'Sec-Fetch-Site': site })).status, (await admin('schema', undefined, '', { 'Sec-Fetch-Site': site })).status], [403, 403], `from ${site}`);
  same([(await studio('overview', undefined, { 'Sec-Fetch-Site': 'same-origin' })).status, (await admin('schema', undefined, '', { 'Sec-Fetch-Site': 'none' })).status], [200, 200], 'its own page');
  const schema = (await admin('schema')).json;
  same([(await admin('rbac')).status, Array.isArray(schema.groups)], [200, true], 'the console without accounts');
} finally { await s.stop(); }
const noPages = app('odd-no-pages', { 'ui/jobs.lynroc': `# @Route("GET", "/hi")\nhi! : {} => Str\nhi! = |{}| "hi"\n` }, { ...DB, pages: false });
s = await serve(noPages, { env });
try {
  same([(await studio('overview')).json.pagesCount, (await ask(s, '/hi')).status, (await studio('ui/crud', { model: 'Thing', fields: 'name:string' })).status], [0, 200, 422], '"pages": false');
  check(!fs.existsSync(path.join(noPages, 'ui/pages')), 'and no page is written there');
} finally { await s.stop(); }

/* The key column is "member_id", and the table has a column "id" that is something else; one account has no key */
const cards = app('odd-two-ids', { 'ui/pages/index.lynroc': INDEX, 'app/Start.lynroc': start(
  '_ = Db.exec!("CREATE TABLE IF NOT EXISTS members (id TEXT, member_id INTEGER UNIQUE, name TEXT, email TEXT, role TEXT, password TEXT)", [])',
  `if Db.one!("SELECT 1 AS n FROM members", []).is_null() {
        _ = Db.exec!("INSERT INTO members VALUES ('card-9', 7, 'Ada', 'ada@example.com', 'admin', ?), ('7', 8, 'Bob', 'bob@example.com', 'member', ?)", [Lyn.str(Auth.hash_password!("the right one")), Lyn.str(Auth.hash_password!("another one"))])
        _ = Db.exec!("INSERT INTO members VALUES ('9', NULL, 'Nobody', 'no@example.com', 'admin', '')", [])
    }`) }, { ...DB, auth: { table: 'members', id: 'member_id' } });
s = await serve(cards, { env });
try {
  same((await studio('impersonation')).json.accounts.map(u => [u.id, u.name]), [[7, 'Ada'], [8, 'Bob']], 'accounts are listed by the configured column');
  same((await studio('impersonation/start', { id: 7 })).json.currentUser?.name, 'Ada', 'the one that was meant is signed in');
  const signed = await admin('login', { email: 'ada@example.com', password: 'the right one' });
  const who = (await admin('schema', undefined, signed.cookie)).json;
  same([signed.status, ...['id', 'name'].map(k => String(who.user?.[k]))], [200, '7', 'Ada'], 'also with a password');
  same((await admin('rbac', undefined, signed.cookie)).json.users.map(u => [u.id, u.name]), [['7', 'Ada'], ['8', 'Bob']], 'and roles are given by it');
  const change = q => sql(path.join(TMP, 'odd-two-ids'), '.timeout 5000', q), bob = async () => { const r = await admin('login', { email: 'bob@example.com', password: 'another one' }); return [r.status, r.status === 200 ? (await admin('schema', undefined, r.cookie)).status : 0]; };
  same((await admin('rbac/roles', { name: 'Opener', permissions: ['admin.access'] }, signed.cookie)).status, 200, 'a role that opens the console');
  await change("INSERT INTO lyn_user_roles VALUES ('7', 'opener')");
  same(await bob(), [403, 0], 'given to account 7, it opens nothing to the one whose column "id" says 7');
  await change("INSERT INTO lyn_user_roles VALUES ('8', 'opener')");
  same(await bob(), [200, 200], 'given to account 8, it does');
} finally { await s.stop(); }

/* A database that can't be opened is an error with its name, not an app without one */
const locked = app('odd-db', { 'ui/pages/index.lynroc': INDEX, 'database/app.sqlite/keep': '' }, DB);
const cant = await run(['serve', locked, '--port', String(await freePort())], { timeout: 5000, env });
check(/The database .*app\.sqlite can't be opened/.test(cant.out), 'a database that is a folder', cant.out);

// ---------------------------------------------------------------------------------------------------------------------
// Accounts whose table has other columns, a table that can't be read, and names a page can't be called by
// ---------------------------------------------------------------------------------------------------------------------
const people = (name, column) => app(name, {
  '.env': 'APP_KEY=0123456789abcdef0123456789abcdef\nAPI_TOKEN=tok-12345678/x\n',
  'ui/pages/index.lynroc': INDEX,
  'app/Start.lynroc': start(
    `_ = Db.exec!("CREATE TABLE IF NOT EXISTS members (member_id INTEGER PRIMARY KEY, ${column} TEXT, role TEXT, password TEXT)", [])`,
    '_ = Db.exec!("CREATE TABLE IF NOT EXISTS \\"2024 totals\\" (id INTEGER PRIMARY KEY, amount REAL, note TEXT)", [])',
    '_ = Db.exec!("CREATE TABLE IF NOT EXISTS \\"\u2615\\" (id INTEGER PRIMARY KEY, amount REAL)", [])',
    '_ = Db.exec!("CREATE TABLE IF NOT EXISTS keyless (id TEXT, row_id TEXT, rowid TEXT, oid TEXT, _rowid_ TEXT, label TEXT)", [])',
    `if Db.one!("SELECT 1 AS n FROM members", []).is_null() {
        _ = Db.exec!("INSERT INTO members VALUES (7, 'ada@example.com', 'admin', ?)", [Lyn.str(Auth.hash_password!("the right one"))])
    }`),
  'ui/Forms.lynroc': '# @Admin(title="Send", type="form")\nsend_note! : Str => {}\nsend_note! = |_to| {}\n',
}, { ...DB, auth: { table: 'members', id: 'member_id' } });
for (const column of ['full_name', 'username', 'email']) {
  s = await serve(people(`odd-people-${column}`, column), { env });
  try {
    const list = (await studio('impersonation')).json.accounts;
    same(list.map(u => [u.id, u.name, 'password' in u]), [[7, 'ada@example.com', false]], `accounts with ${column} and member_id`);
    const cookie = (await admin('dev-login', { id: 7 })).cookie;
    same([(await admin('schema', undefined, cookie)).json.user?.name, (await studio('impersonation/start', { id: 7 })).json.currentUser?.id], ['ada@example.com', 7], 'sign-in and impersonation use that key');
    if (column !== 'full_name') continue;
    const dir = path.join(TMP, 'odd-people-full_name'), run_ = q => sql(dir, '.timeout 5000', q);
    /* Roles: all of a change is saved or nothing, and a role that the app gave directly is named so */
    same((await admin('rbac/roles', { name: 'Staff', permissions: ['reports.see'] }, cookie)).status, 200, 'a role');
    await run_("INSERT INTO lyn_user_roles VALUES ('7', 'staff')");
    same((await admin('rbac/inspect?userId=7', undefined, cookie)).json.roles.map(r => [r.slug, r.sources]), [['staff', ['direct assignment']]], 'that an account has without a group');
    await run_("CREATE TRIGGER full BEFORE INSERT ON lyn_role_permissions BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    const failed = await admin('rbac/roles', { name: 'Half', permissions: ['reports.see'] }, cookie);
    await run_('DROP TRIGGER full');
    await run_("CREATE TRIGGER full BEFORE INSERT ON lyn_role_permissions BEGIN SELECT RAISE(ABORT, 'app:S3cr/et@1@db.internal is down, tok-12345678/x'); END");
    const told = await admin('rbac/roles', { name: 'Half', permissions: ['reports.see'] }, cookie);
    await run_('DROP TRIGGER full');
    same([told.status, told.json.error], [500, 'Nothing was saved: ••••••••@db.internal is down, ••••••••'], 'and what the database says is told without secrets');
    await run_("INSERT INTO lyn_rbac_group_roles VALUES (77, 'staff')");
    same((await admin('rbac', undefined, cookie)).json.roles.map(r => [r.slug, r.groupIds, r.groupCount]), [['staff', [], 0]], 'a group that isn\'t there isn\'t listed');
    same([failed.status, /Nothing was saved.*the disk is full/.test(failed.json.error), (await admin('rbac', undefined, cookie)).json.roles.map(r => r.slug)], [500, true, ['staff']], 'nothing is left of a role that can\'t be saved');
    /* Sessions end: not used for long, or too old */
    for (const [what, old] of [['nobody has used for a year', 'seen = seen - 31536000'], ['is a year old', 'born = born - 31536000']]) {
      const c = (await admin('dev-login', { id: 7 })).cookie;
      const before = (await admin('schema', undefined, c)).status;
      await run_(`UPDATE lyn_sessions SET ${old}`);
      same([before, (await admin('schema', undefined, c)).status], [200, 401], `a session that ${what}`);
    }
    /* The same twice at once: one does it, the other hears that it is there */
    const both = async (a, b) => (await Promise.all([studio(a, b), studio(a, b)])).map(r => r.status).sort();
    same([await both('ui/add', { name: 'Card' }), await both('ui/crud', { model: 'Thing', fields: 'name:string' }), await both('ui/add', { name: 'Card', force: true })], [[200, 409], [200, 409], [200, 200]], 'two clicks on Add and Generate');
    same(fs.readdirSync(path.join(dir, 'database/migrations')).filter(f => /_create_things/.test(f)).length, 1, 'one migration');
    const ran = await Promise.all([studio('migrations/run', {}), studio('migrations/run', {})]);
    same([ran.map(r => r.status), ran.flatMap(r => r.json.applied).length], [[200, 200], 1], 'which runs once');
    /* A file that is a link to somewhere else */
    const away = path.join(TMP, 'odd-away.lynroc');
    fs.writeFileSync(away, 'mine');
    fs.symlinkSync(away, path.join(dir, 'ui/components/Badge.lynroc'));
    same([(await studio('ui/add', { name: 'Badge' })).status, (await studio('ui/add', { name: 'Badge', force: true })).status, fs.readFileSync(away, 'utf8')], [409, 200, 'mine'], 'is not written through');
    /* Someone changes the password: who signed in to the console before, is out */
    const last = (await admin('dev-login', { id: 7 })).cookie;
    await run_("UPDATE members SET password = 'another'");
    same((await admin('schema', undefined, last)).status, 401, 'another password ends the console session');
    same((await admin('dev-login', { id: 8 })).status, 403, 'one click for an account that is gone');
    /* Names */
    const made = async (model, more) => { const r = await studio('ui/crud', { model, ...more }); return [r.status, r.json.route, r.json.error]; };
    same(await made('2024 totals'), [200, '/table_2024_totals', null].map((x, i) => (i === 2 ? undefined : x)), 'a page for a table whose name starts with a digit');
    same(await made('\u2615'), [200, '/table', undefined], 'and for one without a letter');
    same((await made('members', { fields: 'nickname:string' }))[0], 422, 'fields that the table doesn\'t have');
    same((await made('members', { fields: 'FULL_NAME:string' }))[0], 200, 'its columns, however they are written');
    const keyless = await made('keyless');
    same(keyless[0], 422, `a table where every name of the row's key is a column: ${keyless[2]}`);
    same([(await run(['check', dir])).code], [0], 'the app with those pages compiles');
    /* A table of a module that this SQLite doesn't have */
    const ghost = await sql(dir, '.timeout 5000', '.dbconfig defensive off', 'PRAGMA writable_schema=ON; INSERT INTO sqlite_master (type, name, tbl_name, rootpage, sql) VALUES (\'table\', \'ghost\', \'ghost\', 0, \'CREATE VIRTUAL TABLE ghost USING no_such_module(a)\');');
    same(ghost.code, 0, `a virtual table is there: ${ghost.out}`);
  } finally { await s.stop(); }
}
s = await serve(path.join(TMP, 'odd-people-full_name'), { env });
try {
  const tables = (await studio('db/tables')).json, row = tables.tables?.find(t => t.name === 'ghost'), rows = await studio('db/rows?table=ghost');
  same([tables.connected, row?.rows, tables.tables?.some(t => t.name === 'members' && t.rows === 1)], [true, null, true], 'a table that can\'t be read doesn\'t hide the others');
  same([rows.status, rows.json], [500, { error: 'no such module: no_such_module' }], 'and says why');
} finally { await s.stop(); }

/* Without an accounts table: who the app signed in counts, with what its session says */
const loose = app('odd-loose', { 'ui/pages/index.lynroc': INDEX, 'ui/Forms.lynroc': `# @Rpc
# @Public
enter! : Str => {}
enter! = |role| Auth.login!(Lyn.obj([("id", Lyn.int(5)), ("username", Lyn.str("Bo")), ("role", Lyn.str(role))]))

# @Admin(title="Pick", type="form", fields='{"color": {"options": ["red", 5, {"value": 1, "label": "One"}, {"value": "x"}, {}]}, "size": {"options": {"s": "Small", "l": 2}}}')
pick! : Str, Str => {}
pick! = |_color, _size| {}
` }, DB);
s = await serve(loose, { env });
try {
  const enter = role => ask(s, '/_lyn/rpc', { method: 'POST', headers: { ...JSON_, 'X-Lyn-Rpc': '1' }, body: JSON.stringify({ fn: 'Forms.enter', args: [role] }) });
  const cookie = (await enter('admin')).cookie, schema = (await admin('schema', undefined, cookie)).json;
  same(schema.user, { id: 5, name: 'Bo', email: null, role: 'admin' }, 'who the session says');
  const pick = schema.items.find(i => i.fn === 'Forms.pick');
  same(pick?.params.map(f => f.options), [[{ value: 'red', label: 'red' }, { value: '5', label: '5' }, { value: '1', label: 'One' }, { value: 'x', label: 'x' }, { value: '', label: '' }], [{ value: 's', label: 'Small' }, { value: 'l', label: '2' }]], 'the choices of a field, however they are written');
} finally { await s.stop(); }

/* The cache in files: with their names, sizes and ends; what isn't an entry of it stays */
/* Tabs: one for each name, however it is written, and an address that no other has */
const GROUPS = ['R&D', 'R D', 'r&d', '\u8336', '\u7dd1\u8336', 'Docs', 'RBAC', 'overview', 'Users', 'USERS'];
const tabs = app('odd-tabs', { 'ui/pages/index.lynroc': INDEX, 'app/Start.lynroc': start('Lyn.admin_group!("R&D", "box", 1, "Research")', 'Lyn.admin_group!("users", "users", 2, "")'),
  'ui/Panels.lynroc': GROUPS.map((g, i) => `# @Admin(title="P${i}", group="${g}", type="action")\np${i}! : {} => I64\np${i}! = |{}| ${i}\n`).join('\n') }, DB);
s = await serve(tabs, { env });
try {
  const schema = (await admin('schema')).json;
  same(schema.groups.map(g => [g.name, g.slug, g.count, g.description]), [['R&D', 'r-d', 2, 'Research'], ['users', 'users', 2, ''], ['Docs', 'docs-2', 1, ''], ['overview', 'overview-2', 1, ''], ['R D', 'r-d-2', 1, ''], ['RBAC', 'rbac-2', 1, ''], ['\u7dd1\u8336', 'general', 1, ''], ['\u8336', 'general-2', 1, '']], 'every tab has its own address, and none takes one of the console\'s own');
  same(schema.items.every(i => schema.groups.some(g => g.slug === i.groupSlug && g.name.toLowerCase() === i.group.toLowerCase())), true, 'and each panel says which is its tab');
} finally { await s.stop(); }

/* The cache in files: with their names, sizes and ends; what isn't an entry of it stays */
const kept_ = app('odd-cache', { '.env': 'CACHE_DRIVER=file\n', 'ui/pages/index.lynroc': view('Index', `Cache.set!("tea <b>\\"\u2615/../x", Lyn.str("hush-value"), 600)
    Cache.set!("for ever", Lyn.int(5), 0)
    Cache.set!("gone", Lyn.int(5), 1)`, '<p>x</p>', '# @Page("/")') }, DB);
s = await serve(kept_, { env });
try {
  await ask(s, '/');
  const store = path.join(kept_, '.lyn-cache/data'), folder = fs.readdirSync(store, { recursive: true }).map(String), at = path.join(store, path.dirname(folder.find(f => f.endsWith('.cache'))));
  fs.writeFileSync(path.join(at, 'mine.txt'), 'mine');
  fs.writeFileSync(path.join(at, 'a'.repeat(64) + '.cache'), 'not JSON');
  await new Promise(r => setTimeout(r, 2100));
  const list = await studio('cache');
  same([list.json.store, list.json.listed, list.json.entries.map(e => [e.key, e.bytes, e.expiresAt === null]).sort((a, b) => b[1] - a[1])], ['file', true, [['tea <b>"\u2615/../x', 12, false], ['for ever', 1, true]]], 'the cache in files');
  check(!list.text.includes('hush-value'), 'never what is in it');
  same([(await studio('cache/forget', { key: 'for ever' })).json, (await studio('cache/forget', { key: 'for ever' })).json, (await studio('cache/forget', { key: '../../../lyn.json' })).json, fs.existsSync(path.join(kept_, 'lyn.json'))], [{ ok: true }, { ok: false }, { ok: false }, true], 'forget one, once; a path is a name like any other');
  same([(await studio('cache/flush', {})).json, (await studio('cache')).json.entries, fs.readdirSync(at)], [{ ok: true }, [], ['mine.txt']], 'and all of them');
} finally { await s.stop(); }

/* Many addresses that guess the password of one account: slowed down together, and the owner isn't locked out */
const live = app('odd-live', { 'ui/pages/index.lynroc': INDEX, 'app/Start.lynroc': start(
  '_ = Db.exec!("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, email TEXT, role TEXT, password_hash TEXT)", [])',
  `if Db.one!("SELECT 1 AS n FROM users", []).is_null() {
        _ = Db.exec!("INSERT INTO users VALUES (1, 'ada@example.com', 'admin', ?)", [Lyn.str(Auth.hash_password!("the right one"))])
    }`) }, { ...DB, auth: { table: 'users' } });
s = await serve(live, { env: { ...env, APP_KEY: 'k'.repeat(48), LYN_ENV: 'production', TRUSTED_PROXIES: '127.0.0.1' } });
try {
  const from = (ip, password) => admin('login', { email: 'ADA@example.com', password }, '', { 'X-Forwarded-For': ip, 'X-Forwarded-Proto': 'https' }), codes = [];
  same((await from('10.1.0.1', 'the right one')).status, 200, 'the owner signs in');
  for (let i = 1; i <= 24; i++) codes.push((await from(`10.9.0.${i}`, `guess ${i}`)).status);
  same([codes[0], codes.slice(-3)], [401, [429, 429, 429]], `24 addresses, one guess each: ${codes}`);
  same([(await from('10.9.1.1', 'the right one')).status, (await from('10.1.0.1', 'the right one')).status], [429, 200], 'someone new has to wait, the owner still gets in from where they were before');
  const v6 = [];
  for (let i = 1; i <= 12; i++) v6.push((await ask(s, '/_lyn/admin/api/login', { method: 'POST', headers: { 'X-Lyn-Admin': '1', 'Content-Type': 'application/json', 'X-Forwarded-For': `2001:db8:1:2::${i}` }, body: JSON.stringify({ email: `nobody${i}@example.com`, password: 'x' }) })).status);
  same([v6[0], v6[9], v6[10], v6[11]], [401, 401, 429, 429], `one visitor with twelve of his IPv6 addresses: ${v6}`);
} finally { await s.stop(); }

// ---------------------------------------------------------------------------------------------------------------------
// The Online Explorer: a registry, or the folders of a repository; and what GitHub answers on a bad day
// ---------------------------------------------------------------------------------------------------------------------
const SHA = 'c'.repeat(40), OLD = 'd'.repeat(40), API = 'https://api.github.com/repos/a/b', RAW = (f, sha = SHA) => `https://raw.githubusercontent.com/a/b/${sha}/${f}`;
const TAG = view('Tag', '', '<b>{props.get("label")}</b>');
const bundle = JSON.stringify({ schema: 'lyn-ui/v1', name: 'Pill', source: TAG.replaceAll('Tag', 'Pill') });
const registry = { components: [
  { name: '</script><b>', file: '/parts/Tag.lynroc', version: '2.0.0', description: 'A "tag" & more', category: 'Labels', tags: ['Tag', 5, ' '], author: 'Ann', website: 'javascript:alert(1)', image: 'pics/a tag \u2615.SVG', demo: 'parts/Demo.lynroc', docs: 'README.md', faq: '../../etc/passwd' },
  { file: 'Pill.lyn-ui.json', contributor: { name: 'Ben', website: 'https://ben.example', date: '2026-01-02' }, image: 'https://evil.example/x.png?.exe' },
  { file: '../up.lynroc' }, { file: '/etc/passwd' }, { file: 'run.sh' }, { file: 7 }, 'text', null, {},
] };
const tree = { tree: [
  ...['components/data-display/Chart/component/Chart.lynroc', 'components/data-display/Chart/demo/Demo.lynroc', 'components/data-display/Chart/docs/README.md', 'components/data-display/Chart/faq/FAQ.md', 'components/data-display/Chart/preview/shot.webp', 'components/data-display/Chart/preview/no.exe',
    'Badge/component/Badge.lynroc', 'components/Card/component/Card.lyn-ui.json', 'widgets/Clock.lynroc', 'Solo.lynroc', 'README.md', 'x/../Solo.lynroc', 'Empty/demo/Demo.lynroc', 'a b/component/Odd.lynroc'].map(p => ({ type: 'blob', path: p })),
  { type: 'tree', path: 'Folder.lynroc' }, { type: 'blob' }, null, 5] };
const shop = app('odd-hub', { 'ui/pages/index.lynroc': INDEX });
const world = { [`${API}/commits/main`]: [200, JSON.stringify({ sha: SHA.toUpperCase() })], [RAW('registry.json')]: [200, JSON.stringify(registry)], [`${API}/commits/tree`]: [200, JSON.stringify({ sha: OLD })], [`${API}/git/trees/${OLD}?recursive=1`]: [200, JSON.stringify(tree)],
  [RAW('Pill.lyn-ui.json')]: [200, bundle], [RAW('Broken.lyn-ui.json')]: [200, '{"schema": '], [RAW('Other.lyn-ui.json')]: [200, '{"schema":"other/v9","source":"x"}'], [RAW('parts/Tag.lynroc')]: [200, TAG], [RAW('READ%20ME%20%E2%98%95.md')]: [200, '# Hi </script>'],
  [RAW('Busy.lynroc')]: [500, 'Oops'], [`${API}/contents/Busy.lynroc?ref=${SHA}`]: [200, JSON.stringify({ content: Buffer.from(TAG.replaceAll('Tag', 'Busy')).toString('base64').replace(/.{20}/g, '$&\n') })],
  [RAW('Down.lynroc')]: [500, 'Oops'], [`${API}/contents/Down.lynroc?ref=${SHA}`]: [200, '{"content": 5}'] };
github.tell(world);
s = await serve(shop, { env });
try {
  const list = (await studio('ui/remote?repo=a/b&branch=main')).json;
  same([list.source, list.commit, list.empty, list.cached, list.categories, list.tags], ['registry.json', SHA, false, false, ['General', 'Labels'], ['5', 'tag']], 'a registry');
  same(list.items.map(i => [i.name, i.file, i.kind, i.author, i.website, i.demo, i.docs, i.faq, i.imageUrl]), [
    ['</script><b>', 'parts/Tag.lynroc', 'lyn', 'Ann', null, 'parts/Demo.lynroc', 'README.md', null, RAW('pics/a%20tag%20%E2%98%95.SVG')],
    ['Pill', 'Pill.lyn-ui.json', 'bundle', 'Ben', 'https://ben.example', null, null, null, null]], 'only components, http(s) addresses and pictures of the repository');
  const forest = (await studio('ui/remote?repo=a/b&branch=tree')).json;
  same([forest.source, forest.items.map(i => [i.name, i.category, i.file, i.kind, i.demo, i.docs, i.faq, i.image])], ['github-tree', [
    ['Chart', 'Data Display', 'components/data-display/Chart/component/Chart.lynroc', 'lyn', 'components/data-display/Chart/demo/Demo.lynroc', 'components/data-display/Chart/docs/README.md', 'components/data-display/Chart/faq/FAQ.md', 'components/data-display/Chart/preview/shot.webp'],
    ['Badge', 'Components', 'Badge/component/Badge.lynroc', 'lyn', null, null, null, null], ['Card', 'Components', 'components/Card/component/Card.lyn-ui.json', 'bundle', null, null, null, null],
    ['Clock', 'Widgets', 'widgets/Clock.lynroc', 'lyn', null, null, null, null], ['Solo', 'General', 'Solo.lynroc', 'lyn', null, null, null, null], ['Odd', 'Component', 'a b/component/Odd.lynroc', 'lyn', null, null, null, null]]], 'the folders of a repository without one');

  /* The list is kept for a while; a damaged file of it is fetched again */
  same((await studio('ui/remote?repo=a/b&branch=main')).json.cached, true, 'the second time from the cache');
  const kept = fs.readdirSync(path.join(shop, '.lyn-cache')).filter(f => f.startsWith('remote-ui-')).map(f => path.join(shop, '.lyn-cache', f));
  for (const [what, text] of [['cut off', '{"items": ['], ['empty', ''], ['something else', '[5]']]) {
    kept.forEach(f => fs.writeFileSync(f, text));
    const r = (await studio('ui/remote?repo=a/b&branch=main')).json;
    same([r.cached, r.items?.length], [false, 2], `a kept list that is ${what}`);
  }

  const preview = f => studio(`ui/remote/preview?repo=a/b&branch=main&file=${encodeURIComponent(f)}`);
  same([(await preview('Pill.lyn-ui.json')).json.kind, (await preview('Pill.lyn-ui.json')).json.bundle?.name, (await preview('Broken.lyn-ui.json')).json.bundle, (await preview('READ ME \u2615.md')).json.source], ['bundle', 'Pill', null, '# Hi </script>'], 'a look at a bundle, a broken one and a text');
  same([(await preview('Busy.lynroc')).json.source, (await preview('Down.lynroc')).status, (await preview('Gone.lynroc')).status], [TAG.replaceAll('Tag', 'Busy'), 502, 502], 'when the CDN fails, the API has the file; or not');
  for (const f of ['../../etc/passwd', 'a/../b.lynroc', '/etc/x.txt', 'a\\b.lynroc', '']) check((await preview(f)).status >= 400, `no look at ${f || 'nothing'}`);

  const install = (file, more = {}) => studio('ui/remote/install', { repo: 'a/b', branch: 'main', file, ...more });
  const pill = await install('Pill.lyn-ui.json');
  same([pill.status, pill.json.path, (await install('Broken.lyn-ui.json')).status, (await install('Other.lyn-ui.json')).status, (await install('READ ME \u2615.md')).status], [200, 'ui/components/Pill.lynroc', 422, 422, 422], 'a bundle is installed; a broken or other one, or a text isn\'t');
  same((await run(['check', shop])).code, 0, 'the app with it compiles');
  same((await install('Pill.lyn-ui.json')).status, 409, 'not over the one that is there');
  same((await install('Pill.lyn-ui.json', { force: true })).status, 200, 'unless forced');
  /* The same commit with another text: somebody changed it on the way */
  github.tell({ ...world, [RAW('Pill.lyn-ui.json')]: [200, bundle.replace('<b>', '<i>').replace('</b>', '</i>')] });
  const changed = await install('Pill.lyn-ui.json', { force: true });
  check(changed.status === 409 && /doesn't match the sha256/.test(changed.json.error), 'another text for the same commit is refused', changed.text);
  /* The lock file can't be written */
  github.tell(world);
  const lock = fs.readdirSync(shop).find(f => /lock/.test(f));
  fs.rmSync(path.join(shop, lock));
  fs.mkdirSync(path.join(shop, lock));
  const unlocked = await install('parts/Tag.lynroc');
  check(unlocked.status === 500 && unlocked.json.error.includes(`could not write ${lock}`), 'a lock file that can\'t be written is an error', unlocked.text);
} finally { await s.stop(); }

done('Odd projects');
