// The framework's own files, the app's public files and its pages are found from whatever folder the server is
// started in, through symlinks, and in a new project.   node tests/test_anywhere.mjs
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { LYNROC, TMP, app, ask, check, done, run, same, serve, view } from './lib.mjs';

const FILES = ['lyn.js', 'blocks.js', 'context.js', 'server.js', 'live.js', 'nav.js', 'hmr.js'];
const tmp = path.join(TMP, 'anywhere');
fs.rmSync(tmp, { recursive: true, force: true });
fs.mkdirSync(path.join(tmp, 'far away/deeper'), { recursive: true });

const dir = app('any where', {
  'public/site.css': 'body{color:red}',
  'ui/pages/index.lynroc': view('Index', 'n = State.use!("n", 1)', '<button onClick={|| { $n = n + 1 }}>{n}</button>', '# @Page("/")'),
});

// the binary copied far from its sources, and links to it and to the app
const copied = path.join(tmp, 'far away/lynroc');
fs.copyFileSync(LYNROC, copied);
fs.chmodSync(copied, 0o755);
fs.symlinkSync(LYNROC, path.join(tmp, 'lynroc-link'));
fs.symlinkSync(path.join(tmp, 'lynroc-link'), path.join(tmp, 'far away/link-to-link'));
fs.symlinkSync(dir, path.join(tmp, 'app-link'));

async function all(what, dirArg, options) {
  const s = await serve(dirArg, options);
  try {
    const page = await ask(s, '/');
    check(page.status === 200 && page.text.includes('<button'), `${what}: the page`, page.text.slice(0, 200));
    const used = [...page.text.matchAll(/<script src="([^"]+)"/g)].map(m => m[1]);
    check(used.length >= 2, `${what}: the page has its scripts`, used);
    for (const url of used) { const r = await ask(s, url); check(r.status === 200 && r.text.length > 100 && /javascript/.test(r.headers['content-type']), `${what}: ${url}`, r.status); }
    for (const f of FILES) for (const at of ['/_lyn/', '/_lyn/assets/']) { const r = await ask(s, at + f); check(r.status === 200 && r.text.length > 100, `${what}: ${at}${f}`, r.status); }
    return { page, public: await ask(s, '/site.css') };
  } finally { await s.stop(); }
}

const places = [
  ['from the repository', dir, {}],
  ['from /', dir, { cwd: '/' }],
  ['from the app, as .', '.', { cwd: dir }],
  ['from ui/, as ..', '..', { cwd: path.join(dir, 'ui') }],
  ['from the home folder', dir, { cwd: os.homedir() }],
  ['with a relative path', path.relative(path.join(tmp, 'far away/deeper'), dir), { cwd: path.join(tmp, 'far away/deeper') }],
  ['the app through a symlink', path.join(tmp, 'app-link'), { cwd: '/' }],
  ['from inside the symlink', '.', { cwd: path.join(tmp, 'app-link') }],
  ['the binary through a symlink', dir, { lynroc: path.join(tmp, 'lynroc-link'), cwd: '/' }],
  ['the binary through a symlink to a symlink', dir, { lynroc: path.join(tmp, 'far away/link-to-link'), cwd: '/' }],
  ['a copy of the binary without its sources', dir, { lynroc: copied, cwd: '/' }],
  ['found with PATH', dir, { lynroc: 'lynroc', cwd: '/', env: { PATH: `${path.join(tmp, 'far away')}:${process.env.PATH}` } }],
];
for (const [what, arg, options] of places) {
  const r = await all(what, arg, options);
  same([r.public.status, r.public.text], [200, 'body{color:red}'], `${what}: public/site.css`);
}

// ---- a new project ----
const started = await run(['new', 'shop'], { cwd: tmp, bin: copied });
check(started.code === 0, 'lynroc new', started.out);
check((await run(['check', 'shop'], { cwd: tmp, bin: copied })).code === 0, 'a new project is right');
const fresh = await all('a new project', path.join(tmp, 'shop'), { lynroc: copied, cwd: '/' });
check(/<link rel="stylesheet" href="([^"]+)"/.test(fresh.page.text), 'a new project has its style');
const s = await serve(path.join(tmp, 'shop'), { cwd: '/' });
try {
  const css = (await ask(s, '/')).text.match(/<link rel="stylesheet" href="([^"]+)"/)[1];
  check((await ask(s, css)).status === 200, `a new project's ${css}`);
} finally { await s.stop(); }
const again = await run(['new', 'shop'], { cwd: tmp });
check(again.code !== 0, 'lynroc new leaves a folder that exists alone', again.out);
const nothing = await run(['serve', path.join(tmp, 'nothing-here')]);
check(nothing.code !== 0 && /no folder/i.test(nothing.out), 'serve says it when the folder is missing', nothing.out);

done('From anywhere');
