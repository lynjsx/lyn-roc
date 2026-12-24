// lynroc clear deletes what Lyn made in the cache folder, and never anything of the app.   node tests/test_clear.mjs
// Every app here is made in a new folder below the temporary one, and nothing else is ever given to clear.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { check, done, run, same, view } from './lib.mjs';

const TOP = fs.realpathSync(os.tmpdir()), BASE = fs.mkdtempSync(path.join(TOP, 'lyn-clear-'));
if (!BASE || BASE === TOP || !BASE.startsWith(TOP + path.sep) || fs.readdirSync(BASE).length) throw new Error(`not a new folder: ${BASE}`);
process.on('exit', () => fs.rmSync(BASE, { recursive: true, force: true }));

// ---- What differs between the languages that share this core
const EXT = 'lynroc';
const INDEX = view('Index', '', '<main><h1>Home</h1></main>', '# @Page("/")');
const HASH = '0123456789abcdef', LONG = HASH.repeat(4);
const COMPILED = [`bin/app_${HASH}_dev.so`, `bin/new_12_${HASH}.so`, 'gen/Page.roc', 'gen/main.roc', 'gen/main.roc.tmp.12.3', 'platform/main.roc', 'platform/targets/x64glibc/bridge.o'];
const LIKE_THEM = ['bin/app_old', 'bin/app_start.sh', 'bin/new_user', 'gen/Notes.roc', 'gen/notes.txt', 'platform/Other.roc'];
/** What lynroc makes in gen/ says so, because its name is the one of a file of the app */
const text = f => (/^gen\/.*\.roc/.test(f) && COMPILED.includes(f) ? '## Made by lynroc\n' : `in ${f}\n`);
// ----

const MADE = [...COMPILED, `data/${LONG}.cache`, 'mail.log', 'dev-key', `remote-ui-${LONG}.json`, 'studio/on.json', 'studio/schedule.json', 'studio/schedule.lock',
  'studio/mail/0001700000000000-0a1b2c3d.json', `studio/runs/0001700000000000-0a1b2c3d-${LONG.slice(0, 40)}.run`, `studio/locks/${LONG.slice(0, 40)}.lock`, `studio-demos/studio_demo_0a1b2c3d4e5f/ui/pages/index.${EXT}`];
/** Names that are nearly Lyn's: an app's own, or somebody else's */
const STRANGERS = [...LIKE_THEM, 'data/customers.csv', 'data/2024.cache', 'studio/index.html', 'studio/mail/list.json', 'remote-ui-notes.json', 'mine.txt', 'photos/a.txt'];

const write = (dir, files) => files.forEach(f => { fs.mkdirSync(path.dirname(path.join(dir, f)), { recursive: true }); fs.writeFileSync(path.join(dir, f), text(f)); });
/** Everything below a folder: [path, what is in it or where it points] */
const all = (dir, at = '') => fs.readdirSync(path.join(dir, at), { withFileTypes: true }).sort((a, b) => (a.name < b.name ? -1 : 1)).flatMap(e => {
  const p = path.join(at, e.name);
  return e.isDirectory() ? [[p, 'a folder'], ...all(dir, p)] : [[p, e.isSymbolicLink() ? `-> ${fs.readlinkSync(path.join(dir, p))}` : fs.readFileSync(path.join(dir, p), 'utf8')]];
});
/** What isn't as it was: nothing, when a test passes */
const changed = (before, now) => { const a = before.map(String), b = now.map(String); return [...a.filter(f => !b.includes(f)).map(f => `gone: ${f}`), ...b.filter(f => !a.includes(f)).map(f => `new: ${f}`)]; };
const files = dir => all(dir).filter(f => f[1] !== 'a folder').map(f => f[0]);
let made = 0;
/** An app in <new folder>/shop, and that new folder, which is all a test compares */
const shop = (config = {}) => {
  const up = path.join(BASE, String(++made)), dir = path.join(up, 'shop');
  write(dir, ['.env', 'app/tax.txt', 'data/customers.csv', 'bin/run.sh', 'public/style.css', 'database/migrations/001_a.sql', 'database/app.sqlite', 'storage/a.pdf', '.git/HEAD', 'README.md']);
  write(up, ['letters/mum.txt']);
  fs.mkdirSync(path.join(dir, 'ui/pages'), { recursive: true });
  fs.writeFileSync(path.join(dir, `ui/pages/index.${EXT}`), INDEX);
  const set = more => fs.writeFileSync(path.join(dir, 'lyn.json'), JSON.stringify({ name: 'Shop', sources: ['ui'], database: 'database/app.sqlite', ...config, ...more }));
  set({});
  return { up, dir, set };
};
const clear = dir => {
  if (!dir.startsWith(BASE + path.sep)) throw new Error(`not one of this test's folders: ${dir}`);
  return run(['clear', dir]);
};

