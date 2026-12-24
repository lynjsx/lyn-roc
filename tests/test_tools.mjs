// Lyn Studio and the Admin Console opened as pages, every tab and every entry of them; what Studio writes; its component graph.
import fs from 'node:fs';
import path from 'node:path';
import { app, ask, check, done, hub, open, run, same, serve, view } from './lib.mjs';

const dir = app('tools', {
  'database/migrations/001_products.sql': 'CREATE TABLE products (id INTEGER PRIMARY KEY, name TEXT, password_hash TEXT);\nINSERT INTO products VALUES (1, \'Tea <b>\', \'HASH-1\');\n-- down\nDROP TABLE products;\n',
  '.env': 'MAIL_PASSWORD=sk_live_0123456789abcdef3f9a\n',
  'ui/pages/layout.lynroc': view('Layout', 'theme = State.context!("theme", "theme", "light")', '<div class={theme}>{props.get("children")}</div>', '# @Layout'),
  'ui/pages/index.lynroc': view('Index', 'names = Val.from(["Ann", "Bob"])', `<main>
        <Card title="Hi" count={2} />
        {names.map(|n| <Card title={n} />)}
        <BasketBadge /><BasketButton />
    </main>`, '# @Page("/")'),
  'ui/components/Card.lynroc': view('Card', '', '<section><h2>{Lyn.get_str(props, "title", "Untitled")} {props.get("count")}</h2></section>'),
  'ui/components/Basket.lynroc': view('BasketButton', 'packs = State.context!("packs", "basket", 0)', '<button onClick={|| { $packs = packs + 1 }}>Add</button>') + view('BasketBadge', 'packs = State.context!("packs", "basket", 0)', '<span>{packs} in the basket</span>'),
  'ui/Actions.lynroc': `# @Init
start! : {} => {}
start! = |{}| {
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT, email TEXT, role TEXT, password_hash TEXT)", [])
    _ = Db.exec!("INSERT OR IGNORE INTO users VALUES (1,'Ann','ann@x.y','admin','HASH-2'),(2,'Mia','mia@x.y','member','HASH-3')", [])
    Auth.grant!("member", ["notes.see"])
}

# @Rpc
# @Permission("notes.see", label="See notes", group="Notes")
notes! : {} => Str
notes! = |{}| "notes"

# @Route("GET", "/api/health")
health! : {} => Val
health! = |{}| Lyn.obj([("ok", Lyn.bool(True))])

# @Admin(title="All <b>members", type="table", group="Members")
allMembers! : {} => Val
allMembers! = |{}| Db.query!("SELECT * FROM users ORDER BY id", [])

# @Admin(title="Rename", type="form", group="Members", confirm="Sure?")
rename! : I64, Str => Str
rename! = |id, name| {
    _ = Db.exec!("UPDATE users SET name = ? WHERE id = ?", [Lyn.str(name), Lyn.int(id)])
    "Changed"
}

# @Admin(title="Figures", type="stats", group="Shop")
figures! : {} => Val
figures! = |{}| Lyn.obj([("members", Lyn.int(2))])

# @Schedule("0 3 * * *")
nightly! : {} => {}
nightly! = |{}| {}

# @Job("mail_them")
mailThem! : Val => Val
mailThem! = |payload| payload
`,
}, { database: 'database/app.sqlite', auth: { table: 'users' } });
same((await run(['migrate', dir])).code, 0, 'migrate');
// (what the real GitHub answers is no part of the test: it refuses who asks too often)
const s = await serve(dir, { env: { LYN_JOBS: 'off', ...hub('tools').env } });

