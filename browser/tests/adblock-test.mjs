#!/usr/bin/env node
// Test for the built-in ad blocker: uBlock Origin, shipped inside the browser
// (browser/extensions/README.md).
//
// Starts the built browser on a fresh test profile, with every host name pointed at a small
// server on this PC, and checks what a script can see:
//   loaded     the extension is running, from beside the browser, with nothing put into
//              the profile's own extensions
//   blocks     a page's requests to ad and tracker hosts (names its lists really hold) never
//              reach the server, while the page's own and an ordinary third party's do
//   hides      the page's ad boxes are hidden, its story is not
//   pages      the extension's own pages open (its dashboard, its pop-up)
//   container  the same in a tab of a container
//   private    the same in a private window
//   button     its button starts pinned in the bar, and taken off it stays off; a second
//              start blocks again (and notes the known gap: a tab the browser brings
//              back at that start loads before the extension is up)
//   off        with the setting off it is not loaded and the same requests arrive
//
// "Blocked" is judged at the server: a request that never arrived. Nothing leaves this PC:
// every name, the extension's own list servers included, resolves to 127.0.0.1.
//
//   node adblock-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9343] [--site-port 8494]
//                         [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs Node 22+. Free, local.

import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, Report, arg, shipped, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\adblock-${STAMP}${two(now.getSeconds())}`);  // a new one each run
const PORT = Number(arg('port', '9343'));
const SITE_PORT = Number(arg('site-port', '8494'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const FLAGS = ['--host-resolver-rules=MAP * 127.0.0.1', '--window-size=1300,800'];
const PREFS = path.join(PROFILE, 'Default', 'Preferences');
const BUNDLED = path.join(shipped(EXE, 'mast-extensions'), 'ubo');
const SPEC = JSON.parse(readFileSync(path.join(HERE, '..', 'extensions', 'ublock-origin', 'extension.json'), 'utf8'));
const ID = SPEC.id;

// The page's own site, an ordinary third party, and ad and tracker hosts that the lists
// uBlock Origin ships with name (EasyList, EasyPrivacy, Peter Lowe's).
const SITE = 'news.deck-test.example';
const PLAIN = 'cdn.deck-test.example';
const AD_SCRIPTS = ['ib.adnxs.com', 'cdn.taboola.com'];
const AD_PIXEL = 'sb.scorecardresearch.com';
const AD_FRAME = 'widgets.outbrain.com';
const AD_HOSTS = [...AD_SCRIPTS, AD_PIXEL, AD_FRAME];
const at = (host, file, n) => `http://${host}:${SITE_PORT}/${file}?n=${n}`;

const GIF = Buffer.from('R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7', 'base64');
const hits = [];  // every request that reached the server: { host, file, n, t }
// Each visit's address is new, across runs too: a tab the browser restores from the run
// before asks for its old address, and that must not be counted as this run's visit.
const RUN = Date.now().toString(36);
const page = (n) => `<!doctype html><meta charset="utf-8"><title>Deck test news</title>
<h1>Front page</h1>
<div class="ad_banner" id="box1" style="height:60px">an ad banner</div>
<div id="ad_banner" style="height:60px">an ad banner, by its id</div>
<div class="sponsored-ad" id="box3" style="height:60px">a sponsored ad</div>
<p class="story" id="story">A story the reader came for.</p>
<script src="${at(PLAIN, 'lib.js', n)}"></script>
${AD_SCRIPTS.map((h) => `<script src="${at(h, 'ad.js', n)}"></script>`).join('\n')}
<img id="pixel" src="${at(AD_PIXEL, 'pixel.gif', n)}">
<iframe id="frame" src="${at(AD_FRAME, 'frame.html', n)}"></iframe>`;
const server = createServer((req, res) => {
  const host = (req.headers.host || '').split(':')[0];
  const url = new URL(req.url, 'http://x');
  const file = url.pathname.slice(1);
  hits.push({ host, file, n: url.searchParams.get('n') || '', t: Date.now() });
  const send = (type, body) => { res.writeHead(200, { 'content-type': type, 'cache-control': 'no-store' }); res.end(body); };
  if (file === '') return send('text/html; charset=utf-8', page(url.searchParams.get('n') || '0'));
  if (file === 'lib.js' || file === 'ad.js') return send('text/javascript', `(window.loadedFrom = window.loadedFrom || []).push(${JSON.stringify(host)});`);
  if (file === 'pixel.gif') return send('image/gif', GIF);
  if (file === 'frame.html') return send('text/html', '<p>a frame</p>');
  res.writeHead(404);
  res.end();
});

