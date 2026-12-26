#!/usr/bin/env node
// The README's pictures (.github/readme/). Each one is Deck itself: this script starts the
// built browser on a throwaway profile, fills it with made-up workspaces, containers, notes
// and downloads, photographs the part of its interface a sentence in the README is about,
// and lays it on one of the built-in paintings. Change this script and run it again; never
// edit the pictures by hand.
//
//   node browser/tools/readme-images.mjs --exe C:\src\chromium\src\out\Official\chrome.exe [name ...]
//
// Windows only: whole windows are photographed with tests/capture-window.ps1. The feature
// pictures are 838 CSS px wide (GitHub's README column) at 2x, with transparent rounded
// corners so they sit well on GitHub's light and dark themes. The new tab page (`newtab`) is
// a window that fills a 1920 x 1080 screen, once at the screen's own scale and once at true
// size; it opens a few real websites for their names and icons, so it needs the network. The others don't: their
// websites are made up (.example) and answered by this script.
//
// The look, the layout and the picture of what is turned off are Mast's, from the script this
// one replaced.

import { spawnSync } from 'node:child_process';
import { createServer } from 'node:http';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { arg, Browser, sleep, until } from '../tests/mast-test-lib.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const OUT = join(ROOT, '.github/readme');
const TESTS = join(ROOT, 'browser/tests');
const WALL = (id) => pathToFileURL(join(ROOT, 'browser/wallpapers', `${id}.jpg`)).href;
const W = 838, H = 440;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PORT = Number(arg('port', 9451));

// ---------------------------------------------------------------------------------------
// The browser: a page's own drawing at 2x, or a whole window

class Demo extends Browser {
  constructor(options) {
    super(options);
    this.answers = new Map();
  }

  async start(extra) {
    await this.launch(['--test-type', '--mute-audio', '--window-position=0,0', ...extra]);
    // What it downloads stays in this script's own folder, not in the user's Downloads.
    await this.send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: join(work, 'downloads') });
    // A page of a made-up website: this script is its server.
    this.ws.addEventListener('message', (event) => {
      const m = JSON.parse(event.data);
      if (m.method !== 'Fetch.requestPaused') return;
      const body = this.answers.get(new URL(m.params.request.url).host);
      const reply = body
        ? ['Fetch.fulfillRequest', { requestId: m.params.requestId, responseCode: 200,
            responseHeaders: [{ name: 'content-type', value: 'text/html; charset=utf-8' }],
            body: Buffer.from(body).toString('base64') }]
        : ['Fetch.failRequest', { requestId: m.params.requestId, errorReason: 'NameNotResolved' }];
      this.send(...reply, m.sessionId).catch(() => {});
    });
  }

  say(target, message, ...args) {
    return this.evaluate(target, `chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)}); 0`);
  }

  // A made-up website in this tab (or a new one).
  async site(site, target) {
    this.answers.set(site.host, sitePage(site));
    if (!target) target = (await this.send('Target.createTarget', { url: 'about:blank' })).targetId;
    await this.send('Fetch.enable', { patterns: [{ urlPattern: '*' }] }, await this.session(target));
    await this.navigate(target, `https://${site.host}/${site.path || ''}`);
    return target;
  }

  // Closes every other tab.
  async only(...keep) {
    for (const t of await this.pages()) if (!keep.includes(t.targetId)) await this.closeTab(t.targetId);
    await sleep(300);
  }

  // The tab `action` opens.
  async opened(action) {
    const before = new Set((await this.pages()).map((t) => t.targetId));
    await action();
    return (await until('a new tab', async () => (await this.pages()).find((t) => !before.has(t.targetId)))).targetId;
  }

  async front(target) {
    await this.send('Target.activateTarget', { targetId: target });
    await sleep(400);
  }

  // The part of a page between the first and the last of `elements`, drawn as if the window
  // were `width` wide: {src, w, h} in CSS px.
  async part(target, width, elements, { pad = 0, height = 900, front = true, style = '' } = {}) {
    const session = await this.session(target);
    if (front) await this.front(target);
    await this.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 2, mobile: false }, session);
    await this.send('Emulation.setScrollbarsHidden', { hidden: true }, session);
    // `style`: a page made to fit its picture, as a smaller window would make it.
    if (style) await this.evaluate(target, `(() => { const s = document.createElement('style'); s.textContent = ${JSON.stringify(style)}; document.head.append(s); })()`);
    await sleep(400);
    const box = await this.evaluate(target, `(() => {
      const r = ${JSON.stringify(elements)}.flatMap((q) => [...document.querySelectorAll(q)])
        .map((e) => e.getBoundingClientRect()).filter((r) => r.width && r.height);
      const x = Math.min(...r.map((b) => b.left)), y = Math.min(...r.map((b) => b.top));
      return { x: x + scrollX, y: y + scrollY, width: Math.max(...r.map((b) => b.right)) - x, height: Math.max(...r.map((b) => b.bottom)) - y };
    })()`);
    const clip = { x: box.x - pad, y: box.y - pad, width: box.width + 2 * pad, height: box.height + 2 * pad, scale: 1 };
    const { data } = await this.send('Page.captureScreenshot', { format: 'png', clip, captureBeyondViewport: true }, session);
    await this.send('Emulation.clearDeviceMetricsOverride', {}, session);
    return { src: `data:image/png;base64,${data}`, w: clip.width, h: clip.height };
  }

  // The whole window, w x h physical px. Windows' own shadow and borders are left out.
  async window(w, h) {
    const run = (extra) => spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
      join(TESTS, 'capture-window.ps1'), '-ProcessId', String(this.child.pid), '-Prefix', join(work, 'window'), ...extra],
      { encoding: 'utf8', timeout: 30000 }).stdout.trim().split(/\r?\n/).filter((l) => l.endsWith('.png'));
    run(['-Width', String(w), '-Height', String(h)]);
    await sleep(900);
    const [file] = run(['-Trim']);
    return { file, src: `data:image/png;base64,${readFileSync(file).toString('base64')}` };
  }
}

