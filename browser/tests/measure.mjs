#!/usr/bin/env node
// Numbers, not checks: how fast a build starts, opens a tab, loads a page and runs script,
// how much memory it holds with one tab and with thirty (awake, then asleep), how much of
// the processor it uses doing nothing, and how evenly it draws while a page scrolls.
//
//   node measure.mjs [--exe <chrome.exe>] [--label <name>] [--out <folder>] [--tabs 30]
//                    [--profile <dir>] [--port 9351] [--site-port 8479] [--speedometer]
//                    [--sites] [--only <part,part>]
//   node measure.mjs --compare <a.json> <b.json> [--out <folder>]
//
// Parts: start, tabs, script, speedometer, memory, sites, palette, scroll, size.
//
// The pages are made here and served from this PC, so the network plays no part and every
// build gets the same pages. Two parts need the internet and only run when asked for:
// --speedometer runs Speedometer 3.1 from browserbench.org (a few minutes), and --sites
// opens thirty everyday sites (their front pages, signed out) and reads the memory they
// take, awake and asleep. What a site sends changes from day to day, so that number is for
// "how much do thirty real tabs take", not for telling two builds apart.
//
// The numbers belong to this PC on this day. To compare two builds, run them one after the
// other with nothing else busy, then --compare the two .json files.
//
// Needs Node 22+ and Windows (memory and processor time are read from Windows itself).

import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import os from 'node:os';
import path from 'node:path';
import { Browser, arg, sleep, two, until } from './mast-test-lib.mjs';

const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');

const median = (list) => {
  const s = list.filter((x) => Number.isFinite(x)).sort((a, b) => a - b);
  if (!s.length) return null;
  const m = s.length >> 1;
  return s.length % 2 ? s[m] : (s[m - 1] + s[m]) / 2;
};
const at = (list, share) => {
  const s = [...list].sort((a, b) => a - b);
  return s.length ? s[Math.min(s.length - 1, Math.floor(s.length * share))] : null;
};
const round = (x, places = 0) => (x === null || x === undefined || !Number.isFinite(x) ? null : Number(x.toFixed(places)));

// ---------------------------------------------------------------------------------------
// --compare: two runs side by side.

const ROWS = [
  ['Start', null],
  ['First start on a new profile, to the first page', 'start.firstMs', 'ms', 'less'],
  ['Start, to the first page drawn (middle of 5)', 'start.medianMs', 'ms', 'less'],
  ['Tabs', null],
  ['New tab, to its first drawing', 'tabs.newTabPaintMs', 'ms', 'less'],
  ['New tab, until it is loaded', 'tabs.newTabWallMs', 'ms', 'less'],
  ['A page of 2,800 pieces: loaded', 'tabs.pageLoadMs', 'ms', 'less'],
  ['A page of 2,800 pieces: first drawing', 'tabs.pagePaintMs', 'ms', 'less'],
  ['Going to another tab, to its first frame', 'tabs.switchMs', 'ms', 'less'],
  ['Going to another tab, the slow ones (19 in 20 are faster)', 'tabs.switchP95Ms', 'ms', 'less'],
  ['Script', null],
  ['Script work (sorting, text, data)', 'script.js', 'ms', 'less'],
  ['Page work (20,000 elements made, laid out, removed)', 'script.dom', 'ms', 'less'],
  ['Drawing work (canvas)', 'script.canvas', 'ms', 'less'],
  ['Speedometer 3.1 score', 'speedometer.score', '', 'more'],
  ['Memory', null],
  ['One tab open', 'memory.one.privateMB', 'MB', 'less'],
  ['All tabs open and awake', 'memory.awake.privateMB', 'MB', 'less'],
  ['All tabs open, the others asleep', 'memory.asleep.privateMB', 'MB', 'less'],
  ['Processor', null],
  ['Doing nothing, all tabs awake (share of one core)', 'memory.idleAwakePct', '%', 'less'],
  ['Doing nothing, the others asleep (share of one core)', 'memory.idleAsleepPct', '%', 'less'],
  ['A sleeping tab, back and loaded', 'memory.wakeMs', 'ms', 'less'],
  ['Thirty everyday sites', null],
  ['Sites that loaded', 'sites.loaded', '', ''],
  ['All awake', 'sites.awake.privateMB', 'MB', ''],
  ['The others asleep', 'sites.asleep.privateMB', 'MB', ''],
  ['Doing nothing, all awake (share of one core)', 'sites.idleAwakePct', '%', ''],
  ['Doing nothing, the others asleep (share of one core)', 'sites.idleAsleepPct', '%', ''],
  ['Palette', null],
  ['Palette, first time it opens', 'palette.firstMs', 'ms', 'less'],
  ['Palette, after that', 'palette.medianMs', 'ms', 'less'],
  ['Scrolling', null],
  ['Frames drawn while scrolling', 'scroll.frames', '', ''],
  ['Usual time between frames', 'scroll.medianMs', 'ms', ''],
  ['Slow frames (19 in 20 are faster)', 'scroll.p95Ms', 'ms', 'less'],
  ['Longest wait for a frame', 'scroll.maxMs', 'ms', 'less'],
  ['Frames that came late (over 1.5 times the usual)', 'scroll.latePct', '%', 'less'],
  ['Size', null],
  ['chrome.dll', 'size.dllMB', 'MB', 'less'],
  ['Installer', 'size.installerMB', 'MB', 'less'],
];
const dig = (o, key) => key.split('.').reduce((v, k) => (v === null || v === undefined ? v : v[k]), o);
const shown = (v, unit) => (v === null || v === undefined ? 'not measured' : `${v}${unit ? ' ' + unit : ''}`);

