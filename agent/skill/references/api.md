# Session API reference

_Generated from `runtime/session.js` by `npm run generate:api-docs`. Do not edit by hand._

Every method lives on a `Session`, obtained with `await session(name)` inside
`parallel-browser nodejs`. All time values are milliseconds. All coordinates are CSS pixels
in the top-level viewport, including elements inside iframes.

## lifecycle

### `Session.create(relay, { name, color, bounds, budget, placement = 'shared', windowId } = {})`

The session is a tab group in the user's own window, behind the tab they are using. `placement`, `bounds` and `windowId` have no effect here.

### `Session.open(relay, handleOrName, opts = {})`

The one way agents address a session. A full handle (`pb-xxxxxxxx-<key>`) resumes exactly that session; anything else is a display label and always creates a NEW one. Neither a name nor a bare id is a handle: two agents sharing this browser must not be able to reach each other's tabs, by accident or on purpose. /

### `Session.attach(relay, handle)`

Resume a session from the handle its creator was given.

### `call(method, params = {}, opts)`

Every session-scoped call proves ownership; the browser rejects it otherwise.

### `cdp(method, params = {}, { tabId = this.tabId, targetId, timeout = 30000 } = {})`

### `status(text)`

### `handOff(message)`

Ask the user to take the wheel — a login, a captcha, a confirmation the agent must not make on its own. The session pauses exactly as if they had taken it, so every page-changing command throws, but the toolbar says the agent handed it over rather than that someone grabbed it. Say what you need in `message`; it is what the user reads. /

### `resume()`

### `setOwner(owner)`

Add a process whose exit closes this session. session() sets one already (the agent that ran the script; see the `owner` option), so call this only to add another: a session stays until every owner is gone, then closes within seconds — paused or not. Needs the daemon (the CLI). /

### `close()`

## events

### `onDialog(fn)`

JS dialogs block the page until answered. Default: beforeunload accepted, everything else dismissed.

### `expectUpload(files)`

Files to hand to the next file chooser the page opens (e.g. after clicking "Upload").

### `setHttpCredentials(credentials)`

HTTP basic/digest auth: answered from these credentials; without them the browser would show a blocking prompt.

### `clearHttpCredentials()`

## tabs

### `tabs()`

### `use(tabId)`

Point subsequent calls at another tab of this session (no focus change, purely internal).

### `newTab(url)`

### `closeTab(tabId = this.tabId)`

## navigation

### `goto(url, { timeout = 30000, waitUntil = 'load' } = {})`

waitUntil: 'load' (default) | 'networkidle' | 'none'. An address that differs from the current one only after `#` moves within the page and loads nothing, so it returns as soon as it has moved. /

### `reload()`

### `back()`

### `forward()`

### `url()`

### `title()`

## observation

### `evaluate(expression, arg)`

### `snapshot({ interactiveOnly = false, max = 400, frames = true, scope = 'page', root = null } = {})`

Compact accessibility snapshot. Refs (@N) are backend node ids usable as targets. scope: 'page' (everything, default) | 'viewport' (only what is on screen) | 'subtree' (below `root`, which is a ref or selector). Viewport scope is the cheap one to reach for on a long page: it is what the user would see, at a fraction of the tokens. Returns a Snapshot: an array of lines (`.filter`, `.find`, `.length` count lines) that also acts as their text (`.split('\n')`, `.includes('Save')`, `.match(re)`, `.text`, `${snap}`). console.log(snap) and out(snap) print every line. /

### `evaluateInFrame(iframeSelector, expression)`

Evaluate inside one iframe, picked by a CSS selector on its <iframe> element. Usually the frame's own script world; a frame that was already there when this script started is reached through a separate world that sees its DOM, location and fetch but not the page's variables. /

### `frameList()`

Frames of the current tab, as the runtime sees them.

### `text(target)`

### `content()`

### `screenshot(path, { timeout = 10000, fullPage = false, maxHeight = 10000, format, quality, scale = 'css' } = {})`

screenshot(path, opts) or screenshot({ path, ...opts }) (the Playwright form works too). scale: 'css' (default) saves one image pixel per CSS pixel, so a retina screen does not double the file and the tokens it costs to look at; 'device' keeps every device pixel. format: 'png' (default) | 'jpeg' (with quality, 0-100). Returns { path, width, height, bytes, ms }. fullPage stops at maxHeight CSS pixels (default 10000; the result then has fullHeight and clipped: true): a 30000-pixel page took 3.5 s to over 10 s to capture, and an image that tall is shrunk to a sliver when you look at it. /

### `cookies()`

### `fetch(url, init = {})`

fetch() inside the page, so the site's cookies and origin apply.

## frames

### `refreshFrames()`

Frame inventory for the current tab, to any depth. Frames that share a process with their parent are reached through an execution context of the same debuggee; cross-origin ones (out-of-process) are separate targets the extension attaches to, and may themselves contain further frames. Offsets accumulate so every frame knows where it sits in the top-level viewport. /

## actions

### `click(target, { button = 'left', clickCount = 1, modifiers = 0, timeout = 10000 } = {})`

### `dblclick(target, opts = {})`

### `clickAt(x, y)`

### `hover(target, { timeout = 10000 } = {})`

### `setViewport(width, height, { dpr = 1, fitWindow = false, shrink = false } = {})`

