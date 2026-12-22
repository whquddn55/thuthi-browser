// parallel-browser bridge: acts as the MV3 extension side of parallel-browser's
// relay, backed by this browser's CDP Unix socket. The existing parallel-browser
// CLI/daemon/skills talk to it unchanged; no extension is installed in the
// browser.
import { WebSocket } from 'ws';
import crypto from 'node:crypto';

const uid = typeof process.getuid === 'function' ? process.getuid() : 0;
const CDP_SOCKET =
  process.env.CB_CDP_SOCKET ||
  (process.platform === 'win32'
    ? '\\\\.\\pipe\\thuthi-browser-cdp'
    : `/tmp/thuthi-browser-cdp-${uid}`);
const RELAY_URL = process.env.PB_RELAY_URL || 'ws://127.0.0.1:9333/ext';
const CDP_WS_URL = `ws+unix://${CDP_SOCKET}:/devtools/browser`;
const COLORS = ['blue', 'red', 'yellow', 'green', 'pink', 'purple', 'cyan', 'orange', 'grey'];
const log = (...a) => console.log('[pb-bridge]', ...a);

let cdpWs = null;
let nextCdpId = 1;
const cdpPending = new Map();      // id -> {resolve,reject}
const targetSessions = new Map();  // targetId -> child sessionId
const sessionTargets = new Map();  // child sessionId -> targetId
const targetInfo = new Map();      // targetId -> {url,title}
const pbSessions = new Map();      // pb session id -> session
const tabToTarget = new Map();     // numeric parallel-browser tabId -> CDP targetId
const targetToTab = new Map();     // CDP targetId -> numeric tabId
let nextTabId = 1;

function registerTarget(targetId) {
  if (targetToTab.has(targetId)) return targetToTab.get(targetId);
  const tabId = nextTabId++;
  tabToTarget.set(tabId, targetId);
  targetToTab.set(targetId, tabId);
  return tabId;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function cdpSend(method, params = {}, sessionId) {
  return new Promise((resolve, reject) => {
    if (!cdpWs || cdpWs.readyState !== WebSocket.OPEN) {
      reject(new Error('browser CDP socket is not connected'));
      return;
    }
    const id = nextCdpId++;
    cdpPending.set(id, { resolve, reject });
    const msg = { id, method, params };
    if (sessionId) msg.sessionId = sessionId;
    cdpWs.send(JSON.stringify(msg));
  });
}

function cdpSendNoWait(method, params = {}, sessionId) {
  if (!cdpWs || cdpWs.readyState !== WebSocket.OPEN) throw new Error('cdp closed');
  const id = nextCdpId++;
  const msg = { id, method, params };
  if (sessionId) msg.sessionId = sessionId;
  cdpWs.send(JSON.stringify(msg));
}

function connectCdp() {
  cdpWs = new WebSocket(CDP_WS_URL, { perMessageDeflate: false });
  cdpWs.on('open', async () => {
    log('cdp connected');
    try {
      await cdpSend('Target.setAutoAttach',
                    { autoAttach: true, waitForDebuggerOnStart: true, flatten: true });
    } catch (e) {
      log('setAutoAttach failed:', e.message);
    }
  });
  cdpWs.on('message', (raw) => {
    let msg;
    try { msg = JSON.parse(raw.toString()); } catch { return; }
    if (msg.id !== undefined) {
      const p = cdpPending.get(msg.id);
      if (!p) return;
      cdpPending.delete(msg.id);
      if (msg.error) p.reject(new Error(msg.error.message || 'CDP error'));
      else p.resolve(msg.result || {});
      return;
    }
    handleCdpEvent(msg);
  });
  cdpWs.on('close', () => {
    log('cdp closed; retrying');
    for (const p of cdpPending.values()) p.reject(new Error('browser CDP socket closed'));
    cdpPending.clear();
    setTimeout(connectCdp, 500);
  });
  cdpWs.on('error', () => {});
}

function handleCdpEvent(msg) {
  if (msg.method === 'Target.attachedToTarget') {
    const ti = msg.params.targetInfo;
    const sid = msg.params.sessionId;
    if (ti?.targetId && sid) {
      targetSessions.set(ti.targetId, sid);
      sessionTargets.set(sid, ti.targetId);
      targetInfo.set(ti.targetId, { url: ti.url || '', title: ti.title || '' });
    }
    return;
  }
  if (msg.method === 'Target.detachedFromTarget') {
    const sid = msg.params.sessionId;
    const targetId = sessionTargets.get(sid);
    if (targetId) {
      sessionTargets.delete(sid);
      targetSessions.delete(targetId);
    }
    return;
  }
  if (msg.method === 'Target.targetInfoChanged') {
    const ti = msg.params.targetInfo;
    if (ti?.targetId) targetInfo.set(ti.targetId, { url: ti.url || '', title: ti.title || '' });
    return;
  }
  if (msg.sessionId) {
    const targetId = sessionTargets.get(msg.sessionId);
    if (!targetId) return;
    const tabId = targetToTab.get(targetId);
    if (tabId === undefined) return;
    const s = [...pbSessions.values()].find((x) => x.tabIds.includes(tabId));
    if (!s) return;
    sendRelay({
      type: 'event',
      event: 'cdp.event',
      params: { sessionId: s.id, tabId, method: msg.method, params: msg.params || {} },
    });
  }
}

async function waitForSession(targetId, timeoutMs = 3000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (targetSessions.has(targetId)) return targetSessions.get(targetId);
    await sleep(10);
  }
  throw new Error(`no CDP session attached for target ${targetId}`);
}

