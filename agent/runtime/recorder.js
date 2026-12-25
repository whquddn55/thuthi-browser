// Records a session tab: Page.startScreencast frames go straight into one ffmpeg that encodes while
// the page is being filmed. Nothing but the video is on disk.
//
// Keeping every JPEG and encoding at the end took gigabytes and minutes; this way three minutes at
// 1280×800 are 26 MB on disk and stop in 0.1 s.
//
// The browser sends a frame for every paint — a spinner alone is the display rate — and none while
// the page sits still. At most `fps` a second are kept; the picture holds through a still stretch
// because every frame carries the time it arrived.
import { mkdir, writeFile, rm, rmdir, stat } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { execFile, spawn } from 'node:child_process';
import { promisify } from 'node:util';

const execFileP = promisify(execFile);
export const MAX_FPS = 30;
/** JPEG quality of the frames the browser sends. Fixed: 100 doubles the bytes for a difference nobody sees after x264. */
export const QUALITY = 80;
// ffmpeg not keeping up (a starved machine) must not pile frames up in this process, which every
// agent shares: past this many unwritten bytes, frames are dropped until it catches up.
const BACKLOG_BYTES = 48 * 1024 * 1024;

/** Pixel size of a JPEG, from its SOF marker. */
function jpegSize(buf) {
  for (let i = 2; i + 9 < buf.length;) {
    if (buf[i] !== 0xFF) break;
    const m = buf[i + 1], len = buf.readUInt16BE(i + 2);
    if (m >= 0xC0 && m <= 0xC2) return [buf.readUInt16BE(i + 7), buf.readUInt16BE(i + 5)];
    i += 2 + len;
  }
  return [0, 0];
}

