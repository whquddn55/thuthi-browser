#!/usr/bin/env node
// Lets an installed browser update itself, as its user would see it: it finds
// the next version, takes its place and opens again, with the same tabs and
// still signed in.
//   scripts/try-update.mjs <installed browser> <archive of the next version> [command]
// The browser is the .app on macOS and the executable elsewhere. |command| runs
// between the two versions and after them, to look at what else has to stay.
import { spawn, execFileSync, execSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';

const [browser, archive, command] = process.argv.slice(2).map((a, i) => (i < 2 ? path.resolve(a) : a));
const mac = process.platform === 'darwin';
const windows = process.platform === 'win32';
const platform = mac ? `macos-${process.arch}` : windows ? 'windows-x64' : 'linux-x64';
const home = fs.mkdtempSync(path.join(os.tmpdir(), 'thb-'));
const name = (what) => windows ? `\\\\.\\pipe\\thb-update-${what}` : path.join(home, what);
const control = name('control');
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

const file = fs.readFileSync(archive);
const keys = crypto.generateKeyPairSync('ed25519');
const seen = [];
let version = '';
const server = http.createServer((request, answer) => {
  if (request.url === '/update.json' && version) {
    const url = `http://127.0.0.1:${server.address().port}`;
    const data = JSON.stringify({ version, page: url, files: { [platform]: {
      url: `${url}/file`, size: file.length, sha256: crypto.createHash('sha256').update(file).digest('hex') } } });
    answer.end(JSON.stringify({ data, signature: crypto.sign(null, Buffer.from(data), keys.privateKey).toString('base64') }));
  } else if (request.url === '/file') {
    answer.setHeader('Content-Length', file.length);
    answer.end(file);
  } else if (request.url === '/page') {
    // A cookie only comes back if the next version can read its key.
    seen.push(request.headers.cookie || '');
    answer.setHeader('Set-Cookie', 'signed=in; Max-Age=99999');
    answer.setHeader('Content-Type', 'text/html');
    answer.end('<title>page</title><h1>page</h1>');
  } else { answer.statusCode = 404; answer.end(); }
}).listen(0, '127.0.0.1');
await new Promise((done) => server.once('listening', done));
const page = `http://127.0.0.1:${server.address().port}/page`;

const get = (what) => new Promise((done) => {
  const request = http.get({ socketPath: control, path: what, timeout: 3000 }, (answer) => {
    let text = '';
    answer.on('data', (more) => { text += more; });
    answer.on('end', () => { try { done(JSON.parse(text)); } catch { done(null); } });
  });
  request.on('error', () => done(null));
  request.on('timeout', () => { request.destroy(); done(null); });
});
const state = async () => (await get('/version'))?.update || {};
async function wait(what, check, seconds) {
  const started = Date.now();
  for (let last; ; await sleep(300)) {
    last = await check();
    if (last) { console.log(`${what} (${((Date.now() - started) / 1000).toFixed(1)}s)`); return last; }
    if (Date.now() - started > seconds * 1000) {
      console.log(`failed: ${what}; ${JSON.stringify(await state())}, tabs ${JSON.stringify((await get('/tabs'))?.tabs?.map((t) => t.url))}, cookies ${JSON.stringify(seen)}`);
      stop();
      process.exit(1);
    }
  }
}

const env = {
  CB_PROFILE_DIR: path.join(home, 'profile'), CB_CONTROL_SOCKET: control, CB_CDP_SOCKET: name('cdp'), CB_DISABLE_GPU: '1',
  CB_UPDATE_URL: `http://127.0.0.1:${server.address().port}/update.json`,
  // It looks more often, and does not wait for the user to press the button.
  CB_UPDATE_EVERY_MS: '2000', CB_UPDATE_RESTART: '1',
  CB_UPDATE_KEY: keys.publicKey.export({ type: 'spki', format: 'der' }).subarray(-32).toString('base64'),
};
const program = mac ? `${browser}/Contents/MacOS/thuthi_browser_views` : browser;
function stop() {
  try {
    if (windows) execFileSync('taskkill', ['/F', '/T', '/IM', path.basename(program)], { stdio: 'ignore' });
    else execFileSync('pkill', ['-9', '-f', `^${program}`]);
  } catch { /* none left */ }
}

// Like from the Dock: otherwise macOS takes it for a part of this script when it
// comes to what is allowed.
if (mac) execFileSync('open', ['-n', ...Object.entries(env).flatMap(([k, v]) => ['--env', `${k}=${v}`]), browser, '--args', page]);
else spawn(program, [page], { env: { ...process.env, ...env }, cwd: home, stdio: 'inherit', detached: true }).unref();

const first = (await wait('it runs', async () => { const s = await state(); return s.version && s; }, 60)).version;
await wait('the page is there', async () => (await get('/tabs')).tabs.some((t) => t.url === page && t.title === 'page'), 60);
if (command) execSync(`${command} before`, { stdio: 'inherit' });
await sleep(1500);
version = '9' + first.slice(1);
await wait(`${version} runs`, async () => (await state()).version === version, 240);
await wait('with its tab', async () => (await get('/tabs'))?.tabs.some((t) => t.url === page && t.title === 'page'), 60);
await wait('and the cookie', () => seen.length > 1 && seen.at(-1).includes('signed=in'), 5);
if (command) execSync(`${command} after`, { stdio: 'inherit' });
await wait('the old version is gone', () => {
  const app = mac ? browser : path.dirname(browser);
  return !fs.existsSync(path.join(path.dirname(app), `.${path.basename(app)}.update`));
}, 60);
stop();
console.log('ok: it updated itself');
process.exit(0);
