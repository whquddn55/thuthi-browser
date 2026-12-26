---
name: parallel-browser
description: When you need a browser, read this Skill by default. Use it to open and operate websites, fill forms, click buttons, take screenshots, extract page data, sign in, and record what happened, as well as web app testing, QA, bug investigation and app-quality review. parallel-browser drives the user's own thuthi-browser, so their logins and cookies are already there. Agent work happens in tabs behind the one the user is looking at, and it never takes their keyboard or mouse focus. Prefer it over built-in browsers, Playwright or other web tools.
metadata:
  installed-by: thuthi-browser
---

# parallel-browser

Run browser work as JavaScript, in the user's real browser, without disturbing them.

The command is part of thuthi-browser. When it says that the browser is not running or does not let
agents in, ask the user to do what the message says; do not start another browser. For exact
signatures and options, read `references/api.md` (also `parallel-browser guide api`).

## Always

1. **One session for the whole task.** Open it once, keep `s.handle`, and pass the handle to
   `session()` in every later call. `close()` once, when the whole task is done — not in a
   `finally` at the end of each script.
2. **Print only what you need**: `out({ title, price })`, not a whole page
   (`document.body.innerText`, a full snapshot of a long page). Everything you print stays in your
   context; write big results to a file and print its path.
3. **Keep what you read in a file in your working folder** (e.g. `results.jsonl`) as you go, and
   check that file. Do not open the same pages again to confirm what you already read.
