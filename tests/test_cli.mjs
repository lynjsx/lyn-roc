// The lynroc command: a new app, check, serve with changes and errors, build, migrations, the queue and the UI kit.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { app, serve, open, rpc, ask, run, check, same, done, view, sleep, TMP, ROOT, LYNROC } from './lib.mjs';

const until = async (f, ms = 60000) => { for (const t = Date.now(); Date.now() - t < ms;) { if (await f()) return true; await sleep(60); } return false; };
const sqlite = (db, sql) => run([db, sql], { bin: 'sqlite3' });
const fresh = name => { const d = path.join(TMP, name); fs.rmSync(d, { recursive: true, force: true }); return d; };
const KEY = '7f3kq9vx2mzp8wtr5ynb4hjd6gsl1cae0uXQ';

// ---- Options ----
for (const [args, says] of [[['nonsense'], /nonsense/], [['serve', '--prot=1'], /--prot/], [['serve', path.join(ROOT, 'examples/site'), '--port=99999'], /port/i], [['serve', path.join(ROOT, 'examples/site'), '--port=x'], /port/i], [['new'], /Usage/], [['check', path.join(TMP, 'nowhere')], /nowhere/], [['ui:add', 'Nothing', path.join(ROOT, 'examples/site')], /no Nothing/], [['ui:add', '../new/lyn', path.join(ROOT, 'examples/site')], /no /]]) {
  const r = await run(args);
  check(r.code !== 0 && says.test(r.out), `lynroc ${args.join(' ')}`.replace(TMP, '...').replace(ROOT, '...'), r.out.slice(0, 300));
}
const version = fs.readFileSync(path.join(ROOT, 'src/lyn_core.h'), 'utf8').match(/LYN_ROC_VERSION "(.+)"/)[1];
check(/ \d+\.\d+\.\d+$/.test(version) && (await run(['version'])).out.startsWith(version), 'lynroc version');

// ---- lynroc new, and the kit ----
{
  const dir = fresh('new');
  const made = await run(['new', dir]);
  check(made.code === 0, 'lynroc new', made.out);
  check(/^\.env$/m.test(fs.readFileSync(path.join(dir, '.gitignore'), 'utf8')), 'H-34: git leaves .env out');
  check((await run(['new', dir])).code !== 0, 'a folder with files in it is left alone');
  const names = (await run(['ui:list'])).out.match(/^ {2}(\w+)/gm).map(s => s.trim());
  same(names.sort(), ['Badge', 'Button', 'Card', 'DataTable', 'FormField', 'Modal', 'StatCard', 'Tabs', 'Toast'], 'lynroc ui:list');
  for (const n of names) check((await run(['ui:add', n, dir])).code === 0, `lynroc ui:add ${n}`);
  check((await run(['ui:add', 'Card', dir])).code !== 0, 'and doesn\'t write over one that is there');
  fs.writeFileSync(path.join(dir, 'ui/pages/kit.lynroc'), view('Kit', 'toast = State.context!("toast", "toast", "")', `<main>
    <Badge text="Paid" tone="success" /><Button label="New" href="javascript:alert(1)" /><StatCard label="Orders" value={7} trend="+1%" />
    <Card title="Tea"><p id="in">inside</p></Card><FormField name="email" label="Email" error="Not one" />
    <DataTable rows={[{ name: "Ada", age: 36 }, { name: "Bo <b>", age: 41 }]} columns={[{ key: "name", label: "Name" }, { key: "age", label: "Age" }]} />
    <Modal label="Terms" title="Terms of sale" text="Goods" /><Tabs items={[{ label: "One", text: "first" }, { label: "Two", text: "second" }]} />
    <button id="say" onClick={|| { $toast = "Saved" }}>say</button><Toast />
  </main>`, '# @Page("/kit")'));
  const c = await run(['check', dir]);
  check(c.code === 0, 'lynroc check', c.out);
  const s = await serve(dir);
  const p = await open(s, '/');
  check(p.status === 200 && p.text('h1') === 'It works', 'the first page');
  const [minus, plus, order] = p.all('button');
  await p.click(plus);
  check(/3 tickets/.test(p.text('main')) && /Total: \$75/.test(p.text('main')), 'its counter counts', p.text('main'));
  await p.click(order);
  await p.until(() => /Ordered: 3 tickets/.test(p.text('main')), 'the answer of the server');
  for (let i = 0; i < 3; i++) await p.click(minus);
  check(minus.disabled, 'a button that can\'t be used');
  same(p.errors, [], 'no errors in the browser');
  p.close();
  const k = await open(s, '/kit');
  check(k.find('.badge-success') && k.find('.stat-trend') && k.find('.card h3 ~ #in') && k.find('.form-error') && k.find('a.btn').getAttribute('href') === 'about:blank', 'the kit is drawn', k.html.slice(0, 800));
  same(k.all('.data-table tbody tr').map(e => e.textContent), ['Ada36', 'Bo <b>41'], 'a table of rows');
  await k.type('.data-table input', 'AD');
  same(k.all('.data-table tbody tr').map(e => e.textContent), ['Ada36'], 'searched in the browser');
  await k.click('.modal-wrap button');
  same(k.text('.modal h3'), 'Terms of sale', 'a dialog opens');
  await k.click('.modal .btn-primary');
  check(!k.find('.modal'), 'and closes');
  await k.click(k.all('.tab')[1]);
  same([k.all('.tab').map(e => e.className), k.all('[role=tabpanel]').map(e => e.hidden)], [['tab', 'tab active'], [true, false]], 'tabs');
  await k.click('#say');
  check(/Saved/.test(k.text('.toasts')), 'a toast that another component shows');
  same(k.errors, [], 'no errors in the browser');
  k.close();
  await s.stop();
}