export class Recorder {
  /**
   * width × height: the largest frame to ask the browser for (it sends the page's own size when
   * that is smaller). fps: frames kept per second at most. crf: x264 quality, lower is better.
   */
  constructor(session, { dir, width = 1920, height = 1080, fps = MAX_FPS, crf = 23 } = {}) {
    this.session = session;
    this.dir = dir;
    this.opts = { width, height, fps: Math.min(Math.max(1, fps), 60), crf };
    this.file = join(dir, 'recording.mp4');   // the part being written; a pause closes it and the next one follows
    this.parts = [];              // finished or running parts with at least one frame, in order
    this.partFrames = 0;
    this.paused = false;
    this.pauses = [];             // { at: seconds into the video, from, to: epoch s } — the time that is not in the video
    this.activeMs = 0;            // filmed time, pauses left out
    this.frames = 0;              // frames in the video
    this.received = 0;            // frames the browser sent
    this.dropped = 0;             // left out by the fps cap
    this.droppedBusy = 0;         // left out because ffmpeg was behind
    this.visibility = [];
    this.events = [];             // { type: 'size'|'nav'|'replaced', t (epoch s), ... } in the order they happened
    this.started = 0;
    this.t0 = null;               // epoch s of the first frame: second 0 of the video
    this.error = null;            // why the recording ended early
    this.last = null;             // the latest frame the browser sent (see frameTo)
    this.nextDue = -Infinity;     // page-clock time (ms) from which the next frame is kept
    this.size = [0, 0];
    this.mainFrame = null;
    this.onFrame = (p) => this.#handleFrame(p);
    this.onVisibility = ({ visible }) => { this.visibility.push({ visible, at: Date.now() - this.started }); };
    this.onNavigated = ({ frame }) => { if (!frame.parentId) { this.mainFrame = frame.id; this.#nav(frame.url + (frame.urlFragment || '')); } };
    this.onNavigatedWithin = ({ frameId, url }) => { if (!this.mainFrame || frameId === this.mainFrame) this.#nav(url); };
  }

  async start() {
    await mkdir(this.dir, { recursive: true });
    this.started = Date.now();
    await this.#spawn();
    this.partStarted = Date.now();
    try { this.mainFrame = (await this.session.cdp('Page.getFrameTree')).frameTree?.frame?.id ?? null; } catch { /* addresses are a nicety */ }
    this.session.on('Page.screencastFrame', this.onFrame);
    this.session.on('Page.screencastVisibilityChanged', this.onVisibility);
    this.session.on('Page.frameNavigated', this.onNavigated);
    this.session.on('Page.navigatedWithinDocument', this.onNavigatedWithin);
    await this.#screencast();
  }

  /** (Re)start the screencast: at start, after a pause, and on a tab the browser swapped in for the recorded one. */
  #screencast() {
    return this.session.cdp('Page.startScreencast', {
      format: 'jpeg', quality: QUALITY, maxWidth: this.opts.width, maxHeight: this.opts.height, everyNthFrame: 1,
    });
  }

  /** The browser replaced the recorded tab with a new one (it had discarded it): the page starts over there. */
  replaced() { this.events.push({ type: 'replaced', t: Date.now() / 1000 }); return this.paused ? Promise.resolve() : this.#screencast(); }

  /** Keep at most this many frames a second from now on (1–60). Few while only waiting, more while something is shown. */
  setFps(fps) {
    if (!Number.isFinite(+fps)) throw new Error(`fps must be a number, got ${JSON.stringify(fps)}`);
    this.opts.fps = Math.min(Math.max(1, +fps), 60);
    this.nextDue = -Infinity;
    return { fps: this.opts.fps };
  }

  /**
   * Stop filming until unpause(). The time in between is not in the video at all: the picture
   * jumps from the last frame before to the first frame after. Nothing runs meanwhile — the browser
   * sends no frames and no ffmpeg is waiting.
   */
  async pause() {
    if (this.ended || this.error) throw new Error('this recording is over');
    if (this.paused) return { paused: true };
    this.paused = true;
    try { await this.session.cdp('Page.stopScreencast', {}, { timeout: 5000 }); } catch { /* tab may be gone */ }
    const from = Date.now();
    await this.#closePart();
    this.activeMs += from - this.partStarted;
    this.pauses.push({ at: +(this.activeMs / 1000).toFixed(3), from: from / 1000, to: null });
    return { paused: true };
  }

  async unpause() {
    if (this.ended || this.error) throw new Error('this recording is over');
    if (!this.paused) return { paused: false };
    this.file = join(this.dir, `recording-${this.pauses.length}.mp4`);
    this.partFrames = 0;
    await this.#spawn();
    this.partStarted = Date.now();
    this.pauses[this.pauses.length - 1].to = this.partStarted / 1000;
    this.paused = false;
    this.nextDue = -Infinity;
    await this.#screencast();   // the browser sends the page as it is now straight away
    return { paused: false };
  }

  /** End the part being written: hold its last picture until now, let ffmpeg finish. */
  async #closePart() {
    if (!this.error) {
      if (this.last && this.partFrames) this.#write(this.last);
      this.ff.stdin.end();
    }
    await this.exited;
    if (!this.partFrames) await rm(this.file, { force: true });   // paused again before anything was painted
  }

  #nav(url) { this.events.push({ type: 'nav', t: Date.now() / 1000, url }); }

  #spawn() {
    // Each frame gets the time ffmpeg read it, so the video keeps real time without a frame rate.
    // The frames go in as multipart JPEG, which says how long each one is: a bare JPEG stream is
    // only cut where the next picture starts, so every frame was stamped with the arrival of the
    // one after it — the last picture before a still stretch showed up when the page moved again.
    // Fragmented, so what was filmed is a playable file even if this process dies; stop() rewrites it
    // as an ordinary mp4. Limited-range BT.601, what the JPEGs are once converted.
    // No B-frames: with them the file's length is counted from decode times, which run a few frames
    // behind, and a long still stretch at the end was left out of it (4.5 s filmed, 1.5 s reported).
    const ff = spawn('ffmpeg', [
      '-y', '-loglevel', 'error', '-f', 'mpjpeg', '-strict_mime_boundary', '0', '-use_wallclock_as_timestamps', '1', '-i', '-',
      '-vf', 'scale=trunc(iw/2)*2:trunc(ih/2)*2:out_range=tv:out_color_matrix=bt601,format=yuv420p',
      '-fps_mode', 'vfr', '-enc_time_base', '1/90000', '-c:v', 'libx264', '-preset', 'veryfast', '-bf', '0', '-crf', String(this.opts.crf),
      '-movflags', '+frag_keyframe+empty_moov+default_base_moof', '-frag_duration', '2000000', this.file,
    ], { stdio: ['pipe', 'ignore', 'pipe'] });
    this.ff = ff;
    let stderr = '';
    ff.stderr.on('data', (c) => { stderr = (stderr + c).slice(-600); });
    ff.stdin.on('error', () => {});   // EPIPE when ffmpeg is gone: its exit says why
    this.exited = new Promise((resolve) => ff.on('close', (code) => {
      // A part that was given nothing (paused again before the page painted) ends with an error of its own: not a failure.
      if (code !== 0 && !this.error && this.partFrames) this.#fail(new Error(`ffmpeg ended (${code}): ${stderr.trim() || 'no message'}`));
      resolve();
    }));
    return new Promise((resolve, reject) => {
      ff.once('spawn', resolve);
      ff.once('error', (e) => reject(new Error(e.code === 'ENOENT' ? 'ffmpeg is not installed (brew install ffmpeg)' : `ffmpeg did not start: ${e.message}`)));
    });
  }

  /** Never throws: this runs as an event listener in the daemon every agent shares. */
  #handleFrame({ data, metadata, sessionId }) {
    // ack first so the browser keeps streaming
    this.session.cdp('Page.screencastFrameAck', { sessionId }).catch(() => {});
    this.received++;
    if (this.error || this.ended || this.paused) return;
    try {
      const buf = Buffer.from(data, 'base64');
      this.last = buf;
      const [w, h] = jpegSize(buf);
      if (w && (w !== this.size[0] || h !== this.size[1])) { this.size = [w, h]; this.events.push({ type: 'size', t: Date.now() / 1000, width: w, height: h }); }
      const t = Number.isFinite(metadata?.timestamp) ? metadata.timestamp * 1000 : Date.now();
      // A fixed schedule rather than "33 ms since the last kept frame": frames arrive on the display's
      // own grid (13 ms at 75 Hz), and measuring from the last kept one would keep every third (25 fps).
      const step = 1000 / this.opts.fps;
      if (t < this.nextDue) { this.dropped++; return; }
      this.nextDue = t - this.nextDue > 2 * step ? t + step : this.nextDue + step;
      if (this.ff.stdin.writableLength > BACKLOG_BYTES) { this.droppedBusy++; return; }
      if (this.t0 === null) this.t0 = Date.now() / 1000;
      if (!this.partFrames) this.parts.push(this.file);
      this.#write(buf);
      this.frames++;
      this.partFrames++;
    } catch (e) { this.#fail(e); }
  }

  #write(jpeg) {
    this.ff.stdin.write(Buffer.concat([Buffer.from(`--frame\r\nContent-Type: image/jpeg\r\nContent-Length: ${jpeg.length}\r\n\r\n`), jpeg, Buffer.from('\r\n')]));
  }

