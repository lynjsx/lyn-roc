// What the server ruled out stays on the server: a condition that reads no state is decided there, and what only the
// other side needs is nowhere in the page. Each case is drawn for a guest and for an admin, and the whole answer is
// searched. In jsdom each case then goes through the states and must show what the server shows for them.
//   node tests/test_secrets.mjs
import { app, ask, check, done, open, rpc, run, same, serve } from './lib.mjs';

const NEXT = '<button onClick={|| { $n = if n == 2 { 0 } else { n + 1 } }}>next</button>';
const OUT = `<div><b>{v}</b>${NEXT}</div>`, NO = `<p>no${NEXT}</p>`, YES = `<p>{secret}${NEXT}</p>`;
/** Each must show the secret to an admin for some n */
const CASES = {
  return: `if !admin { return <p>denied</p> }\n    <div>{if n > 0 { ${YES} } else { ${NO} }}</div>`,
  value: `v = if admin { secret } else { "no" }\n    <div>{n}<b>{v}</b>${NEXT}</div>`,
  valueNot: `v = if !admin { "no" } else { secret }\n    <div>{n}<b>{v}</b>${NEXT}</div>`,
  and: `<div>{if admin and n > 0 { ${YES} } else { ${NO} }}</div>`,
  andBack: `<div>{if n > 0 and admin { ${YES} } else { ${NO} }}</div>`,
  brackets: `<div>{if (n > 0) and ((admin)) { ${YES} } else { ${NO} }}</div>`,
  or: `<div>{if !admin or n == 0 { ${NO} } else { ${YES} }}</div>`,
  orBack: `<div>{if n == 0 or !admin { ${NO} } else { ${YES} }}</div>`,
  not: `<div>{if !(!admin or n == 0) { ${YES} } else { ${NO} }}</div>`,
  nested: `<div>{if admin { if n > 0 { <b>{secret}</b> } else { "" } } else { "" }}${NEXT}</div>`,
  nestedBack: `<div>{if n > 0 { if admin { <b>{secret}</b> } else { "" } } else { "" }}${NEXT}</div>`,
  inText: `<div>{"\${n.to_str()} \${if admin and n > 0 { secret } else { "no" }}"}${NEXT}</div>`,
  attribute: `<div><b title={if admin and n > 0 { secret } else { "no" }}>x</b>${NEXT}</div>`,
  attributeBack: `<div>{if n > 0 and admin { <b title={secret}>x</b> } else { "" }}${NEXT}</div>`,
  always: `<div>{if admin { <b>{secret}{n}</b> } else { "" }}${NEXT}</div>`,
  handler: `m = State.use!("m", "")\n    <div>{n}{m}{if admin { <u onClick={|| { $m = secret }}>s</u> } else { "" }}${NEXT}</div>`,
  handlerIf: `m = State.use!("m", "")\n    <div>{n}{m}<u onClick={|| { if admin { $m = secret } }}>s</u>${NEXT}</div>`,
  handlerReturn: `m = State.use!("m", "")\n    <div>{n}{m}<u onClick={|| {\n        if !admin { return {} }\n        $m = secret\n    }}>s</u>${NEXT}</div>`,
  local: `show = admin and n > 0\n    <div>{if show { ${YES} } else { ${NO} }}</div>`,
  localNot: `hide = !admin or n == 0\n    <div>{if !hide { ${YES} } else { ${NO} }}</div>`,
  localOfLocal: `a = admin and n > 0\n    b = !a\n    c = !b\n    v = if c { secret } else { "no" }\n    ${OUT}`,
  chosen: `show = if admin { n > 0 } else { False }\n    v = if show { secret } else { "no" }\n    ${OUT}`,
  isTrue: `show = admin and n > 0\n    v = if show == True { secret } else { "no" }\n    ${OUT}`,
  notFalse: `show = admin and n > 0\n    v = if show != False { secret } else { "no" }\n    ${OUT}`,
  role: `<div>{if role == "admin" and n > 0 { secret } else { "no" }}${NEXT}</div>`,
  matched: `<div>{match role { "admin" => if n > 0 { secret } else { "no" }, _ => "no" }}${NEXT}</div>`,
  user: `<div>{if user.is_null() { <p>{n}no</p> } else { <p>{n}{user.get("name")}</p> }}${NEXT}</div>`,
  field: `row = row_of(at)\n    <div>{row.get("id")}{if admin and n > 0 { <b>{row.get("hidden")}</b> } else { "" }}${NEXT}</div>`,
  fieldAlways: `row = row_of(at)\n    <div>{if n > 0 { <i>{row.get("id")}</i> } else { "" }}{if admin { <b>{row.get("hidden")}{n}</b> } else { "" }}${NEXT}</div>`,
  // all of a state is in the page: the condition belongs into its value
  state: `row = State.use!("row", if admin { row_of(at).get("hidden") } else { Lyn.null_val })\n    <div>{n}{if admin { <b>{row}</b> } else { "" }}${NEXT}</div>`,
  list: `rows = State.use!("rows", if admin { rows_of(at) } else { Lyn.arr([]) })\n    <div>{n}{rows.map(|r| <i key={r.get("id")}>{r.get("id")}{if admin { <b>{r.get("hidden")}</b> } else { "" }}</i>)}${NEXT}</div>`,
  listChange: `rows = State.use!("rows", if admin { rows_of(at) } else { Lyn.arr([]) })\n    <div>{n}{rows.map(|r| <i key={r.get("id")}>{r.get("id")}{if admin { <b>{r.get("hidden")}</b> } else { "" }}</i>)}<u onClick={|| { $rows = rows.keep_if(|r| r.get("id") != 6) }}>u</u>${NEXT}</div>`,
  compared: `<div>{if admin and code == Val.from(secret) { "right" } else { "no" }}<i onClick={|| { $code = "y" }}>c</i>{if admin { <b>{secret}</b> } else { "" }}${NEXT}</div>`,
  worked: `label = "\${secret} \${n.to_str()}"\n    <div>{n}{if admin { <b>{label}</b> } else { "" }}${NEXT}</div>`,
  workedBoth: `label = "\${secret} \${n.to_str()}"\n    <div>{if admin and n > 0 { <b>{label}</b> } else { "" }}{if n > 1 and admin { <i title={label}>i</i> } else { "" }}${NEXT}</div>`,
  action: `m = State.use!("m", "")\n    tell = || { $m = secret }\n    <div>{n}{m}{if admin { <u onClick={tell}>t</u> } else { "" }}${NEXT}</div>`,
  actionRow: `m = State.use!("m", "")\n    tell = |x| { $m = "\${secret} \${x.to_str()}" }\n    <div>{n}{m}{if n >= 0 and admin { <p>{[1, 2].map(|x| <u key={x} onClick={|| tell(x)}>t</u>)}</p> } else { "" }}${NEXT}</div>`,
  handlerLocal: `m = State.use!("m", "")\n    <div>{n}{m}<u onClick={|| {\n        may = admin and n > 0\n        if may { $m = secret }\n    }}>s</u>${NEXT}</div>`,
  handlerElse: `m = State.use!("m", "")\n    <div>{n}{m}<u onClick={|| { if !admin or n == 0 { $m = "no" } else { $m = secret } }}>s</u>${NEXT}</div>`,
  rowsOfServer: `<div>{if n >= 0 { <ul>{rows_of(at).map(|r| <li key={r.get("id")}>{r.get("id")}{if admin and n > 0 { <b>{r.get("hidden")}</b> } else { "" }}</li>)}</ul> } else { "" }}${NEXT}</div>`,
  rowsAsked: `<div>{if n >= 0 { <ul>{rows_of(at).map(|r| <li key={r.get("id")}>{if n > 0 and admin and r.get("id") == 5 { <b title={r.get("hidden")}>x</b> } else { "" }}</li>)}</ul> } else { "" }}${NEXT}</div>`,
  rowsAround: `<div>{if admin and n > 0 { <ul>{rows_of(at).map(|r| <li key={r.get("id")}>{r.get("hidden")}{n}</li>)}</ul> } else { "" }}${NEXT}</div>`,
  rowsHandler: `m = State.use!("m", "")\n    <div>{m}{if n >= 0 { <ul>{rows_of(at).map(|r| <li key={r.get("id")}><u onClick={|| { if admin and n > 0 { $m = r.get("hidden") } }}>u</u></li>)}</ul> } else { "" }}${NEXT}</div>`,
  title: `if admin { Lyn.page_title!("\${secret}!") }\n    <p>{n}${NEXT}</p>`,
  allowed: `may = Auth.is_allowed!("secrets.see")\n    <div>{if may and n > 0 { secret } else { "no" }}${NEXT}</div>`,
  allowedInline: `<div>{if Auth.is_allowed!("secrets.see") and n > 0 { secret } else { "no" }}${NEXT}</div>`,
  permission: `<div>{n}<b permission="secrets.see">{secret}{n}</b>${NEXT}</div>`,
  part: `<div>{n}{if admin { <SecretPart /> } else { "" }}${NEXT}</div>`,
};
const NAMES = Object.keys(CASES), url = n => '/' + n.toLowerCase();
const page = (n, i) => `# @Page("${url(n)}")
C${i}! : Val => Html
C${i}! = |_props| {
    at = "${n}"
    user = Auth.user!({})
    role = user.get("role").to_str()
    admin = role == "admin"
    secret = secret_of(at)
${CASES[n].includes('$code') ? '    code = State.use!("code", "x")\n' : ''}    n = State.use!("n", Lyn.str(Http.query!("n")).to_i64(0))
    ${CASES[n]}
}

secret_of : Str -> Str
secret_of = |name| "hush-\${name}"
${CASES[n].includes('_of(at)') ? `
row_of : Str -> Val
row_of = |name| Lyn.obj([("id", Lyn.int(5)), ("hidden", Lyn.str(secret_of(name))), ("other", Lyn.str("never-read")), ("password_hash", Lyn.str("never-sent"))])
` : ''}${CASES[n].includes('rows_of(at)') ? `
rows_of : Str -> Val
rows_of = |name| Lyn.arr([row_of(name), row_of(name).set("id", Lyn.int(6))])
` : ''}`;

