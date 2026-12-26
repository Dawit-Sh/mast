#!/usr/bin/env node
// Test for the bookmarks page (chrome://deck/bookmarks): the bookmarks with folders, tags
// and suggestions for where an unsorted one belongs.
//
// Starts the built browser on a fresh test profile and a small test site, and checks:
//   opens     the page opens with Chromium's own top folders and nothing in them
//   adds      a link is added from the page's own line, and by message, with a title
//   folders   a folder is made, renamed, filled, nested; a folder does not go into itself
//   tags      tags are cleaned, added, taken off, renamed and dropped everywhere
//   finds     the views (a folder, a tag, unsorted) and the search show the right rows
//   suggests  a folder from the same site, a folder from shared words, a tag from the same
//             site, a tag from the short built-in list; nothing where there is nothing to go on
//   applies   pressing a suggestion on the page moves the bookmark or adds the tag
//   removes   a removed bookmark, and a removed folder with what is in it, are put back
//   goes      a bookmark opens in a new tab; a blocked site's bookmark shows the block page;
//             "Bookmarks" in the command palette opens this page
//   stays     after a restart everything is there, and the tags are in Chromium's own file
//   refuses   messages that name what the page may not touch change nothing
//
//   node bookmarks-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9340]
//                           [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs Node 22+ and Python (for the small test site, container-test-server.py). Free, local.