  #fail(e) {
    if (this.error) return;
    this.error = e;
    if (!this.ended) this.session.cdp('Page.stopScreencast', {}, { timeout: 5000 }).catch(() => {});
    try { this.ff.stdin.end(); } catch { /* already closed */ }
    this.onError?.(e);
  }

  /** Write the latest frame the browser sent to `path` (what the video shows right now). */
  async frameTo(path) {
    if (!this.last) throw new Error('no frame yet: the page has not painted since the recording started');
    await writeFile(path, this.last);
    return { path, width: this.size[0], height: this.size[1] };
  }

  /** Stop filming and let ffmpeg finish what it has. */
  async end() {
    if (this.ended) return this.summary;
    this.ended = true;
    try { await this.session.cdp('Page.stopScreencast', {}, { timeout: 5000 }); } catch { /* tab may be gone */ }
    for (const [ev, fn] of [['Page.screencastFrame', this.onFrame], ['Page.screencastVisibilityChanged', this.onVisibility], ['Page.frameNavigated', this.onNavigated], ['Page.navigatedWithinDocument', this.onNavigatedWithin]]) this.session.off(ev, fn);
    const tEnd = Date.now();
    if (this.paused) this.pauses[this.pauses.length - 1].to = tEnd / 1000;
    else {
      // The same picture once more, now: the last frame stays on screen until the recording was stopped.
      await this.#closePart();
      this.activeMs += tEnd - this.partStarted;
    }
    const seconds = this.activeMs / 1000;
    this.summary = {
      frames: this.frames, received: this.received, dropped: this.dropped, ...(this.droppedBusy ? { droppedBusy: this.droppedBusy } : {}),
      seconds: +seconds.toFixed(2), fps: +(this.frames / seconds).toFixed(2), width: this.size[0], height: this.size[1],
      t0: this.t0, tEnd: tEnd / 1000, ...(this.pauses.length ? { pauses: this.pauses } : {}), visibility: this.visibility, events: this.events,
      ...(this.error ? { error: `recording stopped early: ${this.error.message}` } : {}),
    };
    return this.summary;
  }

  /** Turn what was recorded into an ordinary mp4 at outMp4 and remove the working folder. A copy, not an encode. */
  async encode(outMp4) {
    if (!this.frames) throw new Error('no frame was recorded: the tab was gone, or never painted');
    if (this.error) throw new Error(`${this.summary?.error || this.error.message} (what was filmed is in ${this.dir})`);
    for (const f of this.parts) await stat(f);   // gone with the folder (the caller cleaned up): fail here rather than recreate it
    await mkdir(dirname(outMp4), { recursive: true });
    let input = ['-i', this.parts[0]];
    const list = join(this.dir, 'parts.ffconcat');
    if (this.parts.length > 1) {   // one part per stretch between pauses, joined end to end
      await writeFile(list, ['ffconcat version 1.0', ...this.parts.map((f) => `file '${f.replace(/'/g, "'\\''")}'`)].join('\n') + '\n');
      input = ['-f', 'concat', '-safe', '0', '-i', list];
    }
    await execFileP('ffmpeg', ['-y', '-loglevel', 'error', ...input, '-c', 'copy', '-movflags', '+faststart', outMp4]);
    const { size } = await stat(outMp4);
    await Promise.all([...this.parts, list].map((f) => rm(f, { force: true })));
    await rmdir(this.dir).catch(() => {});   // only if that leaves it empty
    return { mp4: outMp4, bytes: size };
  }

  /** @returns {{frames:number, received:number, dropped:number, seconds:number, fps:number, t0:number, tEnd:number, pauses?:Array, visibility:Array, events:Array, mp4?:string, bytes?:number}} */
  async stop(outMp4) {
    const summary = { ...(await this.end()) };
    if (outMp4 && this.frames) Object.assign(summary, await this.encode(outMp4));
    return summary;
  }
}
