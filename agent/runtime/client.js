// CLI-side client of the daemon in the browser. Same surface as the relay (call /
// on('event:*')) so Session works unchanged.
import { EventEmitter } from 'node:events';
import { lstatSync } from 'node:fs';
import { connect } from 'node:net';
import { AGENT_SOCKET, CONTROL_SOCKET } from './paths.js';

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const open = (path) => new Promise((resolve, reject) => {
  // Anyone may put a file into /tmp, and scripts can hold what others must not see.
  if (process.platform !== 'win32' && lstatSync(path).uid !== process.getuid()) {
    reject(new Error(`${path} belongs to another user`));
    return;
  }
  const socket = connect(path, () => { socket.off('error', reject); resolve(socket); });
  socket.once('error', reject);
});

export class DaemonClient extends EventEmitter {
  constructor(socket) {
    super();
    this.isDaemon = true;
    this.socket = socket;
    this.nextId = 1;
    this.pending = new Map();
    this.setMaxListeners(200);
    let buf = '';
    socket.on('data', (chunk) => {
      buf += chunk.toString();
      let idx;
      while ((idx = buf.indexOf('\n')) >= 0) {
        const line = buf.slice(0, idx); buf = buf.slice(idx + 1);
        if (!line.trim()) continue;
        let msg; try { msg = JSON.parse(line); } catch { continue; }
        if (msg.type === 'event') { this.emit('event', msg.event, msg.params); this.emit(`event:${msg.event}`, msg.params); continue; }
        const p = this.pending.get(msg.id);
        if (!p) continue;
        this.pending.delete(msg.id);
        clearTimeout(p.timer);
        if (msg.error) p.reject(new Error(msg.error)); else p.resolve(msg.result);
      }
    });
    socket.on('close', () => {
      for (const [id, p] of this.pending) { clearTimeout(p.timer); p.reject(new Error('daemon connection closed')); this.pending.delete(id); }
      this.emit('closed');
    });
    socket.on('error', () => {});
  }

  /** The browser runs the daemon. `patience`: how long it may take to get it up. */
  static async connect({ patience = 3000 } = {}) {
    const deadline = Date.now() + patience;
    for (;;) {
      try { return new DaemonClient(await open(AGENT_SOCKET)); } catch (e) {
        if (/another user/.test(e.message)) throw e;
      }
      try { (await open(CONTROL_SOCKET)).destroy(); } catch {
        throw new Error('thuthi-browser is not running. Ask the user to start it.');
      }
      if (Date.now() > deadline) {
        throw new Error('thuthi-browser is running but does not let agents in. Ask the user to turn on parallel-browser in its settings (설정 > 에이전트).');
      }
      await sleep(200);
    }
  }

  call(method, params = {}, { timeout = 30000 } = {}) {
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => { this.pending.delete(id); reject(new Error(`timeout after ${timeout}ms: ${method}${method === 'cdp' ? ' ' + params.method : ''}`)); }, timeout);
      this.pending.set(id, { resolve, reject, timer });
      this.socket.write(JSON.stringify({ id, method, params: { ...params, __timeout: timeout } }) + '\n');
    });
  }

  close() { this.socket.end(); }
}
