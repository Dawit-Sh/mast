#!/usr/bin/env node
// Test for the built-in pictures (Customize): the night paintings, their turns every few
// days, and the painting's name and painter written on the new tab page.
//
// Starts the built browser on a fresh test profile and checks what a script can see:
//   set        every built-in picture is beside the browser, small enough, has a small
//              copy for Customize, a title, a painter and a year, and a line in CREDITS.md
//   starts     a new profile opens on the first night painting, with turns every two days
//   caption    its title and painter are written bottom left, in the page's own font,
//              clear of the dock, the saved sites and the Customize button
//   turns      once its days are over the next painting comes in, one step however long
//              the browser was away, and the picture in the profile is that painting's file
//   stays      "Never" stops the turns; a picture of the other kind, an uploaded one or
//              none stays; an unknown picture changes nothing
//   follows    a new tab page that was already open follows a change made on another
//   customize  the dialog shows every picture and the turns switch, and fits the window
//
// The clock is not waited on: "two days later" is the time of the last change, moved back
// in the profile's saved settings while the browser is closed.
//
//   node pictures-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9342]
//                          [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs Node 22+. Free, local.

import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, Report, arg, shipped, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\pictures-${STAMP}`);
const PORT = Number(arg('port', '9342'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const NEW_TAB = 'chrome://newtab/';
// Wide enough for the caption (it steps aside under 1100 px), and inside a small screen.
const WINDOW = ['--window-size=1400,820'];
const PICTURES = shipped(EXE, 'mast-wallpapers');
const PREFS = path.join(PROFILE, 'Default', 'Preferences');
const SHOWN = path.join(PROFILE, 'Default', 'Mast Wallpaper.jpg');
const DAY_MS = 24 * 60 * 60 * 1000;

// The night paintings, in the order they take turns (mast_wallpapers.h).
const NIGHT = [
  ['clyde', 'Shipping on the Clyde', 'John Atkinson Grimshaw, 1881'],
  ['greenwich-village', 'The City from Greenwich Village', 'John Sloan, 1922'],
  ['rhone', 'Starry Night Over the Rhône', 'Vincent van Gogh, 1888'],
  ['mcsorleys', "McSorley's Bar", 'John Sloan, 1912'],
  ['montmartre', 'The Boulevard Montmartre at Night', 'Camille Pissarro, 1897'],
  ['chelsea', 'Nocturne: Blue and Silver, Chelsea', 'James McNeill Whistler, 1871'],
  ['night-cafe', 'The Night Café', 'Vincent van Gogh, 1888'],
  ['thames', 'Reflections on the Thames, Westminster', 'John Atkinson Grimshaw, 1880'],
  ['port-of-london', 'Port of London, Night', 'Maximilien Luce, 1894'],
  ['folies-bergere', 'A Bar at the Folies-Bergère', 'Édouard Manet, 1882'],
  ['lone-tenement', 'The Lone Tenement', 'George Bellows, 1909'],
  ['moulin-rouge', 'At the Moulin Rouge', 'Henri de Toulouse-Lautrec, 1892/95'],
];

const sha = (file) => (existsSync(file) ? createHash('sha256').update(readFileSync(file)).digest('hex') : `${file} is not there`);
// A JPEG's width and height, from its frame header.
function jpegSize(file) {
  const b = readFileSync(file);
  let i = 2;
  while (i + 9 < b.length && b[i] === 0xff) {
    const marker = b[i + 1];
    if (marker >= 0xc0 && marker <= 0xcf && ![0xc4, 0xc8, 0xcc].includes(marker)) {
      return { h: b.readUInt16BE(i + 5), w: b.readUInt16BE(i + 7) };
    }
    i += 2 + b.readUInt16BE(i + 2);
  }
  return { w: 0, h: 0 };
}
// A time the way the browser saves one: microseconds since 1601, as text.
const saved = (ms) => String((BigInt(Math.round(ms)) + 11644473600000n) * 1000n);
const unsaved = (text) => Number(BigInt(text) / 1000n - 11644473600000n);
const settings = () => (JSON.parse(readFileSync(PREFS, 'utf8')).mast || {}).ntp || {};
// Only while the browser is closed: it writes this file itself when it quits.
function lastChangeWas(ms) {
  const all = JSON.parse(readFileSync(PREFS, 'utf8'));
  all.mast = all.mast || {};
  all.mast.ntp = all.mast.ntp || {};
  all.mast.ntp.wallpaper_rotated_at = saved(ms);
  writeFileSync(PREFS, JSON.stringify(all));
}

async function main() {
  mkdirSync(OUT, { recursive: true });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-pictures`) });

  let page = null;
  const read = (target = page) => b.evaluate(target, `(state && state.theme) ? { preset: state.theme.preset, version: state.theme.wallpaper, rotate: state.theme.rotate, tone: state.theme.tone, shown: wallpaper } : null`);
  // The page's state, asked for again: what the browser says now.
  const theme = async (target = page) => {
    await b.evaluate(target, `chrome.send('getState')`);
    await sleep(150);
    return read(target);
  };
  const themeWhen = (what, test, timeout = 15000) => until(what, async () => { const t = await theme(); return t && test(t) ? t : null; }, timeout, 150);
  const openNew = async () => {
    page = await b.open(NEW_TAB);
    await until('the new tab page', async () => (await read()) !== null, 20000, 100);
    return theme();
  };
  const send = (message, args) => b.evaluate(page, `chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)})`);
  const caption = (target = page) => b.evaluate(target, `(() => {
    const el = document.getElementById('art');
    const box = (e) => { if (!e) return null; const q = e.getBoundingClientRect(); return { l: q.left, t: q.top, r: q.right, b: q.bottom }; };
    const cs = getComputedStyle(el);
    return {
      shown: el.classList.contains('shown') && cs.display !== 'none', opacity: cs.opacity, pointer: cs.pointerEvents,
      title: el.querySelector('b').textContent, by: el.querySelector('span').textContent,
      font: getComputedStyle(el.querySelector('b')).fontFamily, byFont: getComputedStyle(el.querySelector('span')).fontFamily,
      pageFont: getComputedStyle(document.body).fontFamily,
      art: box(el), dock: box(document.querySelector('.dock')), apps: box(document.querySelector('.apps')),
      customize: box(document.getElementById('customize')), find: box(document.querySelector('.customize.find')),
      w: innerWidth, h: innerHeight,
    };
  })()`);
  const captionIs = (title, by) => until(`the caption "${title}"`, async () => { const c = await caption(); return c.shown && c.opacity === '1' && c.title === title && c.by === by ? c : null; }, 10000, 100);
  const apart = (a, c) => !a || !c || a.r <= c.l || c.r <= a.l || a.b <= c.t || c.b <= a.t;
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-pictures-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };
  // Closes the browser, says the picture last changed `daysAgo` days ago, starts it again
  // and opens a new tab.
  const later = async (daysAgo) => {
    await b.close();
    lastChangeWas(Date.now() - daysAgo * DAY_MS);
    await b.launch(WINDOW);
    return openNew();
  };

  await r.part('Start', async () => {
    await b.launch(WINDOW);
    check('the browser starts and answers', true, b.version.Browser);
  });
  const done = (code) => {
    r.write(path.join(OUT, `${STAMP}-pictures-test.md`), `Pictures test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
      `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
      `- Test profile: \`${PROFILE}\``,
    ], [
      '## Not covered by this script',
      '',
      'A real wait of two days (the time of the last change is moved back in the saved settings instead), how the',
      'caption reads on each of the twelve paintings (two have a picture here), and the caption on a light picture',
      'of the user\'s own (it is only written for the built-in ones, which are all dark).',
      '',
    ]);
    return code;
  };
  if (r.failed.length) return done(1);

  let list = [];
  if (wanted('set')) await r.part('Set', async () => {
    await openNew();
    list = await b.evaluate(page, 'state.theme.presets');
    const night = list.filter((p) => p.night);
    check('fifteen built-in pictures, twelve of them night paintings', list.length === 15 && night.length === 12, `${list.length} pictures, ${night.length} night`);
    check('the night paintings are in their order', night.map((p) => p.id).join() === NIGHT.map((n) => n[0]).join(), night.map((p) => p.id).join(', '));
    const unnamed = list.filter((p) => !p.title || !p.artist || !/^\d{4}/.test(p.year || '') || !p.name || !p.credit);
    check('each has a title, a painter and a year', unnamed.length === 0, unnamed.map((p) => p.id).join(', ') || 'all 15');
    const wrong = NIGHT.filter(([id, title, by]) => { const p = list.find((x) => x.id === id); return !p || p.title !== title || `${p.artist}, ${p.year}` !== by; });
    check('and the night paintings are named as in the credits', wrong.length === 0, wrong.map((n) => n[0]).join(', ') || 'all 12');
    check('no two share an id', new Set(list.map((p) => p.id)).size === list.length, `${new Set(list.map((p) => p.id)).size} ids`);

    const files = existsSync(PICTURES) ? readdirSync(PICTURES) : [];
    const full = files.filter((f) => f.endsWith('.jpg') && !f.endsWith('.thumb.jpg'));
    const missing = list.filter((p) => !files.includes(`${p.id}.jpg`) || !files.includes(`${p.id}.thumb.jpg`));
    check('every picture and its small copy are beside the browser', missing.length === 0, missing.map((p) => p.id).join(', ') || `${files.length} files in ${PICTURES}`);
    const stray = full.filter((f) => !list.some((p) => `${p.id}.jpg` === f));
    check('and no picture is shipped that the list does not name', stray.length === 0, stray.join(', ') || 'none');
    const sizes = full.map((f) => ({ f, ...jpegSize(path.join(PICTURES, f)), bytes: statSync(path.join(PICTURES, f)).size }));
    const big = sizes.filter((s) => s.w > 2560 || s.w < 1900 || s.bytes > 2.2 * 1048576);
    check('each is 1900 to 2560 px wide and under 2.2 MB', big.length === 0, big.map((s) => `${s.f} ${s.w} px ${(s.bytes / 1048576).toFixed(2)} MB`).join(', ') || `${sizes.length} pictures, ${(sizes.reduce((n, s) => n + s.bytes, 0) / 1048576).toFixed(1)} MB in all`);

    const thumbs = await b.evaluate(page, `Promise.all(state.theme.presets.map((p) => new Promise((done) => {
      const i = new Image();
      i.onload = () => done({ id: p.id, w: i.naturalWidth, h: i.naturalHeight });
      i.onerror = () => done({ id: p.id, w: 0, h: 0 });
      i.src = 'preset-' + p.id + '.jpg';
    })))`);
    const bad = thumbs.filter((t) => !(t.w > 0 && t.w <= 320 && t.h > 0 && t.h <= 320));
    check('Customize gets a small copy of each (320 px at most), not the whole picture', bad.length === 0, bad.map((t) => `${t.id} ${t.w}x${t.h}`).join(', ') || `${thumbs.length} small copies`);

    const credits = path.join(HERE, '..', 'wallpapers', 'CREDITS.md');
    const text = existsSync(credits) ? readFileSync(credits, 'utf8') : '';
    const uncredited = list.filter((p) => !text.includes(`\`${p.id}.jpg\``) || !text.split('\n').some((line) => line.includes(`\`${p.id}.jpg\``) && /Public domain/.test(line) && /commons\.wikimedia\.org/.test(line)));
    check('each has its line in wallpapers/CREDITS.md, with its source and "Public domain"', text !== '' && uncredited.length === 0, text === '' ? `${credits} is not there` : uncredited.map((p) => p.id).join(', ') || 'all 15');
  });

  if (wanted('starts')) await r.part('Starts', async () => {
    if (!page) await openNew();
    const t = await themeWhen('the first picture', (x) => x.preset === NIGHT[0][0] && x.version > 0);
    check('a new profile opens on the first night painting', t.preset === NIGHT[0][0], `${t.preset}, version ${t.version}`);
    check('with turns every two days', t.rotate === 2, `every ${t.rotate} days`);
    check('and light text on it', t.tone === 'dark', t.tone);
    await until('the page to show it', async () => (await read()).shown === t.version, 10000, 100);
    check('the picture in the profile is that painting\'s file', sha(SHOWN) === sha(path.join(PICTURES, `${NIGHT[0][0]}.jpg`)), sha(SHOWN).slice(0, 16));
  });

  if (wanted('caption')) await r.part('Caption', async () => {
    if (!page) await openNew();
    await themeWhen('the first picture', (x) => x.preset === NIGHT[0][0] && x.version > 0);
    const c = await captionIs(NIGHT[0][1], NIGHT[0][2]);
    check('the painting\'s title is written on the page', c.title === NIGHT[0][1], c.title);
    check('with its painter and year under it', c.by === NIGHT[0][2], c.by);
    check('in the page\'s own font', c.font === c.pageFont && c.byFont === c.pageFont, c.font);
    check('bottom left, inside the window', c.art.l >= 0 && c.art.r <= c.w / 2 && c.art.t > c.h / 2 && c.art.b <= c.h, `${Math.round(c.art.l)},${Math.round(c.art.t)} to ${Math.round(c.art.r)},${Math.round(c.art.b)} in ${c.w}x${c.h}`);
    check('clear of the dock, the saved sites and the buttons on the right', apart(c.art, c.dock) && apart(c.art, c.apps) && apart(c.art, c.customize) && apart(c.art, c.find), `dock from ${c.dock ? Math.round(c.dock.l) : '-'}, caption to ${Math.round(c.art.r)}`);
    check('it is only read: a click goes through it', c.pointer === 'none', c.pointer);
    shots('caption');
  });

  if (wanted('turns')) await r.part('Turns', async () => {
    if (!page) await openNew();
    const before = await themeWhen('the first picture', (x) => x.preset === NIGHT[0][0] && x.version > 0);
    // Its first new tab page started the count: the time is in the saved settings.
    let t = await later(1);
    check('a day later it is the same painting', t.preset === NIGHT[0][0] && t.version === before.version, `${t.preset}, version ${t.version}`);
    t = await later(3);
    t = await themeWhen('the next painting', (x) => x.preset === NIGHT[1][0]).catch(() => theme());
    check('after its two days the next painting comes in', t.preset === NIGHT[1][0], t.preset);
    check('as a new version of the picture', t.version > before.version, `version ${before.version} to ${t.version}`);
    const c = await captionIs(NIGHT[1][1], NIGHT[1][2]).catch(() => caption());
    check('with its own title and painter', c.title === NIGHT[1][1] && c.by === NIGHT[1][2], `${c.title} · ${c.by}`);
    check('and the picture in the profile is that painting\'s file', sha(SHOWN) === sha(path.join(PICTURES, `${NIGHT[1][0]}.jpg`)), sha(SHOWN).slice(0, 16));
    shots('next');
    const first = page;
    const again = await openNew();
    check('another new tab right after does not move on again', again.preset === NIGHT[1][0] && again.version === t.version, `${again.preset}, version ${again.version}`);
    await b.closeTab(first);

    t = await later(40);
    t = await themeWhen('the next painting', (x) => x.preset === NIGHT[2][0]).catch(() => theme());
    await sleep(1500);
    t = await theme();
    check('after forty days away it moves on one painting, not twenty', t.preset === NIGHT[2][0], t.preset);

    // A clock that was wrong and has been set back: the days count from now.
    t = await later(-10);
    await sleep(1500);
    t = await theme();
    await b.close();
    const at = unsaved(settings().wallpaper_rotated_at || '0');
    await b.launch(WINDOW);
    await openNew();
    check('a last change "in the future" changes nothing', t.preset === NIGHT[2][0], t.preset);
    check('and the count starts again from now', Math.abs(Date.now() - at) < 10 * 60 * 1000, new Date(at).toISOString());
  });

  if (wanted('stays')) await r.part('Stays', async () => {
    if (!page) await openNew();
    let t = await themeWhen('a night painting', (x) => NIGHT.some((n) => n[0] === x.preset) && x.rotate > 0);
    const held = t.preset;
    await send('setWallpaperRotate', [0]);
    t = await themeWhen('"Never"', (x) => x.rotate === 0);
    check('"Never" is kept', t.rotate === 0 && t.preset === held, `every ${t.rotate} days, ${t.preset}`);
    t = await later(9);
    await sleep(1500);
    t = await theme();
    check('and nine days later it is the same painting', t.preset === held && t.rotate === 0, t.preset);

    await send('setWallpaperRotate', [7]);
    t = await themeWhen('weekly', (x) => x.rotate === 7);
    check('"Weekly" is kept, on the same painting', t.rotate === 7 && t.preset === held, `every ${t.rotate} days, ${t.preset}`);

    await send('setWallpaperPreset', ['ninth-wave']);
    t = await themeWhen('The Ninth Wave', (x) => x.preset === 'ninth-wave');
    check('a picture of the other kind is taken', t.preset === 'ninth-wave', t.preset);
    check('and stays: the turns are off', t.rotate === 0, `every ${t.rotate} days`);
    const c = await captionIs('The Ninth Wave', 'Ivan Aivazovsky, 1850').catch(() => caption());
    check('with its own title and painter written', c.title === 'The Ninth Wave' && c.by === 'Ivan Aivazovsky, 1850', `${c.title} · ${c.by}`);
    t = await later(9);
    await sleep(1500);
    t = await theme();
    check('nine days later it is still there', t.preset === 'ninth-wave', t.preset);

    const version = t.version;
    await send('setWallpaperPreset', ['../../Preferences']);
    await send('setWallpaperPreset', ['no-such-picture']);
    await sleep(1200);
    t = await theme();
    check('a picture that is not in the list changes nothing', t.preset === 'ninth-wave' && t.version === version, `${t.preset}, version ${t.version}`);

    await send('setWallpaperRotate', [2]);
    t = await themeWhen('the first night painting', (x) => x.preset === NIGHT[0][0]);
    check('turning the turns on from there starts with the first night painting', t.preset === NIGHT[0][0] && t.rotate === 2, `${t.preset}, every ${t.rotate} days`);
    await send('setWallpaperRotate', [9999]);
    t = await themeWhen('a month at most', (x) => x.rotate !== 2);
    check('a number of days out of range is cut to thirty', t.rotate === 30, `every ${t.rotate} days`);

    // A picture of the user's own: the page's own upload path, with a small picture made here.
    await b.evaluate(page, `(async () => {
      const c = document.createElement('canvas');
      c.width = 640; c.height = 400;
      const x = c.getContext('2d');
      x.fillStyle = '#16324a'; x.fillRect(0, 0, 640, 400);
      const blob = await new Promise((done) => c.toBlob(done, 'image/jpeg', 0.9));
      uploadWallpaper(new File([blob], 'own.jpg', { type: 'image/jpeg' }));
      return true;
    })()`);
    t = await themeWhen('the uploaded picture', (x) => x.preset === '' && x.version > 0);
    let own = await until('the caption to go', async () => { const x = await caption(); return !x.shown ? x : null; }, 10000, 100).catch(() => caption());
    check('a picture of the user\'s own has no caption', !own.shown, own.shown ? `${own.title} · ${own.by}` : 'none');
    check('and stays: the turns are off', t.rotate === 0, `every ${t.rotate} days`);
    t = await later(9);
    await sleep(1500);
    t = await theme();
    check('nine days later it is still there', t.preset === '' && t.version > 0, `"${t.preset}", version ${t.version}`);

    await send('clearWallpaper', []);
    t = await themeWhen('no picture', (x) => x.version === 0);
    own = await caption();
    check('with no picture there is no caption, and nothing takes turns', t.version === 0 && !own.shown && t.rotate === 0, `version ${t.version}, every ${t.rotate} days`);
  });

  if (wanted('follows')) await r.part('Follows', async () => {
    const one = await b.open(NEW_TAB);
    await until('the first new tab page', async () => (await read(one)) !== null, 20000, 100);
    await openNew();
    await send('setWallpaperPreset', [NIGHT[4][0]]);
    await themeWhen('the painting', (x) => x.preset === NIGHT[4][0]);
    // The other page is not asked: it must hear of it by itself.
    const other = await until('the other page to follow', async () => { const x = await read(one); return x && x.preset === NIGHT[4][0] && x.shown === x.version ? x : null; }, 10000, 150).catch(() => read(one));
    check('a new tab page that was already open shows the new picture by itself', other.preset === NIGHT[4][0] && other.shown === other.version, `${other.preset}, showing version ${other.shown} of ${other.version}`);
    const c = await until('its caption', async () => { const x = await caption(one); return x.title === NIGHT[4][1] ? x : null; }, 10000, 150).catch(() => caption(one));
    check('and names it', c.title === NIGHT[4][1] && c.by === NIGHT[4][2], `${c.title} · ${c.by}`);
    await b.closeTab(one);
  });

  if (wanted('customize')) await r.part('Customize', async () => {
    if (!page) await openNew();
    await send('setWallpaperPreset', [NIGHT[7][0]]);
    await themeWhen('the painting', (x) => x.preset === NIGHT[7][0]);
    await send('setWallpaperRotate', [2]);
    await themeWhen('two days', (x) => x.rotate === 2);
    await b.evaluate(page, `document.getElementById('customize').click()`);
    const look = () => b.evaluate(page, `(() => {
      const d = document.getElementById('czDialog');
      const q = d.getBoundingClientRect();
      const tiles = [...document.querySelectorAll('#czPresets button')];
      return {
        open: d.open, top: q.top, bottom: q.bottom, h: innerHeight, scrolls: d.scrollHeight > d.clientHeight + 1,
        tiles: tiles.length, named: tiles.filter((x) => x.title && x.getAttribute('aria-label')).length,
        on: tiles.filter((x) => x.classList.contains('on')).map((x) => x.dataset.preset).join(),
        credit: document.getElementById('czCredit').textContent,
        turns: [...document.querySelectorAll('#czRotate button')].map((x) => x.dataset.rotate + (x.classList.contains('on') ? '*' : '')).join(' '),
      };
    })()`);
    let d = await until('Customize', async () => { const x = await look(); return x.open && x.tiles ? x : null; }, 10000, 100);
    check('Customize shows all fifteen pictures, each with its name', d.tiles === 15 && d.named === 15, `${d.tiles} tiles, ${d.named} named`);
    check('the one in use is marked and named in full', d.on === NIGHT[7][0] && d.credit === `${NIGHT[7][1]} · ${NIGHT[7][2]}`, `${d.on}: ${d.credit}`);
    check('"Change the painting" offers never, daily, two days, weekly, with two days marked', d.turns === '0 1 2* 7', d.turns);
    check('the dialog fits the window', d.top >= 0 && d.bottom <= d.h, `${Math.round(d.top)} to ${Math.round(d.bottom)} of ${d.h}${d.scrolls ? ', scrolling inside' : ''}`);
    shots('customize');
    await b.evaluate(page, `document.querySelector('#czRotate [data-rotate="1"]').click()`);
    await themeWhen('daily', (x) => x.rotate === 1);
    d = await until('the switch', async () => { const x = await look(); return x.turns === '0 1* 2 7' ? x : null; }, 10000, 100).catch(() => look());
    check('a click on "Daily" is kept and marked', d.turns === '0 1* 2 7', d.turns);
    await b.evaluate(page, `document.querySelector('#czPresets [data-preset="${NIGHT[9][0]}"]').click()`);
    const t = await themeWhen('the painting', (x) => x.preset === NIGHT[9][0]);
    check('a click on a tile takes that painting, and the turns go on from it', t.preset === NIGHT[9][0] && t.rotate === 1, `${t.preset}, every ${t.rotate} days`);
    await b.evaluate(page, `document.getElementById('czClose').click()`);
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
