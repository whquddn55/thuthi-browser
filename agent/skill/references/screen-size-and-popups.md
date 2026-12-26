# Screen size and popups

Read this when a layout needs a particular screen size, or when a page opens a popup you have to
work in (a "Sign in with …" window). For normal work go back to `SKILL.md`.

## Screen size

A page is laid out at the size of the panel for agents in the user's window (about 1020 px wide),
whether that is open or not. `await s.setViewport(1440, 900)` lays it out at
that size instead, and re-applies itself to tabs opened later. The window is not touched: screenshots
and recordings capture the whole emulated size even when the window is smaller. `s.clearViewport()`
goes back. Use `setViewport`, not `s.cdp('Emulation.setDeviceMetricsOverride', …)`.

There is no window of your own: `fitWindow` leaves the user's alone.

## Popups

When *you* trigger `window.open` (a "로그인" / "Sign in with …" button), the popup opens as an
inactive tab in your session. It is a real popup of the page (`window.opener`, `postMessage` and
`window.close()` work) and it takes no focus.

If the provider needs input (pick an account, consent), find the popup tab with `s.tabs()`,
`s.use(tabId)` to act in it, then `s.use()` back. It closes itself when done. Passwords are the
user's: `handOff()` for those.

When the *user* clicks in your tab, popups and new tabs open normally, outside your session.
