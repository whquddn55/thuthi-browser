// The panels of the Android app. The app calls thbState, thbShow, thbSuggest,
// thbResult, thbBack and thbHide; everything else goes through call().
'use strict';
const $ = (id) => document.getElementById(id);
const call = (op, args = {}) => JSON.parse(thbApp.call(op, JSON.stringify(args)));
const esc = (text) => String(text ?? '').replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);
const COLORS = { blue: '#8ab4f8', red: '#f28b82', yellow: '#fdd663', green: '#81c995', pink: '#ff8bcb', purple: '#c58af9', cyan: '#78d9ec', orange: '#fcad70', grey: '#9aa0a6' };
const LANGUAGES = { ko: '한국어', en: '영어', ja: '일본어', zh: '중국어', es: '스페인어', fr: '프랑스어', de: '독일어', it: '이탈리아어', pt: '포르투갈어', ru: '러시아어', vi: '베트남어', th: '태국어', id: '인도네시아어' };
// Pages come in more than these.
const SOURCES = { ...LANGUAGES, tr: '튀르키예어', pl: '폴란드어', nl: '네덜란드어', uk: '우크라이나어', ar: '아랍어', hi: '힌디어', sv: '스웨덴어', cs: '체코어', da: '덴마크어', fi: '핀란드어', no: '노르웨이어', el: '그리스어', he: '히브리어', hu: '헝가리어', ro: '루마니아어', ms: '말레이어', fa: '페르시아어', bn: '벵골어', tl: '타갈로그어' };
const PATHS = {
  back: 'M11 4L6 9l5 5', close: 'M4 4l10 10M14 4L4 14', plus: 'M9 3.5v11M3.5 9h11', minus: 'M3.5 9h11', more: 'M9 4v.1M9 9v.1M9 14v.1',
  star: 'M9 2.8l1.9 3.9 4.3.6-3.1 3 .7 4.2L9 12.6l-3.8 2 .7-4.2-3.1-3 4.3-.6z', history: 'M9 2.7a6.3 6.3 0 1 0 0 12.6a6.3 6.3 0 1 0 0-12.6M9 5.2V9l2.5 1.6',
  download: 'M9 3v8.2M5.8 8.4L9 11.6l3.2-3.2M3.5 14h11', key: 'M6 8.8a3 3 0 1 0 0 6a3 3 0 1 0 0-6M8.2 9.7l6.3-6.3M12 6l2.2 2.2',
  settings: 'M3 5.5h7M13.5 5.5H15M3 12.5h1.5M8 12.5h7M11.8 3.8a1.7 1.7 0 1 0 0 3.4a1.7 1.7 0 1 0 0-3.4M6.2 10.8a1.7 1.7 0 1 0 0 3.4a1.7 1.7 0 1 0 0-3.4',
  search: 'M7.8 3.2a4.6 4.6 0 1 0 0 9.2a4.6 4.6 0 1 0 0-9.2M11.3 11.3L15 15', share: 'M9 11V3M6 5.6L9 2.8l3 2.8M5 8H3.8v7h10.4V8H13',
  print: 'M5 6.5V3h8v3.5M4.5 12.5H3v-6h12v6h-1.5M5.5 10.5h7V15h-7z', desktop: 'M2.8 3.6h12.4v8.4H2.8zM6.5 15h5M9 12v3',
  translate: 'M2.5 4.5h7M6 2.8v1.7M8 4.5c-.5 2.6-2.4 4.7-5 5.8M4 6.8c.8 1.5 2.2 2.7 4 3.4M8.8 15L12 7.5 15.2 15M9.8 12.7h4.4',
  home: 'M3 8.5L9 3l6 5.5M4.8 7.2V15h8.4V7.2', mask: 'M2.5 8.5h13M4.5 8.3l1.3-4.8h6.4l1.3 4.8M5.7 10.1a2.1 2.1 0 1 0 0 4.2a2.1 2.1 0 1 0 0-4.2M12.3 10.1a2.1 2.1 0 1 0 0 4.2a2.1 2.1 0 1 0 0-4.2M7.8 12q1.2-.7 2.4 0',
  spaces: 'M2.7 5.3h4.1l1.5 1.6h7v6.7H2.7z', folder: 'M2.7 5.3h4.1l1.5 1.6h7v6.7H2.7z', info: 'M9 2.5a6.5 6.5 0 1 0 0 13a6.5 6.5 0 1 0 0-13M9 8.2v4M9 5.6v.1',
  undo: 'M4 8h7a3.5 3.5 0 0 1 0 7H7M7 5L4 8l3 3', copy: 'M6 6h8.5v8.5H6zM4 11.5H3V3h8.5v1', sound: 'M3 7v4h2.4L9 14V4L5.4 7zM11.6 6.8a3 3 0 0 1 0 4.4M13.6 4.8a6 6 0 0 1 0 8.4',
  mute: 'M3 7v4h2.4L9 14V4L5.4 7zM12 7l4 4M16 7l-4 4', trash: 'M3.5 5h11M7 5V3.4h4V5M5 5l.6 9.6h6.8L13 5M7.7 7.6v4.2M10.3 7.6v4.2',
  edit: 'M3.5 14.5l.7-3 7.8-7.8 2.3 2.3-7.8 7.8z', tab: 'M2.8 4h12.4v10H2.8zM2.8 7.2h12.4', up: 'M4.5 11L9 6.5l4.5 4.5', down: 'M4.5 7L9 11.5 13.5 7', fill: 'M4 14L13 5M7 5h6v6',
  forward: 'M7 4l5 5-5 5', menu: 'M3.5 5h11M3.5 9h11M3.5 13h11', reload: 'M14.2 9a5.2 5.2 0 1 1-1.5-3.7M13 2.5v3.1H9.9', grip: 'M4 7h10M4 11h10',
  favorites: 'M7.5 2.8l1.6 3.3 3.6.5-2.6 2.5.6 3.6-3.2-1.7-3.2 1.7.6-3.6L2.3 6.6l3.6-.5zM12.5 11.5h3M12.5 14.5h3', top: 'M9 15V6M5 9.5L9 5.5l4 4M4 3h10',
  text: 'M2.5 14L6.5 4l4 10M3.9 10.6h5.2M11.3 14l2.2-5.6 2.2 5.6M12 12.2h3', computer: 'M4 3.8h10v7.4H4zM2 14.2h14', image: 'M3 3.8h12v10.4H3zM3 12l3.4-3.4 2.8 2.8 1.9-1.9L15 13.2M11.6 6.7v.1',
  mail: 'M2.8 4.5h12.4v9H2.8zM2.8 5l6.2 4.9L15.2 5', phone: 'M5 3h2.4l1.1 3.1-1.6 1.2a8 8 0 0 0 3.8 3.8l1.2-1.6 3.1 1.1V13a2 2 0 0 1-2 2A10.4 10.4 0 0 1 3 5a2 2 0 0 1 2-2z',
  scan: 'M3 6.5V3h3.5M11.5 3H15v3.5M15 11.5V15h-3.5M6.5 15H3v-3.5M3 9h12',
};
const icon = (name) => `<svg viewBox="0 0 18 18" aria-hidden="true"><path d="${PATHS[name]}"/></svg>`;
const button = (name, label, op, data = '') => `<button class="icon" aria-label="${label}" data-op="${op}" ${data}>${icon(name)}</button>`;
const host = (url) => { try { return new URL(url).host; } catch { return url; } };
const own = (url) => url.startsWith('https://thuthi-browser.invalid/');
const titleOf = (t) => own(t.url) ? '새 탭' : t.title || host(t.url);
const site = (icon64, title) => `<span class="site">${icon64 ? `<img src="${esc(icon64)}" alt="">` : esc([...(title || '•')][0])}</span>`;
const row = (op, data, lead, name, desc, extra = '') =>
  `<button class="row" data-op="${op}" ${data}>${lead}<span class="text"><span class="name">${esc(name)}</span>${desc ? `<span class="desc">${esc(desc)}</span>` : ''}</span>${extra}</button>`;

let S = null;             // what the app last said
let stack = [];           // [{ view, ...what it is about }]
let suggestions = null;
let message = '';         // what went wrong, below the form
let number = 0;
let way = '';             // where the next drawing comes from: in, back, up
const waiting = new Map();
const top_ = () => stack[stack.length - 1];

function go(view, about = {}) { message = ''; way = stack.length ? 'in' : 'up'; stack.push({ view, ...about }); render(true); }
function back() {
  if (top_()?.revealed) top_().revealed = null;
  message = '';
  stack.pop();
  if (!stack.length) { call('close'); return false; }
  way = 'back';
  render(true);
  return true;
}
// Slow work, or work with secrets: the answer comes through thbResult.
function later(op, args, then) {
  waiting.set(++number, then);
  message = '';
  call(op, { ...args, number });
}

// ---- the views: { title, sheet, html }

const SYSTEMS = { linux: '리눅스', windows: 'Windows', macOS: 'macOS', android: '안드로이드', iOS: 'iOS' };
/** The user's devices, which only the computer can see. */
function tailnet(net) {
  if (!net.address) return '';
  const line = (d, about, on) => `<div class="row"><span class="dot ${on ? 'on' : ''}"></span><span class="text"><span class="name">${esc(d.name)}</span><span class="desc">${about} · ${esc(d.address)}</span></span></div>`;
  return `<h2>Tailscale 기기 (켜짐 ${net.devices.filter((d) => d.online).length + 1}대)</h2><div class="card">${line(net, 'PC', true)}${net.devices.map((d) =>
    line(d, d.address === S.nearby.address ? '이 폰' : `${SYSTEMS[d.os] || esc(d.os)}, ${d.online ? '켜져 있음' : '꺼져 있음'}`, d.online)).join('')}</div>`;
}

