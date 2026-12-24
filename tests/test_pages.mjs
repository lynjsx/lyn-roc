// Studio's and the Admin Console's pages, used as a person does: the cases are in tests/pages, which run the pages with what
// this port really answers about an app that has something in every section. All of them run in the small DOM of dom.js, those of
// activity.js once more in jsdom, which reads and writes HTML as browsers do.
//   node tests/test_pages.mjs
import fs from 'node:fs';
import path from 'node:path';
import { ROOT, TMP, app, ask, check, done, hub, rpc, run, same, serve, view } from './lib.mjs';

const COMMIT = 'a1b2c3d4'.repeat(5), LIBRARY = 'components/Feedback/StatusBadge/', REPO = 'lynjsx/roc-components';
const RAW = `https://raw.githubusercontent.com/${REPO}/${COMMIT}/`;
const github = hub('pages');
github.tell({
  [`https://api.github.com/repos/${REPO}/commits/main`]: [200, JSON.stringify({ sha: COMMIT })],
  [`${RAW}registry.json`]: [200, JSON.stringify({ components: [{ name: 'StatusBadge', version: '1.1.0', category: 'Feedback', author: 'Jane Dev', website: 'https://janedev.example', contributedAt: '2026-12-10', description: 'A small pill', tags: ['badge', 'status'],
    file: `${LIBRARY}component/StatusBadge.lynroc`, demo: `${LIBRARY}demo/Demo.lynroc`, docs: `${LIBRARY}docs/README.md`, faq: `${LIBRARY}faq/FAQ.md`, image: `${LIBRARY}preview.png` }] })],
  [`${RAW}${LIBRARY}component/StatusBadge.lynroc`]: [200, view('StatusBadge', '', '<span>{props.get("label")}</span>')],
  [`${RAW}${LIBRARY}demo/Demo.lynroc`]: [200, view('Demo', '', '<StatusBadge label="Online" />')],
  [`${RAW}${LIBRARY}docs/README.md`]: [200, '# StatusBadge\n\nA **pill**.\n'],
  [`${RAW}${LIBRARY}faq/FAQ.md`]: [200, '## Why?\n\nBecause.\n'],
});
/** A function with its notes above it */
const fn = (name, type, params, body, ...notes) => `${notes.map(n => `# ${n}\n`).join('')}${name} : ${type}\n${name} = |${params}| ${body}\n\n`;
const NOTHING = '{\n    _ = %\n    {}\n}', does = code => NOTHING.replace('%', () => code);
const dir = app('pages', {
  '.env': 'APP_NAME=Shop\nAPP_KEY=0123456789abcdef0123456789abcdef\nCACHE_DRIVER=file\nMAIL_FROM=Shop <shop@example.com>\n',
  'app/Start.lynroc': fn('start!', '{} => {}', '{}', `{
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT, email TEXT, role TEXT, password TEXT)", [])
    if Db.one!("SELECT 1 FROM users", []).is_null() {
        _ = Db.exec!("INSERT INTO users VALUES (1,'Ada','ada@example.com','admin','x'), (2,'Bob','bob@example.com','editor','x'), (3,'Cy','cy@example.com','viewer','x')", [])
    }
    Auth.grant!("editors", ["cards.view"])
    Lyn.admin_group!("Cards", "tasks", 1, "Every card")
    Live.allow!("orders", "public")
    Live.allow!("orders:*", "public")
}`, '@Init'),
  'ui/pages/layout.lynroc': view('Layout', 'cart = State.context!("cart", "cart", 0)', '<main><span>{cart}</span>{props.get("children")}</main>', '# @Layout'),
  'ui/pages/index.lynroc': view('Index', 'cart = State.context!("cart", "cart", 0)\n    left = State.use!("left", 1)\n    saved = State.use!("saved", "")', '<section><Card title="Cart"><b>{cart}</b></Card><button onClick={|| { $saved = save_card!("x", 1); $left = left - 1 }}>Add {left}{saved}</button></section>', '# @Page("/")')
    + '\n' + fn('save_card!', 'Str, I64 => Str', 'title, _copies', 'title', '@Rpc', '@Public', '@Admin(title="Save a card", type="action", group="Cards", confirm="Sure?", danger=true)'),
  'ui/components/Card.lynroc': view('Card', '', '<div permission="cards.view"><h2>{props.get("title")}</h2>{props.get("children")}</div>'),
  'app/Cards.lynroc': fn('cards!', '{} => Val', '{}', 'Lyn.parse_json("{\\"items\\": [{\\"id\\": 1, \\"title\\": \\"One\\", \\"n\\": 5}, {\\"id\\": 2, \\"title\\": \\"Two\\", \\"n\\": 7}]}")',
      '@Route("GET", "/api/cards")', '@Auth', `@Admin(title="All cards", type="table", group="Cards", columns="title, n", fields='{"status": {"label": "Status", "input": "select", "options": {"open": "Open", "done": "Done"}, "help": "Which ones", "placeholder": "any"}}')`)
    + fn('import_cards!', 'Val => Val', '_rows', 'Lyn.obj([("imported", Lyn.int(0))])', '@Admin(title="Import cards", type="import", group="Cards", columns="title, n")')
    + fn('card_numbers!', '{} => Val', '{}', 'Lyn.obj([("cards", Lyn.int(2)), ("open", Lyn.bool(True))])', '@Admin(title="Numbers", type="stats", group="Reports", icon="chart", groupOrder=3)')
    + fn('rebuild!', '{} => Val', '{}', 'Lyn.obj([("done", Lyn.int(1))])', '@Admin(title="Rebuild the index", type="action", group="Maintenance")'),
  'app/Shop.lynroc': fn('clean_up!', '{} => {}', '{}', '{}', '@Schedule("0 3 * * *")')
    + fn('report!', '{} => {}', '{}', 'Lyn.throw!(500, "No space left")', '@Schedule("0 0 31 2 *")')
    + fn('odd!', '{} => {}', '{}', '{}', '@Schedule("not a cron")')
    + fn('fails!', 'Val => {}', '_payload', 'Lyn.throw!(500, "No paper")', '@Job("fails")')
    + fn('counts!', 'Val => {}', '_payload', 'Queue.progress!(50, "Half")', '@Job("counts")')
    + fn('start!', '{} => {}', '{}', `{
    _ = Queue.push!("fails", Lyn.obj([("n", Lyn.int(1))]))
    _ = Queue.push!("counts", Lyn.obj([("n", Lyn.int(2))]))
    _ = Db.exec!("UPDATE lyn_jobs SET max_attempts = 1", [])
    Cache.set!("cards.all", Lyn.arr([Lyn.int(1), Lyn.int(2)]), 60)
    Cache.set!("cards.kept", Lyn.arr([Lyn.int(1)]), 0)
}`, '@Route("POST", "/api/start")', '@Public')
    + fn('later!', '{} => {}', '{}', does('Queue.push!("counts", Lyn.obj([("n", Lyn.int(3))]))'), '@Route("POST", "/api/later")', '@Public')
    + fn('tell!', '{} => {}', '{}', `{
    Live.publish!("orders", Lyn.obj([("id", Lyn.int(1)), ("note", Lyn.str("</script>"))]))
    Live.publish!("job:17", Lyn.null_val)
    _ = Mail.send!("Ann <ann@example.com>", "Your order", "Hello. Choose a new password: https://shop.example/reset?token=abc")
    {}
}`, '@Route("POST", "/api/tell")', '@Public')
    + fn('nowhere!', '{} => {}', '{}', does('Mail.send!("eve@example.com", "", "Hi")'), '@Route("POST", "/api/nowhere")', '@Public'),
  'database/migrations/2026_01_01_000001_create_notes.sql': 'CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT);\n-- down\nDROP TABLE notes;\n',
}, { name: 'Shop', sources: ['app', 'ui'], database: 'database/app.sqlite', auth: { table: 'users' } });

