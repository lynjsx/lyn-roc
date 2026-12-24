// What the server draws and what the browser draws must be the same HTML. The browser only touches what changed, so
// comparing after a click says nothing about the rest. Here the whole part goes away and comes back: after two clicks
// every expression in it was worked out by the browser.
import { app, serve, open, check, same, done, view } from './lib.mjs';

// The names are state: see STATE
const EXPRESSIONS = [
  'text', 'empty', 'n', 'dec', 'neg', 'big', 'none', 'yes', 'no', 'json.get("name")', 'json.get("missing")', 'json.get("deep").get("x")', 'json.get("t")', 'json.get("nul")', 'list', 'list.at(1)', 'list.at(9)', 'list.at(n)', 'list.at(dec)', 'list.at(yes)', 'list.at("0")', 'list.at(neg)', 'rows.at(0).get("s")',
  'n + 1', 'n * dec', 'n / 2', 'n / 3', 'n // 2', 'neg // 2', 'neg % 3', 'n % 4', 'n - 100', 'dec + 0.1 + 0.2', '-n', 'dec * 1.5', 'big + 1', 'n / 0', 'n % 0', 'big * 1000', 'tiny', 'tiny * 10', 'tiny / 1000', 'big * big', 'n * 1.0', 'huge',
  'text + "!"', '"${n.to_str()} x ${dec.to_str()}"', '"a${empty.to_str()}b"', '"${json.get("name").to_str()} L."', '"${Lyn.as_str(json.get("nul"))}|"', '"${json.get("t").to_str()}"', '"${list.to_str()}"', '"5" + n', 'n + "5"', 'seven + 1', 'seven * 2', 'text * 2', '"${order.to_str()}"',
  'if n == 7 { "yes" } else { "no" }', 'if n != 7 { 1 } else { 2 }', 'if text == "Tea & <b>cup</b>" { "same" } else { "other" }', 'if n > 3 and dec < 5 { 1 } else { 2 }', 'if n == 1 or n == 7 { 1 } else { 2 }', 'if !(n == 7) { 1 } else { 2 }',
  'if n >= 7 { "ge" } else if n > 100 { "gt" } else { "lt" }', 'if n == seven { "eq" } else { "ne" }', 'if yes.truthy() { "t" } else { "f" }', 'if no.truthy() { "t" } else { "f" }', 'if none.is_null() { "null" } else { "some" }', 'if empty.is_null() { "null" } else { "some" }',
  'if list.truthy() { 1 } else { 0 }', 'if empty.truthy() { 1 } else { 0 }', 'if n.truthy() { 1 } else { 0 }', 'if zero.truthy() { 1 } else { 0 }', 'if json.get("f").truthy() { 1 } else { 0 }', 'if text > "Coffee" { 1 } else { 2 }', 'if seven < "9" { 1 } else { 2 }', 'if utf > text { 1 } else { 2 }', 'if n < seven { 1 } else { 2 }',
  'if list == rows { "eq" } else { "ne" }', 'if json == json.set("name", "Ada") { "eq" } else { "ne" }', 'match n { 7 => "seven", _ => "other" }', 'match pick { "a" => "A", "b" => "B", _ => "?" }', 'match n { 1 | 7 => "in", _ => "out" }', '{ x = n + 1 \n x * 2 }',
  'Lyn.coalesce(json.get("missing"), "none")', 'Lyn.coalesce(json.get("zero"), "none")', 'Lyn.coalesce(empty, "none")', 'Lyn.get_str(json, "name", "-")', 'Lyn.get_str(json, "missing", "-")', 'Lyn.get_int(json, "zero", 4)', 'Lyn.get_int(json, "name", 4)', 'Lyn.get_num(json, "missing", 1.5)', 'if Lyn.get_bool(json, "t", False) { 1 } else { 2 }', 'if Lyn.get_bool(json, "missing", True) { 1 } else { 2 }', 'Lyn.as_int(dec, 0)', 'Lyn.as_int(seven, 0)', 'Lyn.as_int(text, 9)', 'Lyn.as_int(kg, 9)', 'Lyn.as_num(neg, 0)', 'Lyn.as_num(kg, 1.5)', 'Lyn.as_str(n)', 'Lyn.as_str(none)', 'if Lyn.as_bool(none, True) { 1 } else { 2 }', 'if Lyn.as_bool(seven, False) { 1 } else { 2 }',
  'text.len()', 'utf.len()', 'list.len()', 'order.len()', 'n.len()', 'text.with_ascii_lowercased()', 'text.with_ascii_uppercased()', 'utf.with_ascii_uppercased()', 'blank.trim()', 'if text.contains("cup") { 1 } else { 0 }', 'if text.starts_with("Tea") { 1 } else { 0 }', 'if text.ends_with("</b>") { 1 } else { 0 }', 'if list.contains(3) { "in" } else { "out" }', 'if list.is_empty() { 1 } else { 0 }', 'if empty.is_empty() { 1 } else { 0 }',
  'text.concat("!")', 'list.sort_by(|x| x)', 'rows.sort_by(|r| 0 - r.get("n")).map(|r| r.get("n"))', 'Val.from(["b", "a", "é", "B", "10", "9", text.to_str()]).sort_by(|x| x)', 'list.concat(Lyn.arr([9, 8]))', 'list.append(4)', 'list.first()', 'list.last()', 'n.abs()', 'neg.abs()', 'dec.to_i64(0)', 'neg.to_i64(0)', 'neg.to_f64(0)', 'n.to_str()',
  'Lyn.classes(["a", if n == 7 { "b" } else { "" }, ""])', 'Lyn.thousands(big.to_i64(0))', 'Lyn.thousands(neg.to_i64(0))', 'Lyn.thousands((n * 100).to_i64(0))', 'Lyn.format_money(123456)', 'Lyn.format_money(neg.to_i64(0))', 'Lyn.format_money((n * -15).to_i64(0))', 'Lyn.format_money(big.to_i64(0))',
  'order', 'order.get("2")', 'order.to_json()', 'rows.to_json()', 'text.to_json()', 'dec.to_json()', 'none.to_json()', 'order.set("0", 9).set("b", 2).to_json()', 'Lyn.merge(order, Lyn.obj([("z", 1), ("1", 0)])).to_json()', 'order.entries().map(|(k, v)| "${k}=${v.to_str()}")', 'if order.has_key("1") { 1 } else { 0 }', 'Lyn.obj([("b", n), ("1", text), ("b", 2)]).to_json()',
  'list.map(|x| x * 2)', 'list.keep_if(|x| x > 2)', 'list.drop_if(|x| x > 2)', 'list.count_if(|x| x > 1)', 'if list.any(|x| x > 2) { 1 } else { 0 }', 'if list.all(|x| x > 2) { 1 } else { 0 }', 'list.map_with_index(|x, i| "${i.to_str()}:${x.to_str()} ")', 'rows.map(|r| "[${r.get("s").to_str()}]")', 'Str.join_with(list.map(|x| x.to_str()), "-")', 'list.items().map(|x| x + n)', 'rows.keep_if(|r| r.get("n") > 1).map(|r| r.get("n") * 10)',
  'server', '"${server} ${n.to_str()}"', 'whole', 'whole * 2', 'half', 'greet(server, 2)', 'doubled', 'if doubled > 10 { server } else { "x" }',
];
const MARKUP = [
  '<p>{n}{" "}{text}</p>', '<p title={text} class={if n == 7 { "on" } else { "off" }}>x</p>', '<p hidden={n == 7}>x</p>', '<p hidden={n == 8}>x</p>', '<input type="text" value={text} disabled={n > 100} required />',
  '<input type="checkbox" checked={n == 7} />', '<a href={url}>bad</a>', '<a href={"/x?q=${n.to_str()}"}>ok</a>', '<img src={url} alt="" />', '<a href={dataurl}>d</a>', '<a href={tabbed}>d</a>',
  '<ul>{list.map_with_index(|x, i| <li class={"n${i.to_str()}"}>{x}{if i == 0 { <b>first</b> } else { "" }}</li>)}</ul>', '<table><tbody>{rows.map(|r| <tr key={r.get("n")}><td>{r.get("n")}</td><td>{r.get("s")}</td></tr>)}</tbody></table>',
  '<p>{if n == 7 { <b>a</b> } else { <i>b</i> }}</p>', '<p>a{none}b{empty}c{no}{yes}</p>', `<p>&amp; &lt; &copy; “x” it's // fine</p>`, '<><b>1</b><i>2</i></>', '<p style={"width:${n.to_str()}px"}>w</p>',
  '<select value={pick}><option value="a">A</option><option value="b">B</option></select>', '<p data-n={n} aria-hidden={n == 7}>d</p>', '<textarea value={text}></textarea>', '<div><textarea>{text}</textarea></div>', '<p>{server}</p>', '<p tabindex={0} lang="en">z</p>',
  '<p>{if n > 5 { <span>{list.map(|x| <b>{x + n}</b>)}</span> } else { "" }}</p>', '<svg viewBox="0 0 10 10"><circle cx={n} cy="5" r="2" /></svg>', '<p>{list}</p>', '<br />', '<circle r={dec / 1000000} />', '<p title={big * big} data-x={dec / 100000}>t</p>', '<textarea rows={2}>{n} rows</textarea>', '<details open={yes}><summary>s</summary>t</details>',
  '<p>{match pick { "a" => <b>A</b>, "b" => <i>{n}</i>, _ => <u>?</u> }}</p>', '<ul>{names.map(|name| <li class={if pick == Lyn.str(name) { "on" } else { "" }}>{name}</li>)}</ul>', '<ul>{people.map(|who| <li>{who.get("name")} {n}{if who.get("age") > 40 { <b>old</b> } else { "" }}</li>)}</ul>', '<Tag label={server}><i>in</i></Tag>', '<ul>{names.map(|name| <li><Tag label={name}>{name}</Tag></li>)}</ul>',
  '<p>{made}</p>', '<p>{if n == 7 { made } else { "" }}</p>', '<p>{words(names)}</p>',
];
const STATE = `
    show = State.use!("show", True)
    text = State.use!("text", "Tea & <b>cup</b>")
    utf = State.use!("utf", "ñandú café 😀")
    empty = State.use!("empty", "")
    blank = State.use!("blank", "  a b\\t ")
    n = State.use!("n", 7)
    zero = State.use!("zero", 0)
    seven = State.use!("seven", "7")
    kg = State.use!("kg", "12 kg")
    dec = State.use!("dec", 2.5)
    neg = State.use!("neg", -3.5)
    tiny = State.use!("tiny", 0.000001)
    huge = State.use!("huge", 1.0e21.F64)
    big = State.use!("big", 123456789012345)
    none = State.use!("none", Lyn.null_val)
    yes = State.use!("yes", True)
    no = State.use!("no", False)
    url = State.use!("url", "javascript:alert(1)")
    tabbed = State.use!("tabbed", "\\u(1)java\\tscript:alert(1)")
    dataurl = State.use!("dataurl", "data:text/html,<script>1</script>")
    pick = State.use!("pick", "b")
    list = State.use!("list", [3, 1, 2])
    rows = State.use!("rows", Lyn.parse_json("[{\\"n\\":1,\\"s\\":\\"<a>\\"},{\\"n\\":2,\\"s\\":null}]"))
    json = State.use!("json", Lyn.parse_json("{\\"name\\":\\"Ada\\",\\"deep\\":{\\"x\\":4},\\"zero\\":0,\\"t\\":true,\\"f\\":false,\\"nul\\":null}"))
    order = State.use!("order", Lyn.obj([("b", 1), ("2", 5), ("1", 3)]))
    server = "from <C>"
    whole = 12.0.F64
    half = 0.5.F64
    names = ["a", "b", "c<"]
    people = [Lyn.obj([("name", "Ada"), ("age", 36)]), Lyn.obj([("name", "Bo & Co"), ("age", 41)])]
    made = <em>made of {server}</em>
    doubled = n * 2`;