// Sends one message from the spaces page and resolves with the state it answers with.
const spacesCall = (message, args) => `new Promise((resolve, reject) => {
  const old = window.mastSpaces;
  const timer = setTimeout(() => { window.mastSpaces = old; reject(new Error('the spaces page got no answer to ${message}')); }, 12000);
  window.mastSpaces = (state) => { clearTimeout(timer); window.mastSpaces = old; try { old(state); } catch (e) {} resolve(state); };
  chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)});
})`;

async function main() {
  mkdirSync(OUT, { recursive: true });
  await new Promise((resolve, reject) => { server.once('error', reject); server.listen(SITE_PORT, '127.0.0.1', resolve); });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-adblock`) });
  let started = 0;
  let round = 0;
  let lastVisit = '';

  const running = async () => (await b.send('Target.getTargets')).targetInfos.filter((t) => t.url.startsWith(`chrome-extension://${ID}/`));
  // Loads the test page in `tab` and says what arrived at the server and what the page saw.
  const visit = async (tab) => {
    const n = `${RUN}-${++round}`;
    lastVisit = n;
    const error = await b.navigate(tab, `http://${SITE}:${SITE_PORT}/?n=${n}`);
    await sleep(700);
    const seen = hits.filter((h) => h.n === n).map((h) => h.host);
    const saw = error ? null : await b.evaluate(tab, `({
      loaded: window.loadedFrom || [], pixel: document.getElementById('pixel').naturalWidth,
      boxes: ['box1', 'ad_banner', 'box3'].map((id) => getComputedStyle(document.getElementById(id)).display),
      story: getComputedStyle(document.getElementById('story')).display,
    })`);
    return { n, error, seen, saw, ads: AD_HOSTS.filter((h) => seen.includes(h)), plain: seen.includes(PLAIN), own: seen.includes(SITE) };
  };
  // Visits until the ad hosts stay unasked (the extension reads its lists for a moment after
  // it starts), or says what the last visit saw.
  const untilBlocked = async (tab, seconds = 90) => {
    const deadline = Date.now() + seconds * 1000;
    let v = await visit(tab);
    while ((v.error || v.ads.length || !v.plain) && Date.now() < deadline) {
      await sleep(1500);
      v = await visit(tab);
    }
    return v;
  };
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-adblock-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };

  await r.part('Start', async () => {
    await b.launch(FLAGS);
    started = Date.now();
    check('the browser starts and answers', true, b.version.Browser);
  });
  const done = (code) => {
    server.close();
    r.write(path.join(OUT, `${STAMP}-adblock-test.md`), `Ad blocker test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
      `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
      `- Test profile: \`${PROFILE}\``,
      `- ${SPEC.name} ${SPEC.version}, id \`${ID}\``,
    ], [
      '## Not covered by this script',
      '',
      'Real websites and video ads (the hosts here are real ad hosts, the pages are made up), the extension\'s button',
      'in the browser\'s window and its pop-up opening from it (a picture is taken), its lists updating from the',
      'internet (every name resolves to this PC here). The first seconds after the browser starts are measured',
      'and noted, not judged: the extension cannot see a request made before it is up (KNOWN GAP above).',
      '',
    ]);
    return code;
  };
  if (r.failed.length) return done(1);

  if (wanted('loaded')) await r.part('Loaded', async () => {
    check('the extension is beside the browser', existsSync(path.join(BUNDLED, 'manifest.json')), BUNDLED);
    const manifest = existsSync(path.join(BUNDLED, 'manifest.json')) ? JSON.parse(readFileSync(path.join(BUNDLED, 'manifest.json'), 'utf8')) : {};
    check('it is the version the repo names, with the repo\'s key', manifest.version === SPEC.version && manifest.key === SPEC.key, `${manifest.name} ${manifest.version}`);
    const up = await until('the extension to start', async () => { const t = await running(); return t.length ? t : null; }, 60000, 300).catch(() => []);
    check('it is running, by itself, in a new profile', up.length > 0, up.map((t) => `${t.type} ${t.url.replace(`chrome-extension://${ID}`, '')}`).join(', ') || 'no page of it');
    note(`running ${((Date.now() - started) / 1000).toFixed(1)} s after the browser started`);
    const came = b.extensions();
    check('and nothing was put into the profile\'s own extensions', came.length === 0, came.join(', ') || 'none');
  });

  let tab = null;
  if (wanted('blocks')) await r.part('Blocks', async () => {
    tab = await b.open('about:blank');
    const v = await untilBlocked(tab);
    note(`blocking ${((Date.now() - started) / 1000).toFixed(1)} s after the browser started, on visit ${v.n.split('-')[1]}`);
    check('the page itself loads', !v.error && v.own, v.error || 'loaded');
    check('an ordinary third party\'s script is asked for and runs', v.plain && v.saw && v.saw.loaded.includes(PLAIN), `the server got ${v.seen.join(', ')}`);
    for (const host of AD_SCRIPTS) check(`the script from ${host} is never asked for`, !v.seen.includes(host) && v.saw && !v.saw.loaded.includes(host), v.seen.includes(host) ? 'it reached the server' : 'not at the server, not run');
    check(`the tracking pixel from ${AD_PIXEL} is never asked for`, !v.seen.includes(AD_PIXEL) && v.saw && v.saw.pixel === 0, v.seen.includes(AD_PIXEL) ? 'it reached the server' : 'not at the server');
    check(`the frame from ${AD_FRAME} is never asked for`, !v.seen.includes(AD_FRAME), v.seen.includes(AD_FRAME) ? 'it reached the server' : 'not at the server');
    const again = await visit(tab);
    check('and on the next visit the same', !again.ads.length && again.plain, again.ads.join(', ') || 'none of the ad hosts');
  });

  if (wanted('hides')) await r.part('Hides', async () => {
    if (!tab) { tab = await b.open('about:blank'); await untilBlocked(tab); }
    const look = () => b.evaluate(tab, `({ boxes: ['box1', 'ad_banner', 'box3'].map((id) => getComputedStyle(document.getElementById(id)).display), story: getComputedStyle(document.getElementById('story')).display })`);
    const s = await until('the ad boxes to go', async () => { const x = await look(); return x.boxes.every((d) => d === 'none') ? x : null; }, 15000, 300).catch(() => look());
    check('the box with an ad class is hidden', s.boxes[0] === 'none', `.ad_banner: ${s.boxes[0]}`);
    check('the box with an ad id is hidden', s.boxes[1] === 'none', `#ad_banner: ${s.boxes[1]}`);
    check('the "sponsored" box is hidden', s.boxes[2] === 'none', `.sponsored-ad: ${s.boxes[2]}`);
    check('the story is not', s.story !== 'none', s.story);
    shots('page');
  });

  if (wanted('pages')) await r.part('Pages', async () => {
    const dash = await b.open(`chrome-extension://${ID}/dashboard.html`);
    const title = await until('the dashboard', async () => { const t = await b.evaluate(dash, 'document.title'); return t || null; }, 15000, 200).catch(() => '');
    check('the extension\'s dashboard opens', /uBlock/i.test(title), title || 'no title');
    shots('bar-pinned');
    const frames = await b.evaluate(dash, `document.querySelectorAll('iframe, .tabButton, [data-pane]').length`);
    check('and has its panes', frames > 0, `${frames} parts`);
    shots('dashboard');
    await b.closeTab(dash);
    const pop = await b.open(`chrome-extension://${ID}/popup-fenix.html`);
    const there = await until('the pop-up', async () => (await b.evaluate(pop, `!!document.getElementById('switch') || !!document.querySelector('#basicTools, #panes')`)) || null, 15000, 200).catch(() => false);
    check('its pop-up page opens with the switch', !!there, there ? 'there' : await b.evaluate(pop, 'document.body ? document.body.innerText.slice(0, 80) : ""'));
    await b.closeTab(pop);
  });

  if (wanted('container')) await r.part('Container', async () => {
    const spaces = await b.open('chrome://deck/spaces');
    await until('the spaces page', async () => (await b.evaluate(spaces, `typeof window.mastSpaces`)) === 'function', 15000);
    await b.evaluate(spaces, spacesCall('containerNew', ['Ads', 2, 'keep']));
    const state = await b.evaluate(spaces, spacesCall('spacesGet', []));
    const c = state.containers.find((x) => x.name === 'Ads');
    check('a container is made', !!c, c ? c.id : 'not in the list');
    const before = new Set((await b.pages()).map((t) => t.targetId));
    await b.evaluate(spaces, `chrome.send('containerOpen', [${JSON.stringify(c.id)}])`);
    const fresh = await until('the container\'s tab', async () => (await b.pages()).find((t) => !before.has(t.targetId)), 20000);
    const v = await untilBlocked(fresh.targetId, 45);
    check('in a container\'s tab the page loads and the ordinary third party is asked', !v.error && v.own && v.plain, v.error || `the server got ${v.seen.join(', ')}`);
    check('and none of the ad hosts is', v.ads.length === 0, v.ads.join(', ') || 'none');
    check('and the ad boxes are hidden', v.saw && (await until('the boxes', async () => { const d = await b.evaluate(fresh.targetId, `['box1', 'ad_banner', 'box3'].map((id) => getComputedStyle(document.getElementById(id)).display)`); return d.every((x) => x === 'none') ? d : null; }, 15000, 300).catch(() => null)) !== null, 'hidden');
    await b.closeTab(fresh.targetId);
    await b.closeTab(spaces);
  });

  if (wanted('private')) await r.part('Private', async () => {
    await b.close();
    await b.launch([...FLAGS, '--incognito']);
    const first = await until('the private window\'s tab', async () => (await b.pages())[0], 20000);
    const priv = await b.evaluate(first.targetId, `new Promise((done) => { if (!navigator.storage || !navigator.storage.estimate) return done('?'); navigator.storage.estimate().then((e) => done(String(e.quota))); })`).catch(() => '?');
    note(`private window: storage quota ${priv}`);
    const v = await untilBlocked(first.targetId, 90);
    check('in a private window the page loads and the ordinary third party is asked', !v.error && v.own && v.plain, v.error || `the server got ${v.seen.join(', ')}`);
    check('and none of the ad hosts is', v.ads.length === 0, v.ads.join(', ') || 'none');
    await b.close();
    await b.launch(FLAGS);
  });

  if (wanted('button')) await r.part('Button', async () => {
    if (!lastVisit) { const t = await b.open('about:blank'); await untilBlocked(t); }
    const open = lastVisit;  // the page a tab is showing when the browser closes
    await b.close();
    const read = () => JSON.parse(readFileSync(PREFS, 'utf8'));
    const pinned = (all) => ((all.extensions || {}).pinned_extensions || []);
    let all = read();
    check('its button starts pinned in the bar', pinned(all).includes(ID), pinned(all).join(', ') || 'nothing pinned');
    check('and that is noted, so it happens once', ((all.mast || {}).adblock || {}).pinned_once === true, JSON.stringify((all.mast || {}).adblock));
    all.extensions.pinned_extensions = pinned(all).filter((x) => x !== ID);
    writeFileSync(PREFS, JSON.stringify(all));
    const again = Date.now();
    await b.launch(FLAGS);
    await until('the extension to start', async () => { const t = await running(); return t.length ? t : null; }, 60000, 300);
    // A second start, with the lists it made ready the first time: how soon it blocks.
    const t2 = await b.open('about:blank');
    const first = await visit(t2);
    const v2 = first.ads.length || !first.plain ? await untilBlocked(t2, 60) : first;
    note(`second start: a page opened ${((Date.now() - again) / 1000).toFixed(1)} s in ${first.ads.length ? `let ${first.ads.length} of ${AD_HOSTS.length} ad hosts through` : 'was filtered'}; blocking by visit ${Number(v2.n.split('-')[1]) - Number(first.n.split('-')[1]) + 1}`);
    check('on a second start it blocks again', !v2.ads.length && v2.plain, v2.ads.join(', ') || 'none of the ad hosts');
    // The known gap (extensions/README.md): a tab the browser brings back when it starts
    // loads before the extension is up. Measured, not judged.
    const back = hits.filter((h) => h.n === open && h.t >= again);
    const got = AD_HOSTS.filter((h) => back.some((x) => x.host === h));
    note(back.length
      ? `KNOWN GAP: the tab brought back at that start loaded ${((back[0].t - again) / 1000).toFixed(1)} s in, before the extension was up: ${got.length} of ${AD_HOSTS.length} ad hosts were asked`
      : 'no tab was brought back at that start');
    shots('bar');
    await sleep(1500);
    await b.close();
    all = read();
    check('taken off the bar, it stays off after a restart', !pinned(all).includes(ID), pinned(all).join(', ') || 'nothing pinned');
    await b.launch(FLAGS);
  });

  if (wanted('off')) await r.part('Off', async () => {
    await b.close();
    const all = JSON.parse(readFileSync(PREFS, 'utf8'));
    all.mast = all.mast || {};
    all.mast.adblock = { ...(all.mast.adblock || {}), builtin: false };
    writeFileSync(PREFS, JSON.stringify(all));
    await b.launch(FLAGS);
    const t = await b.open('about:blank');
    await sleep(8000);
    const up = await running();
    check('with the setting off the extension is not loaded', up.length === 0, up.map((x) => x.url).join(', ') || 'no page of it');
    const v = await visit(t);
    check('and the same page\'s requests to the ad hosts arrive', v.ads.length === AD_HOSTS.length && v.plain, `the server got ${v.seen.join(', ')}`);
    check('and its ad boxes show', !!v.saw && v.saw.boxes.every((d) => d !== 'none'), v.saw ? v.saw.boxes.join(', ') : 'no page');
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
