// Android only: joins page.js to the app, and helps with downloads that exist
// only inside a page, and with the size of pages. Runs in every frame before the
// page's own scripts.
(function (start, percent, desktop) {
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
  const remember = (a) => {
    if (!a || !a.hasAttribute('download')) return;
    name = a.getAttribute('download');
    const url = a.href;
    if (!/^(blob|data):/.test(url)) return;
    if (url.startsWith('blob:')) handing.add(url);
    tell('called', stringify({ name, url: url.slice(0, 200) }));
  };
  // Many pages take the file back right after the click, before the app has it.
  const handing = new Set();
  const revoke = URL.revokeObjectURL.bind(URL);
  const later = window.setTimeout.bind(window);
  URL.revokeObjectURL = (url) => { if (handing.has(String(url))) later(() => { handing.delete(String(url)); revoke(url); }, 60000); else revoke(url); };
  window.addEventListener('click', (ev) => {
    remember(ev.target instanceof Element ? ev.target.closest('a[download]') : null);
  }, { capture: true, passive: true });
  const click = HTMLElement.prototype.click;
  HTMLAnchorElement.prototype.click = function () { remember(this); return click.call(this); };

  const dispatch = EventTarget.prototype.dispatchEvent;
  HTMLAnchorElement.prototype.dispatchEvent = function (ev) { if (ev?.type === 'click') remember(this); return dispatch.call(this, ev); };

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

  // The size the user chose. As in other browsers everything grows with it, and
  // not only the letters, and the lines break to fit the screen. WebView cannot do
  // that, but a page may say how wide it is and how large it starts (<meta
  // name=viewport>), and whoever says so last is heard. So whenever the page has
  // said so, this says it again for the size that is wanted.
  // Pages that fit themselves to the screen are cut off when it is narrower than
  // this. So they get no larger than it allows, and only the letters do the rest.
  const NARROW = 320;
  let scale = percent / 100;
  const resize = (() => {
    // Frames grow with the page they are in, and a picture is no page.
    if (window !== top || !/html|xml|text/.test(document.contentType)) return () => {};
    let said = null;  // the page's own element
    let ours = null;
    let written = '';
    let letters = 0;
    let zoom = 1;
    const screenWidth = () => outerWidth || screen.width;
    let wide = screenWidth();
    let root = null;
    let head = null;

    function wanted() {
      const o = {};
      for (const [, key, value] of (said?.content || '').toLowerCase().matchAll(/([^\s=,;]+)\s*=\s*([^\s=,;]*)/g)) o[key] = value;
      if (!said && document.querySelector('meta[name=HandheldFriendly i][content=true i], meta[name=MobileOptimized i]')) o.width = 'device-width';
      // A page made without phones in mind is this wide, and gets shown whole. So
      // is every other when the user asks for the one that computers get.
      if (desktop && said?.dataset.own === undefined) { for (const key in o) delete o[key]; }
      if (!o.width && !o.height && !o['initial-scale']) o.width = 980;
      const width = parseFloat(o.width);
      const by = width > 0 ? scale : Math.min(scale, Math.max(1, screenWidth() / NARROW));
      zoom = by;
      if (width > 0) o.width = Math.round(width / by);
      // As wide as the screen has room for at this size: a width too small for a
      // scale is made to fit it, also when the phone is turned.
      else { o.width = 1; o['initial-scale'] ||= 1; }
      delete o.height;
      for (const key of ['initial-scale', 'minimum-scale', 'maximum-scale']) {
        if (parseFloat(o[key]) > 0) o[key] = +(parseFloat(o[key]) * by).toFixed(4);
      }
      const rest = Math.round(100 * scale / by);
      if (rest !== letters) tell('letters', String(letters = rest));
      return Object.entries(o).map((pair) => pair.join('=')).join(', ');
    }
    function say() {
      if (!document.head || (scale === 1 && !desktop && !ours)) return;
      // A page often comes in one piece: then its word was there before anybody listened.
      if (!said) said = [...document.querySelectorAll('meta')].filter((node) => node !== ours && isViewport(node)).at(-1) || null;
      if (!said && !document.body) return;  // it may still come
      if (!ours) { ours = document.createElement('meta'); ours.name = 'viewport'; }
      written = wanted();
      ours.content = written;
      if (!ours.isConnected || ours.parentNode !== document.head) document.head.append(ours);
      watch.takeRecords();
    }
    const isViewport = (node) => node.localName === 'meta' && node.name.toLowerCase() === 'viewport';
    const watch = new MutationObserver((changes) => {
      let heard = !ours && document.body;
      look();
      for (const { type, target, addedNodes } of changes) {
        for (const node of type === 'attributes' ? [target] : addedNodes) {
          if (!isViewport(node) || (node === ours && node.content === written)) continue;
          // Should the page take ours for its own, then it is.
          if (node === ours) ours = null;
          said = node;
          heard = true;
        }
      }
      if (heard) say();
    });
    // Few things happen in these places, and all of it can be there.
    function look() {
      if (document.documentElement === root && document.head === head) return;
      root = document.documentElement;
      head = document.head;
      watch.disconnect();
      watch.observe(document, { childList: true });
      if (root) watch.observe(root, { childList: true });
      if (head) watch.observe(head, { childList: true, subtree: true, attributes: true, attributeFilter: ['name', 'content'] });
    }
    look();
    document.addEventListener('DOMContentLoaded', () => {
      const all = [...document.querySelectorAll('meta')].filter((node) => node !== ours && isViewport(node));
      if (all.length && !all.includes(said)) said = all.at(-1);
      say();
    });
    window.addEventListener('resize', () => { if (wide !== screenWidth()) { wide = screenWidth(); say(); } });
    // To the page it is not zoomed in: many stop their gestures while it is.
    const real = Object.getOwnPropertyDescriptor(VisualViewport.prototype, 'scale');
    Object.defineProperty(VisualViewport.prototype, 'scale', { ...real, get() { return real.get.call(this) / zoom; } });
    return say;
  })();

  port.onmessage = (ev) => {
    const { origin, kind, value, password } = parse(ev.data);
    if (origin && origin !== self.origin) return;
    if (kind === 'download') hand(value);
    else if (kind === 'scale') { scale = value / 100; resize(); }
    else handle(kind, value, password);
  };
  tell('hello', `${percent}, ${desktop}`);
})(