const preview = async read => { for (const f of ['component/StatusBadge.lynroc', 'demo/Demo.lynroc', 'docs/README.md', 'faq/FAQ.md']) await read(`ui/remote/preview?file=${LIBRARY}${f}&repo=${REPO}&branch=${COMMIT}`); };

/** Every answer the pages read, by the address they ask (without the API's prefix) */
async function answers(restart) {
  const headers = { 'X-Lyn-Studio': '1', 'X-Lyn-Admin': '1', 'Content-Type': 'application/json', 'Sec-Fetch-Site': 'same-origin' };
  const send = async (url, body, cookie = '') => {
    const r = await ask(s, encodeURI(url), { headers: { ...headers, ...(cookie ? { Cookie: cookie } : {}) }, ...(body ? { method: 'POST', body: JSON.stringify(body) } : {}) });
    check(r.status === 200, `${url} answers`, `${r.status} ${r.text.slice(0, 300)}`);
    return r;
  };
  const studio = {}, admin = {}, read = async a => { studio[a] = (await send(`/_lyn/studio/api/${a}`)).json; };
  await send('/api/start', {});
  await send('/_lyn/studio/api/queue/work', {});
  await send('/api/later', {});
  const role = (await send('/_lyn/admin/api/dev-login', { id: 1 })).cookie;
  await send('/_lyn/admin/api/rbac/permissions', { key: 'cards.print', label: 'Print cards', group: 'Cards', description: 'On paper' }, role);
  const [{ id }] = (await send('/_lyn/admin/api/rbac', undefined, role)).json.roles;
  const editors = (await send('/_lyn/admin/api/rbac/roles', { id, name: 'Editors', description: 'Who edit', permissions: ['cards.view', 'cards.print'] }, role)).json.role;
  await send('/_lyn/admin/api/rbac/groups', { name: 'Desk', description: 'The desk', roleIds: [editors.id], memberIds: ['2'] }, role);
  await restart(); // the events of all this are gone
  await send('/api/tell', {});
  const silent = await serve(dir, { env: { MAIL_DRIVER: 'none', LYN_JOBS: 'off' } }); // the same app, in surroundings without mail
  try { await ask(silent, '/api/nowhere', { method: 'POST', headers }); } finally { await silent.stop(); }
  for (const id of ['0:Shop.clean_up', '1:Shop.report']) await send('/_lyn/studio/api/schedules/run', { id });
  await ask(s, '/?q=1');
  await rpc(s, 'Index.save_card', ['x', 1]);
  await ask(s, '/api/cards');
  for (const a of ['overview', 'routes', 'services', 'middlewares', 'impersonation', 'db/tables', 'db/rows?table=users&page=1', 'migrations', 'queue', 'live', 'schedules', 'mail', 'cache', 'ui/catalog', `ui/remote?repo=${REPO}&branch=main`]) await read(a);
  for (const m of studio.mail.messages) await read(`mail/message?id=${m.id}`);
  // Mail.send! sends text only. What a page does with the HTML of a mail is checked with one written here; everything beside it is the server's
  const ann = studio[`mail/message?id=${studio.mail.messages.find(m => m.subject === 'Your order').id}`];
  check((ann.message ?? ann).text?.startsWith('Hello.') && (ann.message ?? ann).html === null, 'a mail is text');
  Object.assign(ann.message ?? ann, { text: null, html: '<h1>Hello</h1><p><a href="https://shop.example/reset?token=abc">Choose a new password</a></p>' });
  await preview(read);
  await read('profiler');
  const signed = await send('/_lyn/admin/api/dev-login', { id: 1 });
  admin['dev-login'] = signed.json;
  for (const a of ['schema', 'docs', 'rbac', 'rbac/inspect?userId=2&check=cards.view']) admin[a] = (await send(`/_lyn/admin/api/${a}`, undefined, signed.cookie)).json;
  // With a file that doesn't compile and one that uses a component there isn't; the server goes on with the app it has
  fs.writeFileSync(path.join(dir, 'ui/components/Broken.lynroc'), view('Broken', '', '<div>'));
  fs.writeFileSync(path.join(dir, 'ui/components/Lost.lynroc'), view('Lost', '', '<Missing title="x" />'));
  for (const a of ['graph', 'diagnostics']) for (let i = 0; i < 50; i++) { try { await read(a); break; } catch { await new Promise(r => setTimeout(r, 100)); } }
  return { studio, admin };
}

