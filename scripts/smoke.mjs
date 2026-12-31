#!/usr/bin/env node
// Starts a packaged browser with a profile of its own and sees whether a page runs in it.
//   scripts/smoke.mjs <executable> [command that takes a picture]
import { spawn, execFileSync, execSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';

const [binary, picture] = process.argv.slice(2);
const home = fs.mkdtempSync(path.join(os.tmpdir(), 'thb-'));
const name = (what) => process.platform === 'win32' ? `\\\\.\\pipe\\thb-smoke-${what}` : path.join(home, what);
const control = name('control');
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

const clips = new URL('../tests/video/', import.meta.url);
const server = http.createServer((request, answer) => {
  const clip = request.url.match(/^\/video\/([a-z0-9.]*)$/)?.[1];
  if (clip !== undefined) {
    answer.setHeader('Content-Type', clip.endsWith('.mp4') ? 'video/mp4' : clip.endsWith('.m4a') ? 'audio/mp4' : 'text/html');
    return answer.end(fs.readFileSync(new URL(clip || 'index.html', clips)));
  }
  answer.setHeader('Content-Type', 'text/html');
  answer.end('<title>no script</title><h1>It works</h1><a href="/wheel" style="position:fixed;inset:0"></a><script>document.title = "ran " + (6 * 7)</script>');
}).listen(0, '127.0.0.1');
await new Promise((done) => server.once('listening', done));
const url = `http://127.0.0.1:${server.address().port}/`;

const env = { ...process.env, CB_PROFILE_DIR: path.join(home, 'profile'), CB_CONTROL_SOCKET: control, CB_CDP_SOCKET: name('cdp'),
  CB_UPDATE_URL: 'http://127.0.0.1:1/' };  // it is the version it is
// The runners have no keychain that would answer.
const browser = spawn(path.resolve(binary), ['--use-mock-keychain', url], { env, cwd: path.dirname(path.resolve(binary)), stdio: 'inherit' });
let ended = null;
browser.on('error', (error) => { ended = String(error); });
browser.on('exit', (code, signal) => { ended = `it ended: ${signal || code}`; });

const ask = (path, body) => new Promise((done) => {
  const request = http.request({ socketPath: control, path, timeout: 3000, method: body ? 'POST' : 'GET' }, (answer) => {
    let text = '';
    answer.on('data', (more) => { text += more; });
    answer.on('end', () => { try { done(JSON.parse(text)); } catch { done(null); } });
  });
  request.on('error', () => done(null));
  request.on('timeout', () => { request.destroy(); done(null); });
  request.end(body && JSON.stringify(body));
});
const tabs = async () => (await ask('/tabs'))?.tabs;

let last = null;
let fine = false;
let wrong = '';
for (const end = Date.now() + 60_000; !fine && !ended && Date.now() < end; await sleep(500)) {
  last = await tabs() || last;
  fine = !!last?.some((tab) => tab.title === 'ran 42');
}
// Whether the pages run in the sandbox. Linux needs user namespaces for it, which
// a build machine may not allow. SANDBOX=1 says that this one does.
if (fine) {
  const lines = execFileSync(...(process.platform === 'win32'
    ? ['powershell', ['-NoProfile', '-Command', 'Get-CimInstance Win32_Process | ForEach-Object CommandLine']]
    : ['ps', ['-axww', '-o', 'args=']]), { encoding: 'utf8', maxBuffer: 1 << 26 }).split('\n');
  const pages = lines.filter((line) => line.includes('--type=renderer') && line.includes('thuthi_browser_views'));
  const open = pages.filter((line) => line.includes('--no-sandbox')).length;
  console.log(`sandbox: ${pages.length} page processes, ${open} without`);
  if ((process.platform !== 'linux' || process.env.SANDBOX) && (open || !pages.length)) wrong = 'no sandbox';
}

// The formats of most video. Windows and macOS decode the picture on the graphics
// card, which a build machine may lack: then the browser has to say so.
if (fine) {
  await ask('/tabs', { url: `${url}video/`, activate: true });
  let tab = null;
  for (let i = 0; i < 40 && !tab?.title.startsWith('plays:'); i++) {
    await sleep(500);
    tab = (await tabs())?.find((one) => one.url === `${url}video/`) || tab;
  }
  const title = tab?.title || 'video: no answer';
  console.log(title);
  if (tab) await ask('/tabs/close', { id: tab.id });
  const picture = process.platform === 'linux' ? 'ok' : '(ok|no)';
  // The official engines play neither: ours are listed there (scripts/fetch-cef.sh).
  const system = { 'linux-x64': 'linux64', 'win32-x64': 'windows64', 'darwin-x64': 'macosx64', 'darwin-arm64': 'macosarm64' }[`${process.platform}-${process.arch}`];
  const ours = fs.readFileSync(new URL('../engine/engines.txt', import.meta.url), 'utf8').split('\n').some((line) => line.startsWith(`${system} `));
  if (ours && !new RegExp(`^plays: video file ${picture}, video pieces ${picture}, sound file ok, sound pieces ok$`).test(title)) wrong = 'H.264 and AAC do not play';
}

const mac = process.platform === 'darwin';
const run = (file, args) => { try { execFileSync(file, args, { stdio: 'inherit', timeout: 20_000 }); } catch (error) { console.log(String(error)); } };

// The real wheel button, where no other test presses it: the page is one large
// link, and the middle of the screen is on it.
if (fine && process.platform !== 'linux') {
  const wheel = mac ? ['osascript', ['-l', 'JavaScript', '-e', `
      ObjC.import('AppKit'); ObjC.import('CoreGraphics');
      const size = $.NSScreen.mainScreen.frame.size, at = $.CGPointMake(size.width / 2, size.height / 2);
      for (const what of [$.kCGEventMouseMoved, $.kCGEventOtherMouseDown, $.kCGEventOtherMouseUp]) {
        $.CGEventPost($.kCGHIDEventTap, $.CGEventCreateMouseEvent($(), what, at, $.kCGMouseButtonCenter)); delay(0.2);
      }`]]
    : ['powershell', ['-NoProfile', '-Command', `Add-Type -AssemblyName System.Windows.Forms, System.Drawing
      Add-Type -Namespace W -Name Mouse -MemberDefinition '[DllImport("user32.dll")] public static extern void mouse_event(int what, int x, int y, int data, IntPtr more);'
      $all = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
      [System.Windows.Forms.Cursor]::Position = New-Object System.Drawing.Point([int]($all.Width / 2), [int]($all.Height / 2))
      Start-Sleep -Milliseconds 300; [W.Mouse]::mouse_event(0x20, 0, 0, 0, [IntPtr]::Zero)
      Start-Sleep -Milliseconds 90; [W.Mouse]::mouse_event(0x40, 0, 0, 0, [IntPtr]::Zero)`]];
  let opened = [];
  for (let i = 0; i < 3 && !opened.length; i++) {
    await sleep(1500);
    run(...wheel);
    await sleep(2500);
    last = await tabs() || last;
    opened = last.filter((tab) => tab.url === `${url}wheel`);
  }
  console.log(`wheel: opened ${opened.length}, in front ${opened.filter((tab) => tab.active).length}`);
  if (opened.length !== 1 || opened[0].active) wrong = 'the wheel button opens no tab behind';
}

// Real keys as well: a new tab, an address, copy and paste.
if (fine && process.platform !== 'linux') {
  const key = async (letter) => {
    if (mac) run('osascript', ['-e', `tell application "System Events" to keystroke "${letter}" using command down`]);
    else type(`^${letter}`);
    await sleep(1200);
  };
  const type = (text) => mac ? run('osascript', ['-e', `tell application "System Events" to keystroke "${text}"`])
    : run('powershell', ['-NoProfile', '-Command', `Add-Type -AssemblyName System.Windows.Forms; [System.Windows.Forms.SendKeys]::SendWait('${text}')`]);
  const enter = async () => { if (mac) run('osascript', ['-e', 'tell application "System Events" to key code 36']); else type('{ENTER}'); await sleep(2500); };
  const second = `${url}second`;
  const count = async () => { last = await tabs() || last; return last.filter((tab) => tab.url === second && tab.title === 'ran 42').length; };
  for (let again = mac; ; again = false) {
    await sleep(1500);
    await key('t'); type(second); await enter();
    let typed = await count();
    // A slow machine may still be loading it.
    for (let left = 5; !typed && left; --left) { await sleep(1000); typed = await count(); }
    await key('l'); await key('c'); await key('t'); await key('v'); await enter();
    const pasted = await count();
    await key('w');
    const closed = await count();
    console.log(`keys: typed ${typed}, pasted ${pasted}, closed ${closed}`);
    if (typed === 1 && pasted === 2 && closed === 1) break;
    if (!again || typed || pasted) { wrong = 'the keys do something else'; break; }
    // A build machine may have a question of its own open, and that got the keys.
    run('killall', ['UserNotificationCenter']);
  }
}
if (picture) {
  await sleep(2000);
  try { execSync(picture, { stdio: 'inherit', timeout: 20_000 }); } catch { /* the page is what counts */ }
}
if (ended || wrong) fine = false;
if (fine && process.platform !== 'win32') {
  // Asked to end, it closes its windows and saves.
  browser.kill('SIGTERM');
  for (let i = 0; i < 40 && !ended; i++) await sleep(250);
  if (ended !== 'it ended: 0') { console.log(`does not end by itself: ${ended}`); fine = false; ended ||= 'still running'; }
}
console.log(fine ? 'ok: a page runs' : `failed: ${ended || wrong || 'no page'}; tabs: ${JSON.stringify(last)}`);
browser.kill('SIGKILL');
process.exit(fine ? 0 : 1);
