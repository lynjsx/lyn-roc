// permission="..." on a tag, and Auth.is_allowed!: drawn for those who may, left out for the others, by the server and in the browser.
import { app, serve, ask, open, same, done } from './lib.mjs';

const dir = app('permission', {
  'app/Start.lynroc': `# @Init
start! : {} => {}
start! = |{}| Auth.grant!("staff", ["orders.*"])

# @Route("POST", "/in/{role}")
sign_in! : {} => Val
sign_in! = |{}| {
    Auth.login!(Lyn.obj([("id", Lyn.int(1)), ("name", Lyn.str("Ada")), ("role", Lyn.str(Http.param!("role")))]))
    Lyn.bool(True)
}
`,
  'ui/pages/index.lynroc': `Card! : Val => Html
Card! = |props| <i>card {props.get("n")}</i>

# @Page("/")
Index! : Val => Html
Index! = |_props| {
    n = State.use!("n", 1)
    rows = State.use!("rows", [1, 2])
    <main>
        <button id="more" onClick={|_e| { $n = n + 1; $rows = rows.append(n + 2) }}>more</button>
        <button id="pay" permission="orders.pay" onClick={|_e| { $n = n + 10 }}>Pay {n}</button>
        <Card permission="orders.see" n={1} />
        <p permission="orders.see|books.see"><b>either {n}</b></p>
        <hr permission="books.see" />
        <ul>{rows.map(|r| <li>{r}<a permission="orders.edit" href="/x">edit {r}</a></li>)}</ul>
    </main>
}
`,
});
const s = await serve(dir);
try {
  const jar = async role => { const c = [(await ask(s, `/in/${role}`, { method: 'POST' })).headers['set-cookie']].flat()[0].split(';')[0], at = c.indexOf('='); return { [c.slice(0, at)]: c.slice(at + 1) }; };
  const seen = p => ({ pay: !!p.find('#pay'), card: p.all('i').map(x => x.textContent), either: p.all('p').map(x => x.textContent), hr: p.all('hr').length, edit: p.all('a').map(x => x.textContent) });
  for (const [who, may] of [[{}, false], [await jar('member'), false], [await jar('staff'), true]]) {
    const p = await open(s, '/', { jar: who }), html = p.html;
    same(/ permission=/.test(html), false, 'the attribute itself is on no tag');
    same(seen(p), may ? { pay: true, card: ['card 1'], either: ['either 1'], hr: 0, edit: ['edit 1', 'edit 2'] } : { pay: false, card: [], either: [], hr: 0, edit: [] }, `the page of ${may ? 'the staff' : 'a visitor'}`);
    await p.click('#more');
    same(seen(p), may ? { pay: true, card: ['card 1'], either: ['either 2'], hr: 0, edit: ['edit 1', 'edit 2', 'edit 4'] } : { pay: false, card: [], either: [], hr: 0, edit: [] }, 'and after a change in the browser');
    if (may) { await p.click('#pay'); same(p.text('#pay'), 'Pay 12', 'and its button works'); }
  }
} finally { await s.stop(); }
done('permission= on a tag');
