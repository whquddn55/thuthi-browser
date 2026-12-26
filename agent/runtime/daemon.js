// The daemon of the parallel-browser plugin, inside the browser's own bridge
// process: multiplexes any number of CLI clients over a local socket (JSON lines).
// Recording runs here so start/stop can span separate CLI invocations.
//
// What differs from the plugin: the browser is reached in-process (relay.js), the
// socket is a Unix socket or named pipe of this user instead of a TCP port, and
// nothing updates or restarts itself: it comes and goes with the browser.
//
//   PB_OWNER_GRACE_MS (default 0)  extra time a session outlives its last owner process (it is noticed within 5 s)
import { connect, createServer } from 'node:net';
import { appendFileSync, mkdirSync, readFileSync, renameSync, statSync, unlinkSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import './ffmpeg.js';
import { Recorder } from './recorder.js';
import { isAlive } from './owner.js';
import { AGENT_SOCKET, STATE_DIR, SUFFIX } from './paths.js';

export { STATE_DIR, SUFFIX as PORT_SUFFIX }; // for hints.js
const OWNER_POLL_MS = 5000;
// Screencast frames are ~100 KB each at the display rate. A client this far behind on reading gets
// no more of them until it catches up; otherwise the unsent lines pile up in this process, which is
// shared by every agent, until it runs out of memory. High on purpose: a client that records acks each frame it gets, and a dropped frame
// is never acked, so this is only for a client that has stopped reading altogether.
const FRAME_BACKLOG_BYTES = 64 * 1024 * 1024;
// Kept on disk so that the next start still closes what this one watched. It holds
// session keys, so it is readable by this user only.
const OWNERS_FILE = process.env.PB_OWNERS_FILE || join(STATE_DIR, `owners${SUFFIX}.json`);

// What happened, one JSON line per event, so "why did my session/tab/recording break?" has an
// answer after the fact: a frozen tab looks just like a swapped or closed one. Sessions are named by id only — never a key — and addresses by host.
// Readable by this user only; rotated to events.log.1 past EVENTS_MAX_BYTES.
const EVENTS_FILE = process.env.PB_EVENTS_FILE || join(STATE_DIR, `events${SUFFIX}.log`);
const EVENTS_MAX_BYTES = 5 * 1024 * 1024;
function logEvent(ev, fields = {}) {
  try {
    mkdirSync(dirname(EVENTS_FILE), { recursive: true, mode: 0o700 });
    try { if (statSync(EVENTS_FILE).size > EVENTS_MAX_BYTES) renameSync(EVENTS_FILE, `${EVENTS_FILE}.1`); } catch { /* not there yet */ }
    appendFileSync(EVENTS_FILE, JSON.stringify({ t: new Date().toISOString(), ev, ...fields }) + '\n', { mode: 0o600 });
  } catch { /* a log must never break the daemon */ }
}
/** Event params as logged: no keys, hosts instead of full addresses (paths and queries can carry data). */
function loggable(params) {
  const out = {};
  for (const [k, v] of Object.entries(params || {})) {
    if (/key|token|secret|password/i.test(k)) continue;
    if (/url|href/i.test(k)) { if (typeof v === 'string') { try { out[k] = new URL(v).host || v.split(':')[0]; } catch { out[k] = '?'; } } continue; }
    out[k] = v;
  }
  return out;
}
// Extension events not worth a line: page traffic, and the per-command trace unless it failed.
const QUIET_EVENTS = new Set(['cdp.event', 'session.watched', 'debugger.attached', 'frame.attached', 'frame.detached']);

/**
 * Take the socket, or throw when another daemon has it. A file that nobody
 * answers on is left from one that was killed.
 */
async function listen(server, path) {
  if (process.platform !== 'win32') {
    const taken = await new Promise((resolve) => {
      const probe = connect(path, () => { probe.destroy(); resolve(true); });
      probe.on('error', () => resolve(false));
    });
    if (taken) throw new Error(`another browser answers on ${path}`);
    try { unlinkSync(path); } catch (e) { if (e.code !== 'ENOENT') throw e; }
  }
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    // The socket is made right in this call, open to nobody else from the start.
    const mask = process.platform === 'win32' ? null : process.umask(0o177);
    try { server.listen(path, resolve); } finally { if (mask !== null) process.umask(mask); }
  });
}

