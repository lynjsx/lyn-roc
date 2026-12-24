// The guides. Every sample of Roc names its file in its first line; a guide's samples together are an app, which is
// checked and served, and every page of it is opened. After that, what the guide says about them is tried.
import fs from 'node:fs';
import path from 'node:path';
import { app, serve, open, rpc, ask, run, check, same, done, sleep, ROOT } from './lib.mjs';

const only = process.argv[2];
const read = f => fs.readFileSync(path.join(ROOT, f), 'utf8');
const TEXTS = ['README.md', 'SECURITY.md', 'llms.txt', 'PORTING_NOTES.md', ...fs.readdirSync(path.join(ROOT, 'docs')).filter(f => f.endsWith('.md')).map(f => `docs/${f}`)];
const GUIDES = TEXTS.filter(f => f.endsWith('.md') && (!only || path.basename(f) === `${only}.md`));

const signIn = async (s, email, password) => (await rpc(s, 'Accounts.sign_in', [email, password])).cookie;
const sql = (dir, q) => run([path.join(dir, 'database/app.sqlite'), q], { bin: 'sqlite3' });
const upload = (s, name, type, content) => ask(s, '/photos', { method: 'POST', headers: { 'Content-Type': 'multipart/form-data; boundary=b' }, body: `--b\r\nContent-Disposition: form-data; name="photo"; filename="${name}"\r\nContent-Type: ${type}\r\n\r\n${content}\r\n--b--\r\n` });