let relayWs = null;
function sendRelay(obj) {
  if (relayWs && relayWs.readyState === WebSocket.OPEN) {
    relayWs.send(JSON.stringify(obj));
  }
}

function connectRelay() {
  relayWs = new WebSocket(RELAY_URL, { perMessageDeflate: false });
  relayWs.on('open', () => {
    log('relay connected');
    sendRelay({
      type: 'hello',
      userAgent: 'thuthi-browser',
      agentWindowId: 1,
      workerStartedAt: Date.now(),
      sessionCount: pbSessions.size,
      lost: [],
      codeHash: '',
    });
  });
  relayWs.on('message', async (raw) => {
    let msg;
    try { msg = JSON.parse(raw.toString()); } catch { return; }
    if (msg.id === undefined) return;
    try {
      const result = await dispatch(msg.method, msg.params || {});
      sendRelay({ id: msg.id, result: result ?? {} });
    } catch (e) {
      sendRelay({ id: msg.id, error: String(e?.message || e) });
    }
  });
  relayWs.on('close', () => {
    log('relay closed; retrying');
    setTimeout(connectRelay, 1000);
  });
  relayWs.on('error', () => {});
}

function sessionOf(id, key, checkKey = true) {
  const s = pbSessions.get(id);
  if (!s) throw new Error(`unknown session ${id}`);
  if (checkKey && s.key !== key) throw new Error('wrong session key');
  return s;
}

function serializeSession(s) {
  return {
    id: s.id,
    name: s.name,
    color: s.color,
    placement: s.placement,
    windowId: s.windowId,
    groupId: s.groupId,
    tabIds: [...s.tabIds],
    budget: s.budget,
    status: s.status,
    paused: s.paused,
    pausedBy: s.pausedBy || null,
    urls: s.urls,
  };
}

async function createTargetForSession(s, url) {
  const res = await cdpSend('Target.createTarget', { url: url || 'about:blank' });
  await waitForSession(res.targetId);
  const tabId = registerTarget(res.targetId);
  s.tabIds.push(tabId);
  return tabId;
}

