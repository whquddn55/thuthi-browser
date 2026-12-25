// Agent-facing Session: one tab group inside the dedicated agent window of the user's browser.
// Every browser interaction goes through the extension relay (directly or via the daemon), so
// the guard rails apply. Nothing here ever focuses a window or activates a tab.
import { EventEmitter } from 'node:events';
import { writeFile } from 'node:fs/promises';
import { inspect } from 'node:util';
import { Recorder } from './recorder.js';
import { parseKey } from './keys.js';
import { parseOwner } from './owner.js';

const FORBIDDEN_IN_RUNTIME = new Set(['Page.bringToFront', 'Target.activateTarget']);
/** The shape of a session handle. Anything else given to session() is a display label. */
// What a session is called in front of the user, and what an agent must hold to drive it.
// The id is public (session.list shows every session's); the handle carries the capability.
export const SESSION_ID = /^pb-[0-9a-f]{8}$/;
export const SESSION_HANDLE = /^pb-[0-9a-f]{8}-[0-9a-f]{32}$/;
const INTERACTIVE_ROLES = new Set(['button', 'link', 'textbox', 'searchbox', 'combobox', 'checkbox', 'radio', 'switch', 'slider', 'spinbutton', 'menuitem', 'menuitemcheckbox', 'menuitemradio', 'tab', 'option', 'listbox', 'textarea']);
const SKIP_ROLES = new Set(['none', 'generic', 'InlineTextBox', 'LineBreak', 'presentation', 'Ignored']);

export class ElementError extends Error {
  constructor(message, kind = 'permanent') { super(message); this.kind = kind; }
}

/**
 * What snapshot() returns: an array with one line per element, which also reads as the text of
 * those lines. Agents treat it both ways, as an array and as a string, so both work. console.log prints the plain
 * lines instead of a quoted array cut off after 100 items, and `${snap}` / out(snap) give the text.
 */
export class Snapshot extends Array {
  get text() { return this.join('\n'); }
  toString() { return this.text; }
  [Symbol.toPrimitive]() { return this.text; }
  [inspect.custom]() { return this.text; }
  split(...a) { return this.text.split(...a); }
  /** A string is looked up in the text (so a part of a line matches); anything else as an element. */
  includes(v, from) { return typeof v === 'string' ? this.text.includes(v) : super.includes(v, from); }
  match(re) { return this.text.match(re); }
  matchAll(re) { return this.text.matchAll(re); }
  replace(a, b) { return this.text.replace(a, b); }
  replaceAll(a, b) { return this.text.replaceAll(a, b); }
  search(re) { return this.text.search(re); }
  trim() { return this.text.trim(); }
  startsWith(v) { return this.text.startsWith(v); }
}

/** Thrown when the user has taken control: the agent may still look, but not act. */
export class SessionPausedError extends Error {
  constructor(message) { super(message); this.name = 'SessionPausedError'; this.paused = true; }
}

export class Session extends EventEmitter {
  /** @param {{call:Function,on:Function,off:Function,isDaemon?:boolean}} relay */
  constructor(relay, info) {
    super();
    this.relay = relay;
    this.id = info.sessionId;
    this.key = info.key;
    this.name = info.name;
    this.color = info.color;
    this.windowId = info.windowId;
    this.placement = info.placement || 'shared';
    this.groupId = info.groupId;
    this.tabId = info.tabId;
    this.closed = false;
    this.paused = false;
    this.pausedBy = null;   // 'user' when they pressed the button, 'agent' when we handed over
    this.recorder = null;
    // Input.dispatch* 좌표에 곱할 배율. 화면 크기 흉내에 scale (< 1) 을 걸면 브라우저는 입력 좌표를 축소된 창 기준으로
    // 읽는다 (CSS 좌표 c 를 맞히려면 c × scale 을 보낸다, 2026-10-09 실측). 기본 1 이라 다른 사용처는 그대로다.
    this.inputScale = 1;
    this.viewport = null;           // { width, height, dpr, scale } once setViewport() ran; re-applied to new tabs
    this.dialogs = [];
    this.dialogHandler = null;
    this.pendingFiles = null;
    this.fileChoosers = [];
    this.credentials = null;
    this.authAttempts = new Map();
    this.inflight = new Map();      // tabId -> Map(requestId -> startedAt)
    this.enabledTabs = new Set();
    this.replacedTabs = new Map();  // old tab id -> the one the browser swapped in (tab.replaced)
    // Frame inventory for the current tab. Same-origin frames are reachable through an
    // execution context of the tab's own CDP session; cross-origin ones (OOPIF) are separate
    // debuggee targets the extension attaches to.
    // Execution contexts per debuggee ('tab' or a frame target id), then per frame. A nested
    // frame needs its own context id; the root frame of a debuggee is its default context.
    this.contexts = new Map();      // targetKey -> Map(frameId -> contextId)
    this.frames = [];               // [{ frameId, url, kind, targetKey, targetId?, contextId?, offset }]
    this.framesFresh = false;
    this.on('Runtime.executionContextCreated', (p, _tabId, targetId) => {
      const a = p.context.auxData;
      if (!a?.isDefault || !a.frameId) return;
      const key = targetId || 'tab';
      if (!this.contexts.has(key)) this.contexts.set(key, new Map());
      this.contexts.get(key).set(a.frameId, p.context.id);
    });
    this.on('Runtime.executionContextsCleared', (_p, _tabId, targetId) => { this.contexts.delete(targetId || 'tab'); this.framesFresh = false; });
    this.on('Page.frameNavigated', () => { this.framesFresh = false; });
    this.onEvent = (p) => this.#handleEvent(p);
    this.onTakeover = (p) => this.#handleTakeover(p);
    this.onResumed = (p) => { if (p.sessionId === this.id) { this.paused = false; this.pausedBy = null; this.emit('resumed', p); } };
    this.onReplaced = (p) => this.#handleReplaced(p);
    relay.on('event:cdp.event', this.onEvent);
    relay.on('event:session.takeover', this.onTakeover);
    relay.on('event:session.resumed', this.onResumed);
    relay.on('event:tab.replaced', this.onReplaced);
    this.on('Page.javascriptDialogOpening', (d, tabId) => this.#handleDialog(d, tabId));
    this.on('Page.fileChooserOpened', (d, tabId) => this.#handleFileChooser(d, tabId));
    this.on('Fetch.requestPaused', (d, tabId) => this.cdp('Fetch.continueRequest', { requestId: d.requestId }, { tabId }).catch(() => {}));
    this.on('Fetch.authRequired', (d, tabId) => this.#handleAuth(d, tabId));
    this.on('Network.requestWillBeSent', (d, tabId) => this.#track(tabId).set(d.requestId, Date.now()));
    this.on('Network.loadingFinished', (d, tabId) => this.#track(tabId).delete(d.requestId));
    this.on('Network.loadingFailed', (d, tabId) => this.#track(tabId).delete(d.requestId));
    this.on('Network.requestServedFromCache', (d, tabId) => this.#track(tabId).delete(d.requestId));
    // Requests of the previous document often never report finished; a committed main-frame
    // navigation retires them, otherwise waitForNetworkIdle could never reach zero.
    this.on('Page.frameNavigated', (d, tabId) => { if (!d.frame?.parentId) this.#track(tabId).clear(); });
  }

  // ---------- lifecycle ----------

  /** placement: 'shared' (tab group in the ONE dedicated agent window, default) | 'window' | 'group' */
  static async create(relay, { name, color, bounds, budget, placement = 'shared', windowId } = {}) {
    const info = await relay.call('session.create', { name, color, bounds, budget, placement, windowId });
    const s = new Session(relay, { ...info, name: name || `session-${info.sessionId}` });
    await s.#ensureTab(s.tabId);
    await s.status('ready');
    return s;
  }

  /**
   * The one way agents address a session. A full handle (`pb-xxxxxxxx-<key>`) resumes exactly
   * that session; anything else is a display label and always creates a NEW one. Neither a name
   * nor a bare id is a handle: two agents sharing this browser must not be able to reach each
   * other's tabs, by accident or on purpose.
   */
  static async open(relay, handleOrName, opts = {}) {
    const v = String(handleOrName || '');
    if (SESSION_HANDLE.test(v)) return Session.attach(relay, v);
    if (SESSION_ID.test(v)) {
      throw new Error(`${v} is a display id, not a handle. Resuming needs the full handle printed when the session was created, and only its creator was given it — sessions started by another agent cannot be attached at all.`);
    }
    return Session.create(relay, { ...opts, name: handleOrName });
  }

  /** Resume a session from the handle its creator was given. */
  static async attach(relay, handle) {
    if (!SESSION_HANDLE.test(String(handle || ''))) throw new Error(`not a session handle: ${handle}`);
    const [, id, key] = String(handle).match(/^(pb-[0-9a-f]{8})-([0-9a-f]{32})$/);
    let existing;
    try {
      existing = await relay.call('session.attach', { sessionId: id, key });
    } catch (e) {
      if (/unknown session/.test(e.message)) throw new Error(`no session ${id} (it may have been closed; sessions cannot be listed, so make a new one)`);
      throw e;
    }
    if (!existing.tabIds.length) throw new Error(`session ${id} has no tabs left`);
    const s = new Session(relay, {
      sessionId: existing.id, key, name: existing.name, color: existing.color,
      windowId: existing.windowId, placement: existing.placement, groupId: existing.groupId, tabId: existing.tabIds[0],
    });
    s.paused = existing.paused;
    await s.#ensureTab(s.tabId);
    return s;
  }

  async #ensureTab(tabId) {
    this.framesFresh = false;
    if (this.enabledTabs.has(tabId)) return;
    this.enabledTabs.add(tabId);
    const o = { tabId };
    await this.cdp('Page.enable', {}, o);
    await this.cdp('Runtime.enable', {}, o);
    await this.cdp('DOM.enable', {}, o);
    await this.cdp('Network.enable', {}, o);
    // Pages believe they are focused although the window never is; this also keeps the tab
    // rendering (rAF, screenshots, screencast) while minimized, occluded or in the background.
    await this.cdp('Emulation.setFocusEmulationEnabled', { enabled: true }, o);
    await this.cdp('Page.setInterceptFileChooserDialog', { enabled: true }, o).catch(() => {});
    if (this.credentials) await this.#enableAuth(tabId);
    if (this.viewport) await this.#applyViewport(tabId);
  }

  /** The handle to keep: it is the only thing that can drive this session again later. */
  get handle() { return `${this.id}-${this.key}`; }

  /** Every session-scoped call proves ownership; the extension rejects it otherwise. */
  call(method, params = {}, opts) {
    return this.relay.call(method, { sessionId: this.id, key: this.key, ...params }, opts);
  }

  cdp(method, params = {}, { tabId = this.tabId, targetId, timeout = 30000 } = {}) {
    if (FORBIDDEN_IN_RUNTIME.has(method)) return Promise.reject(new Error(`${method} is forbidden: it would steal focus`));
    const addr = targetId ? { targetId } : { tabId };
    return this.call('cdp', { ...addr, method, params }, { timeout })
      .catch((e) => { throw /^session paused:/.test(e.message) ? new SessionPausedError(e.message) : e; });
  }

  status(text) { return this.call('session.status', { text }); }

  /**
   * Ask the user to take the wheel — a login, a captcha, a confirmation the agent must not make
   * on its own. The session pauses exactly as if they had taken it, so every page-changing
   * command throws, but the overlay says the agent handed it over rather than that someone
   * grabbed it. Say what you need in `message`; it is what the user reads.
   */
  async handOff(message) {
    this.paused = true;
    this.pausedBy = 'agent';
    return this.call('session.handOff', { message: message || '사용자 확인 필요' });
  }
  resume() { this.paused = false; this.pausedBy = null; return this.call('session.resume'); }

  /**
   * Add a process whose exit closes this session. session() sets one already (the agent that ran
   * the script; see the `owner` option), so call this only to add another: a session stays until
   * every owner is gone, then closes within seconds — paused or not. Needs the daemon (the CLI).
   */
  setOwner(owner) {
    const pid = parseOwner(owner);
    if (pid === null || !this.relay.isDaemon) return Promise.resolve({ owner: null });
    return this.call('session.owner', { owner: pid });
  }

  // Removed (0.21.0): it took a session out of the watch for good, and those tabs were never closed
  //. A session already stays open for as long as its agent runs. Left as a
  // no-op so a script written from an older Skill does not die on it.
  keepOpen = () => { console.error('note: keepOpen() was removed and does nothing. A session stays open while the agent that opened it is running and closes within seconds of it exiting.'); return Promise.resolve({ owner: null }); };

  async close() {
    if (this.closed) return;
    this.closed = true;
    this.relay.off('event:cdp.event', this.onEvent);
    this.relay.off('event:session.takeover', this.onTakeover);
    this.relay.off('event:session.resumed', this.onResumed);
    this.relay.off('event:tab.replaced', this.onReplaced);
    try { await this.call('session.close'); } catch { /* browser may be gone */ }
  }

  // ---------- events ----------

  #handleEvent(p) {
    if (p.sessionId !== this.id) return;
    this.emit(p.method, p.params, p.tabId ?? this.tabId, p.targetId);
    this.emit('cdp', p);
  }

  #handleTakeover(p) {
    if (p.sessionId !== this.id) return;
    this.paused = true;
    this.pausedBy = 'user';
    this.emit('takeover', p);
  }

  /**
   * The browser swapped one of our tabs for a new one (a discarded tab brought back). The page was
   * reloaded, so enabled domains and the emulated screen size are gone: follow the new id and set
   * them up again. The old id still works for calls (the extension maps it), so code holding it
   * keeps going.
   */
  #handleReplaced({ sessionId, oldTabId, tabId }) {
    if (sessionId !== this.id) return;
    this.replacedTabs.set(oldTabId, tabId);
    if (this.tabId === oldTabId) this.tabId = tabId;
    this.inflight.delete(oldTabId);
    if (this.enabledTabs.delete(oldTabId)) this.#ensureTab(tabId).catch(() => {});
    this.emit('tab.replaced', { oldTabId, tabId });
  }

  #track(tabId) {
    if (!this.inflight.has(tabId)) this.inflight.set(tabId, new Map());
    return this.inflight.get(tabId);
  }

  /** In-flight requests, ignoring ones stuck long enough that they will never settle. */
  #inflightCount(tabId, staleMs = 10000) {
    const m = this.#track(tabId);
    const now = Date.now();
    for (const [id, at] of m) if (now - at > staleMs) m.delete(id);
    return m.size;
  }

  /** JS dialogs block the page until answered. Default: beforeunload accepted, everything else dismissed. */
  onDialog(fn) { this.dialogHandler = fn; }

  async #handleDialog(d, tabId) {
    const record = { type: d.type, message: d.message, url: d.url, at: Date.now() };
    this.dialogs.push(record);
    let decision = { accept: d.type === 'beforeunload' };
    try { if (this.dialogHandler) decision = (await this.dialogHandler(d)) || decision; } catch { /* keep default */ }
    record.decision = decision;
    this.emit('dialog', record);
    await this.cdp('Page.handleJavaScriptDialog', { accept: !!decision.accept, promptText: decision.promptText }, { tabId }).catch(() => {});
  }

  /** Files to hand to the next file chooser the page opens (e.g. after clicking "Upload"). */
  expectUpload(files) { this.pendingFiles = [].concat(files); }

  async #handleFileChooser(d, tabId) {
    const record = { mode: d.mode, at: Date.now(), served: false };
    this.fileChoosers.push(record);
    if (this.pendingFiles) {
      const files = this.pendingFiles;
      this.pendingFiles = null;
      await this.cdp('DOM.setFileInputFiles', { files, backendNodeId: d.backendNodeId }, { tabId }).catch((e) => { record.error = e.message; });
      record.served = true;
      record.files = files;
    }
    this.emit('filechooser', record);
  }

  /** HTTP basic/digest auth: answered from these credentials; without them the browser would show a blocking prompt. */
  async setHttpCredentials(credentials) {
    this.credentials = credentials;
    for (const tabId of this.enabledTabs) await this.#enableAuth(tabId);
  }

  async clearHttpCredentials() {
    this.credentials = null;
    for (const tabId of this.enabledTabs) await this.cdp('Fetch.disable', {}, { tabId }).catch(() => {});
  }

  #enableAuth(tabId) {
    return this.cdp('Fetch.enable', { handleAuthRequests: true, patterns: [{ urlPattern: '*', requestStage: 'Request' }] }, { tabId });
  }

