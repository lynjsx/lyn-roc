// Source files end in .lynroc or .lroc: both are read, side by side, and "extension" in lyn.json says which one new files get.
import fs from 'node:fs';
import path from 'node:path';
import { TMP, app, ask, check, done, hub, run, same, serve, sleep, view } from './lib.mjs';

const COMP = (name, body) => view(name, 'n = State.use!("n", 0)', `<b onClick={|| { $n = n + 1 }}>${body} {props.get("text")} {n}</b>`);
const SHELL = name => `${name}! : Val => Html\n${name}! = |props| <main id="own">{props.get("children")}</main>\n`;
const page = (name, markup, notes = '', vars = '') => view(name, vars, markup, notes);
const files = dir => fs.readdirSync(dir, { recursive: true }).map(String).filter(f => /\.(lynroc|lroc)$/.test(f)).sort();

/* ---------------- one app with both: pages, layout, 404 page, endpoint, components of the other kind, functions ---------------- */
const both = app('ext-both', {
  'ui/pages/layout.lroc': SHELL('Layout'),
  'ui/pages/index.lynroc': page('Index', '<Fresh text="from lynroc" />'),
  'ui/pages/blog/[slug].lroc': page('Post', '<Old text={props.get("slug")} />'),
  'ui/pages/not_found.lroc': page('NotFound', '<p>nothing here</p>'),
  'ui/pages/bad.lroc': page('Bad', '<p>never</p>', '', '_ = Lyn.throw!(500, "broken on purpose")'),
  'ui/Wrong.lroc': '# @Route("GET", "/api/wrong")\nwrong! : {} => Val\nwrong! = |{}| Lyn.throw!(500, "broken on purpose")\n',
  'ui/components/Fresh.lroc': COMP('Fresh', 'Fresh:'),
  'ui/components/Old.lynroc': COMP('Old', 'Old:'),
  'ui/Ping.lroc': '# @Route("GET", "/api/ping")\nping! : {} => Val\nping! = |{}| Lyn.obj([("ok", Lyn.bool(True))])\n',
  'ui/components/notes.lroc.txt': 'not a source', 'ui/components/.lroc': 'not a source', 'ui/components/Fresh.lroc~': 'not a source', 'ui/components/LOUD.LROC': 'not a source', 'ui/components/lroc': 'not a source',
});
let s = await serve(both, { env: { LYN_JOBS: 'off' } });
const github = hub('ext');
try {
  const get = async url => (await ask(s, url)).text;
  const home = await get('/');
  check(home.includes('<main id="own">') && home.includes('from lynroc'), 'a .lynroc page in a .lroc layout with a .lroc component', home);
  check((await get('/blog/hello')).includes('hello'), 'a .lroc page with a .lynroc component, its address without the ending');
  const missing = await ask(s, '/nowhere');
  same([missing.status, missing.text.includes('nothing here')], [404, true], 'the page for wrong addresses');
  same((await ask(s, '/api/ping')).json, { ok: true }, 'an endpoint');
  const bad = (await ask(s, '/api/wrong')).json;
  same([bad.error, bad.file, bad.line], ['broken on purpose', 'ui/Wrong.lroc', 3], 'an error names the file as it is');
  // A save, a new file and a rename are seen while the server runs
  const change = async (what, now, url, text) => {
    now();
    let got = '';
    for (const until = Date.now() + 60000; Date.now() < until && !got.includes(text); await sleep(150)) got = await get(url);
    check(got.includes(text), what, got.slice(0, 800));
  };
  await change('a saved .lroc file', () => fs.writeFileSync(path.join(both, 'ui/components/Fresh.lroc'), COMP('Fresh', 'Newer:')), '/', 'Newer:');
  await change('a new .lroc file', () => fs.writeFileSync(path.join(both, 'ui/pages/more.lroc'), page('More', '<p>more of it</p>')), '/more', 'more of it');
  await change('a renamed file keeps its address', () => { fs.writeFileSync(path.join(both, 'ui/pages/more.lynroc'), page('More', '<p>renamed</p>')); fs.unlinkSync(path.join(both, 'ui/pages/more.lroc')); }, '/more', 'renamed');
} finally { await s.stop(); }
const ok = await run(['check', both]);
same(ok.code, 0, `lynroc check: ${ok.out}`);
fs.renameSync(path.join(both, 'ui/components/Old.lynroc'), path.join(both, 'ui/components/Old.lroc'));
const again = await run(['check', both]);
same([again.code, again.out.includes('Old.lynroc')], [0, false], `after a rename nothing asks for the old file: ${again.out}`);
fs.writeFileSync(path.join(both, 'ui/pages/bad.lroc'), page('Bad', '<p>{nowhere}</p>'));
const wrongName = await run(['check', both]);
check(wrongName.code !== 0 && /bad\.lroc:6/.test(wrongName.out), 'what the Roc compiler says has the file and line', wrongName.out);
const alone = await run(['compile', path.join(both, 'ui/components/Fresh.lroc')]);
same([alone.code, alone.out.includes('Newer:')], [0, true], 'lynroc compile takes one too');