let s;
const start = async () => { s = await serve(dir, { env: { ...github.env, LYN_JOBS: 'off' } }); };
await start();
const file = path.join(TMP, 'pages-answers.json');
try { fs.writeFileSync(file, JSON.stringify(await answers(async () => { await s.stop(); await start(); }))); } finally { await s.stop(); }

// Each view that the features allow, opened with the answers: of the app above, and of one that has nothing
async function smoke(what, answersFile, least) {
  const r = await run([path.join(ROOT, 'tests/pages/smoke.js'), answersFile, path.join(ROOT, 'runtime/ui')], { bin: process.execPath, timeout: 300000 });
  const views = Number(/^(\d+) views, nothing wrong$/m.exec(r.out)?.[1]);
  check(r.code === 0 && views >= least, `${what}: every view opens, and nothing is wrong in it`, r.out.slice(0, 3000));
}
await smoke('an app with something everywhere', file, 80);
const bare = app('pages-nothing', { 'ui/pages/index.lynroc': view('Index', '', '<p>Hello</p>', '# @Page("/")') }, { database: 'database/app.sqlite' });
s = await serve(bare, { env: { ...github.env, LYN_JOBS: 'off' } });
try {
  const headers = { 'X-Lyn-Studio': '1', 'X-Lyn-Admin': '1', 'Sec-Fetch-Site': 'same-origin' }, nothing = { studio: {}, admin: {} };
  const tables = async () => (await run(['-batch', path.join(bare, 'database/app.sqlite'), "SELECT type, name, sql FROM sqlite_master; SELECT 'roles', COUNT(*) FROM lyn_roles"], { bin: 'sqlite3' })).out;
  const before = await tables();
  for (const a of ['overview', 'routes', 'services', 'middlewares', 'impersonation', 'graph', 'db/tables', 'migrations', 'queue', 'live', 'schedules', 'mail', 'cache', 'ui/catalog', `ui/remote?repo=${REPO}&branch=main`, 'diagnostics', 'profiler']) nothing.studio[a] = (await ask(s, `/_lyn/studio/api/${a}`, { headers })).json;
  await preview(async a => { nothing.studio[a] = (await ask(s, encodeURI(`/_lyn/studio/api/${a}`), { headers })).json; });
  for (const t of nothing.studio['db/tables'].tables.filter(t => t.name !== 'lyn_sessions')) nothing.studio[`db/rows?table=${t.name}&page=1`] = (await ask(s, `/_lyn/studio/api/db/rows?table=${t.name}&page=1`, { headers })).json;
  for (const a of ['schema', 'docs', 'rbac']) nothing.admin[a] = (await ask(s, `/_lyn/admin/api/${a}`, { headers })).json;
  same(await tables(), before, 'reading makes no table and no role');
  const nothingFile = path.join(TMP, 'pages-nothing.json');
  fs.writeFileSync(nothingFile, JSON.stringify(nothing));
  await smoke('an app with nothing', nothingFile, 30);
} finally { await s.stop(); }

const casesOf = (...files) => files.flatMap(f => [...fs.readFileSync(path.join(ROOT, 'tests/pages', f), 'utf8').matchAll(/^ {2,4}async (\w+)\(\) \{$/gm)].map(m => m[1])).sort();
async function pages(cases, dom, ...only) {
  const r = await run([path.join(ROOT, 'tests/pages/pages.js'), path.join(ROOT, 'runtime/ui'), file, ...only], { bin: process.execPath, env: { LYN_TEST_DOM: dom }, timeout: 300000 });
  const seen = [];
  for (const line of r.out.split('\n').filter(Boolean)) {
    let c; try { c = JSON.parse(line); } catch { check(false, `${dom}: a case per line`, line.slice(0, 1000)); continue; }
    seen.push(c.name);
    check(c.ok, `${dom}: ${c.name}`, String(c.message).slice(0, 1500));
  }
  same(seen.sort(), cases, `${dom}: every case ran`);
}
const activity = casesOf('activity.js');
check(activity.length > 10, 'the cases are found');
await pages([...casesOf('pages.js', 'access.js'), ...activity].sort(), './dom.js');
await pages(activity, './jsdom.js', 'activity');
done('The shared pages in use');