const only = process.argv.slice(2), names = only.length ? NAMES.filter(n => only.includes(n)) : NAMES;
const dir = app('secrets', {
  ...Object.fromEntries(names.map(n => [`ui/pages/${n.toLowerCase()}.lynroc`, page(n, NAMES.indexOf(n))])),
  'ui/SecretPart.lynroc': `SecretPart! : Val => Html
SecretPart! = |_props| {
    Lyn.log!("PART RAN")
    s = "hush-part"
    <b>{s}</b>
}
`,
  'app/Door.lynroc': `# @Rpc
# @Public
enter! : {} => {}
enter! = |{}| Auth.login!(Lyn.obj([("id", Lyn.int(1)), ("role", Lyn.str("admin")), ("name", Lyn.str("hush-user"))]))

# @Init
roles! : {} => {}
roles! = |{}| Auth.grant!("admin", ["secrets.see"])
`,
}, { sources: ['app', 'ui'], database: 'database/app.sqlite' });

const checked = await run(['check', dir]);
check(checked.code === 0, 'the cases compile', checked.out.slice(0, 6000));
if (checked.code) { done('Secrets'); process.exit(1); }
const s = await serve(dir, { env: { LYN_JOBS: 'off' } });
try {
  const cookie = (await rpc(s, 'Door.enter')).cookie;
  check(!!cookie, 'the admin signs in');
  for (const n of names) {
    let seen = '';
    for (const i of [0, 1, 2]) {
      const guest = await ask(s, `${url(n)}?n=${i}`), admin = await ask(s, `${url(n)}?n=${i}`, { cookie });
      check(guest.status === 200 && !guest.text.includes('hush-'), `${n}: nothing for a guest with ${i}`, `${guest.status} ${(guest.text.match(/.{0,120}hush-.{40}/s) || [''])[0]}`);
      seen += admin.text;
      check(admin.status === 200 && !(n.startsWith('list') ? /never-sent/ : /never-read|never-sent/).test(admin.text), `${n}: fields nobody reads aren't sent; of state no hash of a password`, (admin.text.match(/.{0,120}never-.{40}/s) || [''])[0]);
    }
    check(/hush-/.test(seen), `${n}: an admin gets it`);
  }
  if (names.includes('part')) same(s.log.split('PART RAN').length - 1, 3, 'a component that is ruled out does not run');
  const jar = Object.fromEntries([cookie.split(/=(.*)/s).slice(0, 2)]);
  for (const n of names) for (const who of ['guest', 'admin']) {
    const seen = async at => { const p = await open(s, at, { jar: who === 'admin' ? { ...jar } : {} }); return p; };
    const want = [];
    const all = p => p.document.title + ' | ' + p.bare(p.document.body);
    for (const i of [0, 1, 2]) { const p = await seen(`${url(n)}?n=${i}`); want.push(all(p)); p.close(); }
    const p = await seen(`${url(n)}?n=0`), next = () => p.all('button').find(b => b.textContent === 'next');
    for (const i of [1, 2, 0, 1]) { if (!next()) break; await p.click(next()); same(all(p), want[i], `${n} for ${who === 'guest' ? 'a guest' : 'an admin'} with ${i}`); }
    same(p.errors, [], `${n} for ${who}: no errors in the browser`);
    p.close();
  }
} finally { await s.stop(); }
done('Secrets');