  async #handleAuth(d, tabId) {
    const key = `${tabId}:${d.authChallenge?.origin}:${d.authChallenge?.realm}`;
    const n = (this.authAttempts.get(key) || 0) + 1;
    this.authAttempts.set(key, n);
    const ok = this.credentials && n <= 2;
    const authChallengeResponse = ok ? { response: 'ProvideCredentials', username: this.credentials.username, password: this.credentials.password } : { response: 'CancelAuth' };
    this.emit('auth', { origin: d.authChallenge?.origin, realm: d.authChallenge?.realm, provided: !!ok });
    await this.cdp('Fetch.continueWithAuth', { requestId: d.requestId, authChallengeResponse }, { tabId }).catch(() => {});
  }

  // ---------- tabs ----------

  async tabs() { return (await this.call('session.tabs')).tabs; }

  /** Point subsequent calls at another tab of this session (no focus change, purely internal). */
  async use(tabId) {
    while (this.replacedTabs.has(tabId)) tabId = this.replacedTabs.get(tabId);
    const t = (await this.tabs()).find((x) => x.tabId === tabId);
    if (!t) throw new Error(`tab ${tabId} is not part of session ${this.name}`);
    this.tabId = tabId;
    await this.#ensureTab(tabId);
    return t;
  }

  async newTab(url) {
    const { tabId } = await this.call('tab.create', { url });
    await this.#ensureTab(tabId);
    return tabId;
  }

  async closeTab(tabId = this.tabId) {
    await this.call('tab.close', { tabId });
    this.enabledTabs.delete(tabId);
    if (tabId === this.tabId) { const rest = await this.tabs(); if (rest[0]) this.tabId = rest[0].tabId; }
  }

  // ---------- navigation ----------

  /**
   * waitUntil: 'load' (default) | 'networkidle' | 'none'. An address that differs from the current
   * one only after `#` moves within the page and loads nothing, so it returns as soon as it has moved.
   */
  async goto(url, { timeout = 30000, waitUntil = 'load' } = {}) {
    await this.status(`opening ${hostOf(url)}`);
    let onLoad;
    const loaded = new Promise((resolve) => {
      onLoad = (_p, tabId) => { if (tabId === this.tabId) resolve(); };
      this.on('Page.loadEventFired', onLoad);
    });
    let res;
    try {
      res = await this.cdp('Page.navigate', { url });
      if (res.errorText) throw new Error(`navigation failed: ${res.errorText}`);
      // A same-document navigation (only the fragment changed) has no loaderId and fires no load
      // event: it has already happened when Page.navigate answers. Waiting for load here used to
      // end in a 30 s timeout.
      const sameDocument = !res.loaderId;
      if (waitUntil !== 'none') {
        if (!sameDocument) await withTimeout(loaded, timeout, `load timeout ${timeout}ms: ${url}`);
        if (waitUntil === 'networkidle') await this.waitForNetworkIdle({ timeout });
      }
    } finally { this.off('Page.loadEventFired', onLoad); }
    await this.status(`on ${hostOf(url)}`);
    return res;
  }

  async reload() { await this.cdp('Page.reload'); await this.waitForLoad(); }
  async back() { return this.#history(-1); }
  async forward() { return this.#history(1); }

  async #history(delta) {
    const { currentIndex, entries } = await this.cdp('Page.getNavigationHistory');
    const entry = entries[currentIndex + delta];
    if (!entry) throw new Error('no history entry in that direction');
    await this.cdp('Page.navigateToHistoryEntry', { entryId: entry.id });
    await this.waitForLoad();
  }

  url() { return this.evaluate('location.href'); }
  title() { return this.evaluate('document.title'); }

  // ---------- observation ----------

  async evaluate(expression, arg) {
    const r = typeof expression === 'function'
      ? await this.cdp('Runtime.evaluate', { expression: `(${expression.toString()})(${JSON.stringify(arg ?? null)})`, awaitPromise: true, returnByValue: true })
      : await this.cdp('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(`evaluate failed: ${r.exceptionDetails.text} ${r.exceptionDetails.exception?.description || ''}`);
    return r.result.value;
  }

  /**
   * Compact accessibility snapshot. Refs (@N) are backend node ids usable as targets.
   * scope: 'page' (everything, default) | 'viewport' (only what is on screen) | 'subtree'
   * (below `root`, which is a ref or selector). Viewport scope is the cheap one to reach for on
   * a long page: it is what the user would see, at a fraction of the tokens.
   * Returns a Snapshot: an array of lines (`.filter`, `.find`, `.length` count lines) that also
   * acts as their text (`.split('\n')`, `.includes('Save')`, `.match(re)`, `.text`, `${snap}`).
   * console.log(snap) and out(snap) print every line.
   */
  async snapshot({ interactiveOnly = false, max = 400, frames = true, scope = 'page', root = null } = {}) {
    if (scope === 'subtree') {
      if (!root) throw new Error("snapshot({ scope: 'subtree' }) needs a root ref or selector");
      return this.#subtreeSnapshot(root, { interactiveOnly, max });
    }
    const out = [];
    const list = frames ? await this.#framesFor() : [(await this.#framesFor())[0]];
    for (const frame of list) {
      const params = frame.kind === 'cross-origin' ? {} : frame.frameId ? { frameId: frame.frameId } : {};
      const res = await this.cdp('Accessibility.getFullAXTree', params, this.#frameCall(frame)).catch(() => null);
      if (!res) continue;
      let nodes = res.nodes;
      if (scope === 'viewport') {
        const visible = await this.#backendIdsInViewport(frame);
        if (visible) nodes = nodes.filter((n) => n.backendDOMNodeId === undefined || visible.has(n.backendDOMNodeId));
      }
      const lines = this.#formatAX(nodes, { interactiveOnly, max: max - out.length, indent: frame.kind === 'top' ? '' : '  ' });
      if (!lines.length) continue;
      if (frame.kind !== 'top') out.push(`--- iframe ${frame.kind === 'cross-origin' ? '(cross-origin) ' : ''}${frame.url || frame.frameId}`);
      out.push(...lines);
      if (out.length >= max) break;
    }
    return Snapshot.from(out);
  }

  async #subtreeSnapshot(root, { interactiveOnly, max }) {
    const { objectId, frame } = await this.#resolve(root);
    const at = this.#frameCall(frame);
    const { node } = await this.cdp('DOM.describeNode', { objectId }, at);
    const params = frame.kind === 'cross-origin' ? {} : frame.frameId ? { frameId: frame.frameId } : {};
    const { nodes } = await this.cdp('Accessibility.getFullAXTree', params, at);
    // getPartialAXTree also hands back ancestors and siblings, so walk the real tree instead.
    const byId = new Map(nodes.map((n) => [n.nodeId, n]));
    const start = nodes.find((n) => n.backendDOMNodeId === node.backendNodeId);
    if (!start) throw new ElementError(`${root}: no accessibility node for that element`, 'transient');
    const subtree = [];
    const walk = (n) => { if (!n) return; subtree.push(n); for (const id of n.childIds || []) walk(byId.get(id)); };
    walk(start);
    return Snapshot.from(this.#formatAX(subtree, { interactiveOnly, max, indent: '' }));
  }

  /** Backend node ids of elements currently inside the viewport of one frame. */
  async #backendIdsInViewport(frame) {
    const at = this.#frameCall(frame);
    const MARK = 'data-pb-vp';
    const marked = await this.cdp('Runtime.evaluate', {
      returnByValue: true, ...this.#evalArgs(frame),
      expression: `(() => {
        let n = 0;
        for (const el of document.querySelectorAll('[${MARK}]')) el.removeAttribute('${MARK}');
        for (const el of document.querySelectorAll('*')) {
          const r = el.getBoundingClientRect();
          if (r.bottom < 0 || r.top > innerHeight || r.right < 0 || r.left > innerWidth) continue;
          if (r.width === 0 && r.height === 0) continue;
          el.setAttribute('${MARK}', ''); n++;
        }
        return n;
      })()`,
    }, at).catch(() => null);
    if (!marked?.result?.value) return null;
    const ids = new Set();
    try {
      const doc = await this.cdp('DOM.getDocument', { depth: -1, pierce: true }, at);
      const walk = (n) => {
        const attrs = n.attributes || [];
        for (let i = 0; i < attrs.length; i += 2) if (attrs[i] === MARK) ids.add(n.backendNodeId);
        for (const c of n.children || []) walk(c);
        if (n.contentDocument) walk(n.contentDocument);
        for (const sr of n.shadowRoots || []) walk(sr);
      };
      walk(doc.root);
    } catch { return null; }
    await this.cdp('Runtime.evaluate', { expression: `document.querySelectorAll('[${MARK}]').forEach((el) => el.removeAttribute('${MARK}'))`, ...this.#evalArgs(frame) }, at).catch(() => {});
    return ids;
  }

  #formatAX(nodes, { interactiveOnly, max, indent }) {
    const out = [];
    let lastText = '';
    for (const n of nodes) {
      if (n.ignored) continue;
      const role = n.role?.value;
      const name = (n.name?.value || '').trim();
      if (!role || SKIP_ROLES.has(role)) continue;
      const interactive = INTERACTIVE_ROLES.has(role);
      if (interactiveOnly && !interactive) continue;
      if (role === 'StaticText') {
        if (!name || name === lastText) continue;
        lastText = name;
        out.push(`${indent}  "${name.slice(0, 120)}"`);
      } else {
        if (!name && !interactive && role !== 'RootWebArea') continue;
        const props = [];
        for (const p of n.properties || []) {
          if (p.name === 'focused' && p.value?.value) props.push('focused');
          if (p.name === 'checked' && p.value?.value !== 'false') props.push(`checked=${p.value.value}`);
          if (p.name === 'disabled' && p.value?.value) props.push('disabled');
          if (p.name === 'expanded') props.push(`expanded=${p.value?.value}`);
          if (p.name === 'selected' && p.value?.value) props.push('selected');
        }
        const value = n.value?.value;
        if (value !== undefined && value !== '') props.push(`value=${JSON.stringify(String(value).slice(0, 60))}`);
        out.push(`${indent}@${n.backendDOMNodeId} ${role}${name ? ` "${name.slice(0, 80)}"` : ''}${props.length ? ` [${props.join(', ')}]` : ''}`);
      }
      if (out.length >= max) { out.push(`${indent}... (truncated)`); break; }
    }
    return out;
  }

  /**
   * Evaluate inside one iframe, picked by a CSS selector on its <iframe> element. Usually the
   * frame's own script world; a frame that was already there when this script started is reached
   * through a separate world that sees its DOM, location and fetch but not the page's variables.
   */
  async evaluateInFrame(iframeSelector, expression) {
    const frames = await this.#framesFor();
    const frame = await this.#resolvePinnedFrame(iframeSelector, frames);
    const r = await this.cdp('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, ...this.#evalArgs(frame) }, this.#frameCall(frame));
    if (r.exceptionDetails) throw new Error(`evaluate failed: ${r.exceptionDetails.text}`);
    return r.result.value;
  }

  /** Frames of the current tab, as the runtime sees them. */
  async frameList() {
    return (await this.#framesFor()).map(({ frameId, url, kind, targetId, offset }) => ({ frameId, url, kind, targetId, offset }));
  }

  text(target) {
    if (!target) return this.evaluate('document.body ? document.body.innerText : ""');
    return this.#withElement(target, 'function(){ return this.innerText ?? this.textContent }');
  }

  content() { return this.evaluate('document.documentElement.outerHTML'); }

  /**
   * screenshot(path, opts) or screenshot({ path, ...opts }) (the Playwright form works too).
   * scale: 'css' (default) saves one image pixel per CSS pixel, so a retina screen does not
   * double the file and the tokens it costs to look at; 'device' keeps every device pixel.
   * format: 'png' (default) | 'jpeg' (with quality, 0-100). Returns { path, width, height, bytes, ms }.
   * fullPage stops at maxHeight CSS pixels (default 10000; the result then has fullHeight and
   * clipped: true): a 30000-pixel page took 3.5 s to over 10 s to capture, and an image that tall
   * is shrunk to a sliver when you look at it.
   */
  async screenshot(path, { timeout = 10000, fullPage = false, maxHeight = 10000, format, quality, scale = 'css' } = {}) {
    if (path && typeof path === 'object') return this.screenshot(path.path ?? null, path);
    const t0 = Date.now();
    format ??= /\.jpe?g$/i.test(path || '') ? 'jpeg' : 'png';
    const params = { format };
    if (format === 'jpeg' && quality !== undefined) params.quality = quality;
    const { cssContentSize } = await this.cdp('Page.getLayoutMetrics');
    const [iw, ih, x0, y0, ratio] = await this.evaluate('[innerWidth, innerHeight, scrollX, scrollY, devicePixelRatio]');
    const dpr = scale === 'device' ? 1 : ratio;
    const k = dpr > 1 ? 1 / dpr : 1;
    let size = { width: iw, height: ih };
    let fullHeight = null;
    if (fullPage) {
      fullHeight = Math.ceil(cssContentSize.height);
      size = { width: Math.ceil(cssContentSize.width), height: Math.min(fullHeight, Math.max(1, Number(maxHeight) || Infinity)) };
      params.clip = { x: 0, y: 0, ...size, scale: k };
      params.captureBeyondViewport = true;
    } else if (k !== 1) {
      // A clip is in document coordinates, so it starts where the page is scrolled to.
      params.clip = { x: x0, y: y0, width: iw, height: ih, scale: k };
    }
    let r;
    try {
      r = await this.#withFrames(() => this.cdp('Page.captureScreenshot', params, { timeout }));
    } catch (e) {
      // The browser keeps painting after we stop waiting, so a screenshot taken right after this
      // one waits for it too: in the records most timeouts came straight after another.
      if (!/timeout/i.test(e.message)) throw e;
      throw new Error(`screenshot timed out after ${timeout} ms: the browser did not paint this ${size.width}×${size.height} page in time (a very long page, or a heavy one painted for the first time). It keeps painting in the background, so a screenshot right after this waits for it. Take less (no fullPage, a smaller maxHeight), read the page with snapshot() or text() instead, or pass a larger timeout.`);
    }
    if (path) await writeFile(path, Buffer.from(r.data, 'base64'));
    const px = scale === 'device' ? {} : size;
    const cut = fullHeight !== null && fullHeight > size.height ? { fullHeight, clipped: true } : {};
    return { path, ...px, ...cut, bytes: r.data.length, ms: Date.now() - t0 };
  }

  /**
   * Run fn while the tab is asked for frames. A tab behind others paints only when something asks
   * it to, and captureScreenshot alone often does not: on a page that sat still, 2 to 4 of 8
   * captures waited past 8 s; with a screencast running around them, none did (50 ms each, Edge 154 on Linux,
   * 2026-11-30). A recording keeps frames coming already, and stopping its screencast would end it,
   * so a recorded tab is left alone.
   */
  async #withFrames(fn) {
    let recorded = !!this.recorder;
    if (!recorded && this.relay.isDaemon) {
      try { recorded = ((await this.relay.call('daemon.status', {}, { timeout: 5000 })).recordings || []).some((k) => k.startsWith(`${this.id}:`)); }
      catch { recorded = true; } // cannot tell: do not touch a screencast that may be a recording
    }
    if (recorded) return fn();
    await this.cdp('Page.startScreencast', { format: 'jpeg', quality: 1, maxWidth: 16, maxHeight: 16 }).catch(() => {});
    try { return await fn(); } finally { await this.cdp('Page.stopScreencast').catch(() => {}); }
  }

  async cookies() { return (await this.cdp('Network.getCookies')).cookies; }

  /** fetch() inside the page, so the site's cookies and origin apply. */
  fetch(url, init = {}) {
    return this.evaluate(`fetch(${JSON.stringify(url)}, ${JSON.stringify(init)}).then(async r => ({ status: r.status, ok: r.ok, headers: Object.fromEntries(r.headers), body: await r.text() }))`);
  }

  // ---------- frames ----------

  /**
   * Frame inventory for the current tab, to any depth. Frames that share a process with their
   * parent are reached through an execution context of the same debuggee; cross-origin ones
   * (out-of-process) are separate targets the extension attaches to, and may themselves contain
   * further frames. Offsets accumulate so every frame knows where it sits in the top-level
   * viewport.
   */
  async refreshFrames() {
    const frames = [];
    const seen = new Set();

    /** Walk one debuggee's frame tree, then follow its cross-origin children. */
    const walkTarget = async (targetId, rootOffset, depth) => {
      const targetKey = targetId || 'tab';
      const at = targetId ? { targetId } : {};
      let tree;
      try { tree = await this.cdp('Page.getFrameTree', {}, at); } catch { return; }

      const inThisTarget = [];
      const visit = (node, parent) => {
        const frameId = node.frame.id;
        if (seen.has(frameId)) return;
        seen.add(frameId);
        const f = {
          frameId, url: node.frame.url, targetKey, targetId,
          // Boxes measured in this debuggee are relative to its root frame, which sits here.
          targetOffset: { ...rootOffset },
          kind: !parent ? (targetId ? 'cross-origin' : 'top') : 'same-origin',
          contextId: parent ? this.contexts.get(targetKey)?.get(frameId) : undefined,
          parentFrameId: parent?.frameId ?? null,
          offset: parent ? null : { ...rootOffset },
          depth: parent ? parent.depth + 1 : depth,
        };
        frames.push(f);
        inThisTarget.push(f);
        for (const c of node.childFrames || []) visit(c, f);
      };
      visit(tree.frameTree, null);

      // A nested frame's context id is only known from an event this process saw, and every CLI
      // run is a new process attaching to a page that already exists. Without one, an evaluate
      // "in that frame" ran in the debuggee's default context instead — the top document: every
      // match was found twice, and evaluateInFrame acted on the wrong page (2026-09-30, 2026-10-16
      // two POSTs sent from it, 2026-11-24). Ask for a context of that frame; a frame that gives
      // none is left out rather than answered for by its parent.
      for (const f of inThisTarget) {
        if (f.kind !== 'same-origin' || f.contextId !== undefined) continue;
        try {
          const r = await this.cdp('Page.createIsolatedWorld', { frameId: f.frameId, worldName: 'parallel-browser' }, at);
          if (r?.executionContextId === undefined) throw new Error('no context');
          f.contextId = r.executionContextId;
          f.isolated = true;   // sees the frame's DOM, not the page's own script variables
        } catch { f.unreachable = true; }
      }

      // Offsets and cross-origin children, frame by frame.
      for (const f of inThisTarget) {
        if (f.unreachable) continue;
        const owners = await this.#iframeOwners(f);
        for (const o of owners) {
          if (!o.frameId) continue;
          // A box measured in the tab debuggee is already in top-level coordinates; one measured
          // inside a frame target is local to that target, so add where that target sits.
          const abs = targetId ? { x: rootOffset.x + o.offset.x, y: rootOffset.y + o.offset.y } : { ...o.offset };
          const known = frames.find((x) => x.frameId === o.frameId);
          if (known) { known.offset ??= abs; continue; }
          if (!/^https?:/.test(o.url || '')) continue;
          let attached = [];
          try { attached = (await this.call('frames.discover', { urls: [o.url] })).frames; } catch { continue; }
          const t = attached.find((x) => x.frameId === o.frameId) || attached.find((x) => x.url === o.url);
          if (!t || seen.has(t.frameId)) continue;
          await walkTarget(t.targetId, abs, (f.depth ?? 0) + 1);
        }
      }
    };

    await walkTarget(null, { x: 0, y: 0 }, 0);
    for (const f of frames) f.offset ??= { x: 0, y: 0 };
    this.frames = frames;
    this.framesFresh = true;
    return frames;
  }

  /** <iframe>/<frame> elements inside one frame: their frame id, src and content-box origin. */
  async #iframeOwners(frame) {
    const at = this.#frameCall(frame);
    const { result } = await this.cdp('Runtime.evaluate', { expression: '[...document.querySelectorAll("iframe,frame")]', returnByValue: false, ...this.#evalArgs(frame) }, at).catch(() => ({ result: {} }));
    if (!result?.objectId) return [];
    const props = await this.cdp('Runtime.getProperties', { objectId: result.objectId, ownProperties: true }, at);
    const owners = [];
    for (const p of props.result) {
      if (!/^\d+$/.test(p.name) || !p.value?.objectId) continue;
      try {
        const { node } = await this.cdp('DOM.describeNode', { objectId: p.value.objectId }, at);
        const box = await this.cdp('DOM.getBoxModel', { objectId: p.value.objectId }, at).catch(() => null);
        const c = box?.model?.content;
        const attrs = node.attributes || [];
        owners.push({ frameId: node.frameId, url: attrs[attrs.indexOf('src') + 1] || null, offset: c ? { x: c[0], y: c[1] } : { x: 0, y: 0 } });
      } catch { /* detached iframe */ }
    }
    return owners;
  }

  async #framesFor() {
    if (!this.framesFresh || !this.frames.length) await this.refreshFrames();
    return this.frames.filter((f) => !f.unreachable);
  }

  /** Which debuggee runs a command for a given frame. */
  #frameCall(frame) {
    return frame?.targetId ? { targetId: frame.targetId } : {};
  }

  /** Which execution context inside that debuggee. The root frame uses the default one. */
  #evalArgs(frame) {
    return frame?.contextId !== undefined && frame.kind === 'same-origin' ? { contextId: frame.contextId } : {};
  }

  // ---------- element resolution ----------

  /** @returns {{objectId:string, frame:object}} */
  async #resolve(target) {
    if (target && typeof target === 'object' && target.objectId) return { objectId: target.objectId, frame: target.frame || this.frames[0] || { kind: 'top', offset: { x: 0, y: 0 } } };
    let t = String(target).trim();

    // frame=<css> >> <selector> pins the search to one iframe
    let pinned = null;
    const m = t.match(/^frame=(.+?)\s*>>\s*(.+)$/);
    if (m) { pinned = m[1].trim(); t = m[2].trim(); }

    const ref = t.match(/^@(\d+)$/) || t.match(/^ref=(\d+)$/);
    if (ref) {
      const frames = await this.#framesFor();
      for (const frame of frames) {
        try {
          const { object } = await this.cdp('DOM.resolveNode', { backendNodeId: +ref[1] }, this.#frameCall(frame));
          if (object?.objectId) return { objectId: object.objectId, frame };
        } catch { /* not in this frame */ }
      }
      throw new ElementError(`ref ${t} is stale (re-snapshot)`, 'permanent');
    }

    // `>> nth=N` picks one deliberately out of several matches (N from 0, or -1 for the last).
    let nth = null;
    const nthMatch = t.match(/^(.*?)\s*>>\s*nth=(-?\d+)\s*$/);
    if (nthMatch) { t = nthMatch[1].trim(); nth = Number(nthMatch[2]); }

    const expression = selectorExpr(t, { all: true });

    let frames = await this.#framesFor();
    if (pinned) {
      const owner = await this.#resolvePinnedFrame(pinned, frames);
      frames = [owner];
    }

    // Every frame is searched, not just the first one that matches: picking the first hit
    // silently is how automation ends up operating the wrong element.
    const candidates = [];
    let badSelector = null;
    for (const frame of frames) {
      const r = await this.cdp('Runtime.evaluate', { expression, returnByValue: false, ...this.#evalArgs(frame) }, this.#frameCall(frame)).catch((e) => ({ callError: e.message }));
      if (process.env.PC_DEBUG_RESOLVE) {
        console.error(`  resolve ${t} in ${frame.kind} ${frame.url} -> ${r?.callError ? 'ERR' : r?.exceptionDetails ? 'EXC' : r?.result?.objectId ? 'array' : 'none'}`);
      }
      if (!r || r.callError) continue;
      if (r.exceptionDetails) { badSelector ??= r.exceptionDetails.text; continue; }
      if (!r.result.objectId) continue;
      const props = await this.cdp('Runtime.getProperties', { objectId: r.result.objectId, ownProperties: true }, this.#frameCall(frame)).catch(() => null);
      for (const p of props?.result || []) {
        if (!/^\d+$/.test(p.name) || !p.value?.objectId) continue;
        candidates.push({ objectId: p.value.objectId, frame });
      }
    }
    if (badSelector) throw new ElementError(`bad selector ${t}: ${badSelector}`, 'permanent');
    if (!candidates.length) throw new ElementError(`no element for ${t}${pinned ? ` in frame ${pinned}` : ''}`, 'transient');

    if (nth !== null) {
      const picked = nth < 0 ? candidates[candidates.length + nth] : candidates[nth];
      if (!picked) throw new ElementError(`${t} >> nth=${nth}: only ${candidates.length} match${candidates.length === 1 ? '' : 'es'}`, 'permanent');
      return picked;
    }
    if (candidates.length === 1) return candidates[0];

    // Several matches: keep the ones a user could actually act on before calling it ambiguous.
    const actionable = [];
    for (const c of candidates) {
      const ok = await this.#describeCandidate(c);
      if (ok.actionable) actionable.push({ ...c, described: ok });
    }
    const pool = actionable.length ? actionable : candidates;
    if (pool.length === 1) return pool[0];

    const shown = [];
    for (const c of pool.slice(0, 5)) {
      const d = c.described || (await this.#describeCandidate(c));
      shown.push(`  ${d.label}${c.frame.kind === 'top' ? '' : ` [in ${c.frame.kind} frame ${c.frame.url || ''}]`}`);
    }
    throw new ElementError(
      `${t} matches ${pool.length} elements; refine it or add ">> nth=N"\n${shown.join('\n')}${pool.length > 5 ? `\n  ... and ${pool.length - 5} more` : ''}`,
      'permanent',
    );
  }

  /** A short human label for one candidate, plus whether it is worth acting on. */
  async #describeCandidate(c) {
    const r = await this.cdp('Runtime.callFunctionOn', {
      objectId: c.objectId, returnByValue: true, functionDeclaration: `function(){
        const rect = this.getBoundingClientRect();
        const st = getComputedStyle(this);
        const visible = rect.width > 0 && rect.height > 0 && st.visibility !== 'hidden' && st.display !== 'none';
        const text = (this.innerText || this.value || this.getAttribute('aria-label') || this.placeholder || '').replace(/\\s+/g, ' ').trim().slice(0, 40);
        const id = this.id ? '#' + this.id : '';
        const cls = typeof this.className === 'string' && this.className ? '.' + this.className.trim().split(/\\s+/).slice(0, 2).join('.') : '';
        return { actionable: visible && !this.disabled, label: '<' + this.tagName.toLowerCase() + id + cls + '>' + (text ? ' "' + text + '"' : '') };
      }`,
    }, this.#frameCall(c.frame)).catch(() => null);
    return r?.result?.value || { actionable: true, label: '<unknown>' };
  }

  async #resolvePinnedFrame(selector, frames) {
    const r = await this.cdp('Runtime.evaluate', { expression: `document.querySelector(${JSON.stringify(selector)})`, returnByValue: false });
    if (!r.result?.objectId) throw new ElementError(`no iframe matches ${selector}`, 'transient');
    const { node } = await this.cdp('DOM.describeNode', { objectId: r.result.objectId });
    const frame = frames.find((f) => f.frameId === node.frameId);
    if (!frame) throw new ElementError(`iframe ${selector} is not reachable (cross-origin and not attached)`, 'permanent');
    return frame;
  }

  async #withElement(target, fnSource, args = []) {
    const { objectId, frame } = await this.#resolve(target);
    const r = await this.cdp('Runtime.callFunctionOn', { objectId, functionDeclaration: fnSource, arguments: args.map((value) => ({ value })), returnByValue: true, awaitPromise: true }, this.#frameCall(frame));
    if (r.exceptionDetails) throw new Error(`element call failed: ${r.exceptionDetails.text} ${r.exceptionDetails.exception?.description || ''}`);
    return r.result.value;
  }

  /** Scrolls into view, checks visibility and hit target, returns the click point in
   *  top-level viewport coordinates (the space Input.dispatch* expects). */
  async #actionPoint(target, { hitCheck = true } = {}) {
    const { objectId, frame } = await this.#resolve(target);
    const at = this.#frameCall(frame);
    await this.cdp('DOM.scrollIntoViewIfNeeded', { objectId }, at).catch(() => {});
    // Visibility and hit testing must happen inside the element's own frame, in frame-local
    // coordinates, because that is what document.elementFromPoint() understands there.
    const r = await this.cdp('Runtime.callFunctionOn', {
      objectId, returnByValue: true, functionDeclaration: `function(hitCheck){
        const rects = this.getClientRects(); if (!rects.length) return { error: 'not rendered' };
        const st = getComputedStyle(this); if (st.visibility === 'hidden' || st.display === 'none') return { error: 'hidden' };
        const r = this.getBoundingClientRect();
        if (r.width === 0 || r.height === 0) return { error: 'zero size' };
        const x = Math.min(Math.max(r.left + r.width / 2, 0), innerWidth - 1), y = Math.min(Math.max(r.top + r.height / 2, 0), innerHeight - 1);
        if (this.disabled) return { error: 'disabled', x, y };
        if (hitCheck) {
          // Our own overlay holds the take-control button, which does accept clicks and sits in
          // the top layer above everything. Take it out while hit testing so it can never stand
          // between the agent and the page. display:none is not enough on its own: the top layer
          // is still reported by elementFromPoint, so the overlay has to leave it as well.
          const ov = document.getElementById('__parallel_browser_overlay__');
          const ovPrev = ov ? ov.style.display : null;
          let reopen = false;
          if (ov) {
            try { if (ov.matches(':popover-open')) { ov.hidePopover(); reopen = true; } } catch (e) { /* not a popover here */ }
            ov.style.display = 'none';
          }
          // elementFromPoint stops at a shadow host, so descend into shadow roots to find what
          // the user would actually hit.
          let top = document.elementFromPoint(x, y);
          // The descent hit-tests again, so the overlay has to stay out until it is finished —
          // restoring here would let ShadowRoot.elementFromPoint retarget to the overlay and
          // report our own marker as the thing covering the element.
          while (top && top.shadowRoot) {
            const inner = top.shadowRoot.elementFromPoint(x, y);
            if (!inner || inner === top) break;
            top = inner;
          }
          if (ov) {
            ov.style.display = ovPrev;
            try { if (reopen) ov.showPopover(); } catch (e) { /* page took it away */ }
          }
          if (!top) return { error: 'off screen', x, y };
          // A host of the shadow tree this element lives in counts as hitting the element.
          let isHost = false;
          for (let r = this.getRootNode(); r && r !== document && r.host; r = r.host.getRootNode()) {
            if (r.host === top) { isHost = true; break; }
          }
          const okHit = top === this || this.contains(top) || top.contains(this) || isHost || (top.tagName === 'LABEL' && top.control === this);
          if (!okHit) {
            const cls = typeof top.className === 'string' && top.className.trim() ? '.' + top.className.trim().split(/\s+/).slice(0, 2).join('.') : '';
            const said = (top.innerText || top.getAttribute('aria-label') || '').replace(/\s+/g, ' ').trim().slice(0, 40);
            return { error: 'covered by <' + top.tagName.toLowerCase() + (top.id ? '#' + top.id : '') + cls + '>' + (said ? ' "' + said + '"' : '') + ' (a dialog, toast or overlay is on top: close it or wait for it to go, then act again)', x, y };
          }
        }
        return { x, y, tag: this.tagName };
      }`, arguments: [{ value: hitCheck }],
    }, at);
    const v = r.result.value;
    if (v.error) throw new ElementError(`${target}: ${v.error}`, v.error === 'disabled' ? 'permanent' : 'transient');

    // What a box model means depends on which debuggee measured it, not on the frame's kind:
    // the tab session reports top-level coordinates even for nested same-origin frames, while a
    // frame target reports coordinates relative to that target's own root frame.
    const off = frame.targetKey === 'tab' || !frame.targetKey ? { x: 0, y: 0 } : (frame.targetOffset || frame.offset || { x: 0, y: 0 });
    const box = await this.cdp('DOM.getBoxModel', { objectId }, at).catch(() => null);
    const q = box?.model?.content;
    if (q) {
      const cx = (q[0] + q[2] + q[4] + q[6]) / 4, cy = (q[1] + q[3] + q[5] + q[7]) / 4;
      return { ...v, x: cx + off.x, y: cy + off.y, frame };
    }
    // No box model: fall back to the frame-local rect plus where the frame itself sits.
    const fallback = frame.kind === 'top' ? { x: 0, y: 0 } : (frame.offset || { x: 0, y: 0 });
    return { ...v, x: v.x + fallback.x, y: v.y + fallback.y, frame };
  }

  // ---------- actions ----------

  async click(target, { button = 'left', clickCount = 1, modifiers = 0, timeout = 10000 } = {}) {
    if (typeof target === 'number' && typeof arguments[1] === 'number') return this.clickAt(target, arguments[1]);
    const { x, y } = await this.#retry(() => this.#actionPoint(target), timeout);
    await this.status(`click ${short(target)}`);
    await this.#mouse('mouseMoved', x, y, { button: 'none', modifiers });
    await this.#mouse('mousePressed', x, y, { button, clickCount, modifiers });
    await this.#mouse('mouseReleased', x, y, { button, clickCount, modifiers });
    return { x, y };
  }

  dblclick(target, opts = {}) { return this.click(target, { ...opts, clickCount: 2 }); }

  async clickAt(x, y) {
    await this.#mouse('mouseMoved', x, y, { button: 'none' });
    await this.#mouse('mousePressed', x, y, { button: 'left', clickCount: 1 });
    await this.#mouse('mouseReleased', x, y, { button: 'left', clickCount: 1 });
  }

  async hover(target, { timeout = 10000 } = {}) {
    const { x, y } = await this.#retry(() => this.#actionPoint(target, { hitCheck: false }), timeout);
    await this.#mouse('mouseMoved', x, y, { button: 'none' });
    return { x, y };
  }

  #mouse(type, x, y, { button = 'left', clickCount = 0, modifiers = 0 } = {}) {
    const k = this.inputScale;
    return this.cdp('Input.dispatchMouseEvent', { type, x: x * k, y: y * k, button, clickCount, modifiers });
  }

  /**
   * Make the page see a width × height screen (CSS px), like Playwright's viewport. The window is
   * left alone: the page is laid out at that size whatever the window, and screenshots and
   * recordings capture all of it (2026-10-29, Edge 155: a 669×407 tab area recorded 1792×848
   * whole, 2× on retina) — while the tab is behind: the window's front tab is recorded at the
   * window's real size, cropped, which is why the agent window keeps a blank tab in front.
   * Applies to every tab of this session, including ones opened later.
   * `fitWindow: true` also grows the agent window to hold it; `shrink: true` draws it scaled into
   * the tab area and scales input to match. Neither is needed for screenshots or recordings.
   * Returns { width, height, dpr, scale, tabArea: [w, h] }.
   */
  async setViewport(width, height, { dpr = 1, fitWindow = false, shrink = false } = {}) {
    if (width && typeof width === 'object') return this.setViewport(width.width, width.height, width);
    width = Math.round(Number(width)); height = Math.round(Number(height));
    if (!(width > 0 && height > 0)) throw new Error(`setViewport needs a width and a height, got ${width}×${height}`);
    let area = await this.#tabArea();
    if (fitWindow && (area.width < width || area.height < height)) area = await this.fitWindow(width, height);
    const scale = shrink ? Math.min(area.width / width, area.height / height, 1) : 1;
    this.viewport = { width, height, dpr, scale };
    for (const tabId of this.enabledTabs) await this.#applyViewport(tabId);
    return { ...this.viewport, tabArea: [area.width, area.height] };
  }

  /** Back to the real tab area: no emulated screen size, input unscaled. */
  async clearViewport() {
    this.viewport = null;
    this.inputScale = 1;
    for (const tabId of this.enabledTabs) await this.cdp('Emulation.clearDeviceMetricsOverride', {}, { tabId }).catch(() => {});
  }

  /**
   * Grow (never shrink) the window this session draws in until its tab area is at least
   * width × height CSS px, as far as the screen allows. It is resized in place: no focus, no
   * raising. Returns the tab area it ended with. Sessions placed in the user's own window
   * (placement 'group') leave that window alone.
   */
  async fitWindow(width, height) {
    const area = await this.#tabArea();
    if (this.placement === 'group' || (area.width >= width && area.height >= height)) return area;
    const w = await this.call('window.get');
    if (w.state !== 'normal') return area;           // minimized / maximized / fullscreen: leave it
    const scr = await this.evaluate('({ l: screen.availLeft ?? 0, t: screen.availTop ?? 0, w: screen.availWidth, h: screen.availHeight })');
    // Stop short of the whole screen: a window exactly the screen's size becomes 'maximized'
    // (2026-10-29, Edge on macOS), and a maximized window is not resized again.
    const nw = Math.min(Math.max(w.width, w.width - area.width + width), scr.w - 16);
    const nh = Math.min(Math.max(w.height, w.height - area.height + height), scr.h - 16);
    if (nw === w.width && nh === w.height) return area;
    const left = Math.max(scr.l, Math.min(w.left, scr.l + scr.w - nw));
    const top = Math.max(scr.t, Math.min(w.top, scr.t + scr.h - nh));
    await this.call('window.setBounds', { left, top, width: nw, height: nh });
    // A window behind others is resized at once, but a tab that is not being painted keeps
    // reporting its old size until it is (2026-10-29: innerWidth stayed 998 for 3 s after the
    // window grew; a new tab, a screenshot or a recording sees the new size). So wait a little,
    // then trust the window: the tab area is the window less the browser's own bars.
    for (let i = 0; i < 10; i++) {
      await sleep(50);
      const now = await this.#tabArea();
      if (now.width !== area.width || now.height !== area.height) return now;
    }
    return { width: nw - (w.width - area.width), height: nh - (w.height - area.height), estimated: true };
  }

  /** The real tab area in CSS px, measured without any emulated screen size. */
  async #tabArea() {
    if (this.viewport) await this.cdp('Emulation.clearDeviceMetricsOverride').catch(() => {});
    const [width, height] = await this.evaluate('[innerWidth, innerHeight]');
    if (this.viewport) await this.#applyViewport(this.tabId);
    return { width, height };
  }

  async #applyViewport(tabId) {
    const v = this.viewport;
    const params = { width: v.width, height: v.height, deviceScaleFactor: v.dpr, mobile: false };
    if (v.scale < 1) params.scale = v.scale;
    await this.cdp('Emulation.setDeviceMetricsOverride', params, { tabId });
    this.inputScale = v.scale;
  }

  /** 화면 크기 흉내에 scale 을 걸었을 때 그 값을 준다. 클릭 · 이동 · 휠 · 끌기 좌표가 CSS 좌표 그대로 맞는다. */
  setInputScale(scale = 1) {
    this.inputScale = Number(scale) > 0 ? Number(scale) : 1;
    return { inputScale: this.inputScale };
  }

  async #focusAndSelect(target) {
    const { objectId, frame } = await this.#resolve(target);
    const at = this.#frameCall(frame);
    // DOM.focus goes through the browser rather than page script, so it also focuses the chain
    // of frames the element sits in — which element.focus() cannot do from inside a subframe.
    await this.cdp('DOM.focus', { objectId }, at).catch(() => {});
    const r = await this.cdp('Runtime.callFunctionOn', {
      objectId, returnByValue: true, functionDeclaration: `function(){
        // document.activeElement reports the shadow host, so descend to the real focused node.
        const deepActive = () => { let a = document.activeElement; while (a && a.shadowRoot && a.shadowRoot.activeElement) a = a.shadowRoot.activeElement; return a; };
        if (deepActive() !== this) this.focus();
        if (typeof this.select === 'function' && !/^(checkbox|radio|file|button|submit|range|color)$/i.test(this.type || '')) { try { this.select(); } catch (e) {} }
        else if (this.isContentEditable) { const s = getSelection(); s.selectAllChildren(this); }
        const a = deepActive();
        return { tag: this.tagName, type: this.type || '', editable: this.isContentEditable, focused: a === this, active: a ? a.tagName + (a.id ? '#' + a.id : '') : 'none', docFocused: document.hasFocus() };
      }`,
    }, at);
    if (r.exceptionDetails) throw new Error(`focus failed: ${r.exceptionDetails.text}`);
    return { ...r.result.value, frame };
  }

  /** Replace the element's value with text, firing real input events (works with React/Vue). */
  async fill(target, text, { timeout = 10000 } = {}) {
    const point = await this.#retry(() => this.#actionPoint(target, { hitCheck: false }), timeout);
    await this.status(`fill ${short(target)}`);
    let info = await this.#focusAndSelect(target);
    if (!info.focused) {
      // Inside a nested or out-of-process frame, focus() alone does not always take: the whole
      // chain of frames has to be focused. A real click does that the way a user would.
      await this.#mouse('mouseMoved', point.x, point.y, { button: 'none' });
      await this.#mouse('mousePressed', point.x, point.y, { button: 'left', clickCount: 1 });
      await this.#mouse('mouseReleased', point.x, point.y, { button: 'left', clickCount: 1 });
      info = await this.#focusAndSelect(target);
    }
    if (!info.focused) throw new ElementError(`${target}: could not focus (frame ${info.frame?.kind} ${info.frame?.url || ''}, active element ${info.active}, document focused ${info.docFocused})`, 'permanent');
    const nonText = /^(date|datetime-local|time|month|week|number|range|color)$/i.test(info.type) || info.tag === 'SELECT';
    if (!nonText) {
      await this.cdp('Input.insertText', { text: String(text) });
      const value = await this.#withElement(target, 'function(){ return this.isContentEditable ? this.textContent : this.value }');
      if (value === String(text)) return;
    }
    // fallback: native setter + synthetic events (also the path for date/number inputs)
    await this.#withElement(target, `function(v){
      const proto = this.tagName === 'TEXTAREA' ? HTMLTextAreaElement.prototype : this.tagName === 'SELECT' ? HTMLSelectElement.prototype : HTMLInputElement.prototype;
      const setter = Object.getOwnPropertyDescriptor(proto, 'value')?.set;
      if (this.isContentEditable) this.textContent = v; else if (setter) setter.call(this, v); else this.value = v;
      this.dispatchEvent(new Event('input', { bubbles: true })); this.dispatchEvent(new Event('change', { bubbles: true }));
    }`, [String(text)]);
  }

  /** Type into whatever is focused (call click/fill first). */
  async type(text, { delay = 0 } = {}) {
    if (!delay) return this.cdp('Input.insertText', { text: String(text) });
    for (const ch of String(text)) { await this.cdp('Input.insertText', { text: ch }); await sleep(delay); }
  }

  /** press('Enter') on whatever is focused, or press('#search', 'Enter') to focus it first. */
  async press(comboOrTarget, maybeCombo) {
    if (maybeCombo !== undefined) { await this.focus(comboOrTarget); return this.keyboard.press(maybeCombo); }
    return this.keyboard.press(comboOrTarget);
  }

  /** Move focus to an element without clicking it. */
  async focus(target, { timeout = 10000 } = {}) {
    const info = await this.#retry(() => this.#focusAndSelect(target), timeout);
    if (!info.focused) throw new ElementError(`${target}: could not focus (active element ${info.active})`, 'permanent');
    return info;
  }

  /** Low-level keyboard: hold modifiers, send raw keys, insert or paste text. */
  get keyboard() {
    const dispatch = (params) => this.cdp('Input.dispatchKeyEvent', params);
    const self = this;
    return {
      async down(combo) {
        const k = parseKey(combo);
        await dispatch({ type: k.text ? 'keyDown' : 'rawKeyDown', key: k.key, code: k.code, windowsVirtualKeyCode: k.keyCode, nativeVirtualKeyCode: k.keyCode, modifiers: k.modifiers, text: k.text, unmodifiedText: k.text, commands: k.commands });
      },
      async up(combo) {
        const k = parseKey(combo);
        await dispatch({ type: 'keyUp', key: k.key, code: k.code, windowsVirtualKeyCode: k.keyCode, nativeVirtualKeyCode: k.keyCode, modifiers: k.modifiers });
      },
      async press(combo) { await this.down(combo); await this.up(combo); },
      insertText(text) { return self.cdp('Input.insertText', { text: String(text) }); },
      /** A real paste event carrying `text`, for editors that read the clipboard rather than keys. */
      async paste(text) {
        const r = await self.cdp('Runtime.evaluate', {
          returnByValue: true, awaitPromise: true,
          expression: `(() => {
            const el = (() => { let a = document.activeElement; while (a && a.shadowRoot && a.shadowRoot.activeElement) a = a.shadowRoot.activeElement; return a; })();
            if (!el) return 'no focused element';
            const dt = new DataTransfer();
            dt.setData('text/plain', ${JSON.stringify(String(text))});
            const ev = new ClipboardEvent('paste', { bubbles: true, cancelable: true, clipboardData: dt });
            const handled = !el.dispatchEvent(ev);
            if (!handled) {
              if (typeof el.setRangeText === 'function') { el.setRangeText(${JSON.stringify(String(text))}, el.selectionStart ?? el.value.length, el.selectionEnd ?? el.value.length, 'end'); }
              else if (el.isContentEditable) { document.execCommand('insertText', false, ${JSON.stringify(String(text))}); }
              el.dispatchEvent(new Event('input', { bubbles: true }));
            }
            return 'ok';
          })()`,
        });
        if (r.result.value !== 'ok') throw new Error(`paste failed: ${r.result.value}`);
      },
    };
  }

  /** Low-level mouse, in top-level viewport coordinates. The pointer keeps its position
   *  between calls, so move() then down() acts where you moved to. */
  get mouse() {
    if (this.mouseApi) return this.mouseApi;
    const self = this;
    const last = (this.mouseAt ??= { x: 0, y: 0 });
    this.mouseApi = {
      async move(x, y, { steps = 1, button = 'none' } = {}) {
        const from = { x: last.x, y: last.y };
        for (let i = 1; i <= steps; i++) {
          await self.#mouse('mouseMoved', from.x + ((x - from.x) * i) / steps, from.y + ((y - from.y) * i) / steps, { button });
        }
        last.x = x; last.y = y;
      },
      async down({ button = 'left', clickCount = 1 } = {}) { await self.#mouse('mousePressed', last.x, last.y, { button, clickCount }); },
      async up({ button = 'left', clickCount = 1 } = {}) { await self.#mouse('mouseReleased', last.x, last.y, { button, clickCount }); },
      async click(x, y, { button = 'left', clickCount = 1 } = {}) {
        await this.move(x, y);
        await this.down({ button, clickCount });
        await this.up({ button, clickCount });
      },
      wheel(deltaX, deltaY) { return self.cdp('Input.dispatchMouseEvent', { type: 'mouseWheel', x: last.x * self.inputScale, y: last.y * self.inputScale, deltaX, deltaY }); },
      position() { return { ...last }; },
    };
    return this.mouseApi;
  }

  /** select('#color', 'b') or select('#color', ['a','b']) — matches option value, then label. */
  async select(target, values) {
    const wanted = [].concat(values).map(String);
    const picked = await this.#withElement(target, `function(wanted){
      if (this.tagName !== 'SELECT') throw new Error('not a <select>');
      const picked = [];
      for (const o of this.options) { const hit = wanted.includes(o.value) || wanted.includes(o.label) || wanted.includes(o.text.trim()); o.selected = hit; if (hit) picked.push(o.value); if (hit && !this.multiple) break; }
      this.dispatchEvent(new Event('input', { bubbles: true })); this.dispatchEvent(new Event('change', { bubbles: true }));
      return picked;
    }`, [wanted]);
    if (!picked.length) throw new ElementError(`${target}: no option matched ${wanted.join(', ')}`, 'permanent');
    return picked;
  }

  async check(target) { return this.#setChecked(target, true); }
  async uncheck(target) { return this.#setChecked(target, false); }

  async #setChecked(target, state) {
    // A native input says `checked`; a custom one (button[role=checkbox], Radix and the like) only
    // says aria-checked, and reading `checked` there is always false: the click worked and this
    // reported that it had not (2026-11-24, three of six runs; clicking again unchecked the box).
    const read = `function(){
      if (this.matches('input[type=checkbox],input[type=radio]')) return this.checked;
      const a = this.getAttribute('aria-checked');
      return a !== null ? a === 'true' : !!this.checked;
    }`;
    if ((await this.#withElement(target, read)) === state) return;
    await this.click(target);
    // Frameworks update the attribute on their next render, not inside the click.
    for (const deadline = Date.now() + 1000; ;) {
      if ((await this.#withElement(target, read)) === state) return;
      if (Date.now() > deadline) break;
      await new Promise((r) => setTimeout(r, 50));
    }
    throw new ElementError(`${target}: click did not change checked state`, 'permanent');
  }

  async scroll(targetOrDelta, { x = 0, y = 400 } = {}) {
    if (targetOrDelta && typeof targetOrDelta === 'object' && !targetOrDelta.objectId) ({ x = 0, y = 400 } = targetOrDelta);
    else if (targetOrDelta) {
      const { objectId, frame } = await this.#resolve(targetOrDelta);
      await this.cdp('DOM.scrollIntoViewIfNeeded', { objectId }, this.#frameCall(frame));
      return;
    }
    await this.cdp('Input.dispatchMouseEvent', { type: 'mouseWheel', x: 10, y: 10, deltaX: x, deltaY: y });
  }

  /** setInputFiles('#file', ['/abs/path.pdf']) — for a visible <input type=file>. */
  async setInputFiles(target, files) {
    const { objectId, frame } = await this.#resolve(target);
    await this.cdp('DOM.setFileInputFiles', { objectId, files: [].concat(files) }, this.#frameCall(frame));
  }

  // ---------- drag and drop ----------

  /**
   * Real mouse-driven drag. Chrome's own drag controller runs, so HTML5 dataTransfer,
   * sortable lists and pointer-event libraries all see what they expect.
   * `intercept: true` additionally captures the drag payload and replays it as explicit
   * drag events, which is what you want when the drop target inspects dataTransfer.
   */
  async dragAndDrop(source, target, { steps = 10, hold = 80, settle = 120, intercept = false, timeout = 10000, sourceOffset, targetOffset } = {}) {
    const a = await this.#retry(() => this.#actionPoint(source, { hitCheck: false }), timeout);
    const b = await this.#retry(() => this.#actionPoint(target, { hitCheck: false }), timeout);
    // Sortable lists decide "before or after" from where inside the target you release, so
    // aiming at the exact centre is often ambiguous; offsets let the caller pick a side.
    if (sourceOffset) { a.x += sourceOffset.dx || 0; a.y += sourceOffset.dy || 0; }
    if (targetOffset) { b.x += targetOffset.dx || 0; b.y += targetOffset.dy || 0; }
    await this.status(`drag ${short(source)} → ${short(target)}`);
    let payload = null;
    const onIntercept = (p) => { payload = p.data; };
    if (intercept) { this.on('Input.dragIntercepted', onIntercept); await this.cdp('Input.setInterceptDrags', { enabled: true }); }
    try {
      await this.#mouse('mouseMoved', a.x, a.y, { button: 'none' });
      await this.#mouse('mousePressed', a.x, a.y, { button: 'left', clickCount: 1 });
      await sleep(hold);
      // Several intermediate moves: sortable libraries need movement to start a drag and to
      // compute the insertion point, and a single jump is often ignored entirely.
      for (let i = 1; i <= steps; i++) {
        const x = a.x + ((b.x - a.x) * i) / steps;
        const y = a.y + ((b.y - a.y) * i) / steps;
        await this.#mouse('mouseMoved', x, y, { button: 'left' });
        if (intercept && payload) break;
        await sleep(Math.max(8, Math.round(settle / steps)));
      }
      if (intercept) {
        if (!payload) throw new Error('drag was not intercepted (the source may not be draggable)');
        for (const type of ['dragEnter', 'dragOver', 'drop']) {
          await this.cdp('Input.dispatchDragEvent', { type, x: b.x * this.inputScale, y: b.y * this.inputScale, data: payload });
          await sleep(60);
        }
      }
      await sleep(settle);
      await this.#mouse('mouseReleased', b.x, b.y, { button: 'left', clickCount: 1 });
      await sleep(settle);
    } finally {
      if (intercept) { this.off('Input.dragIntercepted', onIntercept); await this.cdp('Input.setInterceptDrags', { enabled: false }).catch(() => {}); }
    }
    return { from: { x: a.x, y: a.y }, to: { x: b.x, y: b.y }, payload: payload && { items: payload.items?.map((i) => i.mimeType), files: payload.files } };
  }

  /** Drop files from disk onto an element, the way a user dragging from Finder would. */
  async dropFiles(target, files, { timeout = 10000 } = {}) {
    const b = await this.#retry(() => this.#actionPoint(target, { hitCheck: false }), timeout);
    const data = { items: [], files: [].concat(files), dragOperationsMask: 1 };
    for (const type of ['dragEnter', 'dragOver', 'drop']) {
      await this.cdp('Input.dispatchDragEvent', { type, x: b.x * this.inputScale, y: b.y * this.inputScale, data });
      await sleep(60);
    }
    return { at: { x: b.x, y: b.y }, files: data.files };
  }

  /** Last-resort fallback: synthesize HTML5 drag events in the page (no real mouse involved). */
  async dragAndDropSynthetic(source, target, { types = { 'text/plain': '' } } = {}) {
    const src = await this.#resolve(source);
    const dst = await this.#resolve(target);
    if (src.frame !== dst.frame) throw new Error('synthetic drag needs both elements in the same frame');
    const r = await this.cdp('Runtime.callFunctionOn', {
      objectId: src.objectId, returnByValue: true, awaitPromise: true,
      functionDeclaration: `function(dstSelectorHolder, types){
        const dt = new DataTransfer();
        for (const [k, v] of Object.entries(types)) dt.setData(k, v);
        const dst = dstSelectorHolder;
        this.dispatchEvent(new DragEvent('dragstart', { bubbles: true, cancelable: true, dataTransfer: dt }));
        dst.dispatchEvent(new DragEvent('dragenter', { bubbles: true, cancelable: true, dataTransfer: dt }));
        dst.dispatchEvent(new DragEvent('dragover', { bubbles: true, cancelable: true, dataTransfer: dt }));
        dst.dispatchEvent(new DragEvent('drop', { bubbles: true, cancelable: true, dataTransfer: dt }));
        this.dispatchEvent(new DragEvent('dragend', { bubbles: true, cancelable: true, dataTransfer: dt }));
        return true;
      }`,
      arguments: [{ objectId: dst.objectId }, { value: types }],
    }, this.#frameCall(src.frame));
    if (r.exceptionDetails) throw new Error(`synthetic drag failed: ${r.exceptionDetails.text}`);
    return true;
  }

  // ---------- waits ----------

  async #retry(fn, timeout, interval = 100) {
    const deadline = Date.now() + timeout;
    let last;
    for (;;) {
      try { return await fn(); } catch (e) {
        last = e;
        if (e instanceof ElementError && e.kind === 'permanent') throw e;
        if (Date.now() > deadline) throw e;
        await sleep(interval);
      }
    }
  }

  /** waitFor('#late') | waitFor('text=Done', { state: 'hidden' }) — states: visible (default), attached, hidden, detached */
  async waitFor(target, { state = 'visible', timeout = 15000 } = {}) {
    const deadline = Date.now() + timeout;
    for (;;) {
      let present = false, visible = false;
      try {
        const v = await this.#withElement(target, `function(){ const r = this.getBoundingClientRect(); const st = getComputedStyle(this); return { visible: r.width > 0 && r.height > 0 && st.visibility !== 'hidden' && st.display !== 'none' } }`);
        present = true; visible = v.visible;
      } catch (e) { if (!(e instanceof ElementError)) throw e; }
      if (state === 'attached' && present) return true;
      if (state === 'visible' && visible) return true;
      if (state === 'hidden' && (!present || !visible)) return true;
      if (state === 'detached' && !present) return true;
      if (Date.now() > deadline) throw new ElementError(`waitFor(${target}, ${state}) timed out after ${timeout}ms`, 'transient');
      await sleep(100);
    }
  }

  async waitForFunction(expression, { timeout = 15000, interval = 100 } = {}) {
    const deadline = Date.now() + timeout;
    for (;;) {
      const v = await this.evaluate(expression);
      if (v) return v;
      if (Date.now() > deadline) throw new Error(`waitForFunction timed out after ${timeout}ms`);
      await sleep(interval);
    }
  }

  async waitForURL(pattern, { timeout = 15000 } = {}) {
    const test = pattern instanceof RegExp ? (u) => pattern.test(u) : (u) => u.includes(pattern);
    const deadline = Date.now() + timeout;
    for (;;) {
      const u = await this.url();
      if (test(u)) return u;
      if (Date.now() > deadline) throw new Error(`waitForURL(${pattern}) timed out; current ${u}`);
      await sleep(100);
    }
  }

  async waitForLoad({ timeout = 30000 } = {}) {
    return this.waitForFunction('document.readyState === "complete"', { timeout });
  }

  async waitForNetworkIdle({ idle = 500, timeout = 30000 } = {}) {
    const deadline = Date.now() + timeout;
    let quietSince = null;
    for (;;) {
      const n = this.#inflightCount(this.tabId);
      if (n === 0) { quietSince ??= Date.now(); if (Date.now() - quietSince >= idle) return; } else quietSince = null;
      if (Date.now() > deadline) throw new Error(`waitForNetworkIdle timed out (${n} requests in flight)`);
      await sleep(50);
    }
  }

  async waitForDialog({ timeout = 15000 } = {}) {
    return withTimeout(new Promise((r) => this.once('dialog', r)), timeout, 'no dialog appeared');
  }

  // ---------- recording ----------

  /**
   * Start filming this tab. `dir` is a working folder (it holds the video while it is being
   * written, and is removed by stopRecording). The video is encoded as it is filmed, so nothing
   * piles up on disk however long it runs. Frames are at most `width` × `height` (default
   * 1920×1080; the page's own size when that is smaller — `setViewport(1920, 1080)` first for a
   * full-size video, or a phone size for a mobile one), at most `fps` a second (default 30), and
   * only while the page changes. The daemon owns the recording, so a later invocation can stop it.
   */
  async startRecording(dir, { width, height, fps, crf } = {}) {
    if (this.relay.isDaemon) return this.call('record.start', { tabId: this.tabId, dir, width, height, fps, crf });
    this.recorder = new Recorder(this, { dir, width, height, fps, crf });
    await this.recorder.start();
    return { started: true };
  }

  /**
   * Stop filming and write the video to `outMp4` (absolute path). Returns { frames, received,
   * dropped, seconds, fps, width, height, t0, tEnd, pauses, visibility, events, mp4, bytes }: `t0` and `tEnd`
   * are when second 0 and the end of the video were (epoch seconds), `events` the address changes
   * and frame-size changes on the way. Quick, whatever the length. On a very slow disk it returns
   * after `wait` ms with `encoding: true`; `waitForRecording(outMp4)` then waits for the file.
   */
  async stopRecording(outMp4, { wait = 100000 } = {}) {
    if (this.relay.isDaemon) {
      const r = await this.call('record.stop', { tabId: this.tabId, out: outMp4, wait }, { timeout: wait + 20000 });
      if (r?.encoding) console.error(`note: ${outMp4} is still being written. \`await s.waitForRecording('${outMp4}')\` waits for it.`);
      return r;
    }
    const r = this.recorder;
    this.recorder = null;
    return r ? r.stop(outMp4) : null;
  }

  /**
   * Keep at most `fps` frames a second from now on (1–60). A page with a spinner sends frames all
   * the time and costs CPU for each one kept: drop to 1–5 while only waiting, back to 30 to show something.
   */
  setRecordingFps(fps) {
    if (this.relay.isDaemon) return this.call('record.fps', { tabId: this.tabId, fps });
    if (!this.recorder) throw new Error('not recording this tab');
    return this.recorder.setFps(fps);
  }

  /** Stop filming until resumeRecording(). The time in between is left out of the video; nothing runs meanwhile. */
  pauseRecording() {
    if (this.relay.isDaemon) return this.call('record.pause', { tabId: this.tabId });
    if (!this.recorder) throw new Error('not recording this tab');
    return this.recorder.pause();
  }

  /** Film again after pauseRecording(). */
  resumeRecording() {
    if (this.relay.isDaemon) return this.call('record.resume', { tabId: this.tabId });
    if (!this.recorder) throw new Error('not recording this tab');
    return this.recorder.unpause();
  }

  /** Save what the recording shows right now (its latest frame) as a JPEG at `path`. Returns { path, width, height }. */
  recordingFrame(path) {
    if (this.relay.isDaemon) return this.call('record.frame', { tabId: this.tabId, out: path });
    if (!this.recorder) throw new Error('not recording this tab');
    return this.recorder.frameTo(path);
  }

  /** Whether the video of `stopRecording(outMp4)` is written: the same result, `encoding: true` while it is not. */
  recordingStatus(outMp4) { return this.call('record.status', { out: outMp4 }); }

  /** Wait until that video is finished, up to `timeout` ms (default 30 minutes). Throws if the encoding failed. */
  async waitForRecording(outMp4, { timeout = 30 * 60 * 1000 } = {}) {
    const deadline = Date.now() + timeout;
    for (;;) {
      const left = deadline - Date.now();
      const r = await this.call('record.status', { out: outMp4, wait: Math.max(0, Math.min(left, 25000)) }, { timeout: 45000 });
      if (r.error) throw new Error(`could not write ${outMp4}: ${r.error}`);
      if (!r.encoding) return r;
      if (left <= 0) throw new Error(`${outMp4} is still being written after ${timeout} ms`);
    }
  }

  /** Minimizing is free; un-minimizing takes the user's focus, so it needs `allowFocus`. */
  async setWindowState(state, { allowFocus = false } = {}) {
    return this.call('window.setState', { state, allowFocus });
  }
}

