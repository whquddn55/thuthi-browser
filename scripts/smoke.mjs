#!/usr/bin/env node
// Starts a packaged browser with a profile of its own and sees whether a page runs in it.
//   scripts/smoke.mjs <executable> [command that takes a picture]
import { spawn, execSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';

const [binary, picture] = process.argv.slice(2);
const home = fs.mkdtempSync(path.join(os.tmpdir(), 'thb-'));
const name = (what) => process.platform === 'win32' ? `\\\\.\\pipe\\thb-smoke-${what}` : path.join(home, what);
const control = name('control');
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

const server = http.createServer((request, answer) => {
  answer.setHeader('Content-Type', 'text/html');
  answer.end('<title>no script</title><h1>It works</h1><script>document.title = "ran " + (6 * 7)</script>');
}).listen(0, '127.0.0.1');
await new Promise((done) => server.once('listening', done));
const url = `http://127.0.0.1:${server.address().port}/`;

const env = { ...process.env, CB_PROFILE_DIR: path.join(home, 'profile'), CB_CONTROL_SOCKET: control, CB_CDP_SOCKET: name('cdp') };
// The runners have no keychain that would answer.
const browser = spawn(path.resolve(binary), ['--use-mock-keychain', url], { env, cwd: path.dirname(path.resolve(binary)), stdio: 'inherit' });
let ended = null;
browser.on('error', (error) => { ended = String(error); });
browser.on('exit', (code, signal) => { ended = `it ended: ${signal || code}`; });

const tabs = () => new Promise((done) => {
  const request = http.get({ socketPath: control, path: '/tabs', timeout: 3000 }, (answer) => {
    let text = '';
    answer.on('data', (more) => { text += more; });
    answer.on('end', () => { try { done(JSON.parse(text).tabs); } catch { done(null); } });
  });
  request.on('error', () => done(null));
  request.on('timeout', () => { request.destroy(); done(null); });
});

let last = null;
let fine = false;
for (const end = Date.now() + 60_000; !fine && !ended && Date.now() < end; await sleep(500)) {
  last = await tabs() || last;
  fine = !!last?.some((tab) => tab.title === 'ran 42');
}
if (picture) {
  await sleep(2000);
  try { execSync(picture, { stdio: 'inherit', timeout: 20_000 }); } catch { /* the page is what counts */ }
}
if (fine && ended) fine = false;
if (fine && process.platform !== 'win32') {
  // Asked to end, it closes its windows and saves.
  browser.kill('SIGTERM');
  for (let i = 0; i < 40 && !ended; i++) await sleep(250);
  if (ended !== 'it ended: 0') { console.log(`does not end by itself: ${ended}`); fine = false; ended ||= 'still running'; }
}
console.log(fine ? 'ok: a page runs' : `failed: ${ended || 'no page'}; tabs: ${JSON.stringify(last)}`);
browser.kill('SIGKILL');
process.exit(fine ? 0 : 1);