function table(runs) {
  const lines = [
    `| What | ${runs.map((r) => r.label).join(' | ')} |${runs.length === 2 ? ' Change |' : ''}`,
    `|---|${runs.map(() => '---:|').join('')}${runs.length === 2 ? '---:|' : ''}`,
  ];
  for (const [name, key, unit, better] of ROWS) {
    if (!key) {
      lines.push(`| **${name}** |${runs.map(() => ' |').join('')}${runs.length === 2 ? ' |' : ''}`);
      continue;
    }
    const values = runs.map((r) => dig(r, key));
    if (values.every((v) => v === null || v === undefined)) continue;
    let change = '';
    if (runs.length === 2) {
      const [a, b] = values;
      if (Number.isFinite(a) && Number.isFinite(b) && a !== 0 && better) {
        const pct = ((b - a) / a) * 100;
        const good = better === 'less' ? pct < 0 : pct > 0;
        change = Math.abs(pct) < 3 ? 'same' : `${pct > 0 ? '+' : ''}${pct.toFixed(0)}%${good ? ' (better)' : ' (worse)'}`;
      }
      change = ` ${change} |`;
    }
    lines.push(`| ${name} | ${values.map((v) => shown(v, unit)).join(' | ')} |${change}`);
  }
  return lines;
}

if (process.argv.includes('--compare')) {
  const i = process.argv.indexOf('--compare');
  const runs = [process.argv[i + 1], process.argv[i + 2]].map((f) => JSON.parse(readFileSync(f, 'utf8')));
  const file = path.join(OUT, `${STAMP}-measure-compare.md`);
  const lines = [
    `# ${runs[0].label} and ${runs[1].label}, measured`,
    '',
    ...runs.map((r) => `- ${r.label}: \`${r.exe}\`, ${r.version}, measured ${r.when}`),
    `- PC: ${runs[0].pc}`,
    `- ${runs[0].tabCount} tabs in the memory part. Times are the middle one of several tries.`,
    '- A change under 3% is called the same: one run differs from the next by about that much.',
    '',
    ...table(runs),
    '',
  ];
  mkdirSync(OUT, { recursive: true });
  writeFileSync(file, lines.join('\n'), 'utf8');
  console.log(lines.join('\n'));
  console.log(`\nWritten: ${file}`);
  process.exit(0);
}

// ---------------------------------------------------------------------------------------
// One run.

const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const LABEL = arg('label', path.basename(path.dirname(EXE)));
const PROFILE = arg('profile', `C:\\src\\profiles\\measure-${LABEL}-${STAMP}`);
const PORT = Number(arg('port', '9351'));
const SITE_PORT = Number(arg('site-port', '8479'));
const TABS = Number(arg('tabs', '30'));
const ONLY = arg('only', '').split(',').filter(Boolean);
const SPEEDOMETER = process.argv.includes('--speedometer');
const SITES = process.argv.includes('--sites');
const wanted = (part) => {
  if (part === 'speedometer') return SPEEDOMETER;
  if (part === 'sites') return SITES;
  return !ONLY.length || ONLY.includes(part);
};
// Front pages of sites people have open every day. Nothing is signed in to or clicked.
const EVERYDAY = [
  'https://www.wikipedia.org/', 'https://www.youtube.com/', 'https://github.com/', 'https://stackoverflow.com/questions',
  'https://www.reddit.com/', 'https://www.bbc.com/', 'https://www.nytimes.com/', 'https://www.theguardian.com/international',
  'https://www.amazon.com/', 'https://www.imdb.com/', 'https://www.twitch.tv/', 'https://x.com/explore',
  'https://www.linkedin.com/', 'https://www.instagram.com/', 'https://www.facebook.com/', 'https://www.netflix.com/',
  'https://open.spotify.com/', 'https://www.apple.com/', 'https://www.microsoft.com/', 'https://edition.cnn.com/',
  'https://www.espn.com/', 'https://medium.com/', 'https://www.quora.com/', 'https://www.pinterest.com/',
  'https://www.ebay.com/', 'https://www.booking.com/', 'https://www.openstreetmap.org/', 'https://archive.org/',
  'https://duckduckgo.com/', 'https://developer.mozilla.org/en-US/',
];
const site = (host, pathAndQuery) => `http://${host}.localhost:${SITE_PORT}${pathAndQuery}`;
const SPACES = 'chrome://deck/spaces';