// ---------- helpers ----------

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const short = (t) => String(t).slice(0, 40);
const hostOf = (url) => { try { return new URL(url).host || url; } catch { return url; } };
function withTimeout(promise, ms, message) {
  let timer;
  return Promise.race([promise, new Promise((_, rej) => { timer = setTimeout(() => rej(new Error(message)), ms); })]).finally(() => clearTimeout(timer));
}

/**
 * Walks the DOM including open shadow roots. Everything the selector helpers see goes through
 * this, so a control inside a web component is found the same way as one in the light DOM.
 * Closed shadow roots are invisible to page JavaScript; reach those through a snapshot ref.
 */
const DEEP_PRELUDE = `
  // Our own status overlay lives in the page and shows the selector being acted on, so it
  // would otherwise match the very text we are searching for. It is never a target.
  const __ours = (el) => !!(el && el.closest && el.closest('[data-parallel-browser]'));
  const __all = (root) => {
    const out = [];
    const visit = (node) => {
      const els = node.querySelectorAll ? node.querySelectorAll('*') : [];
      for (const el of els) { if (__ours(el)) continue; out.push(el); if (el.shadowRoot) visit(el.shadowRoot); }
    };
    visit(root || document);
    return out;
  };
  const __deepQuery = (root, sel) => {
    const direct = root.querySelector ? root.querySelector(sel) : null;
    if (direct && !__ours(direct)) return direct;
    for (const el of __all(root)) { try { if (el.matches(sel)) return el; } catch (e) { return null; } }
    return null;
  };
  const __deepQueryAll = (root, sel) => {
    const out = new Set();
    if (root.querySelectorAll) for (const el of root.querySelectorAll(sel)) if (!__ours(el)) out.add(el);
    for (const el of __all(root)) { try { if (el.matches(sel)) out.add(el); } catch (e) { /* bad selector */ } }
    return [...out];
  };
`;