/* ---------------- the same in two files names both ---------------- */
const INDEX = page('Index', '<p>home</p>');
const problems = async (name, more, config) => { const r = await run(['check', app(name, { 'ui/pages/index.lynroc': INDEX, ...more }, config)]); return { bad: r.code !== 0, out: r.out }; };
const names = (r, ...parts) => r.bad && parts.every(p => r.out.includes(p));
let r = await problems('ext-twice', { 'ui/pages/about.lynroc': page('About', '<p>one</p>'), 'ui/pages/about.lroc': page('About', '<p>two</p>') });
check(names(r, 'about.lynroc', 'about.lroc'), 'one component in two files', r.out);
const TWO = (file, name) => ({ [`ui/pages/${file}.lynroc`]: `# @Module(${name}A)\n` + SHELL(name + 'One'), [`ui/pages/${file}.lroc`]: `# @Module(${name}B)\n` + SHELL(name + 'Two') });
r = await problems('ext-layouts', TWO('layout', 'Shell'));
check(names(r, 'are both the layout of this app', 'layout.lynroc', 'layout.lroc'), 'two layouts', r.out);
r = await problems('ext-notfound', { 'ui/pages/not_found.lynroc': '# @Module(GoneA)\n' + page('GoneOne', '<p>1</p>'), 'ui/pages/not_found.lroc': '# @Module(GoneB)\n' + page('GoneTwo', '<p>2</p>') });
check(names(r, 'are both the page for wrong addresses of this app', 'not_found.lynroc', 'not_found.lroc'), 'two pages for wrong addresses', r.out);
r = await problems('ext-pages', { 'ui/pages/faq.lynroc': '# @Module(FaqA)\n' + page('Faq', '<p>1</p>'), 'ui/pages/faq.lroc': '# @Module(FaqB)\n' + page('FaqToo', '<p>2</p>') });
check(names(r, 'already answers at /faq', 'faq.lynroc', 'faq.lroc'), 'two pages at one address', r.out);
const param = (nr, name) => page(`Show${nr}`, `<p>{props.get("${name}")}</p>`, `# @Module(Show${nr})`);
r = await problems('ext-params', { 'ui/pages/post/[id].lynroc': param('One', 'id'), 'ui/pages/post/[slug].lynroc': param('Two', 'slug') });
check(names(r, 'already answers at /post/[id]', '[id].lynroc', '[slug].lynroc'), 'two pages whose addresses differ only in the name of a part', r.out);
r = await problems('ext-params-ok', { 'ui/pages/post/[id].lynroc': param('One', 'id'), 'ui/pages/post/[id]/edit.lynroc': param('Two', 'id'), 'ui/pages/post/new.lynroc': page('Fresh', '<p>new</p>'), 'ui/pages/news/[id].lynroc': param('Three', 'id') });
same(r.bad, false, `pages with other addresses: ${r.out}`);