const TESTS = {
  README: s => TESTS['getting-started'](s),
  async 'getting-started'(s) {
    const p = await open(s, '/');
    const [less, more, order] = p.all('button');
    await p.click(more);
    same([p.text('b'), p.text('p')], ['3', 'Total: 75'], 'the page follows its state');
    await p.click(order);
    await p.idle(50);
    check(p.document.body.textContent.includes('Ordered: 3'), 'a function of the server answers');
    for (let i = 0; i < 3; i++) await p.click(less);
    check(less.disabled, 'a button is disabled by a condition');
    p.close();
  },
  async pages(s) {
    const get = async u => { const r = await ask(s, u); return [r.status, r.headers.location, r.text]; };
    const [, , home] = await get('/?q=Tea');
    check(home.includes('/products/pot') && !home.includes('/products/mug') && home.includes('/shop.css') && home.includes('<title>Shop</title>'), 'values behind the ?', home);
    const [st, , pot] = await get('/products/pot');
    check(st === 200 && pot.includes('34.00'), 'a part of the address', pot);
    check((await get('/products/pot?sku=mug'))[2].includes('Teapot'), 'it wins over a value behind the ?');
    const [gone, , why] = await get('/products/none');
    check(gone === 404 && why.includes('no such product'), 'Lyn.throw! gives the status', why);
    same((await get('/old-shop')).slice(0, 2), [302, '/'], 'a redirect');
    const [no, , page] = await get('/nowhere');
    check(no === 404 && page.includes('There is no such page') && page.includes('<nav>'), '@NotFound in its layout', page);
    check(!(await get('/print'))[2].includes('<nav>'), '@NoLayout');
  },
  async components(s) {
    const home = await ask(s, '/');
    check(home.text.includes('Hello, Ada!') && home.text.includes('Welcome back.') && home.text.includes('Hello, World!'), 'props and children', home.text);
    const p = await open(s, '/notes');
    const out = () => p.all('.counter output').map(e => e.textContent);
    same(out(), ['1 x 2 = 2', '10 x 2 = 20'], 'state starts with the props');
    await p.click(p.all('.counter button')[1]);
    same(out(), ['1 x 2 = 2', '11 x 2 = 22'], 'each use has its own, and what is worked out follows');
    same(p.all('li').map(e => [e.className, e.textContent]), [['urgent', 'Water the plants'], ['', 'Read a book']], 'a list with a condition');
    await p.click('input[type=checkbox]');
    same(p.all('li').length, 1, 'a filter follows state');
    await p.click('input[type=checkbox]');
    await p.type('form input', ' <Milk> ');
    await p.submit('form');
    await p.idle(50);
    same([p.all('li').at(-1).textContent, p.find('form input').value], ['<Milk>', ''], 'a handler waits for the server');
    await p.submit('form');
    await p.idle(50);
    check(p.errors.some(e => e.includes('A note needs a text.')) || p.document.body.textContent.includes('A note needs a text.'), 'what the server refuses is said', p.errors);
    same(p.all('li').length, 3, 'and ends the handler');
    p.close();
  },
  async context(s) {
    const p = await open(s, '/');
    for (const b of p.all('button')) await p.click(b);
    same(p.text('.badge'), '2 in the cart', 'one value for all');
    p.close();
  },
  async 'browser-stdlib'(s) {
    const p = await open(s, '/');
    const texts = () => ['a', 'b', 'c'].map(id => p.text('#' + id));
    same(texts(), ['Ada has 3 letters', '0 little', 'ADA, GRACE'], 'made by the server');
    await p.click('button');
    same(texts(), ['Grace has 5 letters', '1,170 a lot', 'ADA, GRACE'], 'and by the browser');
    p.close();
  },
  async endpoints(s) {
    const p = await open(s, '/');
    await p.type('input', 'Tea <b>');
    await p.submit('form');
    await p.idle(50);
    same([p.all('li').map(e => e.textContent), p.find('input').value], [['1 x Tea <b>'], ''], 'a function of the server adds a row');
    p.close();
    same([(await rpc(s, 'Items.add_item', ['x', 0])).status, (await rpc(s, 'Items.add_item', ['x', 'one'])).status, (await rpc(s, 'Items.add_item', [' ', 1])).json.error], [422, 422, 'The name has 1 to 100 characters.'], 'and refuses');
    same([(await ask(s, '/api/items/1')).json, (await ask(s, '/api/items/9')).status], [{ id: 1, name: 'Tea <b>', count: 1 }, 404], 'a route');
    same((await ask(s, '/api/items', { method: 'POST', body: '{}', headers: { 'Content-Type': 'application/json' } })).status, 401, 'with a guard');
    check((await ask(s, '/items.csv')).text.includes('Tea <b>') && (await ask(s, '/feed.xml')).headers['content-type'].startsWith('application/xml'), 'CSV and XML');
    const busy = [];
    for (let i = 0; i < 20; i++) busy.push((await rpc(s, 'Items.add_item', ['', 1])).status);
    check(busy.includes(429), 'a limit', busy);
  },
  async 'auth-and-middleware'(s, dir) {
    const { pbkdf2Sync, randomBytes } = await import('node:crypto'), salt = randomBytes(16), b64 = b => b.toString('base64url');
    const text = `$lyn-pbkdf2-sha256$600000$${b64(salt)}$${b64(pbkdf2Sync('ada password', salt, 600000, 32, 'sha256'))}`; // what Auth.hash_password! makes
    await sql(dir, `INSERT INTO users VALUES (1,'ada@example.com','Ada','editor','${text}'),(2,'bo@example.com','Bo','member','${text}'); INSERT INTO posts VALUES (1,1,'a'),(2,2,'b'),(3,2,'c')`);
    const p = await open(s, '/login');
    await p.type('input[type=email]', 'ada@example.com');
    await p.type('input[type=password]', 'wrong');
    await p.submit('form');
    await p.until(() => /Wrong address or password/.test(p.document.body.textContent + p.errors.join()), 'the refusal');
    check(true, 'a wrong password is said');
    p.close();
    const ada = await signIn(s, 'ada@example.com', 'ada password'), bo = await signIn(s, ' BO@example.com ', 'ada password');
    const page = async cookie => ask(s, '/account', { cookie });
    same([(await page('')).status, (await page('')).headers.location], [302, '/login'], 'a guest is sent to the sign-in');
    check((await page(ada)).text.includes('You may delete any post') && !(await page(bo)).text.includes('You may delete any post') && !(await page(ada)).text.includes(text.slice(0, 12)), 'what a permission shows');
    const did = async (f, id, cookie) => { const r = await rpc(s, `Accounts.${f}`, [id], { cookie }); return r.json?.ok ? r.json.result : r.status; };
    same([await did('delete_post', 1, bo), await did('delete_post', 2, bo), await did('delete_any', 3, bo), await did('delete_any', 3, ada), await did('delete_post', 1, '')], [false, true, 403, true, 401], 'one\'s own posts, and a permission');
    const first = await rpc(s, 'Visits.visit', []);
    same([first.json.result, (await rpc(s, 'Visits.visit', [], { cookie: first.cookie })).json.result], [1, 2], 'a session without an account');
    await rpc(s, 'Accounts.sign_out', [], { cookie: ada });
    same((await page(ada)).status, 302, 'signed out');
  },
  async database(s) {
    const p = await open(s, '/');
    await p.click('button');
    await p.idle(50);
    same(p.all('li').map(e => e.textContent), ['Ada: 40.00', 'Grace: 11.00'], 'money moves');
    p.close();
    same([(await rpc(s, 'Index.send', [1, 2, 999999])).status, (await rpc(s, 'Index.send', [1, 99, 100])).status, (await rpc(s, 'Index.send', [1, 2, -5])).status], [422, 422, 422], 'or it doesn\'t');
    same((await rpc(s, 'Index.send', [2, 1, 1000])).json.result.map(a => a.cents), [5000, 100], 'and nothing is lost');
  },
  async 'uploads-and-storage'(s) {
    const ok = await upload(s, 'a.png', 'image/png', '\x89PNG\r\n\x1a\n' + '\0'.repeat(30)), page = await upload(s, 'a.html', 'image/png', '<html><script>1</script></html>');
    same([ok.status, (await ask(s, ok.json?.url || '/none')).status, page.status], [200, 200, 422], 'a picture is kept, a page is not');
    same((await ask(s, (ok.json?.url || '').replace(/.$/, c => (c === '0' ? '1' : '0')))).status >= 400, true, 'nor does a changed address open it');
  },
  async mail(s, dir) {
    const p = await open(s, '/');
    await p.type('textarea', 'Is it hot?');
    await p.submit('form');
    await p.until(() => /Thank you/.test(p.text('form')), 'the thanks');
    check(fs.readFileSync(path.join(dir, '.lyn-cache/mail.log'), 'utf8').includes('Is it hot?'), 'the mail is in the log');
    p.close();
  },
  async cache(s) {
    const get = async () => /<p>(\d+)<\/p>/.exec((await ask(s, '/')).text)?.[1], a = await get();
    await sleep(1100);
    same([/^\d+$/.test(a), await get()], [true, a], 'the same a second later');
  },
  async 'queue-and-schedule'(s) {
    const id = (await rpc(s, 'Reports.order', ['May'])).json.result;
    let st; for (let i = 0; i < 100 && st !== 'completed'; i++) { st = (await rpc(s, 'Reports.state_of', [id])).json.result; await sleep(50); }
    same(st, 'completed', 'a job is done');
  },
  async live(s) {
    const a = await open(s, '/'), b = await open(s, '/');
    await a.click('button');
    await b.until(() => b.text('button') === '1 votes', 'the other page');
    check(true, 'a value follows for others');
    a.close(); b.close();
  },
  async admin(s) {
    const call = (fn, args) => ask(s, '/_lyn/admin/api/call', { method: 'POST', body: JSON.stringify({ fn, args }), headers: { 'X-Lyn-Admin': '1', 'Content-Type': 'application/json' } });
    const [list, paid] = [await call('Orders.orders', []), await call('Orders.mark_paid', [1])];
    check(list.status !== 404 && paid.status !== 404, 'the console knows both functions', [list.text, paid.text]);
  },
};

