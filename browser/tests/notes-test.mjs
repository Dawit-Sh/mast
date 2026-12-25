#!/usr/bin/env node
// Test for Notes (chrome://deck/notes): notes in Markdown, each a .md file in the profile.
//
// Starts the built browser on a fresh test profile and checks what a script can see:
//   opens    the page opens with no notes and offers the first one
//   writes   a new note is typed, saved by itself, and is a .md file with exactly that text
//   reads    Markdown reads as headings, bold, lists, things to do, links, code
//   safe     a note can't run anything: tags and javascript: links stay text
//   ticks    a thing to do ticked where it is read changes the note
//   stays    after the browser is closed and started again the notes are there
//   deletes  a deleted note is moved to "Deleted", not removed, and can be put back
//   refuses  an id that is a path, or a note that is too long, changes nothing on the disk
//
//   node notes-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9338]
//                       [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs Node 22+. Free, local.

import { existsSync, mkdirSync, readFileSync, readdirSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, Report, arg, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\notes-${STAMP}`);
const PORT = Number(arg('port', '9338'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const NOTES = 'chrome://deck/notes';

const TEXT = [
  '# Shopping and other things',
  '',
  'Some **bold**, some *italic*, some `code`, and a [link](https://example.com/page).',
  '',
  '- milk',
  '- [ ] call the bank',
  '- [x] send the invoice',
  '',
  '1. first',
  '2. second',
  '',
  '> a quote',
  '',
  '```',
  'let x = 1 < 2;',
  '```',
  '',
  'Amharic stays whole: ሰላም, and so does an emoji 🙂.',
].join('\n');
const EVIL = [
  '# <img src=x onerror="window.pwned = 1">',
  '',
  '<script>window.pwned = 2</script>',
  '',
  '[click me](javascript:window.pwned=3) and [this](data:text/html,<script>1</script>)',
  '',
  '<a href="javascript:window.pwned=4">x</a> <iframe src="chrome://settings"></iframe>',
].join('\n');

