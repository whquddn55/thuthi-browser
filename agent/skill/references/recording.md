# Recording

Read this when the user wants to see what happened as a video. For normal work go back to
`SKILL.md`. It needs `ffmpeg` on this computer.

```js
await s.setViewport(1920, 1080);                                             // film at 1080p
await s.startRecording('/abs/path/run-work');   // a working folder
// ... drive the page ...
const r = await s.stopRecording('/abs/path/run.mp4');
```

Pass absolute paths; `~` is not expanded. Recording survives across invocations, and it works while
the tab is behind another. Record when the user wants to see what happened, not by default.

- **The video is encoded while it is filmed.** Nothing piles up on disk however long it runs — the
  working folder holds the video being written and `stopRecording` removes it. Stopping takes a
  moment whatever the length. Measured: three minutes at 1920×1080 is a 40 MB video.
- **Film at 1920×1080** unless the user asked for another size (a phone screen, say): the video is
  the page's own size, so call `setViewport(1920, 1080)` first — or `setViewport(390, 844)` and
  `startRecording(dir, { width: 390, height: 844 })` when they did. Frames are 1920×1080 at most by
  default; pass `width` / `height` for anything larger or to cap it lower. How the emulated size
  and the window relate: [screen size and popups](screen-size-and-popups.md).
- The page is filmed only while it changes, at 30 frames a second at most. A page that sits still
  costs nothing and is still in the video for as long as it sat there.
- **A long run with a spinner on screen:** the page sends frames all the time, and every kept
  frame costs CPU (measured at 1920×1080: 37% of a core at 30 a second, 9% at 5, 1.5% at 1). Call
  `await s.setRecordingFps(2)` while only waiting and `setRecordingFps(30)` before showing
  something. A page that really sits still needs none of this.
- **`await s.pauseRecording()` / `await s.resumeRecording()`** leave the time in between out of
  the video altogether (the picture jumps from before to after) and nothing runs meanwhile. Use
  it for stretches nobody needs to see; `stopRecording` works while paused.
- `stopRecording` returns `{ frames, seconds, fps, width, height, mp4, bytes, t0, tEnd, events }`
  (`events`: address changes and frame-size changes, with their times).
- `await s.recordingFrame('/…/now.jpg')` saves what the video shows right now, without stopping.
- If the session is closed, its owner exits or the browser is closed while recording, what was filmed is saved next to
  the working folder as `<folder>-unfinished.mp4`.