/* ---------------- "extension" in lyn.json ---------------- */
for (const [extension, end] of [[undefined, '.lynroc'], ['lynroc', '.lynroc'], ['lroc', '.lroc'], [null, '.lynroc']]) {
  const dir = app('ext-setting', {}, { extension });
  same([(await run(['ui:add', 'Badge', dir])).code, files(dir)], [0, [`ui/components/Badge${end}`]], `"extension": ${JSON.stringify(extension)}`);
}
for (const extension of ['roc', '.lroc', 'LROC', 7, ['lroc'], '', '../lroc']) {
  r = await problems('ext-wrong', {}, { extension });
  check(names(r, '"extension" has to be "lynroc" or "lroc"', 'lyn.json'), `a wrong "extension" is named: ${JSON.stringify(extension)}`, r.out);
  const added = await run(['ui:add', 'Badge', path.join(TMP, 'ext-wrong')]);
  same([added.code, fs.existsSync(path.join(TMP, 'ext-wrong/ui/components/Badge.lynroc'))], [0, true], 'and the usual one used');
}

// New projects and the kit, in the terminal
const fresh = name => { const dir = path.join(TMP, name); fs.rmSync(dir, { recursive: true, force: true }); return dir; };
const STARTER = ['account', 'components/tickets', 'pages/dashboard', 'pages/index', 'pages/layout', 'pages/login', 'pages/notfound', 'pages/register'];
const KEYS = ['name', 'sources', 'pages', 'components', 'extension', 'public'];
for (const [args, extension] of [[[], 'lynroc'], [['--ext=lroc'], 'lroc'], [['--ext', 'lroc'], 'lroc'], [['--ext=lynroc'], 'lynroc']]) {
  const dir = fresh('ext-new'), made = await run(['new', dir, ...args]);
  const config = JSON.parse(fs.readFileSync(path.join(dir, 'lyn.json'), 'utf8'));
  same([made.code, files(dir), config.extension, Object.keys(config).slice(0, 6)], [0, STARTER.map(f => `ui/${f}.${extension}`), extension, KEYS], `lynroc new ${args.join(' ')}`);
  const says = fs.readFileSync(path.join(dir, `ui/pages/index.${extension}`), 'utf8')+ fs.readFileSync(path.join(dir, `ui/components/tickets.${extension}`), 'utf8');
  same([...new Set(says.match(/\.(lynroc|lroc)\b/g))], [`.${extension}`], 'its texts name the files as they are');
}
for (const args of [['--ext=roc'], ['--ext=.lroc'], ['--ext='], ['--ext=../x'], ['--exit=lroc'], ['--ext']]) {
  const dir = fresh('ext-new-wrong'), made = await run(['new', dir, ...args]);
  same([made.code, fs.existsSync(dir), args[0].startsWith('--ext=') ? made.out.includes(`Unknown extension '${args[0].slice(6)}': Lyn's source files end in .lynroc or .lroc`) : made.out.includes('Usage: ')], [1, false, true], `lynroc new ${args}: ${made.out}`);
}
const mine = fresh('ext-new');
await run(['new', '--ext=lroc', mine]);
await run(['ui:add', 'Badge', mine]);
fs.writeFileSync(path.join(mine, 'lyn.json'), fs.readFileSync(path.join(mine, 'lyn.json'), 'utf8').replace('"extension": "lroc"', '"extension": "lynroc"'));
const second = await run(['ui:add', 'Badge', mine]);
same([second.code, second.out.includes('Badge.lroc is already there'), files(mine)], [1, true, [...STARTER.map(f => `ui/${f}.lroc`), 'ui/components/Badge.lroc'].sort()], 'no second file beside the first');
fs.writeFileSync(path.join(mine, 'lyn.json'), fs.readFileSync(path.join(mine, 'lyn.json'), 'utf8').replace('"extension": "lynroc"', '"extension": "lroc"'));

