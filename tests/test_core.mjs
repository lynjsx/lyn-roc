// The rules every Lyn port has: what is reactive, whose state it is, who may call a function, and what the compiler refuses.
import fs from 'node:fs';
import path from 'node:path';
import { app, serve, open, rpc, ask, run, check, same, done, view, TMP } from './lib.mjs';

const page = (name, route, vars, markup, notes = '') => view(name, vars, markup, `# @Page("${route}")${notes && '\n' + notes}`);

// ---- What the compiler refuses, and where it says it is ----
const REFUSED = [
  ['a function for the browser that nobody guards', '# @Rpc\nsecret! : {} => Str\nsecret! = |{}| "x"\n', 3, /Say who may/],
  ['a guard with a spelling error', '# @Rpc\n# @Atuh\nsecret! : {} => Str\nsecret! = |{}| "x"\n', 2, /@Atuh.*@Auth/],
  ['a guard above nothing', '# @Auth\n\na = 1\n', 3, /its name ends with !/],
  ['a server function without a type', '# @Rpc\n# @Public\nf! = |a| a\n', 3, /type/],
  ['changing a variable that isn\'t state', page('Index', '/', 'count = 0', '<button onClick={|| { $count = count + 1 }}>{count}</button>'), 7, /isn't state/],
  ['changing a value that is worked out', page('Index', '/', 'a = State.use!("a", 1)\n    b = a * 2', '<button onClick={|| { $b = 3 }}>{b}</button>'), 8, /worked out of state/],
  ['state with another name than its variable', page('Index', '/', 'a = State.use!("b", 1)', '<p>{a}</p>'), 5, /name of the variable/],
  ['two states with one name', page('Index', '/', 'a = State.use!("a", 1)\n    a = State.use!("a", 2)', '<p>{a}</p>'), 6, /two states/],
  ['state in a condition', page('Index', '/', 'a = if True { State.use!("a", 1) } else { Lyn.null_val }', '<p>{a}</p>'), 5, /State stands alone/],
  ['a condition on state in front of the markup', page('Index', '/', 'a = State.use!("a", 1)\n    if a > 3 { return <p>much</p> }', '<p>{a}</p>'), 6, /decides on the server/],
  ['a guard on a part of a page', `# @Auth\n${view('Part', '', '<p>x</p>')}${page('Index', '/', '', '<Part />')}`, 1, /@Auth/],
  ['a guard on a layout', view('Layout', '', '<div>{props.get("children")}</div>', '# @Layout\n# @Auth'), 2, /@Auth/],
  ['a limit that is none', '# @Rpc\n# @Public\n# @RateLimit(ten, 60)\nf! : {} => I64\nf! = |{}| 1\n', 3, /@RateLimit/],
  ['a name nobody knows', page('Index', '/', '', '<p>{nobody}</p>'), 7, /nobody/],
  ['a component nobody has', page('Index', '/', 'a = State.use!("a", 1)', '<main>{if a > 0 { <Nobody /> } else { "" }}</main>'), 7, /Nobody/],
  ['a property that changes in the browser', `${view('Part', '', '<p>{props.get("n")}</p>')}${page('Index', '/', 'a = State.use!("a", 1)', '<main><Part n={a} /></main>')}`, 14, /State\.context!/],
  ['an event on a component', `${view('Part', '', '<p>x</p>')}${page('Index', '/', '', '<main><Part onClick={|| {}} /></main>')}`, 14, /belongs on a tag/],
  ['a value in a script', page('Index', '/', 'a = "x"', '<script>{a}</script>'), 7, /run as code/],
  ['an open element', page('Index', '/', '', '<main><p>x</main>'), 7, /<p> of line 7/],
  ['an entity nobody knows', page('Index', '/', '', '<p>&nosuch;</p>'), 7, /nosuch/],
  ['an error of Roc in the body', page('Index', '/', 'n : I64\n    n = "text"', '<p>{n}</p>'), 6, /I64/],
  ['an error of Roc in the markup', page('Index', '/', 'n = 1.I64', '<main>\n      <p>x</p>\n      <p>{n.nosuch()}</p>\n    </main>'), 9, /nosuch/],
  ['two functions with one name', 'f = |a| a\n\nf = |b| b\n', 3, /already a f/],
  ['a handler that is a text', page('Index', '/', '', '<p onClick="alert(1)">x</p>'), 7, /onClick/],
  ['a server function in the browser that nobody guards', `clock! : {} => Str\nclock! = |{}| "now"\n\n${page('Index', '/', 'a = State.use!("a", "")', '<button onClick={|| { $a = clock!({}) }}>{a}</button>')}`, 10, /clock!.*who may call it/],
  ['a function of Roc that the browser doesn\'t have', page('Index', '/', 'a = State.use!("a", "")', '<p>{Html.escape(a.to_str())}</p>'), 7, /isn't there in the browser/],
  ['events in a function that isn\'t a component', `part : Str -> Html\npart = |s| <button onClick={|| {}}>{s}</button>\n\n${page('Index', '/', '', '<main>{part("x")}</main>')}`, 2, /Events belong/],
  ['permissions given outside of @Init', page('Index', '/', 'Auth.grant!("user", ["*"])', '<p>x</p>'), 5, /@Init/],
  ['two pages at one address', page('Index', '/', '', '<p>x</p>') + page('Other', '/', '', '<p>x</p>'), 11, /already answers/],
];
for (const [what, source, line, says] of REFUSED) {
  const dir = app('refused', { 'ui/pages/index.lynroc': source });
  const r = await run(['check', dir]);
  const first = r.out.split('\n').find(l => l.includes('Index.lynroc')) || r.out;
  check(r.code === 1 && says.test(r.out), `refused: ${what}`, r.out);
  check(first.includes(`index.lynroc:${line}:`), `it is said for line ${line}: ${what}`, first);
}

// ---- State, components, context, functions of the server ----
const dir = app('core', {
  'ui/Parts.lynroc': `
${view('Counter', 'n = State.use!("n", props.get("start"))\n    twice = n * 2', '<div class="counter"><b>{n}</b><i>{twice}</i><button onClick={|| { $n = n + 1 }}>+</button></div>')}
${view('Pair', 'at = props.get("at")', '<section><Counter start={at} /><Counter start={at + 10} /></section>')}
${view('ThemeButton', 'theme = State.context!("theme", "theme", "light")', '<button class={"theme ${theme.to_str()}"} onClick={|| { $theme = if theme == "light" { "dark" } else { "light" } }}>{theme}</button>')}
`,
  'ui/pages/index.lynroc': `
# @Rpc
# @Public
add! : I64, I64 => I64
add! = |a, b| a + b

# @Rpc
# @Public
refuse! : Str => Str
refuse! = |why| Lyn.throw!(422, "Not this: \${why}")

# @Rpc
# @Public
plain! : {} => Str
plain! = |{}| "without arguments"

# @Rpc
# @Public
crash! : {} => Str
crash! = |{}| {
    crash "internal: table users"
}

# @Rpc
# @Public
expectation! : I64 => I64
expectation! = |n| {
    expect n > 100
    100 // n
}

# @Rpc
# @Public
mirror! : Val => Val
mirror! = |x| x

# @Rpc
# @Public
first! : Val => Val
first! = |l| l.first()

# @Rpc
# @Auth
for_members! : {} => Str
for_members! = |{}| "member"

# @Rpc
# @Auth("admin")
for_admins! : {} => Str
for_admins! = |{}| "admin"

# @Rpc
# @Permission("posts.edit")
for_editors! : {} => Str
for_editors! = |{}| "editor"

# @Init
roles! : {} => {}
roles! = |{}| Auth.grant!("editor", ["posts.*"])

history = ["a", "b"]

only_here! : {} => Str
only_here! = |{}| "not for the browser"

${page('Index', '/', `show = State.use!("show", True)
    items = State.use!("items", [{ id: 1 }, { id: 2 }, { id: 3 }])
    sum = State.use!("sum", 0)
    said = State.use!("said", "")
    none = State.use!("none", [])
    name = State.use!("name", "")
    title = "From \${history.len().to_str()} names"
    ids = [1000.I64, 2000, 3000]
    more = |by| { $sum = add!(sum, by) }`, `<main>
    <div id="two"><Counter start={1} /><Counter start={5} /></div>
    <div id="nested"><Pair at={100} /></div>
    <div id="again">{if show.truthy() { <Counter start={7} /> } else { "" }}</div>
    <ol>{ids.map(|id| <li><Counter start={id} /></li>)}</ol>
    <ul>{items.map(|x| <li key={x.get("id")}>{x.get("id")}<input /></li>)}</ul>
    <ThemeButton /><ThemeButton />
    <p id="none">{none.len()}</p><p id="sum">{sum}</p><p id="said">{said}</p><p id="hello">{"Hello \${name.to_str()}"}</p>
    <input id="name" value={name} onInput={|e| { $name = e.target.value }} />
    <button id="toggle" onClick={|| { $show = !show }}>t</button>
    <button id="turn" onClick={|| { $items = [at(items, 2), at(items, 1), at(items, 0)] }}>r</button>
    <button id="first" onClick={|| { $items = remove_at(items, 0) }}>f</button>
    <button id="add" onClick={|| { $sum = add!(sum, 2); $sum = add!(sum, 3) }}>add</button>
    <button id="more" onClick={|| { more(10); more(1) }}>more</button>
    <button id="each" onClick={|| { for x in items { $sum = add!(sum, get(x, "id")) } }}>each</button>
    <button id="nothing" onClick={|| { $said = str(plain!({})) }}>nothing</button>
    <button id="refuse" onClick={|| { refuse!("x"); $said = "went on" }}>refuse</button>
    <button id="own" onClick={|| { document.title = title; console.debug("x"); $said = trim(" constant "); for x in history { $said = str(said) + str(x) } }}>own</button>
    <form id="form" onSubmit={|e| { e.preventDefault(); $said = "sent \${str(name)}" }}><button>send</button></form>
  </main>`)}`,
});

const s = await serve(dir);
const p = await open(s, '/');
const shown = q => p.all(`${q} b`).map(e => e.textContent);
same(p.errors, [], 'no errors in the browser');
same(shown('#two'), ['1', '5'], 'each use of a component starts with its own props');
await p.click(p.all('#two button')[1]);
await p.click(p.all('#two button')[1]);
same(shown('#two'), ['1', '7'], 'and has its own state');
same(p.all('#two i').map(e => e.textContent), ['2', '14'], 'a value worked out of state follows it');
await p.click('#nested .counter button');
same(shown('#nested'), ['101', '110'], 'also inside another component');
await p.click('#again button');
same(shown('#again'), ['8'], 'also in a part that comes and goes');
await p.click('#toggle');
same(shown('#again'), [], 'a condition takes a component away');
await p.click('#toggle');
same(shown('#again'), ['7'], 'and brings a new one');
await p.click('#again button');
same(shown('#again'), ['8'], 'which works');
await p.click('ol li:nth-child(1) button');
await p.click('ol li:nth-child(3) button');
await p.click('ol li:nth-child(3) button');
same(shown('ol'), ['1001', '2000', '3002'], 'rows of a list have a state each');
p.all('ul input').forEach((e, i) => { e.value = `typed ${i + 1}`; });
const rows = () => p.all('ul li').map(e => e.textContent + e.querySelector('input').value);
await p.click('#turn');
same(rows(), ['3typed 3', '2typed 2', '1typed 1'], 'rows of a list that turns around stay the same rows');
await p.click('#first');
same(rows(), ['2typed 2', '1typed 1'], 'and when a row goes');
await p.click('.theme');
same(p.all('.theme').map(e => e.className + ' ' + e.textContent), ['theme dark dark', 'theme dark dark'], 'a context is one value for the page');
await p.click('#add');
await p.idle(100);
same(p.text('#sum'), '5', 'a handler waits for a function of the server, and goes on with its answer');
await p.click('#more');
await p.idle(100);
same(p.text('#sum'), '16', 'also in a function of the component that handlers share');
await p.click('#each');
await p.idle(100);
same(p.text('#sum'), '19', 'also in a loop');
await p.type('#name', 'Ada <b>');
same(p.text('#hello'), 'Hello Ada <b>', 'an input keeps state, and text stays text');
await p.click('#nothing');
await p.idle(50);
same(p.text('#said'), 'without arguments', 'a function of the server without arguments');
await p.click('#own');
same([p.document.title, p.text('#said')], ['From 2 names', 'constantab'], 'what a browser has, short names with a constant, and a name of the file that a browser has too');
await p.submit('#form');
same(p.text('#said'), 'sent Ada <b>', 'a form is handled in the page');
same(p.errors, [], 'no errors in the browser');
await p.click('#refuse');
await p.idle(50);
same(p.text('#said'), 'sent Ada <b>', 'what the server refuses ends the handler');
check(p.errors.some(e => e.includes('Not this: x')) || p.document.body.textContent.includes('Not this: x'), 'and is said', p.errors);
p.close();

// ---- Who may call what ----
const call = async (fn, args = [], o) => { const r = await rpc(s, `Index.${fn}`, args, o); return [r.status, r.json?.ok ? r.json.result : r.json?.error]; };
same(await call('add', [2, 3]), [200, 5], '@Public: anyone');
same((await call('for_members'))[0], 401, '@Auth: not without a sign-in');
same((await call('for_admins'))[0], 401, '@Auth("admin"): neither');
same((await call('for_editors'))[0], 401, '@Permission: neither');
same((await call('only_here'))[0], 404, 'a function without @Rpc isn\'t there for the browser');
same((await call('Index'))[0], 404, 'nor is a page');
const json = body => ask(s, '/_lyn/rpc', { method: 'POST', body, headers: { 'Content-Type': 'application/json', 'X-Lyn-Rpc': '1' } });
same(JSON.parse((await json('{"fn":"Index.mirror","args":[]}')).text).result, null, 'a missing argument is null');
const order = await json('{"fn":"Index.mirror","args":[{"b":1,"2":2,"1":3}]}');
check(order.text.includes('{"b":1,"2":2,"1":3}'), 'maps come back as they were, also the order of their keys', order.text);
const proto = await json('{"fn":"Index.mirror","args":[{"__proto__":{"hacked":1},"constructor":2,"a":3}]}');
check(proto.text.includes('"result":{"__proto__":{"hacked":1},"constructor":2,"a":3}'), 'H-26: a key is only a key on the server', proto.text);
const w = await open(s, '/');
w.window.eval(`__lyn.extend('test', ({ lyn, php }) => {
  lyn.callServer('Index.mirror', [php.parseJson('{"__proto__":{"hacked":1},"constructor":2,"a":3}')]).then(v => { window.got = [({}).hacked, v.a, v.hacked, php.json(v)]; });
  return {};
})`);
await w.until(() => w.window.got, 'the answer');
same([...w.window.got], [undefined, 3, undefined, '{"__proto__":{"hacked":1},"constructor":2,"a":3}'], 'H-26: and in the browser');
same(w.errors, [], 'H-26: without an error');
w.close();
same((await call('add', [1, 2, 3]))[0], 422, 'an argument too many is refused');
same((await call('add', ['x', 2]))[0], 422, 'a text isn\'t a number');
same((await call('add', [1.5, 2]))[0], 422, 'half a number isn\'t a whole one');
same((await call('add', [1e30, 2]))[0], 422, 'nor is one that doesn\'t fit');
same(await call('first', [[4, 5]]), [200, 4], 'a list as an argument');
same(await call('refuse', ['y']), [422, 'Not this: y'], 'Lyn.throw! says its text and its status');
same((await call('crash'))[0], 500, 'a crash is a 500');
same((await call('expectation', [0]))[0], 500, 'so is an integer divided by 0');
same((await call('add', [9223372036854775807n > 0 ? 9007199254740991 : 0, 1]))[0], 200, 'and the server goes on');
const max = await json('{"fn":"Index.add","args":[9223372036854775807,1]}');
check([500, 422].includes(max.status), 'a sum that doesn\'t fit ends the request only', max.text);
same(await call('add', [2, 3]), [200, 5], 'and the server goes on');
const batch = await json(JSON.stringify({ batch: [{ fn: 'Index.add', args: [1, 1] }, { fn: 'Index.crash', args: [] }, { fn: 'Index.for_members', args: [] }, { fn: 'Index.add', args: [2, 1] }] }));
same(batch.json.results.map(r => r.ok), [true, false, false, true], 'calls in one request are judged one by one');
await s.stop();

// ---- From page to page ----
const site = {
  'ui/Parts.lynroc': view('Counter', 'n = State.use!("n", props.get("start"))', '<button class="counter" onClick={|| { $n = n + 1 }}>{n}</button>'),
  'ui/pages/layout.lynroc': view('Layout', '', '<div><nav><Counter start={1} /><a href="/">a</a><a href="/two">b</a><a href="/plain">c</a><a href="/in/deep">d</a></nav>{props.get("children")}</div>', '# @Layout'),
  'ui/pages/index.lynroc': page('Index', '/', 'Lyn.page_title!("One")', '<main><h1>One</h1><Counter start={10} /></main>'),
  'ui/pages/two.lynroc': page('Two', '/two', 'Lyn.page_title!("Two")', '<main><h1>Two</h1><Counter start={20} /><Counter start={30} /><Counter start={40} /></main>'),
  'ui/pages/deep.lynroc': page('Deep', '/in/deep', '', '<h1>Deep</h1>'),
  'ui/pages/any.lynroc': page('AnyPage', '/{any}', '', '<h1>Any {Http.param!("any")}</h1>'),
  'public/site.css': 'p { color: red }',
  'ui/pages/plain.lynroc': page('Plain', '/plain', '', '<h1>Plain</h1>'),
};
const s2 = await serve(app('spa', site, { navigation: 'spa' }));
check((await ask(s2, '/site.css')).text === 'p { color: red }' && (await ask(s2, '/other.css')).text.includes('Any other.css') && (await ask(s2, '/plain')).text.includes('<h1>Plain'), 'a file goes before a page for any name, and a page of that name too');
const q = await open(s2, '/');
const counts = () => q.all('.counter').map(e => e.textContent);
let loads = 0;
q.document.addEventListener('lyn:navigated', () => loads++);
await q.click('nav .counter');
await q.click('main .counter');
const go = async (n, h1) => { await q.click(q.all('nav a')[n]); await q.until(() => q.find('h1')?.textContent === h1 && loads, h1); await q.idle(20); };
await go(1, 'Two');
same([counts(), q.document.title, q.window.location.pathname], [['2', '20', '30', '40'], 'Two', '/two'], 'the next page is put into its layout, which keeps its state');
for (const e of q.all('.counter')) await q.click(e);
same(counts(), ['3', '21', '31', '41'], 'each part works, also with the same place as one of the page before');
await go(2, 'Plain');
same(counts(), ['3'], 'a page without state');
await go(3, 'Deep');
same(counts(), ['3'], 'another one');
await go(0, 'One');
same([counts(), q.errors], [['3', '10'], []], 'and back');
q.close();
await s2.stop();
const s3 = await serve(app('mpa', { 'ui/pages/plain.lynroc': site['ui/pages/plain.lynroc'] }, { navigation: 'mpa' }), { env: { APP_ENV: 'production', APP_KEY: '0123456789abcdefghijklmnopqrstuvwxyzABCD' } });
check(!/<script/.test((await ask(s3, '/plain')).text), 'without that kind of navigation a page without state has no script at all');
await s3.stop();

const js = (await run(['compile', path.join(dir, 'ui/pages/index.lynroc')])).out;
fs.rmSync(path.join(TMP, 'refused'), { recursive: true, force: true });
check(js.includes('__lyn.register') && js.includes('Lx.html'), 'lynroc compile prints both sides', js.slice(0, 300));
done('core');