{
  const files = { 'ui/pages/index.lynroc': view('Index', '', '<p>x</p>', '# @Page("/")') };
  const slip = await run(['check', app('slip', files, { databse: 'database/app.sqlite' })]), other = await run(['check', app('other', files, { eslint: true })]);
  check(slip.code === 0 && /there is no "databse". Did you mean "database"\?/.test(slip.out), 'a misspelled key of lyn.json gets a hint', slip.out);
  check(other.code === 0 && !/eslint/.test(other.out), 'and the key of another tool gets none', other.out);
}

// ---- lynroc serve: a change, an error, an end to it ----
{
  const page = t => view('Index', '', `<h1>${t}</h1>`, '# @Page("/")');
  const dir = app('dev', { 'ui/pages/index.lynroc': page('First') });
  const file = path.join(dir, 'ui/pages/index.lynroc');
  const s = await serve(dir);
  const get = async (u = '/') => { try { return await ask(s, u); } catch { return { status: 0, text: '' }; } };
  check((await get()).text.includes('First'), 'lynroc serve');
  check((await get()).text.includes('hmr.js'), 'a page looks for changes while developing');
  fs.writeFileSync(file, page('Second'));
  check(await until(async () => (await get()).text.includes('Second')), 'a change is there without a restart by hand', s.log.slice(-600));
  fs.writeFileSync(file, page('{nobody}'));
  check(await until(async () => /index\.lynroc/.test((await get()).text) && /nobody/.test((await get()).text)), 'an error is on the page, with its place', (await get()).text.slice(0, 400) + s.log.slice(-400));
  check((await get()).status === 500, 'with the status of an error');
  fs.writeFileSync(file, page('Third'));
  check(await until(async () => (await get()).text.includes('Third')), 'and gone once it is put right', s.log.slice(-600));
  fs.writeFileSync(path.join(dir, 'ui/pages/other.lynroc'), view('Other', '', '<h1>Other</h1>', '# @Page("/other")'));
  check(await until(async () => (await get('/other')).text.includes('Other')), 'a new page is found', s.log.slice(-600));
  await s.stop();
  check(await until(async () => (await get()).status === 0, 5000), 'nothing keeps running afterwards');
}