// The pages. One "everyday" page: 400 cards (about 2,800 pieces), about 6 MB of data kept
// in script, one picture drawn at 1280x720, and a clock that ticks once a second.
const PAGE = (n) => `<!doctype html><meta charset="utf-8"><title>Page ${n}</title>
<style>
body{font:15px/1.5 system-ui,sans-serif;margin:0;background:#f4f4f1;color:#222}
header{position:sticky;top:0;background:#fff;padding:12px 24px;box-shadow:0 1px 6px #0002}
main{max-width:900px;margin:24px auto;display:grid;gap:14px}
.card{background:#fff;border-radius:10px;padding:16px;box-shadow:0 1px 3px #0001}
.card h2{margin:0 0 6px;font-size:17px}
canvas{width:100%;border-radius:10px}
</style>
<header><b>Page ${n}</b> <span id="clock"></span></header>
<main id="main"><canvas id="c" width="1280" height="720"></canvas></main>
<script>
const t0 = performance.now();
const main = document.getElementById('main');
const words = 'lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor incididunt ut labore et dolore magna aliqua'.split(' ');
let seed = ${n} + 7;
const rnd = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff;
for (let i = 0; i < 400; i++) {
  const card = document.createElement('div'); card.className = 'card';
  const h = document.createElement('h2'); h.textContent = 'Item ' + i + ' ' + words[i % words.length];
  const p = document.createElement('p'); let s = '';
  for (let j = 0; j < 60; j++) s += words[(rnd() * words.length) | 0] + ' ';
  p.textContent = s;
  const row = document.createElement('div');
  for (let j = 0; j < 4; j++) { const a = document.createElement('a'); a.href = '#' + i + '-' + j; a.textContent = 'link ' + j + ' '; row.append(a); }
  card.append(h, p, row); main.append(card);
}
window.kept = [];
for (let i = 0; i < 60000; i++) window.kept.push({ id: i, name: 'row ' + i, value: rnd(), tags: [i % 7, i % 13] });
const ctx = document.getElementById('c').getContext('2d');
for (let i = 0; i < 300; i++) { ctx.fillStyle = 'hsl(' + ((rnd() * 360) | 0) + ' 60% 60%)'; ctx.fillRect(rnd() * 1280, rnd() * 720, rnd() * 200, rnd() * 120); }
setInterval(() => { document.getElementById('clock').textContent = new Date().toLocaleTimeString(); }, 1000);
window.built = performance.now() - t0;
if (location.search.includes('start=')) fetch('/built' + location.search);
requestAnimationFrame(() => requestAnimationFrame(() => {
  window.painted = performance.now();
  if (location.search.includes('start=')) fetch('/ready' + location.search);
}));
</script>`;

// A long page to scroll: 700 cards with shadows, gradients and a header that stays put.
const LONG = `<!doctype html><meta charset="utf-8"><title>Long page</title>
<style>
body{font:15px/1.5 system-ui,sans-serif;margin:0;background:linear-gradient(#eef,#fee);color:#222}
header{position:sticky;top:0;background:#fffd;backdrop-filter:blur(8px);padding:14px 24px;box-shadow:0 2px 10px #0003;z-index:2}
main{max-width:980px;margin:24px auto;display:grid;grid-template-columns:1fr 1fr;gap:16px}
.card{background:#fff;border-radius:14px;padding:18px;box-shadow:0 4px 18px #0002}
.card i{display:block;height:90px;border-radius:10px;margin-bottom:10px}
</style>
<header><b>Long page</b></header><main id="main"></main>
<script>
const main = document.getElementById('main');
for (let i = 0; i < 700; i++) {
  const card = document.createElement('div'); card.className = 'card';
  const pic = document.createElement('i');
  pic.style.background = 'linear-gradient(' + (i * 37 % 360) + 'deg, hsl(' + (i * 53 % 360) + ' 70% 65%), hsl(' + (i * 97 % 360) + ' 70% 45%))';
  const h = document.createElement('b'); h.textContent = 'Card ' + i;
  const p = document.createElement('p'); p.textContent = 'The quick brown fox jumps over the lazy dog, again and again, to give this card some lines of text to lay out and draw.';
  card.append(pic, h, p); main.append(card);
}
</script>`;

