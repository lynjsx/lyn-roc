// What docs/hot-reloading.md says: a page that is open while its file changes, with mistakes in between.
import fs from 'node:fs';
import http from 'node:http';
import path from 'node:path';
import { app, done, open, same, serve, sleep, view } from './lib.mjs';

const page = (words, extra = '') => view('Index', 'n = State.use!("n", 1)\n    text = State.use!("text", "")',
  `<main><h1>${words}</h1><button onClick={|| { $n = n + 1 }}>{n}</button><input value={text} onInput={|e| { $text = e.target.value }} />${extra}</main>`, '# @Page("/")')
  + '\n# @Rpc\n# @Public\nsay! : {} => Str\nsay! = |{}| "hi"\n';
const dir = app('hot', { 'ui/pages/index.lynroc': page('One'), 'public/style.css': 'p { color: red }' });
const file = path.join(dir, 'ui/pages/index.lynroc');
const s = await serve(dir);
const p = await open(s, '/');
/** What the server says of the files goes to the page, as the browser would do it */
let changes = 0, over = false, stream;
const source = p.window.EventSource.all.find(e => e.at === '/_lyn/hmr');
const listen = () => { // and connects again when the server has started again
  if (over) return;
  let rest = '';
  stream = http.get({ port: s.port, path: source.at, agent: false }, r => r.on('error', () => {}).on('data', d => {
    const lines = (rest + d).split('\n');
    rest = lines.pop();
    for (const line of lines) if (line.startsWith('data: ')) source.onmessage({ data: line.slice(6) });
  }));
  stream.on('error', () => {}).on('close', () => setTimeout(listen, 300));
};
listen();
p.document.addEventListener('lyn:hot', () => { changes++; });
const change = async (text, there) => {
  fs.writeFileSync(file, text);
  await p.until(there, `the page of ${file}`);
  await p.idle(50);
  return true;
};
await sleep(500);
await p.click('button');
await p.click('button');
await p.type('input', 'half a sent');
same([await change(page('Two'), () => p.text('h1') === 'Two'), p.text('h1'), p.text('button'), p.find('input').value], [true, 'Two', '3', 'half a sent'], 'a change is put into the page, and its state stays');
await p.click('button');
same(p.text('button'), '4', 'and goes on');

same([await change(page('Three', '<b>{nobody}</b>'), () => p.find('[data-lyn-hmr-overlay]')), p.text('h1'), /index\.lynroc:\d+/.test(p.text('[data-lyn-hmr-overlay]')), p.text('[data-lyn-hmr-overlay]').includes('nobody')], [true, 'Two', true, true], 'a mistake is shown with its file and line, over the page');
same([await change(page('Three', '<b>{crash "on purpose"}</b>'), () => p.text('[data-lyn-hmr-overlay]').includes('on purpose')), p.text('h1')], [true, 'Two'], 'so is what goes wrong when the page is drawn');
same([await change(page('Four'), () => p.text('h1') === 'Four'), p.text('h1'), p.text('button'), p.find('[data-lyn-hmr-overlay]')], [true, 'Four', '4', null], 'and gone when it is mended');
same(p.errors.filter(e => !/: 500$/.test(e)), [], 'no other errors');
same(changes, 2, 'two changes, no more');
over = true;
stream.destroy();
p.close();
await s.stop();
done('hot reloading');