const megabytes = (n) => `${Math.max(1, Math.round(n / 1e6))}MB`;
function updateStatus() {
  const u = S.update;
  return {
    current: () => u.checked ? `최신 버전입니다. ${new Date(u.checked).toLocaleString('ko', { month: 'long', day: 'numeric', hour: 'numeric', minute: '2-digit' })}에 확인함` : '새 버전이 있는지 곧 확인합니다',
    checking: () => '새 버전이 있는지 확인하는 중입니다',
    found: () => `새 버전(${u.next}, ${megabytes(u.size)})이 있습니다`,
    loading: () => `새 버전(${u.next})을 받는 중입니다. ${u.percent}%`,
    ready: () => `새 버전(${u.next})이 준비되었습니다`,
    installing: () => `새 버전(${u.next})을 설치하는 중입니다`,
    failed: () => u.error,
  }[u.state]();
}
function updateButton() {
  const { state, next } = S.update;
  if (['found', 'ready'].includes(state) || (state === 'failed' && next)) return '<button class="btn primary" data-op="view" data-view="update">업데이트</button>';
  return `<button class="btn" data-op="updateCheck" ${['current', 'failed'].includes(state) ? '' : 'disabled'}>${state === 'failed' ? '다시 하기' : '지금 확인'}</button>`;
}

