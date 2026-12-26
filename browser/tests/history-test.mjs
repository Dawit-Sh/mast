#!/usr/bin/env node
// Test for the History page (chrome://deck/history, Ctrl+H): a day, a week or a month of
// visits with the numbers behind them, and how each page was reached.
//
// Starts the built browser on a fresh test profile, visits pages of a small test site in
// different ways, and checks what the page then says:
//   opens    the page opens, answers, and an unused browser has nothing to show
//   counts   visits, different pages and sites are counted right; by hour and by day add up
//   how      typed, a link on the same site, a link from another site and a form are told apart
//   filters  one site, one way of getting there, and words narrow the list; the numbers stay
//   views    week and month hold the day; another day is empty
//   command  the History command (Ctrl+H) opens this page
//   forgets  one page can be forgotten, and a whole day
//
//   node history-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9337]
//                         [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs Node 22+ and Python (for the small test site, container-test-server.py). Free, local.

import { spawn } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, PYTHON, Report, arg, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\history-${STAMP}`);
const PORT = Number(arg('port', '9337'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const SITE = 'http://localhost:8431/';
const HISTORY = 'chrome://deck/history';
const A = 'http://alpha.localhost:8431';
const B = 'http://bravo.localhost:8431';
const C = 'http://charlie.localhost:8431';

async function main() {
  mkdirSync(OUT, { recursive: true });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-history`) });

  let site = null;
  const siteUp = async () => { try { return (await fetch(SITE)).ok; } catch { return false; } };
  if (!(await siteUp())) {
    site = spawn(PYTHON, [path.join(HERE, 'container-test-server.py')], { stdio: 'ignore' });
    await until('the test site', siteUp, 15000);
  }

  let page = null;
  const state = () => b.evaluate(page, 'window.mastHistoryState()');
  // Waits for the page to have an answer to its newest question.
  const settled = async () => {
    await sleep(150);
    return until('an answer from history', async () => { const s = await state(); return s.ready ? s : null; }, 15000, 100);
  };
  const again = async () => { await b.evaluate(page, 'ask()'); return settled(); };
  const openHistory = async () => {
    page = await b.open(HISTORY);
    await until('the History page', async () => (await b.evaluate(page, 'typeof window.mastHistoryState')) === 'function', 15000);
    return settled();
  };
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-history-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };
  // Follows a link on the page in `tab`, the way a click does.
  const click = async (tab, href) => {
    await b.evaluate(tab, `(() => { const a = document.createElement('a'); a.href = ${JSON.stringify(href)}; a.textContent = 'next'; document.body.append(a); a.click(); })()`, { gesture: true });
    await until(`the page ${href}`, async () => {
      try { return (await b.evaluate(tab, 'location.href')) === href && (await b.evaluate(tab, 'document.readyState')) === 'complete'; } catch { return false; }
    }, 20000, 150);
    await sleep(250);
  };

  await r.part('Start', async () => {
    await b.launch();
    check('the browser starts and answers', true, b.version.Browser);
  });
  const done = (code) => {
    r.write(path.join(OUT, `${STAMP}-history-test.md`), `History test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
      `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
      `- Test profile: \`${PROFILE}\``,
    ], [
      '## Not covered by this script',
      '',
      'A long history (months of real use: the page reads at most 40,000 visits a view, and how long that takes',
      'on a big history was not measured here), a private window, visits from a bookmark or from a search in',
      'the address bar (a script cannot press those), and time spent on pages over a real day.',
      '',
    ]);
    if (site) site.kill();
    return code;
  };
  if (r.failed.length) return done(1);

  if (wanted('opens')) await r.part('Opens', async () => {
    const t0 = Date.now();
    const s = await openHistory();
    check('the History page opens and answers', s.ready && s.view === 'day', `${Date.now() - t0} ms; "${s.label}"`);
    check('a browser that has visited nothing has nothing to show', s.total === 0 && s.rows.length === 0, `${s.total} visits`);
    const words = await b.evaluate(page, `document.getElementById('list').textContent`);
    check('and says so', /Nothing was visited/.test(words), words.slice(0, 60));
  });

  // The visits: typed, a link on the same site, a link to another site, a form.
  let tab = null;
  await r.part('Visiting', async () => {
    tab = await b.open(`${A}/`);
    // Chromium files the first visit to a host with no public ending (like these test hosts,
    // or a name on an office network) as typed, so that the address bar learns the name.
    // Sites on the internet are not touched by that. Each host is visited by address first.
    for (const host of [B, C]) await b.navigate(tab, `${host}/?p=known`);
    check('typed address', (await b.navigate(tab, `${A}/?p=typed`)) === '', `${A}/?p=typed`);
    await click(tab, `${A}/?p=second`);
    await click(tab, `${B}/?p=from-alpha`);
    await b.evaluate(tab, `(() => { const f = document.createElement('form'); f.action = ${JSON.stringify(C + '/')}; f.method = 'get';
      const i = document.createElement('input'); i.name = 'p'; i.value = 'form'; f.append(i); document.body.append(f); f.submit(); })()`, { gesture: true });
    await until('the form to arrive', async () => {
      try { return (await b.evaluate(tab, 'location.href')) === `${C}/?p=form`; } catch { return false; }
    }, 20000, 150);
    await click(tab, `${C}/?p=last`);
    await sleep(800);
  });

  let day = null;
  if (wanted('counts')) await r.part('Counts', async () => {
    if (!page) await openHistory();
    const t0 = Date.now();
    day = await again();
    note(`the day's answer took ${Date.now() - t0} ms (${day.total} visits)`);
    check('every page opened is a visit', day.total >= 8, `${day.total} visits: ${day.rows.map((v) => v.url.replace('http://', '')).join(', ')}`);
    check('different pages are counted once each', day.pages >= 8 && day.pages <= day.total, `${day.pages} pages`);
    check('the sites are counted', day.sites === 3, `${day.sites} sites: ${day.top.map((s) => `${s.site} ${s.visits}`).join(', ')}`);
    const hours = day.hours.reduce((a, n) => a + n, 0);
    check('by hour adds up to the day', hours === day.total && day.hours[new Date().getHours()] > 0, `${hours} in the hours, ${day.total} in all`);
    const today = day.days.find((d) => d.t === day.from);
    check('the calendar has today with the same number', !!today && today.visits === day.total, today ? `${today.visits}` : 'today is not in the calendar');
    check('the newest visit is first', day.rows.length >= 2 && day.rows[0].t >= day.rows[1].t && day.rows[0].url === `${C}/?p=last`, day.rows[0] ? day.rows[0].url : 'no rows');
    const shown = await b.evaluate(page, `[document.getElementById('n-visits').textContent, document.querySelectorAll('#bars button').length, document.querySelectorAll('#cal button').length, document.querySelectorAll('#list .vr').length].join(',')`);
    check('the page shows it: the number, 24 hour bars, 42 calendar days, a row a visit', shown === `${day.total},24,42,${day.rows.length}`, shown);
    shots('day');
  });

  if (wanted('how')) await r.part('How', async () => {
    if (!day) { if (!page) await openHistory(); day = await again(); }
    const row = (url) => day.rows.find((v) => v.url === url) || {};
    check('a typed address is "typed"', row(`${A}/?p=typed`).how === 'typed', JSON.stringify(row(`${A}/?p=typed`).how));
    const same = row(`${A}/?p=second`);
    check('a link on the same site is a link, with the page it was on', same.how === 'link' && same.fromSite === 'alpha.localhost', `${same.how}, from "${same.fromSite}": "${same.words}"`);
    const other = row(`${B}/?p=from-alpha`);
    check('a link from another site is told apart, with the site it came from', other.how === 'referral' && other.fromSite === 'alpha.localhost' && /a link from alpha\.localhost/.test(other.words),
        `${other.how}, from "${other.fromSite}": "${other.words}"`);
    check('a form is a form', row(`${C}/?p=form`).how === 'form', JSON.stringify(row(`${C}/?p=form`).how));
    const sum = Object.values(day.how).reduce((a, n) => a + n, 0);
    check('"How you got there" adds up to the day', sum === day.total, `${JSON.stringify(day.how)} = ${sum} of ${day.total}`);
  });

  if (wanted('filters')) await r.part('Filters', async () => {
    if (!page) await openHistory();
    await b.evaluate(page, `window.mastHistoryFilter('site', 'bravo.localhost')`);
    let s = await settled();
    check('one site: only its visits are listed', s.rows.length >= 1 && s.rows.every((v) => v.site === 'bravo.localhost') && s.matched === s.rows.length, `${s.matched} of ${s.total}`);
    check('and the numbers of the day stay', s.total === (day ? day.total : s.total) && s.sites === 3, `${s.total} visits, ${s.sites} sites`);
    await b.evaluate(page, `window.mastHistoryFilter('site', '')`);
    await b.evaluate(page, `window.mastHistoryFilter('how', 'typed')`);
    s = await settled();
    check('one way of getting there: only those', s.rows.length >= 1 && s.rows.every((v) => v.how === 'typed'), `${s.matched} typed`);
    await b.evaluate(page, `window.mastHistoryFilter('how', '')`);
    await b.evaluate(page, `window.mastHistoryFilter('text', 'P=SECOND')`);
    s = await settled();
    check('words find a visit, whatever the capitals', s.rows.length === 1 && s.rows[0].url === `${A}/?p=second`, s.rows.map((v) => v.url).join(', '));
    await b.evaluate(page, `window.mastHistoryFilter('text', 'no such page anywhere')`);
    s = await settled();
    check('words that fit nothing list nothing', s.rows.length === 0 && s.matched === 0, `${s.matched}`);
    await b.evaluate(page, `window.mastHistoryFilter('text', '')`);
    await settled();
  });

  if (wanted('views')) await r.part('Views', async () => {
    if (!page) await openHistory();
    const d = await again();
    await b.evaluate(page, `window.mastHistoryGo('week', Date.now())`);
    const w = await settled();
    check('the week holds the day', w.view === 'week' && w.total >= d.total && w.to - w.from === 7 * 86400000, `${w.total} in "${w.label}"`);
    const bars = await b.evaluate(page, `document.querySelectorAll('#bars button').length`);
    check('with a bar a day', bars === 7, `${bars} bars`);
    await b.evaluate(page, `window.mastHistoryGo('month', Date.now())`);
    const m = await settled();
    check('the month holds the week', m.view === 'month' && m.total >= w.total, `${m.total} in "${m.label}"`);
    shots('month');
    await b.evaluate(page, `window.mastHistoryGo('day', Date.now() - 86400000)`);
    const y = await settled();
    check('yesterday is its own day, and empty here', y.total === 0 && y.to === d.from, `${y.total} in "${y.label}"`);
    const cal = y.days.find((x) => x.t === d.from);
    check('while the calendar still shows today as busy', !!cal && cal.visits === d.total, cal ? `${cal.visits}` : 'not there');
    await b.evaluate(page, `window.mastHistoryGo('day', Date.now() + 5 * 86400000)`);
    const f = await settled();
    check('a day that has not come yet is not gone to', f.from === d.from, `"${f.label}"`);
  });

  if (wanted('command')) await r.part('Command', async () => {
    if (!page) await openHistory();
    const id = await b.evaluate(page, `new Promise((resolve) => { const old = window.mastPalette;
      window.mastPalette = (s) => { window.mastPalette = old; resolve((s.commands.find((c) => c.label === 'History') || {}).id || ''); };
      chrome.send('paletteGet', []); })`);
    check('"History" is a command', /^c:\d+$/.test(id), id);
    await b.closeTab(page);
    page = null;
    const other = await b.open(`${A}/`);
    const before = (await b.pages()).filter((t) => t.url.startsWith(HISTORY)).length;
    const asker = await b.open('chrome://deck/health');
    await b.evaluate(asker, `chrome.send('paletteRun', ['command', ${JSON.stringify(id)}])`);
    const opened = await until('the History page', async () => (await b.pages()).find((t) => t.url.startsWith(HISTORY)), 10000, 200).catch(() => null);
    check('the History command (Ctrl+H) opens this page, not Chromium\'s', before === 0 && !!opened, opened ? opened.url : (await b.pages()).map((t) => t.url).join(', '));
    await b.closeTab(other);
    if (opened) {
      page = opened.targetId;
      await until('the History page', async () => (await b.evaluate(page, 'typeof window.mastHistoryState')) === 'function', 15000);
      await settled();
    }
  });

  if (wanted('forgets')) await r.part('Forgets', async () => {
    if (!page) await openHistory();
    const before = await again();
    const url = `${A}/?p=second`;
    await b.evaluate(page, `chrome.send('historyForget', [${JSON.stringify(url)}])`);
    await sleep(600);
    let s = await again();
    check('one page can be forgotten', !s.rows.some((v) => v.url === url) && s.total === before.total - before.rows.filter((v) => v.url === url).length,
        `${before.total} visits before, ${s.total} after`);
    await b.evaluate(page, `chrome.send('historyForget', ['javascript:alert(1)']); chrome.send('historyForget', []); chrome.send('historyForgetRange', ['x']); chrome.send('historyRange', []); chrome.send('historyRange', [{ from: 5, to: 1 }])`);
    await sleep(500);
    const still = await again();
    check('broken messages change nothing', still.total === s.total, `${still.total} visits`);
    await b.evaluate(page, `document.getElementById('forget').click()`);
    const asked = await b.evaluate(page, `!document.getElementById('ask').hidden && document.getElementById('ask-text').textContent`);
    check('forgetting a day asks first', /Forget all/.test(String(asked)), String(asked));
    await b.evaluate(page, `document.getElementById('ask-no').click()`);
    s = await again();
    check('"Keep" keeps', s.total === still.total, `${s.total} visits`);
    await b.evaluate(page, `document.getElementById('forget').click(); document.getElementById('ask-yes').click()`);
    s = await until('the day to be forgotten', async () => { const x = await again(); return x.total === 0 ? x : null; }, 15000, 400).catch(() => null);
    check('"Forget them" forgets the day', !!s && s.total === 0 && s.rows.length === 0, s ? '0 visits' : `${(await state()).total} visits left`);
  });

  // A picture of the page itself (the two above show whatever tab was in front).
  try { await b.send('Target.activateTarget', { targetId: page }); await sleep(600); shots('page'); } catch { /* no picture */ }
  r.section = 'End';
  if (!KEEP_OPEN) {
    try { await b.close(); } catch (e) { note(`closing: ${e.message}`); }
    // A crash while closing shows nowhere else: the window is gone either way.
    const left = b.crashFiles();
    check('nothing crashed, closing included: no crash file in the profile', left.length === 0, left.join(', ') || 'none');
    const came = b.extensions();
    check('no extension came into the profile by itself', came.length === 0, came.join(', ') || 'none');
  }
  return done(r.failed.length ? 1 : 0);
}

main().then((code) => process.exit(code), (e) => {
  console.error(e);
  process.exit(3);
});
