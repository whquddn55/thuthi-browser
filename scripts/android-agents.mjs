#!/usr/bin/env node
// parallel-browser on the phone: lets the agents of this computer use tabs of
// thuthi-browser for Android, over USB (or whatever adb is connected by).
//
//   node scripts/android-agents.mjs              until Ctrl+C; prints how to use it
//   node scripts/android-agents.mjs nodejs -e …  one parallel-browser command
//
// On the phone: Settings → 에이전트 → "USB로 연결한 컴퓨터에서 조종".
//
// The bridge in agent/ knows a browser by two sockets, for control and for CDP.
// This makes the two for the phone, out of the one WebView has for each app.
// No TCP port is opened. Only tabs made for agents are passed on.
import { spawn, execFileSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = fileURLToPath(new URL('.', import.meta.url));
const PACKAGE = process.env.THB_ANDROID_PACKAGE || 'kr.thuthi.browser';
const DIR = process.env.THB_ANDROID_DIR || `/tmp/thuthi-browser-android-${process.getuid()}`;
const [CDP, CONTROL, PHONE] = ['cdp', 'control', 'phone'].map((name) => join(DIR, name));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const fail = (text) => { console.error(`error: ${text}`); process.exit(1); };

fs.mkdirSync(DIR, { recursive: true, mode: 0o700 });
const owned = fs.lstatSync(DIR);
if (!owned.isDirectory() || owned.uid !== process.getuid() || owned.mode & 0o077) fail(`${DIR} is not private to this user`);

function adb(...args) {
  try { return execFileSync(process.env.ADB || 'adb', args, { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] }).trim(); } catch (e) {
    if (e.code === 'ENOENT') fail('adb is not installed (Android platform-tools)');
    return '';
  }
}

// ---------- WebSocket frames, for both sides ----------

/** Calls |onMessage| with every text message on |socket|. Returns how to send one. */
function frames(socket, first, asClient, onMessage) {
  let buf = first;
  let parts = [];
  const send = (text, opcode = 1) => {
    const body = Buffer.from(text);
    const n = body.length;
    const mask = asClient ? 0x80 : 0;
    const head = n < 126 ? Buffer.from([0x80 | opcode, mask | n])
      : n < 65536 ? Buffer.from([0x80 | opcode, mask | 126, n >> 8, n & 255])
        : Buffer.concat([Buffer.from([0x80 | opcode, mask | 127]), (() => { const b = Buffer.alloc(8); b.writeBigUInt64BE(BigInt(n)); return b; })()]);
    if (!asClient) { socket.write(Buffer.concat([head, body])); return; }
    const key = crypto.randomBytes(4);
    for (let i = 0; i < n; i++) body[i] ^= key[i & 3];
    socket.write(Buffer.concat([head, key, body]));
  };
  let waiting = [];
  let size = 0;
  let need = 2;
  const read = () => {
    while (buf.length >= 2) {
      let n = buf[1] & 0x7f;
      let at = 2;
      if (n === 126) { at = 4; if (buf.length < 4) break; n = buf.readUInt16BE(2); } else if (n === 127) { at = 10; if (buf.length < 10) break; n = Number(buf.readBigUInt64BE(2)); }
      const masked = buf[1] & 0x80;
      if (masked) at += 4;
      if (buf.length < at + n) { need = at + n; return; }
      const body = Buffer.from(buf.subarray(at, at + n));
      if (masked) for (let i = 0; i < n; i++) body[i] ^= buf[at - 4 + (i & 3)];
      const [final, opcode] = [buf[0] & 0x80, buf[0] & 15];
      buf = buf.subarray(at + n);
      if (opcode === 8) { socket.end(); return; }
      if (opcode === 9) send(body, 10);
      if (opcode > 2) continue;
      parts.push(body);
      if (final) onMessage(JSON.parse(Buffer.concat(parts.splice(0)).toString()));
    }
    need = buf.length + 1;
  };
  socket.on('data', (chunk) => {
    waiting.push(chunk);
    size += chunk.length;
    if (buf.length + size < need) return; // a screenshot comes in many pieces
    buf = Buffer.concat([buf, ...waiting]);
    waiting = [];
    size = 0;
    read();
  });
  read();
  return send;
}

// ---------- the phone ----------