const HELPERS = `
greet : Str, I64 -> Str
greet = |name, times| "\${name}, \${times.to_str()} times"

words : List(Str) -> Html
words = |l| <span>{l.map(|w| <u>{w}</u>)}</span>

Tag! : Val => Html
Tag! = |props| <span class="tag">{props.get("label")}{props.get("children")}</span>
`;

// A value of the server in the page, by which the state starts; the browser gets there from 0 with a button
const NEXT = '<button onClick={|| { if n == 2 { $n = 0 } else { $n = n + 1 } }}>next</button>';
const VIEWS = {
  Computed: ['t = n * 10', `<div>{t} {if t > 5 { "big" } else { "small" }}${NEXT}</div>`],
  Chain: ['a = n + 1\n    b = a * a', `<div class={"c\${b.to_str()}"}>{a}/{b}${NEXT}</div>`],
  Picked: ['t = if n == 0 { "none" } else if n == 1 { "one" } else { "many" }', `<div class={t}>{t}${NEXT}</div>`],
  Matched: ['t = match n { 0 => "zero", 1 => "one", _ => "more" }', `<div>{t}${NEXT}</div>`],
  Nested: ['', `<div>{if n == 0 { <p>{if n == 0 { <b>in</b> } else { <i>out</i> }}</p> } else { <u>{"n\${n.to_str()}"}</u> }}${NEXT}</div>`],
  Nothing: ['', `<div>{if n == 2 { <b>two</b> } else { "" }}${NEXT}</div>`],
  Fragment: ['', `<><i>{n}</i>${NEXT}</>`],
  Rows: ['all = [10, 20, 30]', `<ul>{all.map(|x| <li class={if n * 10 == x { "on" } else { "" }}>{x}</li>)}<li>${NEXT}</li></ul>`],
  Listed: ['l = State.use!("l", [0, 1, 2])', `<ul>{l.keep_if(|x| x <= n).map(|x| <li key={x}>{x}</li>)}<li>${NEXT}</li></ul>`],
  Local: ['', `<div>{{ half = n / 2\n <b>{half}</b> }}${NEXT}</div>`],
  Handler: ['go = |by| { $n = (n + by) % 3 }', '<div>{n}<button onClick={|| go(1)}>next</button></div>'],
};