const VIEWS = {
  menu() {
    const p = S.page;
    const off = p.web ? '' : 'disabled';
    const tool = (name, label, op, more = '') => `<button class="tool" data-op="${op}" ${more}>${icon(name)}<span>${label}</span></button>`;
    const news = ['ready', 'found', 'loading'].includes(S.update.state) ? `<div class="card">${row('view', 'data-view="update"', '<span class="dot on"></span>', '업데이트', updateStatus())}</div>` : '';
    return { sheet: true, html: `${news}
      <div class="tools">
        <button class="tool ${p.favorite ? 'on' : ''}" data-op="toggleFavorite" ${off}>${icon('star')}<span>${p.favorite ? '즐겨찾기됨' : '즐겨찾기 추가'}</span></button>
        ${tool('share', '공유', 'share', off)}
        ${tool('search', '페이지에서 찾기', 'find', off)}
        <button class="tool ${p.translated ? 'on' : ''}" data-op="view" data-view="translate" ${off}>${icon('translate')}<span>번역</span></button>
        <button class="tool ${p.desktop ? 'on' : ''}" data-op="desktop" ${off}>${icon('desktop')}<span>PC 화면</span></button>
        ${tool('home', '홈 화면에 추가', 'addToHome', off)}
        ${tool('print', '인쇄·PDF', 'print', off)}
        ${tool('text', '글자 크기', 'view', 'data-view="textSize"')}
        ${tool('info', '사이트 정보', 'view', `data-view="site" ${off}`)}
      </div>
      <h2>브라우저</h2>
      <div class="tools">
        ${tool('star', '즐겨찾기', 'view', 'data-view="favorites"')}
        ${tool('history', '방문 기록', 'view', 'data-view="history"')}
        ${tool('download', '다운로드', 'view', 'data-view="downloads"')}
        ${tool('key', '비밀번호', 'view', 'data-view="passwords"')}
        ${tool('mask', '시크릿 탭', 'newPrivate', S.canBePrivate ? '' : 'disabled')}
        ${tool('undo', '닫은 탭 열기', 'reopen', S.closed ? '' : 'disabled')}
        ${tool('spaces', '작업 공간', 'view', 'data-view="workspaces"')}
        ${tool('settings', '설정', 'view', 'data-view="settings"')}
        ${tool('computer', S.link.state === 'linked' ? 'PC' : 'PC 연결', 'view', 'data-view="pc"')}
        ${S.link.state === 'linked' && !p.private ? tool('share', 'PC로 보내기', 'linkSend', off) : ''}
      </div>` };
  },

  tabs(v) {
    v.private ??= S.page.private;
    v.thumbnails ??= call('thumbnails');
    const mine = S.tabs.filter((t) => t.private === v.private);
    const card = (t) => `<div class="tab ${t.active ? 'active' : ''}" data-move="tab${t.id}" data-id="${t.id}">
      <div class="head">${t.icon ? `<img src="${esc(t.icon)}" alt="">` : ''}${t.muted ? icon('mute') : t.playing ? icon('sound') : ''}<span class="name">${esc(titleOf(t))}</span>${button('close', '탭 닫기', 'closeTab', `data-id="${t.id}"`)}</div>
      <button class="open" data-op="select" data-id="${t.id}" aria-label="${esc(titleOf(t))}">${v.thumbnails[t.id] ? `<img src="${v.thumbnails[t.id]}" alt="">` : site(t.icon, titleOf(t))}</button>
      ${button('more', '탭 메뉴', 'view', `data-view="tab" data-id="${t.id}"`).replace('"icon"', '"icon more"')}
    </div>`;
    const grid = (list) => list.length ? `<div class="tabs">${list.map(card).join('')}</div>` : '';
    const groups = S.groups.map((g) => [g, mine.filter((t) => t.group === g.id)]).filter(([, list]) => list.length);
    return {
      head: `${button('close', '닫기', 'back')}<div class="kinds">
        <button data-op="kind" data-private="" aria-pressed="${!v.private}">탭 ${S.tabs.filter((t) => !t.private).length}</button>
        ${S.canBePrivate ? `<button data-op="kind" data-private="1" aria-pressed="${v.private}">시크릿 ${S.tabs.filter((t) => t.private).length}</button>` : ''}
      </div>${button('trash', '모두 닫기', 'view', `data-view="closeAll" ${mine.length ? '' : 'disabled'}`)}${button('plus', '새 탭', 'newTab')}`,
      html: groups.map(([g, list]) => `<div class="grouphead"><span class="chip" style="background:${COLORS[g.color] || COLORS.grey}">${esc(g.name || '그룹')}</span>
          ${button('more', '그룹 메뉴', 'view', `data-view="group" data-id="${g.id}"`)}</div>${grid(list)}`).join('') +
        (groups.length && mine.some((t) => !t.group) ? '<h2>그룹 없음</h2>' : '') + grid(mine.filter((t) => !groups.some(([g]) => g.id === t.group))) +
        (mine.length ? '' : `<div class="empty">${v.private ? '시크릿 탭이 없습니다.' : '열린 탭이 없습니다.'}</div>`),
    };
  },

  tab(v) {
    const t = S.tabs.find((x) => x.id === v.id);
    if (!t) return null;
    return { sheet: true, title: titleOf(t), html:
      row('groupNew', `data-id="${t.id}"`, icon('plus'), '새 그룹에 넣기') +
      S.groups.filter((g) => g.id !== t.group).map((g) => row('setGroup', `data-id="${t.id}" data-group="${g.id}"`,
        `<span class="chip" style="background:${COLORS[g.color]}">&nbsp;</span>`, `${g.name || '그룹'}에 넣기`)).join('') +
      (t.group ? row('setGroup', `data-id="${t.id}" data-group="0"`, icon('undo'), '그룹에서 빼기') : '') +
      row('mute', `data-id="${t.id}"`, icon(t.muted ? 'sound' : 'mute'), t.muted ? '소리 켜기' : '소리 끄기') +
      row('duplicate', `data-id="${t.id}"`, icon('copy'), '탭 복제') +
      row('closeOthers', `data-id="${t.id}"`, icon('close'), '다른 탭 모두 닫기') };
  },

  // After a long press on back or forward.
  pages(v) {
    const { at, items } = v.about ??= { at: 0, items: [], ...call('pages') };
    const near = items.map((p, i) => ({ ...p, i }));
    const list = v.why === 'forward' ? near.slice(at + 1) : near.slice(0, at).reverse();
    return { sheet: true, title: v.why === 'forward' ? '앞 페이지' : '이전 페이지', html:
      list.slice(0, 30).map((p) => { const title = own(p.url) ? '새 탭' : p.title || host(p.url);
        return row('jump', `data-to="${p.i}"`, site(p.icon, title), title, own(p.url) ? '' : host(p.url)); }).join('') +
      (S.page.private ? '' : row('view', 'data-view="history"', `<span class="site">${icon('history')}</span>`, '방문 기록 모두 보기')) };
  },

  // After a long press on something in a page.
  link(v) {
    const m = v.about ??= call('linkMenu');
    if (!m.choices) return null;
    const picture = m.picture.startsWith('data:image/') ? m.picture : '';
    return { sheet: true, title: m.title, html: `${m.link || picture ? `<div class="about">${picture ? `<img src="${esc(picture)}" alt="">` : ''}<span>${esc(m.link)}</span></div>` : ''}` +
      m.choices.map((c, i) => row('linkDo', `data-id="${i}"`, icon(c.icon), c.label)).join('') };
  },

  shortcuts(v) {
    v.about ??= call('shortcuts');
    const { items, most, usual } = v.about;
    return { title: '바로가기', right: `<button class="btn quiet" data-op="usualShortcuts" ${usual ? 'disabled' : ''}>처음대로</button>`, html: `
      ${items.length ? `<div class="card" id="order">${items.map((s, i) => `<div class="line" data-move="short${esc(s.title + s.url)}" data-tool="${i}">
        ${row('view', `data-view="shortcut" data-at="${i}"`, site('', s.title), s.title, host(s.url))}${button('close', `${esc(s.title)} 빼기`, 'removeShortcut', `data-at="${i}"`)}<span class="icon grip" data-grip aria-label="${esc(s.title)} 옮기기">${icon('grip')}</span></div>`).join('')}</div>
      <div class="note">누르면 이름과 주소를 바꾸고, 오른쪽 손잡이를 끌면 순서가 바뀝니다.</div>` : '<div class="note">바로가기가 없습니다.</div>'}
      <div class="actions"><button class="btn primary" data-op="view" data-view="shortcut" data-at="-1" ${items.length < most ? '' : 'disabled'}>${items.length < most ? '바로가기 추가' : `${most}개까지 넣을 수 있습니다`}</button></div>` };
  },
  shortcut(v) {
    const { items } = stack.find((s) => s.view === 'shortcuts').about;
    const now = items[v.at] || { title: '', url: '' };
    // Typing an address on a phone is tiresome, and mostly it is one that was visited.
    v.seen ??= items[v.at] ? [] : call('history', { search: '' }).items.map((h) => ({ title: h.title || host(h.url), url: h.url }))
      .filter((h, i, all) => all.findIndex((x) => host(x.url) === host(h.url)) === i && !items.some((s) => host(s.url) === host(h.url))).slice(0, 6);
    return { sheet: true, title: items[v.at] ? '바로가기 바꾸기' : '바로가기 추가', html: `
      <label class="field">이름<input class="input" id="name" value="${esc(now.title)}" maxlength="40"></label>
      <label class="field">주소<input class="input" id="url" value="${esc(now.url)}" inputmode="url" autocapitalize="off" data-last></label>
      ${message ? `<div class="note wrong">${esc(message)}</div>` : ''}
      <div class="actions"><button class="btn primary" data-op="setShortcut" data-enter>저장</button></div>
      ${v.seen.length ? `<h2>최근에 본 사이트에서 고르기</h2>${v.seen.map((h) => row('pickSite', `data-title="${esc(h.title)}" data-url="${esc(h.url)}"`, site('', h.title), h.title, host(h.url))).join('')}` : ''}` };
  },

  group(v) {
    const g = v.id ? S.groups.find((x) => x.id === v.id) : { name: '', color: Object.keys(COLORS)[S.groups.length % 9] };
    if (!g) return null;
    v.color ??= g.color;
    return { sheet: true, title: v.id ? '탭 그룹' : '새 그룹', html: `
      <label class="field">이름<input class="input" id="name" value="${esc(g.name)}" maxlength="40"></label>
      <div class="colors">${Object.entries(COLORS).map(([n, c]) => `<button data-op="color" data-color="${n}" aria-label="${n}" aria-pressed="${n === v.color}" style="background-color:${c}"></button>`).join('')}</div>
      <div class="actions">${v.id ? `<button class="btn" data-op="ungroup">그룹 풀기</button><button class="btn danger" data-op="groupClose">탭 모두 닫기</button>` : ''}
        <button class="btn primary" data-op="groupSave" data-enter>저장</button></div>` };
  },

  textSize() {
    const size = (key, name, from, to) => `<div class="size"><div class="head"><span>${name}</span><button class="btn quiet" data-op="sizeReset" data-key="${key}" ${S.settings[key] === 100 ? 'disabled' : ''}>100%로</button></div>
      <div class="slide">${button('minus', `${name} 작게`, 'size', `data-key="${key}" data-by="-5" ${S.settings[key] <= from ? 'disabled' : ''}`)}
        <input type="range" min="${from}" max="${to}" step="5" value="${S.settings[key]}" data-size="${key}" aria-label="${name}">
        ${button('plus', `${name} 크게`, 'size', `data-key="${key}" data-by="5" ${S.settings[key] >= to ? 'disabled' : ''}`)}<output>${S.settings[key]}%</output></div></div>`;
    return { sheet: true, title: '글자 크기', html: size('textSize', '웹 페이지', 50, 200) + size('uiSize', '메뉴와 설정, 주소 표시줄', 80, 150) +
      '<div class="note">글자와 함께 그림과 여백도 같은 비율로 바뀝니다.</div>' };
  },

  closeAll() {
    const secret = stack.find((s) => s.view === 'tabs')?.private;
    return { sheet: true, title: `${secret ? '시크릿 ' : ''}탭을 모두 닫을까요?`, html: `<div class="actions"><button class="btn" data-op="back">취소</button>
      <button class="btn danger" data-op="closeAll">모두 닫기</button></div>` };
  },

  favorites(v) {
    v.items ??= call('favorites').items;
    const parent = v.parent || 0;
    const here = v.items.filter((f) => f.parent === parent);
    const folder = v.items.find((f) => f.id === parent);
    return { title: folder ? folder.title : '즐겨찾기', right: button('plus', '새 폴더', 'view', 'data-view="folder"') + (parent ? '' : button('more', '더 보기', 'view', 'data-view="favoritesMenu"')), html:
      here.map((f) => `<div class="line">${f.folder ? row('view', `data-view="favorites" data-parent="${f.id}"`, `<span class="site">${icon('folder')}</span>`, f.title, `${v.items.filter((x) => x.parent === f.id).length}개`)
        : row('open', `data-url="${esc(f.url)}"`, site(f.icon, f.title), f.title, host(f.url))}${button('more', '편집', 'view', `data-view="favorite" data-id="${f.id}"`)}</div>`).join('') ||
      `<div class="empty">${parent ? '빈 폴더입니다.' : '즐겨찾기가 없습니다. 메뉴의 별표를 누르면 보고 있는 페이지가 추가됩니다.'}</div>` };
  },
  favoritesMenu: () => ({ sheet: true, title: '즐겨찾기', html: row('importFavorites', '', icon('download'), 'HTML 파일에서 가져오기', 'Chrome, Edge, Samsung Internet 등에서 내보낸 파일') + row('exportFavorites', '', icon('share'), 'HTML 파일로 내보내기') }),
  folder: () => ({ sheet: true, title: '새 폴더', html: `<label class="field">이름<input class="input" id="name" maxlength="80"></label><div class="actions"><button class="btn primary" data-op="addFolder" data-enter>만들기</button></div>` }),
  favorite(v) {
    const items = call('favorites').items;
    const f = items.find((x) => x.id === v.id);
    if (!f) return null;
    const inside = (x) => { for (let at = x; at; at = items.find((y) => y.id === at.parent)) if (at.id === f.id) return true; return false; };
    return { sheet: true, title: f.folder ? '폴더 편집' : '즐겨찾기 편집', html: `
      <label class="field">이름<input class="input" id="name" value="${esc(f.title)}"></label>
      ${f.folder ? '' : `<label class="field">주소<input class="input" id="url" value="${esc(f.url)}" inputmode="url" autocapitalize="off"></label>`}
      <label class="field">폴더<select class="input" id="parent"><option value="0">즐겨찾기</option>${items.filter((x) => x.folder && !inside(x)).map((x) => `<option value="${x.id}" ${x.id === f.parent ? 'selected' : ''}>${esc(x.title)}</option>`).join('')}</select></label>
      <div class="actions">${button('up', '위로', 'moveFavorite')}${button('down', '아래로', 'moveFavorite', 'data-down="1"')}
        <button class="btn danger" data-op="removeFavorite">삭제</button><button class="btn primary" data-op="updateFavorite" data-enter>저장</button></div>
      ${f.folder ? '<div class="note">폴더를 삭제하면 안에 있는 것도 함께 삭제됩니다.</div>' : ''}` };
  },

  history(v) {
    v.items ??= call('history', { search: v.search || '' }).items;
    let day = '';
    return { title: '방문 기록', right: button('trash', '기록 지우기', 'view', 'data-view="clear"'), html:
      `<input class="input" id="search" type="search" placeholder="기록에서 찾기" value="${esc(v.search)}"><div id="found">` +
      (v.items.map((h) => {
        const at = new Date(h.time);
        const now = at.toLocaleDateString('ko-KR', { month: 'long', day: 'numeric', weekday: 'short' });
        const head = now === day ? '' : `<h2>${day = now}</h2>`;
        return `${head}<div class="line">${row('open', `data-url="${esc(h.url)}"`, site('', h.title || host(h.url)), h.title || host(h.url), `${at.toLocaleTimeString('ko-KR', { hour: '2-digit', minute: '2-digit' })} · ${host(h.url)}`)}${button('close', '기록에서 지우기', 'forget', `data-url="${esc(h.url)}" data-time="${h.time}"`)}</div>`;
      }).join('') || `<div class="empty">${v.search ? '찾는 기록이 없습니다.' : '방문 기록이 없습니다.'}</div>`) +
      (v.items.length < 300 ? '' : `<div class="note">${v.search ? '더 있습니다. 낱말을 더 넣어 보세요.' : '더 오래된 것은 위에서 찾을 수 있습니다.'}</div>`) + '</div>' };
  },
  clear(v) {
    v.what ??= { history: true, cookies: false, cache: false, permissions: false };
    const check = (key, name, desc) => `<button class="row wide" role="switch" aria-checked="${v.what[key]}" data-op="what" data-key="${key}"><span class="text"><span class="name">${name}</span><span class="desc">${desc}</span></span><span class="switch"></span></button>`;
    return { title: '인터넷 사용 기록 지우기', html: `<div class="card">
      ${check('history', '방문 기록', '아래에서 고른 기간')}${check('cookies', '쿠키와 사이트 데이터', '모든 사이트에서 로그아웃됩니다')}
      ${check('cache', '캐시', '저장해 둔 이미지와 파일')}${check('permissions', '사이트 권한', '허용하거나 차단한 것을 모두 되돌립니다')}</div>
      <label class="field">방문 기록 기간<select class="input" id="since">${[['지난 1시간', 1], ['지난 24시간', 24], ['지난 7일', 168], ['지난 4주', 672], ['전체 기간', 0]].map(([n, h]) => `<option value="${h}" ${h === 0 ? 'selected' : ''}>${n}</option>`).join('')}</select></label>
      <div class="note">저장한 비밀번호와 즐겨찾기는 지우지 않습니다.</div>
      <div class="actions"><button class="btn primary" data-op="clearData" ${Object.values(v.what).some(Boolean) ? '' : 'disabled'}>지우기</button></div>` };
  },

  downloads(v) {
    if (!v.timer) {
      const poll = () => {
        if (shown.page.v !== v) { v.timer = 0; return; }
        const now = call('downloads');
        S.downloads = now.items;
        render();
        v.timer = now.running ? setTimeout(poll, 700) : 0;
      };
      v.timer = setTimeout(poll, 0);
    }
    const size = (n) => n > 1048576 ? `${(n / 1048576).toFixed(1)}MB` : `${Math.ceil(n / 1024)}KB`;
    const said = { done: '완료', failed: '실패', cancelled: '취소됨' };
    return { title: '다운로드', right: S.downloads.some((d) => d.state !== 'running') ? button('trash', '목록 비우기', 'clearDownloads') : '', html:
      S.downloads.map((d) => `<div class="line"><button class="row" data-op="openDownload" data-id="${d.id}" ${d.state === 'done' ? '' : 'disabled'}><span class="site">${icon('download')}</span><span class="text"><span class="name">${esc(d.name)}</span>
        ${d.state === 'running' ? `<span class="desc">${size(d.got)}${d.size > 0 ? ` / ${size(d.size)}` : ''}</span><span class="bar" style="display:block"><i style="width:${d.size > 0 ? d.got / d.size * 100 : 30}%"></i></span>` : `<span class="desc">${said[d.state]}</span>`}</span></button>
        ${d.state === 'running' ? button('close', '취소', 'cancelDownload', `data-id="${d.id}"`) : ''}</div>`).join('') || '<div class="empty">내려받은 파일이 없습니다.</div>' };
  },

  workspaces: () => ({ title: '작업 공간', html: `<div class="note" style="margin-top:0">지금 열린 탭을 이름으로 저장해 두고 나중에 한꺼번에 엽니다.</div>
    <label class="field">이름<input class="input" id="name" maxlength="40"></label>
    <div class="actions"><button class="btn primary" data-op="saveWorkspace" data-enter ${S.tabs.some((t) => !t.private && !own(t.url)) ? '' : 'disabled'}>열린 탭 저장</button></div>
    <h2></h2>${S.workspaces.map((w) => `<div class="line">${row('openWorkspace', `data-id="${w.id}"`, `<span class="site">${icon('spaces')}</span>`, w.name, `탭 ${w.urls.length}개`)}${button('trash', '삭제', 'removeWorkspace', `data-id="${w.id}"`)}</div>`).join('')}` }),

  site() {
    const p = S.page;
    const names = { camera: '카메라', microphone: '마이크', location: '위치', popups: '팝업' };
    const pick = (what) => { const now = p.permissions[what]; return `<select class="pick" data-permission="${what}" aria-label="${names[what]}">
      ${[['', what === 'popups' ? '기본값' : '물어보기'], ['true', '허용'], ['false', '차단']].map(([value, name]) => `<option value="${value}" ${String(now ?? '') === value ? 'selected' : ''}>${name}</option>`).join('')}</select>`; };
    return { sheet: true, title: host(p.url), html: `
      <div class="row wide">${icon(p.secure ? 'key' : 'info')}<span class="text"><span class="name">${p.secure ? '이 연결은 안전합니다' : '이 연결은 안전하지 않습니다'}</span>
        <span class="desc">${p.secure ? '주고받는 내용을 다른 사람이 볼 수 없습니다.' : '비밀번호나 카드 번호를 넣지 마세요.'}</span></span></div>
      ${p.private ? '' : `<h2>권한</h2><div class="card">${Object.keys(names).map((what) => `<label class="row"><span class="text">${names[what]}</span>${pick(what)}</label>`).join('')}</div>`}
      <div class="actions"><button class="btn" data-op="copyUrl">주소 복사</button>${p.private ? '' : '<button class="btn danger" data-op="clearSite">쿠키와 데이터 지우기</button>'}</div>` };
  },

  translate() {
    const p = S.page;
    const known = (code) => SOURCES[code] ? code : SOURCES[code.slice(0, 2)] ? code.slice(0, 2) : 'en';
    const from = known(p.language || 'en');
    const to = S.settings.translateTo === from ? (from === 'ko' ? 'en' : 'ko') : S.settings.translateTo;
    const select = (id, name, value, all) => `<label class="field">${name}<select class="input" id="${id}">${Object.entries(all).map(([c, n]) => `<option value="${c}" ${c === value ? 'selected' : ''}>${n}</option>`).join('')}</select></label>`;
    return { sheet: true, title: '페이지 번역', html: `${select('from', '원문', from, SOURCES)}${select('to', '번역', to, LANGUAGES)}
      <div class="note">번역은 이 폰 안에서 하고 내용을 밖으로 보내지 않습니다. 언어마다 처음 한 번은 약 30MB를 내려받습니다.</div>
      <div class="actions">${p.translated ? '<button class="btn" data-op="original">원문 보기</button>' : ''}<button class="btn primary" data-op="translate">번역</button></div>` };
  },

  settings() {
    const s = S.settings;
    const flag = (key, name, desc = '') => `<button class="row wide" role="switch" aria-checked="${s[key]}" data-op="flag" data-key="${key}"><span class="text"><span class="name">${name}</span>${desc ? `<span class="desc">${desc}</span>` : ''}</span><span class="switch"></span></button>`;
    const pick = (key, name, options, desc = '') => `<label class="row wide"><span class="text"><span class="name">${name}</span>${desc ? `<span class="desc">${desc}</span>` : ''}</span><select class="pick" data-key="${key}">
      ${options.map(([value, text]) => `<option value="${value}" ${String(s[key]) === String(value) ? 'selected' : ''}>${text}</option>`).join('')}</select></label>`;
    return { title: '설정', html: `
      <h2>기본</h2><div class="card">
        <button class="row wide" data-op="becomeDefault" ${S.isDefault ? 'disabled' : ''}><span class="text"><span class="name">기본 브라우저로 쓰기</span><span class="desc">${S.isDefault ? '이미 기본 브라우저입니다' : '다른 앱의 링크를 여기서 엽니다'}</span></span></button>
        ${pick('searchEngine', '검색 엔진', [['google', 'Google'], ['naver', 'NAVER'], ['bing', 'Bing']])}
        ${flag('searchSuggestions', '검색어 추천', '주소창에 쓰는 글자를 검색 엔진에 보내 추천을 받습니다. 주소로 보이는 글과 시크릿 탭에서 쓰는 글은 보내지 않습니다')}
        ${row('view', 'data-view="shortcuts"', '', '시작 페이지 바로가기', '추가하고, 빼고, 순서를 바꿉니다')}
        ${flag('restoreTabs', '이전 탭 다시 열기')}</div>
      <h2>모양</h2><div class="card">
        ${pick('theme', '테마', [['system', '시스템'], ['light', '밝게'], ['dark', '어둡게']])}
        ${row('view', 'data-view="textSize"', '', '글자 크기', `웹 페이지 ${s.textSize}%, 메뉴와 설정 ${s.uiSize}%`)}
        ${flag('addressBottom', '주소 표시줄을 아래에')}
        ${flag('fixAddress', '주소 표시줄 고정', '끄면 아래로 읽는 동안 숨고, 위로 올리면 다시 나옵니다')}
        ${flag('fixToolbar', '하단 도구 모음 고정', '끄면 아래로 읽는 동안 숨고, 위로 올리면 다시 나옵니다')}
        ${row('view', 'data-view="toolbar"', '', '하단 도구 모음 편집', '버튼을 고르고 순서를 바꿉니다')}</div>
      <h2>PC</h2><div class="card">
        ${row('view', 'data-view="pc"', '', S.link.state === 'linked' ? S.link.name : 'PC 연결', S.link.state === 'linked' ? '연결됨' : 'PC용 thuthi-browser와 페이지·즐겨찾기를 주고받습니다')}</div>
      <h2>번역</h2><div class="card">
        ${flag('offerTranslation', '다른 언어 페이지에서 번역 묻기')}
        ${pick('translateTo', '번역할 언어', Object.entries(LANGUAGES))}</div>
      <h2>비밀번호</h2><div class="card">
        ${flag('savePasswords', '비밀번호 저장과 채우기', '이 브라우저 안의 금고에만 보관합니다')}
        ${pick('lockVault', '금고 자동 잠금', [[5, '5분'], [15, '15분'], [60, '1시간'], [0, '앱을 닫을 때까지 열어 둠']])}</div>
      <h2>개인 정보와 다운로드</h2><div class="card">
        ${flag('blockPopups', '팝업 차단', '누르지 않았는데 열리는 팝업만 막습니다')}
        ${flag('askDownload', '저장할 위치를 매번 묻기')}
        <button class="row" data-op="view" data-view="clear"><span class="text">인터넷 사용 기록 지우기</span></button></div>
      <h2>에이전트</h2><div class="card">
        ${flag('remote', 'USB로 연결한 컴퓨터에서 조종', '켜 둔 동안 그 컴퓨터가 이 브라우저의 모든 페이지를 볼 수 있습니다. 그래서 금고는 잠기고 시크릿 탭은 닫힙니다.')}</div>
      <h2>정보</h2><div class="card"><div class="row wide"><span class="text"><span class="name">thuthi-browser ${esc(S.version)}</span><span class="desc">${esc(updateStatus())}</span></span>${updateButton()}</div>
        ${flag('autoUpdate', '자동 업데이트', '와이파이에서 새 버전을 미리 받아 두고, 밤에 충전하는 동안 바꿉니다. 허용해 둔 권한은 그대로 남습니다.')}
        <div class="row wide"><span class="text"><span class="name">엔진</span><span class="desc">${esc(S.engine)}</span></span></div></div>` };
  },

  update() {
    const u = S.update;
    if (!u.next) return { title: '업데이트', html: `<div class="empty">${esc(updateStatus())}</div>` };
    const hidden = S.tabs.filter((t) => t.private).length;
    return { title: '업데이트', html: `
      <div class="note" style="margin-top:0">${esc(updateStatus())}</div>
      ${u.state === 'failed' || !hidden ? '' : `<div class="note wrong">시크릿 탭 ${hidden}개가 닫힙니다.</div>`}
      <div class="note">앱이 닫히고 몇 초 안에 바뀝니다. 그다음 다시 열어 주세요. 열린 탭, 비밀번호, 허용해 둔 권한은 그대로입니다.</div>
      ${u.allowed ? '' : '<div class="note">처음 한 번만 휴대폰 설정이 열립니다. thuthi-browser의 "이 출처 허용"을 켜고 돌아오면 이어서 설치합니다. 다음부터는 묻지 않습니다.</div>'}
      <div class="actions"><button class="btn" data-op="updateNotes">바뀐 점</button>
        <button class="btn primary" data-op="updateInstall" ${['loading', 'installing', 'checking'].includes(u.state) ? 'disabled' : ''}>업데이트</button></div>` };
  },

  toolbar() {
    const now = S.settings.toolbar.split(',');
    const line = (id, more) => `<div class="line" data-move="tool${id}" ${now.includes(id) ? `data-tool="${id}"` : ''}>${more(id)}</div>`;
    const lead = (id) => `<span class="site">${icon(S.buttons[id].icon)}</span><span class="text"><span class="name">${S.buttons[id].label}</span></span>`;
    const full = now.length >= S.mostButtons;
    return { title: '하단 도구 모음', right: `<button class="btn quiet" data-op="toolReset" ${S.settings.toolbar === 'back,forward,newTab,tabs,menu' ? 'disabled' : ''}>처음대로</button>`, html: `
      <div class="sample" aria-hidden="true">${now.map((id) => `<span data-move="sample${id}">${id === 'tabs' ? '<b>1</b>' : icon(S.buttons[id].icon)}</span>`).join('')}</div>
      <h2>지금 있는 버튼</h2><div class="card" id="order">
        ${now.map((id) => line(id, () => `<span class="row">${lead(id)}</span>${id === 'menu' ? '' : button('close', `${S.buttons[id].label} 빼기`, 'toolRemove', `data-id="${id}"`)}<span class="icon grip" data-grip aria-label="${S.buttons[id].label} 옮기기">${icon('grip')}</span>`)).join('')}</div>
      <div class="note">오른쪽 손잡이를 끌면 순서가 바뀝니다. 메뉴 버튼은 뺄 수 없습니다.</div>
      <h2>넣을 수 있는 버튼 ${full ? `(${S.mostButtons}개까지입니다. 먼저 하나를 빼세요)` : ''}</h2><div class="card">
        ${Object.keys(S.buttons).filter((id) => !now.includes(id)).map((id) => line(id, () => `<button class="row" data-op="toolAdd" data-id="${id}" ${full ? 'disabled' : ''}>${lead(id)}${icon('plus')}</button>`)).join('')}</div>` };
  },

  pc(v) {
    const l = S.link;
    const wrong = message ? `<div class="note wrong">${esc(message)}</div>` : '';
    if (l.state === 'none') {
      if (!v.looked) { v.looked = true; setTimeout(() => call('linkLook')); }
      const near = S.nearby;
      return { title: 'PC 연결', html: `
      <div class="note" style="margin-top:0">PC용 thuthi-browser와 연결하면 보던 페이지를 서로 보내고, PC에 열린 탭을 보고, 즐겨찾기와 로그인 상태를 함께 씁니다. Tailscale로 두 기기끼리만 주고받습니다.</div>
      ${near.address ? `<div class="empty small"><div class="spinner"></div>${near.asking ? 'PC를 찾았습니다.' : 'PC를 찾는 중입니다. 같은 Tailscale 계정의 PC에서 thuthi-browser를 켜 두면 곧 물어봅니다. 1분이 지나도 못 찾으면 PC 설정의 휴대폰 연결에서 스위치가 켜져 있는지 확인하세요.'}</div>
      <div class="note">이 폰의 Tailscale 주소 ${esc(near.address)}</div>`
        : `<div class="note" style="margin-top:0">이 폰에서 Tailscale이 꺼져 있습니다. 켜면 저절로 연결됩니다.</div><div class="actions"><button class="btn primary" data-op="openTailscale">Tailscale 열기</button></div>`}
      <div class="card"><button class="row wide" role="switch" aria-checked="${near.auto}" data-op="linkAuto"><span class="text"><span class="name">언제나 찾기</span><span class="desc">이 화면을 열지 않아도 앱을 쓰는 동안 PC를 찾습니다</span></span><span class="switch"></span></button></div>
` };
    }
    if (l.state === 'linking') return { title: 'PC 연결', html: `<div class="empty"><div class="spinner"></div>PC와 연결하는 중입니다.</div>
      <div class="actions"><button class="btn" data-op="linkEnd">취소</button></div>` };
    if (!v.asked) { v.asked = true; setTimeout(() => call('linkAsk')); }
    // Also looks for the computer again, should it have forgotten this phone.
    if (!l.connected && !v.looked) { v.looked = true; setTimeout(() => call('linkLook')); }
    const note = l.connected ? '연결됨' : (S.nearby.address ? 'PC에 연결하는 중입니다. PC에서 Tailscale과 thuthi-browser가 켜져 있어야 합니다' : '이 폰에서 Tailscale이 꺼져 있습니다') + (l.waiting ? `. 보낼 것 ${l.waiting}개는 연결되면 갑니다` : '');
    return { title: l.name, right: button('more', '연결 설정', 'view', 'data-view="pcMenu"'), html: `
      <div class="status ${l.connected ? '' : 'bad'}">${note}</div>
      ${l.vault ? `<div class="card">${row('linkVault', '', icon('key'), 'PC가 보낸 비밀번호 금고 가져오기', 'PC에서 쓰는 금고 비밀번호로 엽니다')}</div>` : ''}
      <div class="actions"><button class="btn primary" data-op="linkSend" ${S.page.web && !S.page.private ? '' : 'disabled'}>보고 있는 페이지를 PC로 보내기</button></div>
      ${l.connected || S.nearby.address ? '' : '<div class="actions"><button class="btn" data-op="openTailscale">Tailscale 열기</button></div>'}
      <h2>PC에 열린 탭</h2>
      ${l.tabs.map((t) => row('openNew', `data-url="${esc(t.url)}"`, site('', t.title), t.title, host(t.url))).join('') || `<div class="note">${l.tabsKnown ? '열린 탭이 없습니다.' : 'PC에서 브라우저가 켜져 있으면 곧 나옵니다.'}</div>`}
      ${tailnet(l.tailnet)}` };
  },
  pcMenu: () => S.link.state === 'linked' ? { sheet: true, title: S.link.name, html: `
      <button class="row wide" role="switch" aria-checked="${S.link.favorites}" data-op="linkFavorites"><span class="text"><span class="name">즐겨찾기 함께 쓰기</span><span class="desc">한쪽에서 추가하거나 지우면 다른 쪽에도 반영됩니다</span></span><span class="switch"></span></button>
      <button class="row wide" role="switch" aria-checked="${S.link.logins}" data-op="linkLogins"><span class="text"><span class="name">로그인 상태 함께 쓰기</span><span class="desc">가 본 사이트에 한쪽에서 로그인해 두면 다른 쪽에서도 로그인되어 있습니다. 구글은 따로 로그인해야 합니다</span></span><span class="switch"></span></button>
      <div class="actions"><button class="btn danger" data-op="linkEnd">연결 끊기</button></div>` } : null,

  passwords(v) {
    call('secret');
    const { state, busy, damaged } = S.vault;
    const wrong = message ? `<div class="note wrong">${esc(message)}</div>` : '';
    const field = (id, name, more = '') => `<label class="field">${name}<input class="input" id="${id}" type="password" autocomplete="off" ${busy ? 'disabled' : ''} ${more}></label>`;
    if (S.settings.remote) return { title: '비밀번호', html: '<div class="empty">컴퓨터에서 조종하는 동안에는 금고를 열 수 없습니다. 설정 → 에이전트에서 끄세요.</div>' };
    if (state === 'none') return { title: '비밀번호 금고 만들기', html: `
      <div class="note" style="margin-top:0">비밀번호는 이 브라우저 안의 금고에만 암호화해서 보관합니다. 금고 비밀번호는 어디에도 저장하지 않으므로 <b>잊으면 되찾을 수 없습니다.</b>${damaged ? ' 지금 있는 금고 파일은 읽을 수 없어 이름을 바꿔 남겨 둡니다.' : ''}</div>
      ${field('new', '금고 비밀번호 (10자 이상)')}${field('again', '한 번 더', 'data-last')}${wrong}
      <div class="actions"><button class="btn primary" data-op="vaultCreate" data-enter ${busy ? 'disabled' : ''}>${busy ? '만드는 중…' : '금고 만들기'}</button></div>
      <h2>PC에서 쓰던 금고</h2>${row('vaultImport', '', icon('download'), '금고 파일 가져오기', 'PC의 thuthi-vault.json')}` };
    if (state === 'locked') return { title: '비밀번호 금고 열기', html: `${field('password', '금고 비밀번호', 'data-last')}${wrong}
      <div class="actions"><button class="btn primary" data-op="vaultUnlock" data-enter ${busy ? 'disabled' : ''}>${busy ? '여는 중…' : '열기'}</button></div>
      <h2></h2>${row('view', 'data-view="vaultDestroy"', icon('trash'), '비밀번호를 잊었습니다')}` };
    const { logins, never } = call('vaultLogins');
    return { title: '비밀번호', right: button('more', '금고 메뉴', 'view', 'data-view="vaultMenu"'), html:
      logins.map((l) => row('view', `data-view="login" data-origin="${esc(l.origin)}" data-user="${esc(l.user)}"`, site('', host(l.origin)), host(l.origin), l.user || '(아이디 없음)')).join('') +
      (logins.length ? '' : `<div class="empty">저장한 비밀번호가 없습니다. 로그인하면 저장할지 묻습니다.</div>${row('passwordsImport', '', icon('download'), '다른 브라우저의 비밀번호 가져오기', 'Chrome, Edge 등의 비밀번호 설정에서 내보낸 CSV 파일')}`) +
      (never.length ? `<h2>저장하지 않는 사이트</h2>${never.map((o) => `<div class="line"><span class="row">${esc(host(o))}</span>${button('close', '다시 묻기', 'vaultAskAgain', `data-origin="${esc(o)}"`)}</div>`).join('')}` : '') };
  },
  login(v) {
    if (S.vault.state !== 'open') return null;
    const busy = S.vault.busy;
    return { sheet: true, title: host(v.origin), html: `
      <div class="row wide"><span class="text"><span class="desc">아이디</span><span class="name secret">${esc(v.user || '(없음)')}</span></span></div>
      <div class="row wide"><span class="text"><span class="desc">비밀번호</span><span class="name secret">${v.revealed ? esc(v.revealed) : '••••••••'}</span></span></div>
      ${v.verify ? `<label class="field">금고 비밀번호를 다시 넣으세요<input class="input" id="password" type="password" autocomplete="off" data-last ${busy ? 'disabled' : ''}></label>${message ? `<div class="note wrong">${esc(message)}</div>` : ''}
        <div class="actions"><button class="btn primary" data-op="verify" data-enter ${busy ? 'disabled' : ''}>${busy ? '확인 중…' : '확인'}</button></div>` : `
      <div class="actions"><button class="btn danger" data-op="vaultRemove">삭제</button><button class="btn" data-op="vaultCopy">복사</button><button class="btn primary" data-op="reveal">보기</button></div>
      <div class="note">복사한 비밀번호는 30초 뒤 클립보드에서 지웁니다.</div>`}` };
  },
  vaultMenu: () => ({ sheet: true, title: '금고', html: row('vaultLock', '', icon('key'), '지금 잠그기') + row('view', 'data-view="vaultChange"', icon('edit'), '금고 비밀번호 바꾸기') +
    row('passwordsImport', '', icon('download'), '다른 브라우저의 비밀번호 가져오기', 'Chrome, Edge 등의 비밀번호 설정에서 내보낸 CSV 파일') +
    row('vaultExport', '', icon('share'), '금고 파일 내보내기', '암호화된 그대로입니다. PC와 같은 형식입니다') + row('view', 'data-view="vaultDestroy"', icon('trash'), '금고 삭제') }),
  vaultChange: () => ({ sheet: true, title: '금고 비밀번호 바꾸기', html: ['password:지금 비밀번호', 'new:새 비밀번호 (10자 이상)', 'again:한 번 더'].map((f) => { const [id, name] = f.split(':');
    return `<label class="field">${name}<input class="input" id="${id}" type="password" autocomplete="off" ${id === 'again' ? 'data-last' : ''}></label>`; }).join('') + (message ? `<div class="note wrong">${esc(message)}</div>` : '') +
    `<div class="actions"><button class="btn primary" data-op="vaultChange" data-enter ${S.vault.busy ? 'disabled' : ''}>${S.vault.busy ? '바꾸는 중…' : '바꾸기'}</button></div>` }),
  vaultDestroy: () => ({ sheet: true, title: '금고를 삭제할까요?', html: `<div class="note">저장한 비밀번호가 모두 사라지고 되돌릴 수 없습니다.</div>
    <div class="actions"><button class="btn" data-op="back">취소</button><button class="btn danger" data-op="vaultDestroy">모두 삭제</button></div>` }),
  fill: () => ({ sheet: true, title: '비밀번호 채우기', html: S.logins.map((u) => row('vaultFill', `data-user="${esc(u)}"`, icon('key'), u || '(아이디 없음)')).join('') }),
};