/** Builds the page-side expression for one selector. `all` returns every match, not the first. */
function selectorExpr(t, { all = false } = {}) {
  const one =
    t.startsWith('text=') ? findByTextExpr(t.slice(5))
      : t.startsWith('xpath=') ? `document.evaluate(${JSON.stringify(t.slice(6))}, document, null, 9, null).singleNodeValue`
        : t.startsWith('css=') ? findByCssExpr(t.slice(4))
          : t.startsWith('role=') ? findByRoleExpr(t.slice(5))
            : t.startsWith('label=') ? findByLabelExpr(t.slice(6))
              : findByCssExpr(t);
  if (!all) return one;
  const many =
    t.startsWith('text=') ? findByTextExpr(t.slice(5), true)
      : t.startsWith('xpath=') ? `(() => { const r = document.evaluate(${JSON.stringify(t.slice(6))}, document, null, 7, null); return Array.from({ length: r.snapshotLength }, (_, i) => r.snapshotItem(i)); })()`
        : t.startsWith('css=') ? findByCssExpr(t.slice(4), true)
          : t.startsWith('role=') ? findByRoleExpr(t.slice(5), true)
            : t.startsWith('label=') ? `(() => { const e = ${findByLabelExpr(t.slice(6))}; return e ? [e] : []; })()`
              : findByCssExpr(t, true);
  return many;
}

