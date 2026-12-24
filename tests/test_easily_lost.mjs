// What gets lost easily without an error: a value for a property that is left out, a backslash, a text that looks like code, a
// remark in an odd place, the content of a list that is taken for a map, a role that only the session knows.
//   node tests/test_easily_lost.mjs
import { spawn } from 'node:child_process';
import { LYNROC, app, ask, check, done, open, rpc, run, same, serve, view } from './lib.mjs';

const dir = app('easily-lost', {
  'app/Cards.lynroc': `# it's the cards' file, with "one quote
double :
    I64,
    I64
    -> I64
double = |
    a, # it's a remark, with "one quote
    b,
|
    a * 2 + b

title : Str
title = "it's"
`,
  'ui/components/Tag.lynroc': `Tag! : Val => Html
Tag! = |props| {
    size = props.get("size").to_i64(7)
    <b data-size={size}>{Lyn.get_str(props, "label", "none")}</b>
}
`,
  'ui/pages/index.lynroc': `# it's a remark, with "one quote
import Cards # it's another, "too

# @Page("/")
Index! : Val => Html
Index! = |_props| {
    n = State.use!("n", 0)
    said = State.use!("said", "")
    list = State.use!("list", ["a", "b"])
    map = State.use!("map", { a: 1 })
    <main>
        {# it's here too, "one
        }
        <!-- it's a remark, "too -->
        <p id="text">
            import cards from the bank
            import Cards
            module of tea
            it's fine
        </p>
        <input id="one" pattern="\\d+" />
        <input id="two" pattern={"\\\\d+"} title={"\${n.to_str()}\\\\d"} />
        {if n >= 0 { <input id="three" pattern="\\d+\\.\\d" /> } else { "" }}
        <i><Tag /><Tag size={3} label="x" /></i>
        <u>{Cards.double(2, 1)} {Cards.title}</u>
        <button id="more" onClick={|| {
            # it's a remark, with "one quote
            $n = n + 1
        }}>+</button>
        <button id="key" onClick={|| { $list = set(list, "name", "x") }}>key</button>
        <button id="push" onClick={|| { $map = push(map, "x") }}>push</button>
        <button id="right" onClick={|| { $list = push(list, "c"); $map = set(map, "b", 2); $said = "\${to_json(list)} \${to_json(map)}" }}>right</button>
        <q>{said}</q>
    </main>
}
`,
  'app/Lost.lynroc': `# @Rpc
# @Public
change! : Str, Val, Val => Val
change! = |how, to, x|
    match how {
        "set" => to.set("name", x)
        "push" => Lyn.push(to, x)
        "merge" => Lyn.merge(to, x)
        _ => to
    }

# @Rpc
# @Public
enter! : I64, Str => {}
enter! = |id, role| Auth.login!(Lyn.obj([("id", Lyn.int(id)), ("name", Lyn.str("Ada")), ("role", Lyn.str(role))]))

# @Rpc
# @Auth("admin")
who! : {} => Val
who! = |{}| Auth.user!({}).get("role")

# @Init
start! : {} => {}
start! = |{}| {
    _ = Db.exec!("CREATE TABLE IF NOT EXISTS members (id INTEGER PRIMARY KEY, name TEXT, password_hash TEXT)", [])
    _ = Db.exec!("INSERT OR IGNORE INTO members VALUES (1, 'Ada', 'x'), (2, 'Bob', 'y')", [])
    {}
}
`,
}, { sources: ['app', 'ui'], database: 'database/app.sqlite', auth: { table: 'members' } });

