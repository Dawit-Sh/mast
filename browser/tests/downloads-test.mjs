#!/usr/bin/env node
// Test for the browser's download manager (chrome://deck/downloads) on Windows.
//
// Starts the built browser on a fresh test profile, serves files from a small local server
// that can be slowed, cut and changed on purpose, and checks what a script can see:
//   parts      a large file comes down over several connections at once and is whole
//   cuts       every connection dropped mid-file: goes on by itself, from where it was
//   server     a server that answers "503" for a while: tried again at longer waits
//   changed    the file changed on the server mid-download: starts over, never a mix
//   no ranges  a server that can't resume: one stream, starts over after a cut
//   queue      more downloads than may run at once wait their turn
//   controls   pause, go on, cancel, start again, take off the list, clear finished
//   limit      the speed limit holds
//   check      the page's SHA-256 of a file is right
//   blocks     a blocked site's file can't be fetched from the downloads page
//   asks       a plain http link, and a program file, wait for "Keep"
//   large      a file over 4 GB
//   closing    the browser closed mid-download: no question, part kept, goes on at next start;
//              a download the user paused stays paused
//   killed     the browser killed mid-download (a crash, a power cut): goes on at next start
// Every finished file is compared byte for byte (SHA-256) with what the server holds.
//
//   node downloads-test.mjs [--exe <chrome.exe>] [--profile <dir>] [--port 9334]
//                           [--out <folder for the report>] [--only <part,part>] [--keep-open]
//
// Needs nothing but Node 22+. Free, local.

import { createHash } from 'node:crypto';
import { createReadStream, existsSync, mkdirSync, readdirSync, rmSync, statSync, statfsSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, Report, arg, sleep, two, until } from './mast-test-lib.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const now = new Date();
const DAY = `${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}`;
const STAMP = `${DAY}-${two(now.getHours())}${two(now.getMinutes())}`;
const EXE = arg('exe', 'C:\\src\\chromium\\src\\out\\Mast\\chrome.exe');
const PROFILE = arg('profile', `C:\\src\\profiles\\downloads-${STAMP}`);
const PORT = Number(arg('port', '9334'));
const OUT = arg('out', process.env.DECK_TEST_OUT || 'C:\\src\\test-reports');
const ONLY = arg('only', '').split(',').filter(Boolean);
const KEEP_OPEN = process.argv.includes('--keep-open');
const SITE_PORT = 8432;
const SITE = `http://localhost:${SITE_PORT}`;
const PAGE = 'chrome://deck/downloads';
const DL = path.join(PROFILE, 'dl');
const MB = 1024 * 1024;

// ---------------------------------------------------------------- the file server

const BLOCK = MB;
class Site {
  constructor() {
    this.files = new Map();
    this.bases = new Map();
    this.server = http.createServer((req, res) => this.answer(req, res));
    this.server.keepAliveTimeout = 60000;
  }

  listen() {
    return new Promise((resolve, reject) => {
      this.server.once('error', reject);
      this.server.listen(SITE_PORT, '127.0.0.1', resolve);
    });
  }

  // rate: bytes a second for each connection (0 = as fast as it goes).
  add(name, { size, rate = 0, ranges = true, validators = true }) {
    const file = { name, size, rate, ranges, validators, version: 1, seed: this.files.size + 1,
      refuse: 0, log: [], open: new Set(), peak: 0 };
    this.files.set(name, file);
    return file;
  }

  get(name) { return this.files.get(name); }
  url(name, host = `localhost:${SITE_PORT}`) { return `http://${host}/f/${name}`; }

  base(seed) {
    if (!this.bases.has(seed)) {
      const words = new Uint32Array(BLOCK / 4);
      let x = (0x9e3779b9 ^ (seed * 0x85ebca6b)) >>> 0 || 1;
      for (let i = 0; i < words.length; i++) {
        x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0;
        words[i] = x;
      }
      this.bases.set(seed, Buffer.from(words.buffer));
    }
    return this.bases.get(seed);
  }

  // Block k of a file: the same megabyte of noise for the whole file, stamped with the
  // block's number and the file's version, so a block in the wrong place or from the
  // wrong version changes the hash.
  block(file, k) {
    const out = Buffer.from(this.base(file.seed));
    out.writeBigUInt64LE(BigInt(k), 0);
    out.writeUInt32LE(file.version, 8);
    return out;
  }

  bytes(file, pos, n) {
    const out = Buffer.allocUnsafe(n);
    let done = 0;
    while (done < n) {
      const at = pos + done;
      const k = Math.floor(at / BLOCK);
      const off = at % BLOCK;
      const take = Math.min(BLOCK - off, n - done);
      this.block(file, k).copy(out, done, off, off + take);
      done += take;
    }
    return out;
  }

  sha(file) {
    const hash = createHash('sha256');
    for (let pos = 0; pos < file.size; pos += BLOCK) {
      hash.update(this.bytes(file, pos, Math.min(BLOCK, file.size - pos)));
    }
    return hash.digest('hex');
  }

  etag(file) { return `"${file.name}-v${file.version}"`; }
  modified(file) { return new Date(Date.UTC(2026, 0, file.version, 12)).toUTCString(); }

