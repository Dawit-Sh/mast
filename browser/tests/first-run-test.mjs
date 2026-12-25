#!/usr/bin/env node
// First-run test for Mast's containers, workspaces, tiles and tab sleeping on Windows.
//
// Starts the built browser on a fresh test profile, drives it over its debugging port and
// checks what START-HERE.md calls "done" as far as a script can see it:
//   containers  one site signed in as two people in two tabs at once; notes and cache apart;
//               links, window.open and pop-ups stay in the container; a blocked site is
//               blocked in every container; all of it back after a restart; deleting a
//               container removes it
//   workspaces  create, rename, reorder, switch (the other window goes off screen),
//               delete with undo; back after a restart
//   tiles       four tabs on screen at once as a grid, as columns, three as rows; going to
//               a tab outside hides them and coming back shows them; a closed tile leaves
//               the rest tiled; untile; the strip on each tile and its "Untile" button
//               (pressed the way a screen reader presses it); the switch for dragging
//               tabs to tile and to stack; tiles back after a restart
//   sleeping    the 30 minute default; "sleep the other tabs" puts background tabs to sleep
//               and leaves a tile on screen awake; a sleeping container tab wakes in its
//               container
// Not covered (needs eyes and hands): the toolbar button and the menus, dragging (a tab
// onto the page to tile it, a tab onto a tab to stack them: both follow the real mouse),
// the shortcuts, stacks, split view, clicking from tile to tile and dragging the gaps,
// the window frame. Those stay on the checklist.
//
//   node first-run-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9333]
//                           [--out <folder for the report>] [--keep-open]
//
// Needs nothing but Node 22+ and Python (for the test site next to this file). Free, local.

import { spawn, spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const arg = (name, fallback) => {
  const i = process.argv.indexOf('--' + name);
  return i > 0 && process.argv[i + 1] ? process.argv[i + 1] : fallback;
};
const two = (n) => String(n).padStart(2, '0');
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;

const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\first-run-${STAMP}`);
const PORT = Number(arg('port', '9333'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const KEEP_OPEN = process.argv.includes('--keep-open');
const SITE = 'http://localhost:8431/';
const BLOCKED = 'http://blocked.localhost:8431/';
const SPACES = 'chrome://deck/spaces';

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let launches = 0;
const results = [];
const notes = [];
let section = '';
const check = (name, ok, detail = '') => {
  results.push({ section, name, ok: !!ok, detail: String(detail) });
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${section}: ${name}${detail ? '  (' + detail + ')' : ''}`);
};
const note = (text) => {
  notes.push(`${section}: ${text}`);
  console.log(`note  ${section}: ${text}`);
};
async function until(what, fn, timeout = 20000, step = 250) {
  const end = Date.now() + timeout;
  let last;
  for (;;) {
    try {
      last = await fn();
      if (last) return last;
    } catch (e) {
      last = e;
    }
    if (Date.now() > end) {
      throw new Error(`waited ${timeout / 1000} s for ${what}` +
          (last instanceof Error ? `: ${last.message}` : ''));
    }
    await sleep(step);
  }
}

class Browser {
  async launch(extra = []) {
    const args = [
      `--user-data-dir=${PROFILE}`, `--remote-debugging-port=${PORT}`, '--no-first-run',
      '--no-default-browser-check',
      // The test's window needn't be on top: without these a window that sits behind another
      // app counts as hidden, and every "is this page on screen" check would fail.
      '--disable-features=CalculateNativeWinOcclusion', '--disable-backgrounding-occluded-windows',
      // The browser's own log, one file per start: a crash says why in its last lines.
      '--enable-logging', `--log-file=${path.join(OUT, `${STAMP}-browser-${++launches}.log`)}`,
      ...extra,
    ];
    this.exited = false;
    this.child = spawn(EXE, args, { stdio: 'ignore' });
    this.child.on('exit', (code) => {
      this.exited = true;
      this.exitCode = code;
      // Nothing will answer any more: fail what is waiting now, not after its timeout.
      for (const [id, waiting] of this.pending || []) {
        clearTimeout(waiting.timer);
        waiting.reject(new Error(`the browser is gone (exit code ${code}): ${waiting.method} got no answer`));
        this.pending.delete(id);
      }
    });
    const version = await until('the debugging port', async () => {
      const r = await fetch(`http://127.0.0.1:${PORT}/json/version`);
      return r.ok ? r.json() : null;
    }, 90000, 500);
    this.version = version;
    this.sessions = new Map();
    this.pending = new Map();
    this.nextId = 0;
    this.ws = new WebSocket(version.webSocketDebuggerUrl);
    await new Promise((resolve, reject) => {
      this.ws.addEventListener('open', resolve, { once: true });
      this.ws.addEventListener('error', () => reject(new Error('no connection to the browser')), { once: true });
    });
    this.ws.addEventListener('message', (event) => {
      const message = JSON.parse(event.data);
      const waiting = this.pending.get(message.id);
      if (!waiting) return;
      this.pending.delete(message.id);
      clearTimeout(waiting.timer);
      if (message.error) waiting.reject(new Error(`${waiting.method}: ${message.error.message}`));
      else waiting.resolve(message.result);
    });
  }

  send(method, params = {}, sessionId, timeout = 30000) {
    const id = ++this.nextId;
    if (this.exited) {
      return Promise.reject(new Error(`the browser is gone (exit code ${this.exitCode}): ${method} not sent`));
    }
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`${method}: no answer in ${timeout / 1000} s`));
      }, timeout);
      this.pending.set(id, { resolve, reject, timer, method });
      this.ws.send(JSON.stringify(sessionId ? { id, method, params, sessionId } : { id, method, params }));
    });
  }

  async pages() {
    const { targetInfos } = await this.send('Target.getTargets');
    return targetInfos.filter((t) => t.type === 'page');
  }

  async session(targetId) {
    if (!this.sessions.has(targetId)) {
      const { sessionId } = await this.send('Target.attachToTarget', { targetId, flatten: true });
      this.sessions.set(targetId, sessionId);
    }
    return this.sessions.get(targetId);
  }

  async evaluate(targetId, expression, { gesture = false, timeout = 20000 } = {}) {
    const sessionId = await this.session(targetId);
    const r = await this.send('Runtime.evaluate',
        { expression, awaitPromise: true, returnByValue: true, userGesture: gesture }, sessionId, timeout);
    if (r.exceptionDetails) {
      const d = r.exceptionDetails;
      throw new Error((d.exception && d.exception.description) || d.text || 'script error');
    }
    return r.result.value;
  }

  loaded(targetId, timeout = 45000) {
    return until('the page to load',
        async () => (await this.evaluate(targetId, 'document.readyState')) === 'complete', timeout);
  }

  // '' when the page loaded, else the browser's error text (net::ERR_...).
  async navigate(targetId, url) {
    const sessionId = await this.session(targetId);
    const r = await this.send('Page.navigate', { url }, sessionId, 45000);
    if (r.errorText) return r.errorText;
    await this.loaded(targetId);
    return '';
  }

  async reload(targetId) {
    const sessionId = await this.session(targetId);
    await this.send('Page.reload', {}, sessionId);
    await sleep(400);
    await this.loaded(targetId);
  }

  async open(url) {
    const { targetId } = await this.send('Target.createTarget', { url });
    if (!url.startsWith('about:')) await this.loaded(targetId);
    return targetId;
  }

  // The page that `action` opens.
  async opened(action, what = 'a new tab') {
    const before = new Set((await this.pages()).map((t) => t.targetId));
    await action();
    const fresh = await until(what, async () =>
        (await this.pages()).find((t) => !before.has(t.targetId)), 20000);
    return fresh.targetId;
  }

  async windowOf(targetId) {
    return (await this.send('Browser.getWindowForTarget', { targetId })).windowId;
  }

  async close() {
    if (this.exited) return;
    try { await this.send('Browser.close', {}, undefined, 5000); } catch { /* it is going away */ }
    try {
      await until('the browser to quit', () => this.exited, 40000);
    } catch (e) {
      this.child.kill();
      throw e;
    }
    await sleep(1500);
  }
}

// Sends one message from the spaces page and resolves with the state it answers with.
const spacesCall = (message, args) => `new Promise((resolve, reject) => {
  const old = window.mastSpaces;
  const timer = setTimeout(() => {
    window.mastSpaces = old;
    reject(new Error('the spaces page got no answer to ${message}'));
  }, 12000);
  window.mastSpaces = (state) => {
    clearTimeout(timer);
    window.mastSpaces = old;
    try { old(state); } catch (e) {}
    resolve(state);
  };
  chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)});
})`;
// A message of the spaces page that is answered by `answer(id, ...)` for container `id`.
const spacesAnswer = (message, args, answer) => `new Promise((resolve, reject) => {
  const old = window[${JSON.stringify(answer)}];
  const timer = setTimeout(() => {
    window[${JSON.stringify(answer)}] = old;
    reject(new Error('the spaces page got no answer to ${message}'));
  }, 15000);
  window[${JSON.stringify(answer)}] = (...got) => {
    try { old(...got); } catch (e) {}
    if (got[0] !== ${JSON.stringify(args[0])}) return;
    clearTimeout(timer);
    window[${JSON.stringify(answer)}] = old;
    resolve(got.slice(1));
  };
  chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)});
})`;
const WHO = `(document.querySelector('.who') || {}).textContent || null`;
const text = (id) => `document.getElementById('${id}').textContent`;
const login = (name) => `fetch('/login', { method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: 'name=' + encodeURIComponent(${JSON.stringify(name)}) }).then((r) => r.status)`;

function shot(browser, label) {
  const script = path.join(HERE, 'capture-window.ps1');
  if (!existsSync(script) || !browser.child) return 0;
  const prefix = path.join(OUT, `${STAMP}-${label}`);
  const r = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', script,
    '-ProcessId', String(browser.child.pid), '-Prefix', prefix], { encoding: 'utf8', timeout: 30000 });
  const made = (r.stdout || '').trim().split(/\r?\n/).filter((l) => l.endsWith('.png'));
  if (made.length) note(`picture: ${made.map((p) => path.basename(p)).join(', ')}`);
  return made.length;  // one picture per window on screen
}