import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, PYTHON, Report, arg, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\bookmarks-${STAMP}`);
const PORT = Number(arg('port', '9340'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const SITE = 'http://localhost:8431/';
const BOOKMARKS = 'chrome://deck/bookmarks';
const FILE = path.join(PROFILE, 'Default', 'Bookmarks');
// The bookmark manager's command (IDC_SHOW_BOOKMARK_MANAGER), as the palette names it.
const MANAGER = 'c:40011';

async function main() {
  mkdirSync(OUT, { recursive: true });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-bookmarks`) });

  let site = null;
  const siteUp = async () => { try { return (await fetch(SITE)).ok; } catch { return false; } };
  if (!(await siteUp())) {
    site = spawn(PYTHON, [path.join(HERE, 'container-test-server.py')], { stdio: 'ignore' });
    await until('the test site', siteUp, 15000);
  }

  let page = null;
  const state = () => b.evaluate(page, 'window.mastBookmarksState()');
  const say = (message, ...args) => b.evaluate(page, `chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)}); 0`);
  // A message that the page's `fn` answers; the answer.
  const ask = (fn, message, ...args) => b.evaluate(page, `new Promise((resolve, reject) => {
    const old = window[${JSON.stringify(fn)}];
    const timer = setTimeout(() => { window[${JSON.stringify(fn)}] = old; reject(new Error('no answer to ${message}')); }, 12000);
    window[${JSON.stringify(fn)}] = (answer) => {
      clearTimeout(timer);
      window[${JSON.stringify(fn)}] = old;
      try { old(answer); } catch (e) {}
      resolve(answer);
    };
    chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)});
  })`);
  const openBookmarks = async () => {
    page = await b.open(BOOKMARKS);
    await until('the bookmarks page', async () => (await b.evaluate(page, 'typeof window.mastBookmarksState')) === 'function', 15000);
    return until('the bookmarks', async () => { const s = await state(); return s && (s.loaded || s.none) ? s : null; }, 15000, 100);
  };
  // What the page shows once `fn(state)` holds.
  const shows = (what, fn, timeout = 8000) => until(what, async () => { const s = await state(); return fn(s) ? s : null; }, timeout, 100);
  const item = (s, id) => (s.items || []).find((x) => x.id === id);
  const byUrl = (s, url) => (s.items || []).find((x) => x.url === url);
  const folder = (s, title) => (s.folders || []).find((f) => f.title === title);
  const top = (s, kind) => (s.folders || []).find((f) => f.top === kind);
  const add = async (url, title, folderId = '', tags = []) => {
    const id = await ask('mastBookmarkAdded', 'bookmarksAdd', url, title, folderId, tags);
    if (id) await shows(`${url} listed`, (s) => !!item(s, id));
    return id;
  };
  const makeFolder = async (parent, title) => {
    const id = await ask('mastBookmarkFolderAdded', 'bookmarksFolder', parent, title);
    if (id) await shows(`the folder ${title}`, (s) => (s.folders || []).some((f) => f.id === id));
    return id;
  };
  const view = async (kind, id = '') => { await b.evaluate(page, `window.mastBookmarksShow(${JSON.stringify(kind)}, ${JSON.stringify(id)}); 0`); return state(); };
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-bookmarks-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };
  const s = {};   // ids kept between parts

  await r.part('Start', async () => {
    await b.launch();
    check('the browser starts and answers', true, b.version.Browser);
  });
  const done = (code) => {
    if (site) site.kill();
    r.write(path.join(OUT, `${STAMP}-bookmarks-test.md`), `Bookmarks test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
      `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
      `- Test profile: \`${PROFILE}\``,
      `- Test site: \`${SITE}\` (container-test-server.py)`,
    ], [
      '## Not covered by this script',
      '',
      'The star in the address bar and the bookmarks bar (they write the same bookmarks; the test adds through the page),',
      'dragging a bookmark onto a folder with the mouse (the same message as the "Move to" list, which is tested),',
      'thousands of bookmarks (speed is not measured), bookmarks imported from another browser,',
      'and whether the suggestions are good on a real collection: the test checks each rule on made-up bookmarks.',
      '',
    ]);
    return code;
  };
  if (r.failed.length) return done(1);

  await r.part('Opens', async () => {
    const st = await openBookmarks();
    check('the bookmarks page opens and answers', st.loaded === true && !st.none, JSON.stringify({ loaded: st.loaded, none: st.none }));
    check("Chromium's own top folders are there", !!top(st, 'bar') && !!top(st, 'other'), (st.folders || []).map((f) => `${f.title} (${f.top})`).join(', '));
    check('and nothing is in them on a fresh profile', (st.items || []).length === 0 && (st.tags || []).length === 0, `${(st.items || []).length} bookmarks`);
    s.other = top(st, 'other').id;
    s.bar = top(st, 'bar').id;
  });
  if (r.failed.length) return done(1);

  if (wanted('adds') || true) await r.part('Adds', async () => {
    // Through the page's own line, the way a person does.
    await b.evaluate(page, `(() => { document.getElementById('add').value = 'localhost:8431/?typed=1'; document.getElementById('add-form').requestSubmit(); return 0; })()`);
    const typed = await shows('the typed link', (st) => (st.items || []).length === 1).catch(() => null);
    const first = typed ? typed.items[0] : {};
    check('a link typed without "https://" is not guessed to be something else: it is kept as typed, with https', !!typed && first.url === 'https://localhost:8431/?typed=1' && first.folder === s.other,
        typed ? `${first.url} in ${first.folder}` : 'not added');
    s.github1 = await add('https://github.com/rust-lang/rust', 'The Rust compiler');
    const st = await state();
    const g = item(st, s.github1) || {};
    check('a link is added with its title, site and day', g.title === 'The Rust compiler' && g.site === 'github.com' && g.folder === s.other && Math.abs(g.added - Date.now()) < 120000 && g.opens === true,
        JSON.stringify(g));
    s.noTitle = await add('https://www.example.org/some/page', '');
    check('without a title it is named after its site', (item(await state(), s.noTitle) || {}).title === 'www.example.org', (item(await state(), s.noTitle) || {}).title);
    check('the page counts them', /3 bookmarks/.test(await b.evaluate(page, `document.getElementById('meta').textContent`)), await b.evaluate(page, `document.getElementById('meta').textContent`));
  });

  if (wanted('folders') || true) await r.part('Folders', async () => {
    s.dev = await makeFolder('', 'Develpment');
    let st = await state();
    check('a new folder lands in "Other bookmarks"', !!s.dev && (st.folders.find((f) => f.id === s.dev) || {}).parent === s.other, JSON.stringify(st.folders.find((f) => f.id === s.dev)));
    check('and the page goes to it', st.view.kind === 'folder' && st.view.id === s.dev && st.title === 'Develpment', JSON.stringify(st.view));
    const edited = await ask('mastBookmarkEdited', 'bookmarksEdit', s.dev, 'Dev', '');
    st = await shows('the new name', (x) => !!folder(x, 'Dev'));
    check('a folder is renamed', edited === true && !!folder(st, 'Dev') && !folder(st, 'Develpment'), st.folders.map((f) => f.title).join(', '));
    s.tools = await makeFolder(s.dev, 'Tools');
    st = await state();
    check('a folder is made inside a folder', (st.folders.find((f) => f.id === s.tools) || {}).parent === s.dev && (st.folders.find((f) => f.id === s.tools) || {}).depth === 2, JSON.stringify(st.folders.find((f) => f.id === s.tools)));
    await say('bookmarksMove', [s.github1], s.dev);
    st = await shows('the bookmark in Dev', (x) => (item(x, s.github1) || {}).folder === s.dev);
    check('a bookmark is moved into a folder, and the folder counts it', folder(st, 'Dev').count === 1, `Dev: ${folder(st, 'Dev').count}`);
    await say('bookmarksMove', [s.dev], s.tools);
    await sleep(700);
    st = await state();
    check('a folder does not go into a folder of its own', (st.folders.find((f) => f.id === s.dev) || {}).parent === s.other, JSON.stringify(st.folders.find((f) => f.id === s.dev)));
    await say('bookmarksMove', [s.tools], s.bar);
    st = await shows('Tools on the bar', (x) => (x.folders.find((f) => f.id === s.tools) || {}).parent === s.bar);
    check('a folder is moved, to the bookmarks bar', (st.folders.find((f) => f.id === s.tools) || {}).depth === 1, JSON.stringify(st.folders.find((f) => f.id === s.tools)));
  });

  if (wanted('tags') || true) await r.part('Tags', async () => {
    await say('bookmarksTag', [s.github1], ['  Rust  ', 'Open   Source', 'a,b', ''], []);
    let st = await shows('the tags', (x) => (item(x, s.github1) || { tags: [] }).tags.length === 3);
    check('tags are kept tidy: lower case, one space between words, no comma', JSON.stringify(item(st, s.github1).tags) === JSON.stringify(['rust', 'open source', 'ab']), JSON.stringify(item(st, s.github1).tags));
    check('and the page lists each with how many bookmarks have it', st.tags.length === 3 && st.tags.every((t) => t.count === 1), JSON.stringify(st.tags));
    await say('bookmarksTag', [s.github1], ['RUST'], ['ab']);
    st = await shows('ab gone', (x) => !(item(x, s.github1) || { tags: ['ab'] }).tags.includes('ab'));
    check('a tag is taken off; the same tag in capitals is not a second tag', JSON.stringify(item(st, s.github1).tags) === JSON.stringify(['rust', 'open source']), JSON.stringify(item(st, s.github1).tags));
    s.docs = await add('https://doc.rust-lang.org/book/', 'The Rust Programming Language', s.dev, ['rust', 'book']);
    st = await state();
    check('a bookmark is added with tags', JSON.stringify((item(st, s.docs) || {}).tags) === JSON.stringify(['rust', 'book']) && st.tags.find((t) => t.name === 'rust').count === 2, JSON.stringify(st.tags));
    check('the most used tag is first', st.tags[0].name === 'rust', st.tags.map((t) => `${t.name} ${t.count}`).join(', '));
    await say('bookmarksRenameTag', 'open source', 'foss');
    st = await shows('foss', (x) => x.tags.some((t) => t.name === 'foss'));
    check('a tag is renamed on every bookmark that has it', item(st, s.github1).tags.includes('foss') && !st.tags.some((t) => t.name === 'open source'), JSON.stringify(st.tags));
    await say('bookmarksRenameTag', 'book', 'rust');
    st = await shows('book merged', (x) => !x.tags.some((t) => t.name === 'book'));
    check('renaming a tag to one the bookmark has leaves one of it', JSON.stringify(item(st, s.docs).tags) === JSON.stringify(['rust']), JSON.stringify(item(st, s.docs).tags));
    await say('bookmarksRenameTag', 'foss', '');
    st = await shows('foss dropped', (x) => !x.tags.some((t) => t.name === 'foss'));
    check('a tag is dropped everywhere, and the bookmarks stay', JSON.stringify(item(st, s.github1).tags) === JSON.stringify(['rust']) && st.items.length === 4, `${st.items.length} bookmarks`);
    const many = Array.from({ length: 20 }, (_, i) => `t${i}`);
    await say('bookmarksTag', [s.noTitle], many, []);
    st = await shows('many tags', (x) => (item(x, s.noTitle) || { tags: [] }).tags.length > 0);
    check('a bookmark takes twelve tags at most', item(st, s.noTitle).tags.length === 12, `${item(st, s.noTitle).tags.length}`);
    await say('bookmarksTag', [s.noTitle], [], many);
    await shows('them off', (x) => (item(x, s.noTitle) || { tags: ['x'] }).tags.length === 0);
  });

  if (wanted('finds') || true) await r.part('Finds', async () => {
    let st = await view('folder', s.dev);
    check('a folder shows what is in it', st.rows.length === 2 && st.rows.includes(s.github1) && st.rows.includes(s.docs) && st.title === 'Dev', `${st.rows.length} rows, "${st.title}"`);
    st = await view('tag', 'rust');
    check('a tag shows the bookmarks that have it', st.rows.length === 2 && st.title === '#rust', `${st.rows.length} rows, "${st.title}"`);
    st = await view('unsorted');
    check('"Unsorted" shows what is in no folder of the person\'s', st.rows.length === 2 && st.rows.includes(s.noTitle) && !st.rows.includes(s.github1), `${st.rows.length} rows`);
    const found = async (text) => {
      await b.evaluate(page, `(() => { const f = document.getElementById('find'); f.value = ${JSON.stringify(text)}; f.dispatchEvent(new Event('input')); return 0; })()`);
      return state();
    };
    st = await found('compiler');
    check('the search finds by a word of the title', st.rows.length === 1 && st.rows[0] === s.github1 && st.title === 'Found', `${st.rows.length} rows`);
    st = await found('rust-lang.org');
    check('by a piece of the address', st.rows.length === 1 && st.rows[0] === s.docs, `${st.rows.length} rows`);
    st = await found('#ru');
    check('and by the start of a tag', st.rows.length === 2, `${st.rows.length} rows`);
    st = await found('#ru compiler');
    check('every word has to fit', st.rows.length === 1 && st.rows[0] === s.github1, `${st.rows.length} rows`);
    st = await found('zzzz');
    check('nothing found is said so', st.rows.length === 0 && /Nothing found/.test(await b.evaluate(page, `document.getElementById('list').textContent`)), `${st.rows.length} rows`);
    await found('');
    shots('page');
  });

  if (wanted('suggests') || true) await r.part('Suggests', async () => {
    // Habits to go on: two GitHub bookmarks in Dev, a Recipes folder whose bookmarks share a
    // word, a tag on a site's bookmark.
    s.github2 = await add('https://github.com/servo/servo', 'Servo, a browser engine', s.dev);
    s.recipes = await makeFolder(s.other, 'Recipes');
    await add('https://food.example/lentil', 'Lentil soup recipe', s.recipes);
    await add('https://kitchen.example/bread', 'Sourdough bread recipe', s.recipes);
    // The ones to be sorted.
    s.newGit = await add('https://github.com/denoland/deno', 'Deno');
    s.newFood = await add('https://another.example/stew', 'A good stew recipe for winter');
    s.newDocs = await add('https://doc.rust-lang.org/std/', 'std');
    s.newVideo = await add('https://www.youtube.com/watch?v=abc', 'A talk');
    s.newOdd = await add('https://qqqq.example/', 'Qwxyz');
    const got = await ask('mastBookmarkSuggestions', 'bookmarksSuggest', [s.newGit, s.newFood, s.newDocs, s.newVideo, s.newOdd, s.github1]);
    const git = got[s.newGit] || {};
    check('a bookmark from a site whose others are in one folder is pointed to that folder, with the reason', git.folder === s.dev && git.folderTitle === 'Dev' && /2 other bookmarks from github\.com are in it/.test(git.folderWhy || ''),
        JSON.stringify(git));
    const food = got[s.newFood] || {};
    check('a bookmark that shares a word with a folder is pointed to it, and the word is named', food.folder === s.recipes && /recipe/.test(food.folderWhy || ''), JSON.stringify(food));
    const docs = got[s.newDocs] || {};
    check('a tag that the site\'s other bookmark has is suggested', (docs.tags || []).some((t) => t.name === 'rust' && /1 other bookmark from doc\.rust-lang\.org has it/.test(t.why)), JSON.stringify(docs));
    const video = got[s.newVideo] || {};
    check('a well-known site gets a tag from the short built-in list, and no folder nobody made', (video.tags || []).some((t) => t.name === 'video' && /youtube\.com/.test(t.why)) && !video.folder, JSON.stringify(video));
    check('where there is nothing to go on, nothing is suggested', !(s.newOdd in got), JSON.stringify(got[s.newOdd] || null));
    const filed = got[s.github1] || {};
    check('a bookmark the person filed is not told to go elsewhere, and is not offered a tag it has', !filed.folder && !(filed.tags || []).some((t) => t.name === 'rust'), JSON.stringify(filed));
    s.videoFolder = await makeFolder(s.other, 'Video');
    const again = await ask('mastBookmarkSuggestions', 'bookmarksSuggest', [s.newVideo]);
    check('with a folder of that very name, the built-in list points to it', (again[s.newVideo] || {}).folder === s.videoFolder, JSON.stringify(again[s.newVideo] || null));
  });

  if (wanted('applies') || true) await r.part('Applies', async () => {
    await view('unsorted');
    await b.evaluate(page, `document.getElementById('suggest').click(); 0`);
    await until('the suggestions on the page', async () => (await b.evaluate(page, `document.querySelectorAll('.bm .sug').length`)) >= 3, 8000, 100);
    const lines = await b.evaluate(page, `[...document.querySelectorAll('.bm')].filter((x) => x.querySelector('.sug')).map((x) => x.dataset.id + ': ' + x.querySelector('.sug').textContent)`);
    check('"Suggest" puts the suggestions under their bookmarks, each with its reason', lines.some((l) => l.startsWith(s.newGit) && /Move to Dev/.test(l) && /github\.com/.test(l)), lines.join(' | '));
    shots('suggestions');
    const press = (id, text) => b.evaluate(page, `(() => {
      const row = document.querySelector('.bm[data-id="${id}"]');
      const button = row && [...row.querySelectorAll('.sug .pill')].find((x) => x.textContent === ${JSON.stringify(text)});
      if (button) button.click();
      return !!button;
    })()`);
    const pressed = await press(s.newGit, 'Move to Dev');
    let st = await shows('Deno in Dev', (x) => (item(x, s.newGit) || {}).folder === s.dev).catch(() => null);
    check('pressing "Move to Dev" moves the bookmark there', pressed && !!st, pressed ? 'moved' : 'no such button');
    const tagged = await press(s.newVideo, '+ video');
    st = await shows('the video tag', (x) => (item(x, s.newVideo) || { tags: [] }).tags.includes('video')).catch(() => null);
    check('pressing "+ video" adds the tag', tagged && !!st, tagged ? 'tagged' : 'no such button');
    // The rest at once, and back.
    const all = await b.evaluate(page, `(() => { const a = document.getElementById('move-all'); if (a) a.click(); return !!a; })()`);
    if (all) {
      st = await shows('the rest moved', (x) => (item(x, s.newFood) || {}).folder === s.recipes && (item(x, s.newVideo) || {}).folder === s.videoFolder).catch(() => null);
      check('"Move all as suggested" moves the rest', !!st, st ? 'moved' : JSON.stringify({ food: (item(await state(), s.newFood) || {}).folder, video: (item(await state(), s.newVideo) || {}).folder }));
      await b.evaluate(page, `document.getElementById('move-back').click(); 0`);
      st = await shows('them back', (x) => (item(x, s.newFood) || {}).folder === s.other && (item(x, s.newVideo) || {}).folder === s.other).catch(() => null);
      check('and "Move them back" puts them where they were', !!st, st ? 'back' : 'not back');
    } else {
      check('"Move all as suggested" is offered when more than one can move', false, 'no such link');
    }
  });

  if (wanted('removes') || true) await r.part('Removes', async () => {
    let st = await state();
    const before = st.items.filter((x) => x.folder === s.dev).map((x) => x.id);
    const removed = await ask('mastBookmarksRemoved', 'bookmarksRemove', [s.github1]);
    st = await shows('it gone', (x) => !item(x, s.github1));
    check('a bookmark is removed', removed === 1 && st.canPutBack === true, `${removed} removed, can be put back: ${st.canPutBack}`);
    check('and the page offers to put it back', (await b.evaluate(page, `!document.getElementById('undo').hidden`)) === true);
    await b.evaluate(page, `document.getElementById('put-back').click(); 0`);
    st = await shows('it back', (x) => !!byUrl(x, 'https://github.com/rust-lang/rust'));
    const back = byUrl(st, 'https://github.com/rust-lang/rust');
    const after = st.items.filter((x) => x.folder === s.dev).map((x) => x.url);
    check('"Put back" brings it back: same folder, same place, same title and tags', back.folder === s.dev && back.title === 'The Rust compiler' && JSON.stringify(back.tags) === JSON.stringify(['rust'])
        && after[0] === 'https://github.com/rust-lang/rust' && after.length === before.length, JSON.stringify({ folder: back.folder, tags: back.tags, first: after[0] }));
    check('and there is nothing left to put back', st.canPutBack === false, String(st.canPutBack));
    s.github1 = back.id;
    // A folder with what is in it.
    const inDev = st.items.filter((x) => x.folder === s.dev).length;
    const gone = await ask('mastBookmarksRemoved', 'bookmarksRemove', [s.dev, s.docs]);
    st = await shows('Dev gone', (x) => !folder(x, 'Dev'));
    check('a folder is removed with what is in it (a bookmark in it named too counts once)', gone === 1 && !st.items.some((x) => x.url.includes('github.com/servo')), `${gone} removed`);
    await say('bookmarksPutBack');
    st = await shows('Dev back', (x) => !!folder(x, 'Dev') && x.items.filter((i) => i.folder === folder(x, 'Dev').id).length === inDev);
    s.dev = folder(st, 'Dev').id;
    check('and put back whole, tags included', st.items.filter((x) => x.folder === s.dev).length === inDev && (byUrl(st, 'https://doc.rust-lang.org/book/') || { tags: [] }).tags.includes('rust'),
        `${st.items.filter((x) => x.folder === s.dev).length} of ${inDev} in Dev`);
    s.docs = (byUrl(st, 'https://doc.rust-lang.org/book/') || {}).id;
  });

  if (wanted('goes') || true) await r.part('Goes', async () => {
    const here = await add(`${SITE}?bookmark=1`, 'The test site');
    const tabsBefore = new Set((await b.pages()).map((t) => t.targetId));
    await say('bookmarksOpen', here);
    const tab = await until('a tab for the bookmark', async () => (await b.pages()).find((t) => !tabsBefore.has(t.targetId) && t.url.startsWith(SITE)) || null, 15000, 150).catch(() => null);
    check('a bookmark opens in a new tab', !!tab, tab ? tab.url : 'no tab');
    if (tab) await b.closeTab(tab.targetId);
    await say('block', ['blocked.localhost'], '1h');
    await sleep(500);
    const blocked = await add('http://blocked.localhost:8431/?bookmark=2', 'A blocked site');
    const had = new Set((await b.pages()).map((t) => t.targetId));
    await say('bookmarksOpen', blocked);
    const shown = await until('a tab for the blocked bookmark', async () => (await b.pages()).find((t) => !had.has(t.targetId) && t.url !== 'about:blank' && t.url !== '') || null, 15000, 150).catch(() => null);
    await sleep(1200);
    const title = shown ? ((await b.pages()).find((t) => t.targetId === shown.targetId) || {}).title : '';
    check('the bookmark of a blocked site shows the block page: a bookmark is no way around a block', !!shown && /blocked/i.test(title || ''), `"${title}"`);
    if (shown) await b.closeTab(shown.targetId);
    // "Bookmarks" in the command palette (and Ctrl+Shift+O, the same command) comes here.
    await b.closeTab(page);
    const other = await b.open('chrome://deck/notes');
    await sleep(800);
    const open = new Set((await b.pages()).map((t) => t.targetId));
    await b.evaluate(other, `chrome.send('paletteRun', ['command', ${JSON.stringify(MANAGER)}]); 0`);
    const came = await until('the bookmarks page', async () => (await b.pages()).find((t) => t.url.startsWith(BOOKMARKS)) || null, 15000, 150).catch(() => null);
    check('"Bookmarks" in the command palette (Ctrl+Shift+O) opens this page', !!came, came ? came.url : (await b.pages()).filter((t) => !open.has(t.targetId)).map((t) => t.url).join(', ') || 'nothing opened');
    if (came) await b.closeTab(came.targetId);
    await b.closeTab(other);
    await openBookmarks();
  });

  if (wanted('stays') || true) await r.part('Stays', async () => {
    const before = await state();
    await b.close();
    const text = existsSync(FILE) ? readFileSync(FILE, 'utf8') : '';
    check("the tags are in Chromium's own bookmarks file, with their bookmarks", /"deck\.tags":\s*"rust"/.test(text) && /github\.com\/rust-lang\/rust/.test(text), `${text.length} characters`);
    await b.launch();
    const st = await openBookmarks();
    const same = (x, y) => x.url === y.url && x.title === y.title && JSON.stringify(x.tags) === JSON.stringify(y.tags);
    check('after a restart every bookmark is there, with its tags', st.items.length === before.items.length && before.items.every((x) => st.items.some((y) => same(x, y))), `${st.items.length} of ${before.items.length}`);
    check('and every folder', before.folders.every((f) => st.folders.some((g) => g.title === f.title && g.depth === f.depth && g.count === f.count)), st.folders.map((f) => `${f.title} ${f.count}`).join(', '));
    check('nothing is left to put back from before the restart', st.canPutBack === false, String(st.canPutBack));
    s.dev = folder(st, 'Dev').id;
    s.other = top(st, 'other').id;
    s.bar = top(st, 'bar').id;
    s.github1 = (byUrl(st, 'https://github.com/rust-lang/rust') || {}).id;
  });

  if (wanted('refuses') || true) await r.part('Refuses', async () => {
    const before = await state();
    const tabsBefore = (await b.pages()).length;
    const answers = [];
    answers.push(await ask('mastBookmarkAdded', 'bookmarksAdd', 'javascript:alert(1)', 'A script', '', []));
    answers.push(await ask('mastBookmarkAdded', 'bookmarksAdd', 'chrome://settings/', 'Settings', '', []));
    answers.push(await ask('mastBookmarkAdded', 'bookmarksAdd', 'not a link', '', '', []));
    answers.push(await ask('mastBookmarkAdded', 'bookmarksAdd', 'https://' + 'a'.repeat(5000) + '.example/', '', '', []));
    check('a script, a browser page, nonsense and an endless address are not added', answers.every((a) => a === ''), JSON.stringify(answers));
    const edits = [];
    edits.push(await ask('mastBookmarkEdited', 'bookmarksEdit', s.github1, 'Still Rust', 'javascript:alert(1)'));
    edits.push(await ask('mastBookmarkEdited', 'bookmarksEdit', s.github1, '   ', ''));
    edits.push(await ask('mastBookmarkEdited', 'bookmarksEdit', s.other, 'Mine now', ''));
    edits.push(await ask('mastBookmarkEdited', 'bookmarksEdit', '999999', 'Nobody', ''));
    edits.push(await ask('mastBookmarkEdited', 'bookmarksEdit', 'x', 'Nobody', ''));
    check('a bookmark is not given a script for an address or an empty name; Chromium\'s folders are not renamed', edits.every((e) => e === false), JSON.stringify(edits));
    const removed = [];
    removed.push(await ask('mastBookmarksRemoved', 'bookmarksRemove', [s.other, s.bar, '0', '1', '-5', 'abc', null, 42]));
    removed.push(await ask('mastBookmarksRemoved', 'bookmarksRemove', 'everything'));
    removed.push(await ask('mastBookmarksRemoved', 'bookmarksRemove', Array.from({ length: 5000 }, () => s.github1)));
    check("Chromium's folders, made-up ids and an over-long list remove nothing", removed.every((n) => n === 0), JSON.stringify(removed));
    await b.evaluate(page, `(() => {
      const send = (m, a) => { try { chrome.send(m, a); } catch (e) {} };
      send('bookmarksMove', [[${JSON.stringify(s.github1)}], ${JSON.stringify(s.github1)}]);
      send('bookmarksMove', [[${JSON.stringify(s.other)}], ${JSON.stringify(s.dev)}]);
      send('bookmarksMove', [[${JSON.stringify(s.github1)}], '0']);
      send('bookmarksMove', ['x', 'y']);
      send('bookmarksMove', []);
      send('bookmarksTag', [[${JSON.stringify(s.dev)}], ['folder-tag'], []]);
      send('bookmarksTag', [[${JSON.stringify(s.github1)}], ['${'x'.repeat(300)}', ',,,', '   '], []]);
      send('bookmarksTag', [[${JSON.stringify(s.github1)}]]);
      send('bookmarksTag', 'nonsense');
      send('bookmarksRenameTag', ['', 'x']);
      send('bookmarksRenameTag', [5, 6]);
      send('bookmarksFolder', ['', '   ']);
      send('bookmarksFolder', []);
      send('bookmarksOpen', ['999999']);
      send('bookmarksOpen', [${JSON.stringify(s.dev)}]);
      send('bookmarksOpen', []);
      send('bookmarksSuggest', ['x']);
      send('bookmarksSuggest', []);
      send('bookmarksPutBack', []);
      send('bookmarksAdd', []);
      send('bookmarksEdit', []);
      send('bookmarksRemove', []);
      return 0;
    })()`);
    await sleep(1500);
    const st = await state();
    const shape = (x) => JSON.stringify({ items: x.items.map((i) => [i.id, i.title, i.url, i.folder, i.tags]), folders: x.folders.map((f) => [f.id, f.title, f.parent, f.count]) });
    check('messages that name what the page may not touch change nothing', shape(st) === shape(before), `${st.items.length} bookmarks and ${st.folders.length} folders, ${before.items.length} and ${before.folders.length} before`);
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