// Work for the script engine, the page and the canvas. The same work every time.
const BENCH = `<!doctype html><meta charset="utf-8"><title>Work</title><div id="box"></div><canvas id="c" width="1000" height="700"></canvas>
<script>
function work() {
  const out = {};
  let t = performance.now();
  let seed = 42; const rnd = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff;
  const rows = []; for (let i = 0; i < 300000; i++) rows.push({ id: i, v: rnd(), s: 'row ' + (i * 7919 % 100003) });
  rows.sort((a, b) => a.v - b.v);
  const picked = rows.filter((r) => r.id % 3 === 0).map((r) => r.s.toUpperCase() + r.id);
  let sum = 0; for (const r of rows) sum += r.v * 2 + r.id % 5;
  const text = JSON.stringify(rows.slice(0, 80000)); const back = JSON.parse(text);
  let hits = 0; for (const s of picked) if (/ROW \\d*7\\d*/.test(s)) hits++;
  const map = new Map(); for (const r of back) map.set(r.s, (map.get(r.s) || 0) + 1);
  let fib = 0; const f = (n) => (n < 2 ? n : f(n - 1) + f(n - 2)); fib = f(30);
  out.js = performance.now() - t; out.sink = sum + hits + map.size + fib;

  t = performance.now();
  const box = document.getElementById('box');
  for (let round = 0; round < 4; round++) {
    const parts = [];
    for (let i = 0; i < 5000; i++) {
      const d = document.createElement('div'); d.textContent = 'piece ' + i; d.style.cssText = 'display:inline-block;padding:2px 6px;margin:1px;border:1px solid #999';
      parts.push(d);
    }
    box.append(...parts);
    out.sink += box.offsetHeight;
    for (let i = 0; i < parts.length; i += 2) parts[i].style.padding = '4px 9px';
    out.sink += box.offsetHeight;
    out.sink += box.querySelectorAll('div:nth-child(3n)').length;
    box.replaceChildren();
  }
  out.dom = performance.now() - t;

  t = performance.now();
  const ctx = document.getElementById('c').getContext('2d');
  for (let i = 0; i < 40000; i++) {
    ctx.fillStyle = 'rgb(' + (i % 255) + ',' + (i * 7 % 255) + ',' + (i * 13 % 255) + ')';
    ctx.beginPath(); ctx.arc(rnd() * 1000, rnd() * 700, 3 + rnd() * 20, 0, 6.283); ctx.fill();
    if (i % 50 === 0) ctx.fillText('label ' + i, rnd() * 900, rnd() * 700);
  }
  out.sink += ctx.getImageData(10, 10, 1, 1).data[0];
  out.canvas = performance.now() - t;
  return out;
}
</script>`;

const ready = new Map();   // start number -> called when that start's page says it has drawn
const built = new Map();   // the same, for "loaded" (a page behind another draws nothing)
const server = createServer((req, res) => {
  const url = new URL(req.url, 'http://x');
  const send = (text, type = 'text/html; charset=utf-8') => {
    res.writeHead(200, { 'Content-Type': type, 'Cache-Control': 'no-store' });
    res.end(text);
  };
  if (url.pathname === '/ready' || url.pathname === '/built') {
    const arrived = Date.now();
    const waiting = (url.pathname === '/ready' ? ready : built).get(url.searchParams.get('start'));
    if (waiting) waiting(arrived);
    return send('ok', 'text/plain');
  }
  if (url.pathname === '/long') return send(LONG);
  if (url.pathname === '/bench') return send(BENCH);
  if (url.pathname === '/page') return send(PAGE(Number(url.searchParams.get('n') || url.searchParams.get('start') || 0)));
  res.writeHead(404); res.end('no such page');
});

// Memory and processor time of the browser and every process it started, from Windows.
// privateMB is the number Task Manager shows as "Memory" (the private working set).
function usage(pid) {
  const script = `
$root = ${pid}
$procs = Get-CimInstance Win32_Process -Property ProcessId,ParentProcessId,WorkingSetSize,KernelModeTime,UserModeTime
$byId = @{}; $kids = @{}
foreach ($p in $procs) {
  $byId[[int]$p.ProcessId] = $p
  $k = [int]$p.ParentProcessId
  if (-not $kids.ContainsKey($k)) { $kids[$k] = New-Object System.Collections.ArrayList }
  [void]$kids[$k].Add([int]$p.ProcessId)
}
$tree = New-Object System.Collections.ArrayList
$queue = New-Object System.Collections.Queue
$queue.Enqueue($root)
$seen = @{}
while ($queue.Count) {
  $id = $queue.Dequeue()
  if ($seen.ContainsKey($id) -or -not $byId.ContainsKey($id)) { continue }
  $seen[$id] = 1
  [void]$tree.Add($byId[$id])
  if ($kids.ContainsKey($id)) { foreach ($c in $kids[$id]) { $queue.Enqueue($c) } }
}
$priv = @{}
Get-CimInstance Win32_PerfRawData_PerfProc_Process -Property IDProcess,WorkingSetPrivate | ForEach-Object { $priv[[int]$_.IDProcess] = $_.WorkingSetPrivate }
$ws = 0; $pws = 0; $cpu = 0
foreach ($p in $tree) {
  $ws += $p.WorkingSetSize
  if ($priv.ContainsKey([int]$p.ProcessId)) { $pws += $priv[[int]$p.ProcessId] }
  $cpu += $p.KernelModeTime + $p.UserModeTime
}
$inv = [cultureinfo]::InvariantCulture
$each = foreach ($p in $tree) { '"' + $p.ProcessId + '":' + ([math]::Round(($p.KernelModeTime + $p.UserModeTime) / 1e7, 3)).ToString($inv) }
'{"processes":' + $tree.Count + ',"workingSetMB":' + [math]::Round($ws / 1MB) + ',"privateMB":' + [math]::Round($pws / 1MB) + ',"cpuSeconds":' + ([math]::Round($cpu / 1e7, 2)).ToString($inv) + ',"cpu":{' + ($each -join ',') + '}}'
`;
  const r = spawnSync('powershell', ['-NoProfile', '-Command', script], { encoding: 'utf8', timeout: 60000 });
  const line = (r.stdout || '').trim().split(/\r?\n/).pop();
  try {
    const seen = JSON.parse(line);
    Object.defineProperty(seen, 'cpu', { enumerable: false, value: seen.cpu });
    return seen;
  } catch {
    throw new Error(`Windows gave no usage numbers: ${(r.stderr || r.stdout || '').trim().slice(0, 300)}`);
  }
}