export async function startDaemon({ relay, log = () => {} }) {
  const clients = new Set();
  const debug = process.env.PC_DEBUG ? (m) => log(`[${new Date().toISOString().slice(11, 23)}] ${m}`) : () => {};
  relay.on('hello', (h) => debug(`browser connected: worker=${h.workerStartedAt} sessions=${h.sessions?.length}`));
  relay.on('disconnected', () => debug('browser disconnected'));
  logEvent('daemon.start', { pid: process.pid });
  relay.on('hello', (h) => logEvent('browser.hello', {
    worker: h.workerStartedAt ? new Date(h.workerStartedAt).toISOString() : null, sessions: h.sessionCount,
    lost: (h.lost || []).map((l) => l.id), browser: (h.userAgent || '').match(/(Edg|Chrome)\/[\d.]+/g)?.pop() || null,
  }));
  relay.on('disconnected', () => logEvent('browser.disconnected'));
  relay.on('event', (event, params) => {
    if (QUIET_EVENTS.has(event) || (event === 'debug.cdp' && params?.phase !== 'error')) return;
    logEvent(event, loggable(params));
  });
  relay.on('event', (event, params) => {
    if (event === 'cdp.event') return; // far too chatty (Network.*)
    if (event === 'debug.cdp') return debug(`  ext ${params.phase.padEnd(5)} ${params.method}${params.ms !== undefined ? ' ' + params.ms + 'ms' : ''}${params.workerStartedAt ? ' worker=' + params.workerStartedAt : ''}${params.error ? ' ' + params.error : ''}`);
    debug(`  evt ${event} ${JSON.stringify(params).slice(0, 140)}`);
  });
  const recorders = new Map(); // `${sessionId}:${tabId}` -> Recorder
  // Recordings being finished or just finished, by output path. The video is encoded while it is
  // filmed, so finishing is a copy into an ordinary mp4: seconds even for hours. It is still a job
  // the caller can ask about, so a slow disk never turns into a timeout, and nothing restarts the daemon under it.
  const encodes = new Map(); // outMp4 -> { sessionKey, sessionId, state: 'encoding'|'done'|'failed', summary, error, promise, at }
  const ENCODE_KEEP_MS = 60 * 60 * 1000;
  function startEncode(rec, sessionId, out, summary) {
    const t0 = Date.now();
    const job = { sessionKey: rec.sessionKey, sessionId, state: 'encoding', summary, error: null, at: t0 };
    job.promise = rec.encode(out).then(
      (r) => { job.state = 'done'; job.summary = { ...summary, ...r }; logEvent('record.encoded', { sessionId, out, frames: summary.frames, bytes: r.bytes, ms: Date.now() - t0 }); },
      (e) => { job.state = 'failed'; job.error = String(e.message || e).slice(0, 500); logEvent('record.failed', { sessionId, out, frames: summary.frames, dir: rec.dir, ms: Date.now() - t0, error: job.error }); },
    ).finally(() => { job.at = Date.now(); });
    for (const [k, j] of encodes) if (j.state !== 'encoding' && Date.now() - j.at > ENCODE_KEEP_MS) encodes.delete(k);
    encodes.set(out, job);
    return job;
  }
  const jobView = (out, job) => job.state === 'done' ? { ...job.summary, encoding: false }
    : job.state === 'failed' ? { ...job.summary, encoding: false, error: job.error }
    : { ...job.summary, encoding: true, out };
  /** End a recording whose session is going away without a stopRecording: keep what was filmed. */
  function abandon(sessionId, rec, why) {
    const out = `${rec.dir.replace(/\/+$/, '')}-unfinished.mp4`;
    return rec.end().then((summary) => {
      logEvent('record.abandoned', { sessionId, why, frames: summary.frames, seconds: summary.seconds, out: summary.frames ? out : null });
      if (summary.frames) startEncode(rec, sessionId, out, summary);
    }).catch(() => {});
  }
  // A session closed while it was being recorded (close() without stopRecording, or its tabs were
  // closed): nobody can stop that recording any more, and left in the map it would hold off every
  // daemon update. Save what was filmed.
  relay.on('event:session.closed', ({ sessionId }) => {
    for (const [k, rec] of recorders) {
      if (!k.startsWith(`${sessionId}:`)) continue;
      recorders.delete(k);
      abandon(sessionId, rec, 'session closed');
    }
  });
  const owners = watchOwners({ relay, recorders, abandon, log: debug, graceMs: +(process.env.PB_OWNER_GRACE_MS || 0) });

  relay.on('event', (event, params) => broadcast({ type: 'event', event, params }));
  relay.on('hello', (h) => broadcast({ type: 'event', event: 'browser.connected', params: { userAgent: h.userAgent } }));
  relay.on('disconnected', () => broadcast({ type: 'event', event: 'browser.disconnected', params: {} }));

  /**
   * Events name a session, and every agent on this machine shares this daemon, so an unfiltered
   * fan-out would let anyone watch anyone else's pages go by. An event about a session only
   * reaches the clients that have proved they hold its key; anything not tied to a session
   * (the browser connecting, for instance) still goes to everyone.
   */
  function broadcast(msg) {
    const sessionId = msg.params?.sessionId;
    // A tab this daemon records needs its frames only here (the recorder acks them itself).
    const frame = msg.event === 'cdp.event' && msg.params?.method === 'Page.screencastFrame';
    if (frame && recorders.has(`${sessionId}:${msg.params.tabId}`)) return;
    let line = null;
    for (const c of clients) {
      if (sessionId && !c.__pcOwned?.has(sessionId)) continue;
      if (frame && c.writableLength > FRAME_BACKLOG_BYTES) continue;
      c.write(line ??= JSON.stringify(msg) + '\n');
    }
  }

  // A minimal Session-shaped adapter so Recorder can run inside the daemon. tabId moves when the
  // browser swaps the recorded tab for a new one (tab.replaced below).
  function recorderTarget(sessionId, sessionKey, tabId) {
    const listeners = new Map();
    const t = {
      tabId,
      cdp: (method, params = {}) => relay.call('cdp', { sessionId, key: sessionKey, tabId: t.tabId, method, params }),
      on(event, fn) {
        const h = (p) => { if (p.sessionId === sessionId && p.tabId === t.tabId && p.method === event) fn(p.params, p.tabId); };
        listeners.set(fn, h);
        relay.on('event:cdp.event', h);
      },
      off(event, fn) { const h = listeners.get(fn); if (h) relay.off('event:cdp.event', h); listeners.delete(fn); },
    };
    return t;
  }
  const replacedKeys = new Map(); // `${sessionId}:${oldTabId}` -> `${sessionId}:${tabId}`, for callers still holding the old id
  const recKey = (sessionId, tabId) => { let k = `${sessionId}:${tabId}`; while (replacedKeys.has(k)) k = replacedKeys.get(k); return k; };
  relay.on('event:tab.replaced', ({ sessionId, oldTabId, tabId }) => {
    replacedKeys.set(`${sessionId}:${oldTabId}`, `${sessionId}:${tabId}`);
    const rec = recorders.get(`${sessionId}:${oldTabId}`);
    if (!rec) return;
    recorders.delete(`${sessionId}:${oldTabId}`);
    recorders.set(`${sessionId}:${tabId}`, rec);
    rec.session.tabId = tabId;
    rec.replaced().catch((e) => debug(`record: could not resume on replaced tab ${tabId}: ${e.message}`));
  });

  async function handle(method, params) {
    switch (method) {
      case 'daemon.status': return { connected: relay.connected, userAgent: relay.hello?.userAgent || null, socket: AGENT_SOCKET, clients: clients.size, recordings: [...recorders.keys()], encoding: [...encodes].filter(([, j]) => j.state === 'encoding').map(([out]) => out) };
      case 'daemon.waitForBrowser': await relay.waitForExtension(params.timeout ?? 15000); return { connected: true, userAgent: relay.hello?.userAgent };
      case 'record.start': {
        const key = recKey(params.sessionId, params.tabId);
        if (recorders.has(key)) throw new Error('already recording this tab');
        const rec = new Recorder(recorderTarget(params.sessionId, params.key, Number(key.split(':')[1])), { dir: params.dir || `/tmp/parallel-browser-rec-${Date.now()}`, width: params.width, height: params.height, fps: params.fps, crf: params.crf });
        rec.sessionKey = params.key;
        // A frame that cannot be written (folder deleted, disk full) ends that recording, not the daemon.
        rec.onError = (e) => logEvent('record.failed', { sessionId: params.sessionId, dir: rec.dir, frames: rec.frames, error: String(e.message || e).slice(0, 300) });
        await rec.start();
        recorders.set(key, rec);
        logEvent('record.start', { sessionId: params.sessionId, tabId: Number(key.split(':')[1]), dir: rec.dir });
        return { started: true, dir: rec.dir };
      }
      case 'record.stop': {
        const key = recKey(params.sessionId, params.tabId);
        const rec = recorders.get(key);
        if (!rec) throw new Error('not recording this tab');
        // The recording belongs to the agent that started it, like the session itself.
        if (rec.sessionKey !== params.key) throw new Error('not your recording');
        recorders.delete(key);
        const summary = await rec.end();
        logEvent('record.stop', { sessionId: params.sessionId, frames: summary.frames, dropped: summary.dropped, seconds: summary.seconds, fps: summary.fps, out: params.out || null, ...(summary.error ? { error: summary.error } : {}) });
        if (!params.out) return summary;
        if (summary.error) throw new Error(`${summary.error} (what was filmed is in ${rec.dir})`);
        if (!summary.frames) return summary;
        // Answer when it is encoded, or after `wait` ms with encoding:true — never a timeout error.
        const job = startEncode(rec, params.sessionId, params.out, summary);
        await Promise.race([job.promise, new Promise((r) => setTimeout(r, Math.max(0, params.wait ?? 100000)).unref())]);
        if (job.state === 'failed') throw new Error(`could not write ${params.out}: ${job.error} (what was filmed is in ${rec.dir})`);
        return jobView(params.out, job);
      }
      // Change a running recording: how many frames a second it keeps, or stop and start filming.
      case 'record.fps': case 'record.pause': case 'record.resume': {
        const rec = recorders.get(recKey(params.sessionId, params.tabId));
        if (!rec) throw new Error('not recording this tab');
        if (rec.sessionKey !== params.key) throw new Error('not your recording');
        const r = method === 'record.fps' ? rec.setFps(params.fps) : method === 'record.pause' ? await rec.pause() : await rec.unpause();
        logEvent(method, { sessionId: params.sessionId, ...r });
        return r;
      }
      // The latest frame of a running recording, as a JPEG file: what the video shows right now.
      case 'record.frame': {
        const rec = recorders.get(recKey(params.sessionId, params.tabId));
        if (!rec) throw new Error('not recording this tab');
        if (rec.sessionKey !== params.key) throw new Error('not your recording');
        return rec.frameTo(params.out);
      }
      // How an encoding started by record.stop is doing; `wait` holds the answer until it ends.
      case 'record.status': {
        const job = encodes.get(params.out);
        if (!job || job.sessionKey !== params.key) throw new Error(`no recording was stopped into ${params.out}`);
        if (job.state === 'encoding' && params.wait) await Promise.race([job.promise, new Promise((r) => setTimeout(r, params.wait).unref())]);
        return jobView(params.out, job);
      }
      // The process whose exit closes this session (see owner.js). The key is proven to the
      // bridge first, so nobody can make the daemon close a session they do not hold.
      case 'session.owner': {
        const info = await relay.call('session.attach', { sessionId: params.sessionId, key: params.key });
        owners.set(params.sessionId, params.key, params.owner);
        return { sessionId: info.id, owner: params.owner };
      }
      // Expire just before the client does, so the client sees the real error rather than its own timeout.
      default: return relay.call(method, params, { timeout: Math.max(1000, (params?.__timeout || 30000) - 750) });
    }
  }

  const server = createServer((socket) => {
    clients.add(socket);
    let buf = '';
    // Line framing is synchronous; each request is handled independently so a slow command
    // never blocks (or races with) the next chunk on the same socket.
    socket.__pcOwned = new Set(); // sessions this client has proved it owns, for event routing
    const dispatch = (line) => {
      let msg; try { msg = JSON.parse(line); } catch { return; }
      const t0 = Date.now();
      const label = msg.method === 'cdp' ? `cdp ${msg.params?.method}` : msg.method;
      handle(msg.method, msg.params || {}).then(
        (result) => {
          // A keyed call that the bridge accepted is the proof; creating a session is the
          // other way in, since the key comes back in the reply.
          if (msg.params?.sessionId && msg.params?.key) socket.__pcOwned.add(msg.params.sessionId);
          if (result?.sessionId && result?.key) socket.__pcOwned.add(result.sessionId);
          if (msg.method === 'session.create') logEvent('session.created', { sessionId: result?.sessionId, name: msg.params?.name, placement: result?.placement, tabId: result?.tabId });
          debug(`ok   ${label} ${Date.now() - t0}ms`); socket.write(JSON.stringify({ id: msg.id, result }) + '\n'); },
        (e) => {
          debug(`err  ${label} ${Date.now() - t0}ms ${e.message}`);
          // CDP failures inside the browser are logged from the bridge's debug.cdp (which also sees
          // the daemon's own recorder calls); this is for the rest: timeouts, unknown sessions, guards.
          if (msg.method !== 'cdp' || /timeout|disconnected/.test(e.message)) {
            logEvent('request.failed', { method: label, sessionId: msg.params?.sessionId, tabId: msg.params?.tabId, ms: Date.now() - t0, error: String(e.message || e).slice(0, 300) });
          }
          socket.write(JSON.stringify({ id: msg.id, error: String(e.message || e) }) + '\n');
        },
      );
    };
    socket.on('data', (chunk) => {
      buf += chunk.toString();
      let idx;
      while ((idx = buf.indexOf('\n')) >= 0) {
        const line = buf.slice(0, idx); buf = buf.slice(idx + 1);
        if (line.trim()) dispatch(line);
      }
    });
    socket.on('close', () => clients.delete(socket));
    socket.on('error', () => clients.delete(socket));
  });
  /** Recordings that are still running are kept as "-unfinished.mp4". */
  const close = async () => {
    owners.stop();
    server.close();
    for (const c of clients) c.destroy();
    await Promise.all([...recorders].map(([k, rec]) => abandon(k.split(':')[0], rec, 'browser closed')));
    await Promise.all([...encodes.values()].map((job) => job.promise));
  };
  await listen(server, AGENT_SOCKET);
  log(`daemon: ${AGENT_SOCKET}`);
  return { close };
}

