// Where the browser, the daemon for its agents and the command find each other:
// sockets that only this user can open, never a TCP port.
import crypto from 'node:crypto';
import { homedir } from 'node:os';
import { join } from 'node:path';

const WINDOWS = process.platform === 'win32';
const uid = process.getuid?.() ?? 0;
const named = (name) => (WINDOWS ? `\\\\.\\pipe\\thuthi-browser-${name}` : `/tmp/thuthi-browser-${name}-${uid}`);

export const CDP_SOCKET = process.env.CB_CDP_SOCKET || named('cdp');
export const CONTROL_SOCKET = process.env.CB_CONTROL_SOCKET || named('control');
const usual = CDP_SOCKET === named('cdp');
export const AGENT_SOCKET = process.env.CB_AGENT_SOCKET || (usual ? named('agents') : `${CDP_SOCKET}-agents`);

export const STATE_DIR = join(
  (WINDOWS ? process.env.LOCALAPPDATA : process.env.XDG_STATE_HOME) || join(homedir(), '.local', 'state'),
  'thuthi-browser',
);
/** Every running browser keeps its own files. */
export const SUFFIX = usual ? '' : `-${crypto.createHash('sha256').update(CDP_SOCKET).digest('hex').slice(0, 8)}`;