/** CSS with optional `>>>` shadow-piercing combinators: 'my-app >>> .row button'. */
function findByCssExpr(selector, all = false) {
  return `(() => {
    ${DEEP_PRELUDE}
    const parts = ${JSON.stringify(selector)}.split('>>>').map((p) => p.trim()).filter(Boolean);
    let roots = [document];
    for (let i = 0; i < parts.length; i++) {
      const hits = [];
      for (const root of roots) hits.push(...__deepQueryAll(root, parts[i]));
      if (!hits.length) return ${all ? '[]' : 'null'};
      if (i === parts.length - 1) return ${all ? '[...new Set(hits)]' : 'hits[0]'};
      roots = hits.map((el) => el.shadowRoot || el);
    }
    return ${all ? '[]' : 'null'};
  })()`;
}

/**
 * Element whose visible text matches. A wrapper and the control inside it usually carry the
 * same text, and clicking the wrapper's centre can miss the control entirely, so only the
 * innermost matches are considered; then exact text wins, then an interactive element.
 */
function findByTextExpr(text, all = false) {
  return `(() => {
    ${DEEP_PRELUDE}
    const want = ${JSON.stringify(text)}.trim(); const norm = (s) => (s || '').replace(/\\s+/g, ' ').trim();
    const vis = (el) => { const r = el.getBoundingClientRect(); return r.width > 0 && r.height > 0; };
    const textOf = (el) => norm(el.innerText ?? el.textContent);
    const alt = (el) => [norm(el.value), norm(el.getAttribute('aria-label')), norm(el.placeholder), norm(el.title)];
    const matches = [];
    for (const el of __all(document)) {
      if (/^(SCRIPT|STYLE|NOSCRIPT|TEMPLATE|HEAD|LINK|META)$/.test(el.tagName)) continue;
      if (!vis(el)) continue;
      if (textOf(el).includes(want) || alt(el).some((v) => v.includes(want))) matches.push(el);
    }
    if (!matches.length) return null;
    const holds = (a, b) => a.contains(b) || (a.shadowRoot && a.shadowRoot.contains(b));
    const innermost = matches.filter((el) => !matches.some((o) => o !== el && holds(el, o)));
    const pool = innermost.length ? innermost : matches;
    const exact = pool.filter((el) => textOf(el) === want || alt(el).some((v) => v === want));
    const finalPool = exact.length ? exact : pool;
    const INTERACTIVE = 'button, a[href], [role=button], [role=link], input, select, textarea, label, summary, [onclick], [tabindex]';
    const CONTROL = 'button, a[href], [role=button], [role=link], label, summary, [onclick]';
    // a matched text node inside a control resolves to the control itself
    const lift = (e) => e.closest(CONTROL) || e;
    ${all
      ? 'return [...new Set(finalPool.map(lift))];'
      : `const el = finalPool.find((e) => e.matches(INTERACTIVE)) || finalPool[0];
    return lift(el);`}
  })()`;
}

