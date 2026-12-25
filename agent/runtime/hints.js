// `hint:` lines: what a script did that costs the agent, said on stderr the moment it happens or
// when the script ends. They never stop a script and never fail one.
//
// Why hints and not rules in the Skill: agents read the Skill's advice and still do the costly
// thing. What does change a habit is a hint at the moment it happens.
import { mkdirSync, readFileSync, renameSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { STATE_DIR, PORT_SUFFIX } from './daemon.js';

/**
 * Thresholds. Output is counted in bytes, the stricter measure for non-ASCII text. Agents cut large
 * tool output at different sizes (about 10 KB for one, 30 KB for another, measured 2026-11) and read
 * it again from a file; the threshold is about what stays in the context, so it is the lower one.
 */
export const LIMITS = {
  outputBytes: 10 * 1024,
  // The same address opened this many times by one agent within urlWindowMs.
  urlRepeats: 4,
  urlWindowMs: 10 * 60 * 1000,
  // New sessions (by label, not resumed by handle) one agent opened within sessionWindowMs.
  sessionsInWindow: 3,
  sessionWindowMs: 15 * 60 * 1000,
  // How long the per-agent record (hints.json) keeps anything.
  keepMs: 30 * 60 * 1000,
};

// What each agent (session owner) did lately, so a hint can see past one run: every
// `parallel-browser nodejs` is a new process. A test daemon's port keeps its own file, like owners.json.
export const HINTS_FILE = process.env.PB_HINTS_FILE || join(STATE_DIR, `hints${PORT_SUFFIX}.json`);

/**
 * The record, by owner pid: { [pid]: { sessions: [ms, …], urls: { [address]: [ms, …] } } }. Several CLIs can write it at
 * once, so it is replaced whole (temp file + rename) and an unreadable one counts as empty; a lost
 * update costs at most one hint.
 */
class OwnerLog {
  constructor(file, now) { this.file = file; this.now = now; }
  read() {
    try { const v = JSON.parse(readFileSync(this.file, 'utf8')); return v && typeof v === 'object' && !Array.isArray(v) ? v : {}; } catch { return {}; }
  }
  /** Run fn on this owner's entry and save; returns what fn returned, or null when anything failed. */
  update(owner, fn) {
    try {
      const all = this.read();
      const now = this.now();
      const recent = (ts) => (Array.isArray(ts) ? ts : []).filter((t) => now - t < LIMITS.keepMs);
      for (const [pid, e] of Object.entries(all)) {
        const urls = {};
        for (const [k, ts] of Object.entries(e?.urls || {})) { const keep = recent(ts); if (keep.length) urls[k] = keep; }
        const sessions = recent(e?.sessions);
        if (Object.keys(urls).length || sessions.length) all[pid] = { sessions, urls }; else delete all[pid];
      }
      const entry = all[owner] ||= { sessions: [], urls: {} };
      const result = fn(entry, now);
      mkdirSync(dirname(this.file), { recursive: true, mode: 0o700 });
      const tmp = `${this.file}.${process.pid}.tmp`;
      writeFileSync(tmp, JSON.stringify(all), { mode: 0o600 });
      renameSync(tmp, this.file);
      return result;
    } catch { return null; }
  }
}

/**
 * The address as counted: origin + path + query, without the #fragment. null for what is not worth
 * counting: anything but http(s), and this machine's own servers — reloading the page you are
 * building after each edit is the work, not a repeat.
 */
export function urlKey(url) {
  let u;
  try { u = new URL(String(url)); } catch { return null; }
  if (!/^https?:$/.test(u.protocol)) return null;
  const h = u.hostname.replace(/^\[|\]$/g, '');
  if (h === 'localhost' || h.endsWith('.localhost') || /^127\./.test(h) || h === '::1' || h === '0.0.0.0') return null;
  return u.origin + u.pathname + u.search;
}

// Hints go out through the stream as it was before countOutput() wrapped it, so they are not counted.
const rawStderr = process.stderr.write.bind(process.stderr);

// Reading the whole page as text or markup. Fine inside a script; costly once it is printed.
const WHOLE_PAGE = /\b(?:body|documentElement)\s*\.\s*(?:innerText|textContent|innerHTML|outerHTML)\b/;

/**
 * Hints for one `parallel-browser nodejs` run.
 * @param {{ script?: string, emit?: (line: string) => void }} opts
 */
export class RunHints {
  constructor({ script = '', emit = (l) => rawStderr(l + '\n'), file = HINTS_FILE, now = Date.now } = {}) {
    this.script = script;
    this.log = new OwnerLog(file, now);
    this.said = new Set();   // each kind of hint at most once a run
    this.newSessions = 0;    // new sessions this run
    this.atEnd = [];         // hints that wait for finish()
    this.emit = (line) => { try { emit(`hint: ${line}`); } catch { /* a hint must never break the run */ } };
    this.printed = 0;
  }

  /** Count what the script printed (stdout and stderr), in bytes. */
  wrote(chunk) {
    try { this.printed += typeof chunk === 'string' ? Buffer.byteLength(chunk) : chunk?.length || 0; } catch { /* ignore */ }
  }

  /**
   * A new session was made from a label (resuming one by its handle is what we want, and is not
   * counted). Two kinds: several in one script, and a new one every script — the pattern of an agent
   * that closes its session in a finally and opens another in the next call.
   */
  sessionOpened(owner) {
    this.newSessions++;
    const r = owner ? this.log.update(owner, (e, now) => {
      const ts = (e.sessions || []).filter((t) => now - t < LIMITS.sessionWindowMs);
      ts.push(now);
      e.sessions = ts;
      return { n: ts.length, minutes: Math.max(1, Math.ceil((now - ts[0]) / 60000)) };
    }) : null;
    if (this.newSessions >= 2) {
      if (this.said.has('sessions')) return;
      this.said.add('sessions');
      this.emit(`this script opened ${this.newSessions} new sessions. One session holds several tabs (s.newTab(url), then s.use(tabId)): use one session for the whole task.`);
      return;
    }
    if (!r || r.n < LIMITS.sessionsInWindow || this.said.has('churn')) return;
    this.said.add('churn');
    this.emit(`this agent opened ${r.n} new sessions in the last ${r.minutes} min. For the steps of one task keep one session: do not close() it in a finally, keep s.handle and pass it to session() in the next call, and close() once when the whole task is done (it also closes by itself when you exit); a new session also costs a few seconds each time. Separate tasks running side by side can ignore this.`);
  }

  /** A page was opened (goto, newTab) in a session owned by `owner`. */
  opened(owner, url) {
    const key = urlKey(url);
    if (!owner || !key) return;
    const r = this.log.update(owner, (e, now) => {
      const ts = (e.urls[key] || []).filter((t) => now - t < LIMITS.urlWindowMs);
      ts.push(now);
      e.urls[key] = ts;
      return { n: ts.length, minutes: Math.max(1, Math.ceil((now - ts[0]) / 60000)) };
    });
    if (!r || r.n < LIMITS.urlRepeats || this.said.has('url')) return;
    this.said.add('url');
    const u = new URL(key);
    const shown = (u.host + u.pathname).slice(0, 80);
    this.emit(`you opened ${shown} ${r.n} times in the last ${r.minutes} min. If you are checking again what you already read, keep what you read in a file as you go and check the file, or read the site's JSON API instead of the page; if the page changed since (you edited it, or it is live data), ignore this.`);
  }

  /** The script threw. Some errors come from a habit carried over from Playwright. */
  failed(err) {
    try {
      const msg = String(err?.message || err);
      // fs.writeFileSync(file, await s.screenshot()): Playwright's screenshot() returns the image.
      if (/argument must be of type string or an instance of Buffer/.test(msg) && /\.screenshot\s*\(/.test(this.script)) {
        this.atEnd.push('s.screenshot(path) writes the image file itself and returns { path, width, height, bytes }, not the image bytes.');
      }
    } catch { /* ignore */ }
  }

  /** At the end of the run (also when it threw). */
  finish() {
    for (const line of this.atEnd) this.emit(line);
    if (this.printed > LIMITS.outputBytes) {
      let line = `this script printed ${(this.printed / 1024).toFixed(0)} KB, and everything printed stays in your context (agents cut large output, some past 10 KB, and read it again from a file). out() only the fields you need; write big results to a file and print its path.`;
      if (WHOLE_PAGE.test(this.script)) line += ' document.body.innerText is the whole page: s.text(selector) or s.snapshot({ scope: \'subtree\', root }) reads just the part you need.';
      this.emit(line);
    }
  }
}

/** Route process.stdout / process.stderr writes through `hints.wrote` until the returned function is called. */
export function countOutput(hints) {
  const streams = [process.stdout, process.stderr];
  const originals = streams.map((s) => s.write);
  streams.forEach((s, i) => {
    s.write = function (chunk, ...rest) { hints.wrote(chunk); return originals[i].call(this, chunk, ...rest); };
  });
  return () => streams.forEach((s, i) => { s.write = originals[i]; });
}