// The processor time used over some seconds, as a share of one core. Counted process by
// process, over those that were there at both ends: one that ended in between takes its
// own total away with it, and the sum would go down.
async function idle(pid, seconds) {
  const a = usage(pid);
  const t = Date.now();
  await sleep(seconds * 1000);
  const b = usage(pid);
  let used = 0;
  for (const [id, total] of Object.entries(b.cpu)) {
    if (id in a.cpu) used += Math.max(0, total - a.cpu[id]);
  }
  return round((used / ((Date.now() - t) / 1000)) * 100, 1);
}

const call = (fn, message, args = []) => `new Promise((resolve, reject) => {
  const old = window[${JSON.stringify(fn)}];
  const timer = setTimeout(() => { window[${JSON.stringify(fn)}] = old; reject(new Error('no answer to ${message}')); }, 12000);
  window[${JSON.stringify(fn)}] = (state) => {
    clearTimeout(timer);
    window[${JSON.stringify(fn)}] = old;
    try { old(state); } catch (e) {}
    resolve(state);
  };
  chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)});
})`;

const PAINT = `(() => {
  const p = performance.getEntriesByType('paint').find((e) => e.name === 'first-contentful-paint');
  const n = performance.getEntriesByType('navigation')[0];
  return { paint: p ? p.startTime : null, load: n && n.loadEventEnd ? n.loadEventEnd : null };
})()`;