  // Every open connection of a file gone at once, as when the network drops.
  cut(name, reset = true) {
    const file = this.get(name);
    for (const res of [...file.open]) {
      if (reset && res.socket && res.socket.resetAndDestroy) res.socket.resetAndDestroy();
      else res.destroy();
    }
  }

  async answer(req, res) {
    const url = new URL(req.url, SITE);
    const name = decodeURIComponent(url.pathname.replace(/^\/(f|page)\//, ''));
    const file = this.get(name);
    if (!file) { res.writeHead(404).end('no such file'); return; }
    if (url.pathname.startsWith('/page/')) {
      res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
      res.end(`<!doctype html><title>${name}</title><a id="go" href="/f/${encodeURIComponent(name)}">get ${name}</a>`);
      return;
    }
    const entry = { at: Date.now(), range: req.headers.range || '', ifRange: req.headers['if-range'] || '',
      host: req.headers.host, status: 0, from: 0, sent: 0 };
    file.log.push(entry);
    if (file.refuse) {
      entry.status = file.refuse;
      res.writeHead(file.refuse, { 'Content-Type': 'text/plain' }).end('not now');
      return;
    }
    let start = 0;
    let end = file.size - 1;
    let status = 200;
    const range = file.ranges && /^bytes=(\d+)-(\d*)$/.exec(entry.range);
    const still = !entry.ifRange || entry.ifRange === this.etag(file) || entry.ifRange === this.modified(file);
    if (range && still) {
      start = Number(range[1]);
      if (range[2]) end = Math.min(end, Number(range[2]));
      if (start > end) {
        entry.status = 416;
        res.writeHead(416, { 'Content-Range': `bytes */${file.size}` }).end();
        return;
      }
      status = 206;
    }
    const headers = {
      'Content-Type': 'application/octet-stream',
      'Content-Disposition': `attachment; filename="${name}"`,
      'Content-Length': String(end - start + 1),
      'Cache-Control': 'no-store',
    };
    if (file.ranges) headers['Accept-Ranges'] = 'bytes';
    if (file.validators) { headers.ETag = this.etag(file); headers['Last-Modified'] = this.modified(file); }
    if (status === 206) headers['Content-Range'] = `bytes ${start}-${end}/${file.size}`;
    entry.status = status;
    entry.from = start;
    res.writeHead(status, headers);
    file.open.add(res);
    file.peak = Math.max(file.peak, file.open.size);
    res.on('close', () => file.open.delete(res));
    res.on('error', () => {});
    const version = file.version;
    const tick = 50;
    let pos = start;
    while (pos <= end && !res.destroyed && file.version === version) {
      const most = file.rate ? Math.max(1024, Math.floor(file.rate * tick / 1000)) : BLOCK - (pos % BLOCK);
      const n = Math.min(most, end - pos + 1);
      const ok = res.write(this.bytes(file, pos, n));
      pos += n;
      entry.sent += n;
      if (file.rate) await sleep(tick);
      else if (!ok) await new Promise((r) => { res.once('drain', r); res.once('close', r); });
    }
    if (!res.destroyed) {
      // A file that changed while it was being sent can't be finished honestly.
      if (file.version === version) res.end(); else res.destroy();
    }
  }
}

function shaOfFile(file) {
  return new Promise((resolve, reject) => {
    const hash = createHash('sha256');
    createReadStream(file, { highWaterMark: 4 * MB }).on('data', (d) => hash.update(d))
        .on('end', () => resolve(hash.digest('hex'))).on('error', reject);
  });
}

const size = (n) => n >= 1024 * MB ? `${(n / (1024 * MB)).toFixed(2)} GB` : `${(n / MB).toFixed(1)} MB`;

// ---------------------------------------------------------------- the run

async function main() {
  if (!existsSync(EXE)) {
    console.error(`No browser at ${EXE} yet (the build has to finish first).`);
    return 2;
  }
  mkdirSync(OUT, { recursive: true });
  mkdirSync(path.join(PROFILE, 'Default'), { recursive: true });
  mkdirSync(DL, { recursive: true });
  // The test profile saves into its own folder and never asks where.
  const prefs = path.join(PROFILE, 'Default', 'Preferences');
  if (!existsSync(prefs)) {
    writeFileSync(prefs, JSON.stringify({
      download: { default_directory: DL, directory_upgrade: true, prompt_for_download: false },
      savefile: { default_directory: DL },
    }), 'utf8');
  }

  const site = new Site();
  await site.listen();
  const r = new Report();
  const check = (...a) => r.check(...a);
  const note = (...a) => r.note(...a);
  const wanted = (name) => !ONLY.length || ONLY.includes(name);
  const b = new Browser({ exe: EXE, profile: PROFILE, port: PORT, logPrefix: path.join(OUT, STAMP + '-downloads') });
  // plain.test is this computer too, but not "localhost": an ordinary http site.
  const FLAGS = ['--host-resolver-rules=MAP plain.test 127.0.0.1'];
  let tab = null;

  const openPage = async () => {
    tab = await b.open(PAGE);
    await until('the downloads page', () => b.evaluate(tab, `typeof window.mastDownloadsState === 'function' && window.mastDownloadsState().ready`), 30000);
    await b.evaluate(tab, `window.addEventListener('error', (e) => (window.__errors ||= []).push(e.message)); 0`);
  };
  const state = () => b.evaluate(tab, 'window.mastDownloadsState()');
  // By its id, or else by its name (the newest of that name: the list comes newest first).
  const item = async (key) => { const items = (await state()).items; return items.find((i) => i.id === key) || items.find((i) => i.name === key); };
  const send = (message, ...args) => b.evaluate(tab, `chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)}); 0`);
  const set = async (name, value) => {
    await send('downloadSet', name, value);
    await until(`the setting ${name}`, async () => (await state()).settings[name] === value, 8000);
  };
  // Asks for a link through the page's "paste a link" box; resolves with what the page was told.
  const fetchLink = (link) => b.evaluate(tab, `new Promise((resolve) => {
    const old = window.mastDownloadNew;
    window.mastDownloadNew = (error) => { window.mastDownloadNew = old; old(error); resolve(error); };
    chrome.send('downloadNew', [${JSON.stringify(link)}]);
  })`);
  const start = async (name, host) => {
    const error = await fetchLink(site.url(name, host));
    if (error) throw new Error(`"${name}" did not start: ${error}`);
    return until(`"${name}" on the list`, () => item(name), 20000);
  };
  // Watches a download until `done(item)` says so; what it saw on the way comes back.
  const watch = async (name, done, timeout = 90000, each = null) => {
    const seen = { states: new Set(), parts: 0, speed: 0, last: null, why: new Set() };
    const end = Date.now() + timeout;
    for (;;) {
      const it = await item(name);
      if (it) {
        seen.last = it;
        seen.states.add(it.state);
        if (it.why) seen.why.add(it.why);
        seen.parts = Math.max(seen.parts, it.parts.length);
        if (it.state === 'running') seen.speed = Math.max(seen.speed, it.speed);
        if (each) await each(it, seen);
        if (done(it)) return seen;
      }
      if (Date.now() > end) {
        throw new Error(`waited ${timeout / 1000} s for "${name}"; it is ${it ? `${it.state} at ${size(it.received)} of ${size(it.total)}${it.why ? ', ' + it.why : ''}` : 'not on the list'}`);
      }
      await sleep(200);
    }
  };
  const finished = (it) => it.state === 'done';
  const whole = async (name, label = 'the file on the disk is the file on the server') => {
    const file = site.get(name);
    const where = path.join(DL, name);
    if (!existsSync(where)) return check(label, false, `no ${name} in the download folder`);
    const got = statSync(where).size;
    const sha = got === file.size ? await shaOfFile(where) : '';
    return check(label, sha === site.sha(file), got === file.size ? `${size(got)}, SHA-256 ${sha.slice(0, 12)}…` : `${got} bytes on the disk, ${file.size} on the server`);
  };
  const served = (name, since = 0) => site.get(name).log.filter((e) => e.at >= since);
  // What the server was asked for, in order, for the report when something goes wrong.
  const asked = (names) => names.map((name) => `${name}: ` + site.get(name).log.map((e) =>
      `+${((e.at - site.get(names[0]).log[0].at) / 1000).toFixed(2)}s ${e.range || 'whole'} -> ${e.status} sent ${e.sent}`).join('; ')).join(' || ');
  const sentTotal = (name) => site.get(name).log.reduce((n, e) => n + e.sent, 0);

  await r.part('Start', async () => {
    await b.launch(FLAGS);
    check('the browser starts and answers', true, b.version.Browser);
    await openPage();
    const s = await state();
    check('the downloads page loads and its backend answers', s.ready && Array.isArray(s.items), `${s.items.length} on the list`);
    check('starts with 4 connections, 3 at once, no speed limit, going on by itself, keeping at exit',
        s.settings.connections === 4 && s.settings.atOnce === 3 && s.settings.limit === 0 && s.settings.resume === true && s.settings.keep === true,
        JSON.stringify(s.settings));
    check("saves into the profile's download folder", path.resolve(s.settings.folder) === path.resolve(DL), s.settings.folder);
  });
  if (b.exited !== false || !tab) {
    r.write(path.join(OUT, `${STAMP}-downloads-test.md`), `Download manager test, ${DAY}`, [`- Browser: \`${EXE}\``, `- Test profile: \`${PROFILE}\``]);
    site.server.close();
    return 1;
  }

  if (wanted('parts')) await r.part('Parts', async () => {
    const f = site.add('parts.bin', { size: 24 * MB, rate: 1.5 * MB });
    // The ordinary way in: a link clicked on a web page.
    const web = await b.open(`${SITE}/page/parts.bin`);
    await b.evaluate(web, `document.getElementById('go').click()`, { gesture: true });
    const began = Date.now();
    await until('"parts.bin" on the list', () => item('parts.bin'), 20000);
    const seen = await watch('parts.bin', finished, 90000);
    const took = (Date.now() - began) / 1000;
    const ranged = f.log.filter((e) => e.status === 206).length;
    check('a link clicked on a web page shows on the downloads page and finishes', seen.last.state === 'done', `${took.toFixed(1)} s`);
    check('it came down over several connections at once', f.peak >= 3 && ranged >= 2, `${f.peak} connections at once, ${ranged} range requests, ${f.log.length} requests in all`);
    check('the page showed its parts filling', seen.parts >= 2, `${seen.parts} parts shown at most`);
    check('faster than one connection would be', took < 24 / 1.5 - 2, `${took.toFixed(1)} s; one connection needs ${(24 / 1.5).toFixed(0)} s`);
    await whole('parts.bin');
    check('the page has its size and where it came from', seen.last.total === f.size && seen.last.received === f.size && seen.last.page.includes('/page/parts.bin'), `${seen.last.total} bytes, from ${seen.last.page}`);
    await b.closeTab(web);

    await set('connections', 1);
    const one = site.add('single.bin', { size: 6 * MB, rate: 3 * MB });
    await start('single.bin');
    await watch('single.bin', finished, 60000);
    check('with the setting at 1 it uses one connection', one.peak === 1 && one.log.every((e) => e.status === 200), `${one.peak} at once, ${one.log.length} request(s)`);
    await whole('single.bin');
    await set('connections', 4);
  });

  if (wanted('cuts')) await r.part('Cuts', async () => {
    const f = site.add('cut.bin', { size: 24 * MB, rate: 1 * MB });
    await start('cut.bin');
    await watch('cut.bin', (it) => it.received >= 6 * MB, 60000);
    const at = Date.now();
    const had = (await item('cut.bin')).received;
    site.cut('cut.bin');
    const seen = await watch('cut.bin', finished, 120000);
    const after = served('cut.bin', at);
    check('every connection cut mid-file: it stops, then goes on by itself', seen.last.state === 'done' && seen.states.has('retrying'),
        `had ${size(had)}; states seen: ${[...seen.states].join(', ')}; stopped as ${[...seen.why].join(', ') || 'nothing'}`);
    check('it went on from where it was, not from the start', after.length > 0 && after.every((e) => e.status === 206) && sentTotal('cut.bin') < f.size * 1.4,
        `${after.length} requests after the cut, all for a range: ${after.every((e) => e.status === 206)}; the server sent ${size(sentTotal('cut.bin'))} for a ${size(f.size)} file`);
    await whole('cut.bin');

    // Cut three times in a row.
    const g = site.add('cuts3.bin', { size: 18 * MB, rate: 1 * MB });
    await start('cuts3.bin');
    for (const mark of [3, 8, 13]) {
      await watch('cuts3.bin', (it) => it.received >= mark * MB || it.state === 'done', 90000);
      site.cut('cuts3.bin');
      await sleep(300);
    }
    const again = await watch('cuts3.bin', finished, 180000);
    check('cut three times in a row: still finishes by itself', again.last.state === 'done', `${g.log.length} requests`);
    await whole('cuts3.bin');
  });

  if (wanted('server')) await r.part('Server away', async () => {
    const f = site.add('away.bin', { size: 8 * MB, rate: 1 * MB });
    await start('away.bin');
    await watch('away.bin', (it) => it.received >= 2 * MB, 60000);
    f.refuse = 503;
    site.cut('away.bin');
    const at = Date.now();
    // Away for the first try (after 4 s), back before the second (8 s later).
    setTimeout(() => { f.refuse = 0; }, 7000);
    let waited = 0;
    const seen = await watch('away.bin', finished, 120000, (it) => { if (it.state === 'retrying') waited = Math.max(waited, it.wait); });
    const refused = f.log.filter((e) => e.status === 503).length;
    check('a server that says "not now" is tried again until it answers', seen.last.state === 'done' && refused >= 1,
        `${refused} tries refused, done ${((Date.now() - at) / 1000).toFixed(0)} s after the cut; stopped as ${[...seen.why].join(', ')}`);
    check('the page says it is waiting and for how long', seen.states.has('retrying') && waited > 0, `longest wait shown ${waited.toFixed(0)} s`);
    await whole('away.bin');
  });

  if (wanted('changed')) await r.part('Changed', async () => {
    const f = site.add('changed.bin', { size: 12 * MB, rate: 1 * MB });
    await start('changed.bin');
    await watch('changed.bin', (it) => it.received >= 4 * MB, 60000);
    const at = Date.now();
    f.version = 2;   // the serving loops see this and drop their connections
    const seen = await watch('changed.bin', finished, 120000);
    const after = served('changed.bin', at);
    check('the file changed on the server mid-download: it starts over by itself', seen.last.state === 'done' && after.some((e) => e.status === 200),
        `${after.length} requests after the change, ${after.filter((e) => e.status === 200).length} answered with the whole new file`);
    await whole('changed.bin', 'what is on the disk is the new file, whole, never a mix of the two');
  });

  if (wanted('noranges')) await r.part('No ranges', async () => {
    const f = site.add('plain.bin', { size: 6 * MB, rate: 2 * MB, ranges: false, validators: false });
    await start('plain.bin');
    await watch('plain.bin', (it) => it.received >= 3 * MB, 60000);
    site.cut('plain.bin');
    const seen = await watch('plain.bin', finished, 120000);
    check("a server that can't pick up where it stopped: one stream, and it starts over by itself after a cut",
        seen.last.state === 'done' && f.peak === 1 && f.log.length >= 2 && f.log.every((e) => e.status === 200), `${f.log.length} requests, ${f.peak} at once`);
    await whole('plain.bin');
  });

  if (wanted('queue')) await r.part('Queue', async () => {
    await set('atOnce', 2);
    const names = ['q1.bin', 'q2.bin', 'q3.bin', 'q4.bin'];
    for (const name of names) site.add(name, { size: 8 * MB, rate: 0.25 * MB });
    // The four are asked for while the list is being watched, so nothing is missed. Each
    // comes from a site of its own: one site gives a browser six connections, which two
    // downloads in parts use up (the part "One site" is about that).
    const starting = (async () => {
      for (const name of names) {
        const error = await fetchLink(site.url(name, `${name.slice(0, 2)}.localhost:${SITE_PORT}`));
        if (error) throw new Error(`"${name}" did not start: ${error}`);
        await sleep(500);
      }
    })();
    let most = 0;
    let over = 0;          // how long more than two ran, in a row
    let longestOver = 0;
    let sawQueued = 0;
    let grew = false;
    const heldAt = new Map();   // what a waiting one had when it was first seen waiting
    const wentOn = new Map();   // when a waiting one was first seen running again
    let last = Date.now();
    const began = last;
    const trace = [];           // every change of the four states, for when a check fails
    let before = '';
    const end = Date.now() + 150000;
    try {
      for (;;) {
        const items = (await state()).items.filter((i) => names.includes(i.name));
        const t = Date.now();
        const now = names.map((n) => { const i = items.find((x) => x.name === n); return i ? `${i.state} ${(i.received / MB).toFixed(1)}` : '-'; }).join(' | ');
        const shape = now.replace(/ [0-9.]+/g, '');
        if (shape !== before) { trace.push(`${((t - began) / 1000).toFixed(1)} s: ${now}`); before = shape; }
        const running = items.filter((i) => i.state === 'running').length;
        most = Math.max(most, running);
        over = running > 2 ? over + (t - last) : 0;
        longestOver = Math.max(longestOver, over);
        last = t;
        sawQueued = Math.max(sawQueued, items.filter((i) => i.state === 'queued').length);
        for (const i of items) {
          if (i.state === 'queued') {
            if (!heldAt.has(i.name)) heldAt.set(i.name, i.received);
            else if (i.received > heldAt.get(i.name) + 64 * 1024) grew = true;
          } else if (heldAt.has(i.name) && !wentOn.has(i.name)) wentOn.set(i.name, t);
        }
        if (items.length === names.length && items.every((i) => i.state === 'done')) break;
        if (t > end) throw new Error(`the queue did not empty: ${items.map((i) => `${i.name} ${i.state}`).join(', ')}`);
        await sleep(150);
      }
      await starting;
    } catch (e) { note(`requests: ${asked(names.filter((n) => site.get(n).log.length))}`); throw e; }
    check('with "2 at once", four downloads run two at a time', most >= 2 && longestOver < 1500,
        `${most} seen running at most; more than two for ${longestOver} ms at the longest (a new one runs for a moment before it can be held)`);
    check('the others wait their turn, taking nothing meanwhile', sawQueued === 2 && !grew, `${sawQueued} waiting at most; a waiting one grew: ${grew}`);
    check('they start by themselves, the older first', wentOn.size === 2 && wentOn.get('q3.bin') <= wentOn.get('q4.bin'),
        ['q3.bin', 'q4.bin'].map((n) => `${n} ${wentOn.has(n) ? 'went on' : 'never went on'}`).join(', '));
    if (sawQueued !== 2 || wentOn.size !== 2) note(`q1 | q2 | q3 | q4 over time: ${trace.join('; ')}`);
    for (const name of names) await whole(name, `${name} is whole`);

    // A rush: many small ones, each ending as others come in. This is where a pause and a
    // resume in a download's first moments used to end the browser.
    const rush = Array.from({ length: 12 }, (_, i) => `rush${two(i + 1)}.bin`);
    for (const name of rush) site.add(name, { size: 3 * MB, rate: 0.4 * MB });
    try {
      for (const name of rush) {
        const error = await fetchLink(site.url(name));
        if (error) throw new Error(`"${name}" did not start: ${error}`);
        await sleep(120);
      }
      await until('the rush to finish', async () => {
        const items = (await state()).items.filter((i) => rush.includes(i.name));
        return items.length === rush.length && items.every((i) => i.state === 'done');
      }, 180000, 300);
    } catch (e) { note(`requests: ${asked(rush.filter((n) => site.get(n).log.length))}`); throw e; }
    let wholeOnes = 0;
    for (const name of rush) {
      const where = path.join(DL, name);
      if (existsSync(where) && statSync(where).size === site.get(name).size && await shaOfFile(where) === site.sha(site.get(name))) wholeOnes++;
    }
    check('twelve at once, two at a time: all finish, all whole, the browser still up', wholeOnes === rush.length && b.exited === false, `${wholeOnes} of ${rush.length} whole`);
    await set('atOnce', 3);
  });

  if (wanted('site')) await r.part('One site', async () => {
    // A site gives a browser six connections over HTTP/1.1. A download in parts must not
    // take them all, or the next download from that site just sits there, not even listed.
    const names = ['s1.bin', 's2.bin', 's3.bin'];
    for (const name of names) site.add(name, { size: 12 * MB, rate: 0.3 * MB });
    const t0 = Date.now();
    for (const name of names) { await start(name); await sleep(700); }
    const took = Date.now() - t0;
    await sleep(2500);
    const items = (await state()).items.filter((i) => names.includes(i.name));
    const running = items.filter((i) => i.state === 'running').length;
    const connections = names.map((n) => site.get(n).log.length);
    check('three downloads from one site all run at once', running === 3 && took < 15000,
        `${running} running, ${(took / 1000).toFixed(1)} s from the first click to the third on the list`);
    check('the first in parts, the next two on one connection each', connections[0] >= 2 && connections[1] === 1 && connections[2] === 1,
        `connections: ${connections.join(', ')}`);
    for (const name of names) await watch(name, finished, 150000);
    for (const name of names) await whole(name, `${name} is whole`);
  });

  if (wanted('controls')) await r.part('Controls', async () => {
    site.add('pause.bin', { size: 10 * MB, rate: 0.5 * MB });
    const it = await start('pause.bin');
    await watch('pause.bin', (i) => i.received >= 2 * MB, 60000);
    await send('downloadPause', it.id);
    await watch('pause.bin', (i) => i.state === 'paused', 10000);
    const a = (await item('pause.bin')).received;
    await sleep(3000);
    const p = await item('pause.bin');
    check('pause holds it', p.state === 'paused' && p.received - a < MB, `${size(a)} then ${size(p.received)} three seconds later`);
    await send('downloadResume', it.id);
    await watch('pause.bin', finished, 90000);
    await whole('pause.bin', 'paused and gone on again: whole');

    // Pause and go on, over and over, from the download's first moment.
    site.add('hammer.bin', { size: 8 * MB, rate: 1 * MB });
    const hammerLink = site.url('hammer.bin');
    const hammered = await b.evaluate(tab, `new Promise((resolve) => {
      let id = '';
      let n = 0;
      const timer = setInterval(() => {
        if (!id) {
          const it = window.mastDownloadsState().items.find((i) => i.name === 'hammer.bin');
          if (!it) return;
          id = it.id;
        }
        chrome.send(n % 2 ? 'downloadResume' : 'downloadPause', [id]);
        if (++n >= 60) { clearInterval(timer); chrome.send('downloadResume', [id]); resolve(n); }
      }, 15);
      chrome.send('downloadNew', [${JSON.stringify(hammerLink)}]);
    })`, { timeout: 30000 });
    await watch('hammer.bin', finished, 90000);
    check('paused and resumed ' + hammered / 2 + ' times in its first second: still finishes', b.exited === false, `${site.get('hammer.bin').log.length} requests`);
    await whole('hammer.bin', 'and is whole');

    site.add('cancel.bin', { size: 10 * MB, rate: 0.5 * MB });
    const c = await start('cancel.bin');
    await watch('cancel.bin', (i) => i.received >= MB, 60000);
    await send('downloadCancel', c.id);
    await watch('cancel.bin', (i) => i.state === 'cancelled', 10000);
    await sleep(1500);
    const left = readdirSync(DL).filter((n) => /cancel|crdownload/i.test(n));
    check('cancel stops it and leaves no half file behind', left.length === 0, left.join(', ') || 'nothing left');
    await send('downloadAgain', c.id);
    const again = await until('the second try on the list', async () => (await state()).items.find((i) => i.name.startsWith('cancel') && i.state !== 'cancelled'), 20000);
    await watch(again.id, finished, 90000);
    check('"start again" fetches the same link as a new download', (await item(again.id)).state === 'done', again.name);
    const sha = await shaOfFile(path.join(DL, again.name));
    check('and that one is whole', sha === site.sha(site.get('cancel.bin')), `SHA-256 ${sha.slice(0, 12)}…`);

    const doneId = again.id;
    await send('downloadRemove', doneId);
    await until('it to leave the list', async () => !(await state()).items.some((i) => i.id === doneId), 10000);
    check('"take off the list" removes the row and keeps the file', existsSync(path.join(DL, again.name)), again.name);
    const beforeClear = (await state()).items.length;
    await send('downloadsClear');
    await until('the finished ones to leave', async () => !(await state()).items.some((i) => i.state === 'done' || i.state === 'cancelled'), 10000);
    check('"clear finished" empties the list of finished and cancelled ones, files kept',
        existsSync(path.join(DL, 'pause.bin')), `${beforeClear} rows before, ${(await state()).items.length} after`);
  });

  if (wanted('limit')) await r.part('Speed limit', async () => {
    await set('limit', 512);
    site.add('limit.bin', { size: 4 * MB });
    const began = Date.now();
    await start('limit.bin');
    const seen = await watch('limit.bin', finished, 90000);
    const took = (Date.now() - began) / 1000;
    check('at 512 KB/s a 4 MB file takes about 8 seconds', took > 5.5 && took < 18, `${took.toFixed(1)} s; fastest speed the page showed ${size(seen.speed)}/s`);
    await whole('limit.bin');
    await set('limit', 0);
    site.add('free.bin', { size: 4 * MB });
    const t = Date.now();
    await start('free.bin');
    await watch('free.bin', finished, 60000);
    check('with the limit off it is fast again', (Date.now() - t) / 1000 < 4, `${((Date.now() - t) / 1000).toFixed(1)} s`);
  });

  if (wanted('check')) await r.part('Check a file', async () => {
    const f = site.add('sum.bin', { size: 5 * MB });
    const it = await start('sum.bin');
    await watch('sum.bin', finished, 60000);
    const sha = await b.evaluate(tab, `new Promise((resolve) => {
      const old = window.mastDownloadHash;
      window.mastDownloadHash = (id, hash) => { window.mastDownloadHash = old; old(id, hash); resolve(hash); };
      chrome.send('downloadHash', [${JSON.stringify(it.id)}]);
    })`, { timeout: 30000 });
    check("the page's SHA-256 of a finished file is right", sha === site.sha(f), sha.slice(0, 16) + '…');
  });

  if (wanted('blocks')) await r.part('Blocks', async () => {
    const f = site.add('blocked.bin', { size: MB });
    const spaces = await b.open('chrome://deck/spaces');
    await until('the spaces page', () => b.evaluate(spaces, `typeof window.mastSpaces === 'function'`), 20000);
    await b.evaluate(spaces, `chrome.send('block', [['blocked.localhost'], '1h']); 0`);
    await sleep(1500);
    const said = await fetchLink(site.url('blocked.bin', `blocked.localhost:${SITE_PORT}`));
    await sleep(1500);
    check("a blocked site's file can't be fetched through the downloads page", said === 'That site is blocked now.' && f.log.length === 0 && !existsSync(path.join(DL, 'blocked.bin')),
        `the page says: "${said}"; ${f.log.length} requests reached the site`);
    const web = await b.open('about:blank');
    await b.navigate(web, site.url('blocked.bin', `blocked.localhost:${SITE_PORT}`)).catch(() => {});
    await sleep(2000);
    check('nor by going to its link in a tab', f.log.length === 0 && !existsSync(path.join(DL, 'blocked.bin')), `${f.log.length} requests reached the site`);
    await b.closeTab(web);
    await b.closeTab(spaces);
    const wrong = await fetchLink('hello there');
    check('something that is not a link is refused in words', wrong === "That isn't a web link.", wrong);
  });

  if (wanted('asks')) await r.part('Asks first', async () => {
    const f = site.add('over-http.bin', { size: 2 * MB });
    const it = await start('over-http.bin', `plain.test:${SITE_PORT}`);
    const seen = await watch('over-http.bin', (i) => i.state === 'asks' || i.state === 'done', 60000);
    check('a file over plain http (not encrypted) waits for your word', seen.last.state === 'asks' && seen.last.ask === 'insecure', `state ${seen.last.state}, asks about: ${seen.last.ask || 'nothing'}`);
    if (seen.last.state === 'asks') {
      await send('downloadKeep', it.id);
      await watch('over-http.bin', finished, 30000);
    }
    await whole('over-http.bin', 'kept: whole');
    void f;

    site.add('tool.exe', { size: 2 * MB });
    const exe = await start('tool.exe');
    const e = await watch('tool.exe', (i) => i.state === 'asks' || i.state === 'done', 60000);
    note(`a program file (tool.exe) from the paste box: ${e.last.state === 'asks' ? `asks first (${e.last.ask})` : 'saved without asking'}`);
    if (e.last.state === 'asks') {
      await send('downloadKeep', exe.id);
      await watch('tool.exe', finished, 30000);
    }
    await whole('tool.exe', 'a program file ends whole, after "Keep" if it asked');
  });

  if (wanted('large')) await r.part('Large file', async () => {
    const free = (() => { try { const s = statfsSync(PROFILE); return s.bavail * s.bsize; } catch { return 0; } })();
    const bytes = Math.floor(4.3 * 1024 * MB);
    if (free < bytes * 2.5) { note(`skipped: ${size(free)} free on the disk, the test wants ${size(bytes * 2.5)}`); return; }
    const f = site.add('large.bin', { size: bytes });
    const began = Date.now();
    await start('large.bin');
    const seen = await watch('large.bin', finished, 900000);
    const took = (Date.now() - began) / 1000;
    check('a file over 4 GB comes down', seen.last.state === 'done' && seen.last.total === bytes && seen.last.received === bytes,
        `${size(bytes)} in ${took.toFixed(0)} s (${size(bytes / took)}/s), ${f.peak} connections at once`);
    await whole('large.bin', 'and it is whole, byte for byte');
    rmSync(path.join(DL, 'large.bin'), { force: true });   // the test's own file, 4.3 GB
  });

  if (wanted('page')) await r.part('The page', async () => {
    const rows = await b.evaluate(tab, `({ rows: document.querySelectorAll('#list .dl').length, chips: document.querySelectorAll('#show button').length,
      wide: document.documentElement.scrollWidth <= window.innerWidth + 1, errors: window.__errors || [] })`);
    const listed = (await state()).items.length;
    check('one row for each download, with the choices of what to show', rows.rows === listed && rows.chips >= 3, `${rows.rows} rows for ${listed} downloads, ${rows.chips} choices`);
    check('no sideways scroll and no script errors', rows.wide && rows.errors.length === 0, rows.errors.join(' / ') || 'none');
    const found = await b.evaluate(tab, `(() => { const f = document.getElementById('find'); f.value = 'sum'; f.dispatchEvent(new Event('input'));
      const n = document.querySelectorAll('#list .dl').length; f.value = ''; f.dispatchEvent(new Event('input')); return n; })()`);
    check('search narrows the list', found >= 1 && found < Math.max(2, listed), `${found} of ${listed} match "sum"`);
    await b.send('Target.activateTarget', { targetId: tab });
    await sleep(800);
    const made = b.shot(HERE, path.join(OUT, `${STAMP}-downloads-page`));
    if (made.length) note(`picture: ${made.map((p) => path.basename(p)).join(', ')}`);
  });

  if (wanted('closing')) await r.part('Closing', async () => {
    const f = site.add('keep.bin', { size: 30 * MB, rate: 0.3 * MB });
    const g = site.add('stay.bin', { size: 8 * MB, rate: 0.3 * MB });
    await start('keep.bin');
    const stay = await start('stay.bin');
    await watch('stay.bin', (i) => i.received >= MB, 60000);
    await send('downloadPause', stay.id);
    await watch('stay.bin', (i) => i.state === 'paused', 10000);
    await watch('keep.bin', (i) => i.received >= 5 * MB, 90000);
    const had = (await item('keep.bin')).received;
    const t = Date.now();
    let closed = true;
    try { await b.close(); } catch (e) { closed = false; note(`closing: ${e.message}`); }
    check('closing the browser mid-download asks nothing and just closes', closed, `${((Date.now() - t) / 1000).toFixed(1)} s`);
    const parts = readdirSync(DL).filter((n) => n.endsWith('.crdownload')).map((n) => `${n} ${size(statSync(path.join(DL, n)).size)}`);
    check('what was downloaded is still on the disk', parts.length >= 1, parts.join(', ') || 'no part file');
    const at = Date.now();
    await b.launch(FLAGS);
    await openPage();
    const back = await until('"keep.bin" on the list again', () => item('keep.bin'), 20000);
    check('after the next start it is on the list with what it had', back.received >= had * 0.8, `had ${size(had)} at closing, lists ${size(back.received)}`);
    const seen = await watch('keep.bin', finished, 180000);
    const after = served('keep.bin', at);
    check('and it goes on by itself, from where it was', seen.last.state === 'done' && after.length > 0 && after.every((e) => e.status === 206) && sentTotal('keep.bin') < f.size * 1.4,
        `${after.length} requests after the start, all for a range: ${after.every((e) => e.status === 206)}; the server sent ${size(sentTotal('keep.bin'))} for ${size(f.size)}`);
    await whole('keep.bin');
    const p = await item('stay.bin');
    const quiet = served('stay.bin', at).length;
    check('a download you paused is still paused after the restart', !!p && p.state === 'paused' && quiet === 0, p ? `${p.state}, ${quiet} requests since the start` : 'not on the list');
    if (p) {
      await send('downloadResume', p.id);
      await watch('stay.bin', finished, 120000);
      await whole('stay.bin', 'and goes on when you say so: whole');
    }
    void g;
  });

  if (wanted('killed')) await r.part('Killed', async () => {
    const f = site.add('crash.bin', { size: 48 * MB, rate: 0.4 * MB });
    await start('crash.bin');
    await watch('crash.bin', (i) => i.received >= 8 * MB, 90000);
    // Long enough for its place to have been written down since (every three seconds).
    await sleep(4500);
    const had = (await item('crash.bin')).received;
    await b.kill();
    const at = Date.now();
    await b.launch(FLAGS);
    await openPage();
    const back = await until('"crash.bin" on the list again', () => item('crash.bin'), 20000);
    const seen = await watch('crash.bin', finished, 240000);
    const after = served('crash.bin', at);
    check('the browser killed mid-download (a crash, a power cut): it goes on by itself at the next start', seen.last.state === 'done',
        `${after.length} requests after the start (${after.map((e) => e.range || 'whole').join(', ')}); the server sent ${size(sentTotal('crash.bin'))} for ${size(f.size)}`);
    // What was written in the last seconds before a kill can't be trusted, so some of it is
    // fetched again. How much says how often the browser writes its place down.
    check('and it does not start over: what it had up to its last seconds is kept', back.received > 0 && back.received >= had - 10 * MB && after.every((e) => e.range),
        `had ${size(had)} when killed, the list has ${size(back.received)} after the start (${size(Math.max(0, had - back.received))} to fetch again)`);
    await whole('crash.bin');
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
  site.server.close();
  site.server.closeAllConnections();
  r.write(path.join(OUT, `${STAMP}-downloads-test.md`), `Download manager test, ${DAY} ${two(now.getHours())}:${two(now.getMinutes())}`, [
    `- Browser: \`${EXE}\` (${b.version ? b.version.Browser : 'did not start'})`,
    `- Test profile: \`${PROFILE}\``,
  ], [
    '## Not covered by this script',
    '',
    'The toolbar\'s own download button and its list, Ctrl+J and the menu row (they open this page), a private',
    'window\'s downloads, "Open" and "Show in its folder" (they hand over to Windows), a download that outlasts',
    'a real network change (Wi-Fi off and on), and real sites.',
    '',
  ]);
  return r.failed.length ? 1 : 0;
}

main().then((code) => process.exit(code), (e) => {
  console.error(e);
  process.exit(3);
});
