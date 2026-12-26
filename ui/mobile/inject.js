// Android only: joins page.js to the app, and helps with downloads that exist
// only inside a page. Runs in every frame before the page's own scripts.
(function (start) {
  'use strict';
  const port = window.thbPage;
  if (!port) return;
  delete window.thbPage;
  const { parse, stringify } = JSON;
  const send = port.postMessage.bind(port);
  const tell = (kind, value) => send(stringify({ kind, value }));
  const handle = start(tell);

  // A file the page made itself: WebView reports neither its name nor its content.
  let name = '';
  const remember = (a) => { if (a && a.hasAttribute('download')) name = a.getAttribute('download'); };
  window.addEventListener('click', (ev) => {
    remember(ev.target instanceof Element ? ev.target.closest('a[download]') : null);
  }, { capture: true, passive: true });
  const click = HTMLElement.prototype.click;
  HTMLAnchorElement.prototype.click = function () { remember(this); return click.call(this); };

  const fetching = window.fetch.bind(window);
  async function hand(url) {
    const called = name;
    name = '';
    try {
      const blob = await (await fetching(url)).blob();
      const id = String(Math.random());
      const size = 384 * 1024;
      for (let at = 0; at < blob.size || at === 0; at += size) {
        const data = await new Promise((resolve, reject) => {
          const reader = new FileReader();
          reader.onload = () => resolve(reader.result.slice(reader.result.indexOf(',') + 1));
          reader.onerror = reject;
          reader.readAsDataURL(blob.slice(at, at + size));
        });
        tell('file', stringify({ id, name: called, type: blob.type, data, last: at + size >= blob.size }));
      }
    } catch (error) {
      tell('file-failed', '');
    }
  }

  port.onmessage = (ev) => {
    const { origin, kind, value, password } = parse(ev.data);
    if (origin && origin !== self.origin) return;
    if (kind === 'download') hand(value);
    else handle(kind, value, password);
  };
  tell('hello', '');
})(