// ---- drawing

// What is under a finger stays the same until it is lifted, or the tap is lost.
let touched = false;
let picking = false;
let drawLater = false;
let moved = 0;  // when something was scrolled last
let waits = 0;
const lift = () => {
  clearTimeout(waits);
  // After the click that |press| makes, or that would find its button gone.
  waits = setTimeout(() => {
    touched = false;
    if (drawLater) { drawLater = false; if (suggestions) drawSuggestions(); else render(); }
  }, 110);
};
document.addEventListener('pointerdown', (ev) => { clearTimeout(waits); touched = true; picking = !!ev.target.closest('label, select')?.parentElement.querySelector('select'); }, true);
document.addEventListener('pointerup', lift, true);
// The finger is scrolling now. New elements below it would stop that, so it is not over
// before the finger is gone and the list has come to rest.
document.addEventListener('pointercancel', () => { picking = false; clearTimeout(waits); waits = setTimeout(lift, 10000); }, true);
for (const end of ['touchend', 'touchcancel']) document.addEventListener(end, lift, true);
document.addEventListener('scroll', () => { moved = performance.now(); }, true);
const scrolling = () => performance.now() - moved < 150;
function afterScroll() {
  drawLater = true;
  clearTimeout(waits);
  waits = setTimeout(() => { if (scrolling()) afterScroll(); else lift(); }, 160);
}

