// Lets agents drive this browser through parallel-browser. The browser carries
// this folder and runs this file itself, with Node and nothing but its built-ins.
//
//   parallel-browser.mjs  --(Unix socket / named pipe)-->  runtime/daemon.js
//     --(in this process)-->  this file  --(CDP and control sockets)-->  browser
//
// Where the parallel-browser plugin is installed as well, this file also plays
// the part of its browser extension, so that the plugin's own command and daemon
// reach this browser too.
//
// It ends on SIGTERM/SIGINT, or when the pipe on its stdin closes. "status
// {json}" lines on stdout say whether agents can reach the browser right now.
//
//   CB_CDP_SOCKET, CB_CONTROL_SOCKET   sockets of the browser
//   CB_AGENT_SOCKET    socket for the command (runtime/paths.js)
//   PB_BRIDGE_STATE    file that carries the sessions over a restart
//   PB_RELAY_URL       relay of the plugin's daemon (ws://127.0.0.1:9333/ext)
//   PC_CTRL_PORT       control port of that daemon (9336 with the default relay)
//
// Behaviour, messages and event names follow the extension (background.js,
// guard.js in thuthi-plugin). Differences that are on purpose:
//   - Sessions are tab groups in the user's own window ('group' placement),
//     in the panel the browser has for them (agents.html), never among the
//     user's tabs. There is no separate agent window.
//   - Popups are real windows of the page (window.opener works), so there is no
//     stand-in; the host opens them in the same panel.
import crypto from 'node:crypto';
import { EventEmitter } from 'node:events';
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import { dirname, join } from 'node:path';
import { startDaemon } from './runtime/daemon.js';
import { CDP_SOCKET, CONTROL_SOCKET, STATE_DIR, SUFFIX } from './runtime/paths.js';
import { LocalRelay } from './runtime/relay.js';

const RELAY_URL = new URL(process.env.PB_RELAY_URL || 'ws://127.0.0.1:9333/ext');
const DAEMON_PORT = Number(process.env.PC_CTRL_PORT) || (RELAY_URL.port === '9333' ? 9336 : 0);
const STATE_FILE = process.env.PB_BRIDGE_STATE || join(STATE_DIR, `pb-bridge${SUFFIX}.json`);
const COLORS = ['blue', 'red', 'green', 'purple', 'orange', 'cyan', 'pink', 'yellow'];
const DEFAULT_TAB_BUDGET = 3;
// A popup opened by a click is part of the flow that opened it (a sign-in), so
// it may go this far over the budget.
const POPUP_EXTRA_TABS = 2;
// How long a click or key press lets a page open popups (Chromium's transient
// user activation).
const GESTURE_MS = 5000;
const STARTED_AT = Date.now();

const log = (...a) => console.log('[pb-bridge]', ...a);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const messageOf = (e) => String(e?.message || e);

let lastStatus = '';
/** state: waiting-browser | ready. holder: the other browser that the plugin's daemon is using. */
function reportState(state, holder) {
  const line = JSON.stringify(holder ? { state, holder } : { state });
  if (line === lastStatus) return;
  lastStatus = line;
  log('status', line);
}

// ---------- WebSocket client over TCP, Unix socket or named pipe ----------

/** Emits 'open', 'message' (string) and, exactly once, 'close'. */
class WebSocketClient extends EventEmitter {
  #socket;
  #chunks = [];
  #size = 0;
  #need = 1;
  #fragments = [];
  #done = false;
  isOpen = false;

