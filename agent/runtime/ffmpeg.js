// Makes recorder.js work with more versions of ffmpeg.
//   - It relies on ffmpeg to stamp every frame with the moment it was read, but
//     ffmpeg 7 ignores that for multipart JPEG and lays the frames out at 25 a
//     second: whatever moves plays too slowly. A filter that reads the clock
//     works in every version. It counts from a fixed time, because ffmpeg sets
//     its filters up anew when the pictures get another size.
//   - -fps_mode is called -vsync before ffmpeg 5.1 (Ubuntu 22.04 has 4.4).
//
// recorder.js is the plugin's own file and stays as it is, so its arguments are
// changed where the process is started. Import this before recorder.js.
import child_process from 'node:child_process';
import { syncBuiltinESMExports } from 'node:module';

const spawn = child_process.spawn;

let old;

function isOld() {
  if (old !== undefined) return old;
  const said = child_process.spawnSync('ffmpeg', ['-version'], { encoding: 'utf8', timeout: 5000 }).stdout || '';
  const [, major, minor] = said.match(/version n?(\d+)\.(\d+)/) || [];
  return old = major !== undefined && (+major < 5 || (+major === 5 && +minor < 1));
}

function adapt(args) {
  const filter = args.indexOf('-vf') + 1;
  if (!filter || !args.includes('-use_wallclock_as_timestamps') || args[filter].includes('RTCTIME')) return args;
  const adapted = args.with(filter, `settb=1/90000,setpts='(RTCTIME-${Date.now() * 1000})/(TB*1000000)',${args[filter]}`);
  adapted.splice(-1, 0, '-avoid_negative_ts', 'make_zero');   // the first frame is at 0
  return isOld() ? adapted.map((arg) => arg === '-fps_mode' ? '-vsync' : arg) : adapted;
}

child_process.spawn = (command, args, ...rest) =>
  spawn(command, command === 'ffmpeg' && Array.isArray(args) ? adapt(args) : args, ...rest);
syncBuiltinESMExports();