/**
 * Close sessions whose owner processes are all gone. Agents are told to close() what they open,
 * but they forget, and one that is killed or crashes never gets the chance. Each session keeps the
 * pids that claimed it (whoever created it, plus anyone it was handed to); once none is alive
 * it is closed at the next look (every 5 s). There is no grace period: it
 * would only hide that the sessions of a server with a dead owner are all being thrown away.
 *
 * There are no exceptions. Sessions left open on purpose (keepOpen) and sessions paused when the
 * time came used to be dropped from the watch, and then nothing ever closed them. An
 * agent that handed over is still running when the user answers, so a paused session needs none.
 */
function watchOwners({ relay, recorders, abandon, log, graceMs }) {
  const watched = new Map(); // sessionId -> { key, pids: Set<number>, orphanSince: number|null }
  try {
    for (const [id, w] of Object.entries(JSON.parse(readFileSync(OWNERS_FILE, 'utf8')))) {
      watched.set(id, { key: w.key, pids: new Set(w.pids), orphanSince: w.orphanSince ?? null });
    }
  } catch { /* first run, or unreadable: start empty */ }

  const save = () => {
    try {
      mkdirSync(dirname(OWNERS_FILE), { recursive: true, mode: 0o700 });
      const obj = Object.fromEntries([...watched].map(([id, w]) => [id, { key: w.key, pids: [...w.pids], orphanSince: w.orphanSince }]));
      writeFileSync(OWNERS_FILE, JSON.stringify(obj), { mode: 0o600 });
    } catch (e) { log(`owners: cannot save ${OWNERS_FILE}: ${e.message}`); }
  };

  relay.on('event:session.closed', (p) => { if (watched.delete(p.sessionId)) save(); });

  let busy = false;
  const tick = async () => {
    if (busy) return;
    busy = true;
    try {
      let changed = false;
      for (const [id, w] of watched) {
        for (const pid of w.pids) if (!isAlive(pid)) { w.pids.delete(pid); changed = true; }
        if (w.pids.size) { if (w.orphanSince) { w.orphanSince = null; changed = true; } continue; }
        if (!w.orphanSince) { w.orphanSince = Date.now(); changed = true; }
        if (Date.now() - w.orphanSince < graceMs || !relay.connected) continue;
        try { await relay.call('session.attach', { sessionId: id, key: w.key }); }
        catch (e) {
          if (/unknown session|not your session/.test(e.message)) { watched.delete(id); changed = true; }
          continue; // the browser went away mid-call: try again next tick
        }
        for (const [k, rec] of recorders) {
          if (!k.startsWith(`${id}:`)) continue;
          recorders.delete(k);
          abandon(id, rec, 'owner exited');
        }
        try { await relay.call('session.close', { sessionId: id, key: w.key }); log(`owners: closed ${id}, its owners exited`); logEvent('owner.closed', { sessionId: id, graceMs }); }
        catch (e) { if (!/unknown session/.test(e.message)) continue; }
        watched.delete(id); changed = true;
      }
      if (changed) save();
    } finally { busy = false; }
  };
  const timer = setInterval(() => { tick().catch((e) => log(`owners: ${e.message}`)); }, OWNER_POLL_MS);
  timer.unref();

  return {
    /** owner: a pid to add. */
    set(sessionId, key, owner) {
      if (!Number.isInteger(owner) || owner <= 1) throw new Error(`owner must be a process id, got ${JSON.stringify(owner)}`);
      // Every CLI call registers its owner again; only a change is worth a line (it was a quarter of the log).
      if (!watched.get(sessionId)?.pids.has(owner)) logEvent('owner.set', { sessionId, owner });
      const w = watched.get(sessionId) || { key, pids: new Set(), orphanSince: null };
      w.key = key;
      w.pids.add(owner);
      w.orphanSince = null;
      watched.set(sessionId, w);
      save();
    },
    stop() { clearInterval(timer); },
  };
}