  /** `to`: net.connect options. */
  constructor(to, path) {
    super();
    const key = crypto.randomBytes(16).toString('base64');
    this.accept = crypto.createHash('sha1').update(`${key}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`).digest('base64');
    this.#socket = net.connect(to);
    this.#socket.setNoDelay?.(true);
    this.#socket.setTimeout(10000, () => this.#socket.destroy()); // for the handshake only
    this.#socket.on('connect', () => this.#socket.write(
      `GET ${path} HTTP/1.1\r\nHost: ${to.host || 'localhost'}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n` +
      `Sec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
    this.#socket.on('data', (chunk) => this.#onData(chunk));
    this.#socket.on('error', () => { /* 'close' follows */ });
    this.#socket.on('close', () => this.#finish());
  }

  send(text) { this.#frame(1, Buffer.from(text)); }

  close() {
    if (this.isOpen) this.#frame(8, Buffer.from([0x03, 0xe8])); // 1000: normal closure
    this.#finish();
    this.#socket.end();
    setTimeout(() => this.#socket.destroy(), 1000).unref();
  }

  #finish() {
    if (this.#done) return;
    this.#done = true;
    this.isOpen = false;
    this.emit('close');
  }

  #frame(opcode, payload) {
    if (!this.isOpen) return;
    const n = payload.length;
    const head = Buffer.alloc(n < 126 ? 6 : n < 65536 ? 8 : 14);
    head[0] = 0x80 | opcode;
    if (n < 126) head[1] = 0x80 | n;
    else if (n < 65536) { head[1] = 0x80 | 126; head.writeUInt16BE(n, 2); }
    else { head[1] = 0x80 | 127; head.writeBigUInt64BE(BigInt(n), 2); }
    const mask = crypto.randomBytes(4);
    mask.copy(head, head.length - 4);
    for (let i = 0; i < n; i++) payload[i] ^= mask[i & 3];
    this.#socket.cork();
    this.#socket.write(head);
    this.#socket.write(payload);
    this.#socket.uncork();
  }

  #onData(chunk) {
    this.#chunks.push(chunk);
    this.#size += chunk.length;
    // Join only once a whole frame is there: a screenshot arrives in hundreds of chunks.
    if (this.#size < this.#need) return;
    let buf = Buffer.concat(this.#chunks, this.#size);
    if (!this.isOpen) {
      const end = buf.indexOf('\r\n\r\n');
      if (end < 0) { this.#keep(buf, buf.length + 1); return; }
      const head = buf.toString('latin1', 0, end);
      if (!/^HTTP\/1\.1 101 /.test(head) || !head.includes(this.accept)) { this.#socket.destroy(); return; }
      buf = buf.subarray(end + 4);
      this.#socket.setTimeout(0);
      this.isOpen = true;
      this.emit('open');
    }
    while (this.isOpen) {
      if (buf.length < 2) return this.#keep(buf, 2);
      let n = buf[1] & 0x7f, at = 2;
      if (n === 126) { at = 4; if (buf.length < at) return this.#keep(buf, at); n = buf.readUInt16BE(2); }
      else if (n === 127) { at = 10; if (buf.length < at) return this.#keep(buf, at); n = Number(buf.readBigUInt64BE(2)); }
      if (buf.length < at + n) return this.#keep(buf, at + n);
      const final = buf[0] & 0x80, opcode = buf[0] & 0x0f, payload = buf.subarray(at, at + n);
      buf = buf.subarray(at + n);
      if (opcode === 8) { this.close(); return; }
      if (opcode === 9) this.#frame(10, Buffer.from(payload));
      if (opcode > 2) continue;
      if (final && !this.#fragments.length) { this.emit('message', payload.toString()); continue; }
      this.#fragments.push(payload);
      if (final) this.emit('message', Buffer.concat(this.#fragments.splice(0)).toString());
    }
  }

  #keep(rest, need) {
    this.#chunks = rest.length ? [rest] : [];
    this.#size = rest.length;
    this.#need = need;
  }
}

// ---------- browser: control API and CDP ----------

function control(method, path, body) {
  return new Promise((resolve, reject) => {
    const payload = body === undefined ? '' : JSON.stringify(body);
    const headers = { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(payload) };
    const req = http.request({ socketPath: CONTROL_SOCKET, path, method, headers, timeout: 10000 }, (res) => {
      let data = '';
      res.setEncoding('utf8');
      res.on('data', (chunk) => { data += chunk; });
      res.on('error', reject);
      res.on('end', () => {
        try {
          const json = JSON.parse(data);
          if (json.ok === false) reject(new Error(json.error || 'control error'));
          else resolve(json);
        } catch (e) { reject(e); }
      });
    });
    req.on('timeout', () => req.destroy(new Error(`browser control timed out: ${path}`)));
    req.on('error', reject);
    req.end(payload);
  });
}

let cdp = null;
let nextCdpId = 1;
const cdpPending = new Map(); // id -> { resolve, reject }

function cdpSend(method, params = {}, sessionId) {
  return new Promise((resolve, reject) => {
    if (!cdp?.isOpen) { reject(new Error('browser CDP socket is not connected')); return; }
    const id = nextCdpId++;
    cdpPending.set(id, { resolve, reject });
    cdp.send(JSON.stringify({ id, method, params, sessionId }));
  });
}

// Every page target of the browser, the user's too (known by address only: no
// CDP command is ever sent to a tab outside a session).
const tabs = new Map();         // tabId -> { tabId, targetId, cdpSession, url, title, openerId, gestureAt, windowOpens }
const frames = new Map();       // targetId -> { targetId, cdpSession, tabId, url, enabled }: cross-origin iframes
const cdpSessions = new Map();  // CDP session id -> its tab or frame
const tabOfTarget = (targetId) => { for (const t of tabs.values()) if (t.targetId === targetId) return t; return null; };

const AUTO_ATTACH = { autoAttach: true, waitForDebuggerOnStart: false, flatten: true };

function connectCdp() {
  const ws = new WebSocketClient({ path: CDP_SOCKET }, '/devtools/browser');
  cdp = ws;
  ws.on('open', async () => {
    try {
      await cdpSend('Target.setAutoAttach', AUTO_ATTACH); // every tab is attached before this answers
      const { product } = await cdpSend('Browser.getVersion');
      browserName = `${product} thuthi-browser`;
      await restoreSessions();
      if (!ws.isOpen || !sessions) return; // the browser went away meanwhile
      browserReady = true;
      local.browserReady(hello());
      reportState('ready');
      connectRelay();
    } catch (e) {
      log('browser setup failed:', messageOf(e));
      ws.close();
    }
  });
  ws.on('message', (raw) => {
    const msg = JSON.parse(raw);
    if (msg.id === undefined) { onCdpEvent(msg); return; }
    const p = cdpPending.get(msg.id);
    cdpPending.delete(msg.id);
    if (msg.error) p?.reject(new Error(msg.error.message || 'CDP error'));
    else p?.resolve(msg.result || {});
  });
  ws.on('close', () => {
    browserReady = false;
    sessions = null; // read back and checked against the browser that comes next
    tabs.clear(); frames.clear(); cdpSessions.clear();
    for (const p of cdpPending.values()) p.reject(new Error('browser disconnected'));
    cdpPending.clear();
    // Agents must see the browser as gone, as they do when the extension's browser quits.
    local.browserGone();
    relay?.close();
    if (ending) return;
    reportState('waiting-browser');
    setTimeout(connectCdp, 500);
  });
}

function onCdpEvent({ method, params = {}, sessionId }) {
  const from = sessionId && cdpSessions.get(sessionId);
  if (method === 'Target.attachedToTarget') {
    const info = params.targetInfo;
    if (!sessionId) return onTabAttached(info, params.sessionId);
    if (from && info.type === 'iframe') onFrameAttached(info, params.sessionId, from.tabId);
    return;
  }
  if (method === 'Target.detachedFromTarget') {
    const gone = cdpSessions.get(params.sessionId);
    cdpSessions.delete(params.sessionId);
    if (gone && tabs.get(gone.tabId) === gone) onTabClosed(gone);
    else if (gone) onFrameDetached(gone);
    return;
  }
  if (method === 'Target.targetInfoChanged') {
    const t = tabOfTarget(params.targetInfo.targetId) || frames.get(params.targetInfo.targetId);
    if (!t) return;
    const moved = t.url !== params.targetInfo.url;
    Object.assign(t, { url: params.targetInfo.url, title: params.targetInfo.title });
    const s = moved && tabs.get(t.tabId) === t && sessionByTab(t.tabId);
    if (s) { s.urls[t.tabId] = t.url; saveState(); }
    return;
  }
  if (method === 'ThuthiBrowser.controlRequested') {
    const s = sessions?.get(params.id);
    if (s) setControl(s, params.user);
    return;
  }
  if (!from || method.startsWith('Target.')) return;
  const s = sessionByTab(from.tabId);
  if (!s) return;
  if (frames.get(from.targetId) === from) {
    if (from.enabled) emit('cdp.event', { sessionId: s.id, targetId: from.targetId, method, params });
    return;
  }
  if (method === 'Page.windowOpen') from.windowOpens.push({ url: params.url, gesture: !!params.userGesture });
  emit('cdp.event', { sessionId: s.id, tabId: from.tabId, method, params });
}

// ---------- guard rails (the extension's guard.js) ----------

// An agent session may do anything to its own tab, but nothing that touches the
// browser process, other targets or shared storage.
const DENY_METHODS = [
  /^Browser\./, /^Target\./, /^Page\.(crash|close|bringToFront)$/, /^Storage\.clear/, /^Network\.clearBrowser/,
  /^Security\./, /^SystemInfo\./, /^Tethering\./, /^Extensions\./,
];
// thb: is this browser's own UI, whose pages can change the user's settings.
const DENY_URL = /^(thb|chrome|edge|chrome-extension|extension|devtools|file|javascript|view-source|brave|opera|vivaldi|chrome-untrusted|chrome-search):/i;
// Refused while the user has the session. Reading the page stays allowed, which
// is also what lets a new CLI call come back to a session that was handed over.
const CHANGES_THE_PAGE = [
  /^Input\./,
  /^Page\.(navigate|reload|navigateToHistoryEntry|handleJavaScriptDialog|setDownloadBehavior)/,
  /^DOM\.(setFileInputFiles|focus|setAttributeValue|setOuterHTML|removeNode)/,
  /^Emulation\.set(Device|Geolocation|UserAgent|Timezone)/,
  /^Network\.(setCookie|deleteCookies|setExtraHTTPHeaders|emulateNetworkConditions)/,
];

const FILE_DIALOGS = 'Page.setInterceptFileChooserDialog';

/** Ends a press from before the user took over. Refused, the page would keep dragging. */
const letsGo = (method, params) =>
  (method === 'Input.dispatchMouseEvent' && params?.type === 'mouseReleased') ||
  (method === 'Input.dispatchKeyEvent' && params?.type === 'keyUp');

function isUrlBlocked(url) {
  if (typeof url !== 'string') return false;
  const u = url.trim();
  if (/^about:/i.test(u)) return u.toLowerCase() !== 'about:blank';
  return DENY_URL.test(u);
}

/** Why the command may not pass, or null. */
function guard(method, params) {
  if (typeof method !== 'string') return 'method must be a string';
  if (method === 'Browser.getVersion') return null;
  if (DENY_METHODS.some((re) => re.test(method))) return `blocked by guard: ${method}`;
  if (method === 'Page.navigate' && isUrlBlocked(params?.url)) return `blocked by guard: navigation to ${params.url}`;
  if (method === 'Page.setDownloadBehavior' && params?.behavior === 'allow' && !params?.downloadPath) {
    return 'blocked by guard: downloads need an explicit downloadPath';
  }
  return null;
}

function startsGesture(method, params) {
  return (method === 'Input.dispatchMouseEvent' && params?.type === 'mousePressed') ||
    (method === 'Input.dispatchKeyEvent' && /^(keyDown|rawKeyDown)$/.test(params?.type)) ||
    (method === 'Input.dispatchTouchEvent' && params?.type === 'touchStart') ||
    params?.userGesture === true;
}

// ---------- sessions ----------

// null while there is no browser.
// id -> { id, key, name, color, groupId, tabIds: Set, targets: { tabId: targetId }, budget, status, paused, pausedBy, urls, pending,
//         outer: driven through the plugin's daemon }
// The id is shown to everyone; the key is the capability and is only ever told to the creator.
let sessions = null;
let lost = []; // sessions whose tabs did not survive a restart of the browser, told to the daemon in hello

function sessionByTab(tabId) {
  for (const s of sessions?.values() ?? []) if (s.tabIds.has(tabId)) return s;
  return null;
}

function sessionOf(id, key) {
  const s = sessions.get(id);
  if (!s) throw new Error(`unknown session ${id}`);
  if (!key || key !== s.key) {
    throw new Error(`not your session: ${id} belongs to another agent. An id alone grants nothing — you need the full handle printed when the session was created.`);
  }
  return s;
}

/** The session's tab as the browser knows it. Without a tabId, its first one. */
function tabOf(s, tabId = [...s.tabIds][0]) {
  const tab = s.tabIds.has(tabId) && tabs.get(tabId);
  if (!tab) throw new Error(`tab ${tabId} not owned by session ${s.id}`);
  return tab;
}

const serialize = (s) => ({
  id: s.id, name: s.name, color: s.color, placement: 'group', windowId: 1, groupId: s.groupId, tabIds: [...s.tabIds],
  budget: s.budget, status: s.status, paused: s.paused, pausedBy: s.pausedBy, urls: s.urls,
});

// The file holds the session keys, so only this user may read it.
function saveState() {
  if (!sessions) return;
  const state = [...sessions.values()].map((s) => ({ ...serialize(s), key: s.key, targets: s.targets, statusBefore: s.statusBefore, outer: s.outer }));
  try {
    fs.mkdirSync(dirname(STATE_FILE), { recursive: true, mode: 0o700 });
    fs.writeFileSync(`${STATE_FILE}.tmp`, JSON.stringify({ sessions: state }), { mode: 0o600 });
    fs.renameSync(`${STATE_FILE}.tmp`, STATE_FILE);
  } catch (e) { log('cannot save sessions:', messageOf(e)); }
}

/**
 * Read the sessions back and bring them in line with the browser. After a
 * restart of the bridge their tabs are still there; after a restart of the
 * browser none is (target ids are never reused), and they are reported as lost.
 */
async function restoreSessions() {
  const found = new Map();
  try {
    for (const s of JSON.parse(fs.readFileSync(STATE_FILE, 'utf8')).sessions) {
      found.set(s.id, { ...s, tabIds: new Set(s.tabIds), pending: 0 });
    }
  } catch { /* first run */ }
  sessions = found;
  for (const s of [...found.values()]) {
    for (const tabId of [...s.tabIds]) {
      if (tabs.get(tabId)?.targetId !== s.targets[tabId]) forgetTab(s, tabId);
    }
    if (!s.tabIds.size) {
      found.delete(s.id);
      lost.push({ id: s.id, name: s.name, color: s.color, urls: s.urls, status: s.status });
      // The daemon also has to let go of a recording it was making of it.
      emit('session.closed', { sessionId: s.id, reason: 'browser_restarted' });
      continue;
    }
    for (const tabId of s.tabIds) {
      await attach(s, tabs.get(tabId)).catch((e) => emit('reconcile.attachFailed', { sessionId: s.id, tabId, error: messageOf(e) }));
    }
    showSession(s);
  }
  if (sessions === found) saveState();
}

/** Replaces what must not take the user's focus: a page's print dialog. */
const PAGE_SETUP = `(() => {
  const impl = () => {};
  try { Object.defineProperty(window, 'print', { value: new Proxy(function () {}, {
    apply: impl, get: (t, k, r) => (k === 'name' ? 'print' : Reflect.get(t, k, r)),
  }), writable: true, configurable: true }); } catch (e) {}
})();`;

async function attach(s, tab) {
  await cdpSend('Page.enable', {}, tab.cdpSession); // Page.windowOpen says who opened a popup
  await cdpSend('Page.addScriptToEvaluateOnNewDocument', { source: PAGE_SETUP, runImmediately: true }, tab.cdpSession);
  await cdpSend('Target.setAutoAttach', AUTO_ATTACH, tab.cdpSession); // cross-origin iframes
  emit('debugger.attached', { sessionId: s.id, tabId: tab.tabId });
}

async function adoptTab(s, tab, openedBy) {
  s.tabIds.add(tab.tabId);
  s.targets[tab.tabId] = tab.targetId;
  s.urls[tab.tabId] = tab.url;
  saveState();
  showSession(s);
  await attach(s, tab);
  emit('tab.adopted', { sessionId: s.id, tabId: tab.tabId, openedBy });
}

function forgetTab(s, tabId) {
  s.tabIds.delete(tabId);
  delete s.targets[tabId];
  delete s.urls[tabId];
}

async function createTab(s, url) {
  if (isUrlBlocked(url)) throw new Error(`blocked by guard: ${url}`);
  if (s.tabIds.size + s.pending >= s.budget) throw new Error(`tab budget (${s.budget}) reached for session ${s.id}`);
  s.pending++; // reserved before the first await
  try {
    const { targetId } = await cdpSend('Target.createTarget', { url: url || 'about:blank', background: true, groupId: s.groupId });
    const tab = tabOfTarget(targetId); // attached before createTarget answers
    if (!tab) throw new Error('the new tab was closed right away');
    await adoptTab(s, tab, 'runtime');
    return { tabId: tab.tabId };
  } finally { s.pending--; }
}

async function createSession({ name, color, budget }, outer) {
  const id = `pb-${crypto.randomBytes(4).toString('hex')}`;
  const s = {
    id, key: crypto.randomBytes(16).toString('hex'), name: name || `session-${id}`,
    color: color || COLORS[sessions.size % COLORS.length], groupId: 0, tabIds: new Set(), targets: {},
    budget: budget || DEFAULT_TAB_BUDGET, status: 'starting', paused: false, pausedBy: null, urls: {}, pending: 0,
    outer,
  };
  s.groupId = (await control('POST', '/groups', { title: groupTitle(s), color: s.color, agent: true })).id;
  sessions.set(id, s);
  try {
    const { tabId } = await createTab(s);
    return { sessionId: id, key: s.key, placement: 'group', windowId: 1, groupId: s.groupId, tabId, color: s.color };
  } catch (e) {
    await closeSession(s, 'create_failed');
    await control('POST', '/groups/close', { id: s.groupId }).catch(() => {});
    throw e;
  }
}

async function closeSession(s, reason) {
  sessions?.delete(s.id); // first, so that closing its tabs is not reported tab by tab
  hideSession(s.id);
  saveState();
  for (const targetId of Object.values(s.targets)) await cdpSend('Target.closeTarget', { targetId }).catch(() => {});
  emit('session.closed', { sessionId: s.id, reason });
  return {};
}

const groupTitle = (s) => `${s.paused ? '⏸' : '●'} ${s.name} · ${s.status}`;

/** Tells the browser about the session, for the take-over button in its toolbar. */
function showSession(s) {
  const state = !s.paused ? 'working' : s.pausedBy === 'agent' ? 'handed' : 'taken';
  cdpSend('ThuthiBrowser.setAgentSession', {
    id: s.id, name: s.name, color: s.color, status: s.status, state, tabIds: [...s.tabIds],
  }).catch(() => { /* the browser is gone, and the button with it */ });
}

function hideSession(id) {
  cdpSend('ThuthiBrowser.removeAgentSession', { id }).catch(() => {});
}

/** The user pressed the button: they take the session, or give it back. */
async function setControl(s, user) {
  if (user === s.paused) return;
  s.pausedBy = user ? 'user' : null;
  await setSessionStatus(s, undefined, user);
  emit(user ? 'session.takeover' : 'session.resumed', { sessionId: s.id, via: 'toolbar_button' });
}

async function setSessionStatus(s, text, paused) {
  if (typeof text === 'string') s.status = text;
  if (typeof paused === 'boolean' && paused !== s.paused) {
    s.paused = paused;
    if (!paused && s.statusBefore) { s.status = s.statusBefore; s.statusBefore = null; }
    // The user has to get the file dialogs an agent answers by itself.
    for (const tabId of s.tabIds) {
      const tab = tabs.get(tabId);
      if (tab?.takesFiles) cdpSend(FILE_DIALOGS, { enabled: !paused }, tab.cdpSession).catch(() => {});
    }
  }
  saveState();
  showSession(s);
  await control('POST', '/groups/update', { id: s.groupId, title: groupTitle(s) }).catch(() => { /* the user ungrouped it */ });
  return {};
}

// ---------- tabs and frames coming and going ----------

function onTabAttached(info, cdpSession) {
  const tab = {
    tabId: info.tabId, targetId: info.targetId, cdpSession, url: info.url, title: info.title,
    openerId: info.openerId, gestureAt: 0, windowOpens: [],
  };
  tabs.set(tab.tabId, tab);
  cdpSessions.set(cdpSession, tab);
  const opener = tab.openerId && tabOfTarget(tab.openerId);
  const s = opener && sessionByTab(opener.tabId);
  if (s) onPopup(s, opener, tab).catch((e) => log('popup:', messageOf(e)));
}

/** A tab opened by a page of a session: the agent's joins the session, the user's is left to the user. */
async function onPopup(s, opener, tab) {
  // Page.windowOpen may come a moment after the tab.
  for (let i = 0; i < 6 && !opener.windowOpens.length; i++) await sleep(50);
  const { gesture = false, url = tab.url } = opener.windowOpens.shift() || {};
  const about = { sessionId: s.id, tabId: tab.tabId, openerTabId: opener.tabId, url };
  if (s.paused || (gesture && Date.now() - opener.gestureAt > GESTURE_MS)) {
    emit('tab.userOpened', about);
    await control('POST', '/tabs/group', { id: tab.tabId, groupId: 0 });
    // The user clicked in the page they are looking at, so the popup comes to the front.
    const from = (await control('GET', '/tabs')).tabs.find((t) => t.id === opener.tabId);
    if (from?.inFront) await control('POST', '/tabs/activate', { id: tab.tabId });
    return;
  }
  const over = s.tabIds.size + s.pending >= s.budget + (gesture ? POPUP_EXTRA_TABS : 0);
  if (over || isUrlBlocked(url)) {
    await cdpSend('Target.closeTarget', { targetId: tab.targetId }).catch(() => {});
    emit('tab.rejected', { ...about, reason: over ? `tab budget (${s.budget}) reached` : `blocked by guard: ${url}` });
    return;
  }
  await adoptTab(s, tab, 'agent-popup');
  emit('tab.agentPopup', about);
}

function onTabClosed(tab) {
  tabs.delete(tab.tabId);
  const s = sessionByTab(tab.tabId);
  if (!s) return;
  forgetTab(s, tab.tabId);
  emit('tab.closed', { sessionId: s.id, tabId: tab.tabId });
  if (!s.tabIds.size && !s.pending) {
    sessions?.delete(s.id);
    hideSession(s.id);
    emit('session.closed', { sessionId: s.id, reason: 'all_tabs_closed' });
  }
  saveState();
}

function onFrameAttached(info, cdpSession, tabId) {
  const frame = { targetId: info.targetId, cdpSession, tabId, url: info.url, enabled: false };
  frames.set(frame.targetId, frame);
  cdpSessions.set(cdpSession, frame);
  cdpSend('Target.setAutoAttach', AUTO_ATTACH, cdpSession).catch(() => {}); // iframes inside it
}

function onFrameDetached(frame) {
  // A frame that moved to another process is attached anew before the old one goes.
  if (frames.get(frame.targetId) === frame) frames.delete(frame.targetId);
  const s = frame.enabled && sessionByTab(frame.tabId);
  if (s) emit('frame.detached', { sessionId: s.id, targetId: frame.targetId, reason: 'target_closed' });
}

/** The cross-origin iframes in the session's tabs, ready to be driven by targetId. */
async function discoverFrames(s) {
  const found = [];
  for (const f of [...frames.values()]) {
    if (!s.tabIds.has(f.tabId)) continue;
    if (!f.enabled) {
      f.enabled = true;
      try {
        for (const domain of ['Page', 'Runtime', 'DOM']) await cdpSend(`${domain}.enable`, {}, f.cdpSession);
        // Without it the frame never counts as focused and typing goes nowhere.
        await cdpSend('Emulation.setFocusEmulationEnabled', { enabled: true }, f.cdpSession).catch(() => {});
        emit('frame.attached', { sessionId: s.id, targetId: f.targetId, frameId: f.targetId, url: f.url });
      } catch (e) {
        f.enabled = false;
        emit('frame.attachFailed', { sessionId: s.id, targetId: f.targetId, url: f.url, error: messageOf(e) });
        continue;
      }
    }
    found.push({ targetId: f.targetId, frameId: f.targetId, url: f.url }); // a frame's target id is its frame id
  }
  return { frames: found };
}

// ---------- requests from the daemon ----------

async function sessionCdp(s, { tabId, targetId, method, params }) {
  let to;
  if (targetId) {
    to = frames.get(targetId);
    if (!to?.enabled || !s.tabIds.has(to.tabId)) throw new Error(`frame target ${targetId} not owned by session ${s.id}`);
  } else {
    to = tabOf(s, tabId);
  }
  if (method === FILE_DIALOGS && !targetId) {
    to.takesFiles = params?.enabled === true;
    if (s.paused) return {}; // once the session is back
  }
  if (s.paused && !letsGo(method, params) && CHANGES_THE_PAGE.some((re) => re.test(method))) {
    emit('session.blocked', { sessionId: s.id, method });
    throw new Error(`session paused: the user has control of "${s.name}". Stop acting and report; call resume() once they say they are done.`);
  }
  const problem = guard(method, params);
  if (problem) { emit('guard.blocked', { sessionId: s.id, method, reason: problem }); throw new Error(problem); }
  if (startsGesture(method, params)) tabs.get(to.tabId).gestureAt = Date.now();
  const t0 = Date.now();
  try {
    return await cdpSend(method, params, to.cdpSession);
  } catch (e) {
    emit('debug.cdp', { phase: 'error', sessionId: s.id, method, label: targetId ? `frame ${targetId.slice(0, 8)}` : `tab ${to.tabId}`, ms: Date.now() - t0, error: messageOf(e) });
    throw e;
  }
}

async function windowInfo() {
  const { windowId, bounds } = await cdpSend('Browser.getWindowForTarget');
  const { windowState, ...rect } = bounds;
  return { windowId, state: windowState, focused: null, ...rect };
}

async function dispatch(method, p, outer = false) {
  if (!sessions) throw new Error('browser disconnected');
  const s = p.sessionId === undefined ? null : sessionOf(p.sessionId, p.key);
  if (s && outer && !s.outer) { s.outer = true; saveState(); }
  if (!s) {
    switch (method) {
      case 'session.create': return createSession(p, outer);
      case 'agentWindow.get': return windowInfo();
      case 'browser.tabCount': return { total: tabs.size, foreign: [...tabs.keys()].filter((id) => !sessionByTab(id)).length };
      case 'ext.update': return { reloading: false, reason: 'thuthi-browser has a built-in bridge instead of the extension; nothing to do' };
      case 'debug.list': throw new Error('session listing is not available: every agent sees only the sessions it created');
      case 'debug.forceClose': throw new Error('closing another session is not possible: use the browser, or just close the tabs');
      case 'agentWindow.setBounds':
      case 'agentWindow.setState': throw new Error('there is no separate agent window: sessions live in the user\'s own window');
      default: throw new Error(`unknown method ${method}`);
    }
  }
  switch (method) {
    case 'session.attach': return serialize(s);
    case 'session.close': return closeSession(s, 'closed_by_runtime');
    case 'session.status': return setSessionStatus(s, p.text, p.paused);
    case 'session.resume': s.pausedBy = null; return setSessionStatus(s, undefined, false);
    case 'session.handOff':
      s.pausedBy = 'agent';
      s.statusBefore ??= s.status;
      await setSessionStatus(s, String(p.message || '사용자 확인 필요').slice(0, 80), true);
      emit('session.handedOff', { sessionId: s.id, message: p.message || '' });
      return {};
    case 'session.tabs': {
      const live = new Map((await control('GET', '/tabs')).tabs.map((t) => [t.id, t]));
      return { tabs: [...s.tabIds].filter((id) => live.has(id)).map((tabId) => {
        const t = live.get(tabId);
        return { tabId, url: t.url, title: t.title, active: t.active, status: t.loading ? 'loading' : 'complete' };
      }) };
    }
    case 'tab.create':
      if (s.paused) throw new Error(`session paused: the user has control of "${s.name}".`);
      return createTab(s, p.url);
    case 'tab.close': await cdpSend('Target.closeTarget', { targetId: tabOf(s, p.tabId ?? null).targetId }); return {};
    case 'cdp': return sessionCdp(s, p);
    case 'frames.discover': return discoverFrames(s);
    case 'group.collapse': await control('POST', '/groups/update', { id: s.groupId, collapsed: !!p.collapsed }); return {};
    case 'window.get': return windowInfo();
    case 'window.setBounds':
    case 'window.setState': throw new Error('group-placed sessions do not own a window');
    default: throw new Error(`unknown method ${method}`);
  }
}

// ---------- the two daemons: ours, and the plugin's where there is one ----------

const local = new LocalRelay(dispatch);
let relay = null; // to the plugin's daemon
let relayTimer = null;
let browserReady = false;
let browserName = 'thuthi-browser';
let ending = false;
const heldEvents = []; // from before the relay is there; page traffic is not worth holding

function emit(event, params) {
  local.deliver(event, params);
  const traffic = event === 'cdp.event' || event === 'debug.cdp';
  if (traffic && !sessions?.get(params.sessionId)?.outer) return;
  const msg = { type: 'event', event, params };
  if (relay?.isOpen) relay.send(JSON.stringify(msg));
  else if (!traffic && heldEvents.length < 50) heldEvents.push(msg);
}

const hello = () => ({
  userAgent: browserName, agentWindowId: null, workerStartedAt: STARTED_AT,
  sessionCount: sessions.size, lost: [...lost], codeHash: null,
});

/**
 * The browser the plugin's daemon is connected to now, or null. Its relay takes one
 * browser: whoever connects throws the other out, and the extension comes back
 * every second, so two of them would only keep breaking each other's work.
 */
function relayHolder() {
  return new Promise((resolve) => {
    if (!DAEMON_PORT) { resolve(null); return; }
    const socket = net.connect({ host: RELAY_URL.hostname, port: DAEMON_PORT });
    const done = (holder) => { socket.destroy(); resolve(holder); };
    let data = '';
    socket.setTimeout(3000, () => done(null));
    socket.on('error', () => done(null));
    socket.on('close', () => done(null));
    socket.on('connect', () => socket.write('{"id":1,"method":"daemon.status","params":{}}\n'));
    socket.on('data', (chunk) => {
      data += chunk;
      for (const line of data.split('\n').slice(0, -1)) {
        try {
          const msg = JSON.parse(line);
          if (msg.id === 1) done(msg.result?.connected ? msg.result.userAgent || 'another browser' : null);
        } catch { /* not ours */ }
      }
    });
  });
}

function retryRelay(ms) {
  if (ending || relayTimer) return;
  relayTimer = setTimeout(() => { relayTimer = null; connectRelay(); }, ms);
}

async function connectRelay() {
  if (!browserReady || relay || relayTimer) return;
  relayTimer = true; // while asking
  const holder = await relayHolder();
  relayTimer = null;
  if (!browserReady || ending) return;
  reportState('ready', holder);
  if (holder) { retryRelay(3000); return; }

  const ws = new WebSocketClient({ host: RELAY_URL.hostname, port: Number(RELAY_URL.port) || 80 }, RELAY_URL.pathname);
  relay = ws;
  let openedAt = 0;
  ws.on('open', () => {
    openedAt = Date.now();
    ws.send(JSON.stringify({ type: 'hello', ...hello() }));
    lost = [];
    for (const e of heldEvents.splice(0)) ws.send(JSON.stringify(e));
  });
  ws.on('message', async (raw) => {
    const { id, method, params } = JSON.parse(raw);
    if (id === undefined) return;
    let reply;
    try { reply = { id, result: (await dispatch(method, params || {}, true)) ?? {} }; } catch (e) { reply = { id, error: messageOf(e) }; }
    if (ws.isOpen) ws.send(JSON.stringify(reply));
  });
  ws.on('close', () => {
    relay = null;
    if (!browserReady || ending) return;
    // Thrown out at once, with no daemon port to ask who did it: leave them the relay for a while.
    const thrownOut = !DAEMON_PORT && openedAt && Date.now() - openedAt < 5000;
    retryRelay(thrownOut ? 30000 : 2000);
  });
}

// ---------- start and end ----------

/** Sessions and their tabs stay: the next bridge picks them up from the state file. */
async function end() {
  if (ending) return;
  ending = true;
  // What is being recorded gets finished, as far as the browser waits for it.
  // It does nothing else meanwhile, so nothing more is asked of it.
  local.browserGone();
  await Promise.race([daemon?.close(), sleep(1200)]);
  relay?.close();
  cdp?.close();
  setTimeout(() => process.exit(0), 100);
}
for (const signal of ['SIGTERM', 'SIGINT', 'SIGHUP']) process.on(signal, end);
// A pipe means a parent holds the other end. A terminal or /dev/null says nothing about one.
if (process.stdin instanceof net.Socket && !process.stdin.isTTY) {
  process.stdin.on('end', end).on('close', end).on('error', end).resume();
}
process.stdout.on('error', () => {}); // the parent is gone; stdin says so too
process.on('unhandledRejection', (e) => log('unhandled rejection:', e?.stack || e));

reportState('waiting-browser');
let daemon = null;
// The one from before may still be on its way out.
while (!daemon && !ending) {
  try { daemon = await startDaemon({ relay: local, log }); } catch (e) {
    log('cannot take commands:', messageOf(e));
    await sleep(1000);
  }
}
if (!ending) connectCdp();