// Studio's generators
const SHA = 'a'.repeat(40), RAW = `https://raw.githubusercontent.com/some/kit/${SHA}/`, API = 'https://api.github.com/repos/some/kit/';
const CHIP = `Chip! : Val => Html\nChip! = |props| <i>{props.get("text")}</i>\n`;
github.tell({ [`${API}commits/main`]: [200, JSON.stringify({ sha: SHA })], [`${RAW}components/Chip.lynroc`]: [200, CHIP], [`${RAW}components/Tag/Tag.lroc`]: [200, CHIP.replaceAll('Chip', 'Tag')], [`${RAW}components/Chip.roc`]: [200, CHIP] });
s = await serve(mine, { env: { ...github.env, LYN_JOBS: 'off' } });
try {
  const studio = async (action, body) => { const a = await ask(s, '/_lyn/studio/api/' + action, { method: body ? 'POST' : 'GET', headers: { 'X-Lyn-Studio': '1', 'Content-Type': 'application/json' }, body: body && JSON.stringify(body) }); return [a.status, a.json?.path ?? a.json?.error ?? a.json]; };
  same((await studio('overview'))[1].framework?.fileExt, '.lroc', 'Studio shows the ending of the project');
  const installed = async () => (await studio('ui/catalog'))[1].catalog.filter(c => c.installed).map(c => c.name);
  same(await installed(), ['Badge'], 'what is installed');
  same(await studio('ui/add', { name: 'DataTable' }), [200, 'ui/components/DataTable.lroc'], 'ui/add');
  same((await studio('ui/add', { name: 'DataTable' }))[0], 409, 'which is there then');
  fs.renameSync(path.join(mine, 'ui/components/Badge.lroc'), path.join(mine, 'ui/components/Badge.lynroc'));
  same([await installed(), (await studio('ui/add', { name: 'Badge' }))[0]], [['DataTable', 'Badge'], 409], 'also in a file with the other ending');
  same(await studio('ui/add', { name: 'Badge', force: true }), [200, 'ui/components/Badge.lynroc'], 'Overwrite replaces that file');
  same(await studio('ui/crud', { model: 'Gadget', fields: 'name:string' }), [200, 'ui/pages/gadgets.lroc'], 'ui/crud');
  const bundle = (await studio('ui/export', { file: 'ui/components/DataTable.lroc' }))[1].bundle;
  same([bundle.name, bundle.schema], ['DataTable', 'lyn-ui/v1'], 'ui/export');
  same((await studio('ui/export', { file: 'ui/components/Nothing.lroc' }))[0], 404, 'of a file that is there');
  fs.unlinkSync(path.join(mine, 'ui/components/DataTable.lroc'));
  same(await studio('ui/install', { bundle: JSON.stringify(bundle) }), [200, 'ui/components/DataTable.lroc'], 'ui/install');
  same(await studio('ui/remote/install', { repo: 'some/kit', file: 'components/Chip.lynroc' }), [200, 'ui/components/Chip.lroc'], 'the ending of the project counts, not the one in the repository');
  same(await studio('ui/remote/install', { repo: 'some/kit', file: 'components/Tag/Tag.lroc' }), [200, 'ui/components/Tag.lroc'], 'a .lroc file of a repository');
  same((await studio('ui/remote/install', { repo: 'some/kit', file: 'components/Chip.roc' }))[0], 422, 'another file isn\'t installed');
  same(files(mine), [...STARTER.map(f => `ui/${f}.lroc`), 'ui/components/Badge.lynroc', ...['Chip', 'DataTable', 'Tag'].map(f => `ui/components/${f}.lroc`), 'ui/pages/gadgets.lroc'].sort(), 'one file each');
} finally { await s.stop(); }
const whole = await run(['check', mine]);
same(whole.code, 0, `the project with all that: ${whole.out}`);

done('source files of both endings');