// ---------------------------------------------------------------------------------------
// The made-up websites

const SITES = {
  tidewater: { host: 'tidewater.example', title: 'Tidewater Docs', letter: 'T', icon: '#2a8a8a', top: '#123a40', body: '#0f3136', nav: ['Guide', 'API', 'Blog'] },
  atlas: { host: 'atlasjournal.example', title: 'Atlas Journal', letter: 'A', icon: '#5b67c9', top: '#1f2752', body: '#191f45', nav: ['Essays', 'Archive', 'About'] },
  field: { host: 'fieldnotes.example', title: 'Field Notes', letter: 'F', icon: '#3d6b4f', top: '#f2ece1', body: '#faf7f1', nav: ['Posts', 'Tags', 'RSS'] },
  harbour: { host: 'harbour.example', title: 'Harbour Almanac', letter: 'H', icon: '#8a5a7a', top: '#33263a', body: '#2b2032', nav: ['Tides', 'Charts', 'Log'] },
};
const mail = (who, address, count) => ({ host: 'lanternmail.example', title: 'Lantern Mail', letter: 'L', icon: '#b98a2f',
  top: '#22262e', body: '#1b1e25', nav: [], who, address, count });

const favicon = (letter, colour) => 'data:image/svg+xml,' + encodeURIComponent(`<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32"><rect width="32" height="32" rx="7" fill="${colour}"/><text x="16" y="23" font-family="Noto Sans, Segoe UI, sans-serif" font-weight="700" font-size="19" fill="#fff" text-anchor="middle">${letter}</text></svg>`);