async function main() {
  mkdirSync(OUT, { recursive: true });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-notes`) });

  let page = null;
  const state = () => b.evaluate(page, 'window.mastNotesState()');
  const openNotes = async () => {
    page = await b.open(NOTES);
    await until('the Notes page', async () => (await b.evaluate(page, 'typeof window.mastNotesState')) === 'function', 15000);
    return until('the list of notes', async () => { const s = await state(); return s.ready ? s : null; }, 15000, 100);
  };
  // Waits until what was typed is on the disk and the list is fresh.
  const saved = () => until('the note to be saved', async () => { const s = await state(); return !s.dirty && !s.saving && s.loaded ? s : null; }, 15000, 100);
  const make = async () => {
    const before = (await state()).notes.length;
    await b.evaluate(page, `document.getElementById('new').click()`);
    return until('the new note', async () => { const s = await state(); return s.notes.length === before + 1 && s.current && s.loaded ? s : null; }, 15000, 100);
  };
  const type = async (text) => { await b.evaluate(page, `window.mastNotesType(${JSON.stringify(text)})`); return saved(); };
  let folder = '';
  const files = (sub = '') => { const dir = path.join(folder, sub); return existsSync(dir) ? readdirSync(dir).filter((n) => n.endsWith('.md')) : []; };
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-notes-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };

  await r.part('Start', async () => {
    await b.launch();
    check('the browser starts and answers', true, b.version.Browser);
  });
  const done = (code) => {
    r.write(path.join(OUT, `${STAMP}-notes-test.md`), `Notes test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
      `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
      `- Test profile: \`${PROFILE}\``,
    ], [
      '## Not covered by this script',
      '',
      'Typing on a real keyboard (Tab, Enter going on with a list, Ctrl+B), a very long note being typed in,',
      'the folder opening in the file manager, and two windows writing the same note at once (the last save wins).',
      '',
    ]);
    return code;
  };
  if (r.failed.length) return done(1);

  let first = null;
  if (wanted('opens')) await r.part('Opens', async () => {
    const s = await openNotes();
    folder = s.folder;
    check('the Notes page opens and answers', s.ready, s.folder);
    check('with no notes yet, and says so', s.notes.length === 0 && (await b.evaluate(page, `!document.getElementById('start').hidden`)), `${s.notes.length} notes`);
    check('the notes folder is inside the test profile', folder.toLowerCase().startsWith(PROFILE.toLowerCase()) && /Notes$/.test(folder), folder);
  });

  if (wanted('writes')) await r.part('Writes', async () => {
    if (!page) folder = (await openNotes()).folder;
    let s = await make();
    first = s.current;
    check('"New" makes a note and opens it', /^n\d+-[0-9a-f]{4}$/.test(first), first);
    s = await type(TEXT);
    check('what is typed is saved by itself', !s.dirty && !s.failed, `saving: ${s.saving}`);
    const file = path.join(folder, `${first}.md`);
    const onDisk = existsSync(file) ? readFileSync(file, 'utf8') : null;
    check('the note is a .md file with exactly that text', onDisk === TEXT, onDisk === null ? `${file} is not there` : `${Buffer.byteLength(onDisk)} bytes, ${onDisk === TEXT ? 'the same' : 'different'}`);
    s = await state();
    check('its first line is its title in the list', s.notes[0].id === first && s.notes[0].title === 'Shopping and other things', JSON.stringify(s.notes[0]));
    const leftovers = readdirSync(folder).filter((n) => !n.endsWith('.md') && n !== 'Deleted');
    check('nothing else is left in the folder', leftovers.length === 0, leftovers.join(', ') || 'only the note');
  });

  if (wanted('reads')) await r.part('Reads', async () => {
    if (!first) { if (!page) folder = (await openNotes()).folder; first = (await make()).current; await type(TEXT); }
    await b.evaluate(page, `document.querySelector('#modes [data-mode="both"]').click()`);
    const q = (sel) => b.evaluate(page, `(() => { const el = document.querySelector(${JSON.stringify('#read ' + sel)}); return el ? el.textContent : null; })()`);
    const n = (sel) => b.evaluate(page, `document.querySelectorAll(${JSON.stringify('#read ' + sel)}).length`);
    check('a heading', (await q('h1')) === 'Shopping and other things', await q('h1'));
    check('bold, italic and code', (await q('strong')) === 'bold' && (await q('em')) === 'italic' && (await q('p code')) === 'code', `${await q('strong')}, ${await q('em')}, ${await q('p code')}`);
    check('a list, and a numbered one', (await n('ul > li')) === 3 && (await n('ol > li')) === 2, `${await n('ul > li')} and ${await n('ol > li')}`);
    const boxes = await b.evaluate(page, `[...document.querySelectorAll('#read li.task input')].map((i) => i.checked).join(',')`);
    check('things to do, one open and one done', boxes === 'false,true', boxes);
    const href = await b.evaluate(page, `(document.querySelector('#read a') || {}).href`);
    check('a link', href === 'https://example.com/page', String(href));
    check('a quote and a block of code, kept as written', (await q('blockquote')) === 'a quote' && (await q('pre code')) === 'let x = 1 < 2;', `${await q('blockquote')} / ${await q('pre code')}`);
    check('other alphabets and emoji', /ሰላም/.test(await b.evaluate(page, `document.getElementById('read').textContent`)) && /🙂/.test(await b.evaluate(page, `document.getElementById('read').textContent`)));
    shots('both');
  });

  if (wanted('ticks')) await r.part('Ticks', async () => {
    if (!first) return;
    await b.evaluate(page, `document.querySelector('#read li.task input').click()`);
    const s = await saved();
    check('ticking a thing to do where it is read changes the note', s.text.includes('- [x] call the bank'), s.text.split('\n')[5]);
    const onDisk = readFileSync(path.join(folder, `${first}.md`), 'utf8');
    check('and the file', onDisk.includes('- [x] call the bank'), onDisk.split('\n')[5]);
  });

  let evil = null;
  if (wanted('safe')) await r.part('Safe', async () => {
    if (!page) folder = (await openNotes()).folder;
    evil = (await make()).current;
    await type(EVIL);
    await sleep(400);
    const got = await b.evaluate(page, `(() => { const r = document.getElementById('read');
      return { pwned: window.pwned === undefined, scripts: r.querySelectorAll('script, iframe, img, [onerror], [onclick]').length,
        links: [...r.querySelectorAll('a')].map((a) => a.getAttribute('href')), text: r.textContent }; })()`);
    check('tags in a note are shown as text and nothing runs', got.pwned && got.scripts === 0 && got.text.includes('<script>window.pwned = 2</script>'), `elements made from the note: ${got.scripts}; window.pwned set: ${!got.pwned}`);
    check('javascript: and data: links are not links', got.links.length === 0, got.links.join(', ') || 'no links');
    const title = (await state()).notes.find((n) => n.id === evil).title;
    check('and in the list the title is text too', title.startsWith('<img src=x') && (await b.evaluate(page, `document.querySelectorAll('#notes img, #notes script').length`)) === 0, title);
  });

  if (wanted('stays')) await r.part('Stays', async () => {
    if (!first) return;
    // Typed and the browser closed at once: the save must not be lost.
    await b.evaluate(page, `window.mastNotesOpen(${JSON.stringify(first)})`);
    await until('the first note', async () => { const s = await state(); return s.current === first && s.loaded; }, 10000, 100);
    const last = TEXT.replace('- [ ] call the bank', '- [x] call the bank') + '\n\nA last line, typed just before closing.';
    await b.evaluate(page, `window.mastNotesType(${JSON.stringify(last)})`);
    await b.close();
    const onDisk = readFileSync(path.join(folder, `${first}.md`), 'utf8');
    check('typed and closed at once: the last words are on the disk', onDisk === last, onDisk.endsWith('just before closing.') ? 'there' : `the file ends with "${onDisk.slice(-40)}"`);
    await b.launch();
    const s = await openNotes();
    check('after a restart the notes are there', s.notes.some((n) => n.id === first) && s.notes.length === files().length, `${s.notes.length} notes, ${files().length} files`);
    await b.evaluate(page, `window.mastNotesOpen(${JSON.stringify(first)})`);
    const opened = await until('the first note', async () => { const x = await state(); return x.current === first && x.loaded ? x : null; }, 10000, 100);
    check('with their text', opened.text === last, `${opened.text.length} characters`);
  });

  if (wanted('deletes')) await r.part('Deletes', async () => {
    if (!page) folder = (await openNotes()).folder;
    const made = (await make()).current;
    await type('# To be deleted\n\nand put back');
    const before = files().length;
    await b.evaluate(page, `document.getElementById('delete').click()`);
    let s = await until('the note to leave the list', async () => { const x = await state(); return !x.notes.some((n) => n.id === made) ? x : null; }, 10000, 100);
    check('a deleted note leaves the list', s.deleted.some((n) => n.id === made), `${s.notes.length} notes, ${s.deleted.length} deleted`);
    check('its file is moved to "Deleted", not removed', files().length === before - 1 && files('Deleted').includes(`${made}.md`)
        && readFileSync(path.join(folder, 'Deleted', `${made}.md`), 'utf8') === '# To be deleted\n\nand put back', `Deleted holds: ${files('Deleted').join(', ')}`);
    await b.evaluate(page, `document.getElementById('gone-h').click(); document.querySelector('#gone [data-restore=${JSON.stringify(made)}]').click()`);
    s = await until('the note to be back', async () => { const x = await state(); return x.notes.some((n) => n.id === made) && x.current === made && x.loaded ? x : null; }, 10000, 100);
    check('"Put back" puts it back, with its text', s.text === '# To be deleted\n\nand put back' && files().includes(`${made}.md`) && !files('Deleted').includes(`${made}.md`), s.text.split('\n')[0]);
  });

  if (wanted('refuses')) await r.part('Refuses', async () => {
    if (!page) folder = (await openNotes()).folder;
    const before = JSON.stringify([files(), files('Deleted'), readdirSync(path.dirname(folder)).sort()]);
    const s0 = await state();
    await b.evaluate(page, `(() => {
      for (const id of ['../escape', '..\\\\escape', 'n1/../../escape', 'C:\\\\Windows\\\\x', 'n1.md', 'N123', '', 'n']) {
        chrome.send('notesWrite', [id, 'written where it should not be']);
        chrome.send('notesRead', [id]);
        chrome.send('notesDelete', [id]);
        chrome.send('notesRestore', [id]);
      }
      chrome.send('notesWrite', []); chrome.send('notesWrite', [5, 6]); chrome.send('notesRead', [{}]); chrome.send('notesDelete', []);
    })()`);
    await sleep(900);
    const after = JSON.stringify([files(), files('Deleted'), readdirSync(path.dirname(folder)).sort()]);
    check('an id that is a path, or no id at all, changes nothing on the disk', after === before, after === before ? 'the folder and the one above it are as before' : 'something changed');
    if (s0.current) {
      const text = s0.text;
      await b.evaluate(page, `chrome.send('notesWrite', [${JSON.stringify(s0.current)}, 'x'.repeat(3 * 1024 * 1024)])`);
      await sleep(1200);
      const onDisk = readFileSync(path.join(folder, `${s0.current}.md`), 'utf8');
      check('a note longer than a note can be is not written over the note', onDisk === text, `${onDisk.length} characters on the disk`);
    }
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