const still = matchMedia('(prefers-reduced-motion: reduce)');
const ease = { duration: 180, easing: 'cubic-bezier(.2, 0, 0, 1)' };
function move(el, from) { if (el && !still.matches) el.animate([from, {}], ease); }
const places = (el) => new Map([...el.querySelectorAll('[data-move]')].map((e) => [e.dataset.move, e.getBoundingClientRect()]));

// Two layers: a page of its own, and the sheet that lies over it. The page stays
// as it is while a sheet is open: where it was scrolled to, and what was typed.
const NOTHING = { v: null, html: '' };
const shown = { page: NOTHING, sheet: NOTHING };
const front = () => $(shown.sheet.v ? 'sheet' : 'page');
const field = (id) => front().querySelector(`#${id}`);

// What leaves is in nobody's way: taps go to what is below it.
const going = new Map();
function away(name) {
  const el = $(name);
  if (shown[name]) shown[name] = NOTHING;
  if (el.hidden || going.has(el)) return;
  const done = () => {
    clearTimeout(going.get(el)?.timer);
    going.delete(el);
    el.getAnimations().forEach((a) => a.cancel());
    el.hidden = true;
    el.inert = false;
    el.innerHTML = '';
  };
  if (still.matches) { done(); return; }
  el.inert = true;
  el.animate([{}, { page: { transform: 'translateY(24px)', opacity: 0 }, sheet: { transform: 'translateY(100%)' }, scrim: { opacity: 0 }, toast: { transform: 'translateY(16px)', opacity: 0 } }[name]],
    { duration: 150, easing: 'cubic-bezier(.4, 0, 1, 1)', fill: 'forwards' });
  going.set(el, { done, timer: setTimeout(done, 160) });
}
const settle = (el) => going.get(el)?.done();