async function run() {
  mkdirSync(OUT, { recursive: true });
  if (!existsSync(EXE)) throw new Error(`no browser at ${EXE}`);
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(SITE_PORT, '127.0.0.1', resolve);
  });
  const result = {
    label: LABEL, exe: EXE, when: `${DAY} ${now.toLocaleTimeString('en-US', { hour: 'numeric', minute: '2-digit' })}`,
    pc: `${os.cpus()[0].model.trim()}, ${os.cpus().length} threads, ${round(os.totalmem() / 2 ** 30, 1)} GB`,
    tabCount: TABS, version: '', notes: [],
  };
  const note = (text) => { result.notes.push(text); console.log(`note  ${text}`); };
  const say = (text) => console.log(text);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-measure-${LABEL}`) });
  let keptSpacesTab = null;
  const part = async (name, fn) => {
    if (!wanted(name)) return;
    say(`\n== ${name}`);
    try {
      await fn();
    } catch (e) {
      note(`${name}: stopped early (${e.message})`);
    }
  };

  // --- start: from the click to the first page drawn, with a new profile and then five
  // more times. The page tells the server when it has drawn.
  await part('start', async () => {
    const drawn = [];
    const loaded = [];
    for (let i = 0; i < 6; i++) {
      let drawnAt = null;
      let builtAt = null;
      ready.set(String(i), (t) => { drawnAt = t; });
      built.set(String(i), (t) => { builtAt = t; });
      const t0 = Date.now();
      const launching = b.launch([site('start', `/page?start=${i}`)]);
      // On a new profile the welcome page is in front, and a page behind another draws
      // nothing: then the time it was loaded is the one there is.
      await until('the first page', () => drawnAt || (builtAt && Date.now() - builtAt > 3000), 90000, 20).catch(() => {});
      await launching;
      result.version = b.version.Browser;
      drawn.push(drawnAt ? drawnAt - t0 : null);
      loaded.push(builtAt ? builtAt - t0 : null);
      say(`start ${i}: drawn after ${drawn[i]} ms, loaded after ${loaded[i]} ms`);
      await sleep(1500);
      await b.close();
      await sleep(2000);
    }
    result.start = {
      firstMs: drawn[0] ?? loaded[0], medianMs: round(median(drawn.slice(1))), loadedMedianMs: round(median(loaded.slice(1))),
      drawn, loaded,
    };
    if (drawn[0] === null && loaded[0] !== null) note('start: on the new profile the welcome page was in front, so the first start is the time until the page behind it was loaded');
  });

  await b.launch(['about:blank']);
  result.version = b.version.Browser;
  const pid = b.child.pid;

  await part('tabs', async () => {
    const newTab = { wall: [], paint: [] };
    for (let i = 0; i < 12; i++) {
      const t0 = Date.now();
      const { targetId } = await b.send('Target.createTarget', { url: 'chrome://newtab/' });
      const seen = await until('the new tab', async () => {
        const s = await b.evaluate(targetId, `document.readyState === 'complete' ? ${PAINT} : null`);
        return s && s.paint !== null ? s : null;
      }, 20000, 10);
      if (i >= 2) { newTab.wall.push(Date.now() - t0); newTab.paint.push(seen.paint); }   // the first two warm things up
      await b.closeTab(targetId);
      await sleep(300);
    }
    const page = { load: [], paint: [] };
    for (let i = 0; i < 10; i++) {
      const { targetId } = await b.send('Target.createTarget', { url: site(`load${i}`, `/page?n=${i}`) });
      const seen = await until('the page', async () => {
        const s = await b.evaluate(targetId, `document.readyState === 'complete' && window.painted ? ${PAINT} : null`);
        return s && s.load !== null ? s : null;
      }, 30000, 20);
      page.load.push(seen.load); page.paint.push(seen.paint);
      await b.closeTab(targetId);
      await sleep(300);
    }
    result.tabs = {
      ...(result.tabs || {}),
      newTabPaintMs: round(median(newTab.paint)), newTabWallMs: round(median(newTab.wall)),
      pageLoadMs: round(median(page.load)), pagePaintMs: round(median(page.paint)),
    };
    say(JSON.stringify(result.tabs));
  });

  await part('script', async () => {
    const tab = await b.open(site('bench', '/bench'));
    await b.send('Target.activateTarget', { targetId: tab });
    const runs = [];
    for (let i = 0; i < 6; i++) {
      const r = await b.evaluate(tab, 'work()', { timeout: 180000 });
      if (i) runs.push(r);   // the first run warms the engine up
      await sleep(500);
    }
    result.script = {
      js: round(median(runs.map((r) => r.js))), dom: round(median(runs.map((r) => r.dom))),
      canvas: round(median(runs.map((r) => r.canvas))),
    };
    say(JSON.stringify(result.script));
    await b.closeTab(tab);
  });

  await part('speedometer', async () => {
    const tab = await b.open('https://browserbench.org/Speedometer3.1/?startAutomatically=true');
    await b.send('Target.activateTarget', { targetId: tab });
    const score = await until('Speedometer to finish', async () => {
      const s = await b.evaluate(tab, `location.hash === '#summary' || location.hash === '#details'
          ? (document.querySelector('#result-number') || {}).textContent || null : null`);
      return s && Number(s) > 0 ? s : null;
    }, 20 * 60000, 3000);
    const spread = await b.evaluate(tab, `(document.querySelector('#confidence-number') || {}).textContent || ''`);
    result.speedometer = { score: Number(score), spread: spread.trim() };
    say(JSON.stringify(result.speedometer));
    await b.closeTab(tab);
  });

  await part('memory', async () => {
    const spacesTab = await b.open(SPACES);
    const spaces = (message, args = []) => b.evaluate(spacesTab, call('mastSpaces', message, args));
    for (const page of await b.pages()) {
      if (page.targetId !== spacesTab) await b.closeTab(page.targetId);
    }
    await sleep(15000);
    const one = usage(pid);
    say(`one tab: ${JSON.stringify(one)}`);

    const tabs = [];
    for (let i = 0; i < TABS; i++) {
      const { targetId } = await b.send('Target.createTarget', { url: site(`site${i}`, `/page?n=${i}`) });
      await until('the page', () => b.evaluate(targetId, `document.readyState === 'complete' && !!window.painted`), 60000, 50);
      tabs.push(targetId);
    }
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(30000);
    let state = await spaces('spacesGet');
    const awake = usage(pid);
    awake.tabsAsleep = state.tabsAsleep; awake.tabsTotal = state.tabsTotal;
    say(`${TABS} tabs awake: ${JSON.stringify(awake)}`);
    const idleAwakePct = await idle(pid, 30);

    // Going from tab to tab, with every tab awake: from the request to the first frame the
    // tab makes once it is on screen.
    const switches = [];
    for (let i = 0; i < Math.min(20, tabs.length); i++) {
      const tab = tabs[i];
      await b.evaluate(tab, `window.shown = new Promise((resolve) => {
        document.addEventListener('visibilitychange', function on() {
          if (document.visibilityState !== 'visible') return;
          document.removeEventListener('visibilitychange', on);
          requestAnimationFrame(() => resolve(Date.now()));
        });
      }); 0`);
      const t0 = Date.now();
      await b.send('Target.activateTarget', { targetId: tab });
      const t1 = await b.evaluate(tab, 'window.shown');
      switches.push(t1 - t0);
      await sleep(250);
    }
    result.tabs = { ...(result.tabs || {}), switchMs: round(median(switches)), switchP95Ms: round(at(switches, 0.95)), switches };

    // A tab that is being inspected may be left awake, so let go of every tab first.
    await b.send('Target.activateTarget', { targetId: spacesTab });
    for (const [targetId, sessionId] of [...b.sessions]) {
      if (targetId === spacesTab) continue;
      try { await b.send('Target.detachFromTarget', { sessionId }); } catch { /* already gone */ }
      b.sessions.delete(targetId);
    }
    await sleep(1000);
    await spaces('sleepOthers');
    state = await until('the tabs to fall asleep', async () => {
      const s = await spaces('spacesGet');
      return s.tabsAsleep >= TABS ? s : null;
    }, 30000, 500).catch(() => spaces('spacesGet'));
    await sleep(20000);
    const asleep = usage(pid);
    asleep.tabsAsleep = state.tabsAsleep; asleep.tabsTotal = state.tabsTotal;
    say(`others asleep: ${JSON.stringify(asleep)}`);
    const idleAsleepPct = await idle(pid, 30);

    // Waking: go to a sleeping tab and wait until its page is loaded again. A tab that
    // slept is a new target with the same address, and says itself that it slept.
    const wakes = [];
    for (let i = 0; i < Math.min(6, tabs.length); i++) {
      const address = site(`site${i}`, `/page?n=${i}`);
      const target = (await b.pages()).find((p) => p.url === address);
      if (!target) continue;
      b.sessions.delete(target.targetId);
      const t0 = Date.now();
      await b.send('Target.activateTarget', { targetId: target.targetId }).catch(() => {});
      const back = await until('the tab to wake', async () => {
        for (const p of (await b.pages()).filter((x) => x.url === address)) {
          try {
            b.sessions.delete(p.targetId);
            const seen = await b.evaluate(p.targetId, `document.readyState === 'complete' && !!window.painted ? { slept: document.wasDiscarded === true } : null`);
            if (seen) return seen;
          } catch { /* not yet */ }
        }
        return null;
      }, 60000, 30).catch(() => null);
      if (back && back.slept) wakes.push(Date.now() - t0);
      await sleep(400);
    }
    for (const page of await b.pages()) {
      if (page.targetId !== spacesTab) await b.closeTab(page.targetId);
    }
    result.memory = {
      one, awake, asleep, idleAwakePct, idleAsleepPct, wakeMs: round(median(wakes)), wakes,
    };
    say(JSON.stringify({ idleAwakePct, idleAsleepPct, wakes }));
    keptSpacesTab = spacesTab;
  });

  await part('sites', async () => {
    let spacesTab = keptSpacesTab;
    if (!spacesTab || !(await b.pages()).some((p) => p.targetId === spacesTab)) spacesTab = keptSpacesTab = await b.open(SPACES);
    const spaces = (message, args = []) => b.evaluate(spacesTab, call('mastSpaces', message, args));
    let loaded = 0;
    for (const url of EVERYDAY) {
      try {
        const { targetId } = await b.send('Target.createTarget', { url });
        const ok = await until('the site', async () => (await b.evaluate(targetId, 'document.readyState')) === 'complete' && (await b.evaluate(targetId, 'location.href')).startsWith('http'), 25000, 250).catch(() => false);
        if (ok) loaded++;
      } catch (e) {
        note(`sites: ${url} did not open (${e.message})`);
      }
    }
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(30000);
    let state = await spaces('spacesGet');
    const awake = usage(pid);
    awake.tabsAsleep = state.tabsAsleep; awake.tabsTotal = state.tabsTotal;
    say(`sites awake: ${JSON.stringify(awake)}`);
    const idleAwakePct = await idle(pid, 30);
    for (const [targetId, sessionId] of [...b.sessions]) {
      if (targetId === spacesTab) continue;
      try { await b.send('Target.detachFromTarget', { sessionId }); } catch { /* already gone */ }
      b.sessions.delete(targetId);
    }
    await sleep(1000);
    await spaces('sleepOthers');
    state = await until('the sites to fall asleep', async () => {
      const s = await spaces('spacesGet');
      return s.tabsAsleep >= s.tabsTotal - 1 ? s : null;
    }, 30000, 500).catch(() => spaces('spacesGet'));
    await sleep(20000);
    const asleep = usage(pid);
    asleep.tabsAsleep = state.tabsAsleep; asleep.tabsTotal = state.tabsTotal;
    say(`sites asleep: ${JSON.stringify(asleep)}`);
    const idleAsleepPct = await idle(pid, 30);
    result.sites = { asked: EVERYDAY.length, loaded, awake, asleep, idleAwakePct, idleAsleepPct };
    for (const page of await b.pages()) {
      if (page.targetId !== spacesTab) await b.closeTab(page.targetId);
    }
  });

  await part('palette', async () => {
    let spacesTab = keptSpacesTab;
    if (!spacesTab || !(await b.pages()).some((p) => p.targetId === spacesTab)) spacesTab = await b.open(SPACES);
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(500);
    const box = async () => (await b.send('Target.getTargets')).targetInfos.find((t) => /^chrome:\/\/(deck|mast)\/palette/.test(t.url));
    const showing = async () => {
      const t = await box();
      if (!t) return null;
      try { return (await b.evaluate(t.targetId, `document.visibilityState === 'visible' && window.mastPaletteState().ready`)) ? t.targetId : null; } catch { return null; }
    };
    const times = [];
    for (let i = 0; i < 7; i++) {
      const t0 = Date.now();
      await b.evaluate(spacesTab, `chrome.send('paletteShow', []); 0`);
      const id = await until('the palette', showing, 15000, 10);
      times.push(Date.now() - t0);
      await sleep(400);
      await b.evaluate(id, `chrome.send('paletteClose', []); 0`).catch(() => {});
      await until('the palette to go', async () => !(await showing()), 10000, 50).catch(() => {});
      await sleep(400);
    }
    result.palette = { firstMs: times[0], medianMs: round(median(times.slice(1))), all: times };
    say(JSON.stringify(result.palette));
  });

  // --- scroll: the times at which the browser drew a frame while a long page scrolled
  // (its own record, the "Display::DrawAndSwap" events), three passes.
  await part('scroll', async () => {
    const tab = await b.open(site('long', '/long'));
    await b.send('Target.activateTarget', { targetId: tab });
    await sleep(1500);
    const sessionId = await b.session(tab);
    const gaps = [];
    for (let pass = 0; pass < 3; pass++) {
      const events = [];
      let done;
      const complete = new Promise((resolve) => { done = resolve; });
      const listen = (event) => {
        const m = JSON.parse(event.data);
        if (m.method === 'Tracing.dataCollected') events.push(...m.params.value);
        if (m.method === 'Tracing.tracingComplete') done();
      };
      b.ws.addEventListener('message', listen);
      await b.send('Tracing.start', { traceConfig: { recordMode: 'recordUntilFull', includedCategories: ['viz'] }, transferMode: 'ReportEvents' });
      await sleep(1000);
      await b.send('Input.synthesizeScrollGesture',
          { x: 500, y: 400, yDistance: pass % 2 ? 12000 : -12000, speed: 2400, gestureSourceType: 'mouse' }, sessionId, 60000);
      await sleep(300);
      await b.send('Tracing.end');
      await Promise.race([complete, sleep(60000)]);
      b.ws.removeEventListener('message', listen);
      const first = Math.min(...events.filter((e) => e.ts).map((e) => e.ts));
      const draws = events.filter((e) => e.name === 'Display::DrawAndSwap' && (e.ph === 'B' || e.ph === 'X') && e.ts > first + 800000)
          .map((e) => e.ts).sort((x, y) => x - y);
      let list = [];
      for (let i = 1; i < draws.length; i++) list.push((draws[i] - draws[i - 1]) / 1000);
      // The stillness before the scroll starts and after it ends is not a slow frame.
      while (list.length && list[0] > 100) list.shift();
      while (list.length && list[list.length - 1] > 100) list.pop();
      say(`pass ${pass}: ${list.length} frames`);
      gaps.push(...list);
      await sleep(800);
    }
    if (gaps.length < 30) throw new Error(`only ${gaps.length} frames seen`);
    const usual = median(gaps);
    result.scroll = {
      frames: gaps.length, medianMs: round(usual, 1), p95Ms: round(at(gaps, 0.95), 1), p99Ms: round(at(gaps, 0.99), 1),
      maxMs: round(Math.max(...gaps), 1), latePct: round((gaps.filter((g) => g > usual * 1.5).length / gaps.length) * 100, 1),
    };
    say(JSON.stringify(result.scroll));
    await b.closeTab(tab);
  });

  await part('size', async () => {
    const folder = path.dirname(EXE);
    const mb = (file) => (existsSync(file) ? round(statSync(file).size / 2 ** 20, 1) : null);
    result.size = { dllMB: mb(path.join(folder, 'chrome.dll')), installerMB: mb(path.join(folder, 'mini_installer.exe')) };
    say(JSON.stringify(result.size));
  });

  const crashes = b.crashFiles();
  if (crashes.length) note(`${crashes.length} crash file(s) in the profile`);
  await b.close().catch((e) => note(`closing: ${e.message}`));
  server.close();

  const json = path.join(OUT, `${STAMP}-measure-${LABEL}.json`);
  writeFileSync(json, JSON.stringify(result, null, 2), 'utf8');
  const md = path.join(OUT, `${STAMP}-measure-${LABEL}.md`);
  const view = result;
  writeFileSync(md, [
    `# ${LABEL}, measured`,
    '',
    `- Browser: \`${EXE}\`, ${view.version}`,
    `- When: ${view.when}. PC: ${view.pc}`,
    `- ${TABS} tabs in the memory part` + (view.memory ? `: ${view.memory.awake.tabsAsleep} of ${view.memory.awake.tabsTotal} asleep when "awake" was measured, ${view.memory.asleep.tabsAsleep} of ${view.memory.asleep.tabsTotal} when "asleep" was` : ''),
    '',
    ...table([view]),
    '',
    '## Notes',
    '',
    ...view.notes.map((n) => `- ${n}`),
    '',
  ].join('\n'), 'utf8');
  console.log(`\nWritten: ${json}\n         ${md}`);
}

run().catch((e) => {
  console.error(e);
  try { server.close(); } catch { /* not started */ }
  process.exit(1);
});
