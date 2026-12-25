#!/usr/bin/env node
// Test for what the browser does when something ends badly, and for the connection ring.
//
// Starts the built browser on a fresh test profile and checks what a script can see:
//   page     chrome://deck/health opens and says the last time ended normally
//   ring     "Show me" puts the ring on the window and takes it off again; off means off
//   tab      a page that crashes is written down with its site, and the browser goes on
//   killed   the browser killed while in use (a crash, a power cut): the tabs come back by
//            themselves at the next start, a container tab still in its container, and the
//            Health page says what happened
//   twice    killed again right after that start: opens without the tabs and offers them;
//            the offer brings them back
//   normal   closed the usual way after all that: the next start is an ordinary one
//
//   node health-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9335]
//                        [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs Node 22+ and Python (for the small test site, container-test-server.py). Free, local.

import { spawn, spawnSync } from 'node:child_process';
import { existsSync, mkdirSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, Report, arg, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\health-${STAMP}`);
const PORT = Number(arg('port', '9335'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const SITE = 'http://localhost:8431/';
const HEALTH = 'chrome://deck/health';
const SPACES = 'chrome://deck/spaces';

const WHO = `(document.querySelector('.who') || {}).textContent || null`;
const login = (name) => `fetch('/login', { method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: 'name=' + encodeURIComponent(${JSON.stringify(name)}) }).then((r) => r.status)`;
// A message of a page that is answered by the page's `fn(state)`.
const call = (fn, message, args = []) => `new Promise((resolve, reject) => {
  const old = window[${JSON.stringify(fn)}];
  const timer = setTimeout(() => {
    window[${JSON.stringify(fn)}] = old;
    reject(new Error('no answer to ${message}'));
  }, 12000);
  window[${JSON.stringify(fn)}] = (state) => {
    clearTimeout(timer);
    window[${JSON.stringify(fn)}] = old;
    try { old(state); } catch (e) {}
    resolve(state);
  };
  chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)});
})`;

async function main() {
  mkdirSync(OUT, { recursive: true });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-health`) });

  // The test site (the same one the first-run test uses).
  let site = null;
  const siteUp = async () => { try { return (await fetch(SITE)).ok; } catch { return false; } };
  if (!(await siteUp())) {
    site = spawn('python', [path.join(HERE, 'container-test-server.py')], { stdio: 'ignore' });
    await until('the test site', siteUp, 15000);
  }

  let page = null;
  const health = async (message = 'healthGet', args = []) => b.evaluate(page, call('mastHealth', message, args));
  const openHealth = async () => {
    page = await b.open(HEALTH);
    await until('the Health page', async () => (await b.evaluate(page, 'typeof window.mastHealthState')) === 'function', 15000);
    return health();
  };
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-health-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };
  const urls = async () => (await b.pages()).map((t) => t.url);
  // Presses a button of the browser's own window by its words (the bar's button), the way
  // a screen reader would.
  const press = (name) => {
    const script = path.join(HERE, 'press-button.ps1');
    if (!existsSync(script)) return 'press-button.ps1 is missing';
    const run = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', script,
      '-ProcessId', String(b.child.pid), '-Name', name], { encoding: 'utf8', timeout: 60000 });
    return (run.stdout || '').trim() || (run.stderr || '').trim().split(/\r?\n/)[0] || `exit ${run.status}`;
  };

  await r.part('Start', async () => {
    await b.launch();
    check('the browser starts and answers', true, b.version.Browser);
  });
  if (r.failed.length) {
    r.write(path.join(OUT, `${STAMP}-health-test.md`), `Health test, ${DAY}`, [`- Browser: \`${EXE}\` did not start`]);
    if (site) site.kill();
    return 1;
  }

  if (wanted('page')) await r.part('The page', async () => {
    const s = await openHealth();
    check('the Health page opens and answers', !!s && typeof s.version === 'string', s ? `${s.name} ${s.version}` : 'no state');
    check('a first start is not "after a crash"', s.afterCrash === false && s.inARow === 0, JSON.stringify({ afterCrash: s.afterCrash, inARow: s.inARow }));
    check('nothing has ended badly yet', Array.isArray(s.events) && s.events.length === 0, `${(s.events || []).length} event(s)`);
    const words = await b.evaluate(page, `document.querySelector('#last-title').textContent`);
    check('it says so in words', /closed normally/.test(words), words);
    check('the internet counts as reachable', s.online === true, String(s.online));
  });

  if (wanted('ring')) await r.part('Ring', async () => {
    if (!page) await openHealth();
    let s = await health();
    check('the ring is on by default and nothing shows while the connection is fine', s.ring === true && s.ringsShowing === 0,
        `ring ${s.ring}, showing ${s.ringsShowing}`);
    await b.evaluate(page, `chrome.send('healthPreview', [])`);
    await sleep(900);
    s = await health();
    check('"Show me": the ring is on the window', s.ringsShowing >= 1, `${s.ringsShowing} window(s) show it`);
    shots('ring-no-connection');
    await sleep(2300);
    s = await health();
    check('then it turns to "Back online" (still showing)', s.ringsShowing >= 1, `${s.ringsShowing} window(s) show it`);
    shots('ring-back-online');
    await sleep(4200);
    s = await health();
    check('and leaves by itself', s.ringsShowing === 0, `${s.ringsShowing} window(s) show it`);
    s = await health('healthRing', [false]);
    check('the ring can be switched off', s.ring === false, String(s.ring));
    await b.evaluate(page, `chrome.send('healthPreview', [])`);
    await sleep(900);
    s = await health();
    check('off means off: nothing shows', s.ringsShowing === 0, `${s.ringsShowing} window(s) show it`);
    await sleep(3200);
    s = await health('healthRing', [true]);
    check('and on again', s.ring === true, String(s.ring));
  });

  if (wanted('tab')) await r.part('A page crashes', async () => {
    if (!page) await openHealth();
    const tab = await b.open(SITE);
    const sessionId = await b.session(tab);
    // What the page shows, as the page has it: the browser tells it by itself when the
    // list changes. (An answer to a question can be an older one: "healthGet" is answered
    // twice, the second time with the crash files counted.)
    const shown = () => b.evaluate(page, 'window.mastHealthState()');
    // Ends the page's process the way a real fault does. It never answers when it works;
    // the browser refuses while the page is still going somewhere, so ask until it takes.
    let refused = '';
    const s = await until('the crash on the list', async () => {
      const state = await shown();
      if (state && state.events.length) return state;
      b.send('Page.crash', {}, sessionId, 3000).catch((e) => { if (!/no answer|is gone/.test(e.message)) refused = e.message; });
      await sleep(1500);
      return null;
    }, 30000, 100);
    if (refused) note(`the browser first refused to crash the page: ${refused}`);
    const ev = s.events[0];
    check('a crashed page is written down, with its site', ev.kind === 'page' && ev.site === 'localhost', JSON.stringify(ev));
    check('the reason is given', ev.why === 'crashed' || ev.why === 'memory', ev.why);
    const row = await b.evaluate(page, `document.querySelector('.ev .what b').textContent`);
    check('the page says it in words', /A page on localhost stopped/.test(row), row);
    check('the browser goes on', !b.exited && (await b.pages()).length >= 1);
    note(`crash files after it: ${s.files}`);
    await b.closeTab(tab);
    await b.evaluate(page, `chrome.send('healthClear', [])`);
    const cleared = await until('the list to empty', async () => { const state = await shown(); return state.events.length === 0 ? state : null; }, 8000, 150).catch(() => null);
    check('"Clear list" empties it', !!cleared, cleared ? 'empty' : `${(await shown()).events.length} left`);
  });

  let before = [];
  if (wanted('killed')) await r.part('Killed', async () => {
    // What is open when it happens: a plain tab, two more pages, and a container tab
    // signed in as someone.
    const spaces = await b.open(SPACES);
    await until('the spaces page', async () => (await b.evaluate(spaces, 'typeof window.mastSpaces')) === 'function', 15000);
    const state = await b.evaluate(spaces, call('mastSpaces', 'containerNew', ['Alice', 0, 'keep']));
    const alice = state.containers.find((c) => c.name === 'Alice');
    check('a container to sign in with', !!alice);
    const seen = new Set((await b.pages()).map((t) => t.targetId));
    await b.evaluate(spaces, `chrome.send('containerOpen', [${JSON.stringify(alice.id)}])`);
    const fresh = await until("Alice's tab", async () => (await b.pages()).find((t) => !seen.has(t.targetId)), 20000);
    const inContainer = fresh.targetId;
    await b.navigate(inContainer, SITE);
    await b.evaluate(inContainer, login('Alice'));
    await b.navigate(inContainer, SITE + '?in=container');
    const plain = await b.open(SITE + '?in=plain');
    await b.open(SITE + '?page=two');
    await b.open(SITE + '?page=three');
    const who = [await b.evaluate(inContainer, WHO), await b.evaluate(plain, WHO)];
    check('before: the container tab is signed in, the plain tab is not', who[0] === 'Alice' && who[1] === 'nobody', who.join(' / '));
    before = (await urls()).filter((u) => u.startsWith(SITE)).sort();
    note(`open before: ${before.join(', ')}`);
    // The session is written to the disk a few seconds after a change, a sign-in within
    // ten (Chromium: thirty; see the cookie hook in make-patches.py).
    await sleep(13000);
    await b.kill();

    await b.launch();
    await sleep(3500);
    const after = (await urls()).filter((u) => u.startsWith(SITE)).sort();
    check('killed while in use: every tab is back at the next start, by itself',
        before.length > 0 && before.every((u) => after.includes(u)), `back: ${after.join(', ') || 'none'}`);
    const s = await openHealth();
    check('the Health page says it closed without warning and the tabs were brought back',
        s.afterCrash === true && s.restored === true && s.inARow === 1, JSON.stringify({ afterCrash: s.afterCrash, restored: s.restored, inARow: s.inARow }));
    const ev = s.events[0] || {};
    check('and it is on the list', ev.kind === 'browser' && ev.restored === true, JSON.stringify(ev));
    await sleep(1500);
    shots('after-a-crash');
    // The container tab is still Alice's, the plain one still nobody's.
    const tabs = await b.pages();
    const find = (mark) => tabs.find((t) => t.url.includes(mark));
    const c = find('in=container');
    const p = find('in=plain');
    if (c && p) {
      for (const t of [c, p]) {
        await b.send('Target.activateTarget', { targetId: t.targetId });
        await until('the tab to load', async () => (await b.evaluate(t.targetId, 'document.readyState')) === 'complete', 30000).catch(() => {});
      }
      const now2 = [await b.evaluate(c.targetId, WHO), await b.evaluate(p.targetId, WHO)];
      // Whose tab it is, asked of the browser, not of the site: a sign-in could be lost
      // without the container being lost.
      const spaces2 = await b.open(SPACES);
      await until('the spaces page', async () => (await b.evaluate(spaces2, 'typeof window.mastSpaces')) === 'function', 15000);
      const state2 = await b.evaluate(spaces2, call('mastSpaces', 'spacesGet'));
      const alice2 = (state2.containers || []).find((x) => x.name === 'Alice');
      check('the container tab came back in its container', !!alice2 && alice2.tabs === 1, alice2 ? `${alice2.tabs} tab(s) in Alice` : 'no container Alice');
      check('still signed in there, and the plain tab still plain', now2[0] === 'Alice' && now2[1] === 'nobody', now2.join(' / '));
      await b.closeTab(spaces2);
    } else {
      check('the container tab came back in its container', false, 'the tabs are not there');
    }
  });

  if (wanted('twice')) await r.part('Twice in a row', async () => {
    if (!before.length) { note('needs the "killed" part'); return; }
    // Right after the start that followed a crash.
    await sleep(5000);
    await b.kill();
    await b.launch();
    await sleep(3500);
    let after = (await urls()).filter((u) => u.startsWith(SITE));
    check('killed again right after: it opens without the tabs', after.length === 0, `open: ${after.join(', ') || 'none of them'}`);
    let s = await openHealth();
    check('the Health page says twice in a row, tabs held back', s.afterCrash === true && s.restored === false && s.inARow === 2,
        JSON.stringify({ afterCrash: s.afterCrash, restored: s.restored, inARow: s.inARow }));
    await b.closeTab(page);
    page = null;
    await sleep(800);
    shots('twice-in-a-row');
    const pressed = press('Bring my tabs back');
    note(`pressing the bar's button: ${pressed}`);
    const back = await until('the tabs to come back', async () => {
      const open = (await urls()).filter((u) => u.startsWith(SITE));
      return before.every((u) => open.includes(u)) ? open : null;
    }, 25000).catch(() => null);
    check('"Bring my tabs back" on the bar brings them back', !!back, back ? `${back.length} tabs` : `pressed: ${pressed}`);
  });

  if (wanted('normal')) await r.part('Closed normally', async () => {
    // Long enough that this start no longer counts as one of a row.
    await sleep(3000);
    const open = (await urls()).filter((u) => u.startsWith(SITE)).sort();
    await sleep(5000);
    const dumps = b.crashFiles().length;
    await b.close();
    check('closing the usual way crashes nothing', b.crashFiles().length === dumps, `${b.crashFiles().length} crash files, ${dumps} before`);
    await b.launch();
    await sleep(3500);
    const after = (await urls()).filter((u) => u.startsWith(SITE)).sort();
    check('closed the usual way: the tabs are back at the next start as always', open.every((u) => after.includes(u)),
        `before: ${open.length}, after: ${after.length}`);
    const s = await openHealth();
    check('and that start is an ordinary one', s.afterCrash === false, JSON.stringify({ afterCrash: s.afterCrash, inARow: s.inARow }));
  });

  r.section = 'End';
  if (!KEEP_OPEN) {
    const dumps = b.crashFiles().length;
    try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
    check('closing at the end left no crash file', b.crashFiles().length === dumps, `${b.crashFiles().length} files, ${dumps} before`);
    const came = b.extensions();
    check('no extension came into the profile by itself', came.length === 0, came.join(', ') || 'none');
  }
  if (site) site.kill();
  r.write(path.join(OUT, `${STAMP}-health-test.md`), `Health test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
    `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
    `- Test profile: \`${PROFILE}\``,
  ], [
    '## Not covered by this script',
    '',
    'A real power cut or a frozen computer (the kill is the closest a script gets), the browser running out of',
    'memory, the graphics process crashing, and the ring on a real connection loss (Wi-Fi off, or the line behind',
    'the router down): "Show me" draws the same thing without the connection going.',
    '',
  ]);
  return r.failed.length ? 1 : 0;
}

main().then((code) => process.exit(code), (e) => {
  console.error(e);
  process.exit(3);
});
