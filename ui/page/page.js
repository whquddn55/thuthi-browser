// Runs in every frame before the page's own scripts, in the page's world but
// out of its reach. |tell| sends a message to the browser; the function
// returned takes messages from it. See host/views/page_script.cpp.
(function (tell) {
  'use strict';
  const later = window.setTimeout.bind(window);
  const setValue = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set;
  const listen = (type, handler) =>
    window.addEventListener(type, handler, { capture: true, passive: true });

  // ---- Sound: how many elements of this frame can be heard. The engine says
  // when a tab becomes audible, but not when it falls silent.
  const playing = new Set();
  let heard = 0;
  let counting = false;
  function count() {
    counting = false;
    let n = 0;
    for (const media of playing) {
      if (media.paused || media.ended) playing.delete(media);
      else if (!media.muted && media.volume > 0) ++n;
    }
    if (n !== heard) tell('media', String(heard = n));
  }
  for (const type of ['playing', 'pause', 'ended', 'emptied', 'volumechange']) {
    listen(type, (ev) => {
      if (!(ev.target instanceof HTMLMediaElement)) return;
      if (type === 'playing') playing.add(ev.target);
      if (!counting) { counting = true; later(count, 50); }
    });
  }

  // A frame that is taken away says nothing more.
  listen('pagehide', () => { playing.clear(); if (heard) tell('media', String(heard = 0)); });

  // ---- Logins
  // Not only there but to be seen: a page must not collect passwords in fields
  // the user does not know of.
  const visible = (e) => {
    const r = e.getBoundingClientRect();
    return r.width > 1 && r.height > 1 && e.checkVisibility({ opacityProperty: true, visibilityProperty: true });
  };
  const isText = (e) => /^(text|email|tel|url|number)$/.test(e.type);
  // A field stays one for secrets while the page shows its text.
  const secrets = new WeakSet();
  function secretFields(form) {
    return [...document.querySelectorAll('input')].filter((e) => {
      if (e.type === 'password') secrets.add(e);
      return secrets.has(e) && (form === undefined || e.form === form) && visible(e);
    });
  }
  function userField(secret) {
    const fields = [...(secret.form || document).querySelectorAll('input')];
    const before = fields.slice(0, fields.indexOf(secret))
      .filter((e) => isText(e) && !secrets.has(e)).reverse();
    return before.find((e) => /\b(username|email)\b/.test(nameOf(e))) || before.find(visible) || null;
  }
  // The first step of a login that asks for the password on its next page.
  function loneUserField() {
    return [...document.querySelectorAll('input[autocomplete]')]
      .find((e) => isText(e) && /\busername\b/.test(nameOf(e)) && visible(e)) || null;
  }

  let watching = 0;
  function attempt(form) {
    const fields = secretFields(form);
    if (!fields.length) {
      const user = loneUserField();
      if (user && user.value) tell('user', user.value);
      return;
    }
    // One is to log in. More are to choose a new one: (old,) new, repeated.
    const secret = fields.length === 1 ? fields[0]
      : fields.find((e) => e.autocomplete.includes('new-password')) || fields[fields.length > 2 ? 1 : 0];
    if (!secret.value) return;
    const user = userField(fields[0]);
    tell('login', JSON.stringify({ user: user ? user.value : '', password: secret.value }));
    // Without a new page, the form going away means that it worked.
    const id = ++watching;
    let left = 40;
    (function look() {
      if (id !== watching) return;
      if (!secret.isConnected || !visible(secret)) tell('login-gone', '');
      else if (--left) later(look, 400);
    })();
  }
  listen('submit', (ev) => attempt(ev.target));
  listen('keydown', (ev) => {
    if (!ev.isTrusted || ev.key !== 'Enter' || ev.isComposing) return;
    if (ev.target instanceof HTMLInputElement) attempt(ev.target.form);
  });
  listen('click', (ev) => {
    const el = ev.isTrusted && ev.target instanceof Element &&
      ev.target.closest('button, input[type=submit], input[type=button], input[type=image], a, [role=button]');
    if (!el) return;
    // A real link leads elsewhere, "forgot password?" for one.
    if (el.tagName === 'A' && !/^(#|javascript:|$)/.test(el.getAttribute('href') || '')) return;
    if (el.getRootNode() !== document) return;
    attempt(el.form === undefined ? el.closest('form') : el.form);
  });

  let offered = null;
  function offer() {
    const secret = secretFields()[0] || null;
    const field = secret || loneUserField();
    if (!field || field === offered) return;
    offered = field;
    tell('form', secret ? 'password' : 'user');
  }
  listen('focusin', (ev) => { if (ev.target instanceof HTMLInputElement) offer(); });

  // The field of a login the user is in. The browser puts the saved ones below
  // it, so it is told where that is, in pixels of the screen.
  let filling = false;
  let inField = false;
  // Chromium has a list of its own, of what was typed into such a field before.
  // It stays away from fields that ask for that, so ours do while they are used.
  let ourList = false;
  const said = new WeakMap();
  const nameOf = (e) => said.get(e) ?? e.autocomplete;
  function keepForUs(e) {
    if (!ourList || said.has(e) || loginField(e) !== 'user') return;
    const was = e.getAttribute('autocomplete');
    said.set(e, e.autocomplete);
    e.setAttribute('autocomplete', 'off');
    e.addEventListener('blur', () => {
      if (e.getAttribute('autocomplete') === 'off') {
        if (was === null) e.removeAttribute('autocomplete'); else e.setAttribute('autocomplete', was);
      }
      said.delete(e);
    }, { once: true });
  }
  function loginField(e) {
    if (!(e instanceof HTMLInputElement) || e.disabled || e.readOnly || !visible(e)) return '';
    const all = secretFields(e.form);
    if (!all.length) return e === loneUserField() ? 'user' : '';
    // Two of them, or one that says so, are for choosing a new password.
    const old = all.filter((s) => !s.autocomplete.includes('new-password'));
    if (!old.length || (all.length === 2 && old.length === 2)) return '';
    return e === old[0] ? 'password' : e === userField(old[0]) ? 'user' : '';
  }
  function placeOf(e) {
    const r = e.getBoundingClientRect();
    let [x, y] = [r.left, r.top];
    for (let w = window; w !== w.top; w = w.parent) {
      if (!w.frameElement) return null;
      const f = w.frameElement.getBoundingClientRect();
      x += f.left + w.frameElement.clientLeft;
      y += f.top + w.frameElement.clientTop;
    }
    const seen = window.top.visualViewport;
    const by = devicePixelRatio * seen.scale;
    return { x: (x - seen.offsetLeft) * by, y: (y - seen.offsetTop) * by, w: r.width * by, h: r.height * by };
  }
  function outOfField() {
    if (inField) tell('field', '');
    inField = false;
  }
  function tellField() {
    const e = document.activeElement;
    const kind = !filling && loginField(e);
    const place = kind && placeOf(e);
    if (!place) { outOfField(); return; }
    inField = true;
    // Who types a password does not want another one.
    tell('field', kind === 'password' && e.value ? '' : JSON.stringify({ typed: kind === 'user' ? e.value.slice(0, 200) : '', ...place }));
  }
  listen('focusin', (ev) => {
    keepForUs(ev.target);
    if (!filling) tellField();
  });
  listen('focusout', outOfField);
  listen('click', (ev) => { if (ev.isTrusted && ev.target === document.activeElement) tellField(); });
  listen('input', (ev) => { if (inField && ev.isTrusted) tellField(); });
  listen('scroll', outOfField);
  listen('resize', outOfField);
  document.addEventListener('DOMContentLoaded', () => {
    offer();
    later(() => { offer(); tell('page', secretFields().length ? 'password' : ''); }, 800);
    later(offer, 2500);
    later(() => { if (!inField) tellField(); }, 300);
  });

  function type(field, value) {
    setValue.call(field, value);
    field.dispatchEvent(new Event('input', { bubbles: true }));
    field.dispatchEvent(new Event('change', { bubbles: true }));
  }
  const actionOf = Object.getOwnPropertyDescriptor(HTMLFormElement.prototype, 'action').get;
  // Whether the form, or one of its buttons, sends over an open line.
  const sendsOpenly = (form) => /^http:/.test(actionOf.call(form)) ||
    [...document.querySelectorAll('button[formaction], input[formaction]')]
      .some((e) => e.form === form && /^http:/.test(e.formAction));
  function fill(user, password) {
    const secret = secretFields()[0];
    const field = secret ? userField(secret) : loneUserField();
    if (secret && secret.form && location.protocol === 'https:' && sendsOpenly(secret.form)) return;
    if (field && user && field.value !== user && !field.readOnly) type(field, user);
    if (secret) type(secret, password);
    if (!secret && !field) return;
    outOfField();
    filling = true;
    (secret || field).focus();  // Enter logs in
    filling = false;
  }

  // ---- Translating. The browser has it done, this decides what to translate
  // and puts the answers in place, nearest to what is on screen first.
  const SCRIPTS = [['ko', /\p{Script=Hangul}/gu], ['kana', /[\p{Script=Hiragana}\p{Script=Katakana}]/gu],
    ['zh', /\p{Script=Han}/gu], ['ru', /\p{Script=Cyrillic}/gu], ['ar', /\p{Script=Arabic}/gu],
    ['th', /\p{Script=Thai}/gu], ['hi', /\p{Script=Devanagari}/gu], ['latin', /\p{Script=Latin}/gu]];
  const LATIN = /^(en|es|fr|de|it|pt|vi|id|tr|pl|nl)$/;
  function languageOf(text, stated) {
    const n = {};
    for (const [name, pattern] of SCRIPTS) n[name] = (text.match(pattern) || []).length;
    const all = Object.values(n).reduce((a, b) => a + b, 0);
    if (all < 40) return '';
    const short = stated.toLowerCase().split(/[-_]/)[0];
    if (n.ko > all * .2) return 'ko';
    if (n.kana > all * .1) return 'ja';
    if (n.zh > all * .3) return /^zh.*(hant|tw|hk|mo)/i.test(stated) ? 'zh-Hant' : 'zh';
    if (n.latin > all * .5) return LATIN.test(short) ? short : 'en';
    if (n.ru > all * .3) return short === 'uk' ? 'uk' : 'ru';
    return ['ar', 'th', 'hi'].find((name) => n[name] > all * .3) || '';
  }
  let told = '';
  function detect() {
    if (window !== top || target || !document.body) return;
    const language = languageOf(document.body.innerText.slice(0, 4000), document.documentElement.lang || '');
    if (language && language !== told) tell('lang', told = language);
  }
  document.addEventListener('DOMContentLoaded', () => { later(detect, 600); later(detect, 2500); });

  const SKIP = 'script, style, noscript, template, textarea, code, pre, kbd, samp, math, svg, canvas, iframe, ' +
    '.notranslate, [translate=no], [contenteditable=""], [contenteditable=true]';
  let target = '';
  let units = [];             // waiting to be translated
  let asked = new Map();      // request -> its units
  let requests = 0;
  let known = new Map();      // text -> translation
  let originals = new Map();  // text node -> what it said
  let undo = [];              // how to take back the rest
  const observer = new MutationObserver(changed);
  const wordy = (text) => /\p{L}/u.test(text);
  function foreign(text) {
    const own = SCRIPTS.find(([name]) => name === (target === 'ja' ? 'kana' : target.slice(0, 2)));
    return !own || (text.match(own[1]) || []).length < (text.match(/\p{L}/gu) || []).length * .4;
  }

  // An element that is part of a sentence, with nothing but such in it.
  function inline(el) {
    const display = getComputedStyle(el).display;
    return (display === 'inline' || display === 'contents') && !el.shadowRoot && !el.matches(SKIP) && [...el.children].every(inline);
  }
  function collect(el) {
    if (el.matches && el.matches(SKIP)) return;
    if (el.shadowRoot) collect(el.shadowRoot);
    if (el.placeholder && !originals.has(el)) attribute(el, 'placeholder');
    let run = [];
    const flush = () => { sentence(run); run = []; };
    for (const child of el.childNodes) {
      if (child.nodeType === 3) {
        run.push({ node: child, top: child });
      } else if (child.nodeType === 1) {
        if (child.tagName === 'BR' || !inline(child)) { flush(); if (child.tagName !== 'BR') collect(child); continue; }
        const walker = document.createTreeWalker(child, NodeFilter.SHOW_TEXT);
        while (walker.nextNode()) run.push({ node: walker.currentNode, top: child });
      }
    }
    flush();
  }
  function sentence(run) {
    run = run.filter((p) => p.node.data.trim() && !originals.has(p.node));
    if (!run.length) return;
    const all = run.map((p) => p.node.data).join('');
    if (!wordy(all) || !foreign(all)) return;
    const clean = (text) => text.replace(/\s+/g, ' ').replace(/</g, '‹');
    const text = run.length === 1 ? clean(all)
      : run.map((p, i) => p.top === p.node ? clean(p.node.data) : `<a${i}>${clean(p.node.data)}</a${i}>`).join('');
    units.push({ run, text: text.trim(), at: run[0].node.parentElement || document.body });
  }
  function attribute(el, name) {
    const before = el[name];
    if (!before || !wordy(before) || !foreign(before)) return;
    originals.set(el, before);
    units.push({ text: before, at: el === document ? document.documentElement : el, put: (text) => { el[name] = text; undo.push(() => { el[name] = before; }); } });
  }

  function put(unit, text) {
    if (unit.put) { unit.put(text); return; }
    const { run } = unit;
    if (run.some((p) => !p.node.isConnected)) return;
    const set = (node, value) => { if (!originals.has(node)) originals.set(node, node.data); node.data = value; };
    const edges = /^(\s*)[^]*?(\s*)$/;
    text = text.replace(/‹/g, '<');
    if (run.length === 1) {
      const [, head, tail] = run[0].node.data.match(edges);
      set(run[0].node, head + text + tail);
      return;
    }
    // The answer as pieces: plain text, and the text of element number |at|.
    const pieces = [];
    const seen = new Set();
    let rest = text;
    let ok = true;
    while (rest) {
      const m = rest.match(/<a(\d+)>([^]*?)<\/a\1>/);
      const plain = m ? rest.slice(0, m.index) : rest;
      if (plain) pieces.push({ text: plain });
      if (!m) break;
      const at = Number(m[1]);
      if (seen.has(at) || !run[at] || run[at].top === run[at].node) ok = false;
      seen.add(at);
      pieces.push({ at, text: m[2] });
      rest = rest.slice(m.index + m[0].length);
    }
    const marked = run.map((p, i) => i).filter((i) => run[i].top !== run[i].node);
    const order = pieces.filter((p) => p.at !== undefined).map((p) => p.at);
    const moved = order.some((at, i) => at !== marked[i]);
    ok = ok && order.length === marked.length && !pieces.some((p) => /<\/?a\d+>/.test(p.text)) &&
      !(moved && new Set(marked.map((i) => run[i].top)).size < marked.length);
    if (!ok) {
      // The elements got lost on the way, so each part goes by itself.
      for (const p of run) sentence([p]);
      return;
    }
    const parent = run[0].top.parentNode;
    const [, head] = run[0].node.data.match(edges);
    const [, , tail] = run[run.length - 1].node.data.match(edges);
    if (pieces.length) { pieces[0].text = head + pieces[0].text; pieces[pieces.length - 1].text += tail; }
    const spare = run.filter((p) => p.top === p.node).map((p) => p.node);
    const wanted = [];
    for (const piece of pieces) {
      if (piece.at !== undefined) { set(run[piece.at].node, piece.text); wanted.push(run[piece.at].top); continue; }
      let node = spare.shift();
      if (node) set(node, piece.text);
      else { node = document.createTextNode(piece.text); originals.set(node, ''); undo.push(() => node.remove()); }
      wanted.push(node);
    }
    for (const node of spare) set(node, '');
    const places = [...new Set(wanted)];
    const inOrder = places.every((n, i) => n.parentNode === parent &&
      (i === 0 || places[i - 1].compareDocumentPosition(n) & Node.DOCUMENT_POSITION_FOLLOWING));
    if (inOrder) return;
    const before = [...parent.childNodes];
    const last = before[Math.max(...run.map((p) => before.indexOf(p.top)))].nextSibling;
    for (const n of places) parent.insertBefore(n, last);
    undo.push(() => { for (const n of before) if (n.parentNode === parent) parent.appendChild(n); });
  }

  function quietly(work) {
    observer.disconnect();
    work();
    watch();
  }
  function watch() {
    if (target) observer.observe(document.documentElement, { childList: true, characterData: true, subtree: true });
  }
  let fresh = new Set();
  function changed(records) {
    for (const r of records) {
      if (r.type === 'characterData') {  // the page wrote something new
        originals.delete(r.target);
        if (r.target.parentElement) fresh.add(r.target.parentElement);
      } else if (r.addedNodes.length) fresh.add(r.target);
    }
    if (fresh.size) later(() => {
      const roots = [...fresh].filter((n) => n.isConnected && n.nodeType === 1);
      fresh = new Set();
      if (!target) return;
      for (const el of roots) {
        if (!roots.some((other) => other !== el && other.contains(el)) && !el.closest(SKIP)) collect(el);
      }
      ask();
    }, 250);
  }

  function ask() {
    while (target && units.length && asked.size < 2) {
      if (units.length > 24) {
        const distance = new Map(units.map((u) => {
          const r = u.at.getBoundingClientRect();
          return [u, !r.width && !r.height ? 1e6 : r.bottom < 0 ? -r.bottom * 2 : Math.max(0, r.top - innerHeight)];
        }));
        units.sort((a, b) => distance.get(a) - distance.get(b));
      }
      const batch = units.splice(0, 24);
      const ready = batch.filter((u) => known.has(u.text));
      const missing = batch.filter((u) => !known.has(u.text));
      if (ready.length) quietly(() => { for (const u of ready) put(u, known.get(u.text)); });
      if (!missing.length) continue;
      asked.set(++requests, missing);
      tell('texts', JSON.stringify({ id: requests, texts: missing.map((u) => u.text) }));
    }
  }
  function translated({ id, texts }) {
    const batch = asked.get(id);
    asked.delete(id);
    if (!batch || !target) return;
    batch.forEach((u, i) => known.set(u.text, texts[i]));
    quietly(() => batch.forEach((u, i) => put(u, texts[i])));
    ask();
  }
  function translate(to) {
    original();
    if (!document.body) return;
    target = to;
    if (window === top) attribute(document, 'title');
    collect(document.body);
    watch();
    ask();
  }
  function original() {
    target = '';
    observer.disconnect();
    for (const back of undo.reverse()) back();
    for (const [node, text] of originals) if (node.nodeType === 3) node.data = text;
    units = []; asked = new Map(); known = new Map(); originals = new Map(); undo = [];
  }

  // ---- The menu of a video or a sound: what it asks for is done here.
  let pointed = null;
  listen('contextmenu', (ev) => {
    pointed = ev.composedPath().find((el) => el instanceof HTMLMediaElement) ||
      document.elementsFromPoint(ev.clientX, ev.clientY).find((el) => el instanceof HTMLMediaElement) || null;
  });
  function media(what) {
    const el = pointed;
    if (!el || !el.isConnected) return;
    if (what === 'loop') el.loop = !el.loop;
    else if (what === 'controls') el.controls = !el.controls;
    else if (what === 'picture') {
      (document.pictureInPictureElement === el ? document.exitPictureInPicture() : el.requestPictureInPicture()).catch(() => {});
    }
  }

  return (kind, value, password) => {
    if (kind === 'fill') fill(value, password);
    else if (kind === 'logins') { ourList = true; keepForUs(document.activeElement); }
    else if (kind === 'translate') translate(value);
    else if (kind === 'original') original();
    else if (kind === 'pointed') media(value);
    else if (kind === 'translated') translated(JSON.parse(value));
  };
})