/** Clicks every tab, and every entry beside it; the page asks for data each time */
async function everywhere(p, name) {
  const seen = [];
  for (const tab of p.all('[data-tab]').map(e => e.getAttribute('data-tab'))) {
    await p.click(`[data-tab="${tab}"]`);
    await p.idle(60);
    seen.push(tab);
    const n = p.all('button.nav').length;
    for (let i = 0; i < n; i++) {
      const b = p.all('button.nav')[i];
      if (!b) break;
      const what = `${tab} / ${b.textContent.trim().slice(0, 40)}`, before = p.errors.length;
      await p.click(b);
      await p.idle(30);
      check(p.errors.length === before && !/\bundefined\b|\[object Object\]|\bNaN\b/.test(p.text('main') || p.text('body')), `${name}: ${what}`, p.errors.slice(before).join('\n') || (p.text('main') || p.text('body')).match(/.{40}(undefined|\[object Object\]|NaN).{40}/)?.[0]);
    }
  }
  same(p.calls.filter(c => c.status >= 400 && !/table=lyn_sessions/.test(c.url)).map(c => `${c.url} ${c.status}`), [], `${name} gets what it asks for`);
  return seen;
}
try {
  const p = await open(s, '/_lyn/studio');
  await p.idle(100);
  same([p.status, p.errors], [200, []], 'Studio opens without an error');
  same([...new Set(await everywhere(p, 'Studio'))], ['overview', 'routes', 'graph', 'auth', 'db', 'activity', 'ui', 'profiler', 'diagnostics'], 'the tabs of Studio');
  same(p.calls.filter(c => /HASH-|sk_live_0123456789abcdef3f9a/.test(c.text || '')).map(c => c.url), [], 'no hash and no secret reaches the page');
  p.close();

  const login = await open(s, '/_lyn/admin/login');
  await login.idle(100);
  await login.click('.dev-acc');
  await login.until(() => Object.keys(login.jar).length, 'the session');
  const a = await open(s, '/_lyn/admin', { jar: login.jar });
  await a.idle(100);
  same([a.status, a.errors], [200, []], 'the Admin Console opens without an error');
  const tabs = await everywhere(a, 'Admin');
  check(['overview', 'members', 'shop', 'rbac', 'docs'].every(t => tabs.includes(t)), 'the tabs of the Admin Console', tabs);
  same(a.calls.filter(c => /HASH-/.test(c.text || '')).map(c => c.url), [], 'nor does a hash reach the Admin Console');
  login.close(); a.close();

  // ---- What Studio writes is code that Roc takes ----
  const studio = (act, body) => ask(s, `/_lyn/studio/api/${act}`, { method: body ? 'POST' : 'GET', headers: { 'X-Lyn-Studio': '1', 'Content-Type': 'application/json' }, ...(body ? { body: JSON.stringify(body) } : {}) });
  const kit = (await studio('ui/catalog')).json.catalog.map(c => c.name);
  same(kit.length, 9, 'the UI kit');
  for (const name of kit.filter(n => n !== 'Card')) { const r = await studio('ui/add', { name }); check(r.status === 200 && fs.existsSync(path.join(dir, r.json.path)), `ui/add ${name}`, r.text); }
  same((await studio('ui/add', { name: 'Card' })).status, 409, 'a component of the app isn\'t overwritten');
  const crud = await studio('ui/crud', { model: 'products', auth: false });
  same([crud.status, crud.json.path, crud.json.route], [200, 'ui/pages/products.lynroc', '/products'], 'a page for a table');
  check(!fs.readFileSync(path.join(dir, crud.json.path), 'utf8').includes('password_hash'), 'without the secrets of the table');
  same([(await studio('ui/crud', { model: 'products' })).status, (await studio('ui/crud', { model: 'nope' })).status, (await studio('ui/crud', { model: 'a/../b' })).status], [409, 422, 422], 'not twice, not for a table that isn\'t there, not for a name that is none');
  let made; for (let i = 0; i < 300 && made?.status !== 200; i++) { await new Promise(r => setTimeout(r, 100)); made = await ask(s, '/products').catch(() => null); }
  check(made?.text.includes('<td>Tea &lt;b&gt;</td>') && !made.text.includes('HASH-1'), 'and the page answers', made?.text.slice(0, 500));
  same((await studio('diagnostics')).json.problems, [], 'nothing is wrong with the app');

  // ---- The component graph ----
  const g = (await studio('graph')).json, of = id => g.components.find(c => c.id === id || c.name === id);
  same([of('Index').kind, of('Index').route, of('Layout').kind, of('Card').kind], ['page', '/', 'layout', 'component'], 'graph: what each is');
  same(of('Index').renders, [{ component: 'Card.Card', tag: 'Card', props: ['title', 'count'], line: 8 }, { component: 'Card.Card', tag: 'Card', props: ['title'], line: 9 }, { component: 'Basket.BasketBadge', tag: 'BasketBadge', props: [], line: 10 }, { component: 'Basket.BasketButton', tag: 'BasketButton', props: [], line: 10 }], 'graph: what a page shows');
  same(of('Card').props, [{ name: 'title', type: 'Str', required: false, default: '"Untitled"' }, { name: 'count', type: '', required: false, default: null }], 'graph: its properties');
  same(g.contexts.filter(c => c.key === 'basket').map(c => [c.default, c.readers.length, c.writers.map(w => String(w).split('.').pop())]), [['0', 2, ['BasketButton']]], 'graph: who reads and who changes a context');
} finally { await s.stop(); }

// ---- A mistake is said by the check and by Studio's graph; the app goes on where it can ----
fs.writeFileSync(path.join(dir, 'ui/components/Broken.lynroc'), view('Broken', '', '<div><p>never closed</div>'));
const bad = await run(['check', dir]);
check(bad.code === 1 && /Broken\.lynroc:6: .*<p>/.test(bad.out), 'check says the line', bad.out);
// One forgotten parenthesis: that one, and not everything roc then doesn't understand
const typo = await run(['check', app('tools-typo', { 'app/Sums.lynroc': 'one : I64 -> Val\none = |n| Lyn.arr([Lyn.int(n), Lyn.str("a"])\n\ntwo : I64 -> Val\ntwo = |n| Lyn.int(n)\n', 'ui/pages/index.lynroc': view('Home', '', '<p>{Sums.two(1)}</p>', '# @Page("/")') }, { sources: ['app', 'ui'] })]);
check(typo.code === 1 && /Sums\.lynroc:2: /.test(typo.out) && (typo.out.match(/\[ROC\]/g) || []).length === 1, 'a forgotten parenthesis is one mistake', typo.out);
// A function that draws can't go into what changes in the browser: said in words, not by roc
const drawn = await run(['check', app('tools-drawn', { 'ui/pages/index.lynroc': view('Home', 'words = State.use!("words", ["a"])\n    show : Val -> Html\n    show = |w| <b>{w}</b>', '<p>{words.map(show)}</p>', '# @Page("/")') })]);
check(drawn.code === 1 && /index\.lynroc:\d+: show is a function of the server/.test(drawn.out), 'a function of the server in a part that changes', drawn.out);
done('Studio and Admin');