function sitePage(s) {
  const text = ['#f2ece1'].includes(s.top) ? '#161616' : '#f2f2f2';
  const bar = (w, o = 0.16, h = 11) => `<i style="width:${w}%;height:${h}px;opacity:${o}"></i>`;
  const inside = s.who
    ? `<h1>${s.who}</h1><p>Signed in as ${s.address}</p>${s.count.map(([a, b]) => `<div class="m"><b></b><div>${bar(a, 0.5)}${bar(b)}</div></div>`).join('')}`
    : `${bar(58, 0.75, 22)}<u></u>${[92, 86, 95, 70].map((w) => bar(w)).join('')}<u></u>${[88, 93, 64, 90, 82, 95, 71].map((w) => bar(w)).join('')}<u></u>${[94, 87, 92, 60, 89, 95, 78, 91].map((w) => bar(w)).join('')}`;
  return `<!doctype html><html lang="en"><meta charset="utf-8"><title>${s.title}</title><meta name="theme-color" content="${s.top}">
<link rel="icon" href="${favicon(s.letter, s.icon)}"><style>
html { color-scheme:${text === '#161616' ? 'light' : 'dark'}; overflow:hidden }
body { margin:0; background:${s.body}; color:${text}; font:15px/1.5 "Noto Sans", "Segoe UI", sans-serif }
header { display:flex; align-items:center; gap:26px; height:58px; padding:0 28px; background:${s.top}; font-weight:600; font-size:18px }
header span { font-size:15px; font-weight:500; opacity:.75 } header span:first-of-type { margin-left:auto }
main { padding:28px } i { display:block; margin:0 0 14px; border-radius:6px; background:currentColor } u { display:block; height:10px }
h1 { margin:0; font-size:27px } p { margin:2px 0 22px; opacity:.7 }
.m { display:flex; gap:16px; align-items:center; padding:14px 0 2px; border-top:1px solid #ffffff14 } .m > b { width:30px; height:30px; border-radius:50%; background:#ffffff26; flex:none } .m > div { flex:1 }
</style><header>${s.title}${s.nav.map((n) => `<span>${n}</span>`).join('')}</header><main>${inside}</main>`;
}

// Files to download: a small server that sends some of them slowly, so a picture can show them
// on their way.
const FILES = {
  'nocturne-in-blue.tif': [18.4e6, 0], 'tide-tables-1881.pdf': [6.2e6, 0],
  'harbour-recordings.zip': [412e6, 9e6], 'charts-of-the-clyde.zip': [148e6, 4e6],
};
function fileServer() {
  const server = createServer((req, res) => {
    const file = FILES[decodeURIComponent(req.url.slice(1))];
    if (!file) return res.writeHead(404).end();
    const [size, speed] = file;
    const range = /bytes=(\d+)-(\d*)/.exec(req.headers.range || '');
    const from = range ? Number(range[1]) : 0, to = range && range[2] ? Number(range[2]) : size - 1;
    res.writeHead(range ? 206 : 200, { 'content-length': to - from + 1, 'accept-ranges': 'bytes', etag: '"1"',
      'content-type': 'application/octet-stream', ...(range ? { 'content-range': `bytes ${from}-${to}/${size}` } : {}) });
    if (req.method === 'HEAD') return res.end();
    let left = to - from + 1;
    const step = speed ? Math.round(speed / 40) : 1 << 20;
    const push = () => {
      if (res.destroyed) return;
      const n = Math.min(left, step);
      left -= n;
      res.write(Buffer.alloc(n));
      if (!left) res.end();
      else if (speed) setTimeout(push, 100);
      else setImmediate(push);
    };
    push();
  });
  return new Promise((r) => server.listen(0, '127.0.0.1', () => r(server)));
}

// ---------------------------------------------------------------------------------------
// Laying a picture out

const privacy = JSON.parse(readFileSync(join(ROOT, 'browser/privacy.json'), 'utf8'));
// One line per thing Deck turns off: its name in Chromium and the first sentence of why.
const turnedOff = [
  ...privacy.features_off.map((e) => [e.feature, e.why]),
  ...privacy.stubs.map((e) => [e.at.split('(')[0].trim().split(/\s+/).pop(), e.why]),
  ...privacy.switches.map((e) => ['--' + e.switch, e.why]),
  ...privacy.profile_prefs.map((e) => [e.pref, e.why]),
].map(([name, why]) => [name, why.split(/(?<=\.)\s/)[0]]);