function findByRoleExpr(spec, all = false) {
  const m = spec.match(/^([a-z]+)(?:\[name=(?:"([^"]*)"|'([^']*)'|([^\]]*))\])?$/i);
  if (!m) throw new Error(`bad role selector: ${spec}`);
  const role = m[1].toLowerCase();
  const name = m[2] ?? m[3] ?? m[4] ?? null;
  const implicit = {
    button: 'button, input[type=button], input[type=submit], input[type=reset], [role=button]',
    link: 'a[href], [role=link]',
    textbox: 'input:not([type]), input[type=text], input[type=email], input[type=password], input[type=search], input[type=url], input[type=tel], input[type=number], textarea, [role=textbox], [contenteditable=true]',
    checkbox: 'input[type=checkbox], [role=checkbox]',
    radio: 'input[type=radio], [role=radio]',
    combobox: 'select, [role=combobox]',
    heading: 'h1,h2,h3,h4,h5,h6,[role=heading]',
    tab: '[role=tab]', menuitem: '[role=menuitem]', option: 'option,[role=option]', img: 'img,[role=img]',
  }[role] || `[role=${role}]`;
  return `(() => {
    ${DEEP_PRELUDE}
    const want = ${JSON.stringify(name)}; const norm = (s) => (s || '').replace(/\\s+/g, ' ').trim();
    const accName = (el) => norm(el.getAttribute('aria-label') || (el.labels && [...el.labels].map(l => l.innerText).join(' ')) || el.innerText || el.value || el.alt || el.title || el.placeholder);
    const els = __deepQueryAll(document, ${JSON.stringify(implicit)}).filter(el => { const r = el.getBoundingClientRect(); return r.width > 0 && r.height > 0; });
    ${all
      ? `if (want === null) return els;
    const exact = els.filter(el => accName(el) === want);
    return exact.length ? exact : els.filter(el => accName(el).includes(want));`
      : `if (want === null) return els[0] || null;
    return els.find(el => accName(el) === want) || els.find(el => accName(el).includes(want)) || null;`}
  })()`;
}

function findByLabelExpr(label) {
  return `(() => {
    ${DEEP_PRELUDE}
    const want = ${JSON.stringify(label)}.trim(); const norm = (s) => (s || '').replace(/\\s+/g, ' ').trim();
    for (const l of __deepQueryAll(document, 'label')) { if (norm(l.innerText).includes(want) && l.control) return l.control; }
    const esc = want.replace(/"/g, '\\\\"');
    return __deepQuery(document, '[aria-label="' + esc + '"]') || __deepQuery(document, '[placeholder="' + esc + '"]');
  })()`;
}