Make the page see a width × height screen (CSS px), like Playwright's viewport. The window is left alone: the page is laid out at that size whatever the window, and screenshots and recordings capture all of it (2026-10-29, Edge 155: a 669×407 tab area recorded 1792×848 whole, 2× on retina) — while the tab is behind. Applies to every tab of this session, including ones opened later. `fitWindow` has no effect here: the window is the user's. `shrink: true` draws it scaled into the tab area and scales input to match. It is not needed for screenshots or recordings. Returns { width, height, dpr, scale, tabArea: [w, h] }. /

### `clearViewport()`

Back to the real tab area: no emulated screen size, input unscaled.

### `fitWindow(width, height)`

Grow (never shrink) the window this session draws in until its tab area is at least width × height CSS px, as far as the screen allows. It is resized in place: no focus, no raising. Returns the tab area it ended with. Sessions placed in the user's own window (placement 'group') leave that window alone. /

### `setInputScale(scale = 1)`

화면 크기 흉내에 scale 을 걸었을 때 그 값을 준다. 클릭 · 이동 · 휠 · 끌기 좌표가 CSS 좌표 그대로 맞는다.

### `fill(target, text, { timeout = 10000 } = {})`

Replace the element's value with text, firing real input events (works with React/Vue).

### `type(text, { delay = 0 } = {})`

Type into whatever is focused (call click/fill first).

### `press(comboOrTarget, maybeCombo)`

press('Enter') on whatever is focused, or press('#search', 'Enter') to focus it first.

### `focus(target, { timeout = 10000 } = {})`

Move focus to an element without clicking it.

### `select(target, values)`

select('#color', 'b') or select('#color', ['a','b']) — matches option value, then label.

### `check(target)`

### `uncheck(target)`

### `scroll(targetOrDelta, { x = 0, y = 400 } = {})`

### `setInputFiles(target, files)`

setInputFiles('#file', ['/abs/path.pdf']) — for a visible <input type=file>.

## drag and drop

### `dragAndDrop(source, target, { steps = 10, hold = 80, settle = 120, intercept = false, timeout = 10000, sourceOffset, targetOffset } = {})`

Real mouse-driven drag. Chrome's own drag controller runs, so HTML5 dataTransfer, sortable lists and pointer-event libraries all see what they expect. `intercept: true` additionally captures the drag payload and replays it as explicit drag events, which is what you want when the drop target inspects dataTransfer. /

### `dropFiles(target, files, { timeout = 10000 } = {})`

Drop files from disk onto an element, the way a user dragging from Finder would.

### `dragAndDropSynthetic(source, target, { types = { 'text/plain': '' } } = {})`

Last-resort fallback: synthesize HTML5 drag events in the page (no real mouse involved).

## waits

### `waitFor(target, { state = 'visible', timeout = 15000 } = {})`

waitFor('#late') | waitFor('text=Done', { state: 'hidden' }) — states: visible (default), attached, hidden, detached

### `waitForFunction(expression, { timeout = 15000, interval = 100 } = {})`

### `waitForURL(pattern, { timeout = 15000 } = {})`

### `waitForLoad({ timeout = 30000 } = {})`

### `waitForNetworkIdle({ idle = 500, timeout = 30000 } = {})`

### `waitForDialog({ timeout = 15000 } = {})`

## recording

### `startRecording(dir, { width, height, fps, crf } = {})`

Start filming this tab. `dir` is a working folder (it holds the video while it is being written, and is removed by stopRecording). The video is encoded as it is filmed, so nothing piles up on disk however long it runs. Frames are at most `width` × `height` (default 1920×1080; the page's own size when that is smaller — `setViewport(1920, 1080)` first for a full-size video, or a phone size for a mobile one), at most `fps` a second (default 30), and only while the page changes. The daemon owns the recording, so a later invocation can stop it. /

### `stopRecording(outMp4, { wait = 100000 } = {})`

Stop filming and write the video to `outMp4` (absolute path). Returns { frames, received, dropped, seconds, fps, width, height, t0, tEnd, pauses, visibility, events, mp4, bytes }: `t0` and `tEnd` are when second 0 and the end of the video were (epoch seconds), `events` the address changes and frame-size changes on the way. Quick, whatever the length. On a very slow disk it returns after `wait` ms with `encoding: true`; `waitForRecording(outMp4)` then waits for the file. /

### `setRecordingFps(fps)`

Keep at most `fps` frames a second from now on (1–60). A page with a spinner sends frames all the time and costs CPU for each one kept: drop to 1–5 while only waiting, back to 30 to show something. /

### `pauseRecording()`

Stop filming until resumeRecording(). The time in between is left out of the video; nothing runs meanwhile.

### `resumeRecording()`

Film again after pauseRecording().

### `recordingFrame(path)`

Save what the recording shows right now (its latest frame) as a JPEG at `path`. Returns { path, width, height }.

### `recordingStatus(outMp4)`

Whether the video of `stopRecording(outMp4)` is written: the same result, `encoding: true` while it is not.

### `waitForRecording(outMp4, { timeout = 30 * 60 * 1000 } = {})`

Wait until that video is finished, up to `timeout` ms (default 30 minutes). Throws if the encoding failed.

### `setWindowState(state, { allowFocus = false } = {})`

Minimizing is free; un-minimizing takes the user's focus, so it needs `allowFocus`.