const CSS = `
:root { --surface:#070707; --line:#171717; --text-2:#9a9a9a; --text-3:#6c6c6c }
* { box-sizing:border-box }
html, body { margin:0; background:transparent }
.art { position:relative; width:${W}px; height:${H}px; border-radius:16px; overflow:hidden; background:#111; font:13px/1.45 Inter, "Noto Sans", system-ui, sans-serif }
.art > .paint { position:absolute; inset:0; width:100%; height:100%; object-fit:cover }
.art > .wash { position:absolute; inset:0; background:radial-gradient(70% 80% at 50% 55%, rgb(0 0 0/.35), rgb(0 0 0/.05) 70%), linear-gradient(rgb(0 0 0/.1), rgb(0 0 0/.25)) }
.panel { position:absolute; background:var(--surface); border-radius:14px; overflow:hidden; box-shadow:0 30px 80px rgb(0 0 0/.55), 0 0 0 1px rgb(255 255 255/.07) }
.panel img { display:block; margin:0 auto }
.win { position:absolute; border-radius:12px; overflow:hidden; box-shadow:0 30px 70px rgb(0 0 0/.55), 0 0 0 1px rgb(255 255 255/.1) }
/* The 1 px less all round is the hairline Windows draws at a window's edge. */
.win img { display:block; width:calc(100% + 2px); margin:-1px }
.ledger { font:12.5px/1 "JetBrains Mono", "Cascadia Mono", Consolas, monospace }
.ledger .l { display:grid; grid-template-columns:14px 270px 1fr; gap:12px; align-items:center; padding:11px 14px; border-top:1px solid var(--line) }
.ledger .l:first-child { border-top:0 }
.ledger .x { color:var(--text-3) }
.ledger .f { color:var(--text-2); text-decoration:line-through; text-decoration-color:var(--text-3); white-space:nowrap; overflow:hidden; text-overflow:ellipsis }
.ledger .w { color:var(--text-3); font:12.5px Inter, "Noto Sans", system-ui, sans-serif; white-space:nowrap; overflow:hidden; text-overflow:ellipsis }
`;
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
const art = (painting, position, inner) =>
  `<div class="art"><img class="paint" src="${WALL(painting)}" style="object-position:${position}"><div class="wash"></div>${inner}</div>`;
// Parts of a page, one under another, in a panel in the middle (or at left/top).
function panel(parts, { pad = 14, gap = 12, scale = 1, left, top, colour } = {}) {
  const w = Math.max(...parts.map((p) => p.w)) * scale + 2 * pad;
  const h = parts.reduce((sum, p) => sum + p.h * scale, 0) + gap * (parts.length - 1) + 2 * pad;
  return `<div class="panel" style="left:${left ?? (W - w) / 2}px; top:${top ?? (H - h) / 2}px; width:${w}px; height:${h}px; padding:${pad}px${colour ? `; background:${colour}` : ''}">
    ${parts.map((p, i) => `<img src="${p.src}" style="width:${p.w * scale}px; height:${p.h * scale}px${i ? `; margin-top:${gap}px` : ''}">`).join('')}</div>`;
}
const win = (shot, left, top, width) => `<div class="win" style="left:${left}px; top:${top}px; width:${width}px"><img src="${shot.src}"></div>`;

// ---------------------------------------------------------------------------------------
// The pictures

const OWN = [['Group chats', ['web.telegram.org', 'groups.google.com']], ['Rabbit holes', ['en.wikipedia.org', 'tvtropes.org']]];
const NOTES = [
  '# Reading room\n\n- [x] Return the atlas\n- [ ] Ask about the harbour plans',
  '# Bread\n\nFold twice, rest an hour.',
  `# Night paintings

Things to look for, from *Shipping on the Clyde* on.

- [x] Gaslight on **wet** stone
- [x] One lit window
- [ ] Somebody walking home

> The street is the subject.

1. Grimshaw
2. Whistler
3. Sloan`,
];