const getJson = (path) => new Promise((resolve, reject) => {
  const req = http.get({ socketPath: PHONE, path, headers: { Host: 'localhost' }, timeout: 5000 }, (res) => {
    let data = '';
    res.on('data', (c) => { data += c; }).on('end', () => { try { resolve(JSON.parse(data)); } catch (e) { reject(e); } });
  });
  req.on('timeout', () => req.destroy(new Error('the phone does not answer'))).on('error', reject);
});

/** A page of the phone. */
class Page {
  #next = 1;
  #pending = new Map();
  onEvent = () => {};
  onClose = () => {};
  static open(targetId) {
    const page = new Page();
    return new Promise((resolve, reject) => {
      const socket = net.connect(PHONE, () => socket.write(`GET /devtools/page/${targetId} HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n` +
        `Connection: Upgrade\r\nSec-WebSocket-Key: ${crypto.randomBytes(16).toString('base64')}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
      let head = Buffer.alloc(0);
      const start = (chunk) => {
        head = Buffer.concat([head, chunk]);
        const end = head.indexOf('\r\n\r\n');
        if (end < 0) return;
        socket.off('data', start);
        if (!head.toString('latin1', 0, 12).endsWith('101')) { socket.destroy(); return; }
        page.write = frames(socket, head.subarray(end + 4), true, (m) => page.#got(m));
        resolve(page);
      };
      socket.on('data', start).on('error', reject).on('close', () => {
        reject(new Error('the page went away'));
        for (const p of page.#pending.values()) p.reject(new Error('the page went away'));
        page.onClose();
      });
      page.close = () => socket.destroy();
    });
  }
  send(method, params = {}, sessionId) {
    const id = this.#next++;
    return new Promise((resolve, reject) => {
      this.#pending.set(id, { resolve, reject });
      this.write(JSON.stringify({ id, method, params, ...(sessionId && { sessionId }) }));
    });
  }
  #got(m) {
    if (m.id === undefined) { this.onEvent(m); return; }
    const p = this.#pending.get(m.id);
    this.#pending.delete(m.id);
    if (m.error) p?.reject(new Error(m.error.message)); else p?.resolve(m.result || {});
  }
}

let app = null; // the page of the menus, which can tell the app what to do
async function call(op, args = {}) {
  const expression = `thbApp.call(${JSON.stringify(op)}, ${JSON.stringify(JSON.stringify(args))})`;
  const { result } = await app.send('Runtime.evaluate', { expression, returnByValue: true });
  const answer = JSON.parse(result.value);
  if (answer.off) throw new Error('turn on "USB로 연결한 컴퓨터에서 조종" in the settings of the phone');
  return answer;
}

// ---------- the browser that the bridge sees ----------

const tabs = new Map(); // tab id -> { id, targetId, session, page, url, title, group }
const children = new Map(); // CDP session of an iframe -> the page it is reached by
const groups = new Map(); // our id -> { id: the one on the phone, name, color }
let nextGroup = 1;
let tell = null; // the bridge

async function attach(info, targetId) {
  const page = await Page.open(targetId);
  const tab = { ...info, targetId, page, session: `tab-${info.id}` };
  tabs.set(info.id, tab);
  page.onEvent = (m) => {
    if (m.method === 'Target.attachedToTarget') children.set(m.params.sessionId, page);
    tell?.({ ...m, sessionId: m.sessionId || tab.session });
  };
  page.onClose = () => {
    if (!tabs.delete(info.id)) return;
    tell?.({ method: 'Target.detachedFromTarget', params: { sessionId: tab.session, targetId } });
  };
  announce(tab);
  return tab;
}

const infoOf = (t) => ({ targetId: t.targetId, type: 'page', title: t.title, url: t.url, attached: true, tabId: t.id, openerId: tabs.get(t.opener)?.targetId });
const announce = (t) => tell?.({ method: 'Target.attachedToTarget', params: { sessionId: t.session, targetInfo: infoOf(t), waitingForDebugger: false } });

/** The target that is not a tab we know, and shows |url|. */
async function targetAt(url) {
  for (let i = 0; i < 50; i++) {
    const known = new Set([...tabs.values()].map((t) => t.targetId));
    const found = (await getJson('/json')).find((t) => t.type === 'page' && t.url === url && !known.has(t.id));
    if (found) return found.id;
    await sleep(100);
  }
  throw new Error('the new tab did not appear');
}

async function createTab(url, groupId) {
  const mark = `about:blank#${crypto.randomUUID()}`;
  const group = groups.get(groupId) || { name: '에이전트', color: 'blue', id: 0 };
  const made = await call('agentTab', { url: mark, group: group.id, name: group.name, color: group.color });
  group.id = made.group;
  const tab = await attach({ id: made.id, url: 'about:blank', title: '', opener: 0 }, await targetAt(mark));
  await tab.page.send('Page.navigate', { url: url || 'about:blank' });
  return tab;
}

/** Popups come, and tabs change their address, without anybody telling us. */
let looking = false;
async function look() {
  if (looking || !tell) return;
  looking = true;
  try {
    for (const now of (await call('agentTabs')).tabs) {
      const tab = tabs.get(now.id);
      if (!tab) { if (now.opener && tabs.has(now.opener)) await attach(now, await targetAt(now.url)); continue; }
      if (tab.url === now.url && tab.title === now.title) continue;
      Object.assign(tab, { url: now.url, title: now.title });
      tell?.({ method: 'Target.targetInfoChanged', params: { targetInfo: infoOf(tab) } });
    }
  } catch { /* the next time */ } finally { looking = false; }
}

async function browserCommand(method, params) {
  switch (method) {
    case 'Target.setAutoAttach': tabs.forEach(announce); return {};
    case 'Browser.getVersion': return { product: (await getJson('/json/version')).Browser + ' Android' };
    case 'Target.createTarget': return { targetId: (await createTab(params.url, params.groupId)).targetId };
    case 'Target.closeTarget': {
      const tab = [...tabs.values()].find((t) => t.targetId === params.targetId);
      if (tab) await call('agentClose', { id: tab.id });
      return { success: !!tab };
    }
    case 'Browser.getWindowForTarget': {
      const { result } = await app.send('Runtime.evaluate', { expression: '[innerWidth, innerHeight]', returnByValue: true });
      return { windowId: 1, bounds: { left: 0, top: 0, width: result.value[0], height: result.value[1], windowState: 'normal' } };
    }
    case 'ThuthiBrowser.setAgentSession': case 'ThuthiBrowser.removeAgentSession': return {};
    default: throw new Error(`'${method}' wasn't found`);
  }
}

async function command({ method, params, sessionId }) {
  if (!sessionId) return browserCommand(method, params || {});
  const child = children.get(sessionId);
  if (child) return child.send(method, params, sessionId);
  const tab = [...tabs.values()].find((t) => t.session === sessionId);
  if (!tab) throw new Error('Session with given id not found.');
  if (method === 'Emulation.setDeviceMetricsOverride') {
    // WebView repeats the picture beyond its own size, in screenshots and recordings.
    const { bounds } = await browserCommand('Browser.getWindowForTarget');
    if (params.width > bounds.width || params.height > bounds.height) {
      throw new Error(`the screen of the phone is ${bounds.width}x${bounds.height}; a page cannot be larger`);
    }
  }
  return tab.page.send(method, params);
}

const cdpServer = http.createServer((req, res) => res.writeHead(404).end());
cdpServer.on('upgrade', (req, socket, head) => {
  const accept = crypto.createHash('sha1').update(`${req.headers['sec-websocket-key']}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`).digest('base64');
  socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
  const send = frames(socket, head, false, async (m) => {
    let answer;
    try { answer = { result: await command(m) }; } catch (e) { answer = { error: { code: -32000, message: e.message } }; }
    if (!socket.destroyed) send(JSON.stringify({ id: m.id, ...answer, ...(m.sessionId && { sessionId: m.sessionId }) }));
  });
  tell = (m) => { if (!socket.destroyed) send(JSON.stringify(m)); };
  socket.on('close', () => { tell = null; }).on('error', () => {});
});

const controlServer = http.createServer(async (req, res) => {
  let body = '';
  for await (const chunk of req) body += chunk;
  const p = body ? JSON.parse(body) : {};
  let answer = { ok: true };
  try {
    if (req.url === '/groups' && req.method === 'POST') {
      groups.set(nextGroup, { id: 0, name: p.title, color: p.color });
      answer.id = nextGroup++;
    } else if (req.url === '/groups/update') {
      const group = groups.get(p.id);
      if (group && p.title) {
        group.name = p.title;
        if (group.id) await call('groupUpdate', { id: group.id, name: p.title, color: group.color });
      }
    } else if (req.url === '/groups/close') groups.delete(p.id);
    else if (req.url === '/tabs' && req.method === 'GET') {
      answer.tabs = (await call('agentTabs')).tabs.map((t) => ({ ...t, targetId: tabs.get(t.id)?.targetId, active: t.active, inFront: t.active, groupId: t.group }));
    } else if (req.url === '/tabs/activate') await call('select', { id: p.id });
    else if (req.url === '/tabs/group') await call('group', { id: p.id, group: 0 });
    else answer = { ok: false, error: 'not found' };
  } catch (e) { answer = { ok: false, error: e.message }; }
  res.setHeader('Content-Type', 'application/json');
  res.end(JSON.stringify(answer));
});

// ---------- start and end ----------

const pid = adb('shell', 'pidof', PACKAGE).split(/\s+/)[0];
if (!pid) fail(`no phone, or thuthi-browser is not open on it (adb devices: ${adb('devices').split('\n').slice(1).join(', ') || 'none'})`);
for (const socket of [CDP, CONTROL, PHONE]) fs.rmSync(socket, { force: true });
adb('forward', `localfilesystem:${PHONE}`, `localabstract:webview_devtools_remote_${pid}`);
const processes = [];
let ending = false;
async function end(code = 0) {
  if (ending) return;
  ending = true;
  for (const child of processes) child.kill('SIGTERM');
  // The agents are gone, so their tabs go too.
  const closed = Promise.all([...tabs.keys()].map((id) => call('agentClose', { id }))).catch(() => {});
  if (app) await Promise.race([closed, sleep(1500)]);
  adb('forward', '--remove', `localfilesystem:${PHONE}`);
  for (const socket of [CDP, CONTROL, PHONE]) fs.rmSync(socket, { force: true });
  process.exit(code);
}
for (const signal of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(signal, () => end());

try {
  const menus = (await getJson('/json')).find((t) => t.url === 'https://thuthi-browser.invalid/panel.html');
  app = await Page.open(menus.id);
  app.onClose = () => { if (ending) return; app = null; console.error('the browser on the phone was closed'); end(1); };
  // Left by one that was killed.
  for (const { id } of (await call('agentTabs')).tabs) await call('agentClose', { id });
} catch (e) {
  app = null;
  console.error(`error: ${e.message.includes('turn on') ? e.message : 'cannot reach the browser: turn on "USB로 연결한 컴퓨터에서 조종" in its settings'}`);
  await end(1);
}
const old = process.umask(0o077);
await Promise.all([[cdpServer, CDP], [controlServer, CONTROL]].map(([server, path]) => new Promise((r) => server.listen(path, r))));
process.umask(old);
setInterval(look, 400);

const env = { ...process.env, CB_CDP_SOCKET: CDP, CB_CONTROL_SOCKET: CONTROL, XDG_STATE_HOME: join(DIR, 'state'),
  // The daemon of the plugin, if there is one, is for the browsers of this computer.
  PB_RELAY_URL: 'ws://127.0.0.1:1/ext', PC_CTRL_PORT: '1' };
const bridge = spawn(process.execPath, [join(HERE, '../agent/bridge.mjs')], { env, stdio: ['pipe', 'pipe', 'inherit'] });
processes.push(bridge);
bridge.on('exit', () => end(1));
await new Promise((resolve) => bridge.stdout.on('data', (d) => { if (String(d).includes('"ready"')) resolve(); }));

const args = process.argv.slice(2);
if (args.length) {
  const run = spawn(process.execPath, [join(HERE, '../agent/parallel-browser.mjs'), ...args], { env, stdio: 'inherit' });
  processes.push(run);
  run.on('exit', (code) => end(code ?? 1));
} else {
  console.log(`The phone is ready for agents. In another terminal:\n\n  export CB_CDP_SOCKET=${CDP} CB_CONTROL_SOCKET=${CONTROL}\n  node ${join(HERE, '../agent/parallel-browser.mjs')} nodejs -e "const s = await session('phone'); await s.goto('https://example.com'); out(await s.title())"\n\nCtrl+C ends it.`);
}
