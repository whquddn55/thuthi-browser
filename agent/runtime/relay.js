// Stands between the daemon and the browser. In the parallel-browser plugin this
// is a WebSocket server that the extension connects to; here both ends are in
// one process.
import { EventEmitter } from 'node:events';

export class LocalRelay extends EventEmitter {
  #dispatch;
  hello = null;

  /** `dispatch(method, params)` carries out what the daemon asks for. */
  constructor(dispatch) {
    super();
    this.#dispatch = dispatch;
    this.setMaxListeners(200);
  }

  get connected() { return this.hello !== null; }

  browserReady(hello) {
    this.hello = hello;
    this.emit('hello', hello);
  }

  browserGone() {
    if (!this.hello) return;
    this.hello = null;
    this.emit('disconnected');
  }

  deliver(event, params) {
    this.emit('event', event, params);
    this.emit(`event:${event}`, params);
  }

  waitForExtension(timeoutMs = 30000) {
    if (this.connected) return Promise.resolve(this.hello);
    return new Promise((resolve, reject) => {
      const onHello = (hello) => { clearTimeout(timer); resolve(hello); };
      const timer = setTimeout(() => {
        this.off('hello', onHello);
        reject(new Error(`the browser was not ready within ${timeoutMs}ms`));
      }, timeoutMs);
      this.once('hello', onHello);
    });
  }

  call(method, params = {}, { timeout = 30000 } = {}) {
    if (!this.connected) return Promise.reject(new Error('browser disconnected'));
    let timer;
    return Promise.race([
      this.#dispatch(method, params).then((result) => result ?? {}),
      new Promise((_, reject) => {
        const what = method === 'cdp' ? `${method} ${params.method}` : method;
        timer = setTimeout(() => reject(new Error(`timeout after ${timeout}ms: ${what}`)), timeout);
      }),
    ]).finally(() => clearTimeout(timer));
  }
}