// The browser's own buttons with the words `name` (in its bars and strips, not in its
// pages), found the way a screen reader finds them: how many there are, and with `press` the
// one at that place, counted from 0, is pressed. No mouse, and nothing comes to the front.
// `expect` is how many there should be: none is settled with one look.
function buttons(browser, name, { press = -1, expect = 1 } = {}) {
  const script = path.join(HERE, 'press-button.ps1');
  if (!existsSync(script) || !browser.child) return { count: -1, pressed: false };
  const run = (...more) => spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
    script, '-ProcessId', String(browser.child.pid), '-Name', name, ...more],
  { encoding: 'utf8', timeout: 90000 });
  const counted = run('-Count', '-Tries', expect ? '6' : '1');
  const count = Number.parseInt((counted.stdout || '').trim().split(/\r?\n/).pop(), 10);
  const result = { count: Number.isNaN(count) ? -1 : count, pressed: false };
  if (result.count < 0) result.error = (counted.stderr || counted.error?.message || '').slice(0, 200);
  if (press >= 0 && press < result.count) {
    result.pressed = (run('-Index', String(press), '-Tries', '2').stdout || '').includes('pressed');
  }
  return result;
}

async function part(name, fn) {
  section = name;
  try {
    await fn();
  } catch (e) {
    check('ran to the end', false, e.message);
  }
}