async function dispatch(method, p) {
  if (p && p.sessionId !== undefined) {
    sessionOf(p.sessionId, p.key, method !== 'debug.forceClose');
  }
  switch (method) {
    case 'session.create': {
      const id = 'pb-' + crypto.randomBytes(4).toString('hex');
      const key = crypto.randomBytes(16).toString('hex');
      const s = {
        id,
        key,
        name: p.name || `session-${id}`,
        color: p.color || COLORS[pbSessions.size % COLORS.length],
        placement: p.placement || 'shared',
        windowId: 1,
        groupId: 1,
        tabIds: [],
        budget: p.budget || 3,
        status: 'starting',
        paused: false,
        pausedBy: null,
        urls: {},
      };
      pbSessions.set(id, s);
      const tabId = await createTargetForSession(s, 'about:blank');
      return {
        sessionId: id,
        key,
        placement: s.placement,
        windowId: 1,
        groupId: 1,
        tabId,
        color: s.color,
      };
    }
    case 'session.attach': {
      const s = sessionOf(p.sessionId, p.key);
      return serializeSession(s);
    }
    case 'session.close': {
      const s = pbSessions.get(p.sessionId);
      if (!s) return {};
      for (const tabId of s.tabIds) {
        const targetId = tabToTarget.get(tabId);
        try { await cdpSend('Target.closeTarget', { targetId }); } catch { /* gone */ }
        if (targetId) { tabToTarget.delete(tabId); targetToTab.delete(targetId); }
      }
      pbSessions.delete(p.sessionId);
      sendRelay({ type: 'event', event: 'session.closed', params: { sessionId: p.sessionId, reason: 'closed_by_runtime' } });
      return {};
    }
    case 'session.status': {
      const s = sessionOf(p.sessionId, p.key);
      if (typeof p.text === 'string') s.status = p.text;
      if (typeof p.paused === 'boolean') s.paused = p.paused;
      return {};
    }
    case 'session.resume': {
      const s = sessionOf(p.sessionId, p.key);
      s.paused = false;
      s.pausedBy = null;
      return {};
    }
    case 'session.handOff': {
      const s = sessionOf(p.sessionId, p.key);
      s.pausedBy = 'agent';
      s.paused = true;
      sendRelay({ type: 'event', event: 'session.handedOff', params: { sessionId: s.id, message: p.message || '' } });
      return {};
    }
    case 'session.owner': {
      const s = sessionOf(p.sessionId, p.key);
      s.owner = p.owner;
      return {};
    }
    case 'session.tabs': {
      const s = sessionOf(p.sessionId, p.key);
      return {
        tabs: s.tabIds.map((tabId) => {
          const ti = targetInfo.get(tabToTarget.get(tabId)) || {};
          return { tabId, url: ti.url || '', title: ti.title || '', active: false, status: 'complete' };
        }),
      };
    }
    case 'tab.create': {
      const s = sessionOf(p.sessionId, p.key);
      if (s.tabIds.length >= s.budget) throw new Error(`tab budget (${s.budget}) reached for session ${s.id}`);
      const tabId = await createTargetForSession(s, p.url || 'about:blank');
      return { tabId };
    }
    case 'tab.close': {
      const s = sessionOf(p.sessionId, p.key);
      if (!s.tabIds.includes(p.tabId)) throw new Error('tab not owned by session');
      const targetId = tabToTarget.get(p.tabId);
      try { await cdpSend('Target.closeTarget', { targetId }); } catch { /* gone */ }
      if (targetId) { tabToTarget.delete(p.tabId); targetToTab.delete(targetId); }
      s.tabIds = s.tabIds.filter((id) => id !== p.tabId);
      return {};
    }
    case 'cdp': {
      const s = sessionOf(p.sessionId, p.key);
      if (s.paused && !['Runtime.evaluate', 'Runtime.enable', 'DOM.getDocument', 'Page.getFrameTree', 'Page.enable', 'Page.captureScreenshot', 'Accessibility.getFullAXTree', 'Page.getLayoutMetrics'].some((m) => p.method === m || p.method.startsWith('DOM.') || p.method.startsWith('Runtime.') || p.method.startsWith('Network.') || p.method.startsWith('Log.') || p.method.startsWith('Page.get') || p.method.startsWith('Page.capture') || p.method.startsWith('Accessibility.'))) {
        throw new Error(`session paused: the user has control of "${s.name}".`);
      }
      const tabId = p.tabId ?? s.tabIds[0];
      if (!tabId || !s.tabIds.includes(tabId)) throw new Error(`tab ${tabId} not owned by session ${p.sessionId}`);
      const targetId = tabToTarget.get(tabId);
      let cdpSession = targetSessions.get(targetId);
      if (!cdpSession) cdpSession = await waitForSession(targetId);
      // CEF's per-browser DevTools does not deliver a method result for screencast
      // start/stop (frames still arrive as events), so do not wait for it.
      if (p.method === 'Page.startScreencast' || p.method === 'Page.stopScreencast') {
        try { cdpSendNoWait(p.method, p.params || {}, cdpSession); } catch { /* ignore */ }
        return {};
      }
      return await cdpSend(p.method, p.params || {}, cdpSession);
    }
    case 'frames.discover':
      return { frames: [] };
    case 'window.get':
      return { windowId: 1, state: 'normal', focused: false, left: 0, top: 0, width: 1200, height: 800 };
    case 'window.setBounds':
    case 'window.setState':
    case 'group.collapse':
    case 'session.status':
      return {};
    case 'agentWindow.get':
      return { windowId: 1, state: 'normal', focused: false, left: 0, top: 0, width: 1200, height: 800 };
    case 'agentWindow.setBounds':
    case 'agentWindow.setState':
      return {};
    case 'browser.tabCount':
      return { total: pbSessions.size, foreign: 0 };
    case 'debug.list':
      return { sessions: [...pbSessions.values()].map(serializeSession), agentWindowId: 1 };
    case 'state':
      return { sessions: [...pbSessions.values()].map(serializeSession), agentWindowId: 1, groups: [] };
    case 'debug.forceClose': {
      const s = pbSessions.get(p.id);
      if (s) {
        for (const tabId of s.tabIds) {
          const targetId = tabToTarget.get(tabId);
          try { await cdpSend('Target.closeTarget', { targetId }); } catch { /* gone */ }
          if (targetId) { tabToTarget.delete(tabId); targetToTab.delete(targetId); }
        }
        pbSessions.delete(p.id);
      }
      return {};
    }
    case 'ext.update':
      return {};
    default:
      throw new Error(`unknown method ${method}`);
  }
}

connectCdp();
connectRelay();
log('started; waiting for parallel-browser relay at', RELAY_URL);