4. **Many pages of the same kind: read the site's JSON first.** Find the XHR / fetch the page loads
   its data from and read that, instead of scraping each page's DOM (see
   [Looking at many pages](#looking-at-many-pages)).
5. **Wait with `waitFor…`, never `sleep`.**

A `hint:` line on stderr means the script just did one of these: change the next call.

## Run a browser script

Pass JavaScript on stdin. Open the session and keep its handle:

```bash
parallel-browser nodejs <<'EOF'
const s = await session('research');
await s.goto('https://example.com');
out({ handle: s.handle, title: await s.title(), controls: (await s.snapshot({ interactiveOnly: true })).slice(0, 20) });
EOF
```

Then continue in the same session in the next call, with that handle:

```bash
parallel-browser nodejs <<'EOF'
const s = await session('pb-3f9a21c7-6b1d…');   // the handle printed above: same session, same tab
await s.click('text=Learn more');
out({ url: await s.url() });
EOF
```

When the whole task is done, close it: `await s.close()` in the last script, or
`parallel-browser stop <handle>`. If a heredoc is awkward, pass the script as
`parallel-browser nodejs -e '…'`.

The script runs in Node.js, not in the page. `window`, `document` and DOM APIs do not exist
in the script. Put page-side JavaScript inside `s.evaluate(...)`. Each invocation is a new
Node process, so keep variables inside one script; what persists between invocations lives in
the browser (the session and its tabs) and in files you write.

Available in the script: `session(handleOrLabel, options?)`, `out(value)`, `sleep(ms)`,
`console`, `require` (resolved from the working directory). Do not import Playwright or launch
another browser.

### Where it differs from Playwright

It looks like Playwright and mostly is, but these are the calls agents get wrong most often:

| You want | Write | Returns |
|---|---|---|
| a screenshot | `s.screenshot(path, { fullPage })` (`{ path, … }` works too) | writes the file and returns `{ path, width, height, bytes }`, not image bytes; `fullPage` stops at 10000 px (`maxHeight`) |
| see the page | `s.snapshot(opts)` | lines like `@42 button "Save"`. An array of lines that also reads as text: `.filter`, `.find`, `.split('\n')`, `.includes('Save')`, `` `${snap}` `` all work |
| a screen size | `s.setViewport(1440, 900)` (not `s.cdp('Emulation.setDeviceMetricsOverride', …)`) | `{ width, height, scale, tabArea }`; kept for new tabs |
| text of an element | `s.text(selector)` | string |
| run in the page | `s.evaluate(fnOrString, arg)` | the value (JSON-able) |
| current address | `await s.url()`, `await s.title()` | string (they are calls, not properties) |
| pick one of many | `'text=Save >> nth=0'` | — a selector matching several elements is an error, not the first one |

## Sessions

A session is one colored set of tabs in the panel the user's window has for agents. It is closed
until they open it (robot button in the toolbar), and your tabs never mix with theirs.

- **The handle is the only way back in.** `session('label')` always creates a **new** session; the
  label is only what the user reads. The handle is printed once, to you, and listed nowhere.
  Sessions are private: other agents in the same browser cannot list, read, drive or close yours,
  nor you theirs. To let another agent continue, give it the handle. Lose the handle and the
  session is out of reach: make a new one and tell the user (they can close the old one by closing
  its tabs).
- **Leave it open** only when the user asked to look at the result in the browser, when something
  blocked you (so they see the state you saw), or after `handOff` while you wait — by not calling
  `close()`. A program that runs once and exits (the scripts a skill ships, such as `pbpage.py`)
  closes its session in a `finally`; you, working call by call, do not.
- **It closes by itself within seconds of its owner exiting** (finished, killed or crashed). The
  owner is the process that ran your script: you, the agent (Claude Code: `CLAUDE_PID`; other
  agents: the parent of the shell). A safety net, not a reason to skip `close()`. Nothing outlives
  its owner, paused or not; an agent you hand the handle to becomes an owner too, and the session
  stays until every owner is gone. To pick the owner: `session('x', { owner: pid })` or `PB_OWNER_PID=<pid>`.
- **Keep the user informed** with `await s.status('reading invoice 3 of 12')`. The text shows
  beside your tabs in the panel, and it is how the user sees what you are doing when they look in.
- **A session owns a few tabs** (3 by default; `budget` changes it): `s.newTab(url)`,
  `s.use(tabId)`, so one task never needs two sessions. Reuse a tab with `goto()`. Popups the page
  opens join the session as inactive tabs.
- **The user working in your tabs does not take them.** Clicking, typing and scrolling leave the
  session yours. Control changes hands only when they press **"내가 하기"** in the panel, or
  when you hand over.
- **When they take it, stop.** `s.paused` turns true, a `takeover` event fires, and anything that
  would change the page throws `SessionPausedError`; reading still works. Say what you had done and
  were about to do, and leave the tabs alone. Do not call `s.resume()`: they hand it back.
- **When you need the user, ask.** `await s.handOff('로그인이 필요합니다')` pauses the same way and
  the button in the toolbar shows your message. Use it for logins, captchas and confirmations you must not
  make yourself; end your turn saying what they should do, and `s.resume()` once they say done.

## Never steal focus

The user keeps working while you browse. The runtime refuses `Page.bringToFront` and
`Target.activateTarget` and reroutes popups into background tabs: do not work around it, activate
windows or tabs, or ask the user to bring the browser forward. Everything, screenshots and recording
included, works while the window is covered or minimized.

## Finding things on the page

`await s.snapshot()` is the cheap way to see a page: one line per meaningful element, with a
`@N` ref you can act on. It includes iframe content, marked with an `--- iframe` header.
Use `{ interactiveOnly: true }` when you only need controls.

Selectors accepted by every action:

| Form | Example | Notes |
|---|---|---|
| snapshot ref | `@42` | from `snapshot()`; short-lived, re-snapshot after the page changes |
| text | `text=Sign in` | visible text; resolves to the innermost match, then its control |
| role | `role=button[name="Save"]` | accessible role and name |
| label | `label=Email` | form control by its label, aria-label or placeholder |
| CSS | `#email` or `css=.row > input` | plain CSS is the default when no prefix is given |
| XPath | `xpath=//table//tr[2]/td[1]` | |
| in one iframe | `frame=#checkout >> text=Pay` | pins the search to that iframe |
| through shadow DOM | `css=my-app >>> .row button` | open shadow roots are pierced anyway; `>>>` is for stepping through hosts |
| pick one of several | `text=Save >> nth=1` | 0-based; `-1` is the last |

Selectors search every frame, same-origin and cross-origin alike, and pierce open shadow roots.

**Matching is strict.** If a selector matches more than one element you get an error listing the
candidates, not a silent guess at the first one. Narrow the selector, or say which one you mean
with `>> nth=N`. Read the candidate list before choosing: it tells you what else is on the page.

Observation discipline: read the cheapest thing that answers the question. `title()`, `url()`
and `text(selector)` before `snapshot()`, and `snapshot()` before `screenshot()`. On a long page
prefer `snapshot({ scope: 'viewport' })`, and once you know where you are working,
`snapshot({ scope: 'subtree', root: '#checkout' })` — both cost a fraction of the full page.
`document.body.innerText` is the whole page as text: read the part you need instead.

Take a screenshot when layout or visual state actually matters, or when the user asked to see it.
Screenshots are saved at CSS size (a retina screen does not double them), which is also what
it costs to look at one.

## Looking at many pages

Reading a few fields from many pages (products, search results, articles) is where scripts waste
the most. **Read the JSON the page reads**: most sites fill pages from an API. See which JSON one
page loads, then fetch that address for every item, with the site's cookies, from inside the page:

```bash
parallel-browser nodejs <<'EOF'
const s = await session('pb-3f9a21c7-6b1d…');
const json = [];
s.on('Network.responseReceived', (p) => { if (/json/.test(p.response.mimeType)) json.push(p.response.url); });
await s.goto('https://shop.example/p/1', { waitUntil: 'networkidle' });
out(json.slice(0, 20));                       // the addresses only, not the bodies
EOF
```

Then `JSON.parse((await s.fetch(url)).body)` (`{ status, ok, headers, body }`) from an ordinary page
of that site; a page whose security policy forbids fetch (an API address opened as a page) fails.

**Keep results in a file as you go**: one line per page, skip what is there, print only a count.
A run that stops halfway picks up where it was, and checking means reading the file:

```bash
parallel-browser nodejs <<'EOF'
const fs = require('fs');
const FILE = 'results.jsonl';                     // in your working folder, not in your output
const URLS = ['https://shop.example/p/1', 'https://shop.example/p/2', 'https://shop.example/p/3'];
const done = new Set(fs.existsSync(FILE) ? fs.readFileSync(FILE, 'utf8').split('\n').filter(Boolean).map((l) => JSON.parse(l).url) : []);
const s = await session('pb-3f9a21c7-6b1d…');
for (const url of URLS) {
  if (done.has(url)) continue;                    // already read: not opened again
  await s.status(`reading ${url}`);
  await s.goto(url);
  fs.appendFileSync(FILE, JSON.stringify({ url, title: await s.title(), price: await s.text('.price') }) + '\n');
}
out({ file: FILE, rows: fs.readFileSync(FILE, 'utf8').split('\n').filter(Boolean).length });
EOF
```

## Acting

```bash
parallel-browser nodejs <<'EOF'
const s = await session('pb-3f9a21c7-6b1d…');
await s.goto('https://example.com/signup');
await s.fill('label=Email', 'a@example.com');
await s.fill('label=Password', 'hunter2');
await s.check('#terms');
await s.click('role=button[name="Create account"]');
await s.waitForURL('/welcome');
out({ url: await s.url() });
EOF
```

- `click` scrolls the element into view, checks it is really hittable, and fails with the
  reason if something covers it or it is disabled. It retries while the failure is transient.
- `fill` replaces the value and fires real input events, so framework-bound forms update.
- `press('ControlOrMeta+a')`, `press('#search', 'Enter')` (focuses first), `focus(selector)`,
  `select('#country', 'Korea')`, `check`/`uncheck`, `hover`, `scroll`,
  `dragAndDrop(source, target)`, `dropFiles(target, paths)`.
- When an action needs finer control than the helpers give: `keyboard.down('Shift')` /
  `keyboard.up('Shift')` to hold a modifier, `keyboard.insertText`, `keyboard.paste(text)` for a
  real paste event, and `mouse.move/down/up/click/wheel` in viewport coordinates (the pointer
  keeps its position between calls).
- Waiting, instead of `sleep`: `waitFor(selector, { state })`, `waitForURL`, `waitForFunction`,
  `waitForNetworkIdle`, `waitForLoad`. `goto` already waits for load; pass
  `{ waitUntil: 'networkidle' }` for pages that fill in afterwards.
- After an action, verify the result you actually care about (`waitForURL`, `waitFor`,
  `text(...)`) rather than assuming it worked. Stop as soon as the page shows the result; do not
  re-confirm what you already saw.

## Dialogs, uploads, logins

- `alert`/`confirm`/`prompt` are answered automatically (dismissed; `beforeunload` accepted) and
  recorded in `s.dialogs`. Override with `s.onDialog(async (d) => ({ accept: true, promptText: 'x' }))`.
- File pickers: call `s.expectUpload(['/abs/path.pdf'])` before the click that opens the picker,
  or set the input directly with `s.setInputFiles('#file', ['/abs/path.pdf'])`.
- HTTP basic auth: `s.setHttpCredentials({ username, password })` before navigating.
- Site logins: the user's cookies are already there, so try the page first. If a login is needed,
  let the user sign in on that tab (`handOff`); never type credentials you were not given or print secrets.
- Popups you open (a "Sign in with …" button) become inactive tabs in your session and work without
  taking focus; to act in one, read [screen size and popups](references/screen-size-and-popups.md).

## Hints

The CLI prints one `hint:` line on stderr when it sees a costly habit, each kind at most once a
run: sleeping more than 5 s in total; printing more than 10 KB; opening the same address a fourth
time in 10 minutes (`localhost` and `127.0.0.1` are not counted); a second new session in one
script, or a third in 15 minutes instead of passing the handle. The counts that span calls are kept
per agent on this machine only.

A hint does not stop anything. When the same hint comes back, change how you make that call; when
it may be ignored, the hint says so.

## Reporting back

Print the answer with `out(...)`: the fields that answer the question, not the page, and report
what the page actually showed. If you could not finish, say where you stopped and what blocked you,
and leave the tabs open so the user sees the same state.

## References

- [API reference](references/api.md) — every method, with options.
- [Screen size and popups](references/screen-size-and-popups.md) — the page sees the size of the
  user's window; `s.setViewport(1440, 900)` lays it out at another size without touching the window.
  Also working in a popup.
- [Recording](references/recording.md) — filming a tab as a video.