/** After a step to another view it does not wait for the finger to be lifted. */
function render(now = false) {
  const v = top_();
  if (!S || !v) return;
  if ((touched || picking) && !now && front().firstChild) { drawLater = true; return; }
  if (!now && !way && scrolling() && front().firstChild) { afterScroll(); return; }
  const what = VIEWS[v.view](v);
  if (!what) { back(); return; }  // what it was about is gone
  const from = way;
  way = '';
  if (toastFor && !stack.some((s) => s.view === toastFor)) away('toast');
  if (!what.sheet) {
    draw('page', v, what, from);
    away('sheet');
    away('scrim');
    $('page').inert = false;
    return;
  }
  let below = null;
  let at = stack.length - 1;
  while (at-- > 0) if ((below = VIEWS[stack[at].view](stack[at])) && !below.sheet) break;
  if (at >= 0) draw('page', stack[at], below, ''); else away('page');
  $('page').inert = true;
  if ($('scrim').hidden || going.has($('scrim'))) {
    settle($('scrim'));
    $('scrim').hidden = false;
    move($('scrim'), { opacity: 0 });
  }
  draw('sheet', v, what, from);
}

function markup(what) {
  const head = what.head || (what.sheet && !what.title ? '' :
    `${what.sheet ? '' : button('back', '뒤로', 'back')}<h1>${esc(what.title)}</h1>${what.right || ''}${what.sheet ? button('close', '닫기', 'back') : ''}`);
  return (head ? `<header>${head}</header>` : '') + `<main>${what.html}</main>`;
}

function draw(name, v, what, from) {
  const html = markup(what);
  const was = shown[name];
  if (was.v === v && was.html === html) return;
  shown[name] = { v, html };
  const panel = $(name);
  settle(panel);
  // What was typed and how far it was scrolled stay when only the state changed.
  const same = was.v === v;
  const kept = same && { scroll: panel.querySelector('main').scrollTop, focus: panel.contains(document.activeElement) && document.activeElement.id,
    values: [...panel.querySelectorAll('input[id], select[id]')].map((e) => [e.id, e.value, e.selectionStart]) };
  const before = same && places(panel);
  const switches = () => [...panel.querySelectorAll('[role=switch]')];
  const were = same && switches().map((el) => el.getAttribute('aria-checked'));
  const title = panel.querySelector('h1')?.textContent;
  panel.innerHTML = html;
  panel.hidden = false;
  const main = panel.querySelector('main');
  if (!same) {
    main.scrollTop = v.scroll || 0;
    if (name === 'sheet') move(panel, was.v ? { transform: 'translateY(24px)', opacity: .4 } : { transform: 'translateY(100%)' });
    else if (from === 'up' || (from && !was.v)) move(panel, { transform: 'translateY(32px)', opacity: 0 });
    else if (from) move(main, { transform: `translateX(${from === 'back' ? -28 : 28}px)`, opacity: 0 });
    return;
  }
  // These are new elements, so they start from what the old ones showed.
  const now = switches();
  if (now.length === were.length) now.forEach((el, i) => {
    const is = el.getAttribute('aria-checked');
    if (is === were[i]) return;
    el.setAttribute('aria-checked', were[i]);
    el.querySelector('.switch')?.getBoundingClientRect();
    el.setAttribute('aria-checked', is);
  });
  if (title !== panel.querySelector('h1')?.textContent) move(main, { opacity: 0, transform: 'translateY(12px)' });
  for (const [id, value] of kept.values) { const el = panel.querySelector(`#${id}`); if (el) el.value = value; }
  main.scrollTop = kept.scroll;
  // What moved goes there, and what is new comes up.
  for (const [id, at] of places(panel)) {
    const old = before.get(id);
    const el = panel.querySelector(`[data-move="${CSS.escape(id)}"]`);
    if (!old) move(el, { opacity: 0, transform: 'scale(.9)' });
    else if (old.x !== at.x || old.y !== at.y) move(el, { transform: `translate(${old.x - at.x}px, ${old.y - at.y}px)` });
  }
  const at = kept.focus && panel.querySelector(`#${kept.focus}`);
  if (at) { at.focus(); const old = kept.values.find(([id]) => id === kept.focus); if (old?.[2] != null) try { at.setSelectionRange(old[2], old[2]); } catch { /* not a text field */ } }
}