for (const guide of GUIDES) {
  const name = path.basename(guide, '.md'), files = {};
  let first = '';
  for (const [, lang, code] of read(guide).matchAll(/^```(\w+)\n(.*?)^```/gms)) {
    const at = /^(?:#|--) ([\w./[\]:-]+\.(?:lynroc|sql))( \(continued\))?\n/.exec(code);
    if ((lang === 'roc' || lang === 'sql') && !at) { check(false, `${guide}: a sample that names no file`, code.slice(0, 200)); continue; }
    if (!at) continue;
    if (/\.lynroc$/.test(at[1])) first ||= at[1];
    files[at[1]] = (at[2] ? files[at[1]] + '\n' : '') + code.slice(at[0].length);
  }
  if (!first) continue;
  const dir = app(name, files, { database: 'database/app.sqlite', ...(files[Object.keys(files).find(f => /CREATE TABLE users/i.test(files[f]))] ? { auth: { table: 'users' } } : {}) });
  const c = await run(['check', dir]);
  if (!check(c.code === 0, `${guide}: its samples compile`, c.out.slice(0, 1800))) continue;
  if (Object.keys(files).some(f => f.endsWith('.sql'))) {
    const m = await run(['migrate', dir]);
    check(m.code === 0, `${guide}: its migrations`, m.out);
  }
  const s = await serve(dir, { env: { MAIL_DRIVER: 'log', LYN_ADMIN_PASSWORD: 'docs admin' } });
  try {
    for (const p of JSON.parse((await run(['list', dir, '--json'])).out).routes) {
      if (/[:[{]/.test(p.path)) continue;
      const w = await open(s, p.path);
      check((w.status < 400 || w.status === 401 || w.status === 403) && w.errors.length === 0, `${guide}: ${p.path}`, [w.status, ...w.errors, s.log.slice(-600)]);
      w.close();
    }
    await TESTS[name]?.(s, dir);
  } catch (e) {
    check(false, `${guide}: ${e.message}`, `${e.stack}\n${s.log.slice(-800)}`);
  }
  await s.stop();
}

// What the pages say about each other, the command line, the settings, and names
if (!only) {
  const anchors = f => [...read(f).matchAll(/^#+ (.*)$/gm)].map(m => m[1].toLowerCase().replace(/[^\w\- ]/g, '').replace(/ /g, '-'));
  for (const f of TEXTS) {
    const text = read(f);
    for (const [, to] of text.replace(/^```.*?^```/gms, '').matchAll(/\]\(([^)\s]+)\)/g)) {
      if (/^(https?|mailto):/.test(to)) continue;
      const [file, part] = to.split('#'), at = file ? path.join(path.dirname(f), file) : f;
      check(fs.existsSync(path.join(ROOT, at)) && (!part || anchors(at).includes(part)), `${f}: the link ${to}`);
    }
    for (const [, file] of text.matchAll(/`((?:src|tests|tools|runtime|docs|examples|platform)\/[\w./-]+)`/g)) check(file === 'src/pages/' || fs.existsSync(path.join(ROOT, file)), `${f}: ${file} exists`);
    check(!/phpeir|zero-dependency|100%|\bparity\b|byte-for-byte|production-ready/i.test(text), `${f}: no claims from elsewhere`);
  }
  const src = fs.readdirSync(path.join(ROOT, 'src')).map(f => read(`src/${f}`)).join('\n');
  const quoted = new Set([...src.matchAll(/"([A-Z][A-Z_]{3,})"/g)].map(m => m[1]));
  const told = new Set([...read('docs/cli.md').matchAll(/`([A-Z][A-Z_]{3,})`/g)].map(m => m[1]));
  told.delete('PATH');
  same([...told].filter(n => !quoted.has(n)), [], 'the settings in docs/cli.md are read');
  const own = new Set([...src.matchAll(/(?:lyn_env_get\([^"\n]*|getenv\()"([A-Z_]+)"/g)].map(m => m[1]).concat([...quoted].filter(n => /^(LYN|APP)_/.test(n))));
  for (const n of ['TMPDIR', 'PATH', 'SDKROOT', 'DEVELOPER_DIR']) own.delete(n); // the system's
  same([...own].filter(n => !told.has(n)).sort(), [], 'docs/cli.md tells about every setting that is read');
  // Every function of the platform that a text speaks of is there
  const has = {};
  for (const f of fs.readdirSync(path.join(ROOT, 'platform')).filter(f => f.endsWith('.roc'))) has[f.slice(0, -4)] = new Set([...read(`platform/${f}`).matchAll(/^ {4}([a-z_]+!?) :/gm)].map(m => m[1]));
  for (const f of TEXTS) for (const [all, mod, name] of read(f).matchAll(/\b([A-Z]\w+)\.([a-z_]+!?)(?=[(`])/g)) if (has[mod] && name !== 'roc') check(has[mod].has(name), `${f}: ${all} is in the platform`);
  const help = (await run(['help'])).out;
  for (const [, cmd] of help.matchAll(/^ {2}lynroc ([a-z][\w:]*)/gm)) check(read('docs/cli.md').includes(`\`lynroc ${cmd}`), `docs/cli.md: lynroc ${cmd}`);
  const VERSION = 'incubating: early, not security-reviewed, may change';
  for (const f of ['README.md', 'docs/limits.md', 'docs/security.md', 'docs/getting-started.md', 'SECURITY.md', 'llms.txt']) check(read(f).includes(VERSION), `${f}: "${VERSION}"`);
  check(help.includes(VERSION), 'lynroc help says it too');
}
done('docs');