async function main() {
  if (!existsSync(EXE)) {
    console.error(`No browser at ${EXE} yet (the build has to finish first).`);
    return 2;
  }
  mkdirSync(OUT, { recursive: true });
  mkdirSync(PROFILE, { recursive: true });

  // The test site.
  let site = null;
  const siteUp = async () => { try { return (await fetch(SITE)).ok; } catch { return false; } };
  if (!(await siteUp())) {
    site = spawn('python', [path.join(HERE, 'container-test-server.py')], { stdio: 'ignore' });
    await until('the test site', siteUp, 15000);
  }

  const b = new Browser();
  const s = {};  // what later parts need from earlier ones
  const spaces = (message, args = []) => b.evaluate(s.spacesTab, spacesCall(message, args));

  await part('Start', async () => {
    await b.launch();
    check('the browser starts and answers', true, `${b.version.Browser}`);
    note(`user agent: ${b.version['User-Agent']}`);
    const first = await b.pages();
    note(`opens with: ${first.map((t) => t.url).join(', ') || 'no tab'}`);
    s.spacesTab = await b.open(SPACES);
    // The name before: an address written with it still opens the same page.
    {
      const old = await b.open('chrome://mast/spaces');
      const same = await until('the page at the old address', () => b.evaluate(old, `typeof window.mastSpaces === 'function'`), 20000).catch(() => false);
      const title = await b.evaluate(old, 'document.title');
      check('the old address (chrome://mast/spaces) still opens the page', same === true, `title "${title}"`);
      await b.send('Target.closeTarget', { targetId: old });
    }
    await until('the spaces page', () => b.evaluate(s.spacesTab, `typeof window.mastSpaces === 'function'`), 20000);
    const state = await spaces('spacesGet');
    check('the spaces page loads and its backend answers', !!state && Array.isArray(state.workspaces));
    check('eight container colours on offer', state.colors.length === 8, state.colors.map((c) => c.name).join(', '));
    check('starts with no workspace (the first one is made by hand)', state.workspaces.length === 0,
        state.workspaces.map((w) => w.name).join(', '));
    note(`workspace keys: ${state.keys}; stacks fold: ${state.accordion}; split keys: ${state.splitKeys}`);
    shot(b, 'spaces-page');
    // The page opened straight on one of its tabs, the way the menus open it (this showed
    // "This site can't be reached" until 2026-12-24: the "#memory" reached the page's source).
    const direct = (await b.send('Target.createTarget', { url: `${SPACES}#memory` })).targetId;
    const shown = await until('the page opened on a tab', async () => {
      try { return await b.evaluate(direct, `typeof window.mastSpaces === 'function' && !document.getElementById('memory').hidden`); } catch { return false; }
    }, 15000, 500).catch(() => false);
    const directTitle = ((await b.pages()).find((x) => x.targetId === direct) || {}).title;
    check('the spaces page opens straight on a tab named in its address', shown === true, `title: ${directTitle}`);
    await b.send('Target.closeTarget', { targetId: direct });
  });

  // A quick look at one thing on a fresh profile (MAST_PROBE=<name>); not part of the test.
  if (process.env.MAST_PROBE) {
    await part(`Probe ${process.env.MAST_PROBE}`, async () => {
      const address = `${SITE}?probe=1`;
      const tab = await b.open(address);
      const other = await b.open(`${SITE}?probe=2`);
      await b.send('Target.activateTarget', { targetId: s.spacesTab });
      await sleep(800);
      const look = async (label) => {
        const out = [];
        for (const t of [s.spacesTab, tab, other]) {
          try {
            out.push(await b.evaluate(t, `document.visibilityState + ' ' + innerWidth + 'x' + innerHeight + (document.wasDiscarded ? ' (slept)' : '')`));
          } catch (e) { out.push(e.message); }
        }
        const pages = await b.pages();
        note(`${label}: spaces ${out[0]}; site 1 ${out[1]}; site 2 ${out[2]}; ${pages.length} pages: ${pages.map((x) => x.url).join(' | ')}`);
      };
      await look('before');
      if (process.env.MAST_PROBE === 'ws') {
        // Workspaces: does the first one's window leave the screen when a second is made?
        const vis = () => b.evaluate(s.spacesTab, 'document.visibilityState + (document.hasFocus() ? " focused" : "")');
        const win = async (t) => {
          const { windowId, bounds } = await b.send('Browser.getWindowForTarget', { targetId: t });
          return `window ${windowId} ${bounds.windowState} at ${bounds.left},${bounds.top} ${bounds.width}x${bounds.height}`;
        };
        const names = (st) => st.workspaces.map((w) => `${w.name}: ${w.open ? 'open' : 'closed'}, ${w.tabs} tab(s)${w.here ? ', here' : ''}`).join('; ');
        note(`start: spaces ${await vis()}; ${await win(s.spacesTab)}`);
        await spaces('workspaceNew', ['Home']);
        await sleep(800);
        let st = await spaces('spacesGet');
        note(`after Home: ${names(st)}; spaces ${await vis()}`);
        const home = st.workspaces[0];
        const before = new Set((await b.pages()).map((x) => x.targetId));
        await spaces('workspaceNew', ['Research']);
        for (const ms of [300, 1200, 3000]) {
          await sleep(ms);
          note(`+${ms} ms after Research: spaces ${await vis()}; ${await win(s.spacesTab)}`);
        }
        st = await spaces('spacesGet');
        note(`after Research: ${names(st)}`);
        const fresh = (await b.pages()).filter((x) => !before.has(x.targetId));
        for (const f of fresh) note(`new page ${f.url}: ${await win(f.targetId)}`);
        shot(b, 'probe-ws-second');
        await b.evaluate(s.spacesTab, `chrome.send('workspaceSwitch', [${JSON.stringify(home.id)}])`);
        for (const ms of [300, 1200, 3000]) {
          await sleep(ms);
          const others = [];
          for (const f of fresh) { try { others.push(await b.evaluate(f.targetId, 'document.visibilityState')); } catch (e) { others.push(e.message); } }
          note(`+${ms} ms after switching back: spaces ${await vis()}; the second's tab ${others.join(', ')}`);
        }
        st = await spaces('spacesGet');
        note(`after switching back: ${names(st)}`);
        shot(b, 'probe-ws-back');
        return;
      }
      if (process.env.MAST_PROBE === 'memory') {
        // How much memory 25 everyday sites take: loaded, asleep, and put away. Real sites,
        // loaded once (no sign-in, nothing clicked). Nothing is attached to the tabs: a tab
        // being inspected is left awake on purpose.
        const SITES = [
          'https://www.google.com/search?q=weather', 'https://www.youtube.com/', 'https://en.wikipedia.org/wiki/Addis_Ababa',
          'https://github.com/chromium/chromium', 'https://www.reddit.com/', 'https://x.com/', 'https://www.amazon.com/',
          'https://www.bbc.com/news', 'https://www.nytimes.com/', 'https://stackoverflow.com/questions',
          'https://mail.google.com/', 'https://docs.google.com/', 'https://www.twitch.tv/', 'https://www.linkedin.com/',
          'https://www.instagram.com/', 'https://www.netflix.com/', 'https://open.spotify.com/', 'https://edition.cnn.com/',
          'https://www.theguardian.com/international', 'https://medium.com/', 'https://www.imdb.com/', 'https://www.ebay.com/',
          'https://www.booking.com/', 'https://www.figma.com/', 'https://www.notion.com/',
        ];
        const measure = () => {
          const ps = `$main = ${b.child.pid}; ` +
              `$p = @(Get-CimInstance Win32_Process | Where-Object { $_.Name -eq 'chrome.exe' -and ($_.ProcessId -eq $main -or $_.ParentProcessId -eq $main) }); ` +
              `$ids = $p.ProcessId; ` +
              `$m = @(Get-CimInstance Win32_PerfRawData_PerfProc_Process | Where-Object { $ids -contains $_.IDProcess }); ` +
              `$r = @($p | Where-Object { $_.CommandLine -like '*--type=renderer*' }).Count; ` +
              `[pscustomobject]@{ processes = $p.Count; renderers = $r; ` +
              `ram = [math]::Round(($m | Measure-Object WorkingSetPrivate -Sum).Sum / 1MB); ` +
              `commit = [math]::Round(($m | Measure-Object PrivateBytes -Sum).Sum / 1MB) } | ConvertTo-Json -Compress`;
          const out = spawnSync('powershell', ['-NoProfile', '-Command', ps], { encoding: 'utf8' });
          try { return JSON.parse(out.stdout); } catch { return { error: (out.stderr || out.stdout || '').slice(0, 300) }; }
        };
        const rows = [];
        const take = async (label, settle = 12000) => {
          await sleep(settle);
          const m = measure();
          const st = await spaces('spacesGet');
          rows.push({ label, ...m, tabs: st.tabsTotal, asleep: st.tabsAsleep, away: st.away.reduce((n, g) => n + g.tabs.length, 0) });
          note(`${label}: ${JSON.stringify(rows.at(-1))}`);
        };
        for (const t0 of [tab, other]) await b.send('Target.closeTarget', { targetId: t0 });
        await take('Mast open, its own pages only');
        for (const url of SITES) {
          await b.send('Target.createTarget', { url, background: true });
          await sleep(1500);
        }
        await sleep(Number(process.env.MAST_MEMORY_WAIT || 100) * 1000);
        const titled = (await b.pages()).filter((x) => x.url.startsWith('http') && x.title && !x.title.startsWith('http')).length;
        note(`${titled} of ${SITES.length} sites have a title (loaded far enough to name themselves)`);
        await take('25 sites open, all awake');
        await b.send('Target.activateTarget', { targetId: s.spacesTab });
        await spaces('sleepOthers');
        await until('the tabs to sleep', async () => (await spaces('spacesGet')).tabsAsleep >= SITES.length - 2, 40000, 1000).catch(() => null);
        await take('the same 25, asleep (only the page in front awake)');
        await spaces('awayPut');
        await until('the tabs to be put away', async () => (await b.pages()).filter((x) => x.url.startsWith('http')).length === 0, 40000, 1000).catch(() => null);
        await take('the same 25, put away (a list on one page)');
        const totalGiB = spawnSync('powershell', ['-NoProfile', '-Command', '[math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB, 1)'], { encoding: 'utf8' }).stdout.trim();
        writeFileSync(path.join(OUT, `${STAMP}-memory.json`), JSON.stringify({ browser: EXE, computerGiB: Number(totalGiB), sites: SITES, rows }, null, 2));
        note(`this computer has ${totalGiB} GiB; written to ${STAMP}-memory.json`);
        try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
        if (site) site.kill();
        return 0;
      }
      if (process.env.MAST_PROBE === 'look') {
        // Pictures of each tab of the spaces page, full width and in half a window.
        const names = ['workspaces', 'containers', 'stacks', 'memory', 'away'];
        await spaces('containerNew', ['Work', 0, 'keep']);
        await spaces('containerNew', ['Throwaway', 4, 'tabs']);
        await spaces('awayPut');
        await sleep(1500);
        b.sessions.delete(s.spacesTab);
        await b.send('Target.activateTarget', { targetId: s.spacesTab });
        for (const name of names) {
          await b.evaluate(s.spacesTab, `showTab('${name}')`);
          await sleep(600);
          shot(b, `look-${name}`);
        }
        const beside = await b.open(`${SITE}?probe=3`);
        await b.send('Target.activateTarget', { targetId: s.spacesTab });
        await spaces('tile', ['columns', [await b.evaluate(s.spacesTab, 'location.href'), `${SITE}?probe=3`]]);
        await sleep(1500);
        note(`half a window: the page is ${await b.evaluate(s.spacesTab, 'innerWidth')} wide, sideways scroll: ${await b.evaluate(s.spacesTab, 'document.documentElement.scrollWidth > innerWidth')}; beside it ${await b.evaluate(beside, 'document.visibilityState')}`);
        for (const name of names) {
          await b.evaluate(s.spacesTab, `showTab('${name}')`);
          await sleep(600);
          shot(b, `look-half-${name}`);
        }
        try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
        if (site) site.kill();
        return 0;
      }
      if (process.env.MAST_PROBE === 'restore') {
        // Do Mast's own pages come back after a restart?
        const extra = [];
        for (const url of ['chrome://deck/spaces#containers', 'chrome://deck/blocklist', 'chrome://settings/', 'chrome://newtab/']) {
          extra.push(await b.send('Target.createTarget', { url }));
          await sleep(1500);
        }
        const list = async (label) => {
          const pages = await b.pages();
          note(`${label}: ${pages.map((x) => `${x.url} "${x.title}"`).join(' | ')}`);
          return pages;
        };
        await list('before the restart');
        await b.close();
        await b.launch(['--restore-last-session']);
        await sleep(4000);
        const pages = await list('after the restart, untouched');
        for (const x of pages) {
          try {
            await b.send('Target.activateTarget', { targetId: x.targetId });
            await sleep(2500);
            const text = await b.evaluate(x.targetId, `(document.title || '') + ' // ' + (document.body ? document.body.innerText.slice(0, 90).replace(/\s+/g, ' ') : '')`);
            note(`opened ${x.url}: ${text}`);
          } catch (e) { note(`opened ${x.url}: ${e.message}`); }
        }
        await list('after opening each');
        try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
        if (site) site.kill();
        return 0;
      }
      if (process.env.MAST_PROBE === 'temp') {
        await spaces('containerNew', ['Probe', 5, 'quit']);
        const st = await spaces('spacesGet');
        const c = st.containers.find((x) => x.name === 'Probe');
        const t1 = await b.opened(() => b.evaluate(s.spacesTab, `chrome.send('containerOpen', [${JSON.stringify(c.id)}])`), "the probe's tab");
        await b.navigate(t1, SITE);
        await b.evaluate(t1, login('Probe'));
        await b.reload(t1);
        await b.evaluate(t1, `document.getElementById('note').value = 'probe'; document.getElementById('save').click()`);
        await sleep(3000);
        const ext = path.join(PROFILE, 'Default', 'Storage', 'ext');
        const walk = (dir, depth = 0) => {
          let out = [];
          for (const e of readdirSync(dir, { withFileTypes: true })) {
            const full = path.join(dir, e.name);
            if (e.isDirectory()) out = out.concat(walk(full, depth + 1), [`${path.relative(ext, full)}\\`]);
            else out.push(`${path.relative(ext, full)} (${statSync(full).size} B)`);
          }
          return out;
        };
        note(`container ${c.id} (${c.keeps}); on the disk: ${existsSync(ext) ? walk(ext).join(' | ') || 'an empty folder' : 'no Storage\\ext at all'}`);
        try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
        if (site) site.kill();
        return 0;
      }
      if (process.env.MAST_PROBE === 'row') {
        // The tab row behind the tabs: from a website to a Mast page and back, then a resize.
        await b.send('Target.activateTarget', { targetId: other });
        await sleep(1200);
        shot(b, 'probe-row-site');
        await b.send('Target.activateTarget', { targetId: s.spacesTab });
        await sleep(1200);
        shot(b, 'probe-row-mast-page');
        const { windowId, bounds } = await b.send('Browser.getWindowForTarget', { targetId: s.spacesTab });
        await b.send('Browser.setWindowBounds', { windowId, bounds: { width: bounds.width - 60 } });
        await sleep(1200);
        shot(b, 'probe-row-after-resize');
        return;
      }
      const spacesAddress = await b.evaluate(s.spacesTab, 'location.href');
      await spaces('tile', ['columns', [spacesAddress, address]]);
      await sleep(1500);
      await look('after tiling the spaces page with site 1');
      shot(b, 'probe-tiled');
      for (const [targetId, sessionId] of [...b.sessions]) {
        if (targetId === s.spacesTab) continue;
        try { await b.send('Target.detachFromTarget', { sessionId }); } catch { /* gone */ }
        b.sessions.delete(targetId);
      }
      const state = await spaces('sleepOthers');
      await sleep(2500);
      const now = await spaces('spacesGet');
      note(`sleep the others: ${state.tabsAsleep} then ${now.tabsAsleep} of ${now.tabsTotal} asleep`);
      await look('after sleeping the others');
      shot(b, 'probe-slept');
    });
    try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
    if (site) site.kill();
    return results.some((r) => !r.ok) ? 1 : 0;
  }

  await part('Containers', async () => {
    await spaces('containerNew', ['Alice', 0]);
    let state = await spaces('containerNew', ['Bob', 3]);
    const alice = state.containers.find((c) => c.name === 'Alice');
    const bob = state.containers.find((c) => c.name === 'Bob');
    check('two containers made', !!alice && !!bob, state.containers.map((c) => `${c.name} ${c.id}`).join(', '));
    Object.assign(s, { alice, bob });

    s.tabA = await b.opened(() => b.evaluate(s.spacesTab, `chrome.send('containerOpen', [${JSON.stringify(alice.id)}])`), "Alice's tab");
    s.tabB = await b.opened(() => b.evaluate(s.spacesTab, `chrome.send('containerOpen', [${JSON.stringify(bob.id)}])`), "Bob's tab");
    s.tabPlain = await b.open('about:blank');
    for (const [tab, label] of [[s.tabA, "Alice's tab"], [s.tabB, "Bob's tab"], [s.tabPlain, 'the plain tab']]) {
      const error = await b.navigate(tab, SITE);
      check(`${label} loads the test site`, !error, error);
    }
    await b.evaluate(s.tabA, login('Alice'));
    await b.evaluate(s.tabB, login('Bob'));
    for (const tab of [s.tabA, s.tabB, s.tabPlain]) await b.reload(tab);
    const who = [await b.evaluate(s.tabA, WHO), await b.evaluate(s.tabB, WHO), await b.evaluate(s.tabPlain, WHO)];
    check('one site, signed in as two people in two tabs at once',
        who[0] === 'Alice' && who[1] === 'Bob', `Alice's tab: ${who[0]}, Bob's tab: ${who[1]}`);
    check('a new tab made while a container tab is in front is plain: signed in as nobody', who[2] === 'nobody', who[2]);

    // A container tab that sits on a blank page keeps its container (this crashed the
    // browser on the first run, 2026-12-24).
    let blank = await b.navigate(s.tabB, 'about:blank');
    if (!blank) blank = await b.navigate(s.tabB, SITE);
    const afterBlank = blank || await b.evaluate(s.tabB, WHO);
    check("Bob's tab goes to a blank page and on to the site, still Bob", afterBlank === 'Bob', afterBlank);

    // Storage and cache.
    await b.evaluate(s.tabA, `document.getElementById('note').value = 'from Alice'; document.getElementById('save').click()`);
    await sleep(800);
    await b.reload(s.tabA);
    await b.reload(s.tabB);
    await sleep(500);
    const notesSeen = {
      aLs: await b.evaluate(s.tabA, text('ls')), aIdb: await b.evaluate(s.tabA, text('idb')),
      bLs: await b.evaluate(s.tabB, text('ls')), bIdb: await b.evaluate(s.tabB, text('idb')),
    };
    check("a note saved in Alice's container stays there",
        notesSeen.aLs === 'from Alice' && notesSeen.aIdb === 'from Alice' &&
        notesSeen.bLs !== 'from Alice' && notesSeen.bIdb !== 'from Alice', JSON.stringify(notesSeen));
    const tokenA1 = await b.evaluate(s.tabA, text('token'));
    await b.reload(s.tabA);
    await sleep(500);
    const tokenA2 = await b.evaluate(s.tabA, text('token'));
    const tokenB = await b.evaluate(s.tabB, text('token'));
    check('the HTTP cache is per container', tokenA1 === tokenA2 && tokenB !== tokenA1,
        `Alice ${tokenA1} then ${tokenA2}, Bob ${tokenB}`);

    // What a page opens stays in its container.
    const opens = [
      ['a link in a new tab', `document.querySelector('a[href="/?from=blank"]').click()`],
      ['a noopener link', `document.querySelector('a[href="/?from=noopener"]').click()`],
      ['window.open', `document.getElementById('open').click()`],
      ['a pop-up window', `document.getElementById('popup').click()`],
    ];
    s.extra = [];
    for (const [label, script] of opens) {
      try {
        const tab = await b.opened(() => b.evaluate(s.tabA, script, { gesture: true }), label);
        await b.loaded(tab);
        // A new window is a blank page for a moment, and a blank page counts as loaded.
        const name = await until('the page in it', () => b.evaluate(tab, WHO), 15000, 150).catch(async () => `no page: ${await b.evaluate(tab, 'location.href')}`);
        check(`${label} from Alice's tab is still Alice`, name === 'Alice', name);
        s.extra.push(tab);
      } catch (e) {
        check(`${label} from Alice's tab is still Alice`, false, e.message);
      }
    }
    // One of them stays for the restart; the rest go.
    for (const tab of s.extra.slice(1)) await b.send('Target.closeTarget', { targetId: tab });
    await sleep(500);
    state = await spaces('spacesGet');
    const counted = state.containers.find((c) => c.id === alice.id);
    check("the spaces page counts Alice's tabs", counted && counted.tabs === 1 + Math.min(1, s.extra.length),
        `${counted && counted.tabs} tab(s)`);
    await b.send('Target.activateTarget', { targetId: s.tabA });
    await sleep(700);
    shot(b, 'container-tabs');
  });

  await part('Blocks inside containers', async () => {
    const control = await b.navigate(s.tabA, BLOCKED);
    check('before the block, the site opens in a container', !control && (await b.evaluate(s.tabA, WHO)) !== null, control);
    await b.evaluate(s.spacesTab, `chrome.send('block', [['blocked.localhost'], '1h'])`);
    await sleep(1000);
    for (const [tab, label] of [[s.tabPlain, 'a plain tab'], [s.tabA, "Alice's container"], [s.tabB, "Bob's container"]]) {
      const error = await b.navigate(tab, BLOCKED);
      let page = null;
      try { page = await b.evaluate(tab, WHO); } catch { /* the block page */ }
      check(`the blocked site is blocked in ${label}`, !!error && page === null, error || 'it loaded');
    }
    shot(b, 'blocked-in-container');
    for (const tab of [s.tabPlain, s.tabA, s.tabB]) await b.navigate(tab, SITE);
  });

  await part('Temporary containers', async () => {
    const ext = path.join(PROFILE, 'Default', 'Storage', 'ext');
    const folders = () => (existsSync(ext) ? readdirSync(ext) : []);
    const openIn = (c, label) => b.opened(() => b.evaluate(s.spacesTab, `chrome.send('containerOpen', [${JSON.stringify(c.id)}])`), label);
    const signIn = async (tab, name) => {
      const error = await b.navigate(tab, SITE);
      if (error) return error;
      await b.evaluate(tab, login(name));
      await b.reload(tab);
      return b.evaluate(tab, WHO);
    };
    await spaces('containerNew', ['Guest', 5, 'tabs']);
    await spaces('containerNew', ['Session', 6, 'quit']);
    let state = await spaces('spacesGet');
    const guest = state.containers.find((c) => c.name === 'Guest');
    const session = state.containers.find((c) => c.name === 'Session');
    const kinds = state.containers.map((c) => `${c.name}: ${c.keeps}`).join(', ');
    check('a container is kept by default and can be made temporary in two ways',
        !!guest && !!session && guest.keeps === 'tabs' && session.keeps === 'quit' &&
        state.containers.find((c) => c.name === 'Alice').keeps === 'keep', kinds);
    Object.assign(s, { guest, session });

    let tabG = await openIn(guest, "Guest's tab");
    let tabS = await openIn(session, "Session's tab");
    const whoG = await signIn(tabG, 'Guest');
    const whoS = await signIn(tabS, 'Session');
    check('a temporary container signs in like any other', whoG === 'Guest' && whoS === 'Session', `${whoG}, ${whoS}`);
    const others = [await b.evaluate(s.tabA, WHO), await b.evaluate(s.tabPlain, WHO)];
    check('and stays apart from the kept container and the plain tab', others[0] === 'Alice' && others[1] === 'nobody', others.join(', '));
    await sleep(1500);
    check('a temporary container writes nothing to the disk',
        !folders().some((f) => f.includes(guest.id) || f.includes(session.id)), folders().join(', ') || 'nothing');
    const blocked = await b.navigate(tabG, BLOCKED);
    check('the blocked site is blocked in a temporary container', !!blocked, blocked || 'it loaded');
    await b.navigate(tabG, SITE);

    // Finding a container's tabs again: they are listed, and picking one goes to it.
    state = await spaces('spacesGet');
    const listed = state.containers.find((c) => c.id === guest.id).open;
    check("a container's open tabs are listed on the page", listed.length === 1 && listed[0].site === 'localhost', JSON.stringify(listed));
    if (listed.length) await spaces('tabShow', [listed[0].tab]);
    await sleep(600);
    const front = await b.evaluate(tabG, 'document.visibilityState');
    check('picking a listed tab goes to it', front === 'visible', front);
    shot(b, 'container-chip');  // by eye: the container's name after the address bar, a ring for temporary

    // Both tabs close. One container forgets, the other holds on until Mast closes.
    await b.send('Target.closeTarget', { targetId: tabG });
    await b.send('Target.closeTarget', { targetId: tabS });
    await sleep(4000);
    tabG = await openIn(guest, "Guest's new tab");
    tabS = await openIn(session, "Session's new tab");
    await b.navigate(tabG, SITE);
    await b.navigate(tabS, SITE);
    const againG = await b.evaluate(tabG, WHO);
    const againS = await b.evaluate(tabS, WHO);
    check('"until its tabs close": forgotten once its last tab has closed', againG === 'nobody', againG);
    check('"until Mast closes": still signed in after its tabs closed', againS === 'Session', againS);
    await b.send('Target.closeTarget', { targetId: tabG });

    // A kept container made temporary: what it stored is erased, its tab reloads signed out.
    await spaces('containerNew', ['Shop', 2]);
    state = await spaces('spacesGet');
    const shop = state.containers.find((c) => c.name === 'Shop');
    s.shop = shop;
    const tabShop = await openIn(shop, "Shop's tab");
    const whoShop = await signIn(tabShop, 'Shop');
    await sleep(1500);
    check('a kept container stores on the disk', whoShop === 'Shop' && folders().some((f) => f.includes(shop.id)),
        `${whoShop}; ${folders().join(', ') || 'nothing'}`);
    const known = (await b.pages()).map((x) => x.targetId);
    await spaces('containerKeeps', [shop.id, 'quit']);
    const fresh = await until("Shop's tab to come back", async () => {
      const found = (await b.pages()).filter((x) => x.url.startsWith(SITE) && !known.includes(x.targetId));
      return found.length ? found : null;
    }, 15000, 500).catch(() => []);
    let whoNow = 'no tab came back';
    if (fresh.length) {
      whoNow = await until('the site in the tab that came back', async () => {
        try { return await b.evaluate(fresh[0].targetId, WHO); } catch { return null; }
      }, 20000, 500).catch(() => 'the site never loaded');
    }
    state = await spaces('spacesGet');
    const shopNow = state.containers.find((c) => c.id === shop.id);
    check('a kept container made temporary: its tab reloads in it, signed out',
        shopNow.keeps === 'quit' && shopNow.tabs === 1 && fresh.length === 1 && whoNow === 'nobody',
        `${shopNow.keeps}, ${shopNow.tabs} tab(s), ${fresh.length} new, signed in as ${whoNow}`);
    for (const x of fresh) await b.send('Target.closeTarget', { targetId: x.targetId });
    await sleep(500);
  });

  await part('What a container holds', async () => {
    if (process.env.MAST_SKIP_HOLDS) { note('skipped (MAST_SKIP_HOLDS)'); return; }
    const sitesOf = async (c) => (await b.evaluate(s.spacesTab, spacesAnswer('containerSites', [c.id], 'mastContainerSites')))[0];
    const clear = (c, what, site = '') => b.evaluate(s.spacesTab, spacesAnswer('containerClear', [c.id, what, site], 'mastContainerCleared'));
    await spaces('containerNew', ['Bank', 4]);
    let state = await spaces('spacesGet');
    const bank = state.containers.find((c) => c.name === 'Bank');
    const tab = await b.opened(() => b.evaluate(s.spacesTab, `chrome.send('containerOpen', [${JSON.stringify(bank.id)}])`), "Bank's tab");
    check('a container with no sign-in lists no site', (await sitesOf(bank)).length === 0, JSON.stringify(await sitesOf(bank)));
    await b.navigate(tab, SITE);
    await b.evaluate(tab, login('Bank'));
    await b.reload(tab);
    await b.evaluate(tab, `document.getElementById('note').value = 'from Bank'; document.getElementById('save').click()`);
    await sleep(800);
    const listed = await sitesOf(bank);
    check('the page lists where a container is signed in', listed.includes('localhost'), JSON.stringify(listed));
    const aliceListed = await sitesOf(s.alice);
    const sessionListed = await sitesOf(s.session);
    check('for a kept and for a temporary container', aliceListed.includes('localhost') && sessionListed.includes('localhost'),
        `Alice: ${JSON.stringify(aliceListed)}, Session: ${JSON.stringify(sessionListed)}`);

    // The panel as the page draws it, opened the way the chip beside the address bar opens it.
    b.sessions.delete(s.spacesTab);
    await b.send('Target.activateTarget', { targetId: s.spacesTab });
    await b.evaluate(s.spacesTab, `showTab('containers/${bank.id}')`);
    await sleep(1200);
    const panel = await b.evaluate(s.spacesTab, `({
      section: !document.getElementById('containers').hidden,
      sites: [...document.querySelectorAll('.panel .site')].map((x) => x.dataset.site),
      clears: [...document.querySelectorAll('.panel [data-clear]')].map((x) => x.textContent),
    })`);
    check("the page shows a container's panel when its address names the container",
        panel.section && panel.sites.includes('localhost') && panel.clears.length === 4, JSON.stringify(panel));
    shot(b, 'container-panel');
    await b.send('Target.activateTarget', { targetId: tab });
    await sleep(400);

    // Sign out everywhere: the cookie goes, what the site saved stays, the tab reloads.
    await clear(bank, 'cookies');
    await sleep(1500);
    await b.loaded(tab, 20000).catch(() => {});
    let who = await b.evaluate(tab, WHO);
    let saved = await b.evaluate(tab, text('ls'));
    check('"sign out everywhere" signs the container out and keeps what sites saved', who === 'nobody' && saved === 'from Bank', `${who}; note: ${saved}`);
    check('and leaves the other containers signed in', (await b.evaluate(s.tabA, WHO)) === 'Alice', await b.evaluate(s.tabA, WHO));

    // Site data: the note goes.
    await b.evaluate(tab, login('Bank'));
    await clear(bank, 'data');
    await sleep(1500);
    await b.loaded(tab, 20000).catch(() => {});
    who = await b.evaluate(tab, WHO);
    saved = await b.evaluate(tab, text('ls'));
    check('"site data" erases what sites saved and keeps the sign-in', who === 'Bank' && saved !== 'from Bank', `${who}; note: ${saved}`);

    // One site forgotten, from its row.
    await b.evaluate(tab, `document.getElementById('note').value = 'again'; document.getElementById('save').click()`);
    await sleep(800);
    await clear(bank, 'all', 'localhost');
    await sleep(1500);
    await b.loaded(tab, 20000).catch(() => {});
    who = await b.evaluate(tab, WHO);
    saved = await b.evaluate(tab, text('ls'));
    const left = await sitesOf(bank);
    check('one site can be forgotten on its own', who === 'nobody' && saved !== 'again' && !left.includes('localhost'), `${who}; note: ${saved}; sites: ${JSON.stringify(left)}`);
    await clear(bank, 'cache');
    check('the cache can be cleared', true, 'answered');
    check("Alice's note and sign-in are untouched by all of it",
        (await b.evaluate(s.tabA, WHO)) === 'Alice' && (await b.evaluate(s.tabA, text('ls'))) === 'from Alice',
        `${await b.evaluate(s.tabA, WHO)}; ${await b.evaluate(s.tabA, text('ls'))}`);
    await b.send('Target.closeTarget', { targetId: tab });
    await sleep(500);
  });

  await part('Workspaces', async () => {
    // The spaces page in front: whether it is on screen tells which workspace is.
    await b.send('Target.activateTarget', { targetId: s.spacesTab });
    await until('the spaces page in front',
        async () => (await b.evaluate(s.spacesTab, 'document.visibilityState')) === 'visible', 10000);
    // The first workspace made takes the window on screen with its tabs.
    await spaces('workspaceNew', ['Home']);
    let state = await spaces('spacesGet');
    const home = state.workspaces.find((w) => w.name === 'Home');
    check('the first workspace is made and takes the window on screen',
        !!home && state.workspaces.length === 1 && home.tabs >= 1,
        state.workspaces.map((w) => `${w.name}: ${w.tabs} tab(s)${w.here ? ', here' : ''}`).join('; '));
    if (!home) throw new Error('no first workspace');
    // A second one gets its own window with a new tab and comes to the front.
    const homeWindow = await b.windowOf(s.spacesTab);
    const before = new Set((await b.pages()).map((t) => t.targetId));
    await spaces('workspaceNew', ['Research']);
    state = await spaces('spacesGet');
    const made = state.workspaces.find((w) => w.name === 'Research');
    check('a second workspace can be made', !!made, state.workspaces.map((w) => w.name).join(', '));
    Object.assign(s, { home, research: made });
    await b.evaluate(s.spacesTab, `chrome.send('workspaceSwitch', [${JSON.stringify(made.id)}])`);
    await until('the first workspace to leave the screen',
        async () => (await b.evaluate(s.spacesTab, 'document.visibilityState')) === 'hidden', 20000);
    check('the new workspace comes to the front and the first leaves the screen', true);
    const fresh = (await b.pages()).filter((t) => !before.has(t.targetId));
    if (fresh.length) {
      s.researchTab = fresh[0].targetId;
      const otherWindow = await b.windowOf(s.researchTab);
      check('the new workspace is its own window', otherWindow !== homeWindow, `window ${otherWindow} beside ${homeWindow}`);
    } else {
      check('the new workspace is its own window', false, 'no new tab appeared');
    }
    await sleep(700);
    let onScreen = shot(b, 'second-workspace');
    check('one window on screen: the first workspace is parked', onScreen === 1, `${onScreen} window(s) on screen`);
    state = await spaces('spacesGet');
    check('both workspaces have a window', state.workspaces.every((w) => w.open),
        state.workspaces.map((w) => `${w.name}: ${w.open ? 'open' : 'closed'}, ${w.tabs} tab(s)`).join('; '));

    await b.evaluate(s.spacesTab, `chrome.send('workspaceSwitch', [${JSON.stringify(home.id)}])`);
    await until('the first workspace to come back',
        async () => (await b.evaluate(s.spacesTab, 'document.visibilityState')) === 'visible', 20000);
    let other = 'unknown';
    if (s.researchTab) other = await b.evaluate(s.researchTab, 'document.visibilityState');
    check('switching back shows the first and hides the second', other === 'hidden', `second workspace's tab: ${other}`);
    await sleep(500);
    onScreen = shot(b, 'first-workspace-again');
    check('one window on screen after switching back', onScreen === 1, `${onScreen} window(s) on screen`);

    state = await spaces('workspaceEdit', [made.id, 'Reading', made.icon || '', 2]);
    check('a workspace can be renamed and recoloured',
        state.workspaces.some((w) => w.id === made.id && w.name === 'Reading' && w.color === 2),
        state.workspaces.map((w) => `${w.name}/${w.color}`).join(', '));
    state = await spaces('workspaceMove', [made.id, 0]);
    check('workspaces can be reordered', state.workspaces[0].id === made.id, state.workspaces.map((w) => w.name).join(', '));
    state = await spaces('workspaceMove', [made.id, state.workspaces.length - 1]);

    // (Read again: the first answer comes from the list changing, before the undo is set up.)
    await spaces('workspaceDelete', [made.id]);
    state = await spaces('spacesGet');
    check('deleting a workspace offers an undo',
        state.deleted === 'Reading' && !state.workspaces.some((w) => w.id === made.id), `deleted: ${state.deleted}`);
    state = await spaces('workspaceUndo');
    const back = state.workspaces.find((w) => w.id === made.id);
    check('undo brings the workspace and its tabs back', !!back && back.tabs >= 1 && !state.deleted,
        back ? `${back.name}, ${back.tabs} tab(s)` : 'gone');
    s.workspacesBefore = state.workspaces.map((w) => `${w.name}/${w.color}`);
  });

  await part('Tiles', async () => {
    const addresses = [1, 2, 3, 4].map((n) => `${SITE}?tile=${n}`);
    const tabs = [];
    for (const address of addresses) tabs.push(await b.open(address));
    s.tileTabs = tabs;
    const home = await b.windowOf(s.spacesTab);
    const windows = [];
    for (const tab of tabs) windows.push(await b.windowOf(tab));
    check('the test tabs opened in the window on screen', windows.every((w) => w === home),
        `windows ${windows.join(', ')} beside ${home}`);
    const look = (tab) => b.evaluate(tab, `({ w: innerWidth, h: innerHeight, v: document.visibilityState })`);
    const show = (seen) => seen.map((x) => `${x.w}x${x.h} ${x.v}`).join(', ');
    const all = async (list = tabs) => { const seen = []; for (const tab of list) seen.push(await look(tab)); return seen; };
    const near = (value, target) => Math.abs(value - target) <= Math.max(24, target * 0.12);
    // Every tile has a strip on top, with its page's name and "Untile", that its page gives up.
    const strip = 24;
    const whole = await look(tabs[3]);  // in front and alone: the whole page area
    note(`one tab alone: ${whole.w}x${whole.h}`);

    await spaces('tile', ['grid', addresses]);
    let seen = await until('four tiles on screen', async () => {
      const now = await all();
      return now.every((x) => x.v === 'visible') ? now : null;
    }, 15000).catch(() => all());
    check('four tabs tiled as a grid are all on screen', seen.every((x) => x.v === 'visible'), show(seen));
    await sleep(600);
    seen = await all();
    check('each is about a quarter of the page area',
        seen.every((x) => near(x.w, whole.w / 2) && near(x.h + strip, whole.h / 2)), show(seen));
    shot(b, 'tiles-grid');

    await spaces('tile', ['columns', addresses]);
    await sleep(900);
    seen = await all();
    check('side by side: four columns, full height',
        seen.every((x) => x.v === 'visible' && near(x.w, whole.w / 4) && near(x.h + strip, whole.h)), show(seen));
    check('each tile has a strip on top, for its page\'s name and "Untile"',
        seen.every((x) => whole.h - x.h >= strip && whole.h - x.h <= strip + 16),
        `the pages are ${seen.map((x) => whole.h - x.h).join(', ')} shorter than a tab alone`);
    shot(b, 'tiles-columns');

    await b.send('Target.activateTarget', { targetId: tabs[0] });
    await sleep(900);
    seen = await all();
    check('going to another tile keeps all four on screen, same sizes',
        seen.every((x) => x.v === 'visible' && near(x.w, whole.w / 4)), show(seen));

    await b.send('Target.activateTarget', { targetId: s.spacesTab });
    seen = await until('the tiles to leave the screen', async () => {
      const now = await all();
      return now.every((x) => x.v === 'hidden') ? now : null;
    }, 10000).catch(() => all());
    check('a tab outside the tiles shows alone', seen.every((x) => x.v === 'hidden'), show(seen));
    await b.send('Target.activateTarget', { targetId: tabs[1] });
    seen = await until('the tiles to come back', async () => {
      const now = await all();
      return now.every((x) => x.v === 'visible') ? now : null;
    }, 10000).catch(() => all());
    check('coming back to a tiled tab shows the tiles again', seen.every((x) => x.v === 'visible'), show(seen));

    // "Untile" on a tile's strip: that tab is a normal tab again, the rest stay tiled.
    let pressed = buttons(b, 'Untile');
    check('"Untile" is on each of the four tiles', pressed.count === 4,
        `${pressed.count} found${pressed.error ? ': ' + pressed.error : ''}`);
    pressed = buttons(b, 'Untile', { press: 3 });
    seen = await until('the fourth tile to leave', async () => {
      const now = await all();
      return now[3].v === 'hidden' ? now : null;
    }, 8000).catch(() => all());
    await sleep(600);
    seen = await all();
    check('"Untile" on the fourth tile takes that tab out, and the other three share the page',
        pressed.pressed === true && seen[3].v === 'hidden' &&
            seen.slice(0, 3).every((x) => x.v === 'visible' && near(x.w, whole.w / 3)), show(seen));
    shot(b, 'tiles-untiled-one');

    await spaces('tile', ['rows', addresses.slice(0, 3)]);
    await sleep(900);
    seen = await all();
    check('three as rows: full width, a third of the height each; the fourth is a tab again',
        seen.slice(0, 3).every((x) => x.v === 'visible' && near(x.w, whole.w) && near(x.h + strip, whole.h / 3)) &&
            seen[3].v === 'hidden', show(seen));
    shot(b, 'tiles-rows');

    await b.send('Target.closeTarget', { targetId: tabs[2] });
    await sleep(1200);
    seen = await all(tabs.slice(0, 2));
    check('closing one tile leaves the other two tiled',
        seen.every((x) => x.v === 'visible' && near(x.h + strip, whole.h / 2)), show(seen));

    await spaces('tile', ['columns', []]);
    await sleep(900);
    seen = await all(tabs.slice(0, 2));
    const front = seen.filter((x) => x.v === 'visible');
    check('untile: one tab on screen again, at full size',
        front.length === 1 && near(front[0].w, whole.w) && near(front[0].h, whole.h), show(seen));

    // Two tiles, "Untile" on one: a tile left alone is a normal tab too, at its full height.
    await spaces('tile', ['columns', addresses.slice(0, 2)]);
    await sleep(900);
    pressed = buttons(b, 'Untile', { press: 0 });
    await sleep(900);
    seen = await all(tabs.slice(0, 2));
    const alone = seen.filter((x) => x.v === 'visible');
    check('"Untile" on one of two tiles: both are normal tabs again, at full size',
        pressed.count === 2 && pressed.pressed === true && alone.length === 1 &&
            alone[0].w === whole.w && alone[0].h === whole.h,
        `${pressed.count} buttons, then ${show(seen)} (a tab alone is ${whole.w}x${whole.h})`);
    pressed = buttons(b, 'Untile', { expect: 0 });
    check('no "Untile" is left on screen', pressed.count === 0, `${pressed.count} found`);

    // Dragging a tab to tile it or to stack it: on unless switched off.
    let arrange = await spaces('spacesGet');
    check('"Drag tabs to tile and to stack" is on by default', arrange.dragToArrange === true,
        String(arrange.dragToArrange));
    arrange = await spaces('dragToArrange', [false]);
    const shown = await b.evaluate(s.spacesTab, `document.querySelector('#st-drag').getAttribute('aria-checked')`);
    check('its switch turns it off, and the page shows it', arrange.dragToArrange === false && shown === 'false',
        `${arrange.dragToArrange}, switch ${shown}`);
    arrange = await spaces('dragToArrange', [true]);
    check('and on again', arrange.dragToArrange === true, String(arrange.dragToArrange));
    await b.send('Target.closeTarget', { targetId: tabs[3] });
  });

  await part('Sleeping', async () => {
    let state = await spaces('spacesGet');
    check('tabs sleep after 30 minutes by default', state.sleepMinutes === 30, `${state.sleepMinutes} minutes`);
    check('tabs brought back after a restart wait until opened', state.sleepRestored === true, `${state.sleepRestored}`);

    // The spaces page tiled with one test tab: both on screen, both must stay awake.
    const [awake, extra] = s.tileTabs;
    const awakeAddress = `${SITE}?tile=1`;
    await b.send('Target.activateTarget', { targetId: s.spacesTab });
    const spacesAddress = await b.evaluate(s.spacesTab, 'location.href');
    await spaces('tile', ['columns', [spacesAddress, awakeAddress]]);
    const beside = await until('the tile beside the spaces page',
        async () => (await b.evaluate(awake, 'document.visibilityState')) === 'visible', 10000).catch(() => false);
    check('the spaces page and a site tab can be tiled', beside === true, beside ? 'both on screen' : 'the site tab stayed hidden');
    await b.evaluate(awake, 'window.mastStayedAwake = true');
    // A tab being inspected may be left awake on purpose, so the script lets go of every
    // tab but the spaces page first.
    for (const [targetId, sessionId] of [...b.sessions]) {
      if (targetId === s.spacesTab) continue;
      try { await b.send('Target.detachFromTarget', { sessionId }); } catch { /* already gone */ }
      b.sessions.delete(targetId);
    }
    const before = state.tabsAsleep;
    state = await spaces('sleepOthers');
    state = await until('tabs to fall asleep', async () => {
      const now = await spaces('spacesGet');
      return now.tabsAsleep > before ? now : null;
    }, 10000, 500).catch(() => spaces('spacesGet'));
    check('"sleep the other tabs" puts background tabs to sleep', state.tabsAsleep > before,
        `${state.tabsAsleep} of ${state.tabsTotal} asleep`);
    let stayed = null;
    try { stayed = await b.evaluate(awake, 'window.mastStayedAwake === true && !document.wasDiscarded'); } catch (e) { stayed = e.message; }
    check('a tile on screen stays awake', stayed === true, String(stayed));
    shot(b, 'sleeping');

    // Wake every test-site tab by going to it; a tab that slept says so itself.
    const wakeAll = async () => {
      const woke = [];
      for (const page of (await b.pages()).filter((x) => x.url.startsWith(SITE) && x.targetId !== awake)) {
        try {
          b.sessions.delete(page.targetId);
          await b.send('Target.activateTarget', { targetId: page.targetId });
          await b.loaded(page.targetId, 60000);
          const who = await b.evaluate(page.targetId, WHO);
          const slept = await b.evaluate(page.targetId, 'document.wasDiscarded === true');
          woke.push({ who, slept });
          if (who === 'Alice') s.tabA = page.targetId;
          if (who === 'Bob') s.tabB = page.targetId;
        } catch (e) {
          woke.push({ who: `error: ${e.message}`, slept: false });
        }
      }
      return woke;
    };
    const woke = await wakeAll();
    const told = woke.map((x) => `${x.who}${x.slept ? ' (slept)' : ''}`).join(', ');
    check('sleeping tabs wake when opened', woke.some((x) => x.slept), told);
    check("a container's tab that slept wakes in its container",
        woke.some((x) => x.who === 'Alice' && x.slept) && woke.some((x) => x.who === 'Bob' && x.slept), told);

    // The limit on tabs awake (for computers with little memory): with more loaded than
    // the limit, the tabs not looked at for longest sleep, whatever the sleep time says.
    b.sessions.delete(s.spacesTab);
    await b.send('Target.activateTarget', { targetId: s.spacesTab });
    await until('the tile back on screen', async () => {
      try { return (await b.evaluate(awake, 'document.visibilityState')) === 'visible'; } catch { return false; }
    }, 6000, 400).catch(() => false);
    for (const [targetId, sessionId] of [...b.sessions]) {
      if (targetId === s.spacesTab) continue;
      try { await b.send('Target.detachFromTarget', { sessionId }); } catch { /* already gone */ }
      b.sessions.delete(targetId);
    }
    const loaded = await spaces('spacesGet');
    const awakeBefore = loaded.tabsTotal - loaded.tabsAsleep;
    check('no limit on tabs awake on a computer with plenty of memory', loaded.sleepMaxAwake === 0, `limit: ${loaded.sleepMaxAwake}`);
    await spaces('sleepMaxAwake', [3]);
    const limited = await until('the limit to put tabs to sleep', async () => {
      const now = await spaces('spacesGet');
      return now.tabsTotal - now.tabsAsleep <= 3 ? now : null;
    }, 15000, 500).catch(() => spaces('spacesGet'));
    check('with a limit of 3 tabs awake, the others go to sleep at once', awakeBefore > 3 && limited.sleepMaxAwake === 3 && limited.tabsTotal - limited.tabsAsleep <= 3,
        `${awakeBefore} awake before, ${limited.tabsTotal - limited.tabsAsleep} of ${limited.tabsTotal} after`);
    let kept = null;
    try { kept = await b.evaluate(awake, 'window.mastStayedAwake === true && !document.wasDiscarded'); } catch (e) { kept = e.message; }
    check('the limit leaves a tile on screen awake', kept === true, String(kept));
    await spaces('sleepMaxAwake', [0]);
    await wakeAll();

    b.sessions.delete(s.spacesTab);
    await b.send('Target.activateTarget', { targetId: s.spacesTab });
    await b.evaluate(s.spacesTab, `showTab('memory')`);
    await sleep(700);
    shot(b, 'memory-page');
    await spaces('tile', ['columns', []]);
    for (const tab of [awake, extra]) {
      try { await b.send('Target.closeTarget', { targetId: tab }); } catch { /* already gone */ }
    }
    await sleep(600);
  });

  await part('Restart', async () => {
    const sitePages = (await b.pages()).filter((t) => t.url.startsWith(SITE));
    const before = [];
    for (const t of sitePages) before.push(await b.evaluate(t.targetId, WHO));
    before.sort();
    note(`before the restart: ${before.join(', ')}`);
    // Two of the test site's tabs tiled side by side: the tiling has to come back too.
    await spaces('tile', ['columns', [SITE, SITE]]);
    await sleep(900);
    const tiledBefore = [];
    for (const t of sitePages) {
      try { tiledBefore.push(await b.evaluate(t.targetId, 'document.visibilityState')); } catch { tiledBefore.push('?'); }
    }
    note(`tiled before the restart: ${tiledBefore.filter((v) => v === 'visible').length} of ${sitePages.length} test tabs on screen`);
    await b.close();
    await b.launch(['--restore-last-session']);
    const restored = await until('the tabs to come back', async () => {
      const found = (await b.pages()).filter((t) => t.url.startsWith(SITE));
      return found.length >= before.length ? found : null;
    }, 60000, 1000).catch(async () => (await b.pages()).filter((t) => t.url.startsWith(SITE)));
    check('every tab of the test site is back', restored.length === before.length,
        `${restored.length} of ${before.length}`);
    const after = [];
    for (const t of restored) {
      try {
        await b.send('Target.activateTarget', { targetId: t.targetId });
        await b.loaded(t.targetId, 60000);
        after.push(await b.evaluate(t.targetId, WHO));
      } catch (e) {
        after.push(`error: ${e.message}`);
      }
    }
    after.sort();
    // A temporary container is in memory only: its tab comes back signed out.
    check('before the restart the temporary container was still signed in (through sleeping too)', before.includes('Session'), before.join(', '));
    const expected = before.map((w) => (w === 'Session' ? 'nobody' : w)).sort();
    check('each kept tab is still signed in as the same person; the temporary one came back signed out',
        JSON.stringify(after) === JSON.stringify(expected), `after: ${after.join(', ')}`);
    // The spaces page that was open comes back as a page, not as an error.
    const oldSpaces = (await b.pages()).filter((x) => x.url.startsWith(SPACES));
    let cameBack = 'no spaces tab came back';
    if (oldSpaces.length) {
      await b.send('Target.activateTarget', { targetId: oldSpaces[0].targetId });
      cameBack = await until('the spaces page that came back', async () => {
        try { return (await b.evaluate(oldSpaces[0].targetId, `typeof window.mastSpaces === 'function'`)) ? 'loaded' : null; } catch { return null; }
      }, 20000, 500).catch(async () => `not loaded: "${((await b.pages()).find((x) => x.targetId === oldSpaces[0].targetId) || {}).title}"`);
    }
    check('the spaces page that was open is back after the restart', cameBack === 'loaded', `${oldSpaces.map((x) => x.url).join(', ')}: ${cameBack}`);
    // Tiles: going to a tiled tab puts its partner on screen beside it.
    let most = 0;
    let widths = '';
    for (const t of restored) {
      try {
        await b.send('Target.activateTarget', { targetId: t.targetId });
        await sleep(700);
        const seen = [];
        for (const other of restored) {
          const look = await b.evaluate(other.targetId, `({ w: innerWidth, v: document.visibilityState })`);
          if (look.v === 'visible') seen.push(look.w);
        }
        if (seen.length > most) { most = seen.length; widths = seen.join(' and '); }
      } catch { /* counted above */ }
    }
    check('the two tiled tabs are tiled again after the restart', most === 2, `${most} on screen at once (widths ${widths})`);
    const alices = [];
    for (const t of restored) {
      try {
        if ((await b.evaluate(t.targetId, WHO)) === 'Alice') alices.push(await b.evaluate(t.targetId, text('ls')));
      } catch { /* counted above */ }
    }
    check("Alice's note is still there", alices.length > 0 && alices.every((n) => n === 'from Alice'), alices.join(', '));

    s.spacesTab = await b.open(SPACES);
    await until('the spaces page', () => b.evaluate(s.spacesTab, `typeof window.mastSpaces === 'function'`), 20000);
    const state = await spaces('spacesGet');
    check('the containers are back', ['Alice', 'Bob'].every((n) => state.containers.some((c) => c.name === n)),
        state.containers.map((c) => `${c.name}: ${c.tabs} tab(s)`).join('; '));
    const sessionNow = state.containers.find((c) => c.name === 'Session');
    check('the temporary container is back with its tab, still temporary',
        !!sessionNow && sessionNow.keeps === 'quit' && sessionNow.tabs === 1,
        sessionNow ? `${sessionNow.keeps}, ${sessionNow.tabs} tab(s)` : 'gone');
    const extDir = path.join(PROFILE, 'Default', 'Storage', 'ext');
    const temporaryIds = [s.guest, s.session, s.shop].filter(Boolean).map((c) => c.id);
    const onDisk = () => (existsSync(extDir) ? readdirSync(extDir) : []).filter((f) => temporaryIds.some((id) => f.includes(id)));
    const cleared = await until('the leftovers of temporary containers to go',
        () => onDisk().length === 0, 90000, 1000).catch(() => false);
    check('nothing of the temporary containers is on the disk (what one had from its kept days is gone too)',
        cleared !== false, onDisk().join(', ') || 'nothing');
    const names = state.workspaces.map((w) => `${w.name}/${w.color}`);
    check('the workspaces are back, in order', JSON.stringify(names) === JSON.stringify(s.workspacesBefore),
        state.workspaces.map((w) => `${w.name}: ${w.open ? 'open' : 'closed'}, ${w.tabs} tab(s)`).join('; '));
    // In a tab of its own: the restored tabs are looked at again further down, as they are.
    const blockTab = await b.open('about:blank');
    const error = await b.navigate(blockTab, BLOCKED);
    check('the block is still in force', !!error, error || 'it loaded');
    await b.send('Target.closeTarget', { targetId: blockTab });
    const shown = shot(b, 'after-restart');
    check('after the restart one workspace is on screen and the other is parked', shown === 1, `${shown} window(s) on screen`);
  });

  await part('Deleting a container', async () => {
    const ext = path.join(PROFILE, 'Default', 'Storage', 'ext');
    const folders = () => (existsSync(ext) ? readdirSync(ext) : []);
    note(`on disk before: ${folders().join(', ') || 'nothing'}`);
    const bobs = [];
    for (const t of (await b.pages()).filter((p) => p.url.startsWith(SITE))) {
      try { if ((await b.evaluate(t.targetId, WHO)) === 'Bob') bobs.push(t.targetId); } catch { /* skip */ }
    }
    const state = await spaces('containerDelete', [s.bob.id]);
    check('the container is gone from the list', !state.containers.some((c) => c.id === s.bob.id),
        state.containers.map((c) => c.name).join(', '));
    await sleep(1500);
    const left = new Set((await b.pages()).map((t) => t.targetId));
    check('its tabs closed with it', bobs.length > 0 && bobs.every((id) => !left.has(id)),
        `${bobs.filter((id) => !left.has(id)).length} of ${bobs.length} closed`);
    await b.close();
    await b.launch(['--restore-last-session']);
    const started = Date.now();
    await until("the removed container's folder to go",
        () => !folders().some((f) => f.includes(s.bob.id)), 120000, 1000).catch(() => null);
    note(`waited ${Math.round((Date.now() - started) / 1000)} s after the restart`);
    const remaining = folders();
    check("its data is gone from the disk after a restart",
        !remaining.some((f) => f.includes(s.bob.id)), remaining.join(', ') || 'nothing left');
    check("the other container's data is still there",
        remaining.some((f) => f.includes(s.alice.id)), remaining.join(', ') || 'nothing left');

    // Chromium deletes unused storage folders at a start after an app with its own storage
    // was removed: every folder that is neither on its list nor in use. A container with no
    // open tab is not in use, and must keep its sign-ins.
    for (const t of (await b.pages()).filter((p) => p.url.startsWith(SITE))) {
      try {
        if ((await b.evaluate(t.targetId, WHO, { timeout: 8000 })) === 'Alice') {
          await b.send('Target.closeTarget', { targetId: t.targetId });
        }
      } catch { /* a tab that has not loaded yet */ }
    }
    await sleep(1500);
    await b.close();
    const stray = path.join(ext, 'mast-test-stray');
    mkdirSync(path.join(stray, 'def'), { recursive: true });
    const prefsFile = path.join(PROFILE, 'Default', 'Preferences');
    const prefs = JSON.parse(readFileSync(prefsFile, 'utf8'));
    prefs.storage_partitions = { ...(prefs.storage_partitions || {}), should_garbage_collect: true };
    writeFileSync(prefsFile, JSON.stringify(prefs));
    await b.launch(['--restore-last-session']);
    const swept = await until("Chromium's storage clean-up",
        () => !existsSync(stray), 120000, 1000).catch(() => false);
    check("Chromium's storage clean-up ran (a stray folder went)", swept !== false,
        swept !== false ? 'gone' : 'the stray folder is still there after 2 minutes');
    await sleep(2000);
    check('a container with no open tab keeps its folder through that clean-up',
        folders().some((f) => f.includes(s.alice.id)), folders().join(', ') || 'nothing left');
    s.spacesTab = await b.open(SPACES);
    await until('the spaces page', () => b.evaluate(s.spacesTab, `typeof window.mastSpaces === 'function'`), 20000);
    const again = await b.opened(() => b.evaluate(s.spacesTab,
        `chrome.send('containerOpen', [${JSON.stringify(s.alice.id)}])`), "a new tab in Alice's container");
    await b.navigate(again, SITE);
    const still = await b.evaluate(again, WHO);
    check('and Alice is still signed in there', still === 'Alice', still);
    s.aliceTab = again;
  });

  await part('Putting tabs away', async () => {
    const call = (message, args) => b.evaluate(s.spacesTab, `chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)})`);
    const here = async (ids) => { const all = (await b.pages()).map((x) => x.targetId); return ids.filter((id) => all.includes(id)); };
    const whoIn = (tab) => until('the site in the tab', async () => {
      try { return await b.evaluate(tab, WHO); } catch { return null; }
    }, 25000, 500).catch(() => 'the site never loaded');
    let state = await spaces('spacesGet');
    check('tabs can be put away, and offline copies are off until turned on',
        state.awayOn === true && state.awayCopies === false && state.away.length === 0,
        `on: ${state.awayOn}, copies: ${state.awayCopies}, listed: ${state.away.length}`);
    state = await spaces('awayCopies', [true]);
    // Three tabs to put away: Alice's, a plain one, one in a temporary container.
    const plain = await b.open(`${SITE}?plain=1`);
    const temp = await b.opened(() => call('containerOpen', [s.session.id]), "a tab in the temporary container");
    await b.navigate(temp, `${SITE}?temp=1`);
    await b.evaluate(temp, login('Later'));
    await b.reload(temp);
    await sleep(800);
    state = await spaces('spacesGet');
    check('the page counts the tabs it can put away', state.awayCount >= 3, `${state.awayCount}`);

    await spaces('awayPut');
    const closed = await until('the tabs to close', async () => (await here([s.aliceTab, plain, temp])).length === 0, 45000, 500).catch(() => false);
    // A tab closes once its offline copy is written (or after 20 s without one), so the
    // tabs of earlier parts may take a moment longer than the three watched here.
    const t0 = Date.now();
    await until('every tab to be put away', async () => (await spaces('spacesGet')).awayCount === 0, 30000, 500).catch(() => {});
    if (Date.now() - t0 > 1500) note(`the last tabs took ${((Date.now() - t0) / 1000).toFixed(1)} s more to be put away (their copies were being written)`);
    state = await spaces('spacesGet');
    const group = state.away[0] || { id: '', tabs: [] };
    const find = (g, what) => g.tabs.find(what) || {};
    // Other tabs of earlier parts are on the list too (one of Alice's shows the block page).
    const isAlice = (x) => x.container === s.alice.id && x.title.startsWith('Alice');
    const isPlain = (x) => !x.container && x.url.includes('plain=1');
    const isTemp = (x) => x.container === s.session.id && x.url.includes('temp=1');
    const [a, pl, te] = [find(group, isAlice), find(group, isPlain), find(group, isTemp)];
    check("putting the window's tabs away closes them and lists them, each with its container",
        closed === true && a.n !== undefined && pl.n !== undefined && te.n !== undefined && state.awayCount === 0,
        `${closed === true ? 'closed' : 'still open'}; still to put away: ${state.awayCount}; listed: ${group.tabs.map((x) => `${x.title}${x.container ? ' [' + x.container + ']' : ''}`).join(' / ')}`);
    const front = await b.evaluate(s.spacesTab, 'document.visibilityState');
    const drawn = await b.evaluate(s.spacesTab, `document.querySelectorAll('#aw-groups .line').length`);
    check('the page that asked stays in front and draws the list', front === 'visible' && drawn === group.tabs.length, `${front}; ${drawn} lines for ${group.tabs.length} tabs`);
    shot(b, 'put-away');

    const dir = path.join(PROFILE, 'Default', 'Mast Put Away', group.id);
    const files = () => (existsSync(dir) ? readdirSync(dir) : []);
    const size = (name) => (name && existsSync(path.join(dir, name)) ? statSync(path.join(dir, name)).size : 0);
    check('with offline copies on, each page is kept on the disk', size(a.copy) > 500 && size(pl.copy) > 500,
        `${files().map((f) => `${f} ${size(f)} B`).join(', ') || 'no files'}`);
    check('but not the page of a tab in a temporary container', a.copy !== undefined && te.copy === undefined, `copy: ${te.copy}`);
    // One of Alice's tabs is on the blocked site (the Restart part left it there).
    const blockedOne = find(group, (x) => x.url.startsWith(BLOCKED));
    if (blockedOne.n !== undefined) {
      check('and not of a blocked site: a copy must not be a way around a block', blockedOne.copy === undefined, `copy: ${blockedOne.copy}`);
    } else {
      note('no tab on the blocked site was open, so "a blocked site gets no copy" was not checked');
    }

    // The copy is read from the disk; the tab stays on the list.
    const copyTab = await b.opened(() => call('awayCopy', [group.id, pl.n]), 'the offline copy').catch(() => null);
    let copyInfo = { url: 'no tab opened', title: '' };
    if (copyTab) {
      copyInfo = await until('the offline copy to load', async () => {
        const x = (await b.pages()).find((y) => y.targetId === copyTab);
        return x && /container test/i.test(x.title) ? x : null;
      }, 20000, 500).catch(async () => (await b.pages()).find((y) => y.targetId === copyTab) || copyInfo);
      await b.send('Target.closeTarget', { targetId: copyTab });
    }
    check('the offline copy opens from the disk and shows the page',
        copyInfo.url.startsWith('file:///') && /container test/i.test(copyInfo.title), `${copyInfo.url} "${copyInfo.title}"`);

    // One tab opened again.
    const back = await b.opened(() => call('awayOpen', [group.id, a.n, true]), "Alice's tab from the list").catch(() => null);
    const whoBack = back ? await whoIn(back) : 'no tab opened';
    state = await spaces('spacesGet');
    const after = state.away.find((x) => x.id === group.id) || { tabs: [] };
    check('a tab opened from the list comes back in its container, signed in, and leaves the list',
        whoBack === 'Alice' && !after.tabs.some((x) => x.n === a.n) && after.tabs.length === group.tabs.length - 1,
        `${whoBack}; ${after.tabs.length} of ${group.tabs.length} still listed`);
    const copyGone = await until('its copy to go', () => !existsSync(path.join(dir, a.copy || 'x')), 15000, 500).catch(() => false);
    check('and its offline copy goes with it', copyGone !== false, files().join(', ') || 'no files');

    // The rest, all at once: asleep until looked at.
    const known = (await b.pages()).map((x) => x.targetId);
    const asleepBefore = state.tabsAsleep;
    await spaces('awayOpen', [group.id, -1, false]);
    await sleep(2000);
    state = await spaces('spacesGet');
    const fresh = (await b.pages()).filter((x) => !known.includes(x.targetId));
    check('"open all" brings the rest back asleep and takes the group off the list',
        !state.away.some((x) => x.id === group.id) && state.tabsAsleep - asleepBefore === after.tabs.length,
        `${after.tabs.length} were listed; ${state.tabsAsleep - asleepBefore} more asleep; ${fresh.length} new tabs`);
    const tempBack = fresh.find((x) => x.url.includes('temp=1'));
    let whoTemp = 'its tab was not found';
    if (tempBack) {
      await b.send('Target.activateTarget', { targetId: tempBack.targetId });
      whoTemp = await whoIn(tempBack.targetId);
    }
    check('a sleeping tab from the list loads when looked at, in its temporary container (still signed in: Mast has not closed)',
        whoTemp === 'Later', whoTemp);
    const folderGone = await until('the folder of copies to go', () => !existsSync(dir), 15000, 500).catch(() => false);
    check('the folder of copies goes with the group', folderGone !== false, files().join(', ') || 'gone');

    // Put away again and forget: nothing opens, nothing is left.
    b.sessions.delete(s.spacesTab);
    await b.send('Target.activateTarget', { targetId: s.spacesTab });
    await sleep(500);
    await spaces('awayPut');
    await until('the tabs to close again', async () => (await b.pages()).filter((x) => x.url.startsWith(SITE)).length === 0, 45000, 500).catch(() => false);
    state = await spaces('spacesGet');
    const second = state.away[0] || { id: '', tabs: [] };
    const asleepOne = find(second, isPlain);
    check('a tab that is asleep is put away without a copy (it has no page to copy)',
        asleepOne.n !== undefined && asleepOne.copy === undefined, `listed: ${second.tabs.length}; copy: ${asleepOne.copy}`);
    const pagesBefore = (await b.pages()).length;
    state = await spaces('awayForget', [second.id, -1]);
    await sleep(1000);
    state = await spaces('spacesGet');
    const dir2 = path.join(PROFILE, 'Default', 'Mast Put Away', second.id);
    const gone2 = await until('the second folder to go', () => !existsSync(dir2), 15000, 500).catch(() => false);
    check('forgetting a group opens nothing and leaves nothing', state.away.length === 0 && (await b.pages()).length === pagesBefore && gone2 !== false,
        `${state.away.length} group(s) listed; ${(await b.pages()).length} tabs, ${pagesBefore} before`);
    await spaces('awayCopies', [false]);
  });

  section = 'End';
  const dumpsOf = () => { const f = path.join(PROFILE, 'Crashpad', 'reports'); return existsSync(f) ? readdirSync(f).filter((x) => x.endsWith('.dmp')) : []; };
  if (!KEEP_OPEN) {
    try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
    check('nothing crashed in the whole run, closing included: no crash file in the profile', dumpsOf().length === 0, dumpsOf().join(', ') || 'none');
    const extFolder = path.join(PROFILE, 'Default', 'Extensions');
    const came = existsSync(extFolder) ? readdirSync(extFolder).filter((x) => x !== 'Temp') : [];
    check('no extension came into the profile by itself', came.length === 0, came.join(', ') || 'none');
  }
  if (site) site.kill();

  const failed = results.filter((r) => !r.ok);
  const lines = [
    `# Mast first-run test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`,
    '',
    `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
    `- Test profile: \`${PROFILE}\``,
    `- Result: **${results.length - failed.length} of ${results.length} checks passed**` +
        (failed.length ? `, ${failed.length} failed` : ''),
    '',
    '| | Part | Check | What was seen |',
    '|---|---|---|---|',
    ...results.map((r) => `| ${r.ok ? 'pass' : '**FAIL**'} | ${r.section} | ${r.name} | ${r.detail.replace(/\|/g, '/')} |`),
    '',
    '## Notes',
    '',
    ...notes.map((n) => `- ${n}`),
    '',
    '## Not covered by this script',
    '',
    'The toolbar\'s workspace button and its mouse wheel, the menus (new-tab button, a tab\'s menu,',
    'the main menu), duplicating and reopening a tab, dragging a tab to another window, onto the',
    'page to tile it or onto another tab to stack them (these follow the real mouse), the',
    'shortcuts, stacks and their fold, split view and its keys, clicking from tile to tile and',
    'dragging the gaps between tiles, a tab sleeping by itself after its 30 minutes, and the',
    'window frame on Windows (caption buttons, Snap Layouts). Those are on the first-run checklist.',
    '',
  ];
  const report = path.join(OUT, `${STAMP}-first-run-test.md`);
  writeFileSync(report, lines.join('\n'), 'utf8');
  console.log(`\n${results.length - failed.length} of ${results.length} passed. Report: ${report}`);
  return failed.length ? 1 : 0;
}

main().then((code) => process.exit(code), (e) => {
  console.error(e);
  process.exit(3);
});