let toastTimer = 0;
let toastFor = '';  // the view it goes away with
function say(html, view = '') {
  const el = $('toast');
  settle(el);
  toastFor = view;
  el.classList.toggle('over', !view);  // an answer is seen above a sheet, an offer does not cover its buttons
  el.innerHTML = html;
  if (el.hidden) { el.hidden = false; move(el, { transform: 'translateY(16px)', opacity: 0 }); }
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => away('toast'), 6000);
}
// What was closed can come back for as long as this lies at the bottom.
function closed({ undo }) {
  if (undo) say(`<span>${undo > 1 ? `탭 ${undo}개를 닫았습니다` : '탭을 닫았습니다'}</span><button class="btn quiet" data-op="undoClose">되돌리기</button>`, 'tabs');
  else if (toastFor === 'tabs') away('toast');
}

function drawSuggestions() {
  const { typed, items, words, copied } = suggestions;
  const kinds = { tab: 'tab', favorite: 'star', history: 'history' };
  const scroll = shown.page.v === typed && $('page').querySelector('main')?.scrollTop;
  shown.page = { v: typed, html: '' };
  const html = `<main>${copied ? row('openCopied', '', `<span class="site">${icon('copy')}</span>`, copied === 'link' ? '복사한 링크 열기' : '복사한 글로 검색하거나 열기') : ''}
    ${typed.trim() ? row('open', `data-url="${esc(typed)}"`, `<span class="site">${icon('search')}</span>`, typed.trim(), '') : ''}
    ${items.map((i) => `<div class="line">${row(i.kind === 'tab' ? 'select' : 'open', `data-url="${esc(i.url)}" data-id="${i.id}"`, `<span class="site">${i.icon ? `<img src="${esc(i.icon)}" alt="">` : icon(kinds[i.kind])}</span>`, i.title || host(i.url), (i.kind === 'tab' ? '열린 탭 · ' : '') + i.url.replace(/^https?:\/\//, ''))}
      ${button('fill', '주소창에 넣기', 'edit', `data-text="${esc(i.url)}"`)}</div>`).join('')}
    ${words.map((w) => `<div class="line">${row('open', `data-url="${esc(w)}"`, `<span class="site">${icon('search')}</span>`, w)}
      ${button('fill', '주소창에 넣기', 'edit', `data-text="${esc(w)} "`)}</div>`).join('')}</main>`;
  if ($('page').hidden) move($('page'), { opacity: 0 });
  $('page').inert = false;
  $('page').hidden = false;
  $('page').innerHTML = html;
  if (scroll) $('page').querySelector('main').scrollTop = scroll;
}

// ---- what a tap does

const value = (id) => field(id)?.value ?? '';
const refresh = () => { for (const s of stack) if (s.view === 'favorites' || s.view === 'history') s.items = null; else if (s.view === 'shortcuts') s.about = null; };
const done = (op, args) => { call(op, args); refresh(); back(); };
function newPassword(then) {
  if (value('new') !== value('again')) { message = '두 비밀번호가 다릅니다'; render(); return; }
  then(value('new'));
}
const answered = (then) => (ok, text) => { message = ok ? '' : text; if (ok) then(); else { render(); field('password')?.focus(); } };

function leave(el, then, to = 'scale(.85)') {
  if (!el || still.matches) { then(); return; }
  if (el.dataset.leaving) return;
  el.dataset.leaving = '1';
  el.animate([{}, { opacity: 0, transform: to }], { duration: 130, easing: 'ease-in', fill: 'forwards' }).onfinish = then;
}
const closeTab = (el, id, to) => leave(el, () => closed(call('closeTab', { id: Number(id) })), to);
// The lists whose lines can be dragged to another place: what to do with the new order.
const DRAGGED = {
  toolbar: (ids) => setTools(ids),
  shortcuts: (ids) => { call('orderShortcuts', { order: ids.map(Number) }); refresh(); render(true); },
};
function setTools(ids) {
  S.settings.toolbar = ids.join(',');
  call('set', { key: 'toolbar', value: S.settings.toolbar });
  render();
}
const TAPS = {
  back: () => back(),
  view(d) {
    const about = { ...d };
    delete about.view; delete about.op;
    for (const key of ['id', 'parent', 'at']) if (about[key]) about[key] = Number(about[key]);
    top_().scroll = front().querySelector('main').scrollTop;
    // From a sheet to a page of its own: back leads out, not to the sheet.
    if (['menu', 'pages'].includes(top_().view)) stack = [];
    go(d.view, about);
  },
  open: (d) => call('open', { url: d.url }),
  edit: (d) => call('edit', { text: d.text }),
  select: (d) => call('select', { id: Number(d.id) }),
  closeTab: (d, el) => closeTab(el.closest('.tab'), d.id),
  undoClose: () => { away('toast'); call('undoClose'); },
  jump: (d) => call('jump', { to: Number(d.to) }),
  removeShortcut: (d) => { call('removeShortcut', { at: Number(d.at) }); refresh(); render(true); },
  usualShortcuts: () => { call('usualShortcuts'); refresh(); render(true); },
  pickSite: (d) => { field('name').value = d.title.slice(0, 40); field('url').value = d.url; front().querySelector('main').scrollTop = 0; },
  setShortcut() {
    if (call('setShortcut', { at: top_().at, title: value('name'), url: value('url') }).done) { refresh(); back(); return; }
    message = '열 수 있는 주소가 아닙니다. 예: example.com';
    render(true);
    field('url').focus();
  },
  openNew: (d) => call('openNew', { url: d.url }),
  toolAdd: (d) => setTools([...S.settings.toolbar.split(','), d.id]),
  toolRemove: (d) => setTools(S.settings.toolbar.split(',').filter((id) => id !== d.id)),
  toolReset: () => setTools(['back', 'forward', 'newTab', 'tabs', 'menu']),
  linkEnd: () => { call('linkEnd'); if (top_()?.view === 'pcMenu') back(); },
  kind: (d) => { top_().private = !!d.private; render(true); front().querySelector('main').scrollTop = 0; },
  newTab: () => call('newTab', { private: top_().private }),
  newPrivate: () => call('newTab', { private: true }),
  closeAll() { const secret = stack.find((s) => s.view === 'tabs')?.private; back(); closed(call('closeAll', { private: !!secret })); },
  closeOthers: (d) => { back(); closed(call('closeOthers', { id: Number(d.id) })); },
  mute: (d) => { call('mute', { id: Number(d.id) }); back(); },
  setGroup: (d) => { call('group', { id: Number(d.id), group: Number(d.group) }); back(); },
  groupNew: (d) => { stack.pop(); go('group', { tab: Number(d.id) }); },
  color: (d) => { top_().color = d.color; render(); },
  groupSave() {
    const v = top_();
    const about = { name: value('name').trim(), color: v.color };
    if (v.id) call('groupUpdate', { id: v.id, ...about }); else call('group', { id: v.tab, group: -1, ...about });
    back();
  },
  ungroup: () => done('ungroup', { id: top_().id }),
  groupClose: () => { const { id } = top_(); back(); closed(call('groupClose', { id })); },
  toggleFavorite: () => { call('favorite'); call('close'); },
  addFolder: () => done('addFolder', { title: value('name').trim(), parent: stack[stack.length - 2]?.parent || 0 }),
  updateFavorite: () => done('updateFavorite', { id: top_().id, title: value('name'), url: value('url'), parent: Number(value('parent')) }),
  removeFavorite: () => done('removeFavorite', { id: top_().id }),
  moveFavorite: (d) => done('moveFavorite', { id: top_().id, down: !!d.down }),
  importFavorites: () => done('importFavorites'),
  exportFavorites: () => done('exportFavorites'),
  forget: (d) => { call('forget', { url: d.url, time: Number(d.time) }); top_().items = null; render(); },
  what: (d) => { const v = top_(); v.what[d.key] = !v.what[d.key]; render(); },
  clearData() {
    const hours = Number(value('since'));
    call('clearData', { what: Object.entries(top_().what).filter(([, on]) => on).map(([key]) => key), since: hours ? Date.now() - hours * 3600e3 : 0 });
    refresh();
    call('close');
  },
  saveWorkspace: () => { call('saveWorkspace', { name: value('name').trim() }); field('name').value = ''; },
  clearSite: () => call('clearSite', { origin: S.page.origin }),
  translate: () => call('translate', { from: value('from'), to: value('to') }),
  flag: (d) => call('set', { key: d.key, value: !S.settings[d.key] }),
  size: (d) => call('set', { key: d.key, value: S.settings[d.key] + Number(d.by) }),
  sizeReset: (d) => call('set', { key: d.key, value: 100 }),

  vaultCreate: () => newPassword((password) => later('vaultCreate', { password }, answered(opened))),
  vaultUnlock: () => later('vaultUnlock', { password: value('password') }, answered(opened)),
  vaultChange: () => newPassword((next) => later('vaultChange', { password: value('password'), new: next }, answered(back))),
  vaultDestroy: () => { call('vaultDestroy'); stack = [{ view: 'passwords' }]; render(true); },
  vaultLock: () => { call('vaultLock'); back(); },
  vaultExport: () => { call('vaultExport'); back(); },
  vaultRemove: () => { const v = top_(); call('vaultRemove', { origin: v.origin, user: v.user }); back(); },
  vaultAskAgain: (d) => { call('vaultAskAgain', { origin: d.origin }); },
  reveal: () => secret('reveal'),
  vaultCopy: () => secret('copy'),
  verify() {
    const v = top_();
    later('vaultUnlock', { password: value('password') }, answered(() => { const what = v.verify; v.verify = ''; render(true); secret(what); }));
  },
  vaultFill: (d) => call('vaultFill', { user: d.user }),
};
// Looking at a password, or copying it, takes the one of the vault again.
function secret(what) {
  const v = top_();
  const about = { origin: v.origin, user: v.user };
  if (what === 'copy') { if (!call('vaultCopy', about).done) v.verify = 'copy'; else { back(); return; } }
  else { v.revealed = call('vaultPassword', about).password; if (!v.revealed) v.verify = 'reveal'; }
  render(true);
  field('password')?.focus();
}
// The vault was opened to do something with it.
function opened() {
  const why = top_().why;
  if (why === 'save') call('vaultSave');
  else if (why === 'fill' && S.logins.length === 1) call('vaultFill', { user: S.logins[0] });
  else if (why === 'fill' && S.logins.length) { stack = []; go('fill'); }
  else render(true);
}

document.addEventListener('click', (ev) => {
  if (ev.target === $('scrim')) { back(); return; }
  const el = ev.target.closest('[data-op]');
  if (!el || el.disabled) return;
  const { op, ...d } = el.dataset;
  if (TAPS[op]) TAPS[op](d, el); else call(op, d.id ? { id: Number(d.id) } : {});
});
// For the WebView a finger that rests a little (400 ms) is no tap, and mostly nothing
// comes of it. No button here has another meaning for that, so it counts when the finger
// is lifted. Now and then a click does come, late: not a second one then.
let press = null;
let counted = -1000;
document.addEventListener('pointerdown', (ev) => {
  counted = -1000;  // a new finger is a new tap
  press = ev.isPrimary ? { el: ev.target.closest('button:not(:disabled), select'), x: ev.clientX, y: ev.clientY, at: ev.timeStamp } : null;
}, true);
document.addEventListener('pointerup', (ev) => {
  const was = press;
  if (!was?.el || ev.timeStamp - was.at < 300 || Math.hypot(ev.clientX - was.x, ev.clientY - was.y) > 12) return;
  setTimeout(() => {
    if (press !== was || !was.el.isConnected) return;
    if (was.el.tagName === 'SELECT') { try { was.el.showPicker(); } catch { /* it is open */ } } else was.el.click();
    counted = performance.now();
  }, 80);
}, true);
document.addEventListener('click', (ev) => {
  if (!ev.isTrusted) return;
  press = null;
  if (performance.now() - counted < 400) { ev.stopPropagation(); ev.preventDefault(); }
}, true);
document.addEventListener('keydown', (ev) => {
  if (ev.key !== 'Enter' || ev.isComposing || !(ev.target instanceof HTMLInputElement)) return;
  if (ev.target.type === 'search') { ev.target.blur(); return; }  // it was looking all along; now the list needs the room
  const fields = [...front().querySelectorAll('input.input')];
  const next = fields[fields.indexOf(ev.target) + 1];
  if (next) next.focus(); else { ev.target.blur(); front().querySelector('[data-enter]')?.click(); }
});
document.addEventListener('input', (ev) => {
  const { size } = ev.target.dataset;
  if (size) {
    ev.target.closest('.slide').querySelector('output').textContent = `${ev.target.value}%`;
    // The page behind follows the finger. This page waits, or the slider would move away from it.
    if (size === 'textSize') call('set', { key: size, value: Number(ev.target.value) });
    return;
  }
  if (ev.target.id !== 'search') return;
  const v = top_();
  v.search = ev.target.value;
  v.items = null;
  // Only the list is new. Another field in its place would break off the word, or
  // the syllable, that is being written.
  const html = markup(VIEWS[v.view](v));
  const made = document.createElement('template');
  made.innerHTML = html;
  field('found').replaceWith(made.content.getElementById('found'));
  shown.page = { v, html };
});
document.addEventListener('change', (ev) => {
  const el = ev.target;
  picking = false;
  if (el.dataset.size) call('set', { key: el.dataset.size, value: Number(el.value) });
  if (el.dataset.key) call('set', { key: el.dataset.key, value: el.value });
  if (el.dataset.permission) call('permission', { origin: S.page.origin, what: el.dataset.permission, allowed: el.value === '' ? null : el.value === 'true' });
});

// Swiping a tab off the list closes it.
let swipe = null;
let swiped = false; // the finger that did is no tap
document.addEventListener('pointerdown', (ev) => {
  swiped = false;
  const el = ev.target.closest('.tab');
  swipe = el && ev.isPrimary && !el.dataset.leaving ? { el, id: ev.pointerId, x: ev.clientX, y: ev.clientY, by: 0, moves: [] } : null;
});
document.addEventListener('pointermove', (ev) => {
  if (!swipe || ev.pointerId !== swipe.id) return;
  const { el, moves } = swipe;
  if (!swiped) {
    const x = Math.abs(ev.clientX - swipe.x);
    if (x < 10 || x < Math.abs(ev.clientY - swipe.y)) return;
    swiped = true;
    swipe.x = ev.clientX;
    el.setPointerCapture(ev.pointerId);
    el.classList.add('swiped');
  }
  swipe.by = ev.clientX - swipe.x;
  moves.push([ev.timeStamp, swipe.by]);
  if (moves.length > 5) moves.shift();
  el.style.transform = `translateX(${swipe.by}px)`;
  el.style.opacity = Math.max(.2, 1 - Math.abs(swipe.by) / el.offsetWidth);
});
for (const end of ['pointerup', 'pointercancel']) document.addEventListener(end, () => {
  if (!swipe) return;
  const { el, by, moves } = swipe;
  swipe = null;
  if (!swiped) return;
  const [[since, start]] = moves;
  const speed = (by - start) / Math.max(1, moves.at(-1)[0] - since); // px in a ms
  const far = Math.abs(by) > el.offsetWidth * .4 || (Math.abs(speed) > .5 && speed > 0 === by > 0);
  if (end === 'pointerup' && far) { closeTab(el, el.dataset.id, `translateX(${by > 0 ? 130 : -130}%)`); return; }
  const from = { transform: el.style.transform, opacity: el.style.opacity };
  el.style.transform = el.style.opacity = '';
  el.classList.remove('swiped');
  move(el, from);
});
document.addEventListener('click', (ev) => { if (swiped) { swiped = false; ev.stopPropagation(); ev.preventDefault(); } }, true);

// Dragging a button of the toolbar, or a shortcut, to another place: the others make room.
let drag = null;
document.addEventListener('pointerdown', (ev) => {
  const grip = ev.target.closest('[data-grip]');
  if (!grip) return;
  const line = grip.closest('[data-tool]');
  grip.setPointerCapture(ev.pointerId);
  const lines = [...line.parentNode.children];
  drag = { line, lines, from: lines.indexOf(line), to: lines.indexOf(line), y: ev.clientY, height: line.offsetHeight };
  line.classList.add('dragged');
});
document.addEventListener('pointermove', (ev) => {
  if (!drag) return;
  const { line, lines, from, height } = drag;
  const by = Math.max(-from * height, Math.min((lines.length - 1 - from) * height, ev.clientY - drag.y));
  drag.to = from + Math.round(by / height);
  line.style.transform = `translateY(${by}px)`;
  lines.forEach((other, i) => {
    if (other !== line) other.style.transform = i > from && i <= drag.to ? `translateY(${-height}px)` : i < from && i >= drag.to ? `translateY(${height}px)` : '';
  });
});
for (const end of ['pointerup', 'pointercancel']) document.addEventListener(end, () => {
  if (!drag) return;
  const { lines, from, to } = drag;
  drag = null;
  const ids = lines.map((l) => l.dataset.tool);
  ids.splice(to, 0, ...ids.splice(from, 1));
  touched = false;
  if (end === 'pointercancel' || to === from) { shown.page.html = ''; render(); } else DRAGGED[top_().view](ids);
});

// ---- called by the app

window.thbState = (state) => {
  S = state;
  // Everything here gets larger, not only the letters. As for the width, see inject.js.
  const zoom = S.settings.uiSize / 100;
  const size = `width=1, initial-scale=${zoom}, minimum-scale=${zoom}, maximum-scale=${zoom}, user-scalable=no`;
  const viewport = document.querySelector('meta[name=viewport]');
  if (viewport.content !== size) viewport.content = size;
  document.documentElement.dataset.theme = S.dark || S.page.private ? 'dark' : 'light';
  if (stack.length && !suggestions) render();
};
window.thbShow = (view, argument) => { clear(); go(view, argument ? { why: argument } : {}); };
window.thbSuggest = (what) => {
  if (!suggestions) clear();
  suggestions = what;
  if (touched) drawLater = true; else drawSuggestions();
};
window.thbSay = (text) => say(`<span>${esc(text)}</span>`);
window.thbResult = (n, ok, text) => { const then = waiting.get(n); waiting.delete(n); if (then) then(ok, text); };
window.thbBack = () => { if (suggestions || stack.length < 2) return false; return back(); };
// The app takes the panel away when this is over (LEAVING in Panel.kt).
window.thbHide = () => {
  if (suggestions) { clear(); return; }
  forget();
  for (const name of ['page', 'sheet', 'scrim', 'toast']) away(name);
};
function forget() { suggestions = null; stack = []; message = ''; way = ''; touched = drawLater = picking = false; }
function clear() {
  forget();
  for (const name of ['page', 'sheet', 'scrim', 'toast']) { away(name); settle($(name)); }
}
window.thbRefresh = () => { refresh(); if (stack.length) render(); };
