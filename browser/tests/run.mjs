#!/usr/bin/env node
// Runs every test of the browser, one after the other, and says what passed.
//
//   node browser/tests/run.mjs [--exe <chrome.exe>] [--out <folder for the reports>] [--only <test,test>]
//
// The tests: first-run (the whole browser, start to restart), downloads (the download
// manager against a file server that misbehaves on purpose), health (crashes, the session
// coming back, the connection ring), palette (the command palette, Ctrl+E), history
// (the History page, Ctrl+H), notes (Markdown notes), reading (the reading list and
// its copies), bookmarks (folders, tags, suggestions), feeds (RSS and Atom), pictures
// (the built-in paintings, their turns, the caption on the new tab page) and adblock
// (uBlock Origin, built in: ad hosts never asked, ad boxes hidden). Each
// writes a report (a .md file) with every check and what was seen. Needs Node 22+ and Python. Nothing leaves this PC.

import { spawnSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const args = process.argv.slice(2);
const value = (name) => {
  const i = args.indexOf(`--${name}`);
  return i >= 0 ? args[i + 1] : undefined;
};
const only = (value('only') || '').split(',').filter(Boolean);
const pass = [];
for (const name of ['exe', 'out']) {
  if (value(name)) pass.push(`--${name}`, value(name));
}
// The tests' own folder for throwaway profiles is a Windows one: elsewhere, beside the reports.
const WINDOWS = process.platform === 'win32';
if (!WINDOWS && !(value('exe') && value('out'))) {
  console.error('On Linux say where things are: --exe <chrome> --out <folder for the reports>');
  process.exit(2);
}
const profile = (test) => (WINDOWS ? [] : ['--profile', path.join(value('out'), 'profiles', `${test}-${Date.now()}`)]);

const tests = ['first-run', 'downloads', 'health', 'palette', 'history', 'notes', 'reading', 'bookmarks', 'feeds', 'pictures', 'adblock'].filter((t) => !only.length || only.includes(t));
const results = [];
for (const test of tests) {
  console.log(`\n=== ${test} ===`);
  const started = Date.now();
  const run = spawnSync(process.execPath, [path.join(HERE, `${test}-test.mjs`), ...pass, ...profile(test)], { stdio: 'inherit' });
  results.push({ test, code: run.status, minutes: ((Date.now() - started) / 60000).toFixed(1) });
}
console.log('\n=== All tests ===');
for (const r of results) {
  console.log(`${r.code === 0 ? 'PASS' : 'FAIL'}  ${r.test}  (${r.minutes} min${r.code === 0 ? '' : `, exit code ${r.code}`})`);
}
process.exit(results.every((r) => r.code === 0) ? 0 : 1);