const PICTURES = {
  containers: {
    alt: 'Two Deck windows over The Boulevard Montmartre at Night, both on the same mail site: one signed in as June in the Personal container, one as the studio in the Work container, each container named beside the address',
    async draw() {
      const spaces = await b.open('chrome://deck/spaces#containers');
      for (const [name, colour, keeps] of [['Personal', 0, 'keep'], ['Work', 3, 'keep']]) await b.say(spaces, 'containerNew', name, colour, keeps);
      const ids = await until('the containers', () => b.evaluate(spaces, `new Promise((r) => { const old = window.mastSpaces;
        window.mastSpaces = (s) => { window.mastSpaces = old; old(s); r(s.containers.length === 2 && s.containers.map((c) => c.id)); }; chrome.send('spacesGet'); })`));
      const tab = async (i, site) => b.site(site, await b.opened(() => b.say(spaces, 'containerOpen', ids[i])));
      const home = await tab(0, mail('June', 'june@lantern.example', [[34, 72], [48, 60], [28, 80], [41, 66], [36, 58]]));
      const studio = await tab(1, mail('The studio', 'studio@lantern.example', [[52, 64], [30, 77], [44, 70], [38, 52], [47, 74]]));
      await b.only(home, studio);
      await b.front(home);
      const one = await b.window(1420, 800);
      await b.front(studio);
      const two = await b.window(1420, 800);
      return art('montmartre', 'center 60%', win(one, 32, 30, 610) + win(two, 196, 122, 610));
    },
  },
  'tab-bar': {
    alt: 'Three Deck windows over Nocturne: Blue and Silver, Chelsea, each with its tab row in the colour of the website it shows: deep teal, indigo, and cream with dark text',
    async draw() {
      const shots = [];
      const tab = await b.site(SITES.tidewater);
      const other = await b.site(SITES.harbour);
      await b.only(tab, other);
      for (const site of [SITES.tidewater, SITES.atlas, SITES.field]) {
        await b.site(site, tab);
        await b.front(tab);
        shots.push(await b.window(1170, 660));
      }
      return art('chelsea', 'center 45%', win(shots[0], 32, 26, 560) + win(shots[1], 138, 104, 560) + win(shots[2], 244, 182, 560));
    },
  },
  tiles: {
    alt: 'One Deck window over Starry Night Over the Rhône with four pages side by side in a grid, each with its name and an Untile button',
    async draw() {
      const tabs = [];
      for (const site of [SITES.tidewater, SITES.atlas, SITES.harbour, SITES.field]) tabs.push(await b.site(site));
      const spaces = await b.open('chrome://deck/spaces');
      await b.say(spaces, 'tile', 'grid', [SITES.tidewater, SITES.atlas, SITES.harbour, SITES.field].map((s) => `https://${s.host}/`));
      await sleep(1200);
      await b.only(...tabs);
      await b.front(tabs[0]);
      const shot = await b.window(1500, 800);
      return art('rhone', 'center 45%', win(shot, 64, 31, 710));
    },
  },
  palette: {
    alt: 'Deck\'s command palette over The Night Café: a search box with lists of open tabs, commands, closed tabs, bookmarks and history under it',
    async draw() {
      for (const site of [SITES.field, SITES.tidewater, SITES.atlas]) await b.site(site);
      const start = await b.open('chrome://newtab');
      await b.front(start);
      await b.evaluate(start, `document.getElementById('find').click(); 0`);
      const box = (await until('the palette', async () => (await b.pages()).find((t) => /\/palette/.test(t.url)))).targetId;
      await sleep(600);
      await b.evaluate(box, `(() => { const i = document.querySelector('input'); i.value = 'no'; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
      await sleep(500);
      const part = await b.part(box, 640, ['.top', '.foot'], { height: 344, front: false });
      await b.evaluate(box, `chrome.send('paletteClose'); 0`).catch(() => {});
      return art('night-cafe', 'center 40%', panel([part], { pad: 0 }));
    },
  },
  downloads: {
    alt: 'Deck\'s downloads over Port of London, Night: two files on their way, with their speed and the time left, and two finished',
    async draw() {
      const page = await b.open('chrome://deck/downloads');
      for (const name of Object.keys(FILES)) {
        await b.say(page, 'downloadNew', `http://archive.localhost/${name}`);
        await sleep(700);
      }
      await sleep(6000);
      const part = await b.part(page, 820, ['.box:has(#list)']);
      return art('port-of-london', 'center 55%', panel([part], { scale: 0.9 }));
    },
  },
  notes: {
    alt: 'A note in Deck over McSorley\'s Bar: written in Markdown on the left, shown as it reads on the right',
    async draw() {
      const page = await b.open('chrome://deck/notes');
      for (const text of NOTES) {
        await b.say(page, 'notesNew');
        await sleep(500);
        await b.evaluate(page, `(() => { const w = document.getElementById('write'); w.value = ${JSON.stringify(text)}; w.dispatchEvent(new Event('input', { bubbles: true })); w.blur(); })()`);
        await sleep(1100);
      }
      const part = await b.part(page, 1060, ['#ed'], { style: '.panes { flex: none !important; height: 330px !important } #ed { height: auto !important; min-height: 0 !important }' });
      return art('mcsorleys', 'center 40%', panel([part], { scale: 0.9 }));
    },
  },
  memory: {
    alt: 'Deck\'s memory settings over A Bar at the Folies-Bergère: put a tab to sleep after 30 minutes, keep at most so many tabs awake, load a tab only when it is opened',
    async draw() {
      const page = await b.open('chrome://deck/spaces#memory');
      const part = await b.part(page, 700, ['#memory .box:nth-of-type(1)']);
      return art('folies-bergere', 'center 14%', panel([part], { top: 128 }));
    },
  },
  paintings: {
    alt: 'Deck\'s Customize over Shipping on the Clyde: the fifteen built-in paintings, and how often they take turns: never, daily, every 2 days or weekly',
    async draw() {
      const page = await b.open('chrome://newtab');
      await b.evaluate(page, `document.getElementById('customize').click(); 0`);
      const part = await b.part(page, 1000, ['#czPresets', '#czCredit', '#czRotate']);
      const colour = await b.evaluate(page, `getComputedStyle(document.getElementById('czDialog')).backgroundColor`);
      return art('clyde', 'center 40%', panel([part], { pad: 22, colour }));
    },
  },
  workspaces: {
    alt: 'Deck\'s workspaces over The Lone Tenement: Research, Writing, Home and Errands with how many tabs each holds, and the keys that switch between them',
    async draw() {
      let page = await b.open('chrome://deck/spaces#workspaces');
      const state = () => b.evaluate(page, `new Promise((r) => { const old = window.mastSpaces; window.mastSpaces = (s) => { window.mastSpaces = old; old(s); r(s); }; chrome.send('spacesGet'); })`);
      const names = [['Research', '\u{1F52D}'], ['Writing', '\u{270F}\u{FE0F}'], ['Home', '\u{1F33F}'], ['Errands', '\u{1F9FE}']];
      for (const [i, [name]] of names.entries()) {
        await b.say(page, 'workspaceNew', name);
        await sleep(500);
        for (let n = [3, 2, 1, 0][i]; n > 0; n--) await b.open('chrome://newtab');
      }
      const all = (await state()).workspaces;
      for (const [i, w] of all.entries()) await b.say(page, 'workspaceEdit', w.id, w.name, names[i][1], [0, 3, 2, 5][i]);
      await b.say(page, 'workspaceSwitch', all[0].id);
      await sleep(700);
      const part = await b.part(page, 700, ['#workspaces .box']);
      return art('lone-tenement', 'center 45%', panel([part]));
    },
  },
  privacy: {
    alt: 'Google services Deck turns off, each struck through with its reason, over The Ninth Wave',
    async draw() {
      return art('ninth-wave', 'right 30%', `<div class="panel" style="left:69px; top:56px; width:700px; padding:6px 4px"><div class="ledger">${
        turnedOff.filter(([name, why], i, all) => name.length <= 30 && why.length <= 58 && all.findIndex((o) => o[1] === why) === i).slice(0, 7)
          .map(([name, why]) => `<div class="l"><span class="x">\u00d7</span><span class="f">${esc(name)}</span><span class="w">${esc(why)}</span></div>`).join('')}</div></div>`);
    },
  },
  categories: {
    alt: 'Deck\'s categories over The City from Greenwich Village: social media, video, news and the rest, ticked or not, two lists of your own, and a new one being named',
    async draw() {
      const page = await b.open('chrome://deck');
      for (const [name, sites] of OWN) {
        await b.say(page, 'createCategory', name);
        await sleep(400);
        for (const site of sites) {
          await b.evaluate(page, `(() => { const i = document.querySelector('.addsite input'); i.value = ${JSON.stringify(site)}; i.dispatchEvent(new Event('input', { bubbles: true })); document.querySelector('.addsite button').click(); })()`);
          await sleep(300);
        }
        await b.evaluate(page, `document.querySelector('.sv .back').click(); 0`);
        await sleep(300);
      }
      for (const off of ['shopping', 'sports', 'dating']) await b.evaluate(page, `document.querySelector('.tg[data-cat="${off}"]').click(); 0`);
      await b.evaluate(page, `document.querySelector('.newcat, [data-act="newcat"]').click(); 0`);
      await sleep(300);
      await b.evaluate(page, `(() => { const i = document.querySelector('.bl-body input[data-newcat], .newcat input, input[data-k="newcat"]') || document.activeElement; i.value = 'Side projects'; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
      const part = await b.part(page, 700, ['.bl-body > .box']);
      return art('greenwich-village', 'center 50%', panel([part], { scale: 0.92 }));
    },
  },
  youtube: {
    alt: 'Deck\'s YouTube choices over At the Moulin Rouge: Allow all, Block Shorts (picked), Allow music only, Block all, and "Shorts blocked until" with the time',
    async draw() {
      const page = await b.open('chrome://deck');
      await b.evaluate(page, `document.querySelector('[data-yt="shorts"]').click(); 0`);
      await sleep(400);
      await b.say(page, 'block', ['shorts:youtube.com'], '4h');
      await sleep(900);
      const again = await b.open('chrome://deck');
      const part = await b.part(again, 740, ['.yt']);
      return art('moulin-rouge', 'center 45%', panel([part]));
    },
  },
  block: {
    alt: 'Deck\'s blocks over Reflections on the Thames, Westminster: lengths from 1 hour to Forever, the Block button, and a running block with the time left',
    async draw() {
      // The lengths and the Block button first, then the same place once the block runs.
      const list = await b.open('chrome://deck');
      await b.evaluate(list, `document.querySelector('[data-dur="4h"]').click(); 0`);
      const free = await b.part(list, 700, ['.bl-app .action .row']);
      await b.say(list, 'blockDistractions', '4h');
      await sleep(900);
      const page = await b.open('chrome://newtab');
      const part = await b.part(page, 1000, ['#widgets .run'], { style: '#wall, #art { display: none !important } html, body { background: #070707 !important }' });
      return art('thames', 'center 55%', panel([free, part], { pad: 20, gap: 22 }));
    },
  },
};

// The new tab page, whole: a few tabs, the saved sites and a block that runs, in a window of
// 1920 x 1080 physical px. `flags` sets the scale: the screen's own, or 1. (No other: with a
// forced scale the browser is told a wrong screen size, and the painting is sized to that.)
const OPEN = [['https://en.wikipedia.org/wiki/Ulysses_pact', 'Wikipedia'], ['https://developer.mozilla.org/en-US/', 'MDN'],
  ['https://www.gutenberg.org/', 'Project Gutenberg'], ['https://svelte.dev/', 'Svelte']];
async function newTab(name, flags) {
  const d = new Demo({ exe: EXE, profile: join(work, name), port: PORT + 1, logPrefix: join(work, name) });
  try {
    await d.start(flags);
    const [welcome] = await d.pages();
    const tabs = [];
    for (const [url] of OPEN) tabs.push((await d.send('Target.createTarget', { url })).targetId);
    // Their names and icons are what is needed, not all of each page.
    for (const t of tabs) {
      await d.front(t);
      await until('an open site', async () => (await d.evaluate(t, 'document.readyState')) === 'complete', 12000).catch(() => {});
    }
    await sleep(1500);
    await d.closeTab(welcome.targetId);
    const page = await d.open('chrome://newtab');
    for (const [url, title] of OPEN) await d.say(page, 'desktopAdd', url, title);
    await d.say(page, 'blockDistractions', '4h');
    await d.front(page);
    await sleep(2500);
    await d.window(1920, 1080);
    const { file } = await d.window(1920, 1080);
    // Through a page of its own, as a JPEG and without the hairline round the window.
    const html = join(work, `${name}.html`);
    writeFileSync(html, `<!doctype html><style>body{margin:0;overflow:hidden}img{display:block;width:1924px;height:1084px;margin:-2px}</style><img src="${pathToFileURL(file).href}">`);
    const canvas = await d.open(pathToFileURL(html).href);
    const session = await d.session(canvas);
    await d.send('Emulation.setDeviceMetricsOverride', { width: 1920, height: 1080, deviceScaleFactor: 1, mobile: false }, session);
    await sleep(500);
    const { data } = await d.send('Page.captureScreenshot', { format: 'jpeg', quality: 90 }, session);
    saved(`${name}.jpg`, Buffer.from(data, 'base64'));
  } finally {
    await d.close().catch(() => {});
  }
}

// ---------------------------------------------------------------------------------------
// Taking them

const wanted = process.argv.slice(2).filter((a, i, all) => !a.startsWith('--') && !(all[i - 1] || '').startsWith('--'));
const names = Object.keys(PICTURES).filter((n) => !wanted.length || wanted.includes(n));
const whole = !wanted.length || wanted.includes('newtab');
const work = mkdtempSync(join(tmpdir(), 'deck-readme-'));
if (!existsSync(EXE)) throw new Error(`No browser at ${EXE}: give --exe`);
mkdirSync(OUT, { recursive: true });
const saved = (name, bytes) => {
  writeFileSync(join(OUT, name), bytes);
  console.log(`.github/readme/${name}  ${Math.round(bytes.length / 1024)} KB`);
};
const files = await fileServer();
const b = new Demo({ exe: EXE, profile: join(work, 'profile'), port: PORT, logPrefix: join(work, 'deck') });
try {
  if (whole) for (const [name, flags] of [['newtab', []], ['newtab-1080p', ['--force-device-scale-factor=1']]]) await newTab(name, flags);
  if (names.length) await b.start(['--force-device-scale-factor=1.5', '--window-size=1280,720',
    `--host-resolver-rules=MAP archive.localhost:80 127.0.0.1:${files.address().port}`]);
  for (const name of names) {
    const page = join(work, `${name}.html`);
    writeFileSync(page, `<!doctype html><meta charset="utf-8"><style>${CSS}</style>${await PICTURES[name].draw()}`);
    const canvas = await b.open('about:blank');
    const session = await b.session(canvas);
    await b.navigate(canvas, pathToFileURL(page).href);
    await b.send('Emulation.setDeviceMetricsOverride', { width: W, height: H, deviceScaleFactor: 2, mobile: false }, session);
    await b.send('Emulation.setDefaultBackgroundColorOverride', { color: { r: 0, g: 0, b: 0, a: 0 } }, session);
    await b.evaluate(canvas, `Promise.all([...document.images].map((i) => i.decode())).then(() => new Promise((r) => setTimeout(r, 200)))`);
    const { data } = await b.send('Page.captureScreenshot', { format: 'webp', quality: 90 }, session);
    saved(`${name}.webp`, Buffer.from(data, 'base64'));
    for (const t of await b.pages()) if (t.targetId !== canvas) await b.closeTab(t.targetId);
  }
} finally {
  if (b.child) await b.close().catch(() => {});
  files.close();
  files.closeAllConnections();
  if (!arg('keep')) rmSync(work, { recursive: true, force: true, maxRetries: 5 });
}