const s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  const p = await open(s, '/');
  same(p.text('#text').replace(/\s+/g, ' ').trim(), "import cards from the bank import Cards module of tea it's fine", 'a text that begins like an import');
  same(['one', 'two', 'three'].map(i => p.find('#' + i).getAttribute('pattern')), ['\\d+', '\\d+', '\\d+\\.\\d'], 'a backslash in an attribute');
  same(p.all('i b').map(b => [b.dataset.size, b.textContent]), [['7', 'none'], ['3', 'x']], 'a property that is left out gives what the component says instead');
  same(p.text('u'), "5 it's", 'a head over several lines, with remarks in it');
  await p.click('#more');
  same([p.find('#two').title, p.find('#three').getAttribute('pattern')], ['1\\d', '\\d+\\.\\d'], 'also when the browser draws it');
  same(p.errors, [], 'no errors in the browser');
  await p.click('#right');
  same(p.text('q'), '["a","b","c"] {"a":1,"b":2}', 'a list and a map get what belongs into them');
  await p.click('#key'); await p.click('#push');
  same([p.errors.some(e => /A list has no keys, so "name" can't be set in it/.test(e)), p.errors.some(e => /Nothing can be appended to a map/.test(e))], [true, true], 'a key in a list and an item in a map are errors in the browser');
  await p.click('#right');
  same(p.text('q'), '["a","b","c","c"] {"a":1,"b":2}', '... and nothing of either is gone');
  p.close();

  const change = async (...a) => { const r = await rpc(s, 'Lost.change', a); return r.json.ok ? r.json.result : [r.status, r.json.error]; };
  same([await change('set', { a: 1 }, 2), await change('set', null, 2), await change('push', [1], 2), await change('push', null, 2), await change('merge', { a: 1 }, { b: 2 })], [{ a: 1, name: 2 }, { name: 2 }, [1, 2], [2], { a: 1, b: 2 }], 'on the server: what belongs together');
  for (const [how, to, x, says] of [['set', [1, 2], 3, /A list has no keys, so "name" can't be set in it/], ['set', 'text', 3, /"name" can't be set in a value that is no map/], ['push', { a: 1 }, 3, /Nothing can be appended to a map/], ['push', 'text', 3, /appended to a list only/], ['merge', [1], { a: 1 }, /A list has no keys/]]) {
    const r = await change(how, to, x);
    check(r[0] === 500 && says.test(r[1]), `on the server: ${how} on ${JSON.stringify(to)} is an error`, JSON.stringify(r));
  }

  // The accounts have no column "role": the session's counts, in the app and in the Admin Console
  for (const [role, may] of [['admin', true], ['member', false]]) {
    const cookie = (await rpc(s, 'Lost.enter', [1, role])).cookie, admin = await ask(s, '/_lyn/admin/api/schema', { cookie, headers: { 'X-Lyn-Admin': '1' } });
    const who = await rpc(s, 'Lost.who', [], { cookie });
    same([admin.status === 200, admin.json?.user?.role ?? null, who.json.result ?? null], may ? [true, 'admin', 'admin'] : [false, null, null], `the role ${role} of the session`);
    same((await rpc(s, 'Lost.who', [], { cookie })).status, may ? 200 : 403, `... is still ${role} after the console was opened`);
  }
} finally { await s.stop(); }

// What can't be read is said, and at its place
const wrong = async text => (await run(['check', app('easily-wrong', { 'app/Cards.lynroc': 'title : Str\ntitle = "x"\n', 'ui/pages/index.lynroc': text }, { sources: ['app', 'ui'] })])).out;
let out = await wrong(`import Cards exposing [\n    # it's a remark\n    title,\n]\n\n${view('Index', '', '<p>{title}</p>', '# @Page("/")')}`);
check(/index\.lynroc:1: An import is the name of a module and nothing else: import Cards\. What is in it is written with that name: Cards\.something/.test(out), 'import with a list', out);
out = await wrong(view('Index', '', "<p>{/* it's */}</p>", '# @Page("/")'));
check(/index\.lynroc:7: A remark in Roc begins with #/.test(out), 'a remark of JavaScript', out);

// The outline of a file with a line above a function that Lyn doesn't know
const lsp = spawn(LYNROC, ['lsp'], { stdio: ['pipe', 'pipe', 'ignore'] });
const send = m => { const b = JSON.stringify({ jsonrpc: '2.0', ...m }); lsp.stdin.write(`Content-Length: ${Buffer.byteLength(b)}\r\n\r\n${b}`); };
let got = '', id = 1;
lsp.stdout.on('data', d => { got += d; });
const answer = async n => { for (let i = 0; i < 400; i++) { const m = new RegExp(`\\{"jsonrpc":"2\\.0","id":${n},.*?\\}(?=Content-Length|$)`, 's').exec(got); if (m) return JSON.parse(m[0]); if (lsp.exitCode !== null) break; await new Promise(r => setTimeout(r, 25)); } return null; };
send({ id, method: 'initialize', params: {} });
for (const [i, note] of ['# @Note', '// @Note', '# @Rcp', '# @Page(', '# @Admin(fields=', '# @', '# @Rpc("a", "b")', '# @Job(7)'].entries()) {
  const uri = `file:///outline${i}.lynroc`;
  send({ method: 'textDocument/didOpen', params: { textDocument: { uri, languageId: 'lynroc', version: 1, text: `kept : Str\nkept = "x"\n\n${note}\nsave! : {} => {}\nsave! = |{}| {}\n` } } });
  send({ id: ++id, method: 'textDocument/documentSymbol', params: { textDocument: { uri } } });
  const r = await answer(id);
  check(Array.isArray(r?.result) && lsp.exitCode === null, `the outline with ${note}`, JSON.stringify(r));
}
lsp.stdin.end();
lsp.kill();
done('Easily lost');
