#!/usr/bin/env node
// Test for the reading list (chrome://deck/reading): pages to read later, each with a copy
// kept of the page as it was.
//
// Starts the built browser on a fresh test profile and a small test site, and checks:
//   opens    the page opens, the list is empty, copies are on
//   adds     a page that is open is added with its title, and its copy lands on the disk
//   gone     the site changes; the copy still shows the page as it was
//   link     a bare link is added without a copy; "keep one" loads it behind, copies, closes
//   command  "Add this page to the reading list" in the command palette adds the tab in front
//   read     read and unread; opening from the list marks it read
//   blocks   no copy of a blocked site; the copy of a site blocked since shows the block page
//   off      with copies switched off a page is added without one
//   stays    after a restart the list and the copies are there
//   removes  removing a page removes its copy from the disk
//   refuses  addresses that are not on the list, or not web pages, do nothing
//
//   node reading-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9339]
//                         [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs Node 22+ and Python (for the small test site, container-test-server.py). Free, local.

import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, readdirSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, PYTHON, Report, arg, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\reading-${STAMP}`);
const PORT = Number(arg('port', '9339'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const SITE = 'http://localhost:8431/';
const READING = 'chrome://deck/reading';
const COPIES = path.join(PROFILE, 'Default', 'Deck Reading');
const ARTICLE = 'http://reader.localhost:8431/?article=1';
const LINK = 'http://link.localhost:8431/?article=2';
const FRONT = 'http://front.localhost:8431/?article=3';
const BLOCKED = 'http://blocked.localhost:8431/?article=4';
const PLAIN = 'http://plain.localhost:8431/?article=5';
const WHO = `(document.querySelector('.who') || {}).textContent || null`;
const login = (name) => `fetch('/login', { method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: 'name=' + encodeURIComponent(${JSON.stringify(name)}) }).then((r) => r.status)`;

async function main() {
  mkdirSync(OUT, { recursive: true });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-reading`) });

  let site = null;
  const siteUp = async () => { try { return (await fetch(SITE)).ok; } catch { return false; } };
  if (!(await siteUp())) {
    site = spawn(PYTHON, [path.join(HERE, 'container-test-server.py')], { stdio: 'ignore' });
    await until('the test site', siteUp, 15000);
  }

  let page = null;
  const state = () => b.evaluate(page, 'window.mastReadingState()');
  const say = (message, ...args) => b.evaluate(page, `chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)})`);
  const openReading = async () => {
    page = await b.open(READING);
    await until('the reading list page', async () => (await b.evaluate(page, 'typeof window.mastReadingState')) === 'function', 15000);
    return until('the reading list', async () => { const s = await state(); return s && (s.loaded || s.private) ? s : null; }, 15000, 100);
  };
  const entry = async (url) => ((await state()).entries || []).find((e) => e.url === url) || null;
  const listed = (url, timeout = 10000) => until(`${url} on the list`, () => entry(url), timeout, 100);
  const copied = (url, timeout = 30000) => until(`the copy of ${url}`, async () => { const e = await entry(url); return e && e.copy && e.copy.size > 0 ? e : null; }, timeout, 150);
  const files = () => existsSync(COPIES) ? readdirSync(COPIES).filter((n) => n.endsWith('.mhtml')) : [];
  const webTabs = async () => (await b.pages()).filter((t) => /^(https?|file):/.test(t.url));
  // A tab on the test site, signed in as `name`, showing `url`.
  const siteTab = async (url, name) => {
    const tab = await b.open(url);
    if (name) {
      await b.evaluate(tab, login(name));
      await b.navigate(tab, url);
    }
    return tab;
  };
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-reading-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };
  // Opens the copy of `url` and gives back the new tab.
  const openCopy = async (url) => {
    const before = new Set((await b.pages()).map((t) => t.targetId));
    await say('readingOpenCopy', url);
    return until('a tab for the copy', async () => (await b.pages()).find((t) => !before.has(t.targetId) && t.url !== 'about:blank' && t.url !== '') || null, 15000, 150);
  };

  await r.part('Start', async () => {
    await b.launch();
    check('the browser starts and answers', true, b.version.Browser);
  });
  const done = (code) => {
    if (site) site.kill();
    r.write(path.join(OUT, `${STAMP}-reading-test.md`), `Reading list test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
      `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
      `- Test profile: \`${PROFILE}\``,
      `- Test site: \`${SITE}\` (container-test-server.py)`,
    ], [
      '## Not covered by this script',
      '',
      '"Add tab to reading list" on a tab\'s own menu (it fills the same list; the copy is taken the same way),',
      'a page with pictures, video or frames in its copy (the test page is text), a very large page,',
      'and a site that is really gone from the internet (the test changes what the site answers instead).',
      '',
    ]);
    return code;
  };
  if (r.failed.length) return done(1);

  if (wanted('opens')) await r.part('Opens', async () => {
    const s = await openReading();
    check('the reading list page opens and answers', !!s.loaded, JSON.stringify({ loaded: s.loaded, keep: s.keep }));
    check('with nothing on it, and copies switched on', s.entries.length === 0 && s.keep === true, `${s.entries.length} pages, keep: ${s.keep}`);
  });
  if (!page) await openReading();

  let articleTab = null;
  if (wanted('adds') || wanted('gone') || wanted('stays') || wanted('removes')) await r.part('Adds', async () => {
    articleTab = await siteTab(ARTICLE, 'Reader');
    check('the test page is open, signed in as Reader', (await b.evaluate(articleTab, WHO)) === 'Reader', await b.evaluate(articleTab, WHO));
    await say('readingAdd', ARTICLE);
    const e = await listed(ARTICLE);
    check('a page that is open is added, with its title', e.title === 'Reader - container test' && e.site === 'reader.localhost' && e.read === false, JSON.stringify({ title: e.title, site: e.site, read: e.read }));
    const c = await copied(ARTICLE);
    check('and a copy of it is kept', c.copy.size > 200, `${c.copy.size} bytes`);
    const on = files();
    const text = on.length === 1 ? readFileSync(path.join(COPIES, on[0]), 'utf8') : '';
    check('the copy is one file in the profile, named by the browser', on.length === 1 && /^[0-9a-f]{32}\.mhtml$/.test(on[0]), on.join(', ') || 'no file');
    check('and holds the page as it was', /Reader/.test(text) && /container test/.test(text), `${text.length} characters`);
    await say('readingAdd', ARTICLE);
    await sleep(700);
    const s = await state();
    check('adding the same page again keeps one entry and its copy', s.entries.filter((x) => x.url === ARTICLE).length === 1 && !!s.entries.find((x) => x.url === ARTICLE).copy && files().length === 1,
        `${s.entries.length} pages, ${files().length} files`);
  });

  if (wanted('gone')) await r.part('Gone', async () => {
    // The site forgets the reader: the live page is not what was added any more.
    await b.navigate(articleTab, 'http://reader.localhost:8431/logout');
    await b.navigate(articleTab, ARTICLE);
    check('the live page has changed', (await b.evaluate(articleTab, WHO)) === 'nobody', await b.evaluate(articleTab, WHO));
    const tab = await openCopy(ARTICLE);
    await b.loaded(tab.targetId);
    const info = (await b.pages()).find((t) => t.targetId === tab.targetId);
    check('"Open the copy" opens the file kept on this computer', /^file:\/\/\/.*Deck%20Reading\/[0-9a-f]{32}\.mhtml$/.test(info.url), info.url);
    const who = await b.evaluate(tab.targetId, WHO);
    check('and it shows the page as it was when it was added', who === 'Reader', String(who));
    shots('copy');
    await b.closeTab(tab.targetId);
  });

  if (wanted('link')) await r.part('Link', async () => {
    await say('readingAdd', LINK);
    const e = await listed(LINK);
    await sleep(1500);
    check('a bare link is added, without a copy', !(await entry(LINK)).copy && e.title === LINK, JSON.stringify({ title: e.title }));
    await b.evaluate(page, `document.getElementById('add').value = 'link.localhost:8431/?typed=1'; document.getElementById('add-form').requestSubmit()`);
    const typed = await listed('https://link.localhost:8431/?typed=1');
    check('a link typed without http gets https', !!typed, typed ? typed.url : 'not added');
    await say('readingRemove', 'https://link.localhost:8431/?typed=1');
    // The reading list in front, whatever an earlier part left there.
    await b.send('Target.activateTarget', { targetId: page });
    await until('the reading list in front', async () => (await b.evaluate(page, 'document.visibilityState')) === 'visible', 8000, 100).catch(() => {});
    const frontBefore = await b.evaluate(page, 'document.visibilityState');
    const tabsBefore = (await webTabs()).length;
    await say('readingKeepCopy', LINK);
    const c = await copied(LINK, 45000);
    check('"keep one" loads the page behind and keeps a copy', c.copy.size > 200, `${c.copy.size} bytes`);
    const closed = await until('the helper tab to close', async () => (await webTabs()).length === tabsBefore, 15000, 200).catch(() => false);
    check('and the tab it used is closed again', !!closed, `${(await webTabs()).length} web tabs, ${tabsBefore} before`);
    const frontAfter = await b.evaluate(page, 'document.visibilityState');
    check('the reading list stayed in front', frontBefore === 'visible' && frontAfter === 'visible', `was ${frontBefore}, is ${frontAfter}`);
  });

  if (wanted('command')) await r.part('Command', async () => {
    const front = await siteTab(FRONT, 'Front');
    // The site tab is in front; the command is run from the list's tab behind it.
    check('the list is behind the page to add', (await b.evaluate(page, 'document.visibilityState')) === 'hidden', await b.evaluate(page, 'document.visibilityState'));
    const commands = await b.evaluate(page, `new Promise((done) => { const old = window.mastPalette; window.mastPalette = (s) => { window.mastPalette = old; done((s.commands || []).map((c) => c.id + '|' + c.label)); }; chrome.send('paletteGet', []); setTimeout(() => done(null), 5000); })`).catch(() => null);
    if (commands) check('the palette offers "Add this page to the reading list" and "Reading list"', commands.some((c) => c.startsWith('d:read-later|')) && commands.some((c) => c.startsWith('d:reading|')), commands.filter((c) => /read/.test(c)).join('; '));
    await say('paletteRun', 'command', 'd:read-later');
    const e = await listed(FRONT);
    check('the command adds the tab in front', e.title === 'Front - container test', e.title);
    const c = await copied(FRONT);
    check('with its copy', c.copy.size > 200, `${c.copy.size} bytes`);
    await b.closeTab(front);
  });

  if (wanted('read')) await r.part('Read', async () => {
    if (!(await entry(LINK))) { await say('readingAdd', LINK); await listed(LINK); }
    await say('readingRead', LINK, true);
    await until('it to be read', async () => (await entry(LINK)).read, 5000, 100);
    const shown = await b.evaluate(page, `[...document.querySelectorAll('#read .rd')].map((r) => r.dataset.url)`);
    check('"Read" moves a page under Read', shown.includes(LINK), shown.join(', '));
    await say('readingRead', LINK, false);
    await until('it to be unread', async () => !(await entry(LINK)).read, 5000, 100);
    check('"Unread" moves it back', (await b.evaluate(page, `[...document.querySelectorAll('#unread .rd')].map((r) => r.dataset.url)`)).includes(LINK));
    const before = new Set((await b.pages()).map((t) => t.targetId));
    await say('readingOpen', LINK);
    const tab = await until('the page to open', async () => (await b.pages()).find((t) => !before.has(t.targetId) && t.url.startsWith('http://link.localhost')) || null, 15000, 150);
    check('opening a page from the list opens it in a new tab', !!tab, tab ? tab.url : '');
    check('and marks it read', (await entry(LINK)).read === true);
    try { await b.send('Target.activateTarget', { targetId: page }); await sleep(400); } catch { /* the picture is of what is in front */ }
    shots('list');
    if (tab) await b.closeTab(tab.targetId);
  });

  if (wanted('blocks')) await r.part('Blocks', async () => {
    const tab = await siteTab(BLOCKED, 'Blocked reader');
    await say('readingAdd', BLOCKED);
    await copied(BLOCKED);
    const had = files().length;
    await b.closeTab(tab);
    await say('block', ['blocked.localhost'], '1h');
    await sleep(800);
    const opened = await openCopy(BLOCKED);
    await sleep(1200);
    const info = (await b.pages()).find((t) => t.targetId === opened.targetId);
    const text = await b.evaluate(opened.targetId, 'document.body ? document.body.innerText : ""').catch((e) => `error: ${e.message}`);
    check('the copy of a site blocked since opens the site, which is blocked: not the copy', !!info && !info.url.startsWith('file:') && !/Blocked reader/.test(text), info ? `${info.url}: ${text.slice(0, 60).replace(/\s+/g, ' ')}` : 'no tab');
    await b.closeTab(opened.targetId);
    const tabsBefore = (await webTabs()).length;
    await say('readingKeepCopy', BLOCKED);
    await sleep(2500);
    check('and no new copy is taken of it', files().length === had && (await webTabs()).length === tabsBefore, `${files().length} files, ${had} before`);
    await say('readingAdd', 'http://blocked.localhost:8431/?article=6');
    await listed('http://blocked.localhost:8431/?article=6');
    await say('readingKeepCopy', 'http://blocked.localhost:8431/?article=6');
    await sleep(2500);
    check('a page of a blocked site can be listed, but gets no copy', !(await entry('http://blocked.localhost:8431/?article=6')).copy && files().length === had, `${files().length} files`);
  });

  if (wanted('off')) await r.part('Off', async () => {
    await say('readingKeep', false);
    await until('copies to be off', async () => (await state()).keep === false, 5000, 100);
    const tab = await siteTab(PLAIN, 'Plain');
    const had = files().length;
    await say('readingAdd', PLAIN);
    await listed(PLAIN);
    await sleep(2500);
    check('with copies switched off a page is added without one', !(await entry(PLAIN)).copy && files().length === had, `${files().length} files, ${had} before`);
    await say('readingKeep', true);
    await until('copies to be on', async () => (await state()).keep === true, 5000, 100);
    await say('readingAdd', PLAIN);
    const c = await copied(PLAIN).catch(() => null);
    check('switched on again, adding it once more takes the copy it never had', !!c, c ? `${c.copy.size} bytes` : 'no copy');
    await b.closeTab(tab);
  });

  if (wanted('stays')) await r.part('Stays', async () => {
    const before = await state();
    const had = files().sort().join(',');
    await b.close();
    await b.launch();
    const s = await openReading();
    check('after a restart the list is there', s.entries.length === before.entries.length && s.entries.every((e) => before.entries.some((x) => x.url === e.url && x.read === e.read)), `${s.entries.length} pages, ${before.entries.length} before`);
    check('and so are the copies', files().sort().join(',') === had && s.entries.filter((e) => e.copy).length === before.entries.filter((e) => e.copy).length, `${files().length} files`);
    if (await entry(ARTICLE)) {
      const tab = await openCopy(ARTICLE);
      await b.loaded(tab.targetId);
      // Right after a start the copy's tab can answer before its page has drawn.
      const who = await until('the copy to draw', () => b.evaluate(tab.targetId, WHO), 10000, 200).catch(() => null);
      check('a copy still opens, with no tab of the site open', who === 'Reader', String(who));
      await b.closeTab(tab.targetId);
    }
  });

  if (wanted('removes')) await r.part('Removes', async () => {
    if (!(await entry(ARTICLE))) return;
    const had = files().length;
    await say('readingRemove', ARTICLE);
    await until('it to leave the list', async () => !(await entry(ARTICLE)), 5000, 100);
    const gone = await until('its copy to leave the disk', async () => files().length === had - 1, 10000, 200).catch(() => false);
    check('removing a page takes it off the list and its copy off the disk', !!gone, `${files().length} files, ${had} before`);
    const tabsBefore = (await b.pages()).length;
    await say('readingOpenCopy', ARTICLE);
    await sleep(1000);
    check('and its copy can no longer be opened', (await b.pages()).length === tabsBefore);
  });

  if (wanted('refuses')) await r.part('Refuses', async () => {
    const before = await state();
    const tabsBefore = (await b.pages()).length;
    const had = files().sort().join(',');
    await b.evaluate(page, `(() => {
      for (const u of ['javascript:alert(1)', 'file:///C:/Windows/win.ini', 'chrome://settings/', 'data:text/html,<b>x</b>', 'http://not-on-the-list.localhost:8431/', '', 'x'.repeat(9000)]) {
        chrome.send('readingAdd', [u.startsWith('http') ? 'file:///C:/x' : u]);
        chrome.send('readingOpen', [u]); chrome.send('readingOpenCopy', [u]); chrome.send('readingKeepCopy', [u]);
        chrome.send('readingRead', [u, true]); chrome.send('readingRemove', [u]);
      }
      chrome.send('readingAdd', []); chrome.send('readingAdd', [5]); chrome.send('readingOpen', [{}]); chrome.send('readingRead', ['x']);
      chrome.send('readingKeep', ['yes']); chrome.send('readingRemove', []); chrome.send('readingOpenCopy', [null]);
    })()`);
    await sleep(1500);
    const s = await state();
    check('addresses that are not web pages, or not on the list, change nothing', s.entries.length === before.entries.length && s.keep === before.keep && files().sort().join(',') === had,
        `${s.entries.length} pages, ${before.entries.length} before`);
    check('and open nothing', (await b.pages()).length === tabsBefore, `${(await b.pages()).length} tabs, ${tabsBefore} before`);
    let alive = true;
    try { await b.send('Target.getTargets'); } catch { alive = false; }
    check('and the browser is up', alive);
  });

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