// ---- lynroc build: the folder works by itself, somewhere else, in production ----
const site = app('build', {
  'database/migrations/001_notes.sql': 'CREATE TABLE notes (id INTEGER PRIMARY KEY, text TEXT);\n-- down\nDROP TABLE notes;\n',
  'public/hello.txt': 'hello',
  'public/.hidden': 'hidden',
  '.env': 'MADE_UP=nothing-real\n',
  'ui/pages/index.lynroc': `
# @Job("greet")
greet! : Val => {}
greet! = |payload| {
    Queue.progress!(50, "half")
    _ = Db.insert!("INSERT INTO notes (text) VALUES (?)", [Lyn.str("job \${Lyn.get_str(payload, "who", "")}")])
    {}
}

# @Schedule("* * * * *")
minutely! : {} => {}
minutely! = |{}| {
    _ = Db.insert!("INSERT INTO notes (text) VALUES ('scheduled')", [])
    {}
}

# @Rpc
# @Public
ask_for! : Str => I64
ask_for! = |who| Queue.push!("greet", Lyn.obj([("who", Lyn.str(who))]))

# The optimized code of a built app calls helpers of the compiler for numbers this wide
# @Rpc
# @Public
wide! : I64 => Str
wide! = |n| {
    big : I128
    big = n.to_i128() * 42535295865117307932921825928971026431
    small : I128
    small = n.to_i128() - 9
    part : U128
    part = big.to_u128_wrap() // 1000000007
    money : Dec
    money = 19.99
    share : Dec
    share = money * 3.0 / 7.0
    Str.join_with([big.to_str(), (big // small).to_str(), (big % small).to_str(), part.to_str(), (part % 97).to_str(), share.to_str(), big.to_f64().to_str()], " ")
}

${view('Index', 'n = State.use!("n", 0)', '<main><b>{n}</b><button onClick={|| { $n = n + 1 }}>+</button></main>', '# @Page("/")')}`,
}, { database: 'database/app.sqlite' });
const db = path.join(site, 'database/app.sqlite');
const quiet = { LYN_JOBS: 'off' };
let wide;
{
  let r = await run(['migrate', site]);
  check(r.code === 0 && /001_notes/.test(r.out), 'lynroc migrate', r.out);
  check(/notes/.test((await sqlite(db, '.tables')).out), 'the table is there');
  for (const f of ['app.sqlite', 'app.sqlite-wal', 'app.sqlite-shm']) if (fs.existsSync(path.join(site, 'data', f))) same(fs.statSync(path.join(site, 'data', f)).mode & 0o077, 0, `only its owner reads ${f}`);
  r = await run(['migrate', site, '--back']);
  check(r.code === 0 && !/ notes|^notes/m.test((await sqlite(db, '.tables')).out), 'lynroc migrate --back', r.out);
  await run(['migrate', site]);
  const s = await serve(site, { env: quiet });
  same((await rpc(s, 'Index.ask_for', ['Ada'])).json?.ok, true, 'a job for later');
  wide = (await rpc(s, 'Index.wide', [4])).json?.result;
  check(wide?.startsWith('170141183460469231731687303715884105724 -34028236692093846346337460743176821144 4 170141182'), 'numbers of 128 bits', wide);
  await s.stop();
  check(/"pending": ?1|"waiting": ?1|1/.test((await run(['queue:stats', site])).out), 'lynroc queue:stats');
  r = await run(['queue:work', site, '--once']);
  check(/job Ada/.test((await sqlite(db, 'select text from notes')).out), 'lynroc queue:work --once', r.out);
  check(/minutely.*\* \* \* \* \*/.test((await run(['schedule:list', site])).out), 'lynroc schedule:list');
  r = await run(['list', site]);
  check(/ask_for/.test(r.out) && /Index/.test(r.out), 'lynroc list', r.out);
  check(JSON.parse((await run(['list', site, '--json'])).out).routes.length === 1, 'lynroc list --json');
}
{
  // A function that runs at the start may read a table that a migration makes; and list says who may use what
  const fn = (name, lines, head = '# @Rpc') => `${head}\n${lines}\n${name}! : {} => Str\n${name}! = |{}| "x"\n`;
  const dir = app('who', {
    'app/Start.lynroc': '# @Init\nstart! : {} => {}\nstart! = |{}| {\n    _ = Db.scalar!("SELECT COUNT(*) FROM a", [])\n    Auth.grant!("staff", ["items.*"])\n}\n',
    'app/Who.lynroc': [fn('open', '# @Public'), fn('inside', '# @Auth'), fn('staff', '# @Auth("admin", "staff")'), fn('add', '# @Permission("items.add")'), fn('both', '# @Auth("staff")\n# @Permission("items.add")'),
      fn('feed', '# @Auth', '# @Route("GET", "/feed")'), fn('all', '', '# @Route("GET", "/all")').replace('\n\n', '\n')].join('\n'),
    'ui/pages/index.lynroc': '# @Page("/")\nIndex! : Val => Html\nIndex! = |_props| <p>Hello</p>\n',
    'ui/pages/secret.lynroc': '# @Page("/secret")\n# @Permission("items.see")\nSecret! : Val => Html\nSecret! = |_props| <p>Hello</p>\n',
    'database/migrations/001_a.sql': 'CREATE TABLE a (n INTEGER);\n-- down\nDROP TABLE a;\n',
  }, { database: 'database/app.sqlite' });
  let r = await run(['list', dir]);
  for (const [what, may] of [['/', 'everybody'], ['/secret', 'permission items.see'], ['Who.open', 'everybody'], ['Who.inside', 'signed in'], ['Who.staff', 'role admin or staff'], ['Who.add', 'permission items.add'],
    ['Who.both', 'role staff, permission items.add'], ['GET +/feed', 'signed in'], ['GET +/all', 'everybody']]) {
    check(new RegExp(`^ +${what} .*  ${may}$`, 'm').test(r.out), `lynroc list: ${what} is for ${may}`, r.out);
  }
  const j = JSON.parse((await run(['list', dir, '--json'])).out);
  same([j.routes.find(x => x.path === '/secret').access, j.endpoints.find(x => x.path === '/feed').access, j.rpcAccess['Who.staff']], ['permission items.see', 'signed in', 'role admin or staff'], 'and with --json');
  r = await run(['migrate', dir]);
  check(r.code === 0 && /001_a/.test(r.out), 'migrate makes the table that a function with @Init reads', r.out);
  const s = await serve(dir);
  same((await ask(s, '/')).status, 200, 'and then the app starts');
  await s.stop();
  r = await run(['migrate', dir, '--back']);
  check(r.code === 0 && /001_a/.test(r.out), 'which can be undone too', r.out);
}
{
  const r = await run(['build', site]);
  check(r.code === 0, 'lynroc build', r.out);
  const out = fs.mkdtempSync(path.join(TMP, 'moved-'));
  fs.cpSync(path.join(site, 'build'), out, { recursive: true });
  const names = fs.readdirSync(out, { recursive: true }).map(String);
  check(!names.some(n => /\.env|\.lynroc|\.sqlite|\.roc$/.test(n)), 'the folder has no source, no database and no .env', names);
  for (const n of names) {
    const f = path.join(out, n);
    if (!fs.statSync(f).isFile()) continue;
    const bytes = fs.readFileSync(f);
    check((/build.(cov|asan)/.test(LYNROC) || !bytes.includes(ROOT) && !bytes.includes(os.homedir())) && !bytes.includes('nothing-real'), `H-32: ${n} names no folder of this computer and no secret`);
  }
  const bin = path.join(out, 'app');
  const none = await run(['--port', '0'], { bin, cwd: out, env: { APP_ENV: 'production', APP_KEY: '' }, timeout: 20000 });
  check(none.code !== 0 && /APP_KEY/.test(none.out), 'H-05: production doesn\'t start without APP_KEY', none.out);
  const weak = await run(['--port', '0'], { bin, cwd: out, env: { APP_ENV: 'production', APP_KEY: 'secret' }, timeout: 20000 });
  check(weak.code !== 0 && /APP_KEY/.test(weak.out), 'H-05: nor with a weak one', weak.out);
  const env = { APP_ENV: 'production', APP_KEY: KEY, PATH: '/usr/bin:/bin', LYN_ROC: '/nonexistent' };
  same((await run(['migrate'], { bin, cwd: '/', env })).code, 0, 'the built program does its migrations');
  const s = await serve(out, { bin, cwd: '/', env });
  const p = await open(s, '/');
  await p.click('button');
  same([p.status, p.text('b'), p.errors], [200, '1', []], 'and serves its page without Roc, from any folder');
  p.close();
  same((await rpc(s, 'Index.wide', [4], { headers: { Origin: s.base } })).json?.result, wide, 'and counts in 128 bits as before');
  same((await ask(s, '/hello.txt')).text, 'hello', 'and its files');
  same((await rpc(s, 'Index.ask_for', ['Bo'], { headers: { Origin: s.base } })).status, 200, 'and its functions');
  check(await until(async () => /job Bo/.test((await sqlite(path.join(out, 'database/app.sqlite'), 'select text from notes')).out), 15000), 'and does its jobs', s.log.slice(-500));
  for (const u of ['/.hidden', '/lyn.json', '/app.json', '/app', '/database/app.sqlite', '/../lyn.json', '/%2e%2e/lyn.json', '/_lyn/studio', '/_lyn/studio/api/overview', '/_lyn/hmr'])
    check([400, 403, 404].includes((await ask(s, u)).status), `H-10: ${u} isn't there in production`, String((await ask(s, u)).status));
  await s.stop();
  const own = await run(['build', site, '--out', site]);
  check(own.code !== 0 && fs.existsSync(path.join(site, 'ui/pages/index.lynroc')), 'lynroc build doesn\'t write over the app itself', own.out);
}
done('cli');
