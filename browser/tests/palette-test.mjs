#!/usr/bin/env node
// Test for the command palette (Ctrl+E): the box over the window that lists tabs, tabs that
// are asleep, workspaces, commands, what was closed lately, bookmarks and history.
//
// Starts the built browser on a fresh test profile and checks what a script can see:
//   opens     a page asks for the palette: it comes up, loaded, and is not a tab
//   lists     the open tabs, the workspaces and the commands are all there
//   finds     typing narrows the list; ">" lists commands, "@" tabs, "#" workspaces
//   keys      arrows move, Tab goes to the next list, Escape closes
//   tab       picking a tab brings it to the front and the box goes away
//   asleep    a tab that is asleep is listed as asleep, and picking it wakes it
//   workspace picking a workspace switches to it
//   closing   a tab closed from the box is gone, is under "Closed", and comes back from there
//   command   a command runs (New tab opens a tab)
//   goes      something typed that is no row is searched for or opened
//   history   pages visited are found by typing
//   refuses   what the box may not do, it does not do (javascript: links, unknown commands)
//
//   node palette-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9336]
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
const PROFILE = arg('profile', `C:\\src\\profiles\\palette-${STAMP}`);
const PORT = Number(arg('port', '9336'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const SITE = 'http://localhost:8431/';
const SPACES = 'chrome://deck/spaces';
const HOSTS = ['alpha.localhost:8431', 'bravo.localhost:8431', 'charlie.localhost:8431', 'delta.localhost:8431'];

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

async function main() {
  mkdirSync(OUT, { recursive: true });
  const r = new Report();
  const check = (name, ok, detail) => r.check(name, ok, detail);
  const note = (text) => r.note(text);
  const wanted = (part) => !ONLY.length || ONLY.includes(part);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, `${STAMP}-palette`) });

  let site = null;
  const siteUp = async () => { try { return (await fetch(SITE)).ok; } catch { return false; } };
  if (!(await siteUp())) {
    site = spawn(PYTHON, [path.join(HERE, 'container-test-server.py')], { stdio: 'ignore' });
    await until('the test site', siteUp, 15000);
  }

  let spacesTab = null;       // chrome://deck/spaces: asks for the palette, makes workspaces
  const tabs = {};            // host -> target id
  const spaces = (message, args = []) => b.evaluate(spacesTab, call('mastSpaces', message, args));
  const targets = async () => (await b.send('Target.getTargets')).targetInfos;
  const sitePages = async () => (await b.pages()).filter((t) => t.url.startsWith('http://'));
  // The palette's own page, whatever kind of target the browser calls it.
  const box = async () => (await targets()).find((t) => /^chrome:\/\/(deck|mast)\/palette/.test(t.url));
  let palette = null;
  const inBox = (expression) => b.evaluate(palette, expression);
  const boxState = () => inBox('window.mastPaletteState()');
  const showing = async () => {
    const t = await box();
    if (!t) return false;
    try { return (await b.evaluate(t.targetId, 'document.visibilityState')) === 'visible'; } catch { return false; }
  };
  // Asks for the palette the way the new tab page's button does, and waits until it is up
  // and has its lists.
  const show = async () => {
    const t0 = Date.now();
    await b.evaluate(spacesTab, `chrome.send('paletteShow', [])`);
    const t = await until('the palette', box, 15000, 100);
    palette = t.targetId;
    await until('the palette to be showing', showing, 15000, 100);
    await until('the palette to have its lists', async () => {
      try { return (await boxState()).ready; } catch { return false; }
    }, 15000, 100);
    // What it shows is asked for again when it comes up: wait for that answer too.
    await inBox(call('mastPalette', 'paletteGet'));
    return Date.now() - t0;
  };
  const hide = async () => {
    if (await showing()) await inBox(`chrome.send('paletteClose', [])`);
    await until('the palette to go', async () => !(await showing()), 10000, 100);
  };
  const type = async (text) => { await inBox(`window.mastPaletteType(${JSON.stringify(text)})`); await sleep(120); return boxState(); };
  const key = async (name, code, extra = {}) => {
    const sessionId = await b.session(palette);
    for (const kind of ['rawKeyDown', 'keyUp']) {
      await b.send('Input.dispatchKeyEvent', { type: kind, key: name, code: code || name, windowsVirtualKeyCode: extra.vk || 0, modifiers: extra.modifiers || 0 }, sessionId);
    }
    await sleep(120);
  };
  const frontOf = (targetId) => b.evaluate(targetId, 'document.visibilityState');
  const shots = (label) => {
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-palette-${label}`));
    if (made.length) note(`picture: ${made.map((f) => path.basename(f)).join(', ')}`);
    return made.length;
  };

  await r.part('Start', async () => {
    await b.launch();
    check('the browser starts and answers', true, b.version.Browser);
    spacesTab = await b.open(SPACES);
    await until('the spaces page', () => b.evaluate(spacesTab, `typeof window.mastSpaces === 'function'`), 20000);
    for (const host of HOSTS) tabs[host] = await b.open(`http://${host}/`);
    // The spaces page in front again, as the page the palette is asked from.
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(500);
  });
  const done = (code) => {
    r.write(path.join(OUT, `${STAMP}-palette-test.md`), `Palette test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
      `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
      `- Test profile: \`${PROFILE}\``,
    ], [
      '## Not covered by this script',
      '',
      'Pressing Ctrl+E and F2 on a real keyboard (a script cannot press the browser\'s own shortcuts without',
      'taking the keyboard), how the box looks on a small or a very wide window, a screen reader reading the rows,',
      'and bookmarks in the list (the test profile has none).',
      '',
    ]);
    if (site) site.kill();
    return code;
  };
  if (r.failed.length) return done(1);

  if (wanted('opens')) await r.part('Opens', async () => {
    const before = (await b.pages()).length;
    const took = await show();
    const t = await box();
    check('a page asks for the palette and it comes up with its lists', !!t && (await boxState()).ready, `${took} ms from the asking to the lists being there; target type "${t && t.type}"`);
    check('it is no tab: the tabs are as many as before', (await b.pages()).filter((p) => !/\/palette/.test(p.url)).length === before,
        `${before} before`);
    const focus = await inBox('document.activeElement && document.activeElement.id');
    check('the field has the keyboard', focus === 'q', `focus is on "${focus}"`);
    shots('open');
    await hide();
    check('asking it to close closes it', !(await showing()));
    const again = await show();
    check('it comes up again, faster now that it is loaded, and empty', (await boxState()).query === '', `${again} ms the second time`);
  });

  if (wanted('lists')) await r.part('Lists', async () => {
    if (!(await showing())) await show();
    const s = await boxState();
    check('every open tab is listed', s.tabs >= HOSTS.length + 1, `${s.tabs} tabs in the list, ${HOSTS.length + 1} open`);
    check('the commands are listed', s.commands >= 35, `${s.commands} commands`);
    const all = await inBox(`state.commands.map((c) => c.label)`);
    const want = ['New window', 'New private window', 'Manage profiles', 'Settings', 'Downloads', 'History', 'New workspace', 'Blocked sites'];
    const missing = want.filter((w) => !all.some((l) => l.toLowerCase().startsWith(w.toLowerCase())));
    check('with the ones asked for: new window, private window, profiles, workspaces', missing.length === 0, missing.length ? `missing: ${missing.join(', ')}` : `${want.length} of ${want.length}`);
    await hide();
    await spaces('workspaceNew', ['Home']);
    await spaces('workspaceNew', ['Research']);
    // Making a workspace goes to it. Back to the first one, where the tabs of this test are:
    // a person asks for the palette from the window on the screen.
    await until('the new workspace to take the screen', async () => (await frontOf(spacesTab)) === 'hidden', 15000, 200).catch(() => {});
    const home = ((await spaces('spacesGet')).workspaces || []).find((x) => x.name === 'Home');
    if (home) await b.evaluate(spacesTab, `chrome.send('workspaceSwitch', [${JSON.stringify(home.id)}]); 0`);
    await until('the first workspace to be back', async () => (await frontOf(spacesTab)) === 'visible', 15000, 200).catch(() => {});
    check('the first workspace is on the screen again', (await frontOf(spacesTab)) === 'visible', await frontOf(spacesTab));
    await show();
    const w = await inBox(`state.workspaces.map((x) => x.name + ':' + x.tabs + (x.front ? ':front' : ''))`);
    check('the workspaces are listed with how many tabs each has', w.length >= 2, w.join(', '));
    const under = await inBox(`state.tabs.filter((t) => t.workspace).length`);
    check('and each tab says which workspace it is in', under >= 1, `${under} tabs with a workspace`);
  });

  if (wanted('finds')) await r.part('Finds', async () => {
    if (!(await showing())) await show();
    let s = await type('bravo');
    check('typing finds a tab by its address', s.rows.length >= 1 && s.rows[0].kind === 'tab' && /bravo/.test(s.rows[0].sub), s.rows.slice(0, 3).map((x) => `${x.kind}:${x.title}`).join(' | '));
    s = await type('private');
    check('typing finds a command by its words', s.rows.length >= 1 && s.rows[0].kind === 'command' && /private/i.test(s.rows[0].title), s.rows.slice(0, 3).map((x) => `${x.kind}:${x.title}`).join(' | '));
    s = await type('incognito');
    check('and by another word for it', s.rows.some((x) => x.kind === 'command' && /private/i.test(x.title)), s.rows.slice(0, 3).map((x) => x.title).join(' | '));
    s = await type('npw');
    check('and by its initials', s.rows.some((x) => x.kind === 'command' && /New private window/.test(x.title)), s.rows.slice(0, 3).map((x) => x.title).join(' | '));
    s = await type('>zoom');
    // "Reset zoom" is not offered while the zoom is 100%: two rows here.
    check('">" lists commands only', s.rows.length >= 2 && s.rows.every((x) => x.kind === 'command'), s.rows.map((x) => x.title).join(' | '));
    s = await type('@localhost');
    check('"@" lists tabs only', s.rows.length >= HOSTS.length && s.rows.every((x) => x.kind === 'tab'), `${s.rows.length} rows`);
    s = await type('#res');
    check('"#" lists workspaces only', s.rows.length >= 1 && s.rows.every((x) => x.kind === 'workspace'), s.rows.map((x) => x.title).join(' | '));
    s = await type('zzzz no such thing qqq');
    check('something that is nowhere leaves the row that searches for it', s.rows.length === 1 && s.rows[0].kind === 'go', s.rows.map((x) => x.kind).join(','));
    await type('');
  });

  if (wanted('keys')) await r.part('Keys', async () => {
    if (!(await showing())) await show();
    await type('');
    let s = await boxState();
    const first = s.active;
    await key('ArrowDown', 'ArrowDown', { vk: 40 });
    await key('ArrowDown', 'ArrowDown', { vk: 40 });
    s = await boxState();
    check('the arrows move down the list', s.active === first + 2, `row ${first} to row ${s.active}`);
    await key('ArrowUp', 'ArrowUp', { vk: 38 });
    s = await boxState();
    check('and up', s.active === first + 1, `row ${s.active}`);
    const marked = await inBox(`(() => { const el = document.querySelector('.r.on'); return el ? el.id + ' ' + el.getAttribute('aria-selected') + ' ' + document.getElementById('q').getAttribute('aria-activedescendant') : 'none'; })()`);
    check('the row Enter would run is marked, for the eye and for a screen reader', new RegExp(`^r${s.active} true r${s.active}$`).test(marked), marked);
    await key('Tab', 'Tab', { vk: 9 });
    s = await boxState();
    check('Tab goes to the next list', s.filter === 'tabs' && s.rows.every((x) => x.kind === 'tab'), `list "${s.filter}", ${s.rows.length} rows`);
    await key('Tab', 'Tab', { vk: 9, modifiers: 8 });
    s = await boxState();
    check('Shift+Tab goes back', s.filter === 'all', `list "${s.filter}"`);
    await key('Escape', 'Escape', { vk: 27 });
    await until('the palette to go', async () => !(await showing()), 8000, 100).catch(() => {});
    check('Escape closes it', !(await showing()));
  });

  if (wanted('tab')) await r.part('Tab', async () => {
    await show();
    const host = HOSTS[2];
    const s = await type('charlie');
    check('the tab is found', s.rows[0] && s.rows[0].kind === 'tab', s.rows.slice(0, 2).map((x) => x.title).join(' | '));
    const before = await frontOf(tabs[host]);
    await key('Enter', 'Enter', { vk: 13 });
    await until('the tab to come to the front', async () => (await frontOf(tabs[host])) === 'visible', 10000, 100).catch(() => {});
    check('Enter brings it to the front', before === 'hidden' && (await frontOf(tabs[host])) === 'visible', `was ${before}, is ${await frontOf(tabs[host])}`);
    await until('the palette to go', async () => !(await showing()), 8000, 100).catch(() => {});
    check('and the box goes away', !(await showing()));
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(400);
  });

  if (wanted('asleep')) await r.part('Asleep', async () => {
    await b.evaluate(spacesTab, `chrome.send('sleepOthers', [])`);
    await sleep(2500);
    await show();
    const asleep = await inBox(`state.tabs.filter((t) => t.asleep).length`);
    check('tabs that are asleep are known to be asleep', asleep >= HOSTS.length - 1, `${asleep} asleep`);
    await inBox(`setFilter('asleep')`);
    await sleep(150);
    let s = await boxState();
    check('"Asleep" lists them and nothing else', s.rows.length === asleep && s.rows.every((x) => x.kind === 'tab' && x.asleep), `${s.rows.length} rows`);
    shots('asleep');
    const pick = s.rows.findIndex((x) => /alpha/.test(x.sub));
    check('the sleeping tab is in that list', pick >= 0, s.rows.map((x) => x.sub).join(', '));
    if (pick >= 0) {
      await inBox(`window.mastPaletteRun(${pick})`);
      // A tab that slept is a new page to this script: found by its address, not by the old id.
      const woken = async () => {
        const t = (await b.pages()).find((p) => p.url.startsWith(`http://${HOSTS[0]}/`));
        if (!t) return 'gone';
        try { return await b.evaluate(t.targetId, `document.visibilityState + (document.body && document.body.innerText.length ? '' : ' (empty)')`); } catch (e) { return e.message; }
      };
      await until('the tab to wake', async () => (await woken()) === 'visible', 15000, 250).catch(() => {});
      const front = await woken();
      check('picking it wakes it and brings it to the front', front === 'visible', front);
    }
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(400);
  });

  if (wanted('workspace')) await r.part('Workspace', async () => {
    // Each workspace is a window of its own: switching puts the other window on the screen
    // and parks this one.
    await show();
    const all = await inBox(`state.workspaces.map((x) => ({ id: x.id, name: x.name, front: x.front }))`);
    const here = all.find((x) => x.front);
    const other = all.find((x) => !x.front);
    check('there is a workspace in front and another to go to', !!here && !!other, all.map((x) => x.name + (x.front ? ' (front)' : '')).join(', '));
    if (!here || !other) return;
    const s = await type('#' + other.name.slice(0, 4));
    check('the other workspace is found', s.rows[0] && s.rows[0].kind === 'workspace' && s.rows[0].title.includes(other.name), s.rows.map((x) => x.title).join(' | '));
    await key('Enter', 'Enter', { vk: 13 });
    await until('this workspace to leave the screen', async () => (await frontOf(spacesTab)) === 'hidden', 15000, 200).catch(() => {});
    check('Enter switches to it: this workspace leaves the screen', (await frontOf(spacesTab)) === 'hidden', `the page of "${here.name}" is ${await frontOf(spacesTab)}`);
    check('and the box goes away', !(await showing()));
    shots('other-workspace');
    // The first workspace's window is put away now. A page in it asking for the palette gets
    // none, and the workspace on the screen stays there.
    await b.evaluate(spacesTab, `chrome.send('paletteShow', []); 0`);
    await sleep(1200);
    const seen = [];
    for (const p of await b.pages()) { try { seen.push(await b.evaluate(p.targetId, 'document.visibilityState')); } catch { seen.push('?'); } }
    check('a window that is put away gets no palette, and the one on the screen stays', !(await showing()) && seen.includes('visible'), `palette ${await showing() ? 'up' : 'not up'}; pages: ${seen.join(', ')}`);
    // Back, so the tabs of the first workspace are on the screen again.
    await b.evaluate(spacesTab, `chrome.send('workspaceSwitch', [${JSON.stringify(here.id)}])`);
    await until('the first workspace to be back', async () => (await frontOf(spacesTab)) === 'visible', 15000, 200).catch(() => {});
    check('and back again', (await frontOf(spacesTab)) === 'visible', await frontOf(spacesTab));
    await sleep(500);
  });

  if (wanted('closing')) await r.part('Closing', async () => {
    await show();
    const host = HOSTS[3];
    let s = await type('delta');
    check('the tab to close is found', s.rows[0] && s.rows[0].kind === 'tab' && /delta/.test(s.rows[0].sub), s.rows.slice(0, 2).map((x) => x.sub).join(' | '));
    const before = (await sitePages()).length;
    await inBox(`closeTab(rows[0])`);
    await until('the tab to close', async () => (await sitePages()).length === before - 1, 10000, 200).catch(() => {});
    check('closing a tab from the box closes it', (await sitePages()).every((p) => !p.url.includes(host)), `${(await sitePages()).length} site tabs, ${before} before`);
    check('the box stays up for the next one', await showing());
    await sleep(600);
    await inBox(call('mastPalette', 'paletteGet'));
    await type('');
    await inBox(`setFilter('closed')`);
    await sleep(200);
    s = await boxState();
    const at = s.rows.findIndex((x) => x.kind === 'closed' && /delta/.test(x.sub + x.title));
    check('it is under "Closed"', at >= 0, s.rows.map((x) => `${x.kind}:${x.sub}`).join(' | '));
    if (at >= 0) {
      await inBox(`window.mastPaletteRun(${at})`);
      await until('the tab to come back', async () => (await sitePages()).some((p) => p.url.includes(host)), 10000, 200).catch(() => {});
      check('and comes back from there', (await sitePages()).some((p) => p.url.includes(host)), (await sitePages()).map((p) => p.url).join(', '));
    }
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(400);
  });

  if (wanted('command')) await r.part('Command', async () => {
    await show();
    const before = (await b.pages()).filter((p) => !/\/palette/.test(p.url)).length;
    const s = await type('>new tab');
    check('"New tab" is the first row', s.rows[0] && s.rows[0].title === 'New tab', s.rows.slice(0, 2).map((x) => x.title).join(' | '));
    await key('Enter', 'Enter', { vk: 13 });
    await until('a tab more', async () => (await b.pages()).filter((p) => !/\/palette/.test(p.url)).length === before + 1, 10000, 200).catch(() => {});
    check('Enter runs it: there is one tab more', (await b.pages()).filter((p) => !/\/palette/.test(p.url)).length === before + 1,
        `${before} before`);
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(400);
  });

  if (wanted('goes')) await r.part('Goes', async () => {
    await show();
    const s = await type('echo.localhost:8431/typed');
    const at = s.rows.findIndex((x) => x.kind === 'go');
    check('something typed that is no row can be gone to', at >= 0, s.rows.map((x) => x.kind).join(','));
    await inBox(`window.mastPaletteRun(${at})`);
    await until('the address to open', async () => (await b.pages()).some((p) => p.url.includes('echo.localhost:8431/typed')), 10000, 200).catch(() => {});
    check('an address typed opens that address', (await b.pages()).some((p) => p.url.includes('echo.localhost:8431/typed')),
        (await b.pages()).map((p) => p.url).filter((u) => u.startsWith('http')).join(', '));
    await b.send('Target.activateTarget', { targetId: spacesTab });
    await sleep(400);
  });

  if (wanted('history')) await r.part('History', async () => {
    await show();
    await type('bravo');
    const s = await until('an answer from history', async () => {
      const st = await boxState();
      return st.found.history > 0 ? st : null;
    }, 10000, 200).catch(() => null);
    check('a page visited is found in history by typing', !!s && s.rows.some((x) => x.kind === 'visited' && /bravo/.test(x.sub)),
        s ? s.rows.map((x) => `${x.kind}:${x.sub}`).join(' | ') : 'history did not answer');
    await type('');
  });

  if (wanted('refuses')) await r.part('Refuses', async () => {
    if (!(await showing())) await show();
    const before = (await b.pages()).map((p) => p.url).sort().join('\n');
    await inBox(`chrome.send('paletteRun', ['open', 'javascript:document.title="x"', false])`);
    await inBox(`chrome.send('paletteRun', ['command', 'c:999999'])`);
    await inBox(`chrome.send('paletteRun', ['command', 'd:no-such-thing'])`);
    await inBox(`chrome.send('paletteRun', ['tab', 123456789])`);
    await inBox(`chrome.send('paletteRun', ['nonsense'])`);
    await inBox(`chrome.send('paletteRun', [])`);
    await inBox(`chrome.send('paletteSearch', [])`);
    await sleep(1200);
    let alive = true;
    try { await b.send('Target.getTargets'); } catch { alive = false; }
    check('a javascript: link, unknown commands and broken messages do nothing, and the browser is up', alive && (await b.pages()).map((p) => p.url).sort().join('\n') === before,
        alive ? 'tabs as before' : 'the browser is gone');
    await hide();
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
