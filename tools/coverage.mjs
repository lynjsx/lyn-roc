// Which lines of src/ the tests reached: `make coverage` runs them with a build that notes it (build/cov), then this.
//   node tools/coverage.mjs            the lines per file, and an error when they are fewer than MIN
//   node tools/coverage.mjs --missing  also the lines of these tools that nothing reached
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const ROOT = path.resolve(import.meta.dirname, '..'), COV = path.join(ROOT, 'build/cov');
/** What Studio, the Admin Console and the language server are made of */
const TOOLS = ['lyn_admin.c', 'lyn_admin_rbac.c', 'lyn_studio.c', 'lyn_studio_ui.c', 'lyn_activity.c', 'lyn_lsp.c'];
/** The least of all lines, in percent: what the tests reach, rounded down. Raise them, don't lower them. */
const MIN = { all: 93, tools: 94 };

const llvm = (tool, args) => {
  for (const [cmd, ...first] of [[path.join(process.env.LLVM_BIN ?? '/usr/lib/llvm-18/bin', tool)], [tool], ['xcrun', tool]]) {
    try { return execFileSync(cmd, [...first, ...args], { maxBuffer: 1 << 30, stdio: ['ignore', 'pipe', 'inherit'] }).toString(); } catch (e) { if (e.code !== 'ENOENT') throw e; }
  }
  throw new Error(`There is no ${tool}: set LLVM_BIN to the folder it is in`);
};
const raw = fs.readdirSync(path.join(COV, 'raw')).filter(f => f.endsWith('.profraw')).map(f => path.join(COV, 'raw', f));
llvm('llvm-profdata', ['merge', '-sparse', ...raw, '-o', path.join(COV, 'all.profdata')]);
const programs = ['lynroc', 'lyn_core_test', 'lyn_broken_test', 'lyn_visitor_test'].map(f => path.join(COV, f)).filter(f => fs.existsSync(f));
const from = [programs[0], ...programs.slice(1).flatMap(p => ['-object', p]), `-instr-profile=${path.join(COV, 'all.profdata')}`];
const { files } = JSON.parse(llvm('llvm-cov', ['export', '-summary-only', ...from])).data[0];
const sum = { all: [0, 0], tools: [0, 0] }, rows = [];
for (const f of files) {
  const name = path.relative(path.join(ROOT, 'src'), f.filename), { count, covered } = f.summary.lines;
  if (name.startsWith('..') || !count) continue; // the tests themselves, and the files that are packed into lynroc
  rows.push([name, covered, count]);
  for (const k of TOOLS.includes(name) ? ['all', 'tools'] : ['all']) { sum[k][0] += covered; sum[k][1] += count; }
}
const percent = ([covered, count]) => 100 * covered / count;
for (const [name, covered, count] of rows.sort((a, b) => a[0].localeCompare(b[0]))) console.log(`${name.padEnd(20)} ${String(covered).padStart(6)} of ${String(count).padStart(6)}  ${percent([covered, count]).toFixed(2).padStart(6)}%`);
let bad = false;
for (const [k, what] of [['all', 'all of src/'], ['tools', 'Studio, the Admin Console and the language server']]) {
  const p = percent(sum[k]);
  console.log(`${what}: ${sum[k][0]} of ${sum[k][1]} lines, ${p.toFixed(2)}% (at least ${MIN[k]}%)`);
  bad ||= p < MIN[k];
}
if (process.argv.includes('--missing')) {
  const text = llvm('llvm-cov', ['show', ...from, ...TOOLS.map(f => path.join(ROOT, 'src', f))]);
  let file = '';
  for (const line of text.split('\n')) {
    if (/^\/.*:$/.test(line)) file = path.basename(line.slice(0, -1));
    else if (/^\s*\d+\|\s*0\|/.test(line)) console.log(`${file}:${line.trim().replace(/\|\s*0\|/, ': ')}`);
  }
}
if (bad) { console.error('The tests reach fewer lines than before'); process.exitCode = 1; }
