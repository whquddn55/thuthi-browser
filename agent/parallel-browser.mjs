#!/usr/bin/env node
// parallel-browser CLI
//   parallel-browser nodejs [-e code]      run a script (stdin or -e) with session helpers injected
//   parallel-browser status                whether the browser is there
//   parallel-browser stop <handle>         close one of your own sessions
//   parallel-browser guide [topic]         how to use it: guide, api, recording, screen-size-and-popups
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join } from 'node:path';
import { DaemonClient } from './runtime/client.js';
import { Session, Snapshot, SESSION_HANDLE } from './runtime/session.js';
import { resolveOwner } from './runtime/owner.js';
import { RunHints, countOutput } from './runtime/hints.js';

const [cmd, ...rest] = process.argv.slice(2);
// Fixed sleeps are tallied: agents reach for them to wait for the page,
// where a wait returns the moment the page is ready.
const slept = { n: 0, ms: 0 };
const sleep = (ms) => { slept.n++; slept.ms += Number(ms) || 0; return new Promise((r) => setTimeout(r, ms)); };
const out = (obj) => console.log(typeof obj === 'string' || obj instanceof Snapshot ? String(obj) : JSON.stringify(obj, null, 2));

async function withClient(fn) {
  const client = await DaemonClient.connect();
  try {
    const st = await client.call('daemon.status');
    if (!st.connected) {
      try { await client.call('daemon.waitForBrowser', { timeout: 5000 }, { timeout: 8000 }); }
      catch { throw new Error('thuthi-browser is not ready; try again in a moment'); }
    }
    return await fn(client);
  } finally { client.close(); }
}

const AsyncFunction = Object.getPrototypeOf(async function () {}).constructor;

try {
  switch (cmd) {
    case 'nodejs': {
      const eIdx = rest.indexOf('-e');
      const script = eIdx >= 0 ? rest[eIdx + 1] : readFileSync(0, 'utf8');
      if (!script?.trim()) throw new Error('no script: pipe JavaScript on stdin or pass -e');
      const hints = new RunHints({ script });
      const uncount = countOutput(hints);
      await withClient(async (client) => {
        const opened = [];
        const helpers = {
          // session('label') always makes a NEW session and prints its handle; only that handle
          // resumes it. The handle is printed once, to this process — that is what keeps two
          // agents sharing this browser out of each other's tabs.
          // The session also gets an owner: the process whose exit closes it (runtime/owner.js),
          // so tabs an agent forgot — or never got to close because it was killed — go away.
          session: async (handleOrName, opts = {}) => {
            const { owner: ownerOpt, ...rest } = opts || {};
            const owner = resolveOwner(ownerOpt);
            const s = await Session.open(client, handleOrName, rest);
            opened.push(s);
            // Counted for the repeated-address hint (runtime/hints.js).
            const { goto, newTab } = s;
            s.goto = (url, ...a) => { hints.opened(owner, url); return goto.call(s, url, ...a); };
            s.newTab = (url, ...a) => { if (url) hints.opened(owner, url); return newTab.call(s, url, ...a); };
            if (owner !== null) {
              try { await s.setOwner(owner); }
              catch (e) { console.error(`warning: could not register the session owner (${e.message})`); }
            }
            if (!SESSION_HANDLE.test(String(handleOrName || ''))) {
              hints.sessionOpened(owner);
              const closes = owner ? ` It closes by itself within seconds of process ${owner} exiting.` : '';
              console.error(`session ${s.id} (${s.name}) — pass "${s.handle}" to session() to continue this one. Keep the handle; it is not listed anywhere.${closes}`);
            }
            return s;
          },
          sleep, out, console,
          // Scripts run as ES modules' neighbours but often reach for CommonJS (require('fs')).
          // Resolved from the working directory, so the project's own packages load too.
          require: createRequire(join(process.cwd(), 'noop.js')),
        };
        // The helpers live one scope outside the script, so a script may declare its own `out`,
        // `sleep` or `session` (const out = … was a SyntaxError: 32 failed runs in the records).
        // `var` outside so a script's own `var out` is a redeclaration, not a clash.
        const fn = new AsyncFunction('__pb', `var { ${Object.keys(helpers).join(', ')} } = __pb;\n{\n${script}\n}`);
        try {
          await fn(helpers);
        } catch (e) {
          hints.failed(e);
          throw e;
        } finally {
          uncount();
          hints.finish();
          if (slept.ms >= 5000) {
            console.error(`hint: this script slept ${(slept.ms / 1000).toFixed(1)}s in ${slept.n} sleep() call${slept.n === 1 ? '' : 's'}. To wait for the page, waitFor(selector) / waitForURL / waitForFunction / waitForNetworkIdle return as soon as it is ready.`);
          }
        }
      });
      break;
    }
    case 'status': await withClient(async (c) => out({ daemon: await c.call('daemon.status') })); break;
    // Sessions are not enumerable: every agent sees only what it created. The user sees them all,
    // as tab groups in the browser, where they can also take one over or close it.
    case 'sessions': out('sessions are private to the agent that created them; the user sees them as tab groups in the browser'); break;
    // Closing takes the same handle as driving: an id you happened to read somewhere is not
    // enough. The user can close any of them by closing its tabs.
    case 'stop': await withClient(async (c) => {
      const arg = rest[0];
      if (!SESSION_HANDLE.test(arg || '')) throw new Error('stop needs the full session handle (pb-xxxxxxxx-…) that was printed when the session was created');
      const [, id, key] = arg.match(/^(pb-[0-9a-f]{8})-([0-9a-f]{32})$/);
      out(await c.call('session.close', { sessionId: id, key }));
    }); break;
    case 'guide': {
      const topic = rest[0] || 'guide';
      const files = { guide: 'SKILL.md', api: 'references/api.md', recording: 'references/recording.md', 'screen-size-and-popups': 'references/screen-size-and-popups.md' };
      if (!Object.hasOwn(files, topic)) throw new Error(`no such topic; there is ${Object.keys(files).join(', ')}`);
      out(readFileSync(new URL(`./skill/${files[topic]}`, import.meta.url), 'utf8'));
      break;
    }
    case 'daemon': out('nothing to do: the daemon is part of thuthi-browser and runs as long as it does'); break;
    default:
      out('usage: parallel-browser <nodejs [-e code] | status | stop <handle> | guide [topic]>\nRead `parallel-browser guide` first.');
      process.exit(cmd ? 1 : 0);
  }
  process.exit(0);
} catch (e) {
  console.error(`error: ${e.message}`);
  process.exit(1);
}