const dir = app('same', {
  'ui/pages/index.lynroc': `${HELPERS}\n${view('Index', STATE, `<main><button id="toggle" onClick={|| { $show = !show }}>toggle</button>
    {if show.truthy() { <div id="all">
${EXPRESSIONS.map(e => `      <p>{${e}}</p>`).join('\n')}
${MARKUP.map(m => `      <section>${m}</section>`).join('\n')}
    </div> } else { "" }}
  </main>`, '# @Page("/")')}`,
  'ui/pages/views.lynroc': `${Object.entries(VIEWS).map(([v, [vars, markup]]) => view(`V${v}`, `n = State.use!("n", Lyn.as_int(Str(Http.query!("n")), 0))\n    ${vars}`, markup)).join('\n')}
${view('Views', '', `<main>${Object.keys(VIEWS).map(v => `<section id="${v}"><V${v} /></section>`).join('\n')}</main>`, '# @Page("/views")')}`,
});

const s = await serve(dir);
const p = await open(s, '/');
const rows = () => p.all('#all > *').map(e => p.bare(e));
const drawn = rows();
same(p.errors, [], 'no errors in the browser');
same(drawn.length, EXPRESSIONS.length + MARKUP.length, 'the server draws every row');
await p.click('#toggle');
check(!p.find('#all'), 'the part goes away');
await p.click('#toggle');
const again = rows();
[...EXPRESSIONS, ...MARKUP].forEach((e, i) => same(again[i], drawn[i], `the browser draws what the server drew: ${e}`));
if (process.env.SHOW) [...EXPRESSIONS, ...MARKUP].forEach((e, i) => console.log(`${e.padEnd(60)} ${drawn[i]}`));
same(p.errors, [], 'no errors in the browser');
p.close();

const byServer = [];
for (const n of [0, 1, 2]) { const q = await open(s, `/views?n=${n}`); byServer.push(Object.fromEntries(q.all('main > section').map(e => [e.id, q.bare(e)]))); q.close(); }
const q = await open(s, '/views?n=0');
for (const v of Object.keys(VIEWS)) {
  check(new Set(byServer.map(x => x[v])).size > 1, `${v} changes with the state`);
  for (const n of [1, 2, 0]) { await q.click(`#${v} button`); same(q.bare(q.find(`#${v}`)), byServer[n][v], `${v} with ${n}, reached in the browser`); }
}
same(q.errors, [], 'no errors in the browser');
q.close();
await s.stop();
done('same on both sides');