// ---------------------------------------------------------------------------------------------------------------------
// A folder that is the app's, holds it or holds something of it: refused, and every file is still there
// ---------------------------------------------------------------------------------------------------------------------
const noCase = (() => { write(BASE, ['case']); return fs.existsSync(path.join(BASE, 'CASE')); })();
const refused = [
  ['.', 'the app itself'], ['./', 'the app itself'], ['..', 'the app itself'], ['ui/..', 'the app itself'], [s => s.dir, 'the app itself'], [s => `${s.dir}/`, 'the app itself'],
  [s => { fs.symlinkSync(s.dir, path.join(s.up, 'link')); return '../link'; }, 'the app itself'],
  ['ui', "the app's ui"], ['public', "the app's public"], ['database', "the app's database/migrations"], ['database/migrations', "the app's database/migrations"],
  ['app', "the app's app"], ['storage', "the app's storage"], ['.git', "the app's .git"],
  ['var', "the app's var/shop.sqlite", { database: 'var/shop.sqlite' }],
  ['.lyn-cache', "the app's .lyn-cache/shop.sqlite", { database: '.lyn-cache/shop.sqlite' }],
  ...(noCase ? [['UI', "the app's ui"], ['../SHOP', 'the app itself']] : []),
];
for (const [cache, holds, config] of refused) {
  const s = shop(config), name = typeof cache === 'string' ? cache : cache(s);
  s.set({ cache: name });
  if (config) write(s.dir, [config.database]);
  write(path.resolve(s.dir, name), MADE); // Lyn's own files there stay as well: nothing at all goes
  const before = all(s.up), r = await clear(s.dir);
  same([r.code, r.out.trim(), changed(before, all(s.up))], [1, `lyn.json's "cache" is ${name}, which holds ${holds}: nothing was deleted`, []], `"cache": "${typeof cache === 'string' ? cache : holds + ', by another path'}"`);
}
{ /* sources elsewhere, and a source folder that is a link in the cache folder */
  const s = shop({ sources: ['ui', '../shared/ui'], cache: '../shared' });
  write(s.up, ['shared/ui/a.txt']);
  const before = all(s.up), r = await clear(s.dir);
  same([r.code, r.out.includes('holds the app\'s ../shared/ui'), changed(before, all(s.up))], [1, true, []], `sources outside of the app: ${r.out}`);
  const t = shop({ sources: ['tmp/ui'], cache: 'tmp' });
  fs.mkdirSync(path.join(t.dir, 'tmp'));
  fs.symlinkSync(path.join(t.dir, 'ui'), path.join(t.dir, 'tmp/ui'));
  const was = all(t.up), q = await clear(t.dir);
  same([q.code, q.out.includes('holds the app\'s tmp/ui'), changed(was, all(t.up))], [1, true, []], `sources by a link: ${q.out}`);
}

// ---------------------------------------------------------------------------------------------------------------------
// A folder of its own in the app, or one that others use too: what Lyn made goes, the rest stays
// ---------------------------------------------------------------------------------------------------------------------
for (const cache of ['tmp/lyn', '../shared', 'storage/cache']) {
  const s = shop({ cache }), at = path.join(s.dir, cache);
  write(at, [...MADE, ...STRANGERS]);
  const r = await clear(s.dir);
  same([r.code, r.out, files(at)], [0, '', [...STRANGERS].sort()], `"${cache}": what others put there`);
  check(fs.existsSync(path.join(s.dir, 'data/customers.csv')) && fs.existsSync(path.join(s.dir, 'storage/a.pdf')), `"${cache}": the app`);
}
{
  const s = shop({ cache: 'tmp/lyn' }), at = path.join(s.dir, 'tmp/lyn');
  write(at, MADE);
  const r = await clear(s.dir);
  same([r.code, fs.existsSync(at), fs.existsSync(path.join(s.dir, 'tmp'))], [0, false, true], 'nothing else in it: the folder goes too');
}

