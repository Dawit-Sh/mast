// What Mast's test scripts share: starting the built browser on a test profile, driving it
// over its debugging port, and writing down what was seen. (first-run-test.mjs has its own
// copy of the browser part from before this file existed.)

import { spawn, spawnSync } from 'node:child_process';
import { existsSync, readdirSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';

export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
// A folder that ships with the browser (mast-wallpapers, mast-extensions, ...): beside the
// browser in a build folder, in its version folder in an installed copy.
export function shipped(exe, name) {
  const here = path.dirname(exe);
  let versions = [];
  try {
    versions = readdirSync(here, { withFileTypes: true }).filter((d) => d.isDirectory() && /^\d+\./.test(d.name)).map((d) => path.join(here, d.name));
  } catch {}
  return [here, ...versions].map((d) => path.join(d, name)).find((d) => existsSync(d)) || path.join(here, name);
}

export const two = (n) => String(n).padStart(2, '0');

export const arg = (name, fallback) => {
  const i = process.argv.indexOf(`--${name}`);
  return i > 0 && process.argv[i + 1] ? process.argv[i + 1] : fallback;
};

export async function until(what, fn, timeout = 20000, step = 250) {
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

// The checks of one run, and the report they make.
export class Report {
  constructor() {
    this.results = [];
    this.notes = [];
    this.section = '';
  }

  check(name, ok, detail = '') {
    this.results.push({ section: this.section, name, ok: !!ok, detail: String(detail) });
    console.log(`${ok ? 'PASS' : 'FAIL'}  ${this.section}: ${name}${detail ? '  (' + detail + ')' : ''}`);
    return !!ok;
  }

  note(text) {
    this.notes.push(`${this.section}: ${text}`);
    console.log(`note  ${this.section}: ${text}`);
  }

  // One part of the test: a failure inside it is a failed check, and the next part still runs.
  async part(name, fn) {
    this.section = name;
    try {
      await fn();
    } catch (e) {
      this.check('ran to the end', false, e.message);
    }
  }

  get failed() {
    return this.results.filter((r) => !r.ok);
  }

  write(file, title, head, tail = []) {
    const lines = [
      `# ${title}`,
      '',
      ...head,
      `- Result: **${this.results.length - this.failed.length} of ${this.results.length} checks passed**` +
          (this.failed.length ? `, ${this.failed.length} failed` : ''),
      '',
      '| | Part | Check | What was seen |',
      '|---|---|---|---|',
      ...this.results.map((r) => `| ${r.ok ? 'pass' : '**FAIL**'} | ${r.section} | ${r.name} | ${r.detail.replace(/\|/g, '/')} |`),
      '',
      '## Notes',
      '',
      ...this.notes.map((n) => `- ${n}`),
      '',
      ...tail,
    ];
    writeFileSync(file, lines.join('\n'), 'utf8');
    console.log(`\n${this.results.length - this.failed.length} of ${this.results.length} passed. Report: ${file}`);
  }
}

// The helpers that look at and press the browser's own windows, from outside it: one for
// Windows, one for Linux. Both print the same words.
const WINDOWS = process.platform === 'win32';
export const PYTHON = WINDOWS ? 'python' : 'python3';
const powershell = (script, more, timeout) => spawnSync('powershell',
    ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', script, ...more], { encoding: 'utf8', timeout });

// A picture of each window of the process that is on screen: the files made.
export function shootWindows(here, pid, prefix) {
  const script = path.join(here, WINDOWS ? 'capture-window.ps1' : 'linux-windows.py');
  if (!existsSync(script)) return [];
  const r = WINDOWS ? powershell(script, ['-ProcessId', String(pid), '-Prefix', prefix], 30000)
      : spawnSync('python3', [script, 'shot', '--pid', String(pid), '--prefix', prefix], { encoding: 'utf8', timeout: 30000 });
  return (r.stdout || '').trim().split(/\r?\n/).filter((l) => l.endsWith('.png'));
}

// Presses (or counts) the browser's own buttons that carry the words `name`. What the helper
// printed, and its errors.
export function pressButton(here, pid, name, { index, count = false, tries } = {}) {
  const script = path.join(here, WINDOWS ? 'press-button.ps1' : 'linux-windows.py');
  if (!existsSync(script)) return { out: '', err: `${path.basename(script)} is missing`, status: 1 };
  const more = [
    ...(index === undefined ? [] : [WINDOWS ? '-Index' : '--index', String(index)]),
    ...(count ? [WINDOWS ? '-Count' : '--count'] : []),
    ...(tries === undefined ? [] : [WINDOWS ? '-Tries' : '--tries', String(tries)]),
  ];
  const r = WINDOWS ? powershell(script, ['-ProcessId', String(pid), '-Name', name, ...more], 90000)
      : spawnSync('python3', [script, 'press', '--pid', String(pid), '--name', name, ...more], { encoding: 'utf8', timeout: 90000 });
  return { out: (r.stdout || '').trim(), err: (r.stderr || r.error?.message || '').trim(), status: r.status };
}

// The crash files there are, one for each process that crashed; a kill leaves none. On Windows
// they are in the profile's folder; on Linux always in the one of the everyday profile, whatever
// folder the browser was started with. So compare with a count taken before.
export function crashFilesOf(profile) {
  const folder = WINDOWS ? path.join(profile, 'Crashpad', 'reports')
      : path.join(process.env.XDG_CONFIG_HOME || path.join(os.homedir(), '.config'), 'deck-browser', 'Crash Reports');
  return existsSync(folder) ? readdirSync(folder, { recursive: true }).map(String).filter((f) => f.endsWith('.dmp')) : [];
}

// How a test starts the browser. On Linux: in a process group of its own, so that all of it can
// be killed at once, and visible to the screen reader's interface, which the helper above uses.
export const SPAWN = WINDOWS ? { stdio: 'ignore' }
    : { stdio: 'ignore', detached: true, env: { ...process.env, ACCESSIBILITY_ENABLED: '1' } };

export class Browser {
  constructor({ exe, profile, port, logPrefix }) {
    this.exe = exe;
    this.profile = profile;
    this.port = port;
    this.logPrefix = logPrefix;
    this.launches = 0;
  }

  async launch(extra = []) {
    const args = [
      `--user-data-dir=${this.profile}`, `--remote-debugging-port=${this.port}`, '--no-first-run',
      '--no-default-browser-check',
      // The test's window needn't be on top: without these a window that sits behind another
      // app counts as hidden.
      '--disable-features=CalculateNativeWinOcclusion', '--disable-backgrounding-occluded-windows',
      // The browser's own log, one file per start: a crash says why in its last lines.
      '--enable-logging', `--log-file=${this.logPrefix}-browser-${++this.launches}.log`,
      ...extra,
    ];
    this.exited = false;
    this.child = spawn(this.exe, args, SPAWN);
    this.child.on('exit', (code) => {
      this.exited = true;
      this.exitCode = code;
      for (const [id, waiting] of this.pending || []) {
        clearTimeout(waiting.timer);
        waiting.reject(new Error(`the browser is gone (exit code ${code}): ${waiting.method} got no answer`));
        this.pending.delete(id);
      }
    });
    const version = await until('the debugging port', async () => {
      const r = await fetch(`http://127.0.0.1:${this.port}/json/version`);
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

  // A tab that was put to sleep and woke has a new session: ask once more with a fresh one.
  async evaluate(targetId, expression, options = {}) {
    try {
      return await this.evaluateOnce(targetId, expression, options);
    } catch (e) {
      if (!/Session with given id not found/.test(e.message)) throw e;
      this.sessions.delete(targetId);
      return this.evaluateOnce(targetId, expression, options);
    }
  }

  async evaluateOnce(targetId, expression, { gesture = false, timeout = 20000 } = {}) {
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

  async open(url) {
    const { targetId } = await this.send('Target.createTarget', { url });
    if (!url.startsWith('about:')) {
      // A new tab is a blank page for a moment, and a blank page counts as loaded.
      await until('the new tab to leave the blank page', async () => (await this.evaluate(targetId, 'location.href')) !== 'about:blank', 30000, 50);
      await this.loaded(targetId);
    }
    return targetId;
  }

  async closeTab(targetId) {
    try { await this.send('Target.closeTarget', { targetId }); } catch { /* already gone */ }
    this.sessions.delete(targetId);
  }

  // Quits the way the user does (every window closed in turn).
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

  // The crash files the browser has written in this profile (one for each process that
  // crashed; a kill leaves none).
  crashFiles() {
    return crashFilesOf(this.profile);
  }

  // The extensions that are in this profile. A test installs none, so any that is here came
  // by itself (another program on this PC asking Chrome-family browsers to add it).
  extensions() {
    const folder = path.join(this.profile, 'Default', 'Extensions');
    return existsSync(folder) ? readdirSync(folder).filter((f) => f !== 'Temp') : [];
  }

  // Gone at once, as in a crash or a power cut: nothing gets to tidy up.
  async kill() {
    if (this.exited) return;
    if (WINDOWS) spawnSync('taskkill', ['/PID', String(this.child.pid), '/T', '/F'], { stdio: 'ignore' });
    else try { process.kill(-this.child.pid, 'SIGKILL'); } catch { /* gone already */ }
    await until('the browser to be gone', () => this.exited, 20000).catch(() => {});
    await sleep(1500);
  }

  // A picture of each of the browser's windows.
  shot(here, prefix) {
    return this.child ? shootWindows(here, this.child.pid, prefix) : [];
  }
}