// ---------------------------------------------------------------------------------------------------------------------
// .lyn-cache, links, and a folder that isn't there
// ---------------------------------------------------------------------------------------------------------------------
{
  const s = shop(), at = path.join(s.dir, '.lyn-cache'), letters = path.join(s.up, 'letters');
  const before = all(s.up), none = await clear(s.dir);
  same([none.code, none.out, changed(before, all(s.up))], [0, '', []], 'no cache folder yet');
  write(at, [...MADE, 'anything']);
  fs.symlinkSync(letters, path.join(at, 'link'));
  fs.symlinkSync(letters, path.join(at, 'gen/link'));
  same([(await clear(s.dir)).code, changed(before, all(s.up))], [0, []], '.lyn-cache is deleted whole; what a link in it points at stays');
}
for (const name of ['letters', 'away/.lyn-cache']) {
  const s = shop(), to = path.join(s.up, name), at = path.join(s.dir, '.lyn-cache');
  write(to, MADE);
  write(to, ['mum.txt']);
  fs.symlinkSync(path.join(s.up, 'letters'), path.join(to, 'more'));
  fs.symlinkSync(to, at);
  const r = await clear(s.dir);
  same([r.code, fs.readdirSync(s.dir).includes('.lyn-cache'), files(to), files(path.join(s.up, 'letters')).filter(f => f !== 'more')], [0, true, name === 'letters' ? ['more', 'mum.txt'] : [], ['mum.txt']], `.lyn-cache is a link to ${name}`);
}
if (process.getuid && process.getuid() !== 0) {
  const s = shop({ cache: 'tmp/lyn' }), bin = path.join(s.dir, 'tmp/lyn/bin');
  write(path.join(s.dir, 'tmp/lyn'), MADE);
  fs.chmodSync(bin, 0o500);
  const r = await clear(s.dir);
  fs.chmodSync(bin, 0o700);
  same([r.code, r.out.includes(`tmp/lyn/bin/`), r.out.includes("can't be deleted")], [1, true, true], `a file that can't be deleted is named: ${r.out}`);
}

if (process.getuid && process.getuid() !== 0) {
  const s = shop({ cache: 'tmp/lyn' }), at = path.join(s.dir, 'tmp/lyn'), mail = path.join(at, 'studio/mail');
  write(at, MADE);
  fs.chmodSync(mail, 0);
  const r = await clear(s.dir);
  fs.chmodSync(mail, 0o700);
  same([r.code, r.out.includes(`tmp/lyn/studio/mail can't be deleted`), files(at)], [1, true, MADE.filter(f => /^studio\/mail/.test(f))], `a folder that can't be read is named, and the rest goes: ${r.out}`);
  const t = shop(), own = path.join(t.dir, '.lyn-cache');
  write(own, MADE);
  fs.chmodSync(path.join(own, 'studio/mail'), 0);
  const q = await clear(t.dir);
  fs.chmodSync(path.join(own, 'studio/mail'), 0o700);
  same([q.code, q.out.includes(`.lyn-cache/studio/mail can't be deleted`), files(own)], [1, true, MADE.filter(f => /^studio\/mail/.test(f))], `in .lyn-cache too: ${q.out}`);
}
{ /* no folder at all, and one that can't be looked into or found */
  const s = shop({ cache: 'notes.txt' });
  write(s.dir, ['notes.txt']);
  const before = all(s.up), r = await clear(s.dir);
  same([r.code, r.out.includes("notes.txt can't be deleted"), changed(before, all(s.up))], [1, true, []], `the cache folder is a file: ${r.out}`);
  const t = shop();
  fs.symlinkSync('.lyn-cache', path.join(t.dir, '.lyn-cache'));
  const was = all(t.up), q = await clear(t.dir);
  same([q.code, q.out.includes(".lyn-cache can't be deleted"), changed(was, all(t.up))], [1, true, []], `a link to itself: ${q.out}`);
  const u = shop({ cache: 'notes.txt/cache' });
  write(u.dir, ['notes.txt']);
  const is = all(u.up), p = await clear(u.dir);
  same([p.code, p.out, changed(is, all(u.up))], [0, '', []], `a cache folder below a file, so that there is none: ${p.out}`);
  const none = await clear(path.join(u.up, 'no-app'));
  same([none.code, /[Nn]o folder|There is no/.test(none.out)], [1, true], `no app: ${none.out}`);
}

// ---------------------------------------------------------------------------------------------------------------------
// A real app: it runs after clear, and a build deletes nothing of it either, also when the cache folder is the app's
// ---------------------------------------------------------------------------------------------------------------------
{
  const s = shop({ cache: 'tmp/lyn' }), at = path.join(s.dir, 'tmp/lyn');
  const first = await run(['build', s.dir]), there = fs.existsSync(at);
  const r = await clear(s.dir);
  same([first.code, there, r.code, fs.existsSync(at)], [0, true, 0, false], `everything a build writes is in the list of names: ${first.out}${r.out}${fs.existsSync(at) ? files(at) : ''}`);
  const again = await run(['check', s.dir]);
  same(again.code, 0, `and the app runs again: ${again.out}`);
}
{
  const s = shop({ cache: '.' }), old = new Date(Date.now() - 30 * 86400000);
  const own = [...LIKE_THEM.filter(f => !/^platform/.test(f)), 'data/customers.csv', 'studio/mail/list.json'];
  write(s.dir, own);
  own.forEach(f => fs.utimesSync(path.join(s.dir, f), old, old));
  const before = files(s.dir), r = await run(['build', s.dir]), after = files(s.dir);
  same([r.code, before.filter(f => !after.includes(f))], [0, []], `a build in the app's own folder: ${r.out}`);
}

done('clear');
